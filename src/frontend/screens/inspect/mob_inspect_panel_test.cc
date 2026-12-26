#include "src/frontend/screens/inspect/mob_inspect_panel.h"

#include <gtest/gtest.h>

#include <sstream>
#include <string>
#include <vector>

#include "ftxui/dom/elements.hpp"
#include "ftxui/dom/node.hpp"
#include "ftxui/screen/screen.hpp"
#include "src/frontend/testing/panel_test_base.h"
#include "src/frontend/testing/screen_text.h"
#include "src/game_state.h"
#include "src/protos/item.pb.h"
#include "src/protos/map.pb.h"
#include "src/protos/mob.pb.h"

namespace ms {
namespace {

ItemPrototype Item(const std::string& name) {
  ItemPrototype item;
  item.set_name(name);
  return item;
}

void AddDrop(Mob* mob, const std::string& item, double per_kill) {
  MobDrop* drop = mob->add_drops();
  drop->set_item(item);
  drop->set_per_kill(per_kill);
}

// A long description and two drops, one of them the rarest rate in the game.
Mob SnailMob() {
  Mob mob;
  mob.set_name("Snail");
  mob.set_level(10);
  mob.set_max_hp(125);
  mob.set_exp(17);
  mob.set_attack(41);
  mob.set_description(
      "A small, weak creature native to Maple Island and Victoria Island. "
      "They used to be so common that there was a saying.");
  AddDrop(&mob, "shell", 0.4);
  AddDrop(&mob, "hat", 0.00025);
  return mob;
}

// No description and no drops.
Mob GolemMob() {
  Mob mob;
  mob.set_name("Stone Golem");
  mob.set_level(45);
  mob.set_max_hp(3000);
  mob.set_exp(200);
  mob.set_attack(500);
  return mob;
}

void AddSpawn(MapData* map, const std::string& mob, int count) {
  Spawn* spawn = map->add_spawns();
  spawn->set_mob(mob);
  spawn->set_count(count);
}

GameState OneMap() {
  MapData field;
  field.set_name("Green Field");
  AddSpawn(&field, "snail", 9);
  AddSpawn(&field, "golem", 4);
  // A spawn the catalog doesn't know, which the panel leaves out rather than
  // numbering its cursor around a row it can't draw.
  AddSpawn(&field, "ghost", 1);
  return GameState({}, {},
                   {{"shell", Item("Green Snail Shell")},
                    {"hat", Item("A Very Long Hat Name Indeed")}},
                   {{"snail", SnailMob()}, {"golem", GolemMob()}},
                   {{"green_field", field}});
}

std::string Render(const MobInspectPanel& panel) {
  ftxui::Element element = ftxui::hbox({panel.Render(), ftxui::filler()});
  ftxui::Screen screen = ftxui::Screen::Create(ftxui::Dimension::Fixed(120),
                                               ftxui::Dimension::Fixed(30));
  ftxui::Render(screen, element);
  return screen.ToString();
}

// The panel's rows with styling removed, so a test can read what is against a
// border. screen.ToString() keeps colour escapes and would put one between the
// last character and the rule beside it.
std::vector<std::string> RenderRows(const MobInspectPanel& panel) {
  ftxui::Element element = ftxui::hbox({panel.Render(), ftxui::filler()});
  ftxui::Screen screen = ftxui::Screen::Create(ftxui::Dimension::Fixed(120),
                                               ftxui::Dimension::Fixed(30));
  ftxui::Render(screen, element);
  return ScreenRows(screen);
}

int Height(const MobInspectPanel& panel) {
  ftxui::Element element = panel.Render();
  return ftxui::Dimension::Fit(element).dimy;
}

int Width(const MobInspectPanel& panel) {
  ftxui::Element element = panel.Render();
  return ftxui::Dimension::Fit(element).dimx;
}

TEST(MobInspectPanelTest, CursorWrapsPastTheKnownMobsOnly) {
  GameState state = OneMap();
  MobInspectPanel panel(state);
  panel.SetMap("green_field");
  panel.MoveCursor(1);
  EXPECT_EQ(panel.selected_mob(), "golem");
  // Past the golem, not onto the spawn no mob file defines.
  panel.MoveCursor(1);
  EXPECT_EQ(panel.selected_mob(), "snail");
  panel.MoveCursor(-1);
  EXPECT_EQ(panel.selected_mob(), "golem");
}

TEST(MobInspectPanelTest, ShowsTheStatsAndTheDropsWithTheirChances) {
  GameState state = OneMap();
  MobInspectPanel panel(state);
  panel.SetMap("green_field");
  std::string out = Render(panel);
  EXPECT_NE(out.find("Level"), std::string::npos);
  EXPECT_NE(out.find("125"), std::string::npos);  // HP
  EXPECT_NE(out.find("17"), std::string::npos);   // EXP
  EXPECT_NE(out.find("41"), std::string::npos);   // Attack
  EXPECT_NE(out.find("120"), std::string::npos);  // meso: 6 * 10 * 2.0
  EXPECT_NE(out.find("60%"), std::string::npos);  // the meso's own chance
  // Honor is listed once, among the drops, with its chance. The amount is the
  // same from every monster, so the stat column doesn't show it, since it would
  // say nothing about this monster.
  EXPECT_EQ(out.find("Honor"), out.rfind("Honor"));
  EXPECT_NE(out.find("Honor"), std::string::npos);
  EXPECT_NE(out.find("5%"), std::string::npos);
  EXPECT_NE(out.find("Green Snail Shell"), std::string::npos);
  EXPECT_NE(out.find("40%"), std::string::npos);
  EXPECT_NE(out.find("0.025%"), std::string::npos);
}

// The description block always takes the same rows, even for a mob with none,
// so the stats below don't move up the panel.
TEST(MobInspectPanelTest, FlavourBlockIsTheSameHeightEitherWay) {
  GameState state = OneMap();
  MobInspectPanel panel(state);
  panel.SetMap("green_field");
  std::string described = Render(panel);
  EXPECT_NE(described.find("A small, weak creature"), std::string::npos);
  panel.MoveCursor(1);
  std::string blank = Render(panel);
  EXPECT_NE(blank.find("(no record)"), std::string::npos);
  // The Level row is on the same screen row for both.
  std::istringstream first(described);
  std::istringstream second(blank);
  std::string line;
  int described_row = 0;
  for (int row = 0; std::getline(first, line); ++row) {
    if (line.find("Level") != std::string::npos) {
      described_row = row;
      break;
    }
  }
  int blank_row = 0;
  for (int row = 0; std::getline(second, line); ++row) {
    if (line.find("Level") != std::string::npos) {
      blank_row = row;
      break;
    }
  }
  EXPECT_GT(described_row, 0);
  EXPECT_EQ(described_row, blank_row);
}

// The screen keeps one height whichever mob is shown, so the fullest panel the
// game can draw has to fit inside it.
TEST(MobInspectPanelTest, HoldsOneHeightAcrossTheList) {
  GameState state = OneMap();
  MobInspectPanel panel(state);
  panel.SetMap("green_field");
  int first = Height(panel);
  panel.MoveCursor(1);
  EXPECT_EQ(Height(panel), first);
}

// Arcane River HP runs to eleven digits, which written out in full would push
// the stats column past its width and the drops beside it along with it.
TEST(MobInspectPanelTest, WritesAHugeHpCompactlyAndKeepsItsWidth) {
  GameState state = OneMap();
  int narrow;
  {
    MobInspectPanel panel(state);
    panel.SetMap("green_field");
    narrow = Width(panel);
  }
  state.MutateMobs([](auto& mobs) { mobs["snail"].set_max_hp(99999999999LL); });
  MobInspectPanel panel(state);
  panel.SetMap("green_field");
  std::string out = Render(panel);
  EXPECT_NE(out.find("100B"), std::string::npos) << out;
  EXPECT_EQ(Width(panel), narrow);
}

// An Arcane River map, which penalises the character for fighting what lives
// there.
GameState ArcaneMap() {
  Mob erda;
  erda.set_name("Raging Erda");
  erda.set_level(201);
  MapData rage;
  rage.set_name("Weathered Land of Rage");
  AddSpawn(&rage, "erda", 33);
  rage.set_arcane_force(100);
  return GameState({}, {}, {}, {{"erda", erda}}, {{"rage", rage}});
}

// RowsTouchingTheRightBorder only sees the panel's outer edge, so the mob
// list's own edge is read back. The penalty rows span the list and have no
// column padding to spare.
TEST(MobInspectPanelTest, EveryRowKeepsAColumnClearOfTheRightBorder) {
  GameState plain = OneMap();
  MobInspectPanel panel(plain);
  panel.SetMap("green_field");
  std::vector<std::string> touching =
      RowsTouchingTheRightBorder(panel.Render());
  EXPECT_TRUE(touching.empty()) << (touching.empty() ? "" : touching[0]);

  GameState arcane = ArcaneMap();
  MobInspectPanel toll(arcane);
  toll.SetMap("rage");
  std::vector<std::string> rows = RenderRows(toll);
  EXPECT_NE(rows[2].find("Taken 2.8x │"), std::string::npos) << rows[2];
}

}  // namespace
}  // namespace ms
