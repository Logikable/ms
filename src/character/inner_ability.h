/* Inner Ability: three rolled lines per preset, rerolled for honor. Values are
 * computed from (type, rank) at the top of GMS's range rather than stored.
 */
#ifndef MS_SRC_CHARACTER_INNER_ABILITY_H_
#define MS_SRC_CHARACTER_INNER_ABILITY_H_

#include <cstdint>
#include <random>

#include "src/character/stat_preset.h"
#include "src/protos/character.pb.h"

namespace ms {

inline constexpr int kInnerAbilityUnlockLevel = 50;
inline constexpr int kAbilityLines = 3;
inline constexpr int kMaxLockedAbilityLines = 2;

inline constexpr AbilityLineType kDefaultAbilityLineType =
    ABILITY_LINE_TYPE_ALL_STATS;
inline constexpr AbilityRank kDefaultAbilityRank = ABILITY_RANK_RARE;

// Odds that lines 2-3 roll one rank below ability rank instead of two.
inline constexpr double kEpicChanceUnderUnique = 0.30;
inline constexpr double kUniqueChanceUnderLegendary = 0.15;

// Migrates legacy farming/bossing fields into `presets` and pads to
// kNumStatPresets.
void MigrateInnerAbility(InnerAbility& ability);

const AbilityPreset& PresetOf(const InnerAbility& ability, StatPreset slot);
AbilityPreset& PresetOf(InnerAbility& ability, StatPreset slot);

AbilityPreset DefaultAbilityPreset();

// Flat for stats/attack, whole percents for the rest, stages for Attack Speed;
// 0 if unavailable at `rank`.
int AbilityLineValue(AbilityLineType type, AbilityRank rank);

// Relative roll weight; 0 means unavailable at `rank`.
int AbilityTypeWeight(AbilityLineType type, AbilityRank rank);

int64_t AbilityResetCost(AbilityRank rank, int locked);
double AbilityRankUpChance(AbilityRank rank);
int LockedAbilityLines(const AbilityPreset& preset);
bool SetAbilityLineLocked(AbilityPreset& preset, int index, bool locked);

// Free reroll; caller charges honor. Line 0 always ends at the ability's rank
// and all three lines have distinct types.
void RerollAbility(AbilityPreset& preset, std::mt19937& rng);

}  // namespace ms

#endif  // MS_SRC_CHARACTER_INNER_ABILITY_H_
