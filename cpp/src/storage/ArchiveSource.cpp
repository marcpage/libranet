#include "ArchiveSource.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <numeric>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// What miniz's other headers need before them.
#include <miniz.h> // IWYU pragma: keep
#include <miniz_common.h>
#include <miniz_zip.h>

#include "HashPrefix.hpp"
#include "IDataSource.hpp"
#include "Identifier.hpp"
#include "logger/Logger.hpp"
#include "types/Constants.hpp"

using std::accumulate;
using std::logic_error;
using std::make_shared;
using std::make_unique;
using std::mutex;
using std::nullopt;
using std::optional;
using std::runtime_error;
using std::scoped_lock;
using std::size_t;
using std::string;
using std::string_view;
using std::uint32_t;
using std::uintmax_t;
using std::unique_ptr;
using std::vector;
using std::filesystem::path;
using storage::Identifier;
using types::Kilobyte;

namespace {

// How much more room is made at a time for a member as it is read, rather than
// room at first for the length the archive says it has.
constexpr size_t room_step = 64 * Kilobyte;

struct MemberReaderCloser {
    void operator()(mz_zip_reader_extract_iter_state* reader) const noexcept {
        (void)mz_zip_reader_extract_iter_free(reader);
    }
};

using MemberReader = unique_ptr<mz_zip_reader_extract_iter_state, MemberReaderCloser>;

// Why what was last asked of zip failed.
string failure_of(mz_zip_archive& zip) {
    return mz_zip_get_error_string(mz_zip_get_last_error(&zip));
}

bool is_directory(string_view name) {
    return !name.empty() && '/' == name.back();
}

// Throws runtime_error for a name that is not an object's.
Identifier identifier_of(const string& name) {
    auto identifier = Identifier::try_parse(name);

    if (!identifier) {
        throw runtime_error("a member is not named as an object: " + name);
    }

    return std::move(*identifier);
}

// The members left out of an archive as their hash algorithm is not known,
// logged once for them all.
class UnknownAlgorithms {
public:
    // Whether name is of an object under an algorithm that is not known, which
    // is then counted.
    bool take(string_view name);
    void log(const path& file) const;

private:
    size_t m_count = 0;
    string m_first;
};

bool UnknownAlgorithms::take(string_view name) {
    const auto algorithm = Identifier::algorithm_in(name);

    if (!algorithm || Identifier::is_supported(*algorithm)) {
        return false;
    }

    if (0 == m_count) {
        m_first = *algorithm;
    }

    ++m_count;
    return true;
}

void UnknownAlgorithms::log(const path& file) const {
    if (m_count > 0) {
        lWarn << "The node may need updating: the content archive" << file.string() << "holds"
              << m_count << "objects under hash algorithms it does not know, such as" << m_first;
    }
}

} // namespace

namespace storage {

// Members are told apart by their place in the zip, from 0.
class ArchiveSource::Zip {
public:
    explicit Zip(const path& file);
    ~Zip();

    [[nodiscard]] uint32_t count();
    [[nodiscard]] string name(uint32_t index);
    // How long the member is once read. Throws std::runtime_error, saying why,
    // for one that cannot be read.
    [[nodiscard]] uintmax_t size(uint32_t index);
    // Nothing when the member is damaged, or the file cannot be read.
    [[nodiscard]] optional<Data> read(uint32_t index);

