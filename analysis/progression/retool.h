// A look at the game: advance the job, spend the points and the meso, and move
// to the best map.
#ifndef MS_ANALYSIS_PROGRESSION_RETOOL_H_
#define MS_ANALYSIS_PROGRESSION_RETOOL_H_

#include <cstdint>
#include <string>
#include <vector>

#include "analysis/plan/familiar_plan.h"
#include "analysis/plan/gear_plan.h"
#include "analysis/plan/skill_plan.h"
#include "analysis/progression/climb_record.h"
#include "analysis/progression/farm.h"
#include "analysis/progression/session.h"
#include "src/character/character.h"
#include "src/game_state.h"
#include "src/protos/character.pb.h"

namespace ms {

// Sells the Etc tab, keeping items the shop pays nothing for. Currencies aren't
// in the tab, but a worthless drop is still better kept than put on the
// buy-back shelf.
int64_t SellDrops(CharacterInstance& character);

PlanKey PlanKeyFor(const GameState& state);

// Spends the book, then the matrix, on the drop-valued rate.
void ReplanBook(GameState& state, GearShopper& shopper, ToggleChoice& toggles,
                MatrixChoice& matrix);

// The HEXA Matrix and HEXA Stats, on the book's rate, once enough Fragments
// have come in since the last top-up.
void SpendSolErda(GameState& state, GearShopper& shopper, MatrixChoice& matrix,
                  Ledger& ledger);

// The familiar EXP and cubes. Before the shelf, priced at the rate its last
// pass paid: a Familiar Cube buys far more damage per meso than the shelf's
// marginal offer, and after it the purse is empty.
void SpendOnFamiliars(GameState& state, GearShopper& shopper,
                      const FamiliarPrices& prices, Ledger& ledger);

void Retool(GameState& state, const std::vector<Job>& path, int* taken,
            const std::vector<std::string>& maps, Purse& purse,
            GearShopper& shopper, WeaponScout& scout, PlanKey& planned,
            ToggleChoice& toggles, MatrixChoice& matrix, MapChoice& mapped,
            Ledger& ledger, std::string* ring_memo,
            const FamiliarPrices& familiar_prices);

}  // namespace ms

#endif  // MS_ANALYSIS_PROGRESSION_RETOOL_H_
