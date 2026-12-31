/* CharacterInstance wraps a Character proto and live item containers
 * (inventory, worn presets, Etc stacks, currencies). The proto's item fields
 * are blank while live and filled only in ToProto().
 */
#ifndef MS_CHARACTER_H_
#define MS_CHARACTER_H_

#include <algorithm>
#include <array>
#include <climits>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <vector>

#include "absl/types/span.h"
#include "src/character/account/familiar.h"
#include "src/character/account/guild.h"
#include "src/character/account/legion.h"
#include "src/character/account/link.h"
#include "src/character/consumables.h"
#include "src/character/equip_presets.h"
#include "src/character/inner_ability.h"
#include "src/character/job_branch.h"
#include "src/character/matrix/hexa_matrix.h"
#include "src/character/matrix/hyper_stats.h"
#include "src/character/skill_placement.h"
#include "src/character/username.h"
#include "src/item/currency.h"
#include "src/item/equip_instance.h"
#include "src/item/inventory.h"
#include "src/item/item.h"
#include "src/item/stack_tab.h"
#include "src/item/upgrade/flame.h"
#include "src/item/upgrade/potential.h"
#include "src/protos/character.pb.h"
#include "src/protos/equip.pb.h"
#include "src/protos/equip_set.pb.h"
#include "src/protos/scroll.pb.h"
#include "src/protos/skill.pb.h"

namespace ms {

// Resolved gear for one preset (own items plus first preset's inherited items).
// Pointers invalidate on equip/unequip.
using WornGear = std::map<EquipSlot, const EquipInstance*>;

// Unspent base stat value and Beginner starting STR (the 9-point delta counts
// as spent AP).
inline constexpr int kBaseStat = 4;
inline constexpr int kBeginnerStr = 13;

// Total AP (spent + unspent) a character at `level` and `job_stage` has earned.
int ExpectedTotalAp(int level, int job_stage);

inline constexpr int kMaxJobStage = 6;
inline constexpr int kLastJobStage = 6;
// 5th+ job skills do not draw from SP pools.
inline constexpr int kLastSpJobStage = 4;

// Stage is 1-based; UNSPECIFIED if undefined (Beginner has no stage).
JobAdvancement AdvancementForJobStage(Job job, int stage);

// Follows kLevelScalingCap for account-scaled skills; always use over
// skill.max_level.
int SkillMaxLevel(const Skill& skill);

// Damage-table slots `buff` needs; see kMaxBuffWindows in combat/constants.h.
int BuffWindowsFor(const Buff& buff);

// Level of next advancement (last level of `stage`), or 0 past the last stage.
int NextAdvancementLevel(int stage);

// Equip catalog keys granted on advancing into `job`.
std::vector<std::string> StarterEquipsFor(Job job);

// Weapons `job` is built around, in display order (not everything equippable).
std::vector<EquipType> ExpectedWeapons(Job job);

// Advancement owning secondary weapon `type`.
JobAdvancement AdvancementForSecondary(EquipType type);

// Primary damage stat, or UNSPECIFIED if undefined.
// TODO: Demon Avenger's primary stat is HP; Xenon's is STR+DEX+LUK combined.
StatField PrimaryStatField(Job job);

// Secondary stat (counts 1/4 in the damage formula), or UNSPECIFIED.
StatField SecondaryStatField(Job job);

// Display-ordered advancement choices at `stage`; empty if none defined.
std::vector<Job> JobChoicesForStage(Job job, int stage);

struct LevelGains {
  int ap = 0;
  int sp = 0;
  int hyper_sp = 0;
};

// Totalled gains across levels (SP summed across job stages).
LevelGains GainsForLevels(int from_level, int to_level);

// Next level on level-up, applying account Burning (+2/+3/+5 below the
// 1st/3rd/10th highest other character, capped at kBurningLevel).
int LevelAfterBurning(int level, const std::vector<int>& other_levels);

inline constexpr int kBuyBackSlots = 32;
// Per-character V Point cap; the bank has no cap.
inline constexpr int64_t kMaxVPoints = 999'999;

class CharacterInstance {
 public:
  CharacterInstance(std::mt19937& rng, Character character);
  CharacterInstance(CharacterInstance&&) = default;
  CharacterInstance& operator=(CharacterInstance&&) = delete;

