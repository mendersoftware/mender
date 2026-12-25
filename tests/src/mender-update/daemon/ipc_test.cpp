// Copyright 2026 Northern.tech AS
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

#include <mender-update/daemon/ipc.hpp>

#include <string>
#include <thread>

#include <gtest/gtest.h>

#include <common/error.hpp>
#include <common/platform/varlink.hpp>
#include <common/testing.hpp>

using namespace std;

namespace error = mender::common::error;
namespace ipc = mender::update::daemon::ipc;
namespace mtesting = mender::common::testing;
namespace varlink = mender::common::varlink;

class IpcServerTest : public testing::Test {
protected:
	void Call(const string &method) {
		varlink::ExpectedReply reply;
		thread client([&]() {
			reply = varlink::Call(socket_path, method, chrono::seconds {3});
			loop.Post([this]() { loop.Stop(); });
		});
		loop.Run();
		client.join();

		ASSERT_TRUE(reply) << reply.error();
		EXPECT_EQ(reply.value().error_name, "");
	}

	mtesting::TestEventLoop loop;
	mtesting::TemporaryDirectory tmpdir;
	string socket_path {tmpdir.Path() + "/update.sock"};
	int update_checks {0};
	int inventory_updates {0};
	ipc::Server server {loop, [this]() { update_checks++; }, [this]() { inventory_updates++; }};
};

TEST_F(IpcServerTest, CheckUpdate) {
	ASSERT_EQ(server.Listen(socket_path), error::NoError);

	Call(ipc::kCheckUpdateMethod);

	EXPECT_EQ(update_checks, 1);
	EXPECT_EQ(inventory_updates, 0);
}

TEST_F(IpcServerTest, SendInventory) {
	ASSERT_EQ(server.Listen(socket_path), error::NoError);

	Call(ipc::kSendInventoryMethod);

	EXPECT_EQ(update_checks, 0);
	EXPECT_EQ(inventory_updates, 1);
}
