#include <gtest/gtest.h>
#include <filesystem>
#include <future>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "app/Registry.hpp"
#include "app/Shipped.hpp"
#include "io/tests/Fixtures.hpp"
#include "storage/Identifier.hpp"
#include "storage/tests/Fixtures.hpp"
#include "types/Converter.hpp"
#include "types/Json.hpp"

using app::Registry;
using app::Shipped;
using fixtures::read_file;
using fixtures::ScratchDirectory;
using fixtures::write_file;
using std::async;
using std::future;
using std::invalid_argument;
using std::launch;
using std::set;
using std::string;
using std::string_view;
using std::to_string;
using std::vector;
using std::filesystem::exists;
using std::filesystem::remove;
using storage::Identifier;
using testing::Test;
using types::Converter;
using types::Json;
using namespace std::string_literals;

namespace {

// Where no registry is kept, so that one there holds what it is made with.
constexpr auto no_data_dir = "/nosuch";

// A bundle's id, another for each text.
Identifier bundle_of(string_view text) {
    return Identifier::of(Converter::bytes_of(text));
}

// A root application, /config's, and one more.
Registry three_applications() {
    return Registry(no_data_dir, {
                                     {"/", bundle_of("root")},
                                     {"config", bundle_of("config")},
                                     {"movie", bundle_of("movie")},
                                 });
}

// Whether an application of this name is refused.
bool refused(const string& name) {
    try {
        const Registry made(no_data_dir, {{name, bundle_of("any")}});
    } catch (const invalid_argument&) {
        return true;
    }

    return false;
}

// The name of the application path leads to, a space, and the path within it.
// "none" when it leads to none.
string place_in(const Registry& applications, string_view path) {
    const auto place = applications.place_of(path);

    return place ? place->name + " " + place->path : "none";
}

// The same of a path on /config's port.
string config_place_in(const Registry& applications, string_view path) {
    const auto place = applications.config_place_of(path);

    return place ? place->name + " " + place->path : "none";
}

// Whether change is refused as an argument the registry cannot take.
template<typename Change>
bool refuses(const Change& change) {
    try {
        change();
    } catch (const invalid_argument&) {
        return true;
    }

    return false;
}

// The text of a file that holds bundle at each name, and trusts trusted, both
// as JSON gives them.
string registry_text(const string& name, const string& trusted) {
    return R"({"applications":{")" + name + R"(":")" + bundle_of("wiki").to_string()
           + R"("},"trusted":)" + trusted + "}";
}

// Each test has a data directory, whose registry starts with a root
// application, /config's, and one more.
class RegistryFileTest : public Test {
protected:
    [[nodiscard]] Registry& registry() noexcept {
        return m_registry;
    }

    // What a node started again, shipping nothing, reads from the file.
    [[nodiscard]] Registry::Applications read_again() const {
        return Registry(m_directory.path(), {}).applications();
    }

    // Whether each method refuses text as the file, and leaves it as it is.
    [[nodiscard]] bool is_unreadable(string_view text) {
        write_file(m_registry.file(), text);

        return _throws([this] { (void)m_registry.applications(); })
               && _throws([this] { (void)m_registry.place_of("/movie/"); })
               && _throws([this] { (void)m_registry.config_place_of("/config/"); })
               && _throws([this] { m_registry.add("wiki", bundle_of("wiki")); })
               && _throws([this] { m_registry.set_trusted("movie", false); })
               && _throws([this] { m_registry.remove("movie"); })
               && read_file(m_registry.file()) == text;
    }

private:
    ScratchDirectory m_directory;
    Registry m_registry{m_directory.path(),
                        {
                            {"/", bundle_of("root")},
                            {"config", bundle_of("config")},
                            {"movie", bundle_of("movie")},
                        }};

    // Whether function throws Unreadable, naming the file.
    template<typename Function>
    [[nodiscard]] bool _throws(const Function& function) const {
        try {
            function();
        } catch (const Registry::Unreadable& error) {
            return string::npos != string(error.what()).find(m_registry.file().string());
        }

        return false;
    }
};

} // namespace

TEST(RegistryTest, HoldsWhatTheNodeShips) {
    const Shipped shipped;
    const Registry registry(no_data_dir, shipped.bundles());

    ASSERT_EQ(registry.applications().size(), shipped.bundles().size());

    for (const auto& [name, bundle] : shipped.bundles()) {
        const auto application = registry.applications().at(name);

        EXPECT_EQ(application.bundle.to_string(), bundle.to_string()) << name;
        EXPECT_EQ(application.is_trusted, "config" != name) << name;
    }
}

