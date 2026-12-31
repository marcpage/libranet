#include <gtest/gtest.h>
#include <cstddef>
#include <filesystem>
#include <iterator>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "io/FileReader.hpp"
#include "io/SafeWriteFile.hpp"
#include "storage/ArchiveSource.hpp"
#include "storage/ArchiveWriter.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "storage/tests/Fixtures.hpp"
#include "types/Constants.hpp"
#include "types/Converter.hpp"

using fixtures::hello;
using fixtures::hello_hash;
using fixtures::ScratchDirectory;
using io::FileReader;
using io::SafeWriteFile;
using std::distance;
using std::logic_error;
using std::runtime_error;
using std::size_t;
using std::string;
using std::string_view;
using std::to_string;
using std::vector;
using std::filesystem::directory_iterator;
using std::filesystem::exists;
using std::filesystem::file_size;
using std::filesystem::path;
using std::filesystem::remove_all;
using storage::ArchiveSource;
using storage::ArchiveWriter;
using storage::IDataSource;
using storage::Identifier;
using types::Converter;
using types::Megabyte;

namespace {

// What starts each member, and each member's entry at the end of a zip, and
// how far past that its time and date are (APPNOTE §4.3.7 and §4.3.12).
constexpr string_view local_signature = "PK\x03\x04";
constexpr string_view central_signature = "PK\x01\x02";
constexpr size_t local_time_offset = 10;
constexpr size_t central_time_offset = 12;

// Midnight, then 1980-01-01, the earliest a zip can say (APPNOTE §4.4.6).
constexpr string_view earliest_time("\0\0\x21\0", 4);

Identifier identifier_of(string_view content) {
    return Identifier::of(Converter::bytes_of(content));
}

bool put(ArchiveWriter& writer, string_view content) {
    return writer.put(identifier_of(content), Converter::bytes_of(content));
}

// Writes an archive of contents to file.
void write_archive(const path& file, const vector<string>& contents) {
    ArchiveWriter writer(file);

    for (const auto& content : contents) {
        EXPECT_TRUE(put(writer, content));
    }

    writer.commit();
}

string text_in(const path& file) {
    return Converter::text_of(FileReader(file).read_exact(file_size(file)));
}

auto files_in(const path& directory) {
    return distance(directory_iterator(directory), directory_iterator());
}

} // namespace

TEST(ArchiveWriterTest, WhatIsWrittenIsReadBack) {
    const ScratchDirectory directory;
    const auto file = directory.path() / "objects.zip";
    const string large(Megabyte, 'a');

    write_archive(file, {hello, "", large});

    const ArchiveSource source(file);

    EXPECT_EQ(source.held().size(), 3U);
    EXPECT_EQ(source.get(Identifier("sha256", hello_hash)), Converter::bytes_of(hello));
    EXPECT_EQ(source.get(identifier_of("")), IDataSource::Data());
    EXPECT_TRUE(source.get(identifier_of(large)) == Converter::bytes_of(large));
}

TEST(ArchiveWriterTest, AnArchiveOfNothingIsAnArchive) {
    const ScratchDirectory directory;
    const auto file = directory.path() / "objects.zip";

    write_archive(file, {});

    EXPECT_TRUE(ArchiveSource(file).held().empty());
}

TEST(ArchiveWriterTest, EachObjectIsWrittenOnce) {
    const ScratchDirectory directory;
    const auto file = directory.path() / "objects.zip";
    ArchiveWriter writer(file);

    EXPECT_TRUE(put(writer, hello));
    EXPECT_FALSE(put(writer, hello));
    EXPECT_FALSE(writer.put(identifier_of(hello), Converter::bytes_of("another")));
    EXPECT_TRUE(put(writer, "abc"));
    writer.commit();

    const auto archive = text_in(file);
    const auto first = archive.find(central_signature);
    const auto second = archive.find(central_signature, first + 1);

    EXPECT_NE(second, string::npos);
    EXPECT_EQ(archive.find(central_signature, second + 1), string::npos);
    EXPECT_EQ(ArchiveSource(file).get(identifier_of(hello)), Converter::bytes_of(hello));
}

TEST(ArchiveWriterTest, BodiesAreNotCompressed) {
    constexpr size_t length = 1000;
    const ScratchDirectory directory;
    const auto file = directory.path() / "objects.zip";
    const string body(length, 'a');

    write_archive(file, {body});

    EXPECT_NE(text_in(file).find(body), string::npos);
}

