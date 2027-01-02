/* How the fight picks its next attack: what each is worth against the queue,
 * and what is worth saving for a buff window or a guard opening. */
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <vector>

#include "src/combat/constants.h"
#include "src/combat/encounter.h"
#include "src/combat/fight.h"

namespace ms {

namespace {

// Average per-enemy multiplier for an attack gaining `gain` per enemy pierced
// over `hit` enemies, since the order is random. At Piercing Arrow's numbers,
// the average of (1 + 1.15 + ... + 1.15^5) over six is 1.46.
double PierceMean(double gain, int hit) {
  if (gain <= 0.0 || hit <= 1) {
    return 1.0;
  }
  return (std::pow(1.0 + gain, hit) - 1.0) / (gain * hit);
}

// The share of `attack`'s swings its replacing form takes. A timed form is
// read as if the attack were swung back to back, its most frequent use.
double FormShare(const AttackOption& attack) {
  if (attack.empowered_every > 0) {
    return 1.0 / attack.empowered_every;
  }
  return attack.swing_seconds /
         std::max(attack.empowered_cooldown_seconds, attack.swing_seconds);
}

}  // namespace

double CombatSim::PerSwingFinalAttackValue(const AttackOption& attack) const {
  double total = 0.0;
  for (const FinalAttackRoll& roll : attack.per_swing_final_attack_rolls) {
    double each = 0.0;
    const int targets = ReachTargets(roll.max_enemies);
    for (int j = 0; j < targets; ++j) {
      each += roll.damage[queue_[j].type];
    }
    total += each * roll.chance * roll.count;
    if (roll.extra_every <= 0) {
      continue;
    }
    double strike = 0.0;
    const int extra_targets = ReachTargets(roll.extra_max_enemies);
    for (int j = 0; j < extra_targets; ++j) {
      strike += roll.extra_damage[queue_[j].type];
    }
    total += strike * roll.chance * roll.count / roll.extra_every;
  }
  return total;
}

double CombatSim::StrikeDamage(const AttackOption& attack, int hit) const {
  if (attack.lone_target != nullptr && hit == 1) {
    return StrikeDamage(*attack.lone_target, hit);
  }
  double total = 0.0;
  // Only as many pulses as the fight intends to hold: a full hold would count
  // pulses that hit nothing.
  int pulses = ChannelPulses(attack, hit);
  int extras = ExtraLines(attack);
  std::vector<double> shares;
  if (attack.scatter_hits > 0 && hit > 0) {
    shares = ScatterShares(attack, hit);
  }
  for (int j = 0; j < hit; ++j) {
    int type = queue_[j].type;
    // What releasing early gives up. The dropped pulses are the last ones,
    // which are worth more on a hold that grows.
    double dropped =
        pulses > 0 ? HeldPulseDamage(attack, type, attack.channel.pulses) -
                         HeldPulseDamage(attack, type, pulses)
                   : 0.0;
    double extra =
        extras > 0 ? extras * attack.extra_line->damage_per_hit[type] : 0.0;
    total += (attack.damage_per_hit[type] - dropped + extra) *
             (shares.empty() ? 1.0 : shares[j]);
  }
  if (attack.pierce_gain_pct > 0.0 && hit > 1) {
    total *= PierceMean(attack.pierce_gain_pct, hit);
  }
  if (!attack.lead_damage.empty()) {
    for (int lead : LeadTargets(attack, hit)) {
      total += attack.lead_damage[queue_[lead].type];
    }
  }
  if (!attack.final_attack_damage.empty()) {
    for (int j = 0; j < hit; ++j) {
      total += attack.final_attack_damage[queue_[j].type];
    }
  }
  if (!attack.per_swing_final_attack_rolls.empty()) {
    total += PerSwingFinalAttackValue(attack);
  }
  // Each follow-up is an attack of its own, so it carries its own riders.
  if (attack.follow_up != nullptr) {
    total += attack.follow_ups *
             StrikeDamage(*attack.follow_up, Reached(*attack.follow_up));
  }
  // The attack chooser must count the wide part, or an attack whose current is
  // most of its value would look like the orb alone.
  if (!attack.wide_hit_damage.empty()) {
    const int wide = WideHitTargets(attack, hit);
    for (int j = 0; j < wide; ++j) {
      total += attack.wide_hit_damage[queue_[j].type];
    }
  }
  // A proc hits one enemy, so count it once however wide the attack, as a share
  // of that enemy's damage.
  for (const ProcRoll& proc : attack.procs) {
    total +=
        attack.damage_per_hit[queue_[0].type] * proc.chance * proc.damage_pct;
  }
  return total;
}

// Burn damage gained beyond what the monster would take anyway, plus a new
// stack if there's room. Nothing on a full, fresh burn, which makes the chooser
// pick something else until the burn is nearly over.
double CombatSim::BurnCredit(const DotApplication& burn, const QueuedMob& mob,
                             double cadence) const {
  double left = 0.0;
  double stacks = 0.0;
  if (burn.slot >= 0 && burn.slot < static_cast<int>(mob.dots.size())) {
    left = mob.dots[burn.slot].left_seconds;
    stacks = mob.dots[burn.slot].stacks;
  }
  double lit = std::min(burn.duration_seconds, cadence);
  double gained = stacks * (lit - std::min(left, cadence));
  gained += std::min(1.0, burn.max_stacks - stacks) * lit;
  return burn.damage[mob.type] * burn.chance * gained / burn.interval_seconds;
}

// Counted at what reapplying gains, which is little or nothing on a monster
// already burning.
double CombatSim::BurnDamage(const AttackOption& attack, int hit) const {
  double total = 0.0;
  double cadence = std::max(attack.swing_seconds, attack.cooldown_seconds);
  for (const DotApplication& burn : attack.dots) {
    for (int j = 0; j < hit; ++j) {
      total += BurnCredit(burn, queue_[j], cadence);
    }
  }
  return total;
}

// All of the strike while it's ready and nothing while it's cooling down: one
// press a cooldown collects it. Spread over every press, a skill tied with
// another was never pressed and its strike never went off (Dark Bident).
double CombatSim::SideStrikeDamage(const AttackOption& attack,
                                   int index) const {
  if (attack.side == nullptr ||
      attack_clocks_[index].side_cooldown_left > 0.0) {
    return 0.0;
  }
  return SwingDamage(*attack.side, -1);
}

// A stored attack is used all at once on one press rather than spread across
// attacks while it recharges, unlike a side strike. The fight should prefer the
// attack carrying it only while a charge is available, and value it bare once
// the charge is spent.
double CombatSim::LoadedDamage(const AttackOption& attack) const {
  if (attack.loaded == nullptr) {
    return 0.0;
  }
  const AttackOption& load = *attack.loaded;
  int left = attack_clocks_[attack.loaded_attack].charges_left;
  if (left <= 0) {
    return 0.0;
  }
  int hit = Reached(load);
  const int presses = 1 + attack.follow_ups;
  double worth = (StrikeDamage(load, hit) + BurnDamage(load, hit)) *
                 std::min(load.charges_per_swing * presses, left);
  // A self-recharged charge is worth its share of the time to the next press,
  // like a side strike on a cooldown. Charges from raising the buff count in
  // full, since those go out as fast as the player can press.
  if (load.recharge_seconds > 0.0 && left <= load.recharge_max) {
    worth *= attack.swing_seconds /
             std::max(load.recharge_seconds, attack.swing_seconds);
  }
  return worth;
}

// The barrage lands on its own timer while the player keeps attacking, so it's
// cut short by the next cast of the same skill: a cooldown away if it has one,
// otherwise one attack away.
double CombatSim::BarrageStrikes(const AttackOption& attack) const {
  if (attack.strikes_in_sequence <= 1) {
    return 1.0;
  }
  double again = std::max(SwingSecondsAgainst(attack), attack.cooldown_seconds);
  return std::min<double>(attack.strikes_in_sequence,
                          1.0 + again / attack.cast_interval_seconds);
}

double CombatSim::SwingDamage(const AttackOption& attack, int index) const {
  // A wound form isn't averaged like an empowered form: it's what this press
  // does if a wound is present, so the rate reflects the current queue.
  if (WoundFull(attack)) {
    return SwingDamage(*attack.wound_form, index);
  }
  int hit = Reached(attack);
  double total = StrikeDamage(attack, hit) * BarrageStrikes(attack);
  if (!attack.dots.empty()) {
    total += BurnDamage(attack, hit);
  }
  // Averaged over a full combo; a strike has no combo of its own, so this
  // recurses once.
  if (!attack.combo.empty()) {
    for (const std::shared_ptr<const AttackOption>& strike : attack.combo) {
      total += SwingDamage(*strike, -1);
    }
    total /= static_cast<double>(attack.combo.size() + 1);
  }
  // Kept separate because these apply whichever form is used, and the averaging
  // below is between the two forms.
  double side = SideStrikeDamage(attack, index) + LoadedDamage(attack);
  // An empowered form lands once every N attacks, so the attack is worth the
  // average of the two. The form has no form of its own, so this recurses once.
  if (ReplacingForm(attack)) {
    total += (SwingDamage(*attack.empowered, -1) - total) * FormShare(attack);
    return total + side;
  }
  if (attack.empowered != nullptr) {
    // With marking, each mob hit triggers once every N hits rather than the
    // attack triggering, and takes the full form on top. Averaged over the
    // cycle as above.
    for (int j = 0; j < hit; ++j) {
      total += attack.empowered->damage_per_hit[queue_[j].type] /
               attack.empowered_every;
    }
  }
  return total + side;
}

double CombatSim::TriggeredSwingDamage(const CombatParams& params,
                                       const AttackOption& attack) const {
  const double weight =
      attack.held ? 0.0 : attack.count_weight * (1 + attack.follow_ups);
  const int freeze_spent = attack.freeze_spends
                               ? std::min(freeze_stacks_, FreezeSpentBy(attack))
                               : 0;
  double total = 0.0;
  for (const AttackOption& cast : TriggeredAttacks(params)) {
    double hits = 0.0;
    if (cast.attacks_per_cast > 0 && !SilentNow(cast)) {
      hits += (weight / cast.attacks_per_cast) * cast.strikes_per_pulse;
    }
    if (cast.freeze_spent_per_cast > 0) {
      hits += static_cast<double>(freeze_spent) / cast.freeze_spent_per_cast;
    }
    total +=
        hits * StrikeDamage(cast, Reached(cast)) * StateBoost(cast, FrontMob());
  }
  return total;
}

// Something that only fires while its buff is down, with that buff up.
bool CombatSim::SilentNow(const AttackOption& cast) const {
  return cast.silent_while_buff && cast.needs_buff >= 0 &&
         BuffOn(cast.needs_buff);
}

// Per second, not per attack: a skill that hits 50% harder but takes twice as
// long is worse. Ice attacks also count the stacks and freeze they leave, or
// the chooser would always pick lightning. See FreezeCredit and FrozenCredit.
double CombatSim::SwingRate(const CombatParams& params,
                            const AttackOption& attack, int index) const {
  // A begun combo is worth the strikes it has left: another attack would start
  // it over, and its last strikes are its best.
  if (index >= 0 && attack_clocks_[index].combo_at > 0) {
    double worth = 0.0;
    double seconds = 0.0;
    for (std::size_t i = attack_clocks_[index].combo_at - 1;
         i < attack.combo.size(); ++i) {
      const AttackOption& strike = *attack.combo[i];
      const double lasts = SwingSecondsAgainst(strike);
      worth += SwingRate(params, strike, -1) * lasts;
      seconds += lasts;
    }
    if (seconds > 0.0) {
      return worth / seconds;
    }
  }
  return (SwingDamage(attack, index) * StateBoost(attack, FrontMob()) +
          FreezeCredit(params, attack) + FrozenCredit(params, attack) +
          BurnStateCredit(params, attack) + FuryCredit(params, attack)) /
         SwingSecondsAgainst(attack);
}

double CombatSim::MeanFuryEarned(const CombatParams& params,
                                 const AttackOption& attack) const {
  double earned = FuryEarned(params, attack, attack.bonus_fury_chance);
  for (const std::shared_ptr<const AttackOption>& strike : attack.combo) {
    earned += FuryEarned(params, *strike, strike->bonus_fury_chance);
  }
  return earned / static_cast<double>(attack.combo.size() + 1);
}

// Swapping time on the earner for time on a spender gains the difference in
// their damage and uses up what the spender costs plus what the earner would
// have earned. The best such swap sets the price; with none worth making, Fury
// is worth nothing. Burns and stuns are left out, since they pay once each and
// can't be bought again with more Fury.
CombatSim::FuryMarket CombatSim::PriceFury(const CombatParams& params) const {
  const std::vector<AttackOption>& options = Attacks(params);
  auto rate = [&](const AttackOption& attack, int index) {
    return (SwingDamage(attack, index) - BurnDamage(attack, Reached(attack))) *
           StateBoost(attack, FrontMob()) / SwingSecondsAgainst(attack);
  };
  FuryMarket market;
  double earned = 0.0;
  for (int i = 0; i < static_cast<int>(options.size()); ++i) {
    // One on a cooldown isn't what Fury is earned with: a big one would make
    // every spender look worthless.
    // Nor one loaded only now and then, once its charges are gone.
    if (options[i].fury_cost > 0 || options[i].held ||
        options[i].cooldown_seconds > 0.0 ||
        (options[i].charges > 0 && attack_clocks_[i].charges_left <= 0)) {
      continue;
    }
    const double damage = rate(options[i], i);
    if (damage > market.damage_per_second) {
      market.damage_per_second = damage;
      market.reach = Reached(options[i]);
      earned =
          MeanFuryEarned(params, options[i]) / SwingSecondsAgainst(options[i]);
    }
  }
  const double base = market.damage_per_second;
  for (int i = 0; i < static_cast<int>(options.size()); ++i) {
    const AttackOption& spender = options[i];
    // One on a cooldown can't be bought with more Fury either.
    if (spender.fury_cost <= 0 || spender.cooldown_seconds > 0.0) {
      continue;
    }
    const double seconds = SwingSecondsAgainst(spender);
    const int uses =
        FuryPayments(spender, ChannelPulses(spender, Reached(spender)));
    const double spent = spender.fury_cost * uses / seconds;
    const double price = (rate(spender, i) - base) / (spent + earned);
    if (price > market.price) {
      market.price = price;
      market.reach = Reached(spender);
    }
  }
  market.damage_per_second += market.price * earned;
  double standing = 0.0;
  for (const QueuedMob& mob : queue_) {
    standing += mob.hp;
  }
  market.seconds_left = params.measuring || market.damage_per_second <= 0.0
                            ? std::numeric_limits<double>::infinity()
                            : standing / market.damage_per_second;
  return market;
}

double CombatSim::FuryCredit(const CombatParams& params,
                             const AttackOption& attack) const {
  if (params.max_fury <= 0) {
    return 0.0;
  }
  const FuryMarket market = PriceFury(params);
  const int hit = Reached(attack);
  // A full gauge has no room for more than the attack itself spends.
  double credit =
      market.price * std::min(MeanFuryEarned(params, attack),
                              params.max_fury - fury_ + attack.fury_cost);
  if (attack.fury_cost > 0) {
    credit -= market.price * attack.fury_cost *
              FuryPayments(attack, ChannelPulses(attack, hit));
    // BurnDamage counts a burn until the attack could be used again, which for
    // one with no cooldown is its own swing. This one is paid for, so it is
    // used to last: count the rest of the burn.
    for (const DotApplication& burn : attack.dots) {
      const double lasts = std::min(burn.duration_seconds, market.seconds_left);
      for (int j = 0; j < hit; ++j) {
        credit += (BurnCredit(burn, queue_[j], lasts) -
                   BurnCredit(burn, queue_[j], attack.swing_seconds)) *
                  StateBoost(attack, FrontMob());
      }
    }
  }
  // A stun or slow raises everything that follows by fd_when_controlled, on as
  // many of those it takes as the best attack reaches.
  if (attack.fd_when_controlled > 0.0 && hit > 0 &&
      (attack.stun_seconds > 0.0 || attack.slow_seconds > 0.0)) {
    double gained = 0.0;
    for (int j = 0; j < hit; ++j) {
      const bool slows = attack.slow_seconds > 0.0;
      const double lasts = std::min(slows            ? attack.slow_seconds
                                    : queue_[j].boss ? 0.0
                                                     : attack.stun_seconds,
                                    market.seconds_left);
      // One with time left after this press can be taken again later for the
      // same price and more gained.
      const double left = ControlledSeconds(queue_[j]);
      if (left <= attack.swing_seconds) {
        gained +=
            std::max(0.0, lasts - left) * (slows ? 1.0 : attack.stun_chance);
      }
    }
    credit += market.damage_per_second * attack.fd_when_controlled * gained /
              std::max(hit, market.reach);
  }
  return credit;
}

// Only attacks that can actually be used now: a skill two minutes from its next
// cast isn't what the fight will spend Freeze Stacks on.
bool CombatSim::OnOffer(const CombatParams& params, int index,
                        bool keep_fury) const {
  const AttackOption& attack = Attacks(params)[index];
  if (attack.heal_fraction > 0.0) {
    return false;  // chosen by need, not rate; see HealToCast
  }
  // A stored attack fired by another skill's press isn't its own button: it
  // goes out with that attack, whose value already counts it.
  if (attack.spent_by_attack >= 0) {
    return false;
  }
  if (attack.held && !Releasing(params)) {
    return false;
  }
  // A hold is valued by its pulse over its pulse time regardless of length, so
  // one charge rates the same as a full set and the chooser uses it as soon as
  // a charge is ready.
  const AttackClock& clock = attack_clocks_[index];
  // A hold waits until the gauge pays for all of it: one cut short by an empty
  // gauge spreads its start and end over fewer pulses.
  if (attack.fury_cost > 0.0) {
    const int uses =
        FuryPayments(attack, ChannelPulses(attack, Reached(attack)));
    if (FuryUses(attack) < uses) {
      return false;
    }
    // One that gives back more than it costs takes nothing from a buff.
    const double spent =
        std::max(0.0, attack.fury_cost * uses - attack.fury_per_use);
    if (keep_fury && spent > 0.0 &&
        fury_ - spent + kFuryEpsilon < HeldFury(params, index)) {
      return false;
    }
  }
  return clock.cooldown_left <= 0.0 &&
         (attack.charges <= 0 || clock.charges_left > 0) &&
         (attack.channel.charge_seconds <= 0.0 || clock.hold_charges >= 1.0);
}

bool CombatSim::Releasing(const CombatParams& params) const {
  if (released_ <= 0) {
    return false;
  }
  // An Ascent costs nothing to hold, so a shut guard always waits it out.
  if (GuardWait(params) > 0.0) {
    return false;
  }
  if (release_at_once_ || released_ > 1) {
    return true;
  }
  for (std::size_t i = 0; i < buffs_.size(); ++i) {
    if (buffs_[i].left > 0.0 &&
        params.buffs[i].cooldown_seconds >= kBurstCooldownSeconds) {
      return false;
    }
  }
  return true;
}

int CombatSim::TopAttack(const CombatParams& params,
                         const HeldSet& held) const {
  int best = -1;
  double best_rate = -1.0;
  int best_ascent = -1;
  double best_ascent_rate = -1.0;
  const std::vector<AttackOption>& options = Attacks(params);
  for (int i = 0; i < static_cast<int>(options.size()); ++i) {
    const AttackOption& attack = options[i];
    if (held.Has(i) || !OnOffer(params, i)) {
      continue;
    }
    double rate = SwingRate(params, attack, i);
    // At the going price, earning and spending tie by construction.
    if (attack.fury_cost > 0) {
      rate *= 1.0 + kFuryEpsilon;
    }
    if (attack.held) {
      if (rate > best_ascent_rate) {
        best_ascent_rate = rate;
        best_ascent = i;
      }
      continue;
    }
    if (rate > best_rate) {
      best_rate = rate;
      best = i;
    }
  }
  if (best_ascent >= 0) {
    if (best < 0) {
      return best_ascent;
    }
    // An Ascent triggers no hit-counted or freeze-spent skills (see LandSwing),
    // so credit the non-held alternative with what casting it instead would
    // trigger before letting the Ascent displace it.
    const AttackOption& alt = options[best];
    const double alt_rate = best_rate + TriggeredSwingDamage(params, alt) /
                                            SwingSecondsAgainst(alt);
    if (best_ascent_rate > alt_rate) {
      return best_ascent;
    }
  }
  return best;
}

CombatSim::ComingWindow CombatSim::NextWindow(
    const CombatParams& params) const {
  ComingWindow window;
  window.seconds = std::numeric_limits<double>::infinity();
  window.mask = buff_mask_;
  // Shields are raised when needed, not on their cooldown (see ShieldWanted),
  // so waiting for one could stall the fight on a window that never opens.
  auto foreseen = [](const BuffOption& buff) {
    return buff.laid_by_attack < 0 && buff.charge_lines <= 0 &&
           buff.shield_hits <= 0;
  };
  const bool has_guard =
      !queue_.empty() && queue_.front().guard.cut < queue_.front().guard.open;
  const int count = static_cast<int>(buffs_.size());
  for (int i = 0; i < count; ++i) {
    if (buffs_[i].left <= 0.0 && foreseen(params.buffs[i])) {
      const double ready =
          has_guard ? ReadyIn(params, i) : buffs_[i].cooldown_left;
      window.seconds = std::min(window.seconds, ready);
    }
  }
  if (!std::isfinite(window.seconds)) {
    return window;
  }
  // The mask at that time: buffs coming up are set, buffs ending are cleared.
  for (int i = 0; i < count; ++i) {
    if (buffs_[i].left > 0.0) {
      if (buffs_[i].left <= window.seconds) {
        window.mask &= ~(1 << i);
      }
    } else if (foreseen(params.buffs[i])) {
      const double ready =
          has_guard ? ReadyIn(params, i) : buffs_[i].cooldown_left;
      if (ready <= window.seconds) {
        window.mask |= 1 << i;
      }
    }
  }
  return window;
}

double CombatSim::ReadyIn(const CombatParams& params, int i) const {
  return std::max(buffs_[i].cooldown_left, BuffGuardWait(params, i));
}

bool CombatSim::HoldSaves(const CombatParams& params, int index,
                          const ComingWindow& window) const {
  const AttackOption& attack = Attacks(params)[index];
  // An attack that would land inside the window anyway gains nothing by
  // waiting: it lands at the end of its remaining animation, since the attack
  // timer carries over to whatever replaces it. Subtract this step, which the
  // buff timers have counted and the attack hasn't; otherwise a hold releases
  // one step early every time.
  if (window.seconds <
      SwingSecondsAgainst(attack) - attack_phase_ - step_seconds_) {
    return false;
  }
  const ChannelHold& hold = attack.channel;
  if (hold.charge_seconds > 0.0) {
    // Charges cost nothing to hold. Waiting only wastes a charge that would
    // fill past the maximum.
    return attack_clocks_[index].hold_charges +
               window.seconds / hold.charge_seconds <=
           hold.max_charges;
  }
  // A cooldown that's back before the window opens is free to use now, since
  // both uses happen. Only a cooldown longer than the wait means choosing when
  // to use it.
  return attack.cooldown_seconds > window.seconds;
}

bool CombatSim::HoldPays(const CombatParams& params, int index, int filler,
                         const ComingWindow& window) const {
  if (filler < 0) {
    return false;  // nothing else to use, and the fight never idles
  }
  // Compare using the masks of buffs that are up, not the ones currently
  // granting: the question is which buffs are active, not which moment of a
  // bursting buff it is.
  const std::vector<AttackOption>& now = params.Attacks(buff_mask_);
  const std::vector<AttackOption>& then = params.Attacks(window.mask);
  // What one use of this attack gains over the filler in the same time. A
  // difference of rates, so what both share cancels out.
  double seconds = SwingSecondsAgainst(now[index]);
  double press_now = (SwingRate(params, now[index], index) -
                      SwingRate(params, now[filler], filler)) *
                     seconds;
  double press_then = (SwingRate(params, then[index], index) -
                       SwingRate(params, then[filler], filler)) *
                      seconds;
  double gain = press_then - press_now;
  if (gain <= 0.0) {
    return false;  // the window helps the filler as much, so don't wait
  }
  if (now[index].channel.charge_seconds > 0.0) {
    return true;  // charges lose nothing by waiting; HoldSaves prevents
                  // overflow
  }
  // Waiting delays every later use, losing wait/cooldown of a use. Valued at
  // the current use, which errs on the side of not waiting.
  return gain > press_now * window.seconds / now[index].cooldown_seconds;
}

// The best available attack, except a big attack ready just before a buff
// window is saved for it: HoldPays weighs using it inside the window against
// delaying every later use. If an attack is saved, the question moves to the
// runner-up, which is what would actually be used instead.
int CombatSim::BestAttack(const CombatParams& params) const {
  if (queue_.empty()) {
    return -1;  // nothing to hit, so nothing to choose
  }
  HeldSet held;
  int best = TopAttack(params, held);
  if (best < 0) {
    return -1;
  }
  ComingWindow window = NextWindow(params);
  // Nothing coming, nothing new in it, or the fight ends before it opens.
  if (window.seconds > 0.0 && window.mask != buff_mask_ &&
      window.seconds < SecondsLeft(params)) {
    while (HoldSaves(params, best, window)) {
      held.Set(best, true);
      int filler = TopAttack(params, held);
      if (!HoldPays(params, best, filler, window)) {
        held.Set(best, false);
        break;
      }
      best = filler;
    }
  }
  const double wait = GuardWait(params);
  if (wait <= 0.0) {
    return best;
  }
  const ComingWindow opening = {wait, buff_mask_};
  while (HoldSaves(params, best, opening)) {
    held.Set(best, true);
    int filler = TopAttack(params, held);
    if (!GuardHoldPays(params, best, filler, wait)) {
      return best;
    }
    best = filler;
  }
  return best;
}

bool CombatSim::GuardHolds(const CombatParams& params, int index) const {
  const double wait = GuardWait(params);
  const ComingWindow opening = {wait, buff_mask_};
  if (wait <= 0.0 || !HoldSaves(params, index, opening)) {
    return false;
  }
  // Pressed while waiting is what no long cooldown is saved for, so another
  // held Origin isn't counted as the filler.
  HeldSet held;
  const int count = static_cast<int>(Attacks(params).size());
  for (int i = 0; i < count; ++i) {
    if (i == index || HoldSaves(params, i, opening)) {
      held.Set(i, true);
    }
  }
  return GuardHoldPays(params, index, TopAttack(params, held), wait);
}

double CombatSim::GuardWait(const CombatParams& params) const {
  const GuardTimes& guard = queue_.front().guard;
  if (guard.cut >= guard.open || guard.open_left > 0.0 ||
      guard.opens_in >= SecondsLeft(params)) {
    return 0.0;
  }
  return guard.opens_in;
}

bool CombatSim::GuardHoldPays(const CombatParams& params, int index, int filler,
                              double wait) const {
  const std::vector<AttackOption>& options = Attacks(params);
  if (filler < 0) {
    return false;  // nothing else to use, and the fight never idles
  }
  if (SwingRate(params, options[index], index) <=
      SwingRate(params, options[filler], filler)) {
    return false;
  }
  if (options[index].channel.charge_seconds > 0.0) {
    return true;  // charges lose nothing by waiting; HoldSaves prevents
                  // overflow
  }
  // A use now lands at the cut and one inside at the open factor; waiting loses
  // wait/cooldown of a use, valued at an average one, unlike HoldPays: the use
  // in hand is the shut one, worth far less than the one lost.
  const GuardTimes& guard = queue_.front().guard;
  return guard.open - guard.cut >
         GuardMean(guard) * wait / options[index].cooldown_seconds;
}

double CombatSim::BuffGuardWait(const CombatParams& params, int i) const {
  const BuffOption& buff = params.buffs[i];
  // A buff that guards or heals is wanted whatever the boss takes.
  if (queue_.empty() || buff.cooldown_seconds <= 0.0 || buff.shield_hits > 0 ||
      buff.heal_fraction > 0.0 || buff.damage_taken_pct > 0.0) {
    return 0.0;
  }
  const GuardTimes& guard = queue_.front().guard;
  const double wait = guard.opens_in;
  if (guard.cut >= guard.open || wait >= SecondsLeft(params)) {
    return 0.0;
  }
  const double lasts = BuffWindowSeconds(buff);
  const double gain =
      GuardCover(guard, wait, lasts) - GuardCover(guard, 0.0, lasts);
  if (gain <= GuardMean(guard) * lasts * wait / buff.cooldown_seconds) {
    return 0.0;
  }
  return wait;
}

int CombatSim::HealToCast(const CombatParams& params) const {
  // Only mid-fight: an empty map restores HP for free on respawn.
  if (queue_.empty() ||
      player_hp_ >= kHealBelowFraction * params.max_player_hp) {
    return -1;
  }
  const std::vector<AttackOption>& options = Attacks(params);
  for (int i = 0; i < static_cast<int>(options.size()); ++i) {
    if (options[i].heal_fraction > 0.0 &&
        attack_clocks_[i].cooldown_left <= 0.0) {
      return i;
    }
    if (options[i].pressed_when_hurt &&
        OnOffer(params, i, /*keep_fury=*/false)) {
      return i;
    }
  }
  return -1;
}

int CombatSim::Finisher(const CombatParams& params) const {
  if (params.respawn_seconds > 0.0 || params.measuring || queue_.empty()) {
    return -1;
  }
  double standing = 0.0;
  for (const QueuedMob& mob : queue_) {
    standing += mob.hp;
  }
  struct Try {
    int index;
    double damage;
    double seconds;
    double cooldown;
  };
  std::vector<Try> tries;
  double biggest = 0.0;
  double filler_rate = 0.0;
  const std::vector<AttackOption>& options = Attacks(params);
  for (int i = 0; i < static_cast<int>(options.size()); ++i) {
    if (!OnOffer(params, i)) {
      continue;
    }
    const AttackOption& attack = options[i];
    const double seconds = SwingSecondsAgainst(attack);
    // At what the target takes: a guard's cut is ten times as many swings.
    const double damage = SwingDamage(attack, i) *
                          StateBoost(attack, FrontMob()) *
                          FrontMob().damage_taken;
    const double cost = attack.held ? std::numeric_limits<double>::infinity()
                                    : attack.cooldown_seconds;
    tries.push_back({i, damage, seconds, cost});
    biggest = std::max(biggest, damage);
    if (attack.cooldown_seconds <= 0.0 && !attack.held) {
      filler_rate = std::max(filler_rate, damage / seconds);
    }
  }
  if (biggest < standing) {
    return -1;
  }
  // Each try's time to end the phase: its own swing, then the rest at the best
  // rate that spends no cooldown.
  double soonest = std::numeric_limits<double>::infinity();
  std::vector<double> ends(tries.size());
  for (std::size_t k = 0; k < tries.size(); ++k) {
    ends[k] = tries[k].seconds +
              std::max(0.0, standing - tries[k].damage) / filler_rate;
    soonest = std::min(soonest, ends[k]);
  }
  if (soonest > kFinishHorizonSeconds) {
    return -1;
  }
  const double slack = soonest * kFinishSlack;
  int best = -1;
  for (std::size_t k = 0; k < tries.size(); ++k) {
    if (ends[k] > soonest + slack) {
      continue;
    }
    if (best < 0 || tries[k].cooldown < tries[best].cooldown ||
        (tries[k].cooldown == tries[best].cooldown && ends[k] < ends[best])) {
      best = static_cast<int>(k);
    }
  }
  return tries[best].index;
}

int CombatSim::ChooseAttack(const CombatParams& params) const {
  // Index 0 is the basic attack, which is never committed to; see fight.h.
  // A cast whose strikes have begun outlasts the kill too: the press is spent,
  // and the rest lands on whatever comes next (see BeginMapIfChanged).
  if (aimed_ > 0 && (!queue_.empty() || cast_strikes_ > 0)) {
    return aimed_;
  }
  // Checked after the commitment: the heal replaces the next attack rather than
  // interrupting this one.
  int heal = HealToCast(params);
  if (heal >= 0) {
    return heal;
  }
  int finisher = Finisher(params);
  if (finisher >= 0) {
    return finisher;
  }
  // Below the heal and above damage: reapplying a lapsed buff is worth more
  // than one more use of the best attack. Released Ascents compete on rate
  // inside BestAttack rather than jumping ahead of buffs or stronger skills.
  int lay = BuffToLay(params);
  if (lay >= 0) {
    return lay;
  }
  return BestAttack(params);
}

double CombatSim::PulseDamage(const AttackOption& attack, int type) const {
  return attack.groups.front().damage[type];
}

// A hold that grows has two pulse strengths, so this sums two runs.
double CombatSim::HeldPulseDamage(const AttackOption& attack, int type,
                                  int pulses) const {
  const ChannelHold& hold = attack.channel;
  if (hold.grown.damage.empty()) {
    return pulses * PulseDamage(attack, type);
  }
  int small = std::min(pulses, hold.small_pulses);
  return small * PulseDamage(attack, type) +
         (pulses - small) * hold.grown.damage[type];
}

double CombatSim::FinishDamage(const AttackOption& attack, int type) const {
  double total = 0.0;
  for (std::size_t i = 1; i < attack.groups.size(); ++i) {
    total += attack.groups[i].damage[type];
  }
  return total;
}

int CombatSim::ChannelPulses(const AttackOption& attack, int hit) const {
  const ChannelHold& hold = attack.channel;
  if (hold.pulses <= 0) {
    return 0;
  }
  // Capped before converting: a monster that never dies needs more pulses than
  // fit in an int.
  auto pulses_for = [&hold](double left, double per_pulse) {
    double need = std::ceil(left / per_pulse);
    return need >= hold.pulses ? hold.pulses : static_cast<int>(need);
  };
  // The hold only needs to bring them within range of the finishing strike;
  // pulses beyond that hit something already dead.
  int wanted = hold.min_pulses;
  for (int j = 0; j < hit; ++j) {
    int type = queue_[j].type;
    double freeze = StateBoost(attack, queue_[j]);
    double pulse = PulseDamage(attack, type) * freeze;
    double left = queue_[j].hp - FinishDamage(attack, type) * freeze;
    if (left <= 0.0) {
      continue;
    }
    // Not a simple division: the weaker opening pulses come first, and only the
    // HP left after them comes off the stronger pulses.
    double opening = HeldPulseDamage(attack, type, hold.small_pulses) * freeze;
    int need =
        hold.grown.damage.empty() || left <= opening
            ? pulses_for(left, pulse)
            : hold.small_pulses +
                  pulses_for(left - opening, hold.grown.damage[type] * freeze);
    wanted = std::max(wanted, need);
  }
  return std::clamp(wanted, hold.min_pulses, hold.pulses);
}

double CombatSim::SwingSecondsAgainst(const AttackOption& attack) const {
  if (WoundFull(attack)) {
    return SwingSecondsAgainst(*attack.wound_form);
  }
  if (attack.channel.pulses <= 0) {
    // Averaged over the cycle like SwingDamage, so the rate is exact for a
    // form with an animation of its own.
    if (ReplacingForm(attack)) {
      return attack.swing_seconds +
             (attack.empowered->swing_seconds - attack.swing_seconds) *
                 FormShare(attack);
    }
    if (!attack.combo.empty()) {
      double seconds = attack.swing_seconds;
      for (const std::shared_ptr<const AttackOption>& strike : attack.combo) {
        seconds += strike->swing_seconds;
      }
      return seconds / static_cast<double>(attack.combo.size() + 1);
    }
    return attack.swing_seconds;
  }
  int hit = Reached(attack);
  return HoldSeconds(attack.channel, ChannelPulses(attack, hit));
}

double CombatSim::HeldSeconds(const AttackOption& attack) const {
  if (attack.channel.pulses <= 0) {
    // The press under way is the aimed attack's, so its count says whether
    // this one lands as the form, as FormToLand will decide.
    if (ReplacingForm(attack) && FormDue(attack, attack_clocks_[aimed_])) {
      return attack.empowered->swing_seconds;
    }
    return DueStrike(attack_clocks_[aimed_], attack).swing_seconds;
  }
  return HoldSeconds(attack.channel, held_pulses_);
}

double CombatSim::SecondsLeft(const CombatParams& params) const {
  // A map refills on respawn, so there's no end to measure against, and a
  // summon is worth its rate rather than its total. Measurement is deliberately
  // the same, since its monsters never die.
  if (params.respawn_seconds > 0.0 || params.measuring) {
    return std::numeric_limits<double>::infinity();
  }
  double standing = 0.0;
  for (const QueuedMob& mob : queue_) {
    standing += mob.hp;
  }
  // Use the measured rate once enough of the fight has run, and the params'
  // estimate before that: a buff raised on the first step still needs an
  // answer.
  if (fight_seconds_ >= 1.0 && damage_dealt_ > 0.0) {
    return standing / (damage_dealt_ / fight_seconds_);
  }
  if (params.reference_dps <= 0.0) {
    return std::numeric_limits<double>::infinity();
  }
  return GuardedSeconds(standing, params.reference_dps, queue_.front().guard);
}

}  // namespace ms
