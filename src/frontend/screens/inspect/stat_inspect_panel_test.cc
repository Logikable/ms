#include "src/frontend/screens/inspect/stat_inspect_panel.h"

#include <gtest/gtest.h>

#include <string>

#include "ftxui/dom/elements.hpp"
#include "src/frontend/testing/panel_test_base.h"
#include "src/frontend/widgets/lists/stat_rows.h"

namespace ms {
namespace {

class StatInspectPanelTest : public PanelTest {
 protected:
  std::string RenderAt(InspectStat stat, const StatBreakdown& breakdown) {
    StatInspectPanel panel;
    panel.SetStat(stat, breakdown);
    return RenderElement(panel.Render());
  }

  static int ColumnsOf(InspectStat stat, const StatBreakdown& breakdown) {
    StatInspectPanel panel;
    panel.SetStat(stat, breakdown);
    ftxui::Element card = panel.Render();
    card->ComputeRequirement();
    return card->requirement().min_x;
  }
};

// Moving between stats must not resize the card.
TEST_F(StatInspectPanelTest, EveryCardIsTheSameWidth) {
  const StatBreakdown big = {.base = 999999999,
                             .pct = 99.99,
                             .final_stat = 999999999,
                             .total = 999999999};
  for (int i = 0; i < kNumInspectStats; ++i) {
    InspectStat stat = static_cast<InspectStat>(i);
    EXPECT_EQ(ColumnsOf(stat, {}), StatInspectPanel::Columns());
    EXPECT_EQ(ColumnsOf(stat, big), StatInspectPanel::Columns());
  }
}

}  // namespace
}  // namespace ms