  // Grants 5 AP and 3 SP to the new level's stage; ignores kMaxLevel.
  void LevelUp();
  // Unix timestamp of last clear, or 0 for never.
  int64_t BossClearedAt(const std::string& boss,
                        const std::string& difficulty) const;
  void RecordBossClear(const std::string& boss, const std::string& difficulty,
                       int64_t now);
  bool HasDefeated(const std::string& boss) const;
  // Returns false if already recorded.
  bool RecordDefeat(const std::string& boss);
  int64_t DailiesClaimedAt() const {
    return character_.dailies_claimed_unix_seconds();
  }
  void RecordDailiesClaim(int64_t now) {
    character_.set_dailies_claimed_unix_seconds(now);
  }
  bool ScrollPinned(const std::string& key) const;
  void ToggleScrollPin(const std::string& key);
  // Adds EXP and levels up until capped at kMaxLevel. Empty `other_levels`
  // disables Burning.
  void AddExp(int64_t amount, const std::vector<int>& other_levels = {});
  // Advances into `next_job`, granting 5 bonus AP at stages 3 and 4 (no SP).
  void AdvanceJob(Job next_job);
  // Resets AP stats to base, sets primary to kBeginnerStr, refunds the rest.
  void ResetStatsForJob(Job job);
  bool CanAdvanceJob() const;
  bool AllocateStat(StatField field, int amount = 1);
  // All-or-nothing; draws from the skill's stage, Hyper, V Point, HEXA, or
  // Noblesse pool.
  bool LearnSkill(const Skill& skill, int amount = 1);
  // All-or-nothing refund; Noblesse skills only.
  bool UnlearnSkill(const Skill& skill, int amount = 1);
  bool AllocateHyperStat(HyperStatField field, StatPreset preset,
                         int amount = 1);
  bool RefundHyperStat(HyperStatField field, StatPreset preset, int amount = 1);
  void ResetHyperStats(StatPreset preset);
  void ResetVMatrix(const std::map<std::string, Skill>& skills);
  // Note: treats empty equip_job_categories as false; MeetsJob treats empty as
  // true and also checks AdvancementForSecondary.
  bool CanEquip(const EquipPrototype& proto) const;
  bool MeetsLevel(const EquipPrototype& proto) const;
  bool MeetsJob(const EquipPrototype& proto) const;
  // Returns false (dropping `item`) if the equip tab is full.
  bool PickUp(std::unique_ptr<EquipTabItem> item);
  std::unique_ptr<EquipTabItem> TakeEquip(int index);
  // Removes up to `count` from the specific `index`-th stack; drops empty row.
  int TakeStack(int index, int count);
  void ClearEquipInventory();

  // Routes currencies to the purse and non-currencies to the Etc tab; returns
  // how many fit (excess Etc items are dropped).
  int AddItem(const ItemPrototype& proto, int count);

  int RoomFor(const EquipPrototype& proto) const;
  int RoomFor(const ItemPrototype& proto) const;

  // Worn plus bagged copies; traces are excluded.
  int CountOwned(const EquipPrototype& proto) const;
  int64_t CountItem(const ItemPrototype& proto) const;
  int64_t CountItem(const std::string& name) const;
  bool SpendItem(const std::string& name, int64_t count);
  void AddMeso(int64_t amount);
  bool SpendMeso(int64_t amount);
  void AddHonor(int64_t amount);
  // Caps at kMaxVPoints; excess is lost.
  void AddVPoints(int64_t amount);
  bool SpendVPoints(int64_t amount);
  void AddSolErdaEnergy(int64_t amount);
  void AddSolErdaFragments(int64_t amount);
  bool SpendSolErda(int64_t energy, int64_t fragments);

  const HexaStats& hexa_stats() const {
    return character_.hexa_stats();
  }
  bool OpenHexaStatNode(HexaStat primary, HexaStat first, HexaStat second);
  bool EnhanceHexaStatNode(int index);
  bool ResetHexaStatNode(int index);
  bool ReselectHexaStatNode(int index, HexaStat primary, HexaStat first,
                            HexaStat second);
  // Unpaid bulk replace (--mode=bis); refuses invalid nodes or locked levels.
  bool SetHexaStats(const HexaStats& stats);

