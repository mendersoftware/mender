// Copyright 2023 Northern.tech AS
//
//    Licensed under the Apache License, Version 2.0 (the "License");
//    you may not use this file except in compliance with the License.
//    You may obtain a copy of the License at
//
//        http://www.apache.org/licenses/LICENSE-2.0
//
//    Unless required by applicable law or agreed to in writing, software
//    distributed under the License is distributed on an "AS IS" BASIS,
//    WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
//    See the License for the specific language governing permissions and
//    limitations under the License.

#include <mender-update/update_module/v3/update_module.hpp>

#include <sys/stat.h>

#include <algorithm>
#include <string>
#include <sstream>
#include <filesystem>

#include <gtest/gtest.h>
#include <gmock/gmock.h>

#include <common/common.hpp>
#include <common/events.hpp>
#include <common/path.hpp>
#include <common/key_value_database_lmdb.hpp>
#include <common/testing.hpp>
#include <common/processes.hpp>
#include <common/error.hpp>
#include <common/path.hpp>

#include <mender-update/context.hpp>

namespace io = mender::common::io;
namespace error = mender::common::error;
namespace events = mender::common::events;
namespace expected = mender::common::expected;
namespace common = mender::common;
namespace conf = mender::client_shared::conf;
namespace context = mender::update::context;
namespace update_module = mender::update::update_module::v3;
namespace path = mender::common::path;
namespace json = mender::common::json;
namespace conf = mender::client_shared::conf;
namespace error = mender::common::error;
namespace path = mender::common::path;

namespace processes = mender::common::processes;


using namespace std;
using namespace mender::common::testing;

class UpdateModuleTests : public virtual testing::Test {
public:
	TemporaryDirectory temp_dir_;
	string test_scripts_dir_;
	string work_dir_;

	void SetUp() override {
		// mender::common::log::SetLevel(mender::common::log::LogLevel::Debug);

		test_scripts_dir_ = path::Join(temp_dir_.Path(), "modules");
		ASSERT_EQ(mkdir(test_scripts_dir_.c_str(), 0700), 0);
		test_scripts_dir_ = path::Join(test_scripts_dir_, "v3");
		ASSERT_EQ(mkdir(test_scripts_dir_.c_str(), 0700), 0);

		work_dir_ = path::Join(temp_dir_.Path(), "work");
		ASSERT_EQ(mkdir(work_dir_.c_str(), 0700), 0);
	}

	bool PrepareTestFile(const string &name, bool executable, string script = "") {
		string test_file_path {path::Join(test_scripts_dir_, name)};
		ofstream os(test_file_path);
		os << script;
		os.close();

		if (executable) {
			int ret = chmod(test_file_path.c_str(), 0700);
			return ret == 0;
		}
		return true;
	}

	expected::ExpectedString PrepareUpdateModuleScript(
		update_module::UpdateModule &update_module, string content = "") {
		string name = "update-module";
		if (!PrepareTestFile(name, true, content)) {
			int err = errno;
			return expected::unexpected(
				error::Error(
					generic_category().default_error_condition(err),
					"Cannot create update module script"));
		}

		update_module.SetUpdateModulePath(GetUpdateModulePath());
		update_module.SetUpdateModuleWorkDir(GetUpdateModuleWorkDir());

		return GetUpdateModulePath();
	}

	expected::ExpectedString PrepareArtifact(size_t mb = 1, size_t number_of_files = 1) {
		auto rootfs = path::Join(temp_dir_.Path(), "rootfs");
		{
			processes::Process proc(
				{"dd", "if=/dev/urandom", "of=" + rootfs, "bs=1M", "count=" + to_string(mb)});
			auto err = proc.Run();
			if (err != error::NoError) {
				return expected::unexpected(err);
			}
		}

		auto file = path::Join(temp_dir_.Path(), "artifact.mender");
		vector<string> args {
			"mender-artifact",
			"write",
			"module-image",
			"-T",
			"rootfs-image-v2",
			"-o",
			file,
			"-n",
			"test",
			"-c",
			"test",
			"-f",
			rootfs};
		for (size_t index = 1; index < number_of_files; index++) {
			auto extra_rootfs = rootfs + to_string(index + 1);
			processes::Process proc({"cp", rootfs, extra_rootfs});
			auto err = proc.Run();
			if (err != error::NoError) {
				return expected::unexpected(err);
			}

			args.push_back("-f");
			args.push_back(extra_rootfs);
		}
		{
			processes::Process proc(args);
			auto err = proc.Run();
			if (err != error::NoError) {
				return expected::unexpected(err);
			}
		}

		{
			processes::Process proc({"mender-artifact", "read", file});
			auto err = proc.Run();
			if (err != error::NoError) {
				return expected::unexpected(err);
			}
		}
		return file;
	}

	string GetTestScriptDir() {
		return test_scripts_dir_;
	}

	string GetUpdateModulePath() {
		return path::Join(test_scripts_dir_, "update-module");
	}

	string GetUpdateModuleWorkDir() {
		return path::Join(temp_dir_.Path(), "work");
	}
};

class UpdateModuleTestWithDefaultArtifact {
public:
	UpdateModuleTestWithDefaultArtifact(
		UpdateModuleTests &tests, size_t mb = 1, size_t number_of_files = 1) {
		// ASSERT doesn't work well inside constructors because of some peculiar return
		// semantics, so wrap it in a lambda.
		[&]() {
			auto maybe_artifact = tests.PrepareArtifact(mb, number_of_files);
			ASSERT_TRUE(maybe_artifact) << maybe_artifact.error();
			auto artifact_file = maybe_artifact.value();

			is = make_unique<ifstream>(artifact_file);
			ASSERT_TRUE(is->good());
			artifact_reader = make_unique<io::StreamReader>(*is);

			ctx = make_unique<context::MenderContext>(config);

			auto maybe_parsed = mender::artifact::parser::Parse(*artifact_reader);
			ASSERT_TRUE(maybe_parsed) << maybe_parsed.error();
			artifact = make_unique<mender::artifact::Artifact>(maybe_parsed.value());

			auto maybe_payload = artifact->Next();
			ASSERT_TRUE(maybe_payload) << maybe_payload.error();
			payload = make_unique<mender::artifact::Payload>(maybe_payload.value());

			auto maybe_payload_meta_data = mender::artifact::View(*artifact, 0);
			ASSERT_TRUE(maybe_payload_meta_data) << maybe_payload_meta_data.error();
			payload_meta_data =
				make_unique<mender::artifact::PayloadHeaderView>(maybe_payload_meta_data.value());

			auto exp_update_module =
				update_module::UpdateModule::Create(*ctx, payload_meta_data->header.payload_type);
			ASSERT_TRUE(exp_update_module.has_value()) << exp_update_module.error();
			update_module = std::move(exp_update_module.value());
		}();
	}

	unique_ptr<ifstream> is;
	unique_ptr<io::StreamReader> artifact_reader;
	conf::MenderConfig config;
	unique_ptr<context::MenderContext> ctx;
	unique_ptr<mender::artifact::Artifact> artifact;
	unique_ptr<mender::artifact::Payload> payload;
	unique_ptr<mender::artifact::PayloadHeaderView> payload_meta_data;
	unique_ptr<update_module::UpdateModule> update_module;
};

class UpdateModuleTestWithArtifactContainingIllegalPayloadFile {
public:
	UpdateModuleTestWithArtifactContainingIllegalPayloadFile(
		UpdateModuleTests &tests, size_t mb = 1, size_t number_of_files = 1) {
		// ASSERT doesn't work well inside constructors because of some peculiar return
		// semantics, so wrap it in a lambda.
		[&]() {
			auto maybe_artifact = tests.PrepareArtifact(mb, number_of_files);
			ASSERT_TRUE(maybe_artifact) << maybe_artifact.error();
			auto artifact_file = maybe_artifact.value();

			// Modify the only payload's file to point to an illegal path
			std::filesystem::current_path(tests.temp_dir_.Path());
			int result = std::system(("tar -xf " + artifact_file).c_str());
			ASSERT_EQ(result, 0) << "Setup failed: Could not extract default artifact.";

			result = std::system("tar -xf data/0000.tar.gz");
			ASSERT_EQ(result, 0) << "Setup failed: Could not extract default artifact's payload.";

			result =
				std::system("tar -zcf data/0000.tar.gz --transform='s|rootfs|../rootfs|' rootfs");
			ASSERT_EQ(result, 0)
				<< "Setup failed: Could not recompress modified artifact's payload.";

			result = std::system(
				("tar -cf " + artifact_file + " version manifest header.tar.gz data/0000.tar.gz")
					.c_str());
			ASSERT_EQ(result, 0) << "Setup failed: Could not recompress modified artifact.";

			// From here on out - usual setup, exactly as in UpdateModuleTestWithDefaultArtifact
			is = make_unique<ifstream>(artifact_file);
			ASSERT_TRUE(is->good());
			artifact_reader = make_unique<io::StreamReader>(*is);

			ctx = make_unique<context::MenderContext>(config);

			auto maybe_parsed = mender::artifact::parser::Parse(*artifact_reader);
			ASSERT_TRUE(maybe_parsed) << maybe_parsed.error();
			artifact = make_unique<mender::artifact::Artifact>(maybe_parsed.value());

			auto maybe_payload = artifact->Next();
			ASSERT_TRUE(maybe_payload) << maybe_payload.error();
			payload = make_unique<mender::artifact::Payload>(maybe_payload.value());

			auto maybe_payload_meta_data = mender::artifact::View(*artifact, 0);
			ASSERT_TRUE(maybe_payload_meta_data) << maybe_payload_meta_data.error();
			payload_meta_data =
				make_unique<mender::artifact::PayloadHeaderView>(maybe_payload_meta_data.value());

			auto exp_update_module =
				update_module::UpdateModule::Create(*ctx, payload_meta_data->header.payload_type);
			ASSERT_TRUE(exp_update_module.has_value()) << exp_update_module.error();
			update_module = std::move(exp_update_module.value());
		}();
	}

