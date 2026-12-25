// The report on the climb itself: playtime, meso, honor and alts.
#ifndef MS_ANALYSIS_PROGRESSION_REPORT_CLIMB_H_
#define MS_ANALYSIS_PROGRESSION_REPORT_CLIMB_H_

#include <vector>

#include "analysis/plan/ability_plan.h"
#include "analysis/plan/alt_plan.h"
#include "analysis/progression/climb_record.h"
#include "analysis/sim_world.h"
#include "src/protos/character.pb.h"

namespace ms {

// Token odds from the kills, a steadier reading than whether this seed dropped
// them. Tokens only drop within a level band, so a climb that hurries through
// it gets fewer chances.
void PrintTokenOdds(const std::vector<Job>& branches,
                    const std::vector<Climb>& climbs);

// Playtime to each milestone, one row per branch.
void PrintPlaytime(const Catalogs& catalogs, const std::vector<Job>& branches,
                   const std::vector<Climb>& climbs);

// Total income by each milestone. Income, not balance: what the shop took went
// on the weapon that made the rest faster.
void PrintMeso(const std::vector<Job>& branches,
               const std::vector<Climb>& climbs);

// The honor pool at each milestone, and its sources at the two levels that
// matter: 160, where Inner Ability unlocks, and the cap.
void PrintHonor(const std::vector<Job>& branches,
                const std::vector<Climb>& climbs);

// One preset: the rank reached and the final lines, against what it was aiming
// for.
void PrintAbilityRow(const char* label, const AbilityPreset& preset,
                     const AbilityWorth& worth);

// What the honor was spent on. Honor buys nothing else, so this is all a climb
// has to show for every level, boss and monster that paid it.
void PrintAbility(const std::vector<Job>& branches,
                  const std::vector<Climb>& climbs);

// Where the Frozen Set came from, for branches that climb far enough to see it.
void PrintFrozenDrops(const std::vector<Job>& branches,
                      const std::vector<Climb>& climbs);

// Where the meso went, and what the branch has to show for it.
void PrintLedger(const std::vector<Job>& branches,
                 const std::vector<Climb>& climbs);

// Where every branch's meso came from and went. Mob drops are the remainder:
// combat income no named source claims.
void PrintMesoLedger(const std::vector<Job>& branches,
                     const std::vector<Climb>& climbs);

// What each kind of run was quoted at when the shopper chose it, against what
// it took. The shopper ranks runs by gain per quoted meso, so a kind quoted
// low is bought ahead of the rest.
void PrintRunQuotes(const std::vector<Job>& branches,
                    const std::vector<Climb>& climbs);

// What each line's alt takes to reach each rung, then which rungs each main
// took and what they cost it.
void PrintAlts(const AltLadders& ladders, const std::vector<Job>& branches,
               const std::vector<Climb>& climbs);

}  // namespace ms

#endif  // MS_ANALYSIS_PROGRESSION_REPORT_CLIMB_H_
