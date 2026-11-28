#include "src/frontend/cards/offline_card.h"

#include <gtest/gtest.h>

#include <cstddef>
#include <string>

#include "ftxui/dom/elements.hpp"
#include "src/combat/offline.h"
#include "src/frontend/testing/panel_test_base.h"

namespace ms {
namespace {

// How many dividers the card draws below the row containing `needle`.
int RuledRowsAfter(const std::string& out, const std::string& needle) {
  std::size_t at = out.find(needle);
  if (at == std::string::npos) {
    return -1;
  }
  int rules = 0;
  std::size_t row = out.find('\n', at);
  while (row != std::string::npos) {
    std::size_t end = out.find('\n', row + 1);
    if (out.substr(row, end - row).find("\u2500") != std::string::npos) {
      ++rules;
    }
    row = end;
  }
  return rules;
}

class OfflineCardTest : public PanelTest {
 protected:
  // An hour of farming with something to show for it.
  OfflineReport Report() {
    OfflineReport report;
    report.farmed = true;
    report.absence = 3600.0;
    report.seconds = 3600.0;
    report.kills = 1234;
    report.start_level = 20;
    report.end_level = 22;
    report.rewards.exp = 45678;
    report.rewards.meso = 91011;
    report.rewards.items.push_back({"Green Snail Shell", 500, 0});
    report.map_name = "Snail Field";
    return report;
  }

