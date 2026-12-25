#include "analysis/progression/alts.h"

#include <algorithm>
#include <cstdint>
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

// A roster the player could raise next: the alts and mules it would leave, the
// farming seconds and meso it takes to get there, and the last line raised, for
// the report.
struct RosterChange {
  AltLevels alts;
  std::vector<LegionMember> mules;
  double seconds = 0.0;
  int64_t meso = 0;
  Job line = JOB_UNSPECIFIED;
  int level = 0;
  bool raises_mules = false;
};

// What the main makes before any change, which each is weighed against.
struct RosterBaseline {
  DropBasis basis;
  double rate = 0.0;   // meso a second on the map
  double boss = 0.0;   // BossRateOver
  double power = 0.0;  // the shopper's yardstick power
};

// What `change` is worth in meso, net of the farming it costs: the map's extra
// income over the rest of the run, plus the boss damage priced at what the
// shelf charges for as much. Measured by playing both fights with the alts in
// place, since two of the four link skills are buffs no closed form sees.
double WorthOf(Session& run, const RosterBaseline& now,
               const RosterChange& change) {
  const DropBasis& basis = now.basis;
  const Legion prev_legion = run.state.character.legion();
  const LegionSummary old_summary = run.state.character.legion_summary();
  WearAlts(run.state, change.alts, &change.mules);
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

  double kept = static_cast<double>(std::max<int64_t>(0, change.meso));
  double left =
      std::max(0.0, run.horizon - run.seconds - run.alt_debt - change.seconds);
  double worth =
      (rate_after - now.rate) * left + kept - change.seconds * now.rate;
  double per_meso = run.shopper.power_per_meso();
  if (now.boss > 0.0 && per_meso > 0.0) {
    worth += (boss_after / now.boss - 1.0) * now.power / per_meso;
  }
  return worth;
}

// The roster as it stands, for a change to be made to.
RosterChange Standing(const Session& run) {
  RosterChange change;
  change.alts = run.alts;
  change.mules = run.legion_mules;
  change.raises_mules = true;
  return change;
}

// Every link line a mule can be leveled from, in job order.
constexpr Job kMuleLines[] = {JOB_FIGHTER,
                              JOB_PAGE,
                              JOB_SPEARMAN,
                              JOB_FIRE_POISON_WIZARD,
                              JOB_ICE_LIGHTNING_WIZARD,
                              JOB_CLERIC,
                              JOB_HUNTER,
                              JOB_CROSSBOWMAN,
                              JOB_ASSASSIN,
                              JOB_BANDIT};

constexpr int kMaxAlts = kLegionLevelsCounted - 1;

int AltsLeveled(const Session& run) {
  return static_cast<int>(run.alts.size() + run.legion_mules.size());
}

// Adds fast Lv120 mules (~0.5d each, 2.6x more Legion levels per day of
// alt_debt than Lv140) to cross the next outer-grid rank quickly (reaching Rank
// 12 / 6,000 Legion = full 40/40 outer grid in ~16 days).
std::optional<RosterChange> AddMules(const Session& run) {
  constexpr int kMaxAdd = 10;
  const AltLadders& ladders = run.ladders->get();
  std::vector<Job> lines;
  for (Job line : kMuleLines) {
    AltLadders::const_iterator it = ladders.find(line);
    if (it != ladders.end() && it->second.seconds[1] > 0.0 &&
        it->second.seconds_140 > it->second.seconds[1] &&
        it->second.seconds_200 > it->second.seconds_140) {
      lines.push_back(line);
    }
  }
  const int room = kMaxAlts - AltsLeveled(run);
  if (lines.empty() || room <= 0) {
    return std::nullopt;
  }
  const LegionSummary summary = run.state.character.legion_summary();
  // Outer Legion grid expands only on even ranks (4, 6, 8, 10, 12 = 2k..6k).
  // Aiming at the next even rank avoids stalling on odd stepping-stone ranks
  // (e.g. Rank 8 -> Rank 9) that add zero outer-grid squares.
  const int target_rank = summary.rank < 12
                              ? std::min(12, ((summary.rank / 2) + 1) * 2)
                              : summary.rank + 1;
  const int deficit =
      std::max(1, target_rank * kLegionLevelPerRank - summary.legion_level);
  const int count =
      std::clamp((deficit + 119) / 120, 1, std::min(kMaxAdd, room));
  RosterChange change = Standing(run);
  change.level = 120;
  for (int i = 0; i < count; ++i) {
    change.line = lines[(run.legion_mules.size() + i) % lines.size()];
    const AltLadder& ladder = ladders.at(change.line);
    change.mules.push_back({change.line, change.level});
    change.seconds += ladder.seconds[1];
    change.meso += std::max<int64_t>(0, ladder.meso[1]);
  }
  return change;
}

