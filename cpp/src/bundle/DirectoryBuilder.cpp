#include "DirectoryBuilder.hpp"

#include <chrono>
#include <ctime>
#include <filesystem>
#include <iomanip>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <variant>

#include "AttributeTransfer.hpp"
#include "Bundle.hpp"
#include "EntryPath.hpp"
#include "PartWriter.hpp"
#include "crypto/IHasher.hpp"
#include "io/DirectoryWalk.hpp"
#include "io/IReader.hpp"
#include "io/IgnoredPaths.hpp"
#include "io/PathInfo.hpp"
#include "storage/Identifier.hpp"
#include "types/Constants.hpp"
#include "types/Converter.hpp"

using bundle::AttributeTransfer;
using bundle::Bundle;
using bundle::DirectoryBuilder;
using bundle::EntryPath;
using bundle::PartWriter;
using crypto::IHasher;
using io::DirectoryWalk;
using io::IgnoredPaths;
using io::IReader;
using io::PathInfo;
using std::get_if;
using std::invalid_argument;
using std::map;
using std::nullopt;
using std::optional;
using std::ostringstream;
using std::set;
using std::setfill;
using std::setw;
using std::string;
using std::system_error;
using std::time_t;
using std::chrono::seconds;
using std::filesystem::path;
using storage::Identifier;
using types::Converter;
using types::Megabyte;
using types::tm_first_year;

namespace {

// MARK: Timestamps

// When, as the Python node writes it: in UTC, with microseconds only where
// there are any.
string timestamp_of(const PathInfo::Time& when) {
    constexpr int fraction_digits = 6;
    const auto since_epoch = when.time_since_epoch();
    const auto whole = std::chrono::floor<seconds>(since_epoch);
    const auto fraction = (since_epoch - whole).count();
    const auto unix_time = static_cast<time_t>(whole.count());
    std::tm time{};
    ostringstream text;

    (void)::gmtime_r(&unix_time, &time);
    text << setfill('0') << setw(4) << time.tm_year + tm_first_year << '-' << setw(2)
         << time.tm_mon + 1 << '-' << setw(2) << time.tm_mday << 'T' << setw(2) << time.tm_hour
         << ':' << setw(2) << time.tm_min << ':' << setw(2) << time.tm_sec;

    if (0 != fraction) {
        text << '.' << setw(fraction_digits) << fraction;
    }

    text << 'Z';
    return text.str();
}

optional<string> timestamp_of(const optional<PathInfo::Time>& when) {
    return when ? optional(timestamp_of(*when)) : nullopt;
}

// MARK: Earlier entries

// The entry at item in previous, or nullptr when it has none that is a Kind.
template<typename Kind>
const Kind* earlier_entry(const Bundle::Entries& previous, const string& item) {
    const auto found = previous.find(EntryPath::parse(item));

    return found == previous.end() || !found->second ? nullptr : get_if<Kind>(&*found->second);
}

// What is recorded of a file or folder. A creation time recorded earlier is
// kept, even where that is none: a restore does not bring it back, so the one
// on disk no longer says when the file was made.
Bundle::Properties properties_of(const PathInfo::Details& details,
                                 Bundle::ExtendedAttributes xattrs,
                                 const Bundle::Properties* earlier) {
    Bundle::Properties properties;

    properties.created = nullptr == earlier ? timestamp_of(details.created) : earlier->created;
    properties.modified = timestamp_of(details.modified);
    properties.writable = details.writable;
    properties.executable = details.executable;
    properties.xattrs = std::move(xattrs);
    return properties;
}

// Whether a file is as recorded, but for its extended attributes, which change
// without its modification time doing so. A media type is never recorded here,
// so an entry with one is written again without it.
bool is_as_recorded(const Bundle::Metadata& recorded, const PathInfo::Details& details,
                    const Bundle::Properties& properties) {
    return recorded.size == details.size && !recorded.content_type
           && recorded.properties.modified == properties.modified
           && recorded.properties.writable == properties.writable
           && recorded.properties.executable == properties.executable;
}

string sha256_of(IReader& reader) {
    const auto hasher = IHasher::Sha256();

    for (auto data = reader.read_exact(Megabyte); !data.empty();
         data = reader.read_exact(Megabyte)) {
        hasher->update(data);
    }

    return hasher->hex_digest();
}

// MARK: Building

// Gathers what one build gives.
class EntryCollector {
public:
    // All it is given by pointer must outlast it.
    EntryCollector(const PartWriter* writer, const AttributeTransfer* attribute_transfer,
                   DirectoryBuilder::PartSizes part_sizes, const Bundle::Entries* previous)
        : m_writer(writer)
        , m_attribute_transfer(attribute_transfer)
        , m_part_sizes(part_sizes)
        , m_previous(previous) {}

