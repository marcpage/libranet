#include <gtest/gtest.h>
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <future>
#include <iterator>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "bundle/Bundle.hpp"
#include "bundle/FileReader.hpp"
#include "bundle/PartPath.hpp"
#include "msg/Channel.hpp"
#include "msg/Message.hpp"
#include "storage/Arrivals.hpp"
#include "storage/DataDir.hpp"
#include "storage/DataNotFound.hpp"
#include "storage/DataRequested.hpp"
#include "storage/DataStored.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "storage/ShunnedContent.hpp"
#include "storage/Zlib.hpp"
#include "storage/tests/Fixtures.hpp"
#include "types/Converter.hpp"

using bundle::Bundle;
using bundle::FileReader;
using bundle::PartPath;
using fixtures::ScratchDirectory;
using msg::Channel;
using std::async;
using std::back_inserter;
using std::byte;
using std::invalid_argument;
using std::launch;
using std::make_shared;
using std::nullopt;
using std::optional;
using std::runtime_error;
using std::size_t;
using std::string;
using std::string_view;
using std::transform;
using std::uint64_t;
using std::vector;
using storage::Arrivals;
using storage::DataDir;
using storage::DataNotFound;
using storage::DataRequested;
using storage::DataStored;
using storage::IDataSource;
using storage::Identifier;
using storage::ShunnedContent;
using storage::Zlib;
using testing::Test;
using types::Converter;
using namespace std::chrono_literals;

// The tests only take these, which FileReader posts from another file, so
// nothing here would make their messages' virtual to_string(), which next<>()
// casts to.
template class msg::Message<DataNotFound>;
template class msg::Message<DataRequested>;

namespace {

using Clock = FileReader::Clock;
using Settings = FileReader::Settings;
using Span = FileReader::Span;

// Far longer than anything here takes.
constexpr auto patience = 30s;

// How long a reader waits for what never comes.
constexpr auto brief = 20ms;

// The parts of the tests' file, and the file.
constexpr string_view first = "Libranet ";
constexpr string_view second = "keeps ";
constexpr string_view third = "files";
constexpr string_view whole = "Libranet keeps files";

// A part the Python node encrypted, with its PartWriter, as its path names it
// and as it is stored, in hex.
constexpr string_view encrypted_part = "Libranet part";
constexpr string_view encrypted_path =
    "sha256/21cbb1524905e47cc734e7e8ab1ebf63ea6ac07b59b9b07b89d5344960cff474/AES256-CBC/"
    "3afe0bfa5fdff1803599686b07cad9f54fa1c642b5b68ccb871523ba01493318";
constexpr string_view ciphertext_hex = "1c2c100849fb709a2e58866687edbeda";

Identifier id_of(string_view text) {
    return Identifier::of(Converter::bytes_of(text));
}

// The bytes that lowercase hex names.
IDataSource::Data bytes(string_view hex) {
    constexpr size_t digits_per_byte = 2;
    IDataSource::Data data;

    for (size_t start = 0; start < hex.size(); start += digits_per_byte) {
        data.push_back(
            static_cast<byte>(Converter::parse_hex(hex.substr(start, digits_per_byte))));
    }

    return data;
}

// The paths that name parts, each stored as it is.
Bundle::CasPaths paths_of(const vector<string_view>& parts) {
    Bundle::CasPaths paths;

    transform(parts.begin(), parts.end(), back_inserter(paths),
              [](string_view part) { return id_of(part).to_string(); });
    return paths;
}

// What a bundle records of a file that holds text.
Bundle::Metadata metadata_of(string_view text) {
    return {text.size(), Bundle::WholeHash{"sha256", id_of(text).hash()}, nullopt, {}};
}

// The file of parts, recorded in full.
Bundle::File file_of(const vector<string_view>& parts) {
    Bundle::Sizes sizes;
    string text;

    for (const auto part : parts) {
        sizes.push_back(part.size());
        text += part;
    }

    return {paths_of(parts), sizes, metadata_of(text)};
}

// Settings that wait for a part only briefly.
Settings impatient() {
    Settings settings;

    settings.part_wait_ms = brief;
    return settings;
}

// What reader reads, size bytes at a time, until it ends.
string text_of(FileReader& reader, size_t size = 4) {
    IDataSource::Data piece(size);
    string text;

    while (const auto count = reader.read_some(piece.data(), piece.size())) {
        piece.resize(*count);
        text += Converter::text_of(piece);
        piece.resize(size);
    }

    return text;
}

// Why reading reader to its end fails, and what it read before, or nothing if
// it does not fail.
struct Failure {
    string why;
    string read;
};

Failure failure_of(FileReader& reader) {
    string text;

    try {
        byte single{};

        while (reader.read_some(&single, 1)) {
            text.push_back(static_cast<char>(single));
        }
    } catch (const runtime_error& error) {
        return {error.what(), text};
    }

    return {};
}

// The identifiers posted on channel so far, as Type.
template<typename Type>
vector<string> posted(Channel& channel) {
    vector<string> identifiers;

    while (const auto message = channel.next<Type>(0ms)) {
        identifiers.push_back(message->identifier.to_string());
    }

    return identifiers;
}

// A store of the test's own, and what wakes the readers waiting on it. What is
// stored in it may be from any thread.
class BundleFileReaderTest : public Test {
protected:
    void store(string_view part) const {
        m_store->put(id_of(part), Converter::bytes_of(part));
    }

