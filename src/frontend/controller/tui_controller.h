/* TuiController owns the TUI's screen-state machine. It handles keyboard events
 * and moves between screens. Tui holds a TuiController and passes events to it;
 * tests can construct a TuiController directly without the ftxui event loop.
 *
 * The caller owns panel_focus and shares it with the panel components so
 * Container::Tab can read it; TuiController changes it on Tab.
 */
#ifndef MS_SRC_FRONTEND_CONTROLLER_TUI_CONTROLLER_H_
#define MS_SRC_FRONTEND_CONTROLLER_TUI_CONTROLLER_H_

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "ftxui/component/event.hpp"
#include "src/combat/boss/battle_analysis.h"
#include "src/combat/boss/boss_run.h"
#include "src/combat/boss/liberation.h"
#include "src/combat/offline.h"
#include "src/frontend/controller/controller_view.h"
#include "src/frontend/controller/panels.h"
#include "src/frontend/item_ref.h"
#include "src/frontend/keybinds.h"
#include "src/frontend/notification_box.h"
#include "src/frontend/types.h"
#include "src/frontend/widgets/chrome.h"
#include "src/frontend/widgets/lists/item_menu.h"
#include "src/frontend/widgets/prompts/amount_selector.h"
#include "src/frontend/widgets/prompts/confirm_prompt.h"
#include "src/frontend/widgets/prompts/continue_prompt.h"
#include "src/frontend/widgets/text/skill_book.h"
#include "src/game_state.h"
#include "src/item/equip_instance.h"
#include "src/multiplayer/party_fight.h"
#include "src/multiplayer/session.h"
#include "src/protos/character.pb.h"
#include "src/protos/equip.pb.h"
#include "src/protos/item.pb.h"
#include "src/protos/skill.pb.h"
#include "src/roster.h"
#include "src/sacred_dailies.h"

namespace ms {

// What a party confirmation is about, so answering Yes knows what to do.
enum class PartyAsk { kNone, kKick, kPromote, kLeave };

// An absence shorter than this shows no card. A player who restarts a minute
// after closing the game doesn't need to hear what that minute paid.
inline constexpr double kOfflineNoticeSeconds = 60.0;

class TuiController {
 public:
  // panel_focus is a reference shared with the panel components and
  // Container::Tab; the controller changes it as focus moves.
  TuiController(GameState& state, Panels& panels, BattleAnalysis& analysis,
                KeyMap& keys, int& panel_focus,
                MultiplayerSession* multiplayer = nullptr);

  // The [Expand]/[Close] button on `panel`. An expanded panel replaces the main
  // view rather than being its own screen, so menus and dialogs still appear
  // over it. Pressing it on another panel moves the expansion there.
  void ToggleExpanded(int panel);

  // Opens the equip or bag context menu. Called from MakeComponent callbacks.
  void OpenEquipMenu();
  // Enter in the bag: the context menu for an item, or the shop when the Shop
  // tab is showing.
  void OpenInventoryMenu();
  // Shows the AP amount entry over the main view, set to spend up to all
  // available AP on `field` (the maximum by default).
  void OpenApAllocate(StatField field);
  // Shows the skill-learning amount entry, set to the most points `skill` can
  // still take.
  void OpenSkillLearn(const Skill& skill);
  // The menu opened by Enter on a skill's name. The middle entry is only shown
  // for a toggle skill, and is dimmed until the skill is learned.
  void OpenSkillMenu(const Skill& skill);
  // Opens the skill's inspect screen. It copies the skill, as the learn dialog
  // does, so nothing depends on the catalog outliving the screen.
  void OpenSkillInspect(const Skill& skill);
  // Every stat the character has, on its own screen.
  void OpenAllStats();
  // Enter on the Link Skills row of the beginner page. The screen opens on the
  // preset the character is using.
  void OpenLinkSkills();

  // The five screens the Inspect panel opens. They are the player's own cards
  // showing someone else's numbers, so they read from the inspected member and
  // close back to the screen that opened them.
  void OpenPlayerSkillInspect(const Skill& skill);
  void OpenPlayerHyperStatInspect(HyperStatField field);
  void OpenPlayerStatInspect(InspectStat stat);
  void OpenPlayerAllStats();
  void OpenPlayerItemInspect();
  // Spends a point on `field`, or refunds the last one. Neither has a dialog:
  // the row's [-] undoes a [+].
  void RaiseHyperStat(HyperStatField field, StatPreset preset);
  void LowerHyperStat(HyperStatField field, StatPreset preset);
  // A Noblesse skill's [-]: gives one level back, with no dialog, for the
  // same reason.
  void UnlearnSkill(const Skill& skill);
  // The tab's only confirmation: resetting a whole allocation.
  void OpenHyperReset(StatPreset preset);

  // The same confirmation for the V Matrix: every node reset and every point
  // refunded.
  void OpenVMatrixReset();

