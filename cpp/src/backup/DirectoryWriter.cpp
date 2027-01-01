#include "DirectoryWriter.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <filesystem>
#include <ios>
#include <iterator>
#include <memory>
#include <optional>
#include <random>
#include <regex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <system_error>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include "bundle/AttributeRecorder.hpp"
#include "bundle/Bundle.hpp"
#include "bundle/EntryPath.hpp"
#include "bundle/FileReader.hpp"
#include "io/IgnoredPaths.hpp"
#include "io/PathInfo.hpp"
#include "logger/Logger.hpp"
#include "protocol/OnConflict.hpp"
#include "storage/Arrivals.hpp"
#include "storage/IDataSource.hpp"
#include "types/Check.hpp"

using backup::DirectoryWriter;
using bundle::AttributeRecorder;
using bundle::Bundle;
using bundle::EntryPath;
using bundle::FileReader;
using io::IgnoredPaths;
using io::PathInfo;
using protocol::OnConflict;
using std::array;
using std::back_inserter;
using std::byte;
using std::copy_if;
using std::errc;
using std::find;
using std::generic_category;
using std::get;
using std::get_if;
using std::hex;
using std::make_error_code;
using std::make_unique;
using std::min;
using std::nullopt;
using std::optional;
using std::ostringstream;
using std::pair;
using std::random_device;
using std::regex;
using std::regex_match;
using std::runtime_error;
using std::size_t;
using std::smatch;
using std::stoi;
using std::string;
using std::system_error;
using std::tie;
using std::time_t;
using std::uint32_t;
using std::unique_ptr;
using std::variant;
using std::vector;
using std::filesystem::create_directories;
using storage::Arrivals;
using storage::IDataSource;
using types::Check;

namespace {

using Missing = DirectoryWriter::Missing;

// Only the folder written into may be given through a symlink.
constexpr int top_flags = O_RDONLY | O_CLOEXEC | O_DIRECTORY;
constexpr int beneath_flags = O_RDONLY | O_CLOEXEC | O_DIRECTORY | O_NOFOLLOW;
constexpr int new_file_flags = O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW;

// For its owner alone, since a bundle does not record whether anyone else
// could read or write it.
constexpr mode_t new_file_mode = S_IRUSR | S_IWUSR;
// As much of it as the umask lets there be.
constexpr mode_t new_folder_mode = S_IRWXU | S_IRWXG | S_IRWXO;

// Not mode_t, which macOS has narrower than int, and so signed once inverted.
constexpr uint32_t write_bits = S_IWUSR | S_IWGRP | S_IWOTH;
constexpr uint32_t execute_bits = S_IXUSR | S_IXGRP | S_IXOTH;
constexpr uint32_t read_bits = S_IRUSR | S_IRGRP | S_IROTH;
// How far above who may execute is who may read.
constexpr unsigned read_above_execute = 2;

// Throws std::system_error for what errno says went wrong with path.
[[noreturn]] void fail(const string& what, const string& path) {
    throw system_error(errno, generic_category(), what + " " + path);
}

// open() and openat() take the mode of a file they make as C's variable
// arguments.
int open_at(int folder, const string& name, int flags, mode_t mode = 0) {
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg)
    return ::openat(folder, name.c_str(), flags, mode);
}

// Unlike any name an entry is likely to have, and one that
// io::SafeWriteFile::is_partial() tells, as one a crash leaves behind may be.
string temporary_name() {
    random_device random;
    ostringstream name;

    name << ".restore-" << hex << random() << random() << ".partial";
    return name.str();
}

// A file or symlink in a folder under a temporary name, removed when this is
// destroyed unless it was renamed.
class Temporary {
public:
    // Makes it with make, which is given its name, and says whether it was
    // made, with errno set if not. make must not use what is already there.
    // Throws std::system_error when it cannot be made.
    template<typename Function>
    Temporary(int folder, const string& path, const Function& make)
        : m_folder(folder) {
        // Names are so rarely taken that this many in a row means that
        // something else is wrong.
        constexpr auto most_attempts = 100;

        for (auto attempt = 1; !make(m_name); ++attempt) {
            if (EEXIST != errno || attempt >= most_attempts) {
                fail("Cannot make a temporary file for", path);
            }

            m_name = temporary_name();
        }
    }

    ~Temporary() {
        if (!m_is_renamed) {
            (void)::unlinkat(m_folder, m_name.c_str(), 0);
        }
    }

    // In place of any file or symlink at name.
    void rename_to(const string& name, const string& path) {
        if (0 != ::renameat(m_folder, m_name.c_str(), m_folder, name.c_str())) {
            fail("Cannot put in place", path);
        }

        m_is_renamed = true;
    }

