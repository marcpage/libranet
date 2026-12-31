#include <gtest/gtest.h>
#include <cstddef>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <variant>

#include "bundle/Bundle.hpp"
#include "bundle/EntryPath.hpp"
#include "bundle/Layers.hpp"
#include "bundle/PathWalk.hpp"

using bundle::Bundle;
using bundle::EntryPath;
using bundle::Layers;
using bundle::PathWalk;
using std::get;
using std::get_if;
using std::invalid_argument;
using std::map;
using std::nullopt;
using std::size_t;
using std::string;
using std::string_view;
using std::to_string;

namespace {

using Unlisted = PathWalk::Unlisted;

Bundle::File file() {
    return {{}, nullopt, {}};
}

const Layers::Entries& entries() {
    static const Layers::Entries all{
        {EntryPath::parse("README"), file()},
        {EntryPath::parse("README/shadowed"), file()},
        {EntryPath::parse("docs/latest"), Bundle::Symlink("spec/v1.html")},
        {EntryPath::parse("docs/spec/up"), Bundle::Symlink("..")},
        {EntryPath::parse("docs/spec/v1.html"), file()},
        {EntryPath::parse("empty"), Bundle::DirectoryMarker()},
        {EntryPath::parse("home"), Bundle::Symlink("./")},
        {EntryPath::parse("spec"), Bundle::Symlink("docs/spec")},
        {EntryPath::parse("dangling"), Bundle::Symlink("missing/page.html")},
        {EntryPath::parse("escape"), Bundle::Symlink("../outside")},
        {EntryPath::parse("escape-later"), Bundle::Symlink("missing/../../outside")},
        {EntryPath::parse("loop"), Bundle::Symlink("loop-back")},
        {EntryPath::parse("loop-back"), Bundle::Symlink("loop")},
        {EntryPath::parse("past-file"), Bundle::Symlink("README/")},
    };

    return all;
}

// "link1" leads to a file by way of count symlinks.
Layers::Entries chain_of(size_t count) {
    Layers::Entries chain{{EntryPath::parse("link" + to_string(count + 1)), file()}};

    for (size_t index = 1; index <= count; ++index) {
        chain.emplace(EntryPath::parse("link" + to_string(index)),
                      Bundle::Symlink("link" + to_string(index + 1)));
    }

    return chain;
}

string_view name_of(PathWalk::DeadEnd dead_end) {
    switch (dead_end) {
        case PathWalk::DeadEnd::Outside:
            return "outside";
        case PathWalk::DeadEnd::TooManyLinks:
            return "too many links";
        case PathWalk::DeadEnd::TargetTooLong:
            return "target too long";
        case PathWalk::DeadEnd::BeneathFile:
            return "beneath a file";
        case PathWalk::DeadEnd::NotFound:
            return "not found";
    }

    return "unknown";
}

// "at " and the path reached, or why none was.
string end_of(const Layers::Entries& followed, string_view path,
              Unlisted unlisted = Unlisted::Nothing) {
    const auto result = PathWalk::follow(followed, path, unlisted);
    const auto* const dead_end = get_if<PathWalk::DeadEnd>(&result);

    return nullptr == dead_end ? "at " + get<string>(result) : string(name_of(*dead_end));
}

void expect_ends(const map<string, string>& ends, Unlisted unlisted) {
    for (const auto& [path, end] : ends) {
        EXPECT_EQ(end_of(entries(), path, unlisted), end) << path;
    }
}

} // namespace

TEST(PathWalkTest, PathIsFollowedToAFileOrADirectory) {
    expect_ends(
        {
            {"", "at "},
            {"README", "at README"},
            {"docs", "at docs"},
            {"docs/", "at docs"},
            {"docs//./spec", "at docs/spec"},
            {"docs/spec/..", "at docs"},
            {"docs/..", "at "},
            {"empty", "at empty"},
        },
        Unlisted::Nothing);
}

TEST(PathWalkTest, SymlinkIsFollowedFromTheDirectoryItIsIn) {
    expect_ends(
        {
            {"docs/latest", "at docs/spec/v1.html"},
            {"home/home/docs", "at docs"},
            {"spec", "at docs/spec"},
            {"spec/v1.html", "at docs/spec/v1.html"},
        },
        Unlisted::Nothing);
}

TEST(PathWalkTest, ParentIsThatOfWhereASymlinkLed) {
    expect_ends({{"spec/..", "at docs"}, {"spec/up/latest", "at docs/spec/v1.html"}},
                Unlisted::Nothing);
}

TEST(PathWalkTest, PathThatLeadsNowhereSaysWhy) {
    expect_ends(
        {
            {"..", "outside"},
            {"docs/../..", "outside"},
            {"spec/../../..", "outside"},
            {"escape", "outside"},
            {"loop", "too many links"},
            {"README/more", "beneath a file"},
            {"README/shadowed", "beneath a file"},
            {"README/", "beneath a file"},
            {"past-file", "beneath a file"},
            {"missing", "not found"},
            {"doc", "not found"},
            {"dangling", "not found"},
            {"escape-later", "not found"},
        },
        Unlisted::Nothing);
}

// What a restore asks of each symlink, as what it restores into may come to
// hold the directory that is missing.
TEST(PathWalkTest, UnlistedStepMayBeTakenForADirectory) {
    expect_ends(
        {
            {"missing/deeper", "at missing/deeper"},
            {"dangling", "at missing/page.html"},
            {"escape-later", "outside"},
            {"escape", "outside"},
            {"loop", "too many links"},
            {"README/more", "beneath a file"},
            {"docs/latest", "at docs/spec/v1.html"},
        },
        Unlisted::Directory);
}

TEST(PathWalkTest, FollowsAsManySymlinksAsLinuxDoes) {
    constexpr size_t most_links = 40;

    EXPECT_EQ(end_of(chain_of(most_links), "link1"), "at link41");
    EXPECT_EQ(end_of(chain_of(most_links + 1), "link1"), "too many links");
}

TEST(PathWalkTest, FollowsATargetAsLongAsLinuxTakes) {
    constexpr size_t longest_target = 4'096;
    const auto longest = "." + string(longest_target - 1, '/');
    const Layers::Entries links{
        {EntryPath::parse("longest"), Bundle::Symlink(longest)},
        {EntryPath::parse("too-long"), Bundle::Symlink(longest + "/")},
    };

    EXPECT_EQ(end_of(links, "longest"), "at ");
    EXPECT_EQ(end_of(links, "too-long"), "target too long");
}

TEST(PathWalkTest, PathWithANulIsRefused) {
    EXPECT_THROW((void)PathWalk::follow(entries(), string(1, '\0')), invalid_argument);
}
