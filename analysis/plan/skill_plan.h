/* Spends a character's skill points greedily: one at a time, into whichever
 * skill raises a measured rate the most per point. A 4th job at 130 has about
 * 150 points of a 200-point book, so the choice largely decides its damage.
 *
 * The caller chooses the rate. A boss sim measures the fight ahead and a climb
 * measures its current map, and that is the whole difference between a bossing
 * build and a farming one.
 */
#ifndef MS_ANALYSIS_SKILL_PLAN_H_
#define MS_ANALYSIS_SKILL_PLAN_H_

#include <functional>
#include <map>
#include <string>
#include <vector>

#include "src/game_state.h"
#include "src/protos/skill.pb.h"

namespace ms {

// Value of the character's current setup, measured however the caller likes.
// Called many times during one allocation on a character already changed, so it
// must read the state passed in, not any state it captured.
using SkillRate = std::function<double(GameState&)>;

// Thread-safe rate reading an isolated CharacterInstance snapshot so candidate
// rungs and cold sweeps can be priced in parallel.
using CharacterSkillRate = std::function<double(const CharacterInstance&)>;

// Spends the pool one point at a time where it measures best, stopping when
// nothing raises the rate. Points the book can't use are left unspent.
//
// The search is lazy; see SpendGreedily. This covers the SP book only: a V
// node's ladder costs 1 to 9 points a level. See SpendVMatrix.
void SpendBook(GameState& state, const SkillRate& rate);
void SpendBook(GameState& state, const CharacterSkillRate& rate);

// The toggles a character settled on, and the roster of toggles at the time.
// Kept by callers that ask more than once, since SpendBookWithToggles costs
// twice what SpendBook does each time it decides from scratch.
struct ToggleChoice {
  std::string roster;
};

// Spends the book with every toggle off and with every toggle on first, and
// keeps the better. A toggle changes what points are worth: with Righteously
// Indignant on, levels in Heal make an attack.
//
// Pass `choice` to remember the result: while the roster of toggles is
// unchanged, the current setting is kept. Pass null to decide from scratch.
void SpendBookWithToggles(GameState& state, const SkillRate& rate,
                          ToggleChoice* choice = nullptr);
void SpendBookWithToggles(GameState& state, const CharacterSkillRate& rate,
                          ToggleChoice* choice = nullptr);

// Spends the V Point pool on the matrix, best value per point first, stopping
// when nothing raises the rate.
//
// The matrix is first emptied back into the pool. A character below a boss's
// defence wall measures every damage lever at zero, so once gear lifts them
// over it the plan must be redone.
//
// Value is per point because node ladders aren't flat. Purchases step through
// the ladder's own bands, where a node's perks sit.
//
// With `replan` false, the matrix stays and only newly gained points are spent.
// The caller decides when nothing that could lift the character over a wall has
// changed.
//
// `memo`, when given, carries each node's last price from one call to the next,
// as a share of the rate it was priced at. A top-up then starts from those
// bounds and re-prices only the leaders, rather than every node at every rung.
struct MatrixMemo {
  std::map<std::string, double> relative;
};
void SpendVMatrix(GameState& state, const SkillRate& rate, bool replan = true,
                  MatrixMemo* memo = nullptr);
void SpendVMatrix(GameState& state, const CharacterSkillRate& rate,
                  bool replan = true, MatrixMemo* memo = nullptr);

// Spends Sol Erda and Fragments on the HEXA Matrix: the node level that
// measures the most per cost, cost being Fragments plus Sol Erda at the
// matrix's own exchange (48,011 Fragments to 1,672 Sol Erda), until nothing
// left pays. There is no reset, so this only ever tops up. Levels step to the
// next multiple of 10, where the ladders put a node's perks, or one at a time.
// HEXA Stat nodes compete against skill nodes by estimated ROI: skill nodes
// above the stat ROI go first (unless saving fragments for a node's next
// level), then HEXA Stat nodes open with the three stats that measure best at
// level 10, roll to 20 levels while Fragments last, and reselect onto the stats
// that measure best on the slots the levels landed in, followed by any
// leftover skill-node purchases. Never reset: that throws Fragments away.
// The stats are measured on `stat_rate` when given, else on `rate`.
// `bought`, when given, gets each node purchase in the order it was made.
struct HexaPurchase {
  const Skill* skill = nullptr;
  int levels = 0;
  double rate = 0.0;  // the damage rate after it
};
void SpendHexaMatrix(GameState& state, const SkillRate& rate,
                     MatrixMemo* memo = nullptr,
                     const SkillRate* stat_rate = nullptr,
                     std::vector<HexaPurchase>* bought = nullptr);
void SpendHexaMatrix(GameState& state, const CharacterSkillRate& rate,
                     MatrixMemo* memo = nullptr,
                     const CharacterSkillRate* stat_rate = nullptr,
                     std::vector<HexaPurchase>* bought = nullptr);

}  // namespace ms

#endif  // MS_ANALYSIS_SKILL_PLAN_H_