  bool consumables_unlocked() const {
    return character_.level() >= kConsumableUnlockLevel;
  }
  bool ConsumableOwned(ConsumableType type) const;
  bool ConsumableActive(ConsumableType type) const;
  // Active and level-unlocked; if two totems are active, only the faster one.
  bool ConsumableInEffect(ConsumableType type) const;
  // Refuses level-locked buffs; enabling a totem disables other totems.
  bool ToggleConsumable(ConsumableType type);
  bool BuyConsumable(ConsumableType type);
  // Charges up to balance (clamps at 0; buff still applies if short).
  int64_t ChargeConsumable(ConsumableType type, double procs);
  int64_t ChargeFarmingConsumables(double seconds);

  // Sells up to `count` from the `index`-th Etc stack; returns meso earned.
  int64_t SellStackable(int index, int count);
  // Newest sale first.
  const google::protobuf::RepeatedPtrField<BuyBackEntry>& buy_backs() const {
    return character_.buy_backs();
  }
  bool BuyBack(int index, int count,
               const std::map<std::string, EquipPrototype>& equips,
               const std::map<std::string, ItemPrototype>& items);

  // Removes the item and returns meso earned (0 for traces or unpriced items).
  int64_t SellEquip(int index);
  bool Buy(const EquipPrototype& proto, int count);
  bool BuyWithToken(const EquipPrototype& proto, const std::string& token_key,
                    const ItemPrototype& token, int count);
  bool OpenBox(const ItemPrototype& box, const EquipPrototype& pick);
  RollOutcome EnhanceExceptional(EquipSlot slot, int hammers,
                                 StatPreset preset = StatPreset::kFirst);
  RollOutcome EnhanceInventoryExceptional(int index, int hammers);
  // Polishes a Special Skill Ring; on success upgrades it, keeping stars and
  // potential.
  RollOutcome PolishRing(EquipSlot slot, const ItemPrototype& stone, int stones,
                         const std::map<std::string, EquipPrototype>& equips,
                         StatPreset preset = StatPreset::kFirst);
  RollOutcome PolishInventoryRing(
      int index, const ItemPrototype& stone, int stones,
      const std::map<std::string, EquipPrototype>& equips);
  // Trades one ring box for the ring granting `skill` at a rolled level, or
  // nullptr (spending nothing) on refusal.
  const EquipPrototype* OpenRingBox(
      const ItemPrototype& box, const std::string& skill,
      const std::map<std::string, EquipPrototype>& equips);
  bool OpenBox(const ItemPrototype& box, const std::string& item_key,
               const ItemPrototype& item);
  bool Buy(const ItemPrototype& proto, int count);
  // Equips bag item into `slot` (or SlotToFill); replaced item returns to bag.
  // A symbol always goes to the first preset, which the others inherit.
  bool Equip(int inventory_index, StatPreset preset = StatPreset::kFirst,
             std::optional<EquipSlot> slot = std::nullopt);
  // Slot where a copy is already worn, else first free slot in family, else
  // first slot in family; UNSPECIFIED if item names no slot.
  EquipSlot SlotToFill(const EquipPrototype& proto,
                       StatPreset preset = StatPreset::kFirst) const;
  // Refuses empty or inherited slots (a preset can only unequip its own items).
  bool Unequip(EquipSlot slot, StatPreset preset = StatPreset::kFirst);
  // Worn-item upgrades below act on the item `preset` resolves to, including
  // items inherited from the first preset.
  ScrollOutcome ScrollEquipped(EquipSlot slot, const Scroll& scroll,
                               StatPreset preset = StatPreset::kFirst);
  ScrollOutcome ScrollInventory(int index, const Scroll& scroll);
  // Charges StarForceCost before rolling; removes item on kStarForceDestroy.
  StarForceOutcome StarForceEquipped(EquipSlot slot,
                                     StatPreset preset = StatPreset::kFirst);
  StarForceOutcome StarForceInventory(int index);
  // Restores trace onto base item, consuming both; returns RecoveryStars().
  int RecoverTrace(int trace_index, int base_item_index);

  void SortEquipTab();
  void SortStackTab();

