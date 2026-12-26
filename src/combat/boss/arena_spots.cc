#include "src/combat/boss/arena_spots.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <tuple>
#include <vector>

namespace ms {

std::vector<ArenaSpot> AllPlayerSpots(const BossPhase& phase) {
  std::vector<ArenaSpot> spots(phase.player_spots().begin(),
                               phase.player_spots().end());
  spots.insert(spots.end(), phase.timed_spots().spots().begin(),
               phase.timed_spots().spots().end());
  return spots;
}

ArenaSpot ArenaSize(const BossPhase& phase) {
  ArenaSpot extent;
  for (const Spawn& spawn : phase.spawns()) {
    for (const ArenaSpot& spot : spawn.spots()) {
      extent.set_x(std::max(extent.x(), spot.x() + 1));
      extent.set_y(std::max(extent.y(), spot.y() + 1));
    }
  }
  for (const ArenaSpot& spot : AllPlayerSpots(phase)) {
    extent.set_x(std::max(extent.x(), spot.x() + 1));
    extent.set_y(std::max(extent.y(), spot.y() + 1));
  }
  if (phase.arena_width() > 0) {
    extent.set_x(phase.arena_width());
  }
  if (phase.arena_height() > 0) {
    extent.set_y(phase.arena_height());
  }
  return extent;
}

const ArenaRoom* RoomOf(const BossPhase& phase, int zone) {
  if (zone < 1 || zone > phase.zones_size() ||
      phase.zones(zone - 1).room().width() <= 0) {
    return nullptr;
  }
  return &phase.zones(zone - 1).room();
}

bool TimedSpotsOpen(const BossPhase& phase, double fight_seconds,
                    double guard_opened_at) {
  const TimedSpots& timed = phase.timed_spots();
  if (timed.follow_guard()) {
    return !timed.spots().empty() && guard_opened_at >= 0.0 &&
           fight_seconds >= guard_opened_at &&
           fight_seconds - guard_opened_at < timed.open_ms() / 1000.0;
  }
  if (timed.interval_ms() <= 0 || timed.spots().empty()) {
    return false;
  }
  double interval = timed.interval_ms() / 1000.0;
  if (fight_seconds < interval) {
    return false;
  }
  return std::fmod(fight_seconds, interval) < timed.open_ms() / 1000.0;
}

std::vector<int> ClosedSpots(const BossPhase& phase, double fight_seconds,
                             double guard_opened_at) {
  std::vector<int> closed;
  if (TimedSpotsOpen(phase, fight_seconds, guard_opened_at)) {
    return closed;
  }
  for (int i = 0; i < phase.timed_spots().spots_size(); ++i) {
    closed.push_back(phase.player_spots_size() + i);
  }
  return closed;
}

std::vector<int> DropFromClosedSpots(const BossPhase& phase,
                                     double fight_seconds,
                                     double guard_opened_at,
                                     std::vector<int> standing) {
  std::vector<int> closed = ClosedSpots(phase, fight_seconds, guard_opened_at);
  if (closed.empty()) {
    return standing;
  }
  std::vector<ArenaSpot> spots = AllPlayerSpots(phase);
  // Doubled, so an even width's middle falls on a whole number.
  int middle = ArenaSize(phase).x() - 1;
  for (int& at : standing) {
    if (std::find(closed.begin(), closed.end(), at) == closed.end()) {
      continue;
    }
    const ArenaSpot& from = spots[at];
    int best = at;
    int best_distance = 0;
    int best_off_middle = 0;
    for (int i = 0; i < static_cast<int>(spots.size()); ++i) {
      if (std::find(closed.begin(), closed.end(), i) != closed.end() ||
          std::find(standing.begin(), standing.end(), i) != standing.end()) {
        continue;
      }
      int dx = spots[i].x() - from.x();
      int dy = spots[i].y() - from.y();
      int distance = dx * dx + dy * dy;
      int off_middle = std::abs(2 * spots[i].x() - middle);
      if (best == at || distance < best_distance ||
          (distance == best_distance && off_middle < best_off_middle)) {
        best = i;
        best_distance = distance;
        best_off_middle = off_middle;
      }
    }
    at = best;
  }
  return standing;
}

int NextPlayerSpot(const BossPhase& phase, int from, int dx, int dy,
                   const std::vector<int>& taken, int lean_x, int lean_y) {
  std::vector<ArenaSpot> spots = AllPlayerSpots(phase);
  if (from < 0 || from >= static_cast<int>(spots.size())) {
    return from;
  }
  const ArenaSpot& at = spots[from];
  // Lower is better: the cheapest by `along + 2 * across`, a spot in line on a
  // tie, then the one on the side the player leans to. Scored rather than
  // in-line-first so a staircase (Gloom's tentacle) climbs a step at a time.
  auto rank = [&](int i) {
    int step_x = spots[i].x() - at.x();
    int step_y = spots[i].y() - at.y();
    int along = step_x * dx + step_y * dy;
    int across = std::abs(step_x * dy) + std::abs(step_y * dx);
    int side = dx == 0 ? step_x * lean_x : step_y * lean_y;
    return std::make_tuple(along + 2 * across, across == 0 ? 0 : 1,
                           side > 0 ? 0 : 1);
  };
  int best = from;
  for (int i = 0; i < static_cast<int>(spots.size()); ++i) {
    int along = (spots[i].x() - at.x()) * dx + (spots[i].y() - at.y()) * dy;
    if (along <= 0 || std::find(taken.begin(), taken.end(), i) != taken.end()) {
      continue;
    }
    if (best == from || rank(i) < rank(best)) {
      best = i;
    }
  }
  return best;
}

double CutToPhaseClock(const BossPhase& phase, double& seconds_left) {
  const double limit = phase.time_limit_seconds();
  if (limit <= 0.0 || seconds_left <= limit) {
    return 0.0;
  }
  const double cut = seconds_left - limit;
  seconds_left = limit;
  return cut;
}

}  // namespace ms