  // Locks or unlocks the Inner Ability line at `index` of `preset`. No screen:
  // the row's lock icon shows the result.
  void ToggleAbilityLock(int index, StatPreset preset);
  // Asks before rerolling `preset`, since that spends honor.
  void OpenAbilityReroll(StatPreset preset);

  // Turns `type` on or off. No screen and no confirmation: the row's switch
  // shows the result, and nothing is spent until the buff is used.
  void ToggleConsumable(ConsumableType type);
  // Shows the buff's context menu over the main view: read it, buy it
  // permanently, or close.
  void OpenBuffMenu(ConsumableType type);
  // Shows HEXA Stat node `index`'s menu: Activate for the node that may open
  // next, grey while the character can't pay, and Enhance for an open one.
  // `from_inspect` is the party member's node on the Inspect screen, with
  // Inspect, grey on a node they haven't opened.
  void OpenHexaStatMenu(int index, bool from_inspect);
  // Runs the Enhance panel's gold down, once a tick.
  void AdvanceHexaEnhance(double seconds) {
    panels_.hexa_enhance.Advance(seconds);
  }
  // The node the menu and card are about, and whose it is.
  const CharacterInstance& hexa_character() const;

  // Asks before buying `type` permanently, starting on Cancel because it costs
  // hundreds of millions. If the character can't afford it, the dialog still
  // opens with the price in red and [Confirm] greyed out, so the player can see
  // the price.
  void OpenBuffBuy(ConsumableType type);
  // Whether the character can afford what the open dialog asks. The dialog
  // greys out [Confirm] based on this, and the purchase uses the same check.
  bool buff_buy_affordable() const;
  // The permanent price, for the dialog to show.
  int64_t buff_buy_price() const;

  // The card opened by Enter on a stat's name. It is never gated: a stat the
  // character is too low for is the one they most want to read about.
  void OpenHyperStatInspect(HyperStatField field, StatPreset preset);
  // Read live rather than stored, like skill_inspect_level(): spending a point
  // and inspecting again shows the new level.
  int hyper_inspect_level() const;
  int hyper_inspect_max_level() const;

  // The Stat Inspect card for the player's own character, read with
  // `activity`'s allocations and `gear`'s items, as the screen behind it
  // shows them. Escape goes back to `back`.
  void OpenStatInspect(InspectStat stat, Activity activity,
                       std::optional<StatPreset> gear, Screen back);
  // Read live, like hyper_inspect_level().
  StatBreakdown stat_inspect_breakdown() const;
  // The reset dialog's question, which names the allocation being reset.
  std::string hyper_reset_question() const;

  // The lines the open confirmation would replace: every line that isn't
  // locked, which is all the dialog lists.
  std::vector<AbilityLine> ability_reroll_lines() const;
  // Shows the job's context menu. Enter in the Advance tab opens this rather
  // than the confirmation, so a job can be read before it is chosen.
  void OpenJobMenu(Job job);

  // Enter on the preset row: the menu to use or move a preset. `slot` is the
  // preset the cursor was on, which every entry acts on.
  void OpenPresetMenu(PresetKind kind, StatPreset slot);
  // Shows the job advancement confirmation over the main view. It starts on
  // Cancel, since the choice can't be undone.
  void OpenJobAdvance(Job job);
  // Opens the map selection screen on the current map.
  void OpenMapSelect();
  // Enter on a corner menu entry. Characters opens its screen; every other
  // entry opens its box over the corner.
  void OpenMenuEntry(MenuEntry entry);
  // Enter on a row of the Dailies box: Boss opens the boss screen, Symbols the
  // claim. Either clears its row's gold.
  void OpenDailiesEntry(DailiesEntry entry);

  // Keeps the party screen and its fight in sync with the connection: the
  // current lobby, any server messages, the fight screen as soon as the party
  // enters, and the exit if the connection drops. Runs every tick, before the
  // fight is advanced.
  void AdvanceParty();

  // Runs the notification's clock down, and the cube window's rank-up gold's,
  // and records that the player pressed a key. Both come from Tui, which owns
  // the frame clock and sees every key.
  void AdvanceNotification(double elapsed_seconds);
  void TouchNotification();

  // Whether this player has confirmed and is waiting for the other.
  bool trade_waiting() const;
  // Whether the player is anywhere on the trade screen. The map isn't farmed
  // meanwhile: meso draining from an offer, or a drop arriving between
  // accepting and the exchange, would change a trade nobody agreed to.
  bool OnTradeScreen() const;
  // Whether something happened that should be saved now rather than on the
  // autosave timer: a completed trade, the one moment value moves from one save
  // file to another. Reading it clears it.
  bool TakeSaveRequest();
  // Whether the player chose Sign Out (the browser build's Options). Reading it
  // clears it.
  bool TakeSignOutRequest();
  // Raises the notice for what an achievement check just earned, if anything.
  void NoticeAchievements(const std::vector<Achievement>& earned);
  // Raises the notice that a newer version of the browser game is out.
  void NoticeUpdate();

