#include "analysis/plan/legion_plan.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <utility>
#include <vector>

#include "analysis/parallel.h"
#include "src/character/account/legion.h"
#include "src/character/character.h"
#include "src/character/character_stats.h"
#include "src/game_state.h"
#include "src/protos/legion.pb.h"

namespace ms {

LegionWorth MeasureLegionWorth(GameState& state, StatPreset preset,
                               const std::function<double(GameState&)>& rate) {
  LegionWorth worth;
  CharacterInstance& character = state.character;
  if (!character.legion_unlocked()) {
    return worth;
  }
  const CharacterInstance before = character.Snapshot();
  const Legion kept = character.legion();
  const LegionSummary summary = character.legion_summary();
  Legion empty = kept;
  ResetLegionPreset(empty, preset);
  character.set_legion(empty);
  const double base = rate(state);
  const Activity activity =
      preset == StatPreset::kSecond ? Activity::kBossing : Activity::kFarming;
  const DerivedStats d =
      DerivedStatsFor(character, state.catalogs.skill_catalog(), {}, {}, activity);
  worth.crit_cap = std::max(
      0, static_cast<int>(std::ceil((1.0 - d.crit_rate) * 100.0 - 1e-9)));
  for (int i = LegionStat_MIN + 1; i <= LegionStat_MAX; ++i) {
    const LegionStat stat = static_cast<LegionStat>(i);
    Legion trial = empty;
    int probe = summary.points;
    if (stat == LEGION_STAT_CRIT_RATE) {
      probe = std::min(probe, worth.crit_cap);
    } else {
      probe = std::min(probe, 5);
    }
    const int points =
        probe > 0 ? SpendLegionPoints(trial, preset, stat, probe, summary) : 0;
    if (points <= 0) {
      continue;
    }
    character.set_legion(trial);
    worth.per_point[i] = (rate(state) - base) / points;
    character.Restore(before);
  }
  character.Restore(before);
  character.set_legion(kept);
  return worth;
}

void MeasureLegionWorthPair(const GameState& world,
                            const CharacterLegionRate& farming_rate,
                            const CharacterLegionRate& bossing_rate,
                            LegionWorth* farming, LegionWorth* bossing) {
  *farming = LegionWorth();
  *bossing = LegionWorth();
  const CharacterInstance& character = world.character;
  if (!character.legion_unlocked()) {
    return;
  }
  const StatPreset presets[2] = {StatPreset::kFirst, StatPreset::kSecond};
  const CharacterLegionRate* rates[2] = {&farming_rate, &bossing_rate};
  LegionWorth* out[2] = {farming, bossing};
  const Legion kept = character.legion();
  const LegionSummary summary = character.legion_summary();

  struct Probe {
    int preset;
    int stat;    // -1 for empty baseline
    int points;  // spent points for stat probes
  };
  std::vector<CharacterInstance> trials;
  std::vector<Probe> probes;
  for (int p = 0; p < 2; ++p) {
    Legion empty = kept;
    ResetLegionPreset(empty, presets[p]);
    CharacterInstance empty_char = character.Snapshot();
    empty_char.set_legion(empty);
    const Activity activity = presets[p] == StatPreset::kSecond
                                  ? Activity::kBossing
                                  : Activity::kFarming;
    const DerivedStats d = DerivedStatsFor(
        empty_char, world.catalogs.skill_catalog(), {}, {}, activity);
    out[p]->crit_cap = std::max(
        0, static_cast<int>(std::ceil((1.0 - d.crit_rate) * 100.0 - 1e-9)));
    trials.push_back(std::move(empty_char));
    probes.push_back({p, -1, 0});
    for (int i = LegionStat_MIN + 1; i <= LegionStat_MAX; ++i) {
      const LegionStat stat = static_cast<LegionStat>(i);
      Legion trial_legion = empty;
      int want = summary.points;
      if (stat == LEGION_STAT_CRIT_RATE) {
        want = std::min(want, out[p]->crit_cap);
      } else {
        want = std::min(want, 5);
      }
      const int points = want > 0 ? SpendLegionPoints(trial_legion, presets[p],
                                                      stat, want, summary)
                                  : 0;
      if (points <= 0) {
        continue;
      }
      CharacterInstance trial = character.Snapshot();
      trial.set_legion(trial_legion);
      trials.push_back(std::move(trial));
      probes.push_back({p, i, points});
    }
  }
  std::vector<double> measured(trials.size(), 0.0);
  ParallelFor(static_cast<int>(trials.size()), [&](int k) {
    measured[k] = (*rates[probes[k].preset])(trials[k]);
  });
  double base[2] = {0.0, 0.0};
  for (std::size_t k = 0; k < probes.size(); ++k) {
    if (probes[k].stat < 0) {
      base[probes[k].preset] = measured[k];
    } else {
      out[probes[k].preset]->per_point[probes[k].stat] =
          (measured[k] - base[probes[k].preset]) / probes[k].points;
    }
  }
}

int SpendLegionByWorth(CharacterInstance& character, StatPreset preset,
                       const LegionWorth& worth) {
  if (!character.legion_unlocked()) {
    return 0;
  }
  const LegionSummary summary = character.legion_summary();
  std::vector<LegionStat> order;
  for (int i = LegionStat_MIN + 1; i <= LegionStat_MAX; ++i) {
    order.push_back(static_cast<LegionStat>(i));
  }
  std::stable_sort(order.begin(), order.end(),
                   [&worth](LegionStat a, LegionStat b) {
                     return worth.per_point[a] > worth.per_point[b];
                   });
  Legion legion = character.legion();
  ResetLegionPreset(legion, preset);
  int spent = 0;
  for (LegionStat stat : order) {
    int want = summary.points;
    if (stat == LEGION_STAT_CRIT_RATE) {
      want = std::min(want, worth.crit_cap);
    }
    if (want > 0) {
      spent += SpendLegionPoints(legion, preset, stat, want, summary);
    }
  }
  if (spent < summary.points) {
    // Dump any leftover points after crit-cap savings into remaining stats.
    for (LegionStat stat : order) {
      spent += SpendLegionPoints(legion, preset, stat, summary.points, summary);
    }
  }
  character.set_legion(legion);
  return spent;
}

}  // namespace ms