	unique_ptr<ifstream> is;
	unique_ptr<io::StreamReader> artifact_reader;
	conf::MenderConfig config;
	unique_ptr<context::MenderContext> ctx;
	unique_ptr<mender::artifact::Artifact> artifact;
	unique_ptr<mender::artifact::Payload> payload;
	unique_ptr<mender::artifact::PayloadHeaderView> payload_meta_data;
	unique_ptr<update_module::UpdateModule> update_module;
};

// Tests which need to build real Artifacts (via mender-artifact, e.g. through PrepareArtifact()
// or UpdateModuleTestWithDefaultArtifact) and therefore depend on the external mender-artifact
// binary being available.
class UpdateModuleTestsWithMenderArtifact : public UpdateModuleTests, public MenderArtifactTest {
protected:
	void SetUp() override {
		UpdateModuleTests::SetUp();
		MenderArtifactTest::SetUp();
	}
};

TEST_F(UpdateModuleTests, DiscoverUpdateModulesTest) {
	auto ok = PrepareTestFile("file1", false);
	ASSERT_TRUE(ok);

	ok = PrepareTestFile("script1", true);
	ASSERT_TRUE(ok);

	ok = PrepareTestFile("file2", false);
	ASSERT_TRUE(ok);

	ok = PrepareTestFile("script2", true);
	ASSERT_TRUE(ok);

	auto cfg = conf::MenderConfig();
	cfg.paths.SetDataStore(temp_dir_.Path());

	auto ex_modules = update_module::DiscoverUpdateModules(cfg);
	ASSERT_TRUE(ex_modules);
	auto modules = ex_modules.value();
	EXPECT_EQ(modules.size(), 2);
	EXPECT_EQ(count(modules.cbegin(), modules.cend(), path::Join(test_scripts_dir_, "script1")), 1);
	EXPECT_EQ(count(modules.cbegin(), modules.cend(), path::Join(test_scripts_dir_, "script2")), 1);
}

TEST_F(UpdateModuleTests, DiscoverUpdateModulesNoExistTest) {
	auto cfg = conf::MenderConfig();
	cfg.paths.SetDataStore(temp_dir_.Path());

	auto ex_modules = update_module::DiscoverUpdateModules(cfg);
	ASSERT_TRUE(ex_modules);

	auto modules = ex_modules.value();
	EXPECT_EQ(modules.size(), 0);
}

TEST_F(UpdateModuleTests, DiscoverUpdateModulesEmptyDirTest) {
	auto cfg = conf::MenderConfig();
	cfg.paths.SetDataStore(temp_dir_.Path());

	auto ex_modules = update_module::DiscoverUpdateModules(cfg);
	ASSERT_TRUE(ex_modules);

	auto modules = ex_modules.value();
	EXPECT_EQ(modules.size(), 0);
}

TEST_F(UpdateModuleTests, DiscoverUpdateModulesNoExecutablesTest) {
	auto ok = PrepareTestFile("file1", false);
	ASSERT_TRUE(ok);

	ok = PrepareTestFile("file2", false);
	ASSERT_TRUE(ok);

	auto cfg = conf::MenderConfig();
	cfg.paths.SetDataStore(temp_dir_.Path());

	auto ex_modules = update_module::DiscoverUpdateModules(cfg);
	ASSERT_TRUE(ex_modules);
	auto modules = ex_modules.value();
	EXPECT_EQ(modules.size(), 0);
}

class UpdateModuleFileTreeTests : public MenderArtifactTest {
public:
	void SetUp() override {
		MenderArtifactTest::SetUp();
		if (IsSkipped()) {
			return;
		}

		this->cfg.paths.SetDataStore(test_state_dir.Path());

		this->ctx = make_shared<context::MenderContext>(cfg);
		auto err = ctx->Initialize();
		ASSERT_EQ(err, error::NoError);

		auto &db = ctx->GetMenderStoreDB();
		err = db.Write(
			"artifact-name", common::ByteVectorFromString("artifact-name existing-artifact-name"));
		ASSERT_EQ(err, error::NoError);
		err = db.Write(
			"artifact-group",
			common::ByteVectorFromString("artifact-group existing-artifact-group"));
		ASSERT_EQ(err, error::NoError);

		ofstream os(path::Join(cfg.paths.GetDataStore(), "device_type"));
		ASSERT_TRUE(os);
		os << "device_type=Some device type" << endl;
		os.close();

		ASSERT_TRUE(CreateArtifact());
		std::fstream fs {path::Join(temp_dir.Path(), "artifact.mender")};
		io::StreamReader sr {fs};
		auto expected_artifact = mender::artifact::Parse(sr);
		ASSERT_TRUE(expected_artifact);
		auto artifact = make_shared<mender::artifact::Artifact>(expected_artifact.value());

		auto expected_payload_header = mender::artifact::View(*artifact, 0);
		ASSERT_TRUE(expected_payload_header) << expected_payload_header.error().message;

		this->update_payload_header = make_shared<mender::artifact::PayloadHeaderView>(
			mender::artifact::View(*artifact, 0).value());
	}

	bool CreateArtifact() {
		string script = R"(#! /bin/sh

DIRNAME=$(dirname $0)

# Create small tar file
echo foobar > ${DIRNAME}/testdata
mender-artifact \
    --compression none \
    write rootfs-image \
    --no-progress \
    -t test-device \
    -n test-artifact \
    -f ${DIRNAME}/testdata \
    -o ${DIRNAME}/artifact.mender || exit 1

exit 0
		)";

		const string script_fname = path::Join(temp_dir.Path(), "test-script.sh");

		std::ofstream os(script_fname.c_str(), std::ios::out);
		os << script;
		os.close();

		int ret = chmod(script_fname.c_str(), S_IRUSR | S_IWUSR | S_IXUSR);
		if (ret != 0) {
			return ret;
		}

		processes::Process proc({script_fname});
		auto ex_line_data = proc.GenerateLineData();
		if (!ex_line_data) {
			return false;
		}
		EXPECT_EQ(proc.GetExitStatus(), 0) << "error message: " + ex_line_data.error().message;
		return true;
	}

protected:
	TemporaryDirectory test_state_dir;
	TemporaryDirectory test_tree_dir;
	TemporaryDirectory temp_dir;

	conf::MenderConfig cfg {};
	shared_ptr<context::MenderContext> ctx;
	shared_ptr<mender::artifact::PayloadHeaderView> update_payload_header;
};

TEST_F(UpdateModuleFileTreeTests, FileTreeTestHeader) {
	auto exp_update_module =
		update_module::UpdateModule::Create(*ctx, update_payload_header->header.payload_type);
	ASSERT_TRUE(exp_update_module.has_value());
	auto up_mod = std::move(exp_update_module.value());

	const string tree_path = test_tree_dir.Path();
	auto err = up_mod->CleanAndPrepareFileTree(tree_path, *update_payload_header);
	ASSERT_EQ(err, error::NoError);

	//
	// Current device contents
	//

	EXPECT_TRUE(FileContainsExactly(path::Join(tree_path, "version"), "3\n"));

	EXPECT_TRUE(FileContainsExactly(
		path::Join(tree_path, "current_artifact_name"), "artifact-name existing-artifact-name\n"));

	EXPECT_TRUE(FileContainsExactly(
		path::Join(tree_path, "current_artifact_group"),
		"artifact-group existing-artifact-group\n"));

	EXPECT_TRUE(
		FileContainsExactly(path::Join(tree_path, "current_device_type"), "Some device type\n"));

	//
	// Header contents (From the Artifact)
	//

	EXPECT_TRUE(FileContainsExactly(path::Join(tree_path, "header", "artifact_group"), ""));

	EXPECT_TRUE(
		FileContainsExactly(path::Join(tree_path, "header", "artifact_name"), "test-artifact"));

	EXPECT_TRUE(
		FileContainsExactly(path::Join(tree_path, "header", "payload_type"), "rootfs-image"));

	string expected_header_info = R"(
	{
	  "artifact_depends": {
	    "device_type": [
	      "test-device"
	    ]
	  },
	  "artifact_provides": {
	    "artifact_name": "test-artifact"
	  },
	  "payloads": [
	    {
	      "type": "rootfs-image"
	    }
	  ]
	}
	)";
	EXPECT_TRUE(
		FileJsonEquals(path::Join(tree_path, "header", "header-info"), expected_header_info));


	string expected_type_info = R"(
	{
	  "artifact_provides": {
	    "rootfs-image.checksum":
	    "aec070645fe53ee3b3763059376134f058cc337247c978add178b6ccdfb0019f",
	    "rootfs-image.version": "test-artifact"
	  },
	  "clears_artifact_provides": [
	    "artifact_group",
	    "rootfs_image_checksum",
	    "rootfs-image.*"
	  ],
	  "type": "rootfs-image"
	})";
	EXPECT_TRUE(FileJsonEquals(path::Join(tree_path, "header", "type-info"), expected_type_info));

	EXPECT_TRUE(FileContainsExactly(path::Join(tree_path, "header", "meta-data"), "null"));

	err = up_mod->DeleteFileTree(tree_path);
	ASSERT_EQ(err, error::NoError);
}

TEST_F(UpdateModuleTestsWithMenderArtifact, CallProvidePayloadFileSizes) {
	UpdateModuleTestWithDefaultArtifact update_module_test(*this);
	ASSERT_FALSE(HasFailure());

	// State: ProvidePayloadFileSizes: Yes
	string script = R"(#!/bin/sh
if [ $1 = "ProvidePayloadFileSizes" ]; then
	echo "Yes"
	exit 0
fi
exit 1
)";

	auto ok = PrepareUpdateModuleScript(*update_module_test.update_module, script);
	ASSERT_TRUE(ok);

	auto ret = update_module_test.update_module->ProvidePayloadFileSizes();
	ASSERT_TRUE(ret.has_value()) << ret.error();
	ASSERT_TRUE(ret.value());

	// State: ProvidePayloadFileSizes: No
	script = R"(#!/bin/sh
if [ $1 = "ProvidePayloadFileSizes" ]; then
	echo "No"
	exit 0
fi
exit 1
)";

	ok = PrepareUpdateModuleScript(*update_module_test.update_module, script);
	ASSERT_TRUE(ok);

	ret = update_module_test.update_module->ProvidePayloadFileSizes();
	ASSERT_TRUE(ret.has_value()) << ret.error();
	ASSERT_FALSE(ret.value());

	// State: ProvidePayloadFileSizes: no reply
	script = R"(#!/bin/sh