  std::string Render(const OfflineReport& report, bool show_honor = true,
                     bool show_familiars = true) {
    return RenderElement(OfflineCard(report, ftxui::text("[Continue]"),
                                     show_honor, show_familiars));
  }
};

TEST_F(OfflineCardTest, ShowsWhatTheAbsencePaid) {
  std::string out = Render(Report());

  EXPECT_NE(out.find("Welcome Back"), std::string::npos);
  EXPECT_NE(out.find("Away for 1h 0m"), std::string::npos);
  EXPECT_NE(out.find("1,234 kills on Snail Field"), std::string::npos);
  EXPECT_NE(out.find("45,678 EXP"), std::string::npos);
  EXPECT_NE(out.find("Level 20 -> 22"), std::string::npos);
  EXPECT_NE(out.find("Green Snail Shell x500"), std::string::npos);
  EXPECT_NE(out.find("[Continue]"), std::string::npos);
}

// What the absence earned comes first (levels, EXP, meso, honor), and the loot
// is below a divider.
TEST_F(OfflineCardTest, ARuleDividesWhatWasEarnedFromTheLoot) {
  OfflineReport report = Report();
  report.rewards.honor = 250;

  std::string out = Render(report);

  std::size_t level = out.find("Level 20 -> 22");
  std::size_t exp = out.find("45,678 EXP");
  std::size_t meso = out.find("91,011");
  std::size_t honor = out.find("250 Honor");
  std::size_t loot = out.find("Green Snail Shell");
  ASSERT_NE(loot, std::string::npos);
  EXPECT_LT(level, exp);
  EXPECT_LT(exp, meso);
  EXPECT_LT(meso, honor);
  EXPECT_LT(honor, loot);
  EXPECT_NE(out.substr(honor, loot - honor).find("\u2500"), std::string::npos);
}

// An absence with no loot draws no divider below its numbers.
TEST_F(OfflineCardTest, NoLootDrawsNoRule) {
  OfflineReport bare = Report();
  bare.rewards.items.clear();

  EXPECT_EQ(RuledRowsAfter(Render(bare), "91,011") + 1,
            RuledRowsAfter(Render(Report()), "91,011"));
}

// Farming pays honor at any level, but a player who can't spend it yet isn't
// told about it.
TEST_F(OfflineCardTest, TheHonorWaitsForInnerAbility) {
  OfflineReport report = Report();
  report.rewards.honor = 250;

  std::string out = Render(report, /*show_honor=*/false);

  EXPECT_EQ(out.find("Honor"), std::string::npos);
  EXPECT_NE(out.find("45,678 EXP"), std::string::npos);
}

// Counted in items, not stacks, and what didn't fit in the bag is shown rather
// than silently missing from the total.
TEST_F(OfflineCardTest, SaysWhatAFullBagLost) {
  OfflineReport report = Report();
  report.rewards.items = {{"Green Snail Shell", 10000, 2500}};

  std::string out = Render(report);

  EXPECT_NE(out.find("Green Snail Shell x10,000"), std::string::npos);
  EXPECT_NE(out.find("(2,500 lost)"), std::string::npos);
}

// The header is the whole absence; the death line is how far into it farming
// lasted. Showing only the shorter one would tell the player they were away for
// less time than they were.
TEST_F(OfflineCardTest, SaysHowFarIntoTheAbsenceThePlayerFell) {
  OfflineReport report = Report();
  report.absence = 28800.0;
  report.seconds = 3600.0;
  report.died = true;

  std::string out = Render(report);

  EXPECT_NE(out.find("Away for 8h 0m"), std::string::npos);
  EXPECT_NE(out.find("Defeated after 1h 0m"), std::string::npos);
  EXPECT_NE(out.find("Maple Island"), std::string::npos);
}

// A player who logged off in town is told that, rather than shown an empty
// list.
TEST_F(OfflineCardTest, SaysWhenNothingWasFarmed) {
  OfflineReport report;
  report.absence = 3600.0;

  std::string out = Render(report);

  EXPECT_NE(out.find("not fighting anywhere"), std::string::npos);
  EXPECT_EQ(out.find("kills on"), std::string::npos);
}

// The fight, the growth and the currencies each sit under their own divider.
TEST_F(OfflineCardTest, GroupsTheFightTheGrowthAndTheCurrencies) {
  OfflineReport report = Report();
  report.rewards.familiar_exp = 1234;

  std::string out = Render(report);

  std::size_t kills = out.find("1,234 kills");
  std::size_t level = out.find("Level 20 -> 22");
  std::size_t exp = out.find("45,678 EXP");
  std::size_t familiar = out.find("1,234 Familiar EXP");
  std::size_t meso = out.find("91,011");
  ASSERT_NE(familiar, std::string::npos);
  EXPECT_LT(kills, level);
  EXPECT_LT(exp, familiar);
  EXPECT_LT(familiar, meso);
  EXPECT_NE(out.substr(kills, level - kills).find("\u2500"), std::string::npos);
  EXPECT_EQ(out.substr(level, familiar - level).find("\u2500"),
            std::string::npos);
  EXPECT_NE(out.substr(familiar, meso - familiar).find("\u2500"),
            std::string::npos);
}

// Familiar EXP banks at any level, but waits to be shown with the Familiar tab.
TEST_F(OfflineCardTest, TheFamiliarExpWaitsForFamiliars) {
  OfflineReport report = Report();
  report.rewards.familiar_exp = 1234;

  std::string out =
      Render(report, /*show_honor=*/true, /*show_familiars=*/false);

  EXPECT_EQ(out.find("Familiar"), std::string::npos);
  EXPECT_NE(out.find("45,678 EXP"), std::string::npos);
}

// Meso is what dropped, with the potions it paid for beside it.
TEST_F(OfflineCardTest, ShowsThePotionCostBesideTheMeso) {
  OfflineReport report = Report();
  report.rewards.consumable_cost = 2500;

  std::string out = Render(report);

  EXPECT_NE(out.find("91,011 (-2,500 potions)"), std::string::npos);
  EXPECT_EQ(Render(Report()).find("potions"), std::string::npos);
}

// Sol Erda and Fragments share a line, each half only when it earned any.
TEST_F(OfflineCardTest, ShowsTheSolErdaAndFragmentsOnOneLine) {
  OfflineReport report = Report();
  report.rewards.sol_erda_energy = 12'340;
  report.rewards.sol_erda_fragments = 56;

  std::string out = Render(report);

  std::size_t energy = out.find("12.34");
  ASSERT_NE(energy, std::string::npos);
  std::size_t fragments = out.find(" 56", energy);
  ASSERT_NE(fragments, std::string::npos);
  EXPECT_EQ(out.find('\n', energy), out.find('\n', fragments));
  EXPECT_NE(out.find("\U0001F506"), std::string::npos);
  EXPECT_NE(out.find("\U0001F539"), std::string::npos);
}

TEST_F(OfflineCardTest, ShowsOnlyTheHalfThatEarned) {
  OfflineReport energy_only = Report();
  energy_only.rewards.sol_erda_energy = 12'340;
  OfflineReport fragments_only = Report();
  fragments_only.rewards.sol_erda_fragments = 56;

  EXPECT_NE(Render(energy_only).find("12.34"), std::string::npos);
  EXPECT_EQ(Render(energy_only).find("\U0001F539"), std::string::npos);
  EXPECT_EQ(Render(fragments_only).find("\U0001F506"), std::string::npos);
  EXPECT_NE(Render(fragments_only).find(" 56"), std::string::npos);
  EXPECT_EQ(Render(Report()).find("\U0001F506"), std::string::npos);
  EXPECT_EQ(Render(Report()).find("\U0001F539"), std::string::npos);
}

TEST_F(OfflineCardTest, ReadsAnAbsenceInItsTwoLargestUnits) {
  EXPECT_EQ(FormatAbsence(38.0), "38s");
  EXPECT_EQ(FormatAbsence(2700.0), "45m");
  EXPECT_EQ(FormatAbsence(25920.0), "7h 12m");
  EXPECT_EQ(FormatAbsence(273600.0), "3d 4h");
}

}  // namespace
}  // namespace ms
