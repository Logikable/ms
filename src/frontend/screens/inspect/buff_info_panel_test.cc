#include "src/frontend/screens/inspect/buff_info_panel.h"

#include <gtest/gtest.h>

#include <string>

#include "ftxui/dom/elements.hpp"
#include "src/character/consumables.h"
#include "src/frontend/testing/panel_test_base.h"
#include "src/protos/character.pb.h"

namespace ms {
namespace {

class BuffInfoPanelTest : public PanelTest {
 protected:
  std::string RenderBuff(ConsumableType type, bool owned = false) {
    BuffInfoPanel panel;
    panel.SetBuff(type, owned);
    return RenderElement(panel.Render());
  }

  // The rows and columns the card asks for, read from its requirement. The test
  // screen is bigger than any card, so a rendered string can't tell.
  static ftxui::Requirement SizeOf(ConsumableType type, bool owned = false) {
    BuffInfoPanel panel;
    panel.SetBuff(type, owned);
    ftxui::Element card = panel.Render();
    card->ComputeRequirement();
    return card->requirement();
  }
};

// Every card is the same width whoever owns the buff, and only as tall as the
// buff needs: two borders, the name and its rule, the second rule and the two
// price rows, and one row per effect.
TEST_F(BuffInfoPanelTest, EveryCardIsOneWidthAndAsTallAsItsBuff) {
  for (const ConsumableInfo& info : AllConsumables()) {
    for (bool owned : {false, true}) {
      ftxui::Requirement card = SizeOf(info.type, owned);
      EXPECT_EQ(card.min_x, BuffInfoPanel::Columns()) << info.name;
      EXPECT_EQ(card.min_y, 7 + static_cast<int>(info.effects.size()))
          << info.name;
    }
  }
}

// Every buff: the card fits its longest effect line, and the catalog decides
// how long that is.
TEST_F(BuffInfoPanelTest, NoBuffCardTouchesItsRightBorder) {
  for (int i = 1; i <= ConsumableType_MAX; ++i) {
    if (!ConsumableType_IsValid(i)) {
      continue;
    }
    BuffInfoPanel panel;
    panel.SetBuff(static_cast<ConsumableType>(i), /*owned=*/false);
    EXPECT_TRUE(RowsTouchingTheRightBorder(panel.Render()).empty())
        << ConsumableType_Name(static_cast<ConsumableType>(i));
  }
}
}  // namespace
}  // namespace ms
