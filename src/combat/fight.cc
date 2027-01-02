#include "src/combat/fight.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <map>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include "src/combat/constants.h"
#include "src/combat/encounter.h"
#include "src/protos/mob.pb.h"

namespace ms {

namespace {

// Tolerance for the attack counter, since a weight of 1/7 isn't exact in
// floating point.
constexpr double kCountEpsilon = 1e-9;

}  // namespace

CombatSim::QueuedMob CombatSim::Arrival(const CombatParams& params, int type) {
  QueuedMob arrival;
  arrival.type = type;
  arrival.hp = params.types[type].mob->max_hp();
  arrival.max_hp = arrival.hp;
  arrival.boss = params.types[type].mob->boss();
  arrival.pool = params.types[type].hp_pool;
  arrival.id = next_mob_id_++;
  if (arrival.hp <= 0.0) {
    needs_reap_ = true;
  }
  return arrival;
}

void CombatSim::TopUp(const CombatParams& params) {
  std::vector<int> standing(params.types.size(), 0);
  // A parked mob is still standing, out of reach, and mustn't be replaced.
  for (const std::vector<QueuedMob>* mobs : {&queue_, &parked_}) {
    for (const QueuedMob& mob : *mobs) {
      ++standing[mob.type];
    }
  }
  int first_new = static_cast<int>(queue_.size());
  for (int i = 0; i < static_cast<int>(params.types.size()); ++i) {
    for (int k = standing[i]; k < params.types[i].simultaneous; ++k) {
      queue_.push_back(Arrival(params, i));
    }
  }
  // Shuffle only the new mobs: moving a damaged mob out of the front would undo
  // the damage done to it.
  std::shuffle(queue_.begin() + first_new, queue_.end(), rng_);
}

void CombatSim::AimAtHealthiest(const CombatParams& params) {
  if (!params.focus_healthiest || queue_.size() < 2) {
    return;
  }
  // Stable sort, so parts with equal HP keep their spawn order and a fight
  // plays out the same way every time.
  std::stable_sort(
      queue_.begin(), queue_.end(),
      [](const QueuedMob& a, const QueuedMob& b) { return a.hp > b.hp; });
}

void CombatSim::LandPerSwingFinalAttacks(const AttackOption& attack, int hit) {
  if (hit <= 0) {
    return;
  }
  for (const FinalAttackRoll& roll : attack.per_swing_final_attack_rolls) {
    // A chance above 1 means that many guaranteed landings plus a roll for the
    // remainder.
    int certain = static_cast<int>(roll.chance);
    for (int i = 0; i < roll.count; ++i) {
      double hits = certain + Chance(roll.chance - certain);
      if (hits <= 0.0) {
        continue;
      }
      LandFinalAttackHits(attack, roll.damage, roll.rolls, roll.credit,
                          roll.max_enemies, hits);
      if (roll.extra_every <= 0) {
        continue;
      }
      int& landed = final_attack_landings_[roll.credit];
      landed += static_cast<int>(hits);
      while (landed >= roll.extra_every) {
        landed -= roll.extra_every;
        LandFinalAttackHits(attack, roll.extra_damage, roll.extra_rolls,
                            roll.extra_credit, roll.extra_max_enemies, 1.0);
      }
    }
  }
}

void CombatSim::LandFinalAttackHits(const AttackOption& attack,
                                    const std::vector<double>& damage,
                                    const SwingRolls& rolls,
                                    const std::string& credit, int reach,
                                    double hits) {
  const int targets = ReachTargets(reach);
  for (int j = 0; j < targets; ++j) {
    int type = queue_[j].type;
    double freeze = StateBoost(attack, queue_[j]);
    Landing filed = LandingAt(j, freeze);
    filed.credit = ledger_.Credit(credit);
    Hurt(queue_[j], damage[type] * hits * Roll(rolls) * freeze);
    ledger_.RecordRolls(filed, damage[type] * hits * filed.scale);
  }
}

int CombatSim::WideHitTargets(const AttackOption& attack, int hit) const {
  if (hit <= 0 || attack.wide_hit_damage.empty()) {
    return 0;
  }
  return ReachTargets(attack.wide_hit_enemies);
}

// Only increased for DoT Punisher, which summons an orb per burn stack already
// active. Read before any of this cast lands (ApplyDots runs at the end of
// Strike), so the orbs don't count themselves.
int CombatSim::ScatterHits(const AttackOption& attack) const {
  if (attack.scatter_hits <= 0 || attack.scatter_hits_per_dot <= 0.0) {
    return attack.scatter_hits;
  }
  int widened =
      attack.scatter_hits +
      static_cast<int>(attack.scatter_hits_per_dot * BurnStacksAlight());
  return std::min(widened, attack.scatter_max_hits);
}

int CombatSim::Reached(const AttackOption& attack) const {
  int hit = ReachTargets(attack.max_enemies);
  int hits = ScatterHits(attack);
  if (hits > 0) {
    hit = std::min(hit, hits);
  }
  return hit;
}

int CombatSim::ExtraLines(const AttackOption& attack) const {
  if (attack.extra_line == nullptr) {
    return 0;
  }
  return std::min(attack.max_extra_lines, attack.lines_per_extra_enemy *
                                              std::max(0, swing_enemies_ - 1));
}

// Hits spread out before doubling up: against eleven enemies each takes one
// flame; against a lone boss all eleven land, each repeat reduced by the -55%.
// Leftover hits go to the healthiest, our reading of GMS's rule. Hits past
// scatter_max_hits_per_enemy are lost, not redistributed.
std::vector<double> CombatSim::ScatterShares(const AttackOption& attack,
                                             int hit) const {
  int hits = ScatterHits(attack);
  if (hits <= 0 || hit <= 0) {
    return {};
  }
  std::vector<int> healthiest(hit);
  for (int j = 0; j < hit; ++j) {
    healthiest[j] = j;
  }
  std::sort(healthiest.begin(), healthiest.end(),
            [this](int a, int b) { return queue_[a].hp > queue_[b].hp; });
  std::vector<double> shares(hit, 0.0);
  int each = hits / hit;
  int spare = hits % hit;
  for (int rank = 0; rank < hit; ++rank) {
    int strikes = each + (rank < spare ? 1 : 0);
    if (attack.scatter_max_hits_per_enemy > 0) {
      strikes = std::min(strikes, attack.scatter_max_hits_per_enemy);
    }
    shares[healthiest[rank]] = 1.0 + (strikes - 1) * attack.scatter_repeat_kept;
  }
  return shares;
}

std::vector<int> CombatSim::PierceOrder(const AttackOption& attack, int hit) {
  if (attack.pierce_gain_pct <= 0.0 || hit <= 1) {
    return {};
  }
  std::vector<int> order(hit);
  for (int j = 0; j < hit; ++j) {
    order[j] = j;
  }
  std::shuffle(order.begin(), order.end(), rng_);
  return order;
}

std::vector<int> CombatSim::LeadTargets(const AttackOption& attack,
                                        int hit) const {
  if (attack.lead_damage.empty()) {
    return {};
  }
  std::vector<int> reached(hit);
  for (int j = 0; j < hit; ++j) {
    reached[j] = j;
  }
  int want = std::min(attack.lead_enemies, hit);
  std::partial_sort(
      reached.begin(), reached.begin() + want, reached.end(),
      [this](int a, int b) { return queue_[a].hp > queue_[b].hp; });
  reached.resize(want);
  return reached;
}

void CombatSim::Release(int uses, bool at_once) {
  released_ += uses;
  release_at_once_ = release_at_once_ || at_once;
}

void CombatSim::RunCooldowns(const CombatParams& params, double dt) {
  // Runs even on an empty map, unlike an auto-firing skill's timer: a player
  // waiting for a respawn does have their cooldown back when the mobs appear.
  const std::vector<AttackOption>& options = Attacks(params);
  for (std::size_t i = 0; i < attack_clocks_.size(); ++i) {
    AttackClock& clock = attack_clocks_[i];
    clock.cooldown_left = std::max(0.0, clock.cooldown_left - dt);
    clock.side_cooldown_left = std::max(0.0, clock.side_cooldown_left - dt);
    clock.empowered_ready_in = std::max(0.0, clock.empowered_ready_in - dt);
    // Charges fill on an empty map too, for the same reason.
    const ChannelHold& hold = options[i].channel;
    if (hold.charge_seconds > 0.0) {
      clock.hold_charges =
          std::min(static_cast<double>(hold.max_charges),
                   clock.hold_charges + dt / hold.charge_seconds);
    }
    // The timer pauses at max charges, so charges from raising the buff are
    // never topped up, and self-recharging resumes as soon as those are spent.
    const AttackOption& option = options[i];
    if (option.recharge_seconds <= 0.0 ||
        clock.charges_left >= option.recharge_max) {
      clock.load_phase = 0.0;
      continue;
    }
    clock.load_phase += dt;
    while (clock.load_phase >= option.recharge_seconds &&
           clock.charges_left < option.recharge_max) {
      clock.load_phase -= option.recharge_seconds;
      ++clock.charges_left;
    }
  }
}

double CombatSim::Strike(const AttackOption& attack, DamageSource source,
                         int pulses) {
  if (attack.lone_target != nullptr && Reached(attack) == 1) {
    return Strike(*attack.lone_target, source, pulses);
  }
  striking_ = source;
  // One strike hits the front mobs at once, each taking its own type's damage;
  // overkill is wasted.
  int hit = Reached(attack);
  // Picked before anything lands, so the opening hit targets by HP before this
  // attack rather than after the spread.
  std::vector<int> lead;
  if (!attack.lead_damage.empty()) {
    lead = LeadTargets(attack, hit);
  }
  // A piercing attack needs an order, and nothing here has a position, so each
  // attack picks one at random.
  std::vector<int> order;
  if (attack.pierce_gain_pct > 0.0 && hit > 1) {
    order = PierceOrder(attack, hit);
  }
  // Also picked up front: which monsters get the extra flames depends on their
  // HP before the attack.
  std::vector<double> shares;
  if (attack.scatter_hits > 0 && hit > 0) {
    shares = ScatterShares(attack, hit);
  }
  int held = attack.channel.pulses > 0 ? pulses : 0;
  // Before anything lands, so every part of this attack that hits one monster
  // shares one event, which the player sees as one landing.
  ledger_.OpenLandings(queue_.size(), hit, source, attack.credit,
                       std::max(1, held));
  // Computed once for the whole strike: the crowd size belongs to the attack
  // that called the rain, not to each arrow.
  int extra = ExtraLines(attack);
  for (int step = 0; step < hit; ++step) {
    int j = order.empty() ? step : order[step];
    double gain =
        order.empty() ? 1.0 : std::pow(1.0 + attack.pierce_gain_pct, step);
    // The main strike is the first to reach the monster, so it gets the mark
    // bonus; later parts find the mark gone.
    double freeze =
        StateBoost(attack, queue_[j]) * SpendMark(attack, queue_[j]);
    double share = shares.empty() ? 1.0 : shares[j];
    double damage =
        held > 0 ? ChannelDamage(attack, queue_[j].type, held,
                                 LandingAt(j, freeze)) *
                       share
                 : DamageToMob(attack, j, LandingAt(j, gain * freeze * share)) *
                       gain * share;
    // Each rolls separately: the same arrow landing more times, not one
    // stronger arrow.
    for (int line = 0; line < extra; ++line) {
      damage += RolledDamage(*attack.extra_line, queue_[j].type,
                             LandingAt(j, gain * freeze * share)) *
                gain * share;
    }
    Hurt(queue_[j], damage * freeze);
  }
  double recovered = 0.0;
  if (strike_riders_) {
    StrikeRiders(attack, hit, lead);
    recovered = RollProcs(attack, hit);
    ApplyStates(attack, hit);
  }
  Reap();
  return recovered;
}

void CombatSim::StrikeRiders(const AttackOption& attack, int hit,
                             const std::vector<int>& lead) {
  for (int j : lead) {
    double freeze = StateBoost(attack, queue_[j]);
    double damage =
        attack.lead_damage[queue_[j].type] * Roll(attack.lead_rolls);
    ledger_.RecordRolls(LandingAt(j, freeze),
                        attack.lead_damage[queue_[j].type] * freeze);
    Hurt(queue_[j], damage * freeze);
  }
  // Rolled against every enemy the attack hit.
  riding_ = Rider::kFinalAttack;
  if (!attack.final_attack_damage.empty()) {
    for (int j = 0; j < hit; ++j) {
      double freeze = StateBoost(attack, queue_[j]);
      Hurt(queue_[j], RolledFinalAttack(attack.final_attack_rolls,
                                        attack.final_attack_damage,
                                        queue_[j].type, LandingAt(j, freeze)) *
                          freeze);
    }
  }
  LandPerSwingFinalAttacks(attack, hit);
  riding_ = Rider::kItself;
  // Jupiter Thunder's current arcs to two enemies while the orb hits one. Only
  // if the attack landed: the current arcs off a shock.
  if (!attack.wide_hit_damage.empty()) {
    const int wide = WideHitTargets(attack, hit);
    for (int j = 0; j < wide; ++j) {
      double freeze = StateBoost(attack, queue_[j]);
      Hurt(queue_[j],
           RolledGroups(attack.wide_hit_groups, attack.wide_hit_damage,
                        queue_[j].type, LandingAt(j, freeze)) *
               freeze);
    }
  }
}

void CombatSim::ApplyStates(const AttackOption& attack, int hit) {
  ApplyDots(attack, hit);
  ApplyFreeze(attack, hit);
  ApplyStun(attack, hit);
  ApplySlow(attack, hit);
  ApplyMark(attack, hit);
  ApplyWound(attack, hit);
  ApplyScar(attack, hit);
}

// Rolled once per attack, as GMS does: an extra helping of the attack's damage
// on one enemy, not a separate hit, rolling its own crit and mastery. It hits
// the front of the queue.
double CombatSim::RollProcs(const AttackOption& attack, int hit) {
  double recovered = 0.0;
  if (hit <= 0) {
    return recovered;
  }
  double boost = StateBoost(attack, queue_[0]);
  for (const ProcRoll& proc : attack.procs) {
    double fired = Chance(proc.chance);
    if (fired <= 0.0) {
      continue;
    }
    Hurt(queue_[0], RolledDamage(attack, queue_[0].type,
                                 LandingAt(0, proc.damage_pct * boost)) *
                        proc.damage_pct * boost * fired);
    recovered += proc.hp_recover_pct * fired;
  }
  return recovered;
}

double CombatSim::ChannelDamage(const AttackOption& attack, int type,
                                int pulses, const Landing& landing) {
  double total = 0.0;
  const ChannelHold& hold = attack.channel;
  bool grows = !hold.grown.damage.empty();
  for (int i = 0; i < pulses; ++i) {
    bool grown = grows && i >= hold.small_pulses;
    double pulse = grown ? hold.grown.damage[type] : PulseDamage(attack, type);
    const SwingRolls& rolls =
        grown ? hold.grown.rolls : attack.groups.front().rolls;
    total += pulse * Roll(rolls);
    // Each pulse is its own cast: the hold landing again.
    Landing pulse_landing = landing;
    pulse_landing.cast += i;
    ledger_.RecordRolls(pulse_landing, pulse * landing.scale);
  }
  // Every group after the first is the finishing strike, landed once however
  // long the hold lasted.
  for (std::size_t i = 1; i < attack.groups.size(); ++i) {
    const HitGroup& group = attack.groups[i];
    total += group.damage[type] * Roll(group.rolls);
    ledger_.RecordRolls(landing, group.damage[type] * landing.scale);
  }
  return total;
}

void CombatSim::Hurt(QueuedMob& mob, double damage) {
  damage *= mob.damage_taken;
  // Measured monsters never die: measurement wants the damage rate, and an
  // empty map would measure the respawn timer instead.
  if (!measuring_ || mobs_die_) {
    const double soaked = std::min(mob.shield, damage);
    mob.shield -= soaked;
    double floor = std::min(mob.hp, mob.hp_floor);
    mob.hp -= damage - soaked;
    if (mob.hp_floor > 0.0) {
      mob.hp = std::max(mob.hp, floor);
    }
    if (mob.hp <= 0.0) {
      needs_reap_ = true;
    }
    ShareHp(mob);
  }
  view_.damage_this_step += damage;
  damage_dealt_ += damage;
  // A burn outlives the attack that lit it: a skill reset can shorten the list
  // while it ticks.
  if (attributing_ >= 0 && attributing_ < static_cast<int>(by_attack_.size())) {
    AttackTally& tally = by_attack_[attributing_];
    tally.damage += damage;
    // Part of the attack's total, not separate from it: the reader wants the
    // attack's total broken down.
    if (riding_ == Rider::kFinalAttack) {
      tally.final_attack_damage += damage;
    } else if (riding_ == Rider::kBurn) {
      tally.burn_damage += damage;
    }
  } else {
    own_clock_damage_ += damage;
    own_clock_by_source_[striking_] += damage;
  }
}

void CombatSim::ShareHp(const QueuedMob& mob) {
  if (mob.pool < 0) {
    return;
  }
  for (std::vector<QueuedMob>* mobs : {&queue_, &parked_}) {
    for (QueuedMob& other : *mobs) {
      if (other.pool == mob.pool && other.id != mob.id) {
        other.hp = mob.hp;
        other.shield = mob.shield;
      }
    }
  }
}

void CombatSim::ClampRoster(const CombatParams& params,
                            const std::map<int, double>& hp_by_id,
                            const std::map<int, double>& shield_by_id) {
  for (std::vector<QueuedMob>* mobs : {&queue_, &parked_}) {
    for (QueuedMob& mob : *mobs) {
      const double max_hp = params.types[mob.type].mob->max_hp();
      std::map<int, double>::const_iterator said = hp_by_id.find(mob.id);
      if (said != hp_by_id.end()) {
        mob.hp = std::min(mob.hp, said->second * max_hp);
      }
      said = shield_by_id.find(mob.id);
      if (said != shield_by_id.end()) {
        mob.shield = std::min(mob.shield, said->second * max_hp);
      }
    }
  }
  needs_reap_ = true;
  Reap();
  // Callers read a copy of the mob list made at the end of each step, and this
  // didn't go through a step.
  PublishRoster(params);
}

void CombatSim::Reap() {
  if (!needs_reap_) {
    return;
  }
  needs_reap_ = false;
  auto reaped = [this](const QueuedMob& mob) {
    if (mob.hp > 0.0) {
      return false;
    }
    ++view_.kills_this_step[mob.type];
    return true;
  };
  queue_.erase(std::remove_if(queue_.begin(), queue_.end(), reaped),
               queue_.end());
  if (!parked_.empty()) {
    parked_.erase(std::remove_if(parked_.begin(), parked_.end(), reaped),
                  parked_.end());
  }
}

void CombatSim::SetMobRules(const CombatParams& params,
                            const std::map<int, MobRule>& by_id) {
  ruled_ = ruled_ || !by_id.empty();
  if (!parked_.empty()) {
    has_dots_ = true;
    has_freeze_ = true;
    has_stun_ = true;
    has_mark_ = true;
    has_scar_ = true;
  }
  std::vector<QueuedMob> reached;
  std::vector<QueuedMob> parked;
  // The queue first, so mobs already in reach keep their order and a mob
  // coming back into reach joins behind them.
  for (std::vector<QueuedMob>* mobs : {&queue_, &parked_}) {
    for (QueuedMob& mob : *mobs) {
      std::map<int, MobRule>::const_iterator it = by_id.find(mob.id);
      const MobRule rule = it == by_id.end() ? MobRule() : it->second;
      mob.damage_taken = rule.damage_taken;
      mob.hp_floor = rule.hp_floor * mob.max_hp;
      mob.guard = rule.guard;
      (rule.reachable ? reached : parked).push_back(std::move(mob));
    }
  }
  queue_ = std::move(reached);
  parked_ = std::move(parked);
  // Callers draw from the roster, and this didn't go through a step.
  PublishRoster(params);
}

bool CombatSim::AddShield(const CombatParams& params, int id, double fraction) {
  for (std::vector<QueuedMob>* mobs : {&queue_, &parked_}) {
    for (QueuedMob& mob : *mobs) {
      if (mob.id == id) {
        mob.shield += fraction * mob.max_hp;
        PublishRoster(params);
        return true;
      }
    }
  }
  return false;
}

void CombatSim::HealShield(const CombatParams& params, int id, bool heal) {
  for (std::vector<QueuedMob>* mobs : {&queue_, &parked_}) {
    for (QueuedMob& mob : *mobs) {
      if (mob.id == id && mob.shield > 0.0) {
        if (heal) {
          mob.hp = std::min(mob.max_hp, mob.hp + mob.shield);
        }
        mob.shield = 0.0;
        PublishRoster(params);
        return;
      }
    }
  }
}

void CombatSim::Revive(const CombatParams& params, int id, int type,
                       double hp_fraction) {
  if (type < 0 || type >= static_cast<int>(params.types.size()) ||
      hp_fraction <= 0.0) {
    return;
  }
  for (const std::vector<QueuedMob>* mobs : {&queue_, &parked_}) {
    for (const QueuedMob& mob : *mobs) {
      if (mob.id == id) {
        return;
      }
    }
  }
  QueuedMob back = Arrival(params, type);
  --next_mob_id_;  // it keeps its own ID, so no new one is spent
  back.id = id;
  back.hp = hp_fraction * back.max_hp;
  queue_.push_back(std::move(back));
  PublishRoster(params);
}

void CombatSim::PutWastedLast() {
  std::stable_partition(queue_.begin(), queue_.end(), [](const QueuedMob& m) {
    return m.damage_taken > 0.0 && (m.hp > m.hp_floor || m.shield > 0.0);
  });
}

void CombatSim::RunRegen(const CombatParams& params, double dt) {
  regen_phase_.resize(params.regen_pulses.size(), 0.0);
  for (int i = 0; i < static_cast<int>(params.regen_pulses.size()); ++i) {
    const RegenPulse& pulse = params.regen_pulses[i];
    regen_phase_[i] += dt;
    // A step longer than the interval gets every pulse it covered.
    while (regen_phase_[i] >= pulse.interval_seconds) {
      regen_phase_[i] -= pulse.interval_seconds;
      player_hp_ =
          std::min(static_cast<double>(params.max_player_hp),
                   player_hp_ + pulse.hp + pulse.pct * params.max_player_hp);
    }
  }
  leech_wait_ = std::max(0.0, leech_wait_ - dt);
  if (params.fury_regen > 0.0 && params.fury_regen_seconds > 0.0) {
    fury_regen_phase_ += dt;
    while (fury_regen_phase_ >= params.fury_regen_seconds) {
      fury_regen_phase_ -= params.fury_regen_seconds;
      GainFury(params, params.fury_regen);
    }
  }
}

void CombatSim::RunEmergencyHeal(const CombatParams& params, double dt) {
  const EmergencyHeal& heal = params.emergency_heal;
  if (heal.pct <= 0.0) {
    return;
  }
  emergency_cooldown_left_ = std::max(0.0, emergency_cooldown_left_ - dt);
  // Triggered by the hit that drops HP under the threshold, never by a killing
  // hit: that's what revives are for.
  if (emergency_left_ <= 0.0 && emergency_cooldown_left_ <= 0.0 &&
      player_hp_ > 0.0 && player_hp_ < heal.threshold * params.max_player_hp) {
    emergency_left_ = heal.seconds;
    emergency_cooldown_left_ = heal.cooldown_seconds;
  }
  if (emergency_left_ <= 0.0) {
    return;
  }
  double poured = std::min(dt, emergency_left_);
  emergency_left_ -= poured;
  player_hp_ = std::min(static_cast<double>(params.max_player_hp),
                        player_hp_ + poured * heal.pct * params.max_player_hp);
}

double CombatSim::Roll(const SwingRolls& rolls) {
  return measuring_ ? 1.0 : RollFactor(rolls, rng_, ledger_.LineSink());
}

double CombatSim::Chance(double chance) {
  if (measuring_) {
    return std::clamp(chance, 0.0, 1.0);
  }
  return std::bernoulli_distribution(chance)(rng_) ? 1.0 : 0.0;
}

double CombatSim::RolledDamage(const AttackOption& attack, int type,
                               const Landing& landing) {
  // An in-cast strike rolls only its own group, whole, so its lines read as
  // the ones GMS shows rather than every line of the press scaled down.
  if (strike_group_ >= 0) {
    return RolledGroup(attack.groups[strike_group_], type, landing);
  }
  return RolledGroups(attack.groups, attack.damage_per_hit, type, landing);
}

double CombatSim::RolledGroup(const HitGroup& group, int type,
                              const Landing& landing) {
  double damage = group.damage[type] * Roll(group.rolls);
  ledger_.RecordRolls(landing, group.damage[type] * landing.scale);
  return damage;
}

// Every group rolls its own mastery and crits. `expected` is used when nothing
// rolls, as with hand-built test attacks.
double CombatSim::RolledGroups(const std::vector<HitGroup>& groups,
                               const std::vector<double>& expected, int type,
                               const Landing& landing) {
  if (measuring_ && !ledger_.recording()) {
    if (groups.empty()) {
      return expected[type];
    }
    double total = 0.0;
    for (const HitGroup& group : groups) {
      total += group.damage[type];
    }
    return total;
  }
  if (groups.empty()) {
    ledger_.RecordLine(landing, expected[type] * landing.scale, false);
    return expected[type];
  }
  double total = 0.0;
  for (const HitGroup& group : groups) {
    total += RolledGroup(group, type, landing);
  }
  return total;
}

double CombatSim::RolledFinalAttack(const std::vector<FinalAttackRoll>& sources,
                                    const std::vector<double>& expected,
                                    int type, const Landing& landing) {
  if (sources.empty()) {
    ledger_.RecordLine(landing, expected[type] * landing.scale, false);
    return expected[type];
  }
  double total = 0.0;
  for (const FinalAttackRoll& source : sources) {
    // The attack's cast, credited to the Final Attack's own name.
    Landing filed = landing;
    filed.credit = ledger_.Credit(source.credit);
    // A chance above 1 means that many guaranteed hits plus a roll for the
    // remainder.
    int certain = static_cast<int>(source.chance);
    for (int roll = 0; roll < source.count; ++roll) {
      double hits = certain + Chance(source.chance - certain);
      if (hits <= 0.0) {
        continue;
      }
      total += source.damage[type] * hits * Roll(source.rolls);
      ledger_.RecordRolls(filed, source.damage[type] * hits * landing.scale);
    }
  }
  return total;
}

double CombatSim::DamageToMob(const AttackOption& attack, int index,
                              const Landing& landing) {
  int type = queue_[index].type;
  double ordinary = RolledDamage(attack, type, landing);
  if (!attack.brands_enemies) {
    return ordinary;
  }
  // Count before checking, like FormToLand: a mark of five triggers on the
  // fifth hit.
  if (++queue_[index].brand < attack.empowered_every) {
    return ordinary;
  }
  queue_[index].brand = 0;
  // Added on top of the hit, not replacing it: a triggered mark is its own
  // event, while an empowered attack replaces the attack.
  return ordinary + RolledDamage(*attack.empowered, type, landing);
}

const AttackOption& CombatSim::FormToLand(int& count,
                                          const AttackOption& attack) {
  // A wound form replaces the press without counting: the wound decides, not an
  // attack count.
  if (WoundFull(attack)) {
    return *attack.wound_form;
  }
  // A marking form never replaces the attack; DamageToMob decides per mob what
  // triggers on top.
  if (!ReplacingForm(attack)) {
    return attack;
  }
  // Count before checking: a period of four is three normal attacks and then
  // this one.
  if (++count < attack.empowered_every) {
    return attack;
  }
  count = 0;
  return *attack.empowered;
}

bool CombatSim::FormDue(const AttackOption& attack,
                        const AttackClock& clock) const {
  if (attack.empowered_every > 0) {
    return clock.empowered_count + 1 >= attack.empowered_every;
  }
  return clock.empowered_ready_in <= 0.0;
}

const AttackOption& CombatSim::DueStrike(const AttackClock& clock,
                                         const AttackOption& attack) {
  if (clock.combo_at == 0 || clock.combo_at > attack.combo.size()) {
    return attack;
  }
  return *attack.combo[clock.combo_at - 1];
}

double CombatSim::FuryEarned(const CombatParams& params,
                             const AttackOption& landed,
                             double bonus_share) const {
  const int hit = Reached(landed);
  if (hit <= 0) {
    return 0.0;
  }
  const double earned =
      landed.fury_per_use +
      hit * (landed.fury_per_hit + landed.bonus_fury * bonus_share);
  for (int i = 0; i < hit; ++i) {
    if (params.types[queue_[i].type].mob->boss()) {
      return earned + landed.fury_on_boss;
    }
  }
  return earned;
}

double CombatSim::RollBonusFury(const AttackOption& landed) {
  const int hit = Reached(landed);
  if (landed.bonus_fury <= 0 || hit <= 0) {
    return 0.0;
  }
  double won = 0.0;
  for (int i = 0; i < hit; ++i) {
    won += Chance(landed.bonus_fury_chance);
  }
  return won / hit;
}

const AttackOption& CombatSim::SwungForm(AttackClock& clock,
                                         const AttackOption& attack) {
  if (!attack.combo.empty()) {
    const AttackOption& due = DueStrike(clock, attack);
    clock.combo_at = (clock.combo_at + 1) % (attack.combo.size() + 1);
    return due;
  }
  if (attack.empowered_every > 0 || !ReplacingForm(attack)) {
    return FormToLand(clock.empowered_count, attack);
  }
  if (clock.empowered_ready_in > 0.0) {
    return attack;
  }
  clock.empowered_ready_in = attack.empowered_cooldown_seconds;
  return *attack.empowered;
}

void CombatSim::GoIdle() {
  view_.ClearPicture();
  wound_ = WoundState{};
  needs_reap_ = false;
  has_dots_ = false;
  has_freeze_ = false;
  has_stun_ = false;
  has_mark_ = false;
  has_scar_ = false;
  initialized_ = false;
  respawning_ = false;
  reach_ = 1;
  player_hp_ = 0.0;
  player_level_ = 0;
  hit_phase_ = 0.0;
  auto_clocks_.clear();
  attack_clocks_.clear();
  fury_ = -1.0;
  fury_regen_phase_ = 0.0;
  leech_wait_ = 0.0;
  regen_phase_.clear();
  owed_casts_.clear();
  damage_dealt_ = 0.0;
  fight_seconds_ = 0.0;
  aimed_ = -1;
}

void CombatSim::BeginMapIfChanged(const CombatParams& params) {
  // The queue's type indices and HP belong to one map; carried over to another,
  // both describe the wrong monsters.
  if (initialized_ && encounter_ == params.encounter) {
    return;
  }
  encounter_ = params.encounter;
  respawn_phase_ = 0.0;
  respawn_interval_ = params.respawn_seconds;
  // A cast whose strikes have begun carries on into the next map from where
  // it was, so its cooldown or Ascent use is spent once and no strike lands
  // twice.
  const bool mid_cast = initialized_ && aimed_ > 0 && cast_strikes_ > 0;
  if (!mid_cast) {
    attack_phase_ = 0.0;
  }
  owed_casts_.clear();
  hit_phase_ = 0.0;
  // A barrage belongs to the fight it was fired in; bolts in the air don't
  // follow the player.
  for (AttackClock& clock : attack_clocks_) {
    clock.strikes_left = 0;
    clock.next_strike_seconds = 0.0;
    clock.trailing_strike = -1;
  }
  next_mob_id_ = 0;
  parked_.clear();
  ruled_ = false;
  needs_reap_ = false;
  has_dots_ = false;
  has_freeze_ = false;
  has_stun_ = false;
  has_mark_ = false;
  has_scar_ = false;
  // The damage rate belongs to the encounter: the last map's damage says
  // nothing about how long this fight will take.
  damage_dealt_ = 0.0;
  fight_seconds_ = 0.0;
  // Timers the character carries (cooldowns, casts, buffs, regen) are kept,
  // since they belong to the character, not the mobs. A boss phase is also a
  // new encounter and must not restart with everything ready.
  if (!mid_cast) {
    aimed_ = -1;
  }
  player_hp_ = params.max_player_hp;
  queue_.clear();
  TopUp(params);
  initialized_ = true;
}

void CombatSim::RespawnBeat(const CombatParams& params, double dt) {
  if (params.respawn_seconds <= 0.0) {
    return;  // nothing more is coming; see CombatParams::respawn_seconds
  }
  respawn_phase_ += dt;
  if (params.respawn_on_clear) {
    if (!queue_.empty()) {
      return;
    }
    respawn_phase_ = 0.0;
  } else if (respawn_phase_ < respawn_interval_) {
    return;
  } else {
    respawn_phase_ -= respawn_interval_;
  }
  // The next wait uses the current params: a totem placed mid-cycle shortens
  // the next respawn, not the one in progress.
  respawn_interval_ = params.respawn_seconds;
  view_.respawned_this_step = true;
  bool was_idle = queue_.empty();
  TopUp(params);
  // Every respawn restores some HP, whether or not the map was cleared. It's
  // the only healing there is.
  player_hp_ =
      std::min(static_cast<double>(params.max_player_hp),
               player_hp_ + params.beat_heal_fraction * params.max_player_hp);
  if (!was_idle) {
    // If mobs arrive mid-fight, the attack being charged continues: restarting
    // it would throw away real progress.
    return;
  }
  // Clearing the map is a bigger break, and restores full HP.
  attack_phase_ = 0.0;
  owed_casts_.clear();
  player_hp_ = params.max_player_hp;
  hit_phase_ = 0.0;
}

// Reductions multiply rather than add, like every other reduction in the game:
// two 50% reductions leave 25%. Uses the buffs active at the start of the step,
// so a smokescreen raised after the hit doesn't reduce it.
double CombatSim::BuffDamageTakenFactor(const CombatParams& params) const {
  // Shields block whole hits, so the only reduction here is the one a shield
  // gives against bosses instead; see BlockHit.
  const bool boss = FrontMob().boss;
  double factor = 1.0;
  for (int i = 0; i < static_cast<int>(params.buffs.size()); ++i) {
    if (BuffOn(i)) {
      factor *= 1.0 - params.buffs[i].damage_taken_pct;
      if (boss && buffs_[i].blocks_left > 0) {
        factor *= 1.0 - params.buffs[i].boss_damage_taken_pct;
      }
    }
    if (Guarded(i)) {
      factor *= 1.0 - buffs_[i].guard.damage_taken_pct;
    }
  }
  // A hold's damage reduction lasts exactly as long as the hold.
  if (aimed_ >= 0) {
    factor *= 1.0 - Attacks(params)[aimed_].channel.damage_taken_pct;
  }
  return factor;
}

// Only one shield blocks each hit, however many are up, so two blocks aren't
// spent on one hit. Boss hits are never blocked (GMS exempts attacks that deal
// a percentage of max HP); a shield reduces them instead, in
// BuffDamageTakenFactor.
bool CombatSim::BlockHit(const CombatParams& params) {
  if (FrontMob().boss) {
    return false;
  }
  for (int i = 0; i < static_cast<int>(params.buffs.size()); ++i) {
    if (!BuffOn(i) || buffs_[i].blocks_left <= 0) {
      continue;
    }
    if (--buffs_[i].blocks_left == 0) {
      buffs_[i].left = 0.0;  // used up: the shield ends regardless of time left
      buff_mask_ &= ~(1 << i);
    }
    return true;
  }
  return false;
}

void CombatSim::TakeMobHit(const CombatParams& params, double dt) {
  // Only the front mob attacks, and it hits first, so the last one alive still
  // gets its hit in. On an empty map the timer waits rather than saving up a
  // free hit for the next arrival.
  if (queue_.empty() || params.hit_seconds <= 0.0) {
    hit_phase_ = 0.0;
    return;
  }
  hit_phase_ += dt;
  if (hit_phase_ < params.hit_seconds) {
    return;
  }
  hit_phase_ -= params.hit_seconds;
  // A frozen monster can't attack. The timer keeps running, so a long freeze
  // skips several hits rather than saving them up.
  if (queue_.front().frozen_left_seconds > 0.0) {
    return;
  }
  if (params.guard_chance > 0.0 && Chance(params.guard_chance) >= 1.0) {
    RecoverHp(params, params.guard_hp_pct);
    GainFury(params, params.guard_fury);
    return;
  }
  if (BlockHit(params)) {
    return;  // fully blocked: no damage taken, nothing to reflect
  }
  // The scar is a probability rather than a flag, so the hit is the two damage
  // values weighted by it.
  const CombatType& type = params.types[queue_.front().type];
  double odds = queue_.front().scar_odds;
  double taken = (type.damage_to_player * (1.0 - odds) +
                  type.damage_to_player_scarred * odds) *
                 BuffDamageTakenFactor(params);
  for (std::size_t i = 0; i < buffs_.size(); ++i) {
    if (Guarded(i)) {
      --buffs_[i].guard.hits;
    }
  }
  player_hp_ = std::max(0.0, player_hp_ - taken);
  view_.died_this_step = player_hp_ <= 0.0 && !Revive(params);
  Reflect(params, taken);
}

bool CombatSim::Revive(const CombatParams& params) {
  if (params.revive_cooldown_seconds <= 0.0 || revive_left_ > 0.0) {
    return false;
  }
  // Full HP, standing where they fell: the mob that hit them is still in front
  // of them.
  player_hp_ = params.max_player_hp;
  revive_left_ = params.revive_cooldown_seconds;
  return true;
}

void CombatSim::Reflect(const CombatParams& params, double damage_taken) {
  // Based on the whole hit, not just the HP a dying player had left.
  if (params.damage_reflect_pct <= 0.0) {
    return;
  }
  QueuedMob& front = queue_.front();
  // Nothing attacked to cause it, so it's credited to index -1, which isn't an
  // entry in any attack list.
  striking_ = {DamageOrigin::kOwnClock, -1};
  Hurt(front, params.damage_reflect_pct * damage_taken);
  if (front.hp > 0.0) {
    return;
  }
  ++view_.kills_this_step[front.type];
  queue_.erase(queue_.begin());
}

// Damage tables use the lever mask: what is granting right now. Whether a buff
// is up at all is buff_mask_.
const std::vector<AttackOption>& CombatSim::Attacks(
    const CombatParams& params) const {
  return params.Attacks(lever_mask_);
}

int CombatSim::FreezeCap(const CombatParams& params) const {
  return params.FreezeCap(lever_mask_);
}

const std::vector<AttackOption>& CombatSim::AutoAttacks(
    const CombatParams& params) const {
  return params.AutoAttacks(lever_mask_);
}

const std::vector<AttackOption>& CombatSim::TriggeredAttacks(
    const CombatParams& params) const {
  return params.TriggeredAttacks(lever_mask_);
}

void CombatSim::GainFury(const CombatParams& params, double amount) {
  fury_ = std::min<double>(params.max_fury, std::max(0.0, fury_) + amount);
}

void CombatSim::RecoverHp(const CombatParams& params, double share) {
  if (share <= 0.0) {
    return;
  }
  player_hp_ = std::min(static_cast<double>(params.max_player_hp),
                        player_hp_ + share * params.max_player_hp);
}

bool CombatSim::AutoCastHeld(const CombatParams& params, int i) {
  const AttackOption& cast = AutoAttacks(params)[i];
  AutoClock& clock = auto_clocks_[i];
  // The timer is paused rather than advanced, so the pulse doesn't fire the
  // instant its buff goes up and again right after. The pulse count resets
  // too, since it's per raise, and so does a wait for an opening.
  if (cast.needs_buff >= 0 && !BuffOn(cast.needs_buff)) {
    clock.pulses = 0;
    if (cast.start_delay_seconds != 0.0) {
      clock.phase = -cast.start_delay_seconds;
    }
    return true;
  }
  // Dismissed by another skill's summon: it resumes on the same timing it
  // left with.
  if (cast.silenced_by_buff >= 0 && BuffOn(cast.silenced_by_buff)) {
    return true;
  }
  // Only the raised form pulses; the other waits.
  if (cast.needs_buff_stance >= 0 &&
      buffs_[cast.needs_buff].stance != cast.needs_buff_stance) {
    clock.pulses = 0;
    return true;
  }
  // Once it has used its pulses for this raise, it stops until the next, so a
  // longer buff duration doesn't add pulses.
  if (cast.max_pulses > 0 && clock.pulses >= cast.max_pulses) {
    return true;
  }
  return false;
}

bool CombatSim::DrawsStrike(const CombatParams& params, int i) {
  const AttackOption& cast = AutoAttacks(params)[i];
  const DrawOption& draw = *cast.draw;
  BuffClock::Guard* guard =
      cast.needs_buff >= 0 ? &buffs_[cast.needs_buff].guard : nullptr;
  if (guard != nullptr) {
    *guard = {};
  }
  const bool recovers = draw.recover_pct > 0.0;
  const bool guards = draw.guard.hits > 0;
  const int outcomes = 1 + (recovers ? 1 : 0) + (guards ? 1 : 0) + draw.blanks;
  // A measurement takes each in turn: the even odds without the luck.
  int drawn = measuring_
                  ? auto_clocks_[i].draws++ % outcomes
                  : std::uniform_int_distribution<int>(0, outcomes - 1)(rng_);
  if (drawn-- == 0) {
    return true;
  }
  if (recovers && drawn-- == 0) {
    RecoverHp(params, draw.recover_pct);
    GainFury(params, draw.recover_pct * params.max_fury);
    return false;
  }
  if (guards && drawn == 0 && guard != nullptr) {
    *guard = {draw.guard.damage_taken_pct, draw.guard.hits, draw.guard.seconds};
  }
  return false;
}

bool CombatSim::PulseAutoCast(const CombatParams& params, int i) {
  const AttackOption& cast = AutoAttacks(params)[i];
  AutoClock& clock = auto_clocks_[i];
  if (cast.draw != nullptr && !DrawsStrike(params, i)) {
    return false;
  }
  const AttackOption& landed =
      RepeatForm(FormToLand(clock.empowered_count, cast), clock.pulses);
  // Every strike lands in full: three sword strikes 60ms apart happen at
  // one moment here, each hitting its own enemies.
  if (cast.fury_per_use > 0.0 && Reached(landed) > 0) {
    GainFury(params, cast.fury_per_use);
  }
  for (int strike = 0; strike < cast.strikes_per_pulse; ++strike) {
    Strike(landed, {DamageOrigin::kOwnClock, i});
    // Per strike, like the damage: Darkness Aura heals for every attack the
    // aura makes.
    RecoverHp(params, landed.hp_recover_pct);
  }
  // Elquines freezes what it hits. It never spends stacks; ClearSwingRiders
  // ensures that.
  CreditFreeze(params, landed);
  if (cast.max_pulses > 0 && clock.pulses >= cast.max_pulses) {
    // The poison explodes as it ends: one more explosion at the strongest
    // form, landing with the last tick.
    if (cast.final_repeat_strike) {
      Strike(RepeatForm(cast, cast.max_pulses), {DamageOrigin::kOwnClock, i});
    }
    // The scroll bursts as it ends, landing with the last tick for the same
    // reason.
    if (cast.final_strike != nullptr) {
      for (int strike = 0; strike < cast.final_strike->strikes_per_pulse;
           ++strike) {
        Strike(*cast.final_strike, {DamageOrigin::kOwnClock, i});
      }
    }
    return true;
  }
  return false;
}

void CombatSim::RunAutoCasts(const CombatParams& params, double dt) {
  // These timers only run with something to hit: waiting on an empty map
  // doesn't give a summon a free cast.
  const std::vector<AttackOption>& casts = AutoAttacks(params);
  std::size_t had = auto_clocks_.size();
  auto_clocks_.resize(casts.size());
  // A timer waiting on an opening starts behind by the wait, even when its
  // buff is already up the first time it is seen.
  for (std::size_t i = had; i < casts.size(); ++i) {
    auto_clocks_[i].phase = -casts[i].start_delay_seconds;
  }
  for (int i = 0; i < static_cast<int>(casts.size()); ++i) {
    const AttackOption& cast = casts[i];
    AutoClock& clock = auto_clocks_[i];
    if (queue_.empty() || AutoCastHeld(params, i)) {
      continue;
    }
    clock.phase += dt;
    // A step longer than the interval gets every cast it covered.
    while (clock.phase >= cast.interval_seconds) {
      clock.phase -= cast.interval_seconds;
      ++clock.pulses;
      if (PulseAutoCast(params, i)) {
        break;
      }
    }
  }
}

void CombatSim::CreditSwing(const CombatParams& params, double weight) {
  const std::vector<AttackOption>& casts = TriggeredAttacks(params);
  trigger_count_.resize(casts.size(), 0.0);
  for (int i = 0; i < static_cast<int>(casts.size()); ++i) {
    const AttackOption& cast = casts[i];
    if (cast.attacks_per_cast <= 0) {
      continue;
    }
    // Attacks don't count while it is silent. The count so far is kept.
    if (SilentNow(cast)) {
      continue;
    }
    trigger_count_[i] += weight;
    // An attack worth more than the whole count fires the skill once per
    // multiple. The epsilon is needed because 1/7 isn't exact: 28 sevenths land
    // just under 4, which would fire one attack late every time.
    while (trigger_count_[i] + kCountEpsilon >= cast.attacks_per_cast) {
      trigger_count_[i] -= cast.attacks_per_cast;
      // Every strike lands in full, like pulses: the afterimage's second of
      // shooting happens at one moment here.
      for (int strike = 0; strike < cast.strikes_per_pulse; ++strike) {
        Strike(cast, {DamageOrigin::kSwingClock, i});
      }
    }
  }
}

const AttackOption* CombatSim::AimSwing(const CombatParams& params) {
  int previous = aimed_;
  aimed_ = ChooseAttack(params);
  const AttackOption* attack = aimed_ >= 0 ? &Attacks(params)[aimed_] : nullptr;
  // The charge bar names the form actually being charged, or it would count
  // down the wrong timer. Measurement never reads view_.attack_name.
  if (!measuring_) {
    view_.attack_name =
        attack != nullptr
            ? (WoundFull(*attack) ? attack->wound_form->name : attack->name)
            : "";
  }
  if (attack != nullptr) {
    // Decided once, when the attack is first aimed: a hold in progress is the
    // player's key held down, and re-deciding it every step would flicker.
    if (aimed_ != previous) {
      cast_strikes_ = 0;
      held_pulses_ = ChannelPulses(*attack, Reached(*attack));
      // The only place charges shorten a hold: the chooser values a hold by its
      // rate, which its length doesn't change. A press spends a whole charge
      // for part of one, as GMS spends a light for every second held.
      if (attack->channel.charge_seconds > 0.0) {
        held_pulses_ =
            std::min(held_pulses_,
                     static_cast<int>(attack_clocks_[aimed_].hold_charges) *
                         attack->channel.pulses_per_charge);
      }
    }
    // A cast hits nobody, so the engaged window keeps the last attack's width
    // and the mob bars don't collapse during a cast.
    if (attack->heal_fraction <= 0.0) {
      reach_ =
          std::max(1, DueStrike(attack_clocks_[aimed_], *attack).max_enemies);
    }
    // Cached because the charge bar is drawn after aiming and has no attack to
    // query. If the choice changes mid-charge, the timer changes with it, which
    // is accurate.
    swing_seconds_ = HeldSeconds(*attack);
  }
  return attack;
}

void CombatSim::RunBarrage(const CombatParams& params, double dt) {
  for (int i = 0; i < static_cast<int>(attack_clocks_.size()); ++i) {
    if (attack_clocks_[i].strikes_left > 0) {
      RunBarrageOf(params, i, dt);
    }
    if (attack_clocks_[i].trailing_strike >= 0) {
      RunTrailingStrikes(params, i, dt);
    }
  }
}

void CombatSim::RunTrailingStrikes(const CombatParams& params, int index,
                                   double dt) {
  AttackClock& clock = attack_clocks_[index];
  clock.trailing_seconds += dt;
  const AttackOption& landed = Attacks(params)[index];
  const int strikes = static_cast<int>(landed.strike_seconds.size());
  while (clock.trailing_strike < strikes &&
         landed.strike_seconds[clock.trailing_strike] <=
             clock.trailing_seconds) {
    attributing_ = index;
    strike_group_ = clock.trailing_strike;
    strike_riders_ = false;
    RecoverHp(params, Strike(landed, {DamageOrigin::kSwing, 0}));
    strike_group_ = -1;
    strike_riders_ = true;
    CreditFreeze(params, landed);
    attributing_ = -1;
    ++clock.trailing_strike;
  }
  if (clock.trailing_strike >= strikes) {
    clock.trailing_strike = -1;
  }
}

void CombatSim::RunBarrageOf(const CombatParams& params, int index, double dt) {
  // Looked up by index, not pointer: a buff going up between two bolts switches
  // the fight to another attack table, where the index is still valid.
  const AttackOption& attack = Attacks(params)[index];
  AttackClock& clock = attack_clocks_[index];
  clock.next_strike_seconds -= dt;
  // A step longer than the interval gets every strike it covered.
  while (clock.strikes_left > 0 && clock.next_strike_seconds <= 0.0) {
    clock.next_strike_seconds += attack.cast_interval_seconds;
    --clock.strikes_left;
    // A shock that finds no target doesn't use the orb, and GMS refunds its
    // cooldown.
    if (Reached(attack) <= 0) {
      clock.cooldown_left =
          std::max(0.0, clock.cooldown_left - attack.cooldown_refund_seconds);
      continue;
    }
    attributing_ = index;
    RecoverHp(params, Strike(attack, {DamageOrigin::kSwing, 0}));
    attributing_ = -1;
    CreditFreeze(params, attack);
    // For hit-charged buffs. No weight: the cooldown reduction for a landed
    // attack was applied at the cast, and a bolt isn't another attack.
    CreditBuffs(params, 0.0, attack.lines);
  }
}

void CombatSim::RunSwing(const CombatParams& params, double dt) {
  // Aimed at the current queue, so the charge bar names the attack actually
  // coming. Only the basic attack is re-aimed when mobs die.
  const AttackOption* attack = AimSwing(params);
  if (attack == nullptr) {
    return;
  }
  attack_phase_ += dt;
  // The timer climbing pays the newest cast first, the order they play.
  for (double paid = dt; paid > 0.0 && !owed_casts_.empty();) {
    OwedCast& cast = owed_casts_.back();
    const double taken = std::min(paid, cast.left);
    cast.left -= taken;
    paid -= taken;
    if (cast.left <= 0.0) {
      owed_casts_.pop_back();
    }
  }
  // A step longer than the attack gets every attack it covered. Without this, a
  // 120ms skill with 150ms frames loses one attack in five and the charge bar
  // stays full, since the phase never drops below one attack.
  while (attack != nullptr && attack_phase_ >= HeldSeconds(*attack)) {
    attack_phase_ -= HeldSeconds(*attack);
    LandCastStrikes(params, HeldSeconds(*attack));
    LandSwing(params, *attack);
    // Landing re-aims: the queue changed and the commitment is over.
    attack = aimed_ >= 0 ? &Attacks(params)[aimed_] : nullptr;
  }
  if (attack != nullptr) {
    LandCastStrikes(params, attack_phase_);
  }
}

void CombatSim::LandCastStrikes(const CombatParams& params, double phase) {
  while (cast_strikes_ <
             static_cast<int>(Attacks(params)[aimed_].strike_seconds.size()) &&
         Attacks(params)[aimed_].strike_seconds[cast_strikes_] <= phase) {
    // Re-read each time: the first strike's buffs can switch attack tables.
    int swung = aimed_;
    if (cast_strikes_ == 0) {
      LayBuffs(params, swung, /*on_cast=*/true);
    }
    const AttackOption& landed =
        SwungForm(attack_clocks_[swung], Attacks(params)[swung]);
    attributing_ = swung;
    strike_group_ = cast_strikes_;
    strike_riders_ = cast_strikes_ == 0;
    RecoverHp(params, Strike(landed, {DamageOrigin::kSwing, 0}));
    strike_group_ = -1;
    strike_riders_ = true;
    CreditFreeze(params, landed);
    CreditBuffs(params, 0.0,
                landed.lines / static_cast<int>(landed.strike_seconds.size()));
    attributing_ = -1;
    ++cast_strikes_;
  }
}

void CombatSim::LandSwing(const CombatParams& params,
                          const AttackOption& attack) {
  // Read before the strike, since re-aiming below changes it.
  int swung = aimed_;
  // Everything this attack deals is credited to it, including its side strike
  // and stored attack: they come with it rather than happening separately.
  attributing_ = swung;
  ++by_attack_[swung].swings;
  if (attack.heal_fraction > 0.0) {
    player_hp_ =
        std::min(static_cast<double>(params.max_player_hp),
                 player_hp_ + attack.heal_fraction * params.max_player_hp);
  } else {
    // A buff GMS grants "upon use" goes up before its own attack lands, so the
    // strike includes it and the attack is re-read from the new buff set. All
    // other buffs wait for the landing.
    //
    // `afflicted` is read before the strike, since the mob it checks may die.
    // See Buff::needs_afflicted_target.
    bool afflicted = false;
    if (!queue_.empty()) {
      for (const BuffOption& buff : params.buffs) {
        if (buff.raise_chance > 0.0 && buff.needs_afflicted_target) {
          afflicted = Afflicted(queue_.front());
          break;
        }
      }
    }
    // A cast whose strikes landed through it has dealt its damage and raised
    // its on-cast buffs already (LandCastStrikes).
    const bool struck = !attack.strike_seconds.empty();
    if (struck &&
        cast_strikes_ < static_cast<int>(attack.strike_seconds.size())) {
      attack_clocks_[swung].trailing_strike = cast_strikes_;
      attack_clocks_[swung].trailing_seconds = HeldSeconds(attack);
    }
    const AttackOption* cast = &attack;
    if (!struck && LayBuffs(params, swung, /*on_cast=*/true)) {
      cast = &Attacks(params)[swung];
    }
    const AttackOption& landed = SwungForm(attack_clocks_[swung], *cast);
    const double earned = FuryEarned(params, landed, RollBonusFury(landed));
    const double dealt_before = damage_dealt_;
    // A barrage of bolts strikes once per bolt, so dead mobs are cleared
    // between them and a bolt whose targets are dead hits the next ones.
    double proc_recovered =
        struck ? 0.0 : Strike(landed, {DamageOrigin::kSwing, 0}, held_pulses_);
    const double spent = attack.fury_cost * FuryPayments(attack, held_pulses_);
    fury_ = std::clamp(fury_ - spent + earned, 0.0,
                       static_cast<double>(params.max_fury));
    // Per strike, not per attack: each shock spends its own stacks, so they
    // drain across the barrage rather than all at the start.
    if (!struck) {
      CreditFreeze(params, landed);
    }
    // The rest of a spaced-out attack lands on its own timer while the player
    // keeps attacking, each strike hitting whatever is there at the time.
    if (landed.strikes_in_sequence > 1) {
      attack_clocks_[swung].strikes_left = landed.strikes_in_sequence - 1;
      attack_clocks_[swung].next_strike_seconds = landed.cast_interval_seconds;
    }
    StrikeExtras(*cast, swung);
    LandFollowUps(landed, *cast);
    SpendTriggers(params, landed);
    RecoverHp(params, SwingRecovery(params, landed, proc_recovered));
    if (landed.leech_pct > 0.0 && leech_wait_ <= 0.0) {
      const double drained = landed.leech_pct * (damage_dealt_ - dealt_before);
      player_hp_ = std::min<double>(
          params.max_player_hp,
          player_hp_ + std::min(drained, kLeechCap * params.max_player_hp));
      leech_wait_ = params.leech_seconds;
    }
    // The attack is over; anything it triggers runs on its own timer.
    attributing_ = -1;
    if (attack.held) {
      // An Ascent counts toward nothing hit-triggered.
      --released_;
      release_at_once_ = release_at_once_ && released_ > 0;
    } else {
      // After the strike, so triggered skills hit what the attack left alive.
      CreditSwing(params, cast->count_weight * (1 + landed.follow_ups));
      // Only the first strike's lines (the rest of a barrage credits its own
      // as they land), but the whole press's weight, since thirty bolts are
      // one key press.
      CreditBuffs(params, cast->count_weight, struck ? 0 : landed.lines);
      LayBuffs(params, swung, /*on_cast=*/false);
      // After the strike too: a buff an attack rolls for boosts later attacks,
      // never the one that earned it.
      RaiseRolledBuffs(params, afflicted);
    }
  }
  SpendSwingClocks(attack, swung);
  attributing_ = -1;  // nothing left to credit to this attack
  aimed_ = -1;        // the attack landed, so the next one is chosen fresh
  AimSwing(params);
}

void CombatSim::StrikeExtras(const AttackOption& cast, int swung) {
  if (cast.side != nullptr && attack_clocks_[swung].side_cooldown_left <= 0.0) {
    Strike(*cast.side, {DamageOrigin::kSideStrike, swung});
    attack_clocks_[swung].side_cooldown_left = cast.side->cooldown_seconds;
  }
  SpendLoad(cast);
}

void CombatSim::LandFollowUps(const AttackOption& landed,
                              const AttackOption& cast) {
  if (landed.follow_up == nullptr) {
    return;
  }
  for (int i = 0; i < landed.follow_ups && !queue_.empty(); ++i) {
    Strike(*landed.follow_up, {DamageOrigin::kSwing, 0});
    SpendLoad(cast);
  }
}

void CombatSim::SpendLoad(const AttackOption& cast) {
  // Spent here rather than on the stored attack's own timer, since the press is
  // what uses it.
  if (cast.loaded == nullptr) {
    return;
  }
  // If fewer charges are left than a press uses, it spends what's there: GMS's
  // charms go out in twos to fours.
  int& left = attack_clocks_[cast.loaded_attack].charges_left;
  int spent = std::min(cast.loaded->charges_per_swing, left);
  for (int i = 0; i < spent; ++i) {
    Strike(*cast.loaded, {DamageOrigin::kLoad, cast.loaded_attack});
  }
  left -= spent;
}

double CombatSim::SwingRecovery(const CombatParams& params,
                                const AttackOption& landed,
                                double proc_recovered) const {
  double recovered =
      params.hp_recover_pct + landed.hp_recover_pct + proc_recovered;
  // The attack's own recovery is per pulse, so releasing early heals less.
  if (landed.channel.pulses > 0) {
    recovered += landed.channel.hp_recover_pct * held_pulses_;
  }
  return recovered;
}

void CombatSim::SpendSwingClocks(const AttackOption& attack, int swung) {
  // GMS gives Trickblade a 14-second cooldown normally and 20 on a wound, so
  // use the form's cooldown when the form was used.
  double wait = WoundFull(attack) ? attack.wound_form->cooldown_seconds
                                  : attack.cooldown_seconds;
  if (wait > 0.0) {
    attack_clocks_[swung].cooldown_left = wait;
  }
  // Any other attack breaks a combo.
  for (int i = 0; i < static_cast<int>(attack_clocks_.size()); ++i) {
    if (i != swung) {
      attack_clocks_[i].combo_at = 0;
    }
  }
  if (attack.charges > 0 && attack_clocks_[swung].charges_left > 0) {
    --attack_clocks_[swung].charges_left;
  }
  // A whole charge for a partial one, as GMS spends a light per second held.
  // Progress toward the next charge is kept, so charges arrive on their own
  // timer rather than with presses.
  const ChannelHold& hold = attack.channel;
  if (hold.charge_seconds > 0.0) {
    attack_clocks_[swung].hold_charges -=
        std::ceil(static_cast<double>(held_pulses_) / hold.pulses_per_charge);
  }
}

double CombatSim::HpFraction(const QueuedMob& mob) {
  return std::clamp(mob.hp / mob.max_hp, 0.0, 1.0);
}

void CombatSim::MergeEngagedWindow(const CombatParams& params) {
  // One HP bar per type in the front window, in queue order, each averaging its
  // mobs' remaining HP.
  int window = std::min(reach_, static_cast<int>(queue_.size()));
  for (int j = 0; j < window; ++j) {
    const Mob& mob = *params.types[queue_[j].type].mob;
    double frac = HpFraction(queue_[j]);
    std::vector<EngagedGroup>::iterator it = std::find_if(
        view_.engaged_groups.begin(), view_.engaged_groups.end(),
        [&mob](const EngagedGroup& g) { return g.name == mob.name(); });
    if (it == view_.engaged_groups.end()) {
      view_.engaged_groups.push_back({mob.name(), mob.level(), 1, frac});
      continue;
    }
    it->hp_fraction = (it->hp_fraction * it->count + frac) / (it->count + 1);
    ++it->count;
  }
}

void CombatSim::PublishRoster(const CombatParams& params) {
  view_.roster.clear();
  for (const std::vector<QueuedMob>* mobs : {&queue_, &parked_}) {
    for (const QueuedMob& queued : *mobs) {
      view_.roster.push_back(
          {queued.id, queued.type, params.types[queued.type].mob->name(),
           HpFraction(queued), queued.shield / queued.max_hp});
    }
  }
}

void CombatSim::PublishPlayer(const CombatParams& params) {
  // Rounded up so a sliver shows as 1 rather than 0.
  view_.player_hp = static_cast<int>(std::ceil(player_hp_));
  view_.player_max_hp = params.max_player_hp;
  view_.player_hp_fraction =
      params.max_player_hp > 0
          ? std::clamp(player_hp_ / params.max_player_hp, 0.0, 1.0)
          : 0.0;
  view_.respawns = params.respawn_seconds > 0.0;
  // Relative to the interval this wait started with, so the bar doesn't jump
  // when a totem is placed mid-cycle.
  view_.respawn_fraction =
      view_.respawns ? std::clamp(respawn_phase_ / respawn_interval_, 0.0, 1.0)
                     : 0.0;
}

void CombatSim::PublishTarget(const CombatParams& params) {
  // A stacking buff counts as one buff however many of its windows are active;
  // they're adjacent and share a name.
  view_.buff_count = 0;
  for (int i = 0; i < static_cast<int>(params.buffs.size()); ++i) {
    bool standing = BuffOn(i);
    bool same_as_last = i > 0 && BuffOn(i - 1) &&
                        params.buffs[i].name == params.buffs[i - 1].name;
    if (standing && !same_as_last) {
      ++view_.buff_count;
    }
  }
  view_.engaged_groups.clear();
  PublishRoster(params);
  respawning_ = queue_.empty();
  if (queue_.empty()) {
    view_.target_name.clear();
    view_.target_level = 0;
    view_.target_hp_fraction = 0.0;
    view_.attack_fraction = 0.0;
    return;
  }
  const QueuedMob& front = queue_.front();
  const Mob& target = *params.types[front.type].mob;
  view_.target_name = target.name();
  view_.target_level = target.level();
  view_.target_hp_fraction = HpFraction(front);
  view_.attack_fraction = std::clamp(attack_phase_ / swing_seconds_, 0.0, 1.0);
  PublishCast();
  MergeEngagedWindow(params);
}

void CombatSim::PublishCast() {
  if (owed_casts_.empty()) {
    return;
  }
  const OwedCast& cast = owed_casts_.back();
  view_.attack_name = cast.name;
  view_.attack_fraction = std::clamp(1.0 - cast.left / cast.seconds, 0.0, 1.0);
}

void CombatSim::OpenStep(const CombatParams& params) {
  active_ = params.active;
  measuring_ = params.measuring;
  mobs_die_ = params.measured_mobs_die;
  view_.kills_this_step.assign(params.types.size(), 0);
  view_.damage_this_step = 0.0;
  view_.respawned_this_step = false;
  view_.died_this_step = false;
  ledger_.BeginStep(params.record_damage_lines);
}

void CombatSim::GrowForAttacks(const CombatParams& params) {
  const std::vector<AttackOption>& fresh = Attacks(params);
  int had_clocks = static_cast<int>(attack_clocks_.size());
  attack_clocks_.resize(fresh.size());
  for (int i = had_clocks; i < static_cast<int>(attack_clocks_.size()); ++i) {
    attack_clocks_[i].hold_charges = fresh[i].channel.max_charges;
    attack_clocks_[i].charges_left = fresh[i].recharge_max;
  }
  by_attack_.resize(fresh.size());
  // Gear sets the maximum, so a swapped shield can lower it.
  const double most = params.max_fury;
  fury_ = fury_ < 0.0 ? most : std::min(fury_, most);
}

void CombatSim::ResetCooldowns(const CombatParams& params) {
  GrowForAttacks(params);
  const std::vector<AttackOption>& options = Attacks(params);
  for (std::size_t i = 0; i < attack_clocks_.size(); ++i) {
    attack_clocks_[i].cooldown_left = 0.0;
    attack_clocks_[i].side_cooldown_left = 0.0;
    attack_clocks_[i].empowered_ready_in = 0.0;
    attack_clocks_[i].hold_charges = options[i].channel.max_charges;
  }
  for (BuffClock& buff : buffs_) {
    buff.cooldown_left = 0.0;
  }
  fury_ = params.max_fury;
}

void CombatSim::Begin(const CombatParams& params) {
  if (!params.active) {
    return;
  }
  BeginMapIfChanged(params);
  PublishRoster(params);
}

void CombatSim::Advance(const CombatParams& params, double elapsed_seconds) {
  OpenStep(params);
  if (!params.active) {
    GoIdle();
    return;
  }
  // A large real-time gap is capped at one basic attack, so the fight resumes
  // rather than jumping ahead. The basic attack is used because every character
  // has it, and the next attack isn't known until it's aimed below. Measurement
  // gets the full step it asks for, since nothing stalled.
  double dt = measuring_ ? elapsed_seconds
                         : std::min(elapsed_seconds,
                                    params.attacks.front().swing_seconds);
  step_seconds_ = dt;
  // A skill reset or a preset change can shorten the list the last step aimed
  // into. Every table has the same attacks, so any of them says how many.
  if (aimed_ >= static_cast<int>(params.attacks.size())) {
    aimed_ = -1;
  }

  BeginMapIfChanged(params);
  // A level-up raises max HP and fills it, as in GMS. Tracks level rather than
  // max HP, since skill points, scrolls or gear changes also raise max HP and
  // none of those should heal.
  if (params.player_level != player_level_) {
    player_hp_ = params.max_player_hp;
  }
  // If max HP dropped, current HP drops with it.
  player_hp_ = std::min(player_hp_, static_cast<double>(params.max_player_hp));

  // Before any attacks, so the damage rate casts are valued against covers the
  // fight up to now.
  fight_seconds_ += dt;
  // Before the hit that might need it.
  revive_left_ = std::max(0.0, revive_left_ - dt);
  RespawnBeat(params, dt);
  TakeMobHit(params, dt);
  // Before buffs run, so a buff going up this step has its timer.
  GrowForAttacks(params);
  // After the hit, so a buff raised now can heal it, and before any attacks, so
  // this step's attack benefits.
  RunBuffs(params, dt);
  // After the hit and before the attack, so regen applies on the step it was
  // needed.
  RunRegen(params, dt);
  // Alongside regen, for the same reason: it responds to the hit that dropped
  // HP under the threshold.
  RunEmergencyHeal(params, dt);
  // Before any attacks, so summons and the character target from the same
  // order, and the attack is chosen against what it will hit.
  AimAtHealthiest(params);
  if (ruled_) {
    PutWastedLast();
  }
  // Before any auto-firing skill: a rain that scales with the crowd uses the
  // attack that called it, aimed last step.
  swing_enemies_ = aimed_ >= 0 ? Reached(Attacks(params)[aimed_]) : 0;
  RunAutoCasts(params, dt);
  // Before the attack, so a burn applied last step has ticked and a monster
  // that thawed this step is thawed for this step's attack.
  RunDots(dt);
  RunFreeze(dt);
  RunStun(dt);
  RunMark(dt);
  RunWound(dt);
  RunScar(dt);
  RunCooldowns(params, dt);
  // Before the attack, so a bolt in the air hits the mobs present at the start
  // of this step.
  RunBarrage(params, dt);
  RunSwing(params, dt);

  player_level_ = params.player_level;
  // Measurement draws nothing, and building the display costs a string per
  // monster per step.
  if (measuring_) {
    respawning_ = queue_.empty();
    return;
  }
  PublishPlayer(params);
  PublishTarget(params);
}

}  // namespace ms
