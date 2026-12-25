/* When a cut on a monster's damage taken lifts, or a weakness opens
 * (Spawn.guard), as the boss rules tell the fight so a burst can wait for it.
 */
#ifndef MS_SRC_COMBAT_GUARD_TIMES_H_
#define MS_SRC_COMBAT_GUARD_TIMES_H_

#include <limits>

namespace ms {

// Open for `open_seconds` from each opening, `interval_seconds` apart. An
// opening its HP brings early can't be seen coming.
struct GuardTimes {
  // The damage taken's factor while shut, and while open; the same for no
  // guard.
  double cut = 1.0;
  double open = 1.0;
  // Seconds it stays open from now; 0 while shut.
  double open_left = 0.0;
  // Seconds to the next opening after any open now.
  double opens_in = std::numeric_limits<double>::infinity();
  double open_seconds = 0.0;
  double interval_seconds = 0.0;
};

// The damage taken over `seconds` from `from`, in seconds at full damage:
// the guard's open factor a second while it is open, its cut while shut.
double GuardCover(const GuardTimes& guard, double from, double seconds);

// The same per second over a whole cycle: what a use lands at on average.
double GuardMean(const GuardTimes& guard);

// Seconds to deal `hp` at `rate` before a guard's cut: shut until it opens,
// then at its mean. The estimate measures nothing, so it must see the cut, or a
// shut boss looks dead before its first opening and nothing is saved for it.
double GuardedSeconds(double hp, double rate, const GuardTimes& guard);

}  // namespace ms

#endif  // MS_SRC_COMBAT_GUARD_TIMES_H_
