/* Hyper Stats: points earned from level 140, level costs, and per-stat bonuses
 * (points available are derived from character level minus points spent).
 */
#ifndef MS_SRC_CHARACTER_HYPER_STATS_H_
#define MS_SRC_CHARACTER_HYPER_STATS_H_

#include "src/character/stat_preset.h"
#include "src/protos/character.pb.h"

namespace ms {

inline constexpr int kHyperStatUnlockLevel = 140;
inline constexpr int kMaxHyperStatLevel = 15;
// Below 5th job, every stat caps 5 levels lower (10 instead of 15).
inline constexpr int kHyperStatLevelsBeforeFifthJob = 5;
inline constexpr int kFifthJobStage = 5;
inline constexpr int kSixthJobStage = 6;
inline constexpr int kArcaneForceHyperLevel = 200;

// Migrates legacy farming/bossing fields into `presets` and pads to
// kNumStatPresets.
void MigrateHyperStats(HyperStats& stats);

const HyperStatPreset& PresetOf(const HyperStats& stats, StatPreset slot);
HyperStatPreset& PresetOf(HyperStats& stats, StatPreset slot);

int TotalHyperStatPoints(int level);
// Cost for `level - 1` -> `level`; 0 if out of range.
int HyperStatLevelCost(int level);
int HyperStatTotalCost(int level);
int MaxHyperStatLevel(int job_stage);
bool HyperStatUnlocked(HyperStatField field, int character_level);

// Flat for main stats, ATT, and Arcane Force; whole percents otherwise.
double HyperStatBonus(HyperStatField field, int level);

int HyperStatLevel(const HyperStatPreset& preset, HyperStatField field);
int HyperStatPointsSpent(const HyperStatPreset& preset);
// Setting level <= 0 erases the entry.
void SetHyperStatLevel(HyperStatPreset& preset, HyperStatField field,
                       int level);

}  // namespace ms

#endif  // MS_SRC_CHARACTER_HYPER_STATS_H_
