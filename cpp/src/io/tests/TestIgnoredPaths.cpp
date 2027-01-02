#include <gtest/gtest.h>
#include <filesystem>
#include <random>
#include <string>
#include <system_error>

#include "io/IgnoredPaths.hpp"
#include "io/PathInfo.hpp"
#include "io/tests/Fixtures.hpp"

using fixtures::write_file;
using io::IgnoredPaths;
using io::PathInfo;
using std::errc;
using std::error_code;
using std::random_device;
using std::string;
using std::system_error;
using std::to_string;
using std::filesystem::create_directories;
using std::filesystem::create_directory_symlink;
using std::filesystem::create_hard_link;
using std::filesystem::path;
using std::filesystem::relative;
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

// Whether ignored refuses folder, as though it were not there.
bool refused(const IgnoredPaths& ignored, const path& folder) {
    try {
        ignored.check_not_ignored(folder);
    } catch (const system_error& error) {
        return errc::no_such_file_or_directory == error.code();
    }

    return false;
}

} // namespace

TEST(IgnoredPathsTest, IncludesEachPath) {
    const ScratchDirectory scratch;
    const auto data = scratch.make("data");
    const auto file = scratch.path() / "file";

    write_file(file, "text");

    const IgnoredPaths ignored({data, file});

    EXPECT_TRUE(ignored.includes(PathInfo(data)));
    EXPECT_TRUE(ignored.includes(PathInfo(file)));
}

TEST(IgnoredPathsTest, IncludesNothingElse) {
    const ScratchDirectory scratch;
    const auto data = scratch.make("data");
    const auto within = scratch.make("data/cas");
    const auto beside = scratch.make("site");
    const IgnoredPaths ignored({data});

    EXPECT_FALSE(ignored.includes(PathInfo(scratch.path())));
    EXPECT_FALSE(ignored.includes(PathInfo(within)));
    EXPECT_FALSE(ignored.includes(PathInfo(beside)));
}

TEST(IgnoredPathsTest, PathGivenThroughSymlink) {
    const ScratchDirectory scratch;
    const auto data = scratch.make("data");
    const auto link = scratch.path() / "link";

    create_directory_symlink(data, link);

    const IgnoredPaths ignored({link});

    EXPECT_TRUE(ignored.includes(PathInfo(data)));
    // The symlink itself is not what it names.
    EXPECT_FALSE(ignored.includes(PathInfo(link)));
}

TEST(IgnoredPathsTest, IncludesPathUnderAnotherName) {
    const ScratchDirectory scratch;
    const auto file = scratch.path() / "file";
    const auto linked = scratch.path() / "linked";

    write_file(file, "text");
    create_hard_link(file, linked);

    EXPECT_TRUE(IgnoredPaths({file}).includes(PathInfo(linked)));
}

TEST(IgnoredPathsTest, IncludesPathRenamedSince) {
    const ScratchDirectory scratch;
    const auto data = scratch.make("data");
    const auto moved = scratch.path() / "moved";
    const IgnoredPaths ignored({data});

    std::filesystem::rename(data, moved);

    EXPECT_TRUE(ignored.includes(PathInfo(moved)));
    EXPECT_TRUE(refused(ignored, moved));
}

TEST(IgnoredPathsTest, PathThatNamesNothingIsLeftOut) {
    const ScratchDirectory scratch;
    const auto data = scratch.make("data");
    const auto site = scratch.make("site");
    const auto file = scratch.path() / "file";

    write_file(file, "text");

    const IgnoredPaths ignored({scratch.path() / "missing", file / "beneath", data});

    EXPECT_TRUE(ignored.includes(PathInfo(data)));
    EXPECT_FALSE(refused(ignored, site));
}

TEST(IgnoredPathsTest, SymlinkThatLeadsNowhereIsLeftOut) {
    const ScratchDirectory scratch;
    const auto link = scratch.path() / "link";

    create_directory_symlink(scratch.path() / "missing", link);

    EXPECT_FALSE(IgnoredPaths({link}).includes(PathInfo(link)));
}

TEST(IgnoredPathsTest, PathThatCannotBeLookedAtThrows) {
    const ScratchDirectory scratch;
    const auto loop = scratch.path() / "loop";

    create_directory_symlink(loop, loop);

    EXPECT_THROW(IgnoredPaths({loop}), system_error);
}

TEST(IgnoredPathsTest, DoesNotIncludeWhatIsNotThere) {
    const ScratchDirectory scratch;
    const IgnoredPaths ignored({scratch.make("data")});

    EXPECT_FALSE(ignored.includes(PathInfo(scratch.path() / "missing")));
}

TEST(IgnoredPathsTest, NoPathsIgnoreNothing) {
    const ScratchDirectory scratch;
    const IgnoredPaths ignored({});

    EXPECT_FALSE(ignored.includes(PathInfo(scratch.path())));
    EXPECT_FALSE(refused(ignored, scratch.path()));
}

TEST(IgnoredPathsTest, CheckRefusesPathAndWhatIsWithin) {
    const ScratchDirectory scratch;
    const auto data = scratch.make("data");
    const auto within = scratch.make("data/cas/sha256");
    const IgnoredPaths ignored({data});

    EXPECT_TRUE(refused(ignored, data));
    EXPECT_TRUE(refused(ignored, data / ""));
    EXPECT_TRUE(refused(ignored, within));
}

TEST(IgnoredPathsTest, CheckAllowsWhatIsBesideOrAbove) {
    const ScratchDirectory scratch;
    const auto data = scratch.make("data");
    const auto beside = scratch.make("data-of-mine");
    const IgnoredPaths ignored({data});

    EXPECT_FALSE(refused(ignored, beside));
    EXPECT_FALSE(refused(ignored, scratch.path()));
    EXPECT_FALSE(refused(ignored, data / ".."));
}

TEST(IgnoredPathsTest, CheckFollowsSymlinks) {
    const ScratchDirectory scratch;
    const auto data = scratch.make("data");
    const auto within = scratch.make("data/cas");
    const auto link = scratch.path() / "link";

    create_directory_symlink(within, link);

    const IgnoredPaths ignored({data});

    EXPECT_TRUE(refused(ignored, link));
    // ".." is from where the symlink leads, which is the data directory.
    EXPECT_TRUE(refused(ignored, link / ".."));
}

TEST(IgnoredPathsTest, CheckOfRelativePath) {
    const ScratchDirectory scratch;
    const auto data = scratch.make("data");
    const auto within = scratch.make("data/cas");
    const auto site = scratch.make("site");
    const IgnoredPaths ignored({data});

    EXPECT_TRUE(refused(ignored, relative(within)));
    EXPECT_FALSE(refused(ignored, relative(site)));
}

// As a folder to be made by a restore is.
TEST(IgnoredPathsTest, CheckOfFolderNotThereYet) {
    const ScratchDirectory scratch;
    const auto data = scratch.make("data");
    const IgnoredPaths ignored({data});

    EXPECT_TRUE(refused(ignored, data / "new" / "folder"));
    EXPECT_FALSE(refused(ignored, scratch.path() / "new" / "folder"));
}

TEST(IgnoredPathsTest, CheckNamesTheFolder) {
    const ScratchDirectory scratch;
    const auto data = scratch.make("data");
    const IgnoredPaths ignored({data});

    try {
        ignored.check_not_ignored(data);
        FAIL() << "The folder was not refused";
    } catch (const system_error& error) {
        EXPECT_NE(string(error.what()).find(data.string()), string::npos);
    }
}
