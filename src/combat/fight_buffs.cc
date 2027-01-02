/* The character's buffs in a fight: raising them, their timers and charges, and
 * the attack tables they switch between. */
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <string>
#include <vector>

#include "src/combat/encounter.h"
#include "src/combat/fight.h"

namespace ms {

// Base duration plus time added per active burn. Read when raised rather than
// stored, since the burn count changes: Elemental Fury's spirit lasts twice as
// long on a group kept poisoned.
double CombatSim::BuffWindowSeconds(const BuffOption& buff) const {
  if (buff.duration_seconds_per_dot <= 0.0) {
    return buff.duration_seconds;
  }
  return buff.duration_seconds +
         buff.duration_seconds_per_dot *
             std::min(BurnsAlight(), buff.dot_count_cap);
}

// The one buff held back rather than raised as soon as it's ready, because it
// both heals and shields, which want opposite timing. On a map it waits until
// HP is low enough to be worth healing; on a boss one hit can decide the fight,
// so it goes up at once.
bool CombatSim::ShieldWanted(const CombatParams& params,
                             const BuffOption& buff) const {
  // Nothing hits the player while measuring, so waiting for low HP would wait
  // forever and its bonuses would never apply.
  if (buff.shield_hits <= 0 || params.measuring) {
    return true;
  }
  return FrontMob().boss ||
         player_hp_ < kHealBelowFraction * params.max_player_hp;
}

namespace {

// Whether an active buff is granting right now: always, for most buffs; four
// seconds in five for the angel. See duty_seconds.
bool Granting(const BuffOption& buff, double duty_phase) {
  if (buff.duty_seconds <= 0.0) {
    return true;
  }
  return std::fmod(duty_phase, buff.duty_interval_seconds) < buff.duty_seconds;
}

// Seconds until a bursting buff next starts or stops granting.
double NextDutyEdge(const BuffOption& buff, double duty_phase) {
  if (buff.duty_seconds <= 0.0) {
    return std::numeric_limits<double>::infinity();
  }
  double phase = std::fmod(duty_phase, buff.duty_interval_seconds);
  return phase < buff.duty_seconds ? buff.duty_seconds - phase
                                   : buff.duty_interval_seconds - phase;
}

}  // namespace

// Fully: leftover charges from the last raise don't carry over.
void CombatSim::FillMagazine(const CombatParams& params,
                             const BuffOption& buff) {
  if (buff.magazine_attack >= 0) {
    attack_clocks_[buff.magazine_attack].charges_left =
        Attacks(params)[buff.magazine_attack].charges;
  }
}

bool CombatSim::FuryIsFree(const CombatParams& params) const {
  for (std::size_t i = 0; i < buffs_.size(); ++i) {
    if (params.buffs[i].frees_fury && buffs_[i].left > 0.0) {
      return true;
    }
  }
  return false;
}

bool CombatSim::FuryAllows(const CombatParams& params, int i) const {
  const BuffOption& buff = params.buffs[i];
  if (buff.fury_cost <= 0.0 || FuryIsFree(params)) {
    return true;
  }
  return buff.fury_cost <= fury_ + kFuryEpsilon &&
         (!buff.frees_fury || FreeFuryPays(params, buff));
}

bool CombatSim::FreeFuryPays(const CombatParams& params,
                             const BuffOption& free) const {
  double due = 0.0;
  for (std::size_t i = 0; i < buffs_.size(); ++i) {
    if (!params.buffs[i].frees_fury && buffs_[i].left <= 0.0 &&
        buffs_[i].cooldown_left <= 0.0) {
      due += params.buffs[i].fury_cost;
    }
  }
  return due >= free.fury_cost || FuryIsWanted(params);
}

double CombatSim::HeldFury(const CombatParams& params, int index) const {
  if (FuryIsFree(params)) {
    return 0.0;
  }
  double held = 0.0;
  for (std::size_t i = 0; i < buffs_.size(); ++i) {
    const BuffOption& buff = params.buffs[i];
    const int layer = buff.laid_by_attack;
    if (layer >= 0 && layer == index) {
      continue;
    }
    const double cost =
        layer >= 0 ? Attacks(params)[layer].fury_cost : buff.fury_cost;
    // One the gauge can never pay for would hold it forever.
    if (cost <= held || cost > params.max_fury) {
      continue;
    }
    const double ready = layer >= 0 ? attack_clocks_[layer].cooldown_left
                                    : buffs_[i].cooldown_left;
    if (std::max(buffs_[i].left, ready) > params.fury_hold_seconds ||
        (buff.frees_fury && !FreeFuryPays(params, buff))) {
      continue;
    }
    held = cost;
  }
  return held;
}

void CombatSim::RaiseBuff(const CombatParams& params, int i) {
  const BuffOption& buff = params.buffs[i];
  BuffClock& clock = buffs_[i];
  if (!FuryIsFree(params)) {
    fury_ = std::max(0.0, fury_ - buff.fury_cost);
  }
  // Chosen once and never revisited: a sword planted for two minutes stays
  // planted however the fight goes.
  clock.stance = StanceToRaise(params, buff);
  clock.left = clock.stance < 0 ? BuffWindowSeconds(buff)
                                : buff.stances[clock.stance].duration_seconds;
  clock.cooldown_left = buff.cooldown_seconds;
  clock.charge_left = buff.charge_lines;
  clock.triggers_left = buff.final_attack_triggers;
  clock.blocks_left = buff.shield_hits;
  clock.guard = {};
  clock.duty_phase = 0.0;
  FillMagazine(params, buff);
  // Raising it costs its cast time, taken from the attack being charged: a
  // buff is cast instead of attacking, not alongside it. The charge bar
  // draws the cast over the resulting debt.
  if (!measuring_ && buff.cast_seconds > 0.0) {
    owed_casts_.push_back({buff.name, buff.cast_seconds, buff.cast_seconds});
  }
  attack_phase_ -= buff.cast_seconds;
  player_hp_ = std::min(static_cast<double>(params.max_player_hp),
                        player_hp_ + buff.heal_fraction * params.max_player_hp);
}

void CombatSim::RunGuard(const CombatParams& params, int i, double dt) {
  const GuardOption& option = params.buffs[i].guard;
  BuffClock::Guard& guard = buffs_[i].guard;
  guard.left = std::max(0.0, guard.left - dt);
  if (option.hits <= 0) {
    return;
  }
  if (guard.next <= 0.0) {
    guard.next += option.interval_seconds;
    guard.damage_taken_pct = option.damage_taken_pct;
    guard.hits = option.hits;
    guard.left = option.seconds;
  }
  guard.next -= dt;
}

bool CombatSim::Guarded(int i) const {
  return BuffOn(i) && buffs_[i].guard.hits > 0 && buffs_[i].guard.left > 0.0;
}

void CombatSim::RunBuffs(const CombatParams& params, double dt) {
  int count = static_cast<int>(params.buffs.size());
  // Start each buff at its full charge requirement, or a hit-charged buff would
  // go up before any hits landed.
  if (static_cast<int>(buffs_.size()) != count) {
    buffs_.resize(count);
    for (int i = 0; i < count; ++i) {
      buffs_[i].charge_left = params.buffs[i].charge_lines;
    }
  }
  // Runs before building the mask, so a stack that ended last step doesn't
  // leave a gap in its group: active windows are always first, which keeps it
  // to one damage table per count rather than one per arrangement.
  CompactRolledWindows(params);
  // Asked only when a buff is about to go up, since it walks the attacks, and
  // under last step's levers: the ones being built here are partial.
  std::optional<bool> finishing;
  const int last_levers = lever_mask_;
  // Under last step's levers too, for the same reason.
  auto fury_allows = [&](int i) {
    const int building = lever_mask_;
    lever_mask_ = last_levers;
    const bool allows = FuryAllows(params, i);
    lever_mask_ = building;
    return allows;
  };
  // One that makes Fury free goes up before the others, so they cost nothing.
  auto free_fury_first = [&](int i) {
    if (params.buffs[i].fury_cost <= 0.0 || params.buffs[i].frees_fury) {
      return false;
    }
    for (int j = 0; j < count; ++j) {
      if (params.buffs[j].frees_fury && buffs_[j].left <= dt &&
          buffs_[j].cooldown_left <= dt && fury_allows(j)) {
        return true;
      }
    }
    return false;
  };
  auto phase_ending = [&]() {
    if (!finishing.has_value()) {
      const int building = lever_mask_;
      lever_mask_ = last_levers;
      finishing = Finisher(params) >= 0;
      lever_mask_ = building;
    }
    return *finishing;
  };
  buff_mask_ = 0;
  lever_mask_ = 0;
  for (int i = 0; i < count; ++i) {
    const BuffOption& buff = params.buffs[i];
    BuffClock& clock = buffs_[i];
    clock.left = std::max(0.0, clock.left - dt);
    clock.cooldown_left = std::max(0.0, clock.cooldown_left - dt);
    clock.duty_phase += dt;
    // Raised as soon as it's ready, but only with something to fight: a buff
    // used on an empty map is missing when the mobs arrive. Never recast while
    // active. A buff applied by its own attack waits for that attack; see
    // LayBuffs. One worth more once a guard opens waits; see BuffGuardWait.
    //
    // Ready means either its cooldown is done or enough hits have landed.
    bool ready = buff.charge_lines > 0 ? clock.charge_left <= 0.0
                                       : clock.cooldown_left <= 0.0;
    if (buff.laid_by_attack < 0 && buff.raise_chance <= 0.0 &&
        clock.left <= 0.0 && ready && !queue_.empty() &&
        ShieldWanted(params, buff) && !phase_ending() &&
        BuffGuardWait(params, i) <= 0.0) {
      if (fury_allows(i) && !free_fury_first(i)) {
        RaiseBuff(params, i);
        clock.waited = 0.0;
      } else {
        clock.waited += dt;
        clock.longest_wait = std::max(clock.longest_wait, clock.waited);
      }
    }
    if (clock.left > 0.0) {
      RunGuard(params, i, dt);
      buff_mask_ |= 1 << i;
      if (Granting(buff, clock.duty_phase) &&
          (buff.final_attack_triggers <= 0 || clock.triggers_left > 0)) {
        lever_mask_ |= 1 << i;
      }
      continue;
    }
    // Ended, so any charges it provided go with it.
    if (buff.magazine_attack >= 0) {
      attack_clocks_[buff.magazine_attack].charges_left = 0;
    }
  }
}

int CombatSim::StanceToRaise(const CombatParams& params,
                             const BuffOption& buff) const {
  if (buff.stances.empty()) {
    return -1;
  }
  double left = SecondsLeft(params);
  // Deliberately uses the unbuffed table: comparing two forms of one skill,
  // every shared multiplier cancels. A buffed table would also mean reading a
  // mask that is still being built, since this runs inside that loop.
  int best = 0;
  double best_damage = -1.0;
  for (int i = 0; i < static_cast<int>(buff.stances.size()); ++i) {
    const StanceOption& form = buff.stances[i];
    const AttackOption& pulse = params.auto_attacks[form.pulse_attack];
    // Damage the form deals before the fight ends: its rate over whichever runs
    // out first, its duration or the encounter. A short, intense form wins any
    // fight that ends before a long, weak one has finished paying out.
    double seconds = std::min(form.duration_seconds, left);
    double damage = pulse.damage_per_hit[0] * pulse.strikes_per_pulse /
                    form.pulse_interval_seconds * seconds;
    if (damage > best_damage) {
      best_damage = damage;
      best = i;
    }
  }
  return best;
}

bool CombatSim::LayBuffs(const CombatParams& params, int swung, bool on_cast) {
  bool laid = false;
  for (int i = 0; i < static_cast<int>(buffs_.size()); ++i) {
    const BuffOption& buff = params.buffs[i];
    if (buff.laid_by_attack != swung || buff.raised_on_cast != on_cast) {
      continue;
    }
    // Trickblade's invulnerability comes only from the heavier form.
    if (buff.needs_wound_form && !WoundFull(Attacks(params)[swung])) {
      continue;
    }
    // Refreshed rather than stacked: a second puncture leaves one wound.
    buffs_[i].left = BuffWindowSeconds(buff);
    buffs_[i].cooldown_left = buff.cooldown_seconds;
    buffs_[i].triggers_left = buff.final_attack_triggers;
    FillMagazine(params, buff);
    // The mask is built before any attacks, so a buff raised mid-attack must
    // update it here or the strike won't include it.
    buffs_[i].duty_phase = 0.0;
    buff_mask_ |= 1 << i;
    lever_mask_ |= 1 << i;
    laid = true;
  }
  return laid;
}

void CombatSim::RaiseRolledBuffs(const CombatParams& params, bool afflicted) {
  int count = static_cast<int>(params.buffs.size());
  for (int first = 0; first < count;) {
    const BuffOption& buff = params.buffs[first];
    if (buff.raise_chance <= 0.0) {
      ++first;
      continue;
    }
    // A buff's windows are adjacent, and a stacking buff's are identical. One
    // attack raises at most one of them, so iterate over groups rather than
    // windows.
    int end = first + 1;
    while (end < count && params.buffs[end].name == buff.name) {
      ++end;
    }
    if (!buff.needs_afflicted_target || afflicted) {
      RaiseOneWindow(params, first, end);
    }
    first = end;
  }
}

void CombatSim::RaiseOneWindow(const CombatParams& params, int first, int end) {
  const BuffOption& buff = params.buffs[first];
  int free_slot = -1;
  for (int i = first; i < end && free_slot < 0; ++i) {
    if (buffs_[i].left <= 0.0 && buffs_[i].cooldown_left <= 0.0) {
      free_slot = i;
    }
  }
  // Nothing is gained when all stacks are active: each lasts its own full time
  // rather than the newest replacing the oldest.
  if (free_slot < 0 || Chance(buff.raise_chance) <= 0.0) {
    return;
  }
  buffs_[free_slot].left = BuffWindowSeconds(buff);
  buffs_[free_slot].cooldown_left = buff.cooldown_seconds;
  buffs_[free_slot].triggers_left = buff.final_attack_triggers;
  CompactRolledWindows(params);
  // The mask is built before any attacks, so a buff raised mid-attack must
  // update it here, as LayBuffs does.
  for (int i = first; i < end; ++i) {
    if (buffs_[i].left > 0.0) {
      buff_mask_ |= 1 << i;
      lever_mask_ |= 1 << i;
    }
  }
}

void CombatSim::CompactRolledWindows(const CombatParams& params) {
  int count = static_cast<int>(params.buffs.size());
  for (int first = 0; first < count;) {
    // Only for buffs gained by chance in stacks: a staged buff's windows are
    // deliberately staggered, and sorting would lose that.
    if (params.buffs[first].raise_chance <= 0.0) {
      ++first;
      continue;
    }
    int end = first + 1;
    while (end < count && params.buffs[end].name == params.buffs[first].name) {
      ++end;
    }
    if (end - first > 1) {
      std::sort(buffs_.begin() + first, buffs_.begin() + end,
                [](const BuffClock& a, const BuffClock& b) {
                  return a.left > b.left;
                });
    }
    first = end;
  }
}

// Chosen ahead of the best attack, deliberately without comparing: a lapsed
// wound boosts every attack while it lasts, and costs one attack in a hundred.
// A buff worth less than the attack it replaces would be overused here; add a
// rate check when the first skill needs one.
int CombatSim::BuffToLay(const CombatParams& params) const {
  if (queue_.empty()) {
    return -1;
  }
  for (int i = 0; i < static_cast<int>(params.buffs.size()); ++i) {
    const BuffOption& buff = params.buffs[i];
    if (buff.laid_by_attack < 0 || buffs_[i].left > 0.0) {
      continue;
    }
    // Never pursued directly: it comes with an attack the fight makes for
    // damage anyway, and pursuing it would waste Trickblade on 1.8 seconds of
    // shelter.
    if (buff.needs_wound_form) {
      continue;
    }
    // On cooldown, so it can't be applied this time.
    if (attack_clocks_[buff.laid_by_attack].cooldown_left > 0.0) {
      continue;
    }
    // Attacks are already holding back for it; see HeldFury.
    const AttackOption& layer = Attacks(params)[buff.laid_by_attack];
    if (layer.fury_cost > 0.0 && FuryUses(layer) < 1) {
      continue;
    }
    // An Origin lays its buff; laying it must not jump the guard's hold.
    if (GuardHolds(params, buff.laid_by_attack)) {
      continue;
    }
    return buff.laid_by_attack;
  }
  return -1;
}

void CombatSim::CreditBuffs(const CombatParams& params, double weight,
                            int lines) {
  for (int i = 0; i < static_cast<int>(buffs_.size()); ++i) {
    BuffClock& clock = buffs_[i];
    // A hit-charged buff only charges while it's down, as in GMS, so its uptime
    // is limited however fast the character attacks.
    if (params.buffs[i].charge_lines > 0) {
      if (clock.left <= 0.0) {
        clock.charge_left = std::max(0.0, clock.charge_left - lines);
      }
      continue;
    }
    clock.cooldown_left =
        std::max(0.0, clock.cooldown_left -
                          params.buffs[i].cooldown_reduction_seconds * weight);
  }
}

namespace {

bool CarriesFinalAttack(const AttackOption& attack, const std::string& credit) {
  for (const std::vector<FinalAttackRoll>* rolls :
       {&attack.final_attack_rolls, &attack.per_swing_final_attack_rolls}) {
    for (const FinalAttackRoll& roll : *rolls) {
      if (roll.credit == credit) {
        return true;
      }
    }
  }
  return false;
}

}  // namespace

void CombatSim::SpendTriggers(const CombatParams& params,
                              const AttackOption& landed) {
  for (int i = 0; i < static_cast<int>(buffs_.size()); ++i) {
    const BuffOption& buff = params.buffs[i];
    if (buff.final_attack_triggers <= 0 || (lever_mask_ & (1 << i)) == 0 ||
        !CarriesFinalAttack(landed, buff.name)) {
      continue;
    }
    // Cleared here rather than at the next tick, so the press after the last
    // paid one already lands without it.
    if (--buffs_[i].triggers_left <= 0) {
      lever_mask_ &= ~(1 << i);
    }
  }
}

double CombatSim::SecondsToNextEvent(const CombatParams& params) const {
  double soonest = std::numeric_limits<double>::infinity();
  if (aimed_ >= 0) {
    soonest = swing_seconds_ - attack_phase_;
  }
  for (std::size_t i = 0; i < buffs_.size(); ++i) {
    const BuffOption& buff = params.buffs[i];
    const BuffClock& clock = buffs_[i];
    if (clock.left > 0.0) {
      soonest =
          std::min({soonest, clock.left, NextDutyEdge(buff, clock.duty_phase)});
      continue;
    }
    // Buffs waiting on an attack, lines or a roll change at attack boundaries.
    // A ready buff that didn't go up is waiting on something else, so it
    // doesn't limit the step; otherwise the step would shrink to nothing.
    if (buff.laid_by_attack < 0 && buff.charge_lines <= 0 &&
        buff.raise_chance <= 0.0 && clock.cooldown_left > 0.0) {
      soonest = std::min(soonest, clock.cooldown_left);
    }
  }
  return soonest;
}

}  // namespace ms
