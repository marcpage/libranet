#if __APPLE__

#include "CFBytes.hpp"

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include <CoreFoundation/CFBase.h>
#include <CoreFoundation/CFData.h>
#include <MacTypes.h>

#include "CFObject.hpp"

using crypto::CFObject;
using std::byte;
using std::size_t;
using std::string;
using std::string_view;
using std::vector;

namespace {

CFObject<CFDataRef> copy_of(const UInt8* start, size_t size) {
    return CFObject<CFDataRef>(CFDataCreate(kCFAllocatorDefault, start, static_cast<CFIndex>(size)),
                               CFObject<CFDataRef>::Policy::TakeOwnership);
}

} // namespace

namespace crypto {

// Core Foundation keeps bytes as UInt8, and this library as std::byte or char,
// each of which may be read as any other.
// NOLINTBEGIN(cppcoreguidelines-pro-type-reinterpret-cast)
// NOLINTBEGIN(cppcoreguidelines-pro-bounds-pointer-arithmetic)
CFObject<CFDataRef> CFBytes::of(const vector<byte>& bytes) {
    return copy_of(reinterpret_cast<const UInt8*>(bytes.data()), bytes.size());
}

CFObject<CFDataRef> CFBytes::of(string_view text) {
    return copy_of(reinterpret_cast<const UInt8*>(text.data()), text.size());
}

vector<byte> CFBytes::bytes_in(CFDataRef data) {
    const auto* start = reinterpret_cast<const byte*>(CFDataGetBytePtr(data));

    return {start, start + CFDataGetLength(data)};
}

string CFBytes::text_in(CFDataRef data) {
    return {reinterpret_cast<const char*>(CFDataGetBytePtr(data)),
            static_cast<size_t>(CFDataGetLength(data))};
}
// NOLINTEND(cppcoreguidelines-pro-bounds-pointer-arithmetic)
// NOLINTEND(cppcoreguidelines-pro-type-reinterpret-cast)

} // namespace crypto

#endif // __APPLE__
