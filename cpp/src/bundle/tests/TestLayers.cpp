#include <gtest/gtest.h>
#include <cstddef>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

#include "bundle/Bundle.hpp"
#include "bundle/EntryPath.hpp"
#include "bundle/Layers.hpp"

using bundle::Bundle;
using bundle::EntryPath;
using bundle::Layers;
using std::get;
using std::invalid_argument;
using std::map;
using std::nullopt;
using std::optional;
using std::runtime_error;
using std::size_t;
using std::string;
using std::to_string;

namespace {

// Paths, each with the one part of the file there, or none where it is hidden.
using Files = map<string, optional<string>>;

Bundle::Directory directory(const Files& files, Bundle::CasPaths extensions) {
    Bundle::Directory made;

    for (const auto& [path, part] : files) {
        optional<Bundle::Entry> entry;

        if (part) {
            entry = Bundle::File({*part}, nullopt, {});
        }

        made.entries.emplace(EntryPath::parse(path), std::move(entry));
    }

    made.extensions = std::move(extensions);
    return made;
}

// Bundles by the path naming each, counting how often each is asked for.
class Store {
public:
    void put(const string& path, Bundle::Contents contents) {
        m_bundles.insert_or_assign(path, Bundle(std::move(contents)));
    }

    [[nodiscard]] Layers resolve(const Bundle::Directory& top) {
        return Layers::resolve(top, [this](const string& path) -> optional<Bundle> {
            ++m_loads[path];
            const auto found = m_bundles.find(path);

            return found == m_bundles.end() ? nullopt : optional(found->second);
        });
    }

    // How often path was asked for.
    [[nodiscard]] size_t loads(const string& path) const {
        const auto found = m_loads.find(path);

        return found == m_loads.end() ? 0 : found->second;
    }

    // Why top cannot be resolved, or nothing if it can.
    [[nodiscard]] string refusal(const Bundle::Directory& top) {
        try {
            (void)resolve(top);
        } catch (const invalid_argument& error) {
            return error.what();
        }

        return "";
    }

private:
    map<string, Bundle> m_bundles;
    map<string, size_t> m_loads;
};

// The files layers has, as directory() takes them. Throws
// std::bad_variant_access when an entry is no file.
Files files_of(const Layers& layers) {
    Files files;

    for (const auto& [path, entry] : layers.entries()) {
        files.emplace(path.to_string(), get<Bundle::File>(entry).parts().at(0));
    }

    return files;
}

// Puts count bundles in store, each extending the next, with a file in the
// last. What extends the first comes back.
Bundle::Directory chain(Store& store, size_t count) {
    for (size_t index = 1; index < count; ++index) {
        store.put(to_string(index), directory({}, {to_string(index + 1)}));
    }

    store.put(to_string(count), directory({{"last", "part"}}, {}));
    return directory({}, {"1"});
}

} // namespace

TEST(LayersTest, VisibleEntriesLeaveOutTheHiddenPaths) {
    const auto entries = directory({{"kept", "sha256/aa"}, {"hidden", nullopt}}, {}).entries;
    const auto visible = Layers::visible(entries);

    ASSERT_EQ(visible.size(), 1U);
    EXPECT_EQ(visible.begin()->first.to_string(), "kept");
}

TEST(LayersTest, EntriesThatMustAllBeVisibleHideNoPath) {
    const auto shown = directory({{"a", "sha256/aa"}, {"b", "sha256/bb"}}, {}).entries;
    const auto hiding = directory({{"kept", "sha256/aa"}, {"hidden", nullopt}}, {}).entries;

    EXPECT_EQ(Layers::all_visible(shown, "A version").size(), 2U);

    try {
        (void)Layers::all_visible(hiding, "A version");
        FAIL() << "A hidden path must be refused";
    } catch (const invalid_argument& error) {
        EXPECT_EQ(string(error.what()), "A version must not hide a path: hidden");
    }
}

TEST(LayersTest, NoExtensions) {
    Store store;

    const auto layers = store.resolve(directory({{"index.html", "index"}}, {}));

    EXPECT_EQ(files_of(layers), (Files{{"index.html", "index"}}));
    EXPECT_TRUE(layers.missing().empty());
}

// BundleSpecification §4.3.
TEST(LayersTest, SpecificationExample) {
    Store store;
    store.put("A", directory({{"README.md", "v2"}, {"docs/spec.md", "spec"}}, {"B"}));
    store.put("B", directory({{"README.md", "v1"}, {"LICENSE", "license"}}, {}));

    const auto layers = store.resolve(directory({{"README.md", "v3"}}, {"A"}));

    EXPECT_EQ(files_of(layers),
              (Files{{"README.md", "v3"}, {"LICENSE", "license"}, {"docs/spec.md", "spec"}}));
}

TEST(LayersTest, EarlierExtensionsWin) {
    Store store;
    store.put("A", directory({{"shared", "a"}}, {}));
    store.put("B", directory({{"shared", "b"}, {"both", "b"}}, {}));
    store.put("C", directory({{"shared", "c"}, {"both", "c"}, {"only", "c"}}, {}));

    const auto layers = store.resolve(directory({}, {"A", "B", "C"}));

    EXPECT_EQ(files_of(layers), (Files{{"shared", "a"}, {"both", "b"}, {"only", "c"}}));
}