    // Stores part as the node does what a peer sends it.
    void receive(string_view part) const {
        store(part);
        Channel::post(DataStored::name, DataStored{id_of(part), nullopt, part.size()});
    }

    [[nodiscard]] FileReader reader_of(const Bundle::File& file,
                                       const Settings& settings = impatient()) {
        return {file, nullopt, m_store, m_arrivals, settings};
    }

    [[nodiscard]] FileReader reader_of(const Bundle::File& file, const Span& span) {
        return {file, span, m_store, m_arrivals, impatient()};
    }

    // Why no reader can be made of span of file, or of all of it, or nothing
    // if one can.
    [[nodiscard]] string refusal(const Bundle::File& file, const optional<Span>& span = nullopt,
                                 const Settings& settings = impatient()) {
        try {
            const FileReader made(file, span, m_store, m_arrivals, settings);
        } catch (const invalid_argument& error) {
            return error.what();
        }

        return "";
    }

    [[nodiscard]] bool refused(const Bundle::File& file, const optional<Span>& span = nullopt,
                               const Settings& settings = impatient()) {
        return !refusal(file, span, settings).empty();
    }

    [[nodiscard]] const IDataSource::Ptr& source() const noexcept {
        return m_store;
    }

    [[nodiscard]] Arrivals& arrivals() noexcept {
        return m_arrivals;
    }

private:
    ScratchDirectory m_directory;
    IDataSource::Ptr m_store = DataDir::create(m_directory.path());
    Arrivals m_arrivals;
};

} // namespace

TEST_F(BundleFileReaderTest, ReadsTheWholeFile) {
    store(first);
    store(second);
    store(third);

    auto reader = reader_of(file_of({first, second, third}));

    EXPECT_EQ(reader.size(), whole.size());
    EXPECT_EQ(text_of(reader), whole);
    // It stays at its end.
    EXPECT_EQ(text_of(reader), "");
}

TEST_F(BundleFileReaderTest, ReadingNoBytesReadsNoPart) {
    auto reader = reader_of(file_of({first}));
    byte unread{};

    EXPECT_EQ(reader.read_some(&unread, 0), 0U);
}

TEST_F(BundleFileReaderTest, EachSpanIsTheBytesItNames) {
    store(first);
    store(second);
    store(third);

    const auto file = file_of({first, second, third});

    for (uint64_t start = 0; start <= whole.size(); ++start) {
        for (auto stop = start; stop <= whole.size(); ++stop) {
            auto reader = reader_of(file, Span{start, stop});

            EXPECT_EQ(reader.size(), stop - start);
            EXPECT_EQ(text_of(reader), whole.substr(start, stop - start));
        }
    }
}

