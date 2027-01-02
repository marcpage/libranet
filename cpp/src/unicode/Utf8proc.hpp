#pragma once

#include <string>
#include <string_view>

#include <utf8proc.h>

namespace unicode {

class Utf8proc {
public:
    // Text as utf8proc maps it with options. Throws std::invalid_argument for
    // text that is not UTF-8. action is what errors say was being done, as in
    // "normalize".
    [[nodiscard]] static std::string map(std::string_view text, utf8proc_option_t options,
                                         std::string_view action);

    Utf8proc() = delete;
    ~Utf8proc() = delete;
    Utf8proc(const Utf8proc&) = delete;
    Utf8proc& operator=(const Utf8proc&) = delete;
    Utf8proc(Utf8proc&&) = delete;
    Utf8proc& operator=(Utf8proc&&) = delete;
};

} // namespace unicode
