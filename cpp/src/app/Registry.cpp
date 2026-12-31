#include "Registry.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#include <sys/stat.h>

#include "OwnPages.hpp"
#include "Shipped.hpp"
#include "http/ApiPaths.hpp"
#include "http/Url.hpp"
#include "io/FileReader.hpp"
#include "io/SafeWriteFile.hpp"
#include "storage/Identifier.hpp"
#include "types/Converter.hpp"
#include "types/Json.hpp"

using app::OwnPages;
using app::Registry;
using http::config_api_path;
using http::config_path;
using http::Url;
using io::FileReader;
using io::SafeWriteFile;
using std::array;
using std::errc;
using std::error_code;
using std::find;
using std::generic_category;
using std::invalid_argument;
using std::min;
using std::nullopt;
using std::optional;
using std::runtime_error;
using std::scoped_lock;
using std::string;
using std::string_view;
using std::uintmax_t;
using std::filesystem::last_write_time;
using std::filesystem::path;
using storage::Identifier;
using types::Converter;
using types::Json;

namespace {

constexpr char separator = '/';

constexpr string_view file_name = "applications.json";

// The members of the object the file holds.
constexpr auto applications_member = "applications";
constexpr auto trusted_member = "trusted";

// HttpApi §2.
constexpr array<string_view, 4> reserved_names{
    "data",
    "web",
    OwnPages::chaos_name,
    Registry::config_name,
};

// Whether name, in lower case, is reserved.
bool is_reserved(string_view name) {
    return find(reserved_names.begin(), reserved_names.end(), name) != reserved_names.end();
}

bool is_segment(string_view name) {
    return !name.empty() && "." != name && ".." != name
           && string_view::npos == name.find(separator) && string_view::npos == name.find('\0');
}

// Throws invalid_argument for a name, in lower case, that no application may
// have.
void check_name(const string& name) {
    // The file could not be read back with such a name in it.
    if (!Converter::is_utf8(name)) {
        throw invalid_argument("An application's name must be UTF-8");
    }

    if (is_reserved(name) && Registry::config_name != name) {
        throw invalid_argument("An application must not have a reserved name: " + name);
    }

    if (!is_segment(name) && Registry::root_name != name) {
        throw invalid_argument("An application's name must be one path segment, or \"/\": "
                               + name);
    }
}

// A path's first segment, in lower case, and what follows it.
struct SplitPath {
    string name;
    string rest;
};

SplitPath split(string_view path) {
    const auto name_start = 0 == path.find(separator) ? 1U : 0U;
    const auto name_end = min(path.find(separator, name_start), path.size());

    return {
        Converter::lower_case(path.substr(name_start, name_end - name_start)),
        string(path.substr(name_end)),
    };
}

// Whether rest, what follows /config in a path, is /api, or is beneath it.
bool is_api(string_view rest) {
    constexpr auto api = config_api_path.substr(config_path.size());

    return Url::is_at_or_beneath(rest, api);
}

// Adds an application named given_name, in any case. Throws invalid_argument
// for a name it may not have, or that another in applications has.
void add_new(Registry::Applications& applications, string_view given_name,
             const Registry::Application& application) {
    const auto name = Converter::lower_case(given_name);

    check_name(name);

    if (!applications.emplace(name, application).second) {
        throw invalid_argument("Two applications must not have the same name: " + name);
    }
}

// Throws invalid_argument for config, in lower case.
void check_trustable(const string& name) {
    if (Registry::config_name == name) {
        throw invalid_argument("The /config application can be neither trusted nor untrusted");
    }
}

// The applications each of bundles is named for, none trusted. Throws
// invalid_argument when it is not an object of names and bundles.
Registry::Applications untrusted_from(const Json& bundles) {
    if (!bundles.is_object()) {
        throw invalid_argument("\"applications\" must be an object");
    }

    Registry::Applications applications;

    for (const auto& [name, bundle] : bundles.object()) {
        if (!bundle.is_string()) {
            throw invalid_argument("An application's bundle must be a string: " + name);
        }

        add_new(applications, name, {Identifier::parse(bundle.string()), false});
    }

    return applications;
}

// Trusts each of applications that names lists. Throws invalid_argument when it
// is not a list of the names of applications that can be.
void trust_each(const Json& names, Registry::Applications& applications) {
    if (!names.is_array()) {
        throw invalid_argument("\"trusted\" must be a list");
    }

    for (const auto& listed : names.array()) {
        if (!listed.is_string()) {
            throw invalid_argument("\"trusted\" must be a list of names");
        }

        const auto name = Converter::lower_case(listed.string());
        const auto named = applications.find(name);

        if (applications.end() == named) {
            throw invalid_argument("An application trusted must be registered: " + name);
        }

        check_trustable(name);
        named->second.is_trusted = true;
    }
}

// The registry text holds. Throws invalid_argument when it holds none.
Registry::Applications parse_registry(string_view text) {
    if (!Converter::is_utf8(text)) {
        throw invalid_argument("The registry must be UTF-8");
    }

    const auto registry = Json::parse(text);
    const auto* const bundles = registry.find(applications_member);
    const auto* const trusted = registry.find(trusted_member);

    if (nullptr == bundles) {
        throw invalid_argument("The registry must be an object with \"applications\"");
    }

    auto applications = untrusted_from(*bundles);

    if (nullptr != trusted) {
        trust_each(*trusted, applications);
    }

    return applications;
}

string registry_text(const Registry::Applications& applications) {
    Json::Object bundles;
    Json::Array trusted;

    for (const auto& [name, application] : applications) {
        bundles.emplace(name, application.bundle.to_string());

        if (application.is_trusted) {
            trusted.emplace_back(name);
        }
    }

    Json::Object registry;

    registry.emplace(applications_member, std::move(bundles));
    registry.emplace(trusted_member, std::move(trusted));
    return Json(std::move(registry)).to_file_text();
}

// Throws Registry::Unreadable, saying why.
Registry::Applications read_registry(const path& file) {
    try {
        return parse_registry(FileReader(file).read_all());
    } catch (const invalid_argument& error) {
        throw Registry::Unreadable("Cannot use the application registry in " + file.string() + ": "
                                   + error.what());
    } catch (const runtime_error& error) {
        throw Registry::Unreadable(string("Cannot read the application registry: ")
                                   + error.what());
    }
}

} // namespace

