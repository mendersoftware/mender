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

#include <common/http.hpp>

#include <chrono>
#include <cstdlib>
#include <thread>

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <common/events.hpp>
#include <common/events_io.hpp>
#include <common/http_test_helpers.hpp>
#include <common/testing.hpp>
#include <common/processes.hpp>

#include <mender-version.h>

using namespace std;

namespace error = mender::common::error;
namespace events = mender::common::events;
namespace expected = mender::common::expected;
namespace http = mender::common::http;
namespace io = mender::common::io;
namespace mlog = mender::common::log;
namespace processes = mender::common::processes;
namespace mendertesting = mender::common::testing;

#define TEST_PORT "8001"

using TestEventLoop = mender::common::testing::TestEventLoop;

namespace mender {
namespace common {
namespace http {
class TestInspector {
public:
	static unordered_set<Server::StreamPtr> &GetStreams(Server &server) {
		return server.streams_;
	}
};

class TestServer : public Server {
public:
	TestServer(const ServerConfig &server, events::EventLoop &event_loop) :
		Server(server, event_loop),
		event_loop_(event_loop) {
	}

	~TestServer() {
		// Check that no streams exist when we are destroyed. Streams can be a leak which is
		// hidden from the address sanitizer and valgrind, because it will actually be
		// cleaned up as part of the server destruction. However, the list should already be
		// empty before we get here, otherwise it's a sign that streams are
		// accumulating. The size should always be one, the listening socket.

		if (TestInspector::GetStreams(*this).size() != 0) {
			// Give the server a little bit of time to clean up its own internal
			// connections. Due to the `Post` inside `RemoveStream`, connections may not
			// be removed right away.
			//
			// Starting the event loop in a destructor is a bit evil, but it's only for
			// test scenarios. The problem will not occur in production because the loop
			// is continously running there.
			events::Timer timer(event_loop_);
			timer.AsyncWait(
				chrono::milliseconds(100), [this](error::Error) { event_loop_.Stop(); });
			event_loop_.Run();
		}

		EXPECT_EQ(TestInspector::GetStreams(*this).size(), 1);
	}

private:
	events::EventLoop &event_loop_;
};
} // namespace http
} // namespace common
} // namespace mender

TEST(URLTest, URLEncodeDecode) {
	auto ret = http::URLEncode("all-supported_so~no~change.expected");
	EXPECT_EQ(ret, "all-supported_so~no~change.expected");
	auto ex_dec = http::URLDecode(ret);
	ASSERT_TRUE(ex_dec);
	EXPECT_EQ(ex_dec.value(), "all-supported_so~no~change.expected");

	ret = http::URLEncode("spaces are bad");
	EXPECT_EQ(ret, "spaces%20are%20bad");
	ex_dec = http::URLDecode(ret);
	ASSERT_TRUE(ex_dec);
	EXPECT_EQ(ex_dec.value(), "spaces are bad");

	ret = http::URLEncode("so/are/slashes");
	EXPECT_EQ(ret, "so%2Fare%2Fslashes");
	ex_dec = http::URLDecode(ret);
	ASSERT_TRUE(ex_dec);
	EXPECT_EQ(ex_dec.value(), "so/are/slashes");

	ex_dec = http::URLDecode("notrailing%");
	ASSERT_FALSE(ex_dec);

	ex_dec = http::URLDecode("notrailingshortcode%2");
	ASSERT_FALSE(ex_dec);

	ex_dec = http::URLDecode("noshortcode%2somewhere");
	ASSERT_FALSE(ex_dec);

	ex_dec = http::URLDecode("no%alone");
	ASSERT_FALSE(ex_dec);

	ex_dec = http::URLDecode("no%00controlchar");
	ASSERT_FALSE(ex_dec);
}

TEST(URLTest, BreakDownUrl) {
	{
		http::BrokenDownUrl url;
		auto err = http::BreakDownUrl("https://easy.example.com/trivial", url);
		EXPECT_EQ(err, error::NoError);
		EXPECT_EQ(url.protocol, "https");
		EXPECT_EQ(url.host, "easy.example.com");
		EXPECT_EQ(url.path, "/trivial");
	}

	{
		http::BrokenDownUrl url;
		auto err = http::BreakDownUrl("https://cfengine.example.com:5308/trivial", url);
		EXPECT_EQ(err, error::NoError);
		EXPECT_EQ(url.protocol, "https");
		EXPECT_EQ(url.host, "cfengine.example.com");
		EXPECT_EQ(url.path, "/trivial");
		EXPECT_EQ(url.port, 5308);
	}

	{
		http::BrokenDownUrl url;
		auto err = http::BreakDownUrl("https://admin:admin@cfengine.example.com:5308/trivial", url);
		ASSERT_NE(err, error::NoError);
		EXPECT_THAT(err.String(), testing::HasSubstr("Username and password is not supported"));
	}

	{
		http::BrokenDownUrl url;
		auto err = http::BreakDownUrl(
			"https://admin:cfeadmin@cfengine.example.com:5308/trivial", url, true);
		EXPECT_EQ(err, error::NoError);
		EXPECT_EQ(url.protocol, "https");
		EXPECT_EQ(url.host, "cfengine.example.com");
		EXPECT_EQ(url.path, "/trivial");
		EXPECT_EQ(url.port, 5308);
		EXPECT_EQ(url.username, "admin");
		EXPECT_EQ(url.password, "cfeadmin");
	}

	{
		http::BrokenDownUrl url;
		auto err = http::BreakDownUrl("https://admin@cfengine.example.com:5308/trivial", url, true);
		EXPECT_EQ(err, error::NoError);
		EXPECT_EQ(url.protocol, "https");
		EXPECT_EQ(url.host, "cfengine.example.com");
		EXPECT_EQ(url.path, "/trivial");
		EXPECT_EQ(url.port, 5308);
		EXPECT_EQ(url.username, "admin");
		EXPECT_EQ(url.password, "");
	}

	{
		http::BrokenDownUrl url;
		auto err = http::BreakDownUrl(
			"https://admin:cfe@dmin@cfengine.example.com:5308/trivial", url, true);
		EXPECT_EQ(err, error::NoError);
		EXPECT_EQ(url.protocol, "https");
		EXPECT_EQ(url.host, "cfengine.example.com");
		EXPECT_EQ(url.path, "/trivial");
		EXPECT_EQ(url.port, 5308);
		EXPECT_EQ(url.username, "admin");
		EXPECT_EQ(url.password, "cfe@dmin");
	}

	{
		http::BrokenDownUrl url;
		auto err = http::BreakDownUrl(
			"https://admin@cfengine.com:cfe@dmin@cfengine.example.com:5308/trivial", url, true);
		EXPECT_EQ(err, error::NoError);
		EXPECT_EQ(url.protocol, "https");
		EXPECT_EQ(url.host, "cfengine.example.com");
		EXPECT_EQ(url.path, "/trivial");
		EXPECT_EQ(url.port, 5308);
		EXPECT_EQ(url.username, "admin@cfengine.com");
		EXPECT_EQ(url.password, "cfe@dmin");
	}
}

void TestBasicRequestAndResponse() {
	TestEventLoop loop;

	bool server_hit_header = false;
	bool server_hit_body = false;
	bool client_hit_header = false;
	bool client_hit_body = false;

	http::ServerConfig server_config;
	http::TestServer server(server_config, loop);
	auto err = server.AsyncServeUrl(
		"http://127.0.0.1:" TEST_PORT,
		[&server_hit_header](http::ExpectedIncomingRequestPtr exp_req) {
			ASSERT_TRUE(exp_req) << exp_req.error().String();
			server_hit_header = true;

			EXPECT_EQ(exp_req.value()->GetPath(), "/endpoint");
		},
		[&server_hit_body](http::ExpectedIncomingRequestPtr exp_req) {
			server_hit_body = true;
			ASSERT_TRUE(exp_req) << exp_req.error().String();

			auto result = exp_req.value()->MakeResponse();
			ASSERT_TRUE(result);
			auto resp = result.value();

			resp->SetStatusCodeAndMessage(200, "Success");
			resp->AsyncReply([](error::Error err) { ASSERT_EQ(error::NoError, err); });
		});
	ASSERT_EQ(error::NoError, err);

	http::ClientConfig client_config;
	http::Client client(client_config, loop);
	auto req = make_shared<http::OutgoingRequest>();
	req->SetMethod(http::Method::GET);
	req->SetAddress("http://127.0.0.1:" TEST_PORT "/endpoint");
	err = client.AsyncCall(
		req,
		[&client_hit_header](http::ExpectedIncomingResponsePtr exp_resp) {
			client_hit_header = true;
		},
		[&client_hit_body, &loop](http::ExpectedIncomingResponsePtr exp_resp) {
			client_hit_body = true;
			loop.Stop();
		});
	ASSERT_EQ(error::NoError, err);

	loop.Run();

	EXPECT_TRUE(server_hit_header);
	EXPECT_TRUE(server_hit_body);
	EXPECT_TRUE(client_hit_header);
	EXPECT_TRUE(client_hit_body);
}

TEST(HttpTest, TestBasicRequestAndResponse) {
	TestBasicRequestAndResponse();
}

TEST(HttpTest, TestBasicRequestAndResponseWithDebugLogs) {
	auto level = mlog::Level();
	mlog::SetLevel(mlog::LogLevel::Debug);

	// We don't actually test the output. This is mainly about getting some coverage and making
	// sure we don't have any crash bugs in there.

	TestBasicRequestAndResponse();

	mlog::SetLevel(level);
}

TEST(HttpTest, TestMissingResponse) {
	TestEventLoop loop;

	bool server_hit_header = false;
	bool server_hit_body = false;
	bool client_hit_header = false;

	http::ServerConfig server_config;
	http::TestServer server(server_config, loop);
	server.AsyncServeUrl(
		"http://127.0.0.1:" TEST_PORT,
		[&server_hit_header, &server](http::ExpectedIncomingRequestPtr exp_req) {
			server_hit_header = true;

			// Should be two streams now, one active, and one listening.
			EXPECT_EQ(http::TestInspector::GetStreams(server).size(), 2);
		},
		[&server_hit_body, &server](http::ExpectedIncomingRequestPtr exp_req) {
			server_hit_body = true;
			ASSERT_TRUE(exp_req) << exp_req.error().String();

			// Should be two streams now, one active, and one listening.
			EXPECT_EQ(http::TestInspector::GetStreams(server).size(), 2);

			// Don't make a response.
		});

	http::ClientConfig client_config;
	http::Client client(client_config, loop);
	auto req = make_shared<http::OutgoingRequest>();
	req->SetMethod(http::Method::GET);
	req->SetAddress("http://127.0.0.1:" TEST_PORT);
	client.AsyncCall(
		req,
		[&client_hit_header, &loop, &server](http::ExpectedIncomingResponsePtr exp_resp) {
			client_hit_header = true;
			loop.Stop();

			// Should get error here.
			ASSERT_FALSE(exp_resp);

			// Due to error, there should be exactly one stream, the listening one.
			EXPECT_EQ(http::TestInspector::GetStreams(server).size(), 1);
		},
		[](http::ExpectedIncomingResponsePtr exp_resp) {
			// Should never get here.
			FAIL();
		});

	loop.Run();

	EXPECT_TRUE(server_hit_header);
	EXPECT_TRUE(server_hit_body);
	EXPECT_TRUE(client_hit_header);

	// After the above, there should be exactly one stream, the listening one.
	EXPECT_EQ(http::TestInspector::GetStreams(server).size(), 1);
}

TEST(HttpTest, TestStalledResponseTimesOut) {
	// A server which holds the connection open without answering, unlike one which drops it (see
	// `TestMissingResponse`). Nothing else imposes a deadline, so the read used to stay
	// outstanding forever.
	TestEventLoop loop;

	// Keeping the response alive is what stops the server tearing the connection down.
	http::OutgoingResponsePtr stalled_resp;

	http::ServerConfig server_config;
	http::Server server(server_config, loop);
	auto err = server.AsyncServeUrl(
		"http://127.0.0.1:" TEST_PORT,
		[](http::ExpectedIncomingRequestPtr exp_req) {
			ASSERT_TRUE(exp_req) << exp_req.error().String();
		},
		[&stalled_resp](http::ExpectedIncomingRequestPtr exp_req) {
			ASSERT_TRUE(exp_req) << exp_req.error().String();

			auto exp_resp = exp_req.value()->MakeResponse();
			ASSERT_TRUE(exp_resp) << exp_resp.error().String();

			// Deliberately never reply.
			stalled_resp = exp_resp.value();
		});
	ASSERT_EQ(err, error::NoError);

	http::ClientConfig client_config;
	client_config.stream_timeout_seconds = 1;
	http::Client client(client_config, loop);

	auto req = make_shared<http::OutgoingRequest>();
	req->SetMethod(http::Method::GET);
	req->SetAddress("http://127.0.0.1:" TEST_PORT);

	bool header_handler_called = false;
	auto start = chrono::steady_clock::now();
	chrono::milliseconds elapsed {0};

	err = client.AsyncCall(
		req,
		[&loop, &header_handler_called, &start, &elapsed](
			http::ExpectedIncomingResponsePtr exp_resp) {
			header_handler_called = true;
			elapsed =
				chrono::duration_cast<chrono::milliseconds>(chrono::steady_clock::now() - start);

			EXPECT_FALSE(exp_resp) << "Expected the stalled request to fail, but got a response";

			loop.Stop();
		},
		[](http::ExpectedIncomingResponsePtr exp_resp) {
			FAIL() << "Should never receive a body";
		});
	ASSERT_EQ(err, error::NoError);

	// Without the timeout the request never completes and `TestEventLoop` aborts the test.
	loop.Run();

	EXPECT_TRUE(header_handler_called);

	// Guards against the connection having failed for some other reason instead.
	EXPECT_GE(elapsed, chrono::milliseconds(900)) << "Failed too early to be the stream timeout";
}

namespace {
namespace asio = boost::asio;
using tcp = asio::ip::tcp;

class IoContextAccess : public events::EventLoopObject {
public:
	static asio::io_context &Get(events::EventLoop &loop) {
		return GetAsioIoContext(loop);
	}
};

tcp::endpoint Endpoint(const string &address, unsigned short port) {
	return tcp::endpoint(asio::ip::make_address(address), port);
}

// An address which silently drops connection attempts, like IPv6 behind a router without IPv6
// upstream. Linux drops SYNs to a listener whose accept queue is full, so connecting to it stalls
// while the SYN is retransmitted. `Release()` makes room for one connection, which a still
// pending attempt takes at its next SYN retransmission, one second after the first SYN.
class StalledListener {
public:
	StalledListener(asio::io_context &io_context) :
		acceptor_ {io_context},
		filler_ {io_context} {
		acceptor_.open(tcp::v4());
		acceptor_.bind(Endpoint("127.0.0.1", 0));
		acceptor_.listen(0);
		filler_.connect(acceptor_.local_endpoint());
	}

	tcp::endpoint GetEndpoint() const {
		return acceptor_.local_endpoint();
	}

	// Whether attempts really stall; this depends on the platform.
	bool Stalls() const {
		asio::io_context probe_context;
		tcp::socket probe(probe_context);
		bool completed = false;
		probe.async_connect(
			GetEndpoint(), [&completed](const boost::system::error_code &) { completed = true; });
		probe_context.run_for(chrono::milliseconds(200));
		return !completed;
	}

