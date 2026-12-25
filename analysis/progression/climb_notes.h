// Records what a stretch of farming dropped and reached on a Climb.
#ifndef MS_ANALYSIS_PROGRESSION_CLIMB_NOTES_H_
#define MS_ANALYSIS_PROGRESSION_CLIMB_NOTES_H_

#include <cstdint>
#include <vector>

#include "analysis/plan/ability_plan.h"
#include "analysis/plan/hyper_plan.h"
#include "analysis/plan/skill_plan.h"
#include "analysis/progression/climb_record.h"
#include "analysis/progression/farm.h"
#include "src/character/account/noblesse_plan.h"
#include "src/combat/encounter.h"
#include "src/game_state.h"

namespace ms {

// Counts this step's kills against the tokens they could have dropped.
void NoteTokenChances(const CombatParams& params,
                      const std::vector<int64_t>& kills, Climb& climb);

// Kills over a stretch of `seconds`. `carry` holds the fractional kills left
// from the last stretch, so a mob killed every two minutes is still killed
// thirty times an hour instead of being rounded away at every jump.
std::vector<int64_t> KillsOver(const Yield& yield, double seconds,
                               std::vector<double>* carry);

// Records any Frozen piece or token picked up since the last look. Called
// before the level's shopping, so a counted token hasn't been spent yet.
void NoteFrozenDrops(const GameState& state, int level, Climb& climb);

// Records playtime, meso and worn gear at every milestone this level just
// reached. Called after the level's shopping, so a milestone shows what the
// character left it with rather than arrived with.
void NoteMilestones(const GameState& state, int level, double seconds,
                    const Purse& purse, Climb& climb);

}  // namespace ms

#endif  // MS_ANALYSIS_PROGRESSION_CLIMB_NOTES_H_
