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
namespace {

struct LegionPresetTask {
  StatPreset preset;
  const LegionWorthRate* rate;
  LegionWorth* out;
};

void MeasureLegionPresets(const GameState& world, const LegionPresetTask* tasks,
                          int count) {
  for (int p = 0; p < count; ++p) {
    *tasks[p].out = LegionWorth();
  }
  const CharacterInstance& character = world.character;
  if (!character.legion_unlocked()) {
    return;
  }
  const Legion kept = character.legion();
  const LegionSummary summary = character.legion_summary();

  struct Probe {
    int preset;
    int stat;    // -1 for empty baseline
    int points;  // spent points for stat probes
  };
  std::vector<CharacterInstance> trials;
  std::vector<Probe> probes;
  for (int p = 0; p < count; ++p) {
    Legion empty = kept;
    ResetLegionPreset(empty, tasks[p].preset);
    CharacterInstance empty_char = character.Snapshot();
    empty_char.set_legion(empty);
    const Activity activity = tasks[p].preset == StatPreset::kSecond
                                  ? Activity::kBossing
                                  : Activity::kFarming;
    const DerivedStats d = DerivedStatsFor(
        empty_char, world.catalogs.skill_catalog(), {}, {}, activity);
    tasks[p].out->crit_cap = std::max(
        0, static_cast<int>(std::ceil((1.0 - d.crit_rate) * 100.0 - 1e-9)));
    trials.push_back(std::move(empty_char));
    probes.push_back({p, -1, 0});
    for (int i = LegionStat_MIN + 1; i <= LegionStat_MAX; ++i) {
      const LegionStat stat = static_cast<LegionStat>(i);
      Legion trial_legion = empty;
      int want = summary.points;
      if (stat == LEGION_STAT_CRIT_RATE) {
        want = std::min(want, tasks[p].out->crit_cap);
      } else {
        want = std::min(want, 5);
      }
      const int points =
          want > 0
              ? SpendLegionPoints(trial_legion, tasks[p].preset, stat, want,
                                  summary)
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
    measured[k] = (*tasks[probes[k].preset].rate)(trials[k]);
  });
  std::vector<double> base(count, 0.0);
  for (std::size_t k = 0; k < probes.size(); ++k) {
    if (probes[k].stat < 0) {
      base[probes[k].preset] = measured[k];
    } else {
      tasks[probes[k].preset].out->per_point[probes[k].stat] =
          (measured[k] - base[probes[k].preset]) / probes[k].points;
    }
  }
}

}  // namespace

LegionWorth MeasureLegionWorth(const GameState& world, StatPreset preset,
                               const LegionWorthRate& rate) {
  LegionWorth worth;
  const LegionPresetTask task{preset, &rate, &worth};
  MeasureLegionPresets(world, &task, 1);
  return worth;
}

void MeasureLegionWorthPair(const GameState& world,
                            const LegionWorthRate& farming_rate,
                            const LegionWorthRate& bossing_rate,
                            LegionWorth* farming, LegionWorth* bossing) {
  const LegionPresetTask tasks[2] = {
      {StatPreset::kFirst, &farming_rate, farming},
      {StatPreset::kSecond, &bossing_rate, bossing},
  };
  MeasureLegionPresets(world, tasks, 2);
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
