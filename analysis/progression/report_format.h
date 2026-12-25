// Formatting the report sections share.
#ifndef MS_ANALYSIS_PROGRESSION_REPORT_FORMAT_H_
#define MS_ANALYSIS_PROGRESSION_REPORT_FORMAT_H_

#include <string>
#include <vector>

#include "analysis/plan/ability_plan.h"
#include "analysis/plan/hyper_plan.h"
#include "analysis/plan/skill_plan.h"
#include "analysis/progression/climb_record.h"
#include "src/character/account/noblesse_plan.h"
#include "src/game_state.h"

namespace ms {

// Formats seconds as readable playtime: hours and minutes up to a day, then
// days and hours.
std::string Clock(double seconds);

// Formats a fight's length in minutes and seconds, rather than the hours used
// for playtime.
std::string FightClock(double seconds);

// The run the tables report for a branch: the one with the median time to the
// cap. An average of several climbs is a climb nobody played, and the tables
// should read as one character's.
int TypicalRun(const std::vector<Climb>& runs);

}  // namespace ms

#endif  // MS_ANALYSIS_PROGRESSION_REPORT_FORMAT_H_
