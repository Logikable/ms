#include "src/frontend/screens/hexa/hexa_stat_enhance_panel.h"

#include <gtest/gtest.h>

#include <string>

#include "ftxui/component/event.hpp"
#include "ftxui/dom/elements.hpp"
#include "ftxui/dom/node.hpp"
#include "ftxui/screen/screen.hpp"
#include "src/frontend/testing/screen_text.h"
#include "src/frontend/widgets/text/colors.h"
#include "src/protos/character.pb.h"

namespace ms {
namespace {

using Result = HexaStatEnhancePanel::Result;

HexaStatNode Node(int primary, int first, int second) {
  HexaStatNode node;
  node.set_primary(HEXA_STAT_ATTACK);
  node.set_primary_level(primary);
  node.set_first(HEXA_STAT_CRIT_DAMAGE);
  node.set_first_level(first);
  node.set_second(HEXA_STAT_IGNORE_DEFENSE);
  node.set_second_level(second);
  return node;
}

class HexaStatEnhancePanelTest : public testing::Test {
 protected:
  void SetUp() override {
    panel_.Open();
  }

  ftxui::Screen Draw(const HexaStatNode& node, int64_t fragments) {
    ftxui::Screen screen = ftxui::Screen::Create(ftxui::Dimension::Fixed(70),
                                                 ftxui::Dimension::Fixed(26));
    ftxui::Render(screen, panel_.Render(1, node, STAT_FIELD_STR, fragments));
    return screen;
  }

  HexaStatEnhancePanel panel_;
};

// The node's card, then the purse over the next level's price.
TEST_F(HexaStatEnhancePanelTest, ShowsTheCardThePurseAndThePrice) {
  // Primary at 8 prices the next level at 40.
  const ftxui::Screen screen = Draw(Node(8, 5, 3), 340);
  const std::string text = ScreenText(screen);
  EXPECT_NE(text.find("HEXA Stat II"), std::string::npos);
  EXPECT_NE(text.find("M: ATT"), std::string::npos);
  EXPECT_NE(text.find("Held"), std::string::npos);
  EXPECT_EQ(FindOnScreen(screen, "340").y, FindOnScreen(screen, "Held").y);
  EXPECT_EQ(FindOnScreen(screen, " 40").y, FindOnScreen(screen, "Cost").y);
  EXPECT_NE(text.find("[Enhance]"), std::string::npos);
  EXPECT_NE(text.find("[Cancel]"), std::string::npos);
  EXPECT_EQ(text.find("Enhance a random stat?"), std::string::npos);
  EXPECT_NE(ColorOf(screen, " 40"), kRed);
}

TEST_F(HexaStatEnhancePanelTest, AShortPurseReddensThePriceAndOnlyCancels) {
  const ftxui::Screen screen = Draw(Node(8, 5, 3), 39);
  EXPECT_EQ(ColorOf(screen, " 40"), kRed);
  EXPECT_NE(ColorOf(screen, "39"), kRed);
  EXPECT_EQ(panel_.OnEvent(ftxui::Event::Return, /*can_enhance=*/false),
            Result::kCancel);
  EXPECT_FALSE(panel_.confirm_open());
}

// Every press asks, naming the price; only the prompt's Confirm enhances, and
// its Cancel closes the prompt alone.
TEST_F(HexaStatEnhancePanelTest, EveryEnhanceAsksFirst) {
  EXPECT_EQ(panel_.OnEvent(ftxui::Event::Return, true), Result::kPending);
  ASSERT_TRUE(panel_.confirm_open());
  const std::string text = ScreenText(Draw(Node(8, 5, 3), 340));
  EXPECT_NE(text.find("Enhance a random stat?"), std::string::npos);
  EXPECT_NE(text.find("[Confirm]"), std::string::npos);
  EXPECT_EQ(panel_.OnEvent(ftxui::Event::Escape, true), Result::kPending);
  EXPECT_FALSE(panel_.confirm_open());
  panel_.OnEvent(ftxui::Event::Return, true);
  EXPECT_EQ(panel_.OnEvent(ftxui::Event::Return, true), Result::kEnhance);
  EXPECT_FALSE(panel_.confirm_open());
  // And again on the next press.
  panel_.OnEvent(ftxui::Event::Return, true);
  EXPECT_TRUE(panel_.confirm_open());
}

TEST_F(HexaStatEnhancePanelTest, CancelLeaves) {
  panel_.OnEvent(ftxui::Event::ArrowRight, true);
  EXPECT_EQ(panel_.OnEvent(ftxui::Event::Return, true), Result::kCancel);
  panel_.Open();
  EXPECT_EQ(panel_.OnEvent(ftxui::Event::Escape, true), Result::kCancel);
}

// The panel keeps the prompt's rows while it is closed, so it never moves.
TEST_F(HexaStatEnhancePanelTest, OpeningThePromptMovesNothing) {
  const int closed = FindOnScreen(Draw(Node(8, 5, 3), 340), "Held").y;
  ftxui::Element element = panel_.Render(1, Node(8, 5, 3), STAT_FIELD_STR, 340);
  element->ComputeRequirement();
  const int height = element->requirement().min_y;
  panel_.OnEvent(ftxui::Event::Return, true);
  element = panel_.Render(1, Node(8, 5, 3), STAT_FIELD_STR, 340);
  element->ComputeRequirement();
  EXPECT_EQ(element->requirement().min_y, height);
  EXPECT_EQ(FindOnScreen(Draw(Node(8, 5, 3), 340), "Held").y, closed);
}

// The raised stat is gold for four seconds, or until a key; the ticker's
// redraw is not a key.
TEST_F(HexaStatEnhancePanelTest, TheRaisedStatIsGoldForFourSecondsOrAKey) {
  panel_.Light(HexaStatSlot::kFirst);
  EXPECT_EQ(ColorOf(Draw(Node(8, 5, 3), 340), "Crit Damage"), kGold);
  EXPECT_NE(ColorOf(Draw(Node(8, 5, 3), 340), "Ignore DEF"), kGold);
  panel_.OnEvent(ftxui::Event::Custom, true);
  panel_.Advance(3.9);
  EXPECT_EQ(panel_.lit(), HexaStatSlot::kFirst);
  panel_.Advance(0.2);
  EXPECT_FALSE(panel_.lit().has_value());
  EXPECT_NE(ColorOf(Draw(Node(8, 5, 3), 340), "Crit Damage"), kGold);

  panel_.Light(HexaStatSlot::kPrimary);
  panel_.OnEvent(ftxui::Event::ArrowLeft, true);
  EXPECT_FALSE(panel_.lit().has_value());
}

TEST_F(HexaStatEnhancePanelTest, AFullNodeHasNoPrice) {
  const std::string text = ScreenText(Draw(Node(10, 5, 5), 340));
  EXPECT_NE(text.find("—"), std::string::npos);
  EXPECT_EQ(text.find(" 50"), std::string::npos);
}

TEST(HexaStatRaisedTest, NamesTheStatThatGainedALevel) {
  EXPECT_EQ(HexaStatRaised(Node(1, 1, 1), Node(2, 1, 1)),
            HexaStatSlot::kPrimary);
  EXPECT_EQ(HexaStatRaised(Node(1, 1, 1), Node(1, 2, 1)), HexaStatSlot::kFirst);
  EXPECT_EQ(HexaStatRaised(Node(1, 1, 1), Node(1, 1, 2)),
            HexaStatSlot::kSecond);
  EXPECT_FALSE(HexaStatRaised(Node(1, 1, 1), Node(1, 1, 1)).has_value());
}

}  // namespace
}  // namespace ms
