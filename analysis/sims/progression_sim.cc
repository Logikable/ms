/* progression_sim: what a character reaches by the level cap. Reports how long
 * the climb takes, what it paid, and what the character is wearing at the end.
 *
 * It uses the real engine but skips ahead rather than ticking. Nothing that
 * decides earnings changes between two steps of the same level on the same map,
 * so the map is played until it settles and then for a cooldown cycle to
 * measure its rate, and the stretch until the next level or look is passed to
 * AwardCombatRewards at once. Every kill is still rolled for drops. What's lost
 * is HP drift within a stretch.
 *
 * The sweep plays what the player does between fights:
 *
 *   - every AP on the job's primary stat, and every SP into whichever
 *     skill measures best on the map being farmed;
 *   - honor spent rerolling both Inner Ability presets;
 *   - the whole Etc tab sold at each level;
 *   - the daily symbol claim;
 *   - the best weapon they can use and afford, its type measured;
 *   - remaining meso spent through GearShopper (scrolls, stars, symbols, cubes,
 *     flames, and consumables ranked by damage per meso);
 *   - and the map that pays the most EXP among those they survive (detouring
 *     for a missing Arcane Symbol when one drops within a day).
 *
 * The player opens the game a handful of times a day, less often as the climb
 * slows (see LooksPerDay), and the character farms the whole time.
 *
 * Three sections, each behind its own flag:
 *
 *   --playtime  how long each branch takes to each level, and what it
 *               earned on the way.
 *   --ledger    where the meso went and what the character has to show
 *               for it.
 *   --boss_report
 *               the level and playtime of each fight's first clear, and
 *               how far the branches that never won got. Read it with
 *               --total_days, which gives every branch one time budget.
 *
 * The sweep climbs the branches that take a 4th advancement; --branch picks any
 * one. A run far slower than usual is a bug to chase.
 *
 * --checkpoint_at saves each climb at a level and resumes the next run there.
 * Files are stamped with the binary and named for the flags that shaped the
 * climb. Resumes past ~180 can differ from a full climb because GearShopper's
 * state is not saved, and --checkpoint_at cannot be combined with --stats_out.
 *
 *   bazelisk run //analysis/sims:progression_sim
 *   bazelisk run //analysis/sims:progression_sim -- --detail
 *   bazelisk run //analysis/sims:progression_sim -- --checkpoint_at=160
 *   bazelisk run //analysis/sims:progression_sim -- --branch=DARK_KNIGHT
 *   bazelisk run //analysis/sims:progression_sim -- --total_days=30 --runs=3
 */
#include <algorithm>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <map>
#include <numeric>
#include <string>
#include <utility>
#include <vector>

#include "absl/flags/flag.h"
#include "absl/flags/parse.h"
#include "absl/log/log.h"
#include "absl/strings/ascii.h"
#include "absl/strings/str_split.h"
#include "absl/strings/string_view.h"
#include "analysis/checkpoint.h"
#include "analysis/exact.h"
#include "analysis/parallel.h"
#include "analysis/plan/alt_plan.h"
#include "analysis/progression/climb.h"
#include "analysis/progression/climb_record.h"
#include "analysis/progression/flags.h"
#include "analysis/progression/report_bosses.h"
#include "analysis/progression/report_climb.h"
#include "analysis/progression/report_drops.h"
#include "analysis/progression/report_format.h"
#include "analysis/progression/report_gear.h"
#include "analysis/progression/report_sheet.h"
#include "analysis/run_stats.h"
#include "analysis/sim_jobs.h"
#include "analysis/sim_world.h"
#include "src/character/exp_table.h"
#include "src/character/job_branch.h"
#include "src/game_state.h"
#include "src/protos/character.pb.h"

ABSL_FLAG(bool, exact, false,
          "Take none of the speed cuts that trade accuracy for time: the "
          "baseline every cut is checked against, within 5%.");
// Fixes the random stream, so a real change isn't hidden in roll noise. Change
// it to see how much of a number is the seed.
ABSL_FLAG(int, seed, 20260813, "The random stream every climb draws from.");
ABSL_FLAG(bool, playtime, true, "Print how long the climb takes.");
ABSL_FLAG(bool, ledger, true,
          "Print what the climb spent and what it is wearing at the cap.");
ABSL_FLAG(bool, boss_report, true,
          "Print where each fight falls across the branches: the level of the "
          "first clear, the clock at it, and how far the branches that never "
          "won it got.");
