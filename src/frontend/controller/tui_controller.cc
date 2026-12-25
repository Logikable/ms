#include "src/frontend/controller/tui_controller.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <ctime>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "ftxui/component/event.hpp"
#include "src/build_config.h"
#include "src/character/account/familiar.h"
#include "src/character/character.h"
#include "src/character/character_stats.h"
#include "src/character/consumables.h"
#include "src/character/dailies.h"
#include "src/character/force/symbol.h"
#include "src/character/job_advancement.h"
#include "src/character/matrix/hexa_stat.h"
#include "src/character/progression.h"
#include "src/combat/damage.h"
#include "src/combat/encounter.h"
#include "src/frontend/screens/boss/boss_fight_panel.h"
#include "src/frontend/types.h"
#include "src/frontend/widgets/lists/stat_rows.h"
#include "src/frontend/widgets/text/format.h"
#include "src/frontend/widgets/text/game_names.h"
#include "src/frontend/widgets/text/keys.h"
#include "src/game_state.h"
#include "src/item/equip_instance.h"
#include "src/item/item.h"
#include "src/item/ring_box.h"
#include "src/multiplayer/trade_exchange.h"
#include "src/protos/boss.pb.h"
#include "src/protos/equip.pb.h"
#include "src/protos/scroll.pb.h"
#include "src/protos/skill.pb.h"
#include "src/roster.h"
#include "src/save/save.h"
#include "src/web/page.h"

