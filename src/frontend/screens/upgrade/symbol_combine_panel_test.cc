#include "src/frontend/screens/upgrade/symbol_combine_panel.h"

#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "ftxui/component/event.hpp"
#include "ftxui/dom/node.hpp"
#include "ftxui/screen/screen.hpp"
#include "src/frontend/testing/screen_text.h"

namespace ms {
namespace {

// amount_selector_test covers the selector's mechanics. These tests cover what
// this dialog says and what amount it starts at.
class SymbolCombinePanelTest : public testing::Test {
 protected:
  static std::string Render(const SymbolCombinePanel& panel) {
    ftxui::Screen screen = ftxui::Screen::Create(ftxui::Dimension::Fixed(48),
                                                 ftxui::Dimension::Fixed(14));
    ftxui::Render(screen, panel.Render());
    return screen.ToString();
  }
};

TEST_F(SymbolCombinePanelTest, PassesTheAnswerThrough) {
  SymbolCombinePanel panel;
  panel.Reset("Arcane Symbol: Morass", 2, 0, 15, 2667, std::vector<int>(4, 1));
  EXPECT_EQ(panel.OnEvent(ftxui::Event::Escape), ConfirmChoice::kCancelled);

  panel.Reset("Arcane Symbol: Morass", 2, 0, 15, 2667, std::vector<int>(4, 1));
  panel.OnEvent(ftxui::Event::ArrowDown);  // textbox to [Confirm]
  EXPECT_EQ(panel.OnEvent(ftxui::Event::Return), ConfirmChoice::kConfirmed);
}

TEST_F(SymbolCombinePanelTest, TheExpRowKeepsOffTheRightBorder) {
  SymbolCombinePanel panel;
  panel.Reset("Arcane Symbol: Vanishing Journey", 1, 0, 12, 2679,
              std::vector<int>(30, 1));
  EXPECT_TRUE(RowsTouchingTheRightBorder(panel.Render()).empty());
}
}  // namespace
}  // namespace ms
