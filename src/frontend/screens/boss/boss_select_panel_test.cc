#include "src/frontend/screens/boss/boss_select_panel.h"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <ctime>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "ftxui/dom/elements.hpp"
#include "ftxui/screen/screen.hpp"
#include "src/character/inner_ability.h"
#include "src/combat/boss/liberation.h"
#include "src/frontend/testing/screen_text.h"
#include "src/frontend/widgets/text/colors.h"
#include "src/game_state.h"
#include "src/protos/boss.pb.h"
#include "src/protos/equip.pb.h"
#include "src/protos/item.pb.h"
#include "src/protos/map.pb.h"
#include "src/protos/mob.pb.h"
#include "src/protos/scroll.pb.h"

namespace ms {
namespace {

Mob BossMob(const std::string& name, int level, int64_t max_hp, int pdr) {
  Mob mob;
  mob.set_name(name);
  mob.set_level(level);
  mob.set_max_hp(max_hp);
  mob.set_pdr(pdr);
  mob.set_boss(true);
  return mob;
}

void AddPhase(BossDifficulty* difficulty, const std::string& mob, int count) {
  Spawn* spawn = difficulty->add_phases()->add_spawns();
  spawn->set_mob(mob);
  spawn->set_count(count);
}

Boss Zakum() {
  Boss boss;
  boss.set_name("Zakum");
  BossDifficulty* normal = boss.add_difficulties();
  normal->set_name("Normal");
  normal->set_time_limit_seconds(300);
  AddPhase(normal, "zakum_arm", 8);
  AddPhase(normal, "zakum", 1);
  return boss;
}

// A second, smaller boss, for checking the list order.
Boss Balrog() {
  Boss boss;
  boss.set_name("Balrog");
  BossDifficulty* easy = boss.add_difficulties();
  easy->set_name("Easy");
  easy->set_time_limit_seconds(600);
  AddPhase(easy, "balrog", 1);
  BossDifficulty* normal = boss.add_difficulties();
  normal->set_name("Normal");
  normal->set_time_limit_seconds(600);
  AddPhase(normal, "balrog", 1);
  return boss;
}

std::unique_ptr<GameState> WithBosses(bool two = false) {
  std::unique_ptr<GameState> state = std::make_unique<GameState>(
      std::map<std::string, EquipPrototype>{}, std::map<std::string, Scroll>{},
      std::map<std::string, ItemPrototype>{},
      std::map<std::string, Mob>{
          {"zakum_arm", BossMob("Zakum's Arm", 110, 700000, 40)},
          {"zakum", BossMob("Zakum", 110, 7000000, 40)},
          {"balrog", BossMob("Balrog", 80, 100000, 20)}},
      std::map<std::string, MapData>{});
  state->MutateBosses([two](auto& bosses) {
    bosses["zakum"] = Zakum();
    if (two) {
      bosses["balrog"] = Balrog();
    }
  });
  return state;
}

// Raises `state`'s character to `level`, for fights that unlock partway up.
void LevelTo(GameState& state, int level) {
  while (state.character.proto().level() < level) {
    state.character.LevelUp();
  }
}

// The time the scrolling names are read at. The epoch shows every name from the
// start, where it stays for the first second.
constexpr std::chrono::steady_clock::time_point kHead;

// The width the panel actually takes, for checking whether a row pushed it
// wider.
int Width(const BossSelectPanel& panel) {
  ftxui::Element element = panel.Render(kHead);
  // Fit clamps to the terminal unless told not to, and this screen is wider
  // than the 80 columns a test terminal reports.
  return ftxui::Dimension::Fit(element, /*extend_beyond_screen=*/true).dimx;
}

// The panel's rows as text, for checking which comes before which.
std::vector<std::string> RenderRows(
    const BossSelectPanel& panel, int height = 32,
    std::chrono::steady_clock::time_point now = kHead) {
  ftxui::Element element = ftxui::hbox({panel.Render(now), ftxui::filler()});
  ftxui::Screen screen = ftxui::Screen::Create(ftxui::Dimension::Fixed(120),
                                               ftxui::Dimension::Fixed(height));
  ftxui::Render(screen, element);
  return ScreenRows(screen);
}

std::string Render(const BossSelectPanel& panel, int height = 32,
                   std::chrono::steady_clock::time_point now = kHead) {
  std::string out;
  for (const std::string& row : RenderRows(panel, height, now)) {
    out += row + "\n";
  }
  return out;
}

// The row containing `needle`, or -1 if the panel doesn't show it.
int RowOf(const std::vector<std::string>& rows, const std::string& needle) {
  for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
    if (rows[i].find(needle) != std::string::npos) {
      return i;
    }
  }
  return -1;
}

// The rendered screen, for something ToString() can't show: the dim flag, which
// isn't in the text.
ftxui::Screen RenderScreen(const BossSelectPanel& panel) {
  ftxui::Element element = ftxui::hbox({panel.Render(kHead), ftxui::filler()});
  ftxui::Screen screen = ftxui::Screen::Create(ftxui::Dimension::Fixed(120),
                                               ftxui::Dimension::Fixed(32));
  ftxui::Render(screen, element);
  return screen;
}

// A fight that pays Sol Erda Energy lists it with what every clear pays, in
// Sol Erda; one that pays none has no row.
TEST(BossSelectPanelTest, TheRewardsListNamesTheSolErdaAClearPays) {
  std::unique_ptr<GameState> owner = WithBosses();
  GameState& state = *owner;
  state.MutateBosses([](auto& bosses) {
    bosses["zakum"].mutable_difficulties(0)->set_meso(3062500);
  });
  {
    BossSelectPanel panel(state);
    EXPECT_EQ(RowOf(RenderRows(panel), "Sol Erda"), -1);
  }
  state.MutateBosses([](auto& bosses) {
    bosses["zakum"].mutable_difficulties(0)->set_sol_erda_energy(50);
  });
  BossSelectPanel panel(state);
  std::vector<std::string> rows = RenderRows(panel);
  ASSERT_NE(RowOf(rows, "Sol Erda"), -1);
  EXPECT_LT(RowOf(rows, "Meso"), RowOf(rows, "Sol Erda"));
  // The sun is two columns wide, so the rows read it back with a blank after.
  EXPECT_NE(rows[RowOf(rows, "Sol Erda")].find("🔆  0.05"), std::string::npos)
      << rows[RowOf(rows, "Sol Erda")];
  EXPECT_EQ(Render(panel).find("Fragment"), std::string::npos);
}

// A reward name longer than its column scrolls inside it rather than widening
// the panel.
TEST(BossSelectPanelTest, ALongRewardNameSlidesRatherThanWidenThePanel) {
  std::unique_ptr<GameState> owner = WithBosses();
  GameState& state = *owner;
  EquipPrototype crystal;
  crystal.set_name("Aquatic Letter Eye Accessory of the Depths");
  state.MutateEquips(
      [&](auto& equips) { equips["aquatic_letter_eye_accessory"] = crystal; });
  BossSelectPanel bare(state);
  int narrow = Width(bare);

  state.MutateBosses([](auto& bosses) {
    BossDifficulty* normal = bosses["zakum"].mutable_difficulties(0);
    MobDrop* drop = normal->add_drops();
    drop->set_equip("aquatic_letter_eye_accessory");
    drop->set_per_kill(0.5);
  });
  BossSelectPanel wide(state);
  EXPECT_EQ(Width(wide), narrow);
  EXPECT_NE(Render(wide).find("Aquatic Letter"), std::string::npos);
  EXPECT_EQ(Render(wide).find("the Depths"), std::string::npos);
  // Past the pause at the start and the 600ms scroll, inside the pause at the
  // far end with the end of the name showing.
  std::chrono::steady_clock::time_point slid =
      kHead + std::chrono::milliseconds(2000);
  EXPECT_NE(Render(wide, 32, slid).find("the Depths"), std::string::npos);
}

// Nothing on this screen moves as the cursor moves: both panels are 25 rows
// whatever fight is selected, and the options row below makes 28.
TEST(BossSelectPanelTest, TheScreenIsTheSameSizeForEveryFight) {
  std::unique_ptr<GameState> owner = WithBosses(/*two=*/true);
  GameState& state = *owner;
  ItemPrototype shard;
  shard.set_name("Zakum's Soul Shard");
  state.MutateItems([&](auto& items) { items["zakums_soul_shard"] = shard; });
  state.MutateBosses([](auto& bosses) {
    BossDifficulty* normal = bosses["zakum"].mutable_difficulties(0);
    normal->set_meso(3062500);
    for (int i = 0; i < 4; ++i) {
      MobDrop* drop = normal->add_drops();
      drop->set_item("zakums_soul_shard");
      drop->set_per_kill(1.0);
    }
  });
  BossSelectPanel panel(state);
  ftxui::Element zakum = panel.Render(kHead);
  int width = Width(panel);
  EXPECT_EQ(ftxui::Dimension::Fit(zakum, true).dimy, 28);
  panel.MoveCursor(1);
  ftxui::Element balrog = panel.Render(kHead);
  EXPECT_EQ(ftxui::Dimension::Fit(balrog, true).dimy, 28);
  EXPECT_EQ(Width(panel), width);
}

TEST(BossSelectPanelTest, PhaseHpAndLevelReadOffTheMobs) {
  std::unique_ptr<GameState> owner = WithBosses();
  GameState& state = *owner;
  const BossDifficulty& normal =
      state.catalogs.bosses().at("zakum").difficulties(0);
  EXPECT_EQ(PhaseHp(state, normal.phases(0)), 5600000);
  EXPECT_EQ(PhaseHp(state, normal.phases(1)), 7000000);
  EXPECT_EQ(BossLevel(state, normal), 110);
}

// The cursor wraps through the tab row, which sits before the first fight.
TEST(BossSelectPanelTest, TheListSortsByLevelAndTheCursorWraps) {
  std::unique_ptr<GameState> owner = WithBosses(/*two=*/true);
  GameState& state = *owner;
  BossSelectPanel panel(state);
  EXPECT_EQ(panel.selected_boss(), "balrog");  // level 80 sorts first
  panel.MoveCursor(1);
  EXPECT_EQ(panel.selected_boss(), "zakum");
  panel.MoveCursor(1);
  EXPECT_TRUE(panel.on_tabs());
  panel.MoveCursor(1);
  EXPECT_FALSE(panel.on_tabs());
  EXPECT_EQ(panel.selected_boss(), "balrog");
  panel.MoveCursor(-1);
  EXPECT_TRUE(panel.on_tabs());
  panel.MoveCursor(-1);
  EXPECT_EQ(panel.selected_boss(), "zakum");
}

// Each boss is listed on its own page only. Left and Right on the tab row turn
// the page, stopping at both ends, and the card shows the page's first fight.
TEST(BossSelectPanelTest, TheTabRowTurnsThePage) {
  std::unique_ptr<GameState> owner = WithBosses(/*two=*/true);
  GameState& state = *owner;
  state.MutateBosses([](auto& bosses) { bosses["zakum"].set_page(2); });
  BossSelectPanel panel(state);
  EXPECT_EQ(panel.selected_boss(), "balrog");
  EXPECT_EQ(RowOf(RenderRows(panel), "Zakum"), -1);
  panel.ChangeDifficulty(1);  // a fight's row moves the column, not the page
  EXPECT_EQ(panel.page(), 0);

  panel.MoveCursor(-1);
  ASSERT_TRUE(panel.on_tabs());
  panel.ChangeDifficulty(1);
  EXPECT_EQ(panel.page(), 1);
  EXPECT_EQ(panel.selected_boss(), "zakum");
  EXPECT_EQ(RowOf(RenderRows(panel), "Balrog"), -1);
  EXPECT_NE(RowOf(RenderRows(panel), "Normal Zakum"), -1);  // the card

  panel.ChangeDifficulty(1);
  EXPECT_EQ(panel.page(), 2);
  EXPECT_EQ(panel.selected(), nullptr);  // nothing on page 3
  panel.MoveCursor(1);
  EXPECT_TRUE(panel.on_tabs()) << "an empty page has nowhere to go";
  panel.ChangeDifficulty(1);
  EXPECT_EQ(panel.page(), 2);

  // Opening the screen again stays on the page, on its first fight.
  panel.Reset();
  EXPECT_EQ(panel.page(), 2);
  EXPECT_FALSE(panel.on_tabs());
}

// The tab row costs the grid a row: a full page still fits the panel.
TEST(BossSelectPanelTest, AFullPageFitsUnderTheTabRow) {
  std::unique_ptr<GameState> owner = WithBosses();
  GameState& state = *owner;
  state.MutateBosses([](auto& bosses) {
    for (int i = 1; i < kBossListCapacity; ++i) {
      Boss boss = Zakum();
      boss.set_name("Zakum " + std::to_string(i));
      bosses["zakum_" + std::to_string(i)] = boss;
    }
  });
  BossSelectPanel panel(state);
  const std::vector<std::string> rows = RenderRows(panel);
  const int last =
      RowOf(rows, "Zakum " + std::to_string(kBossListCapacity - 1));
  ASSERT_NE(last, -1);
  EXPECT_LT(last, kBossPanelHeight - 1) << "the last fight sits on the border";
  EXPECT_LT(RowOf(rows, " 1 "), RowOf(rows, "Name"));
}

// The column belongs to the grid, not to a fight: moving down in the second
// column stays in the second column. A fight with fewer difficulties is the one
// exception, and it doesn't lose the column.
TEST(BossSelectPanelTest, TheColumnIsHeldAcrossTheGridAndClampsToItsEnds) {
  std::unique_ptr<GameState> owner = WithBosses(/*two=*/true);
  GameState& state = *owner;
  BossSelectPanel panel(state);
  ASSERT_EQ(panel.selected_boss(), "balrog");
  panel.ChangeDifficulty(1);
  EXPECT_EQ(panel.selected_title(), "Normal Balrog");
  // Moving past the last difficulty stays on it, since the ladder has a top.
  panel.ChangeDifficulty(1);
  EXPECT_EQ(panel.selected_difficulty(), 1);

  // Zakum has only one difficulty, so its row falls back to it...
  panel.MoveCursor(1);
  EXPECT_EQ(panel.selected_title(), "Normal Zakum");
  EXPECT_EQ(panel.selected_difficulty(), 0);

  // ...and the column is still the second one on the way back.
  panel.MoveCursor(-1);
  EXPECT_EQ(panel.selected_title(), "Normal Balrog");
  EXPECT_EQ(panel.selected_difficulty(), 1);

  panel.ChangeDifficulty(-1);
  EXPECT_EQ(panel.selected_title(), "Easy Balrog");
  panel.ChangeDifficulty(-1);  // and a bottom
  EXPECT_EQ(panel.selected_difficulty(), 0);

  // Right on a row already at its hardest moves nothing, not even a column
  // past this row's end that Left would have to walk back through.
  panel.MoveCursor(1);
  panel.ChangeDifficulty(1);
  EXPECT_EQ(panel.selected_title(), "Normal Zakum");
  panel.MoveCursor(-1);
  EXPECT_EQ(panel.selected_title(), "Easy Balrog");

  // Opening the screen starts again on the easiest.
  panel.ChangeDifficulty(1);
  panel.Reset();
  EXPECT_EQ(panel.selected_title(), "Easy Balrog");
}

// Every difficulty of a fight is shown on its row, and the cursor is shown by
// lighting the cell rather than with a caret. Both panels keep a blank column
// inside each border.
TEST(BossSelectPanelTest, TheGridShowsEveryDifficultyAndLightsTheChosenOne) {
  std::unique_ptr<GameState> owner = WithBosses(/*two=*/true);
  GameState& state = *owner;
  BossSelectPanel panel(state);
  ftxui::Screen screen = ftxui::Screen::Create(ftxui::Dimension::Fixed(120),
                                               ftxui::Dimension::Fixed(16));
  ftxui::Render(screen, panel.Render());
  std::string out = screen.ToString();
  EXPECT_EQ(out.find(">"), std::string::npos) << "no caret";
  std::string balrog = ScreenRow(screen, 4);
  EXPECT_NE(balrog.find("Easy"), std::string::npos);
  EXPECT_NE(balrog.find("Normal"), std::string::npos)
      << "both columns stand there, whichever is chosen";
  EXPECT_NE(out.find("\033[7mEasy"), std::string::npos)
      << "the chosen cell is inverted";
  panel.ChangeDifficulty(1);
  ftxui::Screen moved = ftxui::Screen::Create(ftxui::Dimension::Fixed(120),
                                              ftxui::Dimension::Fixed(16));
  ftxui::Render(moved, panel.Render());
  out = moved.ToString();
  EXPECT_EQ(out.find("\033[7mEasy"), std::string::npos);
  EXPECT_NE(out.find("\033[7mNormal"), std::string::npos)
      << "Right lights the next column instead of replacing the name";
  std::string header = ScreenRow(screen, 2);
  EXPECT_NE(header.find("│ Name"), std::string::npos)
      << "a column of clearance";
  EXPECT_NE(header.find(" │"), std::string::npos) << "on both sides";
  EXPECT_NE(ScreenRow(screen, 4).find(" │"), std::string::npos)
      << "the detail panel too";
}

// Beating a boss at any difficulty counts as beating the boss: the difficulty
// next to the one that was beaten also reads Cleared and waits for the same
// reset.
TEST(BossSelectPanelTest, AClearOfOneDifficultyClosesTheOthers) {
  std::unique_ptr<GameState> owner = WithBosses(true);
  GameState& state = *owner;
  BossSelectPanel panel(state);
  ASSERT_EQ(panel.selected_boss(), "balrog") << "the smaller fight sorts first";
  state.character.RecordBossClear("balrog", "Normal",
                                  static_cast<int64_t>(std::time(nullptr)));

  // The cursor is still on Easy, which nobody has beaten.
  EXPECT_EQ(panel.selected()->name(), "Easy");
  EXPECT_FALSE(panel.selected_available());
  EXPECT_NE(Render(panel).find("Cleared"), std::string::npos);

  // The other fight on the list is unaffected.
  panel.MoveCursor(1);
  EXPECT_EQ(panel.selected_boss(), "zakum");
  EXPECT_TRUE(panel.selected_available());
}

// --- a difficulty that opens partway up the ladder ---

// With neither fight gated, the list is ordered by the easiest difficulty's HP,
// whatever the fight is called.
TEST(BossSelectPanelTest, TheListSortsByTheHpOfTheEasiestDifficulty) {
  std::unique_ptr<GameState> owner = WithBosses(/*two=*/true);
  GameState& state = *owner;
  BossSelectPanel small(state);
  EXPECT_EQ(small.selected_boss(), "balrog") << "100k against Zakum's 12.6M";
  // Raising his HP above Zakum's arms and body combined must move him below.
  state.MutateMobs([](auto& mobs) { mobs["balrog"].set_max_hp(20000000); });
  BossSelectPanel big(state);
  EXPECT_EQ(big.selected_boss(), "zakum");
  big.MoveCursor(1);
  EXPECT_EQ(big.selected_boss(), "balrog");
}

// Adds a Chaos difficulty to Zakum that is defined but not built, with a body
// large enough to need a 64-bit HP.
void AddChaosZakum(GameState& state) {
  state.MutateMobs([](auto& mobs) {
    mobs["chaos_zakum"] = BossMob("Chaos Zakum", 180, 84000000000LL, 100);
  });
  state.MutateBosses([](auto& bosses) {
    BossDifficulty* chaos = bosses["zakum"].add_difficulties();
    chaos->set_name("Chaos");
    chaos->set_coming_soon(true);
    AddPhase(chaos, "chaos_zakum", 1);
  });
}

// Dimming marks a fight that can't be entered, and this one never can at any
// level. The cursor takes priority: a selected cell is lit even when the fight
// is closed.
TEST(BossSelectPanelTest, AComingSoonFightIsDimAndNeverEnterable) {
  std::unique_ptr<GameState> owner = WithBosses();
  GameState& state = *owner;
  AddChaosZakum(state);
  LevelTo(state, 200);
  BossSelectPanel panel(state);
  EXPECT_FALSE(panel.selected_coming_soon()) << "Normal is built";

  auto render = [&panel]() {
    ftxui::Screen screen = ftxui::Screen::Create(ftxui::Dimension::Fixed(120),
                                                 ftxui::Dimension::Fixed(16));
    ftxui::Render(screen, panel.Render());
    return screen.ToString();
  };
  EXPECT_NE(render().find("\033[2m"), std::string::npos)
      << "Chaos is dimmed while the cursor is on Normal";

  panel.ChangeDifficulty(1);
  EXPECT_TRUE(panel.selected_coming_soon());
  EXPECT_EQ(render().find("\033[2m"), std::string::npos)
      << "and lit rather than dimmed once the cursor is on it";
}

// The three windows form one ring, and the screen opens on the grid.
TEST(BossSelectPanelTest, TabWalksTheThreeWindows) {
  std::unique_ptr<GameState> owner = WithBosses();
  GameState& state = *owner;
  BossSelectPanel panel(state);
  EXPECT_EQ(panel.focus(), BossPanel::kList);
  panel.SwitchPanel(1);
  EXPECT_EQ(panel.focus(), BossPanel::kFight);
  panel.SwitchPanel(1);
  EXPECT_EQ(panel.focus(), BossPanel::kOptions);
  panel.SwitchPanel(1);
  EXPECT_EQ(panel.focus(), BossPanel::kList);
  panel.SwitchPanel(-1);
  EXPECT_EQ(panel.focus(), BossPanel::kOptions);
  panel.Reset();
  EXPECT_EQ(panel.focus(), BossPanel::kList);
}

// Gives Zakum more details and rewards than its card has rows for: an unlock
// level and Arcane Force over the details, and twelve drops under them.
void CrowdZakum(GameState& state) {
  ItemPrototype shard;
  shard.set_name("Zakum's Soul Shard");
  state.MutateItems([&](auto& items) { items["zakums_soul_shard"] = shard; });
  state.MutateBosses([](auto& bosses) {
    BossDifficulty* normal = bosses["zakum"].mutable_difficulties(0);
    normal->set_unlock_level(50);
    normal->set_arcane_force(30);
    for (int i = 0; i < 12; ++i) {
      MobDrop* drop = normal->add_drops();
      drop->set_item("zakums_soul_shard");
      drop->set_per_kill(1.0 / (i + 1));
    }
  });
}

// A fight card with more details than fit scrolls them with a bar, while the
// rewards under them stay put. The arrows that scroll it don't move the grid's
// cursor, and they stop at both ends.
TEST(BossSelectPanelTest, TheFightCardScrollsItsDetails) {
  std::unique_ptr<GameState> owner = WithBosses(/*two=*/true);
  GameState& state = *owner;
  CrowdZakum(state);
  BossSelectPanel panel(state);
  // Zakum sorts first now, since Balrog unlocks later.
  ASSERT_EQ(panel.selected_boss(), "zakum");
  std::string top = Render(panel);
  // The bar is drawn only once something is below the window.
  EXPECT_NE(top.find("\u2503"), std::string::npos);
  EXPECT_NE(top.find("Level"), std::string::npos);
  EXPECT_EQ(top.find("Time Limit"), std::string::npos);
  EXPECT_NE(top.find("100%"), std::string::npos);

  panel.SwitchPanel(1);
  panel.MoveCursor(9);
  EXPECT_EQ(panel.selected_boss(), "zakum");
  std::string scrolled = Render(panel);
  EXPECT_NE(scrolled.find("Time Limit"), std::string::npos);
  EXPECT_NE(scrolled.find("100%"), std::string::npos);
  // Left and Right belong to the grid, and a card with the keys doesn't change
  // its column.
  panel.ChangeDifficulty(1);
  EXPECT_EQ(panel.selected_difficulty(), 0);

  panel.MoveCursor(1);
  EXPECT_EQ(Render(panel), scrolled);
  panel.MoveCursor(-20);
  EXPECT_EQ(Render(panel), top);
}

// The details go back to the top when the cursor moves: a fight with one phase
// has nothing to show at another fight's offset.
TEST(BossSelectPanelTest, MovingTheCursorPutsTheDetailsBackAtTheTop) {
  std::unique_ptr<GameState> owner = WithBosses();
  GameState& state = *owner;
  CrowdZakum(state);
  BossSelectPanel panel(state);
  std::string top = Render(panel);
  panel.SwitchPanel(1);
  panel.MoveCursor(5);
  ASSERT_NE(Render(panel), top);
  panel.SwitchPanel(-1);
  panel.MoveCursor(1);
  panel.MoveCursor(-1);
  EXPECT_EQ(Render(panel), top);
}

// The options row runs under both panels and keeps its space even when empty,
// so filling it doesn't move them.
TEST(BossSelectPanelTest, AnOptionsRowRunsUnderBothPanels) {
  std::unique_ptr<GameState> owner = WithBosses();
  GameState& state = *owner;
  BossSelectPanel panel(state);
  std::vector<std::string> rows = RenderRows(panel);
  int options = RowOf(rows, "Options");
  EXPECT_GT(options, RowOf(rows, "Bosses"));
  EXPECT_GT(options, RowOf(rows, "Rewards"));
  EXPECT_EQ(options, 25);
}

// A fight's name scrolls inside the grid's column instead of reaching the
// Difficulty beside it, whichever window has the keys.
TEST(BossSelectPanelTest, ALongFightNameSlidesUnderItsColumn) {
  std::unique_ptr<GameState> owner = WithBosses();
  GameState& state = *owner;
  state.MutateBosses([](auto& bosses) {
    bosses["zakum"].set_name("Zakum The Everlasting Flame");
  });
  BossSelectPanel panel(state);
  // The grid's first fight; the card beside it has room for the whole name.
  constexpr int kFirstFight = 4;
  std::string row = RenderRows(panel)[kFirstFight];
  EXPECT_NE(row.find("Zakum The Everlasting"), std::string::npos);
  EXPECT_EQ(row.find("Flame"), std::string::npos);
  // Past the pause at the start and the 750ms scroll.
  std::chrono::steady_clock::time_point slid =
      kHead + std::chrono::milliseconds(2200);
  EXPECT_NE(RenderRows(panel, 32, slid)[kFirstFight].find("Flame"),
            std::string::npos);
  panel.SwitchPanel(2);
  EXPECT_NE(RenderRows(panel, 32, slid)[kFirstFight].find("Flame"),
            std::string::npos);
}

// Void drops dims the equips it won't deal and nothing else. Under Practice the
// switch itself is dimmed, since there is nothing left to void.
TEST(BossSelectPanelTest, VoidDropsDimsOnlyTheEquips) {
  std::unique_ptr<GameState> owner = WithBosses();
  GameState& state = *owner;
  EquipPrototype mark;
  mark.set_name("Mark");
  state.MutateEquips([&](auto& equips) { equips["mark"] = mark; });
  ItemPrototype shard;
  shard.set_name("Shard");
  state.MutateItems([&](auto& items) { items["shard"] = shard; });
  state.MutateBosses([](auto& bosses) {
    BossDifficulty* normal = bosses["zakum"].mutable_difficulties(0);
    normal->set_meso(3062500);
    MobDrop* equip_drop = normal->add_drops();
    equip_drop->set_equip("mark");
    equip_drop->set_per_kill(0.5);
    MobDrop* item_drop = normal->add_drops();
    item_drop->set_item("shard");
    item_drop->set_per_kill(1.0);
  });
  BossSelectPanel panel(state);
  EXPECT_FALSE(PixelOf(RenderScreen(panel), " Mark").dim);

  state.account.SetVoidBossDrops(true);
  EXPECT_TRUE(PixelOf(RenderScreen(panel), " Mark").dim);
  EXPECT_FALSE(PixelOf(RenderScreen(panel), " Shard").dim);
  EXPECT_FALSE(PixelOf(RenderScreen(panel), "Meso").dim);
  EXPECT_FALSE(PixelOf(RenderScreen(panel), "Void drops").dim);

  state.boss_options.set_practice(true);
  EXPECT_TRUE(PixelOf(RenderScreen(panel), "Void drops").dim);
}

// The list, the detail panel beside it and the options row are each fitted to
// their own rows.
TEST(BossSelectPanelTest, NoPanelWeldsARowToItsRightBorder) {
  std::unique_ptr<GameState> owner = WithBosses(/*two=*/true);
  BossSelectPanel panel(*owner);
  EXPECT_TRUE(RowsTouchingTheRightBorder(panel.Render(kHead)).empty());
  panel.SwitchPanel(1);
  EXPECT_TRUE(RowsTouchingTheRightBorder(panel.Render(kHead)).empty());
}
// The Liberation sits last on its page, as one difficulty, and its card lists
// the fights in order with their handicaps. Won, it reads as done.
TEST(BossSelectPanelTest, TheLiberationListsItsFights) {
  std::unique_ptr<GameState> owner = WithBosses();
  GameState& state = *owner;
  LevelTo(state, kLiberationLevel);
  BossSelectPanel panel(state);
  panel.MoveCursor(-1);  // the tab row
  for (int i = 1; i < kLiberationPage; ++i) {
    panel.ChangeDifficulty(1);
  }
  panel.MoveCursor(-1);  // up from the tabs: the page's last row
  ASSERT_TRUE(panel.selected_liberation());
  EXPECT_EQ(panel.selected_title(), "Genesis Liberation");
  EXPECT_TRUE(panel.selected_available());
  std::string out = Render(panel);
  EXPECT_NE(out.find("1 Normal arkarium"), std::string::npos) << out;
  EXPECT_NE(out.find("FD -75%, weapon only"), std::string::npos) << out;
  EXPECT_NE(out.find("HP -25%, FD +10%"), std::string::npos) << out;
  EXPECT_NE(out.find("Available"), std::string::npos);

  state.character.RecordDefeat(kLiberationKey);
  EXPECT_FALSE(panel.selected_available());
  EXPECT_NE(Render(panel).find("Liberated"), std::string::npos);
}

}  // namespace
}  // namespace ms
