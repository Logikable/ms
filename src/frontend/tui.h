/* Tui owns the ftxui event loop and all panel and component state for one game
 * session. Construct it with a GameState, then call Run(), which blocks until
 * the player leaves. TuiController holds the screen-state logic; Tui handles
 * the ftxui component tree and rendering.
 *
 * Two pieces of session bookkeeping live here too, because the loop knows when
 * the player has left. SavePolicy saves the game on the way out of Run(),
 * however that happened (the quit dialog, Ctrl+C, a closed window).
 * ProgressWatcher detects the level and job changes that raise a card.
 */
#ifndef MS_SRC_FRONTEND_TUI_H_
#define MS_SRC_FRONTEND_TUI_H_

#include <atomic>
#include <chrono>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <vector>

#include "ftxui/component/component.hpp"
#include "ftxui/component/screen_interactive.hpp"
#include "src/audio/music_director.h"
#include "src/audio/music_player.h"
#include "src/combat/boss/battle_analysis.h"
#include "src/combat/fight.h"
#include "src/combat/offline.h"
#include "src/frontend/celebration.h"
#include "src/frontend/controller/tui_controller.h"
#include "src/frontend/keybinds.h"
#include "src/frontend/main_layout.h"
#include "src/frontend/panels/combat_panel.h"
#include "src/frontend/progress_watcher.h"
#include "src/frontend/screens/inspect/skill_inspect_panel.h"
#include "src/game_state.h"
#include "src/item/equip_instance.h"
#include "src/multiplayer/session.h"
#include "src/protos/reload_note.pb.h"
#include "src/save/save.h"

namespace ms {

class Tui {
 public:
  // `save_path` is where the game is saved; empty turns saving off, which is
  // how the workbench avoids touching a player's file. `server` is host:port;
  // empty means single-player. With `bgm` false the null sound device is used,
  // which the game treats the same as a machine with no sound card.
  Tui(GameState& state, std::string save_path = "", std::string server = "",
      bool bgm = true);
  // Shows the card with what the character earned while the game was closed.
  // Called before Run(), so the player sees it first. A report not worth a card
  // shows nothing.
  void ShowOfflineReport(OfflineReport report);
  // Carries on the Battle Analysis an automatic reload interrupted. Only for
  // the character it was measuring.
  void ResumeAnalysis(const AnalysisProgress& progress);
  void Run();

 private:
  void BuildComponents();
  ftxui::Component MakeRoot(ftxui::ScreenInteractive& screen);
  ftxui::Element RenderFrame();
  ftxui::Element RenderMultiSell();
  ftxui::Element RenderScreen();
  // Open dropdown over the main layout, or null.
  ftxui::Element OpenMenu(const MainWidths& widths);
  ftxui::Element RenderMain();
  ftxui::Element RenderExpandedPanel();
  ftxui::Element OverMain(ftxui::Element dialog);
  ftxui::Element ApAllocDialog();
  ftxui::Element SkillLearnDialog();
  ftxui::Element JobAdvanceDialog();
  ftxui::Element TradeAmountDialog();
  ftxui::Element BankAmountDialog();
  ftxui::Element RenderBankInspect();
  ftxui::Element TradeItemAmountDialog();
  ftxui::Element TradeConfirmDialog();
  ftxui::Element RenderTradeInspect();
  ftxui::Element QuitDialog();
  ftxui::Element HyperResetDialog();
  ftxui::Element VMatrixResetDialog();
  ftxui::Element PresetMoveDialog();
  ftxui::Element AbilityRerollDialog();
  ftxui::Element BuffBuyDialog();
  ftxui::Element RenderMenuBox();
  ftxui::Element RenderParty();
  ftxui::Element RenderPlayerInspect();
  ftxui::Element PartyConfirmDialog();
  ftxui::Element PartyNoticeDialog();
  ftxui::Element BossConfirmDialog();
  ftxui::Element NoticeDialog();
  ftxui::Element BossAbortDialog();
  ftxui::Element RenderBossFight();
  ftxui::Element BossFightOverlay();
  ftxui::Element HexaMenuAt(int cursor_row, int panel_width);
  ftxui::Element RenderPlayerInspectHexaMenu();
  ftxui::Element RenderShopInspect();
  ftxui::Element RenderBoxInspect();
  ftxui::Element RenderBuyBackInspect(const BuyBackEntry& entry);
  ftxui::Element RenderJobInspect();
  ftxui::Element RenderTraceRecover();
  ftxui::Element RenderStarForce();
  ftxui::Element RenderStarForceResult();
  ftxui::Element BeforeAndAfter(const EquipInstance& before,
                                ftxui::Element panel,
                                const EquipInstance* after);
  ftxui::Element RenderHammer();
  ftxui::Element RenderPolish();
  ftxui::Element RenderPolishResult();
  ftxui::Element RenderHammerResult();
  ftxui::Element StarForceColumns();
  ftxui::Element RenderCubing();
  ftxui::Element RenderFamiliarScreen();
  ftxui::Element RenderFlaming();
  ftxui::Element RenderSouling();
  ftxui::Element RenderAchievements();
  ftxui::Element RenderInspect();
  ftxui::Element InspectEquip(const EquipTabItem* item,
                              std::optional<int64_t> delta);
  ftxui::Element RenderScroll();
  // Advances the game by the time since the previous call: combat, and the
  // session's playtime. Both use one reading of a monotonic clock, so they
  // always agree on the tick's length.
  void Tick();
  // Gets ready for the page to reload into an update: the note and the save
  // are written, and the server keeps the player's place in their party.
  void PrepareReload(std::chrono::steady_clock::time_point now);
  // Restarts the session for the character just chosen on the character select:
  // a new fight, and both watchers reset for them. Everything else (the
  // account, keys, music) belongs to the player, not the character, and is
  // unchanged.
  void StartPlayingCharacter();
  // Raises the card for whatever the watcher noticed. Called after events as
  // well as ticks, because combat levels a character during a tick, while an
  // advancement happens during an event.
  void NoticeProgress();
  // Sets the volume for where the player is and tells the director where that
  // is. The director chooses what plays; this sets how loud.
  void UpdateMusic();
  // The track the map or boss names, or empty if neither names one.
  std::string NormalTrack() const;
  // The panel the player is looking at, or kNoPanel. panel_focus_ still names a
  // panel while the shop is open, but not one the player can see.
  Panel FocusedPanel() const;
  bool OnEvent(ftxui::Event event);

