#include <gtest/gtest.h>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "node/SettingsFile.hpp"
#include "node/SettingsReader.hpp"

using node::SettingsFile;
using node::SettingsReader;
using std::function;
using std::invalid_argument;
using std::nullopt;
using std::numeric_limits;
using std::size_t;
using std::string;
using std::uint16_t;
using std::uint64_t;
using std::uintmax_t;
using std::vector;
using std::chrono::milliseconds;
using std::chrono::seconds;

namespace {

using Zero = SettingsReader::Zero;

// A reader of a file that gives one setting, "node.setting", as value, which
// is written as YAML writes it.
SettingsReader reader_of(const string& value) {
    return SettingsReader(SettingsFile::parse("node:\n  setting: " + value + "\n"));
}

// What read says when it turns the setting down as unusable, or nothing if it
// does not.
string refusal(const function<void()>& read) {
    try {
        read();
    } catch (const invalid_argument& error) {
        return error.what();
    }

    return "";
}

// What a reader says of the setting given as value, read as a whole number
// from least to most.
string whole_refusal(const string& value, uintmax_t least, uintmax_t most) {
    return refusal([&value, least, most] {
        (void)reader_of(value).optional_whole_number("node.setting", least, most);
    });
}

// What a reader says of the setting given as value, read as seconds.
string seconds_refusal(const string& value, Zero zero = Zero::Refused) {
    return refusal([&value, zero] {
        (void)reader_of(value).seconds("node.setting", milliseconds(1), zero);
    });
}

} // namespace

TEST(SettingsReaderTest, SettingsNotGivenAreTheirFallbacks) {
    constexpr size_t number = 7;
    constexpr milliseconds duration(1500);
    const vector<string> listed{"a", "b"};
    SettingsReader reader{SettingsFile()};

    EXPECT_FALSE(reader.has("node.setting"));
    EXPECT_EQ(reader.text("node.setting", "fallback"), "fallback");
    EXPECT_EQ(reader.list("node.setting", listed), listed);
    EXPECT_EQ(reader.whole_number("node.setting", number, 0), number);
    EXPECT_EQ(reader.optional_whole_number("node.setting", 0), nullopt);
    EXPECT_EQ(reader.seconds("node.setting", duration), duration);
}

TEST(SettingsReaderTest, ReadsText) {
    auto reader = reader_of("some text");

    EXPECT_TRUE(reader.has("node.setting"));
    EXPECT_EQ(reader.text("node.setting", "fallback"), "some text");
    EXPECT_EQ(reader_of("''").text("node.setting", "fallback"), "");
}

TEST(SettingsReaderTest, ReadsLists) {
    const vector<string> listed{"a", "b"};

    EXPECT_EQ(reader_of("[a, b]").list("node.setting", {"c"}), listed);
    EXPECT_EQ(reader_of("[]").list("node.setting", {"c"}), vector<string>());
}

TEST(SettingsReaderTest, ValueAndListAreToldApart) {
    EXPECT_EQ(refusal([] { (void)reader_of("[a, b]").text("node.setting", ""); }),
              "node.setting: must be one value, not a list");
    EXPECT_EQ(refusal([] { (void)reader_of("a").list("node.setting", {}); }),
              "node.setting: must be a list, not one value");
    EXPECT_EQ(whole_refusal("[1, 2]", 0, 2), "node.setting: must be one value, not a list");
    EXPECT_EQ(seconds_refusal("[1, 2]"), "node.setting: must be one value, not a list");
}

TEST(SettingsReaderTest, ReadsWholeNumbersFromLeastToMost) {
    constexpr size_t least = 5;
    constexpr size_t most = 10;
    constexpr size_t fallback = 7;

    EXPECT_EQ(reader_of("5").whole_number("node.setting", fallback, least, most), 5U);
    EXPECT_EQ(reader_of("10").whole_number("node.setting", fallback, least, most), 10U);
    EXPECT_EQ(reader_of("10").optional_whole_number("node.setting", least, most), 10U);
    EXPECT_EQ(reader_of("18446744073709551615").optional_whole_number("node.setting", 0),
              numeric_limits<uint64_t>::max());
}

// Each says what may be given, and what was.
TEST(SettingsReaderTest, RefusesWhatIsNotAWholeNumberInRange) {
    constexpr uintmax_t least = 5;
    constexpr uintmax_t most = 10;

    for (const auto* const value :
         {"4", "11", "-1", "+5", "5.0", "0x5", "x", "", " 5", "99999999999999999999999"}) {
        EXPECT_EQ(whole_refusal("'" + string(value) + "'", least, most),
                  "node.setting: must be a whole number from 5 to 10, not '" + string(value)
                      + "'");
    }
}

