#include "src/frontend/screens/upgrade/hammer_panel.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <string>

#include "ftxui/component/event.hpp"
#include "ftxui/dom/node.hpp"
#include "ftxui/screen/screen.hpp"
#include "src/frontend/testing/panel_test_base.h"
#include "src/item/equip_instance.h"
#include "src/protos/equip.pb.h"

namespace ms {
namespace {

constexpr int64_t kDeepPurse = 1'000'000'000'000;

class HammerPanelTest : public PanelTest {
 protected:
  static EquipInstance Legacy(int stages) {
    EquipPrototype proto;
    proto.set_name("Immortal Legacy");
    ExceptionalEnhancement* rule = proto.mutable_exceptional();
    rule->set_hammer("Exceptional Hammer (Medal)");
    rule->set_limit(3);
    rule->mutable_per_stage()->set_attack(15);
    Equip state;
    state.set_exceptional_stages(stages);
    return EquipInstance(proto, state);
  }

  static std::string Render(const HammerPanel& panel) {
    ftxui::Screen screen = ftxui::Screen::Create(ftxui::Dimension::Fixed(40),
                                                 ftxui::Dimension::Fixed(24));
    ftxui::Render(screen, panel.Render());
    return screen.ToString();
  }
};

// The attempt reads like Star Force's: the stage it moves to, what that adds,
// its chance of success alone, and the hammers held above the price.
TEST_F(HammerPanelTest, ShowsTheStageItsGainsAndTwoOutcomes) {
  EquipInstance item = Legacy(1);
  HammerPanel panel;
  panel.SetItem(&item, kDeepPurse, 4);
  const std::string rendered = Render(panel);
  EXPECT_NE(rendered.find("⚒ +1 → ⚒ +2"), std::string::npos) << rendered;
  EXPECT_NE(rendered.find("+15"), std::string::npos);
  EXPECT_NE(rendered.find("50%"), std::string::npos);
  EXPECT_EQ(rendered.find("Fail"), std::string::npos);
  const size_t hammers = rendered.find("Hammers");
  ASSERT_NE(hammers, std::string::npos);
  EXPECT_LT(hammers, rendered.find("Held"));
}

// With no hammer, Enter lands on Cancel rather than opening the confirm bar.
TEST_F(HammerPanelTest, NoHammerMeansNoAttempt) {
  EquipInstance item = Legacy(0);
  HammerPanel panel;
  panel.SetItem(&item, kDeepPurse, 0);
  EXPECT_EQ(panel.OnEvent(ftxui::Event::Return), ConfirmChoice::kCancelled);
  EXPECT_FALSE(panel.IsConfirming());
  panel.SetItem(&item, kDeepPurse, 1);
  EXPECT_EQ(panel.OnEvent(ftxui::Event::Return), ConfirmChoice::kPending);
  EXPECT_TRUE(panel.IsConfirming());
}

TEST_F(HammerPanelTest, SaysWhenEveryStageIsWon) {
  EquipInstance item = Legacy(3);
  HammerPanel panel;
  panel.SetItem(&item, kDeepPurse, 4);
  EXPECT_NE(Render(panel).find("(max)"), std::string::npos);
}

}  // namespace
}  // namespace ms
