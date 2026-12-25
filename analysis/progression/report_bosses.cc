#include "analysis/progression/report_bosses.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <limits>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "absl/strings/str_cat.h"
#include "analysis/plan/ability_plan.h"
#include "analysis/plan/hyper_plan.h"
#include "analysis/plan/skill_plan.h"
#include "analysis/progression/climb_record.h"
#include "analysis/progression/report_format.h"
#include "analysis/sim_boss.h"
#include "analysis/sim_format.h"
#include "analysis/sim_jobs.h"
#include "analysis/sim_world.h"
#include "src/character/account/noblesse_plan.h"
#include "src/character/exp_table.h"
#include "src/combat/boss/liberation.h"
#include "src/combat/encounter.h"
#include "src/combat/measure.h"
#include "src/game_state.h"
#include "src/protos/boss.pb.h"
#include "src/protos/character.pb.h"

namespace ms {
namespace {

// The fight a log describes, looked up in the catalog, or null if the catalog
// no longer has it.
const BossDifficulty* FightIn(const Catalogs& catalogs, const BossLog& log) {
  std::map<std::string, Boss>::const_iterator boss =
      catalogs.bosses.find(log.boss);
  if (boss == catalogs.bosses.end() ||
      log.difficulty >= boss->second.difficulties_size()) {
    return nullptr;
  }
  return &boss->second.difficulties(log.difficulty);
}

// One boss's row: the fastest clear time against the fight's time limit.
void PrintReadinessRow(const Catalogs& catalogs, const BossLog& log) {
  const BossDifficulty* difficulty = FightIn(catalogs, log);
  if (difficulty == nullptr) {
    return;
  }
  int clock = difficulty->time_limit_seconds();
  char rate[16];
  FormatShort(BossTotalHp(catalogs.mobs, *difficulty) / log.best_seconds, rate,
              sizeof(rate));
  std::printf("  %-18s %8s %9s %7.0f%% %10s %9lld\n", log.label.c_str(),
              FightClock(log.best_seconds).c_str(), FightClock(clock).c_str(),
              100.0 * log.best_seconds / clock, rate,
              static_cast<long long>(log.best_power));
}

}  // namespace

void PrintBossReadiness(const Catalogs& catalogs,
                        const std::vector<Job>& branches,
                        const std::vector<Climb>& climbs) {
  std::printf(
      "\nWhat the quickest clear of each fight took, against the clock it "
      "allows. A boss never beaten\nis left out; the table above says which "
      "those were.\n");
  for (int i = 0; i < static_cast<int>(branches.size()); ++i) {
    std::printf("\n%s\n", BranchName(branches[i]).c_str());
    std::printf("  %-18s %8s %9s %8s %10s %9s\n", "fight", "best", "clock",
                "of it", "HP/s", "CP");
    std::printf("  %s\n", std::string(67, '-').c_str());
    for (const std::pair<const std::string, BossLog>& entry :
         climbs[i].bosses) {
      if (entry.second.best_seconds > 0.0) {
        PrintReadinessRow(catalogs, entry.second);
      }
    }
  }
}

std::vector<FightRow> LiveFights(const Catalogs& catalogs) {
  std::vector<FightRow> fights;
  for (const std::pair<const std::string, Boss>& entry : catalogs.bosses) {
    for (int i = 0; i < entry.second.difficulties_size(); ++i) {
      const BossDifficulty& difficulty = entry.second.difficulties(i);
      if (difficulty.coming_soon()) {
        continue;
      }
      fights.push_back(
          {FightKey(entry.first, i), entry.first,
           absl::StrCat(difficulty.name(), " ", entry.second.name()),
           difficulty.unlock_level(), &difficulty});
    }
  }
  std::sort(fights.begin(), fights.end(),
            [](const FightRow& a, const FightRow& b) {
              return a.unlock_level != b.unlock_level
                         ? a.unlock_level < b.unlock_level
                         : a.label < b.label;
            });
  return fights;
}

namespace {

// The fights plus the Liberation, which is no catalog boss and so has no
// difficulty: only the clear matrix reads a row without one.
std::vector<FightRow> WithLiberation(std::vector<FightRow> fights) {
  FightRow liberation{kLiberationKey, kLiberationKey,
                      absl::StrCat("Genesis ", kLiberationName),
                      kLiberationLevel, nullptr};
  fights.insert(std::upper_bound(fights.begin(), fights.end(), liberation,
                                 [](const FightRow& a, const FightRow& b) {
                                   return a.unlock_level < b.unlock_level;
                                 }),
                liberation);
  return fights;
}

// The last level a climb reached, which for a run that ran out of time is where
// it stopped rather than the cap.
int LevelReached(const Climb& climb) {
  return climb.stints.empty() ? 1 : climb.stints.back().level;
}

// The level the boss tables report clears past by playtime: 300, where every
// branch climbs.
int ReportCap() {
  return kMaxLevel;
}

// Playtime when the climb first reached `level`, or -1 if it never did.
double SecondsReaching(const Climb& climb, int level) {
  if (LevelReached(climb) < level) {
    return -1.0;
  }
  double seconds = 0.0;
  for (const Stint& stint : climb.stints) {
    if (stint.level < level) {
      seconds += stint.seconds;
    }
  }
  return seconds;
}

}  // namespace

FightStanding StandingOn(const Climb& climb, const std::string& key) {
  FightStanding standing;
  standing.reached = LevelReached(climb);
  std::map<std::string, BossLog>::const_iterator log = climb.bosses.find(key);
  if (log == climb.bosses.end()) {
    return standing;
  }
  standing.attempts = log->second.attempts;
  standing.best_done = log->second.best_done;
  standing.level = log->second.first_clear_level;
  standing.seconds = log->second.first_clear_seconds;
  const double cap = SecondsReaching(climb, ReportCap());
  if (standing.level > 0 && cap >= 0.0 && standing.seconds > cap) {
    standing.after_cap = standing.seconds - cap;
  }
  return standing;
}

namespace {

// When a clear happened in a character's life. A fight beaten at the cap is
// reported by playtime instead of level, since every branch that waits that
// long would otherwise show the same capped level.
struct ClearPoint {
  int level = 0;            // 0 if never won
  double after_cap = -1.0;  // playtime past the cap at the clear
};

std::string ClearCell(const ClearPoint& point) {
  if (point.level == 0) {
    return "never";
  }
  if (point.level < ReportCap()) {
    return absl::StrCat("Lv", point.level);
  }
  return absl::StrCat("+", Clock(std::max(point.after_cap, 0.0)));
}

// The main table: every fight against every branch, one cell each. A summary
// like a median or spread would hide what the table is read for: which branches
// are in the "never" column.
void PrintClearMatrix(const std::vector<FightRow>& fights,
                      const std::vector<Job>& branches,
                      const std::vector<Climb>& climbs) {
  std::printf("  %-20s %6s %8s", "fight", "opens", "cleared");
  for (Job branch : branches) {
    std::printf(" %7s", BranchAbbrev(branch).c_str());
  }
  std::printf("\n  %s\n", std::string(33 + 8 * branches.size(), '-').c_str());
  for (const FightRow& fight : fights) {
    std::vector<std::string> cells;
    int cleared = 0;
    for (const Climb& climb : climbs) {
      FightStanding standing = StandingOn(climb, fight.key);
      cells.push_back(ClearCell({standing.level, standing.after_cap}));
      cleared += standing.level > 0 ? 1 : 0;
    }
    std::printf("  %-20s %6s %4d/%-3d", fight.label.c_str(),
                absl::StrCat("Lv", fight.unlock_level).c_str(), cleared,
                static_cast<int>(branches.size()));
    for (const std::string& cell : cells) {
      std::printf(" %7s", cell.c_str());
    }
    std::printf("\n");
  }
}

// One fight, branch by branch, fastest first. The two time columns matter once
// a fight unlocks at the cap and every level column shows the same.
void PrintFightDetail(const Catalogs& catalogs, const FightRow& fight,
                      const std::vector<Job>& branches,
                      const std::vector<Climb>& climbs) {
  char hp[16];
  FormatShort(BossTotalHp(catalogs.mobs, *fight.difficulty), hp, sizeof(hp));
  std::printf("\n%s -- opens Lv%d, %s HP, %s clock\n", fight.label.c_str(),
              fight.unlock_level, hp,
              FightClock(fight.difficulty->time_limit_seconds()).c_str());
  std::printf("  %-15s %11s %13s %11s %10s %6s\n", "branch", "first clear",
              "total played", "after cap", "most down", "tries");

  std::vector<std::pair<double, int>> order;
  for (int i = 0; i < static_cast<int>(branches.size()); ++i) {
    FightStanding standing = StandingOn(climbs[i], fight.key);
    order.push_back({standing.level > 0
                         ? standing.seconds
                         : std::numeric_limits<double>::infinity(),
                     i});
  }
  std::sort(order.begin(), order.end());

  for (const std::pair<double, int>& row : order) {
    FightStanding standing = StandingOn(climbs[row.second], fight.key);
    std::string when = "never";
    if (standing.level > 0) {
      when = absl::StrCat("Lv", standing.level);
    } else if (standing.attempts == 0) {
      // Never unlocked for them: they stopped below its required level.
      when = absl::StrCat("<Lv", fight.unlock_level);
    }
    char done[16];
    std::snprintf(done, sizeof(done), "%.0f%%", 100.0 * standing.best_done);
    std::printf("  %-15s %11s %13s %11s %10s %6d\n",
                BranchName(branches[row.second]).c_str(), when.c_str(),
                Clock(standing.level > 0 ? standing.seconds : -1.0).c_str(),
                Clock(standing.after_cap).c_str(),
                standing.attempts == 0 ? "-" : done, standing.attempts);
  }
}

// The hardest fight in the game: the last one on the ladder, by unlock level
// and then HP. Null if the catalog has no fights.
const FightRow* HardestFight(const Catalogs& catalogs,
                             const std::vector<FightRow>& fights) {
  const FightRow* hardest = nullptr;
  int64_t hardest_hp = 0;
  for (const FightRow& fight : fights) {
    int64_t body = BossTotalHp(catalogs.mobs, *fight.difficulty);
    if (hardest == nullptr ||
        std::make_pair(fight.unlock_level, body) >
            std::make_pair(hardest->unlock_level, hardest_hp)) {
      hardest = &fight;
      hardest_hp = body;
    }
  }
  return hardest;
}

// How long a build is played to measure its throughput: an endgame fight's time
// limit, long enough for every cooldown to come around several times.
constexpr double kDpmSeconds = 30.0 * 60.0;

// Damage per minute one branch's final build deals to `fight`, or 0 if it can't
// fight at all.
double FinalDpm(const Catalogs& catalogs, const FightRow& fight,
                const Climb& climb) {
  GameState state = NewState(catalogs, 1);
  state.bosses = catalogs.bosses;
  state.character.RestoreFrom(climb.final_character, state.equips, state.items);
  int phase = BossObjectivePhase(state.mobs, *fight.difficulty);
  CombatParams params =
      ComputeBossParams(state, fight.boss, *fight.difficulty, phase);
  if (!params.active) {
    return 0.0;
  }
  Sequence played = MeasureFight(params, kDpmSeconds);
  return played.seconds > 0.0 ? played.damage / played.seconds * 60.0 : 0.0;
}

// Every branch's final build against the hardest fight, measured rather than
// fought, so a branch that never won still shows a throughput. Played for
// kDpmSeconds, since a boss runs in real seconds at any level.
void PrintFinalDpm(const Catalogs& catalogs,
                   const std::vector<FightRow>& fights,
                   const std::vector<Job>& branches,
                   const std::vector<Climb>& climbs) {
  const FightRow* fight = HardestFight(catalogs, fights);
  if (fight == nullptr) {
    return;
  }
  int64_t body = BossTotalHp(catalogs.mobs, *fight->difficulty);
  char hp[16];
  FormatShort(static_cast<double>(body), hp, sizeof(hp));
  std::printf(
      "\nWhat each branch's final build does to %s, measured rather than "
      "cleared: its parts stood\nup for %s and never falling, at the bossing "
      "preset. %s to take down, so the clear that\nimplies is what the "
      "throughput asks for with nothing left to the clock.\n\n",
      fight->label.c_str(), FightClock(kDpmSeconds).c_str(), hp);
  std::printf("  %-16s %10s %10s\n", "branch", "DPM", "implies");
  std::printf("  %s\n", std::string(38, '-').c_str());

  std::vector<std::pair<double, int>> order;
  for (int i = 0; i < static_cast<int>(branches.size()); ++i) {
    order.push_back({FinalDpm(catalogs, *fight, climbs[i]), i});
  }
  std::sort(order.begin(), order.end(), std::greater<std::pair<double, int>>());
  for (const std::pair<double, int>& row : order) {
    char dpm[16];
    FormatShort(row.first, dpm, sizeof(dpm));
    std::printf(
        "  %-16s %10s %10s\n", BranchName(branches[row.second]).c_str(), dpm,
        Clock(row.first > 0.0 ? body / (row.first / 60.0) : -1.0).c_str());
  }
}

}  // namespace

void PrintBossTimeline(const Catalogs& catalogs,
                       const std::vector<Job>& branches,
                       const std::vector<Climb>& climbs) {
  std::printf(
      "\nWhere each fight falls, over the typical run of every branch: the "
      "level its first clear\ncame at. A cell reading +Nh is a clear at the "
      "cap, timed from Lv%d, since every branch\nthat waited that long would "
      "otherwise print the same level.\n\n",
      ReportCap());
  std::vector<FightRow> fights = LiveFights(catalogs);
  PrintClearMatrix(WithLiberation(fights), branches, climbs);
  PrintFinalDpm(catalogs, fights, branches, climbs);
  for (const FightRow& fight : fights) {
    PrintFightDetail(catalogs, fight, branches, climbs);
  }
}

}  // namespace ms