  // Never empty; defaults to kDefaultUsername.
  const std::string& username() const {
    return character_.name();
  }
  // Empty `name` is ignored.
  void SetUsername(const std::string& name);

  const Character& proto() const {
    return character_;
  }
  const InventoryInstance& inventory() const {
    return inventory_;
  }
  std::vector<const EquipTrace*> traces() const;
  const WornGear& equipped(StatPreset preset = StatPreset::kFirst) const {
    return resolved_[IndexOf(preset)];
  }
  // Only the items `preset` owns directly (excluding inherited slots).
  const std::map<EquipSlot, EquipInstance>& own_gear(StatPreset preset) const {
    return worn_[IndexOf(preset)];
  }
  // Own or inherited item, or nullptr if empty or blocked by a duplicate copy
  // worn in another slot of the same family.
  const EquipInstance* WornAt(StatPreset preset, EquipSlot slot) const;
  bool InheritsSlot(StatPreset preset, EquipSlot slot) const;
  const std::vector<StackableItem>& stackables() const {
    return etc_items_.items();
  }
  const CurrencyPurse& currencies() const {
    return currencies_;
  }
  int64_t meso() const {
    return character_.meso();
  }
  int sp(int stage) const {
    return character_.sp_by_stage().contains(stage)
               ? character_.sp_by_stage().at(stage)
               : 0;
  }
  int hyper_sp() const {
    return character_.hyper_sp();
  }

  // Account-mirrored fields; see GameState::MirrorAccount().
  bool autoswap_presets() const {
    return autoswap_presets_;
  }
  void set_autoswap_presets(bool on) {
    autoswap_presets_ = on;
  }
  void set_account_max_level(int level) {
    account_max_level_ = level;
  }
  int account_max_level() const {
    return std::max(account_max_level_, character_.level());
  }
  void set_noblesse_sp_earned(int sp) {
    noblesse_sp_earned_ = sp;
  }
  int noblesse_sp_earned() const {
    return noblesse_sp_earned_;
  }
  // Clamped at 0 if a removed boss lowers earned SP below spent SP.
  int noblesse_sp() const {
    return std::max(0, noblesse_sp_earned_ - character_.noblesse_sp_spent());
  }
  // Excludes this character; own level is folded in at read time.
  void set_link_tally(LinkTally tally) {
    link_tally_ = std::move(tally);
  }
  const LinkTally& link_tally() const {
    return link_tally_;
  }
  void set_legion(Legion legion) {
    legion_ = std::move(legion);
  }
  const Legion& legion() const {
    return legion_;
  }
  Legion& mutable_legion() {
    return legion_;
  }
  // Excludes this character; legion_summary() folds them in at current level.
  void set_legion_roster(std::vector<LegionMember> others) {
    legion_roster_ = std::move(others);
  }
  const std::vector<LegionMember>& legion_roster() const {
    return legion_roster_;
  }
  bool legion_unlocked() const {
    return account_max_level() >= kLegionLevel;
  }
  LegionSummary legion_summary() const;
  const FamiliarBook& familiars() const {
    return character_.familiars();
  }
  void set_familiars(const FamiliarBook& book) {
    *character_.mutable_familiars() = book;
  }
  // Banks 1 EXP per kill up to kFamiliarExpCap; returns amount banked.
  int64_t AddFamiliarExp(int64_t kills);
  bool LevelUpFamiliar(const std::string& name);
  bool CubeFamiliar(const std::string& name);
  const google::protobuf::RepeatedPtrField<std::string>& summoned_familiars(
      StatPreset slot = StatPreset::kFirst) const;
  // Swaps rows if `name` is already summoned in another row of `slot`.
  bool SwitchFamiliar(StatPreset slot, int row, const std::string& name);
  bool RenameFamiliar(const std::string& name, const std::string& nickname);
  FamiliarTotals familiar_totals(Activity activity) const;
  // Checks kDropPreset's summoned familiars.
  bool familiars_boost_boss_drops() const;
  // Equipped link skills for `slot` (excludes character's own free link skill).
  const google::protobuf::RepeatedPtrField<std::string>& link_skills(
      StatPreset slot = StatPreset::kFirst) const;
  bool HoldsLinkSkill(const Skill& skill,
                      Activity activity = Activity::kFarming) const;
  int LinkSkillLevel(const Skill& skill,
                     Activity activity = Activity::kFarming) const;
  // Level `skill` would grant if equipped (own line is >= 1 from level 1).
  int LinkSkillLevelOffered(const Skill& skill) const;
  int EquipmentSkillLevel(const Skill& skill, StatPreset gear) const;
  // Equipment skills show the better of farming and bossing gear.
  int ListedSkillLevel(const Skill& skill) const {
    if (!skill.granted_by_equip()) {
      return skill_level(skill);
    }
    return std::max(skill_level(skill, Activity::kFarming),
                    skill_level(skill, Activity::kBossing));
  }
  bool EquipLinkSkill(const std::string& name, StatPreset slot);
  bool UnequipLinkSkill(const std::string& name, StatPreset slot);
  // Fills presets up to kMaxEquippedLinkSkills and drops unknown names.
  int ReconcileLinkSkills(const std::map<std::string, Skill>& skills);
  StatPreset SlotInUse(PresetKind kind) const;
  void SetSlotInUse(PresetKind kind, StatPreset slot);
  // Swaps two preset slots and moves the in-use marker with them.
  void SwapPresets(PresetKind kind, StatPreset a, StatPreset b);
  StatPreset SlotFor(PresetKind kind, Activity activity) const;
  int hyper_stat_points() const;
  int hyper_stat_points_left(StatPreset preset = StatPreset::kFirst) const;
  int hyper_stat_level(HyperStatField field,
                       StatPreset preset = StatPreset::kFirst) const;
  double hyper_stat_bonus(HyperStatField field,
                          StatPreset preset = StatPreset::kFirst) const;
  int max_hyper_stat_level() const;