TEST_F(BundleFileReaderTest, SpanNeedsOnlyThePartsThatHoldIt) {
    store(second);

    const Channel requested(DataRequested::name);
    const Channel lacked(DataNotFound::name);
    auto reader = reader_of(file_of({first, second, third}),
                            Span{first.size(), first.size() + second.size()});

    EXPECT_EQ(text_of(reader), second);
    EXPECT_EQ(requested.size(), 1U);
    EXPECT_TRUE(lacked.empty());
}

TEST_F(BundleFileReaderTest, SpanOutsideTheFileIsRefused) {
    const auto file = file_of({first, second});
    const auto size = first.size() + second.size();

    EXPECT_FALSE(refused(file, Span{size, size}));
    EXPECT_TRUE(refused(file, Span{0, size + 1}));
    EXPECT_TRUE(refused(file, Span{2, 1}));
}

TEST_F(BundleFileReaderTest, FileWithNoSizesIsReadOnlyWhole) {
    store(first);
    store(second);

    const Bundle::File file(paths_of({first, second}), nullopt, {});
    auto reader = reader_of(file);

    EXPECT_FALSE(reader.size().has_value());
    EXPECT_EQ(text_of(reader), string(first) + string(second));
    EXPECT_TRUE(refused(file, Span{0, 1}));
}

TEST_F(BundleFileReaderTest, EmptyFileHasNoPartToWaitFor) {
    auto reader = reader_of(file_of({}));

    EXPECT_TRUE(reader.await_first_part(Clock::now()));
    EXPECT_EQ(reader.size(), 0U);
    EXPECT_EQ(text_of(reader), "");
    // One that should hold something is found out before any answer is begun.
    EXPECT_TRUE(refused(Bundle::File({}, nullopt, metadata_of(first))));
    EXPECT_TRUE(refused(
        Bundle::File({}, nullopt, {nullopt, metadata_of(first).whole_hash, nullopt, {}})));
}

TEST_F(BundleFileReaderTest, PartsMayBeStoredCompressedOrEncrypted) {
    const auto encrypted_file =
        Bundle::File({id_of(first).to_string(), string(encrypted_path)},
                     Bundle::Sizes{first.size(), encrypted_part.size()},
                     metadata_of(string(first) + string(encrypted_part)));

    source()->put(id_of(first), Zlib::compress(Converter::bytes_of(first), Zlib::max_level));
    source()->put(PartPath::parse(encrypted_path).identifier(), bytes(ciphertext_hex));

    auto reader = reader_of(encrypted_file);

    EXPECT_EQ(text_of(reader), string(first) + string(encrypted_part));
}

TEST_F(BundleFileReaderTest, WhatTheNodeCannotReadIsRefused) {
    const auto path = id_of(first).to_string();
    const Bundle::Metadata other_hash{nullopt, Bundle::WholeHash{"sha256", "00"}, nullopt, {}};

    EXPECT_TRUE(refused(Bundle::File({"other/00"}, nullopt, {})));
    EXPECT_TRUE(refused(Bundle::File({path + "/AES256-CBC"}, nullopt, {})));
    EXPECT_TRUE(refused(Bundle::File({path}, nullopt, other_hash)));
}

// By the reader itself, whatever algorithms an identifier may have, so that no
// file is checked with another algorithm's hasher.
TEST_F(BundleFileReaderTest, HashUnderAnAlgorithmWithNoHasherIsRefused) {
    const Bundle::WholeHash whole_hash{"sha512", id_of(first).hash()};
    const Bundle::File file(paths_of({first}), nullopt, {nullopt, whole_hash, nullopt, {}});

    EXPECT_NE(refusal(file).find("cannot check: sha512"), string::npos);
}

TEST_F(BundleFileReaderTest, SettingsAndStoreAreChecked) {
    const auto file = file_of({first});
    auto no_wait = impatient();
    auto no_retry = impatient();

    no_wait.part_wait_ms = -1ms;
    no_retry.retry_after_ms = -1ms;

    EXPECT_TRUE(refused(file, nullopt, no_wait));
    EXPECT_TRUE(refused(file, nullopt, no_retry));
    EXPECT_THROW(FileReader(file, nullopt, nullptr, arrivals(), impatient()),
                 invalid_argument);
}

