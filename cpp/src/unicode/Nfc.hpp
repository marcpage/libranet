#pragma once

#include <string>
#include <string_view>

namespace unicode {

// Unicode Normalization Form C (UAX #15).
class Nfc {
public:
    // Throws std::invalid_argument for text that is not UTF-8.
    [[nodiscard]] static std::string normalize(std::string_view text);

    Nfc() = delete;
    ~Nfc() = delete;
    Nfc(const Nfc&) = delete;
    Nfc& operator=(const Nfc&) = delete;
    Nfc(Nfc&&) = delete;
    Nfc& operator=(Nfc&&) = delete;
};

} // namespace unicode
