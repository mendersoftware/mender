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

#ifndef MENDER_UPDATE_DAEMON_IPC_HPP
#define MENDER_UPDATE_DAEMON_IPC_HPP

#include <functional>
#include <string>

#include <common/error.hpp>
#include <common/events.hpp>
#include <common/platform/varlink.hpp>

namespace mender {
namespace update {
namespace daemon {
namespace ipc {

using namespace std;

namespace error = mender::common::error;
namespace events = mender::common::events;
namespace varlink = mender::common::varlink;

extern const string kCheckUpdateMethod;
extern const string kSendInventoryMethod;

// Serves the io.mender.Update1 varlink interface.
class Server {
public:
	Server(events::EventLoop &loop, function<void()> check_update, function<void()> send_inventory);

	error::Error Listen(const string &socket_path) {
		return server_.Listen(socket_path);
	}

private:
	varlink::Server server_;
};

} // namespace ipc
} // namespace daemon
} // namespace update
} // namespace mender

#endif // MENDER_UPDATE_DAEMON_IPC_HPP
