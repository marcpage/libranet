#include <gtest/gtest.h>
#include <stdexcept>
#include <vector>

#include "peer/Runs.hpp"

using peer::runs_of;

namespace {

using Items = std::vector<int>;
using Runs = std::vector<Items>;

} // namespace

TEST(RunsTest, ItemsAreInTheirOrderWithWhatIsLeftLast) {
    EXPECT_EQ(runs_of(Items{5, 4, 3, 2, 1}, 2), (Runs{{5, 4}, {3, 2}, {1}}));
}

TEST(RunsTest, ItemsThatFillEachRunLeaveNoneEmpty) {
    EXPECT_EQ(runs_of(Items{1, 2, 3, 4}, 2), (Runs{{1, 2}, {3, 4}}));
}

TEST(RunsTest, FewerItemsThanARunAreOneRun) {
    EXPECT_EQ(runs_of(Items{1, 2}, 8), (Runs{{1, 2}}));
}

TEST(RunsTest, NoItemsAreNoRuns) {
    EXPECT_TRUE(runs_of(Items{}, 2).empty());
}

TEST(RunsTest, RunLengthOfZeroIsRefused) {
    EXPECT_THROW((void)runs_of(Items{1}, 0), std::invalid_argument);
}