  int64_t honor() const {
    return character_.honor();
  }
  int64_t v_points() const {
    return character_.v_points();
  }
  int64_t sol_erda_energy() const {
    return character_.sol_erda_energy();
  }
  int64_t sol_erda_fragments() const {
    return character_.sol_erda_fragments();
  }
  bool v_matrix_unlocked() const {
    return character_.job_stage() >= kFifthJobStage;
  }
  bool inner_ability_unlocked() const {
    return character_.level() >= kInnerAbilityUnlockLevel;
  }
  const AbilityPreset& ability(StatPreset preset = StatPreset::kFirst) const {
    return PresetOf(character_.inner_ability(), preset);
  }
  int64_t ability_reset_cost(StatPreset preset = StatPreset::kFirst) const;
  bool LockAbilityLine(int index, bool locked,
                       StatPreset preset = StatPreset::kFirst);
  bool ResetAbility(StatPreset preset = StatPreset::kFirst);
  // Unpaid direct set for seeded characters.
  void SetAbility(const AbilityPreset& lines,
                  StatPreset preset = StatPreset::kFirst);

  // Currency/SP available to buy `skill` (V Points for V nodes, clamped to
  // INT_MAX; use VNodeCostFor for level costs).
  int SpFor(const Skill& skill) const {
    if (skill.v_node() != V_NODE_KIND_UNSPECIFIED) {
      return static_cast<int>(std::min<int64_t>(v_points(), INT_MAX));
    }
    if (skill.guild() == GUILD_SKILL_NOBLESSE) {
      return noblesse_sp();
    }
    return skill.hyper() ? hyper_sp() : sp(StageForAdvancement(BookOf(skill)));
  }
  int VNodeCostFor(const Skill& skill, int amount) const;
  int LevelsAffordable(const Skill& skill) const;
  HexaPrice HexaNodePriceFor(const Skill& skill, int amount) const;
  int skill_level(const Skill& skill,
                  Activity activity = Activity::kFarming) const {
    if (skill.account_levels_per_level() > 0) {
      return DerivedSkillLevel(skill);
    }
    if (skill.character_levels_size() > 0) {
      return CharacterLevelSkillLevel(skill);
    }
    if (skill.familiar_levels()) {
      return std::min(skill.max_level(),
                      FamiliarSkillLevel(TotalFamiliarLevels(familiars())));
    }
    if (skill.guild() == GUILD_SKILL_PASSIVE) {
      return account_max_level() >= kGuildSkillsLevel ? skill.max_level() : 0;
    }
    if (skill.link_line() != JOB_UNSPECIFIED) {
      return LinkSkillLevel(skill, activity);
    }
    if (skill.granted_by_equip()) {
      return EquipmentSkillLevel(skill, SlotFor(PresetKind::kEquip, activity));
    }
    if (skill.line_held()) {
      return LineSkillLevel(skill);
    }
    const std::string& key = !skill.hexa_core().empty() ? skill.hexa_core()
                             : skill.replaces_skill_name().empty()
                                 ? skill.name()
                                 : skill.replaces_skill_name();
    auto it = character_.skill_levels().find(key);
    return it == character_.skill_levels().end() ? 0 : it->second;
  }
  bool SkillToggledOn(const std::string& name) const;
  bool ToggleSkill(const Skill& skill);
  bool HasAdvancement(JobAdvancement advancement) const;
  JobAdvancement BookHeldFor(const Skill& skill) const;
  bool HasBookFor(const Skill& skill) const {
    return BookHeldFor(skill) != JOB_ADVANCEMENT_UNSPECIFIED;
  }
  bool MeetsSkillRequirement(const Skill& skill) const;
  // Prefer over HasAdvancement (handles common V nodes, link skills, and
  // cross-branch name collisions).
  bool HoldsSkillFrom(const Skill& skill,
                      Activity activity = Activity::kFarming) const;
  bool ReachesVNode(const Skill& skill) const;
  bool ReachesHexaNode(const Skill& skill) const;