	void Release() {
		accepted_.push_back(acceptor_.accept());
	}

	tcp::socket Accept() {
		return acceptor_.accept();
	}

	// Pending attempts are refused at their next SYN retransmission.
	void Close() {
		acceptor_.close();
	}

	bool HasPendingConnection() {
		acceptor_.non_blocking(true);
		boost::system::error_code ec;
		auto socket = acceptor_.accept(ec);
		acceptor_.non_blocking(false);
		return !ec;
	}

private:
	tcp::acceptor acceptor_;
	tcp::socket filler_;
	vector<tcp::socket> accepted_;
};

// Checks that attempts to `listeners` were closed: a pending attempt would get through at its
// next SYN retransmission. Call within half a second of the attempts starting, so the wait covers
// the first retransmission.
void ExpectAttemptsClosed(const vector<StalledListener *> &listeners) {
	for (auto listener : listeners) {
		listener->Release();
	}
	this_thread::sleep_for(chrono::milliseconds(1500));
	for (auto listener : listeners) {
		EXPECT_FALSE(listener->HasPendingConnection())
			<< "Attempt to " << listener->GetEndpoint() << " was not closed";
	}
}

void ExpectClosedByPeer(tcp::socket &socket) {
	socket.non_blocking(true);
	char byte;
	boost::system::error_code ec;
	socket.read_some(asio::buffer(&byte, 1), ec);
	EXPECT_EQ(ec, asio::error::eof) << ec.message();
}

void ExpectOpenAtPeer(tcp::socket &socket) {
	socket.non_blocking(true);
	char byte;
	boost::system::error_code ec;
	socket.read_some(asio::buffer(&byte, 1), ec);
	EXPECT_EQ(ec, asio::error::would_block) << ec.message();
}

shared_ptr<http::HappyEyeballsConnector> MakeConnector(
	asio::io_context &io_context,
	chrono::milliseconds attempt_delay,
	chrono::milliseconds connect_timeout = chrono::seconds(10)) {
	return make_shared<http::HappyEyeballsConnector>(
		io_context, attempt_delay, connect_timeout, mlog::Logger("http_test"));
}
} // namespace

TEST(HappyEyeballsTest, InterleaveAddressFamilies) {
	EXPECT_EQ(http::InterleaveAddressFamilies({}), vector<tcp::endpoint> {});

	EXPECT_EQ(
		http::InterleaveAddressFamilies({
			Endpoint("2001:db8::1", 443),
			Endpoint("2001:db8::2", 443),
			Endpoint("2001:db8::3", 443),
			Endpoint("192.0.2.1", 443),
			Endpoint("192.0.2.2", 443),
		}),
		(vector<tcp::endpoint> {
			Endpoint("2001:db8::1", 443),
			Endpoint("192.0.2.1", 443),
			Endpoint("2001:db8::2", 443),
			Endpoint("192.0.2.2", 443),
			Endpoint("2001:db8::3", 443),
		}));

	// The family of the resolver's first answer goes first.
	EXPECT_EQ(
		http::InterleaveAddressFamilies({
			Endpoint("192.0.2.1", 443),
			Endpoint("192.0.2.2", 443),
			Endpoint("2001:db8::1", 443),
		}),
		(vector<tcp::endpoint> {
			Endpoint("192.0.2.1", 443),
			Endpoint("2001:db8::1", 443),
			Endpoint("192.0.2.2", 443),
		}));

	EXPECT_EQ(
		http::InterleaveAddressFamilies({
			Endpoint("192.0.2.1", 443),
			Endpoint("192.0.2.2", 443),
		}),
		(vector<tcp::endpoint> {
			Endpoint("192.0.2.1", 443),
			Endpoint("192.0.2.2", 443),
		}));
}

TEST(HappyEyeballsTest, NoAddresses) {
	TestEventLoop loop;
	auto &io_context = IoContextAccess::Get(loop);

	auto connector = MakeConnector(io_context, chrono::milliseconds(100));

	int completions = 0;
	connector->AsyncConnect(
		{}, [&](const error_code &ec, tcp::socket &socket, const tcp::endpoint &endpoint) {
			completions++;
			EXPECT_TRUE(ec == errc::host_unreachable) << ec.message();
			EXPECT_FALSE(socket.is_open());
			loop.Stop();
		});

	loop.Run();

	EXPECT_EQ(completions, 1);
}

TEST(HappyEyeballsTest, LateFailureStartsNextAttemptImmediately) {
	TestEventLoop loop;
	auto &io_context = IoContextAccess::Get(loop);

	StalledListener stalled(io_context);
	if (!stalled.Stalls()) {
		GTEST_SKIP() << "Cannot simulate a stalled connection attempt on this platform";
	}
	tcp::acceptor listening(io_context, Endpoint("127.0.0.1", 0));

	auto connector = MakeConnector(io_context, chrono::seconds(2));

	int completions = 0;
	chrono::steady_clock::duration elapsed {};
	const auto start = chrono::steady_clock::now();
	connector->AsyncConnect(
		{stalled.GetEndpoint(), listening.local_endpoint()},
		[&](const error_code &ec, tcp::socket &socket, const tcp::endpoint &endpoint) {
			completions++;
			elapsed = chrono::steady_clock::now() - start;
			EXPECT_FALSE(ec) << ec.message();
			EXPECT_EQ(endpoint, listening.local_endpoint());
			loop.Stop();
		});

	// The first attempt is refused at its SYN retransmission, about one second in.
	asio::steady_timer close_timer(io_context, chrono::milliseconds(100));
	close_timer.async_wait([&stalled](const error_code &) { stalled.Close(); });

	loop.Run();

	EXPECT_EQ(completions, 1);
	// Started by the failure, not by the two second attempt delay.
	EXPECT_GE(elapsed, chrono::milliseconds(900));
	EXPECT_LT(elapsed, chrono::milliseconds(1900));
}

TEST(HappyEyeballsTest, FallsBackWhenFirstAttemptStalls) {
	TestEventLoop loop;
	auto &io_context = IoContextAccess::Get(loop);

	StalledListener stalled(io_context);
	if (!stalled.Stalls()) {
		GTEST_SKIP() << "Cannot simulate a stalled connection attempt on this platform";
	}
	tcp::acceptor listening(io_context, Endpoint("127.0.0.1", 0));

	auto connector = MakeConnector(io_context, chrono::milliseconds(100));

	int completions = 0;
	chrono::steady_clock::duration elapsed {};
	const auto start = chrono::steady_clock::now();
	connector->AsyncConnect(
		{stalled.GetEndpoint(), listening.local_endpoint()},
		[&](const error_code &ec, tcp::socket &socket, const tcp::endpoint &endpoint) {
			completions++;
			elapsed = chrono::steady_clock::now() - start;
			EXPECT_FALSE(ec) << ec.message();
			EXPECT_EQ(endpoint, listening.local_endpoint());
			EXPECT_TRUE(socket.is_open());
			loop.Stop();
		});

	// Without the race this waits for the OS connect timeout, and `TestEventLoop` aborts.
	loop.Run();

	EXPECT_EQ(completions, 1);
	// Started by the attempt delay, not by a failure of the first attempt.
	EXPECT_GE(elapsed, chrono::milliseconds(100));
	ExpectAttemptsClosed({&stalled});
}

TEST(HappyEyeballsTest, FirstAddressWinsWhenItConnects) {
	TestEventLoop loop;
	auto &io_context = IoContextAccess::Get(loop);

	tcp::acceptor listening(io_context, Endpoint("127.0.0.1", 0));
	StalledListener stalled(io_context);
	if (!stalled.Stalls()) {
		GTEST_SKIP() << "Cannot simulate a stalled connection attempt on this platform";
	}

	auto connector = MakeConnector(io_context, chrono::milliseconds(100));

	int completions = 0;
	connector->AsyncConnect(
		{listening.local_endpoint(), stalled.GetEndpoint()},
		[&](const error_code &ec, tcp::socket &socket, const tcp::endpoint &endpoint) {
			completions++;
			EXPECT_FALSE(ec) << ec.message();
			EXPECT_EQ(endpoint, listening.local_endpoint());
			loop.Stop();
		});

	loop.Run();

	EXPECT_EQ(completions, 1);
	// The second address was never tried.
	ExpectAttemptsClosed({&stalled});
}

TEST(HappyEyeballsTest, ReportsErrorWhenNoAddressConnects) {
	TestEventLoop loop;
	auto &io_context = IoContextAccess::Get(loop);

	// Bound but not listening, so connecting is refused.
	tcp::socket closed1(io_context, Endpoint("127.0.0.1", 0));
	tcp::socket closed2(io_context, Endpoint("127.0.0.1", 0));

	auto connector = MakeConnector(io_context, chrono::seconds(2));

	int completions = 0;
	chrono::steady_clock::duration elapsed {};
	const auto start = chrono::steady_clock::now();
	connector->AsyncConnect(
		{closed1.local_endpoint(), closed2.local_endpoint()},
		[&](const error_code &ec, tcp::socket &socket, const tcp::endpoint &endpoint) {
			completions++;
			elapsed = chrono::steady_clock::now() - start;
			EXPECT_TRUE(ec == errc::connection_refused) << ec.message();
			EXPECT_FALSE(socket.is_open());
			loop.Stop();
		});

	loop.Run();

	EXPECT_EQ(completions, 1);
	// A failure starts the next attempt without waiting out the delay, but no sooner than 10 ms
	// after the previous one started (RFC 8305, section 5).
	EXPECT_GE(elapsed, chrono::milliseconds(10));
	EXPECT_LT(elapsed, chrono::seconds(1));
}

TEST(HappyEyeballsTest, DeadlineClosesEveryStalledAttempt) {
	TestEventLoop loop;
	auto &io_context = IoContextAccess::Get(loop);

	StalledListener stalled1(io_context);
	StalledListener stalled2(io_context);
	if (!stalled1.Stalls()) {
		GTEST_SKIP() << "Cannot simulate a stalled connection attempt on this platform";
	}

	auto connector =
		MakeConnector(io_context, chrono::milliseconds(100), chrono::milliseconds(300));

	int completions = 0;
	chrono::steady_clock::duration elapsed {};
	const auto start = chrono::steady_clock::now();
	connector->AsyncConnect(
		{stalled1.GetEndpoint(), stalled2.GetEndpoint()},
		[&](const error_code &ec, tcp::socket &socket, const tcp::endpoint &endpoint) {
			completions++;
			elapsed = chrono::steady_clock::now() - start;
			EXPECT_TRUE(ec == errc::timed_out) << ec.message();
			EXPECT_FALSE(socket.is_open());
			loop.Stop();
		});

	loop.Run();

	EXPECT_EQ(completions, 1);
	EXPECT_GE(elapsed, chrono::milliseconds(300));
	EXPECT_LT(elapsed, chrono::seconds(1));
	ExpectAttemptsClosed({&stalled1, &stalled2});
}

TEST(HappyEyeballsTest, SimultaneousSuccessesCompleteOnce) {
	TestEventLoop loop;
	auto &io_context = IoContextAccess::Get(loop);

	StalledListener first(io_context);
	StalledListener second(io_context);
	if (!first.Stalls()) {
		GTEST_SKIP() << "Cannot simulate a stalled connection attempt on this platform";
	}

	auto connector = MakeConnector(io_context, chrono::milliseconds(100));

	int completions = 0;
	tcp::socket winner(io_context);
	tcp::endpoint winner_endpoint;
	connector->AsyncConnect(
		{first.GetEndpoint(), second.GetEndpoint()},
		[&](const error_code &ec, tcp::socket &socket, const tcp::endpoint &endpoint) {
			completions++;
			EXPECT_FALSE(ec) << ec.message();
			winner = std::move(socket);
			winner_endpoint = endpoint;
		});

	// Once both attempts are pending, let both through while the loop is blocked, so that both
	// completions are ready before either is handled.
	events::Timer release(loop);
	release.AsyncWait(chrono::milliseconds(300), [&](error::Error) {
		first.Release();
		second.Release();
		this_thread::sleep_for(chrono::milliseconds(1500));
	});
	events::Timer stop(loop);
	stop.AsyncWait(chrono::milliseconds(2000), [&](error::Error) { loop.Stop(); });

	loop.Run();

	EXPECT_EQ(completions, 1);
	ASSERT_TRUE(winner.is_open());
	auto &winning = winner_endpoint == first.GetEndpoint() ? first : second;
	auto &losing = winner_endpoint == first.GetEndpoint() ? second : first;
	auto winning_peer = winning.Accept();
	auto losing_peer = losing.Accept();
	ExpectOpenAtPeer(winning_peer);
	ExpectClosedByPeer(losing_peer);
}

TEST(HappyEyeballsTest, CancelAsAttemptSucceeds) {
	TestEventLoop loop;
	auto &io_context = IoContextAccess::Get(loop);

	tcp::acceptor listening(io_context, Endpoint("127.0.0.1", 0));

	auto connector = MakeConnector(io_context, chrono::milliseconds(100));
	connector->AsyncConnect(
		{listening.local_endpoint(), listening.local_endpoint()},
		[](const error_code &ec, tcp::socket &socket, const tcp::endpoint &endpoint) {
			FAIL() << "Handler called after Cancel()";
		});

	// The handshake completes in the kernel right away; cancel before that completion is handled.
	this_thread::sleep_for(chrono::milliseconds(50));
	connector->Cancel();
	connector.reset();

	events::Timer stop(loop);
	stop.AsyncWait(chrono::milliseconds(200), [&](error::Error) { loop.Stop(); });
	loop.Run();

	auto peer = listening.accept();
	ExpectClosedByPeer(peer);
}

TEST(HappyEyeballsTest, ClientDestroyedWithAttemptsPending) {
	TestEventLoop loop;
	auto &io_context = IoContextAccess::Get(loop);

	StalledListener stalled(io_context);
	if (!stalled.Stalls()) {
		GTEST_SKIP() << "Cannot simulate a stalled connection attempt on this platform";
	}

	http::ClientConfig client_config;
	unique_ptr<http::Client> client(new http::Client(client_config, loop));

	auto req = make_shared<http::OutgoingRequest>();
	req->SetMethod(http::Method::GET);
	req->SetAddress("http://127.0.0.1:" + to_string(stalled.GetEndpoint().port()) + "/");
	auto err = client->AsyncCall(
		req,
		[](http::ExpectedIncomingResponsePtr) { FAIL() << "Header handler called"; },
		[](http::ExpectedIncomingResponsePtr) { FAIL() << "Body handler called"; });
	ASSERT_EQ(err, error::NoError);

	events::Timer destroy(loop);
	destroy.AsyncWait(chrono::milliseconds(100), [&](error::Error) { client.reset(); });
	events::Timer stop(loop);
	stop.AsyncWait(chrono::milliseconds(300), [&](error::Error) { loop.Stop(); });
	loop.Run();

	ExpectAttemptsClosed({&stalled});
}

