#include <gtest/gtest.h>
#include <array>
#include <chrono>
#include <cstdint>
#include <ctime>
#include <filesystem>
#include <random>
#include <string>
#include <system_error>
#include <utility>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include "io/PathInfo.hpp"
#include "io/tests/Fixtures.hpp"

using fixtures::write_file;
using io::PathInfo;
using std::array;
using std::error_code;
using std::int64_t;
using std::random_device;
using std::string;
using std::system_error;
using std::to_string;
using std::filesystem::create_directories;
using std::filesystem::create_directory_symlink;
using std::filesystem::create_hard_link;
using std::filesystem::path;
using std::filesystem::permissions;
using std::filesystem::perms;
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

// Those of info, which must name something.
PathInfo::Details details_of(const PathInfo& info) {
    // value() throws when there is none, which fails the test.
    // NOLINTNEXTLINE(bugprone-unchecked-optional-access)
    return info.details().value();
}

// Sets when file was last changed.
void set_modified(const PathInfo& file, const timespec& modified) {
    const array<timespec, 2> times = {modified, modified};

    ASSERT_EQ(::utimensat(AT_FDCWD, file.path().c_str(), times.data(), 0), 0);
}

// When file was last changed, in microseconds after the epoch.
int64_t modified_us(const PathInfo& file) {
    // value() throws when there is none, which fails the test.
    // NOLINTNEXTLINE(bugprone-unchecked-optional-access)
    return details_of(file).modified.value().time_since_epoch().count();
}

} // namespace

TEST(PathInfoTest, IsThePathItWasMadeWith) {
    const PathInfo info(path("site") / "index.html");

    EXPECT_EQ(info.path(), path("site") / "index.html");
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

    create_hard_link(file.path(), linked.path());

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

    create_directory_symlink(directory.path(), link.path());

    EXPECT_FALSE(link.same_as(directory));
    EXPECT_TRUE(link.same_as(link));
    EXPECT_TRUE(PathInfo(canonical(link.path())).same_as(directory));
}

TEST(PathInfoTest, PathThatNamesNothingIsTheSameAsNone) {
    const ScratchDirectory scratch;
    const auto file = file_in(scratch, "file");
    const PathInfo missing(scratch.path() / "missing");
    const PathInfo beneath_file(file.path() / "beneath");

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
    std::filesystem::rename(file.path(), moved.path());

    EXPECT_TRUE(file.same_as(moved));
}

TEST(PathInfoTest, PathThatNamedNothingIsLookedAtAgain) {
    const ScratchDirectory scratch;
    const PathInfo missing(scratch.path() / "file");

    EXPECT_FALSE(missing.same_as(missing));

    const auto file = file_in(scratch, "file");

    EXPECT_TRUE(missing.same_as(file));
}

TEST(PathInfoTest, CopiesAndMoves) {
    const ScratchDirectory scratch;
    const auto file = file_in(scratch, "file");
    const auto other = file_in(scratch, "other");

    EXPECT_FALSE(file.same_as(other));

    auto copied = file;

    EXPECT_EQ(copied.path(), file.path());
    EXPECT_TRUE(copied.same_as(file));

    copied = other;
    EXPECT_EQ(copied.path(), other.path());
    EXPECT_TRUE(copied.same_as(other));

    auto moved = std::move(copied);

    EXPECT_EQ(moved.path(), other.path());
    EXPECT_TRUE(moved.same_as(other));

    moved = PathInfo(file.path());
    EXPECT_EQ(moved.path(), file.path());
    EXPECT_TRUE(moved.same_as(file));
}

