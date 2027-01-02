#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace bundle {

// A bundle protected by a password (BundleSpecification §6), or anything else
// protected the same way, as a person's identity is.
// cppcheck-suppress noConstructor
class Protection {
public:
    // How the key comes from who opens it (BundleSpecification §6.2).
    enum class Derivation : std::uint8_t {
        Sha256,
        Argon2id,
    };

    // In UTF-8, but for a password given to Derivation::Sha256, which takes
    // any bytes, and no username.
    struct Credentials {
        std::string_view username;
        std::string_view password;
    };

    // All zeros, so that the same content is stored the same each time, or
    // random, and named beside it (BundleSpecification §6.3).
    enum class InitializationVector : std::uint8_t {
        Zeros,
        Random,
    };

    // Derived once, for any number of bundles, and wiped from memory as it
    // goes.
    class Key {
    public:
        // Derivation::Argon2id takes 64 MiB, and a good part of a second, and
        // throws std::invalid_argument for credentials that are not UTF-8.
        Key(Derivation derivation, const Credentials& credentials);
        ~Key();

        // What content is stored as, protected with this key.
        [[nodiscard]] std::string
        protect(std::string_view content,
                InitializationVector initialization_vector = InitializationVector::Zeros) const;
        // As Protection::open(). Also throws std::invalid_argument for a
        // protection that needs a key of another derivation.
        [[nodiscard]] std::string open(const Protection& protection, std::size_t limit) const;

        Key(Key&&) noexcept = default;

        Key(const Key&) = delete;
        Key& operator=(const Key&) = delete;
        // It would let go of the key it replaces without wiping it.
        Key& operator=(Key&&) = delete;

    private:
        Derivation m_derivation;
        std::vector<std::byte> m_key; // Empty once moved from
    };

    // What a bundle's JSON, or anything else, is stored as, protected with
    // Derivation::Sha256, which is safe only for a password too random to be
    // guessed. The same each time, and the same as the Python node gives, so
    // that it is stored once.
    [[nodiscard]] static std::string protect(std::string_view content, std::string_view password);

    // Reads one as it is stored, with or without the nonce that ends a drop.
    // Throws std::invalid_argument, saying why, for what is not protected by
    // a password, or is in a way the node does not know.
    [[nodiscard]] static Protection parse(std::string_view data);

    // The bundle's JSON, or whatever else was protected, once decompressed.
    // Throws std::invalid_argument when credentials do not open it, or it
    // decompresses to more than limit bytes. It derives a Key each time.
    [[nodiscard]] std::string open(const Credentials& credentials, std::size_t limit) const;

private:
    using Data = std::vector<std::byte>;

    // Mistaken: cppcheck loses the constructors in files `using` the class.
    // cppcheck-suppress uninitMemberVarNoCtor
    Derivation m_derivation;
    Data m_initialization_vector;
    Data m_ciphertext;

    Protection(Derivation derivation, Data initialization_vector, Data ciphertext);
};

} // namespace bundle
