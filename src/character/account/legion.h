/* Legion (KMS Overdrive 1.2.416 point system): account characters >= lv60
 * contribute points and stacking job effects; only stat allocations are saved.
 */
#ifndef MS_SRC_CHARACTER_LEGION_H_
#define MS_SRC_CHARACTER_LEGION_H_

#include <map>
#include <string>
#include <vector>

#include "src/character/stat_preset.h"
#include "src/protos/character.pb.h"
#include "src/protos/legion.pb.h"

namespace ms {

inline constexpr int kLegionLevel = 150;
inline constexpr int kLegionLevelsCounted = 42;
inline constexpr int kLegionBaseStatCap = 15;
inline constexpr int kLegionLevelPerRank = 500;
inline constexpr int kLegionRanks = 25;

// kNone below level 60.
enum class CharacterRank { kNone, kB, kA, kS, kSS, kSSS };

CharacterRank CharacterRankFor(int level);
// "" for kNone.
std::string CharacterRankName(CharacterRank rank);
int LegionPointsFor(CharacterRank rank);

// Rank 0 uses Nameless I (9 slots) because Legion opens below rank 1.
int LegionMemberSlots(int rank);
int LegionStatCap(LegionStat stat, int rank);
// Flat for STR..Magic ATT and Status Resistance, fraction for the rest.
double LegionPerPoint(LegionStat stat);

struct LegionMember {
  Job job = JOB_UNSPECIFIED;
  int level = 0;
};

// Summed final stats and percentages from ranked characters.
struct LegionJobEffects {
  int str = 0;
  int dex = 0;
  int int_ = 0;
  int luk = 0;
  double max_hp_pct = 0.0;
  double crit_rate = 0.0;
  double status_resistance = 0.0;
};

struct LegionSummary {
  int legion_level = 0;
  int rank = 0;
  int members = 0;
  int points = 0;
  LegionJobEffects job_effects;
};

LegionJobEffects LegionJobEffectFor(Job job, CharacterRank rank);
LegionSummary SummarizeLegion(std::vector<LegionMember> members);

const LegionPreset& PresetOf(const Legion& legion, StatPreset slot);
LegionPreset& PresetOf(Legion& legion, StatPreset slot);
int LegionPointsSpent(const LegionPreset& preset);

// Clamps stored allocation to `rank` caps and `points` budget without mutating
// the saved preset.
std::map<LegionStat, int> EffectiveLegionPoints(const LegionPreset& preset,
                                                int rank, int points);

// Clamps `delta` to cap, remaining points, and zero; returns actual delta.
int SpendLegionPoints(Legion& legion, StatPreset slot, LegionStat stat,
                      int delta, const LegionSummary& summary);
void ResetLegionPreset(Legion& legion, StatPreset slot);
// Moves the in-use marker with the swapped presets.
void SwapLegionPresets(Legion& legion, StatPreset a, StatPreset b);

}  // namespace ms

#endif  // MS_SRC_CHARACTER_LEGION_H_
