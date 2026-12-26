/* Consumable buffs: rented (charged per farming second or per boss entry,
 * clamped at 0 balance without disabling the buff) or bought permanently.
 */
#ifndef MS_SRC_CHARACTER_CONSUMABLES_H_
#define MS_SRC_CHARACTER_CONSUMABLES_H_

#include <cstdint>
#include <string>

#include "absl/types/span.h"
#include "src/protos/character.pb.h"

namespace ms {

inline constexpr int kConsumableUnlockLevel = 170;

struct ConsumableInfo {
  ConsumableType type;
  const char* name;
  int unlock_level;
  int64_t price;
  // True if charged per farming second; false if charged per boss entry.
  bool per_second;
  int64_t permanent_price;
  // Display lines for the Buff Info card.
  absl::Span<const char* const> effects;
  // Map respawn interval override before game speed; 0 for non-totems.
  // Totems are mutually exclusive.
  double respawn_seconds = 0.0;
};

absl::Span<const ConsumableInfo> AllConsumables();
const ConsumableInfo* ConsumableInfoFor(ConsumableType type);

inline constexpr double kWealthPotionMesoPct = 0.20;
inline constexpr double kWealthPotionDropPct = 0.20;
inline constexpr double kWealthPotionMesoMult = 1.20;

// Boss-only attack speed stages (may exceed soft cap).
inline constexpr int kGreenPotionAttackSpeed = 1;

// Bundled GMS bossing consumables; final stat applies after %stat and the two
// IED sources combine multiplicatively.
inline constexpr int kOtherConsumablesAttack = 265;
inline constexpr int kOtherConsumablesFinalStat = 27;
inline constexpr double kOtherConsumablesAttackPct = 0.14;
inline constexpr double kOtherConsumablesBossPct = 0.60;
inline constexpr double kOtherConsumablesCritDmg = 0.11;
inline constexpr double kOtherConsumablesIedA = 0.20;
inline constexpr double kOtherConsumablesIedB = 0.15;

// Base respawn intervals before GameSpeedFactor (2x and 3.5x normal spawn).
inline constexpr double kWildTotemRespawnSeconds = 3.78;
inline constexpr double kFrenzyTotemRespawnSeconds = 2.16;

}  // namespace ms

#endif  // MS_SRC_CHARACTER_CONSUMABLES_H_
