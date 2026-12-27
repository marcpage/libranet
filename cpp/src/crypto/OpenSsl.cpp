#include "OpenSsl.hpp"

#include <array>
#include <cstddef>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/types.h>
#include <openssl/x509.h>

using crypto::OpenSslBytes;
using crypto::OpenSslKey;
using std::array;
using std::byte;
using std::invalid_argument;
using std::out_of_range;
using std::runtime_error;
using std::size_t;
using std::string;
using std::string_view;
using std::vector;

namespace {

// A d2i function, which reads a key from where next points, and moves
// next past it. long, as the d2i functions take it:
// NOLINTNEXTLINE(google-runtime-int)
using KeyReader = EVP_PKEY* (*)(EVP_PKEY** key, const unsigned char** next, long length);

OpenSslKey read_key(const vector<byte>& der, KeyReader read, string_view what) {
    const auto* const start = OpenSslBytes::of(der);
    const auto* next = start;
    // NOLINTNEXTLINE(google-runtime-int)
    OpenSslKey key(read(nullptr, &next, static_cast<long>(der.size())));

    if (!key) {
        ERR_clear_error();
        throw invalid_argument(string(what));
    }

    if (static_cast<size_t>(next - start) != der.size()) {
        throw invalid_argument("Bytes after the key in its PEM");
    }

    return key;
}

// NOLINTNEXTLINE(google-runtime-int)
EVP_PKEY* d2i_rsa_public_key(EVP_PKEY** key, const unsigned char** next, long length) {
    return d2i_PublicKey(EVP_PKEY_RSA, key, next, length);
}

string describe(string_view what) {
    // ERR_error_string_n() writes at most this many characters, ending
    // with a null.
    constexpr auto error_text_size = 256;
    string description(what);
    const auto code = ERR_peek_last_error();

    if (code != 0) {
        array<char, error_text_size> text{};

        ERR_error_string_n(code, text.data(), text.size());
        description += ": ";
        description += text.data();
    }

    ERR_clear_error();
    return description;
}

} // namespace

namespace crypto {

// NOLINTBEGIN(cppcoreguidelines-pro-type-reinterpret-cast)
unsigned char* OpenSslBytes::of(vector<byte>& data) noexcept {
    return reinterpret_cast<unsigned char*>(data.data());
}

unsigned char* OpenSslBytes::of(vector<byte>& data, size_t offset) {
    if (offset > data.size()) {
        throw out_of_range("Past the end of the bytes");
    }

    // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic)
    return of(data) + offset;
}

const unsigned char* OpenSslBytes::of(const vector<byte>& data) noexcept {
    return reinterpret_cast<const unsigned char*>(data.data());
}

unsigned char* OpenSslBytes::of(string& text) noexcept {
    return reinterpret_cast<unsigned char*>(text.data());
}

const unsigned char* OpenSslBytes::of(string_view text) noexcept {
    return reinterpret_cast<const unsigned char*>(text.data());
}
// NOLINTEND(cppcoreguidelines-pro-type-reinterpret-cast)

OpenSslKey OpenSslDer::read_private_key(const vector<byte>& der) {
    return read_key(der, d2i_AutoPrivateKey, "Not a private key");
}

OpenSslKey OpenSslDer::read_public_key(const vector<byte>& der) {
    return read_key(der, d2i_PUBKEY, "Not a SubjectPublicKeyInfo public key");
}

OpenSslKey OpenSslDer::read_rsa_public_key(const vector<byte>& der) {
    return read_key(der, d2i_rsa_public_key, "Not a PKCS #1 public key");
}

OpenSslError::OpenSslError(string_view what)
    : runtime_error(describe(what)) {}

} // namespace crypto
