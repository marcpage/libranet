#include <gtest/gtest.h>
#include <cstddef>
#include <filesystem>
#include <map>
#include <random>
#include <string>
#include <system_error>
#include <vector>

#include <sys/stat.h>

#include "io/DirectoryWalk.hpp"
#include "io/IgnoredPaths.hpp"
#include "io/PathInfo.hpp"
#include "io/tests/Fixtures.hpp"

using fixtures::write_file;
using io::DirectoryWalk;
using io::IgnoredPaths;
using io::PathInfo;
using std::byte;
using std::errc;
using std::error_code;
using std::map;
using std::random_device;
using std::size_t;
using std::string;
using std::system_error;
using std::to_string;
using std::vector;
using std::filesystem::create_directories;
using std::filesystem::create_directory_symlink;
using std::filesystem::create_symlink;
using std::filesystem::directory_iterator;
using std::filesystem::path;
using std::filesystem::permissions;
using std::filesystem::perms;
using std::filesystem::remove;
using std::filesystem::remove_all;
using std::filesystem::temp_directory_path;
using testing::UnitTest;

namespace {

// A directory of the running test's own, made under the system's directory
// for temporary files, and removed with all it holds when this is destroyed.
// Its name holds the test's and a random number, so that two runs of the
// tests at once do not share one.
class ScratchDirectory {
public:
    ScratchDirectory() {
        const auto* const test = UnitTest::GetInstance()->current_test_info();
        random_device random;

        m_path = temp_directory_path()
                 / (string("libranet-") + test->test_suite_name() + "-" + test->name() + "-"
                    + to_string(random()));
        create_directories(m_path);
    }

    ~ScratchDirectory() {
        error_code error;

        remove_all(m_path, error);
    }

    // The directory at name in this one, made if it is not there.
    [[nodiscard]] std::filesystem::path make(const std::filesystem::path& name) const {
        create_directories(m_path / name);
        return m_path / name;
    }

    [[nodiscard]] const std::filesystem::path& path() const noexcept {
        return m_path;
    }

    ScratchDirectory(const ScratchDirectory&) = delete;
    ScratchDirectory& operator=(const ScratchDirectory&) = delete;
    ScratchDirectory(ScratchDirectory&&) = delete;
    ScratchDirectory& operator=(ScratchDirectory&&) = delete;

private:
    std::filesystem::path m_path;
};

// All that is left of walk, by path.
map<string, DirectoryWalk::Item> rest_of(DirectoryWalk& walk) {
    map<string, DirectoryWalk::Item> items;

    for (auto item = walk.next(); item; item = walk.next()) {
        const auto name = item->path;

        EXPECT_TRUE(items.emplace(name, *item).second) << "Given twice: " << name;
    }

    return items;
}

// All that is beneath folder, by path.
map<string, DirectoryWalk::Item> walked(const path& folder, const vector<path>& ignored = {}) {
    DirectoryWalk walk(folder, IgnoredPaths(ignored));

    return rest_of(walk);
}

// The paths beneath folder, in the order they are given.
vector<string> paths_in(const path& folder, const vector<path>& ignored = {}) {
    DirectoryWalk walk(folder, IgnoredPaths(ignored));
    vector<string> paths;

    for (auto item = walk.next(); item; item = walk.next()) {
        paths.push_back(item->path);
    }

    return paths;
}

PathInfo::Kind kind_of(const DirectoryWalk::Item& item) {
    // value() throws when there is none, which fails the test.
    // NOLINTNEXTLINE(bugprone-unchecked-optional-access)
    return item.info.details().value().kind;
}

// Why a walk of folder is refused, or nothing if it is not.
error_code refusal(const path& folder, const vector<path>& ignored = {}) {
    try {
        const DirectoryWalk walk(folder, IgnoredPaths(ignored));
    } catch (const system_error& error) {
        return error.code();
    }

    return {};
}

// Whether opening file fails.
bool open_refused(const path& file) {
    try {
        (void)DirectoryWalk::open(PathInfo(file));
    } catch (const system_error&) {
        return true;
    }

    return false;
}

// Whether folder can be listed though its permissions say not, as root can.
bool ignores_permissions(const path& folder) {
    error_code error;
    const directory_iterator items(folder, error);

    return !error;
}

} // namespace