    Temporary(const Temporary&) = delete;
    Temporary& operator=(const Temporary&) = delete;
    Temporary(Temporary&&) = delete;
    Temporary& operator=(Temporary&&) = delete;

private:
    int m_folder;
    string m_name = temporary_name();
    bool m_is_renamed = false;
};

// The path of the folder path is in, which is empty for the top, and path's
// name there.
pair<string, string> split(const string& path) {
    const auto slash = path.rfind('/');

    if (string::npos == slash) {
        return {"", path};
    }

    return {path.substr(0, slash), path.substr(slash + 1)};
}

// Those of first, then those only second has.
Missing combined(const Missing& first, const Missing& second) {
    auto all = first;

    copy_if(second.begin(), second.end(), back_inserter(all), [&first](const auto& identifier) {
        return find(first.begin(), first.end(), identifier) == first.end();
    });
    return all;
}

// So that a part that is not here fails the read, rather than being waited
// for.
FileReader::Settings without_waiting() {
    FileReader::Settings settings;

    settings.part_wait_ms = FileReader::Milliseconds::zero();
    return settings;
}

// The first size bytes of data, to the file path that output has open.
void write_all(int output, const vector<byte>& data, size_t size, const string& path) {
    size_t position = 0;

    while (position < size) {
        const auto written = ::write(output, &data.at(position), size - position);

        if (written < 0 && EINTR != errno) {
            fail("Cannot write", path);
        }

        if (written > 0) {
            position += static_cast<size_t>(written);
        }
    }
}

// What reader reads into buffer, or none at its end, or the parts the store
// has let go of since they were looked for.
variant<optional<size_t>, Missing> read_into(vector<byte>& buffer, FileReader& reader) {
    try {
        return reader.read_some(buffer.data(), buffer.size());
    } catch (const runtime_error& error) {
        auto missing = reader.missing_parts();

        if (missing.empty()) {
            throw;
        }

        lDebug << "Waiting for parts the store has let go of:" << error.what();
        return missing;
    }
}

// All that reader reads, to the file path that output has open, or as much of
// it as comes before a part that the store has let go of.
Missing copy_all(FileReader& reader, int output, const string& path) {
    constexpr size_t buffer_size = 65'536;
    vector<byte> buffer(buffer_size);

    while (true) {
        const auto result = read_into(buffer, reader);

        if (const auto* const missing = get_if<Missing>(&result)) {
            return *missing;
        }

        const auto& count = get<optional<size_t>>(result);

        if (!count) {
            return {};
        }

        write_all(output, buffer, *count, path);
    }
}

// mode, with who may write and execute as properties record it of the owner.
mode_t mode_of(mode_t mode, const Bundle::Properties& properties) {
    auto permissions = mode & ~execute_bits;

    // Whoever may read it may also run it or, for a folder, search it.
    if (properties.executable) {
        permissions |= (permissions & read_bits) >> read_above_execute;
    }

    if (!properties.writable) {
        permissions &= ~write_bits;
    }

    return static_cast<mode_t>(permissions);
}

// The seconds that zone, as "+01:30", is ahead of UTC. "Z" and none are UTC.
time_t seconds_ahead(const string& zone) {
    constexpr size_t minutes_start = 4;
    constexpr time_t seconds_per_minute = 60;
    constexpr time_t minutes_per_hour = 60;

    if (zone.size() <= 1) {
        return 0;
    }

    const auto minutes =
        (stoi(zone.substr(1, 2)) * minutes_per_hour) + stoi(zone.substr(minutes_start));

    return ('-' == zone.front() ? -minutes : minutes) * seconds_per_minute;
}

// The nanoseconds that digits, those after a second's decimal point, give,
// cut to the microsecond as the Python node cuts them.
int nanoseconds_of(string digits) {
    constexpr size_t microsecond_digits = 6;
    constexpr auto nanoseconds_per_microsecond = 1000;

    digits.resize(microsecond_digits, '0');
    return stoi(digits) * nanoseconds_per_microsecond;
}

// When text says, as RFC 3339 §5.6 has it, or without a zone, as the Python
// node allows. None for any other text.
optional<timespec> parse_time(const string& text) {
    // More than any time worth the name, so that no text from a bundle can
    // take long to match.
    constexpr size_t most_characters = 64;
    constexpr auto first_year = 1900;
    static const regex pattern(R"((\d{4})-(\d\d)-(\d\d)[Tt](\d\d):(\d\d):(\d\d)(?:\.(\d+))?)"
                               R"(([Zz]|[+-](?:[01]\d|2[0-3]):[0-5]\d)?)");
    smatch match;

    if (text.size() > most_characters || !regex_match(text, match, pattern)) {
        return nullopt;
    }

    std::tm date{};
    int field = 0;

    for (auto* const part : {
             &date.tm_year,
             &date.tm_mon,
             &date.tm_mday,
             &date.tm_hour,
             &date.tm_min,
             &date.tm_sec,
         }) {
        ++field;
        *part = stoi(match.str(static_cast<size_t>(field)));
    }

    date.tm_year -= first_year;
    --date.tm_mon;

    // timegm() makes a date that there is of one that there is not, as March
    // 1 of February 29 in most years.
    auto real = date;
    const auto seconds = ::timegm(&real);

    if (tie(date.tm_mon, date.tm_mday, date.tm_hour, date.tm_min, date.tm_sec)
        != tie(real.tm_mon, real.tm_mday, real.tm_hour, real.tm_min, real.tm_sec)) {
        return nullopt;
    }

    timespec when{};

    when.tv_sec = seconds - seconds_ahead(match.str(static_cast<size_t>(field) + 2));
    when.tv_nsec = nanoseconds_of(match.str(static_cast<size_t>(field) + 1));
    return when;
}