TEST(HappyEyeballsTest, ClientConnectTimeout) {
	TestEventLoop loop;
	auto &io_context = IoContextAccess::Get(loop);

	StalledListener stalled(io_context);
	if (!stalled.Stalls()) {
		GTEST_SKIP() << "Cannot simulate a stalled connection attempt on this platform";
	}

	http::ClientConfig client_config;
	client_config.connect_timeout_seconds = 1;
	http::Client client(client_config, loop);

	auto req = make_shared<http::OutgoingRequest>();
	req->SetMethod(http::Method::GET);
	req->SetAddress("http://127.0.0.1:" + to_string(stalled.GetEndpoint().port()) + "/");

	int completions = 0;
	chrono::steady_clock::duration elapsed {};
	const auto start = chrono::steady_clock::now();
	auto err = client.AsyncCall(
		req,
		[&](http::ExpectedIncomingResponsePtr exp_resp) {
			completions++;
			elapsed = chrono::steady_clock::now() - start;
			ASSERT_FALSE(exp_resp);
			EXPECT_EQ(exp_resp.error().code, make_error_condition(errc::timed_out))
				<< exp_resp.error().String();
			loop.Stop();
		},
		[](http::ExpectedIncomingResponsePtr) { FAIL() << "Body handler called"; });
	ASSERT_EQ(err, error::NoError);

	loop.Run();

	EXPECT_EQ(completions, 1);
	EXPECT_GE(elapsed, chrono::seconds(1));
	EXPECT_LT(elapsed, chrono::seconds(2));
}

TEST(HappyEyeballsTest, ClientRejectsNonPositiveConnectTimeout) {
	TestEventLoop loop;

	http::ClientConfig client_config;
	client_config.connect_timeout_seconds = 0;
	http::Client client(client_config, loop);

	auto req = make_shared<http::OutgoingRequest>();
	req->SetMethod(http::Method::GET);
	req->SetAddress("http://127.0.0.1:" TEST_PORT "/");
	auto err = client.AsyncCall(
		req,
		[](http::ExpectedIncomingResponsePtr) { FAIL() << "Header handler called"; },
		[](http::ExpectedIncomingResponsePtr) { FAIL() << "Body handler called"; });
	EXPECT_EQ(err.code, error::MakeError(error::ProgrammingError, "").code);
	EXPECT_THAT(err.String(), testing::HasSubstr("connect_timeout_seconds must be positive"));
}

// Needs a host name which resolves to a black-holed address first and to 127.0.0.1 after it, as
// on a network which announces IPv6 without routing it. `tests/dual-stack/blackhole-test.sh` sets
// this up in a container.
TEST(HappyEyeballsTest, BlackholedAddressFamilyEndToEnd) {
	const char *host = getenv("MENDER_TEST_BLACKHOLE_HOST");
	if (host == nullptr) {
		GTEST_SKIP() << "MENDER_TEST_BLACKHOLE_HOST is not set";
	}

	TestEventLoop loop(chrono::seconds(60));

	http::ServerConfig server_config;
	http::TestServer server(server_config, loop);
	auto err = server.AsyncServeUrl(
		"http://127.0.0.1:" TEST_PORT,
		[](http::ExpectedIncomingRequestPtr exp_req) {
			ASSERT_TRUE(exp_req) << exp_req.error().String();
		},
		[](http::ExpectedIncomingRequestPtr exp_req) {
			ASSERT_TRUE(exp_req) << exp_req.error().String();
			auto exp_resp = exp_req.value()->MakeResponse();
			ASSERT_TRUE(exp_resp) << exp_resp.error().String();
			auto resp = exp_resp.value();
			resp->SetStatusCodeAndMessage(200, "OK");
			resp->SetHeader("Content-Length", "0");
			resp->AsyncReply([](error::Error err) { ASSERT_EQ(err, error::NoError); });
		});
	ASSERT_EQ(err, error::NoError);

	http::ClientConfig client_config;
	http::Client client(client_config, loop);

	auto req = make_shared<http::OutgoingRequest>();
	req->SetMethod(http::Method::GET);
	req->SetAddress(string("http://") + host + ":" TEST_PORT "/");

	unsigned status = 0;
	chrono::steady_clock::duration elapsed {};
	const auto start = chrono::steady_clock::now();
	err = client.AsyncCall(
		req,
		[&](http::ExpectedIncomingResponsePtr exp_resp) {
			ASSERT_TRUE(exp_resp) << exp_resp.error().String();
			status = exp_resp.value()->GetStatusCode();
		},
		[&](http::ExpectedIncomingResponsePtr exp_resp) {
			elapsed = chrono::steady_clock::now() - start;
			loop.Stop();
		});
	ASSERT_EQ(err, error::NoError);

	loop.Run();

	EXPECT_EQ(status, 200);
	// Without connection racing this waits for the connect timeout.
	EXPECT_LT(elapsed, chrono::seconds(2));
}
TEST(HttpTest, TestDestroyResponseBeforeUsingIt) {
	TestEventLoop loop;

	bool server_hit_header = false;
	bool server_hit_body = false;
	bool client_hit_header = false;

	http::ServerConfig server_config;
	http::TestServer server(server_config, loop);
	server.AsyncServeUrl(
		"http://127.0.0.1:" TEST_PORT,
		[&server_hit_header, &server](http::ExpectedIncomingRequestPtr exp_req) {
			server_hit_header = true;

			// Should be two streams now, one active, and one listening.
			EXPECT_EQ(http::TestInspector::GetStreams(server).size(), 2);
		},
		[&server_hit_body, &server](http::ExpectedIncomingRequestPtr exp_req) {
			server_hit_body = true;
			ASSERT_TRUE(exp_req) << exp_req.error().String();

			// Should be two streams now, one active, and one listening.
			EXPECT_EQ(http::TestInspector::GetStreams(server).size(), 2);

			auto result = exp_req.value()->MakeResponse();
			ASSERT_TRUE(result);
			// Let it go out of scope instead of using it.
		});

	http::ClientConfig client_config;
	http::Client client(client_config, loop);
	auto req = make_shared<http::OutgoingRequest>();
	req->SetMethod(http::Method::GET);
	req->SetAddress("http://127.0.0.1:" TEST_PORT);
	client.AsyncCall(
		req,
		[&client_hit_header, &loop, &server](http::ExpectedIncomingResponsePtr exp_resp) {
			client_hit_header = true;
			loop.Stop();

			// Should get error here.
			ASSERT_FALSE(exp_resp);

			// Due to error, there should be exactly one stream, the listening one.
			EXPECT_EQ(http::TestInspector::GetStreams(server).size(), 1);
		},
		[](http::ExpectedIncomingResponsePtr exp_resp) {
			// Should never get here.
			FAIL();
		});

	loop.Run();

	EXPECT_TRUE(server_hit_header);
	EXPECT_TRUE(server_hit_body);
	EXPECT_TRUE(client_hit_header);

	// After the above, there should be exactly one stream, the listening one.
	EXPECT_EQ(http::TestInspector::GetStreams(server).size(), 1);
}

void TestHeaders() {
	TestEventLoop loop;

	bool server_hit_header = false;
	bool server_hit_body = false;
	bool client_hit_header = false;
	bool client_hit_body = false;

	http::ServerConfig server_config;
	http::TestServer server(server_config, loop);
	server.AsyncServeUrl(
		"http://127.0.0.1:" TEST_PORT,
		[&server_hit_header](http::ExpectedIncomingRequestPtr exp_req) {
			server_hit_header = true;
			ASSERT_TRUE(exp_req) << exp_req.error().String();
			auto req = exp_req.value();

			EXPECT_FALSE(req->GetHeader("no-such-header"));

			ASSERT_TRUE(req->GetHeader("X-MyrequestHeader"));
			EXPECT_EQ(req->GetHeader("X-MyrequestHeader").value(), "header_value");

			ASSERT_TRUE(req->GetHeader("User-Agent"));
			EXPECT_EQ(req->GetHeader("User-Agent").value(), "Mender/" MENDER_VERSION);
		},
		[&server_hit_body](http::ExpectedIncomingRequestPtr exp_req) {
			server_hit_body = true;
			ASSERT_TRUE(exp_req) << exp_req.error().String();
			auto req = exp_req.value();

			EXPECT_FALSE(req->GetHeader("no-such-header"));

			ASSERT_TRUE(req->GetHeader("X-MyrequestHeader"));
			EXPECT_EQ(req->GetHeader("X-MyrequestHeader").value(), "header_value");

			ASSERT_TRUE(req->GetHeader("User-Agent"));
			EXPECT_EQ(req->GetHeader("User-Agent").value(), "Mender/" MENDER_VERSION);

			auto exp_resp = req->MakeResponse();
			ASSERT_TRUE(exp_resp) << exp_resp.error().String();
			auto resp = exp_resp.value();

			resp->SetStatusCodeAndMessage(200, "Success");
			resp->SetHeader("X-MyresponseHeader", "another_header_value");
			resp->AsyncReply([](error::Error err) { ASSERT_EQ(error::NoError, err); });
		});

	http::ClientConfig client_config;
	http::Client client(client_config, loop);
	auto req = make_shared<http::OutgoingRequest>();
	req->SetMethod(http::Method::GET);
	req->SetAddress("http://127.0.0.1:" TEST_PORT);
	// Note different case from above. This should work.
	req->SetHeader("x-myrequestheader", "header_value");
	client.AsyncCall(
		req,
		[&client_hit_header](http::ExpectedIncomingResponsePtr exp_resp) {
			client_hit_header = true;
			ASSERT_TRUE(exp_resp) << exp_resp.error().String();
			auto resp = exp_resp.value();

			EXPECT_FALSE(resp->GetHeader("no-such-header"));

			ASSERT_TRUE(resp->GetHeader("x-myresponseheader"));
			EXPECT_EQ(resp->GetHeader("x-myresponseheader").value(), "another_header_value");
		},
		[&client_hit_body, &loop](http::ExpectedIncomingResponsePtr exp_resp) {
			client_hit_body = true;
			loop.Stop();
			ASSERT_TRUE(exp_resp) << exp_resp.error().String();
			auto resp = exp_resp.value();

			EXPECT_FALSE(resp->GetHeader("no-such-header"));

			ASSERT_TRUE(resp->GetHeader("x-myresponseheader"));
			EXPECT_EQ(resp->GetHeader("x-myresponseheader").value(), "another_header_value");
		});

	loop.Run();

	EXPECT_TRUE(server_hit_header);
	EXPECT_TRUE(server_hit_body);
	EXPECT_TRUE(client_hit_header);
	EXPECT_TRUE(client_hit_body);
}

TEST(HttpTest, TestHeaders) {
	TestHeaders();
}

TEST(HttpTest, TestHeadersWithDebugLogs) {
	auto level = mlog::Level();
	mlog::SetLevel(mlog::LogLevel::Debug);

	// We don't actually test the output. This is mainly about getting some coverage and making
	// sure we don't have any crash bugs in there.

	TestHeaders();

	mlog::SetLevel(level);
}

TEST(HttpTest, TestMultipleSimultaneousConnections) {
	// Start one request, and when it has been received, start a second one and finish it
	// completely before completing the first one.

	TestEventLoop loop;

	http::ClientConfig client_config;

	http::Client client1(client_config, loop);
	auto req1 = make_shared<http::OutgoingRequest>();
	req1->SetMethod(http::Method::GET);
	req1->SetAddress("http://127.0.0.1:" TEST_PORT);
	req1->SetHeader("X-WhichRequest", "1");
	client1.AsyncCall(
		req1,
		[](http::ExpectedIncomingResponsePtr exp_resp) {
			ASSERT_TRUE(exp_resp) << exp_resp.error().String();
		},
		[&loop](http::ExpectedIncomingResponsePtr exp_resp) {
			loop.Stop();
			ASSERT_TRUE(exp_resp) << exp_resp.error().String();
			auto resp = exp_resp.value();

			ASSERT_TRUE(resp->GetHeader("X-WhichResponse"));
			EXPECT_EQ(resp->GetHeader("X-WhichResponse").value(), "1");

			// Finished the first request is the last thing to happen, so stop loop now.
			loop.Stop();
		});
	http::OutgoingResponsePtr client1_response;

	http::Client client2(client_config, loop);
	auto req2 = make_shared<http::OutgoingRequest>();
	req2->SetMethod(http::Method::GET);
	req2->SetAddress("http://127.0.0.1:" TEST_PORT);
	req2->SetHeader("X-WhichRequest", "2");
	auto initiate_client2 = [&client1_response, &client2, &req2]() {
		client2.AsyncCall(
			req2,
			[](http::ExpectedIncomingResponsePtr exp_resp) {
				ASSERT_TRUE(exp_resp) << exp_resp.error().String();
			},
			[&client1_response](http::ExpectedIncomingResponsePtr exp_resp) {
				ASSERT_TRUE(exp_resp) << exp_resp.error().String();
				auto resp = exp_resp.value();

				ASSERT_TRUE(resp->GetHeader("X-WhichResponse"));
				EXPECT_EQ(resp->GetHeader("X-WhichResponse").value(), "2");

				// Finish the first request.
				ASSERT_TRUE(client1_response);
				client1_response->AsyncReply(
					[](error::Error err) { ASSERT_EQ(error::NoError, err); });
			});
	};

	http::ServerConfig server_config;
	http::Server server(server_config, loop);
	server.AsyncServeUrl(
		"http://127.0.0.1:" TEST_PORT,
		[](http::ExpectedIncomingRequestPtr exp_req) {
			ASSERT_TRUE(exp_req) << exp_req.error().String();
		},
		[&client1_response, &initiate_client2](http::ExpectedIncomingRequestPtr exp_req) {
			ASSERT_TRUE(exp_req) << exp_req.error().String();
			auto req = exp_req.value();

			ASSERT_TRUE(req->GetHeader("X-WhichRequest"));
			if (req->GetHeader("X-WhichRequest").value() == "1") {
				// Start the response, but don't complete it now.
				auto exp_resp = req->MakeResponse();
				ASSERT_TRUE(exp_resp) << exp_resp.error().String();
				client1_response = exp_resp.value();
				client1_response->SetStatusCodeAndMessage(200, "Success");
				client1_response->SetHeader("X-WhichResponse", "1");

				initiate_client2();
			} else if (req->GetHeader("X-WhichRequest").value() == "2") {
				// Complete this response.
				auto exp_resp = req->MakeResponse();
				ASSERT_TRUE(exp_resp) << exp_resp.error().String();
				auto resp = exp_resp.value();

				resp->SetStatusCodeAndMessage(200, "Success");
				resp->SetHeader("X-WhichResponse", "2");
				resp->AsyncReply([](error::Error err) { ASSERT_EQ(error::NoError, err); });
			} else {
				FAIL() << "Unexpected X-WhichRequest header";
			}
		});

	loop.Run();
}

