// What the worn gear adds up to: stars, sets, potentials, rings and familiars.
#ifndef MS_ANALYSIS_PROGRESSION_GEAR_REACHED_H_
#define MS_ANALYSIS_PROGRESSION_GEAR_REACHED_H_

#include <string>
#include <utility>
#include <vector>

#include "analysis/progression/climb_record.h"
#include "src/character/character.h"
#include "src/game_state.h"
#include "src/protos/equip.pb.h"

namespace ms {

// Pieces of the set under `key` the character wears; 0 if the catalog doesn't
// have the set.
int PiecesWorn(const GameState& state, const std::string& key);

// Total pieces in the set, which the worn count is read against. Taken from the
// set rather than written here, so a new piece is counted automatically.
int SetSize(const GameState& state, const std::string& key);

// The weapon's stars and remaining upgrade slots. -1 each when empty-handed,
// which shows as an empty row rather than zero.
std::pair<int, int> WeaponUpgrades(const GameState& state);

// One line per slot with just the item's name. Both decisions below re-run on
// this: a different item counts as a change, a star on the same item doesn't.
// The familiars boss fights summon, as Climb::familiars has them.
std::string FamiliarsSummoned(const CharacterInstance& character);

// The Special Skill Rings boss fights wear, as "Ring of Restraint Lv. 4,
// Continuous Ring Lv. 3", or "none".
std::string SkillRingsWorn(const CharacterInstance& character);

std::string WornNames(const GameState& state);

// Upgrade progress on worn gear: pieces that take upgrades, pieces with every
// slot used, and total stars. The shopper has no target, so where it stopped is
// the answer.
struct GearReached {
  int pieces = 0;
  int scrolled = 0;
  int stars = 0;
};

// A line as the table shows it: "12% ATT", "40% boss". Uses the enum's own name
// with prefix and suffix trimmed, since //analysis shouldn't depend on the
// frontend's naming just to print eight rows.
std::string LineText(const PotentialLine& line, int item_level);

// Final potential on every worn piece that takes one.
std::vector<PotentialRow> PotentialsWorn(const GameState& state);

GearReached ReachedOnGear(const GameState& state);

}  // namespace ms

#endif  // MS_ANALYSIS_PROGRESSION_GEAR_REACHED_H_
