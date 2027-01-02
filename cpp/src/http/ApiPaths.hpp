#pragma once

#include <string_view>

namespace http {

// HttpApi §2.4, §5, §6, §10.5, §10.7, §11.5, §12.3, §13.3, §13.4.
constexpr std::string_view data_path_prefix = "/data/";
constexpr std::string_view search_path_prefix = "/data/search/";
constexpr std::string_view client_path = "/data/client";
constexpr std::string_view nodes_path = "/data/nodes";
constexpr std::string_view seek_path = "/data/seek";
constexpr std::string_view signed_path_prefix = "/data/signed/";
constexpr std::string_view store_path_prefix = "/data/store/";
constexpr std::string_view bundles_path = "/data/bundles";
constexpr std::string_view applications_path = "/data/applications";

// HttpApi §2.3: /config listens at config_listen_host alone.
constexpr std::string_view config_path = "/config";
constexpr std::string_view config_api_path = "/config/api";
constexpr std::string_view config_listen_host = "127.0.0.1";

} // namespace http