TEST(DirectoryWalkTest, GivesEachPathBeneath) {
    const ScratchDirectory scratch;

    write_file(scratch.path() / "b" / "deep" / "file", "text");
    write_file(scratch.path() / "b.txt", "text");
    write_file(scratch.path() / ".hidden", "text");
    (void)scratch.make("a");

    EXPECT_EQ(paths_in(scratch.path()),
              (vector<string>{".hidden", "a", "b", "b/deep", "b/deep/file", "b.txt"}));
}

TEST(DirectoryWalkTest, EmptyFolder) {
    const ScratchDirectory scratch;

    EXPECT_TRUE(paths_in(scratch.path()).empty());
}

TEST(DirectoryWalkTest, SaysWhatEachIs) {
    const ScratchDirectory scratch;

    write_file(scratch.path() / "file", "text");
    (void)scratch.make("folder");
    create_symlink("file", scratch.path() / "link");
    ASSERT_EQ(::mkfifo((scratch.path() / "fifo").c_str(), S_IRUSR | S_IWUSR), 0);

    const auto items = walked(scratch.path());

    ASSERT_EQ(items.size(), 4);
    EXPECT_EQ(kind_of(items.at("file")), PathInfo::Kind::File);
    EXPECT_EQ(kind_of(items.at("folder")), PathInfo::Kind::Directory);
    EXPECT_EQ(kind_of(items.at("link")), PathInfo::Kind::Symlink);
    EXPECT_EQ(kind_of(items.at("fifo")), PathInfo::Kind::Other);
    EXPECT_EQ(items.at("file").info.path(), scratch.path() / "file");
    EXPECT_FALSE(items.at("file").problem.has_value());
}

TEST(DirectoryWalkTest, SymlinksAreNotFollowed) {
    const ScratchDirectory scratch;
    const auto site = scratch.make("site");

    write_file(scratch.path() / "outside" / "file", "text");
    create_directory_symlink("../outside", site / "out");
    create_directory_symlink(".", site / "loop");
    create_symlink("missing", site / "dangling");

    const auto items = walked(site);

    ASSERT_EQ(items.size(), 3);
    EXPECT_EQ(items.at("out").target, "../outside");
    EXPECT_EQ(items.at("loop").target, ".");
    EXPECT_EQ(items.at("dangling").target, "missing");
    EXPECT_FALSE(items.at("dangling").problem.has_value());
}

TEST(DirectoryWalkTest, FolderGivenThroughSymlink) {
    const ScratchDirectory scratch;
    const auto link = scratch.path() / "link";

    write_file(scratch.path() / "site" / "file", "text");
    create_directory_symlink("site", link);

    EXPECT_EQ(paths_in(link), vector<string>{"file"});
}

TEST(DirectoryWalkTest, IgnoredPathsArePassedOver) {
    const ScratchDirectory scratch;
    const auto data = scratch.make("site/data");
    const auto secret = scratch.path() / "site" / "secret";

    write_file(data / "file", "text");
    write_file(secret, "text");
    write_file(scratch.path() / "site" / "page", "text");

    EXPECT_EQ(paths_in(scratch.path() / "site", {data, secret}), vector<string>{"page"});
}

TEST(DirectoryWalkTest, IgnoredFolderIsRefused) {
    const ScratchDirectory scratch;
    const auto data = scratch.make("data");
    const auto within = scratch.make("data/cas");

    EXPECT_EQ(refusal(data, {data}), errc::no_such_file_or_directory);
    EXPECT_EQ(refusal(within, {data}), errc::no_such_file_or_directory);
}