  // True while a key must reach the game as pressed rather than as its bound
  // action: a keybind slot or a text field is waiting for input. Every action's
  // first key is locked, so Enter, Escape and the arrows still work.
  bool capturing_key() const;

  // What kSkillInspect draws: the skill, the level bought with points, and the
  // extra levels the book grants.
  int skill_inspect_level() const;
  int skill_inspect_bonus() const;
  // The card's skill and what is bundled with it (a HEXA node's riders), each
  // with the skills it boosts, at the card character's levels.
  std::vector<InspectedTab> skill_inspect_tabs() const;

  // What the pending advancement's dialog draws. The stage is the one above the
  // character's current stage, since the advancement is into it.
  int job_advance_stage() const {
    return state_.character.proto().job_stage() + 1;
  }

  std::string legion_reset_question() const;
  // Whether the character select is open, which is the other time farming
  // stops: the player is choosing a character, and a map can't be fought by a
  // character who may be about to be swapped out.
  bool OnCharacterSelect() const {
    return screen_ == kCharacterSelect || screen_ == kCharacterMenu ||
           screen_ == kCharacterDelete || screen_ == kCharacterOffline;
  }
  // Whether a character has just been put into play. Reading it clears it. Tui
  // owns the fight and the watcher, and both belong to the character being
  // played; see Tui::StartPlayingCharacter.
  bool TakeCharacterSwitch();

  // The fight in progress, or null when the player isn't in one.
  const BossRun* boss_run() const {
    return boss_run_.get();
  }
  const ContinuePrompt& boss_result_prompt() const {
    return boss_result_prompt_;
  }
  // Shows that card at launch, before the player does anything, so they see
  // what they earned before the game. A report not worth a card shows nothing.
  void OpenOfflineReport(OfflineReport report);

  // Advances the fight, records a clear, and returns to the previous screen
  // once the ending pause is over. Does nothing while the leave prompt is up,
  // so the clock can't run out while the player decides.
  void AdvanceBossRun(double elapsed_seconds);
  // Toggles the switch at `option` in the boss screen's options row.
  void ToggleBossOption(int option);
  // Charges the potion cost of entering a fight. Both ways into a boss run
  // call it: solo and party.
  void ChargeBossEntry();
  // Refuses the Liberation with a notice and returns true when it can't start:
  // in a party, already won, no Genesis weapon for the type worn, or a full
  // bag. The level and weapon checks every fight shares come first.
  bool RefuseLiberation();
  // Starts Liberation mission `index`, or ends the run if it can't be built.
  void StartLiberationMission(int index);
  // A mission was won: the next one starts, or after the last the weapon is
  // paid and the clear card opens.
  void LiberationMissionWon();
  // True while a fight is on screen, when the map shouldn't be farmed because
  // the player is somewhere else.
  bool in_boss_fight() const {
    return boss_run_ != nullptr;
  }
  // True until the fight's result is on screen. The map farms again behind the
  // clear card and the timeout notice, which keep the run for its arena.
  bool boss_fight_running() const {
    return boss_run_ != nullptr && !boss_run_->done();
  }

  // Whether reloading the game now would cost the player something: a running
  // fight or a trade. Everything else is carried over (Tui::PrepareReload).
  bool ReloadInterrupts() const;

  // True once the quit dialog is confirmed. The controller doesn't own the
  // ftxui screen, so it sets this and Tui does the quitting.
  bool quit_requested() const {
    return quit_requested_;
  }

  // Returns true if the event was consumed.
  bool OnEvent(ftxui::Event event);

  // Everything the renderer reads that isn't in a panel.
  const ControllerView& view() const {
    return view_;
  }

