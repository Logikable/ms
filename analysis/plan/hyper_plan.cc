#include "analysis/plan/hyper_plan.h"

#include <cstddef>
#include <vector>

#include "analysis/parallel.h"
#include "src/character/character.h"
#include "src/character/matrix/hyper_plan.h"
#include "src/character/matrix/hyper_stats.h"
#include "src/character/stat_preset.h"
#include "src/protos/character.pb.h"

namespace ms {
namespace {

bool IsHyperStatField(int field) {
  return field != HYPER_STAT_FIELD_UNSPECIFIED && HyperStatField_IsValid(field);
}

int MaxReachableLevel(const CharacterInstance& base, StatPreset preset) {
  CharacterInstance cleared = base.Snapshot();
  cleared.ResetHyperStats(preset);
  const int points = cleared.hyper_stat_points_left(preset);
  const int ceiling = cleared.max_hyper_stat_level();
  int best = 0;
  for (int level = 1; level <= ceiling; ++level) {
    if (HyperStatTotalCost(level) <= points) {
      best = level;
    }
  }
  return best;
}

std::vector<HyperStatField> UnlockedHyperFields(int char_level) {
  std::vector<HyperStatField> fields;
  for (int field = 0; field < HyperStatField_ARRAYSIZE; ++field) {
    if (IsHyperStatField(field) &&
        HyperStatUnlocked(static_cast<HyperStatField>(field), char_level)) {
      fields.push_back(static_cast<HyperStatField>(field));
    }
  }
  return fields;
}

struct HyperProbe {
  int preset;
  int field_idx;
  int level;
  bool top_check;
};

struct HyperPairMeasurer {
  const CharacterInstance& base;
  const StatPreset presets[2] = {StatPreset::kFirst, StatPreset::kSecond};
  const HyperWorthRate* rates[2];
  HyperWorth* out[2];
  std::vector<HyperStatField> fields;
  int stride = 0;
  int max_level[2] = {0, 0};
  std::vector<double> pass1;

  double EvalLevel(int preset_idx, HyperStatField field, int level) const {
    CharacterInstance trial = base.Snapshot();
    trial.ResetHyperStats(presets[preset_idx]);
    if (level > 0 &&
        !trial.AllocateHyperStat(field, presets[preset_idx], level)) {
      return 0.0;
    }
    return (*rates[preset_idx])(trial);
  }

  void Run() {
    *out[0] = HyperWorth();
    *out[1] = HyperWorth();
    fields = UnlockedHyperFields(base.proto().level());
    const int num_fields = static_cast<int>(fields.size());
    stride = 1 + num_fields;

    // Pass 1: bare rate and level-1 rate for every unlocked field on both
    // presets.
    pass1.assign(2 * stride, 0.0);
    ParallelFor(2 * stride, [&](int task) {
      const int p = task / stride;
      const int slot = task % stride;
      if (slot == 0) {
        pass1[task] = EvalLevel(p, HYPER_STAT_FIELD_UNSPECIFIED, 0);
      } else {
        pass1[task] = EvalLevel(p, fields[slot - 1], 1);
      }
    });

    max_level[0] = MaxReachableLevel(base, presets[0]);
    max_level[1] = MaxReachableLevel(base, presets[1]);
    std::vector<HyperProbe> probes;
    for (int p = 0; p < 2; ++p) {
      const double bare = pass1[p * stride];
      for (int fi = 0; fi < num_fields; ++fi) {
        const double first = pass1[p * stride + 1 + fi];
        if (first <= 0.0) {
          continue;
        }
        if (first == bare) {
          if (max_level[p] > 1) {
            probes.push_back({p, fi, max_level[p], /*top_check=*/true});
          }
          continue;
        }
        out[p]->rate[fields[fi]][1] = first - bare;
        for (int level = 2; level <= max_level[p]; ++level) {
          probes.push_back({p, fi, level, /*top_check=*/false});
        }
      }
    }

    // Pass 2: all levels for live fields plus top-level pruning checks for
    // fields whose level-1 rate equaled bare.
    std::vector<double> pass2(probes.size(), 0.0);
    ParallelFor(static_cast<int>(probes.size()), [&](int k) {
      const HyperProbe& probe = probes[k];
      pass2[k] = EvalLevel(probe.preset, fields[probe.field_idx], probe.level);
    });

    std::vector<HyperProbe> extra;
    std::vector<bool> broken(2 * num_fields, false);
    for (std::size_t k = 0; k < probes.size(); ++k) {
      const HyperProbe& probe = probes[k];
      const double bare = pass1[probe.preset * stride];
      const HyperStatField field = fields[probe.field_idx];
      const double paid = pass2[k];
      if (!probe.top_check) {
        const int key = probe.preset * num_fields + probe.field_idx;
        if (broken[key]) {
          continue;
        }
        if (paid <= 0.0) {
          broken[key] = true;
          continue;
        }
        out[probe.preset]->rate[field][probe.level] = paid - bare;
        continue;
      }
      // If the top reachable level returned <= 0, walk downward until a
      // positive rate is found.
      double top_paid = paid;
      int top_level = probe.level;
      while (top_paid <= 0.0 && top_level > 2) {
        --top_level;
        top_paid = EvalLevel(probe.preset, field, top_level);
      }
      if (top_paid <= 0.0 || top_paid == bare) {
        continue;
      }
      const double first = pass1[probe.preset * stride + 1 + probe.field_idx];
      out[probe.preset]->rate[field][1] = first - bare;
      for (int level = 2; level < top_level; ++level) {
        extra.push_back({probe.preset, probe.field_idx, level, false});
      }
      out[probe.preset]->rate[field][top_level] = top_paid - bare;
    }

    FillDelayed(extra);
  }

  // Evaluates intermediate levels for fields that were flat at level 1 but
  // gained at a higher level.
  void FillDelayed(const std::vector<HyperProbe>& extra) {
    if (extra.empty()) {
      return;
    }
    std::vector<double> pass3(extra.size(), 0.0);
    ParallelFor(static_cast<int>(extra.size()), [&](int k) {
      const HyperProbe& probe = extra[k];
      pass3[k] = EvalLevel(probe.preset, fields[probe.field_idx], probe.level);
    });
    const int num_fields = static_cast<int>(fields.size());
    std::vector<bool> broken(2 * num_fields, false);
    for (std::size_t k = 0; k < extra.size(); ++k) {
      const HyperProbe& probe = extra[k];
      const int key = probe.preset * num_fields + probe.field_idx;
      const HyperStatField field = fields[probe.field_idx];
      if (broken[key]) {
        continue;
      }
      if (pass3[k] <= 0.0) {
        broken[key] = true;
        for (int lvl = probe.level; lvl <= max_level[probe.preset]; ++lvl) {
          out[probe.preset]->rate[field][lvl] = 0.0;
        }
        continue;
      }
      const double bare = pass1[probe.preset * stride];
      out[probe.preset]->rate[field][probe.level] = pass3[k] - bare;
    }
  }
};

}  // namespace

void MeasureHyperWorthPair(const CharacterInstance& base,
                           const HyperWorthRate& farming_rate,
                           const HyperWorthRate& bossing_rate,
                           HyperWorth* farming, HyperWorth* bossing) {
  HyperPairMeasurer measurer{
      base,
      {StatPreset::kFirst, StatPreset::kSecond},
      {&farming_rate, &bossing_rate},
      {farming, bossing},
  };
  measurer.Run();
}

}  // namespace ms
