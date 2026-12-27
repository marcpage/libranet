#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace crypto {

class Base64 {
public:
    [[nodiscard]] static std::string encode(const std::vector<std::byte>& data);
    [[nodiscard]] static std::string encode(std::string_view data);
    [[nodiscard]] static std::vector<std::byte> decode(std::string_view encoded_string);

    Base64() = delete;
    ~Base64() = delete;
    Base64(const Base64&) = delete;
    Base64& operator=(const Base64&) = delete;
    Base64(Base64&&) = delete;
    Base64& operator=(Base64&&) = delete;

private:
    static constexpr std::string_view characters = "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
                                                   "abcdefghijklmnopqrstuvwxyz0123456789+/";

    // Each group of 3 bytes is written as 4 characters of 6 bits each.
    static constexpr std::size_t bits_per_character = 6;
    static constexpr std::size_t bytes_per_group = 3;
    static constexpr std::size_t characters_per_group = 4;
    static constexpr unsigned int byte_mask = 0xFFU;
    static constexpr unsigned int character_mask = 0x3FU;
    static constexpr char padding = '=';
    // What _character_value() gives for padding.
    static constexpr int padding_value = -1;

    [[nodiscard]] static int _character_value(char character);
};

} // namespace crypto
