#include "PartWriter.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <variant>

#include "Bundle.hpp"
#include "PartPath.hpp"
#include "Reader.hpp"
#include "crypto/IEncryptKey.hpp"
#include "crypto/IHasher.hpp"
#include "io/IReader.hpp"
#include "logger/Logger.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "storage/Zlib.hpp"
#include "types/Check.hpp"
#include "types/SharedSettings.hpp"

using bundle::Bundle;
using bundle::PartPath;
using bundle::PartWriter;
using bundle::Reader;
using crypto::IEncryptKey;
using crypto::IHasher;
using io::IReader;
using std::all_of;
using std::byte;
using std::copy_n;
using std::holds_alternative;
using std::invalid_argument;
using std::logic_error;
using std::min;
using std::nullopt;
using std::optional;
using std::size_t;
using std::string;
using std::to_string;
using std::uint64_t;
using storage::IDataSource;
using storage::Identifier;
using storage::Zlib;
using types::Check;
using types::max_object_bytes_setting;

namespace {

using Data = PartWriter::Data;

// Reads bytes at hand, which must outlast it.
class DataReader final : public IReader {
public:
    explicit DataReader(const Data& data)
        : m_next(data.begin())
        , m_end(data.end()) {}

    [[nodiscard]] optional<size_t> read_some(byte* data, size_t size) override {
        if (m_next == m_end) {
            return nullopt;
        }

        const auto count = min(size, static_cast<size_t>(m_end - m_next));

        copy_n(m_next, count, data);
        m_next += static_cast<Data::difference_type>(count);
        return count;
    }

private:
    Data::const_iterator m_next;
    Data::const_iterator m_end;
};

// How much longer than a part what it is stored as may be: padded, by up to a
// block.
constexpr size_t encryption_overhead(PartWriter::PartEncryption part_encryption) {
    return PartWriter::PartEncryption::Encrypted == part_encryption ? IEncryptKey::aes_block_size
                                                                    : 0;
}

} // namespace

namespace bundle {

PartWriter::PartWriter(IDataSource::Ptr store, size_t max_object_bytes,
                       PartEncryption part_encryption)
    : m_store(Check::present(std::move(store), "A part writer's store"))
    , m_max_object_bytes(Check::at_least(max_object_bytes, encryption_overhead(part_encryption) + 1,
                                         max_object_bytes_setting))
    , m_part_encryption(part_encryption) {}

size_t PartWriter::max_object_bytes() const noexcept {
    return m_max_object_bytes;
}

Identifier PartWriter::store(const Data& content) const {
    auto identifier = try_store(content);

    if (!identifier) {
        throw logic_error(to_string(content.size()) + " bytes do not fit in "
                          + to_string(m_max_object_bytes) + ", even compressed");
    }

    return *std::move(identifier);
}

optional<Identifier> PartWriter::try_store(const Data& content) const {
    auto identifier = Identifier::of(content);

    if (m_store->has(identifier)) {
        return identifier;
    }

    const auto compressed = Zlib::compress(content, Zlib::max_level);
    const auto& body = compressed.size() < content.size() ? compressed : content;

    if (body.size() > m_max_object_bytes) {
        return nullopt;
    }

    m_store->put(identifier, body);
    return identifier;
}

Bundle::File PartWriter::store_file(IReader& reader) const {
    const auto hasher = IHasher::Sha256();
    Bundle::CasPaths parts;
    Bundle::Sizes sizes;
    uint64_t size = 0;

    for (auto part = reader.read_exact(_max_part_bytes()); !part.empty();
         part = reader.read_exact(_max_part_bytes())) {
        hasher->update(part);
        parts.push_back(_store_part(part));
        sizes.push_back(part.size());
        size += part.size();
    }

    Bundle::Metadata metadata;

    metadata.size = size;
    metadata.whole_hash = Bundle::WholeHash{string(Identifier::sha256), hasher->hex_digest()};
    return {std::move(parts), std::move(sizes), std::move(metadata)};
}

Bundle::File PartWriter::store_file(const Data& content) const {
    DataReader reader(content);

    return store_file(reader);
}

bool PartWriter::matches_encryption_of(const Bundle::CasPaths& parts) const {
    const auto is_encrypting = PartEncryption::Encrypted == m_part_encryption;

    try {
        return all_of(parts.begin(), parts.end(), [is_encrypting](const string& part) {
            return holds_alternative<PartPath>(Reader::parse_name(part)) == is_encrypting;
        });
    } catch (const invalid_argument& error) {
        lWarn << "Not keeping the parts an earlier bundle names:" << error.what();
        return false;
    }
}

size_t PartWriter::_max_part_bytes() const noexcept {
    return m_max_object_bytes - encryption_overhead(m_part_encryption);
}

string PartWriter::_store_part(const Data& part) const {
    if (PartEncryption::Plain == m_part_encryption) {
        return store(part).to_string();
    }

    const auto encrypted = PartPath::encrypt(part);

    // Ciphertext does not compress, so it is stored as it is.
    if (!m_store->has(encrypted.path.identifier())) {
        m_store->put(encrypted.path.identifier(), encrypted.ciphertext);
    }

    return encrypted.path.to_string();
}

} // namespace bundle