// Raises Lv120 mules to Lv140 (+20 levels and +1 Legion point each). Before
// Rank 12, only once all 41 slots are filled and the main is Lv275+, to unlock
// the 40/40 outer grid; from Rank 12, only at main Lv285+, so the extra points
// never steal Lv285 boss level parity.
std::optional<RosterChange> RaiseMulesTo140(const Session& run) {
  constexpr int kMaxRaised = 6;
  const AltLadders& ladders = run.ladders->get();
  const LegionSummary summary = run.state.character.legion_summary();
  const int main_level = run.state.character.proto().level();
  const bool filling = summary.rank < 12;
  if (filling ? AltsLeveled(run) < kMaxAlts || main_level < 275
              : main_level < 285) {
    return std::nullopt;
  }
  int count = kMaxRaised;
  if (filling) {
    count = std::max(
        count, (12 * kLegionLevelPerRank - summary.legion_level + 19) / 20);
  }
  RosterChange change = Standing(run);
  change.level = 140;
  int raised = 0;
  for (LegionMember& mule : change.mules) {
    if (raised >= count) {
      break;
    }
    if (mule.level >= 140 || ladders.count(mule.job) == 0) {
      continue;
    }
    const AltLadder& ladder = ladders.at(mule.job);
    if (ladder.seconds_140 <= ladder.seconds[1]) {
      continue;
    }
    mule.level = 140;
    change.line = mule.job;
    change.seconds += ladder.seconds_140 - ladder.seconds[1];
    change.meso += std::max<int64_t>(0, ladder.meso_140 - ladder.meso[1]);
    ++raised;
  }
  if (raised == 0) {
    return std::nullopt;
  }
  return change;
}

// Raises the quickest Lv140 mule to Lv200, between Rank 12 and 16 for a main at
// Lv285+.
std::optional<RosterChange> RaiseAMuleTo200(const Session& run) {
  const int rank = run.state.character.legion_summary().rank;
  if (rank < 12 || rank >= 16 || run.state.character.proto().level() < 285) {
    return std::nullopt;
  }
  const AltLadders& ladders = run.ladders->get();
  RosterChange change = Standing(run);
  LegionMember* quickest = nullptr;
  for (LegionMember& mule : change.mules) {
    if (mule.level < 140 || mule.level >= 200 || ladders.count(mule.job) == 0) {
      continue;
    }
    const AltLadder& ladder = ladders.at(mule.job);
    const double seconds = ladder.seconds_200 - ladder.seconds_140;
    if (seconds <= 0.0 || (quickest != nullptr && seconds >= change.seconds)) {
      continue;
    }
    quickest = &mule;
    change.seconds = seconds;
    change.meso = std::max<int64_t>(0, ladder.meso_200 - ladder.meso_140);
  }
  if (quickest == nullptr) {
    return std::nullopt;
  }
  quickest->level = 200;
  change.line = quickest->job;
  change.level = 200;
  return change;
}

// Every change on offer today: the next rung of each link line, then the mules.
std::vector<RosterChange> RosterChanges(const Session& run) {
  std::vector<RosterChange> changes;
  for (const AltStep& step : AltSteps(run.ladders->get(), run.alts,
                                      run.state.character.proto().job())) {
    RosterChange change = Standing(run);
    change.raises_mules = false;
    change.alts[step.line] = step.level;
    change.line = step.line;
    change.level = step.level;
    change.seconds = step.seconds;
    change.meso = step.meso;
    changes.push_back(std::move(change));
  }
  // Wait until 6th Job (Lv260) before building non-link Legion mules so early
  // leveling, 6th Job unlock and daily Sacred Symbol start are never delayed.
  // Past day 240, protect Lv285 boss level parity before taking more mule debt.
  const int main_level = run.state.character.proto().level();
  if (!run.state.character.legion_unlocked() || main_level < 260 ||
      (main_level < 285 && run.seconds >= 240.0 * kDaySeconds)) {
    return changes;
  }
  for (std::optional<RosterChange> change :
       {AddMules(run), RaiseMulesTo140(run), RaiseAMuleTo200(run)}) {
    if (change.has_value()) {
      changes.push_back(*std::move(change));
    }
  }
  return changes;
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
  const std::vector<RosterChange> changes = RosterChanges(run);
  if (changes.empty()) {
    return;
  }
  RosterBaseline now;
  now.basis = DropBasisFor(run.state, run.shopper.power_per_meso(),
                           run.shopper.yardstick());
  now.rate = FarmRate(run, now.basis);
  now.boss = BossRateOver(run.state, now.basis, kBookSeconds);
  now.power = run.shopper.Power(run.state);
  const RosterChange* best = nullptr;
  double best_worth = 0.0;
  for (const RosterChange& change : changes) {
    const double worth = WorthOf(run, now, change);
    if (worth > best_worth) {
      best = &change;
      best_worth = worth;
    }
  }
  if (best == nullptr) {
    return;
  }
  run.alts = best->alts;
  run.legion_mules = best->mules;
  WearAlts(run.state, run.alts, &run.legion_mules);
  if (best->raises_mules) {
    run.legion_measured = false;
  }
  run.alt_debt += best->seconds;
  const int64_t kept = std::max<int64_t>(0, best->meso);
  run.state.character.AddMeso(kept);
  run.climb.ledger.alt_meso += kept;
  run.purse.Note(run.state.character);
  run.climb.alts.push_back(
      {best->line, best->level, run.seconds, best->seconds});
}

}  // namespace ms