exit 0
)";

	ok = PrepareUpdateModuleScript(*update_module_test.update_module, script);
	ASSERT_TRUE(ok);

	ret = update_module_test.update_module->ProvidePayloadFileSizes();
	ASSERT_TRUE(ret.has_value()) << ret.error();
	ASSERT_FALSE(ret.value());

	// State: ProvidePayloadFileSizes: Bogus
	script = R"(#!/bin/sh
if [ $1 = "ProvidePayloadFileSizes" ]; then
	echo "I don't know how to use Update Modules"
	exit 0
fi
exit 1
)";

	ok = PrepareUpdateModuleScript(*update_module_test.update_module, script);
	ASSERT_TRUE(ok);

	ret = update_module_test.update_module->ProvidePayloadFileSizes();
	ASSERT_FALSE(ret.has_value()) << ret.error();
	ASSERT_EQ(ret.error().code, make_error_condition(errc::protocol_error));

	// State: ProvidePayloadFileSizes: Valid, but with trailing garbage
	script = R"(#!/bin/sh
if [ $1 = "ProvidePayloadFileSizes" ]; then
	echo "Yes"
	echo "Should not be here"
	exit 0
fi
exit 1
)";

	ok = PrepareUpdateModuleScript(*update_module_test.update_module, script);
	ASSERT_TRUE(ok);

	ret = update_module_test.update_module->ProvidePayloadFileSizes();
	ASSERT_FALSE(ret.has_value()) << ret.error();
	ASSERT_EQ(ret.error().code, make_error_condition(errc::protocol_error));
}

TEST_F(UpdateModuleTestsWithMenderArtifact, DownloadProcessFailsImmediately) {
	UpdateModuleTestWithDefaultArtifact art(*this);

	auto maybe_script = PrepareUpdateModuleScript(*art.update_module);
	ASSERT_TRUE(maybe_script) << maybe_script.error();
	auto script_path = maybe_script.value();
	{
		ofstream um_script(script_path);
		um_script << R"(#!/bin/bash
exit 2
)";
	}

	auto err = art.update_module->Download(*art.payload);
	EXPECT_NE(err, error::NoError) << err.String();
	EXPECT_EQ(err.code, processes::MakeError(processes::NonZeroExitStatusError, "").code);
	EXPECT_THAT(err.String(), testing::HasSubstr(" 2"));
}

TEST_F(UpdateModuleTestsWithMenderArtifact, DownloadProcess) {
	UpdateModuleTestWithDefaultArtifact art(*this);

	auto maybe_script = PrepareUpdateModuleScript(*art.update_module);
	ASSERT_TRUE(maybe_script) << maybe_script.error();
	auto script_path = maybe_script.value();
	{
		ofstream um_script(script_path);
		um_script << R"delim(#!/bin/bash
set -e
echo "Update Module called"
test "$1" = "Download"
file="$(cat stream-next)"
echo "Got file $file"
test "$file" = "streams/rootfs"
cat "$file" > payload
file="$(cat stream-next)"
test "$file" = ""
)delim";
	}

	auto err = art.update_module->Download(*art.payload);
	EXPECT_EQ(err, error::NoError) << err.String();
	EXPECT_TRUE(
		FilesEqual(path::Join(work_dir_, "payload"), path::Join(temp_dir_.Path(), "rootfs")));
}

static const string kStreamReadingUpdateModule = R"delim(#!/bin/bash
set -e
test "$1" = "Download"
file="$(cat stream-next)"
cat "$file" > payload
file="$(cat stream-next)"
test "$file" = ""
)delim";

TEST_F(UpdateModuleTestsWithMenderArtifact, DownloadShowsProgressReadout) {
	UpdateModuleTestWithDefaultArtifact art(*this);
	auto maybe_script = PrepareUpdateModuleScript(*art.update_module);
	ASSERT_TRUE(maybe_script) << maybe_script.error();
	ofstream(maybe_script.value()) << kStreamReadingUpdateModule;

	testing::internal::CaptureStderr();
	auto err = art.update_module->Download(*art.payload);
	string output = testing::internal::GetCapturedStderr();

	EXPECT_EQ(err, error::NoError) << err.String();
	EXPECT_THAT(output, testing::HasSubstr("\r100%\n"));
	EXPECT_THAT(output, testing::Not(testing::HasSubstr("Payload progress")));
}

TEST_F(UpdateModuleTestsWithMenderArtifact, AsyncDownloadLogsProgress) {
	UpdateModuleTestWithDefaultArtifact art(*this);
	auto maybe_script = PrepareUpdateModuleScript(*art.update_module);
	ASSERT_TRUE(maybe_script) << maybe_script.error();
	ofstream(maybe_script.value()) << kStreamReadingUpdateModule;

	TestEventLoop loop;
	error::Error err;
	testing::internal::CaptureStderr();
	art.update_module->AsyncDownload(loop, *art.payload, [&loop, &err](error::Error inner_err) {
		err = inner_err;
		loop.Stop();
	});
	loop.Run();
	string output = testing::internal::GetCapturedStderr();

	EXPECT_EQ(err, error::NoError) << err.String();
	EXPECT_THAT(output, testing::HasSubstr("Payload progress: 100%"));
	EXPECT_THAT(output, testing::Not(testing::HasSubstr("\r")));
}

TEST_F(UpdateModuleTestsWithMenderArtifact, DownloadProcessDiesMidway) {
	UpdateModuleTestWithDefaultArtifact art(*this);

	auto maybe_script = PrepareUpdateModuleScript(*art.update_module);
	ASSERT_TRUE(maybe_script) << maybe_script.error();
	auto script_path = maybe_script.value();
	{
		ofstream um_script(script_path);
		um_script << R"delim(#!/bin/bash
set -e
echo "Update Module called"
test "$1" = "Download"
file="$(cat stream-next)"
echo "Got file $file"
test "$file" = "streams/rootfs"
dd if="$file" of=payload bs=1048576 bs=123456 count=1
)delim";
	}

	auto err = art.update_module->Download(*art.payload);
	EXPECT_NE(err, error::NoError) << err.String();
	EXPECT_EQ(err.code, make_error_condition(errc::broken_pipe)) << err.String();
}

TEST_F(UpdateModuleTestsWithMenderArtifact, DownloadProcessDoesntOpenStream) {
	UpdateModuleTestWithDefaultArtifact art(*this);

	auto maybe_script = PrepareUpdateModuleScript(*art.update_module);
	ASSERT_TRUE(maybe_script) << maybe_script.error();
	auto script_path = maybe_script.value();
	{
		ofstream um_script(script_path);
		um_script << R"delim(#!/bin/bash
set -e
echo "Update Module called"
test "$1" = "Download"
file="$(cat stream-next)"
echo "Got file $file"
test "$file" = "streams/rootfs"
)delim";
	}

	auto err = art.update_module->Download(*art.payload);
	EXPECT_NE(err, error::NoError) << err.String();
	EXPECT_EQ(err.code, make_error_condition(errc::broken_pipe)) << err.String();
}

TEST_F(UpdateModuleTestsWithMenderArtifact, DownloadProcessOpensStreamNextButDoesntRead) {
	UpdateModuleTestWithDefaultArtifact art(*this);

	auto maybe_script = PrepareUpdateModuleScript(*art.update_module);
	ASSERT_TRUE(maybe_script) << maybe_script.error();
	auto script_path = maybe_script.value();
	{
		ofstream um_script(script_path);
		um_script << R"delim(#!/bin/bash
set -e
echo "Update Module called"
test "$1" = "Download"
dd if=stream-next count=0
)delim";
	}

	auto err = art.update_module->Download(*art.payload);
	EXPECT_NE(err, error::NoError) << err.String();
	EXPECT_EQ(err.code, make_error_condition(errc::broken_pipe)) << err.String();
}

TEST_F(UpdateModuleTestsWithMenderArtifact, DownloadProcessCrashesAfterStreamNext) {
	UpdateModuleTestWithDefaultArtifact art(*this);

	auto maybe_script = PrepareUpdateModuleScript(*art.update_module);
	ASSERT_TRUE(maybe_script) << maybe_script.error();
	auto script_path = maybe_script.value();
	{
		ofstream um_script(script_path);
		um_script << R"delim(#!/bin/bash
set -e
echo "Update Module called"
test "$1" = "Download"
file="$(cat stream-next)"
echo "Got file $file"
test "$file" = "streams/rootfs"
exit 2
)delim";
	}

	auto err = art.update_module->Download(*art.payload);
	EXPECT_NE(err, error::NoError) << err.String();
	EXPECT_EQ(err.code, processes::MakeError(processes::NonZeroExitStatusError, "").code)
		<< err.String();
}

TEST_F(UpdateModuleTestsWithMenderArtifact, DownloadProcessReadsEverythingExceptLastEntry) {
	UpdateModuleTestWithDefaultArtifact art(*this);

	auto maybe_script = PrepareUpdateModuleScript(*art.update_module);
	ASSERT_TRUE(maybe_script) << maybe_script.error();
	auto script_path = maybe_script.value();
	{
		ofstream um_script(script_path);
		um_script << R"delim(#!/bin/bash
set -e
echo "Update Module called"
test "$1" = "Download"
file="$(cat stream-next)"
echo "Got file $file"
test "$file" = "streams/rootfs"
cat "$file" > payload
)delim";
	}

	auto err = art.update_module->Download(*art.payload);
	EXPECT_NE(err, error::NoError) << err.String();
	EXPECT_EQ(err.code, make_error_condition(errc::broken_pipe)) << err.String();
}

TEST_F(UpdateModuleTestsWithMenderArtifact, DownloadProcessTwoFiles) {
	UpdateModuleTestWithDefaultArtifact art(*this, 1, 2);
	ASSERT_FALSE(HasFailure());

	auto maybe_script = PrepareUpdateModuleScript(*art.update_module);
	ASSERT_TRUE(maybe_script) << maybe_script.error();
	auto script_path = maybe_script.value();
	{
		ofstream um_script(script_path);
		um_script << R"delim(#!/bin/bash
set -e
echo "Update Module called"
test "$1" = "Download"

file="$(cat stream-next)"
echo "Got file $file"
test "$file" = "streams/rootfs"
cat "$file" > payload1

file="$(cat stream-next)"
echo "Got file $file"
test "$file" = "streams/rootfs2"
cat "$file" > payload2

file="$(cat stream-next)"
test "$file" = ""
)delim";
	}

	auto err = art.update_module->Download(*art.payload);
	EXPECT_EQ(err, error::NoError) << err.String();
	EXPECT_TRUE(
		FilesEqual(path::Join(work_dir_, "payload1"), path::Join(temp_dir_.Path(), "rootfs")));
	EXPECT_TRUE(
		FilesEqual(path::Join(work_dir_, "payload2"), path::Join(temp_dir_.Path(), "rootfs2")));
}

