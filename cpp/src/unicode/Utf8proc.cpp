#include "Utf8proc.hpp"

#include <cstdlib>
#include <memory>
#include <new>
#include <stdexcept>
#include <string>
#include <string_view>

#include <utf8proc.h>

using std::bad_alloc;
using std::free;
using std::invalid_argument;
using std::runtime_error;
using std::string;
using std::string_view;
using std::unique_ptr;

namespace {

// Frees what utf8proc_map() allocated.
struct MappedDeleter {
    void operator()(utf8proc_uint8_t* value) const noexcept {
        // utf8proc allocates with malloc(), and leaves its caller to free().
        // NOLINTNEXTLINE(cppcoreguidelines-no-malloc,cppcoreguidelines-owning-memory)
        free(value);
    }
};

using Mapped = unique_ptr<utf8proc_uint8_t, MappedDeleter>;

// Throws for an error utf8proc_map() returned.
[[noreturn]] void throw_failure(utf8proc_ssize_t error, string_view action) {
    if (UTF8PROC_ERROR_INVALIDUTF8 == error) {
        throw invalid_argument("Text to " + string(action) + " must be UTF-8");
    }

    if (UTF8PROC_ERROR_NOMEM == error) {
        throw bad_alloc();
    }

    throw runtime_error("Cannot " + string(action) + " text: " + utf8proc_errmsg(error));
}

} // namespace

namespace unicode {

string Utf8proc::map(string_view text, utf8proc_option_t options, string_view action) {
    utf8proc_uint8_t* output = nullptr;
    // utf8proc takes and gives text as unsigned char, which a char may be read
    // as.
    // NOLINTBEGIN(cppcoreguidelines-pro-type-reinterpret-cast)
    const auto size = utf8proc_map(reinterpret_cast<const utf8proc_uint8_t*>(text.data()),
                                   static_cast<utf8proc_ssize_t>(text.size()), &output, options);
    const Mapped mapped(output);

    if (size < 0) {
        throw_failure(size, action);
    }

    return {reinterpret_cast<const char*>(mapped.get()), static_cast<string::size_type>(size)};
    // NOLINTEND(cppcoreguidelines-pro-type-reinterpret-cast)
}

} // namespace unicode
