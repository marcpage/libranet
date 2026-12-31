#include <gtest/gtest.h>
#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <iterator>
#include <optional>
#include <random>
#include <string>
#include <system_error>
#include <vector>

#include <fcntl.h>
#include <unistd.h>

#include "io/ExtendedAttributes.hpp"
#include "io/tests/Fixtures.hpp"
#include "types/Converter.hpp"

using fixtures::write_file;
using io::ExtendedAttributes;
using std::back_inserter;
using std::byte;
using std::copy_if;
using std::errc;
using std::error_code;
using std::function;
using std::nullopt;
using std::random_device;
using std::size_t;
using std::string;
using std::system_error;
using std::to_string;
using std::vector;
using std::filesystem::create_directories;
using std::filesystem::create_symlink;
using std::filesystem::path;
using std::filesystem::remove_all;
using std::filesystem::temp_directory_path;
using testing::UnitTest;
using types::Converter;

namespace {

// Linux lets any user set only those whose names start "user.", and macOS
// has no such rule.
constexpr auto first_name = "user.libranet.first";
constexpr auto second_name = "user.libranet.second";

// A directory of the running test's own, made under the system's directory
// for temporary files, with a file and a folder in it, and removed with all
// it holds when this is destroyed. Its name holds the test's and a random
// number, so that two runs of the tests at once do not share one.
class ScratchDirectory {
public:
    ScratchDirectory() {
        const auto* const test = UnitTest::GetInstance()->current_test_info();
        random_device random;

        m_path = temp_directory_path()
                 / (string("libranet-") + test->test_suite_name() + "-" + test->name() + "-"
                    + to_string(random()));
        create_directories(folder());
        write_file(file(), "contents");
    }

    ~ScratchDirectory() {
        error_code error;

        remove_all(m_path, error);
    }

    [[nodiscard]] path file() const {
        return m_path / "file";
    }

    [[nodiscard]] path folder() const {
        return m_path / "folder";
    }

    [[nodiscard]] path missing() const {
        return m_path / "missing";
    }

    ScratchDirectory(const ScratchDirectory&) = delete;
    ScratchDirectory& operator=(const ScratchDirectory&) = delete;
    ScratchDirectory(ScratchDirectory&&) = delete;
    ScratchDirectory& operator=(ScratchDirectory&&) = delete;

private:
    path m_path;
};

// Sets the attribute called name on the file or folder at target.
void set_on(const path& target, const string& name, const ExtendedAttributes::Data& value) {
    // open() takes the mode of a file it makes as C's variable arguments.
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg)
    const int descriptor = ::open(target.c_str(), O_RDONLY | O_CLOEXEC);

    try {
        ExtendedAttributes::set(descriptor, name, value);
    } catch (const system_error&) {
        (void)::close(descriptor);
        throw;
    }

    (void)::close(descriptor);
}

// The names of those at target that these tests set. The system may add its
// own to any file, as macOS does com.apple.provenance.
vector<string> own_names(const path& target) {
    const auto names = ExtendedAttributes::names(target);
    vector<string> own;

    copy_if(names.begin(), names.end(), back_inserter(own), [](const string& name) {
        return 0 == name.rfind("user.libranet.", 0);
    });
    return own;
}

// Size bytes, of every value in turn, so that none is changed on the way.
ExtendedAttributes::Data bytes_of_every_value(size_t size) {
    constexpr size_t byte_values = 256;
    ExtendedAttributes::Data data;

    for (size_t index = 0; index < size; ++index) {
        data.push_back(static_cast<byte>(index % byte_values));
    }

    return data;
}

// What the std::system_error that action throws says went wrong, or no error
// if it throws none.
error_code error_of(const function<void()>& action) {
    try {
        action();
    } catch (const system_error& error) {
        return error.code();
    }

    return {};
}

} // namespace

TEST(ExtendedAttributesTest, AFileWithNoneHasNone) {
    const ScratchDirectory directory;

    EXPECT_EQ(own_names(directory.file()), vector<string>{});
    EXPECT_EQ(ExtendedAttributes::value(directory.file(), first_name), nullopt);
}

TEST(ExtendedAttributesTest, NamesAreInOrder) {
    const ScratchDirectory directory;

    set_on(directory.file(), second_name, Converter::bytes_of("2"));
    set_on(directory.file(), first_name, Converter::bytes_of("1"));

    EXPECT_EQ(own_names(directory.file()), (vector<string>{first_name, second_name}));
}

