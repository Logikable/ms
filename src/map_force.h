/* The force a map or boss requires (Arcane Force in Arcane River, Sacred Power
 * in Grandis, nothing elsewhere) and how a character measures up to it.
 *
 * One answer for the fight and every screen that shows the penalty, so none of
 * them needs to know which force a map uses.
 */
#ifndef MS_SRC_MAP_FORCE_H_
#define MS_SRC_MAP_FORCE_H_

#include <map>
#include <string>

#include "src/character/character.h"
#include "src/character/force/arcane_force.h"
#include "src/protos/boss.pb.h"
#include "src/protos/map.pb.h"
#include "src/protos/skill.pb.h"
#include "src/skill_catalog.h"

namespace ms {

struct MapForce {
  // "Arcane Force" or "Sacred Power", and "AF" or "SAC" for narrow columns.
  // Both empty on a map requiring neither.
  std::string name;
  std::string abbreviation;
  int required = 0;
  int owned = 0;
  ForceFactors factors;
};

// What `map` requires of `character`, owned under the Farming presets. On a map
// requiring neither force, required is 0 and the factors are 1.
MapForce MapForceFor(const MapData& map, const CharacterInstance& character,
                     const SkillCatalog& skills);
MapForce MapForceFor(const MapData& map, const CharacterInstance& character,
                     const std::map<std::string, Skill>& skills);

// The Sacred Power one phase of a fight asks for: the phase's own if it sets
// one, else the difficulty's.
int PhaseSacredPower(const BossDifficulty& difficulty, int phase);

// What one phase of a boss difficulty requires of `character`; Arcane Force is
// owned under the Bossing presets.
MapForce BossForceFor(const BossDifficulty& difficulty, int phase,
                      const CharacterInstance& character,
                      const SkillCatalog& skills);
MapForce BossForceFor(const BossDifficulty& difficulty, int phase,
                      const CharacterInstance& character,
                      const std::map<std::string, Skill>& skills);

// Whether `map` requires either force: Arcane River and Grandis, which are also
// where V Points drop.
bool AsksForForce(const MapData& map);

}  // namespace ms

#endif  // MS_SRC_MAP_FORCE_H_
