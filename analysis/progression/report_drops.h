// The report on what dropped, what was used, and what never came.
#ifndef MS_ANALYSIS_PROGRESSION_REPORT_DROPS_H_
#define MS_ANALYSIS_PROGRESSION_REPORT_DROPS_H_

#include <vector>

#include "analysis/progression/climb_record.h"
#include "analysis/sim_world.h"
#include "src/protos/character.pb.h"

namespace ms {

// How long the boss preset's pieces a dropped scroll fits took to fill every
// upgrade slot, by the scroll's drop, over every run.
void PrintScrollWaits(const std::vector<std::vector<Climb>>& runs);

// Every boss drop but soul shards over every whole run: what dropped, what is
// still held unworn at the end, and what went in between.
void PrintLeftovers(const std::vector<std::vector<Climb>>& runs);

// Every boss drop over every run: the days it mattered, what dropped then (the
// median run) against what was used (nine runs in ten use no more), and the
// boss drop rate the clears rolled at, beside the rates the tables give it.
void PrintDropUse(const Catalogs& catalogs,
                  const std::vector<std::vector<Climb>>& runs);

// Whether the character can afford the gear the cap requires, stated against
// the targets rather than left for the reader to work out from the tables.
void PrintTargets(const std::vector<Job>& branches,
                  const std::vector<std::vector<Climb>>& runs);

}  // namespace ms

#endif  // MS_ANALYSIS_PROGRESSION_REPORT_DROPS_H_
