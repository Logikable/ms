#include "analysis/progression/alts.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <utility>
#include <vector>

#include "analysis/drop_value.h"
#include "analysis/meso_rate.h"
#include "analysis/parallel.h"
#include "analysis/plan/ability_plan.h"
#include "analysis/plan/alt_plan.h"
#include "analysis/plan/hyper_plan.h"
#include "analysis/plan/legion_plan.h"
#include "analysis/plan/skill_plan.h"
#include "analysis/progression/farm.h"
#include "analysis/progression/session.h"
#include "src/character/account/legion.h"
#include "src/character/account/link.h"
#include "src/character/account/noblesse_plan.h"
#include "src/character/job_branch.h"
#include "src/character/stat_preset.h"
#include "src/combat/encounter.h"
#include "src/game_state.h"
#include "src/protos/character.pb.h"
#include "src/protos/legion.pb.h"

namespace ms {
void WearAlts(GameState& state, const AltLevels& alts,
              const std::vector<LegionMember>* mules) {
  state.character.set_link_tally(AltTally(alts));
  state.character.ReconcileLinkSkills(state.skills);
  const Job own_line = LineOf(state.character.proto().job());
  std::vector<LegionMember> roster;
  for (const auto& [line, level] : alts) {
    if (line != own_line && level > 0) {
      roster.push_back({line, level});
    }
  }
  if (mules != nullptr) {
    roster.insert(roster.end(), mules->begin(), mules->end());
  }
  state.character.set_legion_roster(roster);
}

double PayAltDebt(Session& run, double seconds) {
  double owed = std::min(run.alt_debt, seconds);
  run.alt_debt -= owed;
  return seconds - owed;
}

namespace {

// Meso a second the character makes on the map as they stand, from a played
// fight.
double FarmRate(Session& run, const DropBasis& basis) {
  CombatParams params = ComputeCombatParams(run.state);
  Yield yield = MeasureYield(run.state, params);
  if (yield.died) {
    return 0.0;
  }
  return MesoPerSecondFor(
      run.state, CrowdFor(run.state, basis, params, yield.kills_per_second));
}

// What taking `step` is worth in meso, net of the farming it costs: the map's
// extra income over the rest of the run, plus the boss damage priced at what
// the shelf charges for as much. Measured by playing both fights with the alt
// in place, since two of the four link skills are buffs no closed form sees.
double EvaluateRosterWorth(Session& run, const DropBasis& basis,
                           const AltLevels& next_alts,
                           const std::vector<LegionMember>& next_mules,
                           double seconds_cost, int64_t meso_kept, double rate,
                           double boss, double power) {
  const Legion prev_legion = run.state.character.legion();
  const LegionSummary old_summary = run.state.character.legion_summary();
  WearAlts(run.state, next_alts, &next_mules);
  if (run.state.character.legion_unlocked()) {
    const LegionSummary new_summary = run.state.character.legion_summary();
    const bool new_outer =
        !run.legion_measured ||
        LegionStatCap(LEGION_STAT_CRIT_DAMAGE, new_summary.rank) >
            LegionStatCap(LEGION_STAT_CRIT_DAMAGE, old_summary.rank);
    if (new_outer) {
      const LegionWorth farm_w = MeasureLegionWorth(
          run.state, StatPreset::kFirst, [&basis](GameState& state) {
            return CrowdRateOver(state, basis, kBookSeconds);
          });
      const LegionWorth boss_w = MeasureLegionWorth(
          run.state, StatPreset::kSecond, [&basis](GameState& state) {
            return BossRateOver(state, basis, kBookSeconds);
          });
      SpendLegionByWorth(run.state.character, StatPreset::kFirst, farm_w);
      SpendLegionByWorth(run.state.character, StatPreset::kSecond, boss_w);
    } else {
      SpendLegionByWorth(run.state.character, StatPreset::kFirst,
                         run.legion_farming);
      SpendLegionByWorth(run.state.character, StatPreset::kSecond,
                         run.legion_bossing);
    }
  }
  double after[2] = {0.0, 0.0};
  ParallelFor(2, [&](int i) {
    after[i] = i == 0 ? FarmRate(run, basis)
                      : BossRateOver(run.state, basis, kBookSeconds);
  });
  const double rate_after = after[0];
  const double boss_after = after[1];
  WearAlts(run.state, run.alts, &run.legion_mules);
  run.state.character.set_legion(prev_legion);

  double kept = static_cast<double>(std::max<int64_t>(0, meso_kept));
  double left =
      std::max(0.0, run.horizon - run.seconds - run.alt_debt - seconds_cost);
  double worth = (rate_after - rate) * left + kept - seconds_cost * rate;
  double per_meso = run.shopper.power_per_meso();
  if (boss > 0.0 && per_meso > 0.0) {
    worth += (boss_after / boss - 1.0) * power / per_meso;
  }
  return worth;
}

double AltWorth(Session& run, const DropBasis& basis, const AltStep& step,
                double rate, double boss, double power) {
  AltLevels with = run.alts;
  with[step.line] = step.level;
  return EvaluateRosterWorth(run, basis, with, run.legion_mules, step.seconds,
                             step.meso, rate, boss, power);
}

}  // namespace

void ConsiderAlts(Session& run) {
  if (run.ladders == nullptr || run.seconds < run.next_alt_look ||
      run.state.character.proto().level() < kLinkSkillsLevel) {
    return;
  }
  run.next_alt_look = run.seconds + kDaySeconds;
  if (run.alt_debt > 0.0) {
    return;
  }
  std::vector<AltStep> steps =
      AltSteps(run.ladders->get(), run.alts, run.state.character.proto().job());
  // Wait until 6th Job (Lv260) before building non-link Legion mules so early
  // leveling, 6th Job unlock and daily Sacred Symbol start are never delayed.
  // Past day 240, protect Lv285 boss level parity before taking more mule debt.
  const int main_level = run.state.character.proto().level();
  const bool lv285_safe =
      main_level >= 285 || run.seconds < 240.0 * kDaySeconds;
  const bool try_mules =
      run.state.character.legion_unlocked() && main_level >= 260 && lv285_safe;
  if (steps.empty() && !try_mules) {
    return;
  }
  DropBasis basis = DropBasisFor(run.state, run.shopper.power_per_meso(),
                                 run.shopper.yardstick());
  double rate = FarmRate(run, basis);
  double boss = BossRateOver(run.state, basis, kBookSeconds);
  double power = run.shopper.Power(run.state);
  const AltStep* best = nullptr;
  double best_worth = 0.0;
  for (const AltStep& step : steps) {
    double worth = AltWorth(run, basis, step, rate, boss, power);
    if (worth > best_worth) {
      best = &step;
      best_worth = worth;
    }
  }
  struct MuleBatch {
    std::vector<LegionMember> next_mules;
    double seconds = 0.0;
    int64_t meso = 0;
    Job label_line = JOB_UNSPECIFIED;
    int label_level = 0;
  };
  std::optional<MuleBatch> best_mule;
  if (try_mules) {
    const AltLadders& ladders = run.ladders->get();
    static constexpr Job kMuleLines[] = {JOB_FIGHTER,
                                         JOB_PAGE,
                                         JOB_SPEARMAN,
                                         JOB_FIRE_POISON_WIZARD,
                                         JOB_ICE_LIGHTNING_WIZARD,
                                         JOB_CLERIC,
                                         JOB_HUNTER,
                                         JOB_CROSSBOWMAN,
                                         JOB_ASSASSIN,
                                         JOB_BANDIT};
    std::vector<Job> avail_lines;
    for (Job line : kMuleLines) {
      auto it = ladders.find(line);
      if (it != ladders.end() && it->second.seconds[1] > 0.0 &&
          it->second.seconds_140 > it->second.seconds[1] &&
          it->second.seconds_200 > it->second.seconds_140) {
        avail_lines.push_back(line);
      }
    }
    const int max_alts = kLegionLevelsCounted - 1;
    const int cur_alts =
        static_cast<int>(run.alts.size() + run.legion_mules.size());
    const LegionSummary summary = run.state.character.legion_summary();
    // Outer Legion grid expands only on even ranks (4, 6, 8, 10, 12 = 2k..6k).
    // Aiming at the next even rank avoids stalling on odd stepping-stone ranks
    // (e.g. Rank 8 -> Rank 9) that add zero outer-grid squares.
    const int target_rank = summary.rank < 12
                                ? std::min(12, ((summary.rank / 2) + 1) * 2)
                                : summary.rank + 1;
    const int next_rank_level = target_rank * kLegionLevelPerRank;
    const int deficit = std::max(1, next_rank_level - summary.legion_level);

    // Candidate A: add fast Lv120 mules (~0.5d each, 2.6x more Legion levels
    // per day of alt_debt than Lv140) to cross the next outer-grid rank quickly
    // (reaching Rank 12 / 6,000 Legion = full 40/40 outer grid in ~16 days).
    const int max_add = 10;
    if (!avail_lines.empty() && cur_alts < max_alts) {
      const int add_count = std::clamp((deficit + 119) / 120, 1,
                                       std::min(max_add, max_alts - cur_alts));
      MuleBatch batch;
      batch.next_mules = run.legion_mules;
      for (int i = 0; i < add_count; ++i) {
        const Job line =
            avail_lines[(run.legion_mules.size() + i) % avail_lines.size()];
        const AltLadder& ladder = ladders.at(line);
        batch.next_mules.push_back({line, 120});
        batch.seconds += ladder.seconds[1];
        batch.meso += std::max<int64_t>(0, ladder.meso[1]);
        batch.label_line = line;
        batch.label_level = 120;
      }
      const double worth =
          EvaluateRosterWorth(run, basis, run.alts, batch.next_mules,
                              batch.seconds, batch.meso, rate, boss, power);
      if (worth > best_worth) {
        best_worth = worth;
        best = nullptr;
        best_mule = std::move(batch);
      }
    }
    // Candidate B: upgrade Lv120 mules -> Lv140 (+20 levels and +1 Legion point
    // each). Before Rank 12, allow once all 41 slots are filled and main is
    // Lv275+ to unlock the 40/40 outer grid; once Rank 12 is reached, wait for
    // main Lv285+ so extra points never steal Lv285 boss level parity.
    const bool allow_up140 =
        (summary.rank < 12 && cur_alts >= max_alts && main_level >= 275) ||
        (summary.rank >= 12 && main_level >= 285);
    if (allow_up140) {
      int up140 = 0;
      for (const LegionMember& m : run.legion_mules) {
        if (m.level < 140 && ladders.count(m.job) > 0 &&
            ladders.at(m.job).seconds_140 > ladders.at(m.job).seconds[1]) {
          ++up140;
        }
      }
      if (up140 > 0) {
        const int max_up = 6;
        const int up_count =
            summary.rank < 12
                ? std::min(up140, std::max(max_up, (12 * kLegionLevelPerRank -
                                                    summary.legion_level + 19) /
                                                       20))
                : std::min(max_up, up140);
        MuleBatch batch;
        batch.next_mules = run.legion_mules;
        int upgraded = 0;
        for (LegionMember& m : batch.next_mules) {
          if (upgraded >= up_count) {
            break;
          }
          if (m.level >= 140 || ladders.count(m.job) == 0) {
            continue;
          }
          const AltLadder& ladder = ladders.at(m.job);
          if (ladder.seconds_140 <= ladder.seconds[1]) {
            continue;
          }
          m.level = 140;
          batch.seconds += ladder.seconds_140 - ladder.seconds[1];
          batch.meso += std::max<int64_t>(0, ladder.meso_140 - ladder.meso[1]);
          batch.label_line = m.job;
          batch.label_level = 140;
          ++upgraded;
        }
        if (upgraded > 0) {
          const double worth =
              EvaluateRosterWorth(run, basis, run.alts, batch.next_mules,
                                  batch.seconds, batch.meso, rate, boss, power);
          if (worth > best_worth) {
            best_worth = worth;
            best = nullptr;
            best_mule = std::move(batch);
          }
        }
      }
    }
    if (summary.rank >= 12 && summary.rank < 16 && main_level >= 285) {
      int best_idx = -1;
      double best_dt = std::numeric_limits<double>::max();
      for (std::size_t i = 0; i < run.legion_mules.size(); ++i) {
        const LegionMember& m = run.legion_mules[i];
        if (m.level < 140 || m.level >= 200 || ladders.count(m.job) == 0) {
          continue;
        }
        const AltLadder& ladder = ladders.at(m.job);
        if (ladder.seconds_200 <= ladder.seconds_140) {
          continue;
        }
        const double dt = ladder.seconds_200 - ladder.seconds_140;
        if (dt < best_dt) {
          best_dt = dt;
          best_idx = static_cast<int>(i);
        }
      }
      if (best_idx >= 0) {
        MuleBatch batch;
        batch.next_mules = run.legion_mules;
        LegionMember& target = batch.next_mules[best_idx];
        const AltLadder& ladder = ladders.at(target.job);
        target.level = 200;
        batch.seconds = ladder.seconds_200 - ladder.seconds_140;
        batch.meso = std::max<int64_t>(0, ladder.meso_200 - ladder.meso_140);
        batch.label_line = target.job;
        batch.label_level = 200;
        const double worth =
            EvaluateRosterWorth(run, basis, run.alts, batch.next_mules,
                                batch.seconds, batch.meso, rate, boss, power);
        if (worth > best_worth) {
          best_worth = worth;
          best = nullptr;
          best_mule = std::move(batch);
        }
      }
    }
  }
  if (best_mule.has_value()) {
    run.legion_mules = std::move(best_mule->next_mules);
    WearAlts(run.state, run.alts, &run.legion_mules);
    run.legion_measured = false;
    run.alt_debt += best_mule->seconds;
    const int64_t kept = std::max<int64_t>(0, best_mule->meso);
    run.state.character.AddMeso(kept);
    run.climb.ledger.alt_meso += kept;
    run.purse.Note(run.state.character);
    run.climb.alts.push_back({best_mule->label_line, best_mule->label_level,
                              run.seconds, best_mule->seconds});
    return;
  }
  if (best == nullptr) {
    return;
  }
  run.alts[best->line] = best->level;
  WearAlts(run.state, run.alts, &run.legion_mules);
  run.alt_debt += best->seconds;
  int64_t kept = std::max<int64_t>(0, best->meso);
  run.state.character.AddMeso(kept);
  run.climb.ledger.alt_meso += kept;
  run.purse.Note(run.state.character);
  run.climb.alts.push_back(
      {best->line, best->level, run.seconds, best->seconds});
}

}  // namespace ms
