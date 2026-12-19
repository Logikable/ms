#include "src/combat/boss/phase_rules.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>
#include <vector>

#include "src/protos/boss.pb.h"
#include "src/protos/mob.pb.h"

namespace ms {

namespace {

const Spawn* SpawnOf(const BossPhase& phase,
                     const std::vector<int>& slot_spawns, int slot) {
  if (slot < 0 || slot >= static_cast<int>(slot_spawns.size())) {
    return nullptr;
  }
  int index = slot_spawns[slot];
  return index >= 0 && index < phase.spawns_size() ? &phase.spawns(index)
                                                   : nullptr;
}

// Interval boundaries passed in (from, to].
int TicksBetween(int interval_ms, double from, double to) {
  if (interval_ms <= 0 || to <= from) {
    return 0;
  }
  double interval = interval_ms / 1000.0;
  return static_cast<int>(std::floor(to / interval) -
                          std::floor(std::max(0.0, from) / interval));
}

}  // namespace

bool HasSlotRules(const BossPhase& phase) {
  for (const Spawn& spawn : phase.spawns()) {
    if (spawn.zone() != 0 || spawn.has_invulnerable() ||
        !spawn.hp_steps().empty() || spawn.has_shield() ||
        spawn.entry_invulnerable_ms() > 0 || spawn.has_guard() ||
        spawn.has_self_shield() || spawn.has_vanish()) {
      return true;
    }
  }
  return false;
}

int ZoneOfSpot(const BossPhase& phase, int spot) {
  for (int z = 0; z < phase.zones_size(); ++z) {
    const PhaseZone& zone = phase.zones(z);
    if (std::find(zone.spots().begin(), zone.spots().end(), spot) !=
        zone.spots().end()) {
      return z + 1;
    }
  }
  return 0;
}

bool Invulnerable(const Spawn& spawn, double fight_seconds,
                  double phase_began) {
  if (fight_seconds - phase_began < spawn.entry_invulnerable_ms() / 1000.0) {
    return true;
  }
  const SpawnWindow& window = spawn.invulnerable();
  const double since = fight_seconds - phase_began;
  if (window.interval_ms() <= 0 || window.open_ms() <= 0 || since < 0.0) {
    return false;
  }
  // Open from each interval mark, so the first comes one interval in.
  double interval = window.interval_ms() / 1000.0;
  double into = std::fmod(since, interval);
  return since >= interval && into < window.open_ms() / 1000.0;
}

namespace {

// When the interval's next strike is due, before any holding back.
double IntervalDue(const SpawnGuard& guard, const GuardState& state) {
  const double interval = guard.interval_ms() / 1000.0;
  if (interval <= 0.0) {
    return -1.0;
  }
  return state.interval_due >= 0.0 ? state.interval_due : interval;
}

// `due`, or past the window open at `due` when one is.
double HeldBack(const SpawnGuard& guard, const GuardState& state, double due) {
  if (due >= 0.0 && GuardOpen(guard, state.opened_at, due)) {
    return state.opened_at + guard.open_ms() / 1000.0 + kGuardStrikeGapSeconds;
  }
  return due;
}

// Opens `state` at each strike due by `fight_seconds`, in order.
void RunGuardStrikes(const SpawnGuard& guard, double fight_seconds,
                     GuardState& state) {
  const double interval = guard.interval_ms() / 1000.0;
  for (;;) {
    const double by_interval = IntervalDue(guard, state);
    const double by_hp = state.hp_owed > 0 ? state.hp_due : -1.0;
    const bool interval_first =
        by_interval >= 0.0 && (by_hp < 0.0 || by_interval <= by_hp);
    const double due = interval_first ? by_interval : by_hp;
    if (due < 0.0 || due > fight_seconds) {
      return;
    }
    const double held = HeldBack(guard, state, due);
    if (held != due) {
      (interval_first ? state.interval_due : state.hp_due) = held;
      continue;
    }
    state.opened_at = due;
    if (interval_first) {
      state.interval_due = due + interval;
    } else if (--state.hp_owed == 0) {
      state.hp_due = -1.0;
    }
  }
}

}  // namespace

double NextGuardStrike(const SpawnGuard& guard, const GuardState& state) {
  double next = IntervalDue(guard, state);
  if (state.hp_owed > 0 && (next < 0.0 || state.hp_due < next)) {
    next = state.hp_due;
  }
  return HeldBack(guard, state, next);
}

void AdvanceGuards(const BossPhase& phase, const std::vector<int>& slot_spawns,
                   const std::vector<double>& hp_fractions,
                   double fight_seconds, std::vector<GuardState>& guards) {
  guards.resize(slot_spawns.size());
  for (int slot = 0; slot < static_cast<int>(slot_spawns.size()); ++slot) {
    const Spawn* spawn = SpawnOf(phase, slot_spawns, slot);
    if (spawn == nullptr || !spawn->has_guard()) {
      continue;
    }
    const SpawnGuard& guard = spawn->guard();
    GuardState& state = guards[slot];
    RunGuardStrikes(guard, fight_seconds, state);
    if (slot >= static_cast<int>(hp_fractions.size())) {
      continue;
    }
    while (state.hp_opens_spent < guard.hp_opens_size() &&
           hp_fractions[slot] * 100.0 <= guard.hp_opens(state.hp_opens_spent)) {
      if (state.hp_owed++ == 0) {
        state.hp_due = fight_seconds;
      }
      ++state.hp_opens_spent;
    }
    RunGuardStrikes(guard, fight_seconds, state);
  }
}

bool GuardOpen(const SpawnGuard& guard, double opened_at,
               double fight_seconds) {
  return opened_at >= 0.0 && fight_seconds >= opened_at &&
         fight_seconds - opened_at < guard.open_ms() / 1000.0;
}

namespace {

double OpenFactor(const SpawnGuard& guard) {
  return guard.open_damage_pct() > 0 ? guard.open_damage_pct() / 100.0 : 1.0;
}

// Where the phase's form `name` sits in its cycle of forms, in seconds.
struct FormPlace {
  double offset = 0.0;
  double length = 0.0;
  double cycle = 0.0;
};

std::optional<FormPlace> PlaceOfForm(const BossPhase& phase,
                                     const std::string& name) {
  FormPlace place;
  bool found = false;
  for (const PhaseForm& form : phase.forms()) {
    if (!found && form.name() == name) {
      place.offset = place.cycle;
      place.length = std::max(0, form.seconds());
      found = true;
    }
    place.cycle += std::max(0, form.seconds());
  }
  if (!found || place.cycle <= 0.0 || place.length <= 0.0) {
    return std::nullopt;
  }
  return place;
}

// A guard that opens with a form (SpawnGuard.form): the form's clock, from the
// phase's start, is the guard's.
GuardTimes FormGuardTimes(const BossPhase& phase, const SpawnGuard& guard,
                          double phase_began, double fight_seconds) {
  GuardTimes times;
  times.cut = guard.damage_pct() / 100.0;
  times.open = OpenFactor(guard);
  const std::optional<FormPlace> place = PlaceOfForm(phase, guard.form());
  if (!place) {
    return times;
  }
  times.open_seconds = place->length;
  times.interval_seconds = place->cycle;
  const double into =
      std::fmod(std::max(0.0, fight_seconds - phase_began), place->cycle);
  if (into >= place->offset && into < place->offset + place->length) {
    times.open_left = place->offset + place->length - into;
  }
  times.opens_in = into < place->offset ? place->offset - into
                                        : place->cycle - into + place->offset;
  return times;
}

}  // namespace

GuardTimes GuardTimesAt(const SpawnGuard& guard, const GuardState& state,
                        double fight_seconds) {
  GuardTimes times;
  times.cut = guard.damage_pct() / 100.0;
  times.open = OpenFactor(guard);
  times.open_seconds = guard.open_ms() / 1000.0;
  times.interval_seconds = guard.interval_ms() / 1000.0;
  if (GuardOpen(guard, state.opened_at, fight_seconds)) {
    times.open_left = state.opened_at + times.open_seconds - fight_seconds;
  }
  const double next = NextGuardStrike(guard, state);
  if (next >= 0.0) {
    times.opens_in = std::max(0.0, next - fight_seconds);
  }
  return times;
}

std::vector<double> GuardNextStrikes(const BossPhase& phase,
                                     const std::vector<int>& slot_spawns,
                                     const std::vector<GuardState>& guards) {
  std::vector<double> next(guards.size(), -1.0);
  for (int slot = 0; slot < static_cast<int>(guards.size()); ++slot) {
    const Spawn* spawn = SpawnOf(phase, slot_spawns, slot);
    if (spawn != nullptr && spawn->has_guard()) {
      next[slot] = NextGuardStrike(spawn->guard(), guards[slot]);
    }
  }
  return next;
}

double PhaseGuardOpenedAt(const BossPhase& phase,
                          const std::vector<int>& slot_spawns,
                          const std::vector<GuardState>& guards) {
  for (int slot = 0; slot < static_cast<int>(slot_spawns.size()); ++slot) {
    const Spawn* spawn = SpawnOf(phase, slot_spawns, slot);
    if (spawn != nullptr && spawn->has_guard()) {
      return slot < static_cast<int>(guards.size()) ? guards[slot].opened_at
                                                    : -1.0;
    }
  }
  return -1.0;
}

std::vector<ShieldSpan> SelfShieldSpans(const BossPhase& phase,
                                        const SelfShield& shield,
                                        double phase_began, double from,
                                        double to) {
  std::vector<ShieldSpan> spans;
  double anchor = 0.0;
  double period = 0.0;
  double offset = 0.0;
  double length = 0.0;
  // The first span: one interval in for a clock, the first time round for a
  // form.
  int first = 0;
  if (!shield.form().empty()) {
    double cycle = 0.0;
    bool found = false;
    for (const PhaseForm& form : phase.forms()) {
      if (!found && form.name() == shield.form()) {
        offset = cycle;
        length = std::max(0, form.seconds());
        found = true;
      }
      cycle += std::max(0, form.seconds());
    }
    if (!found || cycle <= 0.0 || length <= 0.0) {
      return spans;
    }
    anchor = phase_began;
    period = cycle;
  } else {
    if (shield.interval_ms() <= 0) {
      return spans;
    }
    period = shield.interval_ms() / 1000.0;
    // One held until broken lasts until the next is raised.
    length = shield.duration_ms() > 0 ? shield.duration_ms() / 1000.0 : period;
    first = 1;
  }
  int k = std::max(
      first,
      static_cast<int>(std::floor((from - anchor - offset - length) / period)));
  for (;; ++k) {
    ShieldSpan span;
    span.start = anchor + offset + k * period;
    span.end = span.start + length;
    if (span.start > to) {
      break;
    }
    if (span.end >= from) {
      spans.push_back(span);
    }
  }
  return spans;
}

double HpFloor(const BossPhase& phase, const std::vector<int>& slot_spawns,
               const std::vector<bool>& alive, int slot) {
  const Spawn* spawn = SpawnOf(phase, slot_spawns, slot);
  if (spawn == nullptr || spawn->hp_steps().empty()) {
    return 0.0;
  }
  int dead = 0;
  for (int other = 0; other < static_cast<int>(alive.size()); ++other) {
    dead += other != slot && !alive[other];
  }
  return dead < spawn->hp_steps_size() ? spawn->hp_steps(dead) / 100.0 : 0.0;
}

std::vector<bool> Vanishing(const BossPhase& phase,
                            const std::vector<int>& slot_spawns,
                            const std::vector<double>& hp_fractions) {
  std::vector<bool> vanishing(slot_spawns.size(), false);
  const int slots =
      static_cast<int>(std::min(slot_spawns.size(), hp_fractions.size()));
  for (int slot = 0; slot < slots; ++slot) {
    const Spawn* spawn = SpawnOf(phase, slot_spawns, slot);
    if (spawn == nullptr || !spawn->has_vanish() || hp_fractions[slot] <= 0.0) {
      continue;
    }
    for (int other = 0; other < slots; ++other) {
      const Spawn* leader = SpawnOf(phase, slot_spawns, other);
      if (leader != nullptr && leader->mob() == spawn->vanish().mob() &&
          hp_fractions[other] * 100.0 <= spawn->vanish().hp_pct()) {
        vanishing[slot] = true;
        break;
      }
    }
  }
  return vanishing;
}

std::vector<SlotRule> SlotRules(const BossPhase& phase,
                                const std::vector<int>& slot_spawns,
                                const std::vector<bool>& alive,
                                const std::vector<GuardState>& guards,
                                const std::vector<double>& shields_left,
                                double fight_seconds, double phase_began,
                                int spot, const std::vector<int>& spots) {
  const int zone = ZoneOfSpot(phase, spot);
  int crowd = 0;
  for (int other : spots) {
    crowd += zone != 0 && ZoneOfSpot(phase, other) == zone;
  }
  const ZoneCrowding& crowding = phase.crowding();
  const bool crowded = crowding.players() > 0 && crowd >= crowding.players();
  std::vector<SlotRule> rules(slot_spawns.size());
  for (int slot = 0; slot < static_cast<int>(rules.size()); ++slot) {
    const Spawn* spawn = SpawnOf(phase, slot_spawns, slot);
    if (spawn == nullptr) {
      continue;
    }
    SlotRule& rule = rules[slot];
    rule.reachable = (spawn->zone() == 0 || spawn->zone() == zone) &&
                     !Invulnerable(*spawn, fight_seconds, phase_began);
    if (crowded && spawn->zone() != 0) {
      rule.damage_taken = crowding.damage_pct() / 100.0;
    }
    const GuardState state =
        slot < static_cast<int>(guards.size()) ? guards[slot] : GuardState();
    if (spawn->has_guard()) {
      const SpawnGuard& guard = spawn->guard();
      bool open = false;
      if (guard.form().empty()) {
        rule.guard = GuardTimesAt(guard, state, fight_seconds);
        open = GuardOpen(guard, state.opened_at, fight_seconds);
      } else {
        rule.guard = FormGuardTimes(phase, guard, phase_began, fight_seconds);
        open = rule.guard.open_left > 0.0;
      }
      rule.damage_taken *= open ? rule.guard.open : rule.guard.cut;
    }
    if (spawn->self_shield().damage_pct() > 0 &&
        slot < static_cast<int>(shields_left.size()) &&
        shields_left[slot] > 0.0) {
      rule.damage_taken *= spawn->self_shield().damage_pct() / 100.0;
    }
    rule.hp_floor = HpFloor(phase, slot_spawns, alive, slot);
  }
  return rules;
}

std::vector<double> ShieldsBetween(const BossPhase& phase,
                                   const std::vector<int>& slot_spawns,
                                   const std::vector<bool>& alive,
                                   const std::vector<double>& shields_left,
                                   double phase_began, double from, double to) {
  std::vector<double> gained(slot_spawns.size(), 0.0);
  for (int slot = 0; slot < static_cast<int>(slot_spawns.size()); ++slot) {
    const Spawn* spawn = SpawnOf(phase, slot_spawns, slot);
    if (spawn == nullptr || !spawn->has_self_shield() ||
        slot >= static_cast<int>(alive.size()) || !alive[slot] || to <= from) {
      continue;
    }
    const SelfShield& shield = spawn->self_shield();
    bool holds = slot < static_cast<int>(shields_left.size()) &&
                 shields_left[slot] > 0.0;
    for (const ShieldSpan& span :
         SelfShieldSpans(phase, shield, phase_began, from, to)) {
      if (span.start > from && span.start <= to) {
        const double left = slot < static_cast<int>(shields_left.size())
                                ? shields_left[slot]
                                : 0.0;
        gained[slot] += std::max(0.0, shield.percent() / 100.0 - left);
        holds = true;
      }
      double overlap = std::min(to, span.end) - std::max(from, span.start);
      if (holds && overlap > 0.0) {
        gained[slot] += overlap * shield.percent_per_second() / 100.0;
      }
    }
  }
  for (int giver = 0; giver < static_cast<int>(slot_spawns.size()); ++giver) {
    const Spawn* spawn = SpawnOf(phase, slot_spawns, giver);
    if (spawn == nullptr || giver >= static_cast<int>(alive.size()) ||
        !alive[giver]) {
      continue;
    }
    const SpawnShield& shield = spawn->shield();
    int ticks = TicksBetween(shield.interval_ms(), from, to);
    if (ticks <= 0 || shield.percent() <= 0) {
      continue;
    }
    for (int slot = 0; slot < static_cast<int>(slot_spawns.size()); ++slot) {
      const Spawn* taker = SpawnOf(phase, slot_spawns, slot);
      if (slot == giver || taker == nullptr ||
          slot >= static_cast<int>(alive.size()) || !alive[slot] ||
          std::find(shield.mobs().begin(), shield.mobs().end(), taker->mob()) ==
              shield.mobs().end()) {
        continue;
      }
      gained[slot] += ticks * shield.percent() / 100.0;
    }
  }
  return gained;
}

std::vector<bool> SelfShieldsEnding(const BossPhase& phase,
                                    const std::vector<int>& slot_spawns,
                                    double phase_began, double from,
                                    double to) {
  std::vector<bool> ending(slot_spawns.size(), false);
  for (int slot = 0; slot < static_cast<int>(slot_spawns.size()); ++slot) {
    const Spawn* spawn = SpawnOf(phase, slot_spawns, slot);
    // One held until broken never ends; the next tops it up.
    if (spawn == nullptr || !spawn->has_self_shield() || to <= from ||
        (spawn->self_shield().form().empty() &&
         spawn->self_shield().duration_ms() <= 0)) {
      continue;
    }
    for (const ShieldSpan& span :
         SelfShieldSpans(phase, spawn->self_shield(), phase_began, from, to)) {
      ending[slot] = ending[slot] || (span.end > from && span.end <= to);
    }
  }
  return ending;
}

bool ShieldVanishes(const BossPhase& phase, const std::vector<int>& slot_spawns,
                    int slot) {
  const Spawn* spawn = SpawnOf(phase, slot_spawns, slot);
  return spawn != nullptr && spawn->self_shield().vanishes();
}

std::vector<int> HpPartners(const BossPhase& phase,
                            const std::vector<int>& slot_spawns, int slot) {
  std::vector<int> partners;
  const Spawn* own = SpawnOf(phase, slot_spawns, slot);
  if (own == nullptr) {
    return partners;
  }
  for (int other = 0; other < static_cast<int>(slot_spawns.size()); ++other) {
    const Spawn* spawn = SpawnOf(phase, slot_spawns, other);
    if (other == slot || spawn == nullptr) {
      continue;
    }
    if ((!own->shares_hp().empty() && own->shares_hp() == spawn->mob()) ||
        (!spawn->shares_hp().empty() && spawn->shares_hp() == own->mob())) {
      partners.push_back(other);
    }
  }
  return partners;
}

}  // namespace ms
