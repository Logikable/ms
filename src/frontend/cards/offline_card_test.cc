#include "src/frontend/cards/offline_card.h"

#include <gtest/gtest.h>

#include <cstddef>
#include <string>

#include "ftxui/dom/elements.hpp"
#include "src/combat/offline.h"
#include "src/frontend/testing/panel_test_base.h"

namespace ms {
namespace {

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

}  // namespace
}  // namespace ms