TEST(RegistryTest, KeepsNamesInLowerCase) {
    const Registry registry(no_data_dir,
                            {{"Movie", bundle_of("movie")}, {"CONFIG", bundle_of("config")}});

    EXPECT_EQ(registry.applications().count("movie"), 1U);
    EXPECT_FALSE(registry.applications().at("config").is_trusted);
}

TEST(RegistryTest, RefusesNamesThatAreNotOneSegment) {
    EXPECT_TRUE(refused(""));
    EXPECT_TRUE(refused("."));
    EXPECT_TRUE(refused(".."));
    EXPECT_TRUE(refused("movie/"));
    EXPECT_TRUE(refused("/movie"));
    EXPECT_TRUE(refused("movie/old"));
    EXPECT_TRUE(refused("movie\0"s));
    EXPECT_TRUE(refused("\xFF"));
    EXPECT_FALSE(refused("/"));
    EXPECT_FALSE(refused("movie.old"));
}

TEST(RegistryTest, RefusesReservedNamesButConfig) {
    EXPECT_TRUE(refused("data"));
    EXPECT_TRUE(refused("web"));
    EXPECT_TRUE(refused("chaos"));
    EXPECT_TRUE(refused("Data"));
    EXPECT_FALSE(refused("config"));
}

TEST(RegistryTest, RefusesNamesThatDifferOnlyInCase) {
    EXPECT_THROW(
        Registry(no_data_dir, {{"movie", bundle_of("one")}, {"Movie", bundle_of("two")}}),
        invalid_argument);
}

TEST(RegistryTest, PlaceHasItsApplication) {
    const auto place = three_applications().place_of("/movie/");

    ASSERT_TRUE(place.has_value());
    // clang-tidy does not follow ASSERT_TRUE.
    // NOLINTNEXTLINE(bugprone-unchecked-optional-access)
    EXPECT_EQ(place->application.bundle.to_string(), bundle_of("movie").to_string());
    // NOLINTNEXTLINE(bugprone-unchecked-optional-access)
    EXPECT_TRUE(place->application.is_trusted);
}

TEST(RegistryTest, FirstSegmentNamesTheApplication) {
    EXPECT_EQ(place_in(three_applications(), "/movie/index.html"), "movie /index.html");
    EXPECT_EQ(place_in(three_applications(), "/movie/movie/a.mp4"), "movie /movie/a.mp4");
    EXPECT_EQ(place_in(three_applications(), "/movie/data/a.json"), "movie /data/a.json");
    EXPECT_EQ(place_in(three_applications(), "movie/index.html"), "movie /index.html");
}

// So that the first can be redirected to the second (HttpApi §13).
TEST(RegistryTest, PathIsEmptyOnlyWithNoSlashAfterTheName) {
    EXPECT_EQ(place_in(three_applications(), "/movie"), "movie ");
    EXPECT_EQ(place_in(three_applications(), "/movie/"), "movie /");
}

// But what is within the application keeps its case.
TEST(RegistryTest, PathNamesAnApplicationWhateverItsCase) {
    EXPECT_EQ(place_in(three_applications(), "/MOVIE/Index.HTML"), "movie /Index.HTML");
}

TEST(RegistryTest, RootApplicationHasWhatNamesNoOther) {
    EXPECT_EQ(place_in(three_applications(), "/"), "/ /");
    EXPECT_EQ(place_in(three_applications(), ""), "/ ");
    EXPECT_EQ(place_in(three_applications(), "/index.html"), "/ /index.html");
    EXPECT_EQ(place_in(three_applications(), "/movies/a.mp4"), "/ /movies/a.mp4");
    EXPECT_EQ(place_in(three_applications(), "/Other/movie"), "/ /Other/movie");
    EXPECT_EQ(place_in(three_applications(), "//movie/"), "/ //movie/");
}

TEST(RegistryTest, NoApplicationHasAReservedPath) {
    const set<string> paths{
        "/data",
        "/data/nosuch",
        "/web/",
        "/chaos/a/b",
        "/config",
        "/config/",
        "/config/api",
        "/DATA/nosuch",
    };

    for (const auto& path : paths) {
        EXPECT_EQ(place_in(three_applications(), path), "none") << path;
    }
}

TEST(RegistryTest, WithoutARootApplicationOnlyNamedPathsHaveOne) {
    const Registry registry(no_data_dir, {{"movie", bundle_of("movie")}});

    EXPECT_EQ(place_in(registry, "/movie/a"), "movie /a");
    EXPECT_EQ(place_in(registry, "/"), "none");
    EXPECT_EQ(place_in(registry, "/other"), "none");
}

