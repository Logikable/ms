/* Decides potion buffs the way a player would: which to switch on, and which to
 * stop renting and buy outright.
 *
 * A buff goes on when the current encounter pays more than it costs. Buying is
 * worth it only when the savings over the rest of the run clear the price with
 * room to spare. It doesn't decide how a fight goes; it decides what the player
 * does about the potions and totals the cost.
 */
#ifndef MS_ANALYSIS_BUFF_PLAN_H_
#define MS_ANALYSIS_BUFF_PLAN_H_

#include <cstdint>
#include <vector>

#include "absl/types/span.h"
#include "analysis/meso_rate.h"
#include "src/game_state.h"
#include "src/protos/character.pb.h"

namespace ms {

// How a run treats buffs. Modes other than kAuto exist for comparison: the
// climb with no buffs at all, or renting one it should have bought.
enum class BuffMode {
  kAuto,  // on when it pays, bought when the horizon pays twice over
  kOff,   // never on
  kRent,  // on when it pays, never bought
  kBuy,   // on when it pays, bought as soon as affordable
};

// What the player knows when deciding.
struct BuffPolicy {
  BuffMode mode = BuffMode::kAuto;
  // Seconds of the run still ahead. Exact under --total_days; otherwise the
  // give-up clock, far longer than the real climb, so a buy decision always
  // says yes.
  double seconds_left = 0.0;
  // Boss entries per second over the run so far. The Extreme Green Potion is
  // charged per entry, so this alone decides whether buying it can pay.
  double boss_entries_per_second = 0.0;
};

// What buffs cost the character, and how long they were on.
struct BuffSpend {
  // Paid per second of farming and per boss entry.
  int64_t drained = 0;
  // Paid once, permanently.
  int64_t bought = 0;
  // Boss fights entered, counted whether or not a buff was on. The entry rate
  // above is measured from this.
  int64_t entries = 0;
  // Farming time spent with a buff on.
  double drinking_seconds = 0.0;
};

// What the current encounter kills, which buffs are weighed against. See
// //analysis:meso_rate for the currency.
struct BuffYield {
  // The crowd's kill rate on one totem's spawn interval.
  struct TotemKills {
    ConsumableType totem;
    absl::Span<const double> kills;
  };

  Crowd crowd;
  // The same crowd's kill rate at the normal spawn interval and on each
  // unlocked totem's. No arithmetic on `crowd` can replace these: a character
  // who wasn't waiting on spawns kills no more with a totem. A totem missing
  // here is never switched on.
  absl::Span<const double> kills_without_totem;
  std::vector<TotemKills> totems;
};

// Makes the buff decisions for the character as they are now, switching each on
// or off and buying what is worth buying. Called at a look, alongside the rest
// of the player's shopping.
void PlanBuffs(GameState& state, const BuffPolicy& policy,
               const BuffYield& yield, BuffSpend* spend);

// Meso to hold back from gear and familiar spending so an active rented buff
// that is worth buying outright (such as the permanent Frenzy Totem) can be
// purchased instead of rented indefinitely. Returns 0 when nothing qualifies.
int64_t BuffMesoReserve(const GameState& state, const BuffPolicy& policy);

// Charges the buffs for `seconds` of farming. The sim skips ahead in whole
// stretches rather than ticking, so it pays here rather than through
// AdvanceCombat.
void DrinkBuffs(GameState& state, double seconds, BuffSpend* spend);

// Charges the cost of entering one boss fight, and counts the entry.
void EnterFightWithBuffs(GameState& state, BuffSpend* spend);

}  // namespace ms

#endif  // MS_ANALYSIS_BUFF_PLAN_H_