  Screen screen() const {
    return screen_;
  }
  // What the Multi-Sell screen has selected. The screen owns the selection;
  // this lets a caller read it without going through the panel.
  const SaleBasket& multi_sell_basket() const {
    return panels_.multi_sell.basket();
  }
  // The item an upgrade screen is working on, read live. nullptr on any other
  // screen, and on kStarForceResult, where the item may be destroyed.
  const EquipInstance* upgrade_item() const;
  // The grindstone that works on the Polish screen's ring, and the skill the
  // ring grants.
  const ItemPrototype* polish_stone() const;
  const Skill* polish_skill() const;
  // The gear preset every comparison on an item card uses: the open Gear tab,
  // which is also where Equip would put the item. With autoswap off that tab
  // opens on the preset in use, so by default this is what the character is
  // wearing.
  StatPreset ComparisonPreset() const;
  // What the player already wears in the slot the inspected item would fill,
  // for the card beside it. nullptr when there is nothing to compare.
  const EquipTabItem* inspect_comparison() const;
  const EquipTabItem* player_item_comparison() const;
  const EquipInstance* WornForComparison(const EquipPrototype& proto) const;
  // Every slot the open inspect screen's item could go in and what the player
  // wears in each, for the Equipped card and its tab bar. One slot for
  // everything except rings and pendants; empty on a screen with nothing to
  // compare.
  InspectPanel::ComparisonSlots comparison_slots() const;
  // How equipping `item` would change the player's combat power, for the number
  // on its card. Empty when there is nothing to show: a slot this character
  // can't fill, or an item already worn in ComparisonPreset(). `fallback` is
  // the slot to compare against until the Equipped card's tab bar is used; if
  // unset, SlotToFill picks, matching Equip.
  std::optional<int64_t> CombatPowerDelta(
      const EquipTabItem* item,
      std::optional<EquipSlot> fallback = std::nullopt) const;
  // The same for whichever item each screen shows.
  std::optional<int64_t> inspect_delta() const;
  // How keeping the flaming screen's After would change the player's combat
  // power against the item's lines now, in the slot it is worn in (or would
  // be). Empty with no After, or for an item this character can't wear.
  std::optional<int64_t> flame_delta() const;
  // The same for the cubing screen's After, on the track the cube rolls.
  std::optional<int64_t> cube_delta() const;
  // A window that rolls onto the item: the CP it opened on, with the item worn
  // in its slot as it was then, and the change since. Empty while closed.
  RunningCombatPower flame_running() const;
  RunningCombatPower cube_running() const;
  RunningCombatPower soul_running() const;
  RunningCombatPower familiar_cube_running() const;
  std::optional<int64_t> player_item_delta() const;
  // Returns the item being inspected while in kInspect, or nullptr otherwise.
  // May be an EquipTrace if the selected bag item was destroyed.
  const EquipTabItem* inspect_item() const;
  // The stack inspected in kItemInspect, as a prototype: the screen shows what
  // the item is, not how many are held.
  const ItemPrototype* item_inspect_item() const;
  // The cubes unlocked for the account, each gold while its trail leads there.
  std::vector<ShelfEntry> cube_shelf() const;

  // Whether `panel` is shown for this character. The equipped panel and the bag
  // unlock as they level; the other two are there from the start. Both the
  // layout and Tab use this, so they can't disagree.
  bool PanelVisible(int panel) const;

 private:
  // The CP wearing `item` in the slot the upgrade screen's item is worn in (or
  // would be). Empty for an item this character can't wear.
  std::optional<int64_t> WornPower(const EquipInstance& item) const;
  // `rolled` against `item`, both worn there.
  std::optional<int64_t> RolledDelta(const EquipInstance& item,
                                     const EquipInstance& rolled) const;
  RunningCombatPower RunningFrom(const EquipInstance& start,
                                 const EquipInstance& now, bool rolled) const;
  // `character`'s combat power at gear preset `gear`, as gear upgrades show
  // it: GMS CP while the option is HEXA Converted.
  int64_t PowerAt(const CharacterInstance& character, StatPreset gear) const;
  // Moves focus off a panel that isn't shown. The game starts focused on the
  // equipped panel, which a level 1 character doesn't have yet.
  void EnsureFocusIsVisible();
  // OnEvent's dispatch to any screen but the main view. Each one swallows every
  // key it has no use for.
  void OnModalEvent(ftxui::Event event);

  // Where the item under the focused panel's cursor is. The only place that
  // reads panel_focus_ to answer that.
  ItemRef SelectedItem() const;

  bool OnMainViewEvent(ftxui::Event event);
  void OnAchievementsEvent(ftxui::Event event);
  void OnPlayerAchievementsEvent(ftxui::Event event);
  // Closes a dropdown open over the main view as Escape would. A menu over
  // another screen isn't one of these.
  void CloseMainViewDropdown();
  void OnItemMenuEvent(ftxui::Event event);

