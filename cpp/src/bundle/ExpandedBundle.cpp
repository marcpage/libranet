#include "ExpandedBundle.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

#include "Bundle.hpp"
#include "Layers.hpp"
#include "Protection.hpp"
#include "Reader.hpp"
#include "logger/Logger.hpp"
#include "types/Json.hpp"

using bundle::Bundle;
using bundle::ExpandedBundle;
using bundle::Layers;
using bundle::Protection;
using bundle::Reader;
using std::all_of;
using std::equal;
using std::find_if;
using std::get;
using std::get_if;
using std::holds_alternative;
using std::int64_t;
using std::invalid_argument;
using std::map;
using std::nullopt;
using std::optional;
using std::set;
using std::size_t;
using std::string;
using std::string_view;
using std::to_string;
using std::visit;
using types::Json;

namespace {

using Credentials = Protection::Credentials;
using Layering = ExpandedBundle::Layering;

// MARK: Content

// What is at each path, but for its metadata: the entry of a file or a
// symlink, or null for a directory, whether it has an entry or only entries
// beneath it. It points into the entries it is made from.
using Outline = map<string_view, const Bundle::Entry*>;

Outline outline_of(const Layers::Entries& entries) {
    Outline outline;

    for (const auto& [entry_path, entry] : entries) {
        const string_view path = entry_path.to_string();
        const auto is_directory = holds_alternative<Bundle::DirectoryMarker>(entry);

        outline.insert_or_assign(path, is_directory ? nullptr : &entry);

        for (auto end = path.find('/'); end != string_view::npos; end = path.find('/', end + 1)) {
            outline.emplace(path.substr(0, end), nullptr);
        }
    }

    return outline;
}

// Whether two of an outline's entries hold the same, whatever their metadata.
bool is_same_content(const Bundle::Entry* left, const Bundle::Entry* right) {
    if (nullptr == left || nullptr == right) {
        return left == right;
    }

    const auto* const left_file = get_if<Bundle::File>(left);
    const auto* const right_file = get_if<Bundle::File>(right);

    if (nullptr != left_file && nullptr != right_file) {
        return left_file->parts() == right_file->parts();
    }

    const auto* const left_link = get_if<Bundle::Symlink>(left);
    const auto* const right_link = get_if<Bundle::Symlink>(right);

    return nullptr != left_link && nullptr != right_link && *left_link == *right_link;
}

// MARK: Reading JSON

const Json& member(const Json& object, string_view key) {
    const auto* const value = object.find(key);

    if (nullptr == value) {
        throw invalid_argument("A bundle kept expanded must have \"" + string(key) + "\"");
    }

    return *value;
}

size_t count_of(const Json& layering, const string& key) {
    const auto* const value = layering.find(key);

    if (nullptr == value || !value->is_integer() || value->integer() < 0) {
        throw invalid_argument(R"("layering" must have a non-negative integer ")" + key + "\"");
    }

    return static_cast<size_t>(value->integer());
}

Reader::Name name_of(const Json& value) {
    const auto& path = member(value, ExpandedBundle::bundle_member);

    if (!path.is_string()) {
        throw invalid_argument("\"bundle\" must be a string");
    }

    return Reader::parse_name(path.string());
}

// What value keeps as held back, which is nothing when it does not say.
Bundle::Entries held_back_of(const Json& value) {
    const auto* const held_back = value.find("held_back");

    if (nullptr == held_back) {
        return {};
    }

    if (!held_back->is_object()) {
        throw invalid_argument("\"held_back\" must be an object");
    }

    const auto bundle = Bundle::from_json(Json::Object{{Bundle::contents_member, *held_back}});

    return get<Bundle::Directory>(bundle.contents()).entries;
}

// The directory bundle with the entries value keeps, which extends the layers
// beneath it, so that both are read as any bundle's are.
Bundle::Directory directory_of(const Json& value) {
    const auto& contents = member(value, Bundle::contents_member);
    const auto& beneath = member(value, "beneath");

    if (!contents.is_object()) {
        throw invalid_argument("\"contents\" must be an object");
    }

    if (!beneath.is_array()
        || !all_of(beneath.array().begin(), beneath.array().end(),
                   [](const Json& path) { return path.is_string(); })) {
        throw invalid_argument("\"beneath\" must be an array of strings");
    }

    const auto bundle =
        Bundle::from_json(Json::Object{
            {Bundle::contents_member, contents},
            {Bundle::extensions_member, beneath},
        });

    return get<Bundle::Directory>(bundle.contents());
}

// None when value has null for it, or nothing.
optional<Layering> layering_of(const Json& value, Bundle::CasPaths beneath) {
    const auto* const recorded = value.find(ExpandedBundle::layering_member);
    const auto is_known = nullptr != recorded && !recorded->is_null();
    const auto layer_count = is_known ? count_of(*recorded, ExpandedBundle::layers_member) : 0;

    if (layer_count != beneath.size()) {
        throw invalid_argument("\"beneath\" must list a bundle for each of the "
                               + to_string(layer_count) + " layers, not "
                               + to_string(beneath.size()));
    }

    if (!is_known) {
        return nullopt;
    }

    return Layering{
        std::move(beneath),
        count_of(*recorded, ExpandedBundle::extension_count_member),
    };
}

// MARK: Reading from the store

