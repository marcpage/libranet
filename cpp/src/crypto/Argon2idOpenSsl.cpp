#include "Argon2idOpenSsl.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include <openssl/core_names.h>
#include <openssl/crypto.h>
#include <openssl/kdf.h>
#include <openssl/params.h>
#include <openssl/rand.h>
#include <openssl/types.h>

#include "Base64.hpp"
#include "IPasswordHasher.hpp"
#include "OpenSsl.hpp"
#include "logger/Logger.hpp"
#include "types/Constants.hpp"
#include "types/Converter.hpp"

using crypto::Argon2idOpenSsl;
using crypto::Base64;
using crypto::OpenSslBytes;
using crypto::OpenSslError;
using crypto::OpenSslObject;
using std::array;
using std::byte;
using std::invalid_argument;
using std::nullopt;
using std::optional;
using std::out_of_range;
using std::size_t;
using std::string;
using std::string_view;
using std::uint32_t;
using types::Converter;
using types::decimal_digits;

namespace {

using Data = Argon2idOpenSsl::Data;

// What a hash is made with, besides the password.
struct Parameters {
    uint32_t memory_cost_kib = 0;
    uint32_t iterations = 0;
    uint32_t parallelism = 0;
    Data salt;
};

// Read from or written as a PHC string.
class PhcString {
public:
    [[nodiscard]] static optional<PhcString> parse(string_view text);

    PhcString(Parameters parameters, Data hash);

    [[nodiscard]] string to_string() const;
    [[nodiscard]] bool matches(string_view password) const;

private:
    // How every PHC string this reads or writes starts: Argon2id, at
    // version 0x13, the only version OpenSSL's Argon2id makes.
    static constexpr string_view prefix = "$argon2id$v=19$m=";

