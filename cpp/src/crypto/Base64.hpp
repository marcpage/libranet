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
};

} // namespace crypto
