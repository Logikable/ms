#include "src/character/matrix/hexa_stat.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <random>

#include "src/character/matrix/hyper_stats.h"
#include "src/character/matrix/sol_erda.h"
#include "src/protos/character.pb.h"

namespace ms {
namespace {

HexaStatNode Node(HexaStat primary, int primary_level, HexaStat first,
                  int first_level, HexaStat second, int second_level) {
  HexaStatNode node;
  node.set_primary(primary);
  node.set_primary_level(primary_level);
  node.set_first(first);
  node.set_first_level(first_level);
  node.set_second(second);
  node.set_second_level(second_level);
  return node;
}

TEST(HexaStatTest, ANodeHasThreeStatsAndTwentyLevels) {
  EXPECT_TRUE(HexaStatNodeValid(Node(
      HEXA_STAT_BOSS_DAMAGE, 10, HEXA_STAT_ATTACK, 5, HEXA_STAT_DAMAGE, 5)));
  EXPECT_FALSE(HexaStatNodeValid(Node(
      HEXA_STAT_BOSS_DAMAGE, 10, HEXA_STAT_ATTACK, 10, HEXA_STAT_DAMAGE, 1)));
  EXPECT_FALSE(HexaStatNodeValid(Node(
      HEXA_STAT_BOSS_DAMAGE, 11, HEXA_STAT_ATTACK, 0, HEXA_STAT_DAMAGE, 0)));
  EXPECT_FALSE(
      HexaStatNodeValid(Node(HEXA_STAT_BOSS_DAMAGE, 5, HEXA_STAT_BOSS_DAMAGE, 5,
                             HEXA_STAT_DAMAGE, 5)));
}

TEST(HexaStatTest, NodesKeepTheirRulesAcrossEachOther) {
  HexaStats stats;
  *stats.add_nodes() =
      Node(HEXA_STAT_BOSS_DAMAGE, 10, HEXA_STAT_ATTACK, 5, HEXA_STAT_DAMAGE, 5);
  *stats.add_nodes() =
      Node(HEXA_STAT_CRIT_DAMAGE, 10, HEXA_STAT_ATTACK, 5, HEXA_STAT_DAMAGE, 5);
  EXPECT_TRUE(HexaStatsAllowed(stats));
  *stats.add_nodes() = Node(HEXA_STAT_IGNORE_DEFENSE, 10, HEXA_STAT_ATTACK, 5,
                            HEXA_STAT_MAIN_STAT, 5);
  EXPECT_FALSE(HexaStatsAllowed(stats)) << "attack a third time";
  stats.mutable_nodes(2)->set_first(HEXA_STAT_BOSS_DAMAGE);
  EXPECT_TRUE(HexaStatsAllowed(stats));
  stats.mutable_nodes(2)->set_primary(HEXA_STAT_CRIT_DAMAGE);
  EXPECT_FALSE(HexaStatsAllowed(stats)) << "a primary twice";
}

// A node counts only once its level opens it.
TEST(HexaStatTest, ANodeCountsFromItsLevel) {
  HexaStats stats;
  *stats.add_nodes() = Node(HEXA_STAT_BOSS_DAMAGE, 10, HEXA_STAT_ATTACK, 10,
                            HEXA_STAT_DAMAGE, 0);
  *stats.add_nodes() = Node(HEXA_STAT_MAIN_STAT, 10, HEXA_STAT_IGNORE_DEFENSE,
                            5, HEXA_STAT_CRIT_DAMAGE, 5);
  EXPECT_DOUBLE_EQ(HexaStatTotalsFor(stats, 259).boss_pct, 0.0);
  const HexaStatTotals first = HexaStatTotalsFor(stats, 264);
  EXPECT_DOUBLE_EQ(first.boss_pct, 0.20);
  EXPECT_EQ(first.attack, 50);
  EXPECT_EQ(first.main_stat, 0);
  const HexaStatTotals both = HexaStatTotalsFor(stats, 300);
  EXPECT_EQ(both.main_stat, 2000);
  EXPECT_NEAR(both.ied, 0.05, 1e-12);
  EXPECT_DOUBLE_EQ(both.crit_dmg, 0.0175);
}

// The community's exact figures for one node rolled to 20 with no reset:
// about 323 Fragments, and a primary at 5.24 on average.
TEST(HexaStatTest, TwentyRollsCostWhatGmsPlayersMeasured) {
  std::mt19937 rng(11);
  constexpr int kNodes = 20000;
  double primary = 0.0;
  double fragments = 0.0;
  for (int i = 0; i < kNodes; ++i) {
    HexaStatNode node = Node(HEXA_STAT_BOSS_DAMAGE, 0, HEXA_STAT_ATTACK, 0,
                             HEXA_STAT_DAMAGE, 0);
    while (HexaStatEnhancePrice(node) > 0) {
      fragments += HexaStatEnhancePrice(node);
      ASSERT_TRUE(RollHexaStatLevel(node, rng));
      ASSERT_TRUE(HexaStatNodeValid(node));
    }
    EXPECT_EQ(HexaStatNodeLevels(node), kHexaStatNodeLevels);
    EXPECT_FALSE(RollHexaStatLevel(node, rng));
    primary += node.primary_level();
  }
  EXPECT_NEAR(primary / kNodes, 5.24, 0.05);
  EXPECT_NEAR(fragments / kNodes, 323.0, 3.0);
}

// With one additional stat at 10, every level the primary misses goes to the
// other; with the primary at 10, every level goes to an additional stat.
TEST(HexaStatTest, AFullStatPassesItsLevelsOn) {
  std::mt19937 rng(3);
  HexaStatNode node =
      Node(HEXA_STAT_BOSS_DAMAGE, 0, HEXA_STAT_ATTACK, 10, HEXA_STAT_DAMAGE, 0);
  for (int i = 0; i < 10; ++i) {
    ASSERT_TRUE(RollHexaStatLevel(node, rng));
  }
  EXPECT_EQ(node.first_level(), 10);
  EXPECT_EQ(node.primary_level() + node.second_level(), 10);

  HexaStatNode maxed =
      Node(HEXA_STAT_BOSS_DAMAGE, 10, HEXA_STAT_ATTACK, 0, HEXA_STAT_DAMAGE, 0);
  for (int i = 0; i < 10; ++i) {
    ASSERT_TRUE(RollHexaStatLevel(maxed, rng));
  }
  EXPECT_EQ(maxed.primary_level(), 10);
}

TEST(HexaStatTest, EachNodeOpensAtItsLevelOnceTheOneBeforeIsFull) {
  HexaStats stats;
  EXPECT_FALSE(HexaStatNextNodeOpens(stats, 300, kFifthJobStage));
  EXPECT_FALSE(HexaStatNextNodeOpens(stats, 259, kSixthJobStage));
  EXPECT_TRUE(HexaStatNextNodeOpens(stats, 260, kSixthJobStage));
  *stats.add_nodes() =
      Node(HEXA_STAT_BOSS_DAMAGE, 5, HEXA_STAT_ATTACK, 5, HEXA_STAT_DAMAGE, 9);
  EXPECT_FALSE(HexaStatNextNodeOpens(stats, 300, kSixthJobStage))
      << "the first is one short of 20";
  stats.mutable_nodes(0)->set_second_level(10);
  EXPECT_FALSE(HexaStatNextNodeOpens(stats, 264, kSixthJobStage));
  EXPECT_TRUE(HexaStatNextNodeOpens(stats, 265, kSixthJobStage));
  *stats.add_nodes() = stats.nodes(0);
  *stats.add_nodes() = stats.nodes(0);
  EXPECT_FALSE(HexaStatNextNodeOpens(stats, 274, kSixthJobStage));
  EXPECT_TRUE(HexaStatNextNodeOpens(stats, 275, kSixthJobStage));
  *stats.add_nodes() = stats.nodes(0);
  EXPECT_FALSE(HexaStatNextNodeOpens(stats, 300, kSixthJobStage)) << "all four";
}

TEST(HexaStatTest, TheTabListsTheNodesOpenedAndTheNextOneThatMayOpen) {
  HexaStats stats;
  EXPECT_EQ(HexaStatNodesListed(stats, 259, kSixthJobStage), 0);
  EXPECT_EQ(HexaStatNodesListed(stats, 260, kSixthJobStage), 1);
  *stats.add_nodes() =
      Node(HEXA_STAT_BOSS_DAMAGE, 5, HEXA_STAT_ATTACK, 5, HEXA_STAT_DAMAGE, 9);
  EXPECT_EQ(HexaStatNodesListed(stats, 300, kSixthJobStage), 1)
      << "the second waits for the first to be full";
  stats.mutable_nodes(0)->set_second_level(10);
  EXPECT_EQ(HexaStatNodesListed(stats, 264, kSixthJobStage), 1);
  EXPECT_EQ(HexaStatNodesListed(stats, 265, kSixthJobStage), 2);
}

TEST(HexaStatTest, APickKeepsGmsRulesAcrossTheDraftAndTheNodes) {
  HexaStats stats;
  *stats.add_nodes() =
      Node(HEXA_STAT_BOSS_DAMAGE, 10, HEXA_STAT_ATTACK, 5, HEXA_STAT_DAMAGE, 5);
  *stats.add_nodes() = Node(HEXA_STAT_CRIT_DAMAGE, 10, HEXA_STAT_ATTACK, 5,
                            HEXA_STAT_MAIN_STAT, 5);
  HexaStatNode draft;
  EXPECT_FALSE(HexaStatPickAllowed(stats, draft, HexaStatSlot::kPrimary,
                                   HEXA_STAT_BOSS_DAMAGE))
      << "already a primary";
  EXPECT_TRUE(HexaStatPickAllowed(stats, draft, HexaStatSlot::kFirst,
                                  HEXA_STAT_BOSS_DAMAGE))
      << "an additional may repeat a primary";
  EXPECT_FALSE(
      HexaStatPickAllowed(stats, draft, HexaStatSlot::kFirst, HEXA_STAT_ATTACK))
      << "already an additional twice";
  EXPECT_TRUE(HexaStatPickAllowed(stats, draft, HexaStatSlot::kPrimary,
                                  HEXA_STAT_ATTACK))
      << "the cap is on additionals only";
  EXPECT_TRUE(HexaStatPickAllowed(stats, draft, HexaStatSlot::kSecond,
                                  HEXA_STAT_DAMAGE));

  draft.set_primary(HEXA_STAT_IGNORE_DEFENSE);
  EXPECT_FALSE(HexaStatPickAllowed(stats, draft, HexaStatSlot::kSecond,
                                   HEXA_STAT_IGNORE_DEFENSE))
      << "taken by the draft's own primary";
  EXPECT_TRUE(HexaStatPickAllowed(stats, draft, HexaStatSlot::kPrimary,
                                  HEXA_STAT_IGNORE_DEFENSE))
      << "a place doesn't block itself";
  draft.set_first(HEXA_STAT_DAMAGE);
  EXPECT_FALSE(HexaStatPickAllowed(stats, draft, HexaStatSlot::kPrimary,
                                   HEXA_STAT_DAMAGE));
  EXPECT_FALSE(HexaStatPickAllowed(stats, draft, HexaStatSlot::kSecond,
                                   HEXA_STAT_UNSPECIFIED));
}

// The odds the Inspect card shows are the ones the roll draws with.
TEST(HexaStatTest, TheChancesAreWhatTheRollDraws) {
  for (const HexaStatNode& start :
       {Node(HEXA_STAT_BOSS_DAMAGE, 0, HEXA_STAT_ATTACK, 0, HEXA_STAT_DAMAGE,
             0),
        Node(HEXA_STAT_BOSS_DAMAGE, 7, HEXA_STAT_ATTACK, 10, HEXA_STAT_DAMAGE,
             1),
        Node(HEXA_STAT_BOSS_DAMAGE, 10, HEXA_STAT_ATTACK, 4, HEXA_STAT_DAMAGE,
             3)}) {
    const HexaStatChances chances = HexaStatLevelChances(start);
    EXPECT_NEAR(chances.primary + chances.first + chances.second, 1.0, 1e-9);
    std::mt19937 rng(5);
    constexpr int kRolls = 40000;
    int primary = 0;
    int first = 0;
    for (int i = 0; i < kRolls; ++i) {
      HexaStatNode node = start;
      ASSERT_TRUE(RollHexaStatLevel(node, rng));
      primary += node.primary_level() - start.primary_level();
      first += node.first_level() - start.first_level();
    }
    EXPECT_NEAR(static_cast<double>(primary) / kRolls, chances.primary, 0.01);
    EXPECT_NEAR(static_cast<double>(first) / kRolls, chances.first, 0.01);
  }
}

TEST(HexaStatTest, AFullNodeHasNoChances) {
  const HexaStatChances chances = HexaStatLevelChances(Node(
      HEXA_STAT_BOSS_DAMAGE, 10, HEXA_STAT_ATTACK, 5, HEXA_STAT_DAMAGE, 5));
  EXPECT_EQ(chances.primary, 0.0);
  EXPECT_EQ(chances.first, 0.0);
  EXPECT_EQ(chances.second, 0.0);
}

}  // namespace
}  // namespace ms