TEST_F(BundleFileReaderTest, PartThatDoesNotMatchItsAddressIsNotRead) {
    store(first);
    source()->put(id_of(second), Converter::bytes_of("KEEPS "));

    auto reader = reader_of(file_of({first, second, third}));
    const auto failure = failure_of(reader);

    EXPECT_NE(failure.why.find(id_of(second).to_string()), string::npos);
    EXPECT_EQ(failure.read, first);
}

// It never comes, so it is not waited for.
TEST_F(BundleFileReaderTest, ShunnedPartIsNeitherReadNorWaitedFor) {
    store(first);
    store(second);

    Settings settings;

    settings.part_wait_ms = patience;
    settings.shunned = make_shared<ShunnedContent>(vector{id_of(second), id_of(third)});

    Channel lacked(DataNotFound::name);
    const auto start = Clock::now();
    auto reader = reader_of(file_of({first, second, third}), settings);
    auto starts_shunned = reader_of(file_of({third}), settings);

    EXPECT_TRUE(reader.await_first_part(start + patience));
    EXPECT_EQ(failure_of(reader).read, first);
    EXPECT_THROW((void)starts_shunned.await_first_part(start + patience), runtime_error);
    EXPECT_LT(Clock::now(), start + patience);
    EXPECT_TRUE(posted<DataNotFound>(lacked).empty());
}

TEST_F(BundleFileReaderTest, PartThatIsNotItsSizeIsNotRead) {
    store(first);
    store(second);

    // They add up to the file's size, but the first part is a byte longer.
    const Bundle::File file(paths_of({first, second}),
                            Bundle::Sizes{first.size() - 1, second.size() + 1}, {});
    auto reader = reader_of(file);
    auto within_it = reader_of(file, Span{0, 1});

    EXPECT_NE(failure_of(reader).why.find("size"), string::npos);
    EXPECT_NE(failure_of(within_it).why.find("size"), string::npos);
}

TEST_F(BundleFileReaderTest, PartThatDecompressesPastTheLimitIsNotRead) {
    auto settings = impatient();

    settings.max_part_bytes = first.size() - 1;
    source()->put(id_of(first), Zlib::compress(Converter::bytes_of(first), Zlib::max_level));

    auto reader = reader_of(file_of({first}), settings);

    EXPECT_NE(failure_of(reader).why, "");
}

TEST_F(BundleFileReaderTest, LastPartIsHeldBackFromAFileThatDoesNotMatchItsHash) {
    store(first);
    store(second);

    const auto size = first.size() + second.size();
    const Bundle::File file(paths_of({first, second}), Bundle::Sizes{first.size(), second.size()},
                            {size, metadata_of(third).whole_hash, nullopt, {}});
    auto reader = reader_of(file);
    auto part_of_it = reader_of(file, Span{1, size});

    const auto failure = failure_of(reader);

    EXPECT_NE(failure.why.find("does not match its hash"), string::npos);
    EXPECT_EQ(failure.read, first);
    // Nor does it seem to have ended, when read again.
    EXPECT_NE(failure_of(reader).why.find("does not match its hash"), string::npos);
    // The hash is of the whole file only, so part of it is not checked by it.
    EXPECT_EQ(failure_of(part_of_it).why, "");
}

TEST_F(BundleFileReaderTest, FileWithNoSizesIsCheckedAgainstItsOwn) {
    store(first);
    store(second);

    const auto size = first.size() + second.size();
    auto longer = reader_of(Bundle::File(paths_of({first, second}), nullopt,
                                         {size - 1, nullopt, nullopt, {}}));
    auto shorter = reader_of(Bundle::File(paths_of({first, second}), nullopt,
                                          {size + 1, nullopt, nullopt, {}}));

    EXPECT_EQ(failure_of(longer).read, first);
    EXPECT_EQ(failure_of(shorter).read, first);
}