TEST_F(UpdateModuleTestsWithMenderArtifact, DownloadProcessStoreFiles) {
	UpdateModuleTestWithDefaultArtifact art(*this);

	auto maybe_script = PrepareUpdateModuleScript(*art.update_module);
	ASSERT_TRUE(maybe_script) << maybe_script.error();
	auto script_path = maybe_script.value();
	{
		ofstream um_script(script_path);
		um_script << R"delim(#!/bin/bash
exit 0
)delim";
	}

	auto err = art.update_module->Download(*art.payload);
	EXPECT_EQ(err, error::NoError) << err.String();
	EXPECT_TRUE(
		FilesEqual(path::Join(temp_dir_.Path(), "rootfs"), path::Join(work_dir_, "files/rootfs")));
}

TEST_F(UpdateModuleTestsWithMenderArtifact, DownloadProcessStoreTwoFiles) {
	UpdateModuleTestWithDefaultArtifact art(*this, 1, 2);

	auto maybe_script = PrepareUpdateModuleScript(*art.update_module);
	ASSERT_TRUE(maybe_script) << maybe_script.error();
	auto script_path = maybe_script.value();
	{
		ofstream um_script(script_path);
		um_script << R"delim(#!/bin/bash
exit 0
)delim";
	}

	auto err = art.update_module->Download(*art.payload);
	EXPECT_EQ(err, error::NoError) << err.String();
	EXPECT_TRUE(
		FilesEqual(path::Join(temp_dir_.Path(), "rootfs"), path::Join(work_dir_, "files/rootfs")));
	EXPECT_TRUE(
		FilesEqual(path::Join(temp_dir_.Path(), "rootfs"), path::Join(work_dir_, "files/rootfs2")));
}

TEST_F(UpdateModuleTestsWithMenderArtifact, DownloadProcessStoreFilesFailure) {
	// Make sure we get a sensible failure if storing a file failed. Running out of space is
	// more likely than the error we make here (directory blocks the path), but we still test
	// the error path.

	UpdateModuleTestWithDefaultArtifact art(*this);

	auto maybe_script = PrepareUpdateModuleScript(*art.update_module);
	ASSERT_TRUE(maybe_script) << maybe_script.error();
	auto script_path = maybe_script.value();
	{
		ofstream um_script(script_path);
		um_script << R"delim(#!/bin/bash
set -e
mkdir -p files/rootfs
exit 0
)delim";
	}

	auto err = art.update_module->Download(*art.payload);
	EXPECT_NE(err, error::NoError) << err.String();
	EXPECT_EQ(err.code, make_error_condition(errc::is_a_directory)) << err.String();
}

TEST_F(UpdateModuleTestsWithMenderArtifact, DownloadProcessTimesOut) {
	UpdateModuleTestWithDefaultArtifact art(*this);

	auto maybe_script = PrepareUpdateModuleScript(*art.update_module);
	ASSERT_TRUE(maybe_script) << maybe_script.error();
	auto script_path = maybe_script.value();
	{
		ofstream um_script(script_path);
		um_script << R"delim(#!/bin/bash
set -e
echo "Update Module called"
test "$1" = "Download"
file="$(cat stream-next)"
echo "Got file $file"
test "$file" = "streams/rootfs"
sleep 2
)delim";
	}

	// Set only 1 second timeout.
	art.config.module_timeout_seconds = 1;

	auto err = art.update_module->Download(*art.payload);
	EXPECT_NE(err, error::NoError) << err.String();
	EXPECT_EQ(err.code, make_error_condition(errc::timed_out)) << err.String();
}

TEST_F(UpdateModuleTestsWithMenderArtifact, CallArtifactInstall) {
	UpdateModuleTestWithDefaultArtifact update_module_test(*this);
	ASSERT_FALSE(HasFailure());

	// State: ArtifactInstall
	string installScript = R"(#!/bin/sh
echo "Called Update Module with" "$@"
if [ $1 = "ArtifactInstall" ]; then
	exit 0
fi
exit 1
)";

	auto ok = PrepareUpdateModuleScript(*update_module_test.update_module, installScript);
	ASSERT_TRUE(ok);

	auto ret = update_module_test.update_module->ArtifactInstall();
	ASSERT_EQ(error::NoError, ret);
}

TEST_F(UpdateModuleTestsWithMenderArtifact, DownloadWithFileSizesProcess) {
	UpdateModuleTestWithDefaultArtifact art(*this);

	auto maybe_script = PrepareUpdateModuleScript(*art.update_module);
	ASSERT_TRUE(maybe_script) << maybe_script.error();
	auto script_path = maybe_script.value();
	{
		ofstream um_script(script_path);
		um_script << R"delim(#!/bin/bash
set -e
echo "Update Module called"
test "$1" = "DownloadWithFileSizes"
line="$(cat stream-next)"
echo "Got line $line"
test "$line" = "streams/rootfs 1048576"
file="$(echo $line | cut -d' ' -f1)"
size="$(echo $line | cut -d' ' -f2)"
echo "Parsed: file $file, size $size"
test "$file" = "streams/rootfs"
test "$size" = "1048576"
cat "$file" > payload
line="$(cat stream-next)"
test "$line" = ""
)delim";
	}

	auto err = art.update_module->DownloadWithFileSizes(*art.payload);
	EXPECT_EQ(err, error::NoError) << err.String();
	EXPECT_TRUE(
		FilesEqual(path::Join(work_dir_, "payload"), path::Join(temp_dir_.Path(), "rootfs")));
}

TEST_F(UpdateModuleTestsWithMenderArtifact, CallArtifactReboot) {
	UpdateModuleTestWithDefaultArtifact update_module_test(*this);
	ASSERT_FALSE(HasFailure());

	string rebootScript = R"(#!/bin/sh
echo "Called Update Module with" "$@"
if [ $1 = "ArtifactReboot" ]; then
	exit 0
fi
exit 1
)";

	auto ok = PrepareUpdateModuleScript(*update_module_test.update_module, rebootScript);
	ASSERT_TRUE(ok);

	auto ret = update_module_test.update_module->ArtifactReboot();
	ASSERT_EQ(error::NoError, ret);
}

TEST_F(UpdateModuleTestsWithMenderArtifact, CallArtifactKeepPaused) {
	UpdateModuleTestWithDefaultArtifact update_module_test(*this);
	ASSERT_FALSE(HasFailure());

	string keepPaused = R"(#!/bin/sh
echo "Called Update Module with" "$@"
if [ $1 = "ArtifactKeepPaused" ]; then
	exit 0
fi
exit 1
)";

	auto ok = PrepareUpdateModuleScript(*update_module_test.update_module, keepPaused);
	ASSERT_TRUE(ok);

	auto ret = update_module_test.update_module->ArtifactKeepPaused();
	ASSERT_EQ(error::NoError, ret);
}

TEST_F(UpdateModuleTestsWithMenderArtifact, CallArtifactCommit) {
	UpdateModuleTestWithDefaultArtifact update_module_test(*this);
	ASSERT_FALSE(HasFailure());

	string commitScript = R"(#!/bin/sh
echo "Called Update Module with" "$@"
if [ $1 = "ArtifactCommit" ]; then
	exit 0
fi
exit 1
)";

	auto ok = PrepareUpdateModuleScript(*update_module_test.update_module, commitScript);
	ASSERT_TRUE(ok);

	auto ret = update_module_test.update_module->ArtifactCommit();
	ASSERT_EQ(error::NoError, ret);
}

TEST_F(UpdateModuleTestsWithMenderArtifact, CallArtifactRollback) {
	UpdateModuleTestWithDefaultArtifact update_module_test(*this);
	ASSERT_FALSE(HasFailure());

	string rollbackScript = R"(#!/bin/sh
echo "Called Update Module with" "$@"
if [ $1 = "ArtifactRollback" ]; then
	exit 0
fi
exit 1
)";

	auto ok = PrepareUpdateModuleScript(*update_module_test.update_module, rollbackScript);
	ASSERT_TRUE(ok);

	auto ret = update_module_test.update_module->ArtifactRollback();
	ASSERT_EQ(error::NoError, ret);
}

TEST_F(UpdateModuleTestsWithMenderArtifact, CallArtifactVerifyReboot) {
	UpdateModuleTestWithDefaultArtifact update_module_test(*this);
	ASSERT_FALSE(HasFailure());

	string verifyReboot = R"(#!/bin/sh
echo "Called Update Module with" "$@"
if [ $1 = "ArtifactVerifyReboot" ]; then
	exit 0
fi
exit 1
)";

	auto ok = PrepareUpdateModuleScript(*update_module_test.update_module, verifyReboot);
	ASSERT_TRUE(ok);

	auto ret = update_module_test.update_module->ArtifactVerifyReboot();
	ASSERT_EQ(error::NoError, ret);
}

TEST_F(UpdateModuleTestsWithMenderArtifact, CallArtifactRollbackReboot) {
	UpdateModuleTestWithDefaultArtifact update_module_test(*this);
	ASSERT_FALSE(HasFailure());

	string rollbackReboot = R"(#!/bin/sh
echo "Called Update Module with" "$@"
if [ $1 = "ArtifactRollbackReboot" ]; then
	exit 0
fi
exit 1
)";

	auto ok = PrepareUpdateModuleScript(*update_module_test.update_module, rollbackReboot);
	ASSERT_TRUE(ok);

	auto ret = update_module_test.update_module->ArtifactRollbackReboot();
	ASSERT_EQ(error::NoError, ret);
}

