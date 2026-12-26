/* Chooses what a simulated character spends Hyper Stat points on.
 *
 * The allocator itself is //src/character/matrix:hyper_plan, shared with
 * --mode=max. Only the rate differs. The game rates a character by combat
 * power, which is cheap enough for seeding. Here the rate is the damage the
 * character actually deals in a measured fight, which is more accurate but
 * slower.
 */
#ifndef MS_ANALYSIS_HYPER_PLAN_H_
#define MS_ANALYSIS_HYPER_PLAN_H_

#include <functional>

#include "src/character/character.h"
#include "src/character/matrix/hyper_plan.h"

namespace ms {

// Thread-safe rate reading an isolated CharacterInstance snapshot.
using HyperWorthRate = std::function<double(const CharacterInstance&)>;

// Measures farming (kFirst) and bossing (kSecond) Hyper Stat worths together in
// parallel using isolated snapshots of `base`.
void MeasureHyperWorthPair(const CharacterInstance& base,
                           const HyperWorthRate& farming_rate,
                           const HyperWorthRate& bossing_rate,
                           HyperWorth* farming, HyperWorth* bossing);

}  // namespace ms

#endif  // MS_ANALYSIS_HYPER_PLAN_H_
