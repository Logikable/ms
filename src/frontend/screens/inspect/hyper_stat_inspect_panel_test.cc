#include "src/frontend/screens/inspect/hyper_stat_inspect_panel.h"

#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "ftxui/dom/elements.hpp"
#include "src/character/matrix/hyper_stats.h"
#include "src/frontend/testing/panel_test_base.h"
#include "src/frontend/widgets/text/game_names.h"
#include "src/protos/character.pb.h"

namespace ms {
namespace {

class HyperStatInspectPanelTest : public PanelTest {
 protected:
  std::string RenderAt(HyperStatField field, int level, int max_level = 10) {
    HyperStatInspectPanel panel;
    panel.SetStat(field, level, max_level);
    return RenderElement(panel.Render());
  }

  // The width the card asks for, read from its requirement. The test screen is
  // wider than any card, so a rendered string can't tell.
  static int ColumnsOf(HyperStatField field, int level) {
    HyperStatInspectPanel panel;
    panel.SetStat(field, level, 10);
    ftxui::Element card = panel.Render();
    card->ComputeRequirement();
    return card->requirement().min_x;
  }
};

// Every card asks for the same width, so moving through the list doesn't resize
// the window, and it is much narrower than a skill card, whose minimum is 58.
TEST_F(HyperStatInspectPanelTest, EveryCardAsksForTheSameNarrowWidth) {
  int shortest = ColumnsOf(HYPER_STAT_FIELD_STR, 5);
  EXPECT_EQ(shortest, ColumnsOf(HYPER_STAT_FIELD_CRIT_DAMAGE, 5));
  EXPECT_EQ(shortest, HyperStatInspectPanel::Columns());
  EXPECT_LT(shortest, 40);
  // It is also wide enough for the longest stat name in full.
  EXPECT_NE(RenderAt(HYPER_STAT_FIELD_CRIT_DAMAGE, 5).find("Critical Damage"),
            std::string::npos);
}

// A card that measures its own width has to request the margin, or a value
// touches the right border. Every stat at every level is checked, because EXP's
// widest value is a decimal below level 10, not the whole percent it ends on.
TEST_F(HyperStatInspectPanelTest, EveryRowKeepsAColumnClearOfTheRightBorder) {
  for (int i = 0; i < kNumHyperStats; ++i) {
    for (int level = 0; level <= kMaxHyperStatLevel; ++level) {
      HyperStatInspectPanel panel;
      panel.SetStat(kHyperStatOrder[i], level, kMaxHyperStatLevel);
      std::vector<std::string> touching =
          RowsTouchingTheRightBorder(panel.Render());
      EXPECT_TRUE(touching.empty())
          << HyperStatName(kHyperStatOrder[i]) << " level " << level << ": "
          << (touching.empty() ? "" : touching[0]);
    }
  }
}

}  // namespace
}  // namespace ms
