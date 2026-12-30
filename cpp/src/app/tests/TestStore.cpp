#include <gtest/gtest.h>
#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <future>
#include <optional>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "app/Store.hpp"
#include "io/tests/Fixtures.hpp"
#include "types/Constants.hpp"
#include "types/Json.hpp"

using app::Store;
using fixtures::read_file;
using fixtures::write_file;
using std::async;
using std::error_code;
using std::future;
using std::invalid_argument;
using std::launch;
using std::none_of;
using std::random_device;
using std::runtime_error;
using std::size_t;
using std::string;
using std::string_view;
using std::to_string;
using std::vector;
using std::filesystem::create_directories;
using std::filesystem::exists;
using std::filesystem::is_empty;
using std::filesystem::path;
using std::filesystem::remove_all;
using std::filesystem::temp_directory_path;
using testing::Test;
using types::Json;
using types::Megabyte;

namespace {

constexpr size_t max_store_size = 1 * Megabyte;

// "movie" and "/", hashed as `printf movie | shasum -a 256` does.
constexpr auto movie_file = "8a6ba32c9bed6ce703f999f9af6ec23686d44e144e4da572d94c8daca4a9cbab.json";
constexpr auto root_file = "8a5edab282632443219e051e4ade2d1d5bbc671c781051bf1437897cbdfea0f1.json";

// Of {"a":"x","b":[1,2]}, hashed the same way.
constexpr auto object_etag =
    "\"sha256-721ef82f2d6c0997bffb7a8ab3f40f8fb45b0b52ce2af3afa6b0f05efbdc317f\"";

// Arrays, each in the one before, depth of them.
Json nested(size_t depth) {
    return Json::parse(string(depth, '[') + string(depth, ']'));
}

// Each test has a data directory of its own, removed as the test ends. Its
// name holds a random number, so that two runs of the tests at once do not
// share one.
class StoreTest : public Test {
protected:
    void TearDown() override {
        error_code error;

        remove_all(m_data_dir, error);
    }

    [[nodiscard]] path directory() const {
        return m_data_dir / "store";
    }

    [[nodiscard]] const path& data_dir() const noexcept {
        return m_data_dir;
    }

    [[nodiscard]] Store& store() noexcept {
        return m_store;
    }

    // Whether text, as the movie application's file, is refused by each
    // method, and left as it is.
    [[nodiscard]] bool refused(string_view text) {
        write_file(store().file("movie"), text);

        return _throws([this] { (void)store().values("movie"); })
               && _throws([this] { store().put({"movie", "last"}, 1); })
               && _throws([this] { store().remove({"movie", "last"}); })
               && read_file(store().file("movie")) == text;
    }

private:
    path m_data_dir = temp_directory_path()
                      / ("libranet-StoreTest-" + to_string(random_device()()));
    Store m_store{m_data_dir, max_store_size};

    template<typename Function>
    [[nodiscard]] static bool _throws(const Function& function) {
        try {
            function();
        } catch (const runtime_error&) {
            return true;
        }

        return false;
    }
};

} // namespace

TEST_F(StoreTest, HoldsNothingUntilAValueIsPut) {
    EXPECT_TRUE(store().values("movie").empty());
    EXPECT_FALSE(exists(directory()));
}

TEST_F(StoreTest, KeepsAValueInAFileNamedByTheHashOfTheApplication) {
    const auto playlists = Json::parse(R"([{"name": "Films", "bundle": "sha256/00"}])");

    EXPECT_FALSE(store().put({"movie", "playlists"}, playlists));

    EXPECT_EQ(store().file("movie"), directory() / movie_file);
    EXPECT_EQ(store().file("/"), directory() / root_file);
    EXPECT_EQ(read_file(directory() / movie_file),
              R"({"application":"movie",)"
              R"("values":{"playlists":[{"bundle":"sha256/00","name":"Films"}]}})");
    EXPECT_EQ(store().values("movie"), (Store::Values{{"playlists", playlists}}));
}

TEST_F(StoreTest, AnotherStoreReadsWhatWasKept) {
    store().put({"movie", "last"}, 1);

    EXPECT_EQ(Store(data_dir(), max_store_size).values("movie"), (Store::Values{{"last", 1}}));
}

