#include <gtest/gtest.h>
#include <algorithm>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <variant>

#include "app/Shipped.hpp"
#include "bundle/Builder.hpp"
#include "bundle/Bundle.hpp"
#include "io/FileReader.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "storage/MemorySource.hpp"
#include "types/Constants.hpp"
#include "types/Converter.hpp"

using app::Shipped;
using bundle::Builder;
using bundle::Bundle;
using io::FileReader;
using std::any_of;
using std::get;
using std::get_if;
using std::make_shared;
using std::map;
using std::nullopt;
using std::runtime_error;
using std::set;
using std::string;
using std::filesystem::directory_iterator;
using std::filesystem::path;
using std::filesystem::recursive_directory_iterator;
using storage::IDataSource;
using storage::Identifier;
using storage::MemorySource;
using types::Converter;
using types::Megabyte;

namespace {

// Contents by path.
using Files = map<string, string>;

// applications/, as the source tree has it.
const path& applications() {
    static const path directory(LIBRANET_APPLICATIONS);

    return directory;
}

// Whether a path beneath applications/, or a directory it is in, is hidden, as
// the .DS_Store files Finder leaves are.
bool is_hidden(const path& relative) {
    return any_of(relative.begin(), relative.end(),
                  [](const path& name) { return '.' == name.string().front(); });
}

// The folder of each application, less the hidden ones.
set<string> folders() {
    set<string> names;

    for (const auto& entry : directory_iterator(applications())) {
        const auto name = entry.path().filename();

        if (entry.is_directory() && !is_hidden(name)) {
            names.insert(name.string());
        }
    }

    return names;
}

// The folder of the application served at name.
string folder_of(const string& name) {
    return "/" == name ? "root" : name;
}

// The files in an application's folder, less the hidden ones.
Files files_in(const string& folder) {
    const auto directory = applications() / folder;
    Files files;

    for (const auto& entry : recursive_directory_iterator(directory)) {
        const auto relative = entry.path().lexically_relative(directory);

        if (entry.is_regular_file() && !is_hidden(relative)) {
            files.emplace(relative.generic_string(), FileReader(entry.path()).read_all());
        }
    }

    return files;
}

// The id of the bundle an application's folder makes.
Identifier bundle_of(const string& folder) {
    Builder builder(make_shared<MemorySource>(), Megabyte);

    for (const auto& [file, content] : files_in(folder)) {
        builder.add(file, Converter::bytes_of(content));
    }

    return builder.store_bundle();
}

// The content held under identifier, once decompressed. Throws
// std::runtime_error when there is none.
string held(const IDataSource& source, const Identifier& identifier) {
    const auto body = source.get(identifier);
    const auto content = body ? identifier.content_of(*body, Megabyte) : nullopt;

    if (!content) {
        throw runtime_error("Nothing is held under " + identifier.to_string());
    }

    return Converter::text_of(*content);
}

// The files of the bundle held under identifier, read from their parts.
// Throws std::runtime_error when it has an entry that is no file.
Files files_held(const IDataSource& source, const Identifier& identifier) {
    const auto bundle = Bundle::parse(held(source, identifier));
    Files files;

    for (const auto& [name, entry] : get<Bundle::Directory>(bundle.contents()).entries) {
        const auto* const file = entry ? get_if<Bundle::File>(&*entry) : nullptr;

        if (nullptr == file) {
            throw runtime_error("The bundle holds no file at " + name.to_string());
        }

        auto& content = files[name.to_string()];

        for (const auto& part : file->parts()) {
            content += held(source, Identifier::parse(part));
        }
    }

    return files;
}

} // namespace

// The root application is served at "/", and the Chaos page at no name.
TEST(ShippedTest, NamesEachApplicationForItsFolder) {
    const Shipped shipped;
    auto expected = folders();
    set<string> names;

    EXPECT_EQ(expected.erase("root"), 1);
    EXPECT_EQ(expected.erase("chaos"), 1);
    expected.insert("/");

    for (const auto& [name, bundle] : shipped.bundles()) {
        names.insert(name);
    }

    EXPECT_EQ(names, expected);
}

TEST(ShippedTest, NamesTheBundleEachFolderMakes) {
    const Shipped shipped;

    for (const auto& [name, bundle] : shipped.bundles()) {
        EXPECT_EQ(bundle.to_string(), bundle_of(folder_of(name)).to_string()) << name;
    }
}

TEST(ShippedTest, HoldsEveryFileOfEachApplication) {
    const Shipped shipped;

    for (const auto& [name, bundle] : shipped.bundles()) {
        const auto files = files_in(folder_of(name));

        EXPECT_EQ(files.count("index.html"), 1) << name;
        EXPECT_TRUE(files_held(*shipped.source(), bundle) == files) << name;
    }
}

TEST(ShippedTest, HoldsTheChaosPage) {
    const Shipped shipped;

    EXPECT_TRUE(files_held(*shipped.source(), bundle_of("chaos")) == files_in("chaos"));
}
