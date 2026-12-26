// What the character earns where it stands: the rate each map pays, measured in
// played fights, and which map to farm.
#ifndef MS_ANALYSIS_PROGRESSION_FARM_H_
#define MS_ANALYSIS_PROGRESSION_FARM_H_

#include <cstdint>
#include <string>
#include <vector>

#include "analysis/drop_value.h"
#include "analysis/yardstick.h"
#include "src/combat/encounter.h"
#include "src/game_state.h"
#include "src/protos/boss.pb.h"

namespace ms {

// Seconds a fight is advanced by per tick: finer than a swing (0.66s) or a mob
// hit (1.5s). Against 0.1s the playtimes move by under 2% and the sweep takes a
// third as long.
inline constexpr double kStep = 0.5;

// How long the book's ranking is played out. Shorter than a weapon tryout,
// since a ranking only needs to settle an order, and it's redone at every level
// of every climb.
inline constexpr double kBookSeconds = 10.0;

// Seconds in a day, which a daily reset waits out. The game is idle, so a day
// of playtime is a day.
inline constexpr double kDaySeconds = 24.0 * 60.0 * 60.0;

// Meso per second the character earns on the map, counting damage and the drop
// and meso levers. It ignores the respawn cap; BuffYield handles that with a
// played fight.
double CrowdRateOver(const GameState& state, const DropBasis& basis,
                     double seconds);
double CrowdRateOver(const GameState& state, const CharacterInstance& character,
                     const DropBasis& basis, double seconds);

// What one clear of `difficulty` pays: flat meso, unaffected by %meso, plus
// drops at the drop rate, valued via //analysis:drop_value.
double BossPayout(const GameState& state, const DropBasis& basis,
                  const BossDifficulty& difficulty, double item_drop_pct);

// Meso per second from the target fight: a clear's payout over how long it
// takes. In meso, like the crowd rate, so the book can weigh the two.
double BossRateOver(const GameState& state, const DropBasis& basis,
                    double seconds);
double BossRateOver(const GameState& state, const CharacterInstance& character,
                    const DropBasis& basis, double seconds);

double BossRate(const GameState& state, const DropBasis& basis);
double BossRate(const GameState& state, const CharacterInstance& character,
                const DropBasis& basis);

// Ranks the book on both rates at once: ranked on the map alone, the Hero
// reaches Hilla with nothing that kills her. The geometric mean, not a sum, so
// a build that can't hurt a boss can't score on the map alone. If one rate has
// nothing to measure, the other is used alone.
double BookRate(const GameState& state, const DropBasis& basis);
double BookRate(const GameState& state, const CharacterInstance& character,
                const DropBasis& basis);

// What the current encounter pays per second, and what it kills.
struct Yield {
  std::vector<double> kills_per_second;  // parallel to CombatParams::types
  double exp_per_second = 0.0;
  bool died = false;
};

// Plays the encounter without banking anything and reports the rate it settles
// at: the opening respawns go unmeasured, since a full map pays a burst no
// steady farm sees. The rate holds until the level or map changes, so the
// climb measures once and awards a whole stretch, giving up HP drift within it.
Yield MeasureYield(const GameState& state, const CombatParams& params);

// While climbing: the most EXP per second.
void PickMap(GameState& state, const std::vector<std::string>& candidates,
             double power_per_meso, HeldYardstick& held,
             std::vector<std::string>* ranked = nullptr, bool full = true);

// At the cap, where there's no EXP left to earn: the most meso per second.
void PickMoneyMap(GameState& state, const std::vector<std::string>& candidates,
                  double power_per_meso, HeldYardstick& held);

// The state the last map choice was made in: level and worn gear. Stars and
// scrolls change at nearly every look, so they're left out.
struct MapChoice {
  int level = 0;
  std::string worn;
  // The last full probe's best maps, which a re-pick on new gear probes.
  std::vector<std::string> ranked;
  // The character's damage when the money map was last chosen. At the cap the
  // level stops changing, so the endgame re-picks on damage growth instead.
  int64_t power = 0;
};

// The character's current damage against a boss.
int64_t PowerNow(const GameState& state);

}  // namespace ms

#endif  // MS_ANALYSIS_PROGRESSION_FARM_H_
