#include "analysis/plan/ability_plan.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

#include "analysis/parallel.h"
#include "src/character/character.h"
#include "src/character/inner_ability.h"
#include "src/character/stat_preset.h"
#include "src/game_state.h"
#include "src/protos/character.pb.h"

namespace ms {
namespace {

// The line type worth the most at `rank`: the one line the chase aims for. Only
// the top slot rolls at the ability's own rank, so everything else is filler.
AbilityLineType BestTypeAt(const AbilityWorth& worth, AbilityRank rank) {
  AbilityLineType best = ABILITY_LINE_TYPE_UNSPECIFIED;
  double most = 0.0;
  for (int type = 1; type < AbilityLineType_ARRAYSIZE; ++type) {
    double value = worth.rate[type][rank];
    if (value > most) {
      most = value;
      best = static_cast<AbilityLineType>(type);
    }
  }
  return best;
}

// Whether the top line is the target type, at the preset's own rank.
bool GoalLanded(const AbilityPreset& preset, const AbilityWorth& worth) {
  return preset.lines_size() > 0 && preset.lines(0).rank() == preset.rank() &&
         preset.lines(0).type() == BestTypeAt(worth, preset.rank());
}

// For Legendary presets, target Unique rank on lines 2 & 3 among the top 2
// remaining positive Unique line types.
struct UniqueTargets {
  int needed = 0;
  double threshold = 0.0;
};

UniqueTargets UniqueTargetsFor(const AbilityWorth& worth,
                               AbilityLineType top_type) {
  std::vector<double> values;
  for (int t = ABILITY_LINE_TYPE_STR; t < AbilityLineType_ARRAYSIZE; ++t) {
    const AbilityLineType type = static_cast<AbilityLineType>(t);
    if (type == top_type || AbilityTypeWeight(type, ABILITY_RANK_UNIQUE) <= 0) {
      continue;
    }
    const double v = worth.rate[t][ABILITY_RANK_UNIQUE];
    if (v > 0.0) {
      values.push_back(v);
    }
  }
  if (values.empty()) {
    return {};
  }
  std::sort(values.rbegin(), values.rend());
  const int k = std::min<int>(2, static_cast<int>(values.size()));
  UniqueTargets out;
  out.needed = k;
  out.threshold = values[k - 1] * 0.999;
  return out;
}

// Slots worth locking through a reroll, best first. A line worth nothing is
// never locked, since its slot is better spent rolling for something useful.
std::vector<int> BestSlots(const AbilityPreset& preset,
                           const AbilityWorth& worth) {
  if (preset.rank() >= ABILITY_RANK_LEGENDARY) {
    const UniqueTargets targets =
        UniqueTargetsFor(worth, BestTypeAt(worth, preset.rank()));
    std::vector<int> slots;
    slots.push_back(0);  // top Legendary goal line
    if (targets.needed > 0) {
      int best_sub = -1;
      double best_val = 0.0;
      for (int i = 1; i < preset.lines_size(); ++i) {
        const AbilityLine& line = preset.lines(i);
        const double v = worth.Of(line);
        if (line.rank() == ABILITY_RANK_UNIQUE && v >= targets.threshold &&
            v > best_val) {
          best_val = v;
          best_sub = i;
        }
      }
      if (best_sub >= 0) {
        slots.push_back(best_sub);
      }
    }
    return slots;
  }
  std::vector<std::pair<double, int>> ranked;
  for (int i = 0; i < preset.lines_size(); ++i) {
    double value = worth.Of(preset.lines(i));
    if (value > 0.0) {
      ranked.push_back({-value, i});  // negated so sorting puts the best first
    }
  }
  std::sort(ranked.begin(), ranked.end());
  std::vector<int> slots;
  for (int i = 0;
       i < static_cast<int>(ranked.size()) && i < kMaxLockedAbilityLines; ++i) {
    slots.push_back(ranked[i].second);
  }
  return slots;
}

// Sets which lines to lock for the next reroll. Unlocks every line first, since
// a third lock is refused.
//
// Locks nothing while climbing ranks, or until the target line is on top: a
// locked top line is never rerolled, so locking the wrong one ends the chase.
void HoldForChase(CharacterInstance& character, StatPreset preset,
                  AbilityRank climb_to, const AbilityWorth& worth) {
  const AbilityPreset lines = character.ability(preset);
  for (int i = 0; i < lines.lines_size(); ++i) {
    character.LockAbilityLine(i, false, preset);
  }
  if (lines.rank() < climb_to || !GoalLanded(lines, worth)) {
    return;
  }
  // The target is on top, and a locked top line at the ability's rank is never
  // rerolled. Lock the best filler with it and let the last slot keep rolling.
  for (int slot : BestSlots(lines, worth)) {
    character.LockAbilityLine(slot, true, preset);
  }
}

}  // namespace

AbilityWorth MeasureAbilityWorth(GameState& state, StatPreset preset,
                                 const AbilityRate& rate) {
  const CharacterInstance before = state.character.Snapshot();

  // Matches the baseline RestoreFrom() produced: EnsureInnerAbility() refills
  // an empty preset with DefaultAbilityPreset() (+30 All Stat). Kept for exact
  // parity until the owner decides whether to switch to an empty baseline.
  state.character.SetAbility(DefaultAbilityPreset(), preset);
  const double bare = rate(state);

  AbilityWorth worth;
  for (int t = ABILITY_LINE_TYPE_STR; t < AbilityLineType_ARRAYSIZE; ++t) {
    for (int r = ABILITY_RANK_RARE; r <= ABILITY_RANK_LEGENDARY; ++r) {
      const AbilityLineType type = static_cast<AbilityLineType>(t);
      const AbilityRank rank = static_cast<AbilityRank>(r);
      if (AbilityTypeWeight(type, rank) <= 0) {
        continue;  // a combination the roll never produces
      }
      AbilityPreset setup;
      setup.set_rank(rank);  // the top line always has the ability's rank
      AbilityLine& line = *setup.add_lines();
      line.set_type(type);
      line.set_rank(rank);
      state.character.SetAbility(setup, preset);
      worth.rate[t][r] = rate(state) - bare;
    }
  }
  state.character.Restore(before);
  return worth;
}

void MeasureAbilityWorthPair(const CharacterInstance& base,
                             const CharacterAbilityRate& farming_rate,
                             const CharacterAbilityRate& bossing_rate,
                             AbilityWorth* farming, AbilityWorth* bossing) {
  *farming = AbilityWorth();
  *bossing = AbilityWorth();
  const StatPreset presets[2] = {StatPreset::kFirst, StatPreset::kSecond};
  const CharacterAbilityRate* rates[2] = {&farming_rate, &bossing_rate};
  AbilityWorth* out[2] = {farming, bossing};

  std::vector<std::pair<AbilityLineType, AbilityRank>> combos;
  for (int t = ABILITY_LINE_TYPE_STR; t < AbilityLineType_ARRAYSIZE; ++t) {
    for (int r = ABILITY_RANK_RARE; r <= ABILITY_RANK_LEGENDARY; ++r) {
      const AbilityLineType type = static_cast<AbilityLineType>(t);
      const AbilityRank rank = static_cast<AbilityRank>(r);
      if (AbilityTypeWeight(type, rank) > 0) {
        combos.push_back({type, rank});
      }
    }
  }
  const int stride = 1 + static_cast<int>(combos.size());
  std::vector<double> measured(2 * stride, 0.0);
  ParallelFor(2 * stride, [&](int task) {
    const int p = task / stride;
    const int slot = task % stride;
    CharacterInstance trial = base.Snapshot();
    if (slot == 0) {
      trial.SetAbility(DefaultAbilityPreset(), presets[p]);
    } else {
      const std::pair<AbilityLineType, AbilityRank>& combo = combos[slot - 1];
      AbilityPreset setup;
      setup.set_rank(combo.second);
      AbilityLine& line = *setup.add_lines();
      line.set_type(combo.first);
      line.set_rank(combo.second);
      trial.SetAbility(setup, presets[p]);
    }
    measured[task] = (*rates[p])(trial);
  });
  for (int p = 0; p < 2; ++p) {
    const double bare = measured[p * stride];
    for (std::size_t k = 0; k < combos.size(); ++k) {
      out[p]->rate[combos[k].first][combos[k].second] =
          measured[p * stride + 1 + k] - bare;
    }
  }
}

int64_t SpendHonorOnAbility(GameState& state, AbilityRank climb_to,
                            StatPreset preset, const AbilityWorth& worth) {
  int64_t spent = 0;
  while (!AbilitySettled(state.character.ability(preset), climb_to, worth)) {
    HoldForChase(state.character, preset, climb_to, worth);
    const int64_t cost = state.character.ability_reset_cost(preset);
    if (!state.character.ResetAbility(preset)) {
      return spent;  // not enough honor, or the panel isn't unlocked yet
    }
    spent += cost;
  }
  return spent;
}

bool AbilitySettled(const AbilityPreset& preset, AbilityRank climb_to,
                    const AbilityWorth& worth) {
  if (!AbilityBasicSettled(preset, climb_to, worth)) {
    return false;
  }
  if (climb_to >= ABILITY_RANK_LEGENDARY) {
    const UniqueTargets targets =
        UniqueTargetsFor(worth, BestTypeAt(worth, preset.rank()));
    int good_unique = 0;
    for (int i = 1; i < preset.lines_size(); ++i) {
      if (preset.lines(i).rank() == ABILITY_RANK_UNIQUE &&
          worth.Of(preset.lines(i)) >= targets.threshold) {
        ++good_unique;
      }
    }
    return good_unique >= targets.needed;
  }
  return true;
}

bool AbilityBasicSettled(const AbilityPreset& preset, AbilityRank climb_to,
                         const AbilityWorth& worth) {
  if (preset.rank() < climb_to || !GoalLanded(preset, worth)) {
    return false;
  }
  for (int i = 1; i < preset.lines_size(); ++i) {
    if (worth.Of(preset.lines(i)) <= 0.0) {
      return false;
    }
  }
  return true;
}

}  // namespace ms
