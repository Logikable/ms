// The report on the fights: first clears, near misses and the final DPM.
#ifndef MS_ANALYSIS_PROGRESSION_REPORT_BOSSES_H_
#define MS_ANALYSIS_PROGRESSION_REPORT_BOSSES_H_

#include <string>
#include <vector>

#include "analysis/plan/ability_plan.h"
#include "analysis/plan/hyper_plan.h"
#include "analysis/plan/skill_plan.h"
#include "analysis/progression/climb_record.h"
#include "analysis/sim_world.h"
#include "src/character/account/noblesse_plan.h"
#include "src/game_state.h"
#include "src/protos/boss.pb.h"
#include "src/protos/character.pb.h"

namespace ms {

void PrintBossReadiness(const Catalogs& catalogs,
                        const std::vector<Job>& branches,
                        const std::vector<Climb>& climbs);

// Every fight a player can actually enter, in unlock order. Read from the
// catalog rather than the climbs, so a fight no branch reached still gets a
// row.
struct FightRow {
  std::string key;
  std::string boss;  // catalog key alone; the key above joins it
  std::string label;
  int unlock_level = 0;
  const BossDifficulty* difficulty = nullptr;
};

std::vector<FightRow> LiveFights(const Catalogs& catalogs);

// One branch's standing with one fight at the end of its run.
struct FightStanding {
  int level = 0;            // level of the first clear, 0 if never won
  double seconds = -1.0;    // playtime at that clear
  double after_cap = -1.0;  // how much of that came after the cap
  double best_done = 0.0;   // most of the fight any attempt would clear
  int attempts = 0;
  int reached = 0;  // level the branch itself reached
};

FightStanding StandingOn(const Climb& climb, const std::string& key);

// When each fight happens in a character's life: the level of the first clear,
// or the playtime for fights that unlock at the cap.
void PrintBossTimeline(const Catalogs& catalogs,
                       const std::vector<Job>& branches,
                       const std::vector<Climb>& climbs);

}  // namespace ms

#endif  // MS_ANALYSIS_PROGRESSION_REPORT_BOSSES_H_
