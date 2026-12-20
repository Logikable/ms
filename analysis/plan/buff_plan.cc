#include "analysis/plan/buff_plan.h"

#include <algorithm>
#include <cstdint>

#include "absl/types/span.h"
#include "analysis/meso_rate.h"
#include "analysis/policy_config.h"
#include "src/character/character.h"
#include "src/character/character_stats.h"
#include "src/character/consumables.h"
#include "src/combat/damage.h"
#include "src/combat/encounter.h"
#include "src/combat/loot.h"
#include "src/game_state.h"
#include "src/protos/character.pb.h"
#include "src/protos/equip.pb.h"
#include "src/protos/mob.pb.h"

namespace ms {
namespace {

// How much a permanent unlock's savings must exceed its price. Twice, because
// the meso could have gone on gear instead.
constexpr double kBuyMargin = 2.0;

// Meso per second gained by switching the Wealth Acquisition Potion on.
// Switched back before returning, so this only measures.
double WealthPotionGain(GameState& state, const BuffYield& yield) {
  CharacterInstance& character = state.character;
  bool was =
      character.ConsumableActive(CONSUMABLE_TYPE_WEALTH_ACQUISITION_POTION);
  character.ToggleConsumable(CONSUMABLE_TYPE_WEALTH_ACQUISITION_POTION);
  double flipped = MesoPerSecondFor(state, yield.crowd);
  character.ToggleConsumable(CONSUMABLE_TYPE_WEALTH_ACQUISITION_POTION);
  double standing = MesoPerSecondFor(state, yield.crowd);
  return was ? standing - flipped : flipped - standing;
}

// Meso per second gained by placing `totem`: the extra kills, valued at the
// character's %meso and drop rate. The rent pays for itself in meso alone or
// not at all.
double TotemGain(GameState& state, const BuffYield& yield,
                 const BuffYield::TotemKills& totem) {
  if (yield.kills_without_totem.empty() || totem.kills.empty()) {
    return 0.0;
  }
  return MesoPerSecondFor(state, yield.crowd.At(totem.kills)) -
         MesoPerSecondFor(state, yield.crowd.At(yield.kills_without_totem));
}

// The totem whose gain most exceeds its rent (none for one already owned), or
// UNSPECIFIED if none pays. Only one totem can be on, so they are weighed
// against each other, not each against an empty map.
ConsumableType BestTotem(GameState& state, const BuffYield& yield) {
  ConsumableType best = CONSUMABLE_TYPE_UNSPECIFIED;
  double best_net = 0.0;
  for (const BuffYield::TotemKills& totem : yield.totems) {
    const ConsumableInfo* info = ConsumableInfoFor(totem.totem);
    if (info == nullptr) {
      continue;
    }
    double rent =
        state.character.ConsumableOwned(totem.totem) ? 0.0 : info->price;
    double net = TotemGain(state, yield, totem) - rent;
    if (net > best_net) {
      best = totem.totem;
      best_net = net;
    }
  }
  return best;
}

// Whether the Extreme Green Potion would actually raise the character's attack
// speed stage. False for a character already at the fastest stage the formula
// models, or holding no weapon.
bool RaisesTheStage(GameState& state) {
  const EquipPrototype* weapon = EquippedWeapon(state);
  if (weapon == nullptr) {
    return false;
  }
  int base = BaseAttackSpeedStage(state.character.proto().job(),
                                  weapon->attack_speed());
  auto helps = [&](Activity activity) {
    DerivedStats derived =
        DerivedStatsFor(state.character, state.skills, {}, {}, activity);
    return AttackSpeedStage(base, derived.attack_speed_bonus,
                            kGreenPotionAttackSpeed) >
           AttackSpeedStage(base, derived.attack_speed_bonus, 0);
  };
  if (Policy().boss_tracking) {
    return helps(Activity::kFarming) || helps(Activity::kBossing);
  }
  return helps(Activity::kFarming);
}

// Switches `type` to `on`. Does nothing if it's already there.
void SetBuff(CharacterInstance& character, ConsumableType type, bool on) {
  if (character.ConsumableActive(type) != on) {
    character.ToggleConsumable(type);
  }
}

// Whether the remaining rent exceeds the permanent price by the required
// margin.
bool WorthBuying(double rent_per_second, double seconds_left,
                 int64_t permanent_price) {
  return rent_per_second * seconds_left > kBuyMargin * permanent_price;
}

// Buys `info` outright if the mode allows it, the character can afford it, and
// (in kAuto) the remaining rent is worth more than the price.
void BuyIfWorthIt(GameState& state, const BuffPolicy& policy,
                  const ConsumableInfo& info, double rent_per_second,
                  BuffSpend* spend) {
  if (policy.mode == BuffMode::kRent || policy.mode == BuffMode::kOff) {
    return;
  }
  if (policy.mode == BuffMode::kAuto &&
      !WorthBuying(rent_per_second, policy.seconds_left,
                   info.permanent_price)) {
    return;
  }
  if (state.character.BuyConsumable(info.type)) {
    spend->bought += info.permanent_price;
  }
}

}  // namespace

// Whether `info` should be switched on. Each buff is decided differently.
bool WorthSwitchingOn(GameState& state, const BuffYield& yield,
                      const ConsumableInfo& info) {
  if (info.respawn_seconds > 0.0) {
    return info.type == BestTotem(state, yield);
  }
  switch (info.type) {
    case CONSUMABLE_TYPE_WEALTH_ACQUISITION_POTION:
      // The map decides: a potion that costs more than the mobs pay stays off
      // until the player is somewhere worth using it.
      return WealthPotionGain(state, yield) > info.price;
    case CONSUMABLE_TYPE_OTHER_CONSUMABLES:
      // Never rent unconditionally on every boss entry: a Lv230 character's
      // daily boss entries would drain 150-200M/day in rent on trivial clears
      // while a 10B reserve freezes gear upgrades. Once owned it is free and
      // always on; before ownership, TakeOnBosses rents it per fight only when
      // it flips a loss into a profitable clear and GearShopper competes its
      // 10B permanent unlock on damage per meso.
      return state.character.ConsumableOwned(info.type);
    case CONSUMABLE_TYPE_EXTREME_GREEN_POTION:
    default:
      // One attack speed stage for a million meso, in a fight whose clear is
      // worth many times that. It goes on whenever it raises the stage, and is
      // worth nothing to a character already at the cap.
      return RaisesTheStage(state);
  }
}

void PlanBuffs(GameState& state, const BuffPolicy& policy,
               const BuffYield& yield, BuffSpend* spend) {
  CharacterInstance& character = state.character;
  int level = character.proto().level();
  for (const ConsumableInfo& info : AllConsumables()) {
    if (level < info.unlock_level) {
      continue;
    }
    if (policy.mode == BuffMode::kOff) {
      SetBuff(character, info.type, false);
      continue;
    }
    SetBuff(character, info.type, WorthSwitchingOn(state, yield, info));
    if (!character.ConsumableActive(info.type)) {
      continue;
    }
    // Rent per second. For a buff charged per boss entry, that's its price
    // times the entry rate.
    double rent = info.per_second ? info.price
                                  : info.price * policy.boss_entries_per_second;
    BuyIfWorthIt(state, policy, info, rent, spend);
  }
}

int64_t BuffMesoReserve(const GameState& state, const BuffPolicy& policy) {
  if (policy.mode == BuffMode::kRent || policy.mode == BuffMode::kOff) {
    return 0;
  }
  const CharacterInstance& character = state.character;
  const int level = character.proto().level();
  int64_t reserve = 0;
  for (const ConsumableInfo& info : AllConsumables()) {
    if (level < info.unlock_level || info.permanent_price <= 0 ||
        !character.ConsumableActive(info.type) ||
        character.ConsumableOwned(info.type)) {
      continue;
    }
    const double rent = info.per_second
                            ? info.price
                            : info.price * policy.boss_entries_per_second;
    if (policy.mode == BuffMode::kAuto &&
        !WorthBuying(rent, policy.seconds_left, info.permanent_price)) {
      continue;
    }
    if (reserve == 0 || info.permanent_price < reserve) {
      reserve = info.permanent_price;
    }
  }
  return reserve;
}

void DrinkBuffs(GameState& state, double seconds, BuffSpend* spend) {
  if (seconds <= 0.0) {
    return;
  }
  bool drinking = false;
  for (const ConsumableInfo& info : AllConsumables()) {
    if (!info.per_second) {
      continue;
    }
    drinking = drinking || state.character.ConsumableInEffect(info.type);
    spend->drained += state.character.ChargeConsumable(info.type, seconds);
  }
  if (drinking) {
    spend->drinking_seconds += seconds;
  }
}

void EnterFightWithBuffs(GameState& state, BuffSpend* spend) {
  ++spend->entries;
  for (const ConsumableInfo& info : AllConsumables()) {
    if (!info.per_second) {
      spend->drained += state.character.ChargeConsumable(info.type, 1);
    }
  }
}

}  // namespace ms
