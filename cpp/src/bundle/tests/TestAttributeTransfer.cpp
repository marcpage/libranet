#include <gtest/gtest.h>
#include <cstddef>
#include <filesystem>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <variant>

#include <fcntl.h>
#include <unistd.h>

#include "bundle/AttributeTransfer.hpp"
#include "bundle/Bundle.hpp"
#include "bundle/PartPath.hpp"
#include "bundle/PartWriter.hpp"
#include "crypto/Base64.hpp"
#include "io/ExtendedAttributes.hpp"
#include "io/tests/Fixtures.hpp"
#include "storage/Identifier.hpp"
#include "storage/MemorySource.hpp"
#include "storage/tests/Fixtures.hpp"
#include "types/Converter.hpp"

using bundle::AttributeTransfer;
using bundle::Bundle;
using bundle::PartPath;
using bundle::PartWriter;
using crypto::Base64;
using fixtures::ScratchDirectory;
using fixtures::write_file;
using io::ExtendedAttributes;
using std::get;
using std::holds_alternative;
using std::invalid_argument;
using std::make_shared;
using std::nullopt;
using std::optional;
using std::shared_ptr;
using std::size_t;
using std::string;
using std::string_view;
using std::system_error;
using std::to_string;
using std::filesystem::create_directories;
using std::filesystem::create_symlink;
using std::filesystem::path;
using storage::Identifier;
using storage::MemorySource;
using testing::Test;
using types::Converter;

namespace {

using ByName = Bundle::ExtendedAttributes::ByName;
using MissingParts = AttributeTransfer::MissingParts;
using ReasonsByName = AttributeTransfer::ReasonsByName;

// Small, so that a value a filesystem holds is cut into several.
constexpr size_t max_object_bytes = 400;

constexpr auto first_name = "user.libranet.first";
constexpr auto second_name = "user.libranet.second";

// A file or folder, open for reading, and closed when this is destroyed.
class OpenPath {
public:
    explicit OpenPath(const path& target)
        // open() takes the mode of a file it makes as C's variable arguments.
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg)
        : m_descriptor(::open(target.c_str(), O_RDONLY | O_CLOEXEC)) {}

    ~OpenPath() {
        (void)::close(m_descriptor);
    }

    [[nodiscard]] int descriptor() const noexcept {
        return m_descriptor;
    }

    OpenPath(const OpenPath&) = delete;
    OpenPath& operator=(const OpenPath&) = delete;
    OpenPath(OpenPath&&) = delete;
    OpenPath& operator=(OpenPath&&) = delete;

private:
    int m_descriptor;
};

// One that leaves out excluded, and all that the system may add to any file
// of its own accord, as macOS does com.apple.provenance.
AttributeTransfer transfer(AttributeTransfer::Patterns excluded = {}) {
    excluded.insert(excluded.end(), {"com.apple.*", "security.*", "system.*"});
    return AttributeTransfer(excluded);
}

// size bytes in which no part of max_object_bytes is like another.
string text_of(size_t size) {
    string text;

    while (text.size() < size) {
        text += to_string(text.size()) + " ";
    }

    return text.substr(0, size);
}

Bundle::ExtendedAttributes attributes(const ByName& by_name) {
    Bundle::ExtendedAttributes xattrs;

    for (const auto& [name, value] : by_name) {
        xattrs.set(name, value);
    }

    return xattrs;
}

// Says it has everything, as a store does that lets go of a part just after.
class ForgetfulSource final : public fixtures::MemorySource {
public:
    [[nodiscard]] bool has(const Identifier& /*identifier*/) const override {
        return true;
    }
};

// Each test has a file and a folder, and a store.
class AttributeTransferTest : public Test {
protected:
    void SetUp() override {
        write_file(file(), "contents");
        create_directories(folder());
    }

    [[nodiscard]] path file() const {
        return m_directory.path() / "file";
    }