// Gives what descriptor has open, at path, the permissions and the time that
// properties record.
void set_mode_and_time(int descriptor, const string& path, const Bundle::Properties& properties) {
    // All that chmod() sets.
    constexpr mode_t mode_bits = S_ISUID | S_ISGID | S_ISVTX | new_folder_mode;
    struct stat status{};

    if (0 != ::fstat(descriptor, &status)
        || 0 != ::fchmod(descriptor, mode_of(status.st_mode & mode_bits, properties))) {
        fail("Cannot set the permissions of", path);
    }

    if (!properties.modified) {
        return;
    }

    const auto modified = parse_time(*properties.modified);

    if (!modified) {
        lWarn << "Leaving the time of" << path << "unset, as it is not an RFC 3339 one:"
              << *properties.modified;
        return;
    }

    // When it was last read, which is left as it is, then when it was changed.
    array<timespec, 2> times{};

    times.front().tv_nsec = UTIME_OMIT;
    times.back() = *modified;

    if (0 != ::futimens(descriptor, times.data())) {
        fail("Cannot set the time of", path);
    }
}

} // namespace

namespace backup {

// An open file or folder, closed when this is destroyed.
class DirectoryWriter::Descriptor {
public:
    explicit Descriptor(int value)
        : m_value(value) {}

    ~Descriptor() {
        if (m_value >= 0) {
            (void)::close(m_value);
        }
    }

    [[nodiscard]] int value() const noexcept {
        return m_value;
    }

    // Throws std::system_error when the last of the file at path cannot be
    // written, as some filesystems only then say.
    void close(const string& path) {
        const auto closed = ::close(m_value);

        // Closed even when it fails.
        m_value = -1;

        if (0 != closed && EINTR != errno) {
            fail("Cannot write", path);
        }
    }