  // Writes live containers back into a full Character proto for saving.
  Character ToProto() const;
  // Rebuilds live containers from `saved`, dropping items missing from the
  // name-indexed catalogs and bypassing equip requirements so worn items stay
  // worn.
  void RestoreFrom(
      const Character& saved,
      const std::map<std::string, const EquipPrototype*>& equips_by_name,
      const std::map<std::string, const ItemPrototype*>& items_by_name);

  // Load-time reconciliation; each returns total points adjusted.
  int ReconcileAp();
  int ReconcileSkills(const std::map<std::string, Skill>& skills);
  // Call after ReconcileSkills.
  int ReconcileSp(const std::map<std::string, Skill>& skills);
  int ReconcileHyperStats();

  const EquipStats& equip_stats(StatPreset preset = StatPreset::kFirst) const {
    return equip_stats_[IndexOf(preset)];
  }
  // Kept separate from equip_stats() so %stat skips final symbol stats.
  const EquipStats& symbol_stats(StatPreset preset = StatPreset::kFirst) const {
    return symbol_stats_[IndexOf(preset)];
  }
  const PotentialTotals& potential_totals(
      StatPreset preset = StatPreset::kFirst) const {
    return potential_totals_[IndexOf(preset)];
  }
  // Free cube roll; BuyCube/CubeEquipped charge meso.
  bool CubeWorn(EquipSlot slot, CubeType cube,
                StatPreset preset = StatPreset::kFirst);
  // Cubes up to `want` rank (at most `rolls`), recomputing once at the end.
  bool CubeWornUpTo(EquipSlot slot, CubeType cube, PotentialRank want,
                    int rolls, StatPreset preset = StatPreset::kFirst);
  // Charges and rolls without applying; caller passes result to TakePotential.
  std::optional<Potential> BuyCube(EquipSlot slot, CubeType cube,
                                   StatPreset preset = StatPreset::kFirst);
  bool TakePotential(EquipSlot slot, PotentialTrack track,
                     const Potential& potential,
                     StatPreset preset = StatPreset::kFirst);
  bool CubeEquipped(EquipSlot slot, CubeType cube,
                    StatPreset preset = StatPreset::kFirst);
  bool CubeInventory(int index, CubeType cube);
  std::optional<Potential> BuyCubeFrom(EquipSlot slot, CubeType cube,
                                       const Potential& from,
                                       StatPreset preset = StatPreset::kFirst);
  std::optional<Potential> BuyInventoryCubeFrom(int index, CubeType cube,
                                                const Potential& from);
  bool TakeInventoryPotential(int index, PotentialTrack track,
                              const Potential& potential);
  // Charges and rolls a flame distinct from `from` without applying.
  std::optional<FlameLines> BuyFlame(EquipSlot slot, FlameType flame,
                                     const FlameLines& from,
                                     StatPreset preset = StatPreset::kFirst);
  std::optional<FlameLines> BuyInventoryFlame(int index, FlameType flame,
                                              const FlameLines& from);
  bool TakeFlame(EquipSlot slot, const FlameLines& lines,
                 StatPreset preset = StatPreset::kFirst);
  bool TakeInventoryFlame(int index, const FlameLines& lines);
  // Unpaid soul set for seeded characters.
  bool TakeSoul(EquipSlot slot, const Soul& soul,
                StatPreset preset = StatPreset::kFirst);
  bool ApplySoul(EquipSlot slot, const ItemPrototype& shard,
                 StatPreset preset = StatPreset::kFirst);
  bool ApplyInventorySoul(int index, const ItemPrototype& shard);
  int SpareSymbols(EquipSlot slot) const;
  std::vector<int> SpareSymbolWorths(EquipSlot slot) const;
  // Absorbs up to `count` spare symbols up to SymbolExpRoom (excess EXP on the
  // last spare is lost); returns spares consumed.
  int CombineSymbols(EquipSlot slot, int count,
                     StatPreset preset = StatPreset::kFirst);
  bool LevelUpSymbol(EquipSlot slot, StatPreset preset = StatPreset::kFirst);
  // Symbols + Hyper Stat only; call OwnedArcaneForce for skills too.
  int base_arcane_force(Activity activity = Activity::kFarming) const;
  int sacred_power(Activity activity = Activity::kFarming) const;
  // Throwing stars count only when a claw is worn.
  bool AttackCounts(const EquipPrototype& proto,
                    StatPreset preset = StatPreset::kFirst) const;
  EquipType weapon_type(StatPreset preset = StatPreset::kFirst) const;
  bool has_secondary(StatPreset preset = StatPreset::kFirst) const;

