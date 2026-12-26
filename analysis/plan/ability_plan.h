/* Chooses a character's Inner Ability lines and spends honor on rerolls.
 *
 * A line's value is measured: the character holding one line of it, against the
 * same character holding none. That lets the two presets want different lines.
 *
 * Only the top line has the ability's own rank, so the plan runs in three
 * phases. Lock nothing while climbing ranks, since a lock makes every roll cost
 * more. Keep locking nothing until the rank's best line lands on top. Then lock
 * it and the best filler, and reroll the third until no line is dead weight.
 */
#ifndef MS_ANALYSIS_ABILITY_PLAN_H_
#define MS_ANALYSIS_ABILITY_PLAN_H_

#include <cstdint>
#include <functional>

#include "src/character/character.h"
#include "src/character/stat_preset.h"
#include "src/game_state.h"
#include "src/protos/character.pb.h"

namespace ms {

// Thread-safe rate reading an isolated CharacterInstance snapshot.
using AbilityRate = std::function<double(const CharacterInstance&)>;

// Value of one line of each type and rank, in the rate's units. Zero for a
// combination the roll never produces.
struct AbilityWorth {
  double rate[AbilityLineType_ARRAYSIZE][AbilityRank_ARRAYSIZE] = {};

  double Of(const AbilityLine& line) const {
    return rate[line.type()][line.rank()];
  }
};

// Measures every combination a roll can produce against `rate`: `base` holding
// one line of it, minus the default baseline. Evaluated in parallel on isolated
// snapshots; `rate` must read `preset` (farming for kFirst, bossing for
// kSecond).
AbilityWorth MeasureAbilityWorth(const CharacterInstance& base,
                                 StatPreset preset, const AbilityRate& rate);

// Measures farming (kFirst) and bossing (kSecond) Inner Ability worths together
// in one parallel sweep over isolated snapshots of `base`.
void MeasureAbilityWorthPair(const CharacterInstance& base,
                             const AbilityRate& farming_rate,
                             const AbilityRate& bossing_rate,
                             AbilityWorth* farming, AbilityWorth* bossing);

// Rerolls `preset` until it settles or the honor runs out, chasing the best
// line `climb_to` can produce. Returns the honor spent. Works on one preset,
// not both: the pool is shared, and splitting it would finish neither.
int64_t SpendHonorOnAbility(GameState& state, AbilityRank climb_to,
                            StatPreset preset, const AbilityWorth& worth);

// Whether `preset` is finished: `climb_to` reached, the best line on top and
// nothing dead below it. SpendHonorOnAbility stops there.
bool AbilitySettled(const AbilityPreset& preset, AbilityRank climb_to,
                    const AbilityWorth& worth);

// Whether `preset` has at least its top goal line and two positive filler lines
// (enough to unlock rolling the secondary farming preset before polishing
// lines 2 & 3 to Unique).
bool AbilityBasicSettled(const AbilityPreset& preset, AbilityRank climb_to,
                         const AbilityWorth& worth);

}  // namespace ms

#endif  // MS_ANALYSIS_ABILITY_PLAN_H_
