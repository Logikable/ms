/* Equipment potentials and cube rolling (pure math; callers charge meso).
 * Values are computed from (line type, rank, item level) rather than stored.
 * Line 0 always has the potential's rank; lines 1-2 are prime at cube odds or
 * one rank lower.
 */
#ifndef MS_SRC_ITEM_POTENTIAL_H_
#define MS_SRC_ITEM_POTENTIAL_H_

#include <cstdint>
#include <random>
#include <vector>

#include "src/protos/equip.pb.h"

namespace ms {

inline constexpr int kPotentialUnlockLevel = 160;
inline constexpr int kBonusPotentialUnlockLevel = 210;
inline constexpr int kBlackCubeUnlockLevel = 230;
inline constexpr int kWhiteCubeUnlockLevel = 230;

inline constexpr int64_t kCubeCost = 12'000'000;
inline constexpr int64_t kBlackCubeCost = 22'000'000;
inline constexpr int64_t kGreenCubeCost = 24'000'000;
inline constexpr int64_t kWhiteCubeCost = 44'000'000;

inline constexpr int kPotentialLines = 3;

enum class PotentialGroup {
  kNone,
  kWeaponry,
  kHat,
  kGloves,
  kArmor,
  kAccessory,
};

// kNone for slots that take no potential (projectile, symbols, badge, medal,
// pocket, totems).
PotentialGroup PotentialGroupOf(EquipSlot slot);
bool SlotTakesPotential(EquipSlot slot);

enum class CubeType {
  kRed,
  kBlack,
  kGreen,
  kWhite,
};

enum class PotentialTrack {
  kMain,
  kBonus,
};

const Potential& PotentialOf(const Equip& equip, PotentialTrack track);
Potential* MutablePotentialOf(Equip& equip, PotentialTrack track);

struct Cube {
  CubeType type;
  PotentialTrack track;
  int64_t cost;
  // True if the player chooses between the old lines and the new roll.
  bool choose;
};

inline constexpr Cube kCubes[] = {
    {CubeType::kRed, PotentialTrack::kMain, kCubeCost, false},
    {CubeType::kBlack, PotentialTrack::kMain, kBlackCubeCost, true},
    {CubeType::kGreen, PotentialTrack::kBonus, kGreenCubeCost, false},
    {CubeType::kWhite, PotentialTrack::kBonus, kWhiteCubeCost, true},
};

const Cube& CubeOf(CubeType type);

// Clamps at Rare.
PotentialRank PreviousPotentialRank(PotentialRank rank);
// 0 at Legendary.
double PotentialRankUpChance(CubeType cube, PotentialRank rank);
// Always 1.0 for index 0.
double PotentialPrimeChance(CubeType cube, int index);

// Flat for stats/Max HP, points/step for per-9-levels, seconds for cooldown,
// whole percents for the rest; 0 if unavailable.
int PotentialLineValue(PotentialLineType type, PotentialRank rank,
                       int item_level);

// Uniformly weighted pool (GMS line weights and per-line item-level gates are
// deliberately omitted).
std::vector<PotentialLineType> PotentialPool(PotentialTrack track,
                                             PotentialGroup group,
                                             PotentialRank rank);

// Duplicate lines are allowed.
Potential RollPotential(CubeType cube, PotentialGroup group, PotentialRank rank,
                        std::mt19937& rng);

// Percentages are stored as fractions (0.12 = 12%).
struct PotentialTotals {
  EquipStats flat;
  // Points per 9 character levels; scaled in PotentialFlatGrant.
  EquipStats per_9_levels;
  double str_pct = 0.0;
  double dex_pct = 0.0;
  double int_pct = 0.0;
  double luk_pct = 0.0;
  double max_hp_pct = 0.0;
  double attack_pct = 0.0;
  double magic_attack_pct = 0.0;
  double damage_pct = 0.0;
  double boss_pct = 0.0;
  // Combined multiplicatively across lines.
  double ied = 0.0;
  double crit_dmg = 0.0;
  double crit_rate = 0.0;
  double meso_pct = 0.0;
  double item_drop_pct = 0.0;
  double cooldown_seconds = 0.0;
};

void AddPotential(const Potential& potential, int item_level,
                  PotentialTotals& totals);

// Empty `current` grants Rare with no rank-up roll on the first cube.
Potential CubePotential(const Potential& current, CubeType cube,
                        PotentialGroup group, std::mt19937& rng);

}  // namespace ms

#endif  // MS_SRC_ITEM_POTENTIAL_H_
