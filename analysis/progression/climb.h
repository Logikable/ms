// Plays one branch from level 1 to the cap and through the days after it.
#ifndef MS_ANALYSIS_PROGRESSION_CLIMB_H_
#define MS_ANALYSIS_PROGRESSION_CLIMB_H_

#include <future>
#include <string>
#include <vector>

#include "analysis/plan/alt_plan.h"
#include "analysis/progression/climb_record.h"
#include "analysis/sim_world.h"
#include "src/protos/character.pb.h"

namespace ms {

Climb Play(const Catalogs& catalogs, Job branch,
           const std::vector<std::string>& maps, unsigned int seed,
           const Checkpointing& saves,
           const std::shared_future<AltLadders>* ladders);

// Climbs one line's alt to the last link rung, burning against a main already
// there. No bosses and no cubes: an alt is leveled, not geared.
AltLadder ClimbAlt(const Catalogs& catalogs, Job branch,
                   const std::vector<std::string>& maps, unsigned int seed);

}  // namespace ms

#endif  // MS_ANALYSIS_PROGRESSION_CLIMB_H_
