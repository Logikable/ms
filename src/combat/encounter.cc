#include "src/combat/encounter.h"

#include <algorithm>
#include <cmath>
#include <deque>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "absl/types/span.h"
#include "google/protobuf/repeated_ptr_field.h"
#include "src/character/character.h"
#include "src/character/character_stats.h"
#include "src/character/consumables.h"
#include "src/character/force/arcane_force.h"
#include "src/character/matrix/hyper_stats.h"
#include "src/character/progression.h"
#include "src/combat/constants.h"
#include "src/combat/damage.h"
#include "src/game_state.h"
#include "src/item/equip_instance.h"
#include "src/map_force.h"
#include "src/protos/character.pb.h"
#include "src/protos/equip.pb.h"
#include "src/protos/map.pb.h"
#include "src/protos/mob.pb.h"
#include "src/protos/skill.pb.h"
#include "src/spawn.h"

namespace ms {
namespace {

// How often the front mob hits the player, before game-speed scaling. This is
// the one damage-taken number we chose; the rest is the GMS formula. Only the
// front mob attacks, or a crowded beginner map would be deadlier than a sparse
// high-level one.
constexpr double kMobHitIntervalSeconds = 1.5;

// The other half of that setting: a map whose mobs deal less than this between
// respawns can be held forever, so players can survive it by outlasting it.
constexpr double kBeatHealFraction = 0.10;

// Totals the Final Attacks rolled for each enemy hit; empty without any.
void SumFinalAttacks(AttackOption& attack) {
  std::vector<double>& total = attack.final_attack_damage;
  total.clear();
  for (const FinalAttackRoll& roll : attack.final_attack_rolls) {
    total.resize(roll.damage.size(), 0.0);
    for (std::size_t i = 0; i < roll.damage.size(); ++i) {
      total[i] += roll.damage[i] * roll.chance * roll.count;
    }
  }
}

// For casts that deal no damage and so trigger nothing.
void ClearFinalAttacks(AttackOption& attack) {
  attack.final_attack_damage.clear();
  attack.final_attack_rolls.clear();
  attack.per_swing_final_attack_rolls.clear();
}

// Removes Final Attacks that only the character's own attacks trigger. A filter
// rather than a wipe, because some (like Frost Ark's shock) trigger from the
// orb as well as the bolts. See Skill.follows_own_clock.
void KeepOwnClockFinalAttacks(AttackOption& attack) {
  for (std::vector<FinalAttackRoll>* rolls :
       {&attack.final_attack_rolls, &attack.per_swing_final_attack_rolls}) {
    rolls->erase(std::remove_if(rolls->begin(), rolls->end(),
                                [](const FinalAttackRoll& roll) {
                                  return !roll.follows_own_clock;
                                }),
                 rolls->end());
  }
  SumFinalAttacks(attack);
}

// Removes what only the character's own attacks trigger: HP recovery, Final
// Attacks, carried poison, and side strikes. Nothing on its own timer triggers
// them. Burns the skill itself lists stay: Ifrit's flames burn whatever they
// touch.
void ClearSwingRiders(AttackOption& attack) {
  attack.hp_recover_pct = 0.0;
  attack.side = nullptr;
  attack.procs.clear();
  // Summons add ice but never spend stacks: in GMS, the lightning orb doesn't
  // consume freezing stacks.
  attack.freeze_spends = false;
  attack.freeze_fd_per_stack = 0.0;
  KeepOwnClockFinalAttacks(attack);
  attack.dots.erase(
      std::remove_if(attack.dots.begin(), attack.dots.end(),
                     [](const DotApplication& burn) { return burn.carried; }),
      attack.dots.end());
}

// Whether `skill` has `tag`. Null (the basic attack) has none.
bool HasTag(const Skill* skill, SkillTag tag) {
  if (skill == nullptr) {
    return false;
  }
  for (int i = 0; i < skill->tags_size(); ++i) {
    if (skill->tags(i) == tag) {
      return true;
    }
  }
  return false;
}

// Flags that vary between direct swings and off-clock summons/pulses without
// copying DerivedStats.
struct AttackBuildMode {
  bool off_clock = false;
  bool mirrored = false;
  bool skip_swing_fd = false;
  bool unscaled_speed = false;
  bool attack_final_dmg = false;
};

// Invariant character and encounter inputs shared across every helper inside
// BuildAttackSet.
struct AttackBuildContext {
  const Character& proto;
  const EquipStats& equipped;
  const DerivedStats& derived;
  const SkillCatalog& skills;
  EquipType weapon_type;
  int attack_speed;
  double speed_factor;
  const std::vector<CombatType>& types;
};

// One burn's damage per mob type. It uses the attack's stats but its own
// multiplier and hits: a burn is what the attack leaves behind, not the attack.
// `boost` is the job book's bonus to this burn by name; only its multiplier and
// duration are used here, the rest is already in `offense`.
DotApplication BurnFor(const Dot& dot, const OffenseStats& offense, int level,
                       const std::vector<CombatType>& types,
                       double speed_factor, const SkillBonus* boost) {
  // A stack count that rises by thirds or sixths lands just under the whole
  // number, and 2.9999 stacks would floor to 2.
  constexpr double kStackEpsilon = 1e-9;
  OffenseStats burn = offense;
  SkillEffect burns = EffectAt(dot.base(), dot.per_level(), level);
  burn.skill_pct =
      burns.skill_pct() + (boost != nullptr ? boost->dot_skill_pct : 0.0);
  burn.normal_skill_pct = burns.normal_skill_pct();
  burn.normal_pct += burns.normal_pct();
  burn.lines = std::max(1, dot.lines());
  // Shadows copy the attack, not the burn it leaves.
  burn.mirror_lines = 0;
  DotApplication application;
  for (const CombatType& type : types) {
    application.damage.push_back(ExpectedAttackDamage(burn, *type.mob));
  }
  application.rolls = RollsFor(burn);
  application.interval_seconds = dot.interval_seconds() * speed_factor;
  application.duration_seconds =
      (dot.duration_seconds() + dot.duration_seconds_per_level() * (level - 1) +
       (boost != nullptr ? boost->dot_duration_seconds : 0.0)) *
      speed_factor;
  double chance = dot.chance() + dot.chance_per_level() * (level - 1);
  // No chance given means certain, which is what a burn an attack always leaves
  // needs. Only character-carried poisons roll.
  application.chance = chance > 0.0 ? std::min(1.0, chance) : 1.0;
  application.max_stacks =
      std::max(1, static_cast<int>(dot.max_stacks() +
                                   dot.max_stacks_per_level() * (level - 1) +
                                   kStackEpsilon));
  return application;
}

// Ice adds a stack per line, lightning spends one per line, and both gain the
// crit damage held stacks grant, since a frozen enemy is frozen whatever hits
// it. That crit damage is converted to a share of the attack's average damage,
// the only form the fight can multiply by: crit rolls per line and its bonus is
// normalized out.
void AddFreezeStacks(const Skill* skill, const DerivedStats& derived,
                     const OffenseStats& offense,
                     const std::vector<CombatType>& types,
                     AttackOption& attack) {
  if (derived.freeze.cap <= 0 || skill == nullptr) {
    return;
  }
  double rate = std::min(1.0, offense.crit_rate + kBaseCritRate);
  double crit = offense.crit_dmg + kBaseCritDamage;
  attack.freeze_crit_gain =
      rate * derived.freeze.crit_dmg_per_stack / (1.0 + rate * crit);
  if (derived.freeze.ied_pct_per_stack > 0.0) {
    for (const CombatType& type : types) {
      attack.freeze_ied_gain.push_back(DefenseShare(*type.mob, offense.ied) *
                                       derived.freeze.ied_pct_per_stack);
    }
  }
  if (HasTag(skill, SKILL_TAG_ICE)) {
    // By default an ice skill adds one stack per line. A skill that lists its
    // own count replaces that entirely; see FreezeBuild.
    if (skill->has_freeze_build()) {
      attack.freeze_build = skill->freeze_build().crowd();
      attack.freeze_build_alone = skill->freeze_build().alone();
    } else {
      attack.freeze_build = attack.lines;
    }
    // Glacial Fury's magic attack as a share of the attack's damage, since
    // damage scales linearly with attack and a share is what the fight can
    // multiply by.
    if (offense.attack > 0) {
      attack.freeze_matt_gain =
          derived.freeze.matt_per_stack / static_cast<double>(offense.attack);
    }
  }
  if (HasTag(skill, SKILL_TAG_LIGHTNING)) {
    attack.freeze_spends = true;
    attack.freeze_fd_per_stack = derived.freeze.final_dmg_pct_per_stack;
    attack.freeze_lines_per_spend =
        std::max(1, skill->freeze_lines_per_spend());
  }
}

// One strike of a SwingHit, with its own multiplier, lines and crit chance on
// top of the character's stats. A separate group, so it rolls separately.
HitGroup SwingHitGroup(const SwingHit& hit, const OffenseStats& offense,
                       int level, const std::vector<CombatType>& types,
                       int& lines) {
  OffenseStats extra = offense;
  SkillEffect lands = EffectAt(hit.base(), hit.per_level(), level);
  extra.skill_pct = lands.skill_pct();
  extra.normal_skill_pct = lands.normal_skill_pct();
  extra.normal_pct += lands.normal_pct();
  extra.crit_rate += lands.crit_rate();
  // Multiplied with the character's and attack's final damage, like all final
  // damage sources. See SwingHit.
  extra.final_dmg_pct =
      (1.0 + extra.final_dmg_pct) * (1.0 + lands.final_dmg_pct()) - 1.0;
  extra.lines = std::max(1, hit.lines());
  // The shadow copies it like the rest of the attack. Reset because the line
  // count just changed. See SwingHit.skips_mirror.
  bool shadowed = !hit.skips_mirror() && offense.mirror_lines > 0;
  extra.mirror_lines = shadowed ? extra.lines : 0;
  HitGroup group;
  group.rolls = RollsFor(extra);
  for (const CombatType& type : types) {
    group.damage.push_back(ExpectedAttackDamage(extra, *type.mob));
  }
  lines = extra.lines;
  return group;
}

// An extra hit within the same attack, priced separately and added in. Its own
// group makes it roll separately; see SwingHit.
void AddSwingHit(const SwingHit& hit, const OffenseStats& offense, int level,
                 const std::vector<CombatType>& types, AttackOption& attack) {
  SkillEffect lands = EffectAt(hit.base(), hit.per_level(), level);
  int lines = 0;
  HitGroup group = SwingHitGroup(hit, offense, level, types, lines);
  int casts = SwingHitCasts(hit);
  // Kept separate, like a Final Attack with its own reach, since it hits
  // enemies the attack didn't.
  if (hit.max_enemies() > 0) {
    if (attack.wide_hit_damage.empty()) {
      attack.wide_hit_damage.assign(types.size(), 0.0);
    }
    for (std::size_t i = 0; i < types.size() && i < group.damage.size(); ++i) {
      attack.wide_hit_damage[i] += group.damage[i] * casts;
    }
    for (int i = 0; i < casts; ++i) {
      attack.wide_hit_groups.push_back(group);
    }
    // The widest of them, like the Final Attack total: they belong to one
    // attack, so its reach is the furthest any of them goes.
    attack.wide_hit_enemies =
        std::max(attack.wide_hit_enemies, hit.max_enemies());
    attack.hp_recover_pct += lands.hp_recover_pct() * lines * casts;
    return;
  }
  for (std::size_t i = 0; i < types.size() && i < group.damage.size(); ++i) {
    attack.damage_per_hit[i] += group.damage[i] * casts;
  }
  // One group per strike, like the attack's own: Sword Illusion triggers five
  // explosions and each rolls separately.
  for (int i = 0; i < casts; ++i) {
    attack.groups.push_back(group);
  }
  // HP recovery on a hit is paid per line (GMS's "for every final attack that
  // lands"), unlike the attack's own, which is per cast.
  attack.hp_recover_pct += lands.hp_recover_pct() * lines * casts;
}

// The damage so far is one pulse, so add the finishing strike and restate the
// attack as a full hold. A hold that grows has two pulse strengths, so the
// total sums both; the grown pulse is stored on the hold, not in the groups,
// which are always read as "first is a pulse, the rest are the finish". Attack
// speed doesn't change the pulse rate, since it belongs to the skill.
void AddChannel(const Skill& skill, const DerivedStats& derived,
                const OffenseStats& offense, int level,
                const std::vector<CombatType>& types, double speed_factor,
                double finish_bonus, AttackOption& attack) {
  const Channel& channel = skill.channel();
  // While Fury is free a hold lasts as long as it would have anyway.
  const double cost =
      skill.fury().cost() *
      (derived.fury_cost_mult > 0.0 ? derived.fury_cost_mult : 1.0);
  const bool gauge_fed = cost > 0.0 && channel.max_pulses() <= 0;
  const int pulses = gauge_fed ? static_cast<int>(derived.max_fury / cost)
                               : channel.max_pulses();
  if (pulses <= 0 || channel.pulse_interval_ms() <= 0) {
    return;
  }
  std::vector<double> pulse = attack.damage_per_hit;
  // The attack's own HP recovery is one pulse's, like its damage, so move it to
  // the hold before the finish adds its own.
  double pulse_recover = attack.hp_recover_pct;
  attack.hp_recover_pct = 0.0;
  // Some holds end without a strike; pricing an empty one would add a group
  // that deals a floor of 1 damage per enemy.
  if (channel.has_finish()) {
    SwingHit finish = channel.finish();
    finish.mutable_base()->set_skill_pct(finish.base().skill_pct() +
                                         finish_bonus);
    AddSwingHit(finish, offense, level, types, attack);
  }
  ChannelHold& hold = attack.channel;
  hold.hp_recover_pct = pulse_recover;
  hold.pays_per_pulse = gauge_fed;
  hold.pulses = pulses;
  hold.pulse_seconds = channel.pulse_interval_ms() / 1000.0 * speed_factor;
  hold.finish_seconds = channel.finish_delay_ms() / 1000.0 * speed_factor;
  hold.min_seconds = attack.swing_seconds;
  hold.damage_taken_pct = channel.damage_taken_pct();
  // Game-scaled like every other timer here: charges refill in the same
  // stretched seconds that pulses use.
  hold.charge_seconds = channel.charge_seconds() * speed_factor;
  hold.max_charges = channel.max_charges();
  hold.pulses_per_charge = channel.pulses_per_charge();
  // The pulses that fit within the minimum hold time: the fewest a cast can be
  // released after. At least one, or the attack would be only the finish.
  hold.min_pulses =
      std::clamp(static_cast<int>((hold.min_seconds - hold.finish_seconds) /
                                  hold.pulse_seconds),
                 1, hold.pulses);
  int small = hold.pulses;
  if (channel.has_grown()) {
    int lines = 0;
    hold.grown = SwingHitGroup(channel.grown(), offense, level, types, lines);
    hold.small_pulses = std::clamp(channel.small_pulses(), 0, hold.pulses);
    small = hold.small_pulses;
  }
  for (std::size_t i = 0; i < pulse.size() && i < attack.damage_per_hit.size();
       ++i) {
    attack.damage_per_hit[i] += pulse[i] * (small - 1);
    if (i < hold.grown.damage.size()) {
      attack.damage_per_hit[i] += hold.grown.damage[i] * (hold.pulses - small);
    }
  }
  attack.swing_seconds = HoldSeconds(hold, hold.pulses);
}

// The timing and conditions a skill puts on its attack. A key-down skill fires
// at its own rate regardless of weapon speed, so it uses the neutral stage.
// Game speed still stretches every timer here, since that's the game running
// slower than GMS, not the weapon.
void AddSwingClocks(const Skill* skill, int level, const DerivedStats& derived,
                    int attack_speed, double speed_factor,
                    AttackOption& attack) {
  int delay_ms = kDefaultSwingDelayMs;
  int stage = attack_speed;
  if (skill == nullptr) {
    attack.swing_seconds = SwingIntervalSeconds(delay_ms, stage) * speed_factor;
    return;
  }
  attack.name = skill->name();
  attack.max_enemies = std::max(1, skill->max_enemies());
  if (skill->base_delay_ms() > 0) {
    delay_ms = skill->base_delay_ms();
  }
  // Attacks GMS lets the player use mid-attack play no cast animation, so the
  // recorded animation time isn't their cost. See Skill.waives_cast.
  if (skill->waives_cast()) {
    delay_ms = kWaivedCastMs;
  }
  if (skill->fixed_delay() || skill->waives_cast()) {
    stage = kUnscaledAttackSpeedStage;
  }
  attack.swing_seconds = SwingIntervalSeconds(delay_ms, stage) * speed_factor;
  attack.cooldown_seconds =
      ReducedCooldown(CooldownAt(*skill, level),
                      derived.cooldown_reduction_seconds) *
      speed_factor;
  // Game-scaled like the cooldown it reduces; otherwise a barrage on a cleared
  // map would refund more time than the cooldown was.
  attack.cooldown_refund_seconds =
      skill->cooldown_refund_seconds() * speed_factor;
  // Game-scaled, so a freeze covers the same share of the fight as in GMS.
  attack.freeze_seconds = skill->freeze_seconds() * speed_factor;
  // Game-scaled like freeze, for the same reason.
  attack.stun_seconds = skill->stun().duration_seconds() * speed_factor;
  attack.stun_lift_pct = skill->stun().final_dmg_pct();
  attack.slow_seconds = skill->slow_seconds() * speed_factor;
  attack.leech_pct = derived.leech_pct;
  if (skill->stun().chance() > 0.0) {
    attack.stun_chance = skill->stun().chance();
  }
  // An attack gets the stun bonus if it has the tag and isn't the skill that
  // stunned: GMS excludes Jupiter Thunder from its own shock.
  attack.collects_stun_lift =
      derived.stun_lift.lifted_tag != SKILL_TAG_UNSPECIFIED &&
      HasTag(skill, derived.stun_lift.lifted_tag) &&
      skill->name() != derived.stun_lift.from_skill;
  // Marks work the same way. The marking skill isn't excluded, but the angel
  // has no element, so the tag already keeps it off its own mark.
  attack.mark_seconds = skill->mark().duration_seconds() * speed_factor;
  attack.mark_lift_pct = skill->mark().final_dmg_pct();
  attack.collects_mark_lift =
      derived.mark_lift.lifted_tag != SKILL_TAG_UNSPECIFIED &&
      HasTag(skill, derived.mark_lift.lifted_tag);
  // These apply to anything that hits the mob, summon pulses included, since
  // the mob's status doesn't depend on what hits it.
  attack.scar_fd = derived.scar.final_dmg_pct;
  attack.fd_when_afflicted = derived.condition.final_dmg_pct_when_afflicted;
  attack.fd_when_controlled = derived.condition.final_dmg_pct_when_controlled;
  attack.fd_per_dot = derived.condition.final_dmg_pct_per_dot;
  attack.dot_count_cap = derived.condition.dot_count_cap;
  SkillEffect granted = EffectAt(skill->base(), skill->per_level(), level);
  attack.heal_fraction = granted.heal_pct();
  attack.pressed_when_hurt = skill->pressed_when_hurt();
  if (skill->kind() != SKILL_KIND_ATTACK) {
    return;
  }
  // Scarring and HP recovery come from the character's own attacks only, not
  // anything on its own timer: in GMS, the sword being swung scars. See
  // WithoutSwingLevers.
  attack.scar_chance = derived.scar.chance;
  attack.scar_seconds = derived.scar.seconds * speed_factor;
  attack.hp_recover_pct = granted.hp_recover_pct();
}

// The stronger opening hit some attacks land before spreading (GMS's "strikes
// one, then detonates in place"). Same character and weapon with the skill's
// other multiplier; only the target count differs, which the fight handles.
void AddLeadHit(const Skill& skill, const OffenseStats& offense, int level,
                const std::vector<CombatType>& types, AttackOption& attack) {
  if (skill.base().lead_pct() <= 0.0) {
    return;
  }
  OffenseStats lead = offense;
  lead.skill_pct =
      skill.base().lead_pct() + skill.per_level().lead_pct() * (level - 1);
  lead.lines = std::max(1, skill.lead_lines());
  // The shadow copies the opening hit like every other line. Reset because
  // lead.lines just changed.
  lead.mirror_lines = offense.mirror_lines > 0 ? lead.lines : 0;
  for (const CombatType& type : types) {
    attack.lead_damage.push_back(ExpectedAttackDamage(lead, *type.mob));
  }
  attack.lead_rolls = RollsFor(lead);
  attack.lead_enemies = std::max(1, skill.lead_enemies());
}

// Burns mark what the attack hit rather than being part of the hit, so they are
// priced here and deal damage on their own timer. Their damage is fixed when
// applied, so a burn applied under a buff keeps the buffed value.
//
// The character's own burns come first, in their own order, so every attack
// writes the same poison to the same slot. They use the plain `follow` stats,
// like Final Attacks: the poison is on the claw, not in the skill.
void AddBurns(const Skill* skill, const DerivedStats& derived,
              const SkillBonus* aimed_bonus, const OffenseStats& offense,
              const OffenseStats& follow, int level,
              const std::vector<CombatType>& types, double speed_factor,
              AttackOption& attack) {
  for (const CharacterDot& carried : derived.dots) {
    attack.dots.push_back(BurnFor(carried.dot, follow, carried.level, types,
                                  speed_factor, nullptr));
    attack.dots.back().carried = true;
    attack.dots.back().credit = carried.skill_name;
  }
  if (skill == nullptr || skill->dot().interval_seconds() <= 0.0) {
    return;
  }
  attack.dots.push_back(
      BurnFor(skill->dot(), offense, level, types, speed_factor, aimed_bonus));
  attack.dots.back().credit = skill->name();
}

// The stats for one Final Attack source. Built fresh from `carried` each time
// so one source's bonuses don't leak into the next.
OffenseStats FollowFor(const OffenseStats& carried,
                       const FinalAttackSource& source) {
  OffenseStats follow = carried;
  // The source's own boss damage, on top of the character's: Blood Money boosts
  // the coins, not the Shadower.
  follow.boss_pct = carried.boss_pct + source.boss_pct;
  follow.damage_pct = carried.damage_pct + source.damage_bonus_pct;
  // Ignore defense combines multiplicatively with the character's, as always.
  follow.ied = CombineIgnoredDefense(carried.ied, source.ied);
  follow.crit_rate = carried.crit_rate + source.crit_rate;
  follow.final_dmg_pct =
      (1.0 + carried.final_dmg_pct) * (1.0 + source.final_dmg_pct) - 1.0;
  follow.skill_pct = source.damage_pct;
  // Skill damage against non-bosses, on the source's own multiplier.
  follow.normal_skill_pct = source.normal_skill_pct;
  // Its own hit count, not the attack's: a Night Lord's mark throws three stars
  // after a four-star attack, and each of the three rolls separately.
  follow.lines = source.lines;
  return follow;
}

// Every cast of a swing, its extra hits' included: Dead Space's gates roll
// Final Attack like its slashes. Separate attacks roll their own.
int CastsWithExtraHits(const Skill& skill) {
  int casts = std::max(1, skill.casts());
  for (const SwingHit& hit : skill.extra_hit()) {
    if (!hit.separate_attacks()) {
      casts += SwingHitCasts(hit);
    }
  }
  return casts;
}

// Final Attacks come from the attack, not the skill: a plain hit at its own
// percent, priced from the plain `follow` stats without the skill's
// multiplier or lines. A source that names a tag follows only attacks with
// that tag, and each source keeps its own entry and rolls separately.
//
// A per-line source rolls `swing_lines` times: four lines knock four mesos
// loose. Shadow copies don't count as the character's lines.
void AddFinalAttacks(const Skill* skill, const DerivedStats& derived,
                     OffenseStats follow, int level, int swing_lines,
                     const std::vector<CombatType>& types, bool off_clock,
                     AttackOption& attack) {
  if (attack.held) {
    return;  // an Ascent triggers nothing
  }
  // How much of each chance this attack keeps: knocking meso loose, and
  // triggering the extra hit. See SkillEffect.meso_drop_cut and
  // final_attack_chance_cut.
  double meso_kept = 1.0;
  double follow_kept = 1.0;
  if (skill != nullptr) {
    meso_kept -= skill->base().meso_drop_cut() +
                 skill->per_level().meso_drop_cut() * (level - 1);
    meso_kept = std::max(0.0, meso_kept);
    follow_kept -= skill->base().final_attack_chance_cut() +
                   skill->per_level().final_attack_chance_cut() * (level - 1);
    follow_kept = std::max(0.0, follow_kept);
  }
  // The character's stats before any source adds to them.
  const OffenseStats carried = follow;
  for (const FinalAttackSource& source : derived.final_attacks) {
    if (off_clock && source.per_line) {
      continue;
    }
    if (source.required_tag != SKILL_TAG_UNSPECIFIED &&
        !HasTag(skill, source.required_tag)) {
      continue;
    }
    FinalAttackRoll roll;
    // The attack's reduction applies to every source; the meso reduction
    // applies only to the meso source.
    roll.chance = source.chance * follow_kept;
    if (source.per_line) {
      roll.chance *= meso_kept;
    }
    follow = FollowFor(carried, source);
    roll.count = source.per_line ? swing_lines
                 : skill != nullptr && skill->final_attack_per_cast()
                     ? CastsWithExtraHits(*skill)
                     : 1;
    roll.follows_own_clock = source.follows_own_clock;
    roll.max_enemies = source.max_enemies;
    roll.credit = source.credit;
    roll.rolls = RollsFor(follow);
    OffenseStats extra;
    if (source.extra_every > 0) {
      FinalAttackSource struck = source;
      struck.damage_pct = source.extra_pct;
      struck.lines = source.extra_lines;
      extra = FollowFor(carried, struck);
      roll.extra_every = source.extra_every;
      roll.extra_max_enemies = source.extra_max_enemies;
      roll.extra_credit = source.extra_credit;
      roll.extra_rolls = RollsFor(extra);
    }
    for (std::size_t i = 0; i < types.size(); ++i) {
      roll.damage.push_back(ExpectedAttackDamage(follow, *types[i].mob));
      if (roll.extra_every > 0) {
        roll.extra_damage.push_back(ExpectedAttackDamage(extra, *types[i].mob));
      }
    }
    if (source.max_enemies > 0) {
      attack.per_swing_final_attack_rolls.push_back(std::move(roll));
    } else {
      attack.final_attack_rolls.push_back(std::move(roll));
    }
  }
  SumFinalAttacks(attack);
}

// The strike this attack triggers on its own cooldown, priced as a separate
// attack. It isn't the character's attack, so nothing is triggered by it.
void AddSideStrike(const AttackBuildContext& ctx, const Skill& skill, int level,
                   const SkillBonus* aimed_bonus,
                   const PassiveOffense& base_passives, AttackOption& attack) {
  const SideStrike& side = skill.side_strike();
  // Uses the character's stats without skill-specific bonuses. Bonuses aimed at
  // this skill by name belong to the attack (GMS's Showdown - Reinforce doesn't
  // boost the shuriken), and the skill itself isn't passed, so its own effects
  // stay on the attack too. The strike deals only what it lists.
  OffenseStats stats = OffenseStatsFor(
      ctx.proto.job(), ctx.proto.level(), ctx.proto.allocated_stats(),
      ctx.equipped, ctx.weapon_type, nullptr, level, base_passives);
  SkillEffect thrown = EffectAt(side.base(), side.per_level(), level);
  stats.skill_pct = thrown.skill_pct();
  stats.normal_skill_pct = thrown.normal_skill_pct();
  stats.normal_pct += thrown.normal_pct();
  stats.crit_rate += thrown.crit_rate();
  if (side.takes_final_damage_boosts() && aimed_bonus != nullptr) {
    stats.final_dmg_pct =
        (1.0 + stats.final_dmg_pct) * (1.0 + aimed_bonus->final_dmg_pct) - 1.0;
  }
  stats.lines = std::max(1, side.lines());
  stats.mirror_lines = stats.lines;
  AttackOption strike;
  strike.name = side.label().empty() ? attack.name : side.label();
  strike.credit = attack.credit;
  strike.max_enemies =
      side.max_enemies() > 0 ? side.max_enemies() : attack.max_enemies;
  strike.cooldown_seconds = side.cooldown_seconds() * ctx.speed_factor;
  strike.scatter_hits = side.scatter().hits();
  strike.scatter_repeat_kept = 1.0 + side.scatter().repeat_final_dmg_pct();
  strike.scatter_hits_per_dot = side.scatter().hits_per_dot();
  strike.scatter_max_hits = side.scatter().max_hits();
  strike.scatter_max_hits_per_enemy = side.scatter().max_hits_per_enemy();
  double share =
      side.chance() > 0.0
          ? std::min(1.0, side.chance() + side.chance_per_level() * (level - 1))
          : 1.0;
  std::vector<double> once;
  for (const CombatType& type : ctx.types) {
    once.push_back(ExpectedAttackDamage(stats, *type.mob) * share);
  }
  // One group per strike, like extra hits: Mighty Mjolnir leaves a shockwave on
  // every enemy the hammer hits, and each rolls separately.
  int casts = std::max(1, side.casts());
  for (double damage : once) {
    strike.damage_per_hit.push_back(damage * casts);
  }
  for (int i = 0; i < casts; ++i) {
    strike.groups.push_back({once, RollsFor(stats)});
  }
  attack.side = std::make_shared<const AttackOption>(std::move(strike));
}

// Turns the single priced strike into the attack the skill actually makes: HP-
// based damage added to every line, how many times it lands, and how it
// scatters.
void AddCastShape(const Skill* skill, int level, const DerivedStats& derived,
                  const OffenseStats& offense, double speed_factor,
                  AttackOption& attack) {
  if (skill != nullptr) {
    // Damage based on the character's max HP is added after the formula, so no
    // multiplier affects it. Every line gets it, as GMS applies it per attack.
    double pool = (skill->base().max_hp_damage_pct() +
                   skill->per_level().max_hp_damage_pct() * (level - 1)) *
                  derived.max_hp * SkillLinesAt(*skill, level);
    for (double& damage : attack.damage_per_hit) {
      damage += pool;
    }
  }
  // The damage so far is one strike. A skill that slashes several times lands
  // it again for each, each rolling its own mastery and crits.
  int casts = skill != nullptr ? SkillCasts(*skill) : 1;
  // Strikes spaced out in time stay as one here; the fight lands it again per
  // bolt, clearing dead mobs in between. See Skill.cast_interval_ms.
  bool in_sequence = skill != nullptr && skill->cast_interval_ms() > 0;
  HitGroup strike{attack.damage_per_hit, RollsFor(offense)};
  for (int i = 0; i < (in_sequence ? 1 : casts); ++i) {
    attack.groups.push_back(strike);
  }
  if (!in_sequence) {
    for (double& damage : attack.damage_per_hit) {
      damage *= casts;
    }
  }
  if (skill == nullptr) {
    return;
  }
  attack.strikes_in_sequence = in_sequence ? std::max(1, casts) : 1;
  // Game-scaled like every other timer: game speed stretches the gap between
  // bolts as much as the attack itself.
  attack.cast_interval_seconds =
      in_sequence ? skill->cast_interval_ms() / 1000.0 * speed_factor : 0.0;
  attack.pierce_gain_pct = skill->pierce_gain_pct();
  attack.lines = SkillLinesAt(*skill, level) * (in_sequence ? 1 : casts);
  // The attack's shape stays fixed; how many hits land where is up to the
  // fight, like the opening hit's target count.
  attack.scatter_hits = skill->scatter().hits();
  attack.scatter_repeat_kept = 1.0 + skill->scatter().repeat_final_dmg_pct();
  attack.scatter_hits_per_dot = skill->scatter().hits_per_dot();
  attack.scatter_max_hits = skill->scatter().max_hits();
  attack.scatter_max_hits_per_enemy = skill->scatter().max_hits_per_enemy();
}

// A list that doesn't match the strikes is ignored (data_test checks): the
// fight reads strike i as group i.
void AddStrikeTimes(const Skill& skill, double speed_factor,
                    AttackOption& attack) {
  if (skill.strike_ms().empty() ||
      skill.strike_ms_size() != static_cast<int>(attack.groups.size())) {
    return;
  }
  for (int ms : skill.strike_ms()) {
    attack.strike_seconds.push_back(ms / 1000.0 * speed_factor);
  }
}

// A SwingHit that lands as attacks of its own: its damage, and the swing's
// Final Attacks and procs on each. One per skill; see
// SwingHit.separate_attacks.
void AddFollowUps(const Skill& skill, const DerivedStats& derived,
                  const OffenseStats& offense, const OffenseStats& follow,
                  int level, const std::vector<CombatType>& types,
                  bool off_clock, AttackOption& attack) {
  for (const SwingHit& hit : skill.extra_hit()) {
    if (!hit.separate_attacks()) {
      continue;
    }
    AttackOption one;
    one.name = hit.label().empty() ? attack.name : hit.label();
    one.credit = attack.credit;
    int lines = 0;
    HitGroup group = SwingHitGroup(hit, offense, level, types, lines);
    one.damage_per_hit = group.damage;
    one.groups.push_back(group);
    one.lines = lines;
    one.max_enemies =
        hit.max_enemies() > 0 ? hit.max_enemies() : attack.max_enemies;
    one.procs = attack.procs;
    AddFinalAttacks(&skill, derived, follow, level, lines, types, off_clock,
                    one);
    attack.follow_up = std::make_shared<AttackOption>(std::move(one));
    attack.follow_ups = SwingHitCasts(hit);
    return;
  }
}

void AddFury(const Skill& skill, const DerivedStats& derived,
             AttackOption& attack) {
  attack.fury_cost = skill.fury().cost() * derived.fury_cost_mult;
  attack.fury_per_use = skill.fury().per_use();
  const double gain = 1.0 + derived.fury_gain_pct;
  attack.fury_per_hit = skill.fury().per_enemy_hit() * gain;
  if (attack.fury_per_hit > 0.0) {
    attack.bonus_fury = derived.bonus_fury * gain;
    attack.bonus_fury_chance = derived.bonus_fury_chance;
    attack.fury_on_boss = derived.fury_on_boss * gain;
  }
}

// A combo's strike as the whole skill with its own numbers, so it keeps the
// name every boost looks for.
Skill ComboStrikeSkill(const Skill& skill, const ComboStrike& strike) {
  Skill built = skill;
  built.clear_combo_strike();
  *built.mutable_base() = strike.base();
  *built.mutable_per_level() = strike.per_level();
  built.set_lines(strike.lines());
  built.clear_lines_per_level();
  built.set_max_enemies(strike.max_enemies());
  built.set_base_delay_ms(strike.base_delay_ms());
  return built;
}

// Whether SkillEffect.attack_final_dmg_pct reaches `skill`, null for the basic
// attack.
bool TakesAttackFinalDamage(const Skill* skill, const AttackBuildMode& mode) {
  if (mode.off_clock) {
    return mode.attack_final_dmg;
  }
  return skill == nullptr || (skill->v_node() != V_NODE_KIND_COMMON &&
                              skill->v_node() != V_NODE_KIND_ARCHETYPE &&
                              skill->hexa_node() != HEXA_NODE_KIND_COMMON &&
                              skill->hexa_node() != HEXA_NODE_KIND_ARCHETYPE);
}

// One attack's damage against every mob type. `skill` is null for the basic
// attack, a plain 100% hit on one target. `ctx.equipped` is the character's
// gear plus what passives grant; the formula can't tell them apart.
AttackOption AttackFor(const AttackBuildContext& ctx, const Skill* skill,
                       int level, AttackBuildMode mode = {}) {
  AttackOption attack;
  const int attack_speed =
      mode.unscaled_speed ? kUnscaledAttackSpeedStage : ctx.attack_speed;
  AddSwingClocks(skill, level, ctx.derived, attack_speed, ctx.speed_factor,
                 attack);
  attack.credit = attack.name;
  const SkillBonus* aimed_bonus = nullptr;
  if (skill != nullptr) {
    std::map<std::string, SkillBonus>::const_iterator aimed =
        ctx.derived.skill_bonus.find(skill->name());
    if (aimed != ctx.derived.skill_bonus.end()) {
      aimed_bonus = &aimed->second;
    }
  }
  PassiveOffense base_passives = PassiveOffenseFor(ctx.derived, nullptr);
  if (mode.off_clock && !mode.mirrored) {
    base_passives.mirror_line_pct = 0.0;
  }
  if (TakesAttackFinalDamage(skill, mode)) {
    base_passives.final_dmg_pct = (1.0 + base_passives.final_dmg_pct) *
                                      (1.0 + ctx.derived.attack_final_dmg_pct) -
                                  1.0;
  }
  OffenseStats offense = OffenseStatsFor(
      ctx.proto.job(), ctx.proto.level(), ctx.proto.allocated_stats(),
      ctx.equipped, ctx.weapon_type, skill, level, base_passives, aimed_bonus,
      mode.skip_swing_fd);
  attack.damage_per_hit.reserve(ctx.types.size());
  for (const CombatType& type : ctx.types) {
    attack.damage_per_hit.push_back(ExpectedAttackDamage(offense, *type.mob));
  }
  AddCastShape(skill, level, ctx.derived, offense, ctx.speed_factor, attack);
  attack.held = skill != nullptr && skill->hexa_node() == HEXA_NODE_KIND_ASCENT;
  for (const SwingProc& proc : ctx.derived.procs) {
    if (attack.held) {
      break;
    }
    attack.procs.push_back({proc.chance, proc.damage_pct, proc.hp_recover_pct});
  }
  AddFreezeStacks(skill, ctx.derived, offense, ctx.types, attack);
  if (skill != nullptr) {
    AddLeadHit(*skill, offense, level, ctx.types, attack);
    // Two hits at once (like the hammer and its brand exploding), differing
    // only in multiplier, so each is priced separately and summed.
    for (const SwingHit& hit : skill->extra_hit()) {
      if (!hit.separate_attacks()) {
        AddSwingHit(hit, offense, level, ctx.types, attack);
      }
    }
    // Hits another skill adds to this one by name, priced separately and
    // already evaluated at the granting skill's level. See
    // SkillBoost::extra_hit.
    double finish_bonus = 0.0;
    if (aimed_bonus != nullptr) {
      finish_bonus = aimed_bonus->finish_skill_pct;
      for (const SwingHit& hit : aimed_bonus->extra_hit) {
        AddSwingHit(hit, offense, level, ctx.types, attack);
      }
      // A wound another skill adds to this one by name. Assassinate and Sonic
      // Blow don't mention it; Trickblade names them. See Wound.
      attack.wound_stacks = aimed_bonus->wound_stacks;
      attack.wound_max_stacks = aimed_bonus->wound_max_stacks;
      attack.wound_seconds = aimed_bonus->wound_seconds * ctx.speed_factor;
    }
    AddChannel(*skill, ctx.derived, offense, level, ctx.types, ctx.speed_factor,
               finish_bonus, attack);
    AddStrikeTimes(*skill, ctx.speed_factor, attack);
  }
  // The plain stats everything triggered by the attack is priced from: no
  // skill, so no multiplier or lines, and no shadow, which copies the attack
  // but not what it triggers.
  OffenseStats follow = OffenseStatsFor(
      ctx.proto.job(), ctx.proto.level(), ctx.proto.allocated_stats(),
      ctx.equipped, ctx.weapon_type, nullptr, 0, base_passives);
  follow.mirror_lines = 0;
  if (!attack.held) {
    AddBurns(skill, ctx.derived, aimed_bonus, offense, follow, level, ctx.types,
             ctx.speed_factor, attack);
  }
  AddFinalAttacks(skill, ctx.derived, follow, level,
                  skill != nullptr ? attack.lines : 1, ctx.types,
                  mode.off_clock, attack);
  if (skill != nullptr) {
    AddFollowUps(*skill, ctx.derived, offense, follow, level, ctx.types,
                 mode.off_clock, attack);
  }
  if (skill != nullptr) {
    AddFury(*skill, ctx.derived, attack);
    if (skill->invincible_cast()) {
      attack.channel.damage_taken_pct = 1.0;
    }
    for (const ComboStrike& strike : skill->combo_strike()) {
      const Skill built = ComboStrikeSkill(*skill, strike);
      attack.combo.push_back(
          std::make_shared<AttackOption>(AttackFor(ctx, &built, level, mode)));
    }
  }
  if (skill != nullptr && skill->has_side_strike()) {
    AddSideStrike(ctx, *skill, level, aimed_bonus, base_passives, attack);
  }
  return attack;
}

// Adds the mob types `spawns` puts in front of the player, each with the damage
// one of its hits deals. Types not in the mob catalog are skipped.
void AddTypes(const GameState& state,
              const google::protobuf::RepeatedPtrField<Spawn>& spawns,
              const DefenseStats& defense, double scar_enemy_attack_pct,
              CombatParams& params, const Mob* mob_override = nullptr) {
  // The same defense against a scarred (weakened) mob. Weakening effects add
  // up.
  DefenseStats scarred = defense;
  scarred.enemy_attack_pct =
      std::min(1.0, scarred.enemy_attack_pct + scar_enemy_attack_pct);
  const std::map<std::string, Mob>& mobs = state.catalogs.mobs();
  for (int index = 0; index < static_cast<int>(spawns.size()); ++index) {
    const Spawn& spawn = spawns[index];
    const Mob* mob_ptr = mob_override;
    if (mob_ptr == nullptr) {
      std::map<std::string, Mob>::const_iterator mob_it =
          mobs.find(spawn.mob());
      if (mob_it == mobs.end()) {
        continue;
      }
      mob_ptr = &mob_it->second;
    }
    CombatType type;
    type.mob = mob_ptr;
    type.spawn = index;
    type.simultaneous = SpawnCount(spawn);
    type.spots.assign(spawn.spots().begin(), spawn.spots().end());
    type.walk = spawn.walk();
    type.giant = spawn.giant();
    type.width = std::max(1, spawn.size().width());
    type.height = std::max(1, spawn.size().height());
    type.hp_dividers.assign(spawn.hp_dividers().begin(),
                            spawn.hp_dividers().end());
    for (int bar : spawn.hp_bars()) {
      type.hp_bars.push_back(static_cast<HpBarColor>(bar));
    }
    type.damage_to_player = ExpectedDamageTaken(defense, *type.mob);
    type.damage_to_player_scarred = ExpectedDamageTaken(scarred, *type.mob);
    params.types.push_back(std::move(type));
  }
  for (CombatType& sharer : params.types) {
    const std::string& named = spawns[sharer.spawn].shares_hp();
    for (int owner = 0; owner < static_cast<int>(params.types.size());
         ++owner) {
      if (!named.empty() && spawns[params.types[owner].spawn].mob() == named) {
        sharer.hp_pool = owner;
        params.types[owner].hp_pool = owner;
      }
    }
  }
}

// Whether an attack can be spent on this skill: it deals damage, or it's a cast
// with an effect we model. Anything else would use up the attack and do
// nothing.
bool Castable(const Skill& skill) {
  if (DealsDamage(skill.kind())) {
    return true;
  }
  return skill.kind() == SKILL_KIND_ACTIVE && skill.base().heal_pct() > 0.0;
}

// Whether the character has this skill at all. This doesn't mean it can be used
// as an attack: a passive with an auto-firing part still contributes to the
// fight. Castable decides whether it's also offered as an attack.
bool Available(const CharacterInstance& character, const Skill& skill,
               const std::set<std::string>& superseded, Activity activity) {
  // A replaced skill is no longer offered: Piercing Arrow II fully replaces the
  // one it upgrades.
  if (superseded.count(skill.name()) > 0) {
    return false;
  }
  // Learned levels are keyed by display name, which branches share, so check
  // which job's book this is. Use HoldsSkillFrom, not HasAdvancement, or V
  // nodes would never be usable, since common nodes belong to no advancement.
  if (!character.HoldsSkillFrom(skill, activity)) {
    return false;
  }
  if (BarredFrom(skill, activity)) {
    return false;
  }
  // Skip skills the current weapon can't use. The basic attack is always
  // available, so the character is never left with nothing.
  return SkillGearMet(character, skill, activity);
}

// The element belongs to the skill, not the caster: Spirit of Snow's blizzard
// is ice whoever summoned it, and freezes the same way. The parent's other tags
// are copied too, but don't matter for a strike like this.
void CarryElement(const Skill& skill, Skill& built) {
  *built.mutable_tags() = skill.tags();
  built.set_freeze_seconds(skill.freeze_seconds());
  if (skill.has_stun()) {
    *built.mutable_stun() = skill.stun();
  }
  if (skill.has_mark()) {
    *built.mutable_mark() = skill.mark();
  }
  if (skill.has_freeze_build()) {
    *built.mutable_freeze_build() = skill.freeze_build();
  }
  built.set_freeze_lines_per_spend(skill.freeze_lines_per_spend());
}

// An auto-firing part of a skill as a skill of its own, so the same damage code
// builds it. It keeps the parent's name, since to the player it is one skill.
Skill AutoModeSkill(const Skill& skill, const AutoMode& mode) {
  Skill built;
  built.set_name(skill.name());
  built.set_kind(SKILL_KIND_AUTO_ATTACK);
  *built.mutable_base() = mode.base();
  *built.mutable_per_level() = mode.per_level();
  built.set_max_enemies(mode.max_enemies());
  built.set_lines(mode.lines());
  CarryElement(skill, built);
  return built;
}

// The damage a skill's buff deals over time, as a skill of its own. It hits the
// same enemies as the attack, since it's the mark the attack left.
Skill BuffPulseSkill(const Skill& skill, const BuffPulse& pulse) {
  Skill built;
  built.set_name(skill.name());
  built.set_kind(SKILL_KIND_AUTO_ATTACK);
  *built.mutable_base() = pulse.base();
  *built.mutable_per_level() = pulse.per_level();
  built.set_max_enemies(pulse.max_enemies() > 0 ? pulse.max_enemies()
                                                : skill.max_enemies());
  built.set_lines(pulse.lines());
  // GMS's level steps cover the whole skill: Ascendant Shadow's IED and boss
  // damage reach its flurries too.
  *built.mutable_step() = skill.step();
  CarryElement(skill, built);
  return built;
}

// How often a pulse fires: its own interval, or the attack speed of the skill
// it's attached to.
double PulseIntervalSeconds(const BuffPulse& pulse, const SkillCatalog& skills,
                            int attack_speed, double speed_factor) {
  if (pulse.paced_by_skill_name().empty()) {
    return pulse.cast_interval_seconds() * speed_factor;
  }
  const Skill* ridden = skills.FindByName(pulse.paced_by_skill_name());
  if (ridden == nullptr) {
    return 0.0;
  }
  int delay_ms = ridden->base_delay_ms() > 0 ? ridden->base_delay_ms()
                                             : kDefaultSwingDelayMs;
  int stage = ridden->fixed_delay() ? kUnscaledAttackSpeedStage : attack_speed;
  return SwingIntervalSeconds(delay_ms, stage) * speed_factor;
}

// The turret's final shot as a skill of its own. It keeps the pulse's bonuses
// and uses its own damage, since it's the same turret (GMS lists the scroll's
// boss damage once). Values the burst lists override, like merging one proto3
// message into another.
Skill FinalStrikeSkill(const Skill& bleed, const SwingHit& burst) {
  Skill goes_out = bleed;
  goes_out.mutable_base()->clear_skill_pct();
  goes_out.mutable_per_level()->clear_skill_pct();
  goes_out.mutable_base()->MergeFrom(burst.base());
  goes_out.mutable_per_level()->MergeFrom(burst.per_level());
  goes_out.set_lines(burst.lines());
  if (burst.max_enemies() > 0) {
    goes_out.set_max_enemies(burst.max_enemies());
  }
  return goes_out;
}

GuardOption GuardFor(const HitGuard& guard, int level, double speed_factor) {
  return {guard.damage_taken_pct() +
              guard.damage_taken_pct_per_level() * (level - 1),
          guard.hits(), guard.seconds() * speed_factor,
          guard.interval_seconds() * speed_factor};
}

// The damage-dealing part of a buff, or of one of its forms: an attack on the
// buff's timer that fires only while that buff (and form) is active.
void AddBuffPulse(const AttackBuildContext& ctx, const Skill& skill,
                  const BuffPulse& pulse, int stance, int level,
                  double start_delay, AttackSet& set) {
  double interval = PulseIntervalSeconds(pulse, ctx.skills, ctx.attack_speed,
                                         ctx.speed_factor);
  if (interval <= 0.0) {
    return;
  }
  // The swing's own final damage stays off the pulse, and a mirrored pulse
  // keeps the shadow.
  const AttackBuildMode pulse_mode{/*off_clock=*/true,
                                   /*mirrored=*/pulse.mirrored(),
                                   /*skip_swing_fd=*/true,
                                   /*unscaled_speed=*/true,
                                   pulse.takes_attack_final_dmg()};
  if (pulse.fires_on_raise()) {
    start_delay -= interval;
  } else if (pulse.first_tick_seconds() > 0.0) {
    start_delay += pulse.first_tick_seconds() * ctx.speed_factor - interval;
  }
  // Everything here fires on the buff's timer rather than being an attack, so
  // nothing that triggers on attacks applies.
  auto own_clock = [&](const Skill& built) {
    AttackOption attack = AttackFor(ctx, &built, level, pulse_mode);
    attack.swing_seconds = 0.0;
    ClearSwingRiders(attack);
    return attack;
  };
  Skill bleed = BuffPulseSkill(skill, pulse);
  AttackOption wound = own_clock(bleed);
  wound.interval_seconds = interval;
  // Restore the HP recovery ClearSwingRiders removed: Darkness Aura's heal is
  // on the aura's own attack, so it's paid per pulse.
  wound.hp_recover_pct = pulse.base().hp_recover_pct() +
                         pulse.per_level().hp_recover_pct() * (level - 1);
  wound.strikes_per_pulse = std::max(1, pulse.casts());
  wound.max_pulses = pulse.max_pulses();
  wound.fury_per_use = pulse.fury();
  if (pulse.has_final_strike() && wound.max_pulses <= 0) {
    constexpr double kTickEpsilon = 1e-9;
    const double first = pulse.first_tick_seconds() > 0.0
                             ? pulse.first_tick_seconds()
                             : pulse.cast_interval_seconds();
    wound.max_pulses =
        1 + static_cast<int>((BuffSecondsAt(skill.buff(), level) - first) /
                                 pulse.cast_interval_seconds() +
                             kTickEpsilon);
  }
  wound.needs_buff_stance = stance;
  wound.start_delay_seconds = start_delay;
  // The escalating forms of a stacking poison: one per stack, each the full
  // strike, so each rolls its own mastery and crits.
  double step = pulse.skill_pct_per_repeat() +
                pulse.skill_pct_per_repeat_per_level() * (level - 1);
  for (int repeat = 1; repeat <= pulse.max_repeats() && step > 0.0; ++repeat) {
    Skill stronger = bleed;
    stronger.mutable_base()->set_skill_pct(bleed.base().skill_pct() +
                                           step * repeat);
    wound.repeats.push_back(
        std::make_shared<const AttackOption>(own_clock(stronger)));
  }
  wound.final_repeat_strike = pulse.final_repeat_strike();
  if (pulse.has_draw()) {
    const PulseDraw& draw = pulse.draw();
    DrawOption drawn;
    drawn.recover_pct =
        draw.recover_pct() + draw.recover_pct_per_level() * (level - 1);
    drawn.guard = GuardFor(draw.guard(), level, ctx.speed_factor);
    drawn.blanks = draw.blank_label().empty() ? 0 : 1;
    wound.draw = std::make_shared<const DrawOption>(drawn);
  }
  if (pulse.lone_skill_pct() > 0.0) {
    Skill lone = bleed;
    lone.mutable_base()->set_skill_pct(pulse.lone_skill_pct());
    lone.mutable_per_level()->set_skill_pct(pulse.lone_skill_pct_per_level());
    wound.lone_target = std::make_shared<const AttackOption>(own_clock(lone));
  }
  // One extra line of the rain, built as a single-line strike so the fight can
  // land as many as the attack earned, each rolling separately.
  if (pulse.lines_per_extra_enemy() > 0 && pulse.max_extra_lines() > 0) {
    Skill one = bleed;
    one.set_lines(1);
    wound.extra_line = std::make_shared<const AttackOption>(own_clock(one));
    wound.lines_per_extra_enemy = pulse.lines_per_extra_enemy();
    wound.max_extra_lines = pulse.max_extra_lines();
  }
  // The turret's final strike as the scroll bursts. It lands with the last
  // tick, not an interval later, since by then the buff has ended.
  if (pulse.has_final_strike()) {
    const SwingHit& burst = pulse.final_strike();
    AttackOption last = own_clock(FinalStrikeSkill(bleed, burst));
    last.strikes_per_pulse = SwingHitCasts(burst);
    wound.final_strike = std::make_shared<const AttackOption>(std::move(last));
  }
  set.auto_attacks.push_back(std::move(wound));
  // Stars each tick throws regardless of crowd size. A separate attack rather
  // than extra lines on the volley, since the volley scales with the crowd
  // while these are worth the same against a lone boss.
  if (pulse.fixed_strikes().hits() > 0) {
    Skill fixed = bleed;
    fixed.set_lines(1);
    *fixed.mutable_scatter() = pulse.fixed_strikes();
    AttackOption strikes = own_clock(fixed);
    strikes.interval_seconds = interval;
    strikes.max_pulses = pulse.max_pulses();
    strikes.needs_buff_stance = stance;
    strikes.start_delay_seconds = start_delay;
    set.auto_attacks.push_back(std::move(strikes));
  }
}

// Adds any auto-firing parts of a skill alongside its normal attack. Most
// skills have none.
void AddAutoModes(const AttackBuildContext& ctx, const Skill& skill, int level,
                  AttackSet& set) {
  for (const AutoMode& mode : skill.auto_mode()) {
    if (mode.cast_interval_seconds() <= 0.0 && mode.attacks_per_cast() <= 0) {
      continue;
    }
    const AttackBuildMode off_clock_mode{/*off_clock=*/true, /*mirrored=*/false,
                                         /*skip_swing_fd=*/false,
                                         /*unscaled_speed=*/true,
                                         mode.takes_attack_final_dmg()};
    Skill built = AutoModeSkill(skill, mode);
    // Attack speed doesn't apply: this fires on its own interval, which weapon
    // speed doesn't affect.
    AttackOption attack = AttackFor(ctx, &built, level, off_clock_mode);
    attack.swing_seconds = 0.0;  // not an attack, so never charged
    ClearSwingRiders(attack);    // swing-triggered effects don't apply
    attack.strikes_per_pulse = std::max(1, mode.casts());
    attack.silent_while_buff = mode.silent_while_buff_stands();
    // Triggered by the character's attacks rather than by time, so it goes in
    // the list the fight credits landed attacks to.
    if (mode.attacks_per_cast() > 0) {
      attack.attacks_per_cast = mode.attacks_per_cast();
      set.triggered_attacks.push_back(std::move(attack));
      continue;
    }
    attack.interval_seconds = mode.cast_interval_seconds() * ctx.speed_factor;
    set.auto_attacks.push_back(std::move(attack));
  }
  // The opening fires first, so the buff's own pulse starts once its ticks
  // are spent.
  const BuffPulse& opening = skill.buff().opening_pulse();
  double opened = 0.0;
  if (Pulses(opening) && opening.max_pulses() > 0) {
    AddBuffPulse(ctx, skill, opening, -1, level, 0.0, set);
    opened = opening.max_pulses() * PulseIntervalSeconds(opening, ctx.skills,
                                                         ctx.attack_speed,
                                                         ctx.speed_factor);
  }
  AddBuffPulse(ctx, skill, skill.buff().pulse(), -1, level, opened, set);
  for (const BuffPulse& extra : skill.buff().extra_pulse()) {
    AddBuffPulse(ctx, skill, extra, -1, level, 0.0, set);
  }
  // A buff with forms has one pulse per form. All are listed, and only the form
  // the cast raised fires, which needs_buff_stance controls.
  for (int i = 0; i < skill.buff().stance_size(); ++i) {
    AddBuffPulse(ctx, skill, skill.buff().stance(i).pulse(), i, level, 0.0,
                 set);
  }
}

}  // namespace

// What the rest of the job book gives one skill: extra lines, reach, trigger
// rate, and cooldown reduction.
struct SkillBoosts {
  int lines = 0;
  // Extra lines on each of its additional hits (the opening hit and every extra
  // hit), which are priced separately from its main lines.
  int extra_hit_lines = 0;
  int max_enemies = 0;
  int attacks_per_cast = 0;
  // The fraction of the cooldown left, so two reductions combine
  // multiplicatively like ignore defense. 1.0 means no reduction.
  double cooldown_left = 1.0;
  // Seconds off the cooldown, taken before the share above.
  double cooldown_cut_seconds = 0.0;
  // Strikes added to Skill.casts.
  int casts = 0;
  // What the book adds to the skill's buff: duration, shield hits, and damage
  // reduction against hits the shield can't block.
  double buff_duration_seconds = 0.0;
  double shield_hits = 0.0;
  double shield_boss_damage_taken_pct = 0.0;
  // What its Fury cost is multiplied by.
  double fury_cost_left = 1.0;
  // Auto modes, by label, that another skill replaces. See
  // SkillBoost.drops_auto_mode.
  std::set<std::string> dropped_auto_modes;
};

// The part of the book no buff changes, read once for all of a fight's attack
// sets.
struct LearnedBook {
  struct Entry {
    const Skill* skill = nullptr;
    int level = 0;
    // Whether it can be offered at all; see Available.
    bool available = false;
    // `skill` with the book's boosts applied (see Boosted): `skill` itself, or
    // a copy in `own`. Made once here, since every buff combination's attack
    // set is built from it.
    const Skill* swung = nullptr;
  };
  Activity activity = Activity::kFarming;
  int bonus = 0;
  std::map<std::string, SkillBoosts> boosts;
  // The catalog, for the skills a pulse is paced by.
  SkillCatalog skills;
  // Every skill with a level, in book order.
  std::vector<Entry> learned;
  // Boosted skill copies that `learned` points at instead of the catalog's. A
  // deque, so adding one never moves another.
  std::deque<Skill> own;
};

namespace {

// Every such bonus, summed and keyed by the skill it targets. Collected up
// front because the granting skill may come after the one it boosts, and every
// attack is built with all bonuses already applied.
std::map<std::string, SkillBoosts> BoostsByTarget(
    const CharacterInstance& character, const SkillCatalog& skills, int bonus,
    Activity activity = Activity::kFarming) {
  std::map<std::string, SkillBoosts> by_target;
  const BoostHeirs& heirs = skills.boost_heirs();
  for (const Skill* skill_ptr : skills.boost_for_job(character.proto().job())) {
    const Skill& skill = *skill_ptr;
    // Learned levels are keyed by display name, which branches share, so only
    // the character's own book grants anything. Asks the character, not the
    // advancement, since V nodes belong to no book.
    if (!character.HoldsSkillFrom(skill, activity)) {
      continue;
    }
    int learned = EffectiveSkillLevel(character, skill, bonus, activity);
    if (learned <= 0) {
      continue;
    }
    for (const SkillBoost& boost : skill.boost()) {
      // Skip bonuses the granting skill hasn't reached yet, like the extra
      // enemy a boost node's Lv20 tier adds.
      if (learned < boost.min_level()) {
        continue;
      }
      int enemies = boost.max_enemies() +
                    WholeValue(boost.max_enemies_per_level() * (learned - 1));
      // Empowered forms use their own name, so bonuses that reach them are
      // filed there. See BoostTargetNames.
      for (const std::string& name : BoostTargetNames(boost, heirs)) {
        SkillBoosts& into = by_target[name];
        into.lines += boost.lines();
        into.extra_hit_lines += boost.extra_hit_lines();
        into.max_enemies += enemies;
        into.cooldown_left *= 1.0 - boost.cooldown_pct();
        into.fury_cost_left *= 1.0 - boost.fury_cost_cut();
        if (boost.cooldown_levels_per_second() > 0) {
          into.cooldown_cut_seconds +=
              (learned + boost.cooldown_levels_per_second() - 1) /
              boost.cooldown_levels_per_second();
        }
        if (boost.levels_per_cast() > 0) {
          into.casts +=
              (learned + boost.levels_per_cast() - 1) / boost.levels_per_cast();
        }
        into.buff_duration_seconds += boost.buff_duration_seconds();
        into.shield_hits += boost.shield_hits();
        into.shield_boss_damage_taken_pct +=
            boost.shield_boss_damage_taken_pct();
        into.dropped_auto_modes.insert(boost.drops_auto_mode().begin(),
                                       boost.drops_auto_mode().end());
        // Trigger rates replace rather than add, so the faster one wins.
        if (boost.attacks_per_cast() > 0 &&
            (into.attacks_per_cast == 0 ||
             boost.attacks_per_cast() < into.attacks_per_cast)) {
          into.attacks_per_cast = boost.attacks_per_cast();
        }
      }
    }
  }
  return by_target;
}

const Skill& Boosted(const Skill& skill, int level,
                     const std::map<std::string, SkillBoosts>& boosts,
                     Skill& scratch);

LearnedBook LearnBook(const CharacterInstance& character,
                      const SkillCatalog& skills, Activity activity) {
  LearnedBook book;
  book.activity = activity;
  book.skills = skills;
  book.bonus = BonusSkillLevels(character, skills);
  book.boosts = BoostsByTarget(character, skills, book.bonus, activity);
  std::set<std::string> superseded =
      DormantSkillNames(character, skills, book.bonus, activity);
  const Job job = character.proto().job();
  for (const SkillCatalog::JobSkill& entry : skills.for_job(job)) {
    const Skill* raw = entry.raw;
    int level = EffectiveSkillLevel(character, *raw, book.bonus, activity);
    if (level <= 0) {
      continue;
    }
    const bool avail =
        Available(character, raw->line_held() ? *raw : *entry.for_job,
                  superseded, activity);
    book.learned.push_back(LearnedBook::Entry{entry.for_job, level, avail});
  }
  for (LearnedBook::Entry& entry : book.learned) {
    book.own.emplace_back();
    entry.swung =
        &Boosted(*entry.skill, entry.level, book.boosts, book.own.back());
    if (entry.swung != &book.own.back()) {
      book.own.pop_back();
    }
  }
  return book;
}

// `skill` with the job book's bonuses applied. Its per-level line count is
// resolved at `level` first, so granted lines are added on top rather than
// scaled again. Empowered forms come through here under their own name.
const Skill& Boosted(const Skill& skill, int level,
                     const std::map<std::string, SkillBoosts>& boosts,
                     Skill& scratch) {
  std::map<std::string, SkillBoosts>::const_iterator it =
      boosts.find(skill.name());
  if (it == boosts.end()) {
    return skill;
  }
  scratch = skill;
  scratch.set_lines(SkillLinesAt(skill, level) + it->second.lines);
  scratch.clear_lines_per_level();
  scratch.set_max_enemies(std::max(1, skill.max_enemies()) +
                          it->second.max_enemies);
  // A buff nobody swings reaches only through its pulse.
  if (skill.kind() == SKILL_KIND_ACTIVE &&
      skill.buff().pulse().max_enemies() > 0) {
    scratch.mutable_buff()->mutable_pulse()->set_max_enemies(
        skill.buff().pulse().max_enemies() + it->second.max_enemies);
  }
  // Additional hits each gain the extra lines too. The opening hit only counts
  // if the skill has one, since lead_lines means nothing without it.
  if (it->second.extra_hit_lines > 0) {
    if (skill.base().lead_pct() > 0.0) {
      scratch.set_lead_lines(std::max(1, skill.lead_lines()) +
                             it->second.extra_hit_lines);
    }
    for (SwingHit& hit : *scratch.mutable_extra_hit()) {
      hit.set_lines(std::max(1, hit.lines()) + it->second.extra_hit_lines);
    }
  }
  for (ComboStrike& strike : *scratch.mutable_combo_strike()) {
    strike.set_lines(std::max(1, strike.lines()) + it->second.lines);
    strike.set_max_enemies(std::max(1, strike.max_enemies()) +
                           it->second.max_enemies);
  }
  if (skill.fury().cost() > 0.0) {
    scratch.mutable_fury()->set_cost(skill.fury().cost() *
                                     it->second.fury_cost_left);
  }
  if (it->second.attacks_per_cast > 0) {
    scratch.set_attacks_per_cast(it->second.attacks_per_cast);
  }
  if (!it->second.dropped_auto_modes.empty()) {
    scratch.clear_auto_mode();
    for (const AutoMode& mode : skill.auto_mode()) {
      if (it->second.dropped_auto_modes.count(mode.label()) == 0) {
        *scratch.add_auto_mode() = mode;
      }
    }
  }
  if (it->second.casts > 0) {
    scratch.set_casts(SkillCasts(skill) + it->second.casts);
    scratch.set_base_delay_ms(skill.base_delay_ms() +
                              skill.cast_interval_ms() * it->second.casts);
  }
  // Scale the whole per-level cooldown so the reduction is the same share at
  // every level; CooldownAt then reads the scaled copy normally.
  scratch.set_cooldown_seconds(skill.cooldown_seconds() -
                               it->second.cooldown_cut_seconds);
  if (it->second.cooldown_left < 1.0) {
    scratch.set_cooldown_seconds(scratch.cooldown_seconds() *
                                 it->second.cooldown_left);
    scratch.set_cooldown_seconds_per_level(skill.cooldown_seconds_per_level() *
                                           it->second.cooldown_left);
  }
  return scratch;
}

// Credits a form or stored attack to the skill it belongs to, along with the
// burns it applies. Burns the character carries keep their own skill.
void CreditTo(const std::string& skill, AttackOption& attack) {
  attack.credit = skill;
  for (DotApplication& dot : attack.dots) {
    if (!dot.carried) {
      dot.credit = skill;
    }
  }
  for (std::shared_ptr<const AttackOption>& strike : attack.combo) {
    AttackOption credited = *strike;
    CreditTo(skill, credited);
    strike = std::make_shared<const AttackOption>(std::move(credited));
  }
}

// An empowered form as a skill of its own. Unlike an auto-firing part, it gets
// its own name: it's a different attack and must not get the permanent bonus
// its parent gives the normal one. See SkillBoost::reach.
Skill EmpoweredSkill(const Skill& skill, const EmpoweredForm& upgrade,
                     const std::string& target, SkillKind kind, int reach) {
  Skill form;
  form.set_name(EmpoweredSkillName(target));
  // Uses the kind of the attack it replaces, not the granting skill's: the
  // grant is often a passive, and a form replacing a pulse is itself a pulse.
  form.set_kind(kind);
  *form.mutable_base() = upgrade.base();
  *form.mutable_per_level() = upgrade.per_level();
  // A form with no reach of its own reaches as far as the attack it replaces:
  // Mist Eruption triggers the mist exactly where the mist is.
  form.set_max_enemies(upgrade.max_enemies() > 0 ? upgrade.max_enemies()
                                                 : reach);
  form.set_lines(upgrade.lines());
  *form.mutable_extra_hit() = upgrade.extra_hit();
  // The form is the same arrow, upgraded, so it gets the same pierce bonus.
  form.set_pierce_gain_pct(skill.pierce_gain_pct());
  return form;
}

// A wound's heavier form: its own multiplier, reach and hits, with its own name
// so the damage log and display can tell the attacks apart.
Skill WoundFormSkill(const Skill& skill, const WoundForm& form) {
  Skill built;
  built.set_name(form.label().empty() ? skill.name() : form.label());
  built.set_kind(skill.kind());
  *built.mutable_base() = form.base();
  *built.mutable_per_level() = form.per_level();
  built.set_max_enemies(form.max_enemies());
  built.set_lines(form.lines());
  built.set_casts(form.casts());
  built.set_base_delay_ms(form.base_delay_ms());
  built.set_cooldown_seconds(form.cooldown_seconds());
  *built.mutable_required_equip_type() = skill.required_equip_type();
  return built;
}

// Attaches the form the fight uses instead of the normal attack while a wound
// is at max stacks. Built here directly, unlike empowered forms, since it
// always belongs to the skill that lists it.
void AttachWoundForm(const AttackBuildContext& ctx, const Skill& skill,
                     int learned, AttackOption& attack) {
  const Wound& wound = skill.wound();
  if (wound.max_stacks() <= 0 || !wound.has_form()) {
    return;
  }
  Skill form = WoundFormSkill(skill, wound.form());
  attack.wound_max_stacks = wound.max_stacks();
  AttackOption heavier = AttackFor(ctx, &form, learned);
  CreditTo(skill.name(), heavier);
  attack.wound_form = std::make_shared<AttackOption>(std::move(heavier));
}

// Attaches `skill`'s empowered form to every attack it upgrades. The form
// replaces the attack, so it keeps its timing: an animation for an attack, and
// none for a summon, which keeps the timer it replaced.
void AttachEmpoweredForm(const AttackBuildContext& ctx, const Skill& skill,
                         const EmpoweredForm& upgrade, int learned,
                         SkillKind kind,
                         const std::map<std::string, SkillBoosts>& boosts,
                         std::vector<AttackOption>& into) {
  // If no target is named, it upgrades its own skill's attack.
  const std::string& target =
      upgrade.skill_name().empty() ? skill.name() : upgrade.skill_name();
  for (AttackOption& attack : into) {
    // A timed form has no count to run on a summon's clock.
    if (attack.name != target ||
        (upgrade.cooldown_seconds() > 0.0 && attack.interval_seconds > 0.0)) {
      continue;
    }
    Skill form =
        EmpoweredSkill(skill, upgrade, attack.name, kind, attack.max_enemies);
    // A mode of the attack itself takes the attack's name while it is built,
    // so it gets every bonus the attack gets.
    const bool mode = !upgrade.label().empty();
    if (mode) {
      form.set_name(attack.name);
    }
    const bool own_delay =
        upgrade.base_delay_ms() > 0 && attack.interval_seconds <= 0.0;
    if (own_delay) {
      form.set_base_delay_ms(upgrade.base_delay_ms());
      form.set_fixed_delay(skill.fixed_delay());
    }
    // Apply the book's bonuses filed under the form's own name.
    Skill boosted;
    const Skill& swung = Boosted(form, learned, boosts, boosted);
    std::shared_ptr<AttackOption> swing =
        std::make_shared<AttackOption>(AttackFor(
            ctx, &swung, learned,
            AttackBuildMode{/*off_clock=*/kind == SKILL_KIND_AUTO_ATTACK}));
    if (!own_delay) {
      swing->swing_seconds = attack.swing_seconds;
    }
    if (mode) {
      swing->name = upgrade.label();
    }
    CreditTo(attack.credit, *swing);
    // Final Attacks follow the character's attacks, and a summon pulse isn't
    // one, so a form replacing a pulse can't have them either.
    if (attack.interval_seconds > 0.0) {
      ClearSwingRiders(*swing);
    }
    attack.empowered_every = upgrade.casts_per_trigger();
    attack.empowered_cooldown_seconds =
        upgrade.cooldown_seconds() * ctx.speed_factor;
    attack.brands_enemies = upgrade.brands_each_enemy();
    attack.empowered = swing;
  }
}

// A second pass after every attack is built, since a skill's form may target
// another skill by name before that skill is built.
void AddEmpoweredForms(const AttackBuildContext& ctx, const LearnedBook& book,
                       AttackSet& set) {
  for (const LearnedBook::Entry& entry : book.learned) {
    const Skill& skill = *entry.skill;
    int learned = entry.level;
    if (skill.empowered_form_size() == 0) {
      continue;
    }
    for (const EmpoweredForm& upgrade : skill.empowered_form()) {
      if (upgrade.casts_per_trigger() <= 0 &&
          upgrade.cooldown_seconds() <= 0.0) {
        continue;
      }
      AttachEmpoweredForm(ctx, skill, upgrade, learned, SKILL_KIND_ATTACK,
                          book.boosts, set.attacks);
      AttachEmpoweredForm(ctx, skill, upgrade, learned, SKILL_KIND_AUTO_ATTACK,
                          book.boosts, set.auto_attacks);
    }
  }
}

// The attack a buff loads, as a skill of its own. Named after the magazine's
// label, which the fight uses to find it and bonuses are filed under.
Skill MagazineSkill(const Skill& skill, const Magazine& magazine) {
  Skill loaded;
  loaded.set_name(magazine.label());
  loaded.set_kind(SKILL_KIND_ATTACK);
  loaded.set_base_delay_ms(magazine.base_delay_ms());
  loaded.set_max_enemies(magazine.max_enemies());
  loaded.set_lines(magazine.lines());
  loaded.set_casts(magazine.casts());
  *loaded.mutable_scatter() = magazine.scatter();
  *loaded.mutable_base() = magazine.base();
  *loaded.mutable_per_level() = magazine.per_level();
  // Weapon requirements and tags come from the skill that loads it: it's one
  // press of the same button, so the same things trigger Final Attacks.
  *loaded.mutable_required_equip_type() = skill.required_equip_type();
  *loaded.mutable_tags() = skill.tags();
  *loaded.mutable_combo_strike() = magazine.combo_strike();
  if (magazine.has_fury()) {
    *loaded.mutable_fury() = magazine.fury();
  }
  return loaded;
}

// Attaches a stored attack to every attack that fires it, and returns whether
// any does. `at` is where its charges are counted: one shared pool, however
// many attacks use it.
bool HangLoad(const Magazine& magazine, AttackOption& load, AttackSet& set) {
  int at = static_cast<int>(set.attacks.size());
  // Start at 1: the basic attack isn't a skill and doesn't fire stored attacks.
  // If it did, the fight would pick it just to burn through them.
  for (int i = 1; i < at; ++i) {
    // Another skill's stored attack isn't a regular attack either.
    if (set.attacks[i].charges > 0) {
      continue;
    }
    if (!magazine.spent_by_every_swing() &&
        set.attacks[i].name != magazine.spent_by_skill_name()) {
      continue;
    }
    load.spent_by_attack = i;
    // It fires as part of that attack rather than costing its own, so it takes
    // exactly the attack's time.
    load.swing_seconds = set.attacks[i].swing_seconds;
    set.attacks[i].loaded = std::make_shared<AttackOption>(load);
    set.attacks[i].loaded_attack = at;
  }
  return load.spent_by_attack >= 0;
}

// Adds one attack for each learned buff that loads one. A separate pass because
// the skill with the magazine is a buff, which AddAttacks has already skipped.
void AddMagazines(const AttackBuildContext& ctx, const LearnedBook& book,
                  AttackSet& set) {
  for (const LearnedBook::Entry& entry : book.learned) {
    const Skill& skill = *entry.skill;
    const Magazine& magazine = skill.buff().magazine();
    int learned = entry.level;
    if (magazine.charges() <= 0) {
      continue;
    }
    Skill loaded = MagazineSkill(skill, magazine);
    Skill boosted;
    const Skill& swung = Boosted(loaded, learned, book.boosts, boosted);
    AttackOption attack = AttackFor(ctx, &swung, learned);
    CreditTo(skill.name(), attack);
    attack.charges = magazine.charges();
    attack.charges_per_swing = std::max(1, magazine.charges_per_swing());
    attack.recharge_seconds = magazine.recharge_seconds() * ctx.speed_factor;
    attack.recharge_max = magazine.recharge_max();
    // A stored attack nothing else fires is its own button. One that another
    // attack fires stays in the list, where its charges are counted, but is
    // attached to the attacks that fire it and never chosen directly.
    if (magazine.spent_by_skill_name().empty() &&
        !magazine.spent_by_every_swing()) {
      set.attacks.push_back(std::move(attack));
      continue;
    }
    // Nobody has a skill that fires it, and leaving it in the list would let
    // the fight choose it directly.
    if (!HangLoad(magazine, attack, set)) {
      continue;
    }
    set.attacks.push_back(std::move(attack));
  }
}

// Removes a cast's damage. With no multiplier, the formula priced it as a basic
// attack, which a cast must not deal; and a cast that deals no damage hits
// nothing, so nothing triggers from it.
void MakeCastHarmless(AttackOption& attack) {
  std::fill(attack.damage_per_hit.begin(), attack.damage_per_hit.end(), 0.0);
  attack.groups.clear();
  attack.lead_damage.clear();
  ClearSwingRiders(attack);
  ClearFinalAttacks(attack);
}

// Files a skill that runs on its own timer under what the timer counts: landed
// attacks, Freeze Stacks spent, or seconds.
void FileAutoAttack(const Skill& swung, double speed_factor,
                    AttackOption& attack, AttackSet& set) {
  attack.swing_seconds = 0.0;  // not an attack, so never charged
  ClearSwingRiders(attack);    // swing-triggered effects don't apply
  if (swung.attacks_per_cast() > 0 || swung.freeze_spent_per_cast() > 0) {
    attack.attacks_per_cast = swung.attacks_per_cast();
    attack.freeze_spent_per_cast = swung.freeze_spent_per_cast();
    set.triggered_attacks.push_back(std::move(attack));
    return;
  }
  // A skill with no interval would fire every step, so naming neither is read
  // as "never fires" rather than "fires constantly".
  if (swung.cast_interval_seconds() <= 0.0) {
    return;
  }
  attack.interval_seconds = swung.cast_interval_seconds() * speed_factor;
  set.auto_attacks.push_back(std::move(attack));
}

// Every attack the character could use, basic attack first. Skills on their
// own timer go to auto_attacks instead. Passives apply to whichever attack is
// chosen, so each gets the full `ctx.derived`.
void AddAttacks(const AttackBuildContext& ctx, const LearnedBook& book,
                AttackSet& set) {
  set.attacks.reserve(book.learned.size() + 1);
  set.auto_attacks.reserve(8);
  set.triggered_attacks.reserve(4);
  set.attacks.push_back(AttackFor(ctx, nullptr, 0));
  for (const LearnedBook::Entry& entry : book.learned) {
    if (!entry.available) {
      continue;
    }
    int learned = entry.level;
    // Lines and reach other skills grant this one were applied before building
    // anything, so everything below sees one skill.
    const Skill& swung = *entry.swung;
    AddAutoModes(ctx, swung, learned, set);
    // Skills that can't be used as an attack stop here. Their auto-firing parts
    // were already added, which is all an aura does.
    if (!Castable(swung)) {
      continue;
    }
    // Everything below uses `swung`, not `skill`, or a bonus that changed the
    // trigger would be lost.
    AttackOption attack = AttackFor(
        ctx, &swung, learned,
        AttackBuildMode{/*off_clock=*/swung.kind() == SKILL_KIND_AUTO_ATTACK});
    if (attack.heal_fraction > 0.0) {
      MakeCastHarmless(attack);
    }
    if (swung.kind() != SKILL_KIND_AUTO_ATTACK) {
      // How much this attack counts toward skills triggered by landed attacks.
      // Unset means 1, a normal attack.
      if (swung.hits_per_attack_count() > 1) {
        attack.count_weight = 1.0 / swung.hits_per_attack_count();
      }
      AttachWoundForm(ctx, swung, learned, attack);
      set.attacks.push_back(std::move(attack));
      continue;
    }
    FileAutoAttack(swung, ctx.speed_factor, attack, set);
  }
}

// The character's attack speed stage: job and weapon, plus passives, capped at
// the soft cap and then beyond it where allowed. Computed per attack set, since
// buffs can add to it.
int AttackSpeedStageFor(const CharacterInstance& character,
                        AttackSpeed weapon_attack_speed,
                        const DerivedStats& derived) {
  return AttackSpeedStage(
      BaseAttackSpeedStage(character.proto().job(), weapon_attack_speed),
      derived.attack_speed_bonus, derived.uncapped_attack_speed_bonus);
}

// Gives each burn its own slot so two never overwrite each other. `shared` is
// how many the character carries, rather than any one attack. Numbered in
// attack order, the same in every buff combination, so a slot always means the
// same burn. Every kind of attack is numbered; one without a slot would be
// silently dropped by the fight.
void NumberDots(AttackSet& set, int shared) {
  int next = shared;
  auto number = [&next](AttackOption& attack) {
    // A carried burn is the same burn wherever it's applied from, so it keeps
    // its slot among the character's burns.
    int carried = 0;
    for (DotApplication& burn : attack.dots) {
      burn.slot = burn.carried ? carried++ : next++;
    }
  };
  std::vector<std::vector<AttackOption>*> lists = {
      &set.attacks, &set.auto_attacks, &set.triggered_attacks};
  for (std::vector<AttackOption>* list : lists) {
    for (AttackOption& attack : *list) {
      number(attack);
      // The forms that take its place.
      for (std::shared_ptr<const AttackOption>* form :
           {&attack.empowered, &attack.wound_form}) {
        if (*form != nullptr && !(*form)->dots.empty()) {
          AttackOption copy = **form;
          number(copy);
          *form = std::make_shared<AttackOption>(std::move(copy));
        }
      }
    }
  }
  for (AttackOption& attack : set.attacks) {
    for (std::shared_ptr<const AttackOption>& strike : attack.combo) {
      AttackOption copy = *strike;
      number(copy);
      strike = std::make_shared<AttackOption>(std::move(copy));
    }
  }
  // An attack that fires a load holds its own copy of it, made before this.
  for (AttackOption& attack : set.attacks) {
    if (attack.loaded != nullptr &&
        !set.attacks[attack.loaded_attack].dots.empty()) {
      AttackOption load = *attack.loaded;
      load.dots = set.attacks[attack.loaded_attack].dots;
      attack.loaded = std::make_shared<AttackOption>(std::move(load));
    }
  }
}

// Everything the character can attack with under one set of stats: their own,
// or with some buffs active. `wearer` is whose gear the swings are priced with
// (the character, or a stripped/sealed snapshot such as PriceAscentsBare or
// Liberation's sealed missions).
AttackSet BuildAttackSet(const CharacterInstance& wearer,
                         const LearnedBook& book, const DerivedStats& derived,
                         EquipType weapon_type, AttackSpeed weapon_attack_speed,
                         double speed_factor,
                         const std::vector<CombatType>& types) {
  const EquipStats total_stats = TotalEquipStats(wearer, derived);
  const AttackBuildContext ctx{
      wearer.proto(), total_stats,
      derived,        book.skills,
      weapon_type,    AttackSpeedStageFor(wearer, weapon_attack_speed, derived),
      speed_factor,   types,
  };
  AttackSet set;
  AddAttacks(ctx, book, set);
  AddMagazines(ctx, book, set);
  AddEmpoweredForms(ctx, book, set);
  NumberDots(set, static_cast<int>(derived.dots.size()));
  set.freeze_cap = derived.freeze.cap;
  return set;
}

// The index of `name`'s attack, or -1. Uses the unbuffed set, which has the
// same order as every buffed one.
int AttackNamed(const std::vector<AttackOption>& attacks,
                const std::string& name) {
  for (int i = 0; i < static_cast<int>(attacks.size()); ++i) {
    if (attacks[i].name == name && attacks[i].swing_seconds > 0.0) {
      return i;
    }
  }
  return -1;
}

// How many party members, including the character, have `skill`. Party-shared
// buffs divide their cooldown by this; see Buff::party_shared.
int PartyHolders(const CharacterInstance& character,
                 absl::Span<const CharacterInstance> party,
                 const Skill& skill) {
  int holders = 1;
  for (const CharacterInstance& ally : party) {
    if (ally.skill_level(skill) > 0) {
      ++holders;
    }
  }
  return holders;
}

// Buff Duration applies to every buff except V and HEXA nodes: GMS marks all
// of those notIncBuffDuration, so we check the node kind rather than marking
// each file. The base from constants.h is added here rather than to the stats,
// so nodes skip it too.
double BuffDurationFor(const Skill& skill, double buff_duration_pct) {
  return skill.v_node() == V_NODE_KIND_UNSPECIFIED &&
                 skill.hexa_node() == HEXA_NODE_KIND_UNSPECIFIED
             ? kBaseBuffDuration + buff_duration_pct
             : 0.0;
}

// One buff's duration and shield after job book bonuses. Seconds from Hyper
// skills are added before Buff Duration scales the total, since it's one
// duration no matter how many sources add to it.
BuffOption BuffClockFor(const Buff& buff, int level, const SkillBoosts& boost,
                        double buff_duration_pct, double speed_factor,
                        int stage) {
  BuffOption option;
  // Buff Duration lengthens the buff, not its cooldown, which is why it's worth
  // having even though it grants nothing itself.
  option.duration_seconds =
      (BuffSecondsAt(buff, level) + boost.buff_duration_seconds) *
      (1.0 + buff_duration_pct) * speed_factor;
  // One stage of a buff that fades in stages: the first ends one stage interval
  // in, the last lasts the full duration. Clamped, so a buff shorter than its
  // stages ends the rest with it.
  if (buff.stages() > 1) {
    option.duration_seconds =
        std::min(option.duration_seconds,
                 buff.stage_interval_seconds() * (stage + 1) * speed_factor);
  }
  // The opening is the first window; the buff's own levers run the full
  // duration behind it.
  if (buff.has_opening() && stage == 0) {
    option.duration_seconds = std::min(option.duration_seconds,
                                       buff.opening().seconds() * speed_factor);
  }
  // Same scaling as the duration above, since it's the same duration: burns add
  // seconds, not a separate effect.
  option.duration_seconds_per_dot = buff.duration_seconds_per_dot() *
                                    (1.0 + buff_duration_pct) * speed_factor;
  option.dot_count_cap = buff.dot_count_cap();
  // Game-scaled like every other timer here: the angel re-grants on stretched
  // seconds, just as it attacks on them.
  option.duty_seconds = buff.duty_seconds() * speed_factor;
  option.duty_interval_seconds = buff.duty_interval_seconds() * speed_factor;
  if (buff.has_shield()) {
    option.shield_hits = ShieldHitsAt(buff.shield(), level) + boost.shield_hits;
    option.boss_damage_taken_pct = buff.shield().boss_damage_taken_pct() +
                                   boost.shield_boss_damage_taken_pct;
  }
  option.guard = GuardFor(buff.guard(), level, speed_factor);
  return option;
}

// The character's buffs, with each stage of a staged buff listed separately.
// Each entry grants one stage's effects on one stage's timer, so the damage
// table's mask shows how many stages are still up.
std::vector<const Skill*> StagedBuffSkills(
    const std::vector<const Skill*>& raised) {
  std::vector<const Skill*> staged;
  for (const Skill* skill : raised) {
    staged.insert(staged.end(), BuffWindowsFor(skill->buff()), skill);
  }
  return staged;
}

// Adds the forms a buff can be raised in, and sets its duration to the longest
// of them so callers asking how long it lasts get an answer. Buff Duration
// isn't applied: every buff with forms is a V node, which BuffDurationFor
// exempts anyway.
void AddStances(const Buff& buff, int level, double speed_factor,
                BuffOption& option) {
  for (const Stance& stance : buff.stance()) {
    StanceOption form;
    form.duration_seconds =
        (stance.duration_seconds() +
         stance.duration_seconds_per_level() * (level - 1)) *
        speed_factor;
    form.pulse_interval_seconds =
        stance.pulse().cast_interval_seconds() * speed_factor;
    option.duration_seconds =
        std::max(option.duration_seconds, form.duration_seconds);
    option.stances.push_back(form);
  }
}

// How the buff is raised and what it costs the fight: its own key press, a
// chance on each attack, or applied by the attack it's attached to.
void SetHowRaised(const Skill& skill, int level, int stage, double speed_factor,
                  const std::vector<AttackOption>& attacks,
                  BuffOption& option) {
  const Buff& buff = skill.buff();
  // The cost of raising it. A buff applied by an attack is paid for by that
  // attack, so it costs nothing here; see BuffOption::cast_seconds.
  option.cast_seconds = skill.base_delay_ms() / 1000.0 * speed_factor;
  // All stages of a staged buff go up in one cast, so only the first is
  // charged.
  if (stage > 0) {
    option.cast_seconds = 0.0;
  }
  // A buff raised by a chance on attacks is never pressed, so it has no cast
  // time or cooldown. One that requires a target with a status but lists no
  // chance is raised by every qualifying attack.
  option.needs_afflicted_target = buff.needs_afflicted_target();
  if (buff.raise_chance() > 0.0 || buff.raise_chance_per_level() > 0.0) {
    option.raise_chance = std::clamp(
        buff.raise_chance() + buff.raise_chance_per_level() * (level - 1), 0.0,
        1.0);
  } else if (option.needs_afflicted_target) {
    option.raise_chance = 1.0;
  }
  if (option.raise_chance > 0.0) {
    option.cast_seconds = 0.0;
  }
  // A buff attached to an attack is applied by that attack rather than raised
  // on a cooldown, unless it lists its own cast time.
  if (skill.kind() == SKILL_KIND_ATTACK) {
    if (buff.own_cast_delay_ms() > 0) {
      option.cast_seconds = buff.own_cast_delay_ms() / 1000.0 * speed_factor;
    } else {
      option.laid_by_attack = AttackNamed(attacks, skill.name());
      option.raised_on_cast = buff.raised_on_cast();
      option.needs_wound_form = buff.needs_wound_form();
      option.cast_seconds = 0.0;
    }
  }
}

// Adds what the fight needs to run each buff's timer at its learned level. The
// buffs' effects aren't here; they're built into the damage tables.
void AddBuffs(const GameState& state, const CharacterInstance& character,
              const LearnedBook& book,
              const std::vector<const Skill*>& buff_skills, double speed_factor,
              const DerivedStats& derived, CombatParams& params) {
  const double buff_duration_pct = derived.buff_duration_pct;
  absl::Span<const CharacterInstance> party = absl::MakeConstSpan(state.party);
  const SkillBoosts kEmptyBoost;
  const Skill* previous = nullptr;
  int copy = 0;
  for (const Skill* skill : buff_skills) {
    copy = skill == previous ? copy + 1 : 0;
    previous = skill;
    int level =
        EffectiveSkillLevel(character, *skill, book.bonus, derived.activity);
    const Buff& buff = skill->buff();
    // Which stage this entry is. Stacking buffs' entries are identical (each is
    // gained by its own roll and lasts the full duration), so only staged buffs
    // number their copies.
    int stage = buff.stages() > 0 || buff.has_opening() ? copy : 0;
    std::map<std::string, SkillBoosts>::const_iterator boost_it =
        book.boosts.find(skill->name());
    const SkillBoosts& boost =
        boost_it != book.boosts.end() ? boost_it->second : kEmptyBoost;
    BuffOption option = BuffClockFor(buff, level, boost,
                                     BuffDurationFor(*skill, buff_duration_pct),
                                     speed_factor, stage);
    option.name = skill->name();
    AddStances(buff, level, speed_factor, option);
    option.cooldown_seconds =
        ReducedCooldown(CooldownAt(*skill, level),
                        derived.cooldown_reduction_seconds) *
        speed_factor;
    // Party members take turns casting a shared buff, so it comes back as often
    // as the party can cast it between them.
    if (buff.party_shared()) {
      option.cooldown_seconds /= PartyHolders(character, party, *skill);
    }
    SkillEffect held = BuffEffectAt(buff, level);
    option.damage_taken_pct = held.damage_taken_pct();
    option.cooldown_reduction_seconds =
        buff.cooldown_reduction_seconds() * speed_factor;
    // Counted in lines rather than seconds, so game speed doesn't apply: the
    // lines are already stretched.
    option.charge_lines = buff.charge_lines();
    option.final_attack_triggers = buff.final_attack_triggers();
    option.heal_fraction = held.heal_pct();
    SetHowRaised(*skill, level, stage, speed_factor, params.attacks, option);
    if (option.laid_by_attack < 0) {
      option.fury_cost =
          skill->fury().cost() * boost.fury_cost_left * derived.fury_cost_mult;
    }
    option.frees_fury = held.fury_cost_cut() >= 1.0;
    // The attack this buff loads, found by the magazine's label, which is the
    // name AddMagazines built it under.
    if (buff.magazine().charges() > 0) {
      option.magazine_attack =
          AttackNamed(params.attacks, buff.magazine().label());
    }
    params.buffs.push_back(std::move(option));
  }
}

// Adds party members' buffs on this character, using their casters' timers and
// levels, after the character's own so one mask covers both. Another player
// casts them, so they cost this character no attack.
//
// A caster's Buff Duration and INT apply equally to their own portion and the
// party's: one cast, one duration. Worked out here, where the party is
// available. See BuffUp.
std::vector<BuffUp> AddAllyBuffs(const GameState& state,
                                 const CharacterInstance& character,
                                 double speed_factor, int budget,
                                 CombatParams& params) {
  std::vector<BuffUp> raised;
  if (state.party.empty() || budget <= 0) {
    return raised;
  }
  // Everyone in the area, caster included. There are no positions here, so
  // nobody is ever out of range. See AllyIntLever.
  int party_size = static_cast<int>(state.party.size()) + 1;
  const SkillCatalog& skills = state.catalogs.skill_catalog();
  for (const AllyGrant& grant :
       AllyBuffsFor(character, skills, absl::MakeConstSpan(state.party))) {
    // The character's own buffs take priority: dropping a party buff loses one
    // bonus, while dropping their own leaves a hole in their rotation.
    if (static_cast<int>(raised.size()) >= budget) {
      break;
    }
    const Buff& buff = grant.skill->buff();
    // Use the caster's book, not the reader's: one cast lasts the same for
    // everyone.
    double buff_duration_pct = BuffDurationPctFor(*grant.caster, skills);
    std::map<std::string, SkillBoosts> boosts = BoostsByTarget(
        *grant.caster, skills, BonusSkillLevels(*grant.caster, skills));
    BuffOption option = BuffClockFor(
        buff, grant.level, boosts[grant.skill->name()],
        BuffDurationFor(*grant.skill, buff_duration_pct), speed_factor, 0);
    option.name = grant.skill->name();
    option.cooldown_seconds =
        CooldownAt(*grant.skill, grant.level) * speed_factor;
    // A shield that isn't a party shield protects only its caster.
    if (!buff.shield().party()) {
      option.shield_hits = 0.0;
    }
    SkillEffect shared =
        EffectAt(buff.ally_base(), buff.ally_per_level(), grant.level);
    option.damage_taken_pct = shared.damage_taken_pct();
    option.heal_fraction = shared.heal_pct();
    params.buffs.push_back(std::move(option));
    raised.push_back(BuffUp{grant.skill, grant.caster, grant.level,
                            TotalIntFor(*grant.caster, skills), party_size});
  }
  return raised;
}

// Whether a buff deals damage at all, through its own pulse or one of its
// forms'.
bool Bleeds(const Buff& buff) {
  if (Pulses(buff.pulse()) || Pulses(buff.opening_pulse())) {
    return true;
  }
  for (const Stance& stance : buff.stance()) {
    if (Pulses(stance.pulse())) {
      return true;
    }
  }
  return false;
}

// Links each damage-dealing buff's pulse to its buff. Runs on the base set and
// every buffed set, or the link would appear and disappear with the buffs.
// Matched by name, since a pulse keeps its parent skill's name.
void TagBuffGatedPulses(const std::vector<BuffOption>& buffs,
                        const std::vector<const Skill*>& buff_skills,
                        std::vector<AttackOption>& casts) {
  for (int i = 0; i < static_cast<int>(buffs.size()); ++i) {
    if (i >= static_cast<int>(buff_skills.size()) ||
        !Bleeds(buff_skills[i]->buff())) {
      continue;
    }
    for (AttackOption& cast : casts) {
      if (cast.name == buffs[i].name) {
        cast.needs_buff = i;
      }
    }
  }
}

// Links each silenced auto-attack to the buff that silences it, also by name:
// something that fires only while its buff is down needs to know which buff.
void TagBuffSilencedCasts(const std::vector<BuffOption>& buffs,
                          std::vector<AttackOption>& casts) {
  for (int i = 0; i < static_cast<int>(buffs.size()); ++i) {
    for (AttackOption& cast : casts) {
      if (cast.silent_while_buff && cast.name == buffs[i].name) {
        cast.needs_buff = i;
      }
    }
  }
}

// Links each dismissible summon to the buff that dismisses it. The silencing
// buff names what it dismisses.
void TagBuffSilencedSummons(const std::vector<BuffOption>& buffs,
                            const std::vector<const Skill*>& buff_skills,
                            std::vector<AttackOption>& casts) {
  for (int i = 0; i < static_cast<int>(buffs.size()); ++i) {
    if (i >= static_cast<int>(buff_skills.size()) ||
        buff_skills[i]->buff().silences_skill_name().empty()) {
      continue;
    }
    for (AttackOption& cast : casts) {
      if (cast.name == buff_skills[i]->buff().silences_skill_name()) {
        cast.silenced_by_buff = i;
      }
    }
  }
}

// Links each buff form to its pulse, so the fight can compare them without
// searching. Only on the base set; the indices are the same in every buffed
// set.
void PointStancesAtPulses(const std::vector<AttackOption>& casts,
                          std::vector<BuffOption>& buffs) {
  for (int i = 0; i < static_cast<int>(casts.size()); ++i) {
    const AttackOption& cast = casts[i];
    if (cast.needs_buff < 0 || cast.needs_buff_stance < 0 ||
        cast.needs_buff >= static_cast<int>(buffs.size())) {
      continue;
    }
    std::vector<StanceOption>& stances = buffs[cast.needs_buff].stances;
    if (cast.needs_buff_stance < static_cast<int>(stances.size())) {
      stances[cast.needs_buff_stance].pulse_attack = i;
    }
  }
}

// Expected damage per second with no buffs: the strongest attack plus
// everything on its own timer, against the first mob type. Intentionally rough;
// only used until the fight has measured its own rate. See
// CombatSim::SecondsLeft.
double ReferenceDps(const CombatParams& params) {
  double best_swing = 0.0;
  double own_clocks = 0.0;
  for (const AttackOption& attack : params.attacks) {
    // An Ascent is three presses a fight, not a rate.
    if (attack.swing_seconds <= 0.0 || attack.damage_per_hit.empty() ||
        attack.held) {
      continue;
    }
    best_swing =
        std::max(best_swing, attack.damage_per_hit[0] / attack.swing_seconds);
  }
  for (const AttackOption& cast : params.auto_attacks) {
    // A pulse waiting on a buff isn't firing yet; counting it would make the
    // fight expect damage that isn't happening.
    if (cast.interval_seconds <= 0.0 || cast.needs_buff >= 0 ||
        cast.damage_per_hit.empty()) {
      continue;
    }
    own_clocks += cast.damage_per_hit[0] / cast.interval_seconds;
  }
  return best_swing + own_clocks;
}

// Records what's needed to build each buff combination's attack set, indexed as
// CombatParams::Attacks reads them. BuildBuffedSet builds them on first use.
void AddBuffedSets(const GameState& state, const CharacterInstance& character,
                   const std::vector<const Skill*>& buff_skills,
                   const std::vector<BuffUp>& ally_buffs,
                   const DerivedStats& derived, const EquipPrototype& weapon,
                   double speed_factor, Activity preset, CombatParams& params) {
  int count = static_cast<int>(buff_skills.size() + ally_buffs.size());
  if (count == 0) {
    return;
  }
  params.buffed_source.state = &state;
  params.buffed_source.wearer = &character;
  params.buffed_source.weapon_type = weapon.equip_type();
  params.buffed_source.weapon_attack_speed = weapon.attack_speed();
  params.buffed_source.buff_skills = buff_skills;
  params.buffed_source.ally_buffs = ally_buffs;
  params.buffed_source.speed_factor = speed_factor;
  params.buffed_source.preset = preset;
  params.buffed_source.force_damage_factor = derived.force_damage_factor;
  params.buffed_source.force_taken_factor = derived.force_taken_factor;
  // Nothing is built here: params.buffs limits the masks, and each set is built
  // the first time the fight reaches it.
}

// Halves how many enemies an attack reaches, rounding up. Boss parts stand far
// apart, so an attack that gathers eight mobs on a map reaches far fewer boss
// parts. Rounded up so a skill still hits what it's aimed at.
void HalveReach(std::vector<AttackOption>& attacks) {
  for (AttackOption& attack : attacks) {
    attack.max_enemies = (std::max(1, attack.max_enemies) + 1) / 2;
    for (std::shared_ptr<const AttackOption>& strike : attack.combo) {
      AttackOption copy = *strike;
      copy.max_enemies = (std::max(1, copy.max_enemies) + 1) / 2;
      strike = std::make_shared<AttackOption>(std::move(copy));
    }
  }
}

// Builds one buff combination's attack set from what AddBuffedSets stored. Runs
// every pass the base set went through, so all sets have the same shape.
AttackSet BuildBuffedSet(const CombatParams& params, int mask) {
  const BuffedSetSource& source = params.buffed_source;
  int own = static_cast<int>(source.buff_skills.size());
  std::vector<BuffUp> up;
  for (int i = 0; i < own; ++i) {
    if ((mask & (1 << i)) == 0) {
      continue;
    }
    const Skill* skill = source.buff_skills[i];
    if (!skill->buff().has_opening()) {
      up.push_back(BuffUp{skill});
      continue;
    }
    // An opening's windows are adjacent, opening first. While it is up it
    // grants instead of the buff's own levers, so the later window adds
    // nothing until it ends.
    bool second = i > 0 && source.buff_skills[i - 1] == skill;
    if (!second) {
      BuffUp opening{skill};
      opening.opening = true;
      up.push_back(opening);
    } else if ((mask & (1 << (i - 1))) == 0) {
      up.push_back(BuffUp{skill});
    }
  }
  // Party buffs use the bits after the character's own, and carry the caster
  // whose level their portion is read at.
  for (int i = 0; i < static_cast<int>(source.ally_buffs.size()); ++i) {
    if ((mask & (1 << (own + i))) != 0) {
      up.push_back(source.ally_buffs[i]);
    }
  }
  const CharacterInstance& wearer =
      source.wearer != nullptr ? *source.wearer : source.state->character;
  const SkillCatalog& skills = source.state->catalogs.skill_catalog();
  if (source.derived == nullptr) {
    source.derived = std::make_shared<const DerivedBasis>(
        wearer, skills, absl::MakeConstSpan(source.state->party),
        source.preset);
  }
  DerivedStats derived = source.derived->With(absl::MakeConstSpan(up));
  derived.force_damage_factor = source.force_damage_factor;
  derived.force_taken_factor = source.force_taken_factor;
  derived.damage_pct += source.encounter_damage_pct;
  if (source.book == nullptr || source.book->activity != derived.activity) {
    source.book = std::make_shared<const LearnedBook>(
        LearnBook(wearer, skills, derived.activity));
  }
  AttackSet set = BuildAttackSet(wearer, *source.book, derived,
                                 source.weapon_type, source.weapon_attack_speed,
                                 source.speed_factor, params.types);
  TagBuffGatedPulses(params.buffs, source.buff_skills, set.auto_attacks);
  TagBuffSilencedSummons(params.buffs, source.buff_skills, set.auto_attacks);
  TagBuffSilencedCasts(params.buffs, set.triggered_attacks);
  for (const std::pair<int, AttackOption>& held : source.held_attacks) {
    set.attacks[held.first] = held.second;
  }
  if (source.halve_reach) {
    HalveReach(set.attacks);
    HalveReach(set.auto_attacks);
    HalveReach(set.triggered_attacks);
  }
  return set;
}

}  // namespace

double HoldSeconds(const ChannelHold& hold, int pulses) {
  return std::max(hold.min_seconds,
                  pulses * hold.pulse_seconds + hold.finish_seconds);
}

const AttackOption& RepeatForm(const AttackOption& attack, int pulses) {
  if (attack.repeats.empty() || pulses <= 1) {
    return attack;
  }
  int step = std::min<int>(pulses - 1, attack.repeats.size());
  return *attack.repeats[step - 1];
}

// Window's lookup past its last answer, building the set on first use. Null for
// masks no combination reaches, which the readers treat as unbuffed.
const AttackSet* CombatParams::FindWindow(int mask) const {
  std::map<int, AttackSet>::iterator slot = buffed.find(mask);
  if (slot != buffed.end()) {
    last_window.mask = mask;
    last_window.set = &slot->second;
    return &slot->second;
  }
  // Hand-built params have no source to build from, so any other mask reads as
  // no buffs.
  if (buffed_source.state == nullptr || mask >= (1 << buffs.size())) {
    return nullptr;
  }
  return &buffed.emplace(mask, BuildBuffedSet(*this, mask)).first->second;
}

namespace {

// The character's defensive stats, which are the same whichever mob hits them.
DefenseStats DefenseFor(const CharacterInstance& character,
                        const DerivedStats& derived) {
  DefenseStats defense;
  defense.level = character.proto().level();
  defense.def = derived.def;
  defense.damage_taken_pct = derived.damage_taken_pct;
  defense.dodge_chance = derived.dodge_chance;
  defense.enemy_attack_pct = derived.enemy_attack_pct;
  defense.enemy_attack_reaches_boss = derived.enemy_attack_reaches_boss;
  defense.force_taken = derived.force_taken_factor;
  return defense;
}

// Sets everything that doesn't depend on the enemies: HP, passive bonuses, and
// timers that game speed stretches. The caller sets the respawn and hit
// intervals, since boss fights use neither.
void AddPacing(const CharacterInstance& character, const DerivedStats& derived,
               double speed_factor, CombatParams& params) {
  params.max_player_hp = derived.max_hp;
  params.max_fury = derived.max_fury;
  params.fury_regen = derived.fury_regen;
  params.fury_regen_seconds = kFuryRegenSeconds * speed_factor;
  params.fury_hold_seconds = kFuryHoldSeconds * speed_factor;
  params.leech_seconds = kLeechSeconds * speed_factor;
  params.guard_chance = derived.guard_chance;
  params.guard_hp_pct = derived.guard_hp_pct;
  params.guard_fury = derived.guard_fury;
  params.player_level = character.proto().level();
  params.beat_heal_fraction = kBeatHealFraction;
  params.damage_reflect_pct = derived.damage_reflect_pct;
  params.hp_recover_pct = derived.hp_recover_pct;
  params.exp_pct = derived.exp_pct;
  params.meso_pct = MesoBonus(derived);
  params.meso_final_mult = derived.meso_final_mult;
  params.item_drop_pct = derived.item_drop_pct;
  // Game speed stretches the time between pulses like every other timer. The
  // amount each heals is unchanged.
  params.regen_pulses.clear();
  for (const RegenPulse& pulse : derived.regen_pulses) {
    params.regen_pulses.push_back(
        {pulse.pct, pulse.hp, pulse.interval_seconds * speed_factor});
  }
  params.revive_cooldown_seconds =
      derived.revive_cooldown_seconds * speed_factor;
  // The window stretches with game speed but the heal per second doesn't, so
  // one activation heals what the skill says regardless of game speed.
  params.emergency_heal = derived.emergency_heal;
  params.emergency_heal.pct /= speed_factor;
  params.emergency_heal.seconds *= speed_factor;
  params.emergency_heal.cooldown_seconds *= speed_factor;
  params.freeze_cap = derived.freeze.cap;
}

// Every attack the character can use against `params`' mob types: unbuffed,
// then one table per buff combination. Damage taken uses the unbuffed stats: no
// buff raises max HP, and damage-reducing buffs apply to the hit itself.
void AddAttacks(const GameState& state, const CharacterInstance& character,
                const DerivedStats& derived,
                std::shared_ptr<const DerivedBasis> basis,
                const EquipPrototype& weapon, double speed_factor,
                Activity preset, CombatParams& params) {
  const SkillCatalog& skills = state.catalogs.skill_catalog();
  std::shared_ptr<const LearnedBook> book = std::make_shared<const LearnedBook>(
      LearnBook(character, skills, derived.activity));
  AttackSet base =
      BuildAttackSet(character, *book, derived, weapon.equip_type(),
                     weapon.attack_speed(), speed_factor, params.types);
  params.attacks = std::move(base.attacks);
  params.auto_attacks = std::move(base.auto_attacks);
  params.triggered_attacks = std::move(base.triggered_attacks);
  std::vector<const Skill*> buff_skills =
      StagedBuffSkills(BuffSkillsFor(character, skills, preset));
  if (static_cast<int>(buff_skills.size()) > kMaxBuffWindows) {
    buff_skills.resize(kMaxBuffWindows);
  }
  AddBuffs(state, character, *book, buff_skills, speed_factor, derived, params);
  params.buffed_source.book = std::move(book);
  std::vector<BuffUp> ally_buffs = AddAllyBuffs(
      state, character, speed_factor,
      kMaxBuffWindows - static_cast<int>(buff_skills.size()), params);
  AddBuffedSets(state, character, buff_skills, ally_buffs, derived, weapon,
                speed_factor, preset, params);
  if (params.buffed_source.state != nullptr) {
    params.buffed_source.derived = std::move(basis);
  }
  TagBuffGatedPulses(params.buffs, buff_skills, params.auto_attacks);
  TagBuffSilencedSummons(params.buffs, buff_skills, params.auto_attacks);
  TagBuffSilencedCasts(params.buffs, params.triggered_attacks);
  PointStancesAtPulses(params.auto_attacks, params.buffs);
  params.reference_dps = ReferenceDps(params);
}

// Halves reach on every attack list. Buffed tables must match the unbuffed one,
// but they aren't built yet, so they're flagged to halve when built.
void HalveBossReach(CombatParams& params) {
  HalveReach(params.attacks);
  HalveReach(params.auto_attacks);
  HalveReach(params.triggered_attacks);
  params.buffed_source.halve_reach = true;
}

// Time for the map to respawn its monsters, before game speed: the totem's, if
// one is in effect. That's all a totem does.
double RespawnIntervalFor(const CharacterInstance& character) {
  for (const ConsumableInfo& info : AllConsumables()) {
    if (info.respawn_seconds > 0.0 && character.ConsumableInEffect(info.type)) {
      return info.respawn_seconds;
    }
  }
  return kRespawnIntervalSeconds;
}

}  // namespace

const EquipPrototype* EquippedWeapon(const CharacterInstance& character,
                                     Activity activity) {
  const WornGear& equipped =
      character.equipped(character.SlotFor(PresetKind::kEquip, activity));
  WornGear::const_iterator it = equipped.find(EQUIP_SLOT_PRIMARY_WEAPON);
  return it == equipped.end() ? nullptr : &it->second->prototype();
}

std::string BossEncounterKey(const std::string& boss,
                             const std::string& difficulty, int phase) {
  return "boss:" + boss + ":" + difficulty + ":" + std::to_string(phase);
}

namespace {

CombatParams ComputeCombatParamsFor(const GameState& state,
                                    const CharacterInstance& character,
                                    const MapData& map,
                                    const std::string& encounter,
                                    std::shared_ptr<const Mob> mob_override) {
  CombatParams params;
  params.encounter = encounter;
  const EquipPrototype* weapon = EquippedWeapon(character, Activity::kFarming);
  if (weapon == nullptr) {
    return params;
  }

  const SkillCatalog& skills = state.catalogs.skill_catalog();
  std::shared_ptr<const DerivedBasis> basis =
      std::make_shared<const DerivedBasis>(character, skills,
                                           absl::MakeConstSpan(state.party));
  DerivedStats derived = basis->With({});
  // The effect of the map's force requirement on both sides. Stored on derived,
  // which every builder below uses, since the requirement belongs to the map
  // and neither side alone can compute it.
  ForceFactors force = MapForceFor(map, character, skills).factors;
  derived.force_damage_factor = force.damage_dealt;
  derived.force_taken_factor = force.damage_taken;
  // V Points drop in Arcane River and Grandis, which are the maps with a force
  // requirement.
  params.pays_v_points = AsksForForce(map);
  params.pays_sol_erda = map.sacred_power() > 0;
  // The game speed for the whole encounter, and the only place here that uses
  // the character's level directly: the game slows down as they level.
  double speed_factor = GameSpeedFactor(character.proto().level());
  params.respawn_seconds = RespawnIntervalFor(character) * speed_factor;
  params.hit_seconds = kMobHitIntervalSeconds * speed_factor;
  AddPacing(character, derived, speed_factor, params);
  const Mob* raw_override = mob_override.get();
  if (mob_override != nullptr) {
    params.scaled_mobs.push_back(std::move(mob_override));
  }
  AddTypes(state, map.spawns(), DefenseFor(character, derived),
           derived.scar.enemy_attack_pct, params, raw_override);
  if (params.types.empty()) {
    return params;
  }
  AddAttacks(state, character, derived, std::move(basis), *weapon, speed_factor,
             Activity::kFarming, params);
  params.active = true;
  return params;
}

}  // namespace

CombatParams ComputeCombatParams(const GameState& state) {
  return ComputeCombatParams(state, state.character, state.current_map);
}

CombatParams ComputeCombatParams(const GameState& state,
                                 const std::string& map) {
  return ComputeCombatParams(state, state.character, map);
}

CombatParams ComputeCombatParams(const GameState& state,
                                 const CharacterInstance& character,
                                 const std::string& map) {
  const std::map<std::string, MapData>& maps = state.catalogs.maps();
  std::map<std::string, MapData>::const_iterator map_it = maps.find(map);
  if (map_it == maps.end()) {
    CombatParams params;
    params.encounter = map;
    return params;
  }
  return ComputeCombatParamsFor(state, character, map_it->second, map, nullptr);
}

CombatParams ComputeCombatParams(const GameState& state, const MapData& map,
                                 const Mob& mob, const std::string& encounter) {
  return ComputeCombatParamsFor(state, state.character, map, encounter,
                                std::make_shared<const Mob>(mob));
}

// The drop rate for boss drops: the character's stats recomputed with the gear
// in their Drop preset, only if it differs from what they're wearing.
double DropRollRate(const GameState& state, const CharacterInstance& character,
                    const DerivedStats& bossing) {
  const StatPreset worn =
      character.SlotFor(PresetKind::kEquip, Activity::kBossing);
  if (worn == kDropPreset ||
      character.equipped(worn) == character.equipped(kDropPreset)) {
    return bossing.item_drop_pct;
  }
  return DerivedStatsFor(character, state.catalogs.skill_catalog(), {},
                         state.party, Activity::kBossing, kDropPreset)
      .item_drop_pct;
}

namespace {

// The bossing stats, with what only a boss fight adds: the symbol's boss damage
// and the Arcane or Sacred Power factors.
DerivedStats BossDerived(const GameState& state,
                         const CharacterInstance& character,
                         const std::string& boss_key,
                         const BossDifficulty& difficulty, int phase,
                         const MissionRules& rules) {
  const SkillCatalog& skills = state.catalogs.skill_catalog();
  DerivedStats derived =
      DerivedStatsFor(character, skills, {}, state.party, Activity::kBossing);
  derived.damage_pct += SymbolBossDamagePct(character, boss_key, derived.gear);
  ForceFactors force =
      BossForceFor(difficulty, phase, character, skills).factors;
  // The mission's cut rides on the force factor: both are a flat multiplier
  // on everything dealt, applied last.
  derived.force_damage_factor = force.damage_dealt * rules.damage_factor;
  derived.force_taken_factor = force.damage_taken;
  return derived;
}

// GMS's Ascents ignore hats, rings and active buffs, so they're priced on the
// character with those slots emptied, before any buff. A set the hat completes
// loses that piece too. Passive final damage goes as well, GMS's "conditional
// passives" read broadly: it brings Flashpoint's hit against Hurricane's from
// 1.97x KMS's battle analysis to 1.22x (the user's call).
void PriceAscentsBare(const GameState& state,
                      const CharacterInstance& character,
                      const std::string& boss_key,
                      const BossDifficulty& difficulty, int phase,
                      const MissionRules& rules, const EquipPrototype& weapon,
                      CombatParams& params) {
  if (absl::c_none_of(params.attacks,
                      [](const AttackOption& a) { return a.held; })) {
    return;
  }
  const EquipSlot kUnreached[] = {EQUIP_SLOT_HAT,    EQUIP_SLOT_RING,
                                  EQUIP_SLOT_RING_2, EQUIP_SLOT_RING_3,
                                  EQUIP_SLOT_RING_4, EQUIP_SLOT_CONT_RING};
  CharacterInstance bare = character.Without(
      kUnreached, character.SlotFor(PresetKind::kEquip, Activity::kBossing));
  DerivedStats derived =
      BossDerived(state, bare, boss_key, difficulty, phase, rules);
  derived.final_dmg_pct = 0.0;
  AttackSet set = BuildAttackSet(bare, *params.buffed_source.book, derived,
                                 weapon.equip_type(), weapon.attack_speed(),
                                 1.0, params.types);
  for (int i = 0; i < static_cast<int>(params.attacks.size()); ++i) {
    if (!params.attacks[i].held) {
      continue;
    }
    for (AttackOption& priced : set.attacks) {
      if (priced.name == params.attacks[i].name) {
        params.attacks[i] = priced;
        params.buffed_source.held_attacks.emplace_back(i, std::move(priced));
        break;
      }
    }
  }
}

CombatParams ComputeBossParamsFor(const GameState& state,
                                  const CharacterInstance& character,
                                  const std::string& boss_key,
                                  const BossDifficulty& difficulty, int phase,
                                  const MissionRules& rules,
                                  std::shared_ptr<const Mob> mob_override) {
  CombatParams params;
  if (phase < 0 || phase >= difficulty.phases_size()) {
    return params;
  }
  params.encounter = BossEncounterKey(boss_key, difficulty.name(), phase);
  const EquipPrototype* weapon = EquippedWeapon(character, Activity::kBossing);
  if (weapon == nullptr) {
    return params;
  }

  // Sealed missions wear ScopedGear only during ComputeBossParams; keep a
  // snapshot before constructing DerivedBasis so lazy buff windows keep the
  // sealed gear once ScopedGear ends.
  std::shared_ptr<const CharacterInstance> sealed_character;
  if (rules.sealed) {
    sealed_character =
        std::make_shared<const CharacterInstance>(character.Snapshot());
  }
  const CharacterInstance& wearer =
      sealed_character != nullptr ? *sealed_character : character;
  const SkillCatalog& skills = state.catalogs.skill_catalog();
  // Boss fights use the bossing stat allocation.
  std::shared_ptr<const DerivedBasis> basis =
      std::make_shared<const DerivedBasis>(
          wearer, skills, absl::MakeConstSpan(state.party), Activity::kBossing);
  DerivedStats derived = basis->With({});
  const double symbol_boss_pct =
      SymbolBossDamagePct(wearer, boss_key, derived.gear);
  derived.damage_pct += symbol_boss_pct;
  ForceFactors force = BossForceFor(difficulty, phase, wearer, skills).factors;
  derived.force_damage_factor = force.damage_dealt * rules.damage_factor;
  derived.force_taken_factor = force.damage_taken;
  // Boss fights run in real time at every level. Game speed stretches idle maps
  // so the player can leave them running; a watched fight needs neither that
  // nor respawns. Both intervals stay 0.
  AddPacing(wearer, derived, 1.0, params);
  const Mob* raw_override = mob_override.get();
  if (mob_override != nullptr) {
    params.scaled_mobs.push_back(std::move(mob_override));
  }
  AddTypes(state, difficulty.phases(phase).spawns(),
           DefenseFor(wearer, derived), derived.scar.enemy_attack_pct, params,
           raw_override);
  if (params.types.empty()) {
    return params;
  }
  if (rules.hp_factor != 1.0) {
    for (CombatType& type : params.types) {
      std::shared_ptr<Mob> scaled = std::make_shared<Mob>(*type.mob);
      scaled->set_max_hp(static_cast<int64_t>(std::llround(
          static_cast<double>(scaled->max_hp()) * rules.hp_factor)));
      type.mob = scaled.get();
      params.scaled_mobs.push_back(std::move(scaled));
    }
  }
  AddAttacks(state, wearer, derived, std::move(basis), *weapon, 1.0,
             Activity::kBossing, params);
  if (rules.sealed && params.buffed_source.state != nullptr) {
    params.buffed_source.sealed_character = std::move(sealed_character);
  }
  params.buffed_source.encounter_damage_pct = symbol_boss_pct;
  PriceAscentsBare(state, wearer, boss_key, difficulty, phase, rules, *weapon,
                   params);
  params.drop_roll_item_drop_pct = DropRollRate(state, wearer, derived);
  HalveBossReach(params);
  // Attack the healthiest boss part first; see CombatParams::focus_healthiest.
  params.focus_healthiest = true;
  // The boss screen draws every damage line as a number; maps don't.
  params.record_damage_lines = true;
  params.active = true;
  return params;
}

}  // namespace

CombatParams ComputeBossParams(const GameState& state,
                               const std::string& boss_key,
                               const BossDifficulty& difficulty, int phase,
                               const MissionRules& rules) {
  return ComputeBossParams(state, state.character, boss_key, difficulty, phase,
                           rules);
}

CombatParams ComputeBossParams(const GameState& state,
                               const CharacterInstance& character,
                               const std::string& boss_key,
                               const BossDifficulty& difficulty, int phase,
                               const MissionRules& rules) {
  return ComputeBossParamsFor(state, character, boss_key, difficulty, phase,
                              rules, nullptr);
}

CombatParams ComputeBossParams(const GameState& state, const Mob& mob,
                               const std::string& encounter) {
  BossDifficulty fight;
  fight.set_name("BiS");
  Spawn* spawn = fight.add_phases()->add_spawns();
  spawn->set_mob(encounter);
  spawn->set_count(1);
  return ComputeBossParamsFor(state, state.character, encounter, fight, 0, {},
                              std::make_shared<const Mob>(mob));
}

}  // namespace ms