    // Items are added as the walk gives them.
    void add(const DirectoryWalk::Item& item);
    [[nodiscard]] DirectoryBuilder::Result finish() &&;

private:
    const PartWriter* m_writer;
    const AttributeTransfer* m_attribute_transfer;
    DirectoryBuilder::PartSizes m_part_sizes;
    const Bundle::Entries* m_previous;
    DirectoryBuilder::Result m_result;
    map<string, Bundle::Properties> m_folders;
    // Folders with something recorded directly in them.
    set<string> m_nonempty_folders;
    // What the path of all in the item last left out starts with.
    string m_left_out_prefix;

    void _leave_out(const string& item, const string& reason);
    void _record(const string& item, Bundle::Entry entry);
    void _record_parent(const string& item);
    void _add_symlink(const DirectoryWalk::Item& item);
    void _add_folder(const DirectoryWalk::Item& item, const PathInfo::Details& details);
    void _add_file(const DirectoryWalk::Item& item, const PathInfo::Details& details);
    [[nodiscard]] optional<Bundle::ExtendedAttributes>
    _attributes_of(const DirectoryWalk::Item& item);
    [[nodiscard]] IReader::Ptr _open(const DirectoryWalk::Item& item);
};

void EntryCollector::add(const DirectoryWalk::Item& item) {
    // The walk gives all that is in a folder right after it.
    if (!m_left_out_prefix.empty()
        && 0 == item.path.compare(0, m_left_out_prefix.size(), m_left_out_prefix)) {
        return;
    }

    if (!Converter::is_utf8(item.path)) {
        _leave_out(item.path, "Name is not UTF-8");
        return;
    }

    if (item.problem) {
        _leave_out(item.path, *item.problem);
        return;
    }

    const auto details = item.info.details().value_or(PathInfo::Details());

    switch (details.kind) {
        case PathInfo::Kind::File:
            _add_file(item, details);
            break;
        case PathInfo::Kind::Directory:
            _add_folder(item, details);
            break;
        case PathInfo::Kind::Symlink:
            _add_symlink(item);
            break;
        case PathInfo::Kind::Other:
            _leave_out(item.path, "Not a file, a directory, or a symlink");
            break;
    }
}

DirectoryBuilder::Result EntryCollector::finish() && {
    for (auto& [folder, properties] : m_folders) {
        const auto is_empty = 0 == m_nonempty_folders.count(folder);

        // What is beneath any other folder says that it is there.
        if (is_empty || !properties.xattrs.by_name().empty()) {
            m_result.entries.emplace(EntryPath::parse(folder),
                                     Bundle::DirectoryMarker{std::move(properties)});
        }
    }

    return std::move(m_result);
}

void EntryCollector::_leave_out(const string& item, const string& reason) {
    m_result.skipped.emplace(item, reason);
    m_left_out_prefix = item + "/";
}

void EntryCollector::_record(const string& item, Bundle::Entry entry) {
    m_result.entries.emplace(EntryPath::parse(item), std::move(entry));
    _record_parent(item);
}

void EntryCollector::_record_parent(const string& item) {
    const auto end = item.rfind('/');

    if (string::npos != end) {
        m_nonempty_folders.insert(item.substr(0, end));
    }
}

void EntryCollector::_add_symlink(const DirectoryWalk::Item& item) {
    if (!Converter::is_utf8(item.target)) {
        _leave_out(item.path, "Symlink target is not UTF-8");
        return;
    }

    try {
        _record(item.path, Bundle::Symlink(item.target));
    } catch (const invalid_argument& error) {
        // Its target is absolute.
        _leave_out(item.path, error.what());
    }
}

void EntryCollector::_add_folder(const DirectoryWalk::Item& item,
                                 const PathInfo::Details& details) {
    auto xattrs = _attributes_of(item);

    if (!xattrs) {
        return;
    }

    const auto* const earlier = earlier_entry<Bundle::DirectoryMarker>(*m_previous, item.path);

    m_folders.emplace(item.path,
                      properties_of(details, *std::move(xattrs),
                                    nullptr == earlier ? nullptr : &earlier->properties));
    _record_parent(item.path);
}

// Throws std::system_error when the file fails while it is read, and what the
// writer's store does.
void EntryCollector::_add_file(const DirectoryWalk::Item& item, const PathInfo::Details& details) {
    auto xattrs = _attributes_of(item);

    if (!xattrs) {
        return;
    }

    const auto* const earlier = earlier_entry<Bundle::File>(*m_previous, item.path);
    const auto* const recorded = nullptr == earlier ? nullptr : &earlier->metadata();
    Bundle::Metadata metadata;

    metadata.properties = properties_of(details, *std::move(xattrs),
                                        nullptr == recorded ? nullptr : &recorded->properties);

    // One recorded without its parts' sizes is stored again, to record them, where
    // they are required, and one whose parts are not stored as the writer stores
    // them, so that they are.
    if (nullptr != recorded
        && (earlier->sizes() || DirectoryBuilder::PartSizes::Optional == m_part_sizes)
        && recorded->size == details.size
        && m_writer->matches_encryption_of(earlier->parts())) {
        metadata.size = recorded->size;
        metadata.whole_hash = recorded->whole_hash;

        if (is_as_recorded(*recorded, details, metadata.properties)) {
            _record(item.path, Bundle::File(earlier->parts(), earlier->sizes(),
                                            std::move(metadata), earlier->versions()));
            return;
        }

        if (recorded->whole_hash && Identifier::sha256 == recorded->whole_hash->algorithm) {
            const auto reader = _open(item);

            if (!reader) {
                return;
            }

            if (sha256_of(*reader) == recorded->whole_hash->hash) {
                _record(item.path,
                        Bundle::File(earlier->parts(), earlier->sizes(), std::move(metadata)));
                return;
            }
        }
    }

    const auto reader = _open(item);

    if (!reader) {
        return;
    }

    const auto stored = m_writer->store_file(*reader);

    metadata.size = stored.metadata().size;
    metadata.whole_hash = stored.metadata().whole_hash;
    _record(item.path, Bundle::File(stored.parts(), stored.sizes(), std::move(metadata)));
}

// None, and the item is left out, when they cannot be recorded.
optional<Bundle::ExtendedAttributes>
EntryCollector::_attributes_of(const DirectoryWalk::Item& item) {
    try {
        return m_attribute_transfer->record(item.info.path(), *m_writer);
    } catch (const system_error& error) {
        _leave_out(item.path, error.what());
        return nullopt;
    }
}

// None, and the item is left out, when it cannot be opened.
IReader::Ptr EntryCollector::_open(const DirectoryWalk::Item& item) {
    try {
        return DirectoryWalk::open(item.info);
    } catch (const system_error& error) {
        _leave_out(item.path, error.what());
        return nullptr;
    }
}

} // namespace

namespace bundle {

DirectoryBuilder::DirectoryBuilder(PartWriter writer, AttributeTransfer attribute_transfer,
                                   PartSizes part_sizes)
    : m_writer(std::move(writer))
    , m_attribute_transfer(std::move(attribute_transfer))
    , m_part_sizes(part_sizes) {}

DirectoryBuilder::Result DirectoryBuilder::build(const path& folder, const IgnoredPaths& ignored,
                                                 const Bundle::Entries& previous) const {
    DirectoryWalk walk(folder, ignored);
    EntryCollector collector(&m_writer, &m_attribute_transfer, m_part_sizes, &previous);

    for (auto item = walk.next(); item; item = walk.next()) {
        collector.add(*item);
    }

    return std::move(collector).finish();
}

} // namespace bundle
