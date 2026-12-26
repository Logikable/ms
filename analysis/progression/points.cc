#include "analysis/progression/points.h"

#include <cstdint>
#include <string>
#include <utility>

#include "analysis/drop_value.h"
#include "analysis/plan/ability_plan.h"
#include "analysis/plan/hyper_plan.h"
#include "analysis/plan/legion_plan.h"
#include "analysis/progression/farm.h"
#include "analysis/progression/session.h"
#include "analysis/sim_boss.h"
#include "src/character/account/legion.h"
#include "src/character/account/noblesse_plan.h"
#include "src/character/character.h"
#include "src/character/matrix/hyper_stats.h"
#include "src/character/stat_preset.h"
#include "src/game_state.h"
#include "src/protos/character.pb.h"

namespace ms {
namespace {

// The rank a character rerolls the ability up to before locking anything: a
// lock buys nothing while what they are short of is a rank.
constexpr AbilityRank kAbilityRankWanted = ABILITY_RANK_LEGENDARY;

template <typename T, typename Measure>
bool RefreshWorth(Session& run, WorthCache<T>& cache, bool force,
                  Measure measure) {
  const int64_t power = PowerNow(run.state);
  std::pair<std::string, int> aim;
  AimedFight(run.state, &aim);
  if (cache.measured && !force && aim == cache.aim &&
      power < cache.power * kRemeasureGrowth) {
    return false;
  }
  // One basis for both presets: these allocations change damage, not what a
  // kill drops.
  const DropBasis basis = DropBasisFor(run.state, run.shopper.power_per_meso(),
                                       run.shopper.yardstick());
  cache.farming =
      measure(run.state, StatPreset::kFirst, [&basis](GameState& state) {
        return CrowdRateOver(state, basis, kBookSeconds);
      });
  cache.bossing =
      measure(run.state, StatPreset::kSecond, [&basis](GameState& state) {
        return BossRateOver(state, basis, kBookSeconds);
      });
  cache.measured = true;
  cache.power = power;
  cache.aim = std::move(aim);
  return true;
}

}  // namespace

void SpendHyperPoints(Session& run) {
  if (run.state.character.proto().level() < kHyperStatUnlockLevel) {
    return;
  }
  const int64_t power = PowerNow(run.state);
  std::pair<std::string, int> aim;
  AimedFight(run.state, &aim);
  if (!run.hyper.measured || aim != run.hyper.aim ||
      power >= run.hyper.power * kRemeasureGrowth) {
    const DropBasis basis = DropBasisFor(
        run.state, run.shopper.power_per_meso(), run.shopper.yardstick());
    const GameState& world = run.state;
    MeasureHyperWorthPair(
        world.character,
        [&world, &basis](const CharacterInstance& trial) {
          return CrowdRateOver(world, trial, basis, kBookSeconds);
        },
        [&world, &basis](const CharacterInstance& trial) {
          return BossRateOver(world, trial, basis, kBookSeconds);
        },
        &run.hyper.farming, &run.hyper.bossing);
    run.hyper.measured = true;
    run.hyper.power = power;
    run.hyper.aim = std::move(aim);
  }
  // Redone every look, not only when the table is re-measured: the pool grows a
  // level at a time, and a new point can make it worth moving an old one.
  SpendHyperStats(run.state, StatPreset::kFirst, run.hyper.farming);
  SpendHyperStats(run.state, StatPreset::kSecond, run.hyper.bossing);
}

void SpendLegionPlan(Session& run) {
  if (!run.state.character.legion_unlocked()) {
    return;
  }
  const LegionSummary summary = run.state.character.legion_summary();
  const bool stale =
      summary.points != run.legion_points || summary.rank != run.legion_rank;
  if (RefreshWorth(run, run.legion, stale, MeasureLegionWorth)) {
    run.legion_points = summary.points;
    run.legion_rank = summary.rank;
  }
  SpendLegionByWorth(run.state.character, StatPreset::kFirst,
                     run.legion.farming);
  SpendLegionByWorth(run.state.character, StatPreset::kSecond,
                     run.legion.bossing);
}

void SpendNoblessePoints(Session& run) {
  if (run.state.character.noblesse_sp() <= 0) {
    return;
  }
  DropBasis basis = DropBasisFor(run.state, run.shopper.power_per_meso(),
                                 run.shopper.yardstick());
  SpendNoblesseSp(run.state.character, run.state.skills,
                  [&run, &basis](CharacterInstance&) {
                    return BossRateOver(run.state, basis, kBookSeconds);
                  });
}

void SpendHonor(Session& run) {
  if (!run.state.character.inner_ability_unlocked()) {
    return;
  }
  if (RefreshWorth(run, run.ability, /*force=*/false, MeasureAbilityWorth)) {
    run.climb.farming_worth = run.ability.farming;
    run.climb.bossing_worth = run.ability.bossing;
  }
  // Roll Bossing Line 1 (Legendary) first, then immediately roll Farming
  // Line 1 (+20% Meso Obtained) before chasing expensive Unique sublines
  // on Bossing — otherwise Bossing Lines 2-3 starve Farming +20% Meso for
  // 80-150 days.
  const bool boss_basic =
      AbilityBasicSettled(run.state.character.ability(StatPreset::kSecond),
                          kAbilityRankWanted, run.ability.bossing);
  const bool farm_basic =
      AbilityBasicSettled(run.state.character.ability(StatPreset::kFirst),
                          kAbilityRankWanted, run.ability.farming);
  if (!boss_basic) {
    run.climb.ability_honor_spent +=
        SpendHonorOnAbility(run.state, kAbilityRankWanted, StatPreset::kSecond,
                            run.ability.bossing);
  } else if (!farm_basic) {
    run.climb.ability_honor_spent += SpendHonorOnAbility(
        run.state, kAbilityRankWanted, StatPreset::kFirst, run.ability.farming);
  } else {
    run.climb.ability_honor_spent +=
        SpendHonorOnAbility(run.state, kAbilityRankWanted, StatPreset::kSecond,
                            run.ability.bossing);
    if (AbilitySettled(run.state.character.ability(StatPreset::kSecond),
                       kAbilityRankWanted, run.ability.bossing)) {
      run.climb.ability_honor_spent +=
          SpendHonorOnAbility(run.state, kAbilityRankWanted, StatPreset::kFirst,
                              run.ability.farming);
    }
  }
}

}  // namespace ms
