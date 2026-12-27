#pragma once

#include <cstddef>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <openssl/evp.h>
#include <openssl/types.h>

namespace crypto {

// OpenSSL takes bytes as unsigned char, and this library keeps them as
// std::byte or char. Each of the three may be read as any other, so a
// pointer to one is passed to OpenSSL as a pointer to unsigned char.
class OpenSslBytes {
public:
    [[nodiscard]] static unsigned char* of(std::vector<std::byte>& data) noexcept;
    // Where OpenSSL is to write offset bytes into data, which may be its end.
    [[nodiscard]] static unsigned char* of(std::vector<std::byte>& data, std::size_t offset);
    [[nodiscard]] static const unsigned char* of(const std::vector<std::byte>& data) noexcept;
    [[nodiscard]] static unsigned char* of(std::string& text) noexcept;
    [[nodiscard]] static const unsigned char* of(std::string_view text) noexcept;

    OpenSslBytes() = delete;
    ~OpenSslBytes() = delete;
    OpenSslBytes(const OpenSslBytes&) = delete;
    OpenSslBytes& operator=(const OpenSslBytes&) = delete;
    OpenSslBytes(OpenSslBytes&&) = delete;
    OpenSslBytes& operator=(OpenSslBytes&&) = delete;
};

// Frees an OpenSSL object with the function OpenSSL gives for its type.
template<typename Type, void (*free_object)(Type*)>
class OpenSslFree {
public:
    void operator()(Type* object) const noexcept;
};

// An OpenSSL object, freed when it goes out of scope.
template<typename Type, void (*free_object)(Type*)>
using OpenSslObject = std::unique_ptr<Type, OpenSslFree<Type, free_object>>;

// An OpenSSL key, freed when it goes out of scope.
using OpenSslKey = OpenSslObject<EVP_PKEY, EVP_PKEY_free>;

// Keys and other OpenSSL objects in DER, the binary form that PEM wraps. A
// key is read from all of the bytes given: bytes after it are refused.
class OpenSslDer {
public:
    // What an i2d function writes: the DER encoding of object.
    template<typename Type>
    [[nodiscard]] static std::vector<std::byte> write(const Type* object,
                                                      int (*encode)(const Type*, unsigned char**));

    // A private key in PKCS #8, or in an older form of its type's own, such
    // as PKCS #1 for RSA.
    [[nodiscard]] static OpenSslKey read_private_key(const std::vector<std::byte>& der);
    // A public key in SubjectPublicKeyInfo.
    [[nodiscard]] static OpenSslKey read_public_key(const std::vector<std::byte>& der);
    // An RSA public key in PKCS #1.
    [[nodiscard]] static OpenSslKey read_rsa_public_key(const std::vector<std::byte>& der);

    OpenSslDer() = delete;
    ~OpenSslDer() = delete;
    OpenSslDer(const OpenSslDer&) = delete;
    OpenSslDer& operator=(const OpenSslDer&) = delete;
    OpenSslDer(OpenSslDer&&) = delete;
    OpenSslDer& operator=(OpenSslDer&&) = delete;

private:
    // A d2i function, which reads a key from where next points, and moves
    // next past it. long, as the d2i functions take it:
    // NOLINTNEXTLINE(google-runtime-int)
    using KeyReader = EVP_PKEY* (*)(EVP_PKEY** key, const unsigned char** next, long length);

    [[nodiscard]] static OpenSslKey _read_key(const std::vector<std::byte>& der, KeyReader read,
                                              std::string_view what);
    // NOLINTNEXTLINE(google-runtime-int)
    static EVP_PKEY* _d2i_rsa_public_key(EVP_PKEY** key, const unsigned char** next, long length);
};

// A failed OpenSSL call: what was being done, and the last error OpenSSL
// queued for this thread. Making one clears the queue, so that a later
// failure does not report this one's errors.
class OpenSslError : public std::runtime_error {
public:
    explicit OpenSslError(std::string_view what);

private:
    [[nodiscard]] static std::string _describe(std::string_view what);
};

template<typename Type, void (*free_object)(Type*)>
inline void OpenSslFree<Type, free_object>::operator()(Type* object) const noexcept {
    free_object(object);
}

template<typename Type>
inline std::vector<std::byte> OpenSslDer::write(const Type* object,
                                                int (*encode)(const Type*, unsigned char**)) {
    const auto length = encode(object, nullptr);

    if (length <= 0) {
        throw OpenSslError("Failed to encode in DER");
    }

    std::vector<std::byte> bytes(static_cast<std::size_t>(length));
    auto* next = OpenSslBytes::of(bytes);

    if (encode(object, &next) != length) {
        throw OpenSslError("Failed to encode in DER");
    }

    return bytes;
}

} // namespace crypto
