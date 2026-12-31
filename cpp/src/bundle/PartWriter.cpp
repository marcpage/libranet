#include "PartWriter.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

#include "Bundle.hpp"
#include "crypto/IHasher.hpp"
#include "io/IReader.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "storage/Zlib.hpp"
#include "types/Check.hpp"
#include "types/SharedSettings.hpp"

using bundle::Bundle;
using bundle::PartWriter;
using crypto::IHasher;
using io::IReader;
using std::byte;
using std::copy_n;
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

} // namespace

namespace bundle {

PartWriter::PartWriter(IDataSource::Ptr store, size_t max_object_bytes)
    : m_store(Check::present(std::move(store), "A part writer's store"))
    , m_max_object_bytes(Check::positive(max_object_bytes, max_object_bytes_setting)) {}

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

    for (auto part = reader.read_exact(m_max_object_bytes); !part.empty();
         part = reader.read_exact(m_max_object_bytes)) {
        hasher->update(part);
        parts.push_back(store(part).to_string());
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

} // namespace bundle