TEST_F(BundleFileReaderTest, PartsReadAheadAreRequestedAndAskedForOnce) {
    Channel requested(DataRequested::name);
    Channel lacked(DataNotFound::name);
    auto settings = impatient();

    settings.read_ahead_parts = 1;
    store(first);

    auto reader = reader_of(file_of({first, second, third}), settings);

    ASSERT_TRUE(reader.await_first_part(Clock::now()));
    EXPECT_EQ(posted<DataRequested>(requested), paths_of({first, second}));
    EXPECT_EQ(posted<DataNotFound>(lacked), paths_of({second}));

    // The second part was asked for lately, so only the third is now.
    EXPECT_EQ(failure_of(reader).read, first);
    EXPECT_EQ(posted<DataRequested>(requested), paths_of({third}));
    EXPECT_EQ(posted<DataNotFound>(lacked), paths_of({third}));
}

TEST_F(BundleFileReaderTest, BeginningReadsOnlyTheFirstPart) {
    store(first);

    auto reader = reader_of(file_of({first, second}));

    EXPECT_TRUE(reader.await_first_part(Clock::now()));
    EXPECT_TRUE(reader.await_first_part(Clock::now()));
    EXPECT_EQ(failure_of(reader).read, first);
}

TEST_F(BundleFileReaderTest, WaitsForAPartNoLongerThanTheDeadline) {
    auto reader = reader_of(file_of({first}));
    const auto deadline = Clock::now() + brief;

    EXPECT_FALSE(reader.await_first_part(deadline));
    EXPECT_GE(Clock::now(), deadline);
    EXPECT_NE(failure_of(reader).why.find("did not come in time"), string::npos);

    // It may still come later.
    store(first);
    EXPECT_TRUE(reader.await_first_part(Clock::now()));
    EXPECT_EQ(text_of(reader), first);
}

TEST_F(BundleFileReaderTest, PartIsReadAsItArrives) {
    Channel lacked(DataNotFound::name);
    Settings settings;

    settings.part_wait_ms = patience;
    settings.retry_after_ms = patience;
    settings.read_ahead_parts = 0;
    store(first);

    auto reader = reader_of(file_of({first, second}), settings);
    auto text = async(launch::async, [&reader] { return text_of(reader); });

    // Received only once it is asked for, as from a peer.
    const auto asked = lacked.next<DataNotFound>(patience);

    receive(second);
    EXPECT_EQ(text.get(), string(first) + string(second));
    EXPECT_TRUE(asked.has_value());
}

TEST_F(BundleFileReaderTest, PartStillLackedIsAskedForAgain) {
    Channel lacked(DataNotFound::name);
    Settings settings;

    settings.part_wait_ms = patience;
    // Taken as the least it may be, rather than asked for without rest.
    settings.retry_after_ms = 0ms;

    auto reader = reader_of(file_of({first}), settings);
    const auto start = Clock::now();
    auto text = async(launch::async, [&reader] { return text_of(reader); });
    const auto asked = lacked.next<DataNotFound>(patience);
    const auto asked_again = lacked.next<DataNotFound>(patience);

    EXPECT_GE(Clock::now() - start, 250ms);
    receive(first);
    EXPECT_EQ(text.get(), first);
    EXPECT_TRUE(asked.has_value());
    EXPECT_TRUE(asked_again.has_value());
}

TEST_F(BundleFileReaderTest, StoppingTheArrivalsEndsTheWait) {
    auto reader = reader_of(file_of({first}));
    const auto start = Clock::now();

    arrivals().stop();

    EXPECT_FALSE(reader.await_first_part(start + patience));
    EXPECT_LT(Clock::now() - start, patience);
}

TEST_F(BundleFileReaderTest, NamesEachPartStillToBeReadThatTheStoreLacksOnce) {
    store(first);

    auto reader = reader_of(file_of({first, second, third, second}));

    EXPECT_EQ(reader.missing_parts(), (IDataSource::Identifiers{id_of(second), id_of(third)}));
    EXPECT_TRUE(reader.await_first_part(Clock::now()));
    EXPECT_TRUE(source()->remove(id_of(first)));
    store(third);
    EXPECT_EQ(reader.missing_parts(), IDataSource::Identifiers{id_of(second)});
    store(second);
    EXPECT_EQ(reader.missing_parts(), IDataSource::Identifiers{});
}
