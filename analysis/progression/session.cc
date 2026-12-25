#include "analysis/progression/session.h"

#include <algorithm>
#include <random>

#include "analysis/plan/ability_plan.h"
#include "analysis/plan/hyper_plan.h"
#include "analysis/plan/skill_plan.h"
#include "analysis/progression/farm.h"
#include "src/character/account/noblesse_plan.h"
#include "src/combat/boss/liberation.h"
#include "src/game_state.h"

namespace ms {
namespace {

// How often the player opens the game: a few sessions a day, thinning out as
// the climb slows. This only decides when the player is there to sell, spend,
// change map, advance and fight a boss.
constexpr double kLookGap = 30.0 * 60.0;  // between looks inside one session

// Looks per day by level, interpolated between anchors. A new character is
// watched closely; one past 200 is opened once a day, for the dailies and the
// bosses, as a GMS player at that stage does.
struct LookAnchor {
  int level;
  double per_day;
};

constexpr LookAnchor kAttention[] = {{1, 48.0},  {30, 24.0}, {60, 12.0},
                                     {100, 5.0}, {150, 2.0}, {200, 1.0}};

constexpr int kNumAttention = sizeof(kAttention) / sizeof(kAttention[0]);

double LooksPerDay(int level) {
  if (kAttention[0].level >= level) {
    return kAttention[0].per_day;
  }
  for (int i = 1; i < kNumAttention; ++i) {
    if (level > kAttention[i].level) {
      continue;
    }
    const LookAnchor& lo = kAttention[i - 1];
    const LookAnchor& hi = kAttention[i];
    double t = static_cast<double>(level - lo.level) / (hi.level - lo.level);
    return lo.per_day + t * (hi.per_day - lo.per_day);
  }
  return kAttention[kNumAttention - 1].per_day;
}

}  // namespace

double NextLook(double now, int level, int* left, std::mt19937& rng) {
  if (*left > 0) {
    --*left;
    return now + kLookGap;
  }
  double looks = std::max(1.0, LooksPerDay(level));
  *left = static_cast<int>(looks) - 1;
  double burst = *left * kLookGap;
  double gap = std::max(kLookGap, kDaySeconds / looks * (looks - *left));
  if (burst + gap > kDaySeconds) {
    gap = std::max(kLookGap, kDaySeconds - burst);
  }
  // Jittered so two runs of a branch don't open the game at the same moments
  // for the whole climb.
  std::uniform_real_distribution<double> jitter(0.75, 1.25);
  return now + gap * jitter(rng);
}

}  // namespace ms