TEST(PathInfoTest, KindOfEach) {
    const ScratchDirectory scratch;
    const auto file = file_in(scratch, "file");
    const PathInfo link(scratch.path() / "link");
    const PathInfo fifo(scratch.path() / "fifo");

    create_directory_symlink(scratch.path(), link.path());
    ASSERT_EQ(::mkfifo(fifo.path().c_str(), S_IRUSR | S_IWUSR), 0);

    EXPECT_EQ(details_of(file).kind, PathInfo::Kind::File);
    EXPECT_EQ(details_of(PathInfo(scratch.path())).kind, PathInfo::Kind::Directory);
    EXPECT_EQ(details_of(link).kind, PathInfo::Kind::Symlink);
    EXPECT_EQ(details_of(fifo).kind, PathInfo::Kind::Other);
}

TEST(PathInfoTest, SizeOfFile) {
    const ScratchDirectory scratch;

    EXPECT_EQ(details_of(file_in(scratch, "file")).size, 4);
}

TEST(PathInfoTest, OwnersPermissions) {
    const ScratchDirectory scratch;
    const auto writable = file_in(scratch, "writable");
    const auto executable = file_in(scratch, "executable");

    permissions(writable.path(), perms::owner_write | perms::group_exec | perms::others_exec);
    permissions(executable.path(), perms::owner_exec | perms::group_write | perms::others_write);

    EXPECT_TRUE(details_of(writable).writable);
    EXPECT_FALSE(details_of(writable).executable);
    EXPECT_FALSE(details_of(executable).writable);
    EXPECT_TRUE(details_of(executable).executable);
}

TEST(PathInfoTest, ModifiedIsCutToTheMicrosecond) {
    constexpr timespec after_epoch = {1'700'000'000, 123'456'999};
    constexpr timespec before_epoch = {-2, 999'999'999};
    const ScratchDirectory scratch;
    const auto after = file_in(scratch, "after");
    const auto before = file_in(scratch, "before");

    set_modified(after, after_epoch);
    set_modified(before, before_epoch);

    EXPECT_EQ(modified_us(after), 1'700'000'000'123'456);
    // Towards the past, as the Python node cuts it, not towards the epoch.
    EXPECT_EQ(modified_us(before), -1'000'001);
}

TEST(PathInfoTest, CreatedOnlyWhereThePlatformSays) {
    const ScratchDirectory scratch;
    const auto created = details_of(file_in(scratch, "file")).created;

#if __APPLE__
    constexpr auto longest_test = std::chrono::hours(1);

    // The epoch, if there is none, is too long ago.
    const auto age = std::chrono::system_clock::now() - created.value_or(PathInfo::Time());

    EXPECT_LT(std::chrono::abs(age), longest_test);
#else
    EXPECT_FALSE(created.has_value());
#endif
}

TEST(PathInfoTest, PathThatNamesNothingHasNoDetails) {
    const ScratchDirectory scratch;

    EXPECT_FALSE(PathInfo(scratch.path() / "missing").details().has_value());
}

TEST(PathInfoTest, DetailsOfPathThatCannotBeLookedAtThrow) {
    const ScratchDirectory scratch;
    const auto loop = scratch.path() / "loop";

    create_directory_symlink(loop, loop);

    EXPECT_THROW((void)PathInfo(loop / "file").details(), system_error);
}

TEST(PathInfoTest, OfOpenIsWhatIsOpenWhateverItsNameIsGivenTo) {
    const ScratchDirectory scratch;
    const auto file = file_in(scratch, "file");
    // open() takes the mode of a file it makes as C's variable arguments.
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg)
    const auto descriptor = ::open(file.path().c_str(), O_RDONLY | O_CLOEXEC);

    ASSERT_GE(descriptor, 0);
    std::filesystem::rename(file.path(), scratch.path() / "moved");

    const auto other = file_in(scratch, "file");
    const auto opened = PathInfo::of_open(file.path(), descriptor);

    (void)::close(descriptor);

    EXPECT_EQ(opened.path(), file.path());
    EXPECT_TRUE(opened.same_as(PathInfo(scratch.path() / "moved")));
    EXPECT_FALSE(opened.same_as(other));
}

TEST(PathInfoTest, OfOpenThrowsForWhatIsNotOpen) {
    EXPECT_THROW((void)PathInfo::of_open("file", -1), system_error);
}