  GameState& state_;
  SavePolicy save_policy_;
  // The connection to other players, or null for single-player.
  std::unique_ptr<MultiplayerSession> multiplayer_;
  ProgressWatcher progress_watcher_;
  // The card and the lit panels, which are usually empty.
  Celebration celebration_;
  // The live fight, advanced by the ticker and read by the combat panel.
  CombatSim combat_sim_;
  // The music. Silent in a build made with --define=audio=off, on a machine
  // with no sound device, and with --nobgm.
  MusicPlayer music_player_;
  // A separate random stream from the game's, so picking the next track doesn't
  // change the rolls a seeded run should repeat.
  std::mt19937 music_rng_{std::random_device{}()};
  // Chooses what plays now and next, in the account's playback mode.
  MusicDirector music_director_{music_player_, music_rng_};
  // What the Battle Analysis tool has measured. The ticker feeds it only while
  // the player is looking at the map fight.
  BattleAnalysis analysis_;
  std::chrono::steady_clock::time_point last_combat_update_;
  // When achievements were last checked. Starts at the epoch, so the first
  // tick checks the save as it loaded.
  std::chrono::steady_clock::time_point last_achievement_check_;
  // Whether the ticker uses a boss fight's faster step. This is the only thing
  // the loop and ticker threads share; everything else about the fight belongs
  // to the loop.
  std::atomic<bool> in_boss_fight_ = false;
  // Shared with the panels and Container::Tab. Changed by controller_ (Tab) and
  // by the panels (Equip/Unequip).
  int panel_focus_ = kEquipPanel;

  // The player's key map, built from the save's bindings. Every key the
  // components see has passed through it.
  KeyMap keys_;

  CombatPanel combat_panel_;
  Panels panels_;
  // The item the star force screen last drew, and the same item with one more
  // star. Kept after the attempt because the result window is drawn over these
  // two cards, and a destroyed item is no longer in the bag.
  std::optional<EquipInstance> star_force_before_;
  std::optional<EquipInstance> star_force_after_;

  // Screen-state machine: owns screen_ and the event-handling logic.
  TuiController controller_;
  const ControllerView& view_;
  // The last LargestPreviewCard, and the book and width it was measured for.
  std::vector<const Skill*> job_card_skills_;
  int job_card_columns_ = -1;
  PreviewCardSize job_card_size_;

  // ftxui components built in Run().
  ftxui::Component equip_component_;
  ftxui::Component inventory_component_;
  ftxui::Component char_component_;
  ftxui::Component combat_component_;
  ftxui::Component menu_component_;
};

}  // namespace ms

#endif  // MS_SRC_FRONTEND_TUI_H_
