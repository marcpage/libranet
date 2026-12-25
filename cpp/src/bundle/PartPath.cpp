#include "PartPath.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "crypto/IEncryptKey.hpp"
#include "storage/Identifier.hpp"
#include "types/Constants.hpp"
#include "types/Converter.hpp"

using crypto::IEncryptKey;
using std::array;
using std::byte;
using std::invalid_argument;
using std::runtime_error;
using std::size_t;
using std::string;
using std::string_view;
using storage::Identifier;
using types::Converter;

namespace {

using Data = bundle::PartPath::Data;

constexpr char separator = '/';
// The algorithm, the hash, the cipher, and the key.
constexpr size_t segment_count = 4;
using Segments = array<string_view, segment_count>;

// The one cipher read, and what comes before an IV named after it
// (BundleSpecification §7.1).
constexpr string_view cipher_name = "AES256-CBC";
constexpr string_view vector_prefix = "-IV:";
constexpr size_t vector_size = 16;
constexpr size_t key_size = 32;

// What the key is the hash of the part with, whatever algorithm names the
// ciphertext (BundleSpecification §7.2).
constexpr string_view key_algorithm = "sha256";

// Where a key is in text, from start up to stop: the same, when there is none.
struct KeyPlace {
    size_t start = 0;
    size_t stop = 0;
};

// Where the key is that follows a cipher's name, which ends at name_end in
// text, in lower case, and any IV after it.
KeyPlace key_place(const string& text, size_t name_end) {
    const auto prefix = Converter::lower_case(vector_prefix);
    const auto names_vector = 0 == text.compare(name_end, prefix.size(), prefix);
    const auto cipher_end = names_vector ? text.find(separator, name_end) : name_end;

    if (cipher_end >= text.size() || separator != text.at(cipher_end)) {
        return {};
    }

    // The path a key ends may be followed by a query, or by more text.
    constexpr string_view after_key = "/? \t\r\n";
    const auto start = cipher_end + 1;

    return {start, std::min(text.find_first_of(after_key, start), text.size())};
}

// Throws invalid_argument for text of any other number of segments.
Segments split(string_view text) {
    if (std::count(text.begin(), text.end(), separator) != segment_count - 1) {
        throw invalid_argument("An encrypted part's path must be its algorithm, hash, cipher, "
                               "and key, joined by \"/\"");
    }

    Segments segments;

    for (auto& segment : segments) {
        segment = text.substr(0, text.find(separator));
        text.remove_prefix(std::min(segment.size() + 1, text.size()));
    }

    return segments;
}

// The size bytes hex spells, in either case. Throws invalid_argument, naming
// them as what, for any other text.
Data bytes_of_hex(string_view hex, size_t size, const string& what) {
    constexpr size_t digits_per_byte = 2;

    if (hex.size() != size * digits_per_byte
        || hex.find_first_not_of(types::hex_digits_either_case) != string_view::npos) {
        throw invalid_argument(what + " must be " + std::to_string(size) + " bytes in hex");
    }

    const auto digits = Converter::lower_case(hex);
    Data bytes;

    bytes.reserve(size);

    for (size_t start = 0; start < digits.size(); start += digits_per_byte) {
        const auto value = Converter::parse_hex(string_view(digits).substr(start, digits_per_byte));

        bytes.push_back(static_cast<byte>(value));
    }

    return bytes;
}

// The IV a path's cipher names, or all zeros when it names none. Throws
// invalid_argument for any other cipher. The cipher is not shown, since a
// path with its segments out of order has its key there.
Data vector_of(string_view cipher) {
    const auto name = cipher.substr(0, cipher_name.size());
    const auto rest = cipher.substr(name.size());

    if (cipher_name == name && rest.empty()) {
        return Data(vector_size);
    }

    if (cipher_name != name || rest.substr(0, vector_prefix.size()) != vector_prefix) {
        throw invalid_argument("An encrypted part's cipher must be AES256-CBC, "
                               "or AES256-CBC-IV: and an IV");
    }

    return bytes_of_hex(rest.substr(vector_prefix.size()), vector_size, "An encrypted part's IV");
}

} // namespace

namespace bundle {

PartPath PartPath::parse(string_view text) {
    const auto [algorithm, hash, cipher, key] = split(text);
    const string algorithm_name(algorithm);
    const string hash_hex(hash);

    // Each on its own, so that they are checked in the order they come in,
    // which arguments are not.
    auto identifier = Identifier(algorithm_name, hash_hex);
    auto vector = vector_of(cipher);
    auto key_bytes = bytes_of_hex(key, key_size, "An encrypted part's key");

    return PartPath(std::move(identifier), std::move(vector), std::move(key_bytes));
}

bool PartPath::is_cipher(string_view segment) {
    return segment.substr(0, segment.find(vector_prefix)) == cipher_name;
}

const Identifier& PartPath::identifier() const noexcept {
    return m_identifier;
}

string PartPath::to_string() const {
    auto cipher = string(cipher_name);

    if (Data(vector_size) != m_vector) {
        cipher += string(vector_prefix) + Converter::hex_of(m_vector);
    }

    return m_identifier.to_string() + separator + cipher + separator + Converter::hex_of(m_key);
}

PartPath::Data PartPath::open(const Data& ciphertext, size_t limit) const {
    const auto key =
        IEncryptKey::Aes(m_key, IEncryptKey::AesMode::Cbc, IEncryptKey::AesPadding::Pkcs7);
    Data decrypted;

    try {
        decrypted = Converter::bytes_of(key->decrypt(ciphertext, m_vector));
    } catch (const runtime_error&) {
        // Not whole blocks, or not padded once decrypted, as under another
        // key.
        throw invalid_argument("An encrypted part does not decrypt under its key: "
                               + m_identifier.to_string());
    }

    // The key tells whether the part was compressed, as a hash does content
    // stored compressed (BundleSpecification §7.3).
    const string algorithm(key_algorithm);
    const Identifier held(algorithm, Converter::hex_of(m_key));
    auto content = held.content_of(decrypted, limit);

    if (!content) {
        throw invalid_argument("An encrypted part does not hold what its key names, or holds "
                               "over "
                               + std::to_string(limit) + " bytes: " + m_identifier.to_string());
    }

    return *std::move(content);
}

string PartPath::without_keys(string_view text) {
    const auto lower_text = Converter::lower_case(text);
    const auto name = separator + Converter::lower_case(cipher_name);
    auto found = lower_text.find(name);
    string shown;
    size_t shown_size = 0; // How much of text is shown so far

    while (string::npos != found) {
        const auto name_end = found + name.size();
        const auto key = key_place(lower_text, name_end);

        if (key.start != key.stop) {
            shown += text.substr(shown_size, key.start - shown_size);
            shown += "<key>";
            shown_size = key.stop;
        }

        found = lower_text.find(name, name_end);
    }

    shown += text.substr(shown_size);
    return shown;
}

PartPath::PartPath(Identifier identifier, Data vector, Data key)
    : m_identifier(std::move(identifier)), m_vector(std::move(vector)), m_key(std::move(key)) {}

} // namespace bundle