  void UseEquipSets(std::map<std::string, EquipSet> sets);
  void UseEquipSets(
      std::shared_ptr<const std::map<std::string, EquipSet>> sets);
  // Cumulative earned tiers across all worn sets.
  const std::vector<SkillEffect>& set_bonuses(
      StatPreset preset = StatPreset::kFirst) const {
    return set_bonuses_[IndexOf(preset)];
  }
  const std::map<std::string, EquipSet>& equip_sets() const;
  bool IsWearing(const std::string& item_name,
                 StatPreset preset = StatPreset::kFirst) const;
  std::string WornOfFamily(const std::string& family,
                           StatPreset preset = StatPreset::kFirst) const;
  int PiecesWornOf(const EquipSet& set,
                   StatPreset preset = StatPreset::kFirst) const;
  // Probes returning a modified copy without mutating `this` or the bag.
  CharacterInstance Wearing(const EquipTabItem& item, StatPreset preset,
                            std::optional<EquipSlot> slot = std::nullopt) const;
  CharacterInstance WithFamiliars(const FamiliarBook& book) const;
  CharacterInstance Without(absl::Span<const EquipSlot> slots,
                            StatPreset preset) const;
  // Copy with resolved_ pointers rebound to its own worn_ maps.
  CharacterInstance Snapshot() const;
  // Restores live state in-memory without proto round-trip or save migrations,
  // keeping this character's RNG reference intact.
  void Restore(const CharacterInstance& saved);
  using PresetGear =
      std::array<std::map<EquipSlot, EquipInstance>, kNumStatPresets>;
  // Swaps worn gear in place without checks; pair with ScopedGear.
  void SwapWornGear(PresetGear& gear);

 private:
  CharacterInstance(const CharacterInstance&) = default;
  CharacterInstance& operator=(const CharacterInstance&) = default;

  bool LearnVNode(const Skill& skill, int amount);
  bool LearnHexaNode(const Skill& skill, int amount);
  bool autoswap_presets_ = false;
  int account_max_level_ = 0;
  int noblesse_sp_earned_ = 0;
  LinkTally link_tally_;
  Legion legion_;
  std::vector<LegionMember> legion_roster_;

