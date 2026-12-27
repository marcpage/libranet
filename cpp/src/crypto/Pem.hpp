#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace crypto {

class Pem {
public:
    struct Unwrapped {
        std::string label;
        std::vector<std::byte> der_bytes;
    };

    [[nodiscard]] static std::string wrap(std::string_view label,
                                          const std::vector<std::byte>& der_bytes);
    [[nodiscard]] static std::string wrap(std::string_view label, std::string_view der_string);
    [[nodiscard]] static Unwrapped unwrap(std::string_view pem_string);

    Pem() = delete;
    ~Pem() = delete;
    Pem(const Pem&) = delete;
    Pem& operator=(const Pem&) = delete;
    Pem(Pem&&) = delete;
    Pem& operator=(Pem&&) = delete;
};

} // namespace crypto