    [[nodiscard]] path folder() const {
        return m_directory.path() / "folder";
    }

    [[nodiscard]] const MemorySource& store() const {
        return *m_store;
    }

    [[nodiscard]] ByName recorded(const path& target,
                                  const AttributeTransfer& chosen = transfer()) const {
        return chosen.record(target, PartWriter(m_store, max_object_bytes)).by_name();
    }

    // The path of a part that holds text, now stored.
    [[nodiscard]] string stored(string_view text) const {
        const auto content = Converter::bytes_of(text);
        const auto identifier = Identifier::of(content);

        m_store->put(identifier, content);
        return identifier.to_string();
    }

    [[nodiscard]] AttributeTransfer::Result
    set(const path& target, const ByName& by_name,
        const AttributeTransfer& chosen = transfer()) const {
        const OpenPath opened(target);

        return chosen.set(opened.descriptor(), attributes(by_name), *m_store);
    }

private:
    ScratchDirectory m_directory;
    shared_ptr<MemorySource> m_store = make_shared<MemorySource>();
};

void set_on(const path& target, const string& name, string_view value) {
    const OpenPath opened(target);

    ExtendedAttributes::set(opened.descriptor(), name, Converter::bytes_of(value));
}

optional<string> value_on(const path& target, const string& name) {
    const auto value = ExtendedAttributes::value(target, name);

    return value ? optional(Converter::text_of(*value)) : nullopt;
}

} // namespace

TEST_F(AttributeTransferTest, ASmallValueIsRecordedAsBase64) {
    set_on(file(), first_name, "https://example.org/");
    set_on(file(), second_name, "");

    EXPECT_EQ(recorded(file()),
              (ByName{{first_name, "aHR0cHM6Ly9leGFtcGxlLm9yZy8="}, {second_name, ""}}));
}

TEST_F(AttributeTransferTest, AFolderHasItsOwnRecorded) {
    set_on(folder(), first_name, "red");

    EXPECT_EQ(recorded(folder()), (ByName{{first_name, "cmVk"}}));
}

TEST_F(AttributeTransferTest, AFileWithNoneHasNoneRecorded) {
    EXPECT_EQ(recorded(file()), ByName{});
}

TEST_F(AttributeTransferTest, AValueOfUpToAKibibyteIsKeptInTheBundle) {
    const auto text = text_of(AttributeTransfer::max_inline_bytes);

    set_on(file(), first_name, text);

    EXPECT_EQ(AttributeTransfer::max_inline_bytes, 1024U);
    EXPECT_EQ(recorded(file()), (ByName{{first_name, Base64::encode(text)}}));
    EXPECT_EQ(store().size(), 0U);
}

TEST_F(AttributeTransferTest, ALargerValueIsStoredAsParts) {
    const auto text = text_of(AttributeTransfer::max_inline_bytes + 1);
    Bundle::CasPaths parts;

    for (size_t start = 0; start < text.size(); start += max_object_bytes) {
        parts.push_back(
            Identifier::of(Converter::bytes_of(text.substr(start, max_object_bytes))).to_string());
    }

    set_on(file(), first_name, text);

    EXPECT_EQ(recorded(file()), (ByName{{first_name, parts}}));

    for (const auto& part : parts) {
        EXPECT_TRUE(store().has(Identifier::parse(part))) << part;
    }
}

TEST_F(AttributeTransferTest, ThoseExcludedAreNotRecorded) {
    set_on(file(), first_name, "1");
    set_on(file(), second_name, "2");

    EXPECT_EQ(recorded(file(), transfer({first_name})), (ByName{{second_name, "Mg=="}}));
    EXPECT_EQ(recorded(file(), transfer({"user.*.sec*"})), (ByName{{first_name, "MQ=="}}));
    EXPECT_EQ(recorded(file(), transfer({"user.libranet.[a-f]????"})),
              (ByName{{second_name, "Mg=="}}));
}