TEST(ExtendedAttributesTest, EachHasItsOwnValue) {
    const ScratchDirectory directory;

    set_on(directory.file(), first_name, Converter::bytes_of("1"));
    set_on(directory.file(), second_name, Converter::bytes_of("2"));

    EXPECT_EQ(ExtendedAttributes::value(directory.file(), first_name), Converter::bytes_of("1"));
    EXPECT_EQ(ExtendedAttributes::value(directory.file(), second_name), Converter::bytes_of("2"));
}

TEST(ExtendedAttributesTest, AValueMayBeAnyBytes) {
    constexpr size_t size = 2000;
    const ScratchDirectory directory;

    set_on(directory.file(), first_name, bytes_of_every_value(size));

    EXPECT_EQ(ExtendedAttributes::value(directory.file(), first_name), bytes_of_every_value(size));
}

// An attribute with nothing in it is there, unlike one that is missing.
TEST(ExtendedAttributesTest, AValueMayBeEmpty) {
    const ScratchDirectory directory;

    set_on(directory.file(), first_name, {});

    EXPECT_EQ(own_names(directory.file()), vector<string>{first_name});
    EXPECT_EQ(ExtendedAttributes::value(directory.file(), first_name), ExtendedAttributes::Data{});
}

TEST(ExtendedAttributesTest, SettingOneAgainReplacesItsValue) {
    const ScratchDirectory directory;

    set_on(directory.file(), first_name, Converter::bytes_of("longer"));
    set_on(directory.file(), first_name, Converter::bytes_of("new"));

    EXPECT_EQ(ExtendedAttributes::value(directory.file(), first_name), Converter::bytes_of("new"));
}

TEST(ExtendedAttributesTest, AFolderHasThemToo) {
    const ScratchDirectory directory;

    set_on(directory.folder(), first_name, Converter::bytes_of("1"));

    EXPECT_EQ(own_names(directory.folder()), vector<string>{first_name});
    EXPECT_EQ(ExtendedAttributes::value(directory.folder(), first_name), Converter::bytes_of("1"));
}

TEST(ExtendedAttributesTest, ASymlinkIsNotFollowed) {
    const ScratchDirectory directory;
    const auto link = directory.missing();

    set_on(directory.file(), first_name, Converter::bytes_of("1"));
    create_symlink(directory.file(), link);

    EXPECT_EQ(own_names(link), vector<string>{});
    EXPECT_EQ(ExtendedAttributes::value(link, first_name), nullopt);
}

TEST(ExtendedAttributesTest, AMissingFileCannotBeRead) {
    const ScratchDirectory directory;

    EXPECT_EQ(error_of([&] { (void)ExtendedAttributes::names(directory.missing()); }),
              errc::no_such_file_or_directory);
    EXPECT_EQ(error_of([&] { (void)ExtendedAttributes::value(directory.missing(), first_name); }),
              errc::no_such_file_or_directory);
}

TEST(ExtendedAttributesTest, SettingOneThePlatformRefusesThrows) {
    constexpr size_t too_long = 1000;
    const ScratchDirectory directory;

    EXPECT_THROW(set_on(directory.file(), "user." + string(too_long, 'n'), {}), system_error);
    EXPECT_EQ(error_of([] { ExtendedAttributes::set(-1, first_name, {}); }),
              errc::bad_file_descriptor);
}

// The platform would take the name to end at the NUL, and so to be another's.
TEST(ExtendedAttributesTest, ANameWithANulIsRefused) {
    const ScratchDirectory directory;
    const auto name = first_name + string(1, '\0') + "more";

    set_on(directory.file(), first_name, Converter::bytes_of("1"));

    EXPECT_EQ(error_of([&] { set_on(directory.file(), name, {}); }), errc::invalid_argument);
    EXPECT_EQ(error_of([&] { (void)ExtendedAttributes::value(directory.file(), name); }),
              errc::invalid_argument);
    EXPECT_EQ(ExtendedAttributes::value(directory.file(), first_name), Converter::bytes_of("1"));
}

#if __APPLE__
// macOS reads and sets it unlike any other, and it may be large.
TEST(ExtendedAttributesTest, AResourceForkIsReadWhole) {
    constexpr size_t size = 300000;
    constexpr auto name = "com.apple.ResourceFork";
    const ScratchDirectory directory;

    set_on(directory.file(), name, bytes_of_every_value(size));

    EXPECT_EQ(ExtendedAttributes::value(directory.file(), name), bytes_of_every_value(size));
}
#else
// proc keeps none, and says so when one is asked for.
TEST(ExtendedAttributesTest, AFilesystemThatKeepsNoneHasNone) {
    EXPECT_EQ(own_names("/proc/version"), vector<string>{});
    EXPECT_EQ(ExtendedAttributes::value("/proc/version", first_name), nullopt);
}
#endif // __APPLE__
