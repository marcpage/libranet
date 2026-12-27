#pragma once

#include <string_view>

namespace http {

// Request methods (RFC 9110 §9.3, and RFC 5789 for PATCH).
constexpr std::string_view get_method = "GET";
constexpr std::string_view head_method = "HEAD";
constexpr std::string_view post_method = "POST";
constexpr std::string_view put_method = "PUT";
constexpr std::string_view delete_method = "DELETE";
constexpr std::string_view patch_method = "PATCH";

} // namespace http
