/* --mode=bis: coordinate-descent search over gear, scrolls, potentials, flames,
 * souls, familiars, Inner Ability, and HEXA Stats, ranked by a DPS objective.
 * Precomputed checkpoints live in data/bis (written by bis_sim --write).
 */
#ifndef MS_SRC_BIS_SEARCH_H_
#define MS_SRC_BIS_SEARCH_H_

#include <vector>

#include "src/game_state.h"
#include "src/protos/bis.pb.h"
#include "src/protos/character.pb.h"
#include "src/protos/equip.pb.h"
#include "src/protos/scroll.pb.h"

namespace ms {

// Upgrade state with `scroll` in every slot and max stars (defined in
// game_seeding.cc).
Equip BisUpgradedWith(const GameState& state, const EquipPrototype& proto,
                      const Scroll* scroll);

// Candidate scrolls (best boss-dropped attack scroll + best stat/attack spell
// traces); empty if unscrollable.
std::vector<const Scroll*> BisScrollChoices(const GameState& state,
                                            const EquipPrototype& proto);

void DressBisDefaults(GameState& state);
void SearchBis(GameState& state, const BisRate& rate);

// Precomputed build levels in data/bis.
inline constexpr int kBisCheckpoints[] = {200, 230, 250, 260,
                                          270, 280, 290, 300};

// Build at or below `level` for 4th job `job`, or nullptr.
const BisBuild* FindBisBuild(const std::vector<BisTable>& tables, Job job,
                             int level);

BisBuild ReadBisBuild(const GameState& state);
// Applies `build` (skipping missing/unwearable pieces) and re-allocates swing
// stats.
void ApplyBisBuild(GameState& state, const BisBuild& build);

// Fallback rate when TestOptions::bis_rate is unset.
double BisSwingRate(GameState& state);

}  // namespace ms

#endif  // MS_SRC_BIS_SEARCH_H_