    Zip(const Zip&) = delete;
    Zip& operator=(const Zip&) = delete;
    Zip(Zip&&) = delete;
    Zip& operator=(Zip&&) = delete;

private:
    // Guards m_archive, whose place in its file and last error change as it is
    // read.
    mutex m_mutex;
    mz_zip_archive m_archive{};
};

ArchiveSource::Zip::Zip(const path& file) {
    if (MZ_FALSE
        == mz_zip_reader_init_file(&m_archive, file.c_str(),
                                   MZ_ZIP_FLAG_DO_NOT_SORT_CENTRAL_DIRECTORY)) {
        throw runtime_error(failure_of(m_archive));
    }
}

ArchiveSource::Zip::~Zip() {
    (void)mz_zip_reader_end(&m_archive);
}

uint32_t ArchiveSource::Zip::count() {
    const scoped_lock lock(m_mutex);

    return mz_zip_reader_get_num_files(&m_archive);
}

// Not as mz_zip_reader_file_stat() gives it, which cuts a long name short.
string ArchiveSource::Zip::name(uint32_t index) {
    const scoped_lock lock(m_mutex);
    // With the zero that ends it.
    const auto length = mz_zip_reader_get_filename(&m_archive, index, nullptr, 0);
    string text(length, '\0');

    (void)mz_zip_reader_get_filename(&m_archive, index, text.data(), length);
    text.pop_back();
    return text;
}

uintmax_t ArchiveSource::Zip::size(uint32_t index) {
    const scoped_lock lock(m_mutex);
    mz_zip_archive_file_stat member{};

    if (MZ_FALSE == mz_zip_reader_file_stat(&m_archive, index, &member)
        || MZ_FALSE == mz_zip_reader_is_file_supported(&m_archive, index)) {
        throw runtime_error("a member cannot be read, as " + failure_of(m_archive) + ": "
                            + string(&member.m_filename[0]));
    }

    return member.m_uncomp_size;
}

optional<IDataSource::Data> ArchiveSource::Zip::read(uint32_t index) {
    const scoped_lock lock(m_mutex);
    MemberReader reader(mz_zip_reader_extract_iter_new(&m_archive, index, 0));

    if (!reader) {
        return nullopt;
    }

    Data body;
    size_t length = 0;
    size_t added = 0;

    // Past the length the member should have, as miniz sees that a deflated
    // one has ended only when it is asked for more.
    do {
        body.resize(length + room_step);
        added = mz_zip_reader_extract_iter_read(reader.get(), &body.at(length), room_step);
        length += added;
    } while (added >= room_step);

    body.resize(length);

    // This checks the member's length and CRC-32.
    if (MZ_FALSE == mz_zip_reader_extract_iter_free(reader.release())) {
        return nullopt;
    }

    return body;
}

IDataSource::Ptr ArchiveSource::create(path file) {
    return make_shared<ArchiveSource>(std::move(file));
}

ArchiveSource::ArchiveSource(path file)
    : m_file(std::move(file)) {
    try {
        m_zip = make_unique<Zip>(m_file);
        _index_members();
    } catch (const runtime_error& error) {
        throw runtime_error("Cannot open the content archive " + m_file.string() + ": "
                            + error.what());
    }
}

ArchiveSource::~ArchiveSource() = default;

bool ArchiveSource::has(const Identifier& identifier) const {
    return m_members.find(identifier) != m_members.end();
}

optional<IDataSource::Data> ArchiveSource::get(const Identifier& identifier) const {
    const auto member = m_members.find(identifier);

    if (m_members.end() == member) {
        return nullopt;
    }

    auto body = m_zip->read(member->second.index);

    if (!body) {
        lWarn << "Cannot read" << identifier.to_string() << "from the content archive"
              << m_file.string();
    }

    return body;
}

void ArchiveSource::put([[maybe_unused]] const Identifier& identifier,
                        [[maybe_unused]] const Data& body) const {
    throw logic_error("Cannot put an object in a content archive, which is only read");
}

bool ArchiveSource::remove([[maybe_unused]] const Identifier& identifier) const {
    return false;
}

uintmax_t ArchiveSource::size() const {
    return accumulate(m_members.begin(), m_members.end(), uintmax_t{0},
                      [](uintmax_t total, const auto& member) {
        return total + member.second.size;
    });
}

vector<IDataSource::Held> ArchiveSource::held() const {
    vector<Held> found;

    found.reserve(m_members.size());

    for (const auto& [identifier, member] : m_members) {
        found.push_back({identifier, member.size});
    }

    return found;
}

// Members are in order of their hashes, SHA-256 being the only algorithm
// supported, so those that match follow the first hash the prefix can start.
IDataSource::Identifiers ArchiveSource::starting_with(const HashPrefix& prefix) const {
    Identifiers found;
    auto first_hash = prefix.to_string();

    first_hash.resize(Identifier::longest_hash_digits(), '0');

    auto member = m_members.lower_bound(Identifier(string(Identifier::sha256), first_hash));

    while (member != m_members.end() && prefix.matching_bits(member->first) >= prefix.bits()) {
        found.push_back(member->first);
        ++member;
    }

    return found;
}

void ArchiveSource::_index_members() {
    UnknownAlgorithms unknown;
    const auto count = m_zip->count();

    for (uint32_t index = 0; index < count; ++index) {
        const auto name = m_zip->name(index);

        if (is_directory(name)) {
            continue;
        }

        const Member member{index, m_zip->size(index)};

        if (!unknown.take(name)) {
            m_members.insert_or_assign(identifier_of(name), member);
        }
    }

    unknown.log(m_file);
}

} // namespace storage