// HttpApi §2.3.
TEST(RegistryTest, ConfigsPortHasTheConfigApplication) {
    EXPECT_EQ(config_place_in(three_applications(), "/config"), "config ");
    EXPECT_EQ(config_place_in(three_applications(), "/config/"), "config /");
    EXPECT_EQ(config_place_in(three_applications(), "/CONFIG/Index.HTML"), "config /Index.HTML");
    EXPECT_EQ(config_place_in(three_applications(), "/config/apix"), "config /apix");
    EXPECT_EQ(config_place_in(three_applications(), "/config/docs/api/a"), "config /docs/api/a");

    const auto place = three_applications().config_place_of("/config/");

    ASSERT_TRUE(place.has_value());
    // clang-tidy does not follow ASSERT_TRUE.
    // NOLINTNEXTLINE(bugprone-unchecked-optional-access)
    EXPECT_EQ(place->application.bundle.to_string(), bundle_of("config").to_string());
}

TEST(RegistryTest, ConfigsPortHasNoPathOfItsApi) {
    const set<string> paths{
        "/config/api",
        "/config/api/",
        "/config/api/node",
        "/Config/api/node",
    };

    for (const auto& path : paths) {
        EXPECT_EQ(config_place_in(three_applications(), path), "none") << path;
    }
}

TEST(RegistryTest, ConfigsPortHasNoOtherApplication) {
    const set<string> paths{"", "/", "/movie/", "/data/nosuch", "/configuration"};

    for (const auto& path : paths) {
        EXPECT_EQ(config_place_in(three_applications(), path), "none") << path;
    }

    EXPECT_EQ(config_place_in(Registry(no_data_dir, {{"/", bundle_of("root")}}), "/config/"),
              "none");
}

// MARK: The file

TEST_F(RegistryFileTest, IsNotWrittenUntilTheFirstChange) {
    EXPECT_EQ(registry().applications().size(), 3U);
    EXPECT_EQ(registry().file().filename(), "applications.json");
    EXPECT_FALSE(exists(registry().file()));
}

// Laid out as the Python node lays it out.
TEST_F(RegistryFileTest, FirstChangeSavesWhatItStartedWithToo) {
    const Json expected = Json::Object{
        {
            "applications",
            Json::Object{
                {"/", bundle_of("root").to_string()},
                {"config", bundle_of("config").to_string()},
                {"movie", bundle_of("movie").to_string()},
                {"wiki", bundle_of("wiki").to_string()},
            },
        },
        {"trusted", Json::Array{"/", "movie"}},
    };

    registry().add("Wiki", bundle_of("wiki"));

    EXPECT_EQ(Json::parse(read_file(registry().file())), expected);
    EXPECT_EQ(place_in(registry(), "/WIKI/a"), "wiki /a");
    EXPECT_EQ(read_again().size(), 4U);
}

TEST_F(RegistryFileTest, IsWrittenForAnOperatorToRead) {
    registry().remove("config");
    registry().remove("movie");

    const auto expected = R"({
  "applications": {
    "/": ")" + bundle_of("root").to_string()
                          + R"("
  },
  "trusted": [
    "/"
  ]
}
)";

    EXPECT_EQ(read_file(registry().file()), expected);
}

TEST_F(RegistryFileTest, AnApplicationAddedIsUntrustedUntilItIsTrusted) {
    registry().add("wiki", bundle_of("wiki"));

    EXPECT_FALSE(registry().applications().at("wiki").is_trusted);
    EXPECT_TRUE(registry().set_trusted("WIKI", true));
    EXPECT_TRUE(registry().applications().at("wiki").is_trusted);
    EXPECT_TRUE(read_again().at("wiki").is_trusted);
    EXPECT_TRUE(registry().set_trusted("wiki", false));
    EXPECT_FALSE(registry().applications().at("wiki").is_trusted);
}

// HttpApi §13.5.
TEST_F(RegistryFileTest, OnlyAnotherBundleEndsTrust) {
    registry().add("MOVIE", bundle_of("movie"));

    EXPECT_TRUE(registry().applications().at("movie").is_trusted);

    registry().add("movie", bundle_of("another"));

    const auto movie = registry().applications().at("movie");

    EXPECT_FALSE(movie.is_trusted);
    EXPECT_EQ(movie.bundle, bundle_of("another"));
}