TEST(DirectoryWalkTest, FolderThatCannotBeListedIsRefused) {
    const ScratchDirectory scratch;
    const auto file = scratch.path() / "file";

    write_file(file, "text");

    EXPECT_EQ(refusal(scratch.path() / "missing"), errc::no_such_file_or_directory);
    EXPECT_EQ(refusal(file), errc::not_a_directory);
}

TEST(DirectoryWalkTest, FolderBeneathThatCannotBeListedIsGivenWithWhy) {
    const ScratchDirectory scratch;
    const auto closed = scratch.make("closed");

    write_file(closed / "file", "text");
    write_file(scratch.path() / "page", "text");
    permissions(closed, perms::none);

    if (ignores_permissions(closed)) {
        GTEST_SKIP() << "Permissions do not hold this user back";
    }

    const auto items = walked(scratch.path());

    permissions(closed, perms::owner_all);

    ASSERT_EQ(items.size(), 2);
    EXPECT_NE(items.at("closed").problem.value_or("").find("Permission denied"), string::npos);
    EXPECT_FALSE(items.at("page").problem.has_value());
}

TEST(DirectoryWalkTest, PathGoneSinceItWasListedIsGivenWithWhy) {
    const ScratchDirectory scratch;

    write_file(scratch.path() / "gone", "text");
    write_file(scratch.path() / "page", "text");

    DirectoryWalk walk(scratch.path(), IgnoredPaths({}));

    remove(scratch.path() / "gone");

    const auto items = rest_of(walk);

    ASSERT_EQ(items.size(), 2);
    EXPECT_TRUE(items.at("gone").problem.has_value());
    EXPECT_FALSE(items.at("page").problem.has_value());
}

#if !__APPLE__
// macOS lets no file have such a name.
TEST(DirectoryWalkTest, NameThatIsNotUtf8IsKept) {
    const ScratchDirectory scratch;

    write_file(scratch.path() / "caf\xE9", "text");

    EXPECT_EQ(paths_in(scratch.path()), vector<string>{"caf\xE9"});
}
#endif

// Deep enough that recursion would show, and short enough for macOS's limit
// of 1024 bytes on a path.
TEST(DirectoryWalkTest, DeepFolders) {
    constexpr size_t depth = 300;
    const ScratchDirectory scratch;
    path deepest;

    for (size_t level = 0; level < depth; ++level) {
        deepest /= "d";
    }

    (void)scratch.make(deepest);

    const auto paths = paths_in(scratch.path());

    ASSERT_EQ(paths.size(), depth);
    EXPECT_EQ(paths.back(), deepest.string());
}

TEST(DirectoryWalkTest, OpensFile) {
    constexpr size_t first_size = 3;
    constexpr size_t most = 100;
    const ScratchDirectory scratch;
    const PathInfo file(scratch.path() / "file");
    vector<byte> buffer(most);

    write_file(file.path(), "text");

    const auto reader = DirectoryWalk::open(file);

    EXPECT_EQ(reader->read_some(buffer.data(), first_size), first_size);
    EXPECT_EQ(buffer.at(2), byte{'x'});
    EXPECT_EQ(reader->read_some(buffer.data(), 0), size_t{0});
    EXPECT_EQ(reader->read_some(buffer.data(), most), size_t{1});
    EXPECT_EQ(buffer.at(0), byte{'t'});
    EXPECT_FALSE(reader->read_some(buffer.data(), most).has_value());
}

// As when one has taken a file's place since it was listed. The FIFO has no
// writer, so waiting for one would hang the test.
TEST(DirectoryWalkTest, OpensOnlyRegularFiles) {
    const ScratchDirectory scratch;
    const auto link = scratch.path() / "link";
    const auto fifo = scratch.path() / "fifo";

    write_file(scratch.path() / "file", "text");
    create_symlink("file", link);
    ASSERT_EQ(::mkfifo(fifo.c_str(), S_IRUSR | S_IWUSR), 0);

    EXPECT_TRUE(open_refused(link));
    EXPECT_TRUE(open_refused(fifo));
    EXPECT_TRUE(open_refused(scratch.path()));
    EXPECT_TRUE(open_refused(scratch.path() / "missing"));
}
