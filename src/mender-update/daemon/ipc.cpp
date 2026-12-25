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

#include <client_shared/conf.hpp>
#include <common/log.hpp>

namespace mender {
namespace update {
namespace daemon {
namespace ipc {

namespace conf = mender::client_shared::conf;
namespace log = mender::common::log;

static const string kInterface {"io.mender.Update1"};
static const string kInterfaceDescription {R"(# Control of the Mender update daemon.
interface io.mender.Update1

# Check for a new deployment now. Returns before the check is done.
method CheckUpdate() -> ()

# Send the inventory now. Returns before the inventory is sent.
method SendInventory() -> ()
)"};

const string kCheckUpdateMethod {kInterface + ".CheckUpdate"};
const string kSendInventoryMethod {kInterface + ".SendInventory"};

Server::Server(
	events::EventLoop &loop, function<void()> check_update, function<void()> send_inventory) :
	server_ {loop} {
	server_.SetServiceInfo(
		"Northern.tech", "mender-update", conf::kMenderVersion, "https://mender.io");
	server_.AddInterface(kInterface, kInterfaceDescription);
	server_.AddMethodHandler(
		kCheckUpdateMethod, [check_update](const varlink::MethodCall &, const varlink::Replier &) {
			log::Info("Deployment check requested");
			check_update();
			return varlink::Reply {};
		});
	server_.AddMethodHandler(
		kSendInventoryMethod,
		[send_inventory](const varlink::MethodCall &, const varlink::Replier &) {
			log::Info("Inventory update requested");
			send_inventory();
			return varlink::Reply {};
		});
}

} // namespace ipc
} // namespace daemon
} // namespace update
} // namespace mender
