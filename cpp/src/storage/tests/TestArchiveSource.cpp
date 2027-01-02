#include <gtest/gtest.h>
#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <future>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <miniz.h>
#include <miniz_common.h>
#include <miniz_zip.h>

#include "io/FileReader.hpp"
#include "io/SafeWriteFile.hpp"
#include "storage/ArchiveSource.hpp"
#include "storage/CombinedSource.hpp"
#include "storage/HashPrefix.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "storage/tests/Fixtures.hpp"
#include "types/Constants.hpp"
#include "types/Converter.hpp"

using fixtures::hello;
using fixtures::hello_hash;
using fixtures::is_logged_by;
using fixtures::ScratchDirectory;
using io::FileReader;
using io::SafeWriteFile;
using std::all_of;
using std::async;
using std::future;
using std::launch;
using std::logic_error;
using std::nullopt;
using std::pair;
using std::runtime_error;
using std::size_t;
using std::string;
using std::string_view;
using std::vector;
using std::filesystem::file_size;
using std::filesystem::path;
using std::filesystem::resize_file;
using storage::ArchiveSource;
using storage::CombinedSource;
using storage::HashPrefix;
using storage::IDataSource;
using storage::Identifier;
using types::Converter;
using types::Kilobyte;

namespace {

// Each member's name, and what it holds.
using Members = vector<pair<string, string>>;

// The archive the Python node's ArchiveSink wrote of "hello", in hex.
constexpr string_view python_archive =
    "504b03041400000000000000210086a610360500000005000000470000007368613235362f32"
    "6366323464626135666230613330653236653833623261633562396532396531623136316535"
    "6331666137343235653733303433333632393338623938323468656c6c6f504b010214031400"
    "000000000000210086a610360500000005000000470000000000000000000000a48100000000"
    "7368613235362f32636632346462613566623061333065323665383362326163356239653239"
    "653162313631653563316661373432356537333034333336323933386239383234504b050600"
    "00000001000100750000006a0000000000";

// Where a member's flags, way of being compressed, and name are in what the
// end of a zip says of it, which starts with central_signature (APPNOTE
// §4.3.12).
constexpr string_view central_signature = "PK\x01\x02";
constexpr size_t flags_offset = 8;
constexpr size_t method_offset = 10;
constexpr size_t name_offset = 46;

string name_of(string_view content) {
    return Identifier::of(Converter::bytes_of(content)).to_string();
}

// A name under algorithm, of a hash that starts with digits and is padded with
// zeros to length digits.
string padded_name(const string& algorithm, string digits, size_t length = 64) {
    digits.resize(length, '0');
    return algorithm + "/" + digits;
}

Identifier padded(const string& digits) {
    return Identifier::parse(padded_name("sha256", digits));
}

// Writes a zip of members, each compressed at level, to a file in directory.
path write_zip(const ScratchDirectory& directory, const Members& members,
               mz_uint level = MZ_NO_COMPRESSION) {
    auto file = directory.path() / "objects.zip";
    mz_zip_archive zip{};

    EXPECT_TRUE(mz_zip_writer_init_file(&zip, file.c_str(), 0));

    for (const auto& [name, body] : members) {
        EXPECT_TRUE(mz_zip_writer_add_mem(&zip, name.c_str(), body.data(), body.size(), level));
    }

    EXPECT_TRUE(mz_zip_writer_finalize_archive(&zip));
    EXPECT_TRUE(mz_zip_writer_end(&zip));
    return file;
}

// Changes the byte of file that is offset past where text first is.
void change_byte(const path& file, string_view text, size_t offset, char value) {
    auto held = Converter::text_of(FileReader(file).read_exact(file_size(file)));

    held.at(held.find(text) + offset) = value;
    SafeWriteFile(file).write(held);
}

// What is said of file when it cannot be opened as an archive, or nothing when
// it can.
string refusal_of(const path& file) {
    try {
        const ArchiveSource source(file);
    } catch (const runtime_error& error) {
        return error.what();
    }

    return "";
}

// Whether file is refused, naming it and saying why.
bool refused(const path& file, const string& why) {
    const auto said = refusal_of(file);

    return string::npos != said.find(file.string()) && string::npos != said.find(why);
}

} // namespace

TEST(ArchiveSourceTest, ReadsWhatThePythonNodeWrote) {
    const ScratchDirectory directory;
    const auto file = directory.path() / "python.zip";

    SafeWriteFile(file).write(Converter::bytes_of_hex(python_archive));

    const ArchiveSource source(file);

    EXPECT_EQ(source.get(Identifier("sha256", hello_hash)), Converter::bytes_of(hello));
}

TEST(ArchiveSourceTest, HoldsEachMember) {
    const ScratchDirectory directory;
    const auto source =
        ArchiveSource::create(write_zip(directory, {{name_of("abc"), "abc"}, {name_of(""), ""}}));

    EXPECT_TRUE(source->has(Identifier::parse(name_of("abc"))));
    EXPECT_EQ(source->get(Identifier::parse(name_of("abc"))), Converter::bytes_of("abc"));
    EXPECT_TRUE(source->has(Identifier::parse(name_of(""))));
    EXPECT_EQ(source->get(Identifier::parse(name_of(""))), IDataSource::Data());
}

