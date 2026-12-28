#include <gtest/gtest.h>
#include <array>
#include <cstddef>
#include <filesystem>
#include <iterator>
#include <memory>
#include <optional>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>

#include "io/FileReader.hpp"
#include "io/IReader.hpp"
#include "io/tests/Fixtures.hpp"
#include "types/Constants.hpp"
#include "types/Converter.hpp"

using fixtures::write_file;
using io::FileReader;
using io::IReader;
using std::array;
using std::byte;
using std::error_code;
using std::make_unique;
using std::next;
using std::nullopt;
using std::random_device;
using std::runtime_error;
using std::size_t;
using std::string;
using std::to_string;
using std::filesystem::create_directories;
using std::filesystem::remove_all;
using std::filesystem::temp_directory_path;
using testing::UnitTest;
using types::Converter;
using types::read_chunk_size;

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

// Each byte from 0 to 255, so that none is changed on the way, and so that
// what is read is not mistaken for text.
string every_byte() {
    constexpr size_t byte_values = 256;
    string text(byte_values, '\0');

    for (size_t value = 0; value < byte_values; ++value) {
        text.at(value) = static_cast<char>(value);
    }

    return text;
}

} // namespace

TEST(FileReaderTest, ReadAllReadsTheWholeFile) {
    const ScratchDirectory directory;
    const auto path = directory.path() / "file";

    write_file(path, every_byte());

    EXPECT_EQ(FileReader(path).read_all(), every_byte());
}

TEST(FileReaderTest, ReadAllOfAnEmptyFileIsEmpty) {
    const ScratchDirectory directory;
    const auto path = directory.path() / "file";

    write_file(path, "");

    EXPECT_EQ(FileReader(path).read_all(), "");
}

// Read a piece at a time, a file of more than one piece is read whole, as is
// one that ends where a piece does.
TEST(FileReaderTest, ReadAllReadsAFileOfManyPieces) {
    const ScratchDirectory directory;
    const auto path = directory.path() / "file";

    for (const auto size : {read_chunk_size, (2 * read_chunk_size) + 3}) {
        const string text(size, '$');

        write_file(path, text);

        EXPECT_EQ(FileReader(path).read_all(), text) << size;
    }
}

TEST(FileReaderTest, ReadAllReadsWhatIsLeft) {
    const ScratchDirectory directory;
    const auto path = directory.path() / "file";

    write_file(path, "first\r\nsecond\nthird");

    FileReader reader(path);

    EXPECT_EQ(reader.read_line(IReader::EolAction::MustHaveEol), "first");
    EXPECT_EQ(reader.read_all(), "second\nthird");
    EXPECT_EQ(reader.read_all(), "");
    EXPECT_EQ(reader.read_some(nullptr, 0), size_t{0});
}

TEST(FileReaderTest, ReadSomeReadsToTheEndThenNothing) {
    const ScratchDirectory directory;
    const auto path = directory.path() / "file";
    array<byte, 3> data{};

    write_file(path, "hello");

    FileReader reader(path);

    EXPECT_EQ(reader.read_some(data.data(), data.size()), size_t{3});
    EXPECT_EQ(Converter::text_of({data.begin(), data.end()}), "hel");
    EXPECT_EQ(reader.read_some(data.data(), data.size()), size_t{2});
    EXPECT_EQ(Converter::text_of({data.begin(), next(data.begin(), 2)}), "lo");
    EXPECT_EQ(reader.read_some(data.data(), data.size()), nullopt);
    EXPECT_EQ(reader.read_some(data.data(), data.size()), nullopt);
}

// Asked for nothing, it reads nothing, even at the end of the file.
TEST(FileReaderTest, ReadSomeOfNothingReadsNothing) {
    const ScratchDirectory directory;
    const auto path = directory.path() / "file";

    write_file(path, "");

    FileReader reader(path);

    EXPECT_EQ(reader.read_some(nullptr, 0), size_t{0});
}

// As any other IReader, through the methods it has from IReader.
TEST(FileReaderTest, ReadsAsAnIReader) {
    const ScratchDirectory directory;
    const auto path = directory.path() / "file";

    write_file(path, "line\nfield;rest of it");

    const IReader::Ptr reader = make_unique<FileReader>(path);

    EXPECT_EQ(reader->read_line(IReader::EolAction::MustHaveEol), "line");
    EXPECT_EQ(reader->read_until(';'), "field;");
    EXPECT_EQ(Converter::text_of(reader->read_exact(4)), "rest");
    EXPECT_EQ(Converter::text_of(reader->read_exact(100)), " of it");
    EXPECT_EQ(reader->read_line(IReader::EolAction::MayHaveEol), "");
    EXPECT_EQ(reader->read_line(IReader::EolAction::MustHaveEol), nullopt);
}

TEST(FileReaderTest, AMissingFileIsRefused) {
    const ScratchDirectory directory;

    // Mistaken: it is made only to see that making it throws.
    // cppcheck-suppress unusedScopedObject
    EXPECT_THROW(FileReader(directory.path() / "missing"), runtime_error);
}

// Not read as an empty file, as some systems would.
TEST(FileReaderTest, ADirectoryIsRefused) {
    const ScratchDirectory directory;

    EXPECT_THROW(FileReader(directory.path()), runtime_error);
}

// What it reads is the file as it was opened, though the file be removed.
TEST(FileReaderTest, ReadsAFileRemovedOnceOpened) {
    const ScratchDirectory directory;
    const auto path = directory.path() / "file";

    write_file(path, "kept");

    FileReader reader(path);

    std::filesystem::remove(path);

    EXPECT_EQ(reader.read_all(), "kept");
}
