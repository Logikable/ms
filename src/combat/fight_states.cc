/* What attacks leave on monsters, and what it is worth: freezes, burns, stuns,
 * marks, scars and the wound. */
#include <algorithm>
#include <cmath>
#include <vector>

#include "src/combat/encounter.h"
#include "src/combat/fight.h"

namespace ms {

// Takes a stack count and frozen flag rather than reading them from the
// character and monster, so the chooser can ask what more stacks or a frozen
// enemy would be worth. See FreezeCredit and FrozenCredit.
double CombatSim::BoostForStacks(const AttackOption& attack, int stacks,
                                 int type, bool frozen) const {
  if (stacks <= 0) {
    return 1.0;
  }
  // These multiply rather than add, like all crit and final damage pairs.
  double crit = frozen ? 1.0 + attack.freeze_crit_gain * stacks : 1.0;
  // Stack-based only: GMS requires a frozen enemy for the crit damage but not
  // for the lightning attack's final damage.
  double spent =
      attack.freeze_spends ? 1.0 + attack.freeze_fd_per_stack * stacks : 1.0;
  // Glacial Fury gives attack rather than damage, so it's multiplied in under
  // everything else.
  double matt = 1.0 + attack.freeze_matt_gain * stacks;
  // Shatter differs per mob, since it ignores that monster's defense.
  double shattered =
      frozen && type < static_cast<int>(attack.freeze_ied_gain.size())
          ? 1.0 + attack.freeze_ied_gain[type] * stacks
          : 1.0;
  return crit * spent * matt * shattered;
}

// Three statuses count: frozen, burning and stunned. GMS lists five, but
// nothing here causes the other two; if one is added, it goes in this check.
// See SkillEffect::final_dmg_pct_when_afflicted. In GMS bosses are never
// stunned; they only carry the stun for its bonus.
double CombatSim::ControlledSeconds(const QueuedMob& mob) {
  if (mob.boss) {
    return mob.slowed_left_seconds;
  }
  return std::max({mob.slowed_left_seconds, mob.frozen_left_seconds,
                   mob.stunned_left_seconds});
}

bool CombatSim::Afflicted(const QueuedMob& mob) const {
  if (mob.frozen_left_seconds > 0.0 ||
      (mob.stunned_left_seconds > 0.0 && !mob.boss)) {
    return true;
  }
  for (const MobDot& burn : mob.dots) {
    if (burn.left_seconds > 0.0) {
      return true;
    }
  }
  return false;
}

double CombatSim::FreezeBoost(const AttackOption& attack,
                              const QueuedMob& mob) const {
  return BoostForStacks(attack, freeze_stacks_, mob.type,
                        mob.frozen_left_seconds > 0.0);
}

// A scar is applied by a line, so an attack scars partway through: the line
// that scars gets nothing, and later lines get the full bonus. Averaged over
// the lines that's 1 - (1 - odds) * (1 - (1 - chance)^n) / (chance * n), which
// gives the full bonus on an already scarred monster.
double CombatSim::ScarBoost(const AttackOption& attack,
                            const QueuedMob& mob) const {
  if (attack.scar_fd <= 0.0) {
    return 1.0;
  }
  double chance = attack.scar_chance;
  double share = mob.scar_odds;
  if (chance > 0.0 && share < 1.0) {
    double unscarred =
        std::pow(1.0 - chance, static_cast<double>(attack.lines));
    share = 1.0 - (1.0 - share) * (1.0 - unscarred) / (chance * attack.lines);
  }
  return 1.0 + attack.scar_fd * share;
}

// A monster with two burns counts as two, and eight monsters with one each
// count as eight.
int CombatSim::BurnsAlight() const {
  int alight = 0;
  for (const QueuedMob& mob : queue_) {
    for (const MobDot& burn : mob.dots) {
      if (burn.left_seconds > 0.0) {
        ++alight;
      }
    }
  }
  return alight;
}

// The same count in stacks, which is what GMS means by a damage-over-time
// stack: a burn with three stacks counts as three.
int CombatSim::BurnStacksAlight() const {
  int alight = 0;
  for (const QueuedMob& mob : queue_) {
    for (const MobDot& burn : mob.dots) {
      if (burn.left_seconds > 0.0) {
        // Measurement can have fractional stacks; GMS counts whole ones.
        alight += static_cast<int>(std::lround(burn.stacks));
      }
    }
  }
  return alight;
}

// Two inputs: whether this monster has a status, and how many burns are on the
// whole group. The group count is what GMS means by "within a certain range",
// so a drain reaches its cap on a map but only what the rotation keeps burning
// on a boss.
double CombatSim::ConditionBoostFor(const AttackOption& attack, bool afflicted,
                                    int alight) const {
  double gate = afflicted ? 1.0 + attack.fd_when_afflicted : 1.0;
  if (attack.fd_per_dot <= 0.0) {
    return gate;
  }
  return gate *
         (1.0 + attack.fd_per_dot * std::min(alight, attack.dot_count_cap));
}

double CombatSim::ConditionBoost(const AttackOption& attack,
                                 const QueuedMob& mob) const {
  const double gate = attack.fd_when_afflicted != 0.0 && Afflicted(mob)
                          ? 1.0 + attack.fd_when_afflicted
                          : 1.0;
  if (attack.fd_per_dot <= 0.0) {
    return gate;
  }
  return gate * (1.0 + attack.fd_per_dot *
                           std::min(BurnsAlight(), attack.dot_count_cap));
}

// Only attacks that benefit get the bonus, which never includes the skill that
// stunned.
double CombatSim::StunBoost(const AttackOption& attack,
                            const QueuedMob& mob) const {
  if (!attack.collects_stun_lift || mob.stunned_left_seconds <= 0.0) {
    return 1.0;
  }
  return 1.0 + mob.stun_lift_pct;
}

double CombatSim::StateBoostSlow(const AttackOption& attack,
                                 const QueuedMob& mob) const {
  double boost = freeze_stacks_ > 0 ? FreezeBoost(attack, mob) : 1.0;
  if (attack.scar_fd > 0.0) {
    boost *= ScarBoost(attack, mob);
  }
  if (attack.collects_stun_lift && mob.stunned_left_seconds > 0.0) {
    boost *= 1.0 + mob.stun_lift_pct;
  }
  if (attack.fd_when_controlled != 0.0 && ControlledSeconds(mob) > 0.0) {
    boost *= 1.0 + attack.fd_when_controlled;
  }
  if (attack.fd_when_afflicted != 0.0 || attack.fd_per_dot > 0.0) {
    boost *= ConditionBoost(attack, mob);
  }
  return boost;
}

// Nothing has a position, so no monster is nearer than another.
const CombatSim::QueuedMob& CombatSim::FrontMob() const {
  static const QueuedMob kNone;
  return queue_.empty() ? kNone : queue_.front();
}

double CombatSim::FreezeCredit(const CombatParams& params,
                               const AttackOption& attack) const {
  if (attack.freeze_build <= 0 && attack.freeze_build_alone <= 0) {
    return 0.0;
  }
  int room = std::min(FreezeBuilt(attack), FreezeCap(params) - freeze_stacks_);
  if (room <= 0) {
    return 0.0;
  }
  // What the extra stacks gain the next attack: its whole benefit, not just the
  // final damage a lightning attack spends them for. Only attacks actually
  // available count; counting one on cooldown would make ice attacks look worth
  // using for a payoff the chooser can't take. Looks one attack ahead, as far
  // as a greedy chooser sees.
  double best = 0.0;
  int deeper = freeze_stacks_ + room;
  const std::vector<AttackOption>& options = Attacks(params);
  for (int i = 0; i < static_cast<int>(options.size()); ++i) {
    const AttackOption& other = options[i];
    if (!OnOffer(params, i)) {
      continue;
    }
    const QueuedMob& front = FrontMob();
    bool frozen = front.frozen_left_seconds > 0.0;
    double gain = (BoostForStacks(other, deeper, front.type, frozen) -
                   BoostForStacks(other, freeze_stacks_, front.type, frozen)) *
                  ConditionBoost(other, front);
    best = std::max(best, SwingDamage(other, i) * gain);
  }
  return best;
}

// Freezing changes both the stack bonuses and the has-a-status bonus, so this
// must count both: valued on stacks alone, an ice attack is worthless to a
// character whose only stack consumer is Storm Magic.
//
// Unlike FreezeCredit, this deliberately counts every attack, including those
// on cooldown. It values a status that lasts seconds, not stacks the next press
// spends, and an attack coming off cooldown still finds the ice there. Limiting
// it to available attacks was measured and is worse.
double CombatSim::FrozenRate(const CombatParams& params,
                             const QueuedMob& mob) const {
  double best = 0.0;
  bool afflicted = Afflicted(mob);
  int alight = BurnsAlight();
  for (const AttackOption& other : Attacks(params)) {
    double gain = BoostForStacks(other, freeze_stacks_, mob.type, true) *
                      ConditionBoostFor(other, true, alight) -
                  BoostForStacks(other, freeze_stacks_, mob.type, false) *
                      ConditionBoostFor(other, afflicted, alight);
    best = std::max(
        best, other.damage_per_hit[mob.type] * gain / other.swing_seconds);
  }
  return best;
}

double CombatSim::FrozenCredit(const CombatParams& params,
                               const AttackOption& attack) const {
  if (attack.freeze_seconds <= 0.0) {
    return 0.0;
  }
  if (freeze_stacks_ <= 0) {
    bool any_afflicted_fd = false;
    for (const AttackOption& other : Attacks(params)) {
      if (other.fd_when_afflicted != 0.0) {
        any_afflicted_fd = true;
        break;
      }
    }
    if (!any_afflicted_fd) {
      return 0.0;
    }
  }
  // Only the seconds before this attack comes around again: freeze beyond that
  // would be reapplied anyway.
  double cadence = std::max(attack.swing_seconds, attack.cooldown_seconds);
  double lays = std::min(attack.freeze_seconds, cadence);
  int hit = Reached(attack);
  double credit = 0.0;
  for (int j = 0; j < hit; ++j) {
    double gained = lays - std::min(queue_[j].frozen_left_seconds, cadence);
    if (gained > 0.0) {
      credit += gained * FrozenRate(params, queue_[j]);
    }
  }
  return credit;
}

double CombatSim::BurnLeftOn(const QueuedMob& mob, int slot) const {
  return slot < static_cast<int>(mob.dots.size()) ? mob.dots[slot].left_seconds
                                                  : 0.0;
}

// What one more burning monster is worth per second to the next attack. The
// counterpart of FrozenRate, and likewise counts every attack rather than only
// available ones: the mist is placed to be there when the attack that benefits
// comes up 25 seconds later, and only counting it while that attack is ready
// stops the mist being placed at all. Measured at -0.9% for the branch.
double CombatSim::BurningRate(const CombatParams& params, const QueuedMob& mob,
                              int alight) const {
  double best = 0.0;
  bool afflicted = Afflicted(mob);
  for (const AttackOption& other : Attacks(params)) {
    if (other.fd_when_afflicted == 0.0 && other.fd_per_dot <= 0.0) {
      continue;
    }
    double gain = ConditionBoostFor(other, true, alight + 1) -
                  ConditionBoostFor(other, afflicted, alight);
    best = std::max(
        best, other.damage_per_hit[mob.type] * gain / other.swing_seconds);
  }
  return best;
}

// What applying this attack's burns is worth to later attacks: the status and
// burn count the drain effects use, which the burn's own damage doesn't cover.
// Ignite makes Explosion the Fire/Poison mage's best attack, and Explosion
// applies no burns, so a chooser that ignored this would never place the mist.
double CombatSim::BurnStateCredit(const CombatParams& params,
                                  const AttackOption& attack) const {
  if (attack.dots.empty()) {
    return 0.0;
  }
  bool any_condition_fd = false;
  for (const AttackOption& other : Attacks(params)) {
    if (other.fd_when_afflicted != 0.0 || other.fd_per_dot > 0.0) {
      any_condition_fd = true;
      break;
    }
  }
  if (!any_condition_fd) {
    return 0.0;
  }
  double cadence = std::max(attack.swing_seconds, attack.cooldown_seconds);
  int hit = Reached(attack);
  int alight = BurnsAlight();
  double credit = 0.0;
  for (int j = 0; j < hit; ++j) {
    for (const DotApplication& burn : attack.dots) {
      double gained = std::min(burn.duration_seconds, cadence) -
                      std::min(BurnLeftOn(queue_[j], burn.slot), cadence);
      if (gained > 0.0) {
        credit += gained * burn.chance * BurningRate(params, queue_[j], alight);
      }
    }
  }
  return credit;
}

int CombatSim::FreezeBuilt(const AttackOption& attack) const {
  // Based on how many the strike actually hits: a blizzard on one enemy builds
  // more than one spread across ten.
  if (attack.freeze_build_alone > 0 && Reached(attack) == 1) {
    return attack.freeze_build_alone;
  }
  return attack.freeze_build;
}

void CombatSim::CreditFreeze(const CombatParams& params,
                             const AttackOption& attack) {
  if (attack.freeze_build <= 0 && !attack.freeze_spends) {
    return;
  }
  int cap = FreezeCap(params);
  if (cap <= 0) {
    return;
  }
  if (attack.freeze_build > 0) {
    freeze_stacks_ = std::min(cap, freeze_stacks_ + FreezeBuilt(attack));
  } else if (attack.freeze_spends) {
    int spent = std::min(freeze_stacks_, FreezeSpentBy(attack));
    freeze_stacks_ -= spent;
    CreditFreezeSpent(params, spent);
  }
}

// One stack per line, or the listed rate, minimum one: a strike that spent
// nothing would get the stack bonus for free every time.
int CombatSim::FreezeSpentBy(const AttackOption& attack) const {
  return std::max(1, attack.lines / attack.freeze_lines_per_spend);
}

void CombatSim::CreditFreezeSpent(const CombatParams& params, int spent) {
  if (spent <= 0) {
    return;
  }
  const std::vector<AttackOption>& casts = TriggeredAttacks(params);
  freeze_spent_count_.resize(casts.size(), 0);
  for (int i = 0; i < static_cast<int>(casts.size()); ++i) {
    const AttackOption& cast = casts[i];
    if (cast.freeze_spent_per_cast <= 0) {
      continue;
    }
    freeze_spent_count_[i] += spent;
    while (freeze_spent_count_[i] >= cast.freeze_spent_per_cast) {
      freeze_spent_count_[i] -= cast.freeze_spent_per_cast;
      Strike(cast, {DamageOrigin::kSwingClock, i});
    }
  }
}

void CombatSim::ApplyDots(const AttackOption& attack, int hit) {
  for (const DotApplication& burn : attack.dots) {
    // Only a nested strike NumberDots doesn't reach; none carries a burn today.
    if (burn.slot < 0) {
      continue;
    }
    for (int j = 0; j < hit; ++j) {
      QueuedMob& mob = queue_[j];
      if (static_cast<int>(mob.dots.size()) <= burn.slot) {
        mob.dots.resize(burn.slot + 1);
      }
      // Rolled per enemy, so a poison only applies to some of the enemies hit.
      // Measurement uses the fraction instead.
      double took = burn.chance < 1.0 ? Chance(burn.chance) : 1.0;
      if (took <= 0.0) {
        continue;
      }
      // Only the duration restarts; the tick timer keeps going, or an attack
      // faster than the interval would refresh the burn before it ever ticked.
      // Stacks are what accumulate.
      MobDot& dot = mob.dots[burn.slot];
      if (dot.left_seconds <= 0.0) {
        dot.phase = 0.0;
        dot.stacks = 0.0;
      }
      dot.stacks = std::min<double>(burn.max_stacks, dot.stacks + took);
      dot.left_seconds =
          took * burn.duration_seconds + (1.0 - took) * dot.left_seconds;
      dot.interval_seconds = burn.interval_seconds;
      dot.damage = burn.damage[mob.type];
      dot.rolls = burn.rolls;
      dot.lit_by = attributing_;
      dot.credit = ledger_.Credit(burn.credit);
      if (dot.left_seconds > 0.0) {
        has_dots_ = true;
      }
    }
  }
}

void CombatSim::ApplyFreeze(const AttackOption& attack, int hit) {
  if (attack.freeze_seconds <= 0.0) {
    return;
  }
  for (int j = 0; j < hit; ++j) {
    // Refreshed, not added to: a monster frozen again is frozen for the full
    // time from now.
    queue_[j].frozen_left_seconds =
        std::max(queue_[j].frozen_left_seconds, attack.freeze_seconds);
    has_freeze_ = true;
  }
}

void CombatSim::ApplyStun(const AttackOption& attack, int hit) {
  if (attack.stun_seconds <= 0.0) {
    return;
  }
  for (int j = 0; j < hit; ++j) {
    // Refreshed like ice. Measurement uses the fraction, like a burn's chance.
    QueuedMob& mob = queue_[j];
    double took = attack.stun_chance < 1.0 ? Chance(attack.stun_chance) : 1.0;
    if (took <= 0.0) {
      continue;
    }
    mob.stunned_left_seconds =
        took * std::max(mob.stunned_left_seconds, attack.stun_seconds) +
        (1.0 - took) * mob.stunned_left_seconds;
    mob.stun_lift_pct = attack.stun_lift_pct;
    if (mob.stunned_left_seconds > 0.0) {
      has_stun_ = true;
    }
  }
}

void CombatSim::ApplySlow(const AttackOption& attack, int hit) {
  if (attack.slow_seconds <= 0.0) {
    return;
  }
  for (int j = 0; j < hit; ++j) {
    queue_[j].slowed_left_seconds =
        std::max(queue_[j].slowed_left_seconds, attack.slow_seconds);
    has_stun_ = true;
  }
}

void CombatSim::RunStun(double dt) {
  if (!has_stun_) {
    return;
  }
  bool any = false;
  for (QueuedMob& mob : queue_) {
    mob.stunned_left_seconds = std::max(0.0, mob.stunned_left_seconds - dt);
    mob.slowed_left_seconds = std::max(0.0, mob.slowed_left_seconds - dt);
    if (mob.stunned_left_seconds > 0.0 || mob.slowed_left_seconds > 0.0) {
      any = true;
    }
  }
  has_stun_ = any;
}

void CombatSim::ApplyMark(const AttackOption& attack, int hit) {
  if (attack.mark_seconds <= 0.0) {
    return;
  }
  for (int j = 0; j < hit; ++j) {
    // Refreshed like the stun: a monster marked again has one mark.
    queue_[j].marked_left_seconds =
        std::max(queue_[j].marked_left_seconds, attack.mark_seconds);
    queue_[j].mark_lift_pct = attack.mark_lift_pct;
    has_mark_ = true;
  }
}

void CombatSim::RunMark(double dt) {
  if (!has_mark_) {
    return;
  }
  bool any = false;
  for (QueuedMob& mob : queue_) {
    mob.marked_left_seconds = std::max(0.0, mob.marked_left_seconds - dt);
    if (mob.marked_left_seconds > 0.0) {
      any = true;
    }
  }
  has_mark_ = any;
}

void CombatSim::ApplyWound(const AttackOption& attack, int hit) {
  if (attack.wound_stacks <= 0 || hit <= 0) {
    return;
  }
  // GMS picks the target by max HP, not current HP, so a worn-down boss part is
  // still the one wounded.
  int want = 0;
  for (int j = 1; j < hit; ++j) {
    if (queue_[j].max_hp > queue_[want].max_hp) {
      want = j;
    }
  }
  // A wound on a different monster removes the old one ("only 1 enemy can
  // receive the wound debuff"); on the same monster it adds stacks.
  if (queue_[want].id != wound_.mob_id) {
    wound_.mob_id = queue_[want].id;
    wound_.stacks = 0;
  }
  wound_.stacks =
      std::min(attack.wound_max_stacks, wound_.stacks + attack.wound_stacks);
  wound_.left_seconds = attack.wound_seconds;
}

void CombatSim::RunWound(double dt) {
  if (wound_.mob_id < 0) {
    return;
  }
  wound_.left_seconds -= dt;
  // Ends when it expires or the monster dies.
  bool standing = false;
  for (const QueuedMob& mob : queue_) {
    if (mob.id == wound_.mob_id) {
      standing = true;
      break;
    }
  }
  if (!standing || wound_.left_seconds <= 0.0) {
    wound_ = WoundState{};
  }
}

// One line consumes the mark and deals that much more, applied as a share of
// the whole attack so the ledger and the monster agree. The share is one line,
// since every line is worth the same on average.
double CombatSim::SpendMark(const AttackOption& attack, QueuedMob& mob) {
  if (!attack.collects_mark_lift || mob.marked_left_seconds <= 0.0) {
    return 1.0;
  }
  mob.marked_left_seconds = 0.0;
  return 1.0 + mob.mark_lift_pct / attack.lines;
}

void CombatSim::RunFreeze(double dt) {
  if (!has_freeze_) {
    return;
  }
  bool any = false;
  for (QueuedMob& mob : queue_) {
    mob.frozen_left_seconds = std::max(0.0, mob.frozen_left_seconds - dt);
    if (mob.frozen_left_seconds > 0.0) {
      any = true;
    }
  }
  has_freeze_ = any;
}

void CombatSim::ApplyScar(const AttackOption& attack, int hit) {
  if (attack.scar_chance <= 0.0) {
    return;
  }
  double unscarred = std::pow(1.0 - attack.scar_chance, attack.lines);
  for (int j = 0; j < hit; ++j) {
    // The chance a scar was already there or this attack left one. The timer
    // restarts either way, like freeze.
    queue_[j].scar_odds = 1.0 - (1.0 - queue_[j].scar_odds) * unscarred;
    queue_[j].scarred_left_seconds =
        std::max(queue_[j].scarred_left_seconds, attack.scar_seconds);
    if (queue_[j].scarred_left_seconds > 0.0) {
      has_scar_ = true;
    }
  }
}

void CombatSim::RunScar(double dt) {
  if (!has_scar_) {
    return;
  }
  bool any = false;
  for (QueuedMob& mob : queue_) {
    mob.scarred_left_seconds = std::max(0.0, mob.scarred_left_seconds - dt);
    if (mob.scarred_left_seconds <= 0.0) {
      mob.scar_odds = 0.0;
    } else {
      any = true;
    }
  }
  has_scar_ = any;
}

void CombatSim::RunDots(double dt) {
  if (!has_dots_) {
    return;
  }
  bool burned = false;
  bool any = false;
  for (QueuedMob& mob : queue_) {
    for (int slot = 0; slot < static_cast<int>(mob.dots.size()); ++slot) {
      MobDot& dot = mob.dots[slot];
      if (dot.left_seconds <= 0.0) {
        continue;
      }
      // Only the time the burn had left, so a burn ending mid-step deals the
      // ticks it was owed and no more.
      double spent = std::min(dt, dot.left_seconds);
      dot.left_seconds -= spent;
      if (dot.left_seconds > 0.0) {
        any = true;
      }
      dot.phase += spent;
      attributing_ = dot.lit_by;
      striking_ = {DamageOrigin::kBurn, slot};
      riding_ = Rider::kBurn;
      while (dot.phase >= dot.interval_seconds) {
        dot.phase -= dot.interval_seconds;
        // Each stack ticks for full damage and rolls separately. A fractional
        // stack ticks for its fraction, which only happens when measuring.
        for (double left = dot.stacks; left > 0.0;) {
          double helping = std::min(1.0, left);
          left -= helping;
          Hurt(mob, dot.damage * helping * Roll(dot.rolls));
          // Each tick is its own landing, between attacks.
          ledger_.RecordRolls(
              ledger_.StandAlone(mob.id, {DamageOrigin::kBurn, slot},
                                 dot.credit),
              dot.damage * helping * mob.damage_taken);
        }
        burned = true;
      }
    }
  }
  has_dots_ = any;
  // Burns kill like attacks do. Skipped when nothing ticked, since scanning the
  // queue costs more than the burn did.
  if (burned) {
    Reap();
  }
  attributing_ = -1;
  riding_ = Rider::kItself;
}

}  // namespace ms
