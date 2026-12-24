#if __APPLE__

#include "Nfc.hpp"

#include <stdexcept>
#include <string>
#include <string_view>

#include <CoreFoundation/CFBase.h>
#include <CoreFoundation/CFData.h>
#include <CoreFoundation/CFString.h>

#include "crypto/CFBytes.hpp"
#include "crypto/CFObject.hpp"

using crypto::CFBytes;
using crypto::CFObject;
using std::invalid_argument;
using std::runtime_error;
using std::string;
using std::string_view;

namespace {

// Put before the text while Core Foundation has it, which drops a byte order
// mark that UTF-8 starts with. It composes with nothing, so the text after it
// normalizes as it would alone.
constexpr string_view guard = "\n";

// Throws runtime_error if Core Foundation could not make object.
template<typename CFType>
void assert_made(const CFObject<CFType>& object) {
    if (!object) {
        throw runtime_error("Core Foundation cannot normalize text");
    }
}

// Core Foundation's string of UTF-8 text, which it can change. Throws
// invalid_argument for text that is not UTF-8.
CFObject<CFMutableStringRef> mutable_string_of(const string& text) {
    using String = CFObject<CFStringRef>;
    using MutableString = CFObject<CFMutableStringRef>;

    const auto data = CFBytes::of(text);

    assert_made(data);

    const String decoded(
        CFStringCreateFromExternalRepresentation(kCFAllocatorDefault, data, kCFStringEncodingUTF8),
        String::Policy::TakeOwnership);

    if (!decoded) {
        throw invalid_argument("Text to normalize must be UTF-8");
    }

    MutableString copy(CFStringCreateMutableCopy(kCFAllocatorDefault, 0, decoded),
                       MutableString::Policy::TakeOwnership);

    assert_made(copy);
    return copy;
}

} // namespace

namespace unicode {

string Nfc::normalize(string_view text) {
    using Data = CFObject<CFDataRef>;

    const auto characters = mutable_string_of(string(guard).append(text));

    CFStringNormalize(characters, kCFStringNormalizationFormC);

    const Data encoded(CFStringCreateExternalRepresentation(kCFAllocatorDefault, characters,
                                                            kCFStringEncodingUTF8, 0),
                       Data::Policy::TakeOwnership);

    assert_made(encoded);
    return CFBytes::text_in(encoded).substr(guard.size());
}

} // namespace unicode

#endif // __APPLE__