TEST(HttpTest, TestRequestBody) {
	TestEventLoop loop;

	http::ServerConfig server_config;
	http::TestServer server(server_config, loop);
	vector<uint8_t> received_body;
	server.AsyncServeUrl(
		"http://127.0.0.1:" TEST_PORT,
		[&received_body](http::ExpectedIncomingRequestPtr exp_req) {
			ASSERT_TRUE(exp_req) << exp_req.error().String();
			auto req = exp_req.value();

			auto content_length = req->GetHeader("Content-Length");
			ASSERT_TRUE(content_length);
			ASSERT_EQ(content_length.value(), to_string(BodyOfXes::TARGET_BODY_SIZE));

			auto body_writer = make_shared<io::ByteWriter>(received_body);
			body_writer->SetUnlimited(true);
			req->SetBodyWriter(body_writer);
		},
		[&received_body](http::ExpectedIncomingRequestPtr exp_req) {
			ASSERT_TRUE(exp_req) << exp_req.error().String();

			vector<uint8_t> expected_body;
			io::ByteWriter expected_writer(expected_body);
			expected_writer.SetUnlimited(true);
			io::Copy(expected_writer, *make_shared<BodyOfXes>());

			ASSERT_EQ(received_body.size(), expected_body.size());
			EXPECT_EQ(received_body, expected_body)
				<< "Body not received correctly. Difference at index "
					   + to_string(
						   mismatch(
							   received_body.begin(), received_body.end(), expected_body.begin())
							   .first
						   - received_body.begin());

			auto result = exp_req.value()->MakeResponse();
			ASSERT_TRUE(result);
			auto resp = result.value();

			resp->SetStatusCodeAndMessage(200, "Success");
			resp->AsyncReply([](error::Error err) { ASSERT_EQ(error::NoError, err); });
		});

	http::ClientConfig client_config;
	http::Client client(client_config, loop);
	auto req = make_shared<http::OutgoingRequest>();
	req->SetMethod(http::Method::GET);
	req->SetAddress("http://127.0.0.1:" TEST_PORT);
	req->SetHeader("Content-Length", to_string(BodyOfXes::TARGET_BODY_SIZE));
	req->SetBodyGenerator([]() -> io::ExpectedReaderPtr { return make_shared<BodyOfXes>(); });
	client.AsyncCall(
		req,
		[](http::ExpectedIncomingResponsePtr exp_resp) {
			ASSERT_TRUE(exp_resp) << exp_resp.error().String();
		},
		[&loop](http::ExpectedIncomingResponsePtr exp_resp) {
			ASSERT_TRUE(exp_resp) << exp_resp.error().String();

			loop.Stop();
		});

	loop.Run();
}

TEST(HttpTest, TestChunkedRequestBody) {
	TestEventLoop loop;

	http::ServerConfig server_config;
	http::TestServer server(server_config, loop);
	vector<uint8_t> received_body;
	server.AsyncServeUrl(
		"http://127.0.0.1:" TEST_PORT,
		[&received_body](http::ExpectedIncomingRequestPtr exp_req) {
			ASSERT_TRUE(exp_req) << exp_req.error().String();
			auto req = exp_req.value();

			auto transfer_encoding = req->GetHeader("Transfer-Encoding");
			ASSERT_TRUE(transfer_encoding);
			ASSERT_EQ(transfer_encoding.value(), "chunked");

			auto body_writer = make_shared<io::ByteWriter>(received_body);
			body_writer->SetUnlimited(true);
			req->SetBodyWriter(body_writer);
		},
		[&received_body](http::ExpectedIncomingRequestPtr exp_req) {
			ASSERT_TRUE(exp_req) << exp_req.error().String();

			vector<uint8_t> expected_body;
			io::ByteWriter expected_writer(expected_body);
			expected_writer.SetUnlimited(true);
			io::Copy(expected_writer, *make_shared<BodyOfXes>());

			EXPECT_EQ(received_body.size(), expected_body.size());
			EXPECT_EQ(received_body, expected_body)
				<< "Body not received correctly. Difference at index "
					   + to_string(
						   mismatch(
							   received_body.begin(), received_body.end(), expected_body.begin())
							   .first
						   - received_body.begin());

			auto result = exp_req.value()->MakeResponse();
			ASSERT_TRUE(result);
			auto resp = result.value();

			resp->SetStatusCodeAndMessage(200, "Success");
			resp->AsyncReply([](error::Error err) { ASSERT_EQ(error::NoError, err); });
		});

	http::ClientConfig client_config;
	http::Client client(client_config, loop);
	auto req = make_shared<http::OutgoingRequest>();
	req->SetMethod(http::Method::GET);
	req->SetAddress("http://127.0.0.1:" TEST_PORT);
	req->SetHeader("Transfer-Encoding", "chunked");
	req->SetBodyGenerator([]() -> io::ExpectedReaderPtr { return make_shared<BodyOfXes>(); });
	ASSERT_EQ(
		error::NoError,
		client.AsyncCall(
			req,
			[](http::ExpectedIncomingResponsePtr exp_resp) {
				ASSERT_TRUE(exp_resp) << exp_resp.error().String();
			},
			[&loop](http::ExpectedIncomingResponsePtr exp_resp) {
				ASSERT_TRUE(exp_resp) << exp_resp.error().String();

				loop.Stop();
			}));

	loop.Run();
}

TEST(HttpTest, TestMissingRequestBody) {
	TestEventLoop loop;

	http::ServerConfig server_config;
	http::TestServer server(server_config, loop);
	vector<uint8_t> received_body;
	// Keep reader alive after the AsyncCopy below, so that the HTTP error reaches the body
	// handler.
	io::AsyncReaderPtr reader;
	server.AsyncServeUrl(
		"http://127.0.0.1:" TEST_PORT,
		[&received_body, &reader](http::ExpectedIncomingRequestPtr exp_req) {
			ASSERT_TRUE(exp_req) << exp_req.error().String();
			auto req = exp_req.value();

			auto content_length = req->GetHeader("Content-Length");
			ASSERT_TRUE(content_length);
			ASSERT_EQ(content_length.value(), to_string(BodyOfXes::TARGET_BODY_SIZE));

			auto body_writer = make_shared<io::ByteWriter>(received_body);
			body_writer->SetUnlimited(true);
			auto exp_reader = req->MakeBodyAsyncReader();
			ASSERT_TRUE(exp_reader);
			reader = exp_reader.value();
			io::AsyncCopy(body_writer, reader, [](error::Error err) {
				EXPECT_THAT(err.String(), testing::HasSubstr("partial message"));
			});
		},
		[&loop](http::ExpectedIncomingRequestPtr exp_req) {
			// Should get error here because the stream as been terminated below.
			EXPECT_FALSE(exp_req);
			EXPECT_THAT(exp_req.error().String(), ::testing::HasSubstr("partial"));

			loop.Stop();
		});

	http::ClientConfig client_config;
	http::Client client(client_config, loop);
	auto req = make_shared<http::OutgoingRequest>();
	req->SetMethod(http::Method::GET);
	req->SetAddress("http://127.0.0.1:" TEST_PORT);
	req->SetHeader("Content-Length", to_string(BodyOfXes::TARGET_BODY_SIZE));
	client.AsyncCall(
		req,
		[](http::ExpectedIncomingResponsePtr exp_resp) {
			EXPECT_FALSE(exp_resp);
			EXPECT_EQ(exp_resp.error().code, http::MakeError(http::BodyMissingError, "").code);
		},
		[](http::ExpectedIncomingResponsePtr exp_resp) { FAIL() << "Should not get here."; });

	loop.Run();
}

TEST(HttpTest, TestResponseBody) {
	int count = 0;

	TestEventLoop loop;

	http::ServerConfig server_config;
	http::TestServer server(server_config, loop);
	vector<uint8_t> received_body;
	server.AsyncServeUrl(
		"http://127.0.0.1:" TEST_PORT,
		[](http::ExpectedIncomingRequestPtr exp_req) {
			ASSERT_TRUE(exp_req) << exp_req.error().String();
		},
		[&loop, &count](http::ExpectedIncomingRequestPtr exp_req) {
			ASSERT_TRUE(exp_req) << exp_req.error().String();

			auto result = exp_req.value()->MakeResponse();
			ASSERT_TRUE(result);
			auto resp = result.value();

			resp->SetHeader("Content-Length", to_string(BodyOfXes::TARGET_BODY_SIZE));
			resp->SetBodyReader(make_shared<BodyOfXes>());
			resp->SetStatusCodeAndMessage(200, "Success");
			resp->AsyncReply([&loop, &count](error::Error err) {
				ASSERT_EQ(error::NoError, err);
				if (++count >= 2) {
					loop.Stop();
				}
			});
		});

	http::ClientConfig client_config;
	http::Client client(client_config, loop);
	auto req = make_shared<http::OutgoingRequest>();
	req->SetMethod(http::Method::GET);
	req->SetAddress("http://127.0.0.1:" TEST_PORT);
	client.AsyncCall(
		req,
		[&received_body](http::ExpectedIncomingResponsePtr exp_resp) {
			ASSERT_TRUE(exp_resp) << exp_resp.error().String();
			auto resp = exp_resp.value();

			auto content_length = resp->GetHeader("Content-Length");
			ASSERT_TRUE(content_length);
			ASSERT_EQ(content_length.value(), to_string(BodyOfXes::TARGET_BODY_SIZE));

			auto body_writer = make_shared<io::ByteWriter>(received_body);
			body_writer->SetUnlimited(true);
			resp->SetBodyWriter(body_writer);
		},
		[&received_body, &loop, &count](http::ExpectedIncomingResponsePtr exp_resp) {
			ASSERT_TRUE(exp_resp) << exp_resp.error().String();

			vector<uint8_t> expected_body;
			io::ByteWriter expected_writer(expected_body);
			expected_writer.SetUnlimited(true);
			io::Copy(expected_writer, *make_shared<BodyOfXes>());

			ASSERT_EQ(received_body.size(), expected_body.size());
			EXPECT_EQ(received_body, expected_body)
				<< "Body not received correctly. Difference at index "
					   + to_string(
						   mismatch(
							   received_body.begin(), received_body.end(), expected_body.begin())
							   .first
						   - received_body.begin());
			if (++count >= 2) {
				loop.Stop();
			}
		});

	loop.Run();
}

TEST(HttpTest, TestChunkedResponseBody) {
	int count = 0;

	TestEventLoop loop;

	http::ServerConfig server_config;
	http::TestServer server(server_config, loop);
	vector<uint8_t> received_body;
	server.AsyncServeUrl(
		"http://127.0.0.1:" TEST_PORT,
		[](http::ExpectedIncomingRequestPtr exp_req) {
			ASSERT_TRUE(exp_req) << exp_req.error().String();
		},
		[&loop, &count](http::ExpectedIncomingRequestPtr exp_req) {
			ASSERT_TRUE(exp_req) << exp_req.error().String();

			auto result = exp_req.value()->MakeResponse();
			ASSERT_TRUE(result);
			auto resp = result.value();

			resp->SetHeader("Transfer-Encoding", "chunked");
			resp->SetBodyReader(make_shared<BodyOfXes>());
			resp->SetStatusCodeAndMessage(200, "Success");
			resp->AsyncReply([&loop, &count](error::Error err) {
				ASSERT_EQ(error::NoError, err);
				if (++count >= 2) {
					loop.Stop();
				}
			});
		});

	http::ClientConfig client_config;
	http::Client client(client_config, loop);
	auto req = make_shared<http::OutgoingRequest>();
	req->SetMethod(http::Method::GET);
	req->SetAddress("http://127.0.0.1:" TEST_PORT);
	client.AsyncCall(
		req,
		[&received_body](http::ExpectedIncomingResponsePtr exp_resp) {
			ASSERT_TRUE(exp_resp) << exp_resp.error().String();
			auto resp = exp_resp.value();

			auto transfer_encoding = resp->GetHeader("Transfer-Encoding");
			ASSERT_TRUE(transfer_encoding);
			ASSERT_EQ(transfer_encoding.value(), "chunked");

			auto body_writer = make_shared<io::ByteWriter>(received_body);
			body_writer->SetUnlimited(true);
			resp->SetBodyWriter(body_writer);
		},
		[&received_body, &loop, &count](http::ExpectedIncomingResponsePtr exp_resp) {
			ASSERT_TRUE(exp_resp) << exp_resp.error().String();

			vector<uint8_t> expected_body;
			io::ByteWriter expected_writer(expected_body);
			expected_writer.SetUnlimited(true);
			io::Copy(expected_writer, *make_shared<BodyOfXes>());

			EXPECT_EQ(received_body.size(), expected_body.size());
			EXPECT_EQ(received_body, expected_body)
				<< "Body not received correctly. Difference at index "
					   + to_string(
						   mismatch(
							   received_body.begin(), received_body.end(), expected_body.begin())
							   .first
						   - received_body.begin());
			if (++count >= 2) {
				loop.Stop();
			}
		});

	loop.Run();
}

TEST(HttpTest, TestChunkedResponseBodyTwoRequests) {
	int count = 0;

	TestEventLoop loop;

	http::ServerConfig server_config;
	http::TestServer server(server_config, loop);
	vector<uint8_t> received_body;
	server.AsyncServeUrl(
		"http://127.0.0.1:" TEST_PORT,
		[](http::ExpectedIncomingRequestPtr exp_req) {
			ASSERT_TRUE(exp_req) << exp_req.error().String();
		},
		[&loop, &count](http::ExpectedIncomingRequestPtr exp_req) {
			ASSERT_TRUE(exp_req) << exp_req.error().String();

			auto result = exp_req.value()->MakeResponse();
			ASSERT_TRUE(result);
			auto resp = result.value();

			resp->SetHeader("Transfer-Encoding", "chunked");
			resp->SetBodyReader(make_shared<BodyOfXes>());
			resp->SetStatusCodeAndMessage(200, "Success");
			resp->AsyncReply([&loop, &count](error::Error err) {
				ASSERT_EQ(error::NoError, err);
				if (++count >= 2) {
					loop.Stop();
				}
			});
		});

	http::ClientConfig client_config;
	http::Client client(client_config, loop);
	auto req = make_shared<http::OutgoingRequest>();
	req->SetMethod(http::Method::GET);
	req->SetAddress("http://127.0.0.1:" TEST_PORT);

	auto header_handler = [&received_body](http::ExpectedIncomingResponsePtr exp_resp) {
		ASSERT_TRUE(exp_resp) << exp_resp.error().String();
		auto resp = exp_resp.value();

		auto transfer_encoding = resp->GetHeader("Transfer-Encoding");
		ASSERT_TRUE(transfer_encoding);
		ASSERT_EQ(transfer_encoding.value(), "chunked");

		auto body_writer = make_shared<io::ByteWriter>(received_body);
		body_writer->SetUnlimited(true);
		resp->SetBodyWriter(body_writer);
	};

	auto body_handler = [&received_body, &loop, &count](
							http::ExpectedIncomingResponsePtr exp_resp) {
		ASSERT_TRUE(exp_resp) << exp_resp.error().String();

		vector<uint8_t> expected_body;
		io::ByteWriter expected_writer(expected_body);
		expected_writer.SetUnlimited(true);
		io::Copy(expected_writer, *make_shared<BodyOfXes>());

		EXPECT_EQ(received_body.size(), expected_body.size());
		EXPECT_EQ(received_body, expected_body)
			<< "Body not received correctly. Difference at index "
				   + to_string(
					   mismatch(received_body.begin(), received_body.end(), expected_body.begin())
						   .first
					   - received_body.begin());
		if (++count >= 2) {
			loop.Stop();
		}
	};
	client.AsyncCall(req, header_handler, body_handler);
	loop.Run();

	// Now perform the same request again, using the same Client (and Server)
	// instance, to make sure the first request doesn't leave things in a broken
	// state.
	count = 0;
	received_body.clear();
	client.AsyncCall(req, header_handler, body_handler);
	loop.Run();
}

