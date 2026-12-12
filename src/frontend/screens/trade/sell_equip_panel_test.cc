#include "src/frontend/screens/trade/sell_equip_panel.h"

#include <gtest/gtest.h>

#include <string>

#include "ftxui/component/event.hpp"
#include "ftxui/dom/node.hpp"
#include "ftxui/screen/screen.hpp"
#include "src/frontend/testing/screen_text.h"
#include "src/frontend/widgets/prompts/confirm_prompt.h"

namespace ms {
namespace {

// confirm_prompt_test covers the [Confirm]/[Cancel] mechanics. These tests
// cover what this dialog says and where its cursor starts.
class SellEquipPanelTest : public testing::Test {
 protected:
  static std::string Render(const SellEquipPanel& panel) {
    ftxui::Screen screen = ftxui::Screen::Create(ftxui::Dimension::Fixed(44),
                                                 ftxui::Dimension::Fixed(12));
    ftxui::Render(screen, panel.Render());
    return screen.ToString();
  }
};

// Enter right away sells. The shop keeps the sale on its buyback shelf, so the
// dialog is a confirmation rather than a warning. Reset reopens it, which puts
// the cursor back on [Confirm] between the three answers.
TEST_F(SellEquipPanelTest, EnterSellsAndSteppingOffOrEscapingDoesNot) {
  SellEquipPanel panel;
  panel.Reset("Hunter's Bow", 1000);
  EXPECT_EQ(panel.OnEvent(ftxui::Event::Return), ConfirmChoice::kConfirmed);

  panel.Reset("Hunter's Bow", 1000);
  EXPECT_EQ(panel.OnEvent(ftxui::Event::ArrowRight), ConfirmChoice::kPending);
  EXPECT_EQ(panel.OnEvent(ftxui::Event::Return), ConfirmChoice::kCancelled);

  panel.Reset("Hunter's Bow", 1000);
  EXPECT_EQ(panel.OnEvent(ftxui::Event::Escape), ConfirmChoice::kCancelled);
}

TEST_F(SellEquipPanelTest, ThePriceKeepsOffTheRightBorder) {
  SellEquipPanel panel;
  panel.Reset("Hunter's Bow", 1000);
  EXPECT_TRUE(RowsTouchingTheRightBorder(panel.Render()).empty());
}
}  // namespace
}  // namespace ms
