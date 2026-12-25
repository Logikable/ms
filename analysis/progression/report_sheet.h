// The weakest branch's character sheet.
#ifndef MS_ANALYSIS_PROGRESSION_REPORT_SHEET_H_
#define MS_ANALYSIS_PROGRESSION_REPORT_SHEET_H_

#include <vector>

#include "analysis/progression/climb_record.h"
#include "analysis/sim_world.h"
#include "src/protos/character.pb.h"

namespace ms {

// The branch that got least far through the boss roster: the unbeaten share of
// every fight the game opens, summed, with a fight never reached counting in
// full.
int WeakestBranch(const Catalogs& catalogs, const std::vector<Climb>& climbs);

// The whole character, printed for reading rather than as a table: what a
// player would see with every panel open.
void PrintCharacterSheet(const Catalogs& catalogs, Job branch,
                         const Climb& climb);

}  // namespace ms

#endif  // MS_ANALYSIS_PROGRESSION_REPORT_SHEET_H_
