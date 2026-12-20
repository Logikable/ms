#include "analysis/plan/legion_plan.h"

#include <algorithm>
#include <cmath>
#include <vector>

#include "analysis/policy_config.h"
#include "src/character/account/legion.h"
#include "src/character/character.h"
#include "src/character/character_stats.h"
#include "src/game_state.h"
#include "src/protos/character.pb.h"
#include "src/protos/legion.pb.h"

namespace ms {

LegionWorth MeasureLegionWorth(GameState& state, StatPreset preset,
                               const std::function<double(GameState&)>& rate) {
  LegionWorth worth;
  CharacterInstance& character = state.character;
  if (!character.legion_unlocked()) {
    return worth;
  }
  // ToProto, not proto(): the live containers hold the items.
  const Character before = character.ToProto();
  const Legion kept = character.legion();
  const LegionSummary summary = character.legion_summary();
  Legion empty = kept;
  ResetLegionPreset(empty, preset);
  character.set_legion(empty);
  const double base = rate(state);
  if (Policy().hexa_ia_legion) {
    const Activity activity = preset == StatPreset::kSecond
                                  ? Activity::kBossing
                                  : Activity::kFarming;
    const DerivedStats d =
        DerivedStatsFor(character, state.skills, {}, {}, activity);
    worth.crit_cap =
        std::max(0, static_cast<int>(std::ceil((1.0 - d.crit_rate) * 100.0 -
                                               1e-9)));
  }
  for (int i = LegionStat_MIN + 1; i <= LegionStat_MAX; ++i) {
    const LegionStat stat = static_cast<LegionStat>(i);
    Legion trial = empty;
    int probe = summary.points;
    if (Policy().hexa_ia_legion) {
      if (stat == LEGION_STAT_CRIT_RATE) {
        probe = std::min(probe, worth.crit_cap);
      } else {
        probe = std::min(probe, 5);
      }
    }
    const int points =
        probe > 0 ? SpendLegionPoints(trial, preset, stat, probe, summary) : 0;
    if (points <= 0) {
      continue;
    }
    character.set_legion(trial);
    worth.per_point[i] = (rate(state) - base) / points;
    character.RestoreFrom(before, state.equips, state.items);
  }
  character.RestoreFrom(before, state.equips, state.items);
  character.set_legion(kept);
  return worth;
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
    if (Policy().hexa_ia_legion && stat == LEGION_STAT_CRIT_RATE) {
      want = std::min(want, worth.crit_cap);
    }
    if (want > 0) {
      spent += SpendLegionPoints(legion, preset, stat, want, summary);
    }
  }
  if (Policy().hexa_ia_legion && spent < summary.points) {
    // Dump any leftover points after crit-cap savings into remaining stats.
    for (LegionStat stat : order) {
      spent += SpendLegionPoints(legion, preset, stat, summary.points, summary);
    }
  }
  character.set_legion(legion);
  return spent;
}

}  // namespace ms
