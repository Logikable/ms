#include "src/frontend/screens/boss/boss_clear_panel.h"

#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "ftxui/dom/elements.hpp"
#include "ftxui/dom/node.hpp"
#include "ftxui/screen/screen.hpp"
#include "src/character/matrix/sol_erda.h"
#include "src/combat/boss/boss_run.h"
#include "src/frontend/testing/screen_text.h"
#include "src/frontend/widgets/text/colors.h"

namespace ms {
namespace {

ftxui::Screen RenderCard(const BossReward& reward, bool show_honor = true,
                         double seconds = 167.0) {
  ftxui::Element card = BossClearPanel("Normal Zakum", seconds, reward,
                                       ftxui::text("[ Continue ]"), show_honor);
  ftxui::Screen screen = ftxui::Screen::Create(ftxui::Dimension::Fit(card));
  ftxui::Render(screen, card);
  return screen;
}

// The row containing `needle`, or -1 if the card doesn't show it.
int RowOf(const ftxui::Screen& screen, const std::string& needle) {
  std::vector<std::string> rows = ScreenRows(screen);
  for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
    if (rows[i].find(needle) != std::string::npos) {
      return i;
    }
  }
  return -1;
}

bool AnyRowHas(const ftxui::Screen& screen, const std::string& needle) {
  return RowOf(screen, needle) >= 0;
}

BossReward FullReward() {
  BossReward reward;
  reward.meso = 3062500;
  reward.exp = 4611597;
  reward.honor = 150;
  reward.items.push_back({"Condensed Power Crystal", 1, /*prize=*/true, 1.0});
  reward.items.push_back({"Zakum's Soul Shard", 3, /*prize=*/false, 1.0});
  return reward;
}

TEST(BossClearPanelTest, NamesTheFightThePurseTheExpTheHonorAndEveryDrop) {
  ftxui::Screen screen = RenderCard(FullReward());
  EXPECT_TRUE(AnyRowHas(screen, "Normal Zakum in 2:47"));
  EXPECT_TRUE(AnyRowHas(screen, "3,062,500 meso"));
  EXPECT_TRUE(AnyRowHas(screen, "4,611,597 EXP"));
  EXPECT_TRUE(AnyRowHas(screen, "150 Honor"));
  EXPECT_TRUE(AnyRowHas(screen, "Condensed Power Crystal"));
  EXPECT_TRUE(AnyRowHas(screen, "[ Continue ]"));
}

// Sol Erda Energy sits with the meso and EXP, in the VI page's hundredths.
TEST(BossClearPanelTest, ShowsTheSolErdaTheClearPaid) {
  BossReward reward = FullReward();
  EXPECT_FALSE(AnyRowHas(RenderCard(reward), "Sol Erda"));
  reward.sol_erda_energy = 50 * (kEnergyPerSolErda / 100);
  ftxui::Screen screen = RenderCard(reward);
  EXPECT_TRUE(AnyRowHas(screen, "0.50 Sol Erda"));
  EXPECT_LT(RowOf(screen, "EXP"), RowOf(screen, "Sol Erda"));
  EXPECT_LT(RowOf(screen, "Sol Erda"), RowOf(screen, "Honor"));
}

// A single item is shown without a count. A count appears only when there is
// more than one.
TEST(BossClearPanelTest, OnlyMoreThanOneCarriesACount) {
  ftxui::Screen screen = RenderCard(FullReward());
  EXPECT_TRUE(AnyRowHas(screen, "3x Zakum's Soul Shard"));
  EXPECT_FALSE(AnyRowHas(screen, "1x Condensed Power Crystal"));
}

// The clear pays honor at any level, but a player who can't spend it yet isn't
// told about the currency.
TEST(BossClearPanelTest, TheHonorWaitsForInnerAbility) {
  ftxui::Screen screen = RenderCard(FullReward(), /*show_honor=*/false);
  EXPECT_FALSE(AnyRowHas(screen, "Honor"));
  EXPECT_TRUE(AnyRowHas(screen, "3,062,500 meso"));
}

// The prizes sit below the meso, EXP, honor and shard, separated by a rule.
TEST(BossClearPanelTest, ARuleDividesWhatWasPaidFromTheGear) {
  ftxui::Screen screen = RenderCard(FullReward());
  int shard = RowOf(screen, "Zakum's Soul Shard");
  int gear = RowOf(screen, "Condensed Power Crystal");
  ASSERT_GT(shard, 0);
  ASSERT_EQ(gear, shard + 2);
  std::vector<std::string> rows = ScreenRows(screen);
  EXPECT_NE(rows[shard + 1].find("\u2500"), std::string::npos);
}

// A skill a first clear opened goes last, under a rule of its own.
TEST(BossClearPanelTest, ASkillTheClearOpenedIsRuledOffLast) {
  BossReward reward = FullReward();
  reward.skills.push_back("True Arachnid Reflection");
  ftxui::Screen screen = RenderCard(reward);
  int gear = RowOf(screen, "Condensed Power Crystal");
  int skill = RowOf(screen, "New Skill: True Arachnid Reflection");
  ASSERT_GT(gear, 0);
  ASSERT_EQ(skill, gear + 2);
  EXPECT_NE(ScreenRows(screen)[gear + 1].find("\u2500"), std::string::npos);
}

// A first solo clear, the one that pays Noblesse SP, is announced above every
// reward under a rule of its own; the SP itself isn't named.
TEST(BossClearPanelTest, AFirstClearHeadsTheRewards) {
  BossReward reward = FullReward();
  reward.noblesse_sp = 2;
  ftxui::Screen screen = RenderCard(reward);
  const int title = RowOf(screen, "Normal Zakum");
  const int first = RowOf(screen, "First Clear!");
  ASSERT_EQ(first, title + 2);
  EXPECT_NE(ScreenRows(screen)[first + 1].find("\u2500"), std::string::npos);
  EXPECT_EQ(RowOf(screen, "meso"), first + 2);
  EXPECT_EQ(ColorOf(screen, "First Clear!"), kYellow);
  EXPECT_FALSE(AnyRowHas(screen, "Noblesse SP"));
  EXPECT_FALSE(AnyRowHas(RenderCard(FullReward()), "First Clear!"));
}

// A first clear that paid nothing else isn't followed by a second rule.
TEST(BossClearPanelTest, AFirstClearAloneHasOneRuleUnderIt) {
  BossReward reward;
  reward.noblesse_sp = 1;
  ftxui::Screen screen = RenderCard(reward);
  EXPECT_EQ(RowOf(screen, "Continue"), RowOf(screen, "First Clear!") + 2);
}

// With only gear, there is nothing to separate from, so no rule is drawn above
// the single line.
TEST(BossClearPanelTest, GearAloneIsNotRuledOffFromNothing) {
  BossReward reward;
  reward.items.push_back({"Condensed Power Crystal", 1, /*prize=*/true, 1.0});
  ftxui::Screen screen = RenderCard(reward);
  // Directly under the card's own rule, with no extra rule above it.
  EXPECT_EQ(RowOf(screen, "Condensed Power Crystal"),
            RowOf(screen, "Normal Zakum") + 2);
}

// The rarest item a clear paid is the one the player is looking for, so it
// comes first in its group. This is the reverse of the Fight panel, which lists
// what might drop rather than what did.
TEST(BossClearPanelTest, TheRarestPrizeLeadsTheGroup) {
  BossReward reward;
  reward.meso = 3062500;
  reward.items.push_back({"Common Ring", 1, /*prize=*/true, 0.5});
  reward.items.push_back({"Rare Earring", 1, /*prize=*/true, 0.05});
  reward.items.push_back({"Middling Belt", 1, /*prize=*/true, 0.2});
  ftxui::Screen screen = RenderCard(reward);

  EXPECT_LT(RowOf(screen, "Rare Earring"), RowOf(screen, "Middling Belt"));
  EXPECT_LT(RowOf(screen, "Middling Belt"), RowOf(screen, "Common Ring"));
}

// A token buys a piece of gear, so it counts as a prize: below the rule and
// sorted with them.
TEST(BossClearPanelTest, ATokenStandsWithTheGear) {
  BossReward reward;
  reward.meso = 10300000;
  reward.items.push_back({"Cygnus's Soul Shard", 1, /*prize=*/false, 1.0});
  reward.items.push_back({"Cygnus Shoulder Token", 1, /*prize=*/true, 1.0});
  ftxui::Screen screen = RenderCard(reward);

  int shard = RowOf(screen, "Cygnus's Soul Shard");
  int token = RowOf(screen, "Cygnus Shoulder Token");
  ASSERT_EQ(token, shard + 2);
  EXPECT_NE(ScreenRows(screen)[shard + 1].find("\u2500"), std::string::npos);
}

// A clear that paid nothing, like a Practice run, has no rewards section: one
// rule between the title and the prompt.
TEST(BossClearPanelTest, AClearThatPaidNothingHasNoRewardsSection) {
  ftxui::Screen screen = RenderCard(BossReward());
  int title = RowOf(screen, "Normal Zakum in");
  ASSERT_EQ(RowOf(screen, "[ Continue ]"), title + 2);
  EXPECT_NE(ScreenRows(screen)[title + 1].find("\u2500"), std::string::npos);
  EXPECT_FALSE(AnyRowHas(screen, "no rewards"));
  EXPECT_FALSE(AnyRowHas(screen, "meso"));
  EXPECT_FALSE(AnyRowHas(screen, "EXP"));
}

// The card is as wide as its longest drop name, which is the row that would
// touch the border.
TEST(BossClearPanelTest, TheRewardsKeepOffTheRightBorder) {
  EXPECT_TRUE(RowsTouchingTheRightBorder(
                  BossClearPanel("Normal Zakum", 167.0, FullReward(),
                                 ftxui::text("[ Continue ]"), true))
                  .empty());
}
}  // namespace
}  // namespace ms
