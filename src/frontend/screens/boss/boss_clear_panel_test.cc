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
