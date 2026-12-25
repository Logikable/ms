/* ControllerView is what the controller holds for the renderer beside the
 * panels: the cursor of every menu and question, and what each one is about.
 *
 * What a screen is about is stored when it opens rather than read back from the
 * panel behind it, so an answer applies to what the question named, wherever
 * the cursor went meanwhile.
 */
#ifndef MS_SRC_FRONTEND_CONTROLLER_CONTROLLER_VIEW_H_
#define MS_SRC_FRONTEND_CONTROLLER_CONTROLLER_VIEW_H_

#include <memory>
#include <string>
#include <vector>

#include "src/combat/boss/boss_run.h"
#include "src/combat/offline.h"
#include "src/frontend/notification_box.h"
#include "src/frontend/screens/trade/bank_panel.h"
#include "src/frontend/screens/trade/trade_panel.h"
#include "src/frontend/types.h"
#include "src/frontend/widgets/lists/item_menu.h"
#include "src/frontend/widgets/lists/stat_rows.h"
#include "src/frontend/widgets/prompts/amount_selector.h"
#include "src/frontend/widgets/prompts/confirm_prompt.h"
#include "src/frontend/widgets/prompts/continue_prompt.h"

namespace ms {

struct ControllerView {
  // The panel expanded to the whole screen, or kNoPanel. It replaces the main
  // view rather than being its own screen, so menus and dialogs still appear
  // over it.
  int expanded_panel = kNoPanel;
  // On a screen with a card beside something else, which of the two the arrows
  // reach. False when any screen opens, so they start on the list.
  bool right_card_focused = false;

  // --- the character panel ---
  StatField ap_field = STAT_FIELD_UNSPECIFIED;
  AmountSelector ap_selector;
  Skill skill_learn;
  AmountSelector sp_selector;
  Skill skill_menu_skill;
  ItemMenu skill_menu{{"Inspect", "Activate", "Close"}};
  Skill skill_inspect;
  Job job_advance = JOB_UNSPECIFIED;
  ConfirmPrompt job_advance_prompt;
  ItemMenu job_menu{{"Inspect", "Advance", "Close"}};
  HyperStatField hyper_field = HYPER_STAT_FIELD_UNSPECIFIED;
  ConfirmPrompt hyper_reset_prompt;
  InspectStat stat_inspect = InspectStat::kStr;
  ConfirmPrompt v_matrix_reset_prompt;
  ConfirmPrompt ability_reroll_prompt;
  // Whether the last reroll raised the ability's rank, which lights the panel
  // gold until the player's next key.
  bool ability_rank_up = false;
  // The preset menu, and the Move popup it opens: the preset being moved, the
  // cursor (kNumStatPresets for Cancel) and the screen behind it.
  ItemMenu preset_menu{{"Use", "Move", "Close"}};
  StatPreset preset_slot = StatPreset::kFirst;
  int preset_move_row = 0;
  Screen preset_return = kMain;
  ConsumableType buff_type = CONSUMABLE_TYPE_UNSPECIFIED;
  ItemMenu buff_menu{{"Disable", "Inspect", "Buy Perm", "Close"}};
  ConfirmPrompt buff_buy_prompt;
  // The HEXA Stat node the menu and card are about, and whether it is a party
  // member's, seen on the Inspect screen.
  int hexa_node = 0;
  bool hexa_from_inspect = false;
  ItemMenu hexa_menu{{"Inspect", "Activate", "Change Stats", "Reset", "Close"}};
  ConfirmPrompt hexa_confirm_prompt;
  ConfirmPrompt hexa_reset_prompt;

  // --- items ---
  // A familiar by roster name, and the preset whose row Switch replaces.
  std::string familiar_species;
  StatPreset familiar_preset = StatPreset::kFirst;
  ScrollResult scroll_result;
  StarForceResult star_force_result;
  HammerResult hammer_result;
  PolishResult polish_result;
  TraceRecoveryResult trace_recovery_result;
  AmountSelector bank_selector;
  BankCurrency bank_currency = BankCurrency::kMeso;

  // --- the account ---
  ConfirmPrompt legion_reset_prompt;
  // Whose achievements kPlayerAchievements shows.
  PlayerInfo achievements_player;
  ConfirmPrompt character_delete_prompt;
  ConfirmPrompt character_offline_prompt;
  std::vector<std::string> character_offline_question;
  ConfirmPrompt quit_prompt;
  // The screen the quit dialog was opened over, which Cancel returns to.
  Screen quit_return = kMain;
  OfflineReport offline_report;
  ContinuePrompt offline_prompt;

  // --- notices ---
  // The one-button notice: its text, whether it is a refusal (drawn in red),
  // and the button's label.
  ContinuePrompt notice_prompt;
  std::vector<std::string> notice_lines;
  bool notice_is_refusal = false;
  std::string notice_button;
  // The server's message, shown over whatever is on screen.
  ContinuePrompt party_notice_prompt;
  std::string party_notice;
  bool party_notice_is_refusal = false;
  // The notification in the corner, which outlasts the screen that raised it.
  NotificationBox notification;

  // --- other players ---
  ConfirmPrompt party_prompt;
  std::string party_prompt_question;
  // The trade's amount overlay: a currency, or a stack by its bag index, -1
  // while it isn't open on one.
  AmountSelector trade_selector;
  TradeCurrency trade_currency = TradeCurrency::kMeso;
  int trade_stack = -1;
  ConfirmPrompt trade_prompt;
  ConfirmPrompt trade_leave_prompt;
  // What the trade screen is inspecting; one of the two is null. Built rather
  // than pointed at, since the other side's items aren't in any bag this client
  // has.
  std::unique_ptr<EquipTabItem> trade_inspect_equip;
  const ItemPrototype* trade_inspect_stack = nullptr;

  // --- the boss fight ---
  ConfirmPrompt boss_prompt;
  std::string boss_prompt_title;
  bool boss_prompt_practice = false;
  ConfirmPrompt boss_abort_prompt;
  // The clear card, stored because the run is gone by the time it is shown.
  std::string boss_clear_title;
  BossReward boss_clear_reward;
  double boss_clear_seconds = 0.0;
  std::vector<std::string> boss_timeout_lines;
  // Whether the clear or timeout card's cursor is on [Analysis] rather than
  // [Continue].
  bool boss_result_on_analysis = false;
};

}  // namespace ms

#endif  // MS_SRC_FRONTEND_CONTROLLER_CONTROLLER_VIEW_H_