TEST(HttpTest, TestMissingResponseBody) {
	TestEventLoop loop;

	http::ServerConfig server_config;
	http::TestServer server(server_config, loop);
	vector<uint8_t> received_body;
	server.AsyncServeUrl(
		"http://127.0.0.1:" TEST_PORT,
		[](http::ExpectedIncomingRequestPtr exp_req) {
			ASSERT_TRUE(exp_req) << exp_req.error().String();
		},
		[](http::ExpectedIncomingRequestPtr exp_req) {
			ASSERT_TRUE(exp_req) << exp_req.error().String();

			auto result = exp_req.value()->MakeResponse();
			ASSERT_TRUE(result);
			auto resp = result.value();

			resp->SetHeader("Content-Length", to_string(BodyOfXes::TARGET_BODY_SIZE));
			resp->SetStatusCodeAndMessage(200, "Success");
			resp->AsyncReply([](error::Error err) {
				EXPECT_NE(error::NoError, err);
				EXPECT_EQ(err.code, http::MakeError(http::BodyMissingError, "").code);
			});
		});

	http::ClientConfig client_config;
	http::Client client(client_config, loop);
	auto req = make_shared<http::OutgoingRequest>();
	req->SetMethod(http::Method::GET);
	req->SetAddress("http://127.0.0.1:" TEST_PORT);
	client.AsyncCall(
		req,
		[&received_body](http::ExpectedIncomingResponsePtr exp_resp) {
			ASSERT_TRUE(exp_resp) << exp_resp.error().String();
			auto resp = exp_resp.value();

			auto content_length = resp->GetHeader("Content-Length");
			ASSERT_TRUE(content_length);
			ASSERT_EQ(content_length.value(), to_string(BodyOfXes::TARGET_BODY_SIZE));

			auto body_writer = make_shared<io::ByteWriter>(received_body);
			body_writer->SetUnlimited(true);
			resp->SetBodyWriter(body_writer);
		},
		[&loop](http::ExpectedIncomingResponsePtr exp_resp) {
			// Should be failure because we terminate the stream due to missing body above.
			ASSERT_FALSE(exp_resp);

			loop.Stop();
		});

	loop.Run();
}

TEST(HttpTest, TestShortResponseBody) {
	TestEventLoop loop;

	http::ServerConfig server_config;
	http::TestServer server(server_config, loop);
	vector<uint8_t> received_body;
	server.AsyncServeUrl(
		"http://127.0.0.1:" TEST_PORT,
		[](http::ExpectedIncomingRequestPtr exp_req) {
			ASSERT_TRUE(exp_req) << exp_req.error().String();
		},
		[](http::ExpectedIncomingRequestPtr exp_req) {
			ASSERT_TRUE(exp_req) << exp_req.error().String();

			auto result = exp_req.value()->MakeResponse();
			ASSERT_TRUE(result);
			auto resp = result.value();

			// Note off-by-one content-length.
			resp->SetHeader("Content-Length", to_string(BodyOfXes::TARGET_BODY_SIZE + 1));
			resp->SetBodyReader(make_shared<BodyOfXes>());
			resp->SetStatusCodeAndMessage(200, "Success");
			resp->AsyncReply([](error::Error err) { ASSERT_EQ(error::NoError, err); });
		});

	http::ClientConfig client_config;
	http::Client client(client_config, loop);
	auto req = make_shared<http::OutgoingRequest>();
	req->SetMethod(http::Method::GET);
	req->SetAddress("http://127.0.0.1:" TEST_PORT);
	// Keep reader alive after the AsyncCopy below, so that the HTTP error reaches the body
	// handler.
	io::AsyncReaderPtr reader;
	client.AsyncCall(
		req,
		[&received_body, &reader](http::ExpectedIncomingResponsePtr exp_resp) {
			ASSERT_TRUE(exp_resp) << exp_resp.error().String();
			auto resp = exp_resp.value();

			auto content_length = resp->GetHeader("Content-Length");
			ASSERT_TRUE(content_length);
			ASSERT_EQ(content_length.value(), to_string(BodyOfXes::TARGET_BODY_SIZE + 1));

			auto body_writer = make_shared<io::ByteWriter>(received_body);
			body_writer->SetUnlimited(true);
			auto exp_reader = resp->MakeBodyAsyncReader();
			ASSERT_TRUE(exp_reader);
			reader = exp_reader.value();
			io::AsyncCopy(body_writer, reader, [](error::Error err) {
				EXPECT_THAT(err.String(), testing::HasSubstr("partial message"));
			});
		},
		[&loop](http::ExpectedIncomingResponsePtr exp_resp) {
			ASSERT_FALSE(exp_resp);
			EXPECT_THAT(exp_resp.error().String(), testing::HasSubstr("partial message"));

			loop.Stop();
		});

	loop.Run();
}

TEST(HttpTest, TestHttpStatus) {
	TestEventLoop loop;

	http::ServerConfig server_config;
	http::TestServer server(server_config, loop);
	server.AsyncServeUrl(
		"http://127.0.0.1:" TEST_PORT,
		[](http::ExpectedIncomingRequestPtr exp_req) {
			ASSERT_TRUE(exp_req) << exp_req.error().String();
		},
		[](http::ExpectedIncomingRequestPtr exp_req) {
			ASSERT_TRUE(exp_req) << exp_req.error().String();

			auto result = exp_req.value()->MakeResponse();
			ASSERT_TRUE(result);
			auto resp = result.value();

			resp->SetStatusCodeAndMessage(204, "No artifact for you, my friend");
			resp->AsyncReply([](error::Error err) { ASSERT_EQ(error::NoError, err); });
		});

	http::ClientConfig client_config;
	http::Client client(client_config, loop);
	auto req = make_shared<http::OutgoingRequest>();
	req->SetMethod(http::Method::GET);
	req->SetAddress("http://127.0.0.1:" TEST_PORT);
	client.AsyncCall(
		req,
		[](http::ExpectedIncomingResponsePtr exp_resp) {
			ASSERT_TRUE(exp_resp) << exp_resp.error().String();
			auto resp = exp_resp.value();

			EXPECT_EQ(resp->GetStatusCode(), 204);
			EXPECT_EQ(resp->GetStatusMessage(), "No artifact for you, my friend");
		},
		[&loop](http::ExpectedIncomingResponsePtr exp_resp) {
			ASSERT_TRUE(exp_resp) << exp_resp.error().String();
			auto resp = exp_resp.value();

			EXPECT_EQ(resp->GetStatusCode(), 204);
			EXPECT_EQ(resp->GetStatusMessage(), "No artifact for you, my friend");

			loop.Stop();
		});

	loop.Run();
}

TEST(HttpTest, TestServerUrlWithPath) {
	TestEventLoop loop;

	http::ServerConfig server_config;
	http::Server server(server_config, loop);
	auto err = server.AsyncServeUrl(
		"http://127.0.0.1:" TEST_PORT "/endpoint",
		[](http::ExpectedIncomingRequestPtr exp_req) {},
		[](http::ExpectedIncomingRequestPtr exp_req) {});

	ASSERT_NE(error::NoError, err);
	EXPECT_EQ(err.code, http::MakeError(http::InvalidUrlError, "").code);
}

TEST(HttpTest, TestClientCancelInHeaderHandler) {
	TestEventLoop loop;

	http::ServerConfig server_config;
	http::TestServer server(server_config, loop);
	server.AsyncServeUrl(
		"http://127.0.0.1:" TEST_PORT,
		[](http::ExpectedIncomingRequestPtr exp_req) {
			ASSERT_TRUE(exp_req) << exp_req.error().String();
		},
		[](http::ExpectedIncomingRequestPtr exp_req) {
			ASSERT_TRUE(exp_req) << exp_req.error().String();

			auto result = exp_req.value()->MakeResponse();
			ASSERT_TRUE(result);
			auto resp = result.value();

			resp->SetHeader("Content-Length", to_string(BodyOfXes::TARGET_BODY_SIZE));
			resp->SetBodyReader(make_shared<BodyOfXes>());
			resp->SetStatusCodeAndMessage(200, "Success");
			resp->AsyncReply([](error::Error err) { ASSERT_NE(error::NoError, err); });
		});

	http::ClientConfig client_config;
	http::Client client(client_config, loop);
	auto req = make_shared<http::OutgoingRequest>();
	req->SetMethod(http::Method::GET);
	req->SetAddress("http://127.0.0.1:" TEST_PORT "/endpoint");
	client.AsyncCall(
		req,
		[&client](http::ExpectedIncomingResponsePtr exp_resp) { client.Cancel(); },
		[&loop](http::ExpectedIncomingResponsePtr exp_resp) {
			ASSERT_FALSE(exp_resp);
			EXPECT_EQ(exp_resp.error().code, make_error_condition(errc::operation_canceled));
			loop.Stop();
		});

	loop.Run();
}

TEST(HttpTest, TestClientCancelInBodyHandler) {
	TestEventLoop loop;

	http::ServerConfig server_config;
	http::TestServer server(server_config, loop);
	server.AsyncServeUrl(
		"http://127.0.0.1:" TEST_PORT,
		[](http::ExpectedIncomingRequestPtr exp_req) {
			ASSERT_TRUE(exp_req) << exp_req.error().String();
		},
		[](http::ExpectedIncomingRequestPtr exp_req) {
			ASSERT_TRUE(exp_req) << exp_req.error().String();

			auto result = exp_req.value()->MakeResponse();
			ASSERT_TRUE(result);
			auto resp = result.value();

			resp->SetStatusCodeAndMessage(200, "Success");
			resp->AsyncReply([](error::Error err) { ASSERT_EQ(error::NoError, err); });
		});

	http::ClientConfig client_config;
	http::Client client(client_config, loop);
	auto req = make_shared<http::OutgoingRequest>();
	req->SetMethod(http::Method::GET);
	req->SetAddress("http://127.0.0.1:" TEST_PORT "/endpoint");
	client.AsyncCall(
		req,
		[](http::ExpectedIncomingResponsePtr exp_resp) {},
		[&client, &loop](http::ExpectedIncomingResponsePtr exp_resp) {
			client.Cancel();
			loop.Stop();
		});

	loop.Run();
}

TEST(HttpTest, TestServerCancelInHeaderHandler) {
	TestEventLoop loop;

	http::ServerConfig server_config;
	http::TestServer server(server_config, loop);
	server.AsyncServeUrl(
		"http://127.0.0.1:" TEST_PORT,
		[](http::ExpectedIncomingRequestPtr exp_req) {
			ASSERT_TRUE(exp_req) << exp_req.error().String();
			auto req = exp_req.value();
			req->Cancel();
		},
		[](http::ExpectedIncomingRequestPtr exp_req) {
			ASSERT_FALSE(exp_req);
			EXPECT_EQ(exp_req.error().code, make_error_condition(errc::operation_canceled));
		});

	http::ClientConfig client_config;
	http::Client client(client_config, loop);
	auto req = make_shared<http::OutgoingRequest>();
	req->SetMethod(http::Method::GET);
	req->SetAddress("http://127.0.0.1:" TEST_PORT "/endpoint");
	req->SetHeader("Content-Length", to_string(BodyOfXes::TARGET_BODY_SIZE));
	req->SetBodyGenerator([]() -> io::ExpectedReaderPtr { return make_shared<BodyOfXes>(); });
	client.AsyncCall(
		req,
		[](http::ExpectedIncomingResponsePtr exp_resp) {
			// Should be an error.
			ASSERT_FALSE(exp_resp);
		},
		[](http::ExpectedIncomingResponsePtr exp_resp) {
			FAIL() << "Should never get here since we cancelled.";
		});

	events::Timer timer(loop);
	timer.AsyncWait(chrono::milliseconds(500), [&loop](error::Error err) {
		// Should get here, without reaching the body handler first.

		loop.Stop();
	});

	loop.Run();
}

TEST(HttpTest, TestServerCancelInBodyHandler) {
	TestEventLoop loop;

	http::ServerConfig server_config;
	http::TestServer server(server_config, loop);
	server.AsyncServeUrl(
		"http://127.0.0.1:" TEST_PORT,
		[](http::ExpectedIncomingRequestPtr exp_req) {
			ASSERT_TRUE(exp_req) << exp_req.error().String();
			exp_req.value()->SetBodyWriter(make_shared<io::Discard>());
		},
		[](http::ExpectedIncomingRequestPtr exp_req) {
			ASSERT_TRUE(exp_req) << exp_req.error().String();
			auto req = exp_req.value();

			auto result = req->MakeResponse();
			ASSERT_TRUE(result);
			auto resp = result.value();

			resp->SetHeader("Content-Length", to_string(BodyOfXes::TARGET_BODY_SIZE));
			resp->SetBodyReader(make_shared<BodyOfXes>());
			resp->SetStatusCodeAndMessage(200, "Success");
			resp->AsyncReply([](error::Error err) {
				EXPECT_EQ(err.code, make_error_condition(errc::operation_canceled));
			});

			req->Cancel();
		});

	http::ClientConfig client_config;
	http::Client client(client_config, loop);
	auto req = make_shared<http::OutgoingRequest>();
	req->SetMethod(http::Method::GET);
	req->SetAddress("http://127.0.0.1:" TEST_PORT "/endpoint");
	req->SetHeader("Content-Length", to_string(BodyOfXes::TARGET_BODY_SIZE));
	req->SetBodyGenerator([]() -> io::ExpectedReaderPtr { return make_shared<BodyOfXes>(); });
	bool got_error = false;
	client.AsyncCall(
		req,
		[&got_error](http::ExpectedIncomingResponsePtr exp_resp) {
			// It can fail in either the header or body handler, depending on how far it
			// got. Make sure that no handler is called after the error though.
			if (!exp_resp) {
				got_error = true;
			} else {
				exp_resp.value()->SetBodyWriter(make_shared<io::Discard>());
			}
		},
		[&got_error](http::ExpectedIncomingResponsePtr exp_resp) {
			// It can fail in either the header or body handler, depending on how far it
			// got. Make sure only one is called though.
			ASSERT_FALSE(got_error);
			// It should be an error
			if (!exp_resp) {
				got_error = true;
			} else {
				FAIL() << "Expected response to contain error.";
			}
		});

	events::Timer timer(loop);
	timer.AsyncWait(chrono::milliseconds(500), [&loop](error::Error err) {
		// Should get here, without reaching the body handler first.

		loop.Stop();
	});

	loop.Run();

	EXPECT_TRUE(got_error);
}

TEST(HttpTest, TestRequestNotReady) {
	TestEventLoop loop;

	http::ClientConfig client_config;
	http::Client client(client_config, loop);
	auto req = make_shared<http::OutgoingRequest>();
	auto err = client.AsyncCall(
		req,
		[](http::ExpectedIncomingResponsePtr exp_resp) { FAIL() << "Should not get here."; },
		[](http::ExpectedIncomingResponsePtr exp_resp) { FAIL() << "Should not get here."; });

	EXPECT_NE(error::NoError, err);
}

TEST(HttpTest, TestRequestNoHandlers) {
	TestEventLoop loop;

	http::ClientConfig client_config;
	http::Client client(client_config, loop);
	auto req = make_shared<http::OutgoingRequest>();
	req->SetMethod(http::Method::GET);
	req->SetAddress("http://127.0.0.1:" TEST_PORT "/endpoint");
	auto err = client.AsyncCall(
		req,
		function<void(http::ExpectedIncomingResponsePtr exp_resp)>(),
		function<void(http::ExpectedIncomingResponsePtr exp_resp)>());

	EXPECT_NE(error::NoError, err);
}

