#include "src/frontend/screens/account/dailies_panel.h"

#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "ftxui/component/event.hpp"
#include "ftxui/dom/elements.hpp"
#include "ftxui/dom/node.hpp"
#include "ftxui/screen/screen.hpp"
#include "src/frontend/testing/screen_text.h"

namespace ms {
namespace {

TEST(DailiesPanelTest, PassesTheAnswerThrough) {
  DailiesPanel panel;
  panel.Reset({{"Arcane Symbol: Vanishing Journey", 20}});
  EXPECT_EQ(panel.OnEvent(ftxui::Event::Escape), ConfirmChoice::kCancelled);

  // It opens on [Confirm], since claiming is what the player pressed Enter for.
  panel.Reset({{"Arcane Symbol: Vanishing Journey", 20}});
  EXPECT_EQ(panel.OnEvent(ftxui::Event::Return), ConfirmChoice::kConfirmed);
}

TEST(DailiesPanelTest, TheClaimListKeepsOffTheRightBorder) {
  DailiesPanel panel;
  panel.Reset({{"Arcane Symbol: Vanishing Journey", 20},
               {"Arcane Symbol: Chu Chu Island", 20}});
  EXPECT_TRUE(RowsTouchingTheRightBorder(panel.Render()).empty());
}
}  // namespace
}  // namespace ms