TEST_F(UpdateModuleTestsWithMenderArtifact, CallArtifactVerifyRollbackReboot) {
	UpdateModuleTestWithDefaultArtifact update_module_test(*this);
	ASSERT_FALSE(HasFailure());

	string verifyRollbackReboot = R"(#!/bin/sh
echo "Called Update Module with" "$@"
if [ $1 = "ArtifactVerifyRollbackReboot" ]; then
	exit 0
fi
exit 1
)";

	auto ok = PrepareUpdateModuleScript(*update_module_test.update_module, verifyRollbackReboot);
	ASSERT_TRUE(ok);

	auto ret = update_module_test.update_module->ArtifactVerifyRollbackReboot();
	ASSERT_EQ(error::NoError, ret);
}

TEST_F(UpdateModuleTestsWithMenderArtifact, CallArtifactFailure) {
	UpdateModuleTestWithDefaultArtifact update_module_test(*this);
	ASSERT_FALSE(HasFailure());

	string artifactFailure = R"(#!/bin/sh
echo "Called Update Module with" "$@"
if [ $1 = "ArtifactFailure" ]; then
	exit 0
fi
exit 1
)";

	auto ok = PrepareUpdateModuleScript(*update_module_test.update_module, artifactFailure);
	ASSERT_TRUE(ok);

	auto ret = update_module_test.update_module->ArtifactFailure();
	ASSERT_EQ(error::NoError, ret);
}

TEST_F(UpdateModuleTestsWithMenderArtifact, CallCleanup) {
	UpdateModuleTestWithDefaultArtifact update_module_test(*this);
	ASSERT_FALSE(HasFailure());

	string script = R"(#!/bin/sh
echo "Called Update Module with" "$@"
if [ $1 = "Cleanup" ]; then
	exit 0
fi
exit 1
)";

	auto ok = PrepareUpdateModuleScript(*update_module_test.update_module, script);
	ASSERT_TRUE(ok);

	auto ret = update_module_test.update_module->Cleanup();
	ASSERT_EQ(error::NoError, ret);
}

// TODO Check if all states are called.

TEST_F(UpdateModuleTestsWithMenderArtifact, CallNeedsArtifactReboot) {
	UpdateModuleTestWithDefaultArtifact update_module_test(*this);
	ASSERT_FALSE(HasFailure());

	// State: NeedsReboot: Yes
	string needsReboot = R"(#!/bin/sh
if [ $1 = "NeedsArtifactReboot" ]; then
	echo "Yes"
	exit 0
fi
exit 1
)";

	auto ok = PrepareUpdateModuleScript(*update_module_test.update_module, needsReboot);
	ASSERT_TRUE(ok);

	auto ret = update_module_test.update_module->NeedsReboot();
	ASSERT_TRUE(ret.has_value()) << ret.error();
	ASSERT_EQ(ret, mender::update::update_module::v3::RebootAction::Yes);

	// State: NeedsReboot: No
	needsReboot = R"(#!/bin/sh
if [ $1 = "NeedsArtifactReboot" ]; then
	echo "No"
	exit 0
fi
exit 1
)";

	ok = PrepareUpdateModuleScript(*update_module_test.update_module, needsReboot);
	ASSERT_TRUE(ok);

	ret = update_module_test.update_module->NeedsReboot();
	ASSERT_TRUE(ret.has_value()) << ret.error();
	ASSERT_EQ(ret, mender::update::update_module::v3::RebootAction::No);

	// State: NeedsReboot: Automatic
	needsReboot = R"(#!/bin/sh
if [ $1 = "NeedsArtifactReboot" ]; then
	echo "Automatic"
	exit 0
fi
exit 1
)";

	ok = PrepareUpdateModuleScript(*update_module_test.update_module, needsReboot);
	ASSERT_TRUE(ok);

	ret = update_module_test.update_module->NeedsReboot();
	ASSERT_TRUE(ret.has_value()) << ret.error();
	ASSERT_EQ(ret, mender::update::update_module::v3::RebootAction::Automatic);

	// State: NeedsReboot: Bogus
	needsReboot = R"(#!/bin/sh
if [ $1 = "NeedsArtifactReboot" ]; then
	echo "I don't know how to use Update Modules"
	exit 0
fi
exit 1
)";

	ok = PrepareUpdateModuleScript(*update_module_test.update_module, needsReboot);
	ASSERT_TRUE(ok);

	ret = update_module_test.update_module->NeedsReboot();
	ASSERT_FALSE(ret.has_value()) << ret.error();
	ASSERT_EQ(ret.error().code, make_error_condition(errc::protocol_error));

	// State: NeedsReboot: Valid, but with trailing garbage
	needsReboot = R"(#!/bin/sh
if [ $1 = "NeedsArtifactReboot" ]; then
	echo "Automatic"
	echo "Should not be here"
	exit 0
fi
exit 1
)";

	ok = PrepareUpdateModuleScript(*update_module_test.update_module, needsReboot);
	ASSERT_TRUE(ok);

	ret = update_module_test.update_module->NeedsReboot();
	ASSERT_FALSE(ret.has_value()) << ret.error();
	ASSERT_EQ(ret.error().code, make_error_condition(errc::protocol_error));
}


TEST_F(UpdateModuleTestsWithMenderArtifact, CallStatesWithOutputSupportsRollback) {
	UpdateModuleTestWithDefaultArtifact update_module_test(*this);
	ASSERT_FALSE(HasFailure());

	// State: SupportsRollback: Yes
	string supportsRollback = R"(#!/bin/sh
if [ $1 = "SupportsRollback" ]; then
	echo "Yes"
	exit 0
fi
exit 1
)";
	auto ok = PrepareUpdateModuleScript(*update_module_test.update_module, supportsRollback);
	ASSERT_TRUE(ok);

	auto ret = update_module_test.update_module->SupportsRollback();
	ASSERT_TRUE(ret.has_value()) << ret.error();
	ASSERT_EQ(ret, true);

	// State: SupportsRollback: No
	supportsRollback = R"(#!/bin/sh
if [ $1 = "SupportsRollback" ]; then
	echo "No"
	exit 0
fi
exit 1
)";
	ok = PrepareUpdateModuleScript(*update_module_test.update_module, supportsRollback);
	ASSERT_TRUE(ok);

	ret = update_module_test.update_module->SupportsRollback();
	ASSERT_TRUE(ret.has_value()) << ret.error();
	ASSERT_EQ(ret, false);

	// State: SupportsRollback: Invalid
	supportsRollback = R"(#!/bin/sh
if [ $1 = "SupportsRollback" ]; then
	echo "Nothing to see here"
	exit 0
fi
exit 1
)";
	ok = PrepareUpdateModuleScript(*update_module_test.update_module, supportsRollback);
	ASSERT_TRUE(ok);

	ret = update_module_test.update_module->SupportsRollback();
	ASSERT_FALSE(ret.has_value()) << ret.error();
	ASSERT_EQ(ret.error().code, make_error_condition(errc::protocol_error));

	// State: SupportsRollback: Valid, but with garbage at the end
	supportsRollback = R"(#!/bin/sh
if [ $1 = "SupportsRollback" ]; then
	echo "No"
	# Use sleep to try to split into two separate reads.
	sleep 0.1
	echo "Bogus stuff"
	exit 0
fi
exit 1
)";
	ok = PrepareUpdateModuleScript(*update_module_test.update_module, supportsRollback);
	ASSERT_TRUE(ok);

	ret = update_module_test.update_module->SupportsRollback();
	ASSERT_FALSE(ret.has_value()) << ret.error();
	ASSERT_EQ(ret.error().code, make_error_condition(errc::protocol_error));
}

TEST_F(UpdateModuleTestsWithMenderArtifact, CallStatesWithOutputSupportsArtifactKeepPaused) {
	UpdateModuleTestWithDefaultArtifact update_module_test(*this);
	ASSERT_FALSE(HasFailure());

	// State: SupportsArtifactKeepPaused: Yes
	string supportsKeepPaused = R"(#!/bin/sh
if [ $1 = "SupportsArtifactKeepPaused" ]; then
	echo "Yes"
	exit 0
fi
exit 1
)";
	auto ok = PrepareUpdateModuleScript(*update_module_test.update_module, supportsKeepPaused);
	ASSERT_TRUE(ok);

	auto ret = update_module_test.update_module->SupportsArtifactKeepPaused();
	ASSERT_TRUE(ret.has_value()) << ret.error();
	ASSERT_EQ(ret, true);

	// State: SupportsArtifactKeepPaused: No
	supportsKeepPaused = R"(#!/bin/sh
if [ $1 = "SupportsArtifactKeepPaused" ]; then
	echo "No"
	exit 0
fi
exit 1
)";
	ok = PrepareUpdateModuleScript(*update_module_test.update_module, supportsKeepPaused);
	ASSERT_TRUE(ok);

	ret = update_module_test.update_module->SupportsArtifactKeepPaused();
	ASSERT_TRUE(ret.has_value()) << ret.error();
	ASSERT_EQ(ret, false);

	// State: SupportsArtifactKeepPaused: no reply
	supportsKeepPaused = R"(#!/bin/sh
exit 0
)";
	ok = PrepareUpdateModuleScript(*update_module_test.update_module, supportsKeepPaused);
	ASSERT_TRUE(ok);

	ret = update_module_test.update_module->SupportsArtifactKeepPaused();
	ASSERT_TRUE(ret.has_value()) << ret.error();
	ASSERT_EQ(ret, false);

	// State: SupportsArtifactKeepPaused: Invalid
	supportsKeepPaused = R"(#!/bin/sh
if [ $1 = "SupportsArtifactKeepPaused" ]; then
	echo "Nothing to see here"
	exit 0
fi
exit 1
)";
	ok = PrepareUpdateModuleScript(*update_module_test.update_module, supportsKeepPaused);
	ASSERT_TRUE(ok);

	ret = update_module_test.update_module->SupportsArtifactKeepPaused();
	ASSERT_FALSE(ret.has_value()) << ret.error();
	ASSERT_EQ(ret.error().code, make_error_condition(errc::protocol_error));

	// State: SupportsArtifactKeepPaused: Valid, but with garbage at the end
	supportsKeepPaused = R"(#!/bin/sh
if [ $1 = "SupportsArtifactKeepPaused" ]; then
	echo "Yes"
	# Use sleep to try to split into two separate reads.
	sleep 0.1
	echo "Bogus stuff"
	exit 0
