#include "src/item/upgrade/exceptional.h"

#include <gtest/gtest.h>

#include "src/protos/equip.pb.h"

namespace ms {
namespace {

// The first stage is sure and free; after it a second hammer doubles both the
// chance and the price, so the hammers and meso a success costs don't change.
TEST(ExceptionalTest, TheTableFollowsGms) {
  ASSERT_TRUE(ExceptionalTryAt(0, 1).has_value());
  EXPECT_DOUBLE_EQ(ExceptionalTryAt(0, 1)->chance, 1.0);
  EXPECT_EQ(ExceptionalTryAt(0, 1)->meso, 0);
  EXPECT_FALSE(ExceptionalTryAt(0, 2).has_value());
  EXPECT_DOUBLE_EQ(ExceptionalTryAt(1, 1)->chance, 0.5);
  EXPECT_EQ(ExceptionalTryAt(1, 2)->meso, 5'000'000'000);
  EXPECT_DOUBLE_EQ(ExceptionalTryAt(2, 2)->chance, 0.5);
  EXPECT_EQ(ExceptionalTryAt(2, 1)->meso, 5'000'000'000);
  EXPECT_FALSE(ExceptionalTryAt(1, 3).has_value());
  EXPECT_FALSE(ExceptionalTryAt(3, 1).has_value());
}

TEST(ExceptionalTest, EachStageAddsItsStats) {
  ExceptionalEnhancement rule;
  rule.mutable_per_stage()->set_str(20);
  rule.mutable_per_stage()->set_attack(15);
  EXPECT_EQ(ExceptionalStats(rule, 0).str(), 0);
  EXPECT_EQ(ExceptionalStats(rule, 3).str(), 60);
  EXPECT_EQ(ExceptionalStats(rule, 3).attack(), 45);
}

}  // namespace
}  // namespace ms
