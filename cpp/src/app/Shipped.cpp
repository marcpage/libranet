#include "Shipped.hpp"

#include <map>
#include <memory>
#include <optional>
#include <string>

#include "OwnPages.hpp"
#include "bundle/Builder.hpp"
#include "storage/IDataSource.hpp"
#include "storage/MemorySource.hpp"
#include "types/Constants.hpp"
#include "types/Converter.hpp"

using app::OwnPages;
using bundle::Builder;
using std::make_shared;
using std::map;
using std::nullopt;
using std::optional;
using std::string;
using storage::IDataSource;
using storage::MemorySource;
using types::Converter;
using types::Megabyte;

namespace {

// Not storage.max_object_bytes, which a node may set lower: a file cut into
// other parts would give its application another content id.
constexpr auto part_size = Megabyte;

// The name the application in folder is served at, or nothing for one that is
// not served at a name.
optional<string> name_of(const string& folder) {
    if ("root" == folder) {
        return "/";
    }

    // Reserved for the Chaos endpoint, whose page this is (HttpApi §13.6).
    if (OwnPages::chaos_name == folder) {
        return nullopt;
    }

    return folder;
}

} // namespace

namespace app {

Shipped::Shipped()
    : m_source(make_shared<MemorySource>()) {
    map<string, Builder> builders;

    for (const auto& [path, content] : _built_in()) {
        const auto folder_end = path.find('/');
        const auto folder = path.substr(0, folder_end);
        auto& builder = builders.try_emplace(folder, m_source, part_size).first->second;

        // Skips none: the build leaves out the hidden files, and the tests
        // check that every other is held.
        builder.add(path.substr(folder_end + 1), Converter::bytes_of(content));
    }

    for (const auto& [folder, builder] : builders) {
        const auto bundle = builder.store_bundle();
        const auto name = name_of(folder);

        if (name) {
            m_bundles.emplace(*name, bundle);
        }
    }
}

const Shipped::BundlesByName& Shipped::bundles() const noexcept {
    return m_bundles;
}

const IDataSource::Ptr& Shipped::source() const noexcept {
    return m_source;
}

} // namespace app