ABSL_FLAG(int, runs, 1,
          "Climbs per branch, each on its own seed. Drops are rolled, so one "
          "climb says almost nothing about whether a set completes.");
ABSL_FLAG(std::string, potential_dump, "",
          "A file to write every recorded potential to, line by line, for "
          "reading outside the report.");
ABSL_FLAG(std::string, branch, "",
          "One branch to climb, as its Job enum name without the JOB_ prefix "
          "(DARK_KNIGHT). Any branch at all, including the ones that stop at "
          "their 2nd or 3rd job and the sweep leaves out. Empty climbs the "
          "sweep, which waits on the slowest of them however many cores are "
          "free -- so name one when one is the question.");
ABSL_FLAG(int, threads, 0,
          "ParallelFor worker pool size (0 = CPUs allowed to this process).");

namespace ms {
namespace {

// The branches to climb: those that take a 4th advancement, or the one(s)
// --branch names (comma-separated). A branch that stops earlier was never built
// to reach the cap, so measuring it past its own advancement measures a build
// nobody plays.
std::vector<Job> BranchesToClimb() {
  const std::string& name = absl::GetFlag(FLAGS_branch);
  if (!name.empty()) {
    std::vector<Job> wanted;
    for (absl::string_view part :
         absl::StrSplit(name, ',', absl::SkipEmpty())) {
      wanted.push_back(
          ParseBranch(std::string(absl::StripAsciiWhitespace(part))));
    }
    return wanted;
  }
  std::vector<Job> wanted;
  for (Job branch : EveryBranch()) {
    if (StageOf(branch) >= 4) {
      wanted.push_back(branch);
    }
  }
  return wanted;
}

// One alt climb per line a main could level, for each distinct run seed in the
// sweep, so every (branch, seed) run depends only on its own seed regardless of
// --runs or --seed offset.
std::vector<AltLadders> ClimbAlts(const Catalogs& catalogs,
                                  const std::vector<std::string>& maps,
                                  unsigned int base_seed, int per_branch) {
  // One alt a line: the line's link skill is the same whichever branch
  // carries it.
  std::map<Job, Job> by_line;
  for (Job branch : EveryBranch()) {
    if (StageOf(branch) >= 4) {
      by_line[LineOf(branch)] = branch;
    }
  }
  std::vector<Job> lines;
  for (const std::pair<const Job, Job>& entry : by_line) {
    lines.push_back(entry.second);
  }
  const int line_count = static_cast<int>(lines.size());
  std::vector<AltLadder> climbed(per_branch * line_count);
  ParallelFor(per_branch * line_count, [&](int k) {
    const int run_index = k / line_count;
    const int line_index = k % line_count;
    climbed[k] =
        ClimbAlt(catalogs, lines[line_index], maps, base_seed + run_index);
  });
  std::vector<AltLadders> by_run(per_branch);
  for (int r = 0; r < per_branch; ++r) {
    for (int i = 0; i < line_count; ++i) {
      by_run[r][LineOf(lines[i])] = climbed[r * line_count + i];
    }
  }
  return by_run;
}

// Where this sweep's climbs are saved. Computed once, because preparing the
// directory deletes another build's files, and two threads doing that at once
// would delete each other's.
Checkpointing PrepareCheckpoints() {
  Checkpointing saves;
  saves.level = absl::GetFlag(FLAGS_checkpoint_at);
  if (saves.level <= 0) {
    return saves;
  }
  saves.stamp = CheckpointStamp();
  saves.dir = PrepareCheckpointDir("progression_sim", saves.stamp);
  if (saves.dir.empty()) {
    LOG(WARNING) << "no checkpoint directory; climbing the whole way";
    saves.level = 0;
  }
  return saves;
}

void PrintReports(const Catalogs& catalogs, const std::vector<Job>& branches,
                  const std::vector<std::vector<Climb>>& runs,
                  const AltLadders& first_ladders) {
  std::vector<Climb> typical;
  typical.reserve(branches.size());
  for (std::size_t i = 0; i < branches.size(); ++i) {
    typical.push_back(runs[i][TypicalRun(runs[i])]);
  }
  if (absl::GetFlag(FLAGS_playtime)) {
    PrintPlaytime(catalogs, branches, typical);
    PrintMeso(branches, typical);
    PrintHonor(branches, typical);
    PrintAbility(branches, typical);
  }
  if (absl::GetFlag(FLAGS_ledger)) {
    PrintLedger(branches, typical);
  }
  // The Frozen table skips branches that stop at their 2nd job (only reachable
  // through --branch): a 2nd job stays off the top maps, and the cape only
  // drops up there.
  PrintFrozenDrops(branches, typical);
  PrintTokenOdds(branches, typical);
  PrintTargets(branches, runs);
  if (absl::GetFlag(FLAGS_boss_report)) {
    PrintBossTimeline(catalogs, branches, typical);
    PrintMesoLedger(branches, typical);
    PrintRunQuotes(branches, typical);
    PrintAlts(first_ladders, branches, typical);
    PrintCubing(branches, typical);
    PrintFlaming(branches, typical);
    PrintPotentialLevels(branches, typical);
    PrintDefence(catalogs, branches, typical);
    int weakest = WeakestBranch(catalogs, typical);
    PrintCharacterSheet(catalogs, branches[weakest], typical[weakest]);
  }
  PrintBossReadiness(catalogs, branches, typical);
  if (absl::GetFlag(FLAGS_drop_use)) {
    PrintDropUse(catalogs, runs);
    PrintLeftovers(runs);
    PrintScrollWaits(runs);
  }
  if (!absl::GetFlag(FLAGS_potential_dump).empty()) {
    DumpPotentials(absl::GetFlag(FLAGS_potential_dump), branches, typical);
  }
}

void Run() {
  Catalogs catalogs = LoadCatalogs();
  std::vector<std::string> maps = HuntingGrounds(catalogs);
  std::vector<Job> branches = BranchesToClimb();
  int per_branch = std::max(1, absl::GetFlag(FLAGS_runs));

  // Each run climbs its own character, so they all run at once. Rows are
  // printed afterwards in the table's order, not the order threads finished.
  int count = static_cast<int>(branches.size());
  const std::string stats_out = absl::GetFlag(FLAGS_stats_out);
  if (!stats_out.empty() && absl::GetFlag(FLAGS_checkpoint_at) > 0) {
    LOG(ERROR) << "--stats_out can't be combined with --checkpoint_at";
    return;
  }
  Checkpointing saves = PrepareCheckpoints();
  // The alt climbs go first, on the whole pool: run beside the mains, they
  // shared one thread with sixteen climbs, and every main waited ~20s on them
  // at the Link Skills level.
  const unsigned int base_seed =
      static_cast<unsigned int>(absl::GetFlag(FLAGS_seed));
  const std::vector<AltLadders> ladders =
      ClimbAlts(catalogs, maps, base_seed, per_branch);
  std::vector<std::vector<Climb>> runs(count, std::vector<Climb>(per_branch));
  // Longest first, so the last climbs to finish aren't the slow ones: a job
  // with its 6th written climbs past 260 and plays its HEXA Matrix, about
  // half as long again as the rest. Which climb lands in which slot doesn't
  // change: the order only schedules.
  std::vector<int> order(count * per_branch);
  std::iota(order.begin(), order.end(), 0);
  std::stable_partition(order.begin(), order.end(), [&](int i) {
    return SixthJobWritten(branches[i % count]);
  });
  ParallelFor(count * per_branch, [&](int k) {
    const int i = order[k];
    const int run_index = i / count;
    unsigned int seed = base_seed + run_index;
    runs[i % count][run_index] = Play(catalogs, branches[i % count], maps, seed,
                                      saves, &ladders[run_index]);
  });

  if (!stats_out.empty()) {
    std::string rows;
    for (const std::vector<Climb>& branch : runs) {
      for (const Climb& climb : branch) {
        AppendStatsRows(climb.stats, &rows);
      }
    }
    std::ofstream(stats_out) << rows;
  }

  PrintReports(catalogs, branches, runs, ladders[0]);
}

}  // namespace
}  // namespace ms

int main(int argc, char** argv) {
  absl::ParseCommandLine(argc, argv);
  if (absl::GetFlag(FLAGS_threads) > 0) {
    ms::SetParallelThreads(absl::GetFlag(FLAGS_threads));
  }
  ms::SetExact(absl::GetFlag(FLAGS_exact));
  // The daily reset reads local time; see kSimEpoch.
  setenv("TZ", "UTC", /*overwrite=*/1);
  tzset();
  ms::Run();
  return 0;
}
