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

}  // namespace

void SpendHyperPoints(Session& run) {
  if (run.state.character.proto().level() < kHyperStatUnlockLevel) {
    return;
  }
  int64_t power = PowerNow(run.state);
  std::pair<std::string, int> aim;
  AimedFight(run.state, &aim);
  if (!run.hyper_measured || aim != run.hyper_aim ||
      power >= run.hyper_power * kRemeasureGrowth) {
    // One basis for the whole table: a Hyper Stat point changes the character's
    // damage, not what a kill drops.
    DropBasis basis = DropBasisFor(run.state, run.shopper.power_per_meso(),
                                   run.shopper.yardstick());
    run.hyper_farming = MeasureHyperWorth(
        run.state, StatPreset::kFirst, [&basis](GameState& state) {
          return CrowdRateOver(state, basis, kBookSeconds);
        });
    run.hyper_bossing = MeasureHyperWorth(
        run.state, StatPreset::kSecond, [&basis](GameState& state) {
          return BossRateOver(state, basis, kBookSeconds);
        });
    run.hyper_measured = true;
    run.hyper_power = power;
    run.hyper_aim = aim;
  }
  // Redone every look, not only when the table is re-measured: the pool grows a
  // level at a time, and a new point can make it worth moving an old one.
  SpendHyperStats(run.state, StatPreset::kFirst, run.hyper_farming);
  SpendHyperStats(run.state, StatPreset::kSecond, run.hyper_bossing);
}

void SpendLegionPlan(Session& run) {
  if (!run.state.character.legion_unlocked()) {
    return;
  }
  const LegionSummary summary = run.state.character.legion_summary();
  int64_t power = PowerNow(run.state);
  std::pair<std::string, int> aim;
  AimedFight(run.state, &aim);
  if (!run.legion_measured || aim != run.legion_aim ||
      power >= run.legion_power * kRemeasureGrowth ||
      summary.points != run.legion_points || summary.rank != run.legion_rank) {
    DropBasis basis = DropBasisFor(run.state, run.shopper.power_per_meso(),
                                   run.shopper.yardstick());
    run.legion_farming = MeasureLegionWorth(
        run.state, StatPreset::kFirst, [&basis](GameState& state) {
          return CrowdRateOver(state, basis, kBookSeconds);
        });
    run.legion_bossing = MeasureLegionWorth(
        run.state, StatPreset::kSecond, [&basis](GameState& state) {
          return BossRateOver(state, basis, kBookSeconds);
        });
    run.legion_measured = true;
    run.legion_power = power;
    run.legion_aim = aim;
    run.legion_points = summary.points;
    run.legion_rank = summary.rank;
  }
  SpendLegionByWorth(run.state.character, StatPreset::kFirst,
                     run.legion_farming);
  SpendLegionByWorth(run.state.character, StatPreset::kSecond,
                     run.legion_bossing);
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
  int64_t power = PowerNow(run.state);
  std::pair<std::string, int> aim;
  AimedFight(run.state, &aim);
  if (!run.ability_measured || aim != run.ability_aim ||
      power >= run.ability_power * kRemeasureGrowth) {
    DropBasis basis = DropBasisFor(run.state, run.shopper.power_per_meso(),
                                   run.shopper.yardstick());
    // Measured over a buff cycle rather than the ten seconds the book uses.
    // Buff Duration is one of the lines being valued, and it's invisible in any
    // window where no buff expires. See WindowFor.
    run.farming_worth = MeasureAbilityWorth(
        run.state, StatPreset::kFirst, [&basis](GameState& state) {
          return CrowdRateOver(state, basis, kBookSeconds);
        });
    run.bossing_worth = MeasureAbilityWorth(
        run.state, StatPreset::kSecond, [&basis](GameState& state) {
          return BossRateOver(state, basis, kBookSeconds);
        });
    run.ability_measured = true;
    run.ability_power = power;
    run.ability_aim = aim;
    run.climb.farming_worth = run.farming_worth;
    run.climb.bossing_worth = run.bossing_worth;
  }
  // Roll Bossing Line 1 (Legendary) first, then immediately roll Farming
  // Line 1 (+20% Meso Obtained) before chasing expensive Unique sublines
  // on Bossing — otherwise Bossing Lines 2-3 starve Farming +20% Meso for
  // 80-150 days.
  const bool boss_basic =
      AbilityBasicSettled(run.state.character.ability(StatPreset::kSecond),
                          kAbilityRankWanted, run.bossing_worth);
  const bool farm_basic =
      AbilityBasicSettled(run.state.character.ability(StatPreset::kFirst),
                          kAbilityRankWanted, run.farming_worth);
  if (!boss_basic) {
    run.climb.ability_honor_spent += SpendHonorOnAbility(
        run.state, kAbilityRankWanted, StatPreset::kSecond, run.bossing_worth);
  } else if (!farm_basic) {
    run.climb.ability_honor_spent += SpendHonorOnAbility(
        run.state, kAbilityRankWanted, StatPreset::kFirst, run.farming_worth);
  } else {
    run.climb.ability_honor_spent += SpendHonorOnAbility(
        run.state, kAbilityRankWanted, StatPreset::kSecond, run.bossing_worth);
    if (AbilitySettled(run.state.character.ability(StatPreset::kSecond),
                       kAbilityRankWanted, run.bossing_worth)) {
      run.climb.ability_honor_spent += SpendHonorOnAbility(
          run.state, kAbilityRankWanted, StatPreset::kFirst, run.farming_worth);
    }
  }
}

}  // namespace ms
