/* HEXA Stats: four nodes of three distinct stats opened at 260/265/270/275
 * after 6th job (each once the prior node has 20 levels). No primary repeats
 * across nodes; an additional stat appears at most twice. Reset and reselect
 * are free.
 */
#ifndef MS_SRC_CHARACTER_HEXA_STAT_H_
#define MS_SRC_CHARACTER_HEXA_STAT_H_

#include <cstdint>
#include <random>

#include "src/protos/character.pb.h"

namespace ms {

inline constexpr int kHexaStatNodes = 4;
inline constexpr int kHexaStatMaxLevel = 10;
inline constexpr int kHexaStatNodeLevels = 20;

inline constexpr int kHexaStatNodeUnlockLevels[kHexaStatNodes] = {260, 265, 270,
                                                                  275};
inline constexpr int kHexaStatResetLevel = 10;

int HexaStatNodesOpen(int level);

// Fraction for percentages, whole number for attack and main stat.
double HexaStatValue(HexaStat stat, int level, bool primary);

bool HexaStatNodeValid(const HexaStatNode& node);
bool HexaStatsAllowed(const HexaStats& stats);

struct HexaStatTotals {
  double crit_dmg = 0.0;
  double boss_pct = 0.0;
  double ied = 0.0;
  double damage_pct = 0.0;
  int attack = 0;
  // Final stat added to the job's primary stat.
  int main_stat = 0;
};
HexaStatTotals HexaStatTotalsFor(const HexaStats& stats, int level);

struct HexaStatPrice {
  // Thousandths of a Sol Erda.
  int64_t energy = 0;
  int64_t fragments = 0;
};
HexaStatPrice HexaStatOpenPrice(int index);

bool HexaStatNextNodeOpens(const HexaStats& stats, int level, int job_stage);
int HexaStatNodesListed(const HexaStats& stats, int level, int job_stage);

enum class HexaStatSlot { kPrimary, kFirst, kSecond };

// Checks uniqueness within `draft` and cross-node caps against `stats`.
bool HexaStatPickAllowed(const HexaStats& stats, const HexaStatNode& draft,
                         HexaStatSlot slot, HexaStat stat);

int HexaStatNodeLevels(const HexaStatNode& node);
// Fragment cost for the next level; 0 when full.
int64_t HexaStatEnhancePrice(const HexaStatNode& node);

struct HexaStatChances {
  double primary = 0.0;
  double first = 0.0;
  double second = 0.0;
};
HexaStatChances HexaStatLevelChances(const HexaStatNode& node);

bool RollHexaStatLevel(HexaStatNode& node, std::mt19937& rng);

}  // namespace ms

#endif  // MS_SRC_CHARACTER_HEXA_STAT_H_
