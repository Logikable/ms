/* Panels is every panel the game shows except the combat panel, which reads the
 * live fight only Tui has. The controller drives them and Tui draws them, so
 * both hold a reference to one of these.
 */
#ifndef MS_SRC_FRONTEND_CONTROLLER_PANELS_H_
#define MS_SRC_FRONTEND_CONTROLLER_PANELS_H_

#include "src/audio/music_director.h"
#include "src/combat/boss/battle_analysis.h"
#include "src/frontend/keybinds.h"
#include "src/frontend/panels/character_panel.h"
#include "src/frontend/panels/equipped_panel.h"
#include "src/frontend/panels/inventory_panel.h"
#include "src/frontend/panels/menu_panel.h"
#include "src/frontend/screens/account/achievements_panel.h"
#include "src/frontend/screens/account/character_select_panel.h"
#include "src/frontend/screens/account/dailies_panel.h"
#include "src/frontend/screens/account/familiar_card.h"
#include "src/frontend/screens/account/familiar_switch_panel.h"
#include "src/frontend/screens/account/legion_panel.h"
#include "src/frontend/screens/account/link_skill_panel.h"
#include "src/frontend/screens/account/new_character_panel.h"
#include "src/frontend/screens/analysis_panel.h"
#include "src/frontend/screens/boss/boss_analysis_panel.h"
#include "src/frontend/screens/boss/boss_select_panel.h"
#include "src/frontend/screens/hexa/hexa_stat_activate_panel.h"
#include "src/frontend/screens/hexa/hexa_stat_enhance_panel.h"
#include "src/frontend/screens/inspect/all_stats_panel.h"
#include "src/frontend/screens/inspect/buff_info_panel.h"
#include "src/frontend/screens/inspect/hyper_stat_inspect_panel.h"
#include "src/frontend/screens/inspect/inspect_panel.h"
#include "src/frontend/screens/inspect/job_inspect_panel.h"
#include "src/frontend/screens/inspect/mob_inspect_panel.h"
#include "src/frontend/screens/inspect/player_inspect_panel.h"
#include "src/frontend/screens/inspect/skill_inspect_panel.h"
#include "src/frontend/screens/inspect/skill_inspect_screen.h"
#include "src/frontend/screens/inspect/stat_inspect_panel.h"
#include "src/frontend/screens/level_up_panel.h"
#include "src/frontend/screens/map_select_panel.h"
#include "src/frontend/screens/multiplayer/party_select_panel.h"
#include "src/frontend/screens/multiplayer/player_list_panel.h"
#include "src/frontend/screens/settings/jukebox_panel.h"
#include "src/frontend/screens/settings/keybinds_panel.h"
#include "src/frontend/screens/settings/options_panel.h"
#include "src/frontend/screens/trade/bank_panel.h"
#include "src/frontend/screens/trade/box_panel.h"
#include "src/frontend/screens/trade/buy_panel.h"
#include "src/frontend/screens/trade/multi_sell_panel.h"
#include "src/frontend/screens/trade/sell_equip_panel.h"
#include "src/frontend/screens/trade/sell_panel.h"
#include "src/frontend/screens/trade/shop_panel.h"
#include "src/frontend/screens/trade/trade_panel.h"
#include "src/frontend/screens/upgrade/cube_panel.h"
#include "src/frontend/screens/upgrade/familiar_cube_panel.h"
#include "src/frontend/screens/upgrade/flame_panel.h"
#include "src/frontend/screens/upgrade/hammer_panel.h"
#include "src/frontend/screens/upgrade/polish_panel.h"
#include "src/frontend/screens/upgrade/scroll_panel.h"
#include "src/frontend/screens/upgrade/soul_panel.h"
#include "src/frontend/screens/upgrade/star_force_panel.h"
#include "src/frontend/screens/upgrade/symbol_combine_panel.h"
#include "src/frontend/screens/upgrade/trace_recover_panel.h"
#include "src/game_state.h"

namespace ms {

struct Panels {
  // `focus` is the main view's focused panel, a Panel. Every argument must
  // outlive this.
  Panels(GameState& state, BattleAnalysis& analysis, KeyMap& keys,
         MusicDirector& music, int& focus);

  CharacterPanel character;
  EquippedPanel equipped;
  InventoryPanel inventory;
  MenuPanel menu;
  AnalysisPanel analysis;
  MapSelectPanel map_select;
  LevelUpPanel level_up;
  InspectPanel inspect;
  // The card beside `inspect` when an item is shown twice: kTraceRecover's
  // recovered item, and what the next star, hammer or polish makes.
  InspectPanel preview_inspect;
  // The card for an item another player is wearing. Separate from `inspect`
  // because a set card counts the pieces the wearer has on.
  InspectPanel player_item;
  PlayerInspectPanel player_inspect;
  MobInspectPanel mob_inspect;
  JobInspectPanel job_inspect;
  // The Job Inspect screen's card, beside the book.
  SkillInspectPanel skill_inspect;
  SkillInspectScreen skill_inspect_screen;
  BuffInfoPanel buff_info;
  AllStatsPanel all_stats;
  HyperStatInspectPanel hyper_stat_inspect;
  StatInspectPanel stat_inspect;
  ScrollPanel scroll;
  StarForcePanel star_force;
  HammerPanel hammer;
  PolishPanel polish;
  CubePanel cube;
  FlamePanel flame;
  SoulPanel soul;
  TraceRecoverPanel trace_recover;
  SymbolCombinePanel symbol_combine;
  FamiliarCubePanel familiar_cube;
  HexaStatActivatePanel hexa_activate;
  HexaStatEnhancePanel hexa_enhance;
  ShopPanel shop;
  BuyPanel buy;
  SellPanel sell;
  SellEquipPanel sell_equip;
  MultiSellPanel multi_sell;
  BoxPanel box;
  BankPanel bank;
  TradePanel trade;
  BossSelectPanel boss_select;
  BossAnalysisPanel boss_analysis;
  PartySelectPanel party_select;
  PlayerListPanel player_list;
  CharacterSelectPanel character_select;
  NewCharacterPanel new_character;
  LegionPanel legion;
  LinkSkillPanel link_skill;
  AchievementsPanel achievements;
  DailiesPanel dailies;
  FamiliarCard familiar_card;
  FamiliarSwitchPanel familiar_switch;
  KeybindsPanel keybinds;
  OptionsPanel options;
  JukeboxPanel jukebox;
};

}  // namespace ms

#endif  // MS_SRC_FRONTEND_CONTROLLER_PANELS_H_
