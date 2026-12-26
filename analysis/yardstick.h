/* Ranks purchases by the damage they add against the character's target fight.
 *
 * ExpectedAttackDamage takes the monster, so ignored defence, the boss flag,
 * elemental resistance and the level gap are read directly. Combat power has no
 * target and leaves ignored defence out.
 *
 * The closed form can't see cooldowns, buff uptime or summons, so the fight is
 * played once per pass, producing a profile: every attack that landed, weighted
 * by how often. Each candidate is scored through the closed form on each
 * strand.
 *
 * The weights are solved for the character as they are, so a candidate raising
 * a stat one of their buffs multiplies is scored at the buff's current uptime.
 */
#ifndef MS_ANALYSIS_YARDSTICK_H_
#define MS_ANALYSIS_YARDSTICK_H_

#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "src/combat/damage.h"
#include "src/game_state.h"
#include "src/protos/boss.pb.h"
#include "src/protos/mob.pb.h"
#include "src/protos/skill.pb.h"

namespace ms {

// One part of what a character does in a fight: an attack, and how often it
// landed per second. Solved rather than counted, so it captures cooldown
// uptime, enemies reached and buffs.
struct Strand {
  const Skill* swing = nullptr;
  int level = 0;
  double per_second = 0.0;
};

// The target fight, reduced to what the damage chain needs: what is being hit,
// and what is hitting it.
struct Yardstick {
  // The body of the target fight's objective phase. With no fight to aim at, a
  // monster of the character's own level stands in, so a character below the
  // first boss still ranks gear by damage.
  Mob target;
  // Every attack the character actually uses on it, and how often. Empty for a
  // character with no attack, so every candidate ranks equal. That is correct,
  // since no purchase changes damage they can't deal.
  std::vector<Strand> strands;
};

// A boss and the index of one of its difficulties.
using Fight = std::pair<std::string, int>;

// The body of `difficulty`'s objective phase, or a stand-in mob of the
// character's level if none of the phase's spawns are in
// `state.catalogs.mobs()`.
Mob ObjectiveBody(const GameState& state, const BossDifficulty& difficulty);

// Computes the yardstick against `aim`, or AimedFight's fight when null.
// Expensive: it plays out the target fight to see what the character actually
// does, which is why HeldYardstick exists.
Yardstick YardstickFor(const GameState& state, const Fight* aim = nullptr);

// The same attacks aimed at a monster of `level` with no defence and no boss
// flag: what farm gear is valued against, since a map's crowd has neither.
Yardstick CrowdYardstick(const Yardstick& aimed, int level);

// Damage `stats` and `passives` deal over the whole fight against the
// yardstick. Every caller must go through this: cube and star offers are sorted
// against each other, and a caller computing its own damage gives different
// units.
double WorthOf(const GameState& state, const Yardstick& yard,
               const EquipStats& stats, const PassiveOffense& passives);

// The yardstick kept across one shopping pass. It only changes when what is
// worn, learned or targeted does; stars, scrolls and cubes change the numbers
// without changing the plan. One per character; never share it.
class HeldYardstick {
 public:
  const Yardstick& For(const GameState& state);

  // Judges against `fight` from now on instead of AimedFight's pick.
  void Aim(const Fight& fight) {
    aim_ = fight;
    taken_ = false;
  }
  // The fight judged against, as AimedFight reports it.
  bool Aimed(const GameState& state, Fight* fight) const;

 private:
  std::optional<Fight> aim_;
  Yardstick held_;
  std::string key_;
  bool taken_ = false;
};

}  // namespace ms

#endif  // MS_ANALYSIS_YARDSTICK_H_
