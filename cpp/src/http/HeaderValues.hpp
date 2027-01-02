#pragma once

#include <string_view>

namespace http {

// Of Cache-Control, for what an identifier names, which never changes
// (HttpApi §20).
constexpr std::string_view immutable_cache_control = "public, max-age=31536000, immutable";
constexpr std::string_view connection_close_option = "close";
// Of Content-Encoding.
constexpr std::string_view deflate_encoding = "deflate";
// Of X-Content-Type-Options.
constexpr std::string_view nosniff_option = "nosniff";

} // namespace http
