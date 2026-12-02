/* The menu pinned to the bottom-right corner, leading to everything that isn't
 * a panel of its own.
 *
 * It replaces the hotkeys tip at the level the tip retires, so the corner is
 * never empty and never holds both. Entries sit in one row. Left and Right move
 * between them, and Enter opens the one under the cursor.
 *
 * Entries appear as the character reaches them, and the row is laid out from
 * the right. Settings holds the corner from the start so the panel is never
 * empty, and Analysis is always at the left end.
 *
 * Every entry opens a box above the corner listing where it leads. There is
 * one box whichever entry opened it, so all entries behave alike and the panel
 * has one cursor.
 */
#ifndef MS_SRC_FRONTEND_PANELS_MENU_PANEL_H_
#define MS_SRC_FRONTEND_PANELS_MENU_PANEL_H_

#include <functional>
#include <string>
#include <vector>

#include "ftxui/component/component.hpp"
#include "ftxui/dom/elements.hpp"
#include "src/combat/boss/battle_analysis.h"
#include "src/game_state.h"

namespace ms {

// What the menu can open, in drawing order from left to right.
enum class MenuEntry {
  kAnalysis,
  kDailies,
  kMultiplayer,
  kCharacters,
  kSettings,
};

// The Settings box, top to bottom. Jukebox appears only in a build with music
// (see kAudioEnabled).
enum class SettingsEntry {
  kJukebox,
  kKeybinds,
  kOptions,
  // The browser build's only way to back a save up, or bring one in from the
  // desktop game.
  kExportSave,
  kImportSave,
};

// The Dailies box, top to bottom. Each row appears as its own feature unlocks,
// so the box can hold Boss alone.
enum class DailiesEntry {
  kBoss,
  kSymbols,
};

// The Characters box, top to bottom. Legion appears at its own account level,
// so the box can hold Switch alone.
enum class CharactersEntry {
  kSwitch,
  kLegion,
  kAchievements,
};

// The Multiplayer box, top to bottom.
enum class MultiplayerEntry {
  kPlayers,
  kParty,
};

// The Analysis box, top to bottom. The first entry starts or stops the
// measurement, whichever the tool isn't already doing.
enum class AnalysisEntry {
  kStartStop,
  kView,
};

class MenuPanel {
 public:
  // Rows the panel takes on screen, borders included.
  static constexpr int kHeight = 3;

  MenuPanel(const GameState& state, const BattleAnalysis& analysis,
            int& panel_focus);

  // Moves the cursor `delta` entries, wrapping at the ends.
  void MoveCursor(int delta);
  ftxui::Element Render() const;
  // The entry under the cursor. Analysis for a character with nothing else yet,
  // since every character has it.
  MenuEntry selected() const;
  // on_open fires when the player presses Enter while the panel has focus.
  ftxui::Component MakeComponent(std::function<void(MenuEntry)> on_open);

  // Opens the box listing where `entry` leads, drawn above the panel over
  // whatever is behind it. It opens with the cursor still on the menu row, and
  // the player presses Up to enter it.
  void OpenBox(MenuEntry entry);
  void CloseBox();
  bool box_open() const {
    return box_open_;
  }
  // The entry the open box belongs to. Meaningless while the box is closed.
  MenuEntry box_entry() const {
    return box_entry_;
  }
  // Moves the cursor `delta` stops up the box. The menu row is a stop in the
  // same ring, so the cursor leaves the box the way it came in.
  void MoveBoxCursor(int delta);
  // The entry the cursor is on, or -1 while it is still on the menu row.
  int box_cursor() const {
    return box_cursor_;
  }
  // Columns between the right edge of the open box and the right edge of the
  // panel. RenderBox() already applies it. A caller placing the box itself
  // reads it here.
  int BoxRightMargin() const;
  // The width of the open box, borders included. The margin above is computed
  // from it, so it must match what RenderBox draws.
  int BoxWidth() const;
  // The Settings entries in this build, top to bottom.
  static std::vector<SettingsEntry> SettingsEntries();
  SettingsEntry selected_settings_entry() const;
  // The Dailies rows this character has, top to bottom.
  std::vector<DailiesEntry> DailiesEntries() const;
  DailiesEntry selected_dailies_entry() const;
  // The Characters rows this account has, top to bottom.
  std::vector<CharactersEntry> CharactersEntries() const;
  CharactersEntry selected_characters_entry() const;
  MultiplayerEntry selected_multiplayer_entry() const;
  AnalysisEntry selected_analysis_entry() const;
  ftxui::Element RenderBox() const;

  // The save key that turns off a Dailies row's gold once the player has
  // opened it. Dailies itself is gold while any of its rows is.
  static const char* seen_key(DailiesEntry entry);
  // The same for a Characters row; empty for Switch, which is never news.
  static const char* seen_key(CharactersEntry entry);

 private:
  // Whether the Dailies row is still gold.
  bool IsNew(DailiesEntry entry) const;
  bool IsNew(CharactersEntry entry) const;

  // The entries this character has, left to right. Computed each time instead
  // of stored, because a new one can appear on a level-up the panel isn't told
  // about.
  std::vector<MenuEntry> Entries() const;

  // What `entry`'s box lists, top to bottom.
  std::vector<std::string> BoxEntries(MenuEntry entry) const;

  // One row of the open box, caret included. The render draws this and BoxWidth
  // measures it, so the box is never a column short.
  static std::string BoxRow(const std::string& entry, bool on_cursor = false);

  const GameState& state_;
  const BattleAnalysis& analysis_;
  int& panel_focus_;
  bool box_open_ = false;
  MenuEntry box_entry_ = MenuEntry::kSettings;
  // The box entry under the cursor, or -1 for the menu row below it.
  int box_cursor_ = -1;
  // The entry under the cursor, as an index into Entries(). An index rather
  // than a MenuEntry because entries appear to the right of Analysis, so the
  // cursor stays where the player left it.
  int cursor_ = 0;
};

}  // namespace ms

#endif  // MS_SRC_FRONTEND_PANELS_MENU_PANEL_H_
