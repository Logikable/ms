#include "src/character/character_stats.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "absl/types/span.h"
#include "google/protobuf/repeated_ptr_field.h"
#include "src/character/account/familiar.h"
#include "src/character/account/legion.h"
#include "src/character/consumables.h"
#include "src/character/force/symbol.h"
#include "src/character/inner_ability.h"
#include "src/character/matrix/hexa_stat.h"
#include "src/character/matrix/hyper_stats.h"
#include "src/character/skill_placement.h"
#include "src/combat/constants.h"
#include "src/combat/damage.h"
#include "src/item/equip_stats.h"
#include "src/protos/character.pb.h"
#include "src/protos/equip.pb.h"
#include "src/protos/legion.pb.h"
#include "src/protos/skill.pb.h"

namespace ms {
namespace {

constexpr double kPercentEpsilon = 1e-9;
constexpr double kPercentToFraction = 100.0;
constexpr double kDefPerStr = 1.5;
constexpr double kDefPerDexLuk = 0.4;

// Empty list allows any weapon.
bool ListAllowsWeapon(const google::protobuf::RepeatedField<int>& types,
                      EquipType weapon) {
  if (types.empty()) {
    return true;
  }
  for (int type : types) {
    if (type == weapon) {
      return true;
    }
  }
  return false;
}

bool GrantsBuffToAllies(const Skill& skill) {
  return LongestBuffDuration(skill.buff()) > 0.0 &&
         (skill.buff().has_ally_base() || skill.buff().has_ally_per_level());
}

bool GrantsSkillLevels(const Skill& skill) {
  return skill.base().skill_level_bonus() > 0.0;
}

// GMS Combat Orders exceptions: hyper, 5th/6th job, account/equip/link, and
// beginner-page skills receive no bonus levels.
bool TakesGrantedLevels(const Skill& skill) {
  return !skill.hyper() && skill.v_node() == V_NODE_KIND_UNSPECIFIED &&
         skill.hexa_node() == HEXA_NODE_KIND_UNSPECIFIED &&
         skill.hexa_core().empty() && skill.account_levels_per_level() == 0 &&
         !skill.granted_by_equip() && skill.link_line() == JOB_UNSPECIFIED &&
         !ListedIn(skill, JOB_ADVANCEMENT_BEGINNER);
}

bool GrantsToAllies(const Skill& skill) {
  return skill.has_ally_base() || skill.has_ally_per_level() ||
         GrantsBuffToAllies(skill);
}

// Regen pulse deferred until total INT is known (`int_step` INT per extra
// helping).
struct RawRegen {
  RegenPulse pulse;
  double int_step = 0.0;
};

// Accumulator extending DerivedStats with pre-fold grants; FoldDerived
// computes max_hp, max_mp, def, base_def, and regen_pulses at the end.
struct PassiveTotals : DerivedStats {
  const BoostHeirs* boost_heirs = nullptr;
  int hp_grant = 0;
  int mp_grant = 0;
  int def_grant = 0;
  int hp_per_level = 0;
  double max_hp_pct = 0.0;
  int mp_per_level = 0;
  double max_mp_pct = 0.0;
  // Multiplicative DEF factor across skills.
  double def_factor = 1.0;
  int str = 0;
  int dex = 0;
  int int_ = 0;
  int luk = 0;
  int attack = 0;
  int magic_attack = 0;
  std::vector<RawRegen> regen;
  // Buff cap bonus; applied only if the character already has freeze.cap > 0.
  int freeze_cap_bonus = 0;
  // Paired across two skills; damage stays per-line until FoldMesoExplosion.
  FinalAttackSource meso_strike;
  int meso_lines = 1;
  double revive_cooldown_cut = 0.0;
  double ap_stat_pct = 0.0;
  double stat_pct = 0.0;
  // Multiplies ap_stat_pct before applying to allocated AP stats.
  double ap_stat_bonus_pct = 0.0;
  int combo_orbs = 0;
  int attack_per_combo_orb = 0;
  double final_dmg_pct_per_combo_orb = 0.0;
  double boss_pct_per_combo_orb = 0.0;
  int def_per_combo_orb = 0;
  double combo_orb_gain_pct = 0.0;
  double final_dmg_combo_orbs = 0.0;
};

// Scalar-only subset of PassiveTotals read by OffenseStatsFor (null attack).
// Plain POD so OffenseBasis::Offense() avoids copying maps, vectors, or protos.
struct OffenseScalars {
  int str = 0;
  int dex = 0;
  int int_ = 0;
  int luk = 0;
  int attack = 0;
  int magic_attack = 0;
  double attack_pct = 0.0;
  double magic_attack_pct = 0.0;
  double ap_stat_pct = 0.0;
  double ap_stat_bonus_pct = 0.0;
  double stat_pct = 0.0;
  double crit_rate = 0.0;
  double crit_dmg = 0.0;
  double crit_dmg_per_crit_rate = 0.0;
  double mastery = 0.0;
  double damage_pct = 0.0;
  double boss_pct = 0.0;
  double normal_pct = 0.0;
  double mirror_line_pct = 0.0;
  int bonus_attack_lines = 0;
  double final_dmg_pct = 0.0;
  double ied = 0.0;
  double ier = 0.0;
  // Written by shared Add* templates, unused by OffenseStatsFor.
  int hp_grant = 0;
  int mp_grant = 0;
  double max_hp_pct = 0.0;
  double status_resistance = 0.0;
  double exp_pct = 0.0;
  double buff_duration_pct = 0.0;
  double item_drop_pct = 0.0;
  double meso_pct = 0.0;
  int attack_speed_bonus = 0;
};

OffenseScalars ExtractOffenseScalars(const PassiveTotals& totals) {
  OffenseScalars out;
  out.str = totals.str;
  out.dex = totals.dex;
  out.int_ = totals.int_;
  out.luk = totals.luk;
  out.attack = totals.attack;
  out.magic_attack = totals.magic_attack;
  out.attack_pct = totals.attack_pct;
  out.magic_attack_pct = totals.magic_attack_pct;
  out.ap_stat_pct = totals.ap_stat_pct;
  out.ap_stat_bonus_pct = totals.ap_stat_bonus_pct;
  out.stat_pct = totals.stat_pct;
  out.crit_rate = totals.crit_rate;
  out.crit_dmg = totals.crit_dmg;
  out.crit_dmg_per_crit_rate = totals.crit_dmg_per_crit_rate;
  out.mastery = totals.mastery;
  out.damage_pct = totals.damage_pct;
  out.boss_pct = totals.boss_pct;
  out.normal_pct = totals.normal_pct;
  out.mirror_line_pct = totals.mirror_line_pct;
  out.bonus_attack_lines = totals.bonus_attack_lines;
  out.final_dmg_pct = totals.final_dmg_pct;
  out.ied = totals.ied;
  out.ier = totals.ier;
  return out;
}

void AddSummedLevers(const SkillEffect& granted, PassiveTotals& totals) {
  totals.hp_grant += WholeValue(granted.max_hp());
  totals.mp_grant += WholeValue(granted.max_mp());
  totals.hp_per_level += WholeValue(granted.max_hp_per_level());
  totals.max_hp_pct += granted.max_hp_pct();
  totals.mp_per_level += WholeValue(granted.max_mp_per_level());
  totals.max_mp_pct += granted.max_mp_pct();
  totals.def_grant += WholeValue(granted.def());
  totals.str += WholeValue(granted.str());
  totals.dex += WholeValue(granted.dex());
  totals.int_ += WholeValue(granted.int_());
  totals.luk += WholeValue(granted.luk());
  totals.attack += WholeValue(granted.attack());
  totals.magic_attack += WholeValue(granted.magic_attack());
  totals.damage_reflect_pct += granted.damage_reflect_pct();
  totals.crit_rate += granted.crit_rate();
  totals.crit_dmg_per_crit_rate += granted.crit_dmg_per_crit_rate();
  totals.crit_dmg += granted.crit_dmg();
  totals.hp_recover_pct += granted.hp_recover_pct();
  totals.exp_pct += granted.exp_pct();
  totals.elemental_resistance += granted.elemental_resistance();
  totals.damage_pct += granted.damage_pct();
  totals.boss_pct += granted.boss_pct();
  totals.normal_pct += granted.normal_pct();
  totals.meso_pct += granted.meso_pct();
  totals.item_drop_pct += granted.item_drop_pct();
  totals.buff_duration_pct += granted.buff_duration_pct();
  totals.meso_strike.chance += granted.meso_drop_chance();
  totals.mirror_line_pct += granted.mirror_line_pct();
  totals.bonus_attack_lines += WholeValue(granted.bonus_attack_lines());
  totals.attack_per_combo_orb += WholeValue(granted.attack_per_combo_orb());
  totals.final_dmg_pct_per_combo_orb += granted.final_dmg_pct_per_combo_orb();
  totals.boss_pct_per_combo_orb += granted.boss_pct_per_combo_orb();
  totals.def_per_combo_orb += WholeValue(granted.def_per_combo_orb());
  totals.combo_orb_gain_pct += granted.combo_orb_gain_pct();
  totals.final_dmg_combo_orbs += granted.final_dmg_combo_orbs();
  totals.ap_stat_pct += granted.ap_stat_pct();
  totals.stat_pct += granted.stat_pct();
  totals.ap_stat_bonus_pct += granted.ap_stat_bonus_pct();
  totals.freeze.matt_per_stack +=
      WholeValue(granted.magic_attack_per_freeze_stack());
  totals.attack_speed_bonus += WholeValue(granted.attack_speed());
  totals.uncapped_attack_speed_bonus +=
      WholeValue(granted.uncapped_attack_speed());
}

void AddEffect(const SkillEffect& granted, PassiveTotals& totals) {
  AddSummedLevers(granted, totals);
  totals.def_factor *= 1.0 + granted.def_pct();
  totals.attack_pct += granted.attack_pct();
  totals.magic_attack_pct += granted.attack_pct();
  // Damage redirected to MP never reaches HP (MP isn't tracked in combat).
  totals.damage_taken_pct = 1.0 - (1.0 - totals.damage_taken_pct) *
                                      (1.0 - granted.damage_taken_pct()) *
                                      (1.0 - granted.damage_to_mp_pct());
  totals.dodge_chance =
      1.0 - (1.0 - totals.dodge_chance) * (1.0 - granted.dodge_chance());
  totals.enemy_attack_pct += granted.enemy_attack_pct();
  totals.enemy_attack_reaches_boss |= granted.enemy_attack_reaches_boss();
  if (granted.regen_interval_seconds() > 0.0 &&
      (granted.regen_pct() > 0.0 || granted.regen_hp() > 0.0)) {
    totals.regen.push_back(
        RawRegen{{granted.regen_pct(), WholeValue(granted.regen_hp()),
                  granted.regen_interval_seconds()},
                 granted.regen_int_step()});
  }
  totals.status_resistance += granted.status_resistance();
  totals.freeze_cap_bonus += WholeValue(granted.freeze_stack_cap_bonus());
  // Shortest cooldown wins across sources.
  double revive = granted.revive_cooldown_seconds();
  if (revive > 0.0 && (totals.revive_cooldown_seconds <= 0.0 ||
                       revive < totals.revive_cooldown_seconds)) {
    totals.revive_cooldown_seconds = revive;
  }
  totals.revive_cooldown_cut += granted.revive_cooldown_cut_seconds();
  if (granted.emergency_heal_pct() > 0.0 &&
      (totals.emergency_heal.pct <= 0.0 ||
       granted.emergency_heal_cooldown_seconds() <
           totals.emergency_heal.cooldown_seconds)) {
    totals.emergency_heal = {granted.emergency_heal_pct(),
                             granted.emergency_heal_seconds(),
                             granted.emergency_heal_hp_threshold(),
                             granted.emergency_heal_cooldown_seconds()};
  }
  totals.ied = CombineIgnoredDefense(totals.ied, granted.ied_pct());
  // IER is additive in GMS (subtracted directly from elemental resistance).
  totals.ier += granted.ier_pct();
  totals.mastery = std::max(totals.mastery, granted.mastery());
  totals.condition.final_dmg_pct_when_afflicted =
      std::max(totals.condition.final_dmg_pct_when_afflicted,
               granted.final_dmg_pct_when_afflicted());
  totals.condition.final_dmg_pct_per_dot = std::max(
      totals.condition.final_dmg_pct_per_dot, granted.final_dmg_pct_per_dot());
  totals.final_dmg_pct =
      (1.0 + totals.final_dmg_pct) * (1.0 + granted.final_dmg_pct()) - 1.0;
}

void AddFinalAttack(const Skill& skill, const SkillEffect& granted,
                    PassiveTotals& totals) {
  FinalAttackSource source;
  source.chance = granted.final_attack_chance();
  source.damage_pct = granted.final_attack_pct();
  if (source.chance <= 0.0 || source.damage_pct <= 0.0) {
    return;
  }
  source.lines = std::max(1, WholeValue(granted.final_attack_lines()));
  source.required_tag = skill.follows_skill_tag();
  source.max_enemies = skill.final_attack_max_enemies();
  source.follows_own_clock = skill.follows_own_clock();
  source.skill_name = skill.name();
  source.credit = skill.name();
  source.owner_swings = DealsDamage(skill.kind());
  const FinalAttackExtra& extra = skill.final_attack_extra();
  if (extra.every() > 0 && granted.final_attack_extra_pct() > 0.0) {
    source.extra_every = extra.every();
    source.extra_pct = granted.final_attack_extra_pct();
    source.extra_lines = std::max(1, extra.lines());
    source.extra_max_enemies = std::max(1, extra.max_enemies());
    source.extra_credit = extra.label().empty() ? skill.name() : extra.label();
  }
  totals.final_attacks.push_back(source);
}

void AddProc(const Skill& skill, int level, PassiveTotals& totals) {
  const Proc& proc = skill.proc();
  SwingProc rolled;
  rolled.chance = proc.chance() + proc.chance_per_level() * (level - 1);
  if (rolled.chance <= 0.0) {
    return;
  }
  SkillEffect lands = EffectAt(proc.base(), proc.per_level(), level);
  rolled.damage_pct = lands.damage_pct();
  rolled.hp_recover_pct = lands.hp_recover_pct();
  totals.procs.push_back(rolled);
}

void AddFreezeStacks(const Skill& skill, const SkillEffect& granted,
                     PassiveTotals& totals) {
  totals.freeze.cap = std::max(totals.freeze.cap, skill.freeze_stack_cap());
  totals.freeze.crit_dmg_per_stack = std::max(
      totals.freeze.crit_dmg_per_stack, granted.crit_dmg_per_freeze_stack());
  totals.freeze.final_dmg_pct_per_stack =
      std::max(totals.freeze.final_dmg_pct_per_stack,
               granted.final_dmg_pct_per_freeze_stack());
  totals.freeze.ied_pct_per_stack = std::max(
      totals.freeze.ied_pct_per_stack, granted.ied_pct_per_freeze_stack());
  if (skill.stun().final_dmg_pct() > 0.0 &&
      skill.stun().lifted_tag() != SKILL_TAG_UNSPECIFIED) {
    totals.stun_lift.lifted_tag = skill.stun().lifted_tag();
    totals.stun_lift.from_skill = skill.name();
  }
  if (skill.mark().final_dmg_pct() > 0.0 &&
      skill.mark().lifted_tag() != SKILL_TAG_UNSPECIFIED) {
    totals.mark_lift.lifted_tag = skill.mark().lifted_tag();
  }
}

void AddScar(const SkillEffect& granted, PassiveTotals& totals) {
  totals.scar.chance = std::max(totals.scar.chance, granted.scar_chance());
  totals.scar.seconds = std::max(totals.scar.seconds, granted.scar_seconds());
  totals.scar.final_dmg_pct =
      std::max(totals.scar.final_dmg_pct, granted.final_dmg_pct_when_scarred());
  totals.scar.enemy_attack_pct = std::max(
      totals.scar.enemy_attack_pct, granted.enemy_attack_pct_when_scarred());
}

void AddDotCount(const Skill& skill, PassiveTotals& totals) {
  totals.condition.dot_count_cap =
      std::max(totals.condition.dot_count_cap, skill.dot_count_cap());
}

// Deferred until FoldMesoExplosion so cross-skill boosts and line counts fold
// after all passives are read.
void AddMesoExplosion(const Skill& skill, const SkillEffect& granted, int level,
                      PassiveTotals& totals) {
  double per_line = granted.meso_hit_pct();
  if (per_line <= 0.0) {
    return;
  }
  totals.meso_strike.credit = skill.name();
  totals.meso_strike.damage_pct += per_line;
  totals.meso_strike.normal_skill_pct += granted.normal_skill_pct();
  totals.meso_lines = SkillLinesAt(skill, level);
}

void AddSkillBonus(const SkillBoost& boost, int level, const std::string& from,
                   SkillBonus& into) {
  SkillEffect aimed = BoostEffectAt(boost, level);
  if (boost.skips_pulse()) {
    into.swing_final_dmg_pct =
        (1.0 + into.swing_final_dmg_pct) * (1.0 + aimed.final_dmg_pct()) - 1.0;
    return;
  }
  into.skill_pct += aimed.skill_pct();
  into.damage_pct += aimed.damage_pct();
  into.boss_pct += aimed.boss_pct();
  into.normal_pct += aimed.normal_pct();
  into.crit_rate += aimed.crit_rate();
  into.ied = CombineIgnoredDefense(into.ied, aimed.ied_pct());
  into.final_dmg_pct =
      (1.0 + into.final_dmg_pct) * (1.0 + aimed.final_dmg_pct()) - 1.0;
  into.final_attack_chance += aimed.final_attack_chance();
  into.final_attack_extra_pct += aimed.final_attack_extra_pct();
  if (boost.has_buff_effect() || boost.has_buff_effect_per_level()) {
    into.buff_effect = EffectAt(
        into.buff_effect,
        EffectAt(boost.buff_effect(), boost.buff_effect_per_level(), level), 2);
  }
  into.dot_skill_pct +=
      boost.dot_skill_pct() + boost.dot_skill_pct_per_level() * (level - 1);
  into.dot_duration_seconds += boost.dot_duration_seconds();
  into.finish_skill_pct += boost.finish_skill_pct() +
                           boost.finish_skill_pct_per_level() * (level - 1);
  if (boost.final_attack_chance_mult() > 0.0) {
    into.final_attack_chance_mult *= boost.final_attack_chance_mult();
  }
  // Bake granting skill's level into base and clear per_level so the target
  // swing doesn't re-apply it at its own level.
  for (const SwingHit& hit : boost.extra_hit()) {
    SwingHit landed = hit;
    *landed.mutable_base() = EffectAt(hit.base(), hit.per_level(), level);
    landed.clear_per_level();
    into.extra_hit.push_back(std::move(landed));
    into.extra_hit_from.push_back(from);
  }
}

void AddSkillBonuses(
    const google::protobuf::RepeatedPtrField<SkillBoost>& boosts, int level,
    const std::string& from, PassiveTotals& totals) {
  for (const SkillBoost& boost : boosts) {
    if (level < boost.min_level()) {
      continue;
    }
    for (const std::string& name :
         totals.boost_heirs != nullptr
             ? BoostTargetNames(boost, *totals.boost_heirs)
             : BoostTargetNames(boost)) {
      AddSkillBonus(boost, level, from, totals.skill_bonus[name]);
    }
  }
}

void AddWoundSources(const Skill& skill, PassiveTotals& totals) {
  const Wound& wound = skill.wound();
  if (wound.max_stacks() <= 0) {
    return;
  }
  for (const Wound::Source& source : wound.source()) {
    SkillBonus& into = totals.skill_bonus[source.skill_name()];
    into.wound_stacks += source.stacks();
    into.wound_max_stacks = wound.max_stacks();
    into.wound_seconds = wound.duration_seconds();
  }
}

// Tracks best lever value per exclusive_group across character and party.
class ExclusiveBest {
 public:
  void Consider(const Skill& skill, const SkillEffect& effect) {
    if (skill.exclusive_group().empty()) {
      return;
    }
    std::map<int, Claim>& group = best_[skill.exclusive_group()];
    std::vector<const google::protobuf::FieldDescriptor*> paid;
    effect.GetReflection()->ListFields(effect, &paid);
    for (const google::protobuf::FieldDescriptor* field : paid) {
      if (field->cpp_type() !=
          google::protobuf::FieldDescriptor::CPPTYPE_DOUBLE) {
        continue;
      }
      double value = effect.GetReflection()->GetDouble(effect, field);
      Claim& claim = group[field->number()];
      // Tie goes to the first skill in catalog order so duplicates pay once.
      if (claim.source.empty() || value > claim.value) {
        claim = Claim{value, skill.name()};
      }
    }
  }

