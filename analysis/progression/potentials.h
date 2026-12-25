// The worn pieces' potentials and flames, as the report and the dump read them.
#ifndef MS_ANALYSIS_PROGRESSION_POTENTIALS_H_
#define MS_ANALYSIS_PROGRESSION_POTENTIALS_H_

#include <string>
#include <vector>

#include "analysis/plan/ability_plan.h"
#include "analysis/plan/hyper_plan.h"
#include "analysis/plan/skill_plan.h"
#include "analysis/progression/climb_record.h"
#include "analysis/sim_checkpoint.pb.h"
#include "src/character/account/noblesse_plan.h"
#include "src/game_state.h"

namespace ms {

// The levels --potential_levels names, in order.
std::vector<int> PotentialLevels();

std::string WithoutPrefix(const std::string& name, const std::string& prefix);

// Both potentials and the stars on every piece boss fights wear, then on every
// farm piece they don't that takes a cube or a star, and the account beside
// them, as they stand now.
CheckpointPotentials PotentialsNow(const GameState& state, int level,
                                   double seconds);

// Records the potentials at every --potential_levels level this one reaches.
// Called after the level's shopping, like NoteMilestones.
void NotePotentials(const GameState& state, int level, double seconds,
                    Climb& climb);

}  // namespace ms

#endif  // MS_ANALYSIS_PROGRESSION_POTENTIALS_H_
