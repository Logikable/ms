// The report on defence, cubing, flames and potentials.
#ifndef MS_ANALYSIS_PROGRESSION_REPORT_GEAR_H_
#define MS_ANALYSIS_PROGRESSION_REPORT_GEAR_H_

#include <string>
#include <vector>

#include "analysis/progression/climb_record.h"
#include "analysis/sim_world.h"
#include "src/protos/character.pb.h"

namespace ms {

// What each branch's ignored defence leaves of its target fight's defence. Once
// defence is no longer cancelled, every line floors at 1 damage, so a branch at
// 0% isn't really fighting the boss. This is the character's ignored defence; a
// skill with its own faces a different number.
void PrintDefence(const Catalogs& catalogs, const std::vector<Job>& branches,
                  const std::vector<Climb>& climbs);

// Cubing results: what each branch paid, how many cubes rolled something worth
// keeping, and for the branch printed in full, the lines on every cubed piece.
void PrintCubing(const std::vector<Job>& branches,
                 const std::vector<Climb>& climbs);

// Flaming results: what each branch paid on each flame, how many Black rolls
// were worth keeping, and which flame each slot was bought, over every branch.
void PrintFlaming(const std::vector<Job>& branches,
                  const std::vector<Climb>& climbs);

// Sets, main and bonus ranks and %stat, stars and flame scores on every slot
// at each --potential_levels level, counted across branches. The lines
// themselves go to --potential_dump.
void PrintPotentialLevels(const std::vector<Job>& branches,
                          const std::vector<Climb>& climbs);

// One line per potential recorded, tab-separated: branch, level ("end" for the
// run's end), days, slot, item, item level, stars, track, rank and
// lines, each with its rank after a colon. A flamed piece adds a "flame" track,
// rank "-", its lines "STR T6", and every piece a "scroll" track: scrolls
// taken, attack, open slots. The account follows as slot ACCOUNT, then a key, a
// name and a value.
void DumpPotentials(const std::string& path, const std::vector<Job>& branches,
                    const std::vector<Climb>& climbs);

}  // namespace ms

#endif  // MS_ANALYSIS_PROGRESSION_REPORT_GEAR_H_
