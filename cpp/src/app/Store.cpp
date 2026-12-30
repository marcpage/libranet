#include "Store.hpp"

#include <cstddef>
#include <filesystem>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#include "crypto/IHasher.hpp"
#include "io/FileReader.hpp"
#include "io/SafeWriteFile.hpp"
#include "types/Converter.hpp"
#include "types/Json.hpp"

using app::Store;
using crypto::IHasher;
using io::FileReader;
using io::SafeWriteFile;
using std::error_code;
using std::invalid_argument;
using std::optional;
using std::runtime_error;
using std::scoped_lock;
using std::size_t;
using std::string;
using std::string_view;
using std::to_string;
using std::filesystem::exists;
using std::filesystem::path;
using types::Converter;
using types::Json;

namespace {

constexpr string_view directory_name = "store";
constexpr string_view file_extension = ".json";

// The members of the object a file holds.
constexpr auto application_member = "application";
constexpr auto values_member = "values";

string sha256_of(string_view text) {
    const auto hasher = IHasher::Sha256();

    hasher->update(text);
    return hasher->hex_digest();
}

// The values of the store of application, named in lower case, that text
// holds. Throws std::invalid_argument when it does not hold that store.
Store::Values parse_store(string_view text, const string& application) {
    if (!Converter::is_utf8(text)) {
        throw invalid_argument("An application's store must be UTF-8");
    }

    auto store = Json::parse(text);

    if (!store.is_object() || !store.has(application_member) || !store.has(values_member)
        || !store.at(values_member).is_object()) {
        throw invalid_argument("Not an application's store");
    }

    if (store.at(application_member) != Json(application)) {
        throw invalid_argument("Not the store of this application");
    }

    return std::move(store.at(values_member).object());
}

// None when there is no file. Throws std::runtime_error when it cannot be
// read, or does not hold the store of application, named in lower case.
Store::Values read_store(const path& file, const string& application) {
    if (!exists(file)) {
        return {};
    }

    try {
        return parse_store(FileReader(file).read_all(), application);
    } catch (const invalid_argument& error) {
        throw runtime_error("Cannot use the store of " + application + " in " + file.string()
                            + ": " + error.what());
    }
}

string store_text(const string& application, Store::Values values) {
    Json::Object store;

    store.emplace(application_member, application);
    store.emplace(values_member, std::move(values));
    return Json(std::move(store)).to_string();
}

// Throws Store::Changed when there is an if_match, and values holds none at
// key that it asks for.
void check_match(const Store::Values& values, const string& key,
                 const optional<Store::ETags>& if_match) {
    if (!if_match) {
        return;
    }

    const auto held = values.find(key);

    if (values.end() == held) {
        throw Store::Changed("No value is held to match: " + key);
    }

    if (0 == if_match->count(string(Store::any_etag))
        && 0 == if_match->count(Store::etag(held->second))) {
        throw Store::Changed("The value held does not match: " + key);
    }
}

} // namespace

namespace app {

string Store::etag(const Json& value) {
    return "\"sha256-" + sha256_of(value.to_string()) + "\"";
}

Store::Store(const path& data_dir, size_t max_store_size)
    : m_directory(data_dir / directory_name)
    , m_max_store_size(max_store_size) {}

path Store::file(string_view application) const {
    return m_directory / (sha256_of(Converter::lower_case(application)) + string(file_extension));
}

Store::Values Store::values(string_view application) const {
    const scoped_lock lock(m_mutex);

    return read_store(file(application), Converter::lower_case(application));
}

bool Store::put(const Place& place, const Json& value, const optional<ETags>& if_match) {
    const auto application = Converter::lower_case(place.application);
    const auto store_file = file(application);
    const scoped_lock lock(m_mutex);
    auto kept = read_store(store_file, application);

    check_match(kept, place.key, if_match);

    const auto added = kept.insert_or_assign(place.key, value).second;
    const auto text = store_text(application, std::move(kept));

    if (text.size() > m_max_store_size) {
        throw TooLarge("An application's store is limited to " + to_string(m_max_store_size)
                       + " bytes, and would be " + to_string(text.size()));
    }

    // The file nests a value deeper than it was sent, so one read within the
    // parser's limit can be past it here. Saved, it would leave a file that
    // could never be read or changed again.
    (void)parse_store(text, application);

    SafeWriteFile(store_file).write(text);
    return !added;
}

// Not held to the limit on size, so that a store past one since lowered can
// be brought back under it.
bool Store::remove(const Place& place, const optional<ETags>& if_match) {
    const auto application = Converter::lower_case(place.application);
    const auto store_file = file(application);
    const scoped_lock lock(m_mutex);
    auto kept = read_store(store_file, application);

    check_match(kept, place.key, if_match);

    if (0 == kept.erase(place.key)) {
        return false;
    }

    if (!kept.empty()) {
        SafeWriteFile(store_file).write(store_text(application, std::move(kept)));
        return true;
    }

    error_code error;

    (void)std::filesystem::remove(store_file, error);

    if (error) {
        throw runtime_error("Failed to remove file: " + store_file.string() + ": "
                            + error.message());
    }

    return true;
}

} // namespace app