    Parameters m_parameters;
    Data m_hash;
};

Data derive(string_view password, const Parameters& parameters, size_t hash_length) {
    const OpenSslObject<EVP_KDF, EVP_KDF_free> kdf(EVP_KDF_fetch(nullptr, "ARGON2ID", nullptr));

    if (!kdf) {
        throw OpenSslError("OpenSSL has no Argon2id");
    }

    const OpenSslObject<EVP_KDF_CTX, EVP_KDF_CTX_free> context(EVP_KDF_CTX_new(kdf.get()));

    if (!context) {
        throw OpenSslError("Failed to start Argon2id");
    }

    // OSSL_PARAM takes pointers to what is not const, though OpenSSL only
    // reads what a parameter given to it points to. The lanes are computed
    // one after another, on this thread; they change the hash, but how many
    // threads compute them does not.
    auto memory = parameters.memory_cost_kib;
    auto passes = parameters.iterations;
    auto lanes = parameters.parallelism;
    // NOLINTBEGIN(cppcoreguidelines-pro-type-const-cast)
    array arguments{
        OSSL_PARAM_construct_octet_string(OSSL_KDF_PARAM_PASSWORD,
                                          const_cast<char*>(password.data()), password.size()),
        OSSL_PARAM_construct_octet_string(OSSL_KDF_PARAM_SALT,
                                          const_cast<byte*>(parameters.salt.data()),
                                          parameters.salt.size()),
        OSSL_PARAM_construct_uint32(OSSL_KDF_PARAM_ITER, &passes),
        OSSL_PARAM_construct_uint32(OSSL_KDF_PARAM_ARGON2_MEMCOST, &memory),
        OSSL_PARAM_construct_uint32(OSSL_KDF_PARAM_ARGON2_LANES, &lanes),
        OSSL_PARAM_construct_end(),
    };
    // NOLINTEND(cppcoreguidelines-pro-type-const-cast)
    Data derived(hash_length);

    if (EVP_KDF_derive(context.get(), OpenSslBytes::of(derived), derived.size(), arguments.data())
        != 1) {
        throw OpenSslError("Argon2id failed");
    }

    return derived;
}

// Moves past expected at the start of text, if it is there.
bool skip(string_view& text, string_view expected) {
    if (text.substr(0, expected.size()) != expected) {
        return false;
    }

    text.remove_prefix(expected.size());
    return true;
}

// Reads label at the start of text and the decimal digits after it, and moves
// past them. There must be at least one digit, and the number they make must
// fit in 32 bits.
optional<uint32_t> read_number(string_view& text, string_view label) {
    if (!skip(text, label)) {
        return nullopt;
    }

    const auto digits = text.substr(0, text.find_first_not_of(decimal_digits));

    try {
        const auto number = Converter::parse_decimal<uint32_t>(digits);

        text.remove_prefix(digits.size());
        return number;
    } catch (const invalid_argument& error) {
        lDebug << "Not a cost of an Argon2id hash:" << error.what();
        return nullopt;
    } catch (const out_of_range& error) {
        lDebug << "Not a cost of an Argon2id hash:" << error.what();
        return nullopt;
    }
}

// Base64 without padding, as PHC strings have it.
optional<Data> read_base64(string_view text) {
    constexpr size_t group_size = 4;

    if (text.empty() || text.find('=') != string_view::npos
        || 1 == text.size() % group_size) {
        return nullopt;
    }

    string padded(text);

    padded.append((group_size - (padded.size() % group_size)) % group_size, '=');

    try {
        return Base64::decode(padded);
    } catch (const invalid_argument& error) {
        lDebug << "Not the base64 of an Argon2id hash:" << error.what();
        return nullopt;
    }
}

string base64_of(const Data& data) {
    auto text = Base64::encode(data);

    text.erase(text.find_last_not_of('=') + 1);
    return text;
}

PhcString::PhcString(Parameters parameters, Data hash)
    : m_parameters(std::move(parameters)), m_hash(std::move(hash)) {}

optional<PhcString> PhcString::parse(string_view text) {
    const auto memory_cost_kib = read_number(text, prefix);
    const auto iterations = read_number(text, ",t=");
    const auto parallelism = read_number(text, ",p=");

    if (!memory_cost_kib || !iterations || !parallelism || !skip(text, "$")) {
        return nullopt;
    }

    const auto separator = text.find('$');

    if (string_view::npos == separator) {
        return nullopt;
    }

    auto salt = read_base64(text.substr(0, separator));
    auto hash = read_base64(text.substr(separator + 1));

    if (!salt || !hash) {
        return nullopt;
    }

    return PhcString({*memory_cost_kib, *iterations, *parallelism, std::move(*salt)},
                     std::move(*hash));
}

string PhcString::to_string() const {
    return string(prefix) + std::to_string(m_parameters.memory_cost_kib)
           + ",t=" + std::to_string(m_parameters.iterations)
           + ",p=" + std::to_string(m_parameters.parallelism)
           + "$" + base64_of(m_parameters.salt) + "$" + base64_of(m_hash);
}

// Whether password makes this hash, compared in constant time.
bool PhcString::matches(string_view password) const {
    Data computed;

    try {
        computed = derive(password, m_parameters, m_hash.size());
    } catch (const OpenSslError& error) {
        // Costs OpenSSL turns down, such as less memory than the lanes need.
        lDebug << "Could not check a password:" << error.what();
        return false;
    }

    return 0 == CRYPTO_memcmp(computed.data(), m_hash.data(), computed.size());
}

} // namespace

namespace crypto {

Argon2idOpenSsl::Argon2idOpenSsl(
    uint32_t memory_cost_kib,
    uint32_t iterations,
    uint32_t parallelism,
    size_t salt_length,
    size_t hash_length)
    : m_memory_cost_kib(memory_cost_kib)
    , m_iterations(iterations)
    , m_parallelism(parallelism)
    , m_salt_length(salt_length)
    , m_hash_length(hash_length) {}

string Argon2idOpenSsl::hash_password(string_view password) const {
    Parameters parameters{m_memory_cost_kib, m_iterations, m_parallelism, Data(m_salt_length)};

    if (RAND_bytes(OpenSslBytes::of(parameters.salt), static_cast<int>(parameters.salt.size()))
        != 1) {
        throw OpenSslError("Failed to make a salt for Argon2id");
    }

    auto hash = derive(password, parameters, m_hash_length);

    return PhcString(std::move(parameters), std::move(hash)).to_string();
}

bool Argon2idOpenSsl::verify_password(string_view password,
                                      string_view hash) const {
    const auto encoded = PhcString::parse(hash);

    return encoded && encoded->matches(password);
}

Argon2idOpenSsl::Data Argon2idOpenSsl::derive_key(string_view password,
                                                  const Data& salt) const {
    return derive(password, {m_memory_cost_kib, m_iterations, m_parallelism, salt},
                  m_hash_length);
}

} // namespace crypto