fi
exit 1
)";
	ok = PrepareUpdateModuleScript(*update_module_test.update_module, supportsKeepPaused);
	ASSERT_TRUE(ok);

	ret = update_module_test.update_module->SupportsArtifactKeepPaused();
	ASSERT_FALSE(ret.has_value()) << ret.error();
	ASSERT_EQ(ret.error().code, make_error_condition(errc::protocol_error));
}

TEST_F(UpdateModuleTestsWithMenderArtifact, CallStatesNegativeTests) {
	UpdateModuleTestWithDefaultArtifact update_module_test(*this);
	ASSERT_FALSE(HasFailure());

	// State: SupportsRollback: Yes
	string testScript = R"(#!/bin/sh
exit 2
)";

	auto ok = PrepareUpdateModuleScript(*update_module_test.update_module, testScript);
	ASSERT_TRUE(ok);

	// No work Path
	auto old = update_module_test.update_module->GetUpdateModuleWorkDir();
	update_module_test.update_module->SetUpdateModuleWorkDir("non-existing-dir");
	auto ret = update_module_test.update_module->ArtifactCommit();
	ASSERT_NE(ret, error::NoError);
	EXPECT_EQ(ret.message, "ArtifactCommit: Error while checking file tree: non-existing-dir");
	update_module_test.update_module->SetUpdateModuleWorkDir(old);

	// Non-existing executable
	old = update_module_test.update_module->GetUpdateModulePath();
	update_module_test.update_module->SetUpdateModulePath("non-existing-binary");
	ret = update_module_test.update_module->ArtifactCommit();
	ASSERT_NE(ret, error::NoError);
	EXPECT_EQ(ret.message, "ArtifactCommit: Process exited with status 1");
	update_module_test.update_module->SetUpdateModulePath(old);

	// Process returning an error
	ret = update_module_test.update_module->ArtifactCommit();
	ASSERT_NE(ret, error::NoError);
	EXPECT_EQ(ret.message, "ArtifactCommit: Process exited with status 2");
}

TEST_F(UpdateModuleTestsWithMenderArtifact, RegularStateTimeout) {
	UpdateModuleTestWithDefaultArtifact update_module_test(*this);
	ASSERT_FALSE(HasFailure());

	string commitScript = R"(#!/bin/sh
sleep 10
)";

	auto ok = PrepareUpdateModuleScript(*update_module_test.update_module, commitScript);
	ASSERT_TRUE(ok);

	update_module_test.config.module_timeout_seconds = 1;

	auto ret = update_module_test.update_module->ArtifactCommit();
	ASSERT_NE(ret, error::NoError) << ret.String();
	EXPECT_EQ(ret.code, make_error_condition(errc::timed_out));
}

TEST_F(UpdateModuleTestsWithMenderArtifact, SystemReboot) {
	TestEventLoop loop;
	UpdateModuleTestWithDefaultArtifact update_module_test(*this);
	auto &update_module = *update_module_test.update_module;

	unique_ptr<update_module::SystemRebootRunner> system_reboot;

	// Both successful and unsuccessful reboot commands should produce the same result, since
	// the reboot command itself is not predictable in what it returns.
	for (auto &cmd : vector<string> {"true", "false"}) {
		system_reboot.reset(new update_module::SystemRebootRunner {vector<string> {cmd}, loop});
		// We pass ownership, but keep a pointer to it so we can cancel it.
		auto system_reboot_ptr = system_reboot.get();
		update_module.SetSystemRebootRunner(std::move(system_reboot));

		bool reboot_returned {false};

		auto err =
			update_module.AsyncSystemReboot(loop, [&reboot_returned, &loop](error::Error err) {
				EXPECT_EQ(err.code, make_error_condition(errc::operation_canceled)) << err.String();
				reboot_returned = true;
				loop.Stop();
			});
		ASSERT_EQ(err, error::NoError);

		events::Timer cancel_timer(loop);
		cancel_timer.AsyncWait(
			chrono::milliseconds {200}, [&reboot_returned, &system_reboot_ptr](error::Error err) {
				ASSERT_EQ(err, error::NoError);
				// Reboot should be waiting for the system to reboot.
				EXPECT_FALSE(reboot_returned);
				// Cancel the long wait. This won't normally happen in production.
				system_reboot_ptr->timeout.Cancel();
			});

		loop.Run();

		EXPECT_TRUE(reboot_returned);
	}

	system_reboot.reset(
		new update_module::SystemRebootRunner {vector<string> {"/bogus-command"}, loop});
	update_module.SetSystemRebootRunner(std::move(system_reboot));

	auto err = update_module.AsyncSystemReboot(loop, [](error::Error err) {});
	EXPECT_NE(err, error::NoError);
	EXPECT_THAT(err.String(), testing::HasSubstr("Unable to call system reboot command"));
}

TEST_F(UpdateModuleTestsWithMenderArtifact, IllegalPayloadFilePath) {
	UpdateModuleTestWithArtifactContainingIllegalPayloadFile art(*this);

	auto maybe_script = PrepareUpdateModuleScript(*art.update_module);
	ASSERT_TRUE(maybe_script) << maybe_script.error();

	// Simply return from Update Module, causing mender to download the payload
	// to the usual work tree
	auto script_path = maybe_script.value();
	{
		ofstream um_script(script_path);
		um_script << R"delim(#!/bin/bash
exit 0
)delim";
	}

	auto err = art.update_module->Download(*art.payload);

	EXPECT_NE(err, error::NoError) << err.String();
	EXPECT_EQ(
		err.code,
		std::error_condition(
			mender::artifact::parser_error::Code::ParseError,
			mender::artifact::parser_error::ErrorCategory))
		<< err.String();

	// Make sure the offending file is not downloaded to its intended directory
	// nor to the illegal directory.
	EXPECT_FALSE(std::filesystem::exists(temp_dir_.Path() + "/work/files/rootfs"));
	EXPECT_FALSE(std::filesystem::exists(temp_dir_.Path() + "/work/files/../rootfs"));
}

TEST(AsyncFifoOpener, Open) {
#ifdef MENDER_TEST_SKIP_ASYNC_FIFO_OPENER_TESTS
	GTEST_SKIP();
#endif
	TestEventLoop loop;
	TemporaryDirectory tmpdir;

	string fifo = path::Join(tmpdir.Path(), "fifo");
	ASSERT_EQ(0, mkfifo(fifo.c_str(), 0644));

	update_module::AsyncFifoOpener opener(loop);
	bool hit_handler {false};
	auto err = opener.AsyncOpen(fifo, [&loop, &hit_handler](io::ExpectedAsyncWriterPtr exp_writer) {
		ASSERT_TRUE(exp_writer) << exp_writer.error().String();
		hit_handler = true;
		loop.Stop();
	});
	ASSERT_EQ(err, error::NoError);

	loop.Post([&fifo]() {
		ifstream fd(fifo);
		ASSERT_TRUE(fd.good());
	});

	loop.Run();

	EXPECT_TRUE(hit_handler);
}

TEST(AsyncFifoOpener, Error) {
#ifdef MENDER_TEST_SKIP_ASYNC_FIFO_OPENER_TESTS
	GTEST_SKIP();
#endif
	TestEventLoop loop;
	TemporaryDirectory tmpdir;

	string fifo = path::Join(tmpdir.Path(), "non-existing/fifo");
	// Don't create it.

	update_module::AsyncFifoOpener opener(loop);
	bool hit_handler {false};
	auto err = opener.AsyncOpen(fifo, [&loop, &hit_handler](io::ExpectedAsyncWriterPtr exp_writer) {
		ASSERT_FALSE(exp_writer);
		hit_handler = true;
		loop.Stop();
	});
	ASSERT_EQ(err, error::NoError);

	loop.Run();

	EXPECT_TRUE(hit_handler);
}

TEST(AsyncFifoOpener, Cancel) {
#ifdef MENDER_TEST_SKIP_ASYNC_FIFO_OPENER_TESTS
	GTEST_SKIP();
#endif
	TestEventLoop loop;
	TemporaryDirectory tmpdir;

	string fifo = path::Join(tmpdir.Path(), "fifo");
	ASSERT_EQ(0, mkfifo(fifo.c_str(), 0644));

	update_module::AsyncFifoOpener opener(loop);
	bool hit_handler {false};
	auto err = opener.AsyncOpen(fifo, [&loop, &hit_handler](io::ExpectedAsyncWriterPtr exp_writer) {
		ASSERT_FALSE(exp_writer);
		EXPECT_EQ(exp_writer.error().code, make_error_condition(errc::operation_canceled));
		hit_handler = true;
		loop.Stop();
	});
	ASSERT_EQ(err, error::NoError);
	opener.Cancel();

	loop.Run();

	EXPECT_TRUE(hit_handler);
}

TEST(UpdateModuleCreateTest, IllegalPayloadType) {
	auto illegal_payload_type = "../../test_payload";
	conf::MenderConfig config;
	auto ctx = make_unique<context::MenderContext>(config);

	auto update_module = update_module::UpdateModule::Create(*ctx, illegal_payload_type);
	EXPECT_FALSE(update_module.has_value());
}

struct AliasingAndMaliciousArtifactTestParams {
	std::string artifact_create_function;
	std::string name;
	std::string compression1;
	std::string compression2;
};