namespace ms {
namespace {

// The reply to Accept when the bag can't hold the other side's offer. The
// notice wraps it onto several lines.
constexpr char kBagTooFullMessage[] =
    "Your inventory is too full to accept this trade.";

// Width a notice's sentence is wrapped to: wide enough that the longest takes
// two lines, narrow enough that neither line is tiny.
constexpr int kNoticeWidth = 34;

}  // namespace

TuiController::TuiController(GameState& state, Panels& panels,
                             BattleAnalysis& analysis, KeyMap& keys,
                             int& panel_focus, MultiplayerSession* multiplayer)
    : state_(state),
      panels_(panels),
      books_(state.skills),
      analysis_(analysis),
      keys_(keys),
      panel_focus_(panel_focus),
      multiplayer_(multiplayer) {
  // The Inspect screen's panels call these on Enter. They are connected here
  // because every one of those screens is opened by this controller.
  PlayerInspectActions inspect_actions;
  inspect_actions.item = [this]() { OpenPlayerItemInspect(); };
  inspect_actions.skill = [this](const Skill& skill) {
    OpenPlayerSkillInspect(skill);
  };
  inspect_actions.hyper_stat = [this](HyperStatField field) {
    OpenPlayerHyperStatInspect(field);
  };
  inspect_actions.stat = [this](InspectStat stat) {
    OpenPlayerStatInspect(stat);
  };
  inspect_actions.all_stats = [this]() { OpenPlayerAllStats(); };
  inspect_actions.hexa_menu = [this](int index) {
    OpenHexaStatMenu(index, /*from_inspect=*/true);
  };
  panels_.player_inspect.UseActions(std::move(inspect_actions));

  if (multiplayer_ != nullptr) {
    party_fight_ =
        std::make_unique<PartyFightAuthority>(multiplayer_->client());
  }
}

// Every screen with an inspect card opens it scrolled to the top, with the left
// half of the screen taking the arrows.
void TuiController::OpenInspectCards() {
  panels_.inspect.Reset();
  compare_slot_.reset();
  view_.right_card_focused = false;
}

void TuiController::OpenEquipMenu() {
  screen_ = kItemMenu;
  panels_.equipped.OpenMenu();
}

void TuiController::ToggleExpanded(int panel) {
  view_.expanded_panel = view_.expanded_panel == panel ? kNoPanel : panel;
}

void TuiController::OpenInventoryMenu() {
  if (panels_.inventory.on_shop_tab()) {
    panels_.shop.Reset();
    screen_ = kShop;
    return;
  }
  if (panels_.inventory.on_bank_tab()) {
    OpenBank();
    return;
  }
  screen_ = kItemMenu;
  // Enter on a tab opens the tab's menu; Enter on a row opens the item's.
  if (panels_.inventory.on_tab_bar()) {
    panels_.inventory.OpenTabMenu();
  } else {
    panels_.inventory.OpenMenu();
  }
}

void TuiController::OpenApAllocate(StatField field) {
  view_.ap_field = field;
  view_.ap_selector.Reset(state_.character.proto().ap());
  screen_ = kApAlloc;
}

void TuiController::OpenSkillLearn(const Skill& skill) {
  view_.skill_learn = skill;
  view_.sp_selector.Reset(state_.character.LevelsAffordable(skill));
  screen_ = kSkillLearn;
}

void TuiController::OpenSkillMenu(const Skill& skill) {
  view_.skill_menu_skill = skill;
  view_.skill_menu =
      ItemMenu({"Inspect",
                state_.character.SkillToggledOn(skill.name()) ? "Deactivate"
                                                              : "Activate",
                "Close"});
  view_.skill_menu.Reset();
  if (!skill.toggle()) {
    // Hidden rather than dimmed: no other skill in the book has anything to
    // toggle, and a greyed entry on all of them would suggest something that
    // isn't coming.
    view_.skill_menu.Hide(kSkillMenuToggle);
  } else if (state_.character.skill_level(skill) <= 0) {
    view_.skill_menu.Disable(kSkillMenuToggle);
  }
  screen_ = kSkillMenu;
}

void TuiController::OpenSkillInspect(const Skill& skill) {
  Skill scratch;
  view_.skill_inspect = ForJob(skill, state_.character.proto().job(), scratch);
  card_from_inspect_ = false;
  skill_card_return_ = screen_ == kLinkSkillMenu ? kLinkSkills : kMain;
  panels_.skill_inspect_screen.Reset();
  screen_ = kSkillInspect;
}

// The character the open card is about: the player, or the party member on the
// Inspect screen.
const CharacterInstance& TuiController::card_character() const {
  return card_from_inspect_ ? panels_.player_inspect.character()
                            : state_.character;
}

// Read live rather than stored, so spending a point and inspecting again shows
// the new level. This is the learned level; the card decides how to show the
// extra granted levels.
int TuiController::skill_inspect_level() const {
  if (view_.skill_inspect.link_line() != JOB_UNSPECIFIED) {
    // The account's progress on that line, so a skill viewed before it is
    // equipped shows the level it would have rather than 0.
    return card_character().LinkSkillLevelOffered(view_.skill_inspect);
  }
  return card_character().ListedSkillLevel(view_.skill_inspect);
}

int TuiController::skill_inspect_bonus() const {
  return BonusSkillLevels(card_character(), state_.skills);
}

std::vector<InspectedSkill> TuiController::BoostedBy(const Skill& skill) const {
  const CharacterInstance& character = card_character();
  const int bonus = skill_inspect_bonus();
  std::vector<InspectedSkill> boosted;
  for (const std::string& name : BoostedSkillNames(skill)) {
    const Skill* found = nullptr;
    for (const auto& [key, candidate] : state_.skills) {
      if (candidate.name() == name &&
          (found == nullptr || character.HasBookFor(candidate))) {
        found = &candidate;
        if (character.HasBookFor(candidate)) {
          break;
        }
      }
    }
    if (found != nullptr) {
      boosted.push_back({found, character.skill_level(*found), bonus});
    }
  }
  return boosted;
}

std::vector<InspectedTab> TuiController::skill_inspect_tabs() const {
  const CharacterInstance& character = card_character();
  const int bonus = skill_inspect_bonus();
  std::vector<InspectedTab> tabs;
  tabs.push_back({{&view_.skill_inspect, skill_inspect_level(), bonus},
                  BoostedBy(view_.skill_inspect)});
  // A HEXA node's riders have no row of their own, so they are read on its
  // card, in book order.
  if (view_.skill_inspect.hexa_node() != HEXA_NODE_KIND_UNSPECIFIED) {
    const JobAdvancement book =
        AdvancementForJobStage(character.proto().job(), kSixthJobStage);
    for (const Skill* rider : books_.Page(book)) {
      if (rider->hexa_core() == view_.skill_inspect.name()) {
        tabs.push_back(
            {{rider, character.skill_level(*rider), bonus}, BoostedBy(*rider)});
      }
    }
  }
  return tabs;
}

void TuiController::OpenAllStats() {
  screen_ = kAllStats;
}

void TuiController::RaiseHyperStat(HyperStatField field, StatPreset preset) {
  state_.character.AllocateHyperStat(field, preset);
}

void TuiController::UnlearnSkill(const Skill& skill) {
  state_.character.UnlearnSkill(skill);
}

void TuiController::LowerHyperStat(HyperStatField field, StatPreset preset) {
  state_.character.RefundHyperStat(field, preset);
}

void TuiController::OpenHyperStatInspect(HyperStatField field,
                                         StatPreset preset) {
  view_.hyper_field = field;
  hyper_preset_ = preset;
  card_from_inspect_ = false;
  screen_ = kHyperStatInspect;
}

void TuiController::OpenStatInspect(InspectStat stat, Activity activity,
                                    std::optional<StatPreset> gear,
                                    Screen back) {
  view_.stat_inspect = stat;
  stat_inspect_activity_ = activity;
  stat_inspect_gear_ = gear;
  stat_inspect_return_ = back;
  card_from_inspect_ = false;
  screen_ = kStatInspect;
}

StatBreakdown TuiController::stat_inspect_breakdown() const {
  return StatBreakdownFor(card_character(), state_.skills, view_.stat_inspect,
                          stat_inspect_activity_, stat_inspect_gear_);
}

int TuiController::hyper_inspect_level() const {
  return card_character().hyper_stat_level(view_.hyper_field, hyper_preset_);
}

int TuiController::hyper_inspect_max_level() const {
  return card_character().max_hyper_stat_level();
}

void TuiController::OpenHyperReset(StatPreset preset) {
  hyper_preset_ = preset;
  // Starts on Cancel: the points are refunded, but the allocation isn't
  // restored, and it is fourteen rows of work.
  view_.hyper_reset_prompt.Open(/*cancel_selected=*/true);
  screen_ = kHyperReset;
}

void TuiController::OpenVMatrixReset() {
  // Starts on Cancel, like the Hyper question: the points are refunded, but
  // rebuilding a matrix is much more work than fourteen rows.
  view_.v_matrix_reset_prompt.Open(/*cancel_selected=*/true);
  screen_ = kVMatrixReset;
}

std::string TuiController::hyper_reset_question() const {
  // Uses the tab's own name, so the question says what the row does. No in-use
  // mark, since which preset is in use isn't what is being reset.
  return "Reset " +
         PresetSlotName(hyper_preset_, state_.character.autoswap_presets()) +
         " Hyper Stats?";
}

void TuiController::ToggleAbilityLock(int index, StatPreset preset) {
  const AbilityPreset& ability = state_.character.ability(preset);
  if (index < 0 || index >= ability.lines_size()) {
    return;
  }
  state_.character.LockAbilityLine(index, !ability.lines(index).locked(),
                                   preset);
}

void TuiController::OpenAbilityReroll(StatPreset preset) {
  ability_preset_ = preset;
  // Starts on Confirm: a player rerolling usually rerolls many times, and each
  // costs the same honor whatever comes out.
  view_.ability_reroll_prompt.Open();
  screen_ = kAbilityReroll;
}

std::vector<AbilityLine> TuiController::ability_reroll_lines() const {
  std::vector<AbilityLine> lines;
  for (const AbilityLine& line :
       state_.character.ability(ability_preset_).lines()) {
    if (!line.locked()) {
      lines.push_back(line);
    }
  }
  return lines;
}

void TuiController::ToggleConsumable(ConsumableType type) {
  state_.character.ToggleConsumable(type);
}

void TuiController::OpenBuffMenu(ConsumableType type) {
  view_.buff_type = type;
  view_.buff_menu.Reset();
  // The switch is labelled with what pressing it does, i.e. the state it would
  // put the buff in, not its current state.
  view_.buff_menu.SetLabel(
      kBuffMenuToggle,
      state_.character.ConsumableActive(type) ? "Disable" : "Enable");
  // A buff already bought can't be bought again. The entry stays on the menu,
  // greyed out, since a missing entry would be more surprising.
  if (state_.character.ConsumableOwned(type)) {
    view_.buff_menu.Disable(kBuffMenuBuyPerm);
  }
  screen_ = kBuffMenu;
}

void TuiController::OpenHexaStatMenu(int index, bool from_inspect) {
  view_.hexa_node = index;
  view_.hexa_from_inspect = from_inspect;
  view_.hexa_menu.Reset();
  const CharacterInstance& character = hexa_character();
  const bool opened = index < character.hexa_stats().nodes_size();
  if (from_inspect || !opened) {
    view_.hexa_menu.Hide(kHexaStatMenuChange);
    view_.hexa_menu.Hide(kHexaStatMenuReset);
  }
  if (from_inspect) {
    view_.hexa_menu.Hide(kHexaStatMenuAction);
    if (!opened) {
      view_.hexa_menu.Disable(kHexaStatMenuInspect);
    }
  } else if (opened) {
    view_.hexa_menu.SetLabel(kHexaStatMenuAction, "Enhance");
    if (!HexaStatCanEnhance()) {
      view_.hexa_menu.Disable(kHexaStatMenuAction);
    }
    if (HexaStatNodeLevels(character.hexa_stats().nodes(index)) <
        kHexaStatResetLevel) {
      view_.hexa_menu.Disable(kHexaStatMenuReset);
    }
  } else {
    // Nothing to read before it opens.
    view_.hexa_menu.Hide(kHexaStatMenuInspect);
    view_.hexa_menu.SetLabel(kHexaStatMenuAction, "Activate");
    const HexaStatPrice price = HexaStatOpenPrice(index);
    if (character.sol_erda_energy() < price.energy ||
        character.sol_erda_fragments() < price.fragments) {
      view_.hexa_menu.Disable(kHexaStatMenuAction);
    }
  }
  screen_ = kHexaStatMenu;
}

bool TuiController::HexaStatCanEnhance() const {
  const HexaStats& stats = state_.character.hexa_stats();
  if (view_.hexa_node >= stats.nodes_size()) {
    return false;
  }
  const int64_t price = HexaStatEnhancePrice(stats.nodes(view_.hexa_node));
  return price > 0 && state_.character.sol_erda_fragments() >= price;
}

const CharacterInstance& TuiController::hexa_character() const {
  return view_.hexa_from_inspect ? panels_.player_inspect.character()
                                 : state_.character;
}

Screen TuiController::HexaStatReturn() const {
  return view_.hexa_from_inspect ? kPlayerInspect : kMain;
}

void TuiController::OnHexaStatMenuEvent(ftxui::Event event) {
  const MenuKey key = view_.hexa_menu.OnEvent(event);
  if (key == MenuKey::kClosed) {
    screen_ = HexaStatReturn();
  }
  if (key != MenuKey::kChosen) {
    return;
  }
  const CharacterInstance& character = hexa_character();
  const bool opened = view_.hexa_node < character.hexa_stats().nodes_size();
  const StatField main_stat = PrimaryStatField(character.proto().job());
  switch (view_.hexa_menu.selected()) {
    case kHexaStatMenuInspect:
      if (opened) {
        screen_ = kHexaStatInspect;
      }
      return;
    case kHexaStatMenuAction:
      if (!opened) {
        panels_.hexa_activate.Open(character.hexa_stats(), main_stat);
        screen_ = kHexaStatActivate;
      } else if (HexaStatCanEnhance()) {
        panels_.hexa_enhance.Open();
        screen_ = kHexaStatEnhance;
      }
      return;
    case kHexaStatMenuChange:
      panels_.hexa_activate.OpenChange(character.hexa_stats(), view_.hexa_node,
                                       main_stat);
      screen_ = kHexaStatActivate;
      return;
    case kHexaStatMenuReset:
      // Starts on Cancel: the levels it clears are not paid back.
      view_.hexa_reset_prompt.Open(/*cancel_selected=*/true);
      screen_ = kHexaStatResetConfirm;
      return;
    default:
      screen_ = HexaStatReturn();
      return;
  }
}

void TuiController::OnHexaStatActivateEvent(ftxui::Event event) {
  switch (panels_.hexa_activate.OnEvent(event)) {
    case HexaStatActivatePanel::Result::kAccept:
      if (!panels_.hexa_activate.changing()) {
        view_.hexa_confirm_prompt.Open();
        screen_ = kHexaStatConfirm;
        break;
      }
      {
        const HexaStatNode& draft = panels_.hexa_activate.draft();
        state_.character.ReselectHexaStatNode(view_.hexa_node, draft.primary(),
                                              draft.first(), draft.second());
      }
      screen_ = kMain;
      break;
    case HexaStatActivatePanel::Result::kCancel:
      screen_ = kMain;
      break;
    case HexaStatActivatePanel::Result::kPending:
      break;
  }
}

// Cancel goes back to the picks, which are kept.
void TuiController::OnHexaStatConfirmEvent(ftxui::Event event) {
  switch (view_.hexa_confirm_prompt.OnEvent(event)) {
    case ConfirmChoice::kConfirmed: {
      const HexaStatNode& draft = panels_.hexa_activate.draft();
      state_.character.OpenHexaStatNode(draft.primary(), draft.first(),
                                        draft.second());
      screen_ = kMain;
      break;
    }
    case ConfirmChoice::kCancelled:
      screen_ = kHexaStatActivate;
      break;
    case ConfirmChoice::kPending:
      break;
  }
}

// Back to the menu it was opened from, as the buff card does.
void TuiController::OnHexaStatInspectEvent(ftxui::Event event) {
  if (IsBack(event) || IsForward(event)) {
    screen_ = kHexaStatMenu;
  }
}

void TuiController::OnHexaStatEnhanceEvent(ftxui::Event event) {
  switch (panels_.hexa_enhance.OnEvent(event, HexaStatCanEnhance())) {
    case HexaStatEnhancePanel::Result::kEnhance: {
      const HexaStatNode before =
          state_.character.hexa_stats().nodes(view_.hexa_node);
      if (state_.character.EnhanceHexaStatNode(view_.hexa_node)) {
        if (const std::optional<HexaStatSlot> raised = HexaStatRaised(
                before, state_.character.hexa_stats().nodes(view_.hexa_node))) {
          panels_.hexa_enhance.Light(*raised);
        }
      }
      break;
    }
    case HexaStatEnhancePanel::Result::kCancel:
      screen_ = kMain;
      break;
    case HexaStatEnhancePanel::Result::kPending:
      break;
  }
}

void TuiController::OnHexaStatResetEvent(ftxui::Event event) {
  switch (view_.hexa_reset_prompt.OnEvent(event)) {
    case ConfirmChoice::kConfirmed:
      state_.character.ResetHexaStatNode(view_.hexa_node);
      screen_ = kMain;
      break;
    case ConfirmChoice::kCancelled:
      screen_ = kHexaStatMenu;
      break;
    case ConfirmChoice::kPending:
      break;
  }
}

void TuiController::OpenBuffBuy(ConsumableType type) {
  view_.buff_type = type;
  // Starts on Cancel: buying a buff permanently costs hundreds of millions, so
  // Enter alone must not buy it.
  view_.buff_buy_prompt.Open(/*cancel_selected=*/true);
  screen_ = kBuffBuy;
}

int64_t TuiController::buff_buy_price() const {
  const ConsumableInfo* info = ConsumableInfoFor(view_.buff_type);
  return info == nullptr ? 0 : info->permanent_price;
}

bool TuiController::buff_buy_affordable() const {
  return state_.character.proto().meso() >= buff_buy_price();
}

void TuiController::OpenJobMenu(Job job) {
  view_.job_advance = job;
  view_.job_menu.Reset();
  screen_ = kJobMenu;
}

void TuiController::OpenPresetMenu(PresetKind kind, StatPreset slot) {
  preset_kind_ = kind;
  view_.preset_slot = slot;
  view_.preset_menu.Reset();
  // Use does nothing while autoswap is choosing, or on the preset already in
  // use. The entry stays visible either way, since a missing entry would be
  // more surprising.
  if (state_.character.autoswap_presets() ||
      state_.character.SlotInUse(kind) == slot) {
    view_.preset_menu.Disable(kPresetMenuUse);
  }
  screen_ = kPresetMenu;
}

void TuiController::OpenPresetMove(PresetKind kind, StatPreset slot,
                                   Screen back) {
  preset_kind_ = kind;
  view_.preset_slot = slot;
  view_.preset_return = back;
  // Starts on the preset the menu was opened on, since swapping it with itself
  // does nothing.
  view_.preset_move_row = IndexOf(slot);
  screen_ = kPresetMove;
}

void TuiController::OnPresetMenuEvent(ftxui::Event event) {
  const MenuKey key = view_.preset_menu.OnEvent(event);
  if (key == MenuKey::kClosed) {
    screen_ = kMain;
  }
  if (key != MenuKey::kChosen) {
    return;
  }
  switch (view_.preset_menu.selected()) {
    case kPresetMenuUse:
      state_.character.SetSlotInUse(preset_kind_, view_.preset_slot);
      break;
    case kPresetMenuMove:
      OpenPresetMove(preset_kind_, view_.preset_slot, kMain);
      return;
    default:
      break;
  }
  screen_ = kMain;
}

void TuiController::OnPresetMoveEvent(ftxui::Event event) {
  if (const int step = UpDownStep(event); step != 0) {
    // Cancel comes after the last preset, and the cursor wraps around.
    view_.preset_move_row =
        StepCursor(view_.preset_move_row, step, kNumStatPresets + 1);
    return;
  }
  if (IsBack(event)) {
    screen_ = view_.preset_return;
    return;
  }
  if (!IsForward(event)) {
    return;
  }
  if (view_.preset_move_row < kNumStatPresets) {
    state_.character.SwapPresets(preset_kind_, view_.preset_slot,
                                 StatPresetAt(view_.preset_move_row));
    // The character holds a copy of the account's Legion.
    if (preset_kind_ == PresetKind::kLegion) {
      *state_.account.mutable_legion() = state_.character.legion();
    }
  }
  screen_ = view_.preset_return;
}

void TuiController::OpenJobAdvance(Job job) {
  view_.job_advance = job;
  // Starts on Cancel: an advancement can't be undone, so Enter alone must not
  // pick a job the player was only reading about.
  view_.job_advance_prompt.Open(/*cancel_selected=*/true);
  screen_ = kJobAdvance;
}

void TuiController::OpenMapSelect() {
  screen_ = kMapSelect;
  panels_.map_select.Reset();
}

bool TuiController::capturing_key() const {
  if (panels_.character.editing_username() || panels_.equipped.renaming()) {
    return true;
  }
  return screen_ == kKeybinds && panels_.keybinds.capturing();
}

void TuiController::OpenMenuEntry(MenuEntry entry) {
  // The box opens with the cursor still on the entry below it, which the
  // player presses Up to leave.
  panels_.menu.OpenBox(entry);
  // The claim is a keypress away, so the measurement it pays by starts now.
  if (entry == MenuEntry::kDailies &&
      DailiesAvailable(state_.character.DailiesClaimedAt(),
                       static_cast<int64_t>(std::time(nullptr)))) {
    sacred_worker_.Start(state_, std::chrono::steady_clock::now());
  }
  screen_ = kMenuBox;
}

void TuiController::OpenDailiesEntry(DailiesEntry entry) {
  // Opening the row is what the gold was pointing to, so it clears here.
  state_.account.MarkSeen(MenuPanel::seen_key(entry));
  switch (entry) {
    case DailiesEntry::kBoss:
      screen_ = kBossSelect;
      panels_.boss_select.Reset();
      return;
    case DailiesEntry::kSymbols:
      OpenSymbolClaim();
      return;
  }
}

bool TuiController::Connected() {
  MultiplayerSnapshot lobby = Lobby();
  if (lobby.state == ConnectionState::kConnected) {
    return true;
  }
  // Request a reconnect on the way out. Whatever blocked the connection may be
  // fixed (usually a server redeploy), and finding out shouldn't require
  // restarting the game.
  if (multiplayer_ != nullptr) {
    multiplayer_->client().Reconnect();
  }
  // The notice is shown over the main view rather than the box that opened it,
  // so closing it takes the player somewhere real.
  panels_.menu.CloseBox();
  screen_ = kMain;
  RaisePartyNotice(
      lobby.message.empty() ? "Could not reach the server." : lobby.message,
      /*refusal=*/true);
  return false;
}

void TuiController::LeaveMultiplayerScreen() {
  // Back to the box it was opened from, which is still open where the player
  // left it, the same way Keybinds and Options close. Going to the main view
  // instead would leave the box open with the cursor inside it, and the menu
  // row draws no cursor while that is the case.
  screen_ = kMenuBox;
}

void TuiController::OpenPartySelect() {
  if (!Connected()) {
    return;
  }
  panels_.party_select.SetSnapshot(Lobby());
  panels_.party_select.Reset();
  screen_ = kPartySelect;
}

void TuiController::OpenPlayerList() {
  if (!Connected()) {
    return;
  }
  panels_.player_list.SetSnapshot(Lobby());
  panels_.player_list.Reset();
  screen_ = kPlayerList;
}

ItemRef TuiController::SelectedItem() const {
  if (panel_focus_ == kEquipPanel) {
    return ItemRef::Equipped(panels_.equipped.selected_slot(),
                             panels_.equipped.gear_preset());
  }
  return ItemRef::InBag(panels_.inventory.selected());
}

const EquipTabItem* TuiController::inspect_item() const {
  if (screen_ != kInspect) {
    return nullptr;
  }
  return subject_.Get(state_.character);
}

const ItemPrototype* TuiController::item_inspect_item() const {
  if (screen_ != kItemInspect) {
    return nullptr;
  }
  const std::vector<StackableItem>& stacks = state_.character.stackables();
  int index = panels_.inventory.selected_stack();
  if (index < 0 || index >= static_cast<int>(stacks.size())) {
    return nullptr;
  }
  return &stacks[index].prototype();
}

// The preset the Equipped panel is showing: the gear the player is looking at,
// and the gear Equip would replace.
StatPreset TuiController::ComparisonPreset() const {
  return panels_.equipped.gear_preset();
}

const EquipInstance* TuiController::WornForComparison(
    const EquipPrototype& proto) const {
  EquipSlot slot = ComparisonSlot(
      proto, state_.character.SlotToFill(proto, ComparisonPreset()));
  if (slot == EQUIP_SLOT_UNSPECIFIED) {
    return nullptr;
  }
  return state_.character.WornAt(ComparisonPreset(), slot);
}

EquipSlot TuiController::ComparisonSlot(const EquipPrototype& proto,
                                        EquipSlot fallback) const {
  std::vector<EquipSlot> family = SlotFamily(proto.equip_slot());
  if (!compare_slot_.has_value() || family.size() < 2) {
    return fallback;
  }
  return family[std::clamp(*compare_slot_, 0,
                           static_cast<int>(family.size()) - 1)];
}

InspectPanel::ComparisonSlots TuiController::comparison_slots() const {
  ComparisonSubject subject = InspectSubject();
  if (subject.proto == nullptr) {
    return {};
  }
  InspectPanel::ComparisonSlots slots;
  EquipSlot showing = ComparisonSlot(*subject.proto, subject.fallback);
  for (EquipSlot slot : SlotFamily(subject.proto->equip_slot())) {
    if (slot == showing) {
      slots.active = static_cast<int>(slots.worn.size());
    }
    slots.worn.push_back(state_.character.WornAt(ComparisonPreset(), slot));
  }
  return slots;
}

// The shop item or buy-back row kShopInspect is showing, as a prototype. A
// stackable has no slot and returns nullptr.
const EquipPrototype* TuiController::ShopInspectProto() const {
  const BuyBackEntry* entry = panels_.shop.selected_buy_back();
  if (entry == nullptr) {
    return panels_.shop.selected_item();
  }
  if (!entry->has_equip()) {
    return nullptr;
  }
  return FindEquipByName(state_.equips, entry->equip().equip_name());
}

TuiController::ComparisonSubject TuiController::InspectSubject() const {
  const EquipTabItem* item = nullptr;
  switch (screen_) {
    // An item already worn is itself the comparison, so it is compared against
    // nothing and its card has no tab bar.
    case kInspect:
      item = subject_.equipped() ? nullptr : inspect_item();
      break;
    case kShopInspect: {
      const EquipPrototype* proto = ShopInspectProto();
      if (proto == nullptr) {
        return {};
      }
      return {proto, state_.character.SlotToFill(*proto, ComparisonPreset())};
    }
    case kBoxInspect: {
      const EquipPrototype* proto = panels_.box.selected_equip();
      if (proto == nullptr) {
        return {};
      }
      return {proto, state_.character.SlotToFill(*proto, ComparisonPreset())};
    }
    case kBankInspect:
      item = panels_.bank.selected_equip();
      break;
    case kTradeInspect:
      item = view_.trade_inspect_equip.get();
      break;
    // The member's own slot, not the one Equip would fill: the viewer wants to
    // know what they wear in the same slot, and the member's gear isn't moving.
    case kPlayerItemInspect: {
      const EquipInstance* theirs = panels_.player_inspect.selected_item();
      if (theirs == nullptr) {
        return {};
      }
      return {&theirs->prototype(), panels_.player_inspect.selected_slot()};
    }
    default:
      return {};
  }
  if (item == nullptr) {
    return {};
  }
  return {&item->prototype(),
          state_.character.SlotToFill(item->prototype(), ComparisonPreset())};
}

bool TuiController::StepComparisonSlot(int step) {
  ComparisonSubject subject = InspectSubject();
  if (subject.proto == nullptr) {
    return false;
  }
  std::vector<EquipSlot> family = SlotFamily(subject.proto->equip_slot());
  int count = static_cast<int>(family.size());
  if (count < 2) {
    return false;
  }
  EquipSlot showing = ComparisonSlot(*subject.proto, subject.fallback);
  int at = 0;
  for (int i = 0; i < count; ++i) {
    if (family[i] == showing) {
      at = i;
    }
  }
  compare_slot_ = (at + count + step % count) % count;
  return true;
}

std::optional<int64_t> TuiController::CombatPowerDelta(
    const EquipTabItem* item, std::optional<EquipSlot> fallback) const {
  if (item == nullptr) {
    return std::nullopt;
  }
  const StatPreset gear = ComparisonPreset();
  // The slot the Equipped card is showing, so the number prices the swap the
  // card describes. For a ring, that is whichever of the four the tab bar is
  // on.
  const EquipSlot slot = ComparisonSlot(
      item->prototype(),
      fallback.value_or(state_.character.SlotToFill(item->prototype(), gear)));
  if (slot == EQUIP_SLOT_UNSPECIFIED) {
    return std::nullopt;
  }
  return PowerAt(state_.character.Wearing(*item, gear, slot), gear) -
         PowerAt(state_.character, gear);
}

int64_t TuiController::PowerAt(const CharacterInstance& character,
                               StatPreset gear) const {
  return CombatPowerWearing(state_.account.power_display(), character,
                            state_.skills, gear);
}

std::optional<int64_t> TuiController::flame_delta() const {
  const EquipInstance* item = upgrade_item();
  const std::optional<FlameLines>& after = panels_.flame.after();
  if (item == nullptr || !after.has_value()) {
    return std::nullopt;
  }
  Equip rolled = item->equip_state();
  *rolled.mutable_flame() = *after;
  return RolledDelta(*item, EquipInstance(item->prototype(), rolled));
}

std::optional<int64_t> TuiController::cube_delta() const {
  const EquipInstance* item = upgrade_item();
  const std::optional<Potential>& after = panels_.cube.after();
  if (item == nullptr || !after.has_value()) {
    return std::nullopt;
  }
  Equip rolled = item->equip_state();
  *MutablePotentialOf(rolled, CubeOf(panels_.cube.selected_cube()).track) =
      *after;
  return RolledDelta(*item, EquipInstance(item->prototype(), rolled));
}

RunningCombatPower TuiController::flame_running() const {
  const EquipInstance* item = upgrade_item();
  const FlameLines* opened = panels_.flame.opened_with();
  if (item == nullptr || opened == nullptr) {
    return {};
  }
  Equip start = item->equip_state();
  *start.mutable_flame() = *opened;
  return RunningFrom(EquipInstance(item->prototype(), start), *item,
                     panels_.flame.rolled());
}

RunningCombatPower TuiController::cube_running() const {
  const EquipInstance* item = upgrade_item();
  const Potential* opened = panels_.cube.opened_with();
  if (item == nullptr || opened == nullptr) {
    return {};
  }
  Equip start = item->equip_state();
  *MutablePotentialOf(start, CubeOf(panels_.cube.selected_cube()).track) =
      *opened;
  return RunningFrom(EquipInstance(item->prototype(), start), *item,
                     panels_.cube.rolled());
}

RunningCombatPower TuiController::soul_running() const {
  const EquipInstance* item = upgrade_item();
  const Soul* opened = panels_.soul.opened_with();
  if (item == nullptr || opened == nullptr) {
    return {};
  }
  Equip start = item->equip_state();
  *start.mutable_soul() = *opened;
  return RunningFrom(EquipInstance(item->prototype(), start), *item,
                     panels_.soul.rolled());
}

// A familiar the comparison preset doesn't summon gives nothing, so its
// change reads 0.
RunningCombatPower TuiController::familiar_cube_running() const {
  const Familiar* opened = panels_.familiar_cube.opened_with();
  if (opened == nullptr) {
    return {};
  }
  FamiliarBook book = state_.character.familiars();
  for (Familiar& familiar : *book.mutable_familiars()) {
    if (familiar.name() == opened->name()) {
      *familiar.mutable_lines() = opened->lines();
    }
  }
  const StatPreset gear = ComparisonPreset();
  // Our own CP whatever the option says: GMS CP counts no familiars, so it
  // would price every roll at 0.
  const PowerDisplay display = POWER_DISPLAY_CUSTOM_CP;
  const int64_t start = CombatPowerWearing(
      display, state_.character.WithFamiliars(book), state_.skills, gear);
  if (!panels_.familiar_cube.rolled()) {
    return {start, std::nullopt};
  }
  const int64_t now =
      CombatPowerWearing(display, state_.character, state_.skills, gear);
  return {start, now - start};
}

std::optional<int64_t> TuiController::WornPower(
    const EquipInstance& item) const {
  const StatPreset gear =
      subject_.equipped() ? subject_.preset() : ComparisonPreset();
  const EquipSlot slot =
      subject_.equipped() ? subject_.slot()
                          : state_.character.SlotToFill(item.prototype(), gear);
  if (slot == EQUIP_SLOT_UNSPECIFIED) {
    return std::nullopt;
  }
  return PowerAt(state_.character.Wearing(item, gear, slot), gear);
}

// Both sides wear the item, so a bag item prices After against Before, not
// against whatever the slot holds now.
std::optional<int64_t> TuiController::RolledDelta(
    const EquipInstance& item, const EquipInstance& rolled) const {
  const std::optional<int64_t> before = WornPower(item);
  const std::optional<int64_t> after = WornPower(rolled);
  if (!before.has_value() || !after.has_value()) {
    return std::nullopt;
  }
  return *after - *before;
}

RunningCombatPower TuiController::RunningFrom(const EquipInstance& start,
                                              const EquipInstance& now,
                                              bool rolled) const {
  RunningCombatPower power;
  power.start = WornPower(start);
  if (rolled) {
    power.delta = RolledDelta(start, now);
  }
  return power;
}

std::optional<int64_t> TuiController::inspect_delta() const {
  // An item already worn would replace itself, and a stackable is never worn.
  // Neither has a number to show.
  if (subject_.equipped()) {
    return std::nullopt;
  }
  return CombatPowerDelta(inspect_item());
}

std::optional<int64_t> TuiController::player_item_delta() const {
  // Priced into the slot the member wears it in, which is the slot this
  // screen's card opens on; see player_item_comparison.
  return CombatPowerDelta(panels_.player_inspect.selected_item(),
                          panels_.player_inspect.selected_slot());
}

// A second copy of a worn ring compares against the worn one, which is what
// Equip would swap it for.
const EquipTabItem* TuiController::inspect_comparison() const {
  // An item already worn is itself the comparison, so there is nothing to
  // compare it with.
  if (subject_.equipped()) {
    return nullptr;
  }
  const EquipTabItem* item = inspect_item();
  if (item == nullptr) {
    return nullptr;
  }
  return WornForComparison(item->prototype());
}

// The viewer's own item in the slot the member's cursor is on. By slot rather
// than by what it would replace: the member's gear isn't moving, and the viewer
// wants to know what they wear in the same slot.
const EquipTabItem* TuiController::player_item_comparison() const {
  const EquipInstance* theirs = panels_.player_inspect.selected_item();
  EquipSlot slot = panels_.player_inspect.selected_slot();
  if (theirs == nullptr || slot == EQUIP_SLOT_UNSPECIFIED) {
    return nullptr;
  }
  return state_.character.WornAt(ComparisonPreset(),
                                 ComparisonSlot(theirs->prototype(), slot));
}

// Keys on the main view, after every screen above it has had a chance. Back
// here means leaving the game, since there is nothing left to back out of.
bool TuiController::OnMainViewEvent(ftxui::Event event) {
  // An open name field takes every key it can: Escape closes the field rather
  // than the game, and Tab must not move focus off a panel mid-edit. This only
  // declines the keys so the panel receives them.
  if (panels_.character.editing_username() || panels_.equipped.renaming()) {
    return false;
  }
  if (IsBack(event)) {
    if (view_.expanded_panel != kNoPanel) {
      // An expanded panel fills the screen, so Escape closes it rather than the
      // game, like [Close], one view at a time.
      view_.expanded_panel = kNoPanel;
      return true;
    }
    // The browser has no Quit: closing the tab is how a player leaves.
    if (!kWebBuild) {
      OpenQuit();
    }
    return true;
  }
  if (!IsSwitchPanel(event)) {
    return false;
  }
  if (view_.expanded_panel != kNoPanel) {
    // Nowhere to move to: the other panels aren't drawn.
    return true;
  }
  // Move to the next panel on screen, wrapping around. The character panel is
  // always on screen, so this always lands. Backwards adds kNumPanels - 1
  // rather than subtracting 1, so the modulo never sees a negative and both
  // directions share one path.
  int step = event == ftxui::Event::Tab ? 1 : kNumPanels - 1;
  do {
    panel_focus_ = (panel_focus_ + step) % kNumPanels;
  } while (!PanelVisible(panel_focus_));
  // Arriving on a panel counts as viewing whichever tab was left open on it.
  // Without this, a gold tab the player is already on could only be cleared by
  // moving off it and back.
  if (panel_focus_ == kInventoryPanel) {
    panels_.inventory.MarkActiveTabSeen();
  }
  if (panel_focus_ == kCharPanel) {
    panels_.character.MarkActiveTabSeen();
  }
  return true;
}

void TuiController::NoticeAchievements(const std::vector<Achievement>& earned) {
  if (!earned.empty()) {
    view_.notification.Raise(AchievementNotice(earned));
  }
}

void TuiController::NoticeUpdate() {
  view_.notification.Raise({"Refresh to download update"});
}

void TuiController::OnAchievementsEvent(ftxui::Event event) {
  if (panels_.achievements.OnEvent(event) ==
      AchievementsPanel::Action::kClose) {
    // Back to the box it was opened from, like Legion.
    screen_ = kMenuBox;
  }
}

void TuiController::OnPlayerAchievementsEvent(ftxui::Event event) {
  if (panels_.achievements.OnEvent(event) ==
      AchievementsPanel::Action::kClose) {
    StopWatching();
    screen_ = kPlayerList;
  }
}

void TuiController::CloseMainViewDropdown() {
  switch (screen_) {
    // Each of these resets its menu when it opens, so the screen is all that
    // keeps one open.
    case kItemMenu:
    case kSkillMenu:
    case kJobMenu:
    case kBuffMenu:
    case kPresetMenu:
      break;
    case kHexaStatMenu:
      if (view_.hexa_from_inspect) {
        return;
      }
      break;
    // Also opened from the Legion and Link Skills screens, which aren't the
    // main view.
    case kPresetMove:
      if (view_.preset_return != kMain) {
        return;
      }
      break;
    // OnEvent reopens a box still open on the main view.
    case kMenuBox:
      panels_.menu.CloseBox();
      break;
    default:
      return;
  }
  screen_ = kMain;
}

bool TuiController::OnEvent(ftxui::Event event) {
  // A panel can disappear from under the cursor: the game starts focused on the
  // equipped panel, which a level 1 character hasn't unlocked. This is fixed
  // before dispatch, so no key reaches a panel that isn't drawn.
  EnsureFocusIsVisible();
  // A rank-up stays gold until the player's next action, counted here. It is
  // cleared before dispatch, so the key that raises the rank sets it again on
  // its way through. Custom is the ticker's redraw, not a player action.
  if (event != ftxui::Event::Custom) {
    view_.ability_rank_up = false;
    panels_.cube.TouchRankUp();
  }
  // The notice is drawn over whatever is on screen, so it gets keys before the
  // screen under it.
  if (view_.party_notice_prompt.open()) {
    view_.party_notice_prompt.OnEvent(event);
    return true;
  }
  // Tab leaves a dropdown for the next panel. An expanded panel has no next
  // one, so there the dropdown keeps the key, as every other screen does.
  if (IsSwitchPanel(event) && view_.expanded_panel == kNoPanel) {
    CloseMainViewDropdown();
  }
  bool handled = true;
  if (screen_ == kMain) {
    handled = OnMainViewEvent(event);
  } else {
    OnModalEvent(event);
  }
  // A screen opened from a Menu box leaves to the main view, but the box is
  // still open, and the menu row draws no cursor while it is. Back to the box
  // instead, wherever the screen was opened from. A screen that means to leave
  // the menu behind closes the box first.
  if (screen_ == kMain && panels_.menu.box_open()) {
    screen_ = kMenuBox;
  }
  return handled;
}

void TuiController::OnModalEvent(ftxui::Event event) {
  switch (screen_) {
    case kItemMenu:
      return OnItemMenuEvent(event);
    // Both are one screen to the player: any key closes it.
    case kInspect:
    case kItemInspect:
      return OnInspectEvent(event);
    case kScrollSelect:
      return OnScrollSelectEvent(event);
    case kScrollResult:
      return OnScrollResultEvent(event);
    case kApAlloc:
      return OnApAllocEvent(event);
    case kSkillLearn:
      return OnSkillLearnEvent(event);
    case kSkillMenu:
      return OnSkillMenuEvent(event);
    // Read-only screens, so they close the same way.
    case kSkillInspect:
    case kAllStats:
    case kHyperStatInspect:
      return OnSkillInspectEvent(event);
    case kStatInspect:
      // Only a key that means leaving closes it; see OnPlayerAllStatsEvent.
      if (IsBack(event) || IsForward(event)) {
        screen_ = stat_inspect_return_;
      }
      return;
    case kJobMenu:
      return OnJobMenuEvent(event);
    case kPresetMenu:
      return OnPresetMenuEvent(event);
    case kPresetMove:
      return OnPresetMoveEvent(event);
    case kBuffMenu:
      return OnBuffMenuEvent(event);
    case kBuffInfo:
      return OnBuffInfoEvent(event);
    case kBuffBuy:
      return OnBuffBuyEvent(event);
    case kHexaStatMenu:
      return OnHexaStatMenuEvent(event);
    case kHexaStatActivate:
      return OnHexaStatActivateEvent(event);
    case kHexaStatConfirm:
      return OnHexaStatConfirmEvent(event);
    case kHexaStatInspect:
      return OnHexaStatInspectEvent(event);
    case kHexaStatEnhance:
      return OnHexaStatEnhanceEvent(event);
    case kHexaStatResetConfirm:
      return OnHexaStatResetEvent(event);
    case kJobInspect:
      return OnJobInspectEvent(event);
    case kJobAdvance:
      return OnJobAdvanceEvent(event);
    case kStarForce:
      return OnStarForceEvent(event);
    case kCubing:
      return OnCubeEvent(event);
    case kFlaming:
      return OnFlameEvent(event);
    case kSouling:
      return OnSoulEvent(event);
    case kStarForceResult:
      return OnStarForceResultEvent(event);
    case kHammer:
      return OnHammerEvent(event);
    case kHammerResult:
      return OnHammerResultEvent(event);
    case kPolish:
      return OnPolishEvent(event);
    case kPolishResult:
      return OnPolishResultEvent(event);
    case kTraceRecover:
      return OnTraceRecoverEvent(event);
    case kTraceRecoverResult:
      return OnTraceRecoverResultEvent(event);
    case kSell:
      return OnSellEvent(event);
    case kSellEquip:
      return OnSellEquipEvent(event);
    case kBoxOpen:
      return OnBoxOpenEvent(event);
    case kBoxMenu:
      return OnBoxMenuEvent(event);
    case kBoxInspect:
      return OnBoxInspectEvent(event);
    case kBoxConfirm:
      return OnBoxConfirmEvent(event);
    case kBoxResult:
      return OnNoticeToMainEvent(event);
    case kSymbolLevel:
      return OnSymbolLevelEvent(event);
    case kHyperReset:
      return OnHyperResetEvent(event);
    case kVMatrixReset:
      return OnVMatrixResetEvent(event);
    case kAbilityReroll:
      return OnAbilityRerollEvent(event);
    case kSymbolCombine:
      return OnSymbolCombineEvent(event);
    case kFamiliarInspect:
      return OnFamiliarInspectEvent(event);
    case kFamiliarSwitch:
      return OnFamiliarSwitchEvent(event);
    case kFamiliarLevel:
      return OnFamiliarLevelEvent(event);
    case kFamiliarCube:
      return OnFamiliarCubeEvent(event);
    case kMultiSell:
      return OnMultiSellEvent(event);
    case kMapSelect:
      return OnMapSelectEvent(event);
    case kMapMenu:
      return OnMapMenuEvent(event);
    case kMobInspect:
      return OnMobInspectEvent(event);
    case kPlayerList:
      return OnPlayerListEvent(event);
    case kPlayerMenu:
      return OnPlayerMenuEvent(event);
    case kTrade:
      return OnTradeEvent(event);
    case kTradeAmount:
      return OnTradeAmountEvent(event);
    case kTradeMenu:
      return OnTradeMenuEvent(event);
    case kTradeItemAmount:
      return OnTradeItemAmountEvent(event);
    case kTradeConfirm:
      return OnTradeConfirmEvent(event);
    case kTradeLeave:
      return OnTradeLeaveEvent(event);
    case kTradeInspect:
      return OnCardEvent(event, panels_.inspect, kTrade);
    case kPartySelect:
      return OnPartySelectEvent(event);
    case kPartyMenu:
      return OnPartyMenuEvent(event);
    case kPlayerInspect:
      return OnPlayerInspectEvent(event);
    case kPlayerItemInspect:
      return OnPlayerItemInspectEvent(event);
    case kPlayerAllStats:
      return OnPlayerAllStatsEvent(event);
    case kPartyConfirm:
      return OnPartyConfirmEvent(event);
    case kBossSelect:
      return OnBossSelectEvent(event);
    case kBossConfirm:
      return OnBossConfirmEvent(event);
    case kBossNotice:
      return OnBossNoticeEvent(event);
    case kBossFight:
      return OnBossFightEvent(event);
    case kBossAbort:
      return OnBossAbortEvent(event);
    case kBossClear:
    case kBossTimeout:
      return OnBossResultEvent(event);
    case kBossAnalysis:
      return OnBossAnalysisEvent(event);
    case kBank:
      return OnBankEvent(event);
    case kBankMenu:
      return OnBankMenuEvent(event);
    case kLinkSkills:
      return OnLinkSkillsEvent(event);
    case kLinkSkillMenu:
      return OnLinkSkillMenuEvent(event);
    case kBankAmount:
      return OnBankAmountEvent(event);
    case kBankInspect:
      return OnCardEvent(event, panels_.inspect, kBank);
    case kShop:
      return OnShopEvent(event);
    case kShopMenu:
      return OnShopMenuEvent(event);
    case kShopInspect:
      return OnShopInspectEvent(event);
    case kShopBuy:
      return OnShopBuyEvent(event);
    case kDailies:
      return OnDailiesEvent(event);
    case kDailiesNotice:
      return OnNoticeToMainEvent(event);
    case kMenuBox:
      return OnMenuBoxEvent(event);
    case kAnalysis:
      return OnAnalysisEvent(event);
    case kLegion:
      return panels_.legion.preset_menu_open() ? OnLegionMenuEvent(event)
                                               : OnLegionEvent(event);
    case kLegionReset:
      return OnLegionResetEvent(event);
    case kAchievements:
      return OnAchievementsEvent(event);
    case kPlayerAchievements:
      return OnPlayerAchievementsEvent(event);
    case kCharacterSelect:
      return OnCharacterSelectEvent(event);
    case kCharacterMenu:
      return OnCharacterMenuEvent(event);
    case kCharacterDelete:
      return OnCharacterDeleteEvent(event);
    case kCharacterOffline:
      return OnCharacterOfflineEvent(event);
    case kKeybinds:
      return OnKeybindsEvent(event);
    case kOptions:
      return OnOptionsEvent(event);
    case kJukebox:
      return OnJukeboxEvent(event);
    case kOffline:
      return OnOfflineEvent(event);
    case kQuit:
      return OnQuitEvent(event);
    case kMain:
      return;
  }
}

bool TuiController::PanelVisible(int panel) const {
  if (panel == kEquipPanel) {
    return Unlocked(Feature::kEquipped, state_.character, state_.account);
  }
  if (panel == kInventoryPanel) {
    return Unlocked(Feature::kBag, state_.character, state_.account);
  }
  if (panel == kMenuPanel) {
    return Unlocked(Feature::kMenu, state_.character, state_.account);
  }
  return true;
}

void TuiController::EnsureFocusIsVisible() {
  int guard = 0;
  while (!PanelVisible(panel_focus_) && guard < kNumPanels) {
    panel_focus_ = (panel_focus_ + 1) % kNumPanels;
    ++guard;
  }
}

Screen TuiController::SeedUpgradeScreen(Screen next) {
  if (next != kScrollSelect && next != kStarForce && next != kCubing &&
      next != kFlaming && next != kSouling && next != kHammer &&
      next != kPolish) {
    return next;
  }
  // Each acts on the item under the cursor. It is resolved here so nothing
  // later needs to check which panel had focus.
  subject_ = SelectedItem();
  if (next == kScrollSelect) {
    OpenInspectCards();
  }
  if (next == kPolish) {
    panels_.polish.ResetConfirm();
    panels_.preview_inspect.Reset();
    OpenInspectCards();
  }
  if (next == kHammer) {
    panels_.hammer.ResetConfirm();
    panels_.preview_inspect.Reset();
    OpenInspectCards();
  }
  if (next == kStarForce) {
    panels_.star_force.ResetConfirm();
    panels_.preview_inspect.Reset();
    OpenInspectCards();
  }
  if (next == kCubing) {
    panels_.cube.Reset();
    OpenInspectCards();
  }
  if (next == kFlaming) {
    panels_.flame.Reset();
    OpenInspectCards();
  }
  if (next == kSouling) {
    panels_.soul.Reset();
    OpenInspectCards();
  }
  return next;
}

Screen TuiController::SeedSaleScreen(Screen next) {
  if (next == kTraceRecover) {
    panels_.preview_inspect.Reset();
    OpenInspectCards();
    bag_row_ = panels_.inventory.selected();
    panels_.trace_recover.SetTrace(&state_.character.inventory()[bag_row_]);
  }
  if (next == kSellEquip) {
    bag_row_ = panels_.inventory.selected();
    const EquipTabItem& item = state_.character.inventory()[bag_row_];
    // A trace sells for nothing whatever its prototype says, so the dialog is
    // told what the sale will really pay rather than the item's price.
    bool is_trace =
        state_.character.inventory().equip_instance(bag_row_) == nullptr;
    int price = is_trace ? 0 : SellPrice(item.prototype());
    panels_.sell_equip.Reset(item.name(), price);
  }
  if (next == kMultiSell) {
    int tab = panels_.inventory.active_tab();
    panels_.multi_sell.Reset(tab, tab == kEquipTab
                                      ? panels_.inventory.selected()
                                      : panels_.inventory.selected_stack());
  }
  if (next == kBoxOpen) {
    int row = panels_.inventory.selected_stack();
    if (row < 0) {
      return kMain;  // the row disappeared from under the menu
    }
    panels_.box.Reset(state_.character.stackables()[row].prototype());
  }
  if (next == kSell) {
    sell_index_ = panels_.inventory.selected_stack();
    if (sell_index_ < 0) {
      return kMain;  // the row disappeared from under the menu
    }
    const StackableItem& stack = state_.character.stackables()[sell_index_];
    panels_.sell.Reset(stack.name(), stack.prototype().sell_price(),
                       stack.count());
  }
  return next;
}

Screen TuiController::SeedSymbolScreen(Screen next) {
  if (next == kSymbolLevel) {
    symbol_slot_ = panels_.equipped.selected_slot();
    const EquipInstance& symbol = *state_.character.equipped().at(symbol_slot_);
    int level = SymbolLevel(symbol.equip_state());
    panels_.level_up.Reset(
        symbol.prototype().name(), level,
        FormatMeso(SymbolLevelUpCost(symbol.prototype(), level)),
        state_.character.meso() >=
            SymbolLevelUpCost(symbol.prototype(), level));
  }
  if (next == kSymbolCombine) {
    // Uses the spare's own slot: it can only be fed to the symbol of its area,
    // whichever bag row the cursor was on.
    symbol_slot_ = state_.character.inventory()[panels_.inventory.selected()]
                       .prototype()
                       .equip_slot();
    const EquipInstance& worn = *state_.character.equipped().at(symbol_slot_);
    int level = SymbolLevel(worn.equip_state());
    panels_.symbol_combine.Reset(
        worn.prototype().name(), level, worn.equip_state().symbol_exp(),
        SymbolExpToNextLevel(worn.prototype(), level),
        SymbolExpRoom(worn.prototype(), level),
        state_.character.SpareSymbolWorths(symbol_slot_));
  }
  return next;
}

Screen TuiController::SeedFamiliarScreen(Screen next) {
  if (next != kFamiliarInspect && next != kFamiliarSwitch &&
      next != kFamiliarLevel && next != kFamiliarCube) {
    return next;
  }
  view_.familiar_species = panels_.equipped.selected_familiar();
  view_.familiar_preset = panels_.equipped.familiar_preset();
  familiar_row_ = panels_.equipped.familiar_row();
  if (view_.familiar_species.empty()) {
    return kMain;  // the row disappeared from under the menu
  }
  view_.right_card_focused = false;
  panels_.familiar_card.Reset();
  if (next == kFamiliarSwitch) {
    panels_.familiar_switch.Reset(view_.familiar_species);
  }
  if (next == kFamiliarLevel) {
    const FamiliarBook& book = state_.character.familiars();
    const int level = FamiliarLevel(book, view_.familiar_species);
    panels_.level_up.Reset(
        FamiliarDisplayName(book, view_.familiar_species), level,
        FormatWithCommas(FamiliarLevelCost(level + 1)) + " EXP",
        CanLevelFamiliar(book, view_.familiar_species));
  }
  if (next == kFamiliarCube) {
    panels_.familiar_cube.Reset();
  }
  return next;
}

void TuiController::OnItemMenuEvent(ftxui::Event event) {
  Screen next;
  if (panel_focus_ == kEquipPanel) {
    next = panels_.equipped.OnMenuEvent(event, panels_.scroll);
  } else if (panels_.inventory.on_tab_bar()) {
    next = panels_.inventory.OnTabMenuEvent(event);
  } else {
    next = panels_.inventory.OnMenuEvent(event, panels_.scroll,
                                         panels_.equipped.gear_preset());
  }
  if (next == kInspect) {
    subject_ = SelectedItem();
  }
  if (next == kInspect || next == kItemInspect) {
    OpenInspectCards();
  }
  next = SeedUpgradeScreen(next);
  next = SeedSaleScreen(next);
  next = SeedSymbolScreen(next);
  next = SeedFamiliarScreen(next);
  screen_ = next;
}

// Inspect screens are read-only, so Confirm and Cancel both return to `back`.
// The arrows scroll whichever card has focus (sideways too, for a card narrower
// than its rows), and Tab moves focus to the next card if there is one.
// Everything else is swallowed, since these are modal screens.
void TuiController::OnCardEvent(ftxui::Event event, InspectPanel& panel,
                                Screen back) {
  if (const int step = UpDownStep(event); step != 0) {
    panel.ScrollBy(step);
    return;
  }
  if (const int step = LeftRightStep(event); step != 0) {
    // The Equipped card's tab bar comes first, for an item with a family of
    // slots. Nothing else on that card scrolls sideways (only the set card is
    // ever squeezed), so the two never need the same key.
    if (panel.focused_card() != InspectPanel::kEquippedCard ||
        !StepComparisonSlot(step)) {
      panel.ScrollXBy(step);
    }
    return;
  }
  if (IsSwitchPanel(event)) {
    panel.SwapCard(event == ftxui::Event::Tab ? 1 : -1);
    return;
  }
  if (IsBack(event) || IsForward(event)) {
    screen_ = back;
  }
}

void TuiController::OnInspectEvent(ftxui::Event event) {
  return OnCardEvent(event, panels_.inspect, kMain);
}

void TuiController::OnScrollSelectEvent(ftxui::Event event) {
  bool busy = panels_.scroll.IsConfirming() || panels_.scroll.IsMenuOpen();
  // The item card and the scroll list take turns with the arrows. Not while a
  // dialog is up, since the keys belong to it until it closes.
  if (!busy && IsSwitchPanel(event)) {
    view_.right_card_focused = !view_.right_card_focused;
    return;
  }
  if (!busy && view_.right_card_focused &&
      (event == ftxui::Event::ArrowUp || event == ftxui::Event::ArrowDown)) {
    panels_.inspect.ScrollBy(event == ftxui::Event::ArrowUp ? -1 : 1);
    return;
  }
  if (IsBack(event) && !panels_.scroll.IsConfirming() &&
      !panels_.scroll.IsMenuOpen()) {
    if (panel_focus_ == kEquipPanel) {
      panels_.equipped.OpenMenu();
    } else {
      panels_.inventory.OpenMenu();
    }
    screen_ = kItemMenu;
    return;
  }
  ConfirmChoice choice = panels_.scroll.OnEvent(event);
  if (panels_.scroll.TakePinToggled()) {
    // The panel reads the pin but never writes it: the record belongs to the
    // character and is saved with it.
    state_.character.ToggleScrollPin(panels_.scroll.PinKeyOfSelected());
    panels_.scroll.Resort();
  }
  if (panels_.scroll.TakeScrollChosen()) {
    // Checked before the confirm window opens, so a scroll with no valid target
    // says so instead of asking the player to pay first.
    const EquipInstance* item = upgrade_item();
    const Scroll& scroll = panels_.scroll.selected_scroll();
    int remaining = item->equip_state().remaining_upgrade_slots();
    bool no_slots;
    if (scroll.scroll_category() == SCROLL_CATEGORY_CLEAN_SLATE) {
      int cap = TotalUpgradeSlots(item->prototype()) -
                item->equip_state().scroll_successes();
      no_slots = remaining >= cap;
    } else {
      no_slots = remaining == 0 &&
                 scroll.scroll_category() != SCROLL_CATEGORY_INNOCENCE;
    }
    if (no_slots) {
      view_.scroll_result = {kScrollNoSlots, item->prototype().name(),
                             scroll.name(), remaining,
                             scroll.scroll_category()};
      OpenNotice(kScrollResult);
      return;
    }
    panels_.scroll.OpenConfirm();
  }
  if (choice == ConfirmChoice::kConfirmed) {
    const EquipInstance* item = subject_.GetInstance(state_.character);
    std::string equip_name = item->prototype().name();
    const Scroll& scroll = panels_.scroll.selected_scroll();
    // Paid for before it is used, and only used if paid for. The panel won't
    // confirm what the player can't afford, so this is a second check rather
    // than the first.
    std::string currency =
        scroll.paid_with().empty() ? kSpellTraceName : scroll.paid_with();
    if (!state_.character.SpendItem(currency,
                                    panels_.scroll.CostOfSelected())) {
      return;
    }
    ScrollOutcome outcome = ScrollItem(state_.character, subject_, scroll);
    if (!scroll.paid_with().empty()) {
      panels_.scroll.Resort();
    }
    int slots_remaining =
        item ? item->equip_state().remaining_upgrade_slots() : 0;
    view_.scroll_result = {outcome, equip_name, scroll.name(), slots_remaining,
                           scroll.scroll_category()};
    OpenNotice(kScrollResult);
  }
}

void TuiController::OnScrollResultEvent(ftxui::Event event) {
  if (view_.notice_prompt.OnEvent(event)) {
    screen_ = kScrollSelect;
  }
}

void TuiController::OnApAllocEvent(ftxui::Event event) {
  ConfirmChoice choice = view_.ap_selector.OnEvent(event);
  if (choice == ConfirmChoice::kConfirmed) {
    state_.character.AllocateStat(view_.ap_field, view_.ap_selector.value());
    screen_ = kMain;
  } else if (choice == ConfirmChoice::kCancelled) {
    screen_ = kMain;
  }
}

void TuiController::OnSkillLearnEvent(ftxui::Event event) {
  ConfirmChoice choice = view_.sp_selector.OnEvent(event);
  if (choice == ConfirmChoice::kConfirmed) {
    state_.character.LearnSkill(view_.skill_learn, view_.sp_selector.value());
    screen_ = kMain;
  } else if (choice == ConfirmChoice::kCancelled) {
    screen_ = kMain;
  }
}

void TuiController::OnSkillMenuEvent(ftxui::Event event) {
  const MenuKey key = view_.skill_menu.OnEvent(event);
  if (key == MenuKey::kClosed) {
    screen_ = kMain;
  }
  if (key != MenuKey::kChosen) {
    return;
  }
  switch (view_.skill_menu.selected()) {
    case kSkillMenuInspect:
      OpenSkillInspect(view_.skill_menu_skill);
      break;
    case kSkillMenuToggle:
      // The switch flips and the menu closes, since the player wants to see the
      // change in the book behind it.
      state_.character.ToggleSkill(view_.skill_menu_skill);
      screen_ = kMain;
      break;
    default:
      screen_ = kMain;
      break;
  }
}

// Read-only, so either key leaves, the same way the item inspect screen closes.
// The All Stats screen uses this too, since it has no card to scroll.
void TuiController::OnSkillInspectEvent(ftxui::Event event) {
  if (screen_ == kSkillInspect && panels_.skill_inspect_screen.OnEvent(event)) {
    return;
  }
  if (IsBack(event) || IsForward(event)) {
    // Back to the screen that opened the card: the player's own panels, the
    // Link Skills screen, or the Inspect screen, which opens the same two cards
    // for a member.
    screen_ = card_from_inspect_ ? kPlayerInspect : skill_card_return_;
  }
}

void TuiController::OpenQuit() {
  // Starts on Cancel: an accidental Escape doesn't mean the player wants to
  // quit, and a stray Enter after it shouldn't end the session.
  view_.quit_prompt.Open(/*cancel_selected=*/true);
  view_.quit_return = OnCharacterSelect() ? kCharacterSelect : kMain;
  screen_ = kQuit;
}

void TuiController::OnQuitEvent(ftxui::Event event) {
  ConfirmChoice choice = view_.quit_prompt.OnEvent(event);
  if (choice == ConfirmChoice::kConfirmed) {
    // Only sets the flag. Tui owns the ftxui screen and is the only thing that
    // can end its loop.
    quit_requested_ = true;
    screen_ = kMain;
  } else if (choice == ConfirmChoice::kCancelled) {
    // Back to where it was opened. The character select has no other way out,
    // so cancelling there must not put the player into a game without choosing
    // a character.
    screen_ = view_.quit_return;
  }
}

void TuiController::SwitchedCharacter() {
  character_switched_ = true;
  // The party included the previous character's sheet, and the new character
  // hasn't asked to join it.
  if (multiplayer_ != nullptr && !Lobby().party.id().empty()) {
    multiplayer_->client().LeaveParty();
  }
}

bool TuiController::TakeCharacterSwitch() {
  bool switched = character_switched_;
  character_switched_ = false;
  return switched;
}

void TuiController::OnLegionEvent(ftxui::Event event) {
  if (const int step = UpDownStep(event); step != 0) {
    panels_.legion.MoveRow(step);
    return;
  }
  if (const int step = LeftRightStep(event); step != 0) {
    panels_.legion.MoveColumn(step);
    return;
  }
  if (IsForward(event)) {
    if (panels_.legion.Activate()) {
      // Starts on Cancel, like the Hyper question.
      view_.legion_reset_prompt.Open(/*cancel_selected=*/true);
      screen_ = kLegionReset;
    }
    return;
  }
  if (IsBack(event)) {
    // Back to the box it was opened from, like Keybinds.
    screen_ = kMenuBox;
  }
  // Everything else is swallowed: this is a modal screen.
}

void TuiController::OnLegionMenuEvent(ftxui::Event event) {
  if (panels_.legion.OnMenuEvent(event) != MenuKey::kChosen) {
    return;
  }
  const int chosen = panels_.legion.preset_menu_selected();
  const StatPreset slot = panels_.legion.preset();
  if (chosen == kPresetMenuUse) {
    state_.account.mutable_legion()->set_slot_in_use(IndexOf(slot));
    state_.character.set_legion(state_.account.legion());
  } else if (chosen == kPresetMenuMove) {
    OpenPresetMove(PresetKind::kLegion, slot, kLegion);
  }
}

void TuiController::OnLegionResetEvent(ftxui::Event event) {
  ConfirmChoice choice = view_.legion_reset_prompt.OnEvent(event);
  if (choice == ConfirmChoice::kPending) {
    return;
  }
  if (choice == ConfirmChoice::kConfirmed) {
    panels_.legion.ResetPreset();
  }
  screen_ = kLegion;
}

std::string TuiController::legion_reset_question() const {
  return "Reset " +
         PresetSlotName(panels_.legion.preset(),
                        state_.character.autoswap_presets(),
                        PresetKind::kLegion) +
         " Legion?";
}

void TuiController::OnCharacterSelectEvent(ftxui::Event event) {
  if (const int step = UpDownStep(event); step != 0) {
    panels_.character_select.MoveCursor(step);
    return;
  }
  if (const int step = LeftRightStep(event); step != 0) {
    // Left and Right move along the button row, or between the card's Farm/Boss
    // tabs everywhere else; each ignores the other's row.
    panels_.character_select.MoveButton(step);
    panels_.character_select.SwitchActivity(step);
    return;
  }
  if (IsForward(event)) {
    switch (panels_.character_select.Chosen()) {
      case CharacterAction::kMenu:
        panels_.character_select.OpenMenu();
        screen_ = kCharacterMenu;
        return;
      case CharacterAction::kCreate:
        CreateCharacter(state_);
        LeaveCharacterSelect(/*switched=*/true);
        return;
      case CharacterAction::kQuit:
        OpenQuit();
        return;
    }
    return;
  }
  if (IsBack(event)) {
    // Back to the current character: a resume, like Play on their row. Quitting
    // has its own button.
    LeaveCharacterSelect(/*switched=*/false);
    return;
  }
  // Swallow everything else, since this is a modal screen.
}

void TuiController::OnCharacterMenuEvent(ftxui::Event event) {
  const MenuKey key = panels_.character_select.OnMenuEvent(event);
  if (key != MenuKey::kNone) {
    screen_ = kCharacterSelect;
  }
  if (key != MenuKey::kChosen) {
    return;
  }
  const int slot = panels_.character_select.selected_slot();
  switch (panels_.character_select.menu_selected()) {
    case kCharacterMenuPlay:
      // On the character already in play this resumes, and their running fight
      // is still theirs.
      LeaveCharacterSelect(PlayCharacter(state_, slot));
      break;
    case kCharacterMenuSetOffline: {
      character_offline_slot_ = slot;
      std::string leaving;
      for (const RosterEntry& entry : Roster(state_)) {
        if (entry.offline) {
          leaving = entry.name;
        }
      }
      view_.character_offline_question = {
          "Earn offline progress on " +
              panels_.character_select.selected_name() + "?",
          leaving + " will stop earning it."};
      // Opens on Confirm: another press undoes it, so the prompt is there to be
      // read rather than to stop a slip.
      view_.character_offline_prompt.Open(/*cancel_selected=*/false);
      screen_ = kCharacterOffline;
      break;
    }
    case kCharacterMenuDelete:
      character_delete_slot_ = slot;
      view_.character_delete_prompt.Open(/*cancel_selected=*/true);
      screen_ = kCharacterDelete;
      break;
    default:
      break;
  }
}

void TuiController::OnCharacterDeleteEvent(ftxui::Event event) {
  ConfirmChoice choice = view_.character_delete_prompt.OnEvent(event);
  if (choice == ConfirmChoice::kPending) {
    return;
  }
  if (choice == ConfirmChoice::kConfirmed &&
      DeleteCharacter(state_, character_delete_slot_)) {
    // Deleting the current character put someone else in play, so the fight and
    // watcher are told either way. The save happens now, so an autosave can't
    // bring the row back.
    SwitchedCharacter();
  }
  character_delete_slot_ = -1;
  panels_.character_select.Refresh();
  screen_ = kCharacterSelect;
  save_wanted_ = true;
}

void TuiController::OnCharacterOfflineEvent(ftxui::Event event) {
  ConfirmChoice choice = view_.character_offline_prompt.OnEvent(event);
  if (choice == ConfirmChoice::kPending) {
    return;
  }
  if (choice == ConfirmChoice::kConfirmed) {
    SetOfflineCharacter(state_, character_offline_slot_);
    save_wanted_ = true;
  }
  character_offline_slot_ = -1;
  panels_.character_select.Refresh();
  screen_ = kCharacterSelect;
}

void TuiController::LeaveCharacterSelect(bool switched) {
  if (switched) {
    SwitchedCharacter();
    // The new character is on their own map with their own panels, so the
    // cursor starts where a session starts.
    panel_focus_ = kEquipPanel;
  }
  save_wanted_ = true;
  panels_.character_select.CloseMenu();
  screen_ = kMain;
}

void TuiController::OnBuffMenuEvent(ftxui::Event event) {
  const MenuKey key = view_.buff_menu.OnEvent(event);
  if (key == MenuKey::kClosed) {
    screen_ = kMain;
  }
  if (key != MenuKey::kChosen) {
    return;
  }
  switch (view_.buff_menu.selected()) {
    case kBuffMenuToggle:
      // Nothing to confirm or spend, so the switch takes effect on the key
      // press and the menu closes behind it.
      ToggleConsumable(view_.buff_type);
      screen_ = kMain;
      break;
    case kBuffMenuInspect:
      panels_.buff_info.SetBuff(
          view_.buff_type, state_.character.ConsumableOwned(view_.buff_type));
      screen_ = kBuffInfo;
      break;
    case kBuffMenuBuyPerm:
      OpenBuffBuy(view_.buff_type);
      break;
    default:
      screen_ = kMain;
      break;
  }
}

// Nothing to select, only text to read, and the card is short enough not to
// scroll. Back returns to the menu it was opened from, as the job card does, so
// the decision is one key press away.
void TuiController::OnBuffInfoEvent(ftxui::Event event) {
  if (IsBack(event)) {
    screen_ = kBuffMenu;
  }
}

void TuiController::OnBuffBuyEvent(ftxui::Event event) {
  ConfirmChoice choice =
      view_.buff_buy_prompt.OnEvent(event, buff_buy_affordable());
  if (choice == ConfirmChoice::kPending) {
    return;
  }
  if (choice == ConfirmChoice::kConfirmed) {
    state_.character.BuyConsumable(view_.buff_type);
  }
  screen_ = kMain;
}

void TuiController::OnJobMenuEvent(ftxui::Event event) {
  const MenuKey key = view_.job_menu.OnEvent(event);
  if (key == MenuKey::kClosed) {
    screen_ = kMain;
  }
  if (key != MenuKey::kChosen) {
    return;
  }
  switch (view_.job_menu.selected()) {
    case kJobMenuInspect:
      panels_.job_inspect.SetJob(view_.job_advance, job_advance_stage());
      screen_ = kJobInspect;
      break;
    case kJobMenuAdvance:
      OpenJobAdvance(view_.job_advance);
      break;
    default:
      screen_ = kMain;
      break;
  }
}

// Read-only, so only Up and Down do anything. Back returns to the menu the
// screen was opened from rather than the main view, since the player came to
// decide and the decision is one key press away on the menu.
void TuiController::OnJobInspectEvent(ftxui::Event event) {
  if (const int step = UpDownStep(event); step != 0) {
    panels_.job_inspect.MoveCursor(step);
    return;
  }
  if (IsBack(event)) {
    screen_ = kJobMenu;
  }
}

void TuiController::OnJobAdvanceEvent(ftxui::Event event) {
  ConfirmChoice choice = view_.job_advance_prompt.OnEvent(event);
  if (choice == ConfirmChoice::kConfirmed) {
    PerformJobAdvancement(state_, view_.job_advance);
    screen_ = kMain;
  } else if (choice == ConfirmChoice::kCancelled) {
    screen_ = kMain;
  }
}

bool TuiController::OnHalvesEvent(const ftxui::Event& event,
                                  const std::function<void(int)>& move_left,
                                  InspectPanel* right_card) {
  if (IsBack(event)) {
    screen_ = kMain;
    return true;
  }
  if (right_card != nullptr && IsSwitchPanel(event)) {
    view_.right_card_focused = !view_.right_card_focused;
    return true;
  }
  const int step = UpDownStep(event);
  if (step == 0) {
    return false;
  }
  if (view_.right_card_focused && right_card != nullptr) {
    right_card->ScrollBy(step);
  } else {
    move_left(step);
  }
  return true;
}

const EquipInstance* TuiController::upgrade_item() const {
  switch (screen_) {
    case kScrollSelect:
    case kScrollResult:
    case kStarForce:
    case kCubing:
    case kFlaming:
    case kSouling:
    case kHammer:
    case kPolish:
      return subject_.GetInstance(state_.character);
    default:
      return nullptr;
  }
}

void TuiController::OnStarForceEvent(ftxui::Event event) {
  bool busy = panels_.star_force.IsConfirming();
  const EquipInstance* item = upgrade_item();
  // The item as it is on the left, with one more star on the right. Tab picks
  // which one the up and down arrows scroll; left and right stay with the
  // button row, so the two never compete for a key.
  bool has_after = item->stars() < item->max_stars();
  if (!busy && OnHalvesEvent(
                   event, [this](int step) { panels_.inspect.ScrollBy(step); },
                   has_after ? &panels_.preview_inspect : nullptr)) {
    return;
  }
  if (!has_after) {
    return;
  }
  ConfirmChoice choice = panels_.star_force.OnEvent(event);
  if (choice == ConfirmChoice::kCancelled) {
    screen_ = kMain;
    return;
  }
  if (choice == ConfirmChoice::kConfirmed) {
    std::string equip_name = item->prototype().name();
    int stars_before = item->stars();
    StarForceOutcome outcome = StarForceItem(state_.character, subject_);
    int stars_after = stars_before + (outcome == kStarForceSuccess ? 1 : 0);
    view_.star_force_result = {outcome, equip_name, stars_before, stars_after};
    OpenNotice(kStarForceResult);
  }
}

std::vector<ShelfEntry> TuiController::cube_shelf() const {
  std::vector<ShelfEntry> shelf;
  for (const Cube& cube : kCubes) {
    if (CubeUnlocked(cube.type, state_.character, state_.account)) {
      shelf.push_back(
          {cube.type, LeadToCube(cube.type, state_.character, state_.account)});
    }
  }
  return shelf;
}

void TuiController::OnCubeEvent(ftxui::Event event) {
  // Given the meso before any key is handled: the panel greys its own Confirm
  // based on the meso, and a key press shouldn't have to wait for the next
  // render to know it.
  panels_.cube.SetItem(upgrade_item(), state_.character.meso());
  panels_.cube.SetShelf(cube_shelf());
  bool busy = panels_.cube.IsConfirming();
  if (!busy && OnHalvesEvent(
                   event, [this](int step) { panels_.cube.MoveCursor(step); },
                   &panels_.inspect)) {
    return;
  }
  const CubeType cube = panels_.cube.selected_cube();
  const PotentialTrack track = CubeOf(cube).track;
  switch (panels_.cube.OnEvent(event)) {
    case CubeAction::kReroll:
      RerollCube(cube);
      break;
    case CubeAction::kKeepAfter:
      KeepPotential(state_.character, subject_, track,
                    panels_.cube.TakeAfter());
      break;
    case CubeAction::kNone:
    case CubeAction::kKeepBefore:
    case CubeAction::kClosed:
      break;
  }
}

void TuiController::RerollCube(CubeType cube) {
  // The window stays up over the item it just rerolled, which is the point:
  // the player watches the lines change and presses again.
  const PotentialTrack track = CubeOf(cube).track;
  // A choosing cube rolls from the roll still on offer, so a rank it reached
  // is kept while the player goes on rolling.
  const Potential from = panels_.cube.after().value_or(
      PotentialOf(upgrade_item()->equip_state(), track));
  PotentialRank rolled = POTENTIAL_RANK_UNSPECIFIED;
  if (CubeOf(cube).choose) {
    std::optional<Potential> roll =
        RollCubeItem(state_.character, subject_, cube, from);
    if (!roll.has_value()) {
      return;
    }
    rolled = roll->rank();
    panels_.cube.SetAfter(*std::move(roll));
  } else {
    if (!CubeItem(state_.character, subject_, cube)) {
      return;
    }
    rolled = PotentialOf(upgrade_item()->equip_state(), track).rank();
  }
  FollowedToCube(cube, state_.account);
  // The first cube on an item without potential always gives a Rare
  // potential, so it is a grant rather than a rank-up and the window stays
  // steel blue.
  if (from.rank() != POTENTIAL_RANK_UNSPECIFIED && rolled > from.rank()) {
    panels_.cube.RaiseRankUp();
  }
}

void TuiController::OnFlameEvent(ftxui::Event event) {
  // The meso before any key, as on the cubing screen.
  panels_.flame.SetItem(upgrade_item(), state_.character.meso());
  bool busy = panels_.flame.IsConfirming();
  if (!busy && OnHalvesEvent(
                   event, [this](int step) { panels_.flame.MoveCursor(step); },
                   &panels_.inspect)) {
    return;
  }
  const FlameType flame = panels_.flame.selected_flame();
  switch (panels_.flame.OnEvent(event)) {
    case RerollAction::kReroll:
      RerollFlame(flame);
      break;
    case RerollAction::kKeepAfter:
      KeepFlame(state_.character, subject_, panels_.flame.TakeAfter());
      break;
    case RerollAction::kNone:
    case RerollAction::kKeepBefore:
    case RerollAction::kClosed:
      break;
  }
}

void TuiController::RerollFlame(FlameType flame) {
  const FlameLines from =
      panels_.flame.after().value_or(upgrade_item()->equip_state().flame());
  std::optional<FlameLines> roll =
      RollFlameItem(state_.character, subject_, flame, from);
  if (!roll.has_value()) {
    return;
  }
  if (FlameOf(flame).choose) {
    panels_.flame.SetAfter(*std::move(roll));
  } else {
    KeepFlame(state_.character, subject_, *roll);
  }
}

void TuiController::OnSoulEvent(ftxui::Event event) {
  panels_.soul.SetItem(upgrade_item(), state_.character.currencies());
  bool busy = panels_.soul.IsConfirming();
  if (!busy && OnHalvesEvent(
                   event, [this](int step) { panels_.soul.MoveCursor(step); },
                   &panels_.inspect)) {
    return;
  }
  if (panels_.soul.OnEvent(event) == RerollAction::kReroll) {
    // Copied: spending the last shards drops the purse's entry.
    const ItemPrototype shard = *panels_.soul.selected_shard();
    ApplySoulItem(state_.character, subject_, shard);
  }
}

void TuiController::OnBoxOpenEvent(ftxui::Event event) {
  if (IsBack(event)) {
    screen_ = kMain;
    return;
  }
  if (IsForward(event)) {
    panels_.box.OpenMenu();
    if (panels_.box.menu_open()) {
      screen_ = kBoxMenu;
    }
    return;
  }
  panels_.box.OnEvent(event);
  // Swallow everything else, since this is a modal screen.
}

void TuiController::OnBoxMenuEvent(ftxui::Event event) {
  Screen next = panels_.box.OnMenuEvent(event);
  if (next == kBoxConfirm) {
    panels_.box.OpenConfirm();
  }
  if (next == kBoxInspect) {
    OpenInspectCards();
  }
  screen_ = next;
}

// Back to the list, where the player picks once they have looked.
void TuiController::OnBoxInspectEvent(ftxui::Event event) {
  return OnCardEvent(event, panels_.inspect, kBoxOpen);
}

void TuiController::OnBoxConfirmEvent(ftxui::Event event) {
  ConfirmChoice choice = panels_.box.OnConfirmEvent(event);
  if (choice == ConfirmChoice::kPending) {
    return;
  }
  if (choice == ConfirmChoice::kCancelled) {
    screen_ = kBoxOpen;
    return;
  }
  // One box a time: back to the bag, where the next box is one Open away.
  const BoxChoice& pick = *panels_.box.selected();
  const ItemPrototype& box = panels_.box.box();
  screen_ = kMain;
  if (pick.equip != nullptr) {
    state_.character.OpenBox(box, *pick.equip);
  } else if (!pick.item_key.empty()) {
    state_.character.OpenBox(box, pick.item_key,
                             state_.items.at(pick.item_key));
  } else if (const EquipPrototype* ring = state_.character.OpenRingBox(
                 box, pick.ring_skill, state_.equips)) {
    // The level was the box's to choose, so the player is told which.
    OpenNotice(kBoxResult, {"You received a", ring->name() + "."},
               /*refusal=*/false, "Close");
  }
}

// Star Force's keys: Tab picks the card the arrows scroll, and the panel takes
// the rest.
void TuiController::OnHammerEvent(ftxui::Event event) {
  const bool busy = panels_.hammer.IsConfirming();
  const EquipInstance* item = upgrade_item();
  const int stage = item->equip_state().exceptional_stages();
  const bool has_after = stage < item->prototype().exceptional().limit();
  if (!busy && OnHalvesEvent(
                   event, [this](int step) { panels_.inspect.ScrollBy(step); },
                   has_after ? &panels_.preview_inspect : nullptr)) {
    return;
  }
  if (!has_after) {
    return;
  }
  panels_.hammer.SetItem(
      item, state_.character.meso(),
      state_.character.CountItem(item->prototype().exceptional().hammer()));
  const ConfirmChoice choice = panels_.hammer.OnEvent(event);
  if (choice == ConfirmChoice::kCancelled) {
    screen_ = kMain;
    return;
  }
  if (choice == ConfirmChoice::kConfirmed) {
    view_.hammer_result = {HammerItem(state_.character, subject_),
                           item->prototype().name(), stage};
    OpenNotice(kHammerResult);
  }
}

const ItemPrototype* TuiController::polish_stone() const {
  const EquipInstance* ring = upgrade_item();
  return ring == nullptr ? nullptr
                         : GrindstoneFor(ring->prototype(), state_.items);
}

const Skill* TuiController::polish_skill() const {
  const EquipInstance* ring = upgrade_item();
  if (ring == nullptr) {
    return nullptr;
  }
  for (const auto& [key, skill] : state_.skills) {
    if (skill.name() == ring->prototype().equipment_skill().skill()) {
      return &skill;
    }
  }
  return nullptr;
}

// Hammer's keys, on a ring and a grindstone.
void TuiController::OnPolishEvent(ftxui::Event event) {
  const bool busy = panels_.polish.IsConfirming();
  const EquipInstance* ring = upgrade_item();
  const ItemPrototype* stone = polish_stone();
  if (!busy && OnHalvesEvent(
                   event, [this](int step) { panels_.inspect.ScrollBy(step); },
                   stone != nullptr ? &panels_.preview_inspect : nullptr)) {
    return;
  }
  panels_.polish.SetItem(
      ring, stone, polish_skill(), state_.character.meso(),
      stone == nullptr ? 0 : state_.character.CountItem(*stone));
  const ConfirmChoice choice = panels_.polish.OnEvent(event);
  if (choice == ConfirmChoice::kCancelled) {
    screen_ = kMain;
    return;
  }
  if (choice == ConfirmChoice::kConfirmed && stone != nullptr) {
    const std::string name = ring->prototype().name();
    const int level = ring->prototype().equipment_skill().level();
    view_.polish_result = {
        PolishItem(state_.character, subject_, *stone, state_.equips), name,
        level};
    OpenNotice(kPolishResult);
  }
}

// A won polish leaves a ring no grindstone may work on, so the screen closes
// then; a failure goes back for another try.
void TuiController::OnPolishResultEvent(ftxui::Event event) {
  if (view_.notice_prompt.OnEvent(event)) {
    panels_.polish.ResetConfirm();
    screen_ = kPolish;
    if (polish_stone() == nullptr) {
      screen_ = kMain;
    }
  }
}

void TuiController::OnHammerResultEvent(ftxui::Event event) {
  if (view_.notice_prompt.OnEvent(event)) {
    panels_.hammer.ResetConfirm();
    screen_ = kHammer;
  }
}

void TuiController::OnStarForceResultEvent(ftxui::Event event) {
  if (view_.notice_prompt.OnEvent(event)) {
    screen_ = view_.star_force_result.outcome == kStarForceDestroy ? kMain
                                                                   : kStarForce;
  }
}

void TuiController::OnTraceRecoverEvent(ftxui::Event event) {
  bool busy = panels_.trace_recover.IsConfirming();
  // Two cards, with the tabs between them using Left and Right. Tab picks which
  // card the arrows scroll, starting on the recovered item's.
  if (!busy && IsSwitchPanel(event)) {
    view_.right_card_focused = !view_.right_card_focused;
    return;
  }
  if (!busy &&
      (event == ftxui::Event::ArrowUp || event == ftxui::Event::ArrowDown)) {
    int delta = event == ftxui::Event::ArrowUp ? -1 : 1;
    if (view_.right_card_focused) {
      panels_.inspect.ScrollBy(delta);
    } else {
      panels_.preview_inspect.ScrollBy(delta);
    }
    return;
  }
  if (IsBack(event) && !panels_.trace_recover.IsConfirming()) {
    screen_ = kItemMenu;
    return;
  }
  if (panels_.trace_recover.OnEvent(event) == ConfirmChoice::kConfirmed) {
    int base_index = panels_.trace_recover.selected_index();
    std::string equip_name =
        state_.character.inventory()[bag_row_].prototype().name();
    int stars_recovered = state_.character.RecoverTrace(bag_row_, base_index);
    view_.trace_recovery_result = {equip_name, stars_recovered};
    OpenNotice(kTraceRecoverResult);
  }
}

void TuiController::OnTraceRecoverResultEvent(ftxui::Event event) {
  if (view_.notice_prompt.OnEvent(event)) {
    screen_ = kMain;
  }
}

void TuiController::OnMapSelectEvent(ftxui::Event event) {
  if (const int step = UpDownStep(event); step != 0) {
    panels_.map_select.MoveCursor(step);
    return;
  }
  // Left and Right belong to the tab bar. The panel enforces that rule, so it
  // holds for every caller, not just this handler.
  if (const int step = LeftRightStep(event); step != 0) {
    panels_.map_select.ChangePage(step);
    return;
  }
  if (IsForward(event)) {
    // The menu decides what to do with the map, since going there is one of
    // three things the player might want.
    panels_.map_select.OpenMenu();
    if (panels_.map_select.menu_open()) {
      screen_ = kMapMenu;
    }
    return;
  }
  if (IsBack(event)) {
    screen_ = kMain;
    return;
  }
  // Swallow everything else, since this is a modal screen.
}

void TuiController::OnMapMenuEvent(ftxui::Event event) {
  Screen next = panels_.map_select.OnMenuEvent(event);
  if (next == kMain) {
    // Move. Travel is free, so the selected map is always a valid destination,
    // and the fight restarts itself once it sees the new map.
    std::string map = panels_.map_select.selected_map();
    if (!map.empty()) {
      state_.current_map = map;
    }
  } else if (next == kMobInspect) {
    panels_.mob_inspect.SetMap(panels_.map_select.selected_map());
  }
  screen_ = next;
}

void TuiController::OnMobInspectEvent(ftxui::Event event) {
  if (const int step = UpDownStep(event); step != 0) {
    panels_.mob_inspect.MoveCursor(step);
    return;
  }
  // Back to the list it was opened from, so a player browsing a band's mobs
  // isn't sent back to the main view after each one.
  if (IsBack(event) || IsForward(event)) {
    screen_ = kMapSelect;
    return;
  }
  // Swallow everything else, since this is a modal screen.
}

namespace {

// Whether `account_id` is still on the roster. A player who has left has
// nothing to show.
bool IsOnline(const MultiplayerSnapshot& lobby, const std::string& account_id) {
  for (const PlayerInfo& player : lobby.online.players()) {
    if (player.account_id() == account_id) {
      return true;
    }
  }
  return false;
}

}  // namespace

bool TuiController::ReloadInterrupts() const {
  return boss_fight_running() || OnTradeScreen() || !Lobby().trade.id().empty();
}

MultiplayerSnapshot TuiController::Lobby() const {
  return multiplayer_ == nullptr ? MultiplayerSnapshot()
                                 : multiplayer_->Snapshot();
}

void TuiController::RaisePartyNotice(const std::string& message, bool refusal) {
  // Wrapped here rather than by the server, since dialog width is the client's
  // concern, and an unwrapped sentence used to stretch the dialog as far as it
  // went. Line breaks in the message are kept, and each part is wrapped
  // separately.
  view_.party_notice.clear();
  for (std::size_t at = 0; at <= message.size();) {
    std::size_t end = message.find('\n', at);
    std::size_t stop = end == std::string::npos ? message.size() : end;
    for (const std::string& line :
         WrapBalanced(message.substr(at, stop - at), kNoticeWidth)) {
      if (!view_.party_notice.empty()) {
        view_.party_notice += "\n";
      }
      view_.party_notice += line;
    }
    at = stop + 1;
  }
  view_.party_notice_is_refusal = refusal;
  view_.party_notice_prompt.Open();
}

void TuiController::AdvanceParty() {
  MultiplayerSnapshot lobby = Lobby();
  panels_.party_select.SetSnapshot(lobby);
  panels_.player_list.SetSnapshot(lobby);
  // Losing the connection closes the multiplayer screens: there is no lobby
  // left to show, and Close should take the player somewhere real.
  bool on_lobby_screen =
      screen_ == kPartySelect || screen_ == kPartyMenu ||
      screen_ == kPartyConfirm || screen_ == kPlayerInspect ||
      screen_ == kPlayerItemInspect || screen_ == kPlayerAchievements ||
      screen_ == kPlayerList || screen_ == kPlayerMenu || OnTradeScreen();
  if (on_lobby_screen && lobby.state != ConnectionState::kConnected) {
    screen_ = kMain;
    panels_.menu.CloseBox();
    panels_.party_select.CloseMenu();
    panels_.player_list.CloseMenu();
    view_.party_prompt.Close();
    inspect_pending_.clear();
    RaisePartyNotice(
        lobby.message.empty() ? "Lost the connection." : lobby.message,
        /*refusal=*/true);
    return;
  }
  AdvanceWatch(lobby);
  AdvanceTrade(lobby);
  RefreshPlayerInspect(lobby);
  AdvancePartyFight(lobby);
  if (lobby.notification_serial != notification_seen_) {
    notification_seen_ = lobby.notification_serial;
    view_.notification.Raise(lobby.notification);
  }
  if (lobby.notice_serial == party_notice_seen_) {
    return;
  }
  party_notice_seen_ = lobby.notice_serial;
  RaisePartyNotice(lobby.notice, lobby.notice_is_refusal);
}

void TuiController::AdvanceNotification(double elapsed_seconds) {
  view_.notification.Advance(elapsed_seconds);
  panels_.cube.AdvanceRankUp(elapsed_seconds);
}

void TuiController::TouchNotification() {
  view_.notification.Touch();
}

void TuiController::AdvancePartyFight(const MultiplayerSnapshot& lobby) {
  if (party_fight_ == nullptr) {
    return;
  }
  party_fight_->Advance(lobby.account_id);
  if (!party_fight_->fighting()) {
    return;
  }
  if (lobby.state != ConnectionState::kConnected) {
    // Nothing more will arrive, and there is no point watching a fight whose
    // end won't be heard. The rest of the party fights on without them.
    if (boss_run_ != nullptr && in_party_fight()) {
      boss_run_->Abort();
    }
    party_fight_->Forget();
    return;
  }
  if (boss_run_ == nullptr) {
    OpenPartyFight(lobby);
  }
}

void TuiController::SeatParty(const MultiplayerSnapshot& lobby) {
  state_.party.clear();
  for (const PartyMember& member : lobby.party.members()) {
    if (member.player().account_id() == lobby.account_id) {
      continue;
    }
    // A sheet lists items by name rather than describing them, so it is rebuilt
    // against this build's catalogs, the same way the inspect screen reads one
    // and a save is loaded.
    CharacterInstance ally(state_.rng, Character());
    ally.RestoreFrom(member.player().sheet(), state_.equips, state_.items);
    ally.set_autoswap_presets(member.player().autoswap_presets());
    ally.UseEquipSets(state_.equip_sets);
    state_.party.push_back(std::move(ally));
  }
}

void TuiController::OpenPartyFight(const MultiplayerSnapshot& lobby) {
  std::map<std::string, Boss>::const_iterator it =
      state_.bosses.find(party_fight_->boss_key());
  int index = party_fight_->difficulty_index();
  if (it == state_.bosses.end() || index < 0 ||
      index >= it->second.difficulties_size()) {
    // A fight this build doesn't have, so nothing can be drawn for it.
    party_fight_->Forget();
    return;
  }
  boss_run_key_ = party_fight_->boss_key();
  boss_run_difficulty_ = it->second.difficulties(index).name();
  // Before the run, which calculates the character's damage once, and the party
  // is part of the character's stats for the whole fight.
  SeatParty(lobby);
  ChargeBossEntry();
  boss_run_ =
      std::make_unique<BossRun>(boss_run_key_, it->second, index,
                                party_fight_.get(), party_fight_->options());
  // Whatever they were doing, they are in a fight now. The Menu box closes too:
  // leaving the fight goes to the main view, whose menu row hides its cursor
  // while a box is open.
  panels_.menu.CloseBox();
  panels_.party_select.CloseMenu();
  view_.party_prompt.Close();
  screen_ = kBossFight;
}

bool TuiController::in_party_fight() const {
  return party_fight_ != nullptr && party_fight_->fighting();
}

void TuiController::DropBossRun() {
  boss_run_.reset();
  liberation_mission_ = -1;
  // The party's skills apply to this character only for the fight; afterwards
  // they farm alone.
  state_.party.clear();
  if (party_fight_ != nullptr) {
    party_fight_->Forget();
  }
}

void TuiController::RefreshPlayerInspect(const MultiplayerSnapshot& lobby) {
  if (screen_ == kPlayerAchievements) {
    if (!IsOnline(lobby, inspect_account_)) {
      StopWatching();
      screen_ = kPlayerList;
    } else if (lobby.watched.account_id() == inspect_account_) {
      view_.achievements_player = lobby.watched;
    }
    return;
  }
  if (screen_ != kPlayerInspect && screen_ != kPlayerItemInspect) {
    return;
  }
  if (inspect_from_players_) {
    // Check the roster first: their last sheet is still here, so a screen
    // reading it would keep showing someone who has left.
    if (!IsOnline(lobby, inspect_account_)) {
      StopWatching();
      screen_ = kPlayerList;
      return;
    }
    if (lobby.watched.account_id() == inspect_account_) {
      panels_.player_inspect.SetPlayer(lobby.watched);
    }
    return;
  }
  for (const PartyMember& member : lobby.party.members()) {
    if (member.player().account_id() == inspect_account_) {
      // Redrawn from the latest data, so a member who levels or changes gear
      // while being viewed shows it.
      panels_.player_inspect.SetPlayer(member.player());
      return;
    }
  }
  // They left or were kicked, so there is nothing left to show.
  screen_ = kPartySelect;
}

void TuiController::AskAboutParty(PartyAsk ask, const std::string& question) {
  party_ask_ = ask;
  party_target_ = panels_.party_select.selected_member();
  view_.party_prompt_question = question;
  view_.party_prompt.Open(/*cancel_selected=*/true);
  screen_ = kPartyConfirm;
}

void TuiController::TakePartyAction(PartyAction action) {
  switch (action) {
    case PartyAction::kClose:
      LeaveMultiplayerScreen();
      return;
    case PartyAction::kMemberMenu:
      panels_.party_select.OpenMenu();
      screen_ = kPartyMenu;
      return;
    case PartyAction::kLeave:
      AskAboutParty(PartyAsk::kLeave, "Leave the party?");
      return;
    case PartyAction::kCreate:
      multiplayer_->client().CreateParty();
      return;
    case PartyAction::kJoin:
      multiplayer_->client().JoinParty(
          panels_.party_select.selected_party_id());
      return;
    case PartyAction::kReady:
      multiplayer_->client().SetReady(true);
      return;
    case PartyAction::kUnready:
      multiplayer_->client().SetReady(false);
      return;
  }
}

void TuiController::PartyConfirmed() {
  switch (party_ask_) {
    case PartyAsk::kNone:
      break;
    case PartyAsk::kKick:
      multiplayer_->client().Kick(party_target_);
      break;
    case PartyAsk::kPromote:
      multiplayer_->client().Promote(party_target_);
      break;
    case PartyAsk::kLeave:
      multiplayer_->client().LeaveParty();
      break;
  }
  party_ask_ = PartyAsk::kNone;
}

void TuiController::OnPlayerListEvent(ftxui::Event event) {
  if (const int step = UpDownStep(event); step != 0) {
    panels_.player_list.MoveCursor(step);
    return;
  }
  if (IsBack(event)) {
    LeaveMultiplayerScreen();
    return;
  }
  if (IsForward(event)) {
    if (panels_.player_list.on_close()) {
      LeaveMultiplayerScreen();
      return;
    }
    panels_.player_list.OpenMenu();
    screen_ = kPlayerMenu;
  }
}

void TuiController::OnPlayerMenuEvent(ftxui::Event event) {
  const MenuKey key = panels_.player_list.OnMenuEvent(event);
  if (key != MenuKey::kNone) {
    screen_ = kPlayerList;
  }
  if (key != MenuKey::kChosen) {
    return;
  }
  const int chosen = panels_.player_list.menu_selected();
  const std::string account = panels_.player_list.selected_account();
  if (chosen == kPlayerMenuInspect || chosen == kPlayerMenuAchievements) {
    inspect_achievements_ = chosen == kPlayerMenuAchievements;
    WatchForInspect(account);
  } else if (chosen == kPlayerMenuTrade) {
    AskToTrade(account);
  }
}

void TuiController::OnPartySelectEvent(ftxui::Event event) {
  if (const int step = UpDownStep(event); step != 0) {
    panels_.party_select.MoveCursor(step);
    return;
  }
  if (const int step = LeftRightStep(event); step != 0) {
    panels_.party_select.MoveButton(step);
    return;
  }
  if (IsForward(event)) {
    TakePartyAction(panels_.party_select.Chosen());
    return;
  }
  if (IsBack(event)) {
    LeaveMultiplayerScreen();
    return;
  }
}

void TuiController::OnPartyMenuEvent(ftxui::Event event) {
  const MenuKey key = panels_.party_select.OnMenuEvent(event);
  if (key != MenuKey::kNone) {
    screen_ = kPartySelect;
  }
  if (key != MenuKey::kChosen) {
    return;
  }
  const int chosen = panels_.party_select.menu_selected();
  const std::string name = panels_.party_select.selected_member_name();
  const std::string account = panels_.party_select.selected_member();
  if (chosen == kPartyMenuInspect) {
    OpenPlayerInspect(account);
  } else if (chosen == kPartyMenuTrade) {
    AskToTrade(account);
  } else if (chosen == kPartyMenuKick) {
    AskAboutParty(PartyAsk::kKick, "Kick " + name + " from the party?");
  } else if (chosen == kPartyMenuPromote) {
    AskAboutParty(PartyAsk::kPromote, "Promote " + name + " to party leader?");
  }
}

void TuiController::WatchForInspect(const std::string& account_id) {
  if (multiplayer_ == nullptr) {
    return;
  }
  inspect_pending_ = account_id;
  multiplayer_->client().WatchPlayer(account_id);
}

void TuiController::AdvanceWatch(const MultiplayerSnapshot& lobby) {
  if (inspect_pending_.empty()) {
    return;
  }
  if (lobby.watched.account_id() == inspect_pending_) {
    inspect_account_ = inspect_pending_;
    inspect_pending_.clear();
    inspect_from_players_ = true;
    if (inspect_achievements_) {
      view_.achievements_player = lobby.watched;
      panels_.achievements.Reset(" " + lobby.watched.name() +
                                 "'s Achievements ");
      screen_ = kPlayerAchievements;
      return;
    }
    panels_.player_inspect.SetPlayer(lobby.watched);
    panels_.player_inspect.Reset();
    screen_ = kPlayerInspect;
    return;
  }
  // They left before their sheet arrived. The player stays on the list rather
  // than seeing an empty sheet.
  if (!IsOnline(lobby, inspect_pending_)) {
    StopWatching();
  }
}

void TuiController::StopWatching() {
  inspect_pending_.clear();
  if (multiplayer_ != nullptr) {
    multiplayer_->client().WatchPlayer("");
  }
}

void TuiController::OpenPlayerInspect(const std::string& account_id) {
  const PartyMember* member = nullptr;
  MultiplayerSnapshot lobby = Lobby();
  for (const PartyMember& in_party : lobby.party.members()) {
    if (in_party.player().account_id() == account_id) {
      member = &in_party;
    }
  }
  // They left between the menu opening and Enter. Nothing to show, so the
  // player stays where they were rather than seeing an empty sheet.
  if (member == nullptr) {
    return;
  }
  inspect_account_ = account_id;
  inspect_from_players_ = false;
  panels_.player_inspect.SetPlayer(member->player());
  panels_.player_inspect.Reset();
  screen_ = kPlayerInspect;
}

void TuiController::AskToTrade(const std::string& account_id) {
  if (multiplayer_ == nullptr || account_id.empty()) {
    return;
  }
  // Where the screen returns to, recorded now: it is the list the player
  // pressed Trade on, and they are still on it when the server answers.
  trade_return_ = screen_ == kPartySelect ? kPartySelect : kPlayerList;
  multiplayer_->client().RequestTrade(account_id);
}

void TuiController::AdvanceTrade(const MultiplayerSnapshot& lobby) {
  panels_.trade.SetTrade(lobby.trade);
  // Before anything else about the trade: the payment shows it completed, and
  // the empty state after it would otherwise look like the other side left.
  if (lobby.trade_serial != trade_paid_seen_) {
    trade_paid_seen_ = lobby.trade_serial;
    ApplyCompletedTrade(lobby.trade_received);
    return;
  }
  const bool open = OnTradeScreen();
  if (lobby.trade.id().empty()) {
    left_trade_id_.clear();
    if (open) {
      panels_.trade.CloseMenu();
      screen_ = trade_return_;
      RaisePartyNotice("They left the trade.", /*refusal=*/false);
    }
    return;
  }
  // A trade this player already left: the server hasn't caught up yet, and
  // reopening the screen would trap them on it.
  if (open) {
    AdvanceTradeConfirm(lobby.trade);
    return;
  }
  if (lobby.trade.id() == left_trade_id_) {
    return;
  }
  panels_.trade.Reset();
  screen_ = kTrade;
}

void TuiController::ApplyCompletedTrade(const TradeOffer& received) {
  // Recorded before anything moves: offered items are identified by their bag
  // position, which the first removal changes.
  const OwnTradeOffer& mine = panels_.trade.own();
  ApplyTrade(state_.character, state_.equips, state_.items, mine.equips,
             mine.ToWire(state_.character), received);
  panels_.trade.Reset();
  view_.trade_prompt.Close();
  left_trade_id_.clear();
  if (OnTradeScreen()) {
    screen_ = trade_return_;
  }
  view_.notification.Raise({"Trade complete."});
  save_wanted_ = true;
}

bool TuiController::TakeSignOutRequest() {
  bool wanted = sign_out_wanted_;
  sign_out_wanted_ = false;
  return wanted;
}

bool TuiController::TakeSaveRequest() {
  bool wanted = save_wanted_;
  save_wanted_ = false;
  return wanted;
}

bool TuiController::trade_waiting() const {
  return Lobby().trade.mine_confirmed();
}

void TuiController::AdvanceTradeConfirm(const TradeState& trade) {
  // The dialog follows the trade state, not a key press: it opens when both
  // sides have accepted, whichever accepts second, and closes as soon as either
  // withdraws.
  const bool both = trade.mine_accepted() && trade.theirs_accepted();
  // Not over the leave confirmation: the player must answer that one, and the
  // answer may end the trade anyway.
  if (screen_ == kTradeLeave) {
    return;
  }
  if (both && screen_ != kTradeConfirm) {
    panels_.trade.CloseMenu();
    view_.trade_prompt.Open();
    screen_ = kTradeConfirm;
    return;
  }
  if (!both && screen_ == kTradeConfirm) {
    view_.trade_prompt.Close();
    screen_ = kTrade;
  }
}

void TuiController::OpenTradeAmount() {
  // Starts on the amount already offered, with a button for none: a player
  // changing their mind removes things as often as adding them.
  view_.trade_currency = panels_.trade.cursor().currency;
  view_.trade_selector.Reset(panels_.trade.held(view_.trade_currency),
                             panels_.trade.offered(view_.trade_currency));
  view_.trade_selector.set_low(0);
  screen_ = kTradeAmount;
}

void TuiController::PutUpTradeAmount() {
  panels_.trade.PutUpCurrency(view_.trade_currency,
                              view_.trade_selector.value());
  SendTradeOffer();
}

bool TuiController::OnTradeScreen() const {
  return screen_ == kTrade || screen_ == kTradeAmount ||
         screen_ == kTradeMenu || screen_ == kTradeItemAmount ||
         screen_ == kTradeInspect || screen_ == kTradeConfirm ||
         screen_ == kTradeLeave;
}

void TuiController::SendTradeOffer() {
  if (multiplayer_ == nullptr) {
    return;
  }
  // The whole offer every time, so two changes in flight can't combine into an
  // offer nobody made.
  multiplayer_->client().SetTradeOffer(
      panels_.trade.own().ToWire(state_.character));
}

void TuiController::LeaveTrade() {
  view_.trade_leave_prompt.Close();
  view_.trade_prompt.Close();
  panels_.trade.CloseMenu();
  left_trade_id_ = Lobby().trade.id();
  if (multiplayer_ != nullptr) {
    multiplayer_->client().LeaveTrade();
  }
  screen_ = trade_return_;
}

void TuiController::OnTradeEvent(ftxui::Event event) {
  if (IsSwitchPanel(event)) {
    panels_.trade.NextZone(event == ftxui::Event::Tab ? 1 : -1);
    return;
  }
  if (const int step = LeftRightStep(event); step != 0) {
    panels_.trade.MoveCursor(step);
    return;
  }
  if (const int step = UpDownStep(event); step != 0) {
    panels_.trade.MoveRow(step);
    return;
  }
  if (IsForward(event)) {
    TradeCursor::Kind kind = panels_.trade.cursor().kind;
    if (kind == TradeCursor::Kind::kCurrency) {
      OpenTradeAmount();
    } else if (kind == TradeCursor::Kind::kAccept) {
      ToggleTradeAccept();
    } else {
      OpenTradeMenu();
    }
    return;
  }
  if (IsBack(event)) {
    // Asks rather than leaving immediately: Escape is one key away from
    // everywhere, and leaving ends the trade for both players.
    view_.trade_leave_prompt.Open();
    screen_ = kTradeLeave;
  }
  // Everything else is swallowed: this is a modal screen, and the ticker's
  // redraw also arrives as an event.
}

void TuiController::ToggleTradeAccept() {
  if (multiplayer_ == nullptr) {
    return;
  }
  MultiplayerSnapshot lobby = Lobby();
  if (!lobby.trade.mine_accepted() &&
      !HasRoomForTrade(state_.character, state_.items,
                       panels_.trade.own().ToWire(state_.character),
                       lobby.trade.theirs())) {
    RaisePartyNotice(kBagTooFullMessage, /*refusal=*/true);
    return;
  }
  multiplayer_->client().AcceptTrade(!lobby.trade.mine_accepted());
}

void TuiController::OpenTradeMenu() {
  panels_.trade.OpenMenu();
  if (!panels_.trade.menu_open()) {
    return;
  }
  screen_ = kTradeMenu;
}

void TuiController::OfferFromBag() {
  TradeCursor cursor = panels_.trade.cursor();
  if (panels_.trade.on_etc_tab()) {
    OpenTradeItemAmount(cursor.index);
    return;
  }
  panels_.trade.PutUpEquip(cursor.index);
  SendTradeOffer();
}

void TuiController::OpenTradeItemAmount(int stack) {
  const std::vector<StackableItem>& stacks = state_.character.stackables();
  if (stack < 0 || stack >= static_cast<int>(stacks.size())) {
    return;
  }
  view_.trade_stack = stack;
  // [MAX] reaches the whole stack, however much is already offered: offering
  // something doesn't change what the player owns.
  view_.trade_selector.Reset(stacks[stack].count(),
                             panels_.trade.stack_offered(stack));
  screen_ = kTradeItemAmount;
}

void TuiController::PutUpTradeItemAmount() {
  panels_.trade.PutUpStack(view_.trade_stack, view_.trade_selector.value());
  SendTradeOffer();
}

void TuiController::OpenTradeInspect() {
  TradeCursor cursor = panels_.trade.cursor();
  view_.trade_inspect_equip.reset();
  view_.trade_inspect_stack = nullptr;
  // The item is copied rather than pointed to, because one of the three places
  // it can come from is a snapshot held by value.
  Equip equip;
  bool is_equip = false;
  std::string stack_name;
  switch (cursor.kind) {
    case TradeCursor::Kind::kBag:
      if (panels_.trade.on_etc_tab()) {
        stack_name = state_.character.stackables()[cursor.index].name();
        break;
      }
      equip = state_.character.inventory()[cursor.index].SavedState();
      is_equip = true;
      break;
    case TradeCursor::Kind::kOffered: {
      const OwnTradeOffer& mine = panels_.trade.own();
      int equips = static_cast<int>(mine.equips.size());
      if (cursor.index >= equips) {
        stack_name = mine.stacks[cursor.index - equips].name();
        break;
      }
      equip =
          state_.character.inventory()[mine.equips[cursor.index]].SavedState();
      is_equip = true;
      break;
    }
    case TradeCursor::Kind::kTheirs: {
      MultiplayerSnapshot lobby = Lobby();
      const TradeOffer& theirs = lobby.trade.theirs();
      if (cursor.index >= theirs.equips_size()) {
        stack_name = theirs.stacks(cursor.index - theirs.equips_size()).name();
        break;
      }
      equip = theirs.equips(cursor.index);
      is_equip = true;
      break;
    }
    default:
      return;
  }
  if (is_equip) {
    const EquipPrototype* proto =
        FindEquipByName(state_.equips, equip.equip_name());
    if (proto == nullptr) {
      return;
    }
    view_.trade_inspect_equip = EquipItemFromState(*proto, equip);
  } else {
    view_.trade_inspect_stack = FindItemByName(state_.items, stack_name);
    if (view_.trade_inspect_stack == nullptr) {
      return;
    }
  }
  OpenInspectCards();
  screen_ = kTradeInspect;
}

void TuiController::OnTradeMenuEvent(ftxui::Event event) {
  const MenuKey key = panels_.trade.OnMenuEvent(event);
  if (key != MenuKey::kNone) {
    screen_ = kTrade;
  }
  if (key != MenuKey::kChosen) {
    return;
  }
  const int chosen = panels_.trade.menu_selected();
  if (chosen == kTradeMenuInspect) {
    OpenTradeInspect();
  } else if (chosen == kTradeMenuOffer) {
    OfferFromBag();
  } else if (chosen == kTradeMenuRemove) {
    panels_.trade.TakeBack(panels_.trade.cursor().index);
    SendTradeOffer();
  }
}

void TuiController::OnTradeConfirmEvent(ftxui::Event event) {
  const bool waiting = Lobby().trade.mine_confirmed();
  ConfirmChoice choice = view_.trade_prompt.OnEvent(event, !waiting);
  if (choice == ConfirmChoice::kPending) {
    return;
  }
  if (multiplayer_ != nullptr) {
    multiplayer_->client().ConfirmTrade(choice == ConfirmChoice::kConfirmed);
  }
  // Stays open either way: it closes when the answer comes back, either the
  // trade completing or the acceptance this cancel just cleared.
  view_.trade_prompt.Open(/*cancel_selected=*/choice ==
                          ConfirmChoice::kConfirmed);
}

void TuiController::OnTradeLeaveEvent(ftxui::Event event) {
  ConfirmChoice choice = view_.trade_leave_prompt.OnEvent(event);
  if (choice == ConfirmChoice::kPending) {
    return;
  }
  if (choice == ConfirmChoice::kConfirmed) {
    LeaveTrade();
    return;
  }
  screen_ = kTrade;
}

void TuiController::OnTradeItemAmountEvent(ftxui::Event event) {
  ConfirmChoice choice = view_.trade_selector.OnEvent(event);
  if (choice == ConfirmChoice::kPending) {
    return;
  }
  screen_ = kTrade;
  if (choice == ConfirmChoice::kConfirmed) {
    PutUpTradeItemAmount();
  }
}

void TuiController::OnTradeAmountEvent(ftxui::Event event) {
  ConfirmChoice choice = view_.trade_selector.OnEvent(event);
  if (choice == ConfirmChoice::kPending) {
    return;
  }
  if (choice == ConfirmChoice::kConfirmed) {
    PutUpTradeAmount();
  }
  screen_ = kTrade;
}

void TuiController::OpenBank() {
  panels_.bank.Reset();
  screen_ = kBank;
}

void TuiController::OnBankEvent(ftxui::Event event) {
  if (IsSwitchPanel(event)) {
    panels_.bank.NextZone();
    return;
  }
  if (const int step = LeftRightStep(event); step != 0) {
    panels_.bank.MoveCursor(step);
    return;
  }
  if (const int step = UpDownStep(event); step != 0) {
    panels_.bank.MoveRow(step);
    return;
  }
  if (IsForward(event)) {
    switch (panels_.bank.cursor().kind) {
      case BankCursor::Kind::kCurrency:
        OpenBankAmount();
        break;
      case BankCursor::Kind::kTab:
        panels_.bank.OpenTabMenu();
        screen_ = kBankMenu;
        break;
      case BankCursor::Kind::kRow:
        panels_.bank.OpenMenu();
        screen_ = kBankMenu;
        break;
      case BankCursor::Kind::kNothing:
        break;
    }
    return;
  }
  if (IsBack(event)) {
    screen_ = kMain;
  }
  // Everything else is swallowed: this is a modal screen, and the ticker's
  // redraw also arrives as an event.
}

void TuiController::OpenLinkSkills() {
  panels_.link_skill.Reset();
  screen_ = kLinkSkills;
}

void TuiController::OnLinkSkillsEvent(ftxui::Event event) {
  if (IsSwitchPanel(event)) {
    panels_.link_skill.NextZone(event == ftxui::Event::Tab ? 1 : -1);
    return;
  }
  if (const int step = UpDownStep(event); step != 0) {
    panels_.link_skill.MoveRow(step);
    return;
  }
  if (const int step = LeftRightStep(event); step != 0) {
    panels_.link_skill.MovePreset(step);
    return;
  }
  if (IsForward(event)) {
    panels_.link_skill.OpenMenu();
    if (panels_.link_skill.menu_open() ||
        panels_.link_skill.preset_menu_open()) {
      screen_ = kLinkSkillMenu;
    }
    return;
  }
  if (IsBack(event)) {
    screen_ = kMain;
  }
  // Everything else is swallowed: this is a modal screen, and the ticker's
  // redraw also arrives as an event.
}

void TuiController::OnLinkSkillMenuEvent(ftxui::Event event) {
  const bool preset_menu = panels_.link_skill.preset_menu_open();
  const MenuKey key = panels_.link_skill.OnMenuEvent(event);
  if (key != MenuKey::kNone) {
    screen_ = kLinkSkills;
  }
  if (key != MenuKey::kChosen) {
    return;
  }
  if (preset_menu) {
    const int chosen = panels_.link_skill.preset_menu_selected();
    const StatPreset slot = panels_.link_skill.preset();
    if (chosen == kPresetMenuUse) {
      state_.character.SetSlotInUse(PresetKind::kLinkSkills, slot);
    } else if (chosen == kPresetMenuMove) {
      OpenPresetMove(PresetKind::kLinkSkills, slot, kLinkSkills);
    }
    return;
  }
  const Skill* skill = panels_.link_skill.cursor().skill;
  switch (panels_.link_skill.menu_choice()) {
    case LinkMenuChoice::kInspect:
      if (skill != nullptr) {
        // The card shows the level the account has reached, whether or not this
        // character has the skill equipped yet.
        view_.skill_inspect = *skill;
        card_from_inspect_ = false;
        skill_card_return_ = kLinkSkills;
        panels_.skill_inspect_screen.Reset();
        screen_ = kSkillInspect;
      }
      break;
    case LinkMenuChoice::kAdd:
      if (!panels_.link_skill.AddSelected()) {
        view_.notification.Raise({"You already have " +
                                  std::to_string(kMaxEquippedLinkSkills) +
                                  " skills."});
      }
      break;
    case LinkMenuChoice::kRemove:
      panels_.link_skill.RemoveSelected();
      break;
    case LinkMenuChoice::kClose:
      break;
  }
}

void TuiController::OpenBankAmount() {
  view_.bank_currency = panels_.bank.cursor().currency;
  view_.bank_selector.Reset(panels_.bank.held(view_.bank_currency));
  view_.bank_selector.set_low(0);
  screen_ = kBankAmount;
}

void TuiController::MoveInBank() {
  std::string error = panels_.bank.MoveSelected();
  if (!error.empty()) {
    view_.notification.Raise({error});
  }
}

void TuiController::OnBankMenuEvent(ftxui::Event event) {
  const bool tab_menu = panels_.bank.tab_menu_open();
  const MenuKey key = panels_.bank.OnMenuEvent(event);
  if (key != MenuKey::kNone) {
    screen_ = kBank;
  }
  if (key != MenuKey::kChosen) {
    return;
  }
  const int chosen = panels_.bank.menu_selected();
  if (tab_menu) {
    if (panels_.bank.tab_menu_selected() == kBankTabMenuSort) {
      panels_.bank.SortActiveTab();
    }
  } else if (chosen == kBankMenuMove) {
    MoveInBank();
  } else if (chosen == kBankMenuInspect) {
    OpenInspectCards();
    screen_ = kBankInspect;
  }
}

void TuiController::OnBankAmountEvent(ftxui::Event event) {
  ConfirmChoice choice = view_.bank_selector.OnEvent(event);
  if (choice == ConfirmChoice::kPending) {
    return;
  }
  if (choice == ConfirmChoice::kConfirmed) {
    panels_.bank.MoveCurrency(view_.bank_currency, view_.bank_selector.value());
  }
  screen_ = kBank;
}

void TuiController::OpenPlayerSkillInspect(const Skill& skill) {
  Skill scratch;
  view_.skill_inspect =
      ForJob(skill, panels_.player_inspect.character().proto().job(), scratch);
  card_from_inspect_ = true;
  panels_.skill_inspect_screen.Reset();
  screen_ = kSkillInspect;
}

void TuiController::OpenPlayerHyperStatInspect(HyperStatField field) {
  view_.hyper_field = field;
  // The allocation their Character panel shows, so the card and the row behind
  // it always show the same level.
  hyper_preset_ = panels_.player_inspect.preset() == Activity::kBossing
                      ? StatPreset::kSecond
                      : StatPreset::kFirst;
  card_from_inspect_ = true;
  screen_ = kHyperStatInspect;
}

void TuiController::OpenPlayerStatInspect(InspectStat stat) {
  OpenStatInspect(stat, panels_.player_inspect.preset(), std::nullopt,
                  kPlayerInspect);
  card_from_inspect_ = true;
}

void TuiController::OpenPlayerAllStats() {
  panels_.player_inspect.SyncAllStats();
  screen_ = kPlayerAllStats;
}

void TuiController::OpenPlayerItemInspect() {
  // A familiar gets its own card on the same screen.
  if (!panels_.player_inspect.selected_familiar().empty()) {
    panels_.familiar_card.Reset();
    screen_ = kPlayerItemInspect;
    return;
  }
  // The card reads the item from the panel's cursor, so no pointer is held
  // across a tick that may rebuild the member.
  if (panels_.player_inspect.selected_item() != nullptr) {
    panels_.player_item.Reset();
    compare_slot_.reset();
    screen_ = kPlayerItemInspect;
  }
}

void TuiController::OnPlayerInspectEvent(ftxui::Event event) {
  if (IsBack(event)) {
    // An expanded panel fills the screen, so Escape closes it first, like
    // [Close], one view at a time.
    if (panels_.player_inspect.expanded()) {
      panels_.player_inspect.CloseExpanded();
      return;
    }
    if (inspect_from_players_) {
      StopWatching();
      screen_ = kPlayerList;
      return;
    }
    screen_ = kPartySelect;
    return;
  }
  panels_.player_inspect.OnEvent(event);
}

void TuiController::OnPlayerAllStatsEvent(ftxui::Event event) {
  // Left and Right belong to the member's Farm/Boss row, if they have one; the
  // panel decides.
  if (panels_.player_inspect.OnAllStatsEvent(event)) {
    return;
  }
  const AllStatsPanel& sheet = panels_.player_inspect.all_stats();
  if (IsForward(event) && sheet.selected_stat()) {
    OpenStatInspect(*sheet.selected_stat(), sheet.preset(), sheet.gear(),
                    kPlayerAllStats);
    card_from_inspect_ = true;
    return;
  }
  // Only a key that means leaving closes it. Everything else is swallowed: the
  // ticker's redraw also arrives as an event, and a screen that closed on any
  // unrecognised event was gone by the next frame.
  if (IsBack(event) || IsForward(event)) {
    screen_ = kPlayerInspect;
  }
}

void TuiController::OnPlayerItemInspectEvent(ftxui::Event event) {
  if (!panels_.player_inspect.selected_familiar().empty()) {
    if (const int step = UpDownStep(event); step != 0) {
      panels_.familiar_card.ScrollBy(step);
    } else if (IsBack(event) || IsForward(event)) {
      screen_ = kPlayerInspect;
    }
    return;
  }
  return OnCardEvent(event, panels_.player_item, kPlayerInspect);
}

void TuiController::OnPartyConfirmEvent(ftxui::Event event) {
  ConfirmChoice choice = view_.party_prompt.OnEvent(event);
  if (choice == ConfirmChoice::kPending) {
    return;
  }
  if (choice == ConfirmChoice::kConfirmed) {
    PartyConfirmed();
  }
  party_ask_ = PartyAsk::kNone;
  screen_ = kPartySelect;
}

void TuiController::OnBossSelectEvent(ftxui::Event event) {
  if (IsSwitchPanel(event)) {
    panels_.boss_select.SwitchPanel(event == ftxui::Event::TabReverse ? -1 : 1);
    return;
  }
  if (const int step = UpDownStep(event); step != 0) {
    panels_.boss_select.MoveCursor(step);
    return;
  }
  if (const int step = LeftRightStep(event); step != 0) {
    panels_.boss_select.ChangeDifficulty(step);
    return;
  }
  if (IsForward(event)) {
    if (panels_.boss_select.focus() == BossPanel::kOptions) {
      ToggleBossOption(panels_.boss_select.selected_option());
      return;
    }
    if (panels_.boss_select.selected() == nullptr ||
        (panels_.boss_select.focus() == BossPanel::kList &&
         panels_.boss_select.on_tabs())) {
      return;
    }
    view_.boss_prompt_title = panels_.boss_select.selected_title();
    view_.boss_prompt_practice = panels_.boss_select.practice();
    MultiplayerSnapshot lobby = Lobby();
    bool led_by_somebody_else =
        !lobby.party.id().empty() &&
        lobby.party.leader_account_id() != lobby.account_id;
    // Five reasons a fight can't be started, each explaining why rather than
    // doing nothing. Party leadership is checked first, since it is about the
    // player rather than the chosen fight.
    if (led_by_somebody_else) {
      OpenNotice(kBossNotice, {"You are not the leader."}, /*refusal=*/true,
                 "Close");
    } else if (panels_.boss_select.selected_coming_soon()) {
      OpenSentenceNotice(kBossNotice,
                         view_.boss_prompt_title + " is coming soon!",
                         /*refusal=*/true, "Close");
    } else if (EquippedWeapon(state_) == nullptr) {
      OpenNotice(kBossNotice, {"You have no weapon equipped!"},
                 /*refusal=*/true, "Close");
    } else if (!panels_.boss_select.selected_unlocked()) {
      OpenSentenceNotice(
          kBossNotice,
          view_.boss_prompt_title + " unlocks at level " +
              std::to_string(panels_.boss_select.selected_unlock_level()) + ".",
          /*refusal=*/true, "Close");
    } else if (panels_.boss_select.selected_liberation()) {
      if (!RefuseLiberation()) {
        view_.boss_prompt.Open();
        screen_ = kBossConfirm;
      }
    } else if (!panels_.boss_select.selected_available() &&
               !panels_.boss_select.practice()) {
      // Named without the difficulty: clearing any difficulty locks them all,
      // so the one under the cursor may not be the one cleared.
      OpenSentenceNotice(
          kBossNotice,
          state_.bosses.at(panels_.boss_select.selected_boss()).name() +
              " has already been killed today.",
          /*refusal=*/false, "Close");
    } else {
      view_.boss_prompt.Open();
      screen_ = kBossConfirm;
    }
    return;
  }
  if (IsBack(event)) {
    screen_ = kMain;
    return;
  }
}

void TuiController::OnBossConfirmEvent(ftxui::Event event) {
  ConfirmChoice choice = view_.boss_prompt.OnEvent(event);
  if (choice == ConfirmChoice::kCancelled) {
    screen_ = kBossSelect;
    return;
  }
  if (choice != ConfirmChoice::kConfirmed) {
    return;
  }
  if (panels_.boss_select.selected_liberation()) {
    ChargeBossEntry();
    liberation_weapon_ = GenesisWeaponFor(state_);
    liberation_seconds_ = 0.0;
    StartLiberationMission(0);
    return;
  }
  boss_run_key_ = panels_.boss_select.selected_boss();
  const BossDifficulty* difficulty = panels_.boss_select.selected();
  std::map<std::string, Boss>::const_iterator it =
      state_.bosses.find(boss_run_key_);
  if (difficulty == nullptr || it == state_.bosses.end()) {
    screen_ = kBossSelect;
    return;
  }
  boss_run_difficulty_ = difficulty->name();
  if (party_fight_ != nullptr && Lobby().party.members_size() >= 2) {
    // A party fights together: the server checks every member, keeps one mob
    // roster for all of them, and puts them all in the arena. Alone, or in a
    // party of one, it is the local run below with no network involved.
    multiplayer_->client().StartFight(boss_run_key_,
                                      panels_.boss_select.selected_difficulty(),
                                      PARTY_MODE_SHARED, state_.FightOptions());
    screen_ = kBossSelect;
    return;
  }
  ChargeBossEntry();
  boss_run_ = std::make_unique<BossRun>(
      boss_run_key_, it->second, panels_.boss_select.selected_difficulty(),
      /*authority=*/nullptr, state_.FightOptions());
  screen_ = kBossFight;
}

bool TuiController::RefuseLiberation() {
  std::string refusal;
  if (Lobby().party.members_size() >= 2) {
    refusal = "The Liberation is fought alone.";
  } else if (Liberated(state_.character)) {
    refusal = "Your Genesis weapon is already liberated.";
  } else if (GenesisWeaponFor(state_) == nullptr) {
    refusal = "No Genesis weapon is made for the weapon you are holding.";
  } else if (!panels_.boss_select.practice() &&
             state_.character.inventory().full()) {
    refusal = "Make room in your bag for the Genesis weapon first.";
  }
  if (refusal.empty()) {
    return false;
  }
  OpenSentenceNotice(kBossNotice, refusal, /*refusal=*/true, "Close");
  return true;
}

void TuiController::StartLiberationMission(int index) {
  boss_run_ = LiberationMissionRun(state_, index, state_.FightOptions());
  if (boss_run_ == nullptr) {
    liberation_mission_ = -1;
    screen_ = kBossSelect;
    return;
  }
  liberation_mission_ = index;
  boss_run_key_ = kLiberationMissions[index].boss;
  boss_run_difficulty_ = kLiberationMissions[index].difficulty;
  screen_ = kBossFight;
}

void TuiController::LiberationMissionWon() {
  liberation_seconds_ += boss_run_->clear_seconds();
  if (liberation_mission_ + 1 < kLiberationMissionCount) {
    StartLiberationMission(liberation_mission_ + 1);
    return;
  }
  liberation_mission_ = -1;
  view_.boss_clear_title = std::string("Genesis ") + kLiberationName;
  view_.boss_clear_reward = BossReward();
  view_.boss_clear_seconds = liberation_seconds_;
  // The bag was checked at the start, and nothing can fill it mid-run.
  if (!boss_run_->practice() && liberation_weapon_ != nullptr &&
      GrantLiberation(state_, *liberation_weapon_)) {
    view_.boss_clear_reward.items.push_back(
        {liberation_weapon_->name(), 1, /*prize=*/true, /*chance=*/1.0});
    save_wanted_ = true;
  }
  boss_result_prompt_.Open();
  view_.boss_result_on_analysis = false;
  screen_ = kBossClear;
}

void TuiController::ToggleBossOption(int option) {
  if (option == 0) {
    state_.boss_options.set_practice(!state_.boss_options.practice());
  } else if (option == 1) {
    state_.account.SetVoidBossDrops(!state_.account.void_boss_drops());
  }
}

void TuiController::ChargeBossEntry() {
  // Charged on entry, whether or not the fight is won, since the potions are
  // drunk before the fight starts. In a party, each member who has them on is
  // charged on their own client from their own meso.
  for (const ConsumableInfo& info : AllConsumables()) {
    if (!info.per_second) {
      state_.character.ChargeConsumable(info.type, 1);
    }
  }
}

void TuiController::OnBossNoticeEvent(ftxui::Event event) {
  if (view_.notice_prompt.OnEvent(event)) {
    LeaveBossRun();
  }
}

void TuiController::OpenNotice(Screen screen) {
  // The label for a one-button result's button. A notice that ends the flow
  // says "Close" instead; see the overload below.
  view_.notice_button = "Continue";
  view_.notice_prompt.Open();
  screen_ = screen;
}

void TuiController::OpenNotice(Screen screen, std::vector<std::string> lines,
                               bool refusal, const std::string& button) {
  OpenNotice(screen);
  view_.notice_lines = std::move(lines);
  view_.notice_is_refusal = refusal;
  view_.notice_button = button;
}

void TuiController::OpenSentenceNotice(Screen screen,
                                       const std::string& sentence,
                                       bool refusal,
                                       const std::string& button) {
  OpenNotice(screen, WrapBalanced(sentence, kNoticeWidth), refusal, button);
}

void TuiController::OpenSymbolClaim() {
  int64_t now = static_cast<int64_t>(std::time(nullptr));
  if (!DailiesAvailable(state_.character.DailiesClaimedAt(), now)) {
    OpenNotice(kDailiesNotice, {"Already claimed today."}, /*refusal=*/false,
               "Close");
    return;
  }
  sacred_shares_ =
      sacred_worker_.Shares(state_, std::chrono::steady_clock::now());
  std::vector<DailyReward> claimable =
      ClaimableSymbols(state_.character, state_.equips, sacred_shares_);
  if (claimable.empty()) {
    // Nothing to claim: the character has no symbol of a kind their
    // advancement opens, or holds enough of every one to max it. It is reported
    // here rather than at the confirmation, where the claim's own refusal is a
    // full bag.
    OpenNotice(kDailiesNotice, {"No symbols left to claim."},
               /*refusal=*/false, "Close");
    return;
  }
  std::vector<DailiesPanel::Reward> rewards;
  for (const DailyReward& reward : claimable) {
    rewards.push_back({reward.proto->name(), reward.copies});
  }
  panels_.dailies.Reset(std::move(rewards));
  screen_ = kDailies;
}

void TuiController::OnDailiesEvent(ftxui::Event event) {
  ConfirmChoice choice = panels_.dailies.OnEvent(event);
  if (choice == ConfirmChoice::kPending) {
    return;
  }
  if (choice == ConfirmChoice::kConfirmed &&
      !ClaimDailies(state_.character, state_.equips,
                    static_cast<int64_t>(std::time(nullptr)), sacred_shares_)) {
    // The only way an offered claim fails is a full bag. Taking only part would
    // lose the rest until tomorrow.
    OpenNotice(kDailiesNotice, {"Not enough room in your bag."},
               /*refusal=*/true, "Close");
    return;
  }
  screen_ = kMain;
}

void TuiController::OnNoticeToMainEvent(ftxui::Event event) {
  if (view_.notice_prompt.OnEvent(event)) {
    screen_ = kMain;
  }
}

void TuiController::OnBossFightEvent(ftxui::Event event) {
  if (IsBack(event)) {
    view_.boss_abort_prompt.Open(/*cancel_selected=*/true);
    screen_ = kBossAbort;
    return;
  }
  // The arrows move the player between the phase's positions. The player
  // doesn't aim the attack; they choose where to stand.
  if (boss_run_ != nullptr) {
    if (event == ftxui::Event::ArrowLeft) {
      boss_run_->MovePlayer(-1, 0);
    } else if (event == ftxui::Event::ArrowRight) {
      boss_run_->MovePlayer(1, 0);
    } else if (event == ftxui::Event::ArrowUp) {
      boss_run_->MovePlayer(0, -1);
    } else if (event == ftxui::Event::ArrowDown) {
      boss_run_->MovePlayer(0, 1);
    }
  }
  // Everything else is swallowed: the fight runs by itself.
}

void TuiController::OnBossAbortEvent(ftxui::Event event) {
  ConfirmChoice choice = view_.boss_abort_prompt.OnEvent(event);
  if (choice == ConfirmChoice::kConfirmed && boss_run_ != nullptr) {
    if (in_party_fight()) {
      // Left the party's fight, which continues without them: they deal no more
      // damage and get no rewards.
      party_fight_->Leave();
    }
    boss_run_->Abort();
  }
  if (choice != ConfirmChoice::kPending) {
    screen_ = kBossFight;
  }
}

void TuiController::AdvanceBossRun(double elapsed_seconds) {
  // Only the fight screen runs the clock. The leave prompt pauses it while the
  // player decides, and so does the fight's result panel: the run is kept until
  // the player presses the button, so the arena stays behind the panel.
  if (boss_run_ == nullptr) {
    return;
  }
  // Only the fight screen runs the clock, and the leave prompt pauses it,
  // except in a party fight, where the others are still attacking and this
  // player's decision must not slow them down.
  if (screen_ != kBossFight && !(screen_ == kBossAbort && in_party_fight())) {
    return;
  }
  boss_run_->Advance(state_, elapsed_seconds);
  if (!boss_run_->done()) {
    return;
  }
  if (boss_run_->won() && liberation_mission_ >= 0) {
    LiberationMissionWon();
    return;
  }
  liberation_mission_ = -1;
  if (boss_run_->won()) {
    // A practice clear costs nothing: the fight isn't recorded, so the reset
    // clock never sees it.
    if (!boss_run_->practice()) {
      state_.character.RecordBossClear(
          boss_run_key_, boss_run_difficulty_,
          static_cast<int64_t>(std::time(nullptr)));
    }
    // Copied from the run rather than read through it, since the card is still
    // up after the run is gone.
    view_.boss_clear_title = boss_run_->title();
    view_.boss_clear_reward = boss_run_->reward();
    view_.boss_clear_seconds = boss_run_->clear_seconds();
    boss_result_prompt_.Open();
    view_.boss_result_on_analysis = false;
    screen_ = kBossClear;
    return;
  }
  if (boss_run_->state() == BossRunState::kTimedOut) {
    // Wrapped like any notice, so a long boss name doesn't widen the card.
    view_.boss_timeout_lines =
        WrapBalanced(TimeoutHpLine(*boss_run_), kNoticeWidth);
    view_.boss_timeout_lines.insert(view_.boss_timeout_lines.begin(),
                                    "Out of time!");
    boss_result_prompt_.Open();
    view_.boss_result_on_analysis = false;
    screen_ = kBossTimeout;
    return;
  }
  // Nothing to show when leaving after an abort: the player asked to leave, and
  // telling them they left isn't news.
  DropBossRun();
  screen_ = kBossSelect;
}

void TuiController::OpenOfflineReport(OfflineReport report) {
  if (!report.farmed || report.absence < kOfflineNoticeSeconds) {
    return;
  }
  view_.offline_report = std::move(report);
  view_.offline_prompt.Open();
  screen_ = kOffline;
}

void TuiController::OnOfflineEvent(ftxui::Event event) {
  if (view_.offline_prompt.OnEvent(event)) {
    screen_ = kMain;
  }
}

// The clear and timeout cards. Escape works from either button: backing out of
// the card is the same as Continue.
void TuiController::OnBossResultEvent(ftxui::Event event) {
  if (event == ftxui::Event::ArrowLeft || event == ftxui::Event::ArrowRight) {
    view_.boss_result_on_analysis = event == ftxui::Event::ArrowRight;
    return;
  }
  if (view_.boss_result_on_analysis && IsForward(event)) {
    std::vector<PlayerBreakdown> players = boss_run_->breakdowns();
    players[0].name = state_.character.username();
    panels_.boss_analysis.Open(std::move(players),
                               boss_run_->breakdown().seconds());
    boss_analysis_from_ = screen_;
    screen_ = kBossAnalysis;
    return;
  }
  if (boss_result_prompt_.OnEvent(event)) {
    LeaveBossRun();
  }
}

// Back to the card it came from, with the cursor still on [Analysis].
void TuiController::OnBossAnalysisEvent(ftxui::Event event) {
  if (IsBack(event)) {
    screen_ = boss_analysis_from_;
    return;
  }
  panels_.boss_analysis.OnEvent(event);
}

void TuiController::LeaveBossRun() {
  DropBossRun();
  screen_ = kBossSelect;
}

// The box a menu entry opened. It is modal, like every other menu over the main
// view: nothing behind it receives keys while it is open.
void TuiController::OnMenuBoxEvent(ftxui::Event event) {
  if (const int step = UpDownStep(event); step != 0) {
    // The box rises from the menu row, so Up moves away from it.
    panels_.menu.MoveBoxCursor(-step);
    return;
  }
  if (IsBack(event)) {
    panels_.menu.CloseBox();
    screen_ = kMain;
    return;
  }
  // Left and Right still belong to the menu row underneath. Moving off the
  // entry the box belongs to closes the box.
  const int step = LeftRightStep(event);
  if (step != 0 && panels_.menu.box_cursor() < 0) {
    panels_.menu.CloseBox();
    screen_ = kMain;
    panels_.menu.MoveCursor(step);
    return;
  }
  if (IsForward(event) && panels_.menu.box_cursor() >= 0) {
    OpenBoxEntry();
  }
}

void TuiController::OpenBoxEntry() {
  switch (panels_.menu.box_entry()) {
    case MenuEntry::kCharacters:
      switch (panels_.menu.selected_characters_entry()) {
        case CharactersEntry::kSwitch:
          // The fight stops as soon as this opens (see OnCharacterSelect) and
          // resumes on Escape or Play. No box stays open under it, or leaving
          // it would land back in that box.
          panels_.menu.CloseBox();
          panels_.character_select.Reset();
          screen_ = kCharacterSelect;
          return;
        case CharactersEntry::kLegion:
          state_.account.MarkSeen(
              MenuPanel::seen_key(CharactersEntry::kLegion));
          panels_.legion.Reset();
          screen_ = kLegion;
          return;
        case CharactersEntry::kAchievements:
          panels_.achievements.Reset(" Achievements ");
          screen_ = kAchievements;
          return;
      }
      return;
    case MenuEntry::kDailies:
      OpenDailiesEntry(panels_.menu.selected_dailies_entry());
      return;
    case MenuEntry::kMultiplayer:
      switch (panels_.menu.selected_multiplayer_entry()) {
        case MultiplayerEntry::kPlayers:
          OpenPlayerList();
          return;
        case MultiplayerEntry::kParty:
          OpenPartySelect();
          return;
      }
      return;
    case MenuEntry::kAnalysis:
      OpenAnalysisEntry(panels_.menu.selected_analysis_entry());
      return;
    case MenuEntry::kSettings:
      switch (panels_.menu.selected_settings_entry()) {
        case SettingsEntry::kKeybinds:
          panels_.keybinds.Reset();
          screen_ = kKeybinds;
          return;
        case SettingsEntry::kOptions:
          panels_.options.Reset();
          screen_ = kOptions;
          return;
        case SettingsEntry::kJukebox:
          panels_.jukebox.Reset();
          screen_ = kJukebox;
          return;
      }
      return;
  }
}

void TuiController::OpenAnalysisEntry(AnalysisEntry entry) {
  if (entry == AnalysisEntry::kView) {
    screen_ = kAnalysis;
    return;
  }
  // The box stays open on Start and Stop: the entry just changed to the other
  // one, and the player can see that where they are.
  if (analysis_.stops_on_press()) {
    analysis_.Stop();
  } else {
    analysis_.Start();
  }
}

void TuiController::LeaveKeybinds() {
  // Back to the box it was opened from, which is still open where the player
  // left it.
  screen_ = kMenuBox;
}

void TuiController::LeaveOptions() {
  screen_ = kMenuBox;
}

void TuiController::LeaveJukebox() {
  screen_ = kMenuBox;
}

// Music started on this screen keeps playing after it closes, so there is
// nothing to confirm: Escape is the only way out, and it closes an open mode
// box first.
void TuiController::OnJukeboxEvent(ftxui::Event event) {
  if (IsSwitchPanel(event)) {
    panels_.jukebox.SwitchHalf();
    return;
  }
  if (const int step = UpDownStep(event); step != 0) {
    panels_.jukebox.MoveRow(step);
    return;
  }
  if (const int step = LeftRightStep(event); step != 0) {
    panels_.jukebox.MoveColumn(step);
    return;
  }
  if (IsForward(event)) {
    panels_.jukebox.Activate();
    return;
  }
  if (IsBack(event) && !panels_.jukebox.DismissedBox()) {
    LeaveJukebox();
  }
}

// Every switch takes effect immediately, so there is nothing to confirm or
// undo: Escape and Close do the same thing.
void TuiController::OnOptionsEvent(ftxui::Event event) {
  if (panels_.options.dropdown_open()) {
    panels_.options.OnDropdownEvent(event);
    return;
  }
  if (const int step = UpDownStep(event); step != 0) {
    panels_.options.MoveRow(step);
    return;
  }
  // Left and Right change a volume. Holding one repeats, using the terminal's
  // own key repeat rather than anything counted here.
  if (const int step = LeftRightStep(event); step != 0) {
    panels_.options.Adjust(step);
    return;
  }
  if (IsForward(event)) {
    if (panels_.options.on_close()) {
      LeaveOptions();
      return;
    }
    if (panels_.options.on_sign_out()) {
      sign_out_wanted_ = true;
      return;
    }
    panels_.options.Toggle();
    // The Autoswap switch is one of them, and the character reads it.
    state_.MirrorAccount();
    return;
  }
  if (IsBack(event)) {
    LeaveOptions();
    return;
  }
}

// The Battle Analysis overlay only reads the tool, so the only keys it handles
// are ones that mean "back".
void TuiController::OnAnalysisEvent(ftxui::Event event) {
  if (IsBack(event) || IsForward(event)) {
    screen_ = kMenuBox;
  }
}

void TuiController::TakeCapturedKey(const ftxui::Event& key) {
  // The ticker sends a redraw event several times a second, and a mouse can
  // move over the terminal. Neither is a key press.
  if (key == ftxui::Event::Custom || key.is_mouse() ||
      key.is_cursor_position() || key.is_cursor_shape()) {
    return;
  }
  panels_.keybinds.StopCapture();
  KeyAction action = panels_.keybinds.selected_action();
  int slot = panels_.keybinds.selected_slot();
  switch (keys_.Bind(action, slot, key)) {
    case BindOutcome::kBound:
      break;
    case BindOutcome::kReserved:
      panels_.keybinds.ShowRefusal(keys_.LabelOf(key) + " belongs to " +
                                   KeyActionName(keys_.ReservedFor(key)) +
                                   " and cannot move.");
      break;
    case BindOutcome::kUnsupported:
      panels_.keybinds.ShowRefusal("That key cannot be bound.");
      break;
  }
}

void TuiController::OnKeybindsEvent(ftxui::Event event) {
  if (panels_.keybinds.capturing()) {
    TakeCapturedKey(event);
    return;
  }
  if (const int step = UpDownStep(event); step != 0) {
    panels_.keybinds.MoveRow(step);
    return;
  }
  if (const int step = LeftRightStep(event); step != 0) {
    panels_.keybinds.MoveSlot(step);
    return;
  }
  if (IsForward(event)) {
    if (panels_.keybinds.on_close()) {
      LeaveKeybinds();
      return;
    }
    panels_.keybinds.StartCapture();
    return;
  }
  if (IsBack(event)) {
    // Escape clears the key under the cursor. If there is nothing to clear (an
    // empty slot, or the Close button), Escape leaves instead.
    KeyAction action = panels_.keybinds.selected_action();
    int slot = panels_.keybinds.selected_slot();
    if (panels_.keybinds.on_close() || keys_.Label(action, slot).empty()) {
      LeaveKeybinds();
      return;
    }
    keys_.Unbind(action, slot);
    return;
  }
}

void TuiController::OnShopEvent(ftxui::Event event) {
  if (IsBack(event)) {
    screen_ = kMain;
    return;
  }
  // The panel takes Enter first, for the Show All switch on its pay row.
  if (panels_.shop.OnEvent(event)) {
    return;
  }
  if (IsForward(event)) {
    panels_.shop.OpenMenu();
    if (panels_.shop.menu_open()) {
      screen_ = kShopMenu;
    }
    return;
  }
  // Swallow everything else, since this is a modal screen.
}

void TuiController::OnShopMenuEvent(ftxui::Event event) {
  Screen next = panels_.shop.OnMenuEvent(event);
  if (next == kShopBuy && panels_.shop.selected_buy_back() != nullptr) {
    OpenBuyBackDialog(*panels_.shop.selected_buy_back());
    screen_ = next;
    return;
  }
  if (next == kShopBuy) {
    const EquipPrototype* item = panels_.shop.selected_item();
    const ItemPrototype* stackable = panels_.shop.selected_stackable();
    if (item == nullptr && stackable == nullptr) {
      screen_ = kShop;
      return;
    }
    if (item != nullptr) {
      buy_item_ = item->name();
      // Priced in whatever the shelf it came from uses: the token it names, or
      // meso if it names none.
      const ItemPrototype* token = panels_.shop.selected_token();
      int64_t balance = token == nullptr ? state_.character.meso()
                                         : state_.character.CountItem(*token);
      int price = token == nullptr ? item->shop_price()
                                   : panels_.shop.selected_price()->count();
      panels_.buy.Reset(item->name(), price, balance,
                        state_.character.RoomFor(*item),
                        state_.character.CountOwned(*item), token);
    } else {
      buy_item_ = stackable->name();
      panels_.buy.Reset(stackable->name(), stackable->shop_price(),
                        state_.character.meso(),
                        state_.character.RoomFor(*stackable),
                        state_.character.CountItem(*stackable));
    }
  }
  if (next == kShopInspect) {
    OpenInspectCards();
  }
  screen_ = next;
}

// Back to the shop rather than the bag: inspecting is how a player decides
// whether to buy, so the list is where they were going next anyway.
void TuiController::OnShopInspectEvent(ftxui::Event event) {
  return OnCardEvent(event, panels_.inspect, kShop);
}

// The shelf has one row per sale, so a row offers exactly that sale's amount,
// and an equip row is always one item. It is priced at what the sale paid,
// which is the only price the row has.
void TuiController::OpenBuyBackDialog(const BuyBackEntry& entry) {
  buy_back_row_ = panels_.shop.selected_row();
  if (entry.has_equip()) {
    buy_item_ = entry.equip().equip_name();
    // One item, so the maximum is also one: the row is the sale, and there is
    // no second copy behind it.
    panels_.buy.Reset(buy_item_, static_cast<int>(entry.unit_price()),
                      state_.character.meso(),
                      std::min(1, state_.character.inventory().room()),
                      /*owned=*/0);
    return;
  }
  buy_item_ = entry.stack().name();
  const ItemPrototype* proto = FindItemByName(state_.items, buy_item_);
  panels_.buy.Reset(
      buy_item_, static_cast<int>(entry.unit_price()), state_.character.meso(),
      std::min(entry.stack().count(),
               proto == nullptr ? 0 : state_.character.RoomFor(*proto)),
      proto == nullptr ? 0 : state_.character.CountItem(*proto));
}

// Buys what the confirmed dialog agreed to, on whichever shelf it was opened
// on. The selection is read again and checked against what the dialog was
// opened on, so a cursor that moved can't buy something never chosen.
void TuiController::BuyWhatTheDialogAgreedTo() {
  const BuyBackEntry* entry = panels_.shop.selected_buy_back();
  if (entry != nullptr) {
    std::string name = entry->has_equip() ? entry->equip().equip_name()
                                          : entry->stack().name();
    if (panels_.shop.selected_row() == buy_back_row_ && name == buy_item_) {
      state_.character.BuyBack(buy_back_row_, panels_.buy.quantity(),
                               state_.equips, state_.items);
    }
    return;
  }
  const EquipPrototype* item = panels_.shop.selected_item();
  const ItemPrototype* stackable = panels_.shop.selected_stackable();
  const ItemPrototype* token = panels_.shop.selected_token();
  if (item != nullptr && item->name() == buy_item_) {
    if (token != nullptr) {
      state_.character.BuyWithToken(*item,
                                    panels_.shop.selected_price()->token_item(),
                                    *token, panels_.buy.quantity());
    } else {
      state_.character.Buy(*item, panels_.buy.quantity());
    }
  } else if (stackable != nullptr && stackable->name() == buy_item_) {
    state_.character.Buy(*stackable, panels_.buy.quantity());
  }
}

void TuiController::OnShopBuyEvent(ftxui::Event event) {
  ConfirmChoice buy_choice = panels_.buy.OnEvent(event);
  // Read once: both return true only on the frame the player pressed, and
  // reading twice would lose the answer.
  if (buy_choice == ConfirmChoice::kConfirmed) {
    BuyWhatTheDialogAgreedTo();
    // Back to the shop rather than the bag: a player buying one thing often
    // buys another.
    screen_ = kShop;
  } else if (buy_choice == ConfirmChoice::kCancelled) {
    screen_ = kShop;
  }
}

void TuiController::OnSellEvent(ftxui::Event event) {
  ConfirmChoice sell_choice = panels_.sell.OnEvent(event);
  if (sell_choice == ConfirmChoice::kConfirmed) {
    state_.character.SellStackable(sell_index_, panels_.sell.quantity());
    screen_ = kMain;
  } else if (sell_choice == ConfirmChoice::kCancelled) {
    screen_ = kMain;
  }
}

void TuiController::OnSellEquipEvent(ftxui::Event event) {
  ConfirmChoice choice = panels_.sell_equip.OnEvent(event);
  if (choice == ConfirmChoice::kPending) {
    return;
  }
  if (choice == ConfirmChoice::kConfirmed) {
    state_.character.SellEquip(bag_row_);
  }
  screen_ = kMain;
}

// Read-only, like an item's card: the arrows scroll it, and Enter or Escape
// closes it.
void TuiController::OnFamiliarInspectEvent(ftxui::Event event) {
  if (const int step = UpDownStep(event); step != 0) {
    panels_.familiar_card.ScrollBy(step);
    return;
  }
  if (IsBack(event) || IsForward(event)) {
    screen_ = kMain;
  }
}

void TuiController::OnFamiliarSwitchEvent(ftxui::Event event) {
  FamiliarSwitchPanel& panel = panels_.familiar_switch;
  const bool busy = panel.IsConfirming();
  // Tab passes the arrows to the card beside the list, as on the cubing
  // screen.
  if (!busy && IsSwitchPanel(event)) {
    view_.right_card_focused = !view_.right_card_focused;
    return;
  }
  if (!busy && view_.right_card_focused &&
      (event == ftxui::Event::ArrowUp || event == ftxui::Event::ArrowDown)) {
    panels_.familiar_card.ScrollBy(event == ftxui::Event::ArrowUp ? -1 : 1);
    return;
  }
  switch (panel.OnEvent(event)) {
    case FamiliarSwitchPanel::Action::kEquip:
      state_.character.SwitchFamiliar(view_.familiar_preset, familiar_row_,
                                      panel.selected());
      screen_ = kMain;
      break;
    case FamiliarSwitchPanel::Action::kClose:
      screen_ = kMain;
      break;
    case FamiliarSwitchPanel::Action::kNone:
      break;
  }
}

void TuiController::OnFamiliarLevelEvent(ftxui::Event event) {
  ConfirmChoice choice = panels_.level_up.OnEvent(event);
  if (choice == ConfirmChoice::kPending) {
    return;
  }
  if (choice == ConfirmChoice::kConfirmed) {
    state_.character.LevelUpFamiliar(view_.familiar_species);
  }
  screen_ = kMain;
}

void TuiController::OnFamiliarCubeEvent(ftxui::Event event) {
  // The purse before any key, so Confirm greys without waiting for a render.
  panels_.familiar_cube.SetFamiliar(
      FindFamiliar(state_.character.familiars(), view_.familiar_species),
      state_.character.meso());
  const bool busy = panels_.familiar_cube.IsConfirming();
  if (IsBack(event) && !busy) {
    screen_ = kMain;
    return;
  }
  if (!busy && IsSwitchPanel(event)) {
    view_.right_card_focused = !view_.right_card_focused;
    return;
  }
  if (!busy &&
      (event == ftxui::Event::ArrowUp || event == ftxui::Event::ArrowDown)) {
    if (view_.right_card_focused) {
      panels_.familiar_card.ScrollBy(event == ftxui::Event::ArrowUp ? -1 : 1);
    }
    return;
  }
  if (panels_.familiar_cube.OnEvent(event) == RerollAction::kReroll) {
    // The window stays up over the lines it just rerolled.
    state_.character.CubeFamiliar(view_.familiar_species);
  }
}

void TuiController::OnSymbolLevelEvent(ftxui::Event event) {
  ConfirmChoice choice = panels_.level_up.OnEvent(event);
  if (choice == ConfirmChoice::kPending) {
    return;
  }
  if (choice == ConfirmChoice::kConfirmed) {
    state_.character.LevelUpSymbol(symbol_slot_);
  }
  screen_ = kMain;
}

void TuiController::OnHyperResetEvent(ftxui::Event event) {
  ConfirmChoice choice = view_.hyper_reset_prompt.OnEvent(event);
  if (choice == ConfirmChoice::kPending) {
    return;
  }
  if (choice == ConfirmChoice::kConfirmed) {
    state_.character.ResetHyperStats(hyper_preset_);
  }
  screen_ = kMain;
}

void TuiController::OnVMatrixResetEvent(ftxui::Event event) {
  ConfirmChoice choice = view_.v_matrix_reset_prompt.OnEvent(event);
  if (choice == ConfirmChoice::kPending) {
    return;
  }
  if (choice == ConfirmChoice::kConfirmed) {
    state_.character.ResetVMatrix(state_.skills);
  }
  screen_ = kMain;
}

void TuiController::OnAbilityRerollEvent(ftxui::Event event) {
  ConfirmChoice choice = view_.ability_reroll_prompt.OnEvent(event);
  if (choice == ConfirmChoice::kPending) {
    return;
  }
  if (choice == ConfirmChoice::kConfirmed) {
    const AbilityRank before = state_.character.ability(ability_preset_).rank();
    state_.character.ResetAbility(ability_preset_);
    view_.ability_rank_up =
        state_.character.ability(ability_preset_).rank() > before;
  }
  screen_ = kMain;
}

void TuiController::OnSymbolCombineEvent(ftxui::Event event) {
  ConfirmChoice choice = panels_.symbol_combine.OnEvent(event);
  if (choice == ConfirmChoice::kConfirmed) {
    state_.character.CombineSymbols(symbol_slot_,
                                    panels_.symbol_combine.quantity());
    screen_ = kMain;
  } else if (choice == ConfirmChoice::kCancelled) {
    screen_ = kMain;
  }
}

void TuiController::OnMultiSellEvent(ftxui::Event event) {
  ConfirmChoice choice = panels_.multi_sell.OnEvent(event);
  if (choice == ConfirmChoice::kConfirmed) {
    SellBasket(state_.character, panels_.multi_sell.basket());
    screen_ = kMain;
  } else if (choice == ConfirmChoice::kCancelled) {
    screen_ = kMain;
  }
}

}  // namespace ms
