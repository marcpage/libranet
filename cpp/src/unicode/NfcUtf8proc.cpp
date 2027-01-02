#if !__APPLE__

#include "Nfc.hpp"

#include <string>
#include <string_view>

#include <utf8proc.h>

#include "Utf8proc.hpp"

using std::string;
using std::string_view;
using unicode::Utf8proc;

namespace unicode {

string Nfc::normalize(string_view text) {
    // As utf8proc_NFC() asks, but that stops at a NUL. The enum's values are
    // flags, made to be combined.
    // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange)
    constexpr auto options = static_cast<utf8proc_option_t>(UTF8PROC_STABLE | UTF8PROC_COMPOSE);

    return Utf8proc::map(text, options, "normalize");
}

} // namespace unicode

#endif // !__APPLE__
