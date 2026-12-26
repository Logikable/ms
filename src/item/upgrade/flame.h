/* Bonus Stats (Flames): four distinct tiered lines per item, treated as
 * flame-advantaged with uniform tier weights and junk stats omitted.
 * Pure math; callers charge meso.
 */
#ifndef MS_SRC_ITEM_FLAME_H_
#define MS_SRC_ITEM_FLAME_H_

#include <cstdint>
#include <random>
#include <string>
#include <vector>

#include "src/protos/equip.pb.h"

namespace ms {

using FlameLines = google::protobuf::RepeatedPtrField<FlameLine>;

inline constexpr int kFlameUnlockLevel = 180;
inline constexpr int kFlameLines = 4;

enum class FlameType {
  kBurning,
  kBlack,
};

struct Flame {
  FlameType type;
  int64_t cost;
  int min_tier;
  // True if the player chooses between the old lines and the new roll.
  bool choose;
};

inline constexpr int kFlameTiers = 4;

inline constexpr Flame kFlames[] = {
    {FlameType::kBurning, 5'000'000, 3, false},
    {FlameType::kBlack, 15'000'000, 4, true},
};

const Flame& FlameOf(FlameType type);

// Percent of weapon base ATT/MATT at `tier`, compounding 10%/tier from tier 3.
double FlameWeaponAttackPercent(int level, int tier);

bool SlotTakesFlame(EquipSlot slot);
std::vector<FlameStat> FlamePool(const EquipPrototype& proto);

// Flat points for stats/ATT/MATT/HP, whole percents for All Stats/Boss/Damage.
int FlameLineValue(const FlameLine& line, const EquipPrototype& proto);

// Flat part of `lines` (stats, HP, ATT/MATT, Boss Damage); percents are in
// FlamePercentsOf.
EquipStats FlameStats(const FlameLines& lines, const EquipPrototype& proto);

struct FlamePercents {
  int all_stat = 0;
  int damage = 0;
};
FlamePercents FlamePercentsOf(const FlameLines& lines,
                              const EquipPrototype& proto);

// Rolls kFlameLines distinct lines, re-rolling if identical to `current`.
FlameLines RollFlame(FlameType flame, const EquipPrototype& proto,
                     const FlameLines& current, std::mt19937& rng);

std::string FlameName(FlameType type);
std::string FlameStatName(FlameStat stat);
std::string FlameLineValueText(const FlameLine& line,
                               const EquipPrototype& proto);

}  // namespace ms

#endif  // MS_SRC_ITEM_FLAME_H_
