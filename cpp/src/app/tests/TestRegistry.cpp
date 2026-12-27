#include <gtest/gtest.h>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>

#include "app/Registry.hpp"
#include "app/Shipped.hpp"
#include "storage/Identifier.hpp"
#include "types/Converter.hpp"

using app::Registry;
using app::Shipped;
using std::invalid_argument;
using std::set;
using std::string;
using std::string_view;
using storage::Identifier;
using types::Converter;
using namespace std::string_literals;

namespace {

// A bundle's id, another for each text.
Identifier bundle_of(string_view text) {
    return Identifier::of(Converter::bytes_of(text));
}

// A root application, /config's, and one more.
Registry three_applications() {
    return Registry({
        {"/", bundle_of("root")},
        {"config", bundle_of("config")},
        {"movie", bundle_of("movie")},
    });
}

// Whether an application of this name is refused.
bool refused(const string& name) {
    try {
        const Registry made({{name, bundle_of("any")}});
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

} // namespace

TEST(RegistryTest, HoldsWhatTheNodeShips) {
    const Shipped shipped;
    const Registry registry(shipped.bundles());

    ASSERT_EQ(registry.applications().size(), shipped.bundles().size());

    for (const auto& [name, bundle] : shipped.bundles()) {
        const auto& application = registry.applications().at(name);

        EXPECT_EQ(application.bundle.to_string(), bundle.to_string()) << name;
        EXPECT_EQ(application.is_trusted, "config" != name) << name;
    }
}

TEST(RegistryTest, KeepsNamesInLowerCase) {
    const Registry registry({{"Movie", bundle_of("movie")}, {"CONFIG", bundle_of("config")}});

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
    EXPECT_THROW(Registry({{"movie", bundle_of("one")}, {"Movie", bundle_of("two")}}),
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
    const Registry registry({{"movie", bundle_of("movie")}});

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

    EXPECT_EQ(config_place_in(Registry({{"/", bundle_of("root")}}), "/config/"), "none");
}