TEST(HttpTest, TestRequestInvalidProtocol) {
	TestEventLoop loop;

	http::ClientConfig client_config;
	http::Client client(client_config, loop);
	auto req = make_shared<http::OutgoingRequest>();
	req->SetMethod(http::Method::GET);
	auto err = req->SetAddress("htt://127.0.0.1/endpoint");

	EXPECT_NE(error::NoError, err);
	EXPECT_EQ(err.code, make_error_condition(errc::protocol_not_supported));

	err = client.AsyncCall(
		req,
		[](http::ExpectedIncomingResponsePtr exp_resp) { FAIL() << "Should not get here."; },
		[](http::ExpectedIncomingResponsePtr exp_resp) { FAIL() << "Should not get here."; });

	EXPECT_NE(error::NoError, err);
	EXPECT_EQ(err.code, error::MakeError(error::ProgrammingError, "").code);
}

TEST(HttpTest, TestRequestInvalidProtocolWithPortNumber) {
	TestEventLoop loop;

	http::ClientConfig client_config;
	http::Client client(client_config, loop);
	auto req = make_shared<http::OutgoingRequest>();
	req->SetMethod(http::Method::GET);
	req->SetAddress("htt://127.0.0.1:" TEST_PORT "/endpoint");
	auto err = client.AsyncCall(
		req,
		[](http::ExpectedIncomingResponsePtr exp_resp) { FAIL() << "Should not get here."; },
		[](http::ExpectedIncomingResponsePtr exp_resp) { FAIL() << "Should not get here."; });

	EXPECT_NE(error::NoError, err);
	EXPECT_EQ(err.code, make_error_condition(errc::protocol_not_supported));
}

TEST(HttpTest, TestTornDownStream) {
	TestEventLoop loop;

	http::OutgoingResponsePtr response;

	{
		http::ServerConfig server_config;
		http::Server server(server_config, loop);
		auto err = server.AsyncServeUrl(
			"http://127.0.0.1:" TEST_PORT,
			[](http::ExpectedIncomingRequestPtr exp_req) {
				ASSERT_TRUE(exp_req) << exp_req.error().String();
			},
			[&response](http::ExpectedIncomingRequestPtr exp_req) {
				ASSERT_TRUE(exp_req) << exp_req.error().String();

				auto result = exp_req.value()->MakeResponse();
				ASSERT_TRUE(result);
				response = result.value();

				response->SetStatusCodeAndMessage(200, "Success");
				// Do not call AsyncReply now, but later.
			});
		ASSERT_EQ(error::NoError, err);

		http::ClientConfig client_config;
		http::Client client(client_config, loop);
		auto req = make_shared<http::OutgoingRequest>();
		req->SetMethod(http::Method::GET);
		req->SetAddress("http://127.0.0.1:" TEST_PORT "/endpoint");
		err = client.AsyncCall(
			req,
			[](http::ExpectedIncomingResponsePtr exp_resp) {},
			[](http::ExpectedIncomingResponsePtr exp_resp) {});
		ASSERT_EQ(error::NoError, err);

		events::Timer timer(loop);
		timer.AsyncWait(chrono::milliseconds(500), [&loop](error::Error err) {
			// Quit the loop without finishing the response.

			loop.Stop();
		});

		loop.Run();
	}

	// Should be too late to use it now.
	auto err = response->AsyncReply([](error::Error err) { ASSERT_EQ(error::NoError, err); });
	EXPECT_NE(error::NoError, err);
	EXPECT_EQ(err.code, http::MakeError(http::StreamCancelledError, "").code);
}

TEST(HttpTest, SerialRequestsWithSameObject) {
	TestEventLoop loop;

	int server_hit_header = 0;
	int server_hit_body = 0;
	bool client_hit1_header = false;
	bool client_hit1_body = false;
	bool client_hit2_header = false;
	bool client_hit2_body = false;

	http::ServerConfig server_config;
	http::TestServer server(server_config, loop);
	auto err = server.AsyncServeUrl(
		"http://127.0.0.1:" TEST_PORT,
		[&server_hit_header](http::ExpectedIncomingRequestPtr exp_req) {
			ASSERT_TRUE(exp_req) << exp_req.error().String();
			server_hit_header++;

			EXPECT_EQ(exp_req.value()->GetPath(), "/endpoint");
		},
		[&server_hit_body](http::ExpectedIncomingRequestPtr exp_req) {
			server_hit_body++;
			ASSERT_TRUE(exp_req) << exp_req.error().String();

			auto result = exp_req.value()->MakeResponse();
			ASSERT_TRUE(result);
			auto resp = result.value();

			resp->SetStatusCodeAndMessage(200, "Success");
			resp->AsyncReply([](error::Error err) { ASSERT_EQ(error::NoError, err); });
		});
	ASSERT_EQ(error::NoError, err);

	http::ClientConfig client_config;
	http::Client client(client_config, loop);
	auto req = make_shared<http::OutgoingRequest>();
	req->SetMethod(http::Method::GET);
	req->SetAddress("http://127.0.0.1:" TEST_PORT "/endpoint");
	err = client.AsyncCall(
		req,
		[&](http::ExpectedIncomingResponsePtr exp_resp) { client_hit1_header = true; },
		[&](http::ExpectedIncomingResponsePtr exp_resp) {
			client_hit1_body = true;

			// Second request
			auto req = make_shared<http::OutgoingRequest>();
			req->SetMethod(http::Method::GET);
			req->SetAddress("http://127.0.0.1:" TEST_PORT "/endpoint");
			auto err = client.AsyncCall(
				req,
				[&](http::ExpectedIncomingResponsePtr exp_resp) { client_hit2_header = true; },
				[&](http::ExpectedIncomingResponsePtr exp_resp) {
					client_hit2_body = true;
					loop.Stop();
				});
			ASSERT_EQ(error::NoError, err);
		});
	ASSERT_EQ(error::NoError, err);

	loop.Run();

	EXPECT_EQ(server_hit_header, 2);
	EXPECT_EQ(server_hit_body, 2);
	EXPECT_TRUE(client_hit1_header);
	EXPECT_TRUE(client_hit1_body);
	EXPECT_TRUE(client_hit2_header);
	EXPECT_TRUE(client_hit2_body);
}

TEST(HttpTest, SerialRequestsWithSameObjectAfterCancel) {
	TestEventLoop loop;

	int server_hit_header = 0;
	int server_hit_body = 0;
	bool client_hit1_header = false;
	bool client_hit1_body = false;
	bool client_hit2_header = false;
	bool client_hit2_body = false;

	http::ServerConfig server_config;
	http::TestServer server(server_config, loop);
	auto err = server.AsyncServeUrl(
		"http://127.0.0.1:" TEST_PORT,
		[&server_hit_header](http::ExpectedIncomingRequestPtr exp_req) {
			ASSERT_TRUE(exp_req) << exp_req.error().String();
			server_hit_header++;

			EXPECT_EQ(exp_req.value()->GetPath(), "/endpoint");
		},
		[&server_hit_body](http::ExpectedIncomingRequestPtr exp_req) {
			server_hit_body++;
			ASSERT_TRUE(exp_req) << exp_req.error().String();

			auto result = exp_req.value()->MakeResponse();
			ASSERT_TRUE(result);
			auto resp = result.value();

			resp->SetStatusCodeAndMessage(200, "Success");
			resp->AsyncReply([](error::Error err) { ASSERT_EQ(error::NoError, err); });
		});
	ASSERT_EQ(error::NoError, err);

	http::ClientConfig client_config;
	http::Client client(client_config, loop);
	auto req = make_shared<http::OutgoingRequest>();
	req->SetMethod(http::Method::GET);
	req->SetAddress("http://127.0.0.1:" TEST_PORT "/endpoint");
	err = client.AsyncCall(
		req,
		[&](http::ExpectedIncomingResponsePtr exp_resp) {
			client_hit1_header = true;

			client.Cancel();

			// Second request
			auto req = make_shared<http::OutgoingRequest>();
			req->SetMethod(http::Method::GET);
			req->SetAddress("http://127.0.0.1:" TEST_PORT "/endpoint");
			auto err = client.AsyncCall(
				req,
				[&](http::ExpectedIncomingResponsePtr exp_resp) { client_hit2_header = true; },
				[&](http::ExpectedIncomingResponsePtr exp_resp) {
					client_hit2_body = true;
					loop.Stop();
				});
			ASSERT_EQ(error::NoError, err);
		},
		[&](http::ExpectedIncomingResponsePtr exp_resp) {
			ASSERT_FALSE(exp_resp);
			EXPECT_EQ(exp_resp.error().code, make_error_condition(errc::operation_canceled));
			client_hit1_body = true;
		});
	ASSERT_EQ(error::NoError, err);

	loop.Run();

	EXPECT_EQ(server_hit_header, 2);
	EXPECT_EQ(server_hit_body, 2);
	EXPECT_TRUE(client_hit1_header);
	EXPECT_TRUE(client_hit1_body);
	EXPECT_TRUE(client_hit2_header);
	EXPECT_TRUE(client_hit2_body);
}

TEST(HttpTest, DestroyClientBeforeRequestComplete) {
#ifdef MENDER_TEST_SKIP_NETWORK_BASED_TESTS
	GTEST_SKIP();
#endif
	TestEventLoop loop(chrono::seconds(30));

	bool client_hit_header = false;
	bool client_hit_body = false;

	http::ClientConfig client_config;
	auto client = make_shared<http::Client>(client_config, loop);
	auto req = make_shared<http::OutgoingRequest>();
	req->SetMethod(http::Method::GET);
	req->SetAddress("http://google.com/");
	auto err = client->AsyncCall(
		req,
		[&client_hit_header](http::ExpectedIncomingResponsePtr exp_resp) {
			client_hit_header = true;
		},
		[&client_hit_body](http::ExpectedIncomingResponsePtr exp_resp) { client_hit_body = true; });
	ASSERT_EQ(error::NoError, err);

	client.reset();

	events::Timer timer(loop);
	timer.AsyncWait(chrono::milliseconds(500), [&loop](error::Error err) { loop.Stop(); });

	loop.Run();

	EXPECT_FALSE(client_hit_header);
	EXPECT_FALSE(client_hit_body);
}

TEST(HttpTest, TestAsyncBodyReaders) {
	TestEventLoop loop;

	http::ServerConfig server_config;
	http::TestServer server(server_config, loop);
	vector<uint8_t> received_body;
	vector<uint8_t> expected_body;
	io::ByteWriter expected_writer(expected_body);
	expected_writer.SetUnlimited(true);
	io::Copy(expected_writer, *make_shared<BodyOfXes>());
	server.AsyncServeUrl(
		"http://127.0.0.1:" TEST_PORT,
		[&received_body](http::ExpectedIncomingRequestPtr exp_req) {
			ASSERT_TRUE(exp_req) << exp_req.error().String();
			auto req = exp_req.value();
			auto body_writer = make_shared<io::ByteWriter>(received_body);
			body_writer->SetUnlimited(true);
			req->SetBodyWriter(body_writer);
		},
		[&loop, &received_body, &expected_body](http::ExpectedIncomingRequestPtr exp_req) {
			ASSERT_TRUE(exp_req) << exp_req.error().String();

			EXPECT_EQ(received_body, expected_body);
			// Reuse in response.
			received_body.clear();

			auto result = exp_req.value()->MakeResponse();
			ASSERT_TRUE(result);
			auto resp = result.value();

			resp->SetHeader("Content-Length", to_string(BodyOfXes::TARGET_BODY_SIZE));
			resp->SetAsyncBodyReader(
				make_shared<events::io::AsyncReaderFromReader>(loop, make_shared<BodyOfXes>()));
			resp->SetStatusCodeAndMessage(200, "Success");
			resp->AsyncReply([&loop](error::Error err) {
				ASSERT_EQ(error::NoError, err);
				loop.Stop();
			});
		});

	http::ClientConfig client_config;
	http::Client client(client_config, loop);
	auto req = make_shared<http::OutgoingRequest>();
	req->SetMethod(http::Method::GET);
	req->SetAddress("http://127.0.0.1:" TEST_PORT);
	req->SetHeader("Content-Length", to_string(BodyOfXes::TARGET_BODY_SIZE));
	req->SetAsyncBodyGenerator([&loop]() {
		return make_shared<events::io::AsyncReaderFromReader>(loop, make_shared<BodyOfXes>());
	});
	client.AsyncCall(
		req,
		[&received_body](http::ExpectedIncomingResponsePtr exp_resp) {
			ASSERT_TRUE(exp_resp) << exp_resp.error().String();
			auto resp = exp_resp.value();

			auto content_length = resp->GetHeader("Content-Length");
			ASSERT_TRUE(content_length);
			ASSERT_EQ(content_length.value(), to_string(BodyOfXes::TARGET_BODY_SIZE));

			auto body_writer = make_shared<io::ByteWriter>(received_body);
			body_writer->SetUnlimited(true);
			resp->SetBodyWriter(body_writer);
		},
		[&received_body, &expected_body](http::ExpectedIncomingResponsePtr exp_resp) {
			ASSERT_TRUE(exp_resp) << exp_resp.error().String();

			ASSERT_EQ(received_body.size(), expected_body.size());
			EXPECT_EQ(received_body, expected_body)
				<< "Body not received correctly. Difference at index "
					   + to_string(
						   mismatch(
							   received_body.begin(), received_body.end(), expected_body.begin())
							   .first
						   - received_body.begin());
		});

	loop.Run();
}

TEST(HttpTest, TestResponseBodyReaderFailure) {
	TestEventLoop loop;

	http::ServerConfig server_config;
	http::TestServer server(server_config, loop);
	vector<uint8_t> received_body;
	server.AsyncServeUrl(
		"http://127.0.0.1:" TEST_PORT,
		[](http::ExpectedIncomingRequestPtr exp_req) {
			ASSERT_TRUE(exp_req) << exp_req.error().String();
		},
		[](http::ExpectedIncomingRequestPtr exp_req) {
			ASSERT_TRUE(exp_req) << exp_req.error().String();

			auto result = exp_req.value()->MakeResponse();
			ASSERT_TRUE(result);
			auto resp = result.value();

			resp->SetHeader("Content-Length", to_string(BodyOfXes::TARGET_BODY_SIZE + 1));
			resp->SetBodyReader(make_shared<BodyOfXes>());
			resp->SetStatusCodeAndMessage(200, "Success");
			resp->AsyncReply([](error::Error err) { ASSERT_EQ(error::NoError, err); });
		});

	http::ClientConfig client_config;
	http::Client client(client_config, loop);
	auto req = make_shared<http::OutgoingRequest>();
	req->SetMethod(http::Method::GET);
	req->SetAddress("http://127.0.0.1:" TEST_PORT);
	vector<uint8_t> buf;
	// Use a weird buf size, just to iron out more corner cases.
	buf.resize(1235);
	bool got_read_success {false};
	bool got_read_error {false};
	client.AsyncCall(
		req,
		[&](http::ExpectedIncomingResponsePtr exp_resp) {
			ASSERT_TRUE(exp_resp) << exp_resp.error().String();
			auto resp = exp_resp.value();

			auto content_length = resp->GetHeader("Content-Length");
			ASSERT_TRUE(content_length);
			ASSERT_EQ(content_length.value(), to_string(BodyOfXes::TARGET_BODY_SIZE + 1));

			auto body_writer = make_shared<io::ByteWriter>(received_body);
			body_writer->SetUnlimited(true);
			auto reader = *client.MakeBodyAsyncReader(resp);
			// It should not be possible to make a second reader.
			EXPECT_FALSE(client.MakeBodyAsyncReader(resp));
			reader->RepeatedAsyncRead(
				buf.begin(),
				buf.end(),
				// Note in particular the capture of `reader`, to keep it alive.
				[&buf, reader, body_writer, &got_read_error, &got_read_success](
					io::ExpectedSize result) {
					if (!result) {
						EXPECT_THAT(result.error().String(), ::testing::HasSubstr("partial"));
						got_read_error = true;
						return io::Repeat::No;
					}
					if (result.value() == 0) {
						// Finished
						return io::Repeat::No;
					}
					got_read_success = true;
					EXPECT_TRUE(body_writer->Write(buf.begin(), buf.begin() + result.value()));
					return io::Repeat::Yes;
				});
		},
		[&loop](http::ExpectedIncomingResponsePtr exp_resp) {
			ASSERT_FALSE(exp_resp);
			ASSERT_THAT(exp_resp.error().String(), ::testing::HasSubstr("partial"));

			loop.Stop();
		});

	loop.Run();

	EXPECT_TRUE(got_read_success);
	EXPECT_TRUE(got_read_error);
}