class UpdateModuleAliasingAndMaliciousArtifactsTests :
	public UpdateModuleTests,
	public MenderArtifactTest,
	public ::testing::WithParamInterface<AliasingAndMaliciousArtifactTestParams> {
protected:
	// SetUpTestSuite() skipping does not cascade to the individual TEST_P cases, so each test
	// also needs to skip itself via SetUp() below.
	void SetUp() override {
		UpdateModuleTests::SetUp();
		MenderArtifactTest::SetUp();
	}

	static void SetUpTestSuite() {
		// Not a real skip (GTEST_SKIP() here would not cascade to the individual TEST_P cases,
		// see SetUp() above) -- just avoids wastefully running the mender-artifact script below.
		if (!HasMenderArtifact()) {
			return;
		}

		mender::common::log::SetLevel(mender::common::log::LogLevel::Warning);

		string script = R"(#! /bin/sh
	set -e

    DIRNAME=)" + tmpdir.Path()
						+ R"(
		# Artifact with payload file with .gz/.xz/.zst suffix replaced by a malicious one
		create_artifact_file_replaced() {
			NAME=$1
			COMPRESSION=$2
			case "$COMPRESSION" in
				gzip)
					COMPRESSION_EXTENSION="gz"
					COMPRESSION_FLAG="--gzip"
					;;
				xz)
					COMPRESSION_EXTENSION="xz"
					COMPRESSION_FLAG="--xz"
					;;
				zst)
					COMPRESSION_EXTENSION="zst"
					COMPRESSION_FLAG="--zstd"
					;;
			esac

			mkdir ${DIRNAME}/${NAME}
			cd ${DIRNAME}
			echo "/root/" > dest_dir
			echo "test.tar.${COMPRESSION_EXTENSION}" > filename
			echo "777" > permissions
			echo "legal file content" > legal_file
			echo "malicious file content" > malicious_file
			tar -cf test.tar.${COMPRESSION_EXTENSION} ${COMPRESSION_FLAG} legal_file
			mender-artifact write module-image --compatible-types test-device -T single-file -o test-artifact-${NAME}.mender -n ${NAME} \
			-f dest_dir -f filename -f permissions -f test.tar.${COMPRESSION_EXTENSION}
			tar -xf  ${DIRNAME}/test-artifact-${NAME}.mender -C  ${DIRNAME}/${NAME}/
			cd ${DIRNAME}/${NAME}/data
			tar -cf test.tar.${COMPRESSION_EXTENSION} ${COMPRESSION_FLAG} ../../malicious_file
			tar -czf 0000.tar.gz test.tar.${COMPRESSION_EXTENSION}
			cd ../
			tar -cf test-artifact-${NAME}.mender version manifest header.tar.gz data/0000.tar.gz
			mv test-artifact-${NAME}.mender ${DIRNAME}
			cd ${DIRNAME}
		}

		# Artifact with two files in payload but different extensions, e.g. test.tar + test.tar.gz
		create_artifact_two_files_different_extensions() {
			NAME=$1
			COMPRESSION1=$2
			COMPRESSION2=$3
			case "$COMPRESSION1" in
				gzip)
					COMPRESSION1_EXTENSION=".gz"
					COMPRESSION1_FLAG="--gzip"
					;;
				xz)
					COMPRESSION1_EXTENSION=".xz"
					COMPRESSION1_FLAG="--xz"
					;;
				zst)
					COMPRESSION1_EXTENSION=".zst"
					COMPRESSION1_FLAG="--zstd"
					;;
				none)
					COMPRESSION1_EXTENSION=""
					COMPRESSION1_FLAG=""
			esac

			case "$COMPRESSION2" in
				gzip)
					COMPRESSION2_EXTENSION=".gz"
					COMPRESSION2_FLAG="--gzip"
					;;
				xz)
					COMPRESSION2_EXTENSION=".xz"
					COMPRESSION2_FLAG="--xz"
					;;
				zst)
					COMPRESSION2_EXTENSION=".zst"
					COMPRESSION2_FLAG="--zstd"
					;;
				none)
					COMPRESSION2_EXTENSION=""
					COMPRESSION2_FLAG=""
			esac

			mkdir ${DIRNAME}/${NAME}
			cd ${DIRNAME}
			echo "/root/" > dest_dir
			echo "test.tar${COMPRESSION1_EXTENSION}" > filename
			echo "777" > permissions
			echo "legal file content" > legal_file
			echo "malicious file content" > malicious_file
			tar -cf test.tar${COMPRESSION1_EXTENSION} ${COMPRESSION1_FLAG} legal_file
			tar -cf test.tar${COMPRESSION2_EXTENSION} ${COMPRESSION2_FLAG} legal_file
			mender-artifact write module-image --compatible-types qemux86-64 -T single-file -o test-artifact-${NAME}.mender -n ${NAME} \
			-f dest_dir -f filename -f permissions -f test.tar${COMPRESSION1_EXTENSION} -f test.tar${COMPRESSION2_EXTENSION}
			cd ${DIRNAME}
		}

		"$@"
		exit 0
		)";

		const string script_fname = tmpdir.Path() + "/test-script-malicious-artifacts.sh";

		ofstream os(script_fname.c_str(), ios::out);
		os << script;
		os.close();

		int ret = chmod(script_fname.c_str(), S_IRUSR | S_IWUSR | S_IXUSR);
		ASSERT_EQ(ret, 0);


		processes::Process proc({script_fname});
		auto ex_line_data = proc.GenerateLineData();
		ASSERT_TRUE(ex_line_data);
		EXPECT_EQ(proc.GetExitStatus(), 0) << "error message: " + ex_line_data.error().message;
	}

public:
	UpdateModuleAliasingAndMaliciousArtifactsTests() {
		// GTEST_SKIP() cannot be used in a constructor (it would return a value from it), so we
		// just avoid doing any artifact-dependent work here when mender-artifact is unavailable;
		// SetUp(), which runs right after this constructor, is what actually skips the test.
		if (!HasMenderArtifact()) {
			return;
		}

		// ASSERT doesn't work well inside constructors because of some peculiar return
		// semantics, so wrap it in a lambda.
		[&]() {
			auto param = GetParam();
			createArtifact(
				param.artifact_create_function, param.name, param.compression1, param.compression2);
			auto artifact_file =
				path::Join(tmpdir.Path(), "test-artifact-" + param.name + ".mender");

			// From here on out - usual setup, exactly as in UpdateModuleTestWithDefaultArtifact
			is = make_unique<ifstream>(artifact_file);
			ASSERT_TRUE(is->good());
			artifact_reader = make_unique<io::StreamReader>(*is);

			ctx = make_unique<context::MenderContext>(config);

			auto maybe_parsed = mender::artifact::parser::Parse(*artifact_reader);
			ASSERT_TRUE(maybe_parsed) << maybe_parsed.error();
			artifact = make_unique<mender::artifact::Artifact>(maybe_parsed.value());

			auto maybe_payload = artifact->Next();
			ASSERT_TRUE(maybe_payload) << maybe_payload.error();
			payload = make_unique<mender::artifact::Payload>(maybe_payload.value());

			auto maybe_payload_meta_data = mender::artifact::View(*artifact, 0);
			ASSERT_TRUE(maybe_payload_meta_data) << maybe_payload_meta_data.error();
			payload_meta_data =
				make_unique<mender::artifact::PayloadHeaderView>(maybe_payload_meta_data.value());

			auto exp_update_module =
				update_module::UpdateModule::Create(*ctx, payload_meta_data->header.payload_type);
			ASSERT_TRUE(exp_update_module.has_value()) << exp_update_module.error();
			update_module = std::move(exp_update_module.value());
		}();
	}

	static string GetTestName(
		const ::testing::TestParamInfo<AliasingAndMaliciousArtifactTestParams> &info) {
		string name = info.param.name;
		replace(name.begin(), name.end(), ' ', '_');
		return name;
	}

	void createArtifact(
		string artifact_type, string name, string compression1, string compression2) {
		auto cmd = string(
			tmpdir.Path() + "/test-script-malicious-artifacts.sh " + artifact_type + " " + name
			+ " " + compression1 + " " + compression2);
		ASSERT_EQ(system(cmd.c_str()), 0);
	}

	static TemporaryDirectory tmpdir;
	unique_ptr<ifstream> is;
	unique_ptr<io::StreamReader> artifact_reader;
	conf::MenderConfig config;
	unique_ptr<context::MenderContext> ctx;
	unique_ptr<mender::artifact::Artifact> artifact;
	unique_ptr<mender::artifact::Payload> payload;
	unique_ptr<mender::artifact::PayloadHeaderView> payload_meta_data;
	unique_ptr<update_module::UpdateModule> update_module;
	vector<string> files;
};

TemporaryDirectory UpdateModuleAliasingAndMaliciousArtifactsTests::tmpdir;

// Just an empty class to differntiate between separate test suites
class UpdateModuleMaliciousArtifactsTests :
	public UpdateModuleAliasingAndMaliciousArtifactsTests {};

INSTANTIATE_TEST_SUITE_P(
	,
	UpdateModuleMaliciousArtifactsTests,
	::testing::Values(
		AliasingAndMaliciousArtifactTestParams {
			"create_artifact_file_replaced", "gzFileReplaced", "gzip"},
		AliasingAndMaliciousArtifactTestParams {
			"create_artifact_file_replaced", "xzFileReplaced", "xz"},
		AliasingAndMaliciousArtifactTestParams {
			"create_artifact_file_replaced", "zstFileReplaced", "zst"}),
	UpdateModuleAliasingAndMaliciousArtifactsTests::GetTestName);


TEST_P(UpdateModuleMaliciousArtifactsTests, FileWithCompressionReplaced) {
	// Prepare basic update module script that simply returns with success,
	// causing mender to download the payload to the usual work tree
	auto maybe_script = PrepareUpdateModuleScript(*update_module);
	ASSERT_TRUE(maybe_script) << maybe_script.error();
	auto script_path = maybe_script.value();
	{
		ofstream um_script(script_path);
		um_script << R"delim(#!/bin/bash
exit 0
)delim";
	}

	auto err = update_module->Download(*payload);

	// Ensure the files were not parsed and not downloaded.
	ASSERT_NE(err, error::NoError) << err.String();
	EXPECT_THAT(
		err.message,
		testing::HasSubstr(
			"The checksum of the read byte-stream does not match the expected checksum"));

	for (auto file : files) {
		EXPECT_FALSE(filesystem::exists(temp_dir_.Path() + "/work/files/" + file));
	}
}

// Just an empty class to differntiate between separate test suites
class UpdateModuleAliasingArtifactsTests : public UpdateModuleAliasingAndMaliciousArtifactsTests {};

