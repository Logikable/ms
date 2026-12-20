#include "src/frontend/screens/upgrade/polish_panel.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "ftxui/component/event.hpp"
#include "ftxui/dom/node.hpp"
#include "ftxui/screen/screen.hpp"
#include "src/frontend/testing/panel_test_base.h"
#include "src/item/equip_instance.h"
#include "src/protos/equip.pb.h"
#include "src/protos/item.pb.h"
#include "src/protos/skill.pb.h"

namespace ms {
namespace {

constexpr int64_t kDeepPurse = 1'000'000'000'000;

// Ring of Restraint's GMS shape: ATT stops growing at 5, the buff at 6.
Skill Restraint() {
  Skill skill;
  skill.set_name("Ring of Restraint");
  Buff* buff = skill.mutable_buff();
  buff->set_duration_seconds(9.0);
  buff->set_duration_seconds_per_level(2.0);
  buff->mutable_base()->set_attack_pct(0.17);
  buff->mutable_per_level()->set_attack_pct(0.17);
  BuffStep* five = buff->add_step();
  five->set_from_level(5);
  five->mutable_base()->set_attack_pct(-0.17);
  five->set_duration_seconds(3.0);
  BuffStep* six = buff->add_step();
  six->set_from_level(6);
  six->set_duration_seconds(-2.0);
  return skill;
}

Skill Continuous() {
  Skill skill;
  skill.set_name("Continuous Ring");
  skill.mutable_base()->set_attack_pct(0.04);
  skill.mutable_base()->set_boss_pct(0.09);
  skill.mutable_per_level()->set_attack_pct(0.02);
  skill.mutable_per_level()->set_boss_pct(0.09);
  return skill;
}

using Gains = std::vector<std::pair<std::string, std::string>>;

TEST(RingSkillGainsTest, NamesWhatTheNextLevelAdds) {
  EXPECT_EQ(RingSkillGains(Restraint(), 4), (Gains{{"Duration", "+5s"}}));
  EXPECT_EQ(RingSkillGains(Restraint(), 5),
            (Gains{{"ATT", "+17%"}, {"MATT", "+17%"}}));
  EXPECT_EQ(RingSkillGains(Continuous(), 4),
            (Gains{{"ATT", "+2%"}, {"MATT", "+2%"}, {"Boss Damage", "+9%"}}));
}

class PolishPanelTest : public PanelTest {
 protected:
  static std::string Render(const PolishPanel& panel) {
    ftxui::Screen screen = ftxui::Screen::Create(ftxui::Dimension::Fixed(40),
                                                 ftxui::Dimension::Fixed(24));
    ftxui::Render(screen, panel.Render());
    return screen.ToString();
  }
};

// The ring's level step, its gains, one success chance and no fail row, and
// the stones held above the price; with none held Enter leaves.
TEST_F(PolishPanelTest, ShowsTheLevelStepAndOneStonesChance) {
  EquipPrototype proto;
  proto.set_name("Ring of Restraint Lv. 4");
  proto.mutable_equipment_skill()->set_skill("Ring of Restraint");
  proto.mutable_equipment_skill()->set_level(4);
  EquipInstance ring(proto);
  ItemPrototype life;
  life.set_name("Grindstone of Life");
  life.mutable_grindstone()->set_ring_level(4);
  life.mutable_grindstone()->set_chance_per_stone(0.1);
  life.mutable_grindstone()->set_meso_per_stone(500'000'000);
  life.mutable_grindstone()->set_max_stones(10);
  const Skill skill = Restraint();
  PolishPanel panel;
  panel.SetItem(&ring, &life, &skill, kDeepPurse, 2);
  const std::string rendered = Render(panel);
  EXPECT_NE(rendered.find("Lv.4 → Lv.5"), std::string::npos) << rendered;
  EXPECT_NE(rendered.find("+5s"), std::string::npos);
  EXPECT_NE(rendered.find("10%"), std::string::npos);
  EXPECT_EQ(rendered.find("Fail"), std::string::npos);
  const size_t stones = rendered.find("Grindstones");
  ASSERT_NE(stones, std::string::npos);
  EXPECT_LT(stones, rendered.find("Held"));

  panel.SetItem(&ring, &life, &skill, kDeepPurse, 0);
  EXPECT_EQ(panel.OnEvent(ftxui::Event::Return), ConfirmChoice::kCancelled);
}

}  // namespace
}  // namespace ms