TEST_F(RegistryFileTest, ConfigIsPointedElsewhereButNeverTrustedOrNot) {
    registry().add("Config", bundle_of("another"));

    EXPECT_EQ(registry().applications().at("config").bundle, bundle_of("another"));
    EXPECT_TRUE(refuses([this] { registry().set_trusted("config", true); }));
    EXPECT_TRUE(refuses([this] { registry().set_trusted("CONFIG", false); }));
    EXPECT_FALSE(registry().applications().at("config").is_trusted);
}

TEST_F(RegistryFileTest, AnApplicationRemovedIsNoLongerServed) {
    EXPECT_TRUE(registry().remove("Movie"));
    EXPECT_EQ(place_in(registry(), "/movie/"), "/ /movie/");
    EXPECT_EQ(read_again().count("movie"), 0U);
    EXPECT_EQ(read_again().size(), 2U);
}

TEST_F(RegistryFileTest, ANameNotRegisteredChangesNothing) {
    EXPECT_FALSE(registry().remove("wiki"));
    EXPECT_FALSE(registry().set_trusted("wiki", true));
    EXPECT_FALSE(exists(registry().file()));
}

TEST_F(RegistryFileTest, ANameNoApplicationMayHaveIsNotAdded) {
    for (const auto* const name : {"", "a/b", "data", "Chaos", "\xFF"}) {
        EXPECT_TRUE(refuses([this, name] { registry().add(name, bundle_of("any")); })) << name;
    }

    EXPECT_FALSE(exists(registry().file()));
}

TEST_F(RegistryFileTest, IsReadAgainOnceTheFileHasChanged) {
    registry().add("wiki", bundle_of("wiki"));
    write_file(registry().file(), registry_text("Notes", R"(["NOTES"])"));

    const auto changed = registry().applications();

    ASSERT_EQ(changed.size(), 1U);
    EXPECT_TRUE(changed.at("notes").is_trusted);

    write_file(registry().file(), registry_text("other", "[]"));
    EXPECT_EQ(registry().applications().count("other"), 1U);

    remove(registry().file());
    EXPECT_EQ(registry().applications().size(), 3U);
}

TEST_F(RegistryFileTest, AFileThatNamesNoneTrustedTrustsNone) {
    write_file(registry().file(),
               R"({"applications":{"wiki":")" + bundle_of("wiki").to_string() + R"("}})");

    EXPECT_FALSE(registry().applications().at("wiki").is_trusted);
}

TEST_F(RegistryFileTest, AFileThatHoldsNoRegistryIsAnErrorAndLeftAsItIs) {
    const auto bundle = bundle_of("wiki").to_string();
    string named_twice = R"({"applications":{"wiki":")";

    named_twice.append(bundle).append(R"(","WIKI":")").append(bundle).append(R"("}})");

    for (const auto& text : vector<string>{
             "",
             "not JSON",
             "[]",
             "{}",
             R"({"applications":[]})",
             R"({"applications":{"wiki":1}})",
             R"({"applications":{"wiki":"sha256/12"}})",
             named_twice,
             registry_text("data", "[]"),
             registry_text("a/b", "[]"),
             registry_text("\xFF", "[]"),
             registry_text("wiki", "{}"),
             registry_text("wiki", "[1]"),
             registry_text("wiki", R"(["notes"])"),
             registry_text("config", R"(["config"])"),
         }) {
        EXPECT_TRUE(is_unreadable(text)) << text;
    }
}

TEST_F(RegistryFileTest, IsReadAgainOnceTheFileIsMended) {
    ASSERT_TRUE(is_unreadable("not JSON"));

    write_file(registry().file(), registry_text("wiki", "[]"));

    EXPECT_EQ(place_in(registry(), "/wiki/"), "wiki /");
}

TEST_F(RegistryFileTest, AReservedPathIsAnsweredWithoutTheFile) {
    write_file(registry().file(), "not JSON");

    EXPECT_EQ(place_in(registry(), "/data/nosuch"), "none");
    EXPECT_EQ(place_in(registry(), "/config/"), "none");
    EXPECT_EQ(config_place_in(registry(), "/config/api/node"), "none");
    EXPECT_EQ(config_place_in(registry(), "/movie/"), "none");
}

TEST_F(RegistryFileTest, ChangesMadeAtOnceAreAllKept) {
    constexpr int writers = 16;
    vector<future<void>> changes;

    changes.reserve(writers);

    for (int writer = 0; writer < writers; ++writer) {
        changes.push_back(async(launch::async, [this, writer] {
            registry().add(to_string(writer), bundle_of("wiki"));
            (void)registry().applications();
        }));
    }

    for (auto& change : changes) {
        change.get();
    }

    EXPECT_EQ(read_again().size(), 19U);
}
