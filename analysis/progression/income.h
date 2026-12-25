// What the shopper and the potion plan are told about the income ahead.
#ifndef MS_ANALYSIS_PROGRESSION_INCOME_H_
#define MS_ANALYSIS_PROGRESSION_INCOME_H_

#include "analysis/plan/familiar_plan.h"
#include "analysis/progression/farm.h"
#include "analysis/progression/session.h"
#include "src/combat/encounter.h"

namespace ms {

// Makes the buff decisions for the current encounter from the yield already
// measured. Each totem needs a fight on its own spawn interval, since only a
// fight shows whether the character was waiting on respawns.
void PlanBuffsFor(Session& run, const CombatParams& params, const Yield& yield);

// Gives the shopper what it needs to value %meso and %drop potential lines. The
// Crowd holds its own copies, since the fight it came from doesn't survive
// between looks.
void SetShopperIncome(Session& run, const CombatParams& params,
                      const Yield& yield);

// What the familiar plan prices with: the shelf's last rate, and the boss
// loot +100% drop rate brings over the rest of the run.
FamiliarPrices FamiliarPricesFor(Session& run);

}  // namespace ms

#endif  // MS_ANALYSIS_PROGRESSION_INCOME_H_