TEST_F(StoreTest, PuttingAgainReplacesTheValue) {
    store().put({"movie", "last"}, 1);

    EXPECT_TRUE(store().put({"movie", "last"}, nullptr));

    EXPECT_EQ(store().values("movie"), (Store::Values{{"last", nullptr}}));
}

TEST_F(StoreTest, EachApplicationKeepsItsOwnValues) {
    store().put({"movie", "last"}, 1);
    store().put({"/", "last"}, 2);

    EXPECT_EQ(store().values("movie"), (Store::Values{{"last", 1}}));
    EXPECT_EQ(store().values("/"), (Store::Values{{"last", 2}}));
}

TEST_F(StoreTest, ApplicationsAreMatchedWhateverTheirCaseAndKeysAreNot) {
    store().put({"Movie", "Last"}, 1);
    store().put({"MOVIE", "last"}, 2);

    EXPECT_EQ(store().values("movie"), (Store::Values{{"Last", 1}, {"last", 2}}));
    EXPECT_EQ(store().values("mOvIe"), store().values("movie"));
}

TEST_F(StoreTest, NoPathIsMadeFromAName) {
    store().put({"../../escaped", "../key"}, 1);

    EXPECT_EQ(store().file("../../escaped").parent_path(), directory());
    EXPECT_EQ(store().values("../../escaped"), (Store::Values{{"../key", 1}}));
}

TEST_F(StoreTest, AValueRemovedIsHeldNoLonger) {
    store().put({"movie", "first"}, 1);
    store().put({"movie", "last"}, 2);

    EXPECT_TRUE(store().remove({"movie", "first"}));

    EXPECT_EQ(store().values("movie"), (Store::Values{{"last", 2}}));
}

TEST_F(StoreTest, AStoreHoldingNothingHasNoFile) {
    store().put({"movie", "last"}, 1);

    EXPECT_TRUE(store().remove({"movie", "last"}));

    EXPECT_TRUE(is_empty(directory()));
    EXPECT_TRUE(store().values("movie").empty());
}

TEST_F(StoreTest, RemovingAKeyNotHeldChangesNothing) {
    store().put({"movie", "last"}, 1);

    EXPECT_FALSE(store().remove({"movie", "missing"}));
    EXPECT_FALSE(store().remove({"tv", "last"}));

    EXPECT_EQ(store().values("movie"), (Store::Values{{"last", 1}}));
}

TEST_F(StoreTest, AFileChangedByHandIsReadAgain) {
    store().put({"movie", "last"}, 1);

    write_file(store().file("movie"), R"({"values": {"last": 2}, "application": "movie"})");

    EXPECT_EQ(store().values("movie"), (Store::Values{{"last", 2}}));
}

TEST_F(StoreTest, AFileItCannotReadIsAnErrorAndNeverSavedOver) {
    EXPECT_TRUE(refused(""));
    EXPECT_TRUE(refused("{not json"));
    EXPECT_TRUE(refused("[]"));
    EXPECT_TRUE(refused(R"({"values": {}})"));
    EXPECT_TRUE(refused(R"({"application": "movie"})"));
    EXPECT_TRUE(refused(R"({"application": "movie", "values": []})"));
    EXPECT_TRUE(refused(R"({"application": 1, "values": {}})"));
    EXPECT_TRUE(refused(R"({"application": "Movie", "values": {}})"));
    EXPECT_TRUE(refused(R"({"application": "tv", "values": {}})"));
    EXPECT_TRUE(refused("{\"application\": \"movie\", \"values\": {\"last\": \"\xFF\"}}"));
}

TEST_F(StoreTest, ADirectoryInPlaceOfAFileIsAnError) {
    create_directories(store().file("movie"));

    EXPECT_THROW((void)store().values("movie"), runtime_error);
    EXPECT_THROW(store().put({"movie", "last"}, 1), runtime_error);
}

TEST_F(StoreTest, AnETagIsTheSameHoweverTheValueWasWritten) {
    EXPECT_EQ(Store::etag(Json::parse(R"({"b": [1, 2], "a": "x"})")), object_etag);
    EXPECT_EQ(Store::etag(Json::parse(R"({"a":"\u0078","b":[1,2]})")), object_etag);
    EXPECT_NE(Store::etag(1), Store::etag(2));
}

