#include "CaseFold.hpp"

#include <string>
#include <string_view>

#include <utf8proc.h>

#include "Utf8proc.hpp"

using std::string;
using std::string_view;
using unicode::Utf8proc;

namespace unicode {

string CaseFold::fold(string_view text) {
    // utf8proc rather than Core Foundation on macOS too: theirs differ for
    // Cherokee and some Cyrillic letters, and every node must fold alike.
    return Utf8proc::map(text, UTF8PROC_CASEFOLD, "fold");
}

} // namespace unicode