INSTANTIATE_TEST_SUITE_P(
	,
	UpdateModuleAliasingArtifactsTests,
	::testing::Values(
		AliasingAndMaliciousArtifactTestParams {
			"create_artifact_two_files_different_extensions", "compressionGzNone", "gzip", "none"},
		AliasingAndMaliciousArtifactTestParams {
			"create_artifact_two_files_different_extensions", "compressionNoneGz", "none", "gzip"},
		AliasingAndMaliciousArtifactTestParams {
			"create_artifact_two_files_different_extensions", "compressionXzNone", "xz", "none"},
		AliasingAndMaliciousArtifactTestParams {
			"create_artifact_two_files_different_extensions", "compressionNoneXz", "none", "xz"},
		AliasingAndMaliciousArtifactTestParams {
			"create_artifact_two_files_different_extensions", "compressionZstNone", "zst", "none"},
		AliasingAndMaliciousArtifactTestParams {
			"create_artifact_two_files_different_extensions", "compressionNoneZst", "none", "zst"},
		AliasingAndMaliciousArtifactTestParams {
			"create_artifact_two_files_different_extensions", "compressionGzZst", "gzip", "zst"},
		AliasingAndMaliciousArtifactTestParams {
			"create_artifact_two_files_different_extensions", "compressionGzXz", "gzip", "xz"},
		AliasingAndMaliciousArtifactTestParams {
			"create_artifact_two_files_different_extensions", "compressionXzGz", "xz", "gzip"},
		AliasingAndMaliciousArtifactTestParams {
			"create_artifact_two_files_different_extensions", "compressionXzZst", "xz", "zst"},
		AliasingAndMaliciousArtifactTestParams {
			"create_artifact_two_files_different_extensions", "compressionZstGz", "zst", "gzip"},
		AliasingAndMaliciousArtifactTestParams {
			"create_artifact_two_files_different_extensions", "compressionZstXz", "zst", "xz"}),
	UpdateModuleAliasingAndMaliciousArtifactsTests::GetTestName);


TEST_P(UpdateModuleAliasingArtifactsTests, TwoFilesSameNameDifferentCompression) {
	// Prepare basic update module script that simply returns with success,
	// causing mender to download the payload to the usual work tree
	auto maybe_script = PrepareUpdateModuleScript(*update_module);
	ASSERT_TRUE(maybe_script) << maybe_script.error();
	auto script_path = maybe_script.value();
	{
		ofstream um_script(script_path);
		um_script << R"delim(#!/bin/bash
exit 0
)delim";
	}

	auto err = update_module->Download(*payload);

	// Ensure the files were parsed correclty and then downloaded.
	ASSERT_EQ(err, error::NoError) << err.String();
	for (auto file : files) {
		EXPECT_TRUE(filesystem::exists(temp_dir_.Path() + "/work/files/" + file));
	}
}


struct FileNotInManifestTestParams {
	vector<bool> files;
	std::string name;
};

class UpdateModuleFileNotInManifestTests :
	public UpdateModuleTests,
	public MenderArtifactTest,
	public ::testing::WithParamInterface<FileNotInManifestTestParams> {
public:
	void SetUp() override {
		UpdateModuleTests::SetUp();
		MenderArtifactTest::SetUp();
	}

	class UpdateModuleTestWithArtifactContainingPayloadFileNotInManifest {
	public:
		UpdateModuleTestWithArtifactContainingPayloadFileNotInManifest(
			UpdateModuleFileNotInManifestTests &tests,
			size_t kb,
			size_t number_of_files,
			std::vector<bool> file_in_manifest) {
			// ASSERT doesn't work well inside constructors because of some peculiar return
			// semantics, so wrap it in a lambda.
			[&]() {
				auto maybe_artifact = tests.PrepareNumberedPayloadArtifact(kb, number_of_files);
				ASSERT_TRUE(maybe_artifact) << maybe_artifact.error();
				auto artifact_file = maybe_artifact.value();

				// Remove files from manifest defined by file_in_manifest vector
				std::filesystem::current_path(tests.temp_dir_.Path());
				int result = std::system(("tar -xf " + artifact_file).c_str());
				ASSERT_EQ(result, 0) << "Setup failed: Could not extract default artifact.";

				for (std::vector<bool>::size_type i = 0; i < file_in_manifest.size(); i++) {
					if (!file_in_manifest[i]) {
						result = std::system(
							("grep -v 'rootfs" + std::to_string(i)
							 + "' manifest > filtered_manifest && mv filtered_manifest manifest")
								.c_str());
						ASSERT_EQ(result, 0)
							<< "Setup failed: Could not remove file from manifest.";
					}
				}

				result = std::system(("tar -cf " + artifact_file
									  + " version manifest header.tar.gz data/0000.tar.gz")
										 .c_str());
				ASSERT_EQ(result, 0) << "Setup failed: Could not recompress modified artifact.";

				// From here on out - usual setup, exactly as in UpdateModuleTestWithDefaultArtifact
				is = make_unique<ifstream>(artifact_file);
				ASSERT_TRUE(is->good());
				artifact_reader = make_unique<io::StreamReader>(*is);

				ctx = make_unique<context::MenderContext>(config);

				auto maybe_parsed = mender::artifact::parser::Parse(*artifact_reader);
				ASSERT_TRUE(maybe_parsed) << maybe_parsed.error();
				artifact = make_unique<mender::artifact::Artifact>(maybe_parsed.value());

				auto maybe_payload = artifact->Next();
				ASSERT_TRUE(maybe_payload) << maybe_payload.error();
				payload = make_unique<mender::artifact::Payload>(maybe_payload.value());

				auto maybe_payload_meta_data = mender::artifact::View(*artifact, 0);
				ASSERT_TRUE(maybe_payload_meta_data) << maybe_payload_meta_data.error();
				payload_meta_data = make_unique<mender::artifact::PayloadHeaderView>(
					maybe_payload_meta_data.value());

				auto exp_update_module = update_module::UpdateModule::Create(
					*ctx, payload_meta_data->header.payload_type);
				ASSERT_TRUE(exp_update_module.has_value()) << exp_update_module.error();
				update_module = std::move(exp_update_module.value());
			}();
		}

		unique_ptr<ifstream> is;
		unique_ptr<io::StreamReader> artifact_reader;
		conf::MenderConfig config;
		unique_ptr<context::MenderContext> ctx;
		unique_ptr<mender::artifact::Artifact> artifact;
		unique_ptr<mender::artifact::Payload> payload;
		unique_ptr<mender::artifact::PayloadHeaderView> payload_meta_data;
		unique_ptr<update_module::UpdateModule> update_module;
	};

	expected::ExpectedString PrepareNumberedPayloadArtifact(
		size_t kb = 1, size_t number_of_files = 1) {
		auto rootfs = path::Join(temp_dir_.Path(), "rootfs");
		{
			processes::Process proc(
				{"dd", "if=/dev/urandom", "of=" + rootfs + "0", "bs=1K", "count=" + to_string(kb)});
			auto err = proc.Run();
			if (err != error::NoError) {
				return expected::unexpected(err);
			}
		}

		auto file = path::Join(temp_dir_.Path(), "artifact.mender");
		vector<string> args {
			"mender-artifact",
			"write",
			"module-image",
			"-T",
			"rootfs-image-v2",
			"-o",
			file,
			"-n",
			"test",
			"-t",
			"test",
			"-f",
			rootfs + "0"};
		for (size_t index = 1; index < number_of_files; index++) {
			auto extra_rootfs = rootfs + to_string(index);
			processes::Process proc({"cp", rootfs + "0", extra_rootfs});
			auto err = proc.Run();
			if (err != error::NoError) {
				return expected::unexpected(err);
			}

			args.push_back("-f");
			args.push_back(extra_rootfs);
		}
		{
			processes::Process proc(args);
			auto err = proc.Run();
			if (err != error::NoError) {
				return expected::unexpected(err);
			}
		}

		{
			processes::Process proc({"mender-artifact", "read", file});
			auto err = proc.Run();
			if (err != error::NoError) {
				return expected::unexpected(err);
			}
		}
		return file;
	}


	static std::string GetTestName(
		const ::testing::TestParamInfo<FileNotInManifestTestParams> &info) {
		std::string name = info.param.name;
		std::replace(name.begin(), name.end(), ' ', '_');
		return name;
	}
};

INSTANTIATE_TEST_SUITE_P(
	Files,
	UpdateModuleFileNotInManifestTests,
	::testing::Values(
		FileNotInManifestTestParams {std::vector<bool>({false, true}), "FirstFile"},
		FileNotInManifestTestParams {std::vector<bool>({true, false}), "LastFile"},
		FileNotInManifestTestParams {std::vector<bool>({true, false, true}), "MiddleFile"}),
	UpdateModuleFileNotInManifestTests::GetTestName);

TEST_P(UpdateModuleFileNotInManifestTests, Test) {
	auto param = GetParam();
	auto num_of_files = param.files.size();
	UpdateModuleTestWithArtifactContainingPayloadFileNotInManifest art(
		*this, 1, num_of_files, param.files);

	auto maybe_script = PrepareUpdateModuleScript(*art.update_module);
	ASSERT_TRUE(maybe_script) << maybe_script.error();

	// Simply return from Update Module, causing mender to download the payload
	// to the usual work tree
	auto script_path = maybe_script.value();
	{
		ofstream um_script(script_path);
		um_script << R"delim(#!/bin/bash
exit 0
)delim";
	}

	auto err = art.update_module->Download(*art.payload);

	ASSERT_NE(err, error::NoError) << err.String();
	EXPECT_EQ(
		err.code,
		std::error_condition(
			mender::artifact::parser_error::Code::ParseError,
			mender::artifact::parser_error::ErrorCategory))
		<< err.String();

	bool fileNotInManifestEncountered = false;
	for (std::size_t i = 0; i < num_of_files; i++) {
		// If we already encountered a file that was not in the manifest, the rest of the files
		// in the manifest should not be parsed (and thus copied to work dir) at all.
		if (fileNotInManifestEncountered) {
			EXPECT_FALSE(
				std::filesystem::exists(
					temp_dir_.Path() + "/work/files/rootfs" + std::to_string(i)));
			continue;
		}

		switch (param.files[i]) {
		case true:
			EXPECT_TRUE(
				std::filesystem::exists(
					temp_dir_.Path() + "/work/files/rootfs" + std::to_string(i)));
			break;
		case false:
			EXPECT_FALSE(
				std::filesystem::exists(
					temp_dir_.Path() + "/work/files/rootfs" + std::to_string(i)));
			fileNotInManifestEncountered = true;
			break;
		}
	}
}
