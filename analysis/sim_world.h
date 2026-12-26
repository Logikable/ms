/* Loads the game's catalogs once and builds characters on them, so a catalog
 * added to the game reaches every sim at once.
 */
#ifndef MS_ANALYSIS_SIM_WORLD_H_
#define MS_ANALYSIS_SIM_WORLD_H_

#include <string>
#include <vector>

#include "src/catalogs.h"
#include "src/game_state.h"
#include "src/protos/character.pb.h"

namespace ms {

// Every sim runs with Autoswap Presets on, whatever the game's default. A plan
// that builds separate farming and bossing allocations assumes a player who
// gets to use both.

Catalogs LoadCatalogs();

// Returns a fresh level 1 character in a world built from `catalogs`, with
// equip sets and bosses. `seed` fixes the random stream.
GameState NewState(const Catalogs& catalogs, unsigned int seed);

// Same as NewState without bosses, for link-alt climbs that never run boss
// dailies.
GameState NewAltState(const Catalogs& catalogs, unsigned int seed);

// Returns the character --mode=max seeds at `level` in the branch `advancement`
// ends in. Measuring against it compares with the game's own answer rather than
// a sim's.
GameState NewMaxState(const Catalogs& catalogs, JobAdvancement advancement,
                      int level, unsigned int seed);

// The same for --mode=bis, its choices measured by fight (BisFightRate).
GameState NewBisState(const Catalogs& catalogs, JobAdvancement advancement,
                      int level, unsigned int seed);

// Buys every HEXA node the character reaches up to level `target`, handing it
// the Sol Erda and Fragments as it goes. Repeated until nothing more is
// bought, since a node can need another first.
void LearnHexaTo(GameState& state, int target);

// Returns the maps that have mobs on them, in the order a player meets them: by
// weighted mob level, then by key so maps of the same level keep a stable
// order.
std::vector<std::string> HuntingGrounds(const Catalogs& catalogs);

}  // namespace ms

#endif  // MS_ANALYSIS_SIM_WORLD_H_
