#include "analysis/progression/farm.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "analysis/drop_value.h"
#include "analysis/exact.h"
#include "analysis/meso_rate.h"
#include "analysis/parallel.h"
#include "analysis/sim_boss.h"
#include "analysis/sim_gear.h"
#include "analysis/yardstick.h"
#include "src/character/character_stats.h"
#include "src/character/progression.h"
#include "src/character/stat_preset.h"
#include "src/combat/damage.h"
#include "src/combat/encounter.h"
#include "src/combat/fight.h"
#include "src/combat/loot.h"
#include "src/combat/measure.h"
#include "src/game_state.h"
#include "src/map_level.h"
#include "src/protos/boss.pb.h"
#include "src/protos/character.pb.h"
#include "src/protos/equip.pb.h"
#include "src/protos/item.pb.h"
#include "src/protos/map.pb.h"
#include "src/protos/mob.pb.h"
#include "src/protos/skill.pb.h"

namespace ms {
namespace {

// Respawns a map is played for before its rate is measured, so the full map's
// opening burst isn't counted.
constexpr int kSettleBeats = 4;

// Game seconds a map's rate is then measured over, stretched by
// GameSpeedFactor: one cycle of the usual 120s cooldown.
constexpr double kMeasureSeconds = 120.0;

// How many cycles of the slowest cooldown a ranking window covers. One is
// enough to see a buff go up and come down; the window is half a run's cost.
constexpr double kBookCycles = 1.0;

// How long to play a character out. A window shorter than a buff's cycle
// measures a lever that extends the buff at exactly zero.
//
// It's based on the character's book, not the learned buffs, so SpendBook's two
// candidates are compared over the same window. `seconds` is in game seconds
// and is stretched on the way out for MeasureFight.
double WindowFor(const GameState& state, const CharacterInstance& character,
                 double seconds) {
  double cycle = 0.0;
  for (const std::pair<const std::string, Skill>& entry : state.catalogs.skills()) {
    const Skill& skill = entry.second;
    if (skill.has_buff() && character.HasBookFor(skill)) {
      cycle = std::max(cycle, skill.cooldown_seconds());
    }
  }
  return std::max(seconds, kBookCycles * CappedCycle(cycle)) *
         GameSpeedFactor(character.proto().level());
}

// Meso value of one point of damage on the map: what the mobs pay divided by
// what killing them costs, weighted by how many of each are present. A measured
// fight keeps HP from dropping, so kills are derived from damage.
double MesoPerDamage(const GameState& state, const DropBasis& basis,
                     const CombatParams& params, double item_drop_pct) {
  double paid = 0.0;
  double body = 0.0;
  for (const CombatType& type : params.types) {
    if (type.mob == nullptr || type.mob->boss() || type.mob->max_hp() <= 0) {
      continue;
    }
    double count = std::max(1, type.simultaneous);
    paid +=
        count * MesoPerKill(*type.mob, DropsPerKill(state, basis, *type.mob),
                            item_drop_pct);
    body += count * type.mob->max_hp();
  }
  return body > 0.0 ? paid / body : 0.0;
}

}  // namespace

double CrowdRateOver(const GameState& state, const CharacterInstance& character,
                     const DropBasis& basis, double seconds) {
  CombatParams params =
      ComputeCombatParams(state, character, state.current_map);
  if (!params.active || params.types.empty()) {
    return 0.0;
  }
  int enemies = 0;
  for (const CombatType& type : params.types) {
    enemies += type.simultaneous;
  }
  enemies = std::max(1, enemies);
  Sequence played =
      MeasureFight(params, WindowFor(state, character, seconds), enemies);
  if (!Exact()) {
    ToCycleShare(params, &played);
  }
  if (played.seconds <= 0.0) {
    return 0.0;
  }
  DerivedStats derived =
      DerivedStatsFor(character, state.catalogs.skill_catalog());
  return played.damage / played.seconds *
         MesoPerDamage(state, basis, params, derived.item_drop_pct) *
         (1.0 + MesoBonus(derived)) * derived.meso_final_mult;
}

double CrowdRateOver(const GameState& state, const DropBasis& basis,
                     double seconds) {
  return CrowdRateOver(state, state.character, basis, seconds);
}

namespace {

double CrowdRate(const GameState& state, const CharacterInstance& character,
                 const DropBasis& basis) {
  return CrowdRateOver(state, character, basis, kBookSeconds);
}

}  // namespace

double BossPayout(const GameState& state, const DropBasis& basis,
                  const BossDifficulty& difficulty, double item_drop_pct) {
  double paid = difficulty.meso();
  for (const MobDrop& drop : difficulty.drops()) {
    const double rate = BossDropRate(drop, item_drop_pct) * DropRolls(drop);
    if (rate > 0.0) {
      paid += rate * DropUnitValue(state, basis, drop);
    }
  }
  return paid;
}

double BossRateOver(const GameState& state, const CharacterInstance& character,
                    const DropBasis& basis, double seconds) {
  std::pair<std::string, int> fight;
  if (!AimedFight(state, &fight)) {
    return 0.0;
  }
  const BossDifficulty& difficulty =
      state.catalogs.bosses().at(fight.first).difficulties(fight.second);
  int phase = BossObjectivePhase(state.catalogs.mobs(), difficulty);
  CombatParams params =
      ComputeBossParams(state, character, fight.first, difficulty, phase);
  if (!params.active) {
    return 0.0;
  }
  const int64_t body = BossTotalHp(state.catalogs.mobs(), difficulty);
  if (body <= 0) {
    return 0.0;
  }
  const double window = WindowFor(state, character, seconds);
  double ascents = 0.0;
  Sequence played = MeasureFightWithAscents(params, window, &ascents);
  if (played.seconds <= 0.0) {
    return 0.0;
  }
  if (!Exact()) {
    ToCycleShare(params, &played);
  }
  double dps =
      WithAscents(played.damage / played.seconds, static_cast<double>(body),
                  ascents, difficulty.time_limit_seconds());
  double drop_pct =
      DerivedStatsFor(character, state.catalogs.skill_catalog(), {},
                      state.party, Activity::kBossing)
                        .item_drop_pct;
  return BossPayout(state, basis, difficulty, drop_pct) * dps / body;
}

double BossRateOver(const GameState& state, const DropBasis& basis,
                    double seconds) {
  return BossRateOver(state, state.character, basis, seconds);
}

double BossRate(const GameState& state, const CharacterInstance& character,
                const DropBasis& basis) {
  return BossRateOver(state, character, basis, kBookSeconds);
}

double BossRate(const GameState& state, const DropBasis& basis) {
  return BossRate(state, state.character, basis);
}

double BookRate(const GameState& state, const CharacterInstance& character,
                const DropBasis& basis) {
  // Two fights that only read the character, so they're played side by side.
  double rates[2] = {0.0, 0.0};
  ParallelFor(2, [&](int i) {
    rates[i] = i == 0 ? CrowdRate(state, character, basis)
                      : BossRate(state, character, basis);
  });
  const double crowd = rates[0];
  const double boss = rates[1];
  if (crowd <= 0.0) {
    return boss;
  }
  if (boss <= 0.0) {
    return crowd;
  }
  return std::sqrt(crowd * boss);
}

double BookRate(const GameState& state, const DropBasis& basis) {
  return BookRate(state, state.character, basis);
}

Yield MeasureYield(const GameState& state, const CombatParams& params) {
  Yield yield;
  yield.kills_per_second.assign(params.types.size(), 0.0);
  if (!params.active || params.types.empty()) {
    yield.died = true;
    return yield;
  }
  const double settle = kSettleBeats * params.respawn_seconds;
  const double measure =
      std::max(kStep, kMeasureSeconds *
                          GameSpeedFactor(state.character.proto().level()));
  std::vector<int64_t> total(params.types.size(), 0);
  double exp = 0.0;
  double measured = 0.0;
  CombatSim sim;
  for (double elapsed = 0.0; measured < measure; elapsed += kStep) {
    sim.Advance(params, kStep);
    if (sim.view().died_this_step) {
      yield.died = true;
      return yield;
    }
    if (elapsed < settle) {
      continue;
    }
    measured += kStep;
    const std::vector<int64_t>& kills = sim.view().kills_this_step;
    for (std::size_t i = 0; i < params.types.size(); ++i) {
      total[i] += kills[i];
      exp += kills[i] * params.types[i].mob->exp();
    }
  }
  for (std::size_t i = 0; i < params.types.size(); ++i) {
    yield.kills_per_second[i] = total[i] / measured;
  }
  yield.exp_per_second = exp * (1.0 + params.exp_pct) / measured;
  return yield;
}

namespace {

// Result of probing one map.
struct Probe {
  double exp_per_second = 0.0;
  double meso_per_second = 0.0;
  bool died = false;
  // Highest missing unlocked Arcane Symbol slot this map can expect to drop
  // within a day of farming, or EQUIP_SLOT_UNSPECIFIED.
  EquipSlot symbol_slot = EQUIP_SLOT_UNSPECIFIED;
};

// Highest missing Arcane Symbol slot expected to drop at least once per day
// on `params` at `yield`, or EQUIP_SLOT_UNSPECIFIED.
EquipSlot MissingSymbolSlotOnMap(const GameState& state,
                                 const CombatParams& params, const Yield& yield,
                                 const std::vector<EquipSlot>& missing_symbols,
                                 double drop_pct) {
  std::map<EquipSlot, double> drops_per_day;
  for (std::size_t i = 0; i < params.types.size(); ++i) {
    if (params.types[i].mob == nullptr || yield.kills_per_second[i] <= 0.0) {
      continue;
    }
    for (const MobDrop& drop : params.types[i].mob->drops()) {
      if (drop.equip().empty() || drop.per_kill() <= 0.0) {
        continue;
      }
      std::map<std::string, EquipPrototype>::const_iterator eq_it =
          state.catalogs.equips().find(drop.equip());
      if (eq_it == state.catalogs.equips().end()) {
        continue;
      }
      const EquipSlot slot = eq_it->second.equip_slot();
      if (std::find(missing_symbols.begin(), missing_symbols.end(), slot) ==
          missing_symbols.end()) {
        continue;
      }
      drops_per_day[slot] += yield.kills_per_second[i] * drop.per_kill() *
                             DropRolls(drop) * (1.0 + drop_pct) * kDaySeconds;
    }
  }
  for (EquipSlot slot : missing_symbols) {
    std::map<EquipSlot, double>::const_iterator it = drops_per_day.find(slot);
    if (it != drops_per_day.end() && it->second >= 1.0) {
      return slot;  // missing_symbols is ordered highest slot first
    }
  }
  return EQUIP_SLOT_UNSPECIFIED;
}

// What `map` pays with the character as they are. The fight runs straight from
// CombatParams rather than AdvanceCombat, so the probe costs no EXP, meso or
// HP.
Probe ProbeMap(const GameState& state, const DropBasis& basis,
               const std::string& map,
               const std::vector<EquipSlot>& missing_symbols = {},
               double drop_pct = 0.0) {
  CombatParams params = ComputeCombatParams(state, map);

  Probe probe;
  Yield yield = MeasureYield(state, params);
  if (yield.died) {
    probe.died = true;  // nothing to fight is as bad as unusable
    return probe;
  }
  probe.exp_per_second = yield.exp_per_second;
  // The character's own levers are included because drop rate doesn't affect
  // every map equally: it raises Etc drops without limit but the meso drop only
  // to certain.
  probe.meso_per_second = MesoPerSecondFor(
      state, CrowdFor(state, basis, params, yield.kills_per_second));
  if (!missing_symbols.empty()) {
    probe.symbol_slot =
        MissingSymbolSlotOnMap(state, params, yield, missing_symbols, drop_pct);
  }
  return probe;
}

// How far a map's level may sit from the character's for PickMapFor to probe
// it. Wide above, since a map over the character's level pays the farming gap
// bonus: at +25 a Marksman missed the 260s maps and took 13 days longer.
constexpr double kMapLevelsBelow = 30.0;

constexpr double kMapLevelsAbove = 40.0;

// How many of the last full probe's best maps a re-pick probes, unless exact.
// A new item moves the character's rate on every map about alike, so the
// order rarely changes beyond the top few; a new level re-probes them all.
constexpr std::size_t kNearMaps = 4;

// Maps near the character's level, plus the current map and any map dropping a
// missing Arcane Symbol.
std::vector<const std::string*> CollectMapsToProbe(
    const GameState& state, const std::vector<std::string>& candidates,
    const std::vector<EquipSlot>& missing_symbols) {
  const int level = state.character.proto().level();
  std::vector<const std::string*> probed;
  for (const std::string& map : candidates) {
    std::map<std::string, MapData>::const_iterator data = state.catalogs.maps().find(map);
    const bool drops_missing =
        !missing_symbols.empty() && data != state.catalogs.maps().end() &&
        MapDropsAnySymbolSlot(state, data->second, missing_symbols);
    if (!drops_missing && data != state.catalogs.maps().end() &&
        map != state.current_map) {
      const double at = MapLevel(state.catalogs.mobs(), data->second);
      if (at < level - kMapLevelsBelow || at > level + kMapLevelsAbove) {
        continue;
      }
    }
    probed.push_back(&map);
  }
  return probed;
}

std::string SelectBestMap(const std::vector<const std::string*>& probed,
                          const std::vector<Probe>& probes, bool for_meso,
                          std::vector<std::string>* ranked) {
  std::string best;
  double best_rate = 0.0;
  EquipSlot best_symbol_slot = EQUIP_SLOT_UNSPECIFIED;
  std::string best_symbol;
  double best_symbol_rate = 0.0;
  std::vector<std::pair<double, std::string>> order;
  for (std::size_t i = 0; i < probed.size(); ++i) {
    const std::string& map = *probed[i];
    const Probe& probe = probes[i];
    const double rate = for_meso ? probe.meso_per_second : probe.exp_per_second;
    if (probe.died || rate <= 0.0) {
      continue;
    }
    order.push_back({-rate, map});
    if (probe.symbol_slot != EQUIP_SLOT_UNSPECIFIED &&
        (probe.symbol_slot > best_symbol_slot ||
         (probe.symbol_slot == best_symbol_slot && rate > best_symbol_rate))) {
      best_symbol_slot = probe.symbol_slot;
      best_symbol_rate = rate;
      best_symbol = map;
    }
    if (rate > best_rate) {
      best_rate = rate;
      best = map;
    }
  }
  if (ranked != nullptr) {
    std::stable_sort(
        order.begin(), order.end(),
        [](const auto& a, const auto& b) { return a.first < b.first; });
    ranked->clear();
    for (std::size_t i = 0; i < order.size() && i < kNearMaps; ++i) {
      ranked->push_back(order[i].second);
    }
  }
  return best_symbol.empty() ? best : best_symbol;
}

// Moves the character to the map, among those they survive, that pays best for
// what they're farming. Leaves them where they are if every map kills them,
// which the give-up clock then catches.
void PickMapFor(GameState& state, const std::vector<std::string>& all,
                double power_per_meso, HeldYardstick& held, bool for_meso,
                std::vector<std::string>* ranked = nullptr, bool full = true) {
  // ClaimableSymbols only grants Arcane dailies up to HighestSymbolOwned. Fast
  // leveling can jump straight from Arcana to Tenebris/Grandis and miss Esfera
  // for the entire run (-440 AF, -30% FD on Extreme Black Mage). Main climbs
  // (state.catalogs.bosses() non-empty) detour briefly to farm the highest missing Arcane
  // Symbol whenever a map drops it within ~1 day; alts never do.
  const std::vector<EquipSlot> missing_symbols =
      state.catalogs.bosses().empty() ? std::vector<EquipSlot>{}
                           : MissingArcaneSymbolSlots(state);
  std::vector<std::string> near;
  const bool partial = !full && !Exact() && missing_symbols.empty() &&
                       ranked != nullptr && !ranked->empty();
  if (partial) {
    near = *ranked;
    if (std::find(near.begin(), near.end(), state.current_map) == near.end()) {
      near.push_back(state.current_map);
    }
  }
  const std::vector<std::string>& candidates = partial ? near : all;
  // One basis for every map: a drop's value depends on the character, not the
  // map that dropped it.
  DropBasis basis = DropBasisFor(state, power_per_meso, held);
  const double drop_pct =
      missing_symbols.empty()
          ? 0.0
          : DerivedStatsFor(state.character, state.catalogs.skill_catalog()).item_drop_pct;
  const std::vector<const std::string*> probed =
      CollectMapsToProbe(state, candidates, missing_symbols);
  // Each probe only reads the character, so they're played side by side.
  std::vector<Probe> probes(probed.size());
  ParallelFor(static_cast<int>(probed.size()), [&](int i) {
    probes[i] = ProbeMap(state, basis, *probed[i], missing_symbols, drop_pct);
  });
  const std::string best =
      SelectBestMap(probed, probes, for_meso, partial ? nullptr : ranked);
  if (!best.empty()) {
    state.current_map = best;
  }
}

}  // namespace

void PickMap(GameState& state, const std::vector<std::string>& candidates,
             double power_per_meso, HeldYardstick& held,
             std::vector<std::string>* ranked, bool full) {
  PickMapFor(state, candidates, power_per_meso, held,
             /*for_meso=*/false, ranked, full);
}

void PickMoneyMap(GameState& state, const std::vector<std::string>& candidates,
                  double power_per_meso, HeldYardstick& held) {
  PickMapFor(state, candidates, power_per_meso, held,
             /*for_meso=*/true);
}

int64_t PowerNow(const GameState& state) {
  return CharacterCombatPower(state.character, state.catalogs.skill_catalog(),
                              Activity::kBossing);
}

}  // namespace ms