TEST_F(StoreTest, AChangeIsMadeToAValueWithAnETagItAsksFor) {
    store().put({"movie", "last"}, 1);

    EXPECT_TRUE(store().put({"movie", "last"}, 2, Store::ETags{"\"other\"", Store::etag(1)}));
    EXPECT_EQ(store().values("movie"), (Store::Values{{"last", 2}}));

    EXPECT_TRUE(store().remove({"movie", "last"}, Store::ETags{Store::etag(2)}));
    EXPECT_TRUE(store().values("movie").empty());
}

TEST_F(StoreTest, AChangeToAValueWithoutAnETagItAsksForIsRefused) {
    store().put({"movie", "last"}, 1);

    EXPECT_THROW(store().put({"movie", "last"}, 2, Store::ETags{Store::etag(2)}), Store::Changed);
    EXPECT_THROW(store().put({"movie", "last"}, 2, Store::ETags{}), Store::Changed);
    EXPECT_THROW(store().remove({"movie", "last"}, Store::ETags{Store::etag(2)}), Store::Changed);

    EXPECT_EQ(store().values("movie"), (Store::Values{{"last", 1}}));
}

TEST_F(StoreTest, AnyETagIsThatOfAnyValueHeldButNotOfNone) {
    const Store::ETags any{string(Store::any_etag)};

    EXPECT_THROW(store().put({"movie", "last"}, 1, any), Store::Changed);
    EXPECT_THROW(store().remove({"movie", "last"}, any), Store::Changed);

    store().put({"movie", "last"}, 1);

    EXPECT_TRUE(store().put({"movie", "last"}, 2, any));
    EXPECT_TRUE(store().remove({"movie", "last"}, any));
}

TEST_F(StoreTest, AStorePastItsLimitIsRefusedAndLeftAsItWas) {
    const string_view largest = R"({"application":"movie","values":{"last":"xxxx"}})";
    Store small(data_dir(), largest.size());

    small.put({"movie", "last"}, "xxxx");

    EXPECT_THROW(small.put({"movie", "last"}, "xxxxx"), Store::TooLarge);
    EXPECT_THROW(small.put({"movie", "more"}, 1), Store::TooLarge);
    EXPECT_EQ(read_file(small.file("movie")), largest);
}

TEST_F(StoreTest, AValueIsRemovedFromAStorePastALimitSinceLowered) {
    store().put({"movie", "first"}, 1);
    store().put({"movie", "last"}, 2);

    EXPECT_TRUE(Store(data_dir(), 1).remove({"movie", "first"}));

    EXPECT_EQ(store().values("movie"), (Store::Values{{"last", 2}}));
}

// The parser reads arrays 128 deep, and the file holds a value two deeper
// than it is.
TEST_F(StoreTest, AValueTooDeepToReadBackIsRefused) {
    constexpr size_t deepest = 126;

    store().put({"movie", "last"}, nested(deepest));

    EXPECT_THROW(store().put({"movie", "last"}, nested(deepest + 1)), invalid_argument);
    EXPECT_EQ(store().values("movie"), (Store::Values{{"last", nested(deepest)}}));
}

TEST_F(StoreTest, TextThatIsNotUtf8IsRefused) {
    EXPECT_THROW(store().put({"movie", "last"}, "\xFF"), invalid_argument);
    EXPECT_THROW(store().put({"movie", "\xFF"}, 1), invalid_argument);
    EXPECT_FALSE(exists(store().file("movie")));
}

TEST_F(StoreTest, ValuesPutAtOnceAreAllKept) {
    constexpr int writers = 16;
    vector<future<bool>> puts;

    puts.reserve(writers);

    for (int writer = 0; writer < writers; ++writer) {
        puts.push_back(async(launch::async, [this, writer] {
            return store().put({"movie", to_string(writer)}, writer);
        }));
    }

    EXPECT_TRUE(none_of(puts.begin(), puts.end(),
                        [](future<bool>& put) { return put.get(); }));
    EXPECT_EQ(store().values("movie").size(), 16U);
}
