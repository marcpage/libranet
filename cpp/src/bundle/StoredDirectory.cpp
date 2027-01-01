#include "StoredDirectory.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "Bundle.hpp"
#include "PartWriter.hpp"
#include "Protection.hpp"
#include "storage/Identifier.hpp"
#include "types/Converter.hpp"
#include "types/Json.hpp"

using bundle::Bundle;
using bundle::PartWriter;
using bundle::Protection;
using bundle::StoredDirectory;
using std::get;
using std::logic_error;
using std::min;
using std::optional;
using std::size_t;
using std::string;
using std::string_view;
using std::to_string;
using std::uint64_t;
using std::vector;
using storage::Identifier;
using types::Converter;
using types::Json;

namespace {

using Chunks = vector<Bundle::Entries>;

// The most bytes of entries, as JSON, to put in a chunk, so that it fits in
// an object even if it does not compress. The margin is the Python node's, so
// that both split a directory alike: it is for the object around the entries,
// what zlib adds at worst, and what protecting the chunk with a password adds.
size_t max_chunk_bytes(size_t max_object_bytes) {
    constexpr size_t margin_bytes = 64;
    constexpr size_t margin_divisor = 1024;

    return max_object_bytes
           - min(max_object_bytes, (max_object_bytes / margin_divisor) + margin_bytes);
}

// What an entry takes in a directory bundle's JSON.
size_t encoded_bytes(const string& path, const Json& entry) {
    // The ":" between them, and the "," or "}" after.
    constexpr size_t punctuation_bytes = 2;

    return Json(path).to_ascii_string().size()
           + entry.to_ascii_string().size()
           + punctuation_bytes;
}

// Whether a chunk ends after the entry at path, at odds of entry_bytes in
// target_bytes. It depends on that entry alone, so that a change elsewhere
// does not move where the chunk ends.
bool ends_chunk(const string& path, size_t entry_bytes, size_t target_bytes) {
    constexpr size_t hash_bits = 64;
    constexpr size_t half_bits = 32;
    constexpr uint64_t half_mask = 0xFFFFFFFFU;
    const auto hash = Identifier::of(Converter::bytes_of(path)).leading_bits(hash_bits);
    // The top 64 of the 128 bits of hash * target_bytes, worked out in halves.
    // Nothing overflows, as an object is far under 4 GiB.
    const auto low = (hash & half_mask) * target_bytes;
    const auto high = (hash >> half_bits) * target_bytes;

    return ((high + (low >> half_bits)) >> half_bits) < entry_bytes;
}

// Entries in chunks of at most max_bytes of JSON, in order of path. One larger
// than that is a chunk by itself. encoded has each entry's JSON by its path.
Chunks split(const Bundle::Entries& entries, const Json::Object& encoded, size_t max_bytes) {
    Chunks chunks;
    size_t chunk_bytes = 0;
    auto is_ended = true;

    for (const auto& [path, entry] : entries) {
        const auto entry_bytes = encoded_bytes(path.to_string(), encoded.at(path.to_string()));

        if (is_ended || chunk_bytes + entry_bytes > max_bytes) {
            chunks.emplace_back();
            chunk_bytes = 0;
        }

        chunks.back().emplace_hint(chunks.back().end(), path, entry);
        chunk_bytes += entry_bytes;
        is_ended = ends_chunk(path.to_string(), entry_bytes, max_bytes / 2);
    }

    return chunks;
}

// Throws logic_error for more than max_extensions.
void check_extensions(size_t chunk_count, size_t extension_count, size_t max_extensions) {
    if (chunk_count + extension_count > max_extensions) {
        throw logic_error("A directory needs " + to_string(chunk_count) + " chunks and "
                          + to_string(extension_count) + " extensions, more than the "
                          + to_string(max_extensions) + " it may have");
    }
}

// What is stored for bundle, protected when there is a password.
PartWriter::Data bytes_of(const Json& bundle, optional<string_view> password) {
    const auto text = bundle.to_ascii_string();

    return Converter::bytes_of(password ? Protection::protect(text, *password) : text);
}

// Stores each chunk as a directory bundle, and names them in order.
Bundle::CasPaths store_chunks(Chunks chunks, const PartWriter& writer,
                              optional<string_view> password) {
    Bundle::CasPaths paths;

    for (auto& chunk : chunks) {
        Bundle::Directory directory;

        directory.entries = std::move(chunk);
        paths.push_back(
            writer.store(bytes_of(Bundle(std::move(directory)).to_json(), password)).to_string());
    }

    return paths;
}

} // namespace

namespace bundle {

StoredDirectory StoredDirectory::store(Bundle::Directory directory, const PartWriter& writer,
                                       optional<string_view> password, size_t max_extensions) {
    check_extensions(0, directory.extensions.size(), max_extensions);

    const Bundle whole(std::move(directory));
    const auto encoded = whole.to_json();
    const auto identifier = writer.try_store(bytes_of(encoded, password));

    if (identifier) {
        return {*identifier, 0};
    }

    const auto& split_up = get<Bundle::Directory>(whole.contents());
    auto chunks = split(split_up.entries, encoded.at(Bundle::contents_member).object(),
                        max_chunk_bytes(writer.max_object_bytes()));
    const auto chunk_count = chunks.size();

    check_extensions(chunk_count, split_up.extensions.size(), max_extensions);

    // Its chunks come first, so that they rank above its own extensions, as
    // its entries did.
    Bundle::Directory top;

    top.extensions = store_chunks(std::move(chunks), writer, password);
    top.extensions.insert(top.extensions.end(), split_up.extensions.begin(),
                          split_up.extensions.end());
    top.versions = split_up.versions;
    top.properties = split_up.properties;
    return {writer.store(bytes_of(Bundle(std::move(top)).to_json(), password)), chunk_count};
}

const Identifier& StoredDirectory::identifier() const noexcept {
    return m_identifier;
}

size_t StoredDirectory::chunk_count() const noexcept {
    return m_chunk_count;
}

StoredDirectory::StoredDirectory(Identifier identifier, size_t chunk_count)
    : m_identifier(std::move(identifier))
    , m_chunk_count(chunk_count) {}

} // namespace bundle
