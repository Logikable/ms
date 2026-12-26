/* Honor income sources: level-ups, daily boss clears, and mob kills (none scale
 * with item drop rate).
 */
#ifndef MS_SRC_CHARACTER_HONOR_H_
#define MS_SRC_CHARACTER_HONOR_H_

#include <cstdint>
#include <random>

#include "src/character/inner_ability.h"

namespace ms {

// 700/level up to 59, +100 per 10-level band from 60; 0 if no levels gained.
int64_t HonorForLevels(int from_level, int to_level);

inline constexpr int64_t kBossClearHonor = 1500;
inline constexpr double kMobHonorChance = 0.05;
inline constexpr int64_t kMobHonorPerDrop = 10;
inline constexpr double kMobHonorPerKill = kMobHonorChance * kMobHonorPerDrop;

// Visible once character or account reaches kInnerAbilityUnlockLevel (50).
bool HonorVisible(int character_level, int account_level);

int64_t RollMobHonor(int64_t kills, std::mt19937& rng);

}  // namespace ms

#endif  // MS_SRC_CHARACTER_HONOR_H_