  SkillEffect Thin(const Skill& skill, const SkillEffect& effect) const {
    if (skill.exclusive_group().empty()) {
      return effect;
    }
    std::map<std::string, std::map<int, Claim>>::const_iterator group =
        best_.find(skill.exclusive_group());
    if (group == best_.end()) {
      return effect;
    }
    SkillEffect thinned = effect;
    std::vector<const google::protobuf::FieldDescriptor*> paid;
    thinned.GetReflection()->ListFields(thinned, &paid);
    for (const google::protobuf::FieldDescriptor* field : paid) {
      std::map<int, Claim>::const_iterator claim =
          group->second.find(field->number());
      if (claim != group->second.end() &&
          claim->second.source != skill.name()) {
        thinned.GetReflection()->ClearField(&thinned, field);
      }
    }
    return thinned;
  }

 private:
  struct Claim {
    double value = 0.0;
    std::string source;
  };
  std::map<std::string, std::map<int, Claim>> best_;
};

void ClearSwingLevers(SkillEffect& kept) {
  kept.clear_ied_pct();
  kept.clear_ier_pct();
  kept.clear_boss_pct();
  kept.clear_damage_pct();
  kept.clear_normal_pct();
  kept.clear_crit_rate();
  kept.clear_final_dmg_pct();
  kept.clear_hp_recover_pct();
  kept.clear_meso_drop_cut();
  kept.clear_final_attack_chance_cut();
  kept.clear_max_hp_damage_pct();
}

void AddPassive(const Skill& skill, int level, EquipType weapon,
                const ExclusiveBest& exclusive, PassiveTotals& totals,
                bool offense_only = false) {
  SkillEffect granted = SkillEffectAt(skill, level);
  if (!skill.exclusive_group().empty()) {
    granted = exclusive.Thin(skill, granted);
  }
  if (DealsDamage(skill.kind())) {
    SkillEffect non_swing = granted;
    ClearSwingLevers(non_swing);
    AddEffect(non_swing, totals);
    AddEffect(PassiveEffectAt(skill, level), totals);
  } else {
    AddEffect(granted, totals);
  }
  totals.combo_orbs = std::max(totals.combo_orbs, ComboOrbsAt(skill, level));
  if (!offense_only) {
    AddSkillBonuses(skill.boost(), level, skill.name(), totals);
    AddWoundSources(skill, totals);
    AddFinalAttack(skill, granted, totals);
    AddProc(skill, level, totals);
    AddFreezeStacks(skill, granted, totals);
    AddScar(granted, totals);
    AddDotCount(skill, totals);
    if (skill.kind() == SKILL_KIND_PASSIVE &&
        skill.dot().interval_seconds() > 0.0) {
      totals.dots.push_back(CharacterDot{skill.dot(), level, skill.name()});
    }
    AddMesoExplosion(skill, granted, level, totals);
  }
  for (const WeaponBonus& bonus : skill.weapon_bonus()) {
    if (bonus.required_equip_type_size() > 0 &&
        ListAllowsWeapon(bonus.required_equip_type(), weapon)) {
      AddEffect(bonus.effect(), totals);
      if (!offense_only) {
        AddFinalAttack(skill, bonus.effect(), totals);
      }
    }
  }
}

void FoldMesoExplosion(PassiveTotals& totals) {
  FinalAttackSource& meso = totals.meso_strike;
  if (meso.damage_pct <= 0.0) {
    return;
  }
  std::map<std::string, SkillBonus>::const_iterator boost =
      totals.skill_bonus.find(meso.credit);
  if (boost != totals.skill_bonus.end()) {
    meso.damage_pct += boost->second.skill_pct;
    meso.boss_pct = boost->second.boss_pct;
    meso.damage_bonus_pct = boost->second.damage_pct;
    meso.ied = boost->second.ied;
    meso.crit_rate = boost->second.crit_rate;
    meso.final_dmg_pct = boost->second.final_dmg_pct;
  }
  meso.damage_pct *= totals.meso_lines;
  meso.normal_skill_pct *= totals.meso_lines;
}

void FoldGivenHitBoosts(PassiveTotals& totals) {
  for (std::pair<const std::string, SkillBonus>& entry : totals.skill_bonus) {
    SkillBonus& bonus = entry.second;
    for (std::size_t i = 0; i < bonus.extra_hit.size(); ++i) {
      std::map<std::string, SkillBonus>::const_iterator giver =
          totals.skill_bonus.find(bonus.extra_hit_from[i]);
      if (giver == totals.skill_bonus.end() ||
          giver->second.final_dmg_pct == 0.0) {
        continue;
      }
      SkillEffect& lands = *bonus.extra_hit[i].mutable_base();
      lands.set_final_dmg_pct((1.0 + lands.final_dmg_pct()) *
                                  (1.0 + giver->second.final_dmg_pct) -
                              1.0);
    }
  }
}

void FoldFinalAttackBoosts(PassiveTotals& totals) {
  for (FinalAttackSource& source : totals.final_attacks) {
    std::map<std::string, SkillBonus>::const_iterator boost =
        totals.skill_bonus.find(source.skill_name);
    if (source.skill_name.empty() || boost == totals.skill_bonus.end()) {
      continue;
    }
    // Multiplier applies after additive boosts; values > 1.0 land guaranteed
    // extra hits plus a roll for the remainder.
    source.chance = (source.chance + boost->second.final_attack_chance) *
                    boost->second.final_attack_chance_mult;
    source.damage_bonus_pct += boost->second.damage_pct;
    source.crit_rate += boost->second.crit_rate;
    source.ied = CombineIgnoredDefense(source.ied, boost->second.ied);
    source.final_dmg_pct =
        (1.0 + source.final_dmg_pct) * (1.0 + boost->second.final_dmg_pct) -
        1.0;
    if (!source.owner_swings) {
      source.damage_pct += boost->second.skill_pct;
      source.extra_pct += boost->second.final_attack_extra_pct;
    }
  }
}

void FoldScar(PassiveTotals& totals) {
  if (totals.scar.chance <= 0.0 || totals.scar.seconds <= 0.0) {
    totals.scar = Scar{};
  }
}

void FoldEnemyCondition(PassiveTotals& totals) {
  if (totals.condition.dot_count_cap <= 0) {
    totals.condition.final_dmg_pct_per_dot = 0.0;
  }
}

void FoldFreezeStacks(PassiveTotals& totals) {
  if (totals.freeze.cap <= 0) {
    totals.freeze = FreezeStacks{};
    return;
  }
  totals.freeze.cap += totals.freeze_cap_bonus;
}

void FoldComboOrbs(PassiveTotals& totals) {
  double ring = totals.combo_orbs * (1.0 + totals.combo_orb_gain_pct);
  totals.attack += WholeValue(totals.attack_per_combo_orb * ring);
  totals.boss_pct += totals.boss_pct_per_combo_orb * ring;
  totals.def_grant += WholeValue(totals.def_per_combo_orb * ring);
  double lit = (totals.combo_orbs + totals.final_dmg_combo_orbs) *
               (1.0 + totals.combo_orb_gain_pct);
  double orbs = totals.final_dmg_pct_per_combo_orb * lit;
  totals.final_dmg_pct = (1.0 + totals.final_dmg_pct) * (1.0 + orbs) - 1.0;
}

bool GrantsBuff(const Skill& skill) {
  return LongestBuffDuration(skill.buff()) > 0.0;
}

bool GrantsAnything(const CharacterInstance& character, const Skill& skill,
                    int bonus, Activity activity) {
  return character.HoldsSkillFrom(skill, activity) &&
         SkillGearMet(character, skill, activity) &&
         EffectiveSkillLevel(character, skill, bonus, activity) > 0;
}

// Single-target party grant goes to the lexicographically first non-caster so
// every client picks the same member deterministically.
bool ReachesThisMember(const CharacterInstance& character,
                       const AllyGrant& grant,
                       absl::Span<const CharacterInstance> allies) {
  std::string chosen = character.username();
  for (const CharacterInstance& ally : allies) {
    if (&ally != grant.caster && ally.username() < chosen) {
      chosen = ally.username();
    }
  }
  return chosen == character.username();
}

// What the rest of the party grants this character. The whole list is gathered
// before anything is added, because both filtering rules need every ally read
// first. An ally's own Combat Orders raises what they grant; a level the party
// granted them does not.
std::vector<AllyGrant> PartyGrants(const CharacterInstance& character,
                                   const SkillCatalog& skills,
                                   absl::Span<const CharacterInstance> allies,
                                   Activity activity) {
  std::map<std::string, AllyGrant> best;
  std::vector<AllyGrant> stacking;
  std::set<std::string> superseded;
  for (const CharacterInstance& ally : allies) {
    int bonus = BonusSkillLevels(ally, skills);
    std::set<std::string> theirs =
        DormantSkillNames(ally, skills, bonus, activity);
    for (const Skill* skill_ptr :
         skills.ally_grants_for_job(ally.proto().job())) {
      const Skill& skill = *skill_ptr;
      // An Advanced X includes all of the X it replaces, party part included.
      // So a Bishop gives Blessed Harmony and not the Blessed Ensemble under
      // it.
      if (theirs.count(skill.name()) > 0 ||
          !GrantsAnything(ally, skill, bonus, activity)) {
        continue;
      }
      int level = EffectiveSkillLevel(ally, skill, bonus);
      if (skill.ally_effect_stacks()) {
        stacking.push_back(AllyGrant{&skill, level, &ally});
      } else if (best[skill.name()].level < level) {
        best[skill.name()] = AllyGrant{&skill, level, &ally};
      }
    }
    superseded.insert(theirs.begin(), theirs.end());
  }
  // Neither rule below applies to a stacking grant. It pays for each ally
  // present, so a second Cleric pays a second time.
  std::vector<AllyGrant> grants = std::move(stacking);
  for (const std::pair<const std::string, AllyGrant>& entry : best) {
    // A buff doesn't stack with itself: a character casting Bless already
    // counts their own and gets nothing from the Cleric beside them.
    if (superseded.count(entry.first) > 0 ||
        character.skill_level(*entry.second.skill) > 0) {
      continue;
    }
    grants.push_back(entry.second);
  }
  // This runs last because a grant that lands on one member is still filtered
  // by both rules above: that member gets nothing if they have the skill
  // themselves.
  std::vector<AllyGrant> reaching;
  for (const AllyGrant& grant : grants) {
    if (!grant.skill->ally_grant_reaches_one() ||
        ReachesThisMember(character, grant, allies)) {
      reaching.push_back(grant);
    }
  }
  return reaching;
}

// One active skill from the character's book and the level it counts at. The
// whole list is gathered before anything is added, because an exclusive group
// is settled among all its members.
struct PayingSkill {
  const Skill* skill = nullptr;
  int level = 0;
};

std::vector<PayingSkill> PayingSkills(
    const CharacterInstance& character, const SkillCatalog& skills, int bonus,
    absl::Span<const CharacterInstance> allies, Activity activity,
    StatPreset gear, bool account_only = false) {
  std::set<std::string> superseded =
      account_only ? std::set<std::string>{}
                   : DormantSkillNames(character, skills, bonus, activity);
  const Job job = character.proto().job();
  const std::vector<SkillCatalog::JobSkill>& bucket =
      account_only ? skills.account_for_job(job) : skills.for_job(job);
  std::vector<PayingSkill> paying;
  for (const SkillCatalog::JobSkill& entry : bucket) {
    const Skill& skill = *entry.raw;
    // Read from the gear being weighed, which need not be the activity's.
    if (skill.granted_by_equip()) {
      int level = character.EquipmentSkillLevel(skill, gear);
      if (level > 0 && skill.kind() == SKILL_KIND_PASSIVE) {
        paying.push_back(PayingSkill{entry.for_job, level});
      }
      continue;
    }
    // An Advanced X includes all of the X it replaces rather than a difference,
    // so both must never count. The replaced skill keeps its level and its page
    // but loses its levers. See Skill.supersedes_skill_name.
    if (superseded.count(skill.name()) > 0) {
      continue;
    }
    // Parashock Guard, for example: GMS pays the caster for shielding someone,
    // so a character alone gets nothing. This check is here rather than in
    // GrantsAnything because an idle skill still supersedes.
    if (skill.requires_party() && allies.empty()) {
      continue;
    }
    // Every skill kind is read, not only passives, because GMS puts permanent
    // grants on active skills too, marked "[Passive Effects: ...]". A skill
    // with no levers adds nothing, whatever its kind.
    if (!GrantsAnything(character, skill, bonus, activity)) {
      continue;
    }
    paying.push_back(
        PayingSkill{entry.for_job, EffectiveSkillLevel(character, skill, bonus)});
  }
  return paying;
}

// What an ally's grant is worth at their level.
SkillEffect AllyEffectOf(const AllyGrant& grant) {
  return EffectAt(grant.skill->ally_base(), grant.skill->ally_per_level(),
                  grant.level);
}

// A buff's party part: the caster's level sets it, and their INT scales
// whatever the buff says scales. The caster's own part is read too, since a
// party share is a slice of what the caster gets.
SkillEffect AllyBuffEffect(const Buff& buff, const BuffUp& up) {
  SkillEffect half =
      EffectAt(buff.ally_base(), buff.ally_per_level(), up.caster_level);
  if (buff.ally_int_lever().empty()) {
    return half;
  }
  return GrownByCasterInt(buff, half, BuffEffectAt(buff, up.caster_level),
                          up.caster_int, up.party_size);
}

// Adds one active buff. A buff grants what a passive grants while it is up, and
// is added the same way, as its own source. So its ignored defence combines
// with the character's instead of adding.
void AddStandingBuff(const CharacterInstance& character, const BuffUp& up,
                     int bonus, bool in_company, StatPreset gear,
                     PassiveTotals& totals) {
  const Skill& skill = *up.skill;
  // An ally's buff is read from its party part at the ally's level. Only its
  // levers count; a Final Attack or a boost follows the caster's own swings.
  if (up.caster != nullptr) {
    AddEffect(AllyBuffEffect(skill.buff(), up), totals);
    return;
  }
  int level = EffectiveSkillLevel(character, skill, bonus);
  if (skill.granted_by_equip()) {
    level = character.EquipmentSkillLevel(skill, gear);
  }
  SkillEffect held = up.opening ? OpeningEffectAt(skill.buff().opening(), level)
                                : BuffEffectAt(skill.buff(), level);
  std::map<std::string, SkillBonus>::const_iterator boost =
      totals.skill_bonus.find(skill.name());
  if (boost != totals.skill_bonus.end()) {
    held = EffectAt(held, boost->second.buff_effect, 2);
  }
  AddEffect(held, totals);
  // The share the buff gives only while in a party. It gets its own AddEffect
  // call rather than being summed into the one above, so two final damage
  // shares multiply. See Buff.with_party_base.
  if (in_company && (skill.buff().has_with_party_base() ||
                     skill.buff().has_with_party_per_level())) {
    AddEffect(EffectAt(skill.buff().with_party_base(),
                       skill.buff().with_party_per_level(), level),
              totals);
  }
  // A buff can give a Final Attack while it is up, and what triggers it belongs
  // to the skill, so it goes through AddFinalAttack, not only AddEffect.
  AddFinalAttack(skill, held, totals);
  // What the buff gives a named skill goes through the same path as a permanent
  // boost. Only the buff's uptime makes it temporary.
  AddSkillBonuses(skill.buff().boost(), level, skill.name(), totals);
}

// Sums every passive the character has learned. HP needs its whole flat total
// before any percentage applies, so nothing is folded here.
// What LearnedPassives adds before any buff, which every buff combination
// shares.
struct PassivesBeforeBuffs {
  PassiveTotals totals;
  int bonus = 0;
  bool in_company = false;
  StatPreset gear = StatPreset::kFirst;
  std::vector<AllyGrant> party;
  ExclusiveBest exclusive;
};

PassivesBeforeBuffs LearnedBeforeBuffs(
    const CharacterInstance& character, const SkillCatalog& skills,
    absl::Span<const CharacterInstance> allies, Activity activity,
    StatPreset gear, bool account_only = false, bool offense_only = false) {
  PassivesBeforeBuffs before;
  PassiveTotals& totals = before.totals;
  if (!account_only) {
    if (!offense_only) {
      totals.boost_heirs = &skills.boost_heirs();
    }
    before.bonus = BonusSkillLevels(character, skills, allies);
    before.in_company = !allies.empty();
    before.party = PartyGrants(character, skills, allies, activity);
  }
  EquipType weapon = character.weapon_type(gear);
  std::vector<PayingSkill> paying = PayingSkills(
      character, skills, before.bonus, allies, activity, gear, account_only);
  before.gear = gear;
  // Both sources use one group table: a group includes everything that pays
  // into it, from the character's own book and the party alike.
  ExclusiveBest& exclusive = before.exclusive;
  for (const PayingSkill& entry : paying) {
    if (!entry.skill->exclusive_group().empty()) {
      exclusive.Consider(
          *entry.skill,
          EffectAt(entry.skill->base(), entry.skill->per_level(), entry.level));
    }
  }
  for (const AllyGrant& grant : before.party) {
    if (!grant.skill->exclusive_group().empty()) {
      exclusive.Consider(*grant.skill, AllyEffectOf(grant));
    }
  }
  for (const PayingSkill& entry : paying) {
    AddPassive(*entry.skill, entry.level, weapon, exclusive, totals,
               offense_only);
  }
  // A set bonus grants what a passive grants, so it is added the same way. It
  // has no level: a tier is worth what it says at any character level.
  for (const SkillEffect& bonus : character.set_bonuses(gear)) {
    AddEffect(bonus, totals);
  }
  return before;
}

PassiveTotals LearnedWithBuffs(const CharacterInstance& character,
                               const PassivesBeforeBuffs& before,
                               absl::Span<const BuffUp> buffs_up) {
  PassiveTotals totals = before.totals;
  for (const BuffUp& up : buffs_up) {
    AddStandingBuff(character, up, before.bonus, before.in_company, before.gear,
                    totals);
  }
  // What the party grants them, at each caster's level, added the same way.
  for (const AllyGrant& grant : before.party) {
    AddEffect(before.exclusive.Thin(*grant.skill, AllyEffectOf(grant)), totals);
  }
  FoldMesoExplosion(totals);
  FoldFinalAttackBoosts(totals);
  FoldGivenHitBoosts(totals);
  FoldFreezeStacks(totals);
  FoldScar(totals);
  FoldEnemyCondition(totals);
  FoldComboOrbs(totals);
  return totals;
}

PassiveTotals LearnedPassives(const CharacterInstance& character,
                              const SkillCatalog& skills,
                              absl::Span<const BuffUp> buffs_up,
                              absl::Span<const CharacterInstance> allies,
                              Activity activity,
                              std::optional<StatPreset> worn = std::nullopt) {
  // The character's own gear preset. An ally's comes from their own activity.
  const StatPreset gear =
      worn.value_or(character.SlotFor(PresetKind::kEquip, activity));
  return LearnedWithBuffs(
      character, LearnedBeforeBuffs(character, skills, allies, activity, gear),
      buffs_up);
}

// What the Hyper Stats add on top of the skill book. The four stats are added
// here rather than to the allocation because GMS treats them as final stats: no
// percentage applies to them. Arcane Force is skipped because the damage
// formula doesn't use it.
template <typename Totals>
void AddHyperStats(const CharacterInstance& character, StatPreset slot,
                   Totals& totals) {
  static_assert(HyperStatField_ARRAYSIZE == 16,
                "a new Hyper Stat needs somewhere to land");
  if (character.proto().level() < kHyperStatUnlockLevel) {
    return;
  }
  totals.str +=
      static_cast<int>(character.hyper_stat_bonus(HYPER_STAT_FIELD_STR, slot));
  totals.dex +=
      static_cast<int>(character.hyper_stat_bonus(HYPER_STAT_FIELD_DEX, slot));
  totals.int_ +=
      static_cast<int>(character.hyper_stat_bonus(HYPER_STAT_FIELD_INT, slot));
  totals.luk +=
      static_cast<int>(character.hyper_stat_bonus(HYPER_STAT_FIELD_LUK, slot));
  totals.max_hp_pct +=
      character.hyper_stat_bonus(HYPER_STAT_FIELD_MAX_HP, slot) /
      kPercentToFraction;
  totals.crit_rate +=
      character.hyper_stat_bonus(HYPER_STAT_FIELD_CRIT_RATE, slot) /
      kPercentToFraction;
  totals.crit_dmg +=
      character.hyper_stat_bonus(HYPER_STAT_FIELD_CRIT_DAMAGE, slot) /
      kPercentToFraction;
  // Ignored defence combines multiplicatively with the book's, as usual.
  totals.ied = CombineIgnoredDefense(
      totals.ied, character.hyper_stat_bonus(HYPER_STAT_FIELD_IED, slot) /
                      kPercentToFraction);
  totals.damage_pct +=
      character.hyper_stat_bonus(HYPER_STAT_FIELD_DAMAGE, slot) /
      kPercentToFraction;
  totals.boss_pct +=
      character.hyper_stat_bonus(HYPER_STAT_FIELD_BOSS_DAMAGE, slot) /
      kPercentToFraction;
  totals.normal_pct +=
      character.hyper_stat_bonus(HYPER_STAT_FIELD_NORMAL_DAMAGE, slot) /
      kPercentToFraction;
  // One stat raises both attacks, so a magician and a warrior use the same row.
  int attack = static_cast<int>(
      character.hyper_stat_bonus(HYPER_STAT_FIELD_ATTACK, slot));
  totals.attack += attack;
  totals.magic_attack += attack;
  totals.exp_pct += character.hyper_stat_bonus(HYPER_STAT_FIELD_EXP, slot) /
                    kPercentToFraction;
}

// The HEXA Stat nodes. Their main stat is the job's primary stat and, like a
// Hyper Stat's, final; attack scales with the other sources.
template <typename Totals>
void AddHexaStats(const CharacterInstance& character, Totals& totals) {
  if (character.proto().job_stage() < kSixthJobStage) {
    return;
  }
  const HexaStatTotals hexa = HexaStatTotalsFor(character.proto().hexa_stats(),
                                                character.proto().level());
  switch (PrimaryStatField(character.proto().job())) {
    case STAT_FIELD_DEX:
      totals.dex += hexa.main_stat;
      break;
    case STAT_FIELD_INT:
      totals.int_ += hexa.main_stat;
      break;
    case STAT_FIELD_LUK:
      totals.luk += hexa.main_stat;
      break;
    default:
      totals.str += hexa.main_stat;
      break;
  }
  totals.attack += hexa.attack;
  totals.magic_attack += hexa.attack;
  totals.crit_dmg += hexa.crit_dmg;
  totals.boss_pct += hexa.boss_pct;
  totals.damage_pct += hexa.damage_pct;
  totals.ied = CombineIgnoredDefense(totals.ied, hexa.ied);
}

// What Inner Ability adds, line by line. Its stats are final stats, like Hyper
// Stats, but its attack lines are not: GMS scales them like any other source. A
// line below the unlock level gives nothing, so the panel and its stats unlock
// together.
template <typename Totals>
void AddInnerAbility(const CharacterInstance& character, StatPreset slot,
                     Totals& totals) {
  static_assert(AbilityLineType_ARRAYSIZE == 17,
                "a new Inner Ability line needs somewhere to land");
  if (!character.inner_ability_unlocked()) {
    return;
  }
  for (const AbilityLine& line : character.ability(slot).lines()) {
    const int value = AbilityLineValue(line.type(), line.rank());
    const double share = value / kPercentToFraction;
    switch (line.type()) {
      case ABILITY_LINE_TYPE_STR:
        totals.str += value;
        break;
      case ABILITY_LINE_TYPE_DEX:
        totals.dex += value;
        break;
      case ABILITY_LINE_TYPE_INT:
        totals.int_ += value;
        break;
      case ABILITY_LINE_TYPE_LUK:
        totals.luk += value;
        break;
      case ABILITY_LINE_TYPE_ALL_STATS:
        totals.str += value;
        totals.dex += value;
        totals.int_ += value;
        totals.luk += value;
        break;
      case ABILITY_LINE_TYPE_MAX_HP:
        totals.hp_grant += value;
        break;
      case ABILITY_LINE_TYPE_MAX_HP_PCT:
        totals.max_hp_pct += share;
        break;
      case ABILITY_LINE_TYPE_ATTACK:
        totals.attack += value;
        break;
      case ABILITY_LINE_TYPE_MAGIC_ATTACK:
        totals.magic_attack += value;
        break;
      case ABILITY_LINE_TYPE_CRIT_RATE:
        totals.crit_rate += share;
        break;
      case ABILITY_LINE_TYPE_BOSS_DAMAGE:
        totals.boss_pct += share;
        break;
      case ABILITY_LINE_TYPE_NORMAL_DAMAGE:
        totals.normal_pct += share;
        break;
      case ABILITY_LINE_TYPE_BUFF_DURATION:
        totals.buff_duration_pct += share;
        break;
      case ABILITY_LINE_TYPE_ITEM_DROP:
        totals.item_drop_pct += share;
        break;
      case ABILITY_LINE_TYPE_MESO:
        totals.meso_pct += share;
        break;
      case ABILITY_LINE_TYPE_ATTACK_SPEED:
        totals.attack_speed_bonus += value;
        break;
      case ABILITY_LINE_TYPE_UNSPECIFIED:
      default:
        break;
    }
  }
}

// What the Legion's points buy in the preset `activity` uses. The four stats
// are not final stats, so this runs before the %stat lines read the pile.
// Clamps per stat and applies the remaining-points cap in ascending LegionStat
// order without allocating a map.
template <typename Totals>
void AddLegionPoints(const CharacterInstance& character,
                     const LegionSummary& summary, Activity activity,
                     Totals& totals) {
  static_assert(LegionStat_ARRAYSIZE == 17,
                "a new Legion stat needs somewhere to land");
  const LegionPreset& preset = PresetOf(
      character.legion(), character.SlotFor(PresetKind::kLegion, activity));
  int capped[LegionStat_ARRAYSIZE] = {};
  for (const auto& [stat, spent] : preset.points()) {
    if (stat <= 0 || stat >= LegionStat_ARRAYSIZE ||
        !LegionStat_IsValid(stat)) {
      continue;
    }
    const int c = std::min(
        spent, LegionStatCap(static_cast<LegionStat>(stat), summary.rank));
    if (c > 0) {
      capped[stat] = c;
    }
  }
  int left = summary.points;
  for (int i = 1; i < LegionStat_ARRAYSIZE && left > 0; ++i) {
    const int points = std::min(capped[i], left);
    if (points <= 0) {
      continue;
    }
    left -= points;
    const LegionStat stat = static_cast<LegionStat>(i);
    const double value = points * LegionPerPoint(stat);
    const int whole = static_cast<int>(value);
    switch (stat) {
      case LEGION_STAT_STR:
        totals.str += whole;
        break;
      case LEGION_STAT_DEX:
        totals.dex += whole;
        break;
      case LEGION_STAT_INT:
        totals.int_ += whole;
        break;
      case LEGION_STAT_LUK:
        totals.luk += whole;
        break;
      case LEGION_STAT_MAX_HP:
        totals.hp_grant += whole;
        break;
      case LEGION_STAT_MAX_MP:
        totals.mp_grant += whole;
        break;
      case LEGION_STAT_ATTACK:
        totals.attack += whole;
        break;
      case LEGION_STAT_MAGIC_ATTACK:
        totals.magic_attack += whole;
        break;
      case LEGION_STAT_STATUS_RESISTANCE:
        totals.status_resistance += value;
        break;
      case LEGION_STAT_EXP:
        totals.exp_pct += value;
        break;
      case LEGION_STAT_CRIT_RATE:
        totals.crit_rate += value;
        break;
      case LEGION_STAT_BOSS_DAMAGE:
        totals.boss_pct += value;
        break;
      case LEGION_STAT_NORMAL_DAMAGE:
        totals.normal_pct += value;
        break;
      case LEGION_STAT_BUFF_DURATION:
        totals.buff_duration_pct += value;
        break;
      case LEGION_STAT_IED:
        totals.ied = CombineIgnoredDefense(totals.ied, value);
        break;
      case LEGION_STAT_CRIT_DAMAGE:
        totals.crit_dmg += value;
        break;
      default:
        break;
    }
  }
}

// What every ranked character's job gives. Its four stats are final stats, so
// this runs after the fold, beside the Hyper Stats.
template <typename Totals>
void AddLegionJobEffects(const LegionSummary& summary, Totals& totals) {
  const LegionJobEffects& effects = summary.job_effects;
  totals.str += effects.str;
  totals.dex += effects.dex;
  totals.int_ += effects.int_;
  totals.luk += effects.luk;
  totals.max_hp_pct += effects.max_hp_pct;
  totals.crit_rate += effects.crit_rate;
}

// The flat stats `potential` gives a character at `level` whose four stats
// total `pile`: its own flat lines, plus the share its %stat lines take of the
// pile once those flat lines are added. It is shared with PotentialStatGrant so
// the two can't drift apart.
//
// A %stat line multiplies the AP pool, worn gear, the book's flat grants
// (Maple Warrior's among them) and the potential's own flat lines. It skips the
// final-stat sources, which is why the symbols are taken back off.
EquipStats PotentialFlatGrant(const int pile[4], int level,
                              const PotentialTotals& potential,
                              std::array<int, 4>* base_out = nullptr,
                              std::array<int, 4>* granted_out = nullptr) {
  EquipStats flat = potential.flat;
  const EquipStats& per_step = potential.per_9_levels;
  const int steps = level / 9;
  flat.set_str(flat.str() + per_step.str() * steps);
  flat.set_dex(flat.dex() + per_step.dex() * steps);
  flat.set_int_(flat.int_() + per_step.int_() * steps);
  flat.set_luk(flat.luk() + per_step.luk() * steps);
  const int base[4] = {
      pile[0] + flat.str(),
      pile[1] + flat.dex(),
      pile[2] + flat.int_(),
      pile[3] + flat.luk(),
  };
  const double share[4] = {potential.str_pct, potential.dex_pct,
                           potential.int_pct, potential.luk_pct};
  int granted[4];
  for (int i = 0; i < 4; ++i) {
    granted[i] =
        static_cast<int>(std::floor(base[i] * share[i] + kPercentEpsilon));
  }
  if (base_out != nullptr) {
    std::copy(std::begin(base), std::end(base), base_out->begin());
  }
  if (granted_out != nullptr) {
    std::copy(std::begin(granted), std::end(granted), granted_out->begin());
  }
  EquipStats paid;
  paid.set_str(flat.str() + granted[0]);
  paid.set_dex(flat.dex() + granted[1]);
  paid.set_int_(flat.int_() + granted[2]);
  paid.set_luk(flat.luk() + granted[3]);
  paid.set_max_hp(flat.max_hp());
  return paid;
}

// Adds `from` to `into`, the way two worn items' potentials add.
void AddPotentialTotals(const PotentialTotals& from, PotentialTotals& into) {
  const EquipStats flats[] = {into.flat, from.flat};
  into.flat = SumEquipStats(absl::MakeConstSpan(flats));
  const EquipStats steps[] = {into.per_9_levels, from.per_9_levels};
  into.per_9_levels = SumEquipStats(absl::MakeConstSpan(steps));
  into.str_pct += from.str_pct;
  into.dex_pct += from.dex_pct;
  into.int_pct += from.int_pct;
  into.luk_pct += from.luk_pct;
  into.max_hp_pct += from.max_hp_pct;
  into.attack_pct += from.attack_pct;
  into.magic_attack_pct += from.magic_attack_pct;
  into.damage_pct += from.damage_pct;
  into.boss_pct += from.boss_pct;
  into.ied = CombineIgnoredDefense(into.ied, from.ied);
  into.crit_dmg += from.crit_dmg;
  into.crit_rate += from.crit_rate;
  into.meso_pct += from.meso_pct;
  into.item_drop_pct += from.item_drop_pct;
  into.cooldown_seconds += from.cooldown_seconds;
}

// Summoned familiars' lines join the worn potentials': GMS's familiar lines
// read like potential lines, so a %stat line scales the same pile. Their flat
// attack and boss drop line have no potential twin and are taken here and in
// AddDropAndMesoRates. GMS's Combat Power leaves them out.
void AddPotentials(const CharacterInstance& character, Activity activity,
                   StatPreset worn, bool with_familiars,
                   PassiveTotals& totals) {
  PotentialTotals potential = character.potential_totals(worn);
  if (with_familiars) {
    const FamiliarTotals familiars = character.familiar_totals(activity);
    AddPotentialTotals(familiars.lines, potential);
    totals.attack += familiars.attack;
    totals.magic_attack += familiars.attack;
  }
  potential.str_pct += totals.stat_pct;
  potential.dex_pct += totals.stat_pct;
  potential.int_pct += totals.stat_pct;
  potential.luk_pct += totals.stat_pct;
  // Everything a %stat line multiplies: AP, worn non-symbol gear, and passives.
  const AllocatedStats& allocated = character.proto().allocated_stats();
  const EquipStats& worn_stats = character.equip_stats(worn);
  const EquipStats& symbols = character.symbol_stats(worn);
  const int pile[4] = {
      allocated.str() + worn_stats.str() - symbols.str() + totals.str,
      allocated.dex() + worn_stats.dex() - symbols.dex() + totals.dex,
      allocated.int_() + worn_stats.int_() - symbols.int_() + totals.int_,
      allocated.luk() + worn_stats.luk() - symbols.luk() + totals.luk,
  };
  std::copy(std::begin(pile), std::end(pile), totals.stat_pile.begin());
  const EquipStats paid =
      PotentialFlatGrant(pile, character.proto().level(), potential,
                         &totals.stat_base, &totals.stat_from_pct);
  totals.stat_share = {potential.str_pct, potential.dex_pct, potential.int_pct,
                       potential.luk_pct};
  totals.potential_stats = paid;
  totals.str += paid.str();
  totals.dex += paid.dex();
  totals.int_ += paid.int_();
  totals.luk += paid.luk();
  totals.hp_grant += paid.max_hp();

  totals.max_hp_pct += potential.max_hp_pct;
  totals.attack_pct += potential.attack_pct;
  totals.magic_attack_pct += potential.magic_attack_pct;
  totals.damage_pct += potential.damage_pct;
  totals.boss_pct += potential.boss_pct;
  totals.ied = CombineIgnoredDefense(totals.ied, potential.ied);
  totals.crit_dmg += potential.crit_dmg;
  totals.crit_rate += potential.crit_rate;
  // This is worn, so it shares the worn cap.
  totals.equip_meso_pct += potential.meso_pct;
  totals.item_drop_pct += potential.item_drop_pct;
  totals.cooldown_reduction_seconds += potential.cooldown_seconds;
}

// Scalar-only twin of AddPotentials for OffenseBasis::Offense(). Keeps exact
// floating-point parenthesization and avoids EquipStats proto allocations.
void AddPotentialsOffense(const CharacterInstance& character, StatPreset worn,
                          const FamiliarTotals& familiars,
                          OffenseScalars& totals) {
  const PotentialTotals& worn_pot = character.potential_totals(worn);
  const PotentialTotals& fam = familiars.lines;
  const int steps = character.proto().level() / 9;
  const int flat_str = worn_pot.flat.str() + fam.flat.str() +
                       (worn_pot.per_9_levels.str() + fam.per_9_levels.str()) *
                           steps;
  const int flat_dex = worn_pot.flat.dex() + fam.flat.dex() +
                       (worn_pot.per_9_levels.dex() + fam.per_9_levels.dex()) *
                           steps;
  const int flat_int = worn_pot.flat.int_() + fam.flat.int_() +
                       (worn_pot.per_9_levels.int_() +
                        fam.per_9_levels.int_()) *
                           steps;
  const int flat_luk = worn_pot.flat.luk() + fam.flat.luk() +
                       (worn_pot.per_9_levels.luk() + fam.per_9_levels.luk()) *
                           steps;
  totals.attack += familiars.attack;
  totals.magic_attack += familiars.attack;

  const double str_pct = (worn_pot.str_pct + fam.str_pct) + totals.stat_pct;
  const double dex_pct = (worn_pot.dex_pct + fam.dex_pct) + totals.stat_pct;
  const double int_pct = (worn_pot.int_pct + fam.int_pct) + totals.stat_pct;
  const double luk_pct = (worn_pot.luk_pct + fam.luk_pct) + totals.stat_pct;

  const AllocatedStats& allocated = character.proto().allocated_stats();
  const EquipStats& worn_stats = character.equip_stats(worn);
  const EquipStats& symbols = character.symbol_stats(worn);
  const int base_str =
      allocated.str() + worn_stats.str() - symbols.str() + totals.str +
      flat_str;
  const int base_dex =
      allocated.dex() + worn_stats.dex() - symbols.dex() + totals.dex +
      flat_dex;
  const int base_int =
      allocated.int_() + worn_stats.int_() - symbols.int_() + totals.int_ +
      flat_int;
  const int base_luk =
      allocated.luk() + worn_stats.luk() - symbols.luk() + totals.luk +
      flat_luk;
  totals.str +=
      flat_str + static_cast<int>(std::floor(base_str * str_pct +
                                             kPercentEpsilon));
  totals.dex +=
      flat_dex + static_cast<int>(std::floor(base_dex * dex_pct +
                                             kPercentEpsilon));
  totals.int_ +=
      flat_int + static_cast<int>(std::floor(base_int * int_pct +
                                             kPercentEpsilon));
  totals.luk +=
      flat_luk + static_cast<int>(std::floor(base_luk * luk_pct +
                                             kPercentEpsilon));

  totals.attack_pct += worn_pot.attack_pct + fam.attack_pct;
  totals.magic_attack_pct += worn_pot.magic_attack_pct + fam.magic_attack_pct;
  totals.damage_pct += worn_pot.damage_pct + fam.damage_pct;
  totals.boss_pct += worn_pot.boss_pct + fam.boss_pct;
  totals.ied = CombineIgnoredDefense(
      totals.ied, CombineIgnoredDefense(worn_pot.ied, fam.ied));
  totals.crit_dmg += worn_pot.crit_dmg + fam.crit_dmg;
  totals.crit_rate += worn_pot.crit_rate + fam.crit_rate;
}

// Applies Maple Warrior to the AP spent. It grants what a ring grants, so it
// goes into the passives' flat stats, which %stat then multiplies. It is done
// here rather than in AddEffect because a skill's levers don't know who holds
// them.
//
// Each stat is rounded down, as GMS does, after the same nudge FoldPercent
// uses. Maple World Goddess's Blessing multiplies the share before it is
// applied, which is why this happens here.
template <typename Totals>
void FoldApStats(const AllocatedStats& allocated, Totals& totals) {
  if (totals.ap_stat_pct <= 0.0) {
    return;
  }
  const int stats[] = {allocated.str(), allocated.dex(), allocated.int_(),
                       allocated.luk()};
  const double share = totals.ap_stat_pct * (1.0 + totals.ap_stat_bonus_pct);
  int granted[4];
  for (int i = 0; i < 4; ++i) {
    granted[i] =
        static_cast<int>(std::floor(stats[i] * share + kPercentEpsilon));
  }
  totals.str += granted[0];
  totals.dex += granted[1];
  totals.int_ += granted[2];
  totals.luk += granted[3];
}

// A flat total plus a percentage of it, with the fraction dropped. Every
// percentage on a stat pile goes through here. The nudge before the floor
// handles summed per-level steps: 16 levels of +1% is 0.15999..., which would
// otherwise lose a whole point.
int FoldPercent(int flat, double pct) {
  return static_cast<int>(std::floor(flat * (1.0 + pct) + kPercentEpsilon));
}

}  // namespace

// Must stay in sync with SwingLeversOf below.
SkillEffect WithoutSwingLevers(const SkillEffect& effect) {
  SkillEffect kept = effect;
  ClearSwingLevers(kept);
  return kept;
}

SkillEffect SwingLeversOf(const SkillEffect& effect) {
  SkillEffect swing;
  swing.set_ied_pct(effect.ied_pct());
  swing.set_ier_pct(effect.ier_pct());
  swing.set_boss_pct(effect.boss_pct());
  swing.set_damage_pct(effect.damage_pct());
  swing.set_normal_pct(effect.normal_pct());
  swing.set_crit_rate(effect.crit_rate());
  swing.set_final_dmg_pct(effect.final_dmg_pct());
  swing.set_hp_recover_pct(effect.hp_recover_pct());
  swing.set_meso_drop_cut(effect.meso_drop_cut());
  swing.set_final_attack_chance_cut(effect.final_attack_chance_cut());
  swing.set_max_hp_damage_pct(effect.max_hp_damage_pct());
  return swing;
}

namespace {

// GMS's cap on item drop rate from every source together (+400%).
constexpr double kItemDropCap = 4.00;

bool SkillAllowsWeapon(const Skill& skill, EquipType weapon) {
  return ListAllowsWeapon(skill.required_equip_type(), weapon);
}

}  // namespace

int BonusSkillLevels(const CharacterInstance& character,
                     const SkillCatalog& skills,
                     absl::Span<const CharacterInstance> allies) {
  // What each source gives, keyed by its exclusive group, or by its own name if
  // it has none, so two ungrouped sources still add up. A group gives its best
  // value rather than the sum, like every other lever.
  std::map<std::string, double> by_source;
  for (const Skill* skill_ptr : skills.bonus_level_skills()) {
    const Skill& skill = *skill_ptr;
    // Their whole book, common nodes included, so this uses HoldsSkillFrom
    // rather than the advancement, which no common node names.
    if (!character.HoldsSkillFrom(skill)) {
      continue;
    }
    int level = character.skill_level(skill);
    if (level > 0) {
      double& paid =
          by_source[skill.exclusive_group().empty() ? skill.name()
                                                    : skill.exclusive_group()];
      paid = std::max(paid,
                      skill.base().skill_level_bonus() +
                          skill.per_level().skill_level_bonus() * (level - 1));
    }
  }
  double bonus = 0.0;
  for (const std::pair<const std::string, double>& source : by_source) {
    bonus += source.second;
  }
  // If the character has no granting skill of their own, the party's counts, as
  // in PartyGrants' buff rule. It is read at the ally's learned level. A skill
  // that grants levels never receives them, so this can't loop.
  if (bonus <= 0.0) {
    for (const CharacterInstance& ally : allies) {
      for (const Skill* skill_ptr : skills.ally_bonus_level_skills()) {
        const Skill& skill = *skill_ptr;
        int level = ally.skill_level(skill);
        if (level <= 0 || !ally.HoldsSkillFrom(skill)) {
          continue;
        }
        bonus = std::max(bonus, skill.ally_base().skill_level_bonus() +
                                    skill.ally_per_level().skill_level_bonus() *
                                        (level - 1));
      }
    }
  }
  // Floored after a nudge: the per-level step can't be written exactly, so the
  // top of the ladder lands just under the whole level it should reach.
  return static_cast<int>(std::floor(bonus + kPercentEpsilon));
}

int BonusSkillLevels(const CharacterInstance& character,
                     const std::map<std::string, Skill>& skills,
                     absl::Span<const CharacterInstance> allies) {
  return BonusSkillLevels(character, SkillCatalog::Build(skills), allies);
}

int LevelWithBonus(const Skill& skill, int learned, int bonus) {
  if (learned <= 0 || GrantsSkillLevels(skill) || !TakesGrantedLevels(skill)) {
    return learned;
  }
  int ceiling = SkillMaxLevel(skill);
  if (skill.exceeds_master_level()) {
    ceiling += kLevelsPastMasterLevel;
  }
  return std::min(learned + bonus, ceiling);
}

int EffectiveSkillLevel(const CharacterInstance& character, const Skill& skill,
                        int bonus, Activity activity) {
  return LevelWithBonus(skill, character.skill_level(skill, activity), bonus);
}

std::set<std::string> DormantSkillNames(const CharacterInstance& character,
                                        const SkillCatalog& skills, int bonus,
                                        Activity activity) {
  std::set<std::string> names;
  for (const Skill* skill_ptr :
       skills.supersedes_for_job(character.proto().job())) {
    const Skill& skill = *skill_ptr;
    // A skill that grants nothing replaces nothing. An unlearned Piercing Arrow
    // II leaves the Piercing Arrow it will later replace still swinging.
    if (GrantsAnything(character, skill, bonus, activity)) {
      names.insert(skill.supersedes_skill_name());
    }
  }
  for (const Skill* skill_ptr : skills.replaces_skills()) {
    const Skill& skill = *skill_ptr;
    // One row of the book shows one of the two forms, and the toggle picks
    // which. A character who never learned the toggle has it off, so every form
    // is dormant for them.
    if (character.SkillToggledOn(skill.toggle_skill_name())) {
      names.insert(skill.replaces_skill_name());
    } else {
      names.insert(skill.name());
    }
  }
  return names;
}

std::set<std::string> DormantSkillNames(
    const CharacterInstance& character,
    const std::map<std::string, Skill>& skills, int bonus, Activity activity) {
  return DormantSkillNames(character, SkillCatalog::Build(skills), bonus,
                           activity);
}

bool BarredFrom(const Skill& skill, Activity activity) {
  if (activity == Activity::kBossing) {
    return skill.farming_only();
  }
  return skill.hexa_node() == HEXA_NODE_KIND_ORIGIN ||
         skill.hexa_node() == HEXA_NODE_KIND_ASCENT;
}

bool SkillGearMet(const CharacterInstance& character, const Skill& skill,
                  Activity activity) {
  const StatPreset gear = character.SlotFor(PresetKind::kEquip, activity);
  if (skill.requires_secondary() && !character.has_secondary(gear)) {
    return false;
  }
  return SkillAllowsWeapon(skill, character.weapon_type(gear));
}

std::vector<const Skill*> BuffSkillsFor(const CharacterInstance& character,
                                        const SkillCatalog& skills,
                                        Activity activity) {
  std::vector<const Skill*> buffs;
  std::set<std::string> dormant = DormantSkillNames(
      character, skills, BonusSkillLevels(character, skills), activity);
  for (const Skill* skill_ptr : skills.buffs_for_job(character.proto().job())) {
    const Skill& skill = *skill_ptr;
    // The three checks every passive passes (whose book, what gear, what
    // level), plus one shared with swings: a skill the book isn't showing has
    // no buff to cast.
    if (!character.HoldsSkillFrom(skill, activity) ||
        !SkillGearMet(character, skill, activity) ||
        character.skill_level(skill, activity) <= 0 ||
        dormant.count(skill.name()) > 0 || BarredFrom(skill, activity)) {
      continue;
    }
    buffs.push_back(&skill);
  }
  return buffs;
}

std::vector<const Skill*> BuffSkillsFor(
    const CharacterInstance& character,
    const std::map<std::string, Skill>& skills, Activity activity) {
  // Temporary bridge until callers pass SkillCatalog; scans `skills` directly
  // so returned pointers point into the caller's map.
  const SkillCatalog catalog = SkillCatalog::Build(skills);
  std::vector<const Skill*> buffs;
  std::set<std::string> dormant = DormantSkillNames(
      character, catalog, BonusSkillLevels(character, catalog), activity);
  for (const std::pair<const std::string, Skill>& entry : skills) {
    const Skill& skill = entry.second;
    if (!GrantsBuff(skill) || !character.HoldsSkillFrom(skill, activity) ||
        !SkillGearMet(character, skill, activity) ||
        character.skill_level(skill, activity) <= 0 ||
        dormant.count(skill.name()) > 0 || BarredFrom(skill, activity)) {
      continue;
    }
    buffs.push_back(&skill);
  }
  return buffs;
}

double BuffDurationPctFor(const CharacterInstance& character,
                          const SkillCatalog& skills) {
  return LearnedPassives(character, skills, {}, {}, Activity::kFarming)
      .buff_duration_pct;
}

double BuffDurationPctFor(const CharacterInstance& character,
                          const std::map<std::string, Skill>& skills) {
  return BuffDurationPctFor(character, SkillCatalog::Build(skills));
}

std::vector<AllyGrant> AllyBuffsFor(
    const CharacterInstance& character, const SkillCatalog& skills,
    absl::Span<const CharacterInstance> allies) {
  std::vector<AllyGrant> buffs;
  for (const AllyGrant& grant :
       PartyGrants(character, skills, allies, Activity::kFarming)) {
    if (GrantsBuffToAllies(*grant.skill)) {
      buffs.push_back(grant);
    }
  }
  return buffs;
}

std::vector<AllyGrant> AllyBuffsFor(
    const CharacterInstance& character,
    const std::map<std::string, Skill>& skills,
    absl::Span<const CharacterInstance> allies) {
  // Temporary bridge until callers pass SkillCatalog; resolves returned
  // pointers back into `skills`.
  const SkillCatalog catalog = SkillCatalog::Build(skills);
  std::vector<AllyGrant> buffs = AllyBuffsFor(character, catalog, allies);
  for (AllyGrant& grant : buffs) {
    for (const std::pair<const std::string, Skill>& entry : skills) {
      if (entry.second.name() == grant.skill->name() &&
          entry.second.SerializeAsString() ==
              grant.skill->SerializeAsString()) {
        grant.skill = &entry.second;
        break;
      }
    }
  }
  return buffs;
}

namespace {

// Worn %HP/%MP adds to skills' share rather than compounding.
void AddPools(int level, const AllocatedStats& allocated,
              const EquipStats& equipped, const PassiveTotals& passives,
              DerivedStats& stats) {
  stats.max_hp =
      FoldPercent(allocated.hp() + equipped.max_hp() + passives.hp_grant +
                      passives.hp_per_level * level,
                  passives.max_hp_pct + equipped.max_hp_pct() / 100.0);
  stats.max_mp =
      FoldPercent(allocated.mp() + equipped.max_mp() + passives.mp_grant +
                      passives.mp_per_level * level,
                  passives.max_mp_pct + equipped.max_mp_pct() / 100.0);
}

void AddDefense(const AllocatedStats& allocated, const EquipStats& equipped,
                const PassiveTotals& passives, DerivedStats& stats) {
  int str = allocated.str() + equipped.str() + passives.str;
  int dex = allocated.dex() + equipped.dex() + passives.dex;
  int luk = allocated.luk() + equipped.luk() + passives.luk;
  stats.base_def = static_cast<int>(
      std::floor(kDefPerStr * str + kDefPerDexLuk * (dex + luk)));
  stats.def = FoldPercent(stats.base_def + equipped.def() + passives.def_grant,
                          passives.def_factor - 1.0);
}

void AddRegenPulses(const AllocatedStats& allocated, const EquipStats& equipped,
                    const PassiveTotals& passives, DerivedStats& stats) {
  int total_int = allocated.int_() + equipped.int_() + passives.int_;
  for (const RawRegen& source : passives.regen) {
    RegenPulse pulse = source.pulse;
    if (source.int_step > 0.0) {
      double helpings = 1.0 + std::floor(total_int / source.int_step);
      pulse.pct *= helpings;
      pulse.hp = static_cast<int>(pulse.hp * helpings);
    }
    stats.regen_pulses.push_back(pulse);
  }
}

void AddDropAndMesoRates(const CharacterInstance& character,
                         const EquipStats& equipped, Activity preset,
                         DerivedStats& stats) {
  stats.item_drop_pct += equipped.item_drop_rate() / 100.0;
  stats.equip_meso_pct += equipped.meso_rate() / 100.0;
  if (preset == Activity::kFarming &&
      character.ConsumableInEffect(CONSUMABLE_TYPE_WEALTH_ACQUISITION_POTION)) {
    stats.meso_pct += kWealthPotionMesoPct;
    stats.item_drop_pct += kWealthPotionDropPct;
    stats.meso_final_mult *= kWealthPotionMesoMult;
  }
  if (preset == Activity::kBossing &&
      character.ConsumableInEffect(CONSUMABLE_TYPE_EXTREME_GREEN_POTION)) {
    stats.uncapped_attack_speed_bonus += kGreenPotionAttackSpeed;
  }
  if (preset == Activity::kBossing && character.familiars_boost_boss_drops()) {
    stats.item_drop_pct += kFamiliarBossDropPct;
  }
  stats.item_drop_pct = std::min(stats.item_drop_pct, kItemDropCap);
}

// Grand symbol meso goes outside equip_meso_pct's cap; boss damage waits for
// SymbolBossDamagePct.
void AddSymbolRates(const CharacterInstance& character, StatPreset gear,
                    DerivedStats& stats) {
  for (const std::pair<const EquipSlot, const EquipInstance*>& kv :
       character.equipped(gear)) {
    const EquipPrototype& proto = kv.second->prototype();
    const Equip& state = kv.second->equip_state();
    if (IsGrandSacredSymbol(proto)) {
      const int level = SymbolLevel(state);
      stats.exp_pct += GrandSymbolExpPct(proto, level);
      stats.meso_pct += GrandSymbolMesoPct(proto, level);
      stats.item_drop_pct += GrandSymbolDropPct(proto, level);
    } else if (IsSacredSymbol(proto) && SymbolMaxed(proto, state)) {
      stats.exp_pct += kSacredMaxExpPct;
    }
  }
}

// Pick Pocket and Meso Explosion, which are worth nothing apart. The thrown
// meso follows the swing like a Final Attack but rolls per line, so it is added
// to the same list instead of getting its own mechanism.
void AddMesoStrike(const PassiveTotals& passives, DerivedStats& stats) {
  if (passives.meso_strike.chance <= 0.0 ||
      passives.meso_strike.damage_pct <= 0.0) {
    return;
  }
  FinalAttackSource meso = passives.meso_strike;
  meso.per_line = true;
  stats.final_attacks.push_back(std::move(meso));
}

template <typename Totals>
void AddOtherConsumables(const CharacterInstance& character, Activity preset,
                         Totals& totals) {
  if (preset != Activity::kBossing ||
      !character.ConsumableInEffect(CONSUMABLE_TYPE_OTHER_CONSUMABLES)) {
    return;
  }
  totals.str += kOtherConsumablesFinalStat;
  totals.dex += kOtherConsumablesFinalStat;
  totals.int_ += kOtherConsumablesFinalStat;
  totals.luk += kOtherConsumablesFinalStat;
  totals.attack += kOtherConsumablesAttack;
  totals.magic_attack += kOtherConsumablesAttack;
  totals.attack_pct += kOtherConsumablesAttackPct;
  totals.magic_attack_pct += kOtherConsumablesAttackPct;
  totals.boss_pct += kOtherConsumablesBossPct;
  totals.crit_dmg += kOtherConsumablesCritDmg;
  totals.ied = CombineIgnoredDefense(totals.ied, kOtherConsumablesIedA);
  totals.ied = CombineIgnoredDefense(totals.ied, kOtherConsumablesIedB);
}

// Everything DerivedStatsFor does once the passives are summed.
DerivedStats FoldDerived(const CharacterInstance& character, Activity preset,
                         StatPreset worn, PassiveTotals passives,
                         bool with_familiars = true, bool with_buffs = true) {
  const Character& proto = character.proto();
  const AllocatedStats& allocated = proto.allocated_stats();
  const EquipStats& equipped = character.equip_stats(worn);
  std::optional<LegionSummary> legion;
  if (character.legion_unlocked()) {
    legion = character.legion_summary();
    AddLegionPoints(character, *legion, preset, passives);
  }
  // Maple Warrior first: GMS counts its grant with the stats %stat multiplies.
  FoldApStats(allocated, passives);
  AddPotentials(character, preset, worn, with_familiars, passives);
  // After the potentials, never before: a Hyper Stat is a final stat. The
  // activity picks the slot; see stat_preset.h.
  AddHyperStats(character, character.SlotFor(PresetKind::kHyperStats, preset),
                passives);
  AddHexaStats(character, passives);
  AddInnerAbility(character,
                  character.SlotFor(PresetKind::kInnerAbility, preset),
                  passives);
  if (legion) {
    AddLegionJobEffects(*legion, passives);
  }
  if (with_buffs) {
    AddOtherConsumables(character, preset, passives);
  }
  // Last of all, because it uses crit rate once nothing more will add to it. It
  // reads the rate uncapped and with the base rate included, as the stats page
  // shows it.
  passives.crit_dmg +=
      passives.crit_dmg_per_crit_rate * (passives.crit_rate + kBaseCritRate);

  // Moved out of the base subobject so skill_bonus/final_attacks/dots/procs
  // aren't deep-copied; PassiveTotals' own fields remain intact below.
  DerivedStats stats = std::move(static_cast<DerivedStats&>(passives));
  stats.activity = preset;
  stats.gear = worn;
  AddPools(proto.level(), allocated, equipped, passives, stats);
  stats.skill_stats.set_def(passives.def_grant);
  stats.skill_stats.set_str(passives.str);
  stats.skill_stats.set_dex(passives.dex);
  stats.skill_stats.set_int_(passives.int_);
  stats.skill_stats.set_luk(passives.luk);
  stats.skill_stats.set_attack(passives.attack);
  stats.skill_stats.set_magic_attack(passives.magic_attack);
  AddDefense(allocated, equipped, passives, stats);
  // Capped at 1. A monster whose attack is fully removed still deals the 1
  // damage GMS always allows.
  stats.enemy_attack_pct = std::min(1.0, stats.enemy_attack_pct);
  // A revival cooldown of 0 means the character never revives, so the reduction
  // stops one second short of 0.
  if (stats.revive_cooldown_seconds > 0.0) {
    stats.revive_cooldown_seconds = std::max(
        1.0, stats.revive_cooldown_seconds - passives.revive_cooldown_cut);
  }
  AddRegenPulses(allocated, equipped, passives, stats);
  // First, so the drop cap AddDropAndMesoRates applies covers the symbols.
  AddSymbolRates(character, worn, stats);
  AddDropAndMesoRates(character, equipped, preset, stats);
  AddMesoStrike(passives, stats);
  return stats;
}

// The activity picks the gear as well as the allocations, unless the caller
// picked a preset; see stat_preset.h.
StatPreset WornFor(const CharacterInstance& character, Activity preset,
                   std::optional<StatPreset> gear) {
  return gear.value_or(character.SlotFor(PresetKind::kEquip, preset));
}

}  // namespace

DerivedStats DerivedStatsFor(const CharacterInstance& character,
                             const SkillCatalog& skills,
                             absl::Span<const BuffUp> buffs_up,
                             absl::Span<const CharacterInstance> allies,
                             Activity preset, std::optional<StatPreset> gear) {
  const StatPreset worn = WornFor(character, preset, gear);
  return FoldDerived(character, preset, worn,
                     LearnedWithBuffs(character,
                                      LearnedBeforeBuffs(character, skills,
                                                         allies, preset, worn),
                                      buffs_up));
}

DerivedStats DerivedStatsFor(const CharacterInstance& character,
                             const std::map<std::string, Skill>& skills,
                             absl::Span<const BuffUp> buffs_up,
                             absl::Span<const CharacterInstance> allies,
                             Activity preset, std::optional<StatPreset> gear) {
  return DerivedStatsFor(character, SkillCatalog::Build(skills), buffs_up,
                         allies, preset, gear);
}

struct DerivedBasis::Held {
  const CharacterInstance* character = nullptr;
  // Keeps boost_heirs backing data alive even if caller passed a temporary.
  SkillCatalog skills;
  Activity preset = Activity::kFarming;
  StatPreset worn = StatPreset::kFirst;
  PassivesBeforeBuffs before;
};

DerivedBasis::DerivedBasis(const CharacterInstance& character,
                           const SkillCatalog& skills,
                           absl::Span<const CharacterInstance> allies,
                           Activity preset, std::optional<StatPreset> gear)
    : held_(std::make_unique<Held>()) {
  held_->character = &character;
  held_->skills = skills;
  held_->preset = preset;
  held_->worn = WornFor(character, preset, gear);
  held_->before = LearnedBeforeBuffs(character, held_->skills, allies, preset,
                                     held_->worn);
}

DerivedBasis::DerivedBasis(const CharacterInstance& character,
                           const std::map<std::string, Skill>& skills,
                           absl::Span<const CharacterInstance> allies,
                           Activity preset, std::optional<StatPreset> gear)
    : DerivedBasis(character, SkillCatalog::Build(skills), allies, preset,
                   gear) {}

DerivedBasis::~DerivedBasis() = default;

DerivedStats DerivedBasis::With(absl::Span<const BuffUp> buffs_up) const {
  return FoldDerived(
      *held_->character, held_->preset, held_->worn,
      LearnedWithBuffs(*held_->character, held_->before, buffs_up));
}

namespace {

struct OffenseHeld {
  const CharacterInstance* character = nullptr;
  Activity preset = Activity::kFarming;
  StatPreset worn = StatPreset::kFirst;
  EquipType weapon = EQUIP_TYPE_UNSPECIFIED;
  std::optional<LegionSummary> legion;
  FamiliarTotals familiars;
  OffenseScalars base;
};

OffenseHeld BuildOffenseHeld(const CharacterInstance& character,
                             const SkillCatalog& skills, Activity preset,
                             std::optional<StatPreset> gear) {
  OffenseHeld held;
  held.character = &character;
  held.preset = preset;
  held.worn = WornFor(character, preset, gear);
  held.weapon = character.weapon_type(held.worn);
  if (character.legion_unlocked()) {
    held.legion = character.legion_summary();
  }
  held.familiars = character.familiar_totals(preset);
  PassivesBeforeBuffs before = LearnedBeforeBuffs(
      character, skills, /*allies=*/{}, preset, held.worn,
      /*account_only=*/false, /*offense_only=*/true);
  FoldComboOrbs(before.totals);
  held.base = ExtractOffenseScalars(before.totals);
  return held;
}

OffenseStats EvalOffense(const OffenseHeld& held) {
  const CharacterInstance& character = *held.character;
  const Character& proto = character.proto();
  const AllocatedStats& allocated = proto.allocated_stats();
  OffenseScalars totals = held.base;
  if (held.legion) {
    AddLegionPoints(character, *held.legion, held.preset, totals);
  }
  FoldApStats(allocated, totals);
  AddPotentialsOffense(character, held.worn, held.familiars, totals);
  AddHyperStats(character,
                character.SlotFor(PresetKind::kHyperStats, held.preset),
                totals);
  AddHexaStats(character, totals);
  AddInnerAbility(character,
                  character.SlotFor(PresetKind::kInnerAbility, held.preset),
                  totals);
  if (held.legion) {
    AddLegionJobEffects(*held.legion, totals);
  }
  AddOtherConsumables(character, held.preset, totals);
  totals.crit_dmg +=
      totals.crit_dmg_per_crit_rate * (totals.crit_rate + kBaseCritRate);

  const EquipStats& worn_stats = character.equip_stats(held.worn);
  EquipStats total;
  total.set_str(worn_stats.str() + totals.str);
  total.set_dex(worn_stats.dex() + totals.dex);
  total.set_int_(worn_stats.int_() + totals.int_);
  total.set_luk(worn_stats.luk() + totals.luk);
  total.set_attack(
      FoldPercent(worn_stats.attack() + totals.attack, totals.attack_pct));
  total.set_magic_attack(FoldPercent(
      worn_stats.magic_attack() + totals.magic_attack,
      totals.magic_attack_pct));
  total.set_boss_damage(worn_stats.boss_damage());
  total.set_ignore_enemy_defense(worn_stats.ignore_enemy_defense());

  PassiveOffense passives;
  passives.crit_rate = totals.crit_rate;
  passives.crit_dmg = totals.crit_dmg;
  passives.mastery = totals.mastery;
  passives.damage_pct = totals.damage_pct;
  passives.boss_pct = totals.boss_pct;
  passives.normal_pct = totals.normal_pct;
  passives.mirror_line_pct = totals.mirror_line_pct;
  passives.bonus_attack_lines = totals.bonus_attack_lines;
  passives.final_dmg_pct = totals.final_dmg_pct;
  passives.ied = totals.ied;
  passives.ier = totals.ier;
  passives.force_pct = 1.0;

  return OffenseStatsFor(proto.job(), proto.level(), allocated, total,
                         held.weapon, /*attack_skill=*/nullptr,
                         /*attack_level=*/0, passives);
}

}  // namespace

struct OffenseBasis::Held {
  OffenseHeld data;
};

OffenseBasis::OffenseBasis(const CharacterInstance& character,
                           const SkillCatalog& skills, Activity preset,
                           std::optional<StatPreset> gear)
    : held_(std::make_unique<Held>(
          Held{BuildOffenseHeld(character, skills, preset, gear)})) {}

OffenseBasis::OffenseBasis(const CharacterInstance& character,
                           const std::map<std::string, Skill>& skills,
                           Activity preset, std::optional<StatPreset> gear)
    : OffenseBasis(character, SkillCatalog::Build(skills), preset, gear) {}

OffenseBasis::~OffenseBasis() = default;

OffenseStats OffenseBasis::Offense() const {
  return EvalOffense(held_->data);
}

double SymbolBossDamagePct(const CharacterInstance& character,
                           const std::string& boss, StatPreset gear) {
  double pct = 0.0;
  for (const std::pair<const EquipSlot, const EquipInstance*>& kv :
       character.equipped(gear)) {
    const EquipInstance& item = *kv.second;
    if (IsSacredSymbol(item.prototype()) &&
        item.prototype().sacred_symbol().boss() == boss &&
        SymbolMaxed(item.prototype(), item.equip_state())) {
      pct += kSacredMaxBossDamagePct;
    }
  }
  return pct;
}

double MesoBonus(const DerivedStats& derived) {
  double worn = std::min(derived.equip_meso_pct, kEquipMesoSoftCap);
  return std::min(worn + derived.meso_pct, kMesoHardCap);
}

namespace {

// Everything PassiveOffenseFor copies but the per-skill bonuses.
PassiveOffense PassiveScalars(const DerivedStats& derived) {
  PassiveOffense passives;
  passives.crit_rate = derived.crit_rate;
  passives.crit_dmg = derived.crit_dmg;
  passives.mastery = derived.mastery;
  passives.damage_pct = derived.damage_pct;
  passives.boss_pct = derived.boss_pct;
  passives.normal_pct = derived.normal_pct;
  passives.mirror_line_pct = derived.mirror_line_pct;
  passives.bonus_attack_lines = derived.bonus_attack_lines;
  passives.final_dmg_pct = derived.final_dmg_pct;
  passives.ied = derived.ied;
  passives.ier = derived.ier;
  passives.force_pct = derived.force_damage_factor;
  return passives;
}

}  // namespace

PassiveOffense PassiveOffenseFor(const DerivedStats& derived) {
  PassiveOffense passives = PassiveScalars(derived);
  passives.skill_bonus = derived.skill_bonus;
  return passives;
}

PassiveOffense PassiveOffenseFor(const DerivedStats& derived,
                                 const Skill* attack) {
  PassiveOffense passives = PassiveScalars(derived);
  if (attack != nullptr) {
    std::map<std::string, SkillBonus>::const_iterator bonus =
        derived.skill_bonus.find(attack->name());
    if (bonus != derived.skill_bonus.end()) {
      passives.skill_bonus.insert(*bonus);
    }
  }
  return passives;
}

EquipStats PotentialStatGrant(const CharacterInstance& character,
                              const DerivedStats& derived,
                              const PotentialTotals& totals,
                              const EquipStats& worn_extra) {
  int pile[4];
  std::copy(derived.stat_pile.begin(), derived.stat_pile.end(), pile);
  pile[0] += worn_extra.str();
  pile[1] += worn_extra.dex();
  pile[2] += worn_extra.int_();
  pile[3] += worn_extra.luk();
  return PotentialFlatGrant(pile, character.proto().level(), totals);
}

int OwnedArcaneForce(const CharacterInstance& character,
                     const SkillCatalog& skills, Activity activity) {
  int force = character.base_arcane_force(activity);
  for (const Skill* skill_ptr : skills.arcane_force_skills()) {
    const Skill& skill = *skill_ptr;
    int level = character.skill_level(skill, activity);
    if (level <= 0 || !character.HoldsSkillFrom(skill, activity)) {
      continue;
    }
    force += WholeValue(SkillEffectAt(skill, level).arcane_force());
  }
  return force;
}

int OwnedArcaneForce(const CharacterInstance& character,
                     const std::map<std::string, Skill>& skills,
                     Activity activity) {
  return OwnedArcaneForce(character, SkillCatalog::Build(skills), activity);
}

int TotalIntFor(const CharacterInstance& character,
                const SkillCatalog& skills) {
  DerivedStats derived = DerivedStatsFor(character, skills);
  return character.proto().allocated_stats().int_() +
         TotalEquipStats(character, derived).int_();
}

int TotalIntFor(const CharacterInstance& character,
                const std::map<std::string, Skill>& skills) {
  return TotalIntFor(character, SkillCatalog::Build(skills));
}

EquipStats TotalEquipStats(const CharacterInstance& character,
                           const DerivedStats& derived) {
  const EquipStats sources[] = {character.equip_stats(derived.gear),
                                derived.skill_stats};
  EquipStats total = SumEquipStats(absl::MakeConstSpan(sources));
  // Applied here rather than in skill_stats because it scales the weapon as
  // well as the skill's grant. Both attack fields get it.
  total.set_attack(FoldPercent(total.attack(), derived.attack_pct));
  total.set_magic_attack(
      FoldPercent(total.magic_attack(), derived.magic_attack_pct));
  return total;
}

OffenseStats CharacterOffense(const CharacterInstance& character,
                              const SkillCatalog& skills, Activity preset,
                              std::optional<StatPreset> gear) {
  return EvalOffense(BuildOffenseHeld(character, skills, preset, gear));
}

OffenseStats CharacterOffense(const CharacterInstance& character,
                              const std::map<std::string, Skill>& skills,
                              Activity preset, std::optional<StatPreset> gear) {
  return CharacterOffense(character, SkillCatalog::Build(skills), preset, gear);
}

int64_t CharacterCombatPower(const CharacterInstance& character,
                             const SkillCatalog& skills, Activity preset,
                             std::optional<StatPreset> gear) {
  return CombatPower(CharacterOffense(character, skills, preset, gear),
                     preset == Activity::kBossing);
}

int64_t CharacterCombatPower(const CharacterInstance& character,
                             const std::map<std::string, Skill>& skills,
                             Activity preset, std::optional<StatPreset> gear) {
  return CharacterCombatPower(character, SkillCatalog::Build(skills), preset,
                              gear);
}

namespace {

// The weapon's attack GMS's Combat Power adds or removes to price it as the bow
// of its level: the base, stars and flame all scale by the bow's base over the
// weapon's. A magician's Magic ATT is priced the same way.
int BowAdjustment(const CharacterInstance& character, StatPreset gear) {
  const EquipInstance* weapon =
      character.WornAt(gear, EQUIP_SLOT_PRIMARY_WEAPON);
  if (weapon == nullptr || weapon->prototype().bow_attack() <= 0) {
    return 0;
  }
  const bool magic = SwingsOnMagic(character.proto().job());
  auto attack_of = [magic](const EquipStats& stats) {
    return magic ? stats.magic_attack() : stats.attack();
  };
  const int base = attack_of(weapon->prototype().base_stats());
  if (base <= 0) {
    return 0;
  }
  const int scaled = base + attack_of(weapon->StarForceStatGains()) +
                     attack_of(weapon->FlameStatGains());
  // (bow / base - 1) * scaled, ordered so a whole result stays whole.
  return static_cast<int>(
      std::floor(static_cast<double>(weapon->prototype().bow_attack() - base) *
                 scaled / base));
}

// The highest weapon constant among the weapons the character's own weapon
// mastery names, or `current` for a job with none or one weapon.
double BestWeaponConstant(const CharacterInstance& character,
                          const SkillCatalog& skills, double current) {
  const Job job = character.proto().job();
  double best = current;
  for (const Skill* skill_ptr : skills.mastery_for_job(job)) {
    const Skill& skill = *skill_ptr;
    if (character.BookHeldFor(skill) == JOB_ADVANCEMENT_UNSPECIFIED) {
      continue;
    }
    for (int weapon : skill.required_equip_type()) {
      best =
          std::max(best, WeaponConstant(job, static_cast<EquipType>(weapon)));
    }
  }
  return best;
}

}  // namespace

OffenseStats GmsCharacterOffense(const CharacterInstance& character,
                                 const SkillCatalog& skills, Activity preset,
                                 std::optional<StatPreset> gear) {
  // GMS counts no skill but Blessing of the Fairy (account_levels_per_level >
  // 0), no familiar, and no consumables or temporary boss buffs.
  const Character& p = character.proto();
  const StatPreset worn = WornFor(character, preset, gear);
  DerivedStats derived = FoldDerived(
      character, preset, worn,
      LearnedWithBuffs(character,
                       LearnedBeforeBuffs(character, skills, /*allies=*/{},
                                          preset, worn, /*account_only=*/true,
                                          /*offense_only=*/true),
                       /*buffs_up=*/{}),
      /*with_familiars=*/false, /*with_buffs=*/false);
  const EquipStats sources[] = {character.equip_stats(derived.gear),
                                derived.skill_stats};
  EquipStats total = SumEquipStats(absl::MakeConstSpan(sources));
  const int bow = BowAdjustment(character, derived.gear);
  total.set_attack(FoldPercent(
      total.attack() + (SwingsOnMagic(p.job()) ? 0 : bow), derived.attack_pct));
  total.set_magic_attack(
      FoldPercent(total.magic_attack() + (SwingsOnMagic(p.job()) ? bow : 0),
                  derived.magic_attack_pct));
  const EquipType weapon = character.weapon_type(derived.gear);
  OffenseStats offense = OffenseStatsFor(
      p.job(), p.level(), p.allocated_stats(), total, weapon,
      /*attack_skill=*/nullptr, /*attack_level=*/0,
      PassiveOffenseFor(derived, /*attack=*/nullptr));
  const double current = WeaponConstant(p.job(), weapon);
  offense.weapon_constant =
      current / BestWeaponConstant(character, skills, current);
  return offense;
}

OffenseStats GmsCharacterOffense(const CharacterInstance& character,
                                 const std::map<std::string, Skill>& skills,
                                 Activity preset,
                                 std::optional<StatPreset> gear) {
  return GmsCharacterOffense(character, SkillCatalog::Build(skills), preset,
                             gear);
}

int64_t GmsCharacterCombatPower(const CharacterInstance& character,
                                const SkillCatalog& skills, Activity preset,
                                std::optional<StatPreset> gear) {
  return GmsCombatPower(GmsCharacterOffense(character, skills, preset, gear));
}

int64_t GmsCharacterCombatPower(const CharacterInstance& character,
                                const std::map<std::string, Skill>& skills,
                                Activity preset,
                                std::optional<StatPreset> gear) {
  return GmsCharacterCombatPower(character, SkillCatalog::Build(skills), preset,
                                 gear);
}

}  // namespace ms
