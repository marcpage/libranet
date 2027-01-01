#include "DataDir.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <numeric>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "DataNotStored.hpp"
#include "HashPrefix.hpp"
#include "IDataSource.hpp"
#include "Identifier.hpp"
#include "io/FileReader.hpp"
#include "io/SafeWriteFile.hpp"
#include "logger/Logger.hpp"
#include "msg/Channel.hpp"

using io::FileReader;
using io::SafeWriteFile;
using msg::Channel;
using std::accumulate;
using std::error_code;
using std::invalid_argument;
using std::make_shared;
using std::nullopt;
using std::optional;
using std::runtime_error;
using std::size_t;
using std::string;
using std::string_view;
using std::uintmax_t;
using std::vector;
using std::filesystem::directory_entry;
using std::filesystem::directory_iterator;
using std::filesystem::exists;
using std::filesystem::file_size;
using std::filesystem::is_regular_file;
using std::filesystem::path;
using storage::DataNotStored;
using storage::IDataSource;
using storage::Identifier;

namespace {

using Held = IDataSource::Held;

// How many of a hash's digits name the directory it is kept in.
constexpr size_t directory_digits = 3;

path path_of(const path& root, const Identifier& identifier) {
    return root / identifier.algorithm()
           / identifier.hash().substr(0, directory_digits) / identifier.hash();
}

// The directories in directory, or none when it cannot be read, as when
// nothing has been put there yet.
vector<path> subdirectories(const path& directory) {
    vector<path> found;
    error_code error;

    for (const auto& entry : directory_iterator(directory, error)) {
        if (entry.is_directory(error)) {
            found.push_back(entry.path());
        }
    }

    return found;
}

// The body held at entry, in a directory of algorithm's: nothing when entry
// is not a file, is gone, or is not where the store keeps the body of the
// identifier its name gives, as a hash in upper case, or in the wrong
// directory, is not.
optional<Held> held_at(const path& root, const string& algorithm,
                       const directory_entry& entry) {
    error_code error;

    if (!entry.is_regular_file(error)) {
        return nullopt;
    }

    const auto length = entry.file_size(error);

    if (error) {
        return nullopt;
    }

    try {
        Identifier identifier(algorithm, entry.path().filename().string());

        if (path_of(root, identifier) == entry.path()) {
            return Held{std::move(identifier), length};
        }
    } catch (const invalid_argument& refused) {
        // Not named by a hash of the algorithm: no body held.
        lDebug << "Passing over" << entry.path().string() + ":" << refused.what();
        return nullopt;
    }

    return nullopt;
}

// Adds what directory, of algorithm's, holds whose hash starts with digits.
// Anything else there whose name starts with them is warned of and skipped,
// but for a body being written, and for what is removed while it is read.
void add_held(const path& root, const path& directory, const string& algorithm,
              string_view digits, vector<Held>& held) {
    error_code error;

    for (const auto& entry : directory_iterator(directory, error)) {
        const auto name = entry.path().filename().string();

        if (0 != name.compare(0, digits.size(), digits)
            || SafeWriteFile::is_partial(entry.path())) {
            continue;
        }

        auto found = held_at(root, algorithm, entry);

        if (found) {
            held.push_back(std::move(*found));
        } else if (entry.exists(error)) {
            lWarn << "Skipping what the store does not keep as a body:" << entry.path().string();
        }
    }
}

// What is held whose hash starts with digits, in lower-case hex, or all that
// is held for none. Only the directories of supported algorithms, and of
// them only those that can hold such a hash, are read.
vector<Held> held_in(const path& root, string_view digits) {
    const auto directory_start = digits.substr(0, directory_digits);
    vector<Held> held;

    for (const auto& algorithm : subdirectories(root)) {
        if (!Identifier::is_supported(algorithm.filename().string())) {
            continue;
        }

        for (const auto& directory : subdirectories(algorithm)) {
            const auto name = directory.filename().string();

            if (0 == name.compare(0, directory_start.size(), directory_start)) {
                add_held(root, directory, algorithm.filename().string(), digits, held);
            }
        }
    }

    return held;
}

} // namespace

namespace storage {

DataDir::Ptr DataDir::create(std::filesystem::path path) {
    return make_shared<DataDir>(std::move(path));
}

DataDir::DataDir(std::filesystem::path path)
    : m_directory(std::move(path)) {}

bool DataDir::has(const Identifier& identifier) const {
    return is_regular_file(path_of(m_directory, identifier));
}

optional<DataDir::Data> DataDir::get(const Identifier& identifier) const {
    const auto path = path_of(m_directory, identifier);
    error_code unsized;
    const auto length = file_size(path, unsized);

    if (unsized) {
        return nullopt;
    }

    try {
        auto buffer = FileReader(path).read_exact(length);

        // Cut short since its size was looked at.
        if (buffer.size() < length) {
            return nullopt;
        }

        return buffer;
    } catch (const runtime_error& error) {
        error_code gone;

        // Removed since its size was looked at, unless it is still there.
        if (exists(path, gone)) {
            lWarn << "Cannot read a body the store holds:" << error.what();
        } else {
            lDebug << "A body was removed as it was read:" << error.what();
        }

        return nullopt;
    }
}

void DataDir::put(const Identifier& identifier, const Data& body) const {
    try {
        SafeWriteFile file(path_of(m_directory, identifier));

        file.write(body);
    } catch (const runtime_error&) {
        Channel::post(DataNotStored{identifier});
        throw;
    }
}

// Only a file is a body, so a directory in its place is left.
bool DataDir::remove(const Identifier& identifier) const {
    const auto path = path_of(m_directory, identifier);
    error_code error;

    if (!has(identifier)) {
        return false;
    }

    const auto removed = std::filesystem::remove(path, error);

    if (error) {
        throw runtime_error("Failed to remove file: " + path.string() + ": "
                            + error.message());
    }

    return removed;
}

uintmax_t DataDir::size() const {
    const auto bodies = held();

    return accumulate(bodies.begin(), bodies.end(), uintmax_t{0},
                      [](uintmax_t total, const Held& body) {
        return total + body.size;
    });
}

vector<IDataSource::Held> DataDir::held() const {
    return held_in(m_directory, "");
}

DataDir::Identifiers DataDir::starting_with(const HashPrefix& prefix) const {
    Identifiers identifiers;

    for (auto& body : held_in(m_directory, prefix.to_string())) {
        identifiers.push_back(std::move(body.identifier));
    }

    return identifiers;
}

} // namespace storage
