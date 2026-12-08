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

#include <string>
#include <vector>
#include <common/error.hpp>
#include <common/expected.hpp>
#include <common/device_tier.hpp>

#ifndef MENDER_COMMON_CONFIG_PARSER_HPP
#define MENDER_COMMON_CONFIG_PARSER_HPP

namespace mender {
namespace client_shared {
namespace config_parser {

using namespace std;

using mender::common::expected::ExpectedBool;

namespace error = mender::common::error;
namespace device_tier = mender::common::device_tier;

/** HttpsClient holds the configuration for the client side mTLS
	configuration */
struct HttpsClient {
	string certificate;
	string key;
	string ssl_engine;
};

/** Security structure holds the configuration for the client Added for MEN-3924
	in order to provide a way to specify PKI params outside HttpsClient. */
struct ClientSecurity {
	string auth_private_key;
	string ssl_engine;
};

/** Server entry from the `Servers` list. The tenant token, if set, overrides the global
	`TenantToken` when authenticating with this server. */
struct Server {
	string url;
	string tenant_token;

	bool operator==(const Server &other) const {
		return url == other.url && tenant_token == other.tenant_token;
	}
};

/** Connectivity parameters. This option was removed in Mender 	v4.0.0, where we don't make use
	of HTTP Keep-Alive so there is no need to disable it or configure it. */
// struct ClientConnectivity {
//        bool disable_keep_alive = false;
//        // Removed in Mender v4.0.0, because we don't have a connection cache there.
//        // int idle_conn_timeout_seconds = 0;
// };

enum ConfigParserErrorCode {
	NoError = 0,
	ValidationError,
	DeviceTierError,
};

class ConfigParserErrorCategoryClass : public std::error_category {
public:
	const char *name() const noexcept override;
	string message(int code) const override;
};
extern const ConfigParserErrorCategoryClass ConfigParserErrorCategory;

error::Error MakeError(ConfigParserErrorCode code, const string &msg);

class MenderConfigFromFile {
public:
	/** Path to the public key used to verify signed updates.  Only one of
		artifact_verify_key/artifact_verify_keys can be specified. This key still exists in
		the config, but we automatically "promote" this field to the `artifact_verify_keys`
		field, as long as only one is set.*/
	// string artifact_verify_key;

	/** List of verification keys for verifying signed updates.
		Starting in order from the first key in the list,
		each key will try to verify the artifact until one succeeds.
		Only one of artifact_verify_key/artifact_verify_keys can be specified. */
	vector<string> artifact_verify_keys;

	/** HTTPS client parameters */
	HttpsClient https_client;

	/** Security parameters */
	ClientSecurity security;

	/** Connectivity parameters. This option was removed in Mender 	v4.0.0, where we don't make use
		of HTTP Keep-Alive so there is no need to disable it or configure it. */
	// ClientConnectivity connectivity;

	/** Rootfs device paths. These are not parsed by the client anymore, since rootfs updates
		are now handled by an update module. But for historical reasons, they still share config
		files, so these options can still be in the file. */
	// string rootfs_part_A;
	// string rootfs_part_B;

	/** Command to set active partition. These are not parsed by the client anymore, since
		rootfs updates are now handled by an update module, which doesn't care about these
		options. */
	// string boot_utilities_set_active_part;

	/** Command to get the partition which will boot next. These are not parsed by the client
		anymore, since rootfs updates are now handled by an update module, which doesn't care
		about these options. */
	// string boot_utilities_get_next_active_part;

	/** Path to the device type file */
	string device_type_file;

	/** DBus configuration. This option was removed in Mender v4.0.0, where we use two daemons
		and are totally reliant on DBus to communicate between them. */
	// bool dbus_enabled = true;

	/** Expiration timeout for the control map. The Update Control feature has been removed from
		the C++ client. */
	// int update_control_map_expiration_time_seconds = 0;

	/** Expiration timeout for the control map when just booted. The Update Control feature has
		been removed from the C++ client. */
	// int update_control_map_boot_expiration_time_seconds = 600; // 10 min

	/** Poll interval for checking for new updates */
	int update_poll_interval_seconds = 1800;

	/** Poll interval for periodically sending inventory data */
	int inventory_poll_interval_seconds = 28800;

	/** Skip CA certificate validation */
	bool skip_verify = false;

	/** Global retry polling max interval for fetching update, authorize wait and update status.
	 * Defaults to 300s; the retry backoff starts at 60s and is capped at this value. If set below
	 * 60, retries use that value as a fixed interval without backoff. */
	int retry_poll_interval_seconds = 300;

	/** Global max retry poll count */
	int retry_poll_count = 0;

	/* State script parameters */
	int state_script_timeout_seconds = 3600;       // 1 hour
	int state_script_retry_timeout_seconds = 1800; // 30 min

	/** Interval for rerunning state script that return "retry" error code. */
	int state_script_retry_interval_seconds = 60;

	/* Update module parameters */
	/** The timeout for the execution of the update module, after which it will
		be killed. */
	int module_timeout_seconds = 14400; // 4 hours

	/** Path to server SSL certificate */
	string server_certificate;

	/** Server URL (For single server conf). This option still exists in the config file, but we
		are automatically "promoting" it to the `servers` list during parsing, as long as only
		one of them is set. */
	// string server_url;

	/** Path to deployment log file */
	string update_log_path;

	/** Server JWT TenantToken */
	string tenant_token;

	/** Device tier classification */
	string device_tier = device_tier::kStandard;

	/** List of available servers, to which client can fall over */
	vector<Server> servers;

	/** Log level which takes effect right before daemon startup */
	string daemon_log_level;

	/** Number of times an interrupted download continuation should be attempted */
	static constexpr int kRetry_download_count_default = 10;
	static constexpr int kRetry_download_count_min = 1;
	static constexpr int kRetry_download_count_max = 10000;
	int retry_download_count = kRetry_download_count_default;

	/** Deadline for establishing the TCP connection to a server, or to the proxy if one is used,
		shared by all of its resolved addresses. See `http::ClientConfig::connect_timeout_seconds`
		for exactly what it covers. Without it, connecting is bounded only by the OS TCP connect
		timeout, about two minutes on Linux, when no resolved address answers. */
	static constexpr int kHttp_connect_timeout_seconds_default = 30;
	int http_connect_timeout_seconds = kHttp_connect_timeout_seconds_default;

	/** States the daemon pauses a deployment before */
	vector<string> pause_before;

	/**
	 * Loads values from the given file and overrides the current values of the
	 * respective above fields with them.
	 *
	 * @return whether some new values were actually applied or not
	 * @note Invalid JSON data is ignored -- the whole file if it's not a valid
	 *       JSON file and if it is then extra fields are ignored and fields of
	 *       unexpected types are ignored too.
	 */
	ExpectedBool LoadFile(const string &path);

	void Reset();

private:
	bool artifact_verify_keys_field_used_ {false};
	bool servers_field_used_ {false};
};

} // namespace config_parser
} // namespace client_shared
} // namespace mender

#endif // MENDER_COMMON_CONFIG_PARSER_HPP