// As in Python's fnmatchcase(), whose patterns these are.
TEST_F(AttributeTransferTest, APatternIsOfTheWholeNameInItsCase) {
    set_on(file(), first_name, "1");

    for (const auto* const pattern : {"USER.*", "user", "first", "user.libranet.\\first"}) {
        EXPECT_EQ(recorded(file(), transfer({pattern})).size(), 1U) << pattern;
    }
}

TEST_F(AttributeTransferTest, APatternWithANulIsRefused) {
    EXPECT_THROW((void)transfer({string("user.*\0more", 11)}), invalid_argument);
}

TEST_F(AttributeTransferTest, ASymlinkIsNotFollowed) {
    const auto link = folder() / "link";

    set_on(file(), first_name, "1");
    create_symlink(file(), link);

    EXPECT_EQ(recorded(link), ByName{});
}

TEST_F(AttributeTransferTest, ThoseThatCannotBeReadThrow) {
    EXPECT_THROW((void)recorded(folder() / "missing"), system_error);
}

#if !__APPLE__
// macOS has no such names.
TEST_F(AttributeTransferTest, ANameThatIsNotUtf8LeavesOutEveryOneAndIsLogged) {
    set_on(file(), first_name, "1");
    set_on(file(), "user.\xff", "2");

    EXPECT_TRUE(fixtures::is_logged_by([this] { EXPECT_EQ(recorded(file()), ByName{}); },
                                       file().string()));
}
#endif // !__APPLE__

TEST_F(AttributeTransferTest, SetsValuesInTheBundleAndInParts) {
    const auto large = text_of(2 * max_object_bytes);
    const Bundle::CasPaths parts{
        stored(large.substr(0, max_object_bytes)),
        stored(large.substr(max_object_bytes)),
    };

    EXPECT_EQ(set(file(), {{first_name, Base64::encode(string_view("\0small", 6))},
                           {second_name, parts}}),
              AttributeTransfer::Result(ReasonsByName{}));
    EXPECT_EQ(value_on(file(), first_name), string("\0small", 6));
    EXPECT_EQ(value_on(file(), second_name), large);
}

TEST_F(AttributeTransferTest, WhatIsRecordedOfOneIsSetOnAnother) {
    const auto large = text_of(2 * AttributeTransfer::max_inline_bytes);

    set_on(file(), first_name, "small");
    set_on(file(), second_name, large);

    EXPECT_EQ(set(folder(), recorded(file())), AttributeTransfer::Result(ReasonsByName{}));
    EXPECT_EQ(value_on(folder(), first_name), "small");
    EXPECT_EQ(value_on(folder(), second_name), large);
}

// A part the Python node encrypted, with its PartWriter.
TEST_F(AttributeTransferTest, APartMayBeEncrypted) {
    constexpr auto encrypted_path =
        "sha256/21cbb1524905e47cc734e7e8ab1ebf63ea6ac07b59b9b07b89d5344960cff474/AES256-CBC/"
        "3afe0bfa5fdff1803599686b07cad9f54fa1c642b5b68ccb871523ba01493318";
    constexpr size_t ciphertext_size = 16;

    store().put(PartPath::parse(encrypted_path).identifier(),
                Converter::bytes_of_hex("1c2c100849fb709a2e58866687edbeda", ciphertext_size,
                                        "The ciphertext"));

    EXPECT_EQ(set(file(), {{first_name, Bundle::CasPaths{encrypted_path}}}),
              AttributeTransfer::Result(ReasonsByName{}));
    EXPECT_EQ(value_on(file(), first_name), "Libranet part");
}

// Nor are their parts missed.
TEST_F(AttributeTransferTest, ThoseExcludedAreNotSet) {
    const auto lacked = Identifier::of(Converter::bytes_of("lacked")).to_string();

    EXPECT_EQ(set(file(), {{first_name, Bundle::CasPaths{lacked}}, {second_name, "Mg=="}},
                  transfer({first_name})),
              AttributeTransfer::Result(ReasonsByName{}));
    EXPECT_EQ(value_on(file(), first_name), nullopt);
    EXPECT_EQ(value_on(file(), second_name), "2");
}