TEST(ArchiveSourceTest, WhatIsNotAMemberIsNotThere) {
    const ScratchDirectory directory;
    const ArchiveSource source(write_zip(directory, {{name_of("abc"), "abc"}}));
    const Identifier identifier("sha256", hello_hash);

    EXPECT_FALSE(source.has(identifier));
    EXPECT_EQ(source.get(identifier), nullopt);
}

TEST(ArchiveSourceTest, AnEmptyArchiveHoldsNothing) {
    const ScratchDirectory directory;
    const ArchiveSource source(write_zip(directory, {}));

    EXPECT_TRUE(source.held().empty());
    EXPECT_EQ(source.size(), 0U);
}

// Bodies of about as many bytes as are read at a time, stored and deflated.
TEST(ArchiveSourceTest, ReadsMembersOfAnyLength) {
    constexpr auto half_a_piece = 32 * Kilobyte;
    constexpr auto piece = 64 * Kilobyte;
    constexpr auto pieces = 1000 * Kilobyte;
    const ScratchDirectory directory;

    for (const auto level : {MZ_NO_COMPRESSION, MZ_BEST_COMPRESSION}) {
        for (const auto length : {half_a_piece, piece - 1, piece, piece + 1, pieces}) {
            const string body(length, 'a');
            const ArchiveSource source(
                write_zip(directory, {{name_of(body), body}}, static_cast<mz_uint>(level)));

            EXPECT_TRUE(source.get(Identifier::parse(name_of(body))) == Converter::bytes_of(body))
                << length << " bytes at level " << level;
        }
    }
}

TEST(ArchiveSourceTest, NamesAreReadInAnyCase) {
    const ScratchDirectory directory;
    const ArchiveSource source(
        write_zip(directory, {{padded_name("SHA256", "ABC"), "a"}}));

    EXPECT_TRUE(source.has(padded("abc")));
}

TEST(ArchiveSourceTest, NothingCanBePutOrRemoved) {
    const ScratchDirectory directory;
    const ArchiveSource source(write_zip(directory, {{name_of("abc"), "abc"}}));
    const auto held = Identifier::parse(name_of("abc"));

    EXPECT_THROW(source.put(Identifier("sha256", hello_hash), Converter::bytes_of(hello)),
                 logic_error);
    EXPECT_FALSE(source.remove(held));
    EXPECT_TRUE(source.has(held));
}

TEST(ArchiveSourceTest, HeldIsEveryObjectAndTheBytesOfItsBody) {
    const ScratchDirectory directory;
    const string body(Kilobyte, 'a');
    const ArchiveSource source(
        write_zip(directory, {{name_of(body), body}, {name_of("abc"), "abc"}},
                  MZ_BEST_COMPRESSION));

    const auto held = source.held();

    ASSERT_EQ(held.size(), 2U);
    EXPECT_EQ(held.front().identifier.to_string(), name_of(body));
    EXPECT_EQ(held.front().size, 1024U);
    EXPECT_EQ(held.back().identifier.to_string(), name_of("abc"));
    EXPECT_EQ(held.back().size, 3U);
    EXPECT_EQ(source.size(), 1027U);
}

TEST(ArchiveSourceTest, StartingWithMatchesTheWholePrefix) {
    const ScratchDirectory directory;
    Members members;

    for (const auto* const digits : {"b", "abd", "abcf", "0a", "abc1", "ab", "ff"}) {
        members.emplace_back(padded_name("sha256", digits), "x");
    }

    const ArchiveSource source(write_zip(directory, members));

    EXPECT_EQ(source.starting_with(HashPrefix::parse("ABC")),
              IDataSource::Identifiers({padded("abc1"), padded("abcf")}));
    EXPECT_EQ(source.starting_with(HashPrefix::parse("ff")).size(), 1U);
    EXPECT_TRUE(source.starting_with(HashPrefix::parse("c")).empty());
    EXPECT_EQ(source.starting_with(HashPrefix::parse(padded("b").hash())).size(), 1U);
}

TEST(ArchiveSourceTest, DirectoriesAreLeftOut) {
    const ScratchDirectory directory;
    const ArchiveSource source(write_zip(directory, {{"sha256/", ""}, {name_of("abc"), "abc"}}));

    EXPECT_EQ(source.held().size(), 1U);
}

TEST(ArchiveSourceTest, UnknownAlgorithmsAreLeftOutAndLoggedOnce) {
    constexpr auto sha512_digits = 128;
    const ScratchDirectory directory;
    const auto file = write_zip(directory, {
                                               {padded_name("sha512", "a", sha512_digits), "x"},
                                               {name_of("abc"), "abc"},
                                               {padded_name("sha512", "b", sha512_digits), "x"},
                                           });

    EXPECT_TRUE(is_logged_by([&file] { EXPECT_EQ(ArchiveSource(file).held().size(), 1U); },
                             "2 objects under hash algorithms it does not know, such as sha512"));
}

