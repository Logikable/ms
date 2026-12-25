#include "analysis/progression/income.h"

#include <algorithm>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "absl/types/span.h"
#include "analysis/drop_value.h"
#include "analysis/meso_rate.h"
#include "analysis/plan/ability_plan.h"
#include "analysis/plan/buff_plan.h"
#include "analysis/plan/cube_plan.h"
#include "analysis/plan/familiar_plan.h"
#include "analysis/plan/hyper_plan.h"
#include "analysis/plan/skill_plan.h"
#include "analysis/progression/climb_record.h"
#include "analysis/progression/farm.h"
#include "analysis/progression/session.h"
#include "analysis/sim_gear.h"
#include "src/character/account/noblesse_plan.h"
#include "src/character/character.h"
#include "src/character/character_stats.h"
#include "src/character/consumables.h"
#include "src/character/exp_table.h"
#include "src/character/progression.h"
#include "src/character/stat_preset.h"
#include "src/combat/constants.h"
#include "src/combat/encounter.h"
#include "src/game_state.h"
#include "src/protos/character.pb.h"

namespace ms {
namespace {

// What the player knows about buffs right now: how much of the run is left, and
// how often they've been entering fights.
BuffPolicy BuffPolicyFor(const Session& run) {
  BuffPolicy policy;
  policy.seconds_left = std::max(0.0, run.horizon - run.seconds);
  if (run.seconds > 0.0) {
    policy.boss_entries_per_second =
        run.climb.ledger.buffs.entries / run.seconds;
  }
  return policy;
}

}  // namespace

void PlanBuffsFor(Session& run, const CombatParams& params,
                  const Yield& yield) {
  BuffYield rates;
  rates.crowd = CrowdFor(run.state,
                         DropBasisFor(run.state, run.shopper.power_per_meso(),
                                      run.shopper.yardstick()),
                         params, yield.kills_per_second);
  // The yield already covers whichever interval the character is on (bare,
  // or the totem in effect), so only the others are played.
  const CharacterInstance& character = run.state.character;
  int level = character.proto().level();
  ConsumableType current = CONSUMABLE_TYPE_UNSPECIFIED;
  std::vector<const ConsumableInfo*> totems;
  for (const ConsumableInfo& info : AllConsumables()) {
    if (info.respawn_seconds > 0.0 && level >= info.unlock_level) {
      totems.push_back(&info);
      if (character.ConsumableInEffect(info.type)) {
        current = info.type;
      }
    }
  }
  // Index 0 is the bare map, then one per totem. Sized up front so the spans
  // into these stay valid; a fight the character died in is left out.
  std::vector<Yield> counters(totems.size() + 1);
  std::vector<const Yield*> played(totems.size() + 1, nullptr);
  for (size_t i = 0; !totems.empty() && i < played.size(); ++i) {
    ConsumableType option =
        i == 0 ? CONSUMABLE_TYPE_UNSPECIFIED : totems[i - 1]->type;
    if (option == current) {
      played[i] = &yield;
      continue;
    }
    CombatParams other = params;
    other.respawn_seconds =
        (i == 0 ? kRespawnIntervalSeconds : totems[i - 1]->respawn_seconds) *
        GameSpeedFactor(level);
    counters[i] = MeasureYield(run.state, other);
    if (!counters[i].died) {
      played[i] = &counters[i];
    }
  }
  if (!totems.empty() && played[0] != nullptr) {
    rates.kills_without_totem =
        absl::MakeConstSpan(played[0]->kills_per_second);
    for (size_t i = 1; i < played.size(); ++i) {
      if (played[i] != nullptr) {
        rates.totems.push_back(
            {totems[i - 1]->type,
             absl::MakeConstSpan(played[i]->kills_per_second)});
      }
    }
  }
  const BuffPolicy buff_policy = BuffPolicyFor(run);
  PlanBuffs(run.state, buff_policy, rates, &run.climb.ledger.buffs);
  run.meso_reserve =
      run.stop_level == kMaxLevel ? BuffMesoReserve(run.state, buff_policy) : 0;
  run.shopper.SetMesoReserve(run.meso_reserve);
}

namespace {

// What one more 100% of the Drop preset's rate adds to the boss loot over the
// next `seconds`: each boss once a day, at the difficulty cleared that pays
// most. Gear is judged by tier (see DropBasis::by_tier).
double LootPerDrop(Session& run, double seconds) {
  bool cleared = false;
  for (const std::pair<const std::string, BossLog>& entry : run.climb.bosses) {
    cleared = cleared || entry.second.clears > 0;
  }
  if (!cleared) {
    return 0.0;
  }
  const DropBasis basis =
      DropBasisFor(run.state, run.shopper.power_per_meso(),
                   run.shopper.yardstick(), /*by_tier=*/true);
  const double drop_pct = DerivedStatsFor(run.state.character, run.state.skills,
                                          {}, {}, Activity::kBossing, kDropGear)
                              .item_drop_pct;
  std::map<std::string, double> best;
  for (const std::pair<const std::string, BossLog>& entry : run.climb.bosses) {
    const BossLog& log = entry.second;
    if (log.clears == 0) {
      continue;
    }
    // The Liberation drops nothing, and is no catalog boss.
    if (log.boss == kLiberationKey) {
      continue;
    }
    double& slot = best[log.boss];
    slot = std::max(
        slot, ClearLootPerDropRate(
                  run.state, basis,
                  run.state.bosses.at(log.boss).difficulties(log.difficulty),
                  drop_pct, seconds / kDaySeconds));
  }
  double total = 0.0;
  for (const std::pair<const std::string, double>& entry : best) {
    total += entry.second;
  }
  return total;
}

}  // namespace

void SetShopperIncome(Session& run, const CombatParams& params,
                      const Yield& yield) {
  const DropBasis basis = DropBasisFor(run.state, run.shopper.power_per_meso(),
                                       run.shopper.yardstick());
  Crowd crowd = CrowdFor(run.state, basis, params, yield.kills_per_second);
  double mult =
      DerivedStatsFor(run.state.character, run.state.skills).meso_final_mult;
  CubeIncome income;
  income.seconds_left = std::max(0.0, run.horizon - run.seconds);
  income.rate = [crowd, mult](double meso_bonus, double drop_pct) {
    return MesoPerSecond(crowd, meso_bonus, mult, drop_pct);
  };
  income.loot_per_drop = LootPerDrop(run, income.seconds_left);
  run.shopper.SetIncome(income);
}

FamiliarPrices FamiliarPricesFor(Session& run) {
  FamiliarPrices prices;
  prices.power_per_meso = run.shopper.power_per_meso();
  prices.drop_line_power =
      LootPerDrop(run, std::max(0.0, run.horizon - run.seconds)) *
      prices.power_per_meso;
  prices.meso_reserve = run.meso_reserve;
  return prices;
}

}  // namespace ms