TEST(LayersTest, WhatAnExtensionExtendsWinsOverTheNext) {
    Store store;
    store.put("A", directory({}, {"A1"}));
    store.put("A1", directory({{"key", "a1"}}, {}));
    store.put("B", directory({{"key", "b"}}, {}));

    EXPECT_EQ(files_of(store.resolve(directory({}, {"A", "B"}))), (Files{{"key", "a1"}}));
}

TEST(LayersTest, EntryIsReplacedWhateverItsKind) {
    Store store;
    store.put("A", directory({{"docs", "file"}}, {}));
    auto top = directory({}, {"A"});
    top.entries.emplace(EntryPath::parse("docs"), Bundle::Symlink("elsewhere"));

    const auto layers = store.resolve(top);

    ASSERT_EQ(layers.entries().size(), 1);
    EXPECT_EQ(get<Bundle::Symlink>(layers.entries().begin()->second).target(), "elsewhere");
}

TEST(LayersTest, NullHidesWhatIsBeneath) {
    Store store;
    store.put("A", directory({{"old", "a"}, {"older", nullopt}, {"kept", "a"}}, {"B"}));
    store.put("B", directory({{"old", "b"}, {"older", "b"}}, {}));

    const auto layers = store.resolve(directory({{"old", nullopt}}, {"A"}));

    EXPECT_EQ(files_of(layers), (Files{{"kept", "a"}}));
}

TEST(LayersTest, NullDoesNotHideWhatIsAbove) {
    Store store;
    store.put("A", directory({{"file", nullopt}}, {}));

    EXPECT_EQ(files_of(store.resolve(directory({{"file", "new"}}, {"A"}))),
              (Files{{"file", "new"}}));
}

TEST(LayersTest, ExtensionMetAgainKeepsItsFirstPlace) {
    Store store;
    store.put("A", directory({}, {"X"}));
    store.put("B", directory({{"key", "b"}}, {"X"}));
    store.put("X", directory({{"key", "x"}}, {}));

    EXPECT_EQ(files_of(store.resolve(directory({}, {"A", "B"}))), (Files{{"key", "x"}}));
    EXPECT_EQ(store.loads("X"), 1);
}

TEST(LayersTest, EveryMissingExtensionIsNamedOnce) {
    Store store;
    store.put("A", directory({}, {"M2", "B"}));
    store.put("B", directory({}, {"M3", "M1"}));

    const auto layers = store.resolve(directory({{"file", "part"}}, {"M1", "A", "M2"}));

    EXPECT_EQ(layers.missing(), (Bundle::CasPaths{"M1", "M2", "M3"}));
    EXPECT_TRUE(layers.entries().empty());
}

TEST(LayersTest, ExtensionMustBeADirectory) {
    const string reason = "An extension must be a directory bundle: A";
    const auto top = directory({}, {"A"});
    Store store;

    store.put("A", Bundle::File({}, nullopt, {}));
    EXPECT_EQ(store.refusal(top), reason);
    store.put("A", Bundle::Symlink("elsewhere"));
    EXPECT_EQ(store.refusal(top), reason);
    store.put("A", Bundle::DirectoryMarker{});
    EXPECT_EQ(store.refusal(top), reason);
    store.put("A", Bundle::Signed{});
    EXPECT_EQ(store.refusal(top), reason);
    store.put("A", Bundle::PasswordProtected{});
    EXPECT_EQ(store.refusal(top), reason);
}

TEST(LayersTest, RefusalDoesNotShowTheKey) {
    const string path = "sha256/aaaa/AES256-CBC/bbbb";
    Store store;
    store.put(path, Bundle::DirectoryMarker{});

    EXPECT_EQ(store.refusal(directory({}, {path})),
              "An extension must be a directory bundle: sha256/aaaa");
}

TEST(LayersTest, ReadsAsManyExtensionsAsItMay) {
    constexpr size_t most = 1024;
    Store store;
    auto top = chain(store, most);
    // Met before, so not counted again.
    top.extensions.emplace_back("1");

    EXPECT_EQ(files_of(store.resolve(top)), (Files{{"last", "part"}}));
}

TEST(LayersTest, MoreExtensionsAreRefused) {
    constexpr size_t too_many = 1025;
    Store store;
    const auto top = chain(store, too_many);

    EXPECT_EQ(store.refusal(top), "A directory must not reach more than 1024 extensions");
    EXPECT_EQ(store.loads("1025"), 0);
}

TEST(LayersTest, WhatLoadThrowsIsLetThrough) {
    const auto load = [](const string& path) -> optional<Bundle> {
        throw runtime_error("Cannot read " + path);
    };

    EXPECT_THROW((void)Layers::resolve(directory({}, {"A"}), load), runtime_error);
}

// "docs-old" sorts between "docs" and what is beneath it.
TEST(LayersTest, FirstBeneathADirectory) {
    Layers::Entries entries;

    for (const auto* const path : {"about", "docs", "docs-old", "docs/a", "docs/b", "zoo"}) {
        entries.emplace(EntryPath::parse(path), Bundle::DirectoryMarker{});
    }

    EXPECT_EQ(Layers::first_beneath(entries, "")->first.to_string(), "about");
    EXPECT_EQ(Layers::first_beneath(entries, "docs")->first.to_string(), "docs/a");
    EXPECT_EQ(Layers::first_beneath(entries, "zoo"), entries.end());
}