  // The three kinds of screen an item menu opens, each preparing the panel for
  // the screen. If the item can't use that screen, it returns the screen it
  // opened instead.
  Screen SeedUpgradeScreen(Screen next);
  Screen SeedSaleScreen(Screen next);
  Screen SeedSymbolScreen(Screen next);
  Screen SeedFamiliarScreen(Screen next);
  // The keys every screen made of inspect cards handles, with `back` as the
  // screen to return to. One handler, because to the player they are one
  // screen, opened from the bag, the shop, or another player's sheet.
  void OnCardEvent(ftxui::Event event, InspectPanel& panel, Screen back);
  void OnInspectEvent(ftxui::Event event);
  void OnScrollSelectEvent(ftxui::Event event);
  void OnScrollResultEvent(ftxui::Event event);
  void OnApAllocEvent(ftxui::Event event);
  void OnSkillLearnEvent(ftxui::Event event);
  void OnSkillMenuEvent(ftxui::Event event);
  void OnSkillInspectEvent(ftxui::Event event);
  void OnJobMenuEvent(ftxui::Event event);
  void OnPresetMenuEvent(ftxui::Event event);
  // The Move popup for `slot`, which returns to `back`.
  void OpenPresetMove(PresetKind kind, StatPreset slot, Screen back);
  void OnPresetMoveEvent(ftxui::Event event);
  void OnBuffMenuEvent(ftxui::Event event);
  void OnBuffInfoEvent(ftxui::Event event);
  void OnBuffBuyEvent(ftxui::Event event);
  void OnHexaStatMenuEvent(ftxui::Event event);
  void OnHexaStatActivateEvent(ftxui::Event event);
  void OnHexaStatConfirmEvent(ftxui::Event event);
  void OnHexaStatInspectEvent(ftxui::Event event);
  void OnHexaStatEnhanceEvent(ftxui::Event event);
  void OnHexaStatResetEvent(ftxui::Event event);
  // Whether the player's own node `view_.hexa_node` has room for a level and
  // the Fragments to pay for it.
  bool HexaStatCanEnhance() const;
  // Where the HEXA Stat menu goes back to: the main view, or the Inspect
  // screen it was opened from.
  Screen HexaStatReturn() const;
  void OnJobInspectEvent(ftxui::Event event);
  void OnJobAdvanceEvent(ftxui::Event event);
  void OnQuitEvent(ftxui::Event event);
  void OnCharacterSelectEvent(ftxui::Event event);
  void OnLegionEvent(ftxui::Event event);
  void OnLegionMenuEvent(ftxui::Event event);
  void OnLegionResetEvent(ftxui::Event event);
  void OnCharacterMenuEvent(ftxui::Event event);
  void OnCharacterDeleteEvent(ftxui::Event event);
  void OnCharacterOfflineEvent(ftxui::Event event);
  // Returns to the game with whoever is now in play. The game saves either way.
  // If `switched`, it also resets the panels as at session start and has Tui
  // rebuild the fight, which resuming must not do.
  void LeaveCharacterSelect(bool switched);
  // Another character is now in play: Tui is told, and any party is left.
  void SwitchedCharacter();
  // Shows the quit dialog over the current screen. Both Escape and the
  // character select's Quit button use this.
  void OpenQuit();
  // The keys the upgrade screens share while no question is up: Escape leaves,
  // Tab passes the arrows between the two halves, and the arrows move whichever
  // half has them. `right_card` is null when only one half is drawn. Returns
  // whether it took the key.
  bool OnHalvesEvent(const ftxui::Event& event,
                     const std::function<void(int)>& move_left,
                     InspectPanel* right_card);
  void OnStarForceEvent(ftxui::Event event);
  void OnHammerEvent(ftxui::Event event);
  void OnPolishEvent(ftxui::Event event);
  void OnPolishResultEvent(ftxui::Event event);
  void OnHammerResultEvent(ftxui::Event event);
  void OnCubeEvent(ftxui::Event event);
  // Buys one use of `cube` on the cubing screen's item: applied, or for a
  // choosing cube, offered as After.
  void RerollCube(CubeType cube);
  void OnFlameEvent(ftxui::Event event);
  // Buys one `flame` on the flaming screen's item: applied for Burning, offered
  // as After for Black.
  void RerollFlame(FlameType flame);
  void OnSoulEvent(ftxui::Event event);
  void OnStarForceResultEvent(ftxui::Event event);
  void OnBoxOpenEvent(ftxui::Event event);
  void OnBoxMenuEvent(ftxui::Event event);
  void OnBoxInspectEvent(ftxui::Event event);
  void OnBoxConfirmEvent(ftxui::Event event);
  void OnTraceRecoverEvent(ftxui::Event event);
  void OnTraceRecoverResultEvent(ftxui::Event event);
  void OnSellEvent(ftxui::Event event);
  void OnSellEquipEvent(ftxui::Event event);
  void OnSymbolLevelEvent(ftxui::Event event);
  void OnFamiliarInspectEvent(ftxui::Event event);
  void OnFamiliarSwitchEvent(ftxui::Event event);
  void OnFamiliarLevelEvent(ftxui::Event event);
  void OnFamiliarCubeEvent(ftxui::Event event);
  void OnHyperResetEvent(ftxui::Event event);
  void OnVMatrixResetEvent(ftxui::Event event);
  void OnAbilityRerollEvent(ftxui::Event event);
  void OnSymbolCombineEvent(ftxui::Event event);
  void OnMultiSellEvent(ftxui::Event event);
  void OnMapSelectEvent(ftxui::Event event);
  void OnMapMenuEvent(ftxui::Event event);
  void OnMobInspectEvent(ftxui::Event event);
  void OnPlayerListEvent(ftxui::Event event);
  void OnPlayerMenuEvent(ftxui::Event event);
  void OnTradeEvent(ftxui::Event event);
  void OnTradeMenuEvent(ftxui::Event event);
  void OnTradeConfirmEvent(ftxui::Event event);
  void OnTradeLeaveEvent(ftxui::Event event);
  void OnTradeItemAmountEvent(ftxui::Event event);
  void OnTradeAmountEvent(ftxui::Event event);
  void OnPartySelectEvent(ftxui::Event event);
  void OnPartyMenuEvent(ftxui::Event event);
  void OnPlayerInspectEvent(ftxui::Event event);
  void OnPlayerAllStatsEvent(ftxui::Event event);
  // The character the open skill or Hyper Stat card is about; see
  // card_from_inspect_.
  const CharacterInstance& card_character() const;
  void OnPlayerItemInspectEvent(ftxui::Event event);
  void OnPartyConfirmEvent(ftxui::Event event);
  // Closes whichever of the two the player is on, returning to the box that
  // opened it.
  void LeaveMultiplayerScreen();
  // Open the party screen and the Players screen, each after checking there
  // is a connection to show.
  void OpenPartySelect();
  void OpenPlayerList();
  // Whether the connection is up. If it isn't, shows the notice and requests a
  // reconnect.
  bool Connected();
  // Opens the Inspect screen on a party member, whose sheet is already in the
  // party state.
  void OpenPlayerInspect(const std::string& account_id);
  // Asks `account_id` to trade, from either menu. The trade screen opens when
  // the server answers, so nothing here changes the screen.
  void AskToTrade(const std::string& account_id);
  // Applies a completed trade to the bag: what was offered leaves, what the
  // other side offered arrives, and the screen returns to the list.
  void ApplyCompletedTrade(const TradeOffer& received);
  // Shows the final confirmation when both have accepted, and removes it when
  // either withdraws.
  void AdvanceTradeConfirm(const TradeState& trade);
  // Opens and closes the trade screen as the server's trade starts and ends. A
  // trade that ends while the player is on it returns them to where they opened
  // it.
  void AdvanceTrade(const MultiplayerSnapshot& lobby);
  // Shows the amount overlay for the currency under the cursor.
  void OpenTradeAmount();
  // Offers the amount the overlay was set to.
  void PutUpTradeAmount();
  // Sends the server this player's whole side of the trade.
  void SendTradeOffer();
  // Enter on a row in any of the three windows.
  void OpenTradeMenu();
  // Enter on the bag's Bank tab, which opens the screen on the bag's Equip tab
  // with both halves' cursors reset.
  void OpenBank();
  // Enter on the Accept button, which toggles. Accepting is refused with a
  // notice if the bag can't hold what the other side offers. This is the only
  // moment to check, since any change to the offers withdraws an acceptance.
  void ToggleTradeAccept();
  // Offer on a bag row: an equip is offered as is, and a stack through the
  // amount overlay. Refused with a notice once eight items are offered.
  void OfferFromBag();
  void OpenTradeItemAmount(int stack);
  void PutUpTradeItemAmount();
  // Inspect on a row in any window. The other side's items are built from
  // network data, since nothing in this client's bag is their item.
  void OpenTradeInspect();
  // Leaves the trade, which ends it for both.
  void LeaveTrade();
  // Requests `account_id`'s sheet and opens the Inspect screen once it arrives.
  // A player from the roster isn't in any party, so their sheet must be fetched
  // before there is anything to draw.
  void WatchForInspect(const std::string& account_id);
  // Checks whether the player the Players list is waiting for has arrived, and
  // opens their screen. Does nothing while no request is pending.
  void AdvanceWatch(const MultiplayerSnapshot& lobby);
  // Cancels the Players list's pending request, if any.
  void StopWatching();
  // Keeps the inspect screen in sync with the lobby, and closes it if the
  // inspected member leaves.
  void RefreshPlayerInspect(const MultiplayerSnapshot& lobby);
  // Does the selected action, either sending it straight to the server or
  // asking for confirmation first.
  void TakePartyAction(PartyAction action);
  // Shows `question` over the party screen; PartyConfirmed() runs on Yes.
  void AskAboutParty(PartyAsk ask, const std::string& question);
  void PartyConfirmed();
  // Shows `message` over the current screen. A refusal is drawn in red.
  void RaisePartyNotice(const std::string& message, bool refusal);
  // Reads what the server says about the party's fight, and puts the player in
  // one that has just started.
  void AdvancePartyFight(const MultiplayerSnapshot& lobby);
  // Opens the fight screen on the fight the party has entered. Whatever the
  // player was doing, they are in the fight now.
  void OpenPartyFight(const MultiplayerSnapshot& lobby);
  // Copies the party into the GameState, so their skills' effects on this
  // character are included in its stats. See GameState::party.
  void SeatParty(const MultiplayerSnapshot& lobby);
  // Whether the fight on screen is the party's rather than a solo one.
  bool in_party_fight() const;
  // Releases the finished run and the fight behind it.
  void DropBossRun();
  // The current lobby, or an empty one for single-player.
  MultiplayerSnapshot Lobby() const;
  void OnBossSelectEvent(ftxui::Event event);
  void OnBossConfirmEvent(ftxui::Event event);
  void OnBossNoticeEvent(ftxui::Event event);
  // Shows a one-button screen with its prompt ready, so every screen dismissed
  // by [Continue] is opened the same way.
  void OpenNotice(Screen screen);
  // The same for a screen that is only a message: `lines` is the text, a
  // refusal is drawn in red, and `button` is the button's label.
  void OpenNotice(Screen screen, std::vector<std::string> lines, bool refusal,
                  const std::string& button);
  // A one-sentence notice split into evenly sized lines. Use this for any
  // notice that names something; otherwise a short name and a long remainder
  // look lopsided.
  void OpenSentenceNotice(Screen screen, const std::string& sentence,
                          bool refusal, const std::string& button);
  // The Symbols row: the claim, or a notice that today's is already claimed.
  void OpenSymbolClaim();
  void OnDailiesEvent(ftxui::Event event);
  void OnNoticeToMainEvent(ftxui::Event event);
  void OnBossFightEvent(ftxui::Event event);
  void OnBossAbortEvent(ftxui::Event event);
  void OnBossResultEvent(ftxui::Event event);
  void OnBossAnalysisEvent(ftxui::Event event);
  void OnOfflineEvent(ftxui::Event event);
  // Releases the finished run and returns to the fight list. Every panel a
  // fight ends on is dismissed with this.
  void LeaveBossRun();
  void OnMenuBoxEvent(ftxui::Event event);
  // Enter on a row of the open box: opens whatever that entry leads to.
  void OpenBoxEntry();
  // Start and Stop toggle the tool; View shows its overlay.
  void OpenAnalysisEntry(AnalysisEntry entry);
  void OnAnalysisEvent(ftxui::Event event);
  void OnKeybindsEvent(ftxui::Event event);
  void OnOptionsEvent(ftxui::Event event);
  void OnJukeboxEvent(ftxui::Event event);
  // Puts the captured key in the waiting slot, or says why it couldn't. Ignores
  // events that aren't keys, so the slot keeps waiting.
  void TakeCapturedKey(const ftxui::Event& key);
  // Leaves the Keybinds screen for the box it was opened from.
  void LeaveKeybinds();
  void LeaveOptions();
  void LeaveJukebox();
  // The bank screen: the bag above the account's storage, the menu a row opens,
  // the amount dialog for a balance, and the card Inspect opens.
  void OnBankEvent(ftxui::Event event);
  void OnBankMenuEvent(ftxui::Event event);
  void OnBankAmountEvent(ftxui::Event event);
  // Shows "Inventory full." or "Bank full." if there was no room.
  void MoveInBank();
  void OpenBankAmount();