namespace app {

Json Registry::to_json(const Applications& applications) {
    Json::Object bundles;
    Json::Array trusted;

    for (const auto& [name, application] : applications) {
        bundles.emplace(name, application.bundle.to_string());

        if (application.is_trusted) {
            trusted.emplace_back(name);
        }
    }

    Json::Object registry;

    registry.emplace(applications_member, std::move(bundles));
    registry.emplace(trusted_member, std::move(trusted));
    return registry;
}

Registry::Registry(const path& data_dir, const Shipped::BundlesByName& initial)
    : m_file(data_dir / file_name) {
    for (const auto& [name, bundle] : initial) {
        add_new(m_initial, name, {bundle, config_name != Converter::lower_case(name)});
    }
}

const path& Registry::file() const noexcept {
    return m_file;
}

Registry::Applications Registry::applications() const {
    const scoped_lock lock(m_mutex);

    return _current();
}

optional<Registry::Place> Registry::place_of(string_view path) const {
    const auto [name, rest] = split(path);

    if (is_reserved(name)) {
        return nullopt;
    }

    const auto held = applications();
    const auto named = held.find(name);

    if (held.end() != named) {
        return Place{name, named->second, rest};
    }

    const auto root = held.find(string(root_name));

    if (held.end() == root) {
        return nullopt;
    }

    return Place{root->first, root->second, string(path)};
}

optional<Registry::Place> Registry::config_place_of(string_view path) const {
    const auto [name, rest] = split(path);

    if (config_name != name || is_api(rest)) {
        return nullopt;
    }

    const auto held = applications();
    const auto config = held.find(name);

    if (held.end() == config) {
        return nullopt;
    }

    return Place{name, config->second, rest};
}

void Registry::add(string_view given_name, const Identifier& bundle) {
    const auto name = Converter::lower_case(given_name);

    check_name(name);

    const scoped_lock lock(m_mutex);
    auto changed = _current();
    auto& application = changed[name];

    if (bundle != application.bundle) {
        application = {bundle, false};
    }

    _save(changed);
}

bool Registry::set_trusted(string_view given_name, bool new_trusted) {
    const auto name = Converter::lower_case(given_name);
    const scoped_lock lock(m_mutex);
    auto changed = _current();
    const auto named = changed.find(name);

    if (changed.end() == named) {
        return false;
    }

    check_trustable(name);
    named->second.is_trusted = new_trusted;
    _save(changed);
    return true;
}

bool Registry::remove(string_view name) {
    const scoped_lock lock(m_mutex);
    auto changed = _current();

    if (0 == changed.erase(Converter::lower_case(name))) {
        return false;
    }

    _save(changed);
    return true;
}

// The file is looked at before it is read, so what is kept is never older than
// the version it is kept as.
Registry::Applications Registry::_current() const {
    const auto version = _version();

    if (!version) {
        m_kept.reset();
        return m_initial;
    }

    if (!m_kept || m_kept->version.inode != version->inode
        || m_kept->version.size != version->size
        || m_kept->version.modified != version->modified) {
        m_kept = Kept{*version, read_registry(m_file)};
    }

    return m_kept->applications;
}

// What was saved is read back when it is next asked for, in case the file
// changes again first.
void Registry::_save(const Applications& changed) {
    SafeWriteFile(m_file).write(to_json(changed).to_string());
    m_kept.reset();
}

// Nothing when there is no file.
optional<Registry::Version> Registry::_version() const {
    struct stat status{};

    error_code error;

    if (0 != ::stat(m_file.c_str(), &status)) {
        error = error_code(errno, generic_category());
    }

    const auto modified = error ? decltype(Version::modified){} : last_write_time(m_file, error);

    if (errc::no_such_file_or_directory == error) {
        return nullopt;
    }

    if (error) {
        throw Unreadable("Cannot look at the application registry in " + m_file.string() + ": "
                         + error.message());
    }

    return Version{
        static_cast<uintmax_t>(status.st_ino),
        static_cast<uintmax_t>(status.st_size),
        modified,
    };
}

} // namespace app
