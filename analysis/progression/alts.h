// The alts and Legion mules leveled for the main.
#ifndef MS_ANALYSIS_PROGRESSION_ALTS_H_
#define MS_ANALYSIS_PROGRESSION_ALTS_H_

#include <vector>

#include "analysis/plan/ability_plan.h"
#include "analysis/plan/alt_plan.h"
#include "analysis/plan/hyper_plan.h"
#include "analysis/plan/skill_plan.h"
#include "analysis/progression/session.h"
#include "src/character/account/legion.h"
#include "src/character/account/noblesse_plan.h"
#include "src/game_state.h"

namespace ms {

// Gives the character the link tally `alts` make, and fills the presets with
// what it opens, and puts the alts in the Legion. An alt is named by its line,
// which is all its job effect reads.
void WearAlts(GameState& state, const AltLevels& alts,
              const std::vector<LegionMember>* mules = nullptr);

// Pays what the alts are owed out of a stretch of `seconds`, and returns what
// is left for the main to farm.
double PayAltDebt(Session& run, double seconds);

// Once a day from the Link Skills level, takes the alt rung worth the most, if
// any is worth its hours. Those hours come out of the main's farming; see
// Session::alt_debt. The rates are measured afresh rather than taken from the
// look, whose fight predates what the look just bought.
void ConsiderAlts(Session& run);

}  // namespace ms

#endif  // MS_ANALYSIS_PROGRESSION_ALTS_H_