  // The Link Skills screen and the menus its rows open. The preset menu is the
  // Hyper tab's, so Move uses the same dialog.
  void OnLinkSkillsEvent(ftxui::Event event);
  void OnLinkSkillMenuEvent(ftxui::Event event);

  void OnShopEvent(ftxui::Event event);
  void OnShopMenuEvent(ftxui::Event event);
  void OnShopInspectEvent(ftxui::Event event);
  // Scrolls every inspect card back to the top, with the left half of the
  // screen taking the arrows. Called as each such screen opens.
  void OpenInspectCards();
  // The equip the open inspect screen compares against the player's gear, and
  // the slot its Equipped card shows until the arrows move it: where Equip
  // would put it, or, on a member's sheet, the slot they wear it in. A null
  // prototype means nothing to compare.
  struct ComparisonSubject {
    const EquipPrototype* proto = nullptr;
    EquipSlot fallback = EQUIP_SLOT_UNSPECIFIED;
  };
  ComparisonSubject InspectSubject() const;
  // The shop item or buy-back row the shop's inspect screen is showing.
  const EquipPrototype* ShopInspectProto() const;
  // The slot of `proto`'s family the Equipped card shows: the one the arrows
  // were left on, or `fallback` if they haven't been used.
  EquipSlot ComparisonSlot(const EquipPrototype& proto,
                           EquipSlot fallback) const;
  // Moves the Equipped card's tab bar by `step`, wrapping like every tab bar.
  // Returns false for an item with one slot, and the arrows then scroll the
  // card sideways instead.
  bool StepComparisonSlot(int step);
  void OnShopBuyEvent(ftxui::Event event);
  // Sets up the buy dialog for a buy-back row, which is priced and limited by
  // the sale rather than by the shop's stock.
  void OpenBuyBackDialog(const BuyBackEntry& entry);
  // Spends what a confirmed buy dialog agreed to, on whichever shelf it was
  // opened over.
  void BuyWhatTheDialogAgreedTo();
  // The skills `skill` boosts. A name several jobs use resolves to the one in
  // the card character's books.
  std::vector<InspectedSkill> BoostedBy(const Skill& skill) const;