// Where top, which name names and which reaches extension_count extensions,
// sits: the layers beneath it are what it lists from a version it supersedes
// on. None when it lists one of them twice, as then that cannot be told.
optional<Layering> listed_layering(const Reader::Name& name, const Bundle::Directory& top,
                                   size_t extension_count) {
    const set<string> versions(top.versions.begin(), top.versions.end());
    const auto first =
        find_if(top.extensions.begin(), top.extensions.end(),
                [&versions](const string& path) { return versions.count(path) > 0; });
    Bundle::CasPaths beneath(first, top.extensions.end());

    if (set<string>(beneath.begin(), beneath.end()).size() < beneath.size()) {
        lWarn << Reader::identifier_of(name).to_string()
              << "lists a layer beneath it twice, so the version after it is stored whole";
        return nullopt;
    }

    return Layering{std::move(beneath), extension_count};
}

} // namespace

namespace bundle {

bool operator==(const ExpandedBundle::Layering& left, const ExpandedBundle::Layering& right) {
    return left.beneath == right.beneath && left.extension_count == right.extension_count;
}

bool operator!=(const ExpandedBundle::Layering& left, const ExpandedBundle::Layering& right) {
    return !(left == right);
}

ExpandedBundle ExpandedBundle::from_json(const Json& value) {
    auto name = name_of(value);
    auto directory = directory_of(value);
    auto layering = layering_of(value, std::move(directory.extensions));
    auto entries = Layers::all_visible(directory.entries, "A bundle kept expanded");
    ExpandedBundle expanded(std::move(name), std::move(entries), std::move(layering));

    expanded.hold_back(held_back_of(value));
    return expanded;
}

optional<ExpandedBundle> ExpandedBundle::read(const Reader& reader, const Reader::Name& name,
                                              const optional<Credentials>& credentials) {
    const auto top = reader.read_stored(name, credentials);

    if (!top) {
        return nullopt;
    }

    const auto* const directory = get_if<Bundle::Directory>(&top->contents());

    if (nullptr == directory) {
        throw invalid_argument("Not a directory bundle that can be read: "
                               + Reader::identifier_of(name).to_string());
    }

    size_t extension_count = 0;
    const auto layers = Layers::resolve(
        *directory, [&reader, &credentials, &extension_count](const string& path) {
        ++extension_count;
        return reader.read_stored(Reader::parse_name(path), credentials);
    });

    if (!layers.missing().empty()) {
        return nullopt;
    }

    return ExpandedBundle(name, layers.entries(),
                          listed_layering(name, *directory, extension_count));
}

ExpandedBundle::ExpandedBundle(Reader::Name name, Layers::Entries entries,
                               optional<Layering> layering)
    : m_name(std::move(name))
    , m_entries(std::move(entries))
    , m_layering(std::move(layering)) {
    if (m_layering && m_layering->extension_count < m_layering->beneath.size()) {
        throw invalid_argument("A bundle must reach at least as many extensions as the "
                               + to_string(m_layering->beneath.size())
                               + " layers beneath it, not "
                               + to_string(m_layering->extension_count));
    }
}

const Reader::Name& ExpandedBundle::name() const noexcept {
    return m_name;
}

const Layers::Entries& ExpandedBundle::entries() const noexcept {
    return m_entries;
}

const optional<ExpandedBundle::Layering>& ExpandedBundle::layering() const noexcept {
    return m_layering;
}

const Bundle::Entries& ExpandedBundle::held_back() const noexcept {
    return m_held_back;
}

void ExpandedBundle::hold_back(Bundle::Entries unpublished) {
    m_held_back = std::move(unpublished);
}

Bundle::Entries ExpandedBundle::last_seen_entries() const {
    Bundle::Entries seen(m_entries.begin(), m_entries.end());

    for (const auto& [path, entry] : m_held_back) {
        if (entry) {
            seen.insert_or_assign(path, entry);
        } else {
            seen.erase(path);
        }
    }

    return seen;
}

Bundle::Entries ExpandedBundle::changes(const Layers::Entries& version) const {
    Bundle::Entries changed;

    for (const auto& [path, entry] : version) {
        const auto found = m_entries.find(path);

        if (found == m_entries.end() || found->second != entry) {
            changed.emplace_hint(changed.end(), path, entry);
        }
    }

    for (const auto& [path, entry] : m_entries) {
        if (version.find(path) == version.end()) {
            changed.emplace(path, nullopt);
        }
    }

    return changed;
}

bool ExpandedBundle::changes_content(const Layers::Entries& version) const {
    const auto before = outline_of(m_entries);
    const auto after = outline_of(version);

    return !equal(before.begin(), before.end(), after.begin(), after.end(),
                  [](const auto& left, const auto& right) {
        return left.first == right.first
               && is_same_content(left.second, right.second);
    });
}

Json ExpandedBundle::to_json() const {
    Bundle::Directory directory;
    directory.entries.insert(m_entries.begin(), m_entries.end());

    auto json = Bundle(std::move(directory)).to_json();
    const auto beneath = m_layering ? m_layering->beneath : Bundle::CasPaths();

    json[bundle_member] = visit([](const auto& named) { return named.to_string(); }, m_name);
    json["beneath"] = Json::Array(beneath.begin(), beneath.end());
    json[layering_member] = Json();

    if (m_layering) {
        Json::Object counts;

        counts.emplace(layers_member, static_cast<int64_t>(beneath.size()));
        counts.emplace(extension_count_member, static_cast<int64_t>(m_layering->extension_count));
        json[layering_member] = std::move(counts);
    }

    if (!m_held_back.empty()) {
        Bundle::Directory changed;

        changed.entries = m_held_back;
        json["held_back"] = Bundle(std::move(changed)).to_json().at(Bundle::contents_member);
    }

    return json;
}

} // namespace bundle