// Unless told of a lower one, the most is what the number's type holds.
TEST(SettingsReaderTest, WholeNumbersFitTheirType) {
    constexpr uint16_t fallback = 1;

    EXPECT_EQ(reader_of("65535").whole_number("node.setting", fallback, 0), 65535);
    EXPECT_EQ(refusal([] { (void)reader_of("65536").whole_number("node.setting", fallback, 0); }),
              "node.setting: must be a whole number from 0 to 65535, not '65536'");
}

TEST(SettingsReaderTest, ReadsSecondsToTheMillisecond) {
    constexpr milliseconds fallback(1);

    EXPECT_EQ(reader_of("2").seconds("node.setting", fallback), milliseconds(2000));
    EXPECT_EQ(reader_of("0.25").seconds("node.setting", fallback), milliseconds(250));
    EXPECT_EQ(reader_of("1000000000").seconds("node.setting", fallback),
              seconds(SettingsReader::max_seconds));
    EXPECT_EQ(reader_of("0").seconds("node.setting", fallback, Zero::Allowed),
              milliseconds::zero());
}

TEST(SettingsReaderTest, RefusesWhatIsNotANumberOfSeconds) {
    for (const auto* const value : {"0", "-1", "x", "", "1s", ".nan", "inf", "1000000001"}) {
        EXPECT_EQ(seconds_refusal("'" + string(value) + "'"),
                  "node.setting: must be a number of seconds, more than 0, not '" + string(value)
                      + "'");
    }

    EXPECT_NE(seconds_refusal("-1", Zero::Allowed), "");
    EXPECT_EQ(seconds_refusal("0.0001"),
              "node.setting: must be at least 0.001 seconds, not '0.0001'");
}

TEST(SettingsReaderTest, ReadsFractions) {
    constexpr double fallback = 0.5;

    EXPECT_EQ(reader_of("0").fraction("node.setting", fallback), 0.0);
    EXPECT_EQ(reader_of("0.25").fraction("node.setting", fallback), 0.25);
    EXPECT_EQ(reader_of("1").fraction("node.setting", fallback), 1.0);
    EXPECT_EQ(reader_of("1").fraction("node.other", fallback), fallback);
}

TEST(SettingsReaderTest, RefusesWhatIsNotAFraction) {
    for (const auto* const value : {"-0.1", "1.1", "x", "", "1%", ".nan", "inf"}) {
        EXPECT_EQ(refusal([value] {
            (void)reader_of("'" + string(value) + "'").fraction("node.setting", 1.0);
        }),
                  "node.setting: must be a number from 0 to 1, not '" + string(value) + "'");
    }
}

// A setting is used once it is asked for, by whichever reader, and whether or
// not the file gives it.
TEST(SettingsReaderTest, RecordsWhatItIsAskedFor) {
    SettingsReader reader(SettingsFile::parse("node:\n"
                                              "  duration: 1\n"
                                              "  listed: [a]\n"
                                              "  looked_for: a\n"
                                              "  mistyped: a\n"
                                              "  number: 1\n"
                                              "  text: a\n"
                                              "  whole: 1\n"));
    const vector<string> given{
        "node.duration",
        "node.listed",
        "node.looked_for",
        "node.mistyped",
        "node.number",
        "node.text",
        "node.whole",
    };

    for (const auto& name : given) {
        EXPECT_FALSE(reader.is_used(name)) << name;
    }

    (void)reader.seconds("node.duration", milliseconds(1));
    (void)reader.list("node.listed", {});
    (void)reader.has("node.looked_for");
    (void)reader.optional_whole_number("node.number", 0);
    (void)reader.text("node.text", "");
    (void)reader.whole_number("node.whole", 1, 0);
    (void)reader.text("node.not_given", "");

    EXPECT_EQ(reader.names(), given);

    for (const auto& name : given) {
        EXPECT_EQ(reader.is_used(name), "node.mistyped" != name) << name;
    }

    EXPECT_TRUE(reader.is_used("node.not_given"));
}

// As the log shows it, which is not to use it.
TEST(SettingsReaderTest, ShowsSettingsAsGiven) {
    const auto listed = reader_of("[a, '*.b']");

    EXPECT_EQ(listed.given_text("node.setting"), "[a, *.b]");
    EXPECT_FALSE(listed.is_used("node.setting"));
    EXPECT_EQ(reader_of("5.0").given_text("node.setting"), "5.0");
    EXPECT_EQ(reader_of("[]").given_text("node.setting"), "[]");
}
