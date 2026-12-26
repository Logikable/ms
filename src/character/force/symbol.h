/* Arcane, Sacred, and Grand Sacred Symbol leveling, cost, force, and stats.
 */
#ifndef MS_SRC_CHARACTER_SYMBOL_H_
#define MS_SRC_CHARACTER_SYMBOL_H_

#include <cstdint>

#include "src/protos/character.pb.h"
#include "src/protos/equip.pb.h"

namespace ms {

inline constexpr int kMaxArcaneSymbolLevel = 20;
inline constexpr int kMaxSacredSymbolLevel = 11;

// Maxed Sacred Symbol bonuses (boss damage applies to SacredSymbolInfo::boss).
inline constexpr double kSacredMaxExpPct = 0.10;
inline constexpr double kSacredMaxBossDamagePct = 0.20;

// Grand Sacred Symbol rates (GMS v268).
inline constexpr double kGrandBaseExpPct = 0.10;
inline constexpr double kGrandExpPctPerLevel = 0.04;
inline constexpr double kGrandBaseMesoPct = 0.05;
inline constexpr double kGrandBaseDropPct = 0.05;
inline constexpr double kGrandRatePctPerLevel = 0.01;

// A Grand Sacred Symbol counts as a Sacred Symbol too.
bool IsSymbol(const EquipPrototype& proto);
bool IsArcaneSymbol(const EquipPrototype& proto);
bool IsSacredSymbol(const EquipPrototype& proto);
bool IsGrandSacredSymbol(const EquipPrototype& proto);

double GrandSymbolExpPct(const EquipPrototype& proto, int level);
double GrandSymbolMesoPct(const EquipPrototype& proto, int level);
double GrandSymbolDropPct(const EquipPrototype& proto, int level);

// 0 for non-symbols.
int SymbolMaxLevel(const EquipPrototype& proto);

// Read through this rather than item.symbol_level() (0 maps to level 1).
int SymbolLevel(const Equip& item);

bool SymbolMaxed(const EquipPrototype& proto, const Equip& item);

// Duplicates needed for `level` -> `level + 1`, or 0 at max.
int SymbolExpToNextLevel(const EquipPrototype& proto, int level);

// Total remaining EXP capacity from `level` to max; 0 at max.
int SymbolExpRoom(const EquipPrototype& proto, int level);

// Meso cost to advance from `level`, or 0 at max.
int64_t SymbolLevelUpCost(const EquipPrototype& proto, int level);

int SymbolForce(const EquipPrototype& proto, int level);

// Total duplicate value when absorbed into another symbol (self + spent + EXP).
int SymbolWorth(const EquipPrototype& proto, const Equip& item);

bool SymbolCanLevelUp(const EquipPrototype& proto, const Equip& item);

// Advances level carrying excess EXP; caller charges meso.
void LevelUpSymbol(const EquipPrototype& proto, Equip& item);

// Final primary stat granted by a worn symbol (none for Grand Sacred Symbols).
EquipStats SymbolStatsFor(const EquipPrototype& proto, StatField primary,
                          int level);

}  // namespace ms

#endif  // MS_SRC_CHARACTER_SYMBOL_H_
