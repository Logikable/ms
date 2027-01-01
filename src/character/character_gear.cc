#include <algorithm>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include "absl/algorithm/container.h"
#include "absl/types/span.h"
#include "src/character/character.h"
#include "src/character/force/symbol.h"
#include "src/character/job_branch.h"
#include "src/item/equip_instance.h"
#include "src/item/equip_stats.h"
#include "src/item/inventory.h"
#include "src/item/item.h"
#include "src/item/projectile.h"
#include "src/item/ring_box.h"
#include "src/item/upgrade/exceptional.h"
#include "src/item/upgrade/flame.h"
#include "src/item/upgrade/soul.h"
#include "src/item/upgrade/star_force_cost.h"
#include "src/protos/character.pb.h"
#include "src/protos/equip.pb.h"
#include "src/protos/item.pb.h"
#include "src/protos/scroll.pb.h"

namespace ms {
namespace {

// One-handed axes are the Demons' alone, and the only weapon they hold. GMS
// shares them with Hero; keeping them apart is the user's call.
bool CanHoldWeapon(Job job, const EquipPrototype& proto) {
  if (proto.equip_slot() != EQUIP_SLOT_PRIMARY_WEAPON) {
    return true;
  }
  return (proto.equip_type() == EQUIP_TYPE_ONE_HANDED_AXE) ==
         (OriginOf(job) == JobOrigin::kDemon);
}

EquipJobCategory JobToCategory(Job job) {
  switch (BranchOf(job)) {
    case JobBranch::kBeginner:
      return EQUIP_JOB_CATEGORY_BEGINNER;
    case JobBranch::kWarrior:
      return EQUIP_JOB_CATEGORY_WARRIOR;
    case JobBranch::kMagician:
      return EQUIP_JOB_CATEGORY_MAGICIAN;
    case JobBranch::kArcher:
      return EQUIP_JOB_CATEGORY_BOWMAN;
    case JobBranch::kRogue:
      return EQUIP_JOB_CATEGORY_THIEF;
    case JobBranch::kNone:
      return EQUIP_JOB_CATEGORY_UNSPECIFIED;
  }
  return EQUIP_JOB_CATEGORY_UNSPECIFIED;
}

}  // namespace

EquipType CharacterInstance::weapon_type(StatPreset preset) const {
  const EquipInstance* weapon = WornAt(preset, EQUIP_SLOT_PRIMARY_WEAPON);
  return weapon != nullptr ? weapon->prototype().equip_type()
                           : EQUIP_TYPE_UNSPECIFIED;
}

bool CharacterInstance::has_secondary(StatPreset preset) const {
  return WornAt(preset, EQUIP_SLOT_SECONDARY) != nullptr;
}

bool CharacterInstance::AttackCounts(const EquipPrototype& proto,
                                     StatPreset preset) const {
  EquipType drawn_by = WeaponDrawing(proto.equip_type());
  if (drawn_by == EQUIP_TYPE_UNSPECIFIED) {
    return true;  // not ammunition, so it always counts
  }
  return weapon_type(preset) == drawn_by;
}

namespace {

const std::map<std::string, EquipSet>& EmptyEquipSets() {
  static const std::map<std::string, EquipSet> kEmpty;
  return kEmpty;
}

}  // namespace

void CharacterInstance::UseEquipSets(std::map<std::string, EquipSet> sets) {
  UseEquipSets(
      std::make_shared<const std::map<std::string, EquipSet>>(std::move(sets)));
}

void CharacterInstance::UseEquipSets(
    std::shared_ptr<const std::map<std::string, EquipSet>> sets) {
  equip_sets_ = std::move(sets);
  for (int i = 0; i < kNumStatPresets; ++i) {
    RecomputeSetBonuses(StatPresetAt(i));
  }
}

const std::map<std::string, EquipSet>& CharacterInstance::equip_sets() const {
  return equip_sets_ != nullptr ? *equip_sets_ : EmptyEquipSets();
}

bool CharacterInstance::IsWearing(const std::string& item_name,
                                  StatPreset preset) const {
  // Matched by display name, as a save names items: the character holds
  // prototypes, not the catalog keys they were loaded under.
  for (const std::pair<const EquipSlot, const EquipInstance*>& kv :
       equipped(preset)) {
    if (kv.second->prototype().name() == item_name) {
      return true;
    }
  }
  return false;
}

std::string CharacterInstance::WornOfFamily(const std::string& family,
                                            StatPreset preset) const {
  if (family.empty()) {
    return "";  // an ordinary item has no family, and "" would match every one
  }
  for (const std::pair<const EquipSlot, const EquipInstance*>& kv :
       equipped(preset)) {
    if (kv.second->prototype().set_family() == family) {
      return kv.second->prototype().name();
    }
  }
  return "";
}

std::string CharacterInstance::WornOfMember(const EquipSetMember& member,
                                            StatPreset preset) const {
  // A member lists the items that fill its slot, a family of items, or both.
  // One slot counts once however many of them are worn, so the first match
  // decides.
  for (const std::string& name : member.items().name()) {
    if (IsWearing(name, preset)) {
      return name;
    }
  }
  return member.has_family() ? WornOfFamily(member.family(), preset) : "";
}

int CharacterInstance::PiecesWornOf(const EquipSet& set,
                                    StatPreset preset) const {
  int worn = 0;
  bool lucky_counted = false;
  for (const EquipSetMember& member : set.members()) {
    const std::string name = WornOfMember(member, preset);
    if (name.empty()) {
      continue;
    }
    ++worn;
    for (const std::pair<const EquipSlot, const EquipInstance*>& kv :
         equipped(preset)) {
      if (kv.second->prototype().name() == name &&
          kv.second->prototype().lucky_item()) {
        lucky_counted = true;
      }
    }
  }
  // GMS's Lucky Item rule: three pieces of a set, and a Lucky Item worn
  // elsewhere fills one more of its gaps.
  const int size =
      set.complete_pieces() > 0 ? set.complete_pieces() : set.members_size();
  if (worn >= 3 && worn < size && !lucky_counted &&
      absl::c_any_of(
          equipped(preset),
          [](const std::pair<const EquipSlot, const EquipInstance*>& kv) {
            return kv.second->prototype().lucky_item();
          })) {
    ++worn;
  }
  return worn;
}

void CharacterInstance::RecomputeSetBonuses(StatPreset preset) {
  std::vector<SkillEffect>& bonuses = set_bonuses_[IndexOf(preset)];
  bonuses.clear();
  for (const std::pair<const std::string, EquipSet>& entry : equip_sets()) {
    const EquipSet& set = entry.second;
    int worn = PiecesWornOf(set, preset);
    for (const EquipSetTier& tier : set.tiers()) {
      if (worn >= tier.pieces()) {
        bonuses.push_back(tier.effect());
      }
    }
  }
}

const EquipInstance* CharacterInstance::WornAt(StatPreset preset,
                                               EquipSlot slot) const {
  const WornGear& gear = resolved_[IndexOf(preset)];
  WornGear::const_iterator it = gear.find(slot);
  return it == gear.end() ? nullptr : it->second;
}

EquipInstance* CharacterInstance::WornIn(StatPreset preset, EquipSlot slot) {
  std::map<EquipSlot, EquipInstance>& own = worn_[IndexOf(preset)];
  std::map<EquipSlot, EquipInstance>::iterator it = own.find(slot);
  if (it != own.end()) {
    return &it->second;
  }
  if (preset == StatPreset::kFirst) {
    return nullptr;  // the first preset inherits from nothing
  }
  std::map<EquipSlot, EquipInstance>& base = worn_[IndexOf(StatPreset::kFirst)];
  it = base.find(slot);
  return it == base.end() ? nullptr : &it->second;
}

bool CharacterInstance::InheritsSlot(StatPreset preset, EquipSlot slot) const {
  return preset != StatPreset::kFirst &&
         worn_[IndexOf(preset)].count(slot) == 0 &&
         WornAt(preset, slot) != nullptr;
}

std::optional<EquipInstance> CharacterInstance::TakeWorn(StatPreset preset,
                                                         EquipSlot slot) {
  std::map<EquipSlot, EquipInstance>& own = worn_[IndexOf(preset)];
  std::map<EquipSlot, EquipInstance>::iterator it = own.find(slot);
  if (it == own.end()) {
    return std::nullopt;  // inherited or empty
  }
  EquipInstance taken = std::move(it->second);
  own.erase(it);
  return taken;
}

// One preset's worn totals. An attack that doesn't count is dropped here, where
// equipment becomes stats, so the damage formula, combat power and the stat
// panel always agree.
void CharacterInstance::RecomputePotentialTotals(StatPreset preset) {
  const int index = IndexOf(preset);
  PotentialTotals& totals = potential_totals_[index];
  totals = PotentialTotals();
  for (const std::pair<const EquipSlot, const EquipInstance*>& kv :
       resolved_[index]) {
    const EquipInstance& item = *kv.second;
    AddPotential(item.potential(), item.prototype().required_level(), totals);
    AddPotential(item.bonus_potential(), item.prototype().required_level(),
                 totals);
    AddSoul(item.equip_state().soul(), totals);
    // A flame's percent lines scale what a potential's do, so they join its
    // totals. Its flat lines are in item.stats().
    const FlamePercents flame =
        FlamePercentsOf(item.equip_state().flame(), item.prototype());
    for (double* pct :
         {&totals.str_pct, &totals.dex_pct, &totals.int_pct, &totals.luk_pct}) {
      *pct += flame.all_stat / 100.0;
    }
    totals.damage_pct += flame.damage / 100.0;
  }
}

void CharacterInstance::RecomputeTotals(StatPreset preset) {
  const int index = IndexOf(preset);
  std::vector<EquipStats> list;
  std::vector<EquipStats> symbols;
  arcane_force_[index] = 0;
  sacred_power_[index] = 0;
  RecomputePotentialTotals(preset);
  for (const std::pair<const EquipSlot, const EquipInstance*>& kv :
       resolved_[index]) {
    const EquipInstance& item = *kv.second;
    // A symbol's stats aren't on its prototype: it grants its level in the
    // wearer's primary stat. Its force is added in the same pass.
    if (IsSymbol(item.prototype())) {
      int level = SymbolLevel(item.equip_state());
      int force = SymbolForce(item.prototype(), level);
      if (IsSacredSymbol(item.prototype())) {
        sacred_power_[index] += force;
      } else {
        arcane_force_[index] += force;
      }
      EquipStats granted = SymbolStatsFor(
          item.prototype(), PrimaryStatField(character_.job()), level);
      symbols.push_back(granted);
      list.push_back(std::move(granted));
      continue;
    }
    EquipStats stats = item.stats();
    if (!AttackCounts(item.prototype(), preset)) {
      stats.set_attack(0);
    }
    list.push_back(std::move(stats));
  }
  equip_stats_[index] = SumEquipStats(absl::MakeSpan(list));
  symbol_stats_[index] = SumEquipStats(absl::MakeSpan(symbols));
}

namespace {

// Whether `own` has the same item as `inherited` in another slot of `slot`'s
// family. If so, the preset leaves the inherited slot empty: no preset may show
// the same ring twice, and the preset keeps its own copy.
bool OwnCopyElsewhere(const std::map<EquipSlot, EquipInstance>& own,
                      EquipSlot slot, const EquipInstance& inherited) {
  if (FamilyTakesCopies(slot)) {
    return false;
  }
  for (EquipSlot other : SlotFamily(slot)) {
    if (other == slot) {
      continue;
    }
    std::map<EquipSlot, EquipInstance>::const_iterator it = own.find(other);
    if (it != own.end() &&
        CountsAsCopy(it->second.prototype(), inherited.prototype())) {
      return true;
    }
  }
  return false;
}

}  // namespace

void CharacterInstance::ShareSymbols() {
  std::map<EquipSlot, EquipInstance>& base = worn_[IndexOf(StatPreset::kFirst)];
  for (int i = 0; i < kNumStatPresets; ++i) {
    if (i == IndexOf(StatPreset::kFirst)) {
      continue;
    }
    std::map<EquipSlot, EquipInstance>& own = worn_[i];
    for (std::map<EquipSlot, EquipInstance>::iterator it = own.begin();
         it != own.end();) {
      if (!IsSymbol(it->second.prototype())) {
        ++it;
        continue;
      }
      EquipInstance symbol = std::move(it->second);
      const EquipSlot slot = it->first;
      it = own.erase(it);
      std::map<EquipSlot, EquipInstance>::iterator shared = base.find(slot);
      if (shared == base.end()) {
        base.emplace(slot, std::move(symbol));
        continue;
      }
      if (SymbolWorth(symbol.prototype(), symbol.equip_state()) >
          SymbolWorth(shared->second.prototype(),
                      shared->second.equip_state())) {
        std::swap(shared->second, symbol);
      }
      inventory_.add(std::make_unique<EquipInstance>(std::move(symbol)));
    }
  }
}

void CharacterInstance::RebindResolved() {
  const std::map<EquipSlot, EquipInstance>& base =
      worn_[IndexOf(StatPreset::kFirst)];
  for (int i = 0; i < kNumStatPresets; ++i) {
    WornGear& gear = resolved_[i];
    gear.clear();
    for (const std::pair<const EquipSlot, EquipInstance>& kv : base) {
      if (i != IndexOf(StatPreset::kFirst) &&
          OwnCopyElsewhere(worn_[i], kv.first, kv.second)) {
        continue;
      }
      gear[kv.first] = &kv.second;
    }
    for (const std::pair<const EquipSlot, EquipInstance>& kv : worn_[i]) {
      gear[kv.first] = &kv.second;
    }
  }
}

void CharacterInstance::RecomputeEquipStats() {
  RebindResolved();
  for (int i = 0; i < kNumStatPresets; ++i) {
    RecomputeTotals(StatPresetAt(i));
    RecomputeSetBonuses(StatPresetAt(i));
  }
}

void CharacterInstance::RecomputePotentials() {
  for (int i = 0; i < kNumStatPresets; ++i) {
    RecomputePotentialTotals(StatPresetAt(i));
  }
}

void CharacterInstance::RecomputeWornTotals() {
  for (int i = 0; i < kNumStatPresets; ++i) {
    RecomputeTotals(StatPresetAt(i));
  }
}

int CharacterInstance::SpareSymbols(EquipSlot slot) const {
  return static_cast<int>(SpareSymbolWorths(slot).size());
}

std::vector<int> CharacterInstance::SpareSymbolWorths(EquipSlot slot) const {
  std::vector<int> worths;
  // Backwards, which is the order CombineSymbols uses them in.
  for (int i = inventory_.size() - 1; i >= 0; --i) {
    const EquipInstance* spare = inventory_.equip_instance(i);
    if (spare != nullptr && IsSymbol(spare->prototype()) &&
        spare->prototype().equip_slot() == slot) {
      worths.push_back(SymbolWorth(spare->prototype(), spare->equip_state()));
    }
  }
  return worths;
}

int CharacterInstance::CombineSymbols(EquipSlot slot, int count,
                                      StatPreset preset) {
  EquipInstance* symbol = WornIn(preset, slot);
  if (count <= 0 || symbol == nullptr || !IsSymbol(symbol->prototype())) {
    return 0;
  }
  ms::Equip state = symbol->equip_state();
  const int room = SymbolExpRoom(symbol->prototype(), SymbolLevel(state));
  int taken = 0;
  // Backwards, so removing one doesn't shift the ones not yet checked.
  for (int i = inventory_.size() - 1;
       i >= 0 && taken < count && state.symbol_exp() < room; --i) {
    const EquipInstance* spare = inventory_.equip_instance(i);
    if (spare == nullptr || !IsSymbol(spare->prototype()) ||
        spare->prototype().equip_slot() != slot) {
      continue;
    }
    // A consumed symbol's EXP is added, not lost: its levels are converted back
    // into EXP, and every duplicate absorbed into them counts.
    state.set_symbol_exp(state.symbol_exp() +
                         SymbolWorth(spare->prototype(), spare->equip_state()));
    inventory_.remove_equip(i);
    ++taken;
  }
  state.set_symbol_exp(std::min(state.symbol_exp(), room));
  if (taken > 0) {
    *symbol = EquipInstance(symbol->prototype(), state);
  }
  return taken;
}

bool CharacterInstance::CubeWorn(EquipSlot slot, CubeType cube,
                                 StatPreset preset) {
  EquipInstance* item = WornIn(preset, slot);
  if (item == nullptr || !item->Cube(cube, *rng_)) {
    return false;
  }
  // The lines are worn stats, so the totals have changed.
  RecomputePotentials();
  return true;
}

bool CharacterInstance::CubeWornUpTo(EquipSlot slot, CubeType cube,
                                     PotentialRank want, int rolls,
                                     StatPreset preset) {
  EquipInstance* item = WornIn(preset, slot);
  if (item == nullptr) {
    return false;
  }
  const PotentialTrack track = CubeOf(cube).track;
  auto rank = [&] { return PotentialOf(item->equip_state(), track).rank(); };
  for (int roll = 0; roll < rolls && rank() < want; ++roll) {
    if (!item->Cube(cube, *rng_)) {
      break;
    }
  }
  RecomputePotentials();
  return rank() >= want;
}

// Pays for a cube, or returns false and spends nothing. It also checks the
// item, so a cube that can't be used isn't charged.
bool CharacterInstance::PayForCube(const EquipInstance& item, CubeType cube) {
  const int64_t cost = CubeOf(cube).cost;
  if (!item.CanCube() || cost > character_.meso()) {
    return false;
  }
  character_.set_meso(character_.meso() - cost);
  return true;
}

bool CharacterInstance::CubeEquipped(EquipSlot slot, CubeType cube,
                                     StatPreset preset) {
  EquipInstance* item = WornIn(preset, slot);
  if (item == nullptr || !PayForCube(*item, cube)) {
    return false;
  }
  return CubeWorn(slot, cube, preset);
}

bool CharacterInstance::CubeInventory(int index, CubeType cube) {
  EquipInstance* item = inventory_.equip_instance(index);
  return item != nullptr && PayForCube(*item, cube) && item->Cube(cube, *rng_);
}

std::optional<Potential> CharacterInstance::BuyRoll(const EquipInstance* item,
                                                    CubeType cube,
                                                    const Potential& from) {
  if (item == nullptr || !PayForCube(*item, cube)) {
    return std::nullopt;
  }
  return CubePotential(from, cube,
                       PotentialGroupOf(item->prototype().equip_slot()), *rng_);
}

std::optional<Potential> CharacterInstance::BuyCube(EquipSlot slot,
                                                    CubeType cube,
                                                    StatPreset preset) {
  const EquipInstance* item = WornAt(preset, slot);
  if (item == nullptr) {
    return std::nullopt;
  }
  return BuyRoll(item, cube,
                 PotentialOf(item->equip_state(), CubeOf(cube).track));
}

std::optional<Potential> CharacterInstance::BuyCubeFrom(EquipSlot slot,
                                                        CubeType cube,
                                                        const Potential& from,
                                                        StatPreset preset) {
  return BuyRoll(WornAt(preset, slot), cube, from);
}

std::optional<Potential> CharacterInstance::BuyInventoryCubeFrom(
    int index, CubeType cube, const Potential& from) {
  return BuyRoll(inventory_.equip_instance(index), cube, from);
}

bool CharacterInstance::TakeInventoryPotential(int index, PotentialTrack track,
                                               const Potential& potential) {
  EquipInstance* item = inventory_.equip_instance(index);
  if (item == nullptr) {
    return false;
  }
  item->SetPotential(track, potential);
  return true;
}

bool CharacterInstance::TakePotential(EquipSlot slot, PotentialTrack track,
                                      const Potential& potential,
                                      StatPreset preset) {
  EquipInstance* item = WornIn(preset, slot);
  if (item == nullptr) {
    return false;
  }
  item->SetPotential(track, potential);
  // The lines are worn stats, so the totals have changed.
  RecomputePotentials();
  return true;
}

std::optional<FlameLines> CharacterInstance::BuyFlameRoll(
    const EquipInstance* item, FlameType flame, const FlameLines& from) {
  const int64_t cost = FlameOf(flame).cost;
  if (item == nullptr || !item->CanFlame() || cost > character_.meso()) {
    return std::nullopt;
  }
  character_.set_meso(character_.meso() - cost);
  return RollFlame(flame, item->prototype(), from, *rng_);
}

std::optional<FlameLines> CharacterInstance::BuyFlame(EquipSlot slot,
                                                      FlameType flame,
                                                      const FlameLines& from,
                                                      StatPreset preset) {
  return BuyFlameRoll(WornAt(preset, slot), flame, from);
}

std::optional<FlameLines> CharacterInstance::BuyInventoryFlame(
    int index, FlameType flame, const FlameLines& from) {
  return BuyFlameRoll(inventory_.equip_instance(index), flame, from);
}

bool CharacterInstance::TakeFlame(EquipSlot slot, const FlameLines& lines,
                                  StatPreset preset) {
  EquipInstance* item = WornIn(preset, slot);
  if (item == nullptr) {
    return false;
  }
  item->SetFlame(lines);
  // The lines are worn stats, so the totals have changed.
  RecomputeWornTotals();
  return true;
}

bool CharacterInstance::TakeInventoryFlame(int index, const FlameLines& lines) {
  EquipInstance* item = inventory_.equip_instance(index);
  if (item == nullptr) {
    return false;
  }
  item->SetFlame(lines);
  return true;
}

bool CharacterInstance::TakeSoul(EquipSlot slot, const Soul& soul,
                                 StatPreset preset) {
  EquipInstance* item = WornIn(preset, slot);
  if (item == nullptr || !item->CanTakeSoul()) {
    return false;
  }
  item->SetSoul(soul);
  RecomputeWornTotals();
  return true;
}

bool CharacterInstance::SpendOnSoul(EquipInstance* item,
                                    const ItemPrototype& shard) {
  if (item == nullptr || !item->CanTakeSoul() ||
      shard.soul_tier() == SOUL_TIER_UNSPECIFIED ||
      !currencies_.Spend(shard.name(), kShardsPerSoul)) {
    return false;
  }
  item->SetSoul(RollSoul(shard, *rng_));
  return true;
}

bool CharacterInstance::ApplySoul(EquipSlot slot, const ItemPrototype& shard,
                                  StatPreset preset) {
  if (!SpendOnSoul(WornIn(preset, slot), shard)) {
    return false;
  }
  RecomputeWornTotals();
  return true;
}

bool CharacterInstance::ApplyInventorySoul(int index,
                                           const ItemPrototype& shard) {
  return SpendOnSoul(inventory_.equip_instance(index), shard);
}

bool CharacterInstance::LevelUpSymbol(EquipSlot slot, StatPreset preset) {
  EquipInstance* symbol = WornIn(preset, slot);
  if (symbol == nullptr || !IsSymbol(symbol->prototype())) {
    return false;
  }
  ms::Equip state = symbol->equip_state();
  if (!SymbolCanLevelUp(symbol->prototype(), state)) {
    return false;
  }
  int64_t cost = SymbolLevelUpCost(symbol->prototype(), SymbolLevel(state));
  if (character_.meso() < cost) {
    return false;
  }
  character_.set_meso(character_.meso() - cost);
  ms::LevelUpSymbol(symbol->prototype(), state);
  // Rebuilt rather than edited in place: an item's state is its own, and a
  // symbol's level is the one outside thing that changes.
  *symbol = EquipInstance(symbol->prototype(), state);
  // A symbol's force and stats come from its level, so both have changed.
  RecomputeWornTotals();
  return true;
}

RollOutcome CharacterInstance::EnhanceFound(EquipInstance* item, int hammers) {
  if (item == nullptr || !item->prototype().has_exceptional()) {
    return RollOutcome::kRefused;
  }
  const ExceptionalEnhancement& rule = item->prototype().exceptional();
  const int stage = item->equip_state().exceptional_stages();
  const std::optional<ExceptionalTry> attempt =
      ExceptionalTryAt(stage, hammers);
  if (stage >= rule.limit() || !attempt.has_value() ||
      CountItem(rule.hammer()) < hammers || character_.meso() < attempt->meso) {
    return RollOutcome::kRefused;
  }
  SpendItem(rule.hammer(), hammers);
  character_.set_meso(character_.meso() - attempt->meso);
  if (std::uniform_real_distribution<double>(0.0, 1.0)(*rng_) >=
      attempt->chance) {
    return RollOutcome::kFailed;
  }
  ms::Equip state = item->equip_state();
  state.set_exceptional_stages(stage + 1);
  *item = EquipInstance(item->prototype(), state);
  return RollOutcome::kSucceeded;
}

RollOutcome CharacterInstance::EnhanceExceptional(EquipSlot slot, int hammers,
                                                  StatPreset preset) {
  const RollOutcome outcome = EnhanceFound(WornIn(preset, slot), hammers);
  if (outcome == RollOutcome::kSucceeded) {
    RecomputeWornTotals();
  }
  return outcome;
}

RollOutcome CharacterInstance::EnhanceInventoryExceptional(int index,
                                                           int hammers) {
  return EnhanceFound(inventory_.equip_instance(index), hammers);
}

RollOutcome CharacterInstance::PolishFound(
    EquipInstance* ring, const ItemPrototype& stone, int stones,
    const std::map<std::string, EquipPrototype>& equips) {
  if (ring == nullptr || !GrindstonePolishes(stone, ring->prototype()) ||
      stones < 1 || stones > stone.grindstone().max_stones()) {
    return RollOutcome::kRefused;
  }
  const EquipmentSkill& granted = ring->prototype().equipment_skill();
  const EquipPrototype* next =
      RingAt(granted.skill(), granted.level() + 1, equips);
  const int64_t cost = PolishCost(stone.grindstone(), stones);
  if (next == nullptr || CountItem(stone.name()) < stones ||
      character_.meso() < cost) {
    return RollOutcome::kRefused;
  }
  SpendItem(stone.name(), stones);
  character_.set_meso(character_.meso() - cost);
  if (std::uniform_real_distribution<double>(0.0, 1.0)(*rng_) >=
      PolishChance(stone.grindstone(), stones)) {
    return RollOutcome::kFailed;
  }
  ms::Equip state = ring->equip_state();
  state.set_equip_name(next->name());
  *ring = EquipInstance(*next, state);
  return RollOutcome::kSucceeded;
}

RollOutcome CharacterInstance::PolishRing(
    EquipSlot slot, const ItemPrototype& stone, int stones,
    const std::map<std::string, EquipPrototype>& equips, StatPreset preset) {
  const RollOutcome outcome =
      PolishFound(WornIn(preset, slot), stone, stones, equips);
  if (outcome == RollOutcome::kSucceeded) {
    RecomputeEquipStats();
  }
  return outcome;
}

RollOutcome CharacterInstance::PolishInventoryRing(
    int index, const ItemPrototype& stone, int stones,
    const std::map<std::string, EquipPrototype>& equips) {
  return PolishFound(inventory_.equip_instance(index), stone, stones, equips);
}

StatPreset CharacterInstance::PresetToFill(const EquipPrototype& proto,
                                           StatPreset preset) {
  return IsSymbol(proto) ? StatPreset::kFirst : preset;
}

EquipSlot CharacterInstance::SlotToFill(const EquipPrototype& proto,
                                        StatPreset preset) const {
  if (proto.equip_slot() == EQUIP_SLOT_UNSPECIFIED) {
    return EQUIP_SLOT_UNSPECIFIED;
  }
  std::vector<EquipSlot> family = SlotFamily(proto.equip_slot());
  if (family.size() == 1) {
    return family.front();
  }
  // A copy of the same item already worn takes precedence over any free slot.
  // No two of the four rings may be the same ring, so the second copy replaces
  // the first instead of becoming a fifth ring. This checks what the preset
  // shows, not what it owns, since an inherited ring is worn just as much as
  // its own. Pets are the exception: a second copy joins the first.
  for (EquipSlot slot : family) {
    const EquipInstance* worn = WornAt(preset, slot);
    if (!FamilyTakesCopies(slot) && worn != nullptr &&
        CountsAsCopy(worn->prototype(), proto)) {
      return slot;
    }
  }
  for (EquipSlot slot : family) {
    if (WornAt(preset, slot) == nullptr) {
      return slot;
    }
  }
  // Every slot is full. The first slot's item goes back to the bag; a player
  // who wants a different one replaced can empty that slot themselves.
  return family.front();
}

bool CharacterInstance::Equip(int inventory_index, StatPreset preset,
                              std::optional<EquipSlot> slot_override) {
  EquipInstance* raw = inventory_.equip_instance(inventory_index);
  if (raw == nullptr) {
    return false;
  }
  preset = PresetToFill(raw->prototype(), preset);
  EquipSlot slot = SlotToFill(raw->prototype(), preset);
  if (slot_override.has_value()) {
    std::vector<EquipSlot> family = SlotFamily(raw->prototype().equip_slot());
    if (std::find(family.begin(), family.end(), *slot_override) ==
        family.end()) {
      return false;
    }
    slot = *slot_override;
  }
  if (slot == EQUIP_SLOT_UNSPECIFIED) {
    return false;
  }
  // Remove the item from inventory; move it out before the unique_ptr drops.
  std::unique_ptr<EquipTabItem> ptr = inventory_.remove_equip(inventory_index);
  EquipInstance item = std::move(static_cast<EquipInstance&>(*ptr));

  // If the preset had its own item in that slot, put it where the new one was.
  // An inherited item isn't displaced: it belongs to another preset, which
  // keeps wearing it.
  std::optional<EquipInstance> displaced = TakeWorn(preset, slot);
  if (displaced.has_value()) {
    inventory_.add(std::make_unique<EquipInstance>(*std::move(displaced)),
                   inventory_index);
  }

  worn_[IndexOf(preset)].emplace(slot, std::move(item));
  RecomputeEquipStats();
  return true;
}

CharacterInstance CharacterInstance::WithFamiliars(
    const FamiliarBook& book) const {
  CharacterInstance probe = Snapshot();
  probe.set_familiars(book);
  return probe;
}

CharacterInstance CharacterInstance::Snapshot() const {
  CharacterInstance copy(*this);
  copy.RebindResolved();
  return copy;
}

void CharacterInstance::Restore(const CharacterInstance& saved) {
  if (this == &saved) {
    return;
  }
  std::mt19937* own_rng = rng_;
  *this = saved;
  rng_ = own_rng;
  RebindResolved();
}

CharacterInstance CharacterInstance::Without(absl::Span<const EquipSlot> slots,
                                             StatPreset preset) const {
  CharacterInstance probe(*this);
  bool changed_first = false;
  bool changed_preset = false;
  for (EquipSlot slot : slots) {
    if (slot == EQUIP_SLOT_UNSPECIFIED) {
      continue;
    }
    // An inherited item belongs to the first preset.
    std::optional<EquipInstance> taken = probe.TakeWorn(preset, slot);
    if (taken.has_value()) {
      probe.inventory_.add(std::make_unique<EquipInstance>(*std::move(taken)));
      changed_preset = true;
      if (preset == StatPreset::kFirst) {
        changed_first = true;
      }
    } else if (preset != StatPreset::kFirst) {
      taken = probe.TakeWorn(StatPreset::kFirst, slot);
      if (taken.has_value()) {
        probe.inventory_.add(
            std::make_unique<EquipInstance>(*std::move(taken)));
        changed_first = true;
      }
    }
  }
  probe.RebindResolved();
  if (changed_first) {
    for (int i = 0; i < kNumStatPresets; ++i) {
      probe.RecomputeTotals(StatPresetAt(i));
      probe.RecomputeSetBonuses(StatPresetAt(i));
    }
  } else if (changed_preset) {
    probe.RecomputeTotals(preset);
    probe.RecomputeSetBonuses(preset);
  }
  return probe;
}

void CharacterInstance::SwapWornGear(PresetGear& gear) {
  std::swap(worn_, gear);
  RecomputeEquipStats();
}

CharacterInstance CharacterInstance::Wearing(
    const EquipTabItem& item, StatPreset preset,
    std::optional<EquipSlot> slot_override) const {
  preset = PresetToFill(item.prototype(), preset);
  EquipSlot slot = slot_override.value_or(SlotToFill(item.prototype(), preset));
  if (slot == EQUIP_SLOT_UNSPECIFIED) {
    return Snapshot();
  }
  CharacterInstance probe(*this);
  // Rebuilt from the state rather than copied, so a trace is priced as the item
  // it came from.
  probe.worn_[IndexOf(preset)].insert_or_assign(
      slot, EquipInstance(item.prototype(), item.equip_state()));
  probe.RebindResolved();
  if (preset == StatPreset::kFirst) {
    for (int i = 0; i < kNumStatPresets; ++i) {
      probe.RecomputeTotals(StatPresetAt(i));
      probe.RecomputeSetBonuses(StatPresetAt(i));
    }
  } else {
    probe.RecomputeTotals(preset);
    probe.RecomputeSetBonuses(preset);
  }
  return probe;
}

bool CharacterInstance::Unequip(EquipSlot slot, StatPreset preset) {
  if (slot == EQUIP_SLOT_UNSPECIFIED) {
    return false;
  }
  std::optional<EquipInstance> taken = TakeWorn(preset, slot);
  if (!taken.has_value()) {
    return false;
  }
  inventory_.add(std::make_unique<EquipInstance>(*std::move(taken)));
  RecomputeEquipStats();
  return true;
}

ScrollOutcome CharacterInstance::ScrollEquipped(EquipSlot slot,
                                                const Scroll& scroll,
                                                StatPreset preset) {
  EquipInstance* item = WornIn(preset, slot);
  if (item == nullptr) {
    return kScrollFail;
  }
  ScrollOutcome result = item->Scroll(scroll, *rng_);
  if (result == kScrollSuccess) {
    RecomputeWornTotals();
  }
  return result;
}

ScrollOutcome CharacterInstance::ScrollInventory(int index,
                                                 const Scroll& scroll) {
  EquipInstance* item = inventory_.equip_instance(index);
  if (item == nullptr) {
    return kScrollFail;
  }
  return item->Scroll(scroll, *rng_);
}

// Pays for one attempt, or returns false and spends nothing. GMS charges for
// the attempt, not the star, so a failure or destroy costs the same as a
// success. That is why the top of the ladder is expensive.
bool CharacterInstance::PayForStarForce(const EquipInstance& item) {
  int64_t cost = StarForceCost(item.prototype().required_level(), item.stars());
  if (cost > character_.meso()) {
    return false;
  }
  character_.set_meso(character_.meso() - cost);
  return true;
}

StarForceOutcome CharacterInstance::StarForceEquipped(EquipSlot slot,
                                                      StatPreset preset) {
  EquipInstance* item = WornIn(preset, slot);
  if (item == nullptr) {
    return kStarForceFail;
  }
  if (!PayForStarForce(*item)) {
    return kStarForceNoMeso;
  }
  StarForceOutcome outcome = item->StarForce(*rng_);
  if (outcome == kStarForceDestroy) {
    // equip_state() captures the item before the destroy attempt, with stars at
    // the level it was destroyed at, not stars+1. The trace goes in the bag,
    // even for an inherited item, since there was only ever one item.
    inventory_.add(
        std::make_unique<EquipTrace>(item->prototype(), item->equip_state()));
    if (!TakeWorn(preset, slot).has_value()) {
      TakeWorn(StatPreset::kFirst, slot);
    }
    RecomputeEquipStats();
  } else if (outcome == kStarForceSuccess) {
    RecomputeWornTotals();
  }
  return outcome;
}

StarForceOutcome CharacterInstance::StarForceInventory(int index) {
  EquipInstance* item = inventory_.equip_instance(index);
  if (item == nullptr) {
    return kStarForceFail;
  }
  if (!PayForStarForce(*item)) {
    return kStarForceNoMeso;
  }
  StarForceOutcome outcome = item->StarForce(*rng_);
  if (outcome == kStarForceDestroy) {
    // Arguments to make_unique are evaluated before set() destructs the old
    // item, so item->prototype() and item->equip_state() are safe to call here.
    inventory_.set(index, std::make_unique<EquipTrace>(item->prototype(),
                                                       item->equip_state()));
  }
  return outcome;
}

int CharacterInstance::RecoverTrace(int trace_index, int base_item_index) {
  int recovery_stars =
      EquipInstance::RecoveryStars(inventory_[trace_index].stars());
  EquipPrototype proto = inventory_[trace_index].prototype();
  ::ms::Equip new_state = inventory_[trace_index].equip_state();
  new_state.set_equip_name(proto.name());
  new_state.set_stars(recovery_stars);

  // Remove the higher index first to keep the lower index valid.
  int lo = std::min(trace_index, base_item_index);
  int hi = std::max(trace_index, base_item_index);
  inventory_.remove_equip(hi);
  inventory_.remove_equip(lo);
  inventory_.add(std::make_unique<EquipInstance>(proto, new_state));
  return recovery_stars;
}

void CharacterInstance::SortEquipTab() {
  inventory_.Sort(
      [this](const EquipPrototype& proto) { return CanEquip(proto); });
}

void CharacterInstance::SortStackTab() {
  etc_items_.Sort();
}

bool CharacterInstance::CanEquip(const EquipPrototype& proto) const {
  if (!CanHoldWeapon(character_.job(), proto)) {
    return false;
  }
  if (proto.required_level() > 0 &&
      character_.level() < proto.required_level()) {
    return false;
  }
  EquipJobCategory char_cat = JobToCategory(character_.job());
  if (char_cat == EQUIP_JOB_CATEGORY_UNSPECIFIED) {
    return false;
  }
  for (int cat : proto.equip_job_categories()) {
    if (cat == EQUIP_JOB_CATEGORY_UNIVERSAL || cat == char_cat) {
      return true;
    }
  }
  return false;
}

bool CharacterInstance::MeetsLevel(const EquipPrototype& proto) const {
  return proto.required_level() == 0 ||
         character_.level() >= proto.required_level();
}

bool CharacterInstance::MeetsJob(const EquipPrototype& proto) const {
  if (!CanHoldWeapon(character_.job(), proto)) {
    return false;
  }
  // A secondary belongs to one branch of one job category, so that is checked
  // first. The category check alone would let every warrior use every warrior
  // secondary, and the three aren't interchangeable.
  JobAdvancement owner = AdvancementForSecondary(proto.equip_type());
  if (owner != JOB_ADVANCEMENT_UNSPECIFIED) {
    return HasAdvancement(owner);
  }
  if (proto.equip_job_categories_size() == 0) {
    return true;
  }
  EquipJobCategory char_cat = JobToCategory(character_.job());
  if (char_cat == EQUIP_JOB_CATEGORY_UNSPECIFIED) {
    return false;
  }
  for (int cat : proto.equip_job_categories()) {
    if (cat == EQUIP_JOB_CATEGORY_UNIVERSAL || cat == char_cat) {
      return true;
    }
  }
  return false;
}

}  // namespace ms