TEST(ArchiveSourceTest, AMemberNotNamedAsAnObjectIsRefused) {
    const ScratchDirectory directory;

    const vector<string> names{
        "README.txt",
        "sha256/abc",
        "data/" + name_of("abc"),
        name_of("abc") + "0",
    };

    for (const auto& name : names) {
        EXPECT_TRUE(refused(write_zip(directory, {{name_of(""), ""}, {name, "abc"}}), name))
            << name;
    }
}

// A name is all its bytes, not those before the first zero.
TEST(ArchiveSourceTest, ANameWithAZeroByteIsRefused) {
    const ScratchDirectory directory;
    const auto name = name_of("abc") + "0";
    const auto file = write_zip(directory, {{name, "abc"}});

    change_byte(file, central_signature, name_offset + name.size() - 1, '\0');

    EXPECT_TRUE(refused(file, "not named as an object"));
}

TEST(ArchiveSourceTest, AnEncryptedMemberIsRefused) {
    const ScratchDirectory directory;
    const auto file = write_zip(directory, {{name_of("abc"), "abc"}});

    change_byte(file, central_signature, flags_offset, '\x01');

    EXPECT_TRUE(refused(file, name_of("abc")));
}

TEST(ArchiveSourceTest, AMemberCompressedAnotherWayIsRefused) {
    constexpr auto bzip2 = '\x0c';
    const ScratchDirectory directory;
    const auto file = write_zip(directory, {{name_of("abc"), "abc"}});

    change_byte(file, central_signature, method_offset, bzip2);

    EXPECT_TRUE(refused(file, name_of("abc")));
}

TEST(ArchiveSourceTest, WhatIsNotAZipIsRefused) {
    const ScratchDirectory directory;
    const auto file = directory.path() / "not.zip";

    SafeWriteFile(file).write(string(Kilobyte, 'a'));

    EXPECT_TRUE(refused(file, "Cannot open the content archive"));
    EXPECT_TRUE(refused(directory.path() / "missing.zip", "Cannot open the content archive"));
    EXPECT_TRUE(refused(directory.path(), "Cannot open the content archive"));
}

TEST(ArchiveSourceTest, ADamagedMemberIsLoggedAndNotGiven) {
    const ScratchDirectory directory;
    const auto file = write_zip(directory, {{name_of(hello), hello}, {name_of("abc"), "abc"}});

    change_byte(file, hello, 0, 'j');

    const ArchiveSource source(file);

    EXPECT_TRUE(is_logged_by([&source] {
        EXPECT_EQ(source.get(Identifier("sha256", hello_hash)), nullopt);
    }, hello_hash));
    EXPECT_EQ(source.get(Identifier::parse(name_of("abc"))), Converter::bytes_of("abc"));
}

TEST(ArchiveSourceTest, AMemberCutOffSinceItWasOpenedIsNotGiven) {
    constexpr auto length = 1000 * Kilobyte;
    const ScratchDirectory directory;
    const string body(length, 'a');
    const auto file = write_zip(directory, {{name_of(body), body}});
    const ArchiveSource source(file);

    resize_file(file, length / 2);

    EXPECT_EQ(source.get(Identifier::parse(name_of(body))), nullopt);
}

TEST(ArchiveSourceTest, ManyThreadsReadAtOnce) {
    constexpr auto threads = 8;
    constexpr auto objects = 16;
    constexpr auto length = 100 * Kilobyte;
    const ScratchDirectory directory;
    Members members;

    for (auto index = 0; index < objects; ++index) {
        const string body(length, static_cast<char>('a' + index));

        members.emplace_back(name_of(body), body);
    }

    const ArchiveSource source(write_zip(directory, members, MZ_BEST_SPEED));
    vector<future<bool>> readers;

    readers.reserve(threads);

    for (auto index = 0; index < threads; ++index) {
        readers.push_back(async(launch::async, [&source, &members] {
            return all_of(members.begin(), members.end(), [&source](const auto& member) {
                return source.get(Identifier::parse(member.first))
                       == Converter::bytes_of(member.second);
            });
        }));
    }

    for (auto& reader : readers) {
        EXPECT_TRUE(reader.get());
    }
}

// As the node reads it: after the directory content is stored in.
TEST(ArchiveSourceTest, IsReadAfterADirectory) {
    const ScratchDirectory directory;
    const auto combined = CombinedSource::create();

    combined->add(directory.path() / "cas");
    combined->add(ArchiveSource::create(write_zip(directory, {{name_of("abc"), "abc"}})));
    combined->put(Identifier("sha256", hello_hash), Converter::bytes_of(hello));

    EXPECT_EQ(combined->get(Identifier::parse(name_of("abc"))), Converter::bytes_of("abc"));
    EXPECT_EQ(combined->held().size(), 2U);
}