  int DerivedSkillLevel(const Skill& skill) const {
    return std::min(SkillMaxLevel(skill),
                    account_max_level() / skill.account_levels_per_level());
  }
  int LineSkillLevel(const Skill& skill) const;
  int CharacterLevelSkillLevel(const Skill& skill) const;
  std::string WornOfMember(const EquipSetMember& member,
                           StatPreset preset) const;

  void EnsureUsername();
  void EnsureInnerAbility();
  bool PayForStarForce(const EquipInstance& item);
  bool PayForCube(const EquipInstance& item, CubeType cube);
  // The preset an item equipped while `preset` shows lands in: symbols are
  // shared, since the Symbols tab has no presets.
  static StatPreset PresetToFill(const EquipPrototype& proto,
                                 StatPreset preset);
  // Moves symbols older versions equipped in a later preset to the first. The
  // lesser of two for one area goes to the bag.
  void ShareSymbols();
  // Caller recomputes totals on success.
  bool SpendOnSoul(EquipInstance* item, const ItemPrototype& shard);
  RollOutcome EnhanceFound(EquipInstance* item, int hammers);
  RollOutcome PolishFound(EquipInstance* ring, const ItemPrototype& stone,
                          int stones,
                          const std::map<std::string, EquipPrototype>& equips);
  std::optional<FlameLines> BuyFlameRoll(const EquipInstance* item,
                                         FlameType flame,
                                         const FlameLines& from);
  std::optional<Potential> BuyRoll(const EquipInstance* item, CubeType cube,
                                   const Potential& from);
  void RecordSale(BuyBackEntry entry);
  bool BuyBackEquip(int index, const BuyBackEntry& entry,
                    const std::map<std::string, EquipPrototype>& equips);
  bool BuyBackStack(int index, const BuyBackEntry& entry, int count,
                    const std::map<std::string, ItemPrototype>& items);

  int ReconcileHyperPreset(StatPreset preset);
  // Rebuilds resolved_ pointers from worn_ without recomputing totals.
  void RebindResolved();
  // Full rebuild including resolved_ and set_bonuses_.
  void RecomputeEquipStats();
  // Rebuilds stat totals when worn item set is unchanged (skips set_bonuses_).
  void RecomputeWornTotals();
  void RecomputeTotals(StatPreset preset);
  // Rebuilds only potential_totals_.
  void RecomputePotentials();
  void RecomputePotentialTotals(StatPreset preset);
  EquipInstance* WornIn(StatPreset preset, EquipSlot slot);
  std::optional<EquipInstance> TakeWorn(StatPreset preset, EquipSlot slot);
  void RecomputeSetBonuses(StatPreset preset);
  std::mt19937* rng_;
  Character character_;
  InventoryInstance inventory_;
  std::array<std::map<EquipSlot, EquipInstance>, kNumStatPresets> worn_;
  std::array<WornGear, kNumStatPresets> resolved_;
  StackTab etc_items_;
  CurrencyPurse currencies_;
  std::array<EquipStats, kNumStatPresets> equip_stats_;
  std::array<EquipStats, kNumStatPresets> symbol_stats_;
  std::array<PotentialTotals, kNumStatPresets> potential_totals_;
  std::array<int, kNumStatPresets> arcane_force_ = {};
  std::array<int, kNumStatPresets> sacred_power_ = {};
  // Fractional meso (< 1) accumulated by per-second consumables; not saved.
  double consumable_debt_ = 0.0;
  std::shared_ptr<const std::map<std::string, EquipSet>> equip_sets_;
  std::array<std::vector<SkillEffect>, kNumStatPresets> set_bonuses_;
};

// Temporarily replaces `character`'s worn gear across all presets.
class ScopedGear {
 public:
  ScopedGear(CharacterInstance& character,
             std::map<EquipSlot, EquipInstance> gear)
      : character_(character) {
    held_[0] = std::move(gear);
    character_.SwapWornGear(held_);
  }
  ~ScopedGear() {
    character_.SwapWornGear(held_);
  }
  ScopedGear(const ScopedGear&) = delete;
  ScopedGear& operator=(const ScopedGear&) = delete;

 private:
  CharacterInstance& character_;
  CharacterInstance::PresetGear held_;
};

}  // namespace ms

#endif  // MS_CHARACTER_H_
