#include <gtest/gtest.h>
#include <filesystem>
#include <random>
#include <string>
#include <system_error>
#include <utility>

#include "io/PathInfo.hpp"
#include "io/tests/Fixtures.hpp"

using fixtures::write_file;
using io::PathInfo;
using std::error_code;
using std::random_device;
using std::string;
using std::system_error;
using std::to_string;
using std::filesystem::create_directories;
using std::filesystem::create_directory_symlink;
using std::filesystem::create_hard_link;
using std::filesystem::path;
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

// The file at name in scratch, with text in it.
PathInfo file_in(const ScratchDirectory& scratch, const path& name) {
    write_file(scratch.path() / name, "text");
    return PathInfo(scratch.path() / name);
}

} // namespace

TEST(PathInfoTest, IsThePathItWasMadeWith) {
    const PathInfo info(path("site") / "index.html");

    EXPECT_EQ(info, path("site") / "index.html");
    EXPECT_EQ(info.filename(), "index.html");
}

TEST(PathInfoTest, SameUnderAnotherSpelling) {
    const ScratchDirectory scratch;
    const PathInfo directory(scratch.path());
    const auto file = file_in(scratch, "file");

    EXPECT_TRUE(directory.same_as(directory));
    EXPECT_TRUE(directory.same_as(PathInfo(scratch.path() / ".")));
    EXPECT_TRUE(file.same_as(PathInfo(scratch.path() / "." / "file")));
}

TEST(PathInfoTest, SameUnderAnotherHardLink) {
    const ScratchDirectory scratch;
    const auto file = file_in(scratch, "file");
    const PathInfo linked(scratch.path() / "linked");

    create_hard_link(file, linked);

    EXPECT_TRUE(file.same_as(linked));
}

TEST(PathInfoTest, OtherFilesAreNotTheSame) {
    const ScratchDirectory scratch;
    const auto file = file_in(scratch, "file");
    const auto alike = file_in(scratch, "alike");

    EXPECT_FALSE(file.same_as(alike));
    EXPECT_FALSE(file.same_as(PathInfo(scratch.path())));
}

TEST(PathInfoTest, SymlinkIsNotWhatItLeadsTo) {
    const ScratchDirectory scratch;
    const PathInfo directory(scratch.path());
    const PathInfo link(scratch.path() / "link");

    create_directory_symlink(directory, link);

    EXPECT_FALSE(link.same_as(directory));
    EXPECT_TRUE(link.same_as(link));
    EXPECT_TRUE(PathInfo(canonical(link)).same_as(directory));
}

TEST(PathInfoTest, PathThatNamesNothingIsTheSameAsNone) {
    const ScratchDirectory scratch;
    const auto file = file_in(scratch, "file");
    const PathInfo missing(scratch.path() / "missing");
    const PathInfo beneath_file(file / "beneath");

    EXPECT_FALSE(missing.same_as(file));
    EXPECT_FALSE(file.same_as(missing));
    EXPECT_FALSE(missing.same_as(missing));
    EXPECT_FALSE(beneath_file.same_as(beneath_file));
}

TEST(PathInfoTest, PathThatCannotBeLookedAtThrows) {
    const ScratchDirectory scratch;
    const PathInfo directory(scratch.path());
    const auto loop = scratch.path() / "loop";

    create_directory_symlink(loop, loop);

    const PathInfo through_loop(loop / "file");

    EXPECT_THROW((void)through_loop.same_as(directory), system_error);
    EXPECT_THROW((void)directory.same_as(through_loop), system_error);
}

// What was found is kept, so it is not looked for where the file was.
TEST(PathInfoTest, FileIsLookedAtOnce) {
    const ScratchDirectory scratch;
    const auto file = file_in(scratch, "file");
    const PathInfo moved(scratch.path() / "moved");

    EXPECT_TRUE(file.same_as(file));
    std::filesystem::rename(file, moved);

    EXPECT_TRUE(file.same_as(moved));
}

TEST(PathInfoTest, PathThatNamedNothingIsLookedAtAgain) {
    const ScratchDirectory scratch;
    const PathInfo missing(scratch.path() / "file");

    EXPECT_FALSE(missing.same_as(missing));

    const auto file = file_in(scratch, "file");

    EXPECT_TRUE(missing.same_as(file));
}

// As the methods of std::filesystem::path can change it.
TEST(PathInfoTest, ChangedPathIsLookedAtAgain) {
    const ScratchDirectory scratch;
    const auto file = file_in(scratch, "file");
    const auto other = file_in(scratch, "other");
    auto changed = file;

    EXPECT_TRUE(changed.same_as(file));
    changed.replace_filename("other");

    EXPECT_FALSE(changed.same_as(file));
    EXPECT_TRUE(changed.same_as(other));
}

TEST(PathInfoTest, CopiesAndMoves) {
    const ScratchDirectory scratch;
    const auto file = file_in(scratch, "file");
    const auto other = file_in(scratch, "other");

    EXPECT_FALSE(file.same_as(other));

    auto copied = file;

    EXPECT_EQ(copied, file);
    EXPECT_TRUE(copied.same_as(file));

    copied = other;
    EXPECT_EQ(copied, other);
    EXPECT_TRUE(copied.same_as(other));

    auto moved = std::move(copied);

    EXPECT_EQ(moved, other);
    EXPECT_TRUE(moved.same_as(other));

    moved = PathInfo(file);
    EXPECT_EQ(moved, file);
    EXPECT_TRUE(moved.same_as(file));
}
