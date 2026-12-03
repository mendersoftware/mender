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

#include <api/client.hpp>

#include <common/error.hpp>
#include <common/expected.hpp>
#include <common/http.hpp>
#include <common/log.hpp>

namespace mender {
namespace api {

namespace error = mender::common::error;
namespace expected = mender::common::expected;
namespace http = mender::common::http;
namespace log = mender::common::log;

http::ExpectedOutgoingRequestPtr APIRequest::WithAuthData(const auth::AuthData &auth_data) {
	if (auth_data.server_url == "") {
		if (auth_data.token != "") {
			return expected::unexpected(
				auth::MakeError(auth::APIError, "Token did not come with a server URL"));
		} else {
			return expected::unexpected(
				auth::MakeError(auth::UnauthorizedError, "Cannot submit API request"));
		}
	}

	auto out_req = make_shared<http::OutgoingRequest>(*this);
	if (auth_data.token != "") {
		out_req->SetHeader("Authorization", "Bearer " + auth_data.token);
	}
	auto err = out_req->SetAddress(http::JoinUrl(auth_data.server_url, address_.path));
	if (err != error::NoError) {
		return expected::unexpected(err);
	}
	return out_req;
}

void HTTPClient::AsyncCall(
	APIRequestPtr req, http::ResponseHandler header_handler, http::ResponseHandler body_handler) {
	// If the first request fails with 401, we need to get a new token and then
	// try again with the new token. We should avoid using the same
	// OutgoingRequest object for the two different requests, hence a copy and a
	// different handler using the copy instead of the original OutgoingRequest
	// given.
	auto reauth_req = make_shared<APIRequest>(*req);

	// 413 and 429 are handled by the header handler. Don't call the body
	// handler for them, neither for the first request nor for the request
	// repeated after reauthentication, otherwise the same response is reported
	// twice.
	body_handler = [body_handler](http::ExpectedIncomingResponsePtr ex_resp) {
		if (ex_resp) {
			auto status = ex_resp.value()->GetStatusCode();
			if (status == http::StatusRequestBodyTooLarge
				|| status == http::StatusTooManyRequests) {
				return;
			}
		}
		body_handler(ex_resp);
	};

	auto reauthenticated_handler =
		[this, reauth_req, header_handler, body_handler](auth::ExpectedAuthData ex_auth_data) {
			if (!ex_auth_data) {
				log::Error("Failed to obtain authentication credentials");
				event_loop_.Post([header_handler, ex_auth_data]() {
					error::Error err = ex_auth_data.error();
					header_handler(expected::unexpected(err));
				});
				return;
			}
			auto ex_req = reauth_req->WithAuthData(ex_auth_data.value());
			if (!ex_req) {
				log::Error("Failed to set new authentication data on HTTP request");
				auto err = ex_req.error();
				event_loop_.Post([header_handler, err]() {
					error::Error err_copy {err};
					header_handler(expected::unexpected(err_copy));
				});
				return;
			}

			auto err = http_client_.AsyncCall(ex_req.value(), header_handler, body_handler);
			if (err != error::NoError) {
				log::Error("Failed to schedule an HTTP request with the new token");
				event_loop_.Post([header_handler, err]() {
					error::Error err_copy {err};
					header_handler(expected::unexpected(err_copy));
				});
				return;
			}
		};

	authenticator_.WithToken([this, req, header_handler, body_handler, reauthenticated_handler](
								 auth::ExpectedAuthData ex_auth_data) {
		if (!ex_auth_data) {
			log::Error("Failed to obtain authentication credentials");
			event_loop_.Post([header_handler, ex_auth_data]() {
				error::Error err = ex_auth_data.error();
				header_handler(expected::unexpected(err));
			});
			return;
		}
		auto ex_req = req->WithAuthData(ex_auth_data.value());
		if (!ex_req) {
			log::Error("Failed to set new authentication data on HTTP request");
			auto err = ex_req.error();
			event_loop_.Post([header_handler, err]() {
				error::Error err_copy {err};
				header_handler(expected::unexpected(err_copy));
			});
			return;
		}
		auto err = http_client_.AsyncCall(
			ex_req.value(),
			[this, header_handler, reauthenticated_handler](
				http::ExpectedIncomingResponsePtr ex_resp) {
				if (!ex_resp) {
					header_handler(ex_resp);
					return;
				}
				auto resp = ex_resp.value();
				auto status = resp->GetStatusCode();
				if (status != http::StatusUnauthorized) {
					header_handler(ex_resp);
					return;
				}
				log::Debug(
					"Got " + to_string(http::StatusUnauthorized)
					+ " from the server, expiring token");
				authenticator_.ExpireToken();
				authenticator_.WithToken(reauthenticated_handler);
			},
			[body_handler](http::ExpectedIncomingResponsePtr ex_resp) {
				// 401 is handled by the header handler above (reauthenticate and
				// repeat the request). Don't call the body handler.
				if (ex_resp && ex_resp.value()->GetStatusCode() == http::StatusUnauthorized) {
					return;
				}
				body_handler(ex_resp);
			});
		if (err != error::NoError) {
			log::Error("Failed to schedule an HTTP request with an existing new token");
			event_loop_.Post([header_handler, err]() {
				error::Error err_copy {err};
				header_handler(expected::unexpected(err_copy));
			});
			return;
		}
	});
}

} // namespace api
} // namespace mender