TEST(HttpTest, TestRequestBodyReaderFailure) {
	TestEventLoop loop;

	http::ServerConfig server_config;
	http::TestServer server(server_config, loop);
	vector<uint8_t> received_body;
	vector<uint8_t> buf;
	// Use a weird buf size, just to iron out more corner cases.
	buf.resize(1235);
	bool got_read_success {false};
	bool got_read_error {false};
	server.AsyncServeUrl(
		"http://127.0.0.1:" TEST_PORT,
		[&](http::ExpectedIncomingRequestPtr exp_req) {
			ASSERT_TRUE(exp_req) << exp_req.error().String();
			auto req = exp_req.value();
			auto body_writer = make_shared<io::ByteWriter>(received_body);
			body_writer->SetUnlimited(true);
			auto reader = *server.MakeBodyAsyncReader(req);
			// It should not be possible to make a second reader.
			EXPECT_FALSE(server.MakeBodyAsyncReader(req));
			reader->RepeatedAsyncRead(
				buf.begin(),
				buf.end(),
				// Note in particular the capture of `reader`, to keep it alive.
				[&buf, reader, body_writer, &got_read_error, &got_read_success](
					io::ExpectedSize result) {
					if (!result) {
						EXPECT_THAT(result.error().String(), ::testing::HasSubstr("partial"));
						got_read_error = true;
						return io::Repeat::No;
					}
					if (result.value() == 0) {
						// Finished
						return io::Repeat::No;
					}
					got_read_success = true;
					EXPECT_TRUE(body_writer->Write(buf.begin(), buf.begin() + result.value()));
					return io::Repeat::Yes;
				});
		},
		[&loop](http::ExpectedIncomingRequestPtr exp_req) {
			ASSERT_FALSE(exp_req);
			loop.Stop();
		});

	http::ClientConfig client_config;
	http::Client client(client_config, loop);
	auto req = make_shared<http::OutgoingRequest>();
	req->SetMethod(http::Method::GET);
	req->SetAddress("http://127.0.0.1:" TEST_PORT);
	req->SetHeader("Content-Length", to_string(BodyOfXes::TARGET_BODY_SIZE + 1));
	class ErrorAtEndReader : virtual public io::Reader {
	public:
		ErrorAtEndReader(io::ReaderPtr reader) :
			reader_ {reader} {
		}

		io::ExpectedSize Read(
			vector<uint8_t>::iterator start, vector<uint8_t>::iterator end) override {
			auto size = reader_->Read(start, end);
			// When reaching end, produce error instead.
			if (size && *size == 0) {
				return expected::unexpected(
					error::MakeError(error::GenericError, "Intential read error"));
			}

			return size;
		}

	private:
		io::ReaderPtr reader_;
	};
	req->SetBodyGenerator([]() { return make_shared<ErrorAtEndReader>(make_shared<BodyOfXes>()); });
	client.AsyncCall(
		req,
		[](http::ExpectedIncomingResponsePtr exp_resp) { ASSERT_FALSE(exp_resp); },
		[](http::ExpectedIncomingResponsePtr exp_resp) {
			ASSERT_TRUE(false) << "Should never get here";
		});

	loop.Run();

	EXPECT_TRUE(got_read_success);
	EXPECT_TRUE(got_read_error);
}

TEST(HttpTest, TestRequestBodyIgnored) {
	TestEventLoop loop;

	http::ClientConfig client_config;
	http::Client client(client_config, loop);

	http::ServerConfig server_config;
	http::TestServer server(server_config, loop);
	server.AsyncServeUrl(
		"http://127.0.0.1:" TEST_PORT,
		[](http::ExpectedIncomingRequestPtr exp_req) {
			ASSERT_TRUE(exp_req) << exp_req.error().String();
		},
		[&loop](http::ExpectedIncomingRequestPtr exp_req) {
			ASSERT_FALSE(exp_req);
			EXPECT_EQ(exp_req.error().code, http::MakeError(http::BodyIgnoredError, "").code);
			loop.Stop();
		});

	auto req = make_shared<http::OutgoingRequest>();
	req->SetMethod(http::Method::GET);
	req->SetAddress("http://127.0.0.1:" TEST_PORT);
	req->SetHeader("Content-Length", to_string(BodyOfXes::TARGET_BODY_SIZE));
	req->SetBodyGenerator([]() { return make_shared<BodyOfXes>(); });
	client.AsyncCall(
		req,
		[](http::ExpectedIncomingResponsePtr exp_resp) { ASSERT_FALSE(exp_resp); },
		[](http::ExpectedIncomingResponsePtr exp_resp) {
			ASSERT_TRUE(false) << "Should never get here";
		});

	loop.Run();
}

TEST(HttpTest, TestResponseBodyIgnored) {
	TestEventLoop loop;

	http::ServerConfig server_config;
	http::TestServer server(server_config, loop);
	server.AsyncServeUrl(
		"http://127.0.0.1:" TEST_PORT,
		[](http::ExpectedIncomingRequestPtr exp_req) {
			ASSERT_TRUE(exp_req) << exp_req.error().String();
		},
		[&loop](http::ExpectedIncomingRequestPtr exp_req) {
			ASSERT_TRUE(exp_req) << exp_req.error().String();

			auto exp_resp = exp_req.value()->MakeResponse();
			ASSERT_TRUE(exp_resp);
			auto &resp = exp_resp.value();

			resp->SetHeader("Content-Length", to_string(BodyOfXes::TARGET_BODY_SIZE));
			resp->SetBodyReader(make_shared<BodyOfXes>());

			resp->AsyncReply([&loop](error::Error err) {
				EXPECT_NE(err, error::NoError);
				loop.Stop();
			});
		});

	http::ClientConfig client_config;
	http::Client client(client_config, loop);
	auto req = make_shared<http::OutgoingRequest>();
	req->SetMethod(http::Method::GET);
	req->SetAddress("http://127.0.0.1:" TEST_PORT);
	client.AsyncCall(
		req,
		[](http::ExpectedIncomingResponsePtr exp_resp) { ASSERT_TRUE(exp_resp); },
		[](http::ExpectedIncomingResponsePtr exp_resp) {
			ASSERT_FALSE(exp_resp);
			EXPECT_EQ(exp_resp.error().code, http::MakeError(http::BodyIgnoredError, "").code);
		});

	loop.Run();
}

TEST(HttpsTest, CorrectSelfSignedCertificateSuccess) {
	TestEventLoop loop;

	bool client_hit_header {false};
	bool client_hit_body {false};

	mendertesting::TemporaryDirectory tmpdir;
	string script = R"(#! /bin/sh
	  exec openssl s_server -www )";
	script += " -key server.localhost.key";
	script += " -cert server.localhost.crt";
	script += " -accept " TEST_PORT;

	const string script_fname = tmpdir.Path() + "/test-script.sh";
	{
		std::ofstream os(script_fname.c_str(), std::ios::out);
		os << script;
	}
	int ret = chmod(script_fname.c_str(), S_IRUSR | S_IWUSR | S_IXUSR);
	ASSERT_EQ(ret, 0);
	processes::Process server({script_fname});
	auto err = server.Start();
	ASSERT_EQ(err, error::NoError);
	std::this_thread::sleep_for(std::chrono::seconds {1}); // Give the server a little time to setup

	http::ClientConfig client_config {"server.localhost.crt"};
	http::Client client(client_config, loop);
	auto req = make_shared<http::OutgoingRequest>();
	req->SetMethod(http::Method::GET);
	req->SetAddress("https://localhost:" TEST_PORT "/index.html");
	err = client.AsyncCall(
		req,
		[&client_hit_header](http::ExpectedIncomingResponsePtr exp_resp) {
			ASSERT_TRUE(exp_resp) << "Error message: " << exp_resp.error().String();
			auto resp = exp_resp.value();
			EXPECT_EQ(resp->GetStatusCode(), 200);
			EXPECT_EQ(resp->GetStatusMessage(), "ok");
			client_hit_header = true;
		},
		[&client_hit_body, &loop](http::ExpectedIncomingResponsePtr exp_resp) {
			client_hit_body = true;
			loop.Stop();
		});
	ASSERT_EQ(error::NoError, err);

	loop.Run();

	EXPECT_TRUE(client_hit_header);
	EXPECT_TRUE(client_hit_body);
}

TEST(HttpsTest, WrongSelfSignedCertificateError) {
	TestEventLoop loop;

	bool client_hit_header {false};
	bool client_hit_body {false};

	mendertesting::TemporaryDirectory tmpdir;
	string script = R"(#! /bin/sh
	  exec openssl s_server -www )";
	script += " -key server.localhost.key";
	script += " -cert server.localhost.crt";
	script += " -accept " TEST_PORT;

	const string script_fname = tmpdir.Path() + "/test-script.sh";
	{
		std::ofstream os(script_fname.c_str(), std::ios::out);
		os << script;
	}
	int ret = chmod(script_fname.c_str(), S_IRUSR | S_IWUSR | S_IXUSR);
	ASSERT_EQ(ret, 0);
	processes::Process server({script_fname});
	auto err = server.Start();
	ASSERT_EQ(err, error::NoError);
	std::this_thread::sleep_for(std::chrono::seconds {1}); // Give the server a little time to setup

	http::ClientConfig client_config {"server.wrong.crt"};
	http::Client client(client_config, loop);
	auto req = make_shared<http::OutgoingRequest>();
	req->SetMethod(http::Method::GET);
	req->SetAddress("https://localhost:" TEST_PORT "/index.html");
	err = client.AsyncCall(
		req,
		[&client_hit_header, &loop](http::ExpectedIncomingResponsePtr exp_resp) {
			client_hit_header = true;
			ASSERT_FALSE(exp_resp);
			loop.Stop();
		},
		[&client_hit_body, &loop](http::ExpectedIncomingResponsePtr exp_resp) {
			client_hit_body = true; // This should never happen
			loop.Stop();
		});
	ASSERT_EQ(error::NoError, err);

	loop.Run();

	EXPECT_TRUE(client_hit_header);
	EXPECT_FALSE(client_hit_body);
}

TEST(HttpsTest, CertificationWithWrongHostName) {
	TestEventLoop loop;

	bool client_hit_header {false};
	bool client_hit_body {false};

	mendertesting::TemporaryDirectory tmpdir;
	string script = R"(#! /bin/sh
	  exec openssl s_server -www )";
	script += " -key server.localhost.key";
	script += " -cert server.localhost.crt";
	script += " -accept " TEST_PORT;

	const string script_fname = tmpdir.Path() + "/test-script.sh";
	{
		std::ofstream os(script_fname.c_str(), std::ios::out);
		os << script;
	}
	int ret = chmod(script_fname.c_str(), S_IRUSR | S_IWUSR | S_IXUSR);
	ASSERT_EQ(ret, 0);
	processes::Process server({script_fname});
	auto err = server.Start();
	ASSERT_EQ(err, error::NoError);
	std::this_thread::sleep_for(std::chrono::seconds {1}); // Give the server a little time to setup

	http::ClientConfig client_config {"server.localhost.crt"};
	http::Client client(client_config, loop);
	auto req = make_shared<http::OutgoingRequest>();
	req->SetMethod(http::Method::GET);
	// No hostname, therefore, should fail validation.
	req->SetAddress("https://127.0.0.1:" TEST_PORT "/index.html");
	err = client.AsyncCall(
		req,
		[&client_hit_header, &loop](http::ExpectedIncomingResponsePtr exp_resp) {
			client_hit_header = true;
			ASSERT_FALSE(exp_resp);
			loop.Stop();
		},
		[&client_hit_body, &loop](http::ExpectedIncomingResponsePtr exp_resp) {
			client_hit_body = true; // This should never happen
			loop.Stop();
		});
	ASSERT_EQ(error::NoError, err);

	loop.Run();

	EXPECT_TRUE(client_hit_header);
	EXPECT_FALSE(client_hit_body);
}

TEST(HttpsTest, NoCertificateError) {
	TestEventLoop loop;

	bool client_hit_header {false};
	bool client_hit_body {false};

	mendertesting::TemporaryDirectory tmpdir;
	string script = R"(#! /bin/sh
	  exec openssl s_server -www )";
	script += " -key server.localhost.key";
	script += " -cert server.localhost.crt";
	script += " -accept " TEST_PORT;

	const string script_fname = tmpdir.Path() + "/test-script.sh";
	{
		std::ofstream os(script_fname.c_str(), std::ios::out);
		os << script;
	}
	int ret = chmod(script_fname.c_str(), S_IRUSR | S_IWUSR | S_IXUSR);
	ASSERT_EQ(ret, 0);
	processes::Process server({script_fname});
	auto err = server.Start();
	ASSERT_EQ(err, error::NoError);
	std::this_thread::sleep_for(std::chrono::seconds {1}); // Give the server a little time to setup

	// Don't set any certificate at all.
	http::ClientConfig client_config;
	http::Client client(client_config, loop);
	auto req = make_shared<http::OutgoingRequest>();
	req->SetMethod(http::Method::GET);
	req->SetAddress("https://localhost:" TEST_PORT "/index.html");
	err = client.AsyncCall(
		req,
		[&client_hit_header, &loop](http::ExpectedIncomingResponsePtr exp_resp) {
			client_hit_header = true;
			ASSERT_FALSE(exp_resp);
			loop.Stop();
		},
		[&client_hit_body, &loop](http::ExpectedIncomingResponsePtr exp_resp) {
			client_hit_body = true; // This should never happen
			loop.Stop();
		});
	ASSERT_EQ(error::NoError, err);

	loop.Run();

	EXPECT_TRUE(client_hit_header);
	EXPECT_FALSE(client_hit_body);
}