TEST(ArchiveWriterTest, MembersHaveTheEarliestTime) {
    const ScratchDirectory directory;
    const auto file = directory.path() / "objects.zip";

    write_archive(file, {hello});

    const auto archive = text_in(file);

    EXPECT_EQ(archive.substr(archive.find(local_signature) + local_time_offset,
                             earliest_time.size()),
              earliest_time);
    EXPECT_EQ(archive.substr(archive.find(central_signature) + central_time_offset,
                             earliest_time.size()),
              earliest_time);
}

TEST(ArchiveWriterTest, TheSameObjectsMakeTheSameArchive) {
    const ScratchDirectory directory;

    write_archive(directory.path() / "first.zip", {hello, "abc"});
    write_archive(directory.path() / "second.zip", {hello, "abc"});

    EXPECT_TRUE(text_in(directory.path() / "first.zip")
                == text_in(directory.path() / "second.zip"));
}

// A zip counts its members in 16 bits, but for one that is a zip64
// (APPNOTE §4.4.22).
TEST(ArchiveWriterTest, HoldsMoreObjectsThanAnOldZipCan) {
    constexpr size_t count = 65'537;
    const ScratchDirectory directory;
    const auto file = directory.path() / "objects.zip";
    ArchiveWriter writer(file);
    size_t written = 0;

    for (size_t index = 0; index < count; ++index) {
        written += put(writer, to_string(index)) ? 1U : 0U;
    }

    writer.commit();

    EXPECT_EQ(written, count);
    EXPECT_EQ(ArchiveSource(file).held().size(), count);
}

TEST(ArchiveWriterTest, IsInPlaceOnlyOnceCommitted) {
    const ScratchDirectory directory;
    const auto file = directory.path() / "exports" / "objects.zip";
    ArchiveWriter writer(file);

    EXPECT_TRUE(put(writer, hello));
    EXPECT_FALSE(exists(file));

    writer.commit();

    EXPECT_TRUE(exists(file));
    EXPECT_EQ(files_in(file.parent_path()), 1);
}

TEST(ArchiveWriterTest, UncommittedLeavesWhatWasThere) {
    const ScratchDirectory directory;
    const auto file = directory.path() / "objects.zip";

    SafeWriteFile(file).write("before");

    {
        ArchiveWriter writer(file);

        EXPECT_TRUE(put(writer, hello));
    }

    EXPECT_EQ(text_in(file), "before");
    EXPECT_EQ(files_in(directory.path()), 1);
}

TEST(ArchiveWriterTest, CommittedReplacesWhatWasThere) {
    const ScratchDirectory directory;
    const auto file = directory.path() / "objects.zip";

    SafeWriteFile(file).write("before");
    write_archive(file, {hello});

    EXPECT_TRUE(ArchiveSource(file).has(identifier_of(hello)));
}

TEST(ArchiveWriterTest, NothingIsWrittenOnceCommitted) {
    const ScratchDirectory directory;
    ArchiveWriter writer(directory.path() / "objects.zip");

    EXPECT_TRUE(put(writer, hello));
    writer.commit();

    EXPECT_THROW((void)put(writer, hello), logic_error);
    EXPECT_THROW((void)put(writer, "abc"), logic_error);
    EXPECT_THROW(writer.commit(), logic_error);
}

TEST(ArchiveWriterTest, WhereNoFileCanBeMadeIsRefused) {
    const ScratchDirectory directory;
    const auto file = directory.path() / "file";
    const string too_long(300, 'a');

    SafeWriteFile(file).write("not a directory");

    EXPECT_THROW(const ArchiveWriter writer(file / "objects.zip"), runtime_error);
    EXPECT_THROW(const ArchiveWriter writer(directory.path() / too_long), runtime_error);
}

TEST(ArchiveWriterTest, AnArchiveThatCannotBeMovedIntoPlaceIsNotCommitted) {
    const ScratchDirectory directory;
    const auto exports = directory.path() / "exports";
    ArchiveWriter writer(exports / "objects.zip");

    EXPECT_TRUE(put(writer, hello));
    remove_all(exports);

    EXPECT_THROW(writer.commit(), runtime_error);
    EXPECT_THROW(writer.commit(), logic_error);
}
