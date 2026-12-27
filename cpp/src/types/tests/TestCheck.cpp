#include <chrono>
#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

#include <gtest/gtest.h>

#include "types/Check.hpp"

namespace {

using std::function;
using std::invalid_argument;
using std::make_shared;
using std::make_unique;
using std::nullopt;
using std::optional;
using std::shared_ptr;
using std::size_t;
using std::string;
using std::chrono_literals::operator""ms;
using types::Check;

// Why check refuses what it checks: nothing when it takes it.
template<typename Checking>
optional<string> refusal(const Checking& check) {
    try {
        (void)check();
    } catch (const invalid_argument& error) {
        return error.what();
    }

    return nullopt;
}

TEST(CheckTest, PositiveGivesBackWhatIsMoreThanZero) {
    EXPECT_EQ(Check::positive(size_t{1}, "a.count"), 1);
    EXPECT_EQ(Check::positive(1ms, "a.time"), 1ms);
}

TEST(CheckTest, PositiveRefusesZeroAndLessNamingTheSetting) {
    EXPECT_EQ(refusal([] { return Check::positive(size_t{0}, "a.count"); }),
              "a.count must be more than zero: 0");
    EXPECT_EQ(refusal([] { return Check::positive(-1, "a.count"); }),
              "a.count must be more than zero: -1");
    EXPECT_EQ(refusal([] { return Check::positive(0ms, "a.time"); }),
              "a.time must be more than zero: 0 ms");
}

TEST(CheckTest, AtLeastGivesBackTheLeastAndMore) {
    EXPECT_EQ(Check::at_least(2, 2, "a.count"), 2);
    EXPECT_EQ(Check::at_least(3, 2, "a.count"), 3);
    EXPECT_EQ(Check::at_least(0ms, 0ms, "a.time"), 0ms);
}

TEST(CheckTest, AtLeastRefusesLessNamingTheSetting) {
    EXPECT_EQ(refusal([] { return Check::at_least(1, 2, "a.count"); }),
              "a.count must be at least 2: 1");
    EXPECT_EQ(refusal([] { return Check::at_least(-1ms, 0ms, "a.time"); }),
              "a.time must be at least 0 ms: -1 ms");
}

TEST(CheckTest, WithinGivesBackTheLeastAndTheMost) {
    EXPECT_EQ(Check::within(1, 1, 3, "a.count"), 1);
    EXPECT_EQ(Check::within(3, 1, 3, "a.count"), 3);
}

TEST(CheckTest, WithinRefusesLessAndMoreNamingTheSetting) {
    EXPECT_EQ(refusal([] { return Check::within(0, 1, 3, "a.count"); }),
              "a.count must be from 1 to 3: 0");
    EXPECT_EQ(refusal([] { return Check::within(4, 1, 3, "a.count"); }),
              "a.count must be from 1 to 3: 4");
}

TEST(CheckTest, PresentGivesBackWhatItIsGiven) {
    const auto shared = make_shared<int>(1);
    auto unique = make_unique<int>(2);
    const auto* const held = unique.get();

    EXPECT_EQ(Check::present(shared, "A test's number"), shared);
    EXPECT_EQ(Check::present(std::move(unique), "A test's number").get(), held);
    EXPECT_EQ(Check::present(function<int()>([] { return 3; }), "A test's function")(), 3);
}

TEST(CheckTest, PresentRefusesNoneSayingWhatIsMissing) {
    EXPECT_EQ(refusal([] { return Check::present(shared_ptr<int>(), "A test's number"); }),
              "A test's number must be given");
    EXPECT_EQ(refusal([] { return Check::present(function<int()>(), "A test's function"); }),
              "A test's function must be given");
}

} // namespace
