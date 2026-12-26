/* Chooses what a simulated account spends its Legion points on.
 *
 * Max mode's allocator (//src/character/account:legion_plan) re-measures every
 * point, which a measured fight makes too slow here. Instead each stat is
 * measured once, filled alone as far as it goes, and the points then go to the
 * best per-point worth first, each stat to its cap. Crit rate past the cap and
 * Ignore Defense piling up are averaged over the fill rather than followed.
 */
#ifndef MS_ANALYSIS_LEGION_PLAN_H_
#define MS_ANALYSIS_LEGION_PLAN_H_

#include <functional>

#include "src/character/character.h"
#include "src/character/stat_preset.h"
#include "src/game_state.h"
#include "src/protos/legion.pb.h"

namespace ms {

// What one point in each stat is worth to the rate, by LegionStat.
struct LegionWorth {
  double per_point[LegionStat_ARRAYSIZE] = {};
  // Maximum Crit Rate points that still increase effective Crit Rate (below
  // 100%). Avoids overcapping Crit Rate.
  int crit_cap = 40;
};

// Thread-safe rate reading an isolated CharacterInstance snapshot.
using CharacterLegionRate = std::function<double(const CharacterInstance&)>;

// Measures every stat in `preset`, each filled alone to its cap or the points
// the Legion has. `rate` must read that preset. The character and its Legion
// are restored before returning.
LegionWorth MeasureLegionWorth(GameState& state, StatPreset preset,
                               const std::function<double(GameState&)>& rate);

// Measures farming (kFirst) and bossing (kSecond) Legion worths together in
// parallel using isolated snapshots of `world.character`. Output is
// bit-identical to calling MeasureLegionWorth serially on each preset.
void MeasureLegionWorthPair(const GameState& world,
                            const CharacterLegionRate& farming_rate,
                            const CharacterLegionRate& bossing_rate,
                            LegionWorth* farming, LegionWorth* bossing);

// Spends every point on `preset` of the character's Legion copy, best worth per
// point first, each stat to its cap, discarding what was there. A stat worth
// nothing still takes what is left, in stat order. Returns the points spent.
int SpendLegionByWorth(CharacterInstance& character, StatPreset preset,
                       const LegionWorth& worth);

}  // namespace ms

#endif  // MS_ANALYSIS_LEGION_PLAN_H_
