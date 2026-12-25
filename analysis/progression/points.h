// Spends the pools that are not meso: Hyper Stats, Legion, Noblesse SP and
// honor.
#ifndef MS_ANALYSIS_PROGRESSION_POINTS_H_
#define MS_ANALYSIS_PROGRESSION_POINTS_H_

#include "analysis/progression/session.h"

namespace ms {

// Spends the Hyper Stat points from leveling on both presets. Unlike Inner
// Ability, points come per level and cost nothing to move, so there's no pool
// to split.
void SpendHyperPoints(Session& run);

// Spends the Legion's points on both presets, before the Hyper Stats whose
// best allocation reads its crit and Ignore Defense. Redone every look from
// the tables, like the Hyper Stats.
void SpendLegionPlan(Session& run);

// Spends Noblesse SP a new solo clear paid, a level at a time where it raises
// the aimed fight's rate most. What is already bought stays: re-planning from
// nothing would cost a measured fight per skill per point at every clear.
void SpendNoblessePoints(Session& run);

// Spends collected honor on the bossing Inner Ability preset, and once that has
// settled, on the farming one: there's one pool, and splitting it early would
// finish neither. Farming was once never rolled, and kept the Rare preset a
// character starts with to the cap.
//
// New gear doesn't force a re-measure here: a fresh table can name a different
// target line and restart a chase that a dry pool leaves half done. Forcing it
// cost a Cygnus clear and gained nothing.
void SpendHonor(Session& run);

}  // namespace ms

#endif  // MS_ANALYSIS_PROGRESSION_POINTS_H_