TEST_F(AttributeTransferTest, NamesEachThePlatformRefusesAndSetsTheRest) {
    constexpr size_t too_long = 300;
    const auto refused = "user." + string(too_long, 'n');

    const auto result = set(file(), {{refused, "MQ=="}, {"user.z", "Mg=="}});

    ASSERT_TRUE(holds_alternative<ReasonsByName>(result));

    const auto& reasons = get<ReasonsByName>(result);

    ASSERT_EQ(reasons.size(), 1U);
    EXPECT_EQ(reasons.begin()->first, refused);
    EXPECT_FALSE(reasons.begin()->second.empty());
    EXPECT_EQ(value_on(file(), "user.z"), "2");
}

TEST_F(AttributeTransferTest, NamesEachPartTheStoreLacksOnceAndSetsNone) {
    const auto first = Identifier::of(Converter::bytes_of("first lacked"));
    const auto second = Identifier::of(Converter::bytes_of("second lacked"));
    const auto held = stored("held");

    const auto result =
        set(file(), {
                        {"user.a", "MQ=="},
                        {first_name, Bundle::CasPaths{first.to_string(), held, first.to_string()}},
                        {second_name, Bundle::CasPaths{second.to_string(), first.to_string()}},
                    });

    EXPECT_EQ(result, AttributeTransfer::Result(MissingParts{first, second}));
    EXPECT_EQ(value_on(file(), "user.a"), nullopt);
}

TEST_F(AttributeTransferTest, PartsOfThoseExcludedAreNotMissing) {
    const auto lacked = Identifier::of(Converter::bytes_of("lacked"));
    const auto xattrs = attributes({{first_name, Bundle::CasPaths{lacked.to_string()}}});

    EXPECT_EQ(transfer().missing_parts(xattrs, store()), MissingParts{lacked});
    EXPECT_EQ(transfer({first_name}).missing_parts(xattrs, store()), MissingParts{});
}

TEST_F(AttributeTransferTest, NamesAPartTheStoreLetsGoOfMeanwhile) {
    const auto lacked = Identifier::of(Converter::bytes_of("lacked"));
    const OpenPath opened(file());

    const auto result = transfer().set(
        opened.descriptor(), attributes({{first_name, Bundle::CasPaths{lacked.to_string()}}}),
        ForgetfulSource());

    EXPECT_EQ(result, AttributeTransfer::Result(MissingParts{lacked}));
}

TEST_F(AttributeTransferTest, APartThatIsNotWhatItsAddressNamesIsRefused) {
    const auto identifier = Identifier::of(Converter::bytes_of("expected"));

    store().put(identifier, Converter::bytes_of("another"));

    EXPECT_THROW((void)set(file(), {{first_name, Bundle::CasPaths{identifier.to_string()}}}),
                 invalid_argument);
    EXPECT_THROW((void)set(file(), {{first_name, Bundle::CasPaths{"not a part"}}}),
                 invalid_argument);
    EXPECT_EQ(value_on(file(), first_name), nullopt);
}

// A small bundle may name one part any number of times.
TEST_F(AttributeTransferTest, AValueTooLargeToHoldIsNotSet) {
    constexpr size_t part_size = 8UL * 1024 * 1024;
    const auto part = stored(string(part_size, 'x'));
    const Bundle::CasPaths parts((AttributeTransfer::max_value_bytes / part_size) + 1, part);

    EXPECT_EQ(set(file(), {{first_name, parts}, {second_name, "Mg=="}}),
              AttributeTransfer::Result(ReasonsByName{{first_name, "Over 67108864 bytes"}}));
    EXPECT_EQ(value_on(file(), second_name), "2");
}