TEST(HttpsTest, CorrectDefaultCertificateStoreVerification) {
#ifdef MENDER_TEST_SKIP_NETWORK_BASED_TESTS
	GTEST_SKIP();
#endif
	TestEventLoop loop(chrono::seconds(30));

	bool client_hit_header {false};
	bool client_hit_body {false};

	http::ClientConfig client_config {};
	http::Client client(client_config, loop);
	auto req = make_shared<http::OutgoingRequest>();
	req->SetMethod(http::Method::GET);
	req->SetAddress("https://google.com");
	auto err = client.AsyncCall(
		req,
		[&client_hit_header](http::ExpectedIncomingResponsePtr exp_resp) {
			ASSERT_TRUE(exp_resp) << "Error message: " << exp_resp.error().String();
			auto resp = exp_resp.value();
			EXPECT_EQ(resp->GetStatusCode(), 301);
			EXPECT_EQ(resp->GetStatusMessage(), "Moved Permanently");
			client_hit_header = true;
		},
		[&client_hit_body, &loop](http::ExpectedIncomingResponsePtr exp_resp) {
			client_hit_body = true;
			loop.Stop();
		});
	ASSERT_EQ(error::NoError, err);

	loop.Run();

	EXPECT_TRUE(client_hit_header);
	EXPECT_TRUE(client_hit_body);
}

TEST(HttpsTest, SkipVerifyCertificate) {
	TestEventLoop loop;

	bool client_hit_header {false};
	bool client_hit_body {false};

	mendertesting::TemporaryDirectory tmpdir;
	string script = R"(#! /bin/sh
	  exec openssl s_server -www )";
	script += " -key server.localhost.key";
	script += " -cert server.localhost.crt";
	script += " -accept " TEST_PORT;

	const string script_fname = tmpdir.Path() + "/test-script.sh";
	{
		std::ofstream os(script_fname.c_str(), std::ios::out);
		os << script;
	}
	int ret = chmod(script_fname.c_str(), S_IRUSR | S_IWUSR | S_IXUSR);
	ASSERT_EQ(ret, 0);
	processes::Process server({script_fname});
	auto err = server.Start();
	ASSERT_EQ(err, error::NoError);
	std::this_thread::sleep_for(std::chrono::seconds {1}); // Give the server a little time to setup

	http::ClientConfig client_config {
		// Use the wrong certificate, not the one which will verify correctly. But because
		// of skip_verify, it should still work.
		.server_cert_path = "server.wrong.crt",
		.skip_verify = true,
	};
	http::Client client(client_config, loop);
	auto req = make_shared<http::OutgoingRequest>();
	req->SetMethod(http::Method::GET);
	req->SetAddress("https://localhost:" TEST_PORT "/index.html");
	err = client.AsyncCall(
		req,
		[&client_hit_header](http::ExpectedIncomingResponsePtr exp_resp) {
			ASSERT_TRUE(exp_resp) << "Error message: " << exp_resp.error().String();
			auto resp = exp_resp.value();
			EXPECT_EQ(resp->GetStatusCode(), 200);
			EXPECT_EQ(resp->GetStatusMessage(), "ok");
			client_hit_header = true;
		},
		[&client_hit_body, &loop](http::ExpectedIncomingResponsePtr exp_resp) {
			client_hit_body = true;
			loop.Stop();
		});
	ASSERT_EQ(error::NoError, err);

	loop.Run();

	EXPECT_TRUE(client_hit_header);
	EXPECT_TRUE(client_hit_body);
}

TEST(HttpTest, ExponentialBackoff) {
	http::ExponentialBackoff::ExpectedInterval exp_interval;

	auto duration_fmt = [](chrono::milliseconds ms) { return to_string(ms.count()) + "ms"; };

	// Test with one minute maximum interval.
	{
		http::ExponentialBackoff backoff(chrono::minutes(1));
		exp_interval = backoff.NextInterval();
		ASSERT_TRUE(exp_interval) << exp_interval.error().String();
		EXPECT_EQ(exp_interval.value(), chrono::minutes(1)) << duration_fmt(exp_interval.value());

		exp_interval = backoff.NextInterval();
		ASSERT_TRUE(exp_interval) << exp_interval.error().String();
		EXPECT_EQ(exp_interval.value(), chrono::minutes(1)) << duration_fmt(exp_interval.value());

		exp_interval = backoff.NextInterval();
		ASSERT_TRUE(exp_interval) << exp_interval.error().String();
		EXPECT_EQ(exp_interval.value(), chrono::minutes(1)) << duration_fmt(exp_interval.value());

		exp_interval = backoff.NextInterval();
		ASSERT_FALSE(exp_interval);
		EXPECT_EQ(exp_interval.error().code, http::MakeError(http::MaxRetryError, "").code);

		exp_interval = backoff.NextInterval();
		ASSERT_FALSE(exp_interval);
		EXPECT_EQ(exp_interval.error().code, http::MakeError(http::MaxRetryError, "").code);
	}

	// Test with two minute maximum interval.
	{
		http::ExponentialBackoff backoff(chrono::minutes(2));
		backoff.SetIteration(5);
		exp_interval = backoff.NextInterval();
		ASSERT_TRUE(exp_interval) << exp_interval.error().String();
		EXPECT_EQ(exp_interval.value(), chrono::minutes(2)) << duration_fmt(exp_interval.value());

		exp_interval = backoff.NextInterval();
		ASSERT_FALSE(exp_interval);
		EXPECT_EQ(exp_interval.error().code, http::MakeError(http::MaxRetryError, "").code);
	}

	// Test with 10 minute maximum interval.
	{
		http::ExponentialBackoff backoff(chrono::minutes(10));
		backoff.SetIteration(11);
		exp_interval = backoff.NextInterval();
		ASSERT_TRUE(exp_interval) << exp_interval.error().String();
		EXPECT_EQ(exp_interval.value(), chrono::minutes(8)) << duration_fmt(exp_interval.value());

		exp_interval = backoff.NextInterval();
		ASSERT_TRUE(exp_interval) << exp_interval.error().String();
		EXPECT_EQ(exp_interval.value(), chrono::minutes(10)) << duration_fmt(exp_interval.value());

		backoff.SetIteration(14);
		exp_interval = backoff.NextInterval();
		ASSERT_TRUE(exp_interval) << exp_interval.error().String();
		EXPECT_EQ(exp_interval.value(), chrono::minutes(10)) << duration_fmt(exp_interval.value());

		exp_interval = backoff.NextInterval();
		ASSERT_FALSE(exp_interval);
		EXPECT_EQ(exp_interval.error().code, http::MakeError(http::MaxRetryError, "").code);
	}

	{
		// Test with one second maximum interval, which should revert to minutes (smallest
		// unit).
		http::ExponentialBackoff backoff(chrono::seconds(1));
		exp_interval = backoff.NextInterval();
		ASSERT_TRUE(exp_interval) << exp_interval.error().String();
		EXPECT_EQ(exp_interval.value(), chrono::minutes(1)) << duration_fmt(exp_interval.value());

		exp_interval = backoff.NextInterval();
		ASSERT_TRUE(exp_interval) << exp_interval.error().String();
		EXPECT_EQ(exp_interval.value(), chrono::minutes(1)) << duration_fmt(exp_interval.value());

		exp_interval = backoff.NextInterval();
		ASSERT_TRUE(exp_interval) << exp_interval.error().String();
		EXPECT_EQ(exp_interval.value(), chrono::minutes(1)) << duration_fmt(exp_interval.value());

		exp_interval = backoff.NextInterval();
		ASSERT_FALSE(exp_interval);
		EXPECT_EQ(exp_interval.error().code, http::MakeError(http::MaxRetryError, "").code);
	}

	{
		auto max_attempts = 8;
		auto expected_interval_minutes = chrono::minutes(1);
		http::ExponentialBackoff backoff(chrono::minutes(12));
		backoff.SetTryCount(max_attempts);
		for (auto attempt = 0; attempt < max_attempts; attempt++) {
			exp_interval = backoff.NextInterval();
			ASSERT_TRUE(exp_interval) << exp_interval.error().String();
			EXPECT_EQ(exp_interval.value(), expected_interval_minutes)
				<< duration_fmt(exp_interval.value());
			if (((attempt + 1) % 3) == 0) {
				expected_interval_minutes *= 2;
			}
		}
		exp_interval = backoff.NextInterval();
		ASSERT_FALSE(exp_interval);
		EXPECT_EQ(exp_interval.error().code, http::MakeError(http::MaxRetryError, "").code);
	}

	{
		auto max_attempts = 5;
		auto expected_interval_minutes = chrono::minutes(1);
		http::ExponentialBackoff backoff(chrono::minutes(4), max_attempts);
		for (auto attempt = 0; attempt < max_attempts; attempt++) {
			exp_interval = backoff.NextInterval();
			ASSERT_TRUE(exp_interval) << exp_interval.error().String();
			EXPECT_EQ(exp_interval.value(), expected_interval_minutes)
				<< duration_fmt(exp_interval.value());
			if (((attempt + 1) % 3) == 0) {
				expected_interval_minutes *= 2;
			}
		}
		exp_interval = backoff.NextInterval();
		ASSERT_FALSE(exp_interval);
		EXPECT_EQ(exp_interval.error().code, http::MakeError(http::MaxRetryError, "").code);
	}

	{
		auto max_attempts = 12;
		auto expected_interval_minutes = chrono::minutes(1);
		http::ExponentialBackoff backoff(chrono::minutes(2), max_attempts);
		for (auto attempt = 0; attempt < max_attempts; attempt++) {
			exp_interval = backoff.NextInterval();
			ASSERT_TRUE(exp_interval) << exp_interval.error().String();
			EXPECT_EQ(exp_interval.value(), expected_interval_minutes)
				<< duration_fmt(exp_interval.value());
			if (attempt + 1 == 3) {
				expected_interval_minutes *= 2;
			}
		}
		exp_interval = backoff.NextInterval();
		ASSERT_FALSE(exp_interval);
		EXPECT_EQ(exp_interval.error().code, http::MakeError(http::MaxRetryError, "").code);
	}
}

TEST(HttpsTest, MtlsFailureNoClientCertificate) {
	TestEventLoop loop;

	bool client_hit_header {false};

	mendertesting::TemporaryDirectory tmpdir;
	string script = R"(#! /bin/sh
	  exec openssl s_server -www )";
	script += " -key server.localhost.key";
	script += " -cert server.localhost.crt";
	script += " -accept " TEST_PORT;
	script += " -Verify 1"; // Force a client certificate check

	const string script_fname = tmpdir.Path() + "/test-script.sh";
	{
		std::ofstream os(script_fname.c_str(), std::ios::out);
		os << script;
	}
	int ret = chmod(script_fname.c_str(), S_IRUSR | S_IWUSR | S_IXUSR);
	ASSERT_EQ(ret, 0);
	processes::Process server({script_fname});
	auto err = server.Start();
	ASSERT_EQ(err, error::NoError);
	std::this_thread::sleep_for(std::chrono::seconds {1}); // Give the server a little time to setup

	http::ClientConfig client_config {"server.localhost.crt"};
	http::Client client(client_config, loop);
	auto req = make_shared<http::OutgoingRequest>();
	req->SetMethod(http::Method::GET);
	req->SetAddress("https://localhost:" TEST_PORT "/index.html");
	err = client.AsyncCall(
		req,
		[&loop, &client_hit_header](http::ExpectedIncomingResponsePtr exp_resp) {
			ASSERT_FALSE(exp_resp);
			EXPECT_THAT(exp_resp.error().String(), testing::HasSubstr("certificate required"));
			client_hit_header = true;
			loop.Stop();
		},
		[](http::ExpectedIncomingResponsePtr exp_resp) {});
	ASSERT_EQ(error::NoError, err);

	loop.Run();
	EXPECT_TRUE(client_hit_header);
}

TEST(HttpsTest, MtlsSuccess) {
	TestEventLoop loop;

	bool client_hit_header {false};
	bool client_hit_body {false};

	mendertesting::TemporaryDirectory tmpdir;
	string script = R"(#! /bin/sh
	  exec openssl s_server -www )";
	script += " -key server.localhost.key";
	script += " -cert server.localhost.crt";
	script += " -accept " TEST_PORT;
	script += " -Verify 1"; // Force a client certificate check

	const string script_fname = tmpdir.Path() + "/test-script.sh";
	{
		std::ofstream os(script_fname.c_str(), std::ios::out);
		os << script;
	}
	int ret = chmod(script_fname.c_str(), S_IRUSR | S_IWUSR | S_IXUSR);
	ASSERT_EQ(ret, 0);
	processes::Process server({script_fname});
	auto err = server.Start();
	ASSERT_EQ(err, error::NoError);
	std::this_thread::sleep_for(std::chrono::seconds {1}); // Give the server a little time to setup

	http::ClientConfig client_config {
		"server.localhost.crt", "client.localhost.crt", "client.localhost.key"};
	http::Client client(client_config, loop);
	auto req = make_shared<http::OutgoingRequest>();
	req->SetMethod(http::Method::GET);
	req->SetAddress("https://localhost:" TEST_PORT "/index.html");
	err = client.AsyncCall(
		req,
		[&client_hit_header](http::ExpectedIncomingResponsePtr exp_resp) {
			ASSERT_TRUE(exp_resp) << "Error message: " << exp_resp.error().String();
			auto resp = exp_resp.value();
			EXPECT_EQ(resp->GetStatusCode(), 200);
			EXPECT_EQ(resp->GetStatusMessage(), "ok");
			client_hit_header = true;
		},
		[&client_hit_body, &loop](http::ExpectedIncomingResponsePtr exp_resp) {
			client_hit_body = true;
			loop.Stop();
		});
	ASSERT_EQ(error::NoError, err);

	loop.Run();

	EXPECT_TRUE(client_hit_header);
	EXPECT_TRUE(client_hit_body);
}

TEST(HttpsTest, CertsAndKeysLoadFailures) {
	TestEventLoop loop(chrono::seconds(30));

	auto handler = [](http::ExpectedIncomingResponsePtr exp_resp) {
		ASSERT_TRUE(false) << "Should never get here";
	};

	auto req = make_shared<http::OutgoingRequest>();
	req->SetMethod(http::Method::GET);
	ASSERT_EQ(req->SetAddress("https://mender.io"), error::NoError);

	{
		// Base case, just to validate.
		http::ClientConfig config;
		http::Client client(config, loop);
		auto err = client.AsyncCall(req, handler, handler);
		EXPECT_EQ(err, error::NoError);
	}

	{
		http::ClientConfig config {
			.server_cert_path = "/my/dummy/certificate.crt",
		};
		http::Client client(config, loop);
		auto err = client.AsyncCall(req, handler, handler);
		EXPECT_EQ(err, error::NoError);
	}

	{
		http::ClientConfig config {
			.client_cert_path = "/my/dummy/certificate.crt",
		};
		http::Client client(config, loop);
		auto err = client.AsyncCall(req, handler, handler);
		EXPECT_NE(err, error::NoError);
	}

	{
		http::ClientConfig config {
			.client_cert_key_path = "/my/dummy/private.key",
		};
		http::Client client(config, loop);
		auto err = client.AsyncCall(req, handler, handler);
		EXPECT_NE(err, error::NoError);
	}

	{
		http::ClientConfig config {
			.client_cert_path = "/my/dummy/certificate.crt",
			.client_cert_key_path = "client.localhost.key",
		};
		http::Client client(config, loop);
		auto err = client.AsyncCall(req, handler, handler);
		EXPECT_NE(err, error::NoError);
	}

	{
		http::ClientConfig config {
			.client_cert_path = "client.localhost.crt",
			.client_cert_key_path = "/my/dummy/private.key",
		};
		http::Client client(config, loop);
		auto err = client.AsyncCall(req, handler, handler);
		EXPECT_NE(err, error::NoError);
	}
}
