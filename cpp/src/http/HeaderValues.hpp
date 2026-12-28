#pragma once

#include <string_view>

namespace http {

// Of Cache-Control, for what an identifier names, which never changes
// (HttpApi §20).
constexpr std::string_view cached_for_good = "public, max-age=31536000, immutable";
// Of Connection.
constexpr std::string_view close_option = "close";
// Of Content-Encoding.
constexpr std::string_view deflate_encoding = "deflate";

} // namespace http
