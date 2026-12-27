#pragma once

#include <string_view>

namespace http {

constexpr std::string_view accept_ranges_header = "Accept-Ranges";
constexpr std::string_view allow_header = "Allow";
constexpr std::string_view authorization_header = "Authorization";
constexpr std::string_view cache_control_header = "Cache-Control";
constexpr std::string_view connection_header = "Connection";
constexpr std::string_view content_digest_header = "Content-Digest";
constexpr std::string_view content_encoding_header = "Content-Encoding";
constexpr std::string_view content_length_header = "Content-Length";
constexpr std::string_view content_range_header = "Content-Range";
constexpr std::string_view content_security_policy_header = "Content-Security-Policy";
constexpr std::string_view content_type_header = "Content-Type";
constexpr std::string_view etag_header = "ETag";
constexpr std::string_view host_header = "Host";
constexpr std::string_view if_match_header = "If-Match";
constexpr std::string_view if_range_header = "If-Range";
constexpr std::string_view location_header = "Location";
constexpr std::string_view origin_header = "Origin";
constexpr std::string_view range_header = "Range";
constexpr std::string_view referer_header = "Referer";
constexpr std::string_view retry_after_header = "Retry-After";
constexpr std::string_view sec_fetch_dest_header = "Sec-Fetch-Dest";
constexpr std::string_view sec_fetch_mode_header = "Sec-Fetch-Mode";
constexpr std::string_view sec_fetch_site_header = "Sec-Fetch-Site";
constexpr std::string_view signature_header = "Signature";
constexpr std::string_view signature_input_header = "Signature-Input";
constexpr std::string_view transfer_encoding_header = "Transfer-Encoding";
constexpr std::string_view www_authenticate_header = "WWW-Authenticate";
constexpr std::string_view x_content_type_options_header = "X-Content-Type-Options";

// Those that grant another origin's page a request (the WHATWG Fetch
// Standard's CORS protocol, and W3C Private Network Access).
constexpr std::string_view access_control_allow_credentials_header =
    "Access-Control-Allow-Credentials";
constexpr std::string_view access_control_allow_headers_header = "Access-Control-Allow-Headers";
constexpr std::string_view access_control_allow_methods_header = "Access-Control-Allow-Methods";
constexpr std::string_view access_control_allow_origin_header = "Access-Control-Allow-Origin";
constexpr std::string_view access_control_allow_private_network_header =
    "Access-Control-Allow-Private-Network";
constexpr std::string_view access_control_expose_headers_header = "Access-Control-Expose-Headers";
constexpr std::string_view access_control_max_age_header = "Access-Control-Max-Age";

// The node's own: the target of the request an answer answers, and how many
// more nodes a search may be passed on through (HttpApi §18, §6).
constexpr std::string_view request_path_header = "X-Request-Path";
constexpr std::string_view search_relays_header = "X-Search-Relays";

} // namespace http