    Descriptor(const Descriptor&) = delete;
    Descriptor& operator=(const Descriptor&) = delete;
    Descriptor(Descriptor&&) = delete;
    Descriptor& operator=(Descriptor&&) = delete;

private:
    int m_value;
};

DirectoryWriter::DirectoryWriter(const std::filesystem::path& folder,
                                 OnConflict::Behavior on_conflict, IgnoredPaths ignored,
                                 AttributeRecorder attributes, IDataSource::Ptr store,
                                 Arrivals& arrivals)
    : m_may_overwrite(OnConflict::Behavior::Overwrite == on_conflict)
    , m_ignored(std::move(ignored))
    , m_attributes(std::move(attributes))
    , m_store(Check::present(std::move(store), "The store of a bundle's parts"))
    , m_arrivals(&arrivals) {
    m_ignored.check(folder);
    create_directories(folder);
    m_top = make_unique<Descriptor>(open_at(AT_FDCWD, folder.string(), top_flags));

    if (m_top->value() < 0) {
        fail("Cannot open", folder.string());
    }
}

DirectoryWriter::~DirectoryWriter() = default;

DirectoryWriter::Missing DirectoryWriter::place_file(const EntryPath& path,
                                                     const Bundle::File& file) {
    const auto& shown = path.to_string();
    const auto& properties = file.metadata().properties;
    FileReader reader(file, nullopt, m_store, *m_arrivals, without_waiting());
    auto missing = combined(reader.missing_parts(),
                            m_attributes.missing_parts(properties.xattrs, *m_store));

    if (!missing.empty()) {
        return missing;
    }

    const auto [parent, name] = split(shown);
    const auto folder = _folder_at(parent);

    _make_way(folder, name, shown);

    int opened = -1;
    Temporary temporary(folder, shown, [&opened, folder](const string& candidate) {
        opened = open_at(folder, candidate, new_file_flags, new_file_mode);
        return opened >= 0;
    });
    Descriptor output(opened);

    missing = copy_all(reader, output.value(), shown);

    if (missing.empty()) {
        missing = _set_properties(output.value(), shown, properties);
    }

    if (!missing.empty()) {
        return missing;
    }

    output.close(shown);
    // Again, since a large file takes long enough to write for something to
    // have been put there meanwhile.
    _make_way(folder, name, shown);
    temporary.rename_to(name, shown);
    return {};
}

void DirectoryWriter::place_symlink(const EntryPath& path, const Bundle::Symlink& symlink) {
    const auto& shown = path.to_string();
    const auto [parent, name] = split(shown);
    const auto folder = _folder_at(parent);

    _make_way(folder, name, shown);

    // Renamed into place, so that what it replaces is there until it is.
    Temporary temporary(folder, shown, [&symlink, folder](const string& candidate) {
        return 0 == ::symlinkat(symlink.target().c_str(), folder, candidate.c_str());
    });

    temporary.rename_to(name, shown);
}

DirectoryWriter::Missing DirectoryWriter::place_directory(const EntryPath& path,
                                                          const Bundle::Properties& properties) {
    auto missing = m_attributes.missing_parts(properties.xattrs, *m_store);

    if (!missing.empty()) {
        return missing;
    }

    return _set_properties(_folder_at(path.to_string()), path.to_string(), properties);
}

const DirectoryWriter::Unset& DirectoryWriter::unset_attributes() const noexcept {
    return m_unset;
}

// The folder at path beneath the top, or the top for an empty path, open until
// the next is asked for. Each on the way is made if missing, and closed once
// the next is open, so that a path however deep holds few open.
int DirectoryWriter::_folder_at(const string& path) {
    if (path.empty()) {
        return m_top->value();
    }

    if (m_last && path == m_last_path) {
        return m_last->value();
    }

    unique_ptr<Descriptor> folder;
    size_t start = 0;

    while (start < path.size()) {
        const auto end = min(path.find('/', start), path.size());
        const auto parent = folder ? folder->value() : m_top->value();

        folder = _subfolder(parent, path.substr(start, end - start), path.substr(0, end));
        start = end + 1;
    }

    m_last = std::move(folder);
    m_last_path = path;
    return m_last->value();
}

// The folder called name in parent, which is at path beneath the top. It is
// made if missing, in place of a file or symlink that may be replaced.
unique_ptr<DirectoryWriter::Descriptor>
DirectoryWriter::_subfolder(int parent, const string& name, const string& path) const {
    auto folder = make_unique<Descriptor>(open_at(parent, name, beneath_flags));

    if (folder->value() < 0) {
        // Linux says the one of a symlink, and macOS the other.
        const auto is_other = ENOTDIR == errno || ELOOP == errno;

        if (!is_other && ENOENT != errno) {
            fail("Cannot open", path);
        }

        if (is_other) {
            _make_way(parent, name, path);

            if (0 != ::unlinkat(parent, name.c_str(), 0)) {
                fail("Cannot replace", path);
            }
        }

        if (0 != ::mkdirat(parent, name.c_str(), new_folder_mode)) {
            fail("Cannot make the folder", path);
        }

        folder = make_unique<Descriptor>(open_at(parent, name, beneath_flags));

        if (folder->value() < 0) {
            fail("Cannot open", path);
        }
    }

    // Asked of what is open, since another may be given its name meanwhile.
    if (m_ignored.includes(PathInfo::of_open(path, folder->value()))) {
        throw system_error(make_error_code(errc::permission_denied), "Is ignored: " + path);
    }

    return folder;
}

// Throws std::system_error unless name in folder, at path beneath the top, is
// free, or is something other than a folder that may be replaced.
void DirectoryWriter::_make_way(int folder, const string& name, const string& path) const {
    struct stat status{};

    if (0 != ::fstatat(folder, name.c_str(), &status, AT_SYMLINK_NOFOLLOW)) {
        if (ENOENT == errno) {
            return;
        }

        fail("Cannot look at", path);
    }

    if (!m_may_overwrite) {
        throw system_error(make_error_code(errc::file_exists), "May not be replaced: " + path);
    }

    if (S_ISDIR(status.st_mode)) {
        throw system_error(make_error_code(errc::is_a_directory),
                           "A folder is never replaced: " + path);
    }
}

// Gives what descriptor has open, at path beneath the top, all of properties.
// The parts of extended attributes that the store has let go of since they
// were looked for come back, and the rest is then left as it was.
DirectoryWriter::Missing DirectoryWriter::_set_properties(int descriptor, const string& path,
                                                          const Bundle::Properties& properties) {
    // First, since the permissions could forbid it.
    const auto result = m_attributes.set(descriptor, properties.xattrs, *m_store);

    if (const auto* const missing = get_if<AttributeRecorder::Missing>(&result)) {
        return *missing;
    }

    for (const auto& name_and_reason : get<AttributeRecorder::ReasonsByName>(result)) {
        ++m_unset[name_and_reason];
    }

    set_mode_and_time(descriptor, path, properties);
    return {};
}

} // namespace backup