  GameState& state_;
  Panels& panels_;
  ControllerView view_;
  SkillBooks books_;
  // Which slot of the inspected ring's family the Equipped card shows, as an
  // index into the family. Unset until the arrows move the tab bar, which lets
  // the card open on the slot Equip would fill. Cleared whenever an inspect
  // screen opens; one member is enough, since only one is open at a time.
  std::optional<int> compare_slot_;
  // The member the inspect screen is showing, so the lobby's next update about
  // them is applied to it.
  std::string inspect_account_;
  // Which list the open Inspect screen came from, which Escape returns to.
  bool inspect_from_players_ = false;
  // Whether the sheet being waited for opens the Achievements screen rather
  // than Inspect.
  bool inspect_achievements_ = false;
  // The player the Players list has requested from the server and is waiting
  // for. Empty once their sheet has arrived, or once they have left.
  std::string inspect_pending_;
  // Whether the open skill or Hyper Stat card shows a party member rather than
  // the player. The card is the same either way, but whose levels it shows and
  // which screen it returns to differ.
  bool card_from_inspect_ = false;
  // The screen the skill card returns to for the player's own character: the
  // main view, or the Link Skills screen that opened it.
  Screen skill_card_return_ = kMain;
  // The measurement the Analysis entry starts and stops. The session owns it,
  // not the controller, since it outlives every screen that reads it.
  BattleAnalysis& analysis_;
  KeyMap& keys_;
  // Catalog key of the item the buy dialog is open on, so the purchase looks up
  // the prototype rather than trusting a pointer to outlive the screen.
  std::string buy_item_;
  // The shelf row the buy dialog was opened on, so moving the cursor can't buy
  // back a different sale.
  int buy_back_row_ = 0;
  int& panel_focus_;
  Screen screen_ = kMain;
  // The item the open modal is about, set once when the player picks it. One
  // ref serves every modal since only one is open at a time; each accessor
  // below checks screen_ to see whose it is.
  ItemRef subject_;
  // The bag row the open modal is about; recovery and selling equips only work
  // in the bag. One row, for the same reason as subject_.
  int bag_row_ = 0;
  // The stack the Etc sale is open on, which is a row in that tab rather than
  // in the equip bag.
  int sell_index_ = 0;
  PresetKind preset_kind_ = PresetKind::kHyperStats;
  // Measures the Sacred Symbol dailies while the player is still on the way
  // to the claim; see OpenMenuEntry.
  SacredDailiesWorker sacred_worker_;
  // The shares the open claim offered, so the claim pays what it showed.
  std::map<std::string, double> sacred_shares_;
  // The slot the open Delete confirmation is about, stored when it opens, since
  // the cursor may have moved by the time it is answered.
  int character_delete_slot_ = -1;
  // The same for Set Offline, with the question naming both characters.
  int character_offline_slot_ = -1;
  // True from a switch until Tui reads it.
  bool character_switched_ = false;
  StatPreset hyper_preset_ = StatPreset::kFirst;
  // How the open Stat Inspect card is read, and where it returns.
  Activity stat_inspect_activity_ = Activity::kFarming;
  std::optional<StatPreset> stat_inspect_gear_;
  Screen stat_inspect_return_ = kMain;
  // The allocation the open Inner Ability confirmation is about, kept separate
  // from the Hyper one above so neither answer can apply to the other.
  StatPreset ability_preset_ = StatPreset::kFirst;
  // The worn symbol the two symbol dialogs are about. Stored so the answer
  // applies to it, wherever the cursor went meanwhile.
  EquipSlot symbol_slot_ = EQUIP_SLOT_UNSPECIFIED;
  int familiar_row_ = 0;
  // The connection, or null for single-player.
  MultiplayerSession* multiplayer_ = nullptr;
  // The pending party action and who it is about, stored so a cursor that moved
  // can't answer a different question.
  PartyAsk party_ask_ = PartyAsk::kNone;
  std::string party_target_;
  // The last notification shown, so a new one is shown once rather than every
  // frame.
  int64_t notification_seen_ = 0;
  // The screen the trade was opened from, which leaving returns to.
  Screen trade_return_ = kPlayerList;
  // The trade this player left, so a late state update doesn't reopen the
  // screen.
  std::string left_trade_id_;
  // The serial of the last notice shown, so each is shown once.
  int64_t party_notice_seen_ = 0;
  // The last trade payment this client added to the bag, so none is applied
  // twice.
  int64_t trade_paid_seen_ = 0;
  bool save_wanted_ = false;
  bool sign_out_wanted_ = false;
  // The clear and timeout cards share their buttons, and [Analysis] returns to
  // whichever opened it.
  ContinuePrompt boss_result_prompt_;
  Screen boss_analysis_from_ = kBossClear;
  // The fight in progress and its catalog entry, so a clear is recorded under
  // the names the reset clock reads.
  std::unique_ptr<BossRun> boss_run_;
  std::string boss_run_key_;
  std::string boss_run_difficulty_;
  // The Liberation's mission being fought, -1 when no Liberation is running;
  // the weapon it pays, fixed at the start; and the seconds its won missions
  // took, which the clear card shows.
  int liberation_mission_ = -1;
  const EquipPrototype* liberation_weapon_ = nullptr;
  double liberation_seconds_ = 0.0;
  // The party's fight, which the run follows. Null for single-player.
  std::unique_ptr<PartyFightAuthority> party_fight_;
  bool quit_requested_ = false;
};

}  // namespace ms

#endif  // MS_SRC_FRONTEND_CONTROLLER_TUI_CONTROLLER_H_
