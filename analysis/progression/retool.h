// A look at the game: advance the job, spend the points and the meso, and move
// to the best map.
#ifndef MS_ANALYSIS_PROGRESSION_RETOOL_H_
#define MS_ANALYSIS_PROGRESSION_RETOOL_H_

#include <cstdint>

#include "analysis/plan/familiar_plan.h"
#include "analysis/plan/gear_plan.h"
#include "analysis/progression/session.h"
#include "src/character/character.h"
#include "src/protos/equip.pb.h"

namespace ms {

// Sells the Etc tab, keeping items the shop pays nothing for. Currencies aren't
// in the tab, but a worthless drop is still better kept than put on the
// buy-back shelf.
int64_t SellDrops(CharacterInstance& character);

// Opens boxes, polishes rings, applies Exceptional Hammers, restores boomed
// pieces from waiting traces, equips upgrades, and absorbs spare symbols.
GearSpend OpenAndWearDrops(Session& run);

// Shops for gear, equips skill rings, replans the book/V Matrix when the plan
// key changed, and tops up the HEXA Matrix. When `learn_rest` is true, spends
// leftover SP in catalog order and records the plan key afterwards.
void OutfitAndPlanSkills(Session& run, EquipType weapon_type, bool learn_rest);

// Uses dropped scrolls, spends on familiars, runs GearShopper::Spend, and
// updates look counters and consumable-unlock ledger totals.
GearSpend SpendAndCountLook(Session& run, const FamiliarPrices& familiar_prices,
                            const GearSpend& recovered);

// Full climb-phase look: advances job, spends AP, sells drops, equips, plans,
// spends, and re-picks the EXP map if level or worn gear changed. Returns true
// if a permanent consumable was unlocked off the gear shelf.
bool Retool(Session& run, const FamiliarPrices& familiar_prices);

}  // namespace ms

#endif  // MS_ANALYSIS_PROGRESSION_RETOOL_H_
