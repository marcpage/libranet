#include <gtest/gtest.h>
#include <stdexcept>
#include <vector>

#include "peer/Runs.hpp"

using peer::Runs;
using std::invalid_argument;
using std::vector;

namespace {

using Items = vector<int>;
using Lists = vector<Items>;

} // namespace

TEST(RunsTest, ItemsAreInTheirOrderWithWhatIsLeftLast) {
    EXPECT_EQ(Runs::of(Items{5, 4, 3, 2, 1}, 2), (Lists{{5, 4}, {3, 2}, {1}}));
}

TEST(RunsTest, ItemsThatFillEachRunLeaveNoneEmpty) {
    EXPECT_EQ(Runs::of(Items{1, 2, 3, 4}, 2), (Lists{{1, 2}, {3, 4}}));
}

TEST(RunsTest, FewerItemsThanARunAreOneRun) {
    EXPECT_EQ(Runs::of(Items{1, 2}, 8), (Lists{{1, 2}}));
}

TEST(RunsTest, NoItemsAreNoRuns) {
    EXPECT_TRUE(Runs::of(Items{}, 2).empty());
}

TEST(RunsTest, RunLengthOfZeroIsRefused) {
    EXPECT_THROW((void)Runs::of(Items{1}, 0), invalid_argument);
}
