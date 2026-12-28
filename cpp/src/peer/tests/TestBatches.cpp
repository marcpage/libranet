#include <gtest/gtest.h>
#include <stdexcept>
#include <vector>

#include "peer/Batches.hpp"

using peer::Batches;
using std::invalid_argument;
using std::vector;

namespace {

using Items = vector<int>;
using Lists = vector<Items>;

} // namespace

TEST(BatchesTest, ItemsAreInTheirOrderWithWhatIsLeftLast) {
    EXPECT_EQ(Batches::of(Items{5, 4, 3, 2, 1}, 2), (Lists{{5, 4}, {3, 2}, {1}}));
}

TEST(BatchesTest, ItemsThatFillEachRunLeaveNoneEmpty) {
    EXPECT_EQ(Batches::of(Items{1, 2, 3, 4}, 2), (Lists{{1, 2}, {3, 4}}));
}

TEST(BatchesTest, FewerItemsThanARunAreOneRun) {
    EXPECT_EQ(Batches::of(Items{1, 2}, 8), (Lists{{1, 2}}));
}

TEST(BatchesTest, NoItemsAreNoRuns) {
    EXPECT_TRUE(Batches::of(Items{}, 2).empty());
}

TEST(BatchesTest, RunLengthOfZeroIsRefused) {
    EXPECT_THROW((void)Batches::of(Items{1}, 0), invalid_argument);
}
