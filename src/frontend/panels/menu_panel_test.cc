#include "src/frontend/panels/menu_panel.h"

#include <gtest/gtest.h>

#include <string>
#include <utility>
#include <vector>

#include "ftxui/dom/elements.hpp"
#include "ftxui/screen/screen.hpp"
#include "src/combat/boss/battle_analysis.h"
#include "src/frontend/testing/screen_text.h"
#include "src/frontend/types.h"
#include "src/game_state.h"

namespace ms {
namespace {

// The levels the gated entries appear at. Written out rather than read from the
// progression table, so moving a gate is something the test notices.
constexpr int kBossLevel = 110;
constexpr int kSymbolsLevel = 200;
constexpr int kLegionLevel = 150;

GameState EmptyState() {
  return GameState({}, {}, {}, {}, {});
}

void LevelTo(GameState& state, int level) {
  while (state.character.proto().level() < level) {
    state.character.LevelUp();
  }
}

void ReachSymbols(GameState& state) {
  LevelTo(state, kSymbolsLevel);
}

std::string Render(const MenuPanel& panel) {
  // Wide enough for the whole row. A narrower screen would cut off its end.
  ftxui::Screen screen = ftxui::Screen::Create(ftxui::Dimension::Fixed(70),
                                               ftxui::Dimension::Fixed(3));
  ftxui::Render(screen, panel.Render());
  return screen.ToString();
}

// The box as plain characters. The tests check its text and where its border
// lands, and ToString puts a style escape between the two.
std::string RenderBox(const MenuPanel& panel) {
  ftxui::Screen screen = ftxui::Screen::Create(ftxui::Dimension::Fixed(20),
                                               ftxui::Dimension::Fixed(5));
  ftxui::Render(screen, panel.RenderBox());
  return ScreenText(screen);
}

// Puts the cursor on `entry` and opens its box, as pressing Enter on it does.
void OpenBoxOn(MenuPanel& panel, MenuEntry entry) {
  while (panel.selected() != entry) {
    panel.MoveCursor(1);
  }
  panel.OpenBox(entry);
}

// Analysis is at the left end from the start, and everything else appears
// between it and Settings as its gate opens.
TEST(MenuPanelTest, EntriesArriveBetweenAnalysisAndSettings) {
  GameState state = EmptyState();
  BattleAnalysis analysis;
  int focus = kMenuPanel;
  MenuPanel panel(state, analysis, focus);
  std::string early = Render(panel);
  EXPECT_NE(early.find("Analysis"), std::string::npos);
  EXPECT_NE(early.find("Settings"), std::string::npos);
  EXPECT_EQ(early.find("Dailies"), std::string::npos);

  LevelTo(state, kBossLevel);
  std::string later = Render(panel);
  EXPECT_LT(later.find("Analysis"), later.find("Dailies"));
  EXPECT_LT(later.find("Dailies"), later.find("Settings"));
}

// Characters opens a box: Switch from the start, and Legion under it once the
// account reaches the Legion.
TEST(MenuPanelTest, CharactersHoldsSwitchThenLegion) {
  GameState state = EmptyState();
  BattleAnalysis analysis;
  int focus = kMenuPanel;
  MenuPanel panel(state, analysis, focus);
  LevelTo(state, kLegionLevel - 1);
  OpenBoxOn(panel, MenuEntry::kCharacters);
  std::string box = RenderBox(panel);
  EXPECT_NE(box.find("Switch"), std::string::npos) << box;
  EXPECT_EQ(box.find("Legion"), std::string::npos) << box;
  EXPECT_EQ(panel.CharactersEntries(),
            (std::vector<CharactersEntry>{CharactersEntry::kSwitch,
                                          CharactersEntry::kAchievements}))
      << "Achievements isn't gated";

  LevelTo(state, kLegionLevel);
  box = RenderBox(panel);
  EXPECT_LT(box.find("Switch"), box.find("Legion")) << box;
  EXPECT_EQ(panel.CharactersEntries(),
            (std::vector<CharactersEntry>{CharactersEntry::kSwitch,
                                          CharactersEntry::kLegion,
                                          CharactersEntry::kAchievements}));
}

// The row holds only the entries: no brackets, two columns between them, and a
// blank column inside each border.
TEST(MenuPanelTest, TheEntriesSitTwoColumnsApart) {
  GameState state = EmptyState();
  ReachSymbols(state);
  BattleAnalysis analysis;
  int focus = kMenuPanel;
  MenuPanel panel(state, analysis, focus);
  ftxui::Screen screen = ftxui::Screen::Create(ftxui::Dimension::Fixed(60),
                                               ftxui::Dimension::Fixed(3));
  ftxui::Render(screen, ftxui::hbox({panel.Render(), ftxui::filler()}));
  EXPECT_NE(ScreenRow(screen, 1).find(
                "│ Analysis  Dailies  Multiplayer  Characters  Settings │"),
            std::string::npos);
}

TEST(MenuPanelTest, TheCursorWrapsAndPicksAnEntry) {
  GameState state = EmptyState();
  LevelTo(state, kBossLevel);
  BattleAnalysis analysis;
  int focus = kMenuPanel;
  MenuPanel panel(state, analysis, focus);
  EXPECT_EQ(panel.selected(), MenuEntry::kAnalysis);
  panel.MoveCursor(1);
  EXPECT_EQ(panel.selected(), MenuEntry::kDailies);
  panel.MoveCursor(1);
  EXPECT_EQ(panel.selected(), MenuEntry::kMultiplayer);
  panel.MoveCursor(1);
  EXPECT_EQ(panel.selected(), MenuEntry::kCharacters);
  panel.MoveCursor(1);
  EXPECT_EQ(panel.selected(), MenuEntry::kSettings);
  // Off the end and back to the start.
  panel.MoveCursor(1);
  EXPECT_EQ(panel.selected(), MenuEntry::kAnalysis);
  panel.MoveCursor(-1);
  EXPECT_EQ(panel.selected(), MenuEntry::kSettings);
}

// The cursor is an index, and new entries appear to the right of Analysis, so
// the cursor stays on the entry the player left it on.
TEST(MenuPanelTest, AnArrivingEntryLeavesTheCursorWhereItWas) {
  GameState state = EmptyState();
  BattleAnalysis analysis;
  int focus = kMenuPanel;
  MenuPanel panel(state, analysis, focus);
  EXPECT_EQ(panel.selected(), MenuEntry::kAnalysis);
  LevelTo(state, kBossLevel);
  EXPECT_EQ(panel.selected(), MenuEntry::kAnalysis);
}

// Switching to a lower character takes entries away under the cursor, which is
// drawn on the last one left; the first Left leaves it.
TEST(MenuPanelTest, ALeavingEntryLeavesNoDeadPress) {
  GameState state = EmptyState();
  LevelTo(state, kBossLevel);
  BattleAnalysis analysis;
  int focus = kMenuPanel;
  MenuPanel panel(state, analysis, focus);
  panel.MoveCursor(-1);
  ASSERT_EQ(panel.selected(), MenuEntry::kSettings);
  GameState fresh = EmptyState();
  state.character.RestoreFrom(fresh.character.ToProto(), state.equips,
                              state.items);
  ASSERT_EQ(panel.selected(), MenuEntry::kSettings);
  panel.MoveCursor(-1);
  EXPECT_NE(panel.selected(), MenuEntry::kSettings);
}

// Each Dailies row is gold until the player has opened it, like a new tab, and
// Dailies itself is gold while any of its rows is.
TEST(MenuPanelTest, DailiesIsGoldUntilEveryRowHasBeenOpened) {
  GameState state = EmptyState();
  ReachSymbols(state);
  BattleAnalysis analysis;
  int focus = kCharPanel;  // unfocused, so nothing is inverted
  MenuPanel panel(state, analysis, focus);

  // After the border, the blank column, Analysis and the gap after it.
  constexpr int kDailiesColumn = 12;
  auto dailies_color = [&] {
    ftxui::Screen screen = ftxui::Screen::Create(ftxui::Dimension::Fixed(50),
                                                 ftxui::Dimension::Fixed(3));
    ftxui::Render(screen, panel.Render());
    EXPECT_EQ(screen.PixelAt(kDailiesColumn, 1).character, "D");
    return screen.PixelAt(kDailiesColumn, 1).foreground_color;
  };
  // A box row's first letter, flush right on a wide screen as the corner
  // draws it.
  auto row_color = [&](int row) {
    ftxui::Screen screen = ftxui::Screen::Create(ftxui::Dimension::Fixed(60),
                                                 ftxui::Dimension::Fixed(5));
    ftxui::Render(screen, ftxui::hbox({ftxui::filler(), panel.RenderBox()}));
    ScreenPos at = FindOnScreen(screen, row == 0 ? "Boss" : "Symbols");
    EXPECT_GE(at.x, 0);
    return screen.PixelAt(at.x, at.y).foreground_color;
  };
  ftxui::Color gold = dailies_color();
  OpenBoxOn(panel, MenuEntry::kDailies);
  EXPECT_EQ(row_color(0), gold);
  EXPECT_EQ(row_color(1), gold);

  state.account.MarkSeen(MenuPanel::seen_key(DailiesEntry::kBoss));
  EXPECT_EQ(dailies_color(), gold) << "Symbols is still new";
  EXPECT_NE(row_color(0), gold);
  EXPECT_EQ(row_color(1), gold);

  state.account.MarkSeen(MenuPanel::seen_key(DailiesEntry::kSymbols));
  EXPECT_NE(dailies_color(), gold);
  EXPECT_NE(row_color(1), gold);
}

// Legion is gold, and Characters with it, until the player opens it once, so a
// player who passed its level before it existed still finds it.
TEST(MenuPanelTest, CharactersIsGoldUntilLegionHasBeenOpened) {
  GameState state = EmptyState();
  LevelTo(state, kLegionLevel);
  BattleAnalysis analysis;
  int focus = kCharPanel;  // unfocused, so nothing is inverted
  MenuPanel panel(state, analysis, focus);
  auto color_of = [&](const std::string& label, int width) {
    ftxui::Screen screen = ftxui::Screen::Create(ftxui::Dimension::Fixed(width),
                                                 ftxui::Dimension::Fixed(5));
    ftxui::Render(screen, ftxui::hbox({ftxui::filler(), panel.RenderBox()}));
    ScreenPos at = FindOnScreen(screen, label);
    EXPECT_GE(at.x, 0) << label;
    return screen.PixelAt(at.x, at.y).foreground_color;
  };
  auto characters_color = [&] {
    ftxui::Screen screen = ftxui::Screen::Create(ftxui::Dimension::Fixed(60),
                                                 ftxui::Dimension::Fixed(3));
    ftxui::Render(screen, panel.Render());
    ScreenPos at = FindOnScreen(screen, "Characters");
    EXPECT_GE(at.x, 0);
    return screen.PixelAt(at.x, at.y).foreground_color;
  };
  ftxui::Color gold = characters_color();
  OpenBoxOn(panel, MenuEntry::kCharacters);
  EXPECT_EQ(color_of("Legion", 60), gold);
  EXPECT_NE(color_of("Switch", 60), gold) << "Switch is never news";

  state.account.MarkSeen(MenuPanel::seen_key(CharactersEntry::kLegion));
  EXPECT_NE(color_of("Legion", 60), gold);
  panel.CloseBox();
  EXPECT_NE(characters_color(), gold);
}

// The box is titled with the entry that opened it and lists where it leads.
TEST(MenuPanelTest, TheBoxIsTitledByTheEntryThatRaisedIt) {
  GameState state = EmptyState();
  BattleAnalysis analysis;
  int focus = kMenuPanel;
  MenuPanel panel(state, analysis, focus);
  EXPECT_FALSE(panel.box_open());

  OpenBoxOn(panel, MenuEntry::kSettings);
  EXPECT_TRUE(panel.box_open());
  EXPECT_EQ(panel.box_entry(), MenuEntry::kSettings);
  EXPECT_EQ(panel.box_cursor(), -1);
  std::string settings = RenderBox(panel);
  EXPECT_NE(settings.find("Settings"), std::string::npos);
  EXPECT_NE(settings.find("Jukebox"), std::string::npos);
  EXPECT_NE(settings.find("Keybinds"), std::string::npos);

  OpenBoxOn(panel, MenuEntry::kAnalysis);
  EXPECT_EQ(panel.box_entry(), MenuEntry::kAnalysis);
  std::string box = RenderBox(panel);
  EXPECT_NE(box.find("Analysis"), std::string::npos);
  EXPECT_NE(box.find("Start"), std::string::npos);
  EXPECT_NE(box.find("View"), std::string::npos);
}

// The box marks its cursor with a caret, as every other dropdown does, and
// leaves room for it. A box measured from the label alone loses its right
// border, which the panel is laid out from.
TEST(MenuPanelTest, TheBoxCaretsItsCursorAndIsWideEnoughForIt) {
  GameState state = EmptyState();
  BattleAnalysis analysis;
  int focus = kMenuPanel;
  MenuPanel panel(state, analysis, focus);
  OpenBoxOn(panel, MenuEntry::kSettings);
  EXPECT_EQ(RenderBox(panel).find("> "), std::string::npos)
      << "the cursor is still out on the entry the box came from";

  panel.MoveBoxCursor(1);
  while (panel.box_cursor() != 0) {
    panel.MoveBoxCursor(1);
  }
  std::string box = RenderBox(panel);
  // The border after the row, which a box measured a column short would lose:
  // the caret pushes the widest row out and the panel is laid out from that
  // edge. Keybinds is the widest entry, so every row is padded to it.
  EXPECT_NE(box.find("│> Jukebox  │"), std::string::npos);
  EXPECT_NE(box.find("│  Keybinds │"), std::string::npos);
  EXPECT_NE(box.find("│  Options  │"), std::string::npos);
}

// The entry reads Stop while the tool is measuring, so one row both starts and
// stops it.
TEST(MenuPanelTest, TheAnalysisEntryReadsStopWhileItRuns) {
  GameState state = EmptyState();
  BattleAnalysis analysis;
  int focus = kMenuPanel;
  MenuPanel panel(state, analysis, focus);
  OpenBoxOn(panel, MenuEntry::kAnalysis);
  ASSERT_NE(RenderBox(panel).find("Start"), std::string::npos);

  analysis.Start();
  std::string running = RenderBox(panel);
  EXPECT_NE(running.find("Stop"), std::string::npos);
  EXPECT_EQ(running.find("Start"), std::string::npos);

  // With a stop pending it reads Start again, so one more press undoes it.
  analysis.Stop();
  EXPECT_NE(RenderBox(panel).find("Start"), std::string::npos);
}

// The box sits above the menu row, so Up moves into it and Down comes back out.
// The entry the box opened from loses the highlight while the box has the
// cursor.
TEST(MenuPanelTest, TheBoxAndTheMenuRowShareOneCursor) {
  GameState state = EmptyState();
  BattleAnalysis analysis;
  int focus = kMenuPanel;
  MenuPanel panel(state, analysis, focus);
  OpenBoxOn(panel, MenuEntry::kSettings);
  // Up enters the box from the bottom, so the entry nearest the row comes
  // first.
  panel.MoveBoxCursor(1);
  EXPECT_EQ(panel.box_cursor(), 2);
  EXPECT_EQ(panel.selected_settings_entry(), SettingsEntry::kOptions);
  panel.MoveBoxCursor(1);
  EXPECT_EQ(panel.box_cursor(), 1);
  EXPECT_EQ(panel.selected_settings_entry(), SettingsEntry::kKeybinds);
  panel.MoveBoxCursor(1);
  EXPECT_EQ(panel.box_cursor(), 0);
  EXPECT_EQ(panel.selected_settings_entry(), SettingsEntry::kJukebox);
  panel.MoveBoxCursor(1);
  EXPECT_EQ(panel.box_cursor(), -1);

  // Down from the row wraps to the top of the box.
  panel.MoveBoxCursor(-1);
  EXPECT_EQ(panel.box_cursor(), 0);
  panel.CloseBox();
  EXPECT_FALSE(panel.box_open());
  EXPECT_EQ(panel.box_cursor(), -1);
}

// The Multiplayer box lists Players above Party, so Up from the row reaches
// Party first.
TEST(MenuPanelTest, TheMultiplayerBoxWalksBothOfItsRows) {
  GameState state = EmptyState();
  LevelTo(state, kBossLevel);
  BattleAnalysis analysis;
  int focus = kMenuPanel;
  MenuPanel panel(state, analysis, focus);
  OpenBoxOn(panel, MenuEntry::kMultiplayer);
  panel.MoveBoxCursor(1);
  EXPECT_EQ(panel.box_cursor(), 1);
  EXPECT_EQ(panel.selected_multiplayer_entry(), MultiplayerEntry::kParty);
  panel.MoveBoxCursor(1);
  EXPECT_EQ(panel.box_cursor(), 0);
  EXPECT_EQ(panel.selected_multiplayer_entry(), MultiplayerEntry::kPlayers);
  panel.MoveBoxCursor(1);
  EXPECT_EQ(panel.box_cursor(), -1);
}

// The Analysis box has two rows, so the cursor's ring has three stops and Start
// is the bottom one.
TEST(MenuPanelTest, TheAnalysisBoxWalksBothOfItsRows) {
  GameState state = EmptyState();
  BattleAnalysis analysis;
  int focus = kMenuPanel;
  MenuPanel panel(state, analysis, focus);
  OpenBoxOn(panel, MenuEntry::kAnalysis);
  panel.MoveBoxCursor(1);
  EXPECT_EQ(panel.box_cursor(), 1);
  EXPECT_EQ(panel.selected_analysis_entry(), AnalysisEntry::kView);
  panel.MoveBoxCursor(1);
  EXPECT_EQ(panel.box_cursor(), 0);
  EXPECT_EQ(panel.selected_analysis_entry(), AnalysisEntry::kStartStop);
  panel.MoveBoxCursor(1);
  EXPECT_EQ(panel.box_cursor(), -1);
}

// The first column `text` appears in when drawn flush right, as the corner lays
// out the menu and its box, or -1.
int ColumnOf(ftxui::Element element, const std::string& text) {
  ftxui::Screen screen = ftxui::Screen::Create(ftxui::Dimension::Fixed(60),
                                               ftxui::Dimension::Fixed(6));
  ftxui::Render(screen, ftxui::hbox({ftxui::filler(), std::move(element)}));
  return FindOnScreen(screen, text).x;
}

// The columns of the open box's top-left and top-right corners.
int BoxColumn(const MenuPanel& panel) {
  return ColumnOf(panel.RenderBox(), "╭");
}

int BoxRightColumn(const MenuPanel& panel) {
  return ColumnOf(panel.RenderBox(), "╮");
}

// The column where `word` starts on the menu row.
int WordColumn(const MenuPanel& panel, const std::string& word) {
  return ColumnOf(panel.Render(), word);
}

// The box hangs from the word that opened it, not from the screen corner, and
// since it is wider than the word it overhangs both sides evenly.
TEST(MenuPanelTest, TheBoxIsCentredOnTheWordThatOpenedIt) {
  GameState state = EmptyState();
  LevelTo(state, kBossLevel);
  BattleAnalysis analysis;
  int focus = kMenuPanel;
  MenuPanel panel(state, analysis, focus);

  OpenBoxOn(panel, MenuEntry::kAnalysis);
  int word = WordColumn(panel, "Analysis");
  ASSERT_GE(word, 0);
  int word_end = word + static_cast<int>(std::string("Analysis").size()) - 1;
  int box = BoxColumn(panel);
  int box_end = BoxRightColumn(panel);
  ASSERT_GT(box_end, box);
  EXPECT_LT(box, word);
  EXPECT_GT(box_end, word_end);
  // Same centre to the column: the two overhangs match.
  EXPECT_EQ(box + box_end, word + word_end);
}

// The last entry's box would hang off the right of the screen, so it is pulled
// back to the edge instead of being cut.
TEST(MenuPanelTest, TheLastEntrysBoxStopsAtTheEdge) {
  GameState state = EmptyState();
  LevelTo(state, kBossLevel);
  BattleAnalysis analysis;
  int focus = kMenuPanel;
  MenuPanel panel(state, analysis, focus);

  OpenBoxOn(panel, MenuEntry::kSettings);
  EXPECT_EQ(panel.BoxRightMargin(), 0);
  int word = WordColumn(panel, "Settings");
  ASSERT_GE(word, 0);
  // Still over the word, just pushed left of centre by the edge.
  EXPECT_LT(BoxColumn(panel), word);
  EXPECT_GT(BoxColumn(panel), 0);

  // BoxWidth must match the drawn box. The margin is computed from it, so a box
  // measured a column narrow would be placed a column too far right and lose
  // its border off the panel's edge.
  EXPECT_EQ(BoxRightColumn(panel) - BoxColumn(panel) + 1, panel.BoxWidth());
}

// The list and the box are measured separately, so both are checked for the
// margin.
TEST(MenuPanelTest, NeitherTheListNorABoxWeldsARowToItsBorder) {
  GameState state = EmptyState();
  ReachSymbols(state);
  BattleAnalysis analysis;
  int focus = kMenuPanel;
  MenuPanel panel(state, analysis, focus);
  EXPECT_TRUE(RowsTouchingTheRightBorder(panel.Render()).empty());
  OpenBoxOn(panel, MenuEntry::kDailies);
  EXPECT_TRUE(RowsTouchingTheRightBorder(panel.RenderBox()).empty());
}

// Dailies arrives with Boss, the first of its rows, and Symbols joins it below
// at its level, whatever the job.
TEST(MenuPanelTest, TheDailiesBoxGrowsAsItsRowsUnlock) {
  GameState state = EmptyState();
  LevelTo(state, kBossLevel);
  BattleAnalysis analysis;
  int focus = kMenuPanel;
  MenuPanel panel(state, analysis, focus);
  OpenBoxOn(panel, MenuEntry::kDailies);
  // Flush right on a wide screen, as the corner draws it: Dailies sits far
  // enough from the edge that its margin would squeeze the box in RenderBox's.
  auto render = [&] {
    ftxui::Screen screen = ftxui::Screen::Create(ftxui::Dimension::Fixed(60),
                                                 ftxui::Dimension::Fixed(5));
    ftxui::Render(screen, ftxui::hbox({ftxui::filler(), panel.RenderBox()}));
    return ScreenText(screen);
  };
  std::string boss_only = render();
  EXPECT_NE(boss_only.find("Boss"), std::string::npos);
  EXPECT_EQ(boss_only.find("Symbols"), std::string::npos);
  panel.MoveBoxCursor(1);
  EXPECT_EQ(panel.selected_dailies_entry(), DailiesEntry::kBoss);

  LevelTo(state, kSymbolsLevel - 1);
  EXPECT_EQ(render().find("Symbols"), std::string::npos)
      << "not before its level";
  ReachSymbols(state);
  std::string both = render();
  ASSERT_NE(both.find("Symbols"), std::string::npos);
  EXPECT_LT(both.find("Boss"), both.find("Symbols"));
  EXPECT_EQ(BoxRightColumn(panel) - BoxColumn(panel) + 1, panel.BoxWidth());
}
}  // namespace
}  // namespace ms
