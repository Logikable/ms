#include "src/combat/guard_times.h"

#include <algorithm>

namespace ms {

double GuardCover(const GuardTimes& guard, double from, double seconds) {
  const double to = from + seconds;
  double open = std::max(0.0, std::min(to, guard.open_left) - from);
  for (double start = guard.opens_in; start < to;
       start += guard.interval_seconds) {
    open += std::max(
        0.0, std::min(to, start + guard.open_seconds) - std::max(from, start));
    if (guard.interval_seconds <= 0.0) {
      break;
    }
  }
  return guard.cut * seconds + (guard.open - guard.cut) * open;
}

double GuardMean(const GuardTimes& guard) {
  if (guard.interval_seconds <= 0.0) {
    return guard.cut;
  }
  const double open = std::min(guard.open_seconds, guard.interval_seconds);
  return guard.cut + (guard.open - guard.cut) * open / guard.interval_seconds;
}

double GuardedSeconds(double hp, double rate, const GuardTimes& guard) {
  if (guard.cut >= guard.open || guard.open_left > 0.0) {
    return hp / (rate * GuardMean(guard));
  }
  const double shut = rate * guard.cut * guard.opens_in;
  if (hp <= shut) {
    return hp / (rate * guard.cut);
  }
  return guard.opens_in + (hp - shut) / (rate * GuardMean(guard));
}

}  // namespace ms
