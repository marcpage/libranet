#pragma once

#if __APPLE__

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include <CoreFoundation/CoreFoundation.h>

#include "CFObject.hpp"

namespace crypto {

// Core Foundation's data, made from and read as the bytes and text this
// library keeps.
class CFBytes {
public:
    // New data holding a copy of bytes or text; empty if Core Foundation
    // cannot make it.
    [[nodiscard]] static CFObject<CFDataRef> of(const std::vector<std::byte>& bytes);
    [[nodiscard]] static CFObject<CFDataRef> of(std::string_view text);
    // A copy of what data holds.
    [[nodiscard]] static std::vector<std::byte> bytes_in(CFDataRef data);
    [[nodiscard]] static std::string text_in(CFDataRef data);

    CFBytes() = delete;
    ~CFBytes() = delete;
    CFBytes(const CFBytes&) = delete;
    CFBytes& operator=(const CFBytes&) = delete;
    CFBytes(CFBytes&&) = delete;
    CFBytes& operator=(CFBytes&&) = delete;

private:
    [[nodiscard]] static CFObject<CFDataRef> _copy(const UInt8* start, std::size_t size);
};

} // namespace crypto

#endif // __APPLE__
