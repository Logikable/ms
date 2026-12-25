// The --stats_out rows of a finished climb.
#ifndef MS_ANALYSIS_PROGRESSION_CLIMB_STATS_H_
#define MS_ANALYSIS_PROGRESSION_CLIMB_STATS_H_

#include "analysis/progression/climb_record.h"
#include "analysis/progression/session.h"
#include "analysis/run_stats.h"
#include "analysis/sim_world.h"

namespace ms {

RunStats StatsOf(const Catalogs& catalogs, const Session& run,
                 const Climb& climb);

}  // namespace ms

#endif  // MS_ANALYSIS_PROGRESSION_CLIMB_STATS_H_
