#include "analysis/plan/gear_plan.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "analysis/exact.h"
#include "analysis/parallel.h"
#include "analysis/plan/cube_plan.h"
#include "analysis/plan/soul_plan.h"
#include "analysis/policy_config.h"
#include "analysis/sim_gear.h"
#include "analysis/star_force_curve.h"
#include "analysis/yardstick.h"
#include "src/character/character_stats.h"
#include "src/character/consumables.h"
#include "src/character/exp_table.h"
#include "src/character/force/arcane_force.h"
#include "src/character/force/sacred_power.h"
#include "src/character/force/symbol.h"
#include "src/character/progression.h"
#include "src/combat/damage.h"
#include "src/game_state.h"
#include "src/item/bank.h"
#include "src/item/currency.h"
#include "src/item/equip_instance.h"
#include "src/item/item.h"
#include "src/item/shop.h"
#include "src/item/upgrade/soul.h"
#include "src/item/upgrade/spell_trace_cost.h"
#include "src/item/upgrade/star_force_cost.h"
#include "src/map_force.h"
#include "src/protos/equip.pb.h"
#include "src/protos/item.pb.h"
#include "src/protos/scroll.pb.h"

namespace ms {
namespace {

// The Spell Trace's catalog entry, which holds its shop price.
const ItemPrototype* TraceItem(const GameState& state) {
  std::map<std::string, ItemPrototype>::const_iterator it =
      state.items.find("spell_trace");
  return it == state.items.end() ? nullptr : &it->second;
}

// What boss fights wear in `slot`, which every upgrade but a farm cube is for.
const EquipInstance* Worn(const GameState& state, EquipSlot slot) {
  return state.character.WornAt(kBossGear, slot);
}

// The preset that owns what boss fights wear in `slot`: the Boss preset's own
// piece, or the farm piece it inherits. A star run must know, since a boom on
// the Boss preset's own piece leaves the farm piece showing through.
StatPreset OwnerOf(const CharacterInstance& character, EquipSlot slot) {
  return character.InheritsSlot(kBossGear, slot) ? kFarmGear : kBossGear;
}

// The piece `owner` holds in `slot` as its own, or null.
const EquipInstance* Owned(const CharacterInstance& character, StatPreset owner,
                           EquipSlot slot) {
  const std::map<EquipSlot, EquipInstance>& own = character.own_gear(owner);
  std::map<EquipSlot, EquipInstance>::const_iterator it = own.find(slot);
  return it == own.end() ? nullptr : &it->second;
}

// Stats the character wears plus what their passives grant. This is the
// expensive half of scoring a candidate, so it's computed once a round and each
// candidate is added to a copy.
EquipStats WornAndGranted(const GameState& state, DerivedStats& derived) {
  derived = DerivedStatsFor(state.character, state.skills, {}, {},
                            Activity::kBossing);
  return TotalEquipStats(state.character, derived);
}

// Damage against the yardstick with `stats` in place of what the character
// wears, by the closed form. It leaves out the Max HP a star gives, which has
// no exchange rate against damage.
double PowerWith(const GameState& state, const Yardstick& yard,
                 const DerivedStats& derived, const EquipStats& stats) {
  return WorthOf(state, yard, stats, PassiveOffenseFor(derived));
}

EquipStats Plus(const EquipStats& a, const EquipStats& b) {
  const EquipStats sources[] = {a, b};
  return SumEquipStats(sources);
}

// Difference of two stat blocks. Used for what one more star adds: the gap
// between the star gains at each level, not the next star alone, since scaled
// stars compound.
EquipStats Minus(const EquipStats& a, const EquipStats& b) {
  EquipStats d;
  d.set_str(a.str() - b.str());
  d.set_dex(a.dex() - b.dex());
  d.set_int_(a.int_() - b.int_());
  d.set_luk(a.luk() - b.luk());
  d.set_attack(a.attack() - b.attack());
  d.set_magic_attack(a.magic_attack() - b.magic_attack());
  d.set_max_hp(a.max_hp() - b.max_hp());
  d.set_max_mp(a.max_mp() - b.max_mp());
  d.set_def(a.def() - b.def());
  return d;
}

// Whether an attempt from `stars` can destroy the item. GMS starts at 15 stars;
// this reads the rate table so it follows any change there.
bool CanDestroy(int stars) {
  return EquipInstance::RateAt(stars).destroy > 0;
}

// Whether any attempt this piece could ever take can destroy it. A piece whose
// star cap is at or below the first destroying star is safe however far it
// goes, and a spare of it is worth only its sale price.
bool CanEverDestroy(const EquipPrototype& proto) {
  if (!Supports(proto, UPGRADE_STAR_FORCE)) {
    return false;
  }
  int ceiling = EquipTabItem::MaxStarsForLevel(proto.required_level());
  for (int star = 0; star < ceiling; ++star) {
    if (CanDestroy(star)) {
      return true;
    }
  }
  return false;
}

// Cost of one more copy of `proto`: the shop price if the shop stocks it,
// otherwise the sale price a kept spare gives up.
int64_t SpareCost(const EquipPrototype& proto) {
  return proto.shop_price() > 0 ? proto.shop_price() : SellPrice(proto);
}

// Copies of `name` in the bag. Traces don't count: a trace is what a boom
// leaves, not what restores the piece.
int SparesInBag(const CharacterInstance& character, const std::string& name) {
  int spares = 0;
  const InventoryInstance& bag = character.inventory();
  for (int i = 0; i < bag.size(); ++i) {
    const EquipInstance* item = bag.equip_instance(i);
    if (item != nullptr && item->prototype().name() == name) {
      ++spares;
    }
  }
  return spares;
}

// Copies of `name` in the bank's equip pages, where spares wait so the bag
// keeps room for drops.
int SparesInBank(const GameState& state, const std::string& name) {
  int spares = 0;
  const BankInstance& bank = state.account.bank();
  for (int page = 0; page < kBankPages; ++page) {
    const InventoryInstance& held = bank.page(page);
    for (int i = 0; i < held.size(); ++i) {
      const EquipInstance* item = held.equip_instance(i);
      if (item != nullptr && item->prototype().name() == name) {
        ++spares;
      }
    }
  }
  return spares;
}

int BoxSparesFor(const GameState& state, const EquipPrototype& proto) {
  int spares = 0;
  for (const StackableItem& stack : state.character.stackables()) {
    const ItemPrototype& box = stack.prototype();
    if (stack.count() > 0 && BoxHolds(box, proto)) {
      spares += stack.count();
    }
  }
  return spares;
}

bool OpenBoxSpare(GameState& state, const EquipPrototype& proto) {
  if (state.character.inventory().full()) {
    return false;
  }
  for (const StackableItem& stack : state.character.stackables()) {
    if (stack.count() > 0 && BoxHolds(stack.prototype(), proto)) {
      const ItemPrototype box = stack.prototype();
      return state.character.OpenBox(box, proto);
    }
  }
  return false;
}

// How many booms on this piece could be recovered from: spares in the bag and
// the bank, and copies the tokens held would buy. Unlimited for a shop piece.
double CopiesFor(const GameState& state, const EquipPrototype& proto) {
  if (proto.shop_price() > 0) {
    return std::numeric_limits<double>::infinity();
  }
  double copies = SparesInBag(state.character, proto.name()) +
                  SparesInBank(state, proto.name());
  if (Policy().safe_stars) {
    copies += BoxSparesFor(state, proto);
  }
  for (const TokenPrice& price : proto.token_prices()) {
    std::map<std::string, ItemPrototype>::const_iterator token =
        state.items.find(price.token_item());
    if (token != state.items.end() && price.count() > 0) {
      copies += static_cast<double>(
          state.character.CountItem(token->second.name()) / price.count());
    }
  }
  return copies;
}

// Moves one spare of `name` from the bank to the end of the bag. False if the
// bank has none or the bag has no room.
bool WithdrawSpare(GameState& state, const std::string& name) {
  if (state.character.inventory().full()) {
    return false;
  }
  BankInstance& bank = state.account.mutable_bank();
  for (int page = 0; page < kBankPages; ++page) {
    const InventoryInstance& held = bank.page(page);
    for (int i = 0; i < held.size(); ++i) {
      const EquipInstance* item = held.equip_instance(i);
      if (item != nullptr && item->prototype().name() == name) {
        return state.character.PickUp(bank.TakeEquip(page, i));
      }
    }
  }
  return false;
}

// Moves the bag's `index`-th item to the first bank page with room. False,
// leaving it in the bag, if every page is full.
bool Deposit(GameState& state, int index) {
  BankInstance& bank = state.account.mutable_bank();
  for (int page = 0; page < kBankPages; ++page) {
    if (!bank.PageFull(page)) {
      return bank.AddEquip(page, state.character.TakeEquip(index));
    }
  }
  return false;
}

// Bag slots a spare never takes once the bank is full, so drops still land.
constexpr int kBagRoomForDrops = kBankPageCapacity;

// Whether spares of a worn piece at `stars` are worth keeping: it can still
// boom on the way to `ceiling`, and no shop sells a copy. Every one is kept,
// since a spare sells for next to nothing and 22 stars takes about seven.
bool KeepsBoomSpares(const EquipPrototype& proto, int stars, int ceiling) {
  if (!CanEverDestroy(proto) || proto.shop_price() > 0) {
    return false;
  }
  return stars < std::min(ceiling, EquipTabItem::MaxStarsForLevel(
                                       proto.required_level()));
}

// Stars on the least-starred worn copy of `name` on the Boss preset, or -1 if
// boss fights don't wear it. Farm-only pieces (e.g. Twilight Mark / Estella
// Earrings worn only for drop/meso) don't need boom spares banked.
int WornBossStars(const CharacterInstance& character, const std::string& name) {
  int fewest = -1;
  for (const std::pair<const EquipSlot, const EquipInstance*>& entry :
       character.equipped(kBossGear)) {
    if (entry.second->prototype().name() == name &&
        (fewest < 0 || entry.second->stars() < fewest)) {
      fewest = entry.second->stars();
    }
  }
  return fewest;
}

// Cap boom spares held per item name (bank + bag) and keep half the Equip bag
// open so daily mob symbol drops and boss drops never fill the bag.
constexpr int kMaxBoomSparesPerItem = 8;
constexpr int kSafeBagRoomForDrops = 64;

// Stars on the least-starred worn copy of `name`, or -1 if none is worn. The
// farm copy of a split piece has the longer run ahead of it.
int WornStars(const CharacterInstance& character, const std::string& name) {
  int fewest = -1;
  for (StatPreset gear : {kBossGear, kFarmGear}) {
    for (const std::pair<const EquipSlot, const EquipInstance*>& entry :
         character.equipped(gear)) {
      if (entry.second->prototype().name() == name &&
          (fewest < 0 || entry.second->stars() < fewest)) {
        fewest = entry.second->stars();
      }
    }
  }
  return fewest;
}

// Whether a worn copy of `name` could still be split for farming, which is
// what a bag copy of it would do.
bool AwaitsSplit(const CharacterInstance& character, const std::string& name) {
  for (const std::pair<const EquipSlot, const EquipInstance*>& entry :
       character.equipped(kBossGear)) {
    if (entry.second->prototype().name() == name &&
        SharesFarmPiece(character, entry.first)) {
      return true;
    }
  }
  return false;
}

// `chosen` and the scrolls like it at every other success rate: the same stat,
// target and tier, for a job category `proto` takes.
std::vector<const Scroll*> RatesOf(const GameState& state, const Scroll& chosen,
                                   const EquipPrototype& proto) {
  std::set<int> categories(proto.equip_job_categories().begin(),
                           proto.equip_job_categories().end());
  std::vector<const Scroll*> rates;
  for (const std::pair<const std::string, Scroll>& entry : state.scrolls) {
    const Scroll& scroll = entry.second;
    if (scroll.scroll_type() != chosen.scroll_type() ||
        scroll.target() != chosen.target() || scroll.tier() != chosen.tier() ||
        !scroll.paid_with().empty() ||
        scroll.scroll_category() == SCROLL_CATEGORY_CLEAN_SLATE) {
      continue;
    }
    for (int category : scroll.applicable_job_categories()) {
      if (categories.count(category) > 0) {
        rates.push_back(&scroll);
        break;
      }
    }
  }
  return rates;
}

// Whether `proto` is the last tier its slot reaches: nothing the character
// could wear there is owned from a later level they can still reach. A grind
// costs a slot many scrolls, which a piece replaced at the next tier throws
// away.
bool LastTier(const GameState& state, const EquipPrototype& proto) {
  const EquipSlot slot = BaseSlot(proto.equip_slot());
  const int owned = OwnedFromLevel(proto);
  for (const std::pair<const std::string, EquipPrototype>& entry :
       state.equips) {
    const EquipPrototype& other = entry.second;
    if (BaseSlot(other.equip_slot()) == slot &&
        (slot != EQUIP_SLOT_PRIMARY_WEAPON ||
         other.equip_type() == proto.equip_type()) &&
        state.character.MeetsJob(other) && OwnedFromLevel(other) > owned &&
        OwnedFromLevel(other) <= kMaxLevel) {
      return false;
    }
  }
  return true;
}

// The Clean Slate for `scroll`'s tier, or null.
const Scroll* SlateFor(const GameState& state, const Scroll& scroll) {
  for (const std::pair<const std::string, Scroll>& entry : state.scrolls) {
    if (entry.second.scroll_category() == SCROLL_CATEGORY_CLEAN_SLATE &&
        entry.second.tier() == scroll.tier() &&
        entry.second.paid_with().empty()) {
      return &entry.second;
    }
  }
  return nullptr;
}

// Whether a dropped scroll `holds` waits for goes on `proto`.
bool AwaitsDroppedScroll(const GameState& state, const EquipPrototype& proto,
                         const std::function<bool(const std::string&)>& holds) {
  for (const std::pair<const std::string, Scroll>& entry : state.scrolls) {
    if (DroppedScrollFits(entry.second, proto, state.character.proto().job()) &&
        holds(entry.second.paid_with())) {
      return true;
    }
  }
  return false;
}

constexpr int64_t kUnlimitedMesoTarget = 1'000'000'000'000'000'000LL;
constexpr int64_t kUnlimitedMesoFloor = 500'000'000'000'000'000LL;

void RefillUnlimitedMeso(CharacterInstance& character, bool enabled,
                         GearSpend& spend) {
  if (!enabled || character.meso() >= kUnlimitedMesoFloor) {
    return;
  }
  const int64_t add = kUnlimitedMesoTarget - character.meso();
  character.AddMeso(add);
  spend.unlimited_meso_refilled += add;
}

int OfferCapKind(const GearShopper::Candidate& offer) {
  if (offer.star) {
    return 0;
  }
  if (offer.cube) {
    return CubeOf(offer.cube_type).track == PotentialTrack::kMain ? 1 : 2;
  }
  if (offer.flame) {
    return 3;
  }
  return -1;
}

std::array<int, 3> OfferCapKey(EquipSlot slot, StatPreset gear, int kind) {
  return {static_cast<int>(slot), static_cast<int>(gear), kind};
}

bool IsCapped(const std::vector<std::array<int, 3>>& capped,
              const GearShopper::Candidate& offer) {
  const int kind = OfferCapKind(offer);
  if (kind < 0) {
    return false;
  }
  return std::find(capped.begin(), capped.end(),
                   OfferCapKey(offer.slot, offer.gear, kind)) != capped.end();
}

// Lowest required_level currently worn across all slots of `slot`'s family on
// both presets (0 if any slot is empty).
int MinWornLevelForSlot(const CharacterInstance& character, EquipSlot slot) {
  int min_level = std::numeric_limits<int>::max();
  for (EquipSlot fam : SlotFamily(slot)) {
    for (StatPreset gear : {kFarmGear, kBossGear}) {
      const EquipInstance* eq = character.WornAt(gear, fam);
      min_level = std::min(
          min_level, eq == nullptr ? 0 : eq->prototype().required_level());
    }
  }
  return min_level == std::numeric_limits<int>::max() ? 0 : min_level;
}

bool HasTraceInBag(const CharacterInstance& character,
                   const std::string& name) {
  const InventoryInstance& bag = character.inventory();
  for (int i = 0; i < bag.size(); ++i) {
    if (bag.equip_instance(i) == nullptr && bag[i].prototype().name() == name) {
      return true;
    }
  }
  return false;
}

bool AllPetSlotsFilled(const CharacterInstance& character) {
  for (EquipSlot pet_slot : SlotFamily(EQUIP_SLOT_PET)) {
    if (character.WornAt(kFarmGear, pet_slot) == nullptr) {
      return false;
    }
  }
  return true;
}

}  // namespace

const Scroll* GearShopper::ScrollFor(GameState& state, EquipSlot slot) {
  const EquipInstance* item = Worn(state, slot);
  if (item == nullptr) {
    return nullptr;
  }
  // Copy the name: the measurement below rebuilds the character from a proto,
  // destroying every EquipInstance in the map.
  std::string name = item->prototype().name();
  std::map<std::string, const Scroll*>::const_iterator held =
      chosen_.find(name);
  if (held != chosen_.end()) {
    return held->second;
  }
  // Measure every worn slot at once, since trying on scrolls costs a measured
  // fight per candidate either way and the character must be restored
  // afterwards.
  std::map<EquipSlot, const Scroll*> picked =
      ChooseScrolls(state, plan_.scroll_rate);
  for (const std::pair<const EquipSlot, const EquipInstance*>& entry :
       state.character.equipped(kBossGear)) {
    std::map<EquipSlot, const Scroll*>::const_iterator found =
        picked.find(entry.first);
    chosen_[entry.second->prototype().name()] =
        found == picked.end() ? nullptr : found->second;
  }
  return chosen_[name];
}

// The upgrade slot `slot`'s item could fill next.
std::optional<GearShopper::Candidate> GearShopper::ScrollOffer(
    GameState& state, const Basis& basis, EquipSlot slot, int level,
    int open_slots) {
  if (basis.trace == nullptr || open_slots <= 0) {
    return std::nullopt;
  }
  // Only boss gear: UseDroppedScrolls fills nothing else.
  if (plan_.holds && basis.gear == kBossGear) {
    const EquipInstance* item = state.character.WornAt(basis.gear, slot);
    if (item != nullptr &&
        AwaitsDroppedScroll(state, item->prototype(), plan_.holds)) {
      return std::nullopt;
    }
  }
  // Copied before ScrollFor, whose measuring destroys every EquipInstance.
  const EquipInstance* worn = state.character.WornAt(basis.gear, slot);
  if (worn == nullptr) {
    return std::nullopt;
  }
  const EquipPrototype proto = worn->prototype();
  const Scroll* chosen = ScrollFor(state, slot);
  // Nothing until a shelf has set the rate a slot is judged at: guessed, the
  // slot would be spent for good on the guess.
  if (chosen == nullptr || (plan_.clean_slates && !slot_rate_.has_value())) {
    return std::nullopt;
  }
  const int64_t price = basis.trace->shop_price();
  const Scroll* slate = plan_.clean_slates && LastTier(state, proto)
                            ? SlateFor(state, *chosen)
                            : nullptr;
  std::optional<Candidate> best;
  double best_net = 0.0;
  for (const Scroll* scroll : RatesOf(state, *chosen, proto)) {
    // Below 100% only with a slate to give back each failed slot. A slate here
    // always lands, so the grind costs 100/rate scrolls and one slate fewer.
    const bool grind = scroll->success_rate() < 100;
    if (grind && slate == nullptr) {
      continue;
    }
    Candidate offer;
    offer.slot = slot;
    offer.gear = basis.gear;
    offer.scroll = scroll;
    offer.slate = grind ? slate : nullptr;
    offer.stats = scroll->stats();
    const double tries = 100.0 / scroll->success_rate();
    offer.cost = static_cast<int64_t>(
        (tries * TraceCost(*scroll, level) +
         (grind ? (tries - 1.0) * TraceCost(*slate, level) : 0.0)) *
        price);
    // Without a slate a slot's value is its gain times its success rate: a
    // failed scroll still uses up the slot, and on a piece nothing sells that
    // slot is gone.
    offer.gain = (PowerWith(state, basis.yard, basis.derived,
                            Plus(basis.worn, scroll->stats())) -
                  basis.power) *
                 basis.scale * (grind ? 100 : scroll->success_rate()) / 100.0;
    // A slot takes one scroll for good, so the rate is chosen by what the
    // slot nets at what a meso buys beyond scrolls, not by gain per meso,
    // which always favours the cheap 100% trace.
    const double net =
        offer.gain - slot_rate_.value_or(0.0) * static_cast<double>(offer.cost);
    if (!best.has_value() || net > best_net) {
      best = offer;
      best_net = net;
    }
  }
  return best;
}

// The next star `slot`'s item could take. Nothing if it takes no stars, has
// reached the plan's limit, or isn't fully scrolled, since GMS refuses a star
// while an upgrade slot is open. Valued as the first step of the best run it
// starts; see BestStarRun.
std::optional<GearShopper::Candidate> GearShopper::StarOffer(GameState& state,
                                                             const Basis& basis,
                                                             EquipSlot slot,
                                                             int level,
                                                             int stars) {
  int ceiling =
      std::min(plan_.star_ceiling, EquipTabItem::MaxStarsForLevel(level));
  if (stars >= ceiling) {
    return std::nullopt;
  }
  // Looked up here rather than passed in: ScrollOffer measures, and measuring
  // rebuilds the character from a proto, destroying every EquipInstance in the
  // map, this one included.
  const EquipInstance* item = state.character.WornAt(basis.gear, slot);
  if (item == nullptr) {
    return std::nullopt;
  }
  const bool safe = Policy().safe_stars;
  if (safe && ceiling > 22) {
    bool unfinished_under_22 = false;
    for (const std::pair<const EquipSlot, const EquipInstance*>& worn :
         state.character.equipped(kBossGear)) {
      const EquipInstance* piece = worn.second;
      if (!piece->CanStarForce() ||
          piece->equip_state().remaining_upgrade_slots() > 0) {
        continue;
      }
      const int cap = std::min(
          plan_.star_ceiling,
          EquipTabItem::MaxStarsForLevel(piece->prototype().required_level()));
      if (cap >= 22 && piece->stars() < 22) {
        if (piece->stars() < 15 || plan_.free_star_replacement) {
          unfinished_under_22 = true;
          break;
        }
        const double extra = trace_restore_ != nullptr
                                 ? trace_restore_->AvailableRestores(
                                       piece->prototype(), state.equip_sets)
                                 : 0.0;
        const double piece_copies =
            CopiesFor(state, piece->prototype()) + extra;
        if (piece_copies >= 1.0 &&
            (!Policy().unblock_23star ||
             StarForceRunTo(piece->prototype().required_level(), piece->stars(),
                            piece->stars() + 1)
                     .booms <= piece_copies)) {
          unfinished_under_22 = true;
          break;
        }
      }
    }
    if (unfinished_under_22) {
      ceiling = 22;
      if (stars >= ceiling) {
        return std::nullopt;
      }
    }
  }
  const double extra_copies = trace_restore_ != nullptr
                                  ? trace_restore_->AvailableRestores(
                                        item->prototype(), state.equip_sets)
                                  : 0.0;
  const double raw_copies = CopiesFor(state, item->prototype()) + extra_copies;
  const double copies =
      plan_.free_star_replacement
          ? std::numeric_limits<double>::infinity()
          : raw_copies +
                (safe || slot == EQUIP_SLOT_PRIMARY_WEAPON ? 0.0 : 1.0);
  double spare = plan_.free_star_replacement
                     ? 0.0
                     : static_cast<double>(SpareCost(item->prototype()));
  if (!plan_.free_star_replacement && item->prototype().shop_price() <= 0 &&
      power_per_meso() > 0.0 && (safe ? raw_copies < 1.0 : copies < 2.0)) {
    if (basis.gear == kBossGear && CanEverDestroy(item->prototype())) {
      ++pending_star_penalized_no_spare_;
    }
    const double without = PowerWith(state, basis.yard, basis.derived,
                                     Minus(basis.worn, item->stats()));
    spare = std::max(spare,
                     (basis.power - without) * basis.scale / power_per_meso());
  }
  const EquipStats now = item->StarForceStatGains(stars);
  const auto gain_fn = [&state, &basis, item, &now](int to) {
    return PowerWith(
               state, basis.yard, basis.derived,
               Plus(basis.worn, Minus(item->StarForceStatGains(to), now))) -
           basis.power;
  };
  StarRunChoice run =
      BestStarRun(level, stars, ceiling, spare, copies, gain_fn);
  if (!plan_.free_star_replacement && basis.gear == kBossGear &&
      std::isfinite(copies) && CanEverDestroy(item->prototype())) {
    const StarRunChoice uncapped =
        BestStarRun(level, stars, ceiling, spare,
                    std::numeric_limits<double>::infinity(), gain_fn);
    if (run.to == 0 && uncapped.to > 0) {
      ++pending_star_blocked_no_spare_;
    } else if (run.to > 0 && uncapped.to > run.to) {
      ++pending_star_capped_no_spare_;
    }
  }
  if (run.to == 0 || run.cost <= 0.0 ||
      run.cost >= static_cast<double>(std::numeric_limits<int64_t>::max())) {
    return std::nullopt;
  }
  if (safe && !plan_.free_star_replacement && run.to > 22 &&
      item->prototype().shop_price() <= 0 &&
      raw_copies < StarForceBoomsCovering(stars, run.to, 0.75)) {
    return std::nullopt;
  }
  // The whole run, bought through once started as a player sits at the Star
  // Force window, so one star's price is all the purse must hold to begin.
  Candidate offer;
  offer.slot = slot;
  offer.gear = basis.gear;
  offer.star = true;
  offer.star_to = run.to;
  offer.cost = static_cast<int64_t>(run.cost);
  offer.outlay =
      (safe && run.to > 22) ? 0 : static_cast<int64_t>(run.step_cost);
  offer.gain = run.gain * basis.scale;
  offer.stats = Minus(item->StarForceStatGains(run.to), now);
  return offer;
}

std::optional<GearShopper::Candidate> GearShopper::SymbolOffer(
    GameState& state, const Basis& basis, EquipSlot slot) {
  const EquipInstance* item = Worn(state, slot);
  if (item == nullptr || !IsSymbol(item->prototype())) {
    return std::nullopt;
  }
  // Meso alone can't level a symbol: the level also needs duplicates from
  // drops. So a slot short of them offers nothing, however much meso the
  // character has.
  const ms::Equip& worn = item->equip_state();
  if (!SymbolCanLevelUp(item->prototype(), worn)) {
    return std::nullopt;
  }
  int level = SymbolLevel(worn);
  Candidate offer;
  offer.slot = slot;
  offer.symbol = true;
  offer.cost = SymbolLevelUpCost(item->prototype(), level);
  if (offer.cost <= 0) {
    return std::nullopt;
  }
  // The level's value is the primary stat it adds. Its force is priced by
  // ForceRunOffer, against the target fight's brackets.
  StatField primary = PrimaryStatField(state.character.proto().job());
  EquipStats added =
      Minus(SymbolStatsFor(item->prototype(), primary, level + 1),
            SymbolStatsFor(item->prototype(), primary, level));
  offer.gain =
      PowerWith(state, basis.yard, basis.derived, Plus(basis.worn, added)) -
      basis.power;
  if (Policy().sacred_force && IsSacredSymbol(item->prototype()) &&
      !item->prototype().sacred_symbol().boss().empty() &&
      level + 1 == kMaxSacredSymbolLevel) {
    Fight fight;
    const bool aimed_boss =
        yard_.Aimed(state, &fight) &&
        fight.first == item->prototype().sacred_symbol().boss();
    offer.gain += basis.power * (aimed_boss ? kSacredMaxBossDamagePct
                                            : 0.25 * kSacredMaxBossDamagePct);
  }
  offer.stats = added;
  return offer;
}

double GearShopper::Power(GameState& state) {
  DerivedStats derived;
  EquipStats worn = WornAndGranted(state, derived);
  return PowerWith(state, yard_.For(state), derived, worn);
}

GearShopper::Basis GearShopper::FarmBasis(GameState& state, const Basis& boss,
                                          double power_per_meso) {
  Basis farm;
  farm.trace = boss.trace;
  farm.gear = kFarmGear;
  farm.derived = DerivedStatsFor(state.character, state.skills, {}, {},
                                 Activity::kFarming);
  farm.worn = TotalEquipStats(state.character, farm.derived);
  farm.yard = CrowdYardstick(boss.yard, state.character.proto().level());
  farm.power = PowerWith(state, farm.yard, farm.derived, farm.worn);
  farm.scale = 0.0;
  if (income_.rate && income_.seconds_left > 0.0 && farm.power > 0.0) {
    farm.scale =
        income_.rate(MesoBonus(farm.derived), farm.derived.item_drop_pct) *
        income_.seconds_left * power_per_meso / farm.power;
  }
  return farm;
}

void GearShopper::PieceOffers(GameState& state, const Basis& basis,
                              EquipSlot slot, std::vector<Candidate>& offers) {
  const EquipInstance* item = state.character.WornAt(basis.gear, slot);
  if (item == nullptr) {
    return;
  }
  // Read these before either offer, since both measure: trying on a scroll
  // rebuilds the character, destroying every EquipInstance in the map.
  int level = item->prototype().required_level();
  int stars = item->stars();
  int open_slots = item->equip_state().remaining_upgrade_slots();
  bool can_star = item->CanStarForce();
  std::optional<Candidate> scroll =
      ScrollOffer(state, basis, slot, level, open_slots);
  if (scroll.has_value()) {
    offers.push_back(*scroll);
  }
  if (!can_star) {
    return;
  }
  std::optional<Candidate> star = StarOffer(state, basis, slot, level, stars);
  if (star.has_value()) {
    offers.push_back(*star);
  }
}

std::optional<GearShopper::Candidate> GearShopper::ForceRunOffer(
    GameState& state, const Basis& basis) {
  Fight fight;
  if (!yard_.Aimed(state, &fight)) {
    return std::nullopt;
  }
  std::map<std::string, Boss>::const_iterator boss =
      state.bosses.find(fight.first);
  if (boss == state.bosses.end()) {
    return std::nullopt;
  }
  // Symbols are bought for the phase asking the most, the one a short
  // character is held back by longest.
  const BossDifficulty& difficulty = boss->second.difficulties(fight.second);
  int hardest = 0;
  for (int i = 1; i < difficulty.phases_size(); ++i) {
    if (PhaseSacredPower(difficulty, i) >
        PhaseSacredPower(difficulty, hardest)) {
      hardest = i;
    }
  }
  const MapForce force =
      BossForceFor(difficulty, hardest, state.character, state.skills);
  if (force.required <= 0) {
    return std::nullopt;
  }
  const bool sacred = Policy().sacred_force && force.abbreviation == "SAC";
  struct Held {
    EquipSlot slot;
    EquipPrototype proto;
    ms::Equip worn;
  };
  std::vector<Held> held;
  for (const std::pair<const EquipSlot, const EquipInstance*>& entry :
       state.character.equipped(kBossGear)) {
    const bool matches = sacred ? IsSacredSymbol(entry.second->prototype())
                                : IsArcaneSymbol(entry.second->prototype());
    if (matches) {
      held.push_back({entry.first, entry.second->prototype(),
                      entry.second->equip_state()});
    }
  }
  // The yardstick is read at a factor of 1, so every other offer's gain is
  // damage over the current factor; the run's is put in the same units.
  const double now = force.factors.damage_dealt;
  const double top =
      sacred
          ? SacredFactorsFor(force.required + 50, force.required).damage_dealt
          : ArcaneFactorsFor(force.required * 2, force.required).damage_dealt;
  const double base_boss_bonus =
      sacred ? SymbolBossDamagePct(state.character, fight.first, kBossGear)
             : 0.0;
  double boss_bonus = base_boss_bonus;
  const StatField primary = PrimaryStatField(state.character.proto().job());
  EquipStats worn = basis.worn;
  int owned = force.owned;
  double factor = now;
  Candidate run;
  run.symbol = true;
  std::optional<Candidate> best;
  auto boss_symbol_can_level = [&]() {
    if (!sacred) {
      return false;
    }
    for (const Held& symbol : held) {
      if (symbol.proto.sacred_symbol().boss() == fight.first &&
          !SymbolMaxed(symbol.proto, symbol.worn) &&
          SymbolCanLevelUp(symbol.proto, symbol.worn)) {
        return true;
      }
    }
    return false;
  };
  while (factor < top || boss_symbol_can_level()) {
    Held* cheapest = nullptr;
    int64_t price = 0;
    const bool only_boss_symbol = factor >= top;
    for (Held& symbol : held) {
      if (!SymbolCanLevelUp(symbol.proto, symbol.worn)) {
        continue;
      }
      if (only_boss_symbol &&
          symbol.proto.sacred_symbol().boss() != fight.first) {
        continue;
      }
      const int64_t cost =
          SymbolLevelUpCost(symbol.proto, SymbolLevel(symbol.worn));
      if (cost > 0 && (cheapest == nullptr || cost < price)) {
        cheapest = &symbol;
        price = cost;
      }
    }
    if (cheapest == nullptr) {
      break;
    }
    const int level = SymbolLevel(cheapest->worn);
    LevelUpSymbol(cheapest->proto, cheapest->worn);
    worn = Plus(worn, Minus(SymbolStatsFor(cheapest->proto, primary, level + 1),
                            SymbolStatsFor(cheapest->proto, primary, level)));
    owned += SymbolForce(cheapest->proto, level + 1) -
             SymbolForce(cheapest->proto, level);
    const double prev_boss_bonus = boss_bonus;
    if (sacred && cheapest->proto.sacred_symbol().boss() == fight.first &&
        SymbolMaxed(cheapest->proto, cheapest->worn)) {
      boss_bonus += kSacredMaxBossDamagePct;
    }
    if (run.symbol_run.empty()) {
      run.slot = cheapest->slot;
      run.outlay = price;
    }
    run.symbol_run.push_back(cheapest->slot);
    run.cost += price;
    const double reached =
        sacred ? SacredFactorsFor(owned, force.required).damage_dealt
               : ArcaneFactorsFor(owned, force.required).damage_dealt;
    if (reached <= factor && boss_bonus <= prev_boss_bonus) {
      continue;
    }
    factor = std::max(factor, reached);
    const double mult =
        (factor / now) * ((1.0 + boss_bonus) / (1.0 + base_boss_bonus));
    run.gain =
        PowerWith(state, basis.yard, basis.derived, worn) * mult - basis.power;
    if (!best.has_value() || run.gain / run.cost > best->gain / best->cost) {
      run.stats = Minus(worn, basis.worn);
      best = run;
    }
  }
  return best;
}

std::optional<GearShopper::Candidate> GearShopper::FarmForceRunOffer(
    GameState& state, const Basis& farm) {
  if (!Policy().sacred_force || farm.scale <= 0.0) {
    return std::nullopt;
  }
  std::map<std::string, MapData>::const_iterator map_it =
      state.maps.find(state.current_map);
  if (map_it == state.maps.end()) {
    return std::nullopt;
  }
  const MapForce force =
      MapForceFor(map_it->second, state.character, state.skills);
  if (force.abbreviation != "SAC" || force.required <= 0) {
    return std::nullopt;
  }
  struct Held {
    EquipSlot slot;
    EquipPrototype proto;
    ms::Equip worn;
  };
  std::vector<Held> held;
  for (const std::pair<const EquipSlot, const EquipInstance*>& entry :
       state.character.equipped(kBossGear)) {
    if (IsSacredSymbol(entry.second->prototype())) {
      held.push_back({entry.first, entry.second->prototype(),
                      entry.second->equip_state()});
    }
  }
  const double now = force.factors.damage_dealt;
  const double top =
      SacredFactorsFor(force.required + 50, force.required).damage_dealt;
  const StatField primary = PrimaryStatField(state.character.proto().job());
  EquipStats worn = farm.worn;
  int owned = force.owned;
  double factor = now;
  Candidate run;
  run.symbol = true;
  std::optional<Candidate> best;
  while (factor < top) {
    Held* cheapest = nullptr;
    int64_t price = 0;
    for (Held& symbol : held) {
      if (!SymbolCanLevelUp(symbol.proto, symbol.worn)) {
        continue;
      }
      const int64_t cost =
          SymbolLevelUpCost(symbol.proto, SymbolLevel(symbol.worn));
      if (cost > 0 && (cheapest == nullptr || cost < price)) {
        cheapest = &symbol;
        price = cost;
      }
    }
    if (cheapest == nullptr) {
      break;
    }
    const int level = SymbolLevel(cheapest->worn);
    LevelUpSymbol(cheapest->proto, cheapest->worn);
    worn = Plus(worn, Minus(SymbolStatsFor(cheapest->proto, primary, level + 1),
                            SymbolStatsFor(cheapest->proto, primary, level)));
    owned += SymbolForce(cheapest->proto, level + 1) -
             SymbolForce(cheapest->proto, level);
    if (run.symbol_run.empty()) {
      run.slot = cheapest->slot;
      run.outlay = price;
    }
    run.symbol_run.push_back(cheapest->slot);
    run.cost += price;
    const double reached = SacredFactorsFor(owned, force.required).damage_dealt;
    if (reached <= factor) {
      continue;
    }
    factor = reached;
    run.gain = (PowerWith(state, farm.yard, farm.derived, worn) * factor / now -
                farm.power) *
               farm.scale;
    if (!best.has_value() || run.gain / run.cost > best->gain / best->cost) {
      run.stats = Minus(worn, farm.worn);
      best = run;
    }
  }
  return best;
}

std::optional<GearShopper::Candidate> GearShopper::ConsumableOffer(
    GameState& state, const Basis& basis) {
  if (!plan_.buy_consumables) {
    return std::nullopt;
  }
  const ConsumableInfo* info =
      ConsumableInfoFor(CONSUMABLE_TYPE_OTHER_CONSUMABLES);
  if (info == nullptr || state.character.proto().level() < info->unlock_level ||
      info->permanent_price <= 0 ||
      state.character.ConsumableOwned(info->type) ||
      state.character.ConsumableActive(info->type)) {
    return std::nullopt;
  }
  state.character.ToggleConsumable(info->type);
  DerivedStats with;
  const EquipStats worn = WornAndGranted(state, with);
  const double after = PowerWith(state, basis.yard, with, worn);
  state.character.ToggleConsumable(info->type);
  if (after <= basis.power) {
    return std::nullopt;
  }
  Candidate offer;
  offer.consumable = info->type;
  offer.cost = info->permanent_price;
  offer.outlay = info->permanent_price;
  offer.gain = after - basis.power;
  return offer;
}

std::vector<GearShopper::Candidate> GearShopper::Offers(GameState& state) {
  pending_star_blocked_no_spare_ = 0;
  pending_star_capped_no_spare_ = 0;
  pending_star_penalized_no_spare_ = 0;
  Basis basis;
  basis.trace = TraceItem(state);
  basis.worn = WornAndGranted(state, basis.derived);
  basis.yard = yard_.For(state);
  basis.power = PowerWith(state, basis.yard, basis.derived, basis.worn);
  std::vector<EquipSlot> slots;
  for (const std::pair<const EquipSlot, const EquipInstance*>& entry :
       state.character.equipped(kBossGear)) {
    slots.push_back(entry.first);
  }
  std::vector<Candidate> offers;
  for (EquipSlot slot : slots) {
    std::optional<Candidate> symbol = SymbolOffer(state, basis, slot);
    if (symbol.has_value()) {
      offers.push_back(*symbol);
      continue;  // a symbol takes neither scrolls nor stars
    }
    PieceOffers(state, basis, slot, offers);
  }
  std::optional<Candidate> force_run = ForceRunOffer(state, basis);
  if (force_run.has_value()) {
    offers.push_back(*force_run);
  }
  std::optional<Candidate> consumable = ConsumableOffer(state, basis);
  if (consumable.has_value()) {
    offers.push_back(*consumable);
  }
  // Farm, split and cube offers come after the rest, which set what a meso is
  // worth. They pay in income, and only that rate lets it rank against damage.
  double max_reachable_over22 = std::numeric_limits<double>::infinity();
  bool flush_endgame = false;
  if (Policy().roi_budget && income_.rate && income_.seconds_left >= 0.0) {
    const int64_t spendable_now =
        std::max<int64_t>(0, state.character.meso() - meso_reserve_);
    const DerivedStats farm_stats = DerivedStatsFor(
        state.character, state.skills, {}, {}, Activity::kFarming);
    const double remaining_income =
        income_.rate(MesoBonus(farm_stats), farm_stats.item_drop_pct) *
        income_.seconds_left;
    max_reachable_over22 =
        static_cast<double>(spendable_now) + 1.5 * remaining_income;
    flush_endgame = income_.seconds_left <= 5.0 * 86400.0;
  }
  double best = 0.0;
  for (const Candidate& offer : offers) {
    if (offer.cost <= 0) {
      continue;
    }
    if (Policy().roi_budget && offer.star && offer.star_to > 22) {
      const int64_t need = offer.outlay > 0 ? offer.outlay : offer.cost;
      if (static_cast<double>(need) > max_reachable_over22) {
        continue;
      }
    }
    best = std::max(best, static_cast<double>(offer.gain) / offer.cost);
  }
  // What a meso buys elsewhere is what a roll costs in power, so it sets where
  // cubing stops. Set before the splits, whose price is a cube run.
  double cube_rate = best;
  if (Policy().roi_budget && !flush_endgame && slot_rate_.has_value()) {
    cube_rate = std::max(cube_rate, *slot_rate_ * 0.5);
  }
  income_.power_per_meso = cube_rate;
  const Basis farm = FarmBasis(state, basis, cube_rate);
  if (farm.scale > 0.0) {
    std::vector<EquipSlot> farm_only;
    for (const std::pair<const EquipSlot, const EquipInstance*>& entry :
         state.character.equipped(kFarmGear)) {
      if (state.character.WornAt(kBossGear, entry.first) != entry.second) {
        farm_only.push_back(entry.first);
      }
    }
    for (EquipSlot slot : farm_only) {
      if (Policy().roi_budget) {
        const EquipInstance* fpiece = state.character.WornAt(kFarmGear, slot);
        if (fpiece != nullptr && fpiece->stars() >= 10) {
          continue;
        }
      }
      PieceOffers(state, farm, slot, offers);
    }
    if (!splits_.has_value()) {
      splits_ = SplitOffers(state, farm);
    }
    offers.insert(offers.end(), splits_->begin(), splits_->end());
    std::optional<Candidate> farm_force = FarmForceRunOffer(state, farm);
    if (farm_force.has_value()) {
      offers.push_back(*farm_force);
    }
  }
  std::vector<Candidate> cubes = CubeOffers(state, cube_rate);
  std::vector<Candidate> flames = FlameOffers(state, cube_rate);
  if (Policy().roi_budget) {
    double all_best = best;
    for (const Candidate& offer : cubes) {
      if (offer.cost > 0) {
        all_best = std::max(all_best, offer.gain / offer.cost);
      }
    }
    for (const Candidate& offer : flames) {
      if (offer.cost > 0) {
        all_best = std::max(all_best, offer.gain / offer.cost);
      }
    }
    if (all_best > cube_rate * 1.5) {
      cubes = CubeOffers(state, all_best);
      flames = FlameOffers(state, all_best);
    }
    income_.power_per_meso = std::max(cube_rate, all_best);
  }
  offers.insert(offers.end(), cubes.begin(), cubes.end());
  offers.insert(offers.end(), flames.begin(), flames.end());
  if (Policy().sacred_force && income_.rate && income_.seconds_left > 0.0) {
    double grand_rate = best;
    for (const Candidate& offer : offers) {
      if (offer.cost > 0) {
        grand_rate = std::max(grand_rate, offer.gain / offer.cost);
      }
    }
    if (grand_rate <= 0.0 && slot_rate_.has_value()) {
      grand_rate = *slot_rate_;
    }
    const double base_meso = MesoBonus(farm.derived);
    const double base_drop = farm.derived.item_drop_pct;
    const double before_rate = income_.rate(base_meso, base_drop);
    for (Candidate& offer : offers) {
      if (!offer.symbol || !offer.symbol_run.empty()) {
        continue;
      }
      const EquipInstance* item = Worn(state, offer.slot);
      if (item == nullptr || !IsGrandSacredSymbol(item->prototype())) {
        continue;
      }
      const int level = SymbolLevel(item->equip_state());
      const double d_meso = GrandSymbolMesoPct(item->prototype(), level + 1) -
                            GrandSymbolMesoPct(item->prototype(), level);
      const double d_drop = GrandSymbolDropPct(item->prototype(), level + 1) -
                            GrandSymbolDropPct(item->prototype(), level);
      const double after_rate = income_.rate(
          std::min(base_meso + d_meso, kMesoHardCap), base_drop + d_drop);
      const double extra_meso =
          std::max(0.0, after_rate - before_rate) * income_.seconds_left;
      if (extra_meso > 0.0) {
        offer.gain += extra_meso * (grand_rate > 0.0 ? grand_rate : 1.0);
      }
    }
  }
  double elsewhere = 0.0;
  for (const Candidate& offer : offers) {
    if (offer.scroll == nullptr && offer.cost > 0) {
      if (Policy().roi_budget && offer.star && offer.star_to > 22) {
        const int64_t need = offer.outlay > 0 ? offer.outlay : offer.cost;
        if (static_cast<double>(need) > max_reachable_over22) {
          continue;
        }
      }
      elsewhere = std::max(elsewhere, offer.gain / offer.cost);
    }
  }
  slot_rate_ = elsewhere;
  return offers;
}

std::vector<GearShopper::Candidate> GearShopper::SplitOffers(
    GameState& state, const Basis& farm) {
  std::vector<Candidate> offers;
  if (!plan_.cubes) {
    return offers;  // a bare copy is only worth the meso line cubed onto it
  }
  std::vector<std::pair<EquipSlot, std::string>> shared;
  std::set<std::string> seen;
  for (const std::pair<const EquipSlot, const EquipInstance*>& entry :
       state.character.equipped(kBossGear)) {
    const EquipPrototype& proto = entry.second->prototype();
    if (SharesFarmPiece(state.character, entry.first) &&
        entry.second->CanCube() && seen.insert(proto.name()).second &&
        (proto.shop_price() > 0 ||
         SparesInBag(state.character, proto.name()) > 0)) {
      shared.push_back({entry.first, proto.name()});
    }
  }
  if (shared.empty()) {
    return offers;
  }
  // Every trial ends by putting this back, which destroys every EquipInstance
  // the character held; nothing below keeps one across a trial.
  const Character before = state.character.ToProto();
  for (const std::pair<EquipSlot, std::string>& piece : shared) {
    const EquipPrototype proto =
        state.character.WornAt(kBossGear, piece.first)->prototype();
    const int64_t copy = SpareCost(proto);
    if (SparesInBag(state.character, piece.second) == 0 &&
        !state.character.Buy(proto, 1)) {
      continue;
    }
    const EquipSlot at = SplitFarmPiece(state.character, piece.first);
    if (at != EQUIP_SLOT_UNSPECIFIED) {
      DerivedStats derived = DerivedStatsFor(state.character, state.skills, {},
                                             {}, Activity::kFarming);
      const double lost =
          (farm.power - PowerWith(state, farm.yard, derived,
                                  TotalEquipStats(state.character, derived))) *
          farm.scale;
      CubeProgram run = BestMainCubeProgram(state, at);
      if (run.worth() && run.gain > lost) {
        Candidate offer;
        offer.slot = piece.first;
        offer.split = true;
        offer.cost = copy + run.cost;
        offer.gain = run.gain - lost;
        offers.push_back(offer);
      }
    }
    state.character.RestoreFrom(before, state.equips, state.items);
  }
  return offers;
}

// Whether `cube` is on the shelf at the character's level. The sim plays one
// character, so its level is the account's.
bool OnShelf(const GameState& state, CubeType cube) {
  return state.character.proto().level() >= UnlockLevel(CubeFeature(cube));
}

CubeProgram GearShopper::BestMainCubeProgram(const GameState& state,
                                             EquipSlot slot) {
  const CubeBasis basis = CubeBasisFor(state, yard_.For(state));
  CubeProgram best;
  for (const Cube& shelf : kCubes) {
    if (shelf.track != PotentialTrack::kMain || !OnShelf(state, shelf.type)) {
      continue;
    }
    CubeProgram run = BestCubeProgram(state, basis, kFarmGear, slot, shelf.type,
                                      income_, rng_, plan_.samples);
    if (run.worth() &&
        (!best.worth() || run.gain * best.cost > best.gain * run.cost)) {
      best = run;
    }
  }
  return best;
}

// Cubing has its own unlock level and its own pass, since every candidate is
// priced against one CubeBasis, which needs a rebuild.
std::vector<GearShopper::Candidate> GearShopper::CubeOffers(GameState& state,
                                                            double best) {
  std::vector<Candidate> offers;
  if (!plan_.cubes ||
      state.character.proto().level() < UnlockLevel(Feature::kPotential)) {
    return offers;
  }
  // Stored so the keep decision uses the same value as the pricing.
  income_.power_per_meso = best;
  CubeBasis basis = CubeBasisFor(state, yard_.For(state));
  // Every piece boss fights wear, then every farm piece they don't.
  std::vector<std::pair<StatPreset, EquipSlot>> pieces;
  for (const std::pair<const EquipSlot, const EquipInstance*>& entry :
       state.character.equipped(kBossGear)) {
    pieces.push_back({kBossGear, entry.first});
  }
  for (const std::pair<const EquipSlot, const EquipInstance*>& entry :
       state.character.equipped(kFarmGear)) {
    if (state.character.WornAt(kBossGear, entry.first) != entry.second) {
      pieces.push_back({kFarmGear, entry.first});
    }
  }
  std::vector<std::pair<std::pair<StatPreset, EquipSlot>, const Cube*>> runs;
  for (const std::pair<StatPreset, EquipSlot>& piece : pieces) {
    const EquipInstance* item =
        state.character.WornAt(piece.first, piece.second);
    if (item == nullptr || !item->CanCube()) {
      continue;
    }
    for (const Cube& shelf : kCubes) {
      if (OnShelf(state, shelf.type)) {
        runs.push_back({piece, &shelf});
      }
    }
  }
  // Each program only reads the character, so they're priced side by side;
  // sampling draws from the one generator, so it keeps to this thread.
  std::vector<CubeProgram> programs(runs.size());
  const auto price = [&](int i) {
    programs[i] =
        BestCubeProgram(state, basis, runs[i].first.first, runs[i].first.second,
                        runs[i].second->type, income_, rng_, plan_.samples);
  };
  if (plan_.samples > 0) {
    for (int i = 0; i < static_cast<int>(runs.size()); ++i) {
      price(i);
    }
  } else {
    ParallelFor(static_cast<int>(runs.size()), price);
  }
  for (std::size_t i = 0; i < runs.size(); ++i) {
    const std::pair<StatPreset, EquipSlot>& piece = runs[i].first;
    const Cube& shelf = *runs[i].second;
    const CubeProgram& run = programs[i];
    if (!run.worth()) {
      continue;
    }
    Candidate offer;
    offer.slot = piece.second;
    offer.gear = piece.first;
    offer.cube = true;
    offer.cube_type = shelf.type;
    offer.cube_program = run;
    // Price and value the whole run, so a slot needing a dozen rolls is
    // ranked on the dozen's cost. The run stops where the purse does: a
    // choosing cube keeps the best so far, so one cube is enough to start,
    // but a replacing one would be left on its last roll, so the purse must
    // hold the whole run.
    offer.cost = run.cost;
    offer.outlay = shelf.choose ? shelf.cost : 0;
    offer.gain = run.gain;
    offers.push_back(offer);
  }
  return offers;
}

std::vector<GearShopper::Candidate> GearShopper::FlameOffers(GameState& state,
                                                             double best) {
  std::vector<Candidate> offers;
  if (!plan_.flames ||
      state.character.proto().level() < UnlockLevel(Feature::kFlame)) {
    return offers;
  }
  const CubeBasis basis = CubeBasisFor(state, yard_.For(state));
  std::vector<EquipSlot> slots;
  for (const std::pair<const EquipSlot, const EquipInstance*>& entry :
       state.character.equipped(kBossGear)) {
    if (entry.second->CanFlame()) {
      slots.push_back(entry.first);
    }
  }
  std::vector<std::pair<EquipSlot, const Flame*>> runs;
  for (EquipSlot slot : slots) {
    for (const Flame& shelf : kFlames) {
      runs.push_back({slot, &shelf});
    }
  }
  // Side by side unless sampling, as CubeOffers.
  std::vector<FlameProgram> programs(runs.size());
  const auto price = [&](int i) {
    programs[i] =
        BestFlameProgram(state, basis, runs[i].first, runs[i].second->type,
                         best, rng_, plan_.samples);
  };
  if (plan_.samples > 0) {
    for (int i = 0; i < static_cast<int>(runs.size()); ++i) {
      price(i);
    }
  } else {
    ParallelFor(static_cast<int>(runs.size()), price);
  }
  for (std::size_t i = 0; i < runs.size(); ++i) {
    const EquipSlot slot = runs[i].first;
    const Flame& shelf = *runs[i].second;
    const FlameProgram& run = programs[i];
    if (!run.worth()) {
      continue;
    }
    Candidate offer;
    offer.slot = slot;
    offer.flame = true;
    offer.flame_type = shelf.type;
    offer.flame_program = run;
    offer.cost = run.cost;
    offer.outlay = shelf.choose ? shelf.cost : 0;  // as CubeOffers' cubes
    offer.gain = run.gain;
    offers.push_back(offer);
  }
  return offers;
}

std::vector<GearShopper::Candidate> GearShopper::Shelf(GameState& state) {
  std::vector<Candidate> offers = Offers(state);
  // Compare by cross-multiplying rather than dividing, so candidates within
  // rounding of each other still sort by value.
  std::sort(offers.begin(), offers.end(),
            [](const Candidate& a, const Candidate& b) {
              return a.gain * b.cost > b.gain * a.cost;
            });
  return offers;
}

bool GearShopper::BuyBest(GameState& state, GearSpend& spend) {
  return BuyFrom(state, Shelf(state), spend) != nullptr;
}

const GearShopper::Candidate* GearShopper::BuyFrom(
    GameState& state, const std::vector<Candidate>& offers, GearSpend& spend) {
  // Move down the list when an offer is refused. One piece's refusal shouldn't
  // stop buying for every other piece. It once did, and a full Etc tab silently
  // ended shopping for the rest of the run.
  const int64_t spendable =
      std::max<int64_t>(0, state.character.meso() - meso_reserve_);
  int64_t max_save_target = 0;
  if (Policy().roi_budget && income_.rate &&
      income_.seconds_left > 5.0 * 86400.0) {
    const DerivedStats farm = DerivedStatsFor(state.character, state.skills, {},
                                              {}, Activity::kFarming);
    const double per_sec = income_.rate(MesoBonus(farm), farm.item_drop_pct);
    max_save_target = std::min<int64_t>(
        40'000'000'000LL,
        std::max<int64_t>(0, static_cast<int64_t>(per_sec * 86400.0 * 3.0)));
  }
  double top_blocked_rate = 0.0;
  for (const Candidate& offer : offers) {
    if (offer.gain <= 0.0 || offer.cost <= 0) {
      continue;
    }
    const int64_t need = offer.outlay > 0 ? offer.outlay : offer.cost;
    const double rate = offer.gain / static_cast<double>(offer.cost);
    if (need > spendable) {
      ++spend.meso_refused_offers;
      if (offer.consumable != CONSUMABLE_TYPE_UNSPECIFIED) {
        // Every offer above this one already had its turn; hold back strictly
        // lower-ROI offers below so the purse saves for this permanent unlock.
        return nullptr;
      }
      const bool over22_star = offer.star && offer.star_to > 22;
      if (Policy().roi_budget && !over22_star && need <= max_save_target) {
        top_blocked_rate = std::max(top_blocked_rate, rate);
      }
      continue;
    }
    if (Policy().roi_budget && top_blocked_rate > 0.0 &&
        rate < 0.5 * top_blocked_rate) {
      return nullptr;
    }
    if (plan_.max_rolls_per_offer > 0 && IsCapped(capped_this_pass_, offer)) {
      continue;
    }
    if (BuyOffer(state, offer, spend)) {
      return &offer;
    }
  }
  return nullptr;
}

// Rolls `program`'s run through: a replacing cube's roll always goes on, a
// choosing cube's when the run's rule would rather be there, and rolling stops
// where the rule does or the purse runs dry. A player cubes a piece until it's
// good enough rather than weighing the whole shelf between cubes.
//
// A replacing run that could no longer pay for a whole run settles for any roll
// ahead of where it began: run dry, it is left on its last roll, and on one
// save that took 10% off boss damage.
bool GearShopper::BuyCube(GameState& state, EquipSlot slot, StatPreset gear,
                          CubeType cube, const CubeProgram& program,
                          GearSpend& spend) {
  // Read before the first cube, since the run is valued against the piece as
  // it is now and every roll changes it.
  const CubeRun run(state, yard_.For(state), gear, slot, cube, income_,
                    program);
  const Cube& shelf = CubeOf(cube);
  const int which = static_cast<int>(cube);
  const bool farm =
      gear == kFarmGear && state.character.WornAt(kBossGear, slot) !=
                               state.character.WornAt(kFarmGear, slot);
  bool bought = false;
  int rolls = 0;
  do {
    RefillUnlimitedMeso(state.character, plan_.unlimited_meso, spend);
    if (state.character.meso() - shelf.cost < meso_reserve_) {
      break;
    }
    std::optional<Potential> rolled = state.character.BuyCube(slot, cube, gear);
    if (!rolled.has_value()) {
      break;  // refused for meso or by the item
    }
    bought = true;
    ++rolls;
    spend.cubes += shelf.cost;
    ++spend.cubes_bought;
    ++spend.bought_by_cube[which];
    spend.farm_cubes_bought += farm;
    if (!shelf.choose || run.Takes(state, *rolled)) {
      state.character.TakePotential(slot, shelf.track, *rolled, gear);
      ++spend.cubes_kept;
      ++spend.kept_by_cube[which];
      spend.farm_cubes_kept += farm;
    }
    if (plan_.max_rolls_per_offer > 0 && rolls >= plan_.max_rolls_per_offer &&
        run.Continues(state)) {
      ++spend.roll_cap_hits;
      capped_this_pass_.push_back(OfferCapKey(
          slot, gear, shelf.track == PotentialTrack::kMain ? 1 : 2));
      break;
    }
  } while (run.Continues(state) &&
           !(!shelf.choose &&
             state.character.meso() - meso_reserve_ < program.cost &&
             run.Ahead(state)));
  return bought;
}

// Rolls `program`'s run through as BuyCube does: Burning's roll always goes on,
// Black's when it beats what the piece holds, and a Burning run short of meso
// settles as a replacing cube's does.
bool GearShopper::BuyFlame(GameState& state, EquipSlot slot, FlameType flame,
                           const FlameProgram& program, GearSpend& spend) {
  const FlameRun run(state, yard_.For(state), slot, program);
  const Flame& shelf = FlameOf(flame);
  const int which = static_cast<int>(flame);
  bool bought = false;
  int rolls = 0;
  do {
    RefillUnlimitedMeso(state.character, plan_.unlimited_meso, spend);
    if (state.character.meso() - shelf.cost < meso_reserve_) {
      break;
    }
    const EquipInstance* item = state.character.WornAt(kBossGear, slot);
    if (item == nullptr) {
      break;
    }
    std::optional<FlameLines> rolled = state.character.BuyFlame(
        slot, flame, item->equip_state().flame(), kBossGear);
    if (!rolled.has_value()) {
      break;  // refused for meso or by the item
    }
    bought = true;
    ++rolls;
    spend.flames += shelf.cost;
    ++spend.bought_by_flame[which];
    ++spend.flames_by_slot[slot][which];
    if (!shelf.choose || run.Takes(state, *rolled)) {
      state.character.TakeFlame(slot, *rolled, kBossGear);
      ++spend.kept_by_flame[which];
    }
    if (plan_.max_rolls_per_offer > 0 && rolls >= plan_.max_rolls_per_offer &&
        run.Continues(state)) {
      ++spend.roll_cap_hits;
      capped_this_pass_.push_back(OfferCapKey(slot, kBossGear, 3));
      break;
    }
  } while (run.Continues(state) &&
           !(!shelf.choose &&
             state.character.meso() - meso_reserve_ < program.cost &&
             run.Ahead(state)));
  return bought;
}

bool GearShopper::BuyScroll(GameState& state, const Candidate& candidate,
                            GearSpend& spend) {
  const ItemPrototype* trace = TraceItem(state);
  const EquipInstance* item =
      state.character.WornAt(candidate.gear, candidate.slot);
  if (trace == nullptr || item == nullptr) {
    return false;
  }
  const int level = item->prototype().required_level();
  const int traces = TraceCost(*candidate.scroll, level);
  const int slates =
      candidate.slate == nullptr ? 0 : TraceCost(*candidate.slate, level);
  // A grind attempts only with the meso for the slate a failure needs, so a
  // short purse leaves the slot open rather than spent.
  bool bought = false;
  while (true) {
    RefillUnlimitedMeso(state.character, plan_.unlimited_meso, spend);
    if (state.character.meso() - meso_reserve_ <
        static_cast<int64_t>(traces + slates) * trace->shop_price()) {
      break;
    }
    if (!state.character.Buy(*trace, traces) ||
        !state.character.SpendItem(kSpellTraceName, traces)) {
      return bought;  // the bag refused them, not a lack of meso
    }
    spend.scrolls += static_cast<int64_t>(traces) * trace->shop_price();
    bought = true;
    const ScrollOutcome outcome = state.character.ScrollEquipped(
        candidate.slot, *candidate.scroll, candidate.gear);
    if (outcome != kScrollFail || candidate.slate == nullptr) {
      ++spend.slots_filled;
      return true;
    }
    if (!state.character.Buy(*trace, slates) ||
        !state.character.SpendItem(kSpellTraceName, slates)) {
      return true;
    }
    spend.scrolls += static_cast<int64_t>(slates) * trace->shop_price();
    state.character.ScrollEquipped(candidate.slot, *candidate.slate,
                                   candidate.gear);
  }
  return bought;
}

// Attempts until the star lands or meso runs out. The offer's price was the
// expected cost; this is the actual cost, and one run isn't the average.
bool GearShopper::BuyStar(GameState& state, EquipSlot slot, StatPreset gear,
                          int to, GearSpend& spend) {
  // A farm-only piece is the first preset's own, like everything it wears.
  const StatPreset owner =
      gear == kFarmGear ? kFarmGear : OwnerOf(state.character, slot);
  const EquipInstance* item = Owned(state.character, owner, slot);
  const int before = item == nullptr ? 0 : item->stars();
  // Copy the prototype: a boom destroys the EquipInstance, and recovery needs
  // to know what was lost.
  EquipPrototype proto = item == nullptr ? EquipPrototype() : item->prototype();
  int rolls = 0;
  while (true) {
    RefillUnlimitedMeso(state.character, plan_.unlimited_meso, spend);
    item = Owned(state.character, owner, slot);
    if (item == nullptr) {
      // The last attempt destroyed it. The trace plus a spare copy rebuilds the
      // piece, several stars lower with its scrolls intact, and the run
      // continues from there. That loop is what the offer's price solved.
      if (!RecoverBoom(state, owner, proto, spend)) {
        ++spend.booms_unrecovered_no_spare;
        const bool can_afford_shop =
            proto.shop_price() > 0 &&
            state.character.meso() >= proto.shop_price();
        const bool has_nonshop_spare =
            proto.shop_price() <= 0 && CopiesFor(state, proto) >= 1.0;
        if (state.character.inventory().full() &&
            (can_afford_shop || has_nonshop_spare)) {
          ++spend.booms_unrecovered_bag_full;
        }
        const bool already_waiting = std::any_of(
            waiting_.begin(), waiting_.end(),
            [owner, &proto](const std::pair<StatPreset, EquipPrototype>& w) {
              return w.first == owner && w.second.name() == proto.name();
            });
        if (!already_waiting) {
          waiting_.push_back({owner, proto});
        }
        break;
      }
      continue;
    }
    if (item->stars() >= to) {
      break;
    }
    if (plan_.max_rolls_per_offer > 0 && rolls >= plan_.max_rolls_per_offer) {
      ++spend.roll_cap_hits;
      capped_this_pass_.push_back(OfferCapKey(slot, gear, 0));
      break;
    }
    // The run is priced on average booms, and a run can boom more. On the
    // weapon a boom with no copy to rebuild from ends every fight that would
    // earn one, so it stops short of any attempt that could.
    if (!plan_.free_star_replacement &&
        (slot == EQUIP_SLOT_PRIMARY_WEAPON ||
         (Policy().safe_stars && item->prototype().shop_price() <= 0)) &&
        EquipInstance::RateAt(item->stars()).destroy > 0 &&
        CopiesFor(state, item->prototype()) +
                (trace_restore_ != nullptr
                     ? trace_restore_->AvailableRestores(item->prototype(),
                                                         state.equip_sets)
                     : 0.0) <
            1.0) {
      if (slot == EQUIP_SLOT_PRIMARY_WEAPON) {
        ++spend.weapon_star_stops_no_spare;
      }
      break;
    }
    int64_t attempt =
        StarForceCost(item->prototype().required_level(), item->stars());
    if (attempt <= 0 || attempt > state.character.meso() - meso_reserve_) {
      break;
    }
    StarForceOutcome outcome = state.character.StarForceEquipped(slot, owner);
    if (outcome == kStarForceNoMeso) {
      break;
    }
    ++rolls;
    ++spend.star_attempts;
    spend.star_fails += outcome == kStarForceFail ? 1 : 0;
    spend.star_destroys += outcome == kStarForceDestroy ? 1 : 0;
    spend.stars += attempt;
  }
  item = Owned(state.character, owner, slot);
  if (item != nullptr && item->stars() > before) {
    spend.stars_gained += item->stars() - before;
  }
  return true;
}

bool GearShopper::BuySymbol(GameState& state, EquipSlot slot,
                            GearSpend& spend) {
  const EquipInstance* item = Worn(state, slot);
  if (item == nullptr) {
    return false;
  }
  int64_t cost =
      SymbolLevelUpCost(item->prototype(), SymbolLevel(item->equip_state()));
  if (state.character.meso() - cost < meso_reserve_ ||
      !state.character.LevelUpSymbol(slot, kBossGear)) {
    return false;
  }
  spend.symbols += cost;
  ++spend.symbol_levels;
  return true;
}

bool GearShopper::BuySymbolRun(GameState& state,
                               const std::vector<EquipSlot>& run,
                               GearSpend& spend) {
  int bought = 0;
  for (EquipSlot slot : run) {
    if (!BuySymbol(state, slot, spend)) {
      break;
    }
    ++bought;
  }
  return bought > 0;
}

bool GearShopper::BuySplit(GameState& state, EquipSlot slot, GearSpend& spend) {
  const EquipInstance* worn = state.character.WornAt(kBossGear, slot);
  if (worn == nullptr) {
    return false;
  }
  const EquipPrototype proto = worn->prototype();
  const bool bought = SparesInBag(state.character, proto.name()) == 0;
  if (bought && (state.character.meso() - proto.shop_price() < meso_reserve_ ||
                 !state.character.Buy(proto, 1))) {
    return false;
  }
  if (SplitFarmPiece(state.character, slot) == EQUIP_SLOT_UNSPECIFIED) {
    return false;
  }
  spend.copies += bought ? proto.shop_price() : 0;
  ++spend.farm_splits;
  splits_.reset();
  return true;
}

bool GearShopper::BuyConsumableOffer(GameState& state, ConsumableType type,
                                     GearSpend& spend) {
  const ConsumableInfo* info = ConsumableInfoFor(type);
  if (info == nullptr || info->permanent_price <= 0 ||
      state.character.meso() - info->permanent_price < meso_reserve_ ||
      !state.character.BuyConsumable(type)) {
    return false;
  }
  if (!state.character.ConsumableActive(type)) {
    state.character.ToggleConsumable(type);
  }
  spend.consumable_unlocks += info->permanent_price;
  return true;
}

bool GearShopper::BuyOffer(GameState& state, const Candidate& candidate,
                           GearSpend& spend) {
  if (candidate.consumable != CONSUMABLE_TYPE_UNSPECIFIED) {
    return BuyConsumableOffer(state, candidate.consumable, spend);
  }
  if (candidate.split) {
    return BuySplit(state, candidate.slot, spend);
  }
  const bool boss = candidate.gear == kBossGear;
  const double power = boss ? Power(state) : 0.0;
  auto quote = [&](int64_t paid) {
    RunQuotes run{1, candidate.cost, paid};
    if (boss) {
      run.quoted_gain = candidate.gain;
      run.gained = Power(state) - power;
    }
    return run;
  };
  if (candidate.cube) {
    const int64_t before = spend.cubes;
    const bool bought =
        BuyCube(state, candidate.slot, candidate.gear, candidate.cube_type,
                candidate.cube_program, spend);
    spend.cube_quotes.Add(quote(spend.cubes - before));
    return bought;
  }
  if (candidate.flame) {
    const int64_t before = spend.flames;
    const bool bought = BuyFlame(state, candidate.slot, candidate.flame_type,
                                 candidate.flame_program, spend);
    spend.flame_quotes.Add(quote(spend.flames - before));
    return bought;
  }
  if (!candidate.symbol_run.empty()) {
    return BuySymbolRun(state, candidate.symbol_run, spend);
  }
  if (candidate.symbol) {
    return BuySymbol(state, candidate.slot, spend);
  }
  if (!candidate.star) {
    return BuyScroll(state, candidate, spend);
  }
  const int64_t before = spend.stars + spend.replacements;
  const bool bought =
      BuyStar(state, candidate.slot, candidate.gear, candidate.star_to, spend);
  spend.star_quotes.Add(quote(spend.stars + spend.replacements - before));
  return bought;
}

bool GearShopper::RecoverBoom(GameState& state, StatPreset owner,
                              const EquipPrototype& proto, GearSpend& spend) {
  int trace_index = -1;
  int spare_index = -1;
  auto scan_bag = [&]() {
    trace_index = -1;
    spare_index = -1;
    const InventoryInstance& bag = state.character.inventory();
    for (int i = 0; i < bag.size() && (trace_index < 0 || spare_index < 0);
         ++i) {
      if (bag[i].prototype().name() != proto.name()) {
        continue;
      }
      // A trace returns null from equip_instance, which tells the two apart:
      // one is what was lost, the other is what restores it.
      if (bag.equip_instance(i) == nullptr) {
        trace_index = trace_index < 0 ? i : trace_index;
      } else {
        spare_index = spare_index < 0 ? i : spare_index;
      }
    }
  };
  scan_bag();
  if (trace_index < 0) {
    return false;
  }
  if (plan_.free_star_replacement) {
    const bool bag_full = state.character.inventory().full();
    const bool had_spare = spare_index >= 0 || CopiesFor(state, proto) >= 1.0;
    state.character.RecoverTraceInPlace(trace_index);
    ++spend.booms;
    ++spend.free_replacements;
    if (!had_spare) {
      ++spend.free_replacements_no_spare;
    }
    if (bag_full) {
      ++spend.free_replacements_bag_full;
    }
    return state.character.Equip(trace_index, owner);
  }
  if (Policy().fix_bag_overflow && spare_index < 0 &&
      state.character.inventory().full()) {
    // Free bag room before withdrawing or buying a spare so a full bag never
    // blocks recovery of a boomed piece.
    SellSpares(state, spend);
    while (state.character.inventory().full()) {
      bool moved = false;
      for (int i = 0; i < state.character.inventory().size(); ++i) {
        if (state.character.inventory().equip_instance(i) != nullptr &&
            Deposit(state, i)) {
          moved = true;
          break;
        }
      }
      if (!moved) {
        break;
      }
    }
    scan_bag();
    if (trace_index < 0) {
      return false;
    }
  }
  if (spare_index < 0 && WithdrawSpare(state, proto.name())) {
    spare_index = state.character.inventory().size() - 1;
  }
  if (spare_index < 0 && Policy().safe_stars && OpenBoxSpare(state, proto)) {
    spare_index = state.character.inventory().size() - 1;
  }
  const bool held = spare_index >= 0;
  if (spare_index < 0) {
    const TokenPrice* token =
        proto.shop_price() > 0 ? nullptr : PayablePrice(state, proto);
    const bool bought =
        token != nullptr
            ? state.character.BuyWithToken(proto, token->token_item(),
                                           state.items.at(token->token_item()),
                                           1)
            : proto.shop_price() > 0 && state.character.Buy(proto, 1);
    if (!bought) {
      // Only invoke Core/Trace Restoration when no real spare sits in the bank
      // and no affordable token/meso spare was merely blocked by a full bag
      // (so bag-overflow failures are not masked as spare relief).
      if (trace_restore_ != nullptr) {
        const bool bag_full = state.character.inventory().full();
        const bool bag_blocked =
            bag_full &&
            (SparesInBank(state, proto.name()) > 0 || token != nullptr ||
             (proto.shop_price() > 0 &&
              state.character.meso() >= proto.shop_price()));
        if (bag_blocked) {
          ++trace_restore_->skipped_bag_blocked;
        } else if (SparesInBank(state, proto.name()) == 0 &&
                   trace_restore_->ConsumeRestore(proto, state.equip_sets)) {
          if (bag_full) {
            ++trace_restore_->restored_while_bag_full;
          }
          state.character.RecoverTraceFree(trace_index);
          ++spend.booms;
          return state.character.Equip(state.character.inventory().size() - 1,
                                       owner);
        }
      }
      return false;
    }
    spend.replacements += proto.shop_price();
    spare_index = state.character.inventory().size() - 1;
  }
  state.character.RecoverTrace(trace_index, spare_index);
  ++spend.booms;
  if (held) {
    ++spend.held_spares_used[proto.name()];
  }
  // RecoverTrace appends the restored piece, which is what goes back on.
  return state.character.Equip(state.character.inventory().size() - 1, owner);
}

int GearShopper::waiting_with_spare_count(const GameState& state) const {
  int count = 0;
  for (const std::pair<StatPreset, EquipPrototype>& entry : waiting_) {
    if (entry.second.shop_price() > 0 ||
        CopiesFor(state, entry.second) >= 1.0) {
      ++count;
    }
  }
  return count;
}

namespace {

bool IsWaitingStale(const CharacterInstance& character, StatPreset owner,
                    const EquipPrototype& proto) {
  if (!HasTraceInBag(character, proto.name())) {
    return true;
  }
  int min_owner_level = std::numeric_limits<int>::max();
  for (EquipSlot fam : SlotFamily(proto.equip_slot())) {
    const EquipInstance* worn = Owned(character, owner, fam);
    min_owner_level =
        std::min(min_owner_level,
                 worn == nullptr ? 0 : worn->prototype().required_level());
  }
  if (min_owner_level != std::numeric_limits<int>::max() &&
      proto.required_level() < min_owner_level) {
    return true;
  }
  const InventoryInstance& bag = character.inventory();
  int best_trace_recovery = -1;
  for (int i = 0; i < bag.size(); ++i) {
    if (bag.equip_instance(i) == nullptr &&
        bag[i].prototype().name() == proto.name()) {
      best_trace_recovery = std::max(
          best_trace_recovery, EquipInstance::RecoveryStars(bag[i].stars()));
    }
  }
  for (EquipSlot fam : SlotFamily(proto.equip_slot())) {
    const EquipInstance* worn = Owned(character, owner, fam);
    if (worn != nullptr && worn->prototype().name() == proto.name() &&
        worn->stars() >= best_trace_recovery) {
      return true;
    }
  }
  return false;
}

}  // namespace

GearSpend GearShopper::RecoverWaiting(GameState& state) {
  GearSpend spend;
  RecoverWaiting(state, spend);
  life_.Add(spend);
  return spend;
}

void GearShopper::RecoverWaiting(GameState& state, GearSpend& spend) {
  for (auto it = waiting_.begin(); it != waiting_.end();) {
    if (IsWaitingStale(state.character, it->first, it->second)) {
      it = waiting_.erase(it);
    } else if (RecoverBoom(state, it->first, it->second, spend)) {
      it = waiting_.erase(it);
    } else {
      ++it;
    }
  }
}

void GearShopper::SellSpares(GameState& state, GearSpend& spend) {
  const int ceiling = plan_.star_ceiling;
  // A banked spare whose piece no longer needs it comes back to be sold, while
  // the bag has room to take it.
  BankInstance& bank = state.account.mutable_bank();
  std::map<std::string, int> spares_held;
  for (int page = 0; page < kBankPages; ++page) {
    int i = 0;
    while (i < bank.page(page).size()) {
      const EquipInstance* item = bank.page(page).equip_instance(i);
      bool keep = false;
      if (item != nullptr) {
        const EquipPrototype& proto = item->prototype();
        if (Policy().fix_bag_overflow) {
          const int boss_worn = WornBossStars(state.character, proto.name());
          const bool needed =
              (boss_worn >= 0 && KeepsBoomSpares(proto, boss_worn, ceiling)) ||
              (HasTraceInBag(state.character, proto.name()) &&
               CanEverDestroy(proto) && proto.shop_price() <= 0);
          keep = needed && spares_held[proto.name()] < kMaxBoomSparesPerItem;
          if (keep) {
            ++spares_held[proto.name()];
          }
        } else {
          keep = KeepsBoomSpares(
              proto, WornStars(state.character, proto.name()), ceiling);
        }
      }
      if (item == nullptr || keep || state.character.inventory().full()) {
        ++i;
        continue;
      }
      state.character.PickUp(bank.TakeEquip(page, i));
      spend.sold +=
          state.character.SellEquip(state.character.inventory().size() - 1);
    }
  }
  // Computed per piece rather than per copy: what a spare is for depends on the
  // piece, not on how many the bag holds.
  struct Allowance {
    int in_bag = 0;
    bool boom_spares = false;
  };
  std::map<std::string, Allowance> allowance;
  std::set<std::string> traces_seen;
  int i = 0;
  while (i < state.character.inventory().size()) {
    const EquipInstance* item = state.character.inventory().equip_instance(i);
    if (item == nullptr) {
      if (Policy().fix_bag_overflow) {
        const EquipPrototype& tproto =
            state.character.inventory()[i].prototype();
        const bool obsolete =
            tproto.required_level() <
            MinWornLevelForSlot(state.character, tproto.equip_slot());
        const bool duplicate = !traces_seen.insert(tproto.name()).second;
        const bool waiting_for = std::any_of(
            waiting_.begin(), waiting_.end(),
            [&tproto](const std::pair<StatPreset, EquipPrototype>& w) {
              return w.second.name() == tproto.name();
            });
        const int rec_stars = EquipInstance::RecoveryStars(
            state.character.inventory()[i].stars());
        const bool superseded =
            !waiting_for &&
            WornStars(state.character, tproto.name()) >= rec_stars;
        if (obsolete || duplicate || superseded) {
          spend.sold += state.character.SellEquip(i);
          continue;
        }
      }
      ++i;  // a trace, the other half of a recovery
      continue;
    }
    const EquipPrototype& proto = item->prototype();
    // Never sell a spare of a worn symbol: it levels the worn one. Once the
    // worn symbol is maxed or has already absorbed all the EXP it can hold up
    // to max level, extra copies can't be absorbed and would fill the bag, so
    // sell them.
    if (IsSymbol(proto) && WornStars(state.character, proto.name()) >= 0) {
      if (Policy().fix_bag_overflow) {
        const EquipInstance* worn_sym =
            state.character.WornAt(kFarmGear, proto.equip_slot());
        if (worn_sym == nullptr) {
          worn_sym = state.character.WornAt(kBossGear, proto.equip_slot());
        }
        if (worn_sym != nullptr &&
            (SymbolMaxed(worn_sym->prototype(), worn_sym->equip_state()) ||
             worn_sym->equip_state().symbol_exp() >=
                 SymbolExpRoom(worn_sym->prototype(),
                               SymbolLevel(worn_sym->equip_state())))) {
          spend.sold += state.character.SellEquip(i);
          continue;
        }
      }
      ++i;
      continue;
    }
    std::map<std::string, Allowance>::iterator kept =
        allowance.find(proto.name());
    if (kept == allowance.end()) {
      int worn = WornStars(state.character, proto.name());
      // A piece not worn keeps one copy, since it's gear, not a spare. A worn
      // piece keeps one to split for farming, and every spare booms could use.
      Allowance allow;
      if (Policy().fix_bag_overflow) {
        if (worn < 0) {
          if (proto.equip_slot() == EQUIP_SLOT_PET) {
            allow.in_bag = AllPetSlotsFilled(state.character) ? 0 : 1;
            allow.boom_spares = false;
          } else if (HasTraceInBag(state.character, proto.name())) {
            allow.in_bag = 1;
            allow.boom_spares =
                CanEverDestroy(proto) && proto.shop_price() <= 0;
          } else if (proto.has_equipment_skill() || IsSymbol(proto)) {
            allow.in_bag = 1;
            allow.boom_spares = false;
          } else if (proto.required_level() <
                     MinWornLevelForSlot(state.character, proto.equip_slot())) {
            allow.in_bag = 0;
            allow.boom_spares = false;
          } else {
            allow.in_bag = 1;
            allow.boom_spares = false;
          }
        } else {
          const int boss_worn = WornBossStars(state.character, proto.name());
          allow.in_bag = AwaitsSplit(state.character, proto.name()) ? 1 : 0;
          allow.boom_spares =
              boss_worn >= 0 && KeepsBoomSpares(proto, boss_worn, ceiling);
        }
      } else {
        allow.in_bag =
            worn < 0 || AwaitsSplit(state.character, proto.name()) ? 1 : 0;
        allow.boom_spares = worn >= 0 && KeepsBoomSpares(proto, worn, ceiling);
      }
      kept = allowance.insert({proto.name(), allow}).first;
    }
    if (!state.character.MeetsJob(proto)) {
      spend.sold += state.character.SellEquip(i);
      continue;
    }
    if (kept->second.in_bag > 0) {
      --kept->second.in_bag;
      ++i;
      continue;
    }
    if (kept->second.boom_spares &&
        (!Policy().fix_bag_overflow ||
         spares_held[proto.name()] < kMaxBoomSparesPerItem)) {
      if (Deposit(state, i)) {
        ++spares_held[proto.name()];
        continue;
      }
      // With the bank full, a spare stays in the bag only while enough room
      // is left for drops.
      const int min_room =
          Policy().fix_bag_overflow ? kSafeBagRoomForDrops : kBagRoomForDrops;
      if (state.character.inventory().room() >= min_room) {
        ++spares_held[proto.name()];
        ++i;
        continue;
      }
    }
    spend.sold += state.character.SellEquip(i);
  }
}

// The souls in hand by tier, and a boss of each to name a trial soul after.
// Every boss of a tier rolls the same lines, so a tier's shards pool.
struct SoulRolls {
  std::map<SoulTier, int> rolls;
  std::map<SoulTier, std::string> boss;
};

namespace {

SoulRolls SoulsInHand(const CharacterInstance& character) {
  SoulRolls hand;
  for (const CurrencyAmount& held : character.currencies().entries()) {
    const ItemPrototype& shard = held.prototype();
    if (shard.kind() == ITEM_KIND_SOUL_SHARD &&
        held.count() >= kShardsPerSoul) {
      hand.rolls[shard.soul_tier()] += held.count() / kShardsPerSoul;
      hand.boss[shard.soul_tier()] = shard.short_name();
    }
  }
  return hand;
}

std::string SoulsKey(int level, const Soul& held,
                     const std::map<SoulTier, int>& rolls) {
  std::string key = std::to_string(level) + "|" + held.SerializeAsString();
  for (const auto& [tier, count] : rolls) {
    if (count > 0) {
      key += "|" + std::to_string(tier) + ":" + std::to_string(count);
    }
  }
  return key;
}

// A shard of `tier` with a soul's worth, copied: spending the last of a boss
// drops its purse entry.
std::optional<ItemPrototype> ShardToSpend(const CharacterInstance& character,
                                          SoulTier tier) {
  for (const CurrencyAmount& entry : character.currencies().entries()) {
    if (entry.prototype().kind() == ITEM_KIND_SOUL_SHARD &&
        entry.prototype().soul_tier() == tier &&
        entry.count() >= kShardsPerSoul) {
      return entry.prototype();
    }
  }
  return std::nullopt;
}

constexpr EquipSlot kSoulSlot = EQUIP_SLOT_PRIMARY_WEAPON;

}  // namespace

std::map<SoulTier, std::vector<double>> GearShopper::SoulLineWorths(
    GameState& state, const SoulRolls& hand) {
  CharacterInstance& character = state.character;
  const Soul held =
      character.WornAt(kBossGear, kSoulSlot)->equip_state().soul();
  std::map<SoulTier, std::vector<double>> worths;
  for (const auto& [tier, count] : hand.rolls) {
    Soul trial;
    trial.set_boss(hand.boss.at(tier));
    trial.set_tier(tier);
    for (int line = SOUL_LINE_ATTACK; line <= SOUL_LINE_BOSS_DAMAGE; ++line) {
      trial.set_line(static_cast<SoulLine>(line));
      character.TakeSoul(kSoulSlot, trial, kBossGear);
      worths[tier].push_back(Power(state));
    }
  }
  character.TakeSoul(kSoulSlot, held, kBossGear);
  return worths;
}

void GearShopper::ApplySouls(GameState& state, GearSpend& spend) {
  CharacterInstance& character = state.character;
  const EquipInstance* weapon = character.WornAt(kBossGear, kSoulSlot);
  if (!Unlocked(Feature::kSoul, character, state.account) ||
      weapon == nullptr || !weapon->CanTakeSoul()) {
    return;
  }
  SoulRolls hand = SoulsInHand(character);
  const int level = character.proto().level();
  if (hand.rolls.empty() || SoulsKey(level, weapon->equip_state().soul(),
                                     hand.rolls) == souls_settled_) {
    return;
  }
  const std::map<SoulTier, std::vector<double>> worths =
      SoulLineWorths(state, hand);
  double held_worth = Power(state);
  while (true) {
    SoulTier best = SOUL_TIER_UNSPECIFIED;
    double best_worth = 0.0;
    for (const auto& [tier, count] : hand.rolls) {
      const double worth = SoulRollWorth(worths.at(tier), count);
      if (worth > best_worth) {
        best = tier;
        best_worth = worth;
      }
    }
    if (best == SOUL_TIER_UNSPECIFIED ||
        !ShouldRollSoul(held_worth, worths.at(best), hand.rolls[best])) {
      break;
    }
    std::optional<ItemPrototype> shard = ShardToSpend(character, best);
    if (!shard.has_value() ||
        !character.ApplySoul(kSoulSlot, *shard, kBossGear)) {
      break;
    }
    --hand.rolls[best];
    ++spend.souls;
    const SoulLine line =
        character.WornAt(kBossGear, kSoulSlot)->equip_state().soul().line();
    held_worth = worths.at(best)[line - SOUL_LINE_ATTACK];
  }
  souls_settled_ = SoulsKey(
      level, character.WornAt(kBossGear, kSoulSlot)->equip_state().soul(),
      hand.rolls);
}

GearSpend GearShopper::Spend(GameState& state) {
  GearSpend spend;
  splits_.reset();
  capped_this_pass_.clear();
  RefillUnlimitedMeso(state.character, plan_.unlimited_meso, spend);
  // Before anything spends the tokens a waiting piece's copy needs.
  RecoverWaiting(state, spend);
  SellSpares(state, spend);
  ApplySouls(state, spend);
  // Unless exact, a shelf is bought off for kStaleBuys purchases before it's
  // priced again, less each bought slot's offers: one piece's upgrade moves
  // the others' gains little, and pricing the shelf is most of shopping. A
  // symbol or a split moves every piece's value, so it re-prices at once.
  constexpr int kStaleBuys = 2;
  std::vector<Candidate> shelf;
  int stale = 0;
  while (true) {
    RefillUnlimitedMeso(state.character, plan_.unlimited_meso, spend);
    const bool fresh = shelf.empty() || stale >= kStaleBuys || Exact();
    if (fresh) {
      shelf = Shelf(state);
      stale = 0;
    }
    const Candidate* bought = BuyFrom(state, shelf, spend);
    if (bought == nullptr) {
      if (fresh) {
        last_shelf_ = ShelfSnapshot{};
        last_shelf_.waiting_traces = static_cast<int>(waiting_.size());
        last_shelf_.star_slots_blocked_no_spare =
            pending_star_blocked_no_spare_;
        last_shelf_.star_slots_capped_no_spare = pending_star_capped_no_spare_;
        last_shelf_.star_slots_penalized_no_spare =
            pending_star_penalized_no_spare_;
        for (const Candidate& offer : shelf) {
          if (offer.gain <= 0.0 || offer.cost <= 0) {
            continue;
          }
          last_shelf_.has_positive_offer = true;
          const int64_t need = offer.outlay > 0 ? offer.outlay : offer.cost;
          const int64_t spendable =
              std::max<int64_t>(0, state.character.meso() - meso_reserve_);
          if (need > spendable) {
            last_shelf_.has_unaffordable_offer = true;
            if (offer.star && offer.gear == kBossGear) {
              ++last_shelf_.star_slots_blocked_by_meso;
            }
          }
        }
        break;
      }
      shelf.clear();
      continue;
    }
    const EquipSlot slot = bought->slot;
    const bool everything = bought->symbol || !bought->symbol_run.empty() ||
                            bought->split ||
                            bought->consumable != CONSUMABLE_TYPE_UNSPECIFIED;
    if (everything) {
      shelf.clear();
      continue;
    }
    shelf.erase(std::remove_if(shelf.begin(), shelf.end(),
                               [slot](const Candidate& offer) {
                                 return offer.slot == slot;
                               }),
                shelf.end());
    ++stale;
  }
  life_.Add(spend);
  return spend;
}

}  // namespace ms
