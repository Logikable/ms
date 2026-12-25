/* Familiars: fixed roster levelled from a per-character kill EXP pool, two
 * rolled lines each, up to three summoned at a time. Each level-up raises rank
 * and rerolls both lines; Familiar Cubes reroll at the current rank for meso.
 */
#ifndef MS_SRC_CHARACTER_FAMILIAR_H_
#define MS_SRC_CHARACTER_FAMILIAR_H_

#include <cstdint>
#include <random>
#include <string>
#include <vector>

#include "absl/types/span.h"
#include "google/protobuf/repeated_ptr_field.h"
#include "src/character/stat_preset.h"
#include "src/item/upgrade/potential.h"
#include "src/protos/equip.pb.h"
#include "src/protos/familiar.pb.h"

namespace ms {

// Account-wide unlock; kills bank EXP from level 1 regardless.
inline constexpr int kFamiliarsLevel = 190;

inline constexpr int kMaxSummonedFamiliars = 3;
inline constexpr int64_t kFamiliarExpCap = 9'999'999;
// 1 = Rare .. 4 = Legendary.
inline constexpr int kFamiliarMaxLevel = 4;
inline constexpr int kFamiliarLines = 2;
// Chance the 2nd line matches rank instead of rolling one rank lower.
inline constexpr double kFamiliarPrimeChance = 0.10;

inline constexpr int64_t kFamiliarCubeMeso = 50'000'000;
inline constexpr double kFamiliarBossDropPct = 1.00;
inline constexpr double kFamiliarBossDamageCap = 1.20;

struct FamiliarSpecies {
  const char* name;
  // Used only for roster display order.
  int mob_level;
};

absl::Span<const FamiliarSpecies> FamiliarRoster();
bool IsFamiliar(const std::string& name);
const FamiliarPreset& StarterFamiliars();

// Cost for step `level - 1` -> `level`; 0 outside [1, kFamiliarMaxLevel].
int64_t FamiliarLevelCost(int level);
// UNSPECIFIED at level 0.
PotentialRank FamiliarRank(int level);

// Flat points for flat lines, whole percents for the rest; 0 if unavailable.
int FamiliarLineValue(FamiliarLineType type, PotentialRank rank);
bool FamiliarLineIsFlat(FamiliarLineType type);
std::vector<FamiliarLineType> FamiliarPool(PotentialRank rank);
std::vector<FamiliarLine> RollFamiliarLines(PotentialRank rank,
                                            std::mt19937& rng);

const Familiar* FindFamiliar(const FamiliarBook& book, const std::string& name);
int FamiliarLevel(const FamiliarBook& book, const std::string& name);
std::string FamiliarDisplayName(const FamiliarBook& book,
                                const std::string& name);
bool RenameFamiliar(FamiliarBook& book, const std::string& name,
                    const std::string& nickname);

bool CanLevelFamiliar(const FamiliarBook& book, const std::string& name);
bool LevelUpFamiliar(FamiliarBook& book, const std::string& name,
                     std::mt19937& rng);
// Free roll; caller charges kFamiliarCubeMeso. Refuses level-0 familiars.
bool CubeFamiliar(FamiliarBook& book, const std::string& name,
                  std::mt19937& rng);

int TotalFamiliarLevels(const FamiliarBook& book);
int FamiliarSkillLevel(int total_levels);
int FamiliarLevelsForSkill(int level);

struct FamiliarTotals {
  PotentialTotals lines;
  int attack = 0;
  bool boss_drop = false;
};
FamiliarTotals SummonedFamiliarTotals(
    const FamiliarBook& book,
    const google::protobuf::RepeatedPtrField<std::string>& summoned);

// Defaults to StarterFamiliars() when unopened; mutable overload pads presets.
const FamiliarPreset& PresetOf(const SummonedFamiliars& summoned,
                               StatPreset slot);
FamiliarPreset& PresetOf(SummonedFamiliars& summoned, StatPreset slot);

}  // namespace ms

#endif  // MS_SRC_CHARACTER_FAMILIAR_H_
