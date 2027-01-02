#include "src/combat/encounter.h"

#include <gtest/gtest.h>

#include <memory>
#include <string>

#include "src/character/character_stats.h"
#include "src/character/consumables.h"
#include "src/character/force/symbol.h"
#include "src/character/matrix/hexa_matrix.h"
#include "src/character/matrix/hyper_stats.h"
#include "src/character/matrix/sol_erda.h"
#include "src/character/matrix/v_matrix.h"
#include "src/character/progression.h"
#include "src/character/skill_placement.h"
#include "src/combat/constants.h"
#include "src/combat/damage.h"
#include "src/game_state.h"
#include "src/item/equip_instance.h"
#include "src/protos/boss.pb.h"
#include "src/protos/equip.pb.h"
#include "src/protos/map.pb.h"
#include "src/protos/mob.pb.h"
#include "src/protos/skill.pb.h"
#include "src/testing/data_files.h"

namespace ms {
namespace {

Mob MakeMob(const std::string& name, int max_hp) {
  Mob mob;
  mob.set_name(name);
  mob.set_max_hp(max_hp);
  return mob;
}

// A mob with physical defence, so an Ignore DEF lever has something to cancel.
// MakeMob above leaves it at zero.
Mob MakeArmouredMob(const std::string& name, int max_hp, int pdr) {
  Mob mob = MakeMob(name, max_hp);
  mob.set_pdr(pdr);
  return mob;
}

// A mob that attacks back. The damage-taken formula reads its attack and level.
Mob MakeAttacker(const std::string& name, int max_hp, int attack, int level) {
  Mob mob = MakeMob(name, max_hp);
  mob.set_attack(attack);
  mob.set_level(level);
  return mob;
}

MapData TwoSnailMap() {
  MapData map;
  map.set_name("Snail Field");
  Spawn* snail = map.add_spawns();
  snail->set_mob("snail");
  snail->set_count(2);
  Spawn* blue = map.add_spawns();
  blue->set_mob("blue_snail");
  blue->set_count(4);
  return map;
}

// The named attack, or null if the character doesn't have it.
const AttackOption* FindAttack(const CombatParams& params,
                               const std::string& name) {
  for (const AttackOption& attack : params.attacks) {
    if (attack.name == name) {
      return &attack;
    }
  }
  return nullptr;
}

void EquipSwordAt(GameState& state, AttackSpeed speed) {
  EquipPrototype sword;
  sword.set_name("Sword");
  sword.set_equip_type(EQUIP_TYPE_ONE_HANDED_SWORD);
  sword.set_equip_slot(EQUIP_SLOT_PRIMARY_WEAPON);
  sword.set_attack_speed(speed);
  // Set both, so the attack lands whatever job the starting character is. The
  // encounter math must not depend on the job.
  sword.mutable_base_stats()->set_attack(100);
  sword.mutable_base_stats()->set_magic_attack(100);
  state.character.PickUp(std::make_unique<EquipInstance>(sword));
  state.character.Equip(0);
}

void EquipSword(GameState& state) {
  EquipSwordAt(state, ATTACK_SPEED_AVERAGE);
}

// The same sword with DEF added, so a test can raise the character's DEF
// without filling another slot.
void EquipArmouredSword(GameState& state, int def) {
  EquipPrototype sword;
  sword.set_name("Padded Sword");
  sword.set_equip_type(EQUIP_TYPE_ONE_HANDED_SWORD);
  sword.set_equip_slot(EQUIP_SLOT_PRIMARY_WEAPON);
  sword.set_attack_speed(ATTACK_SPEED_AVERAGE);
  sword.mutable_base_stats()->set_attack(100);
  sword.mutable_base_stats()->set_magic_attack(100);
  sword.mutable_base_stats()->set_def(def);
  state.character.PickUp(std::make_unique<EquipInstance>(sword));
  state.character.Equip(0);
}

void EquipClaw(GameState& state) {
  EquipPrototype claw;
  claw.set_name("Garnier");
  claw.set_equip_type(EQUIP_TYPE_CLAW);
  claw.set_equip_slot(EQUIP_SLOT_PRIMARY_WEAPON);
  claw.set_attack_speed(ATTACK_SPEED_AVERAGE);
  claw.mutable_base_stats()->set_attack(100);
  state.character.PickUp(std::make_unique<EquipInstance>(claw));
  state.character.Equip(0);
}

// A passive that adds `stages` of attack speed at every level. It's in the
// warrior's book because these tests are about attack timing, not about whose
// book it's in, and a character can only spend SP in their own book.
Skill SpeedPassive(int stages) {
  Skill skill;
  skill.set_name("Haste");
  skill.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(skill, JOB_ADVANCEMENT_SWORDMAN);
  skill.set_max_level(1);
  skill.mutable_base()->set_attack_speed(stages);
  return skill;
}

// The index of a named attack among the options, or -1 if the character doesn't
// have it.
int IndexOfAttack(const std::vector<AttackOption>& attacks,
                  const std::string& name) {
  for (int i = 0; i < static_cast<int>(attacks.size()); ++i) {
    if (attacks[i].name == name) {
      return i;
    }
  }
  return -1;
}

TEST(ComputeCombatParamsTest, ReportsTypesSimultaneousAndDurations) {
  GameState state({}, {}, {},
                  {{"snail", MakeMob("Snail", 15)},
                   {"blue_snail", MakeMob("Blue Snail", 20)}},
                  {{"field", TwoSnailMap()}});
  state.current_map = "field";
  EquipSword(state);

  CombatParams params = ComputeCombatParams(state);
  ASSERT_TRUE(params.active);
  ASSERT_EQ(params.types.size(), 2u);
  ASSERT_NE(params.types[0].mob, nullptr);
  EXPECT_EQ(params.types[0].mob->name(), "Snail");
  EXPECT_EQ(params.types[0].mob->max_hp(), 15);
  EXPECT_EQ(params.types[0].simultaneous, 2);  // the snail's own spawn count
  EXPECT_GT(params.attacks.front().swing_seconds, 0.0);
  EXPECT_DOUBLE_EQ(params.respawn_seconds,
                   kRespawnIntervalSeconds *
                       GameSpeedFactor(state.character.proto().level()));
  // With no attack skill learned, the basic attack is the only option.
  ASSERT_EQ(params.attacks.size(), 1u);
  EXPECT_EQ(params.attacks[0].name, "Attack");
  EXPECT_EQ(params.attacks[0].max_enemies, 1);
  ASSERT_EQ(params.attacks[0].damage_per_hit.size(), params.types.size());
  EXPECT_GT(params.attacks[0].damage_per_hit[0], 0.0);
}

// Levels the character until their first-job SP can pay for `points`. Levelling
// slows the whole game's pace, so a test comparing two attack intervals must
// buy its SP before measuring either, or it measures the pace change instead.
void GrantFirstJobSp(GameState& state, int points, Job job = JOB_SWORDMAN) {
  // Only the skill's own job can spend on it, so the character first takes the
  // advancement the skill belongs to. A character already advanced stays as is.
  while (state.character.proto().job_stage() < 1) {
    if (state.character.CanAdvanceJob()) {
      state.character.AdvanceJob(job);
    } else {
      state.character.LevelUp();
    }
  }
  while (state.character.sp(1) < points) {
    state.character.LevelUp();
  }
}

TEST(ComputeCombatParamsTest, LearnedSkillsJoinTheBarePoke) {
  Skill slash;
  slash.set_name("Slash Blast");
  slash.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(slash, JOB_ADVANCEMENT_SWORDMAN);
  slash.set_max_level(20);
  slash.set_max_enemies(6);
  slash.mutable_base()->set_skill_pct(1.83);
  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}}, {{"slash_blast", slash}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 1);
  ASSERT_TRUE(state.character.LearnSkill(slash, 1));

  // The basic attack stays on the list, the skill joins it, and the fight
  // picks.
  CombatParams params = ComputeCombatParams(state);
  ASSERT_EQ(params.attacks.size(), 2u);
  EXPECT_EQ(params.attacks[0].name, "Attack");
  EXPECT_EQ(params.attacks[1].name, "Slash Blast");
  EXPECT_EQ(params.attacks[1].max_enemies, 6);
  // 183% against the basic attack's 100%, on the same mob.
  EXPECT_GT(params.attacks[1].damage_per_hit[0],
            params.attacks[0].damage_per_hit[0]);
}

// Takes the character on to Fighter, the 2nd job a line override names.
void AdvanceToFighter(GameState& state) {
  GrantFirstJobSp(state, 2);
  while (!state.character.CanAdvanceJob()) {
    state.character.LevelUp();
  }
  state.character.AdvanceJob(JOB_FIGHTER);
  ASSERT_EQ(state.character.proto().job(), JOB_FIGHTER);
}

// A swordman-book auto attack and a buff pulse, both 100%, each tripled for the
// Fighter's line when `fighter` is set and otherwise only for the Page's.
std::map<std::string, Skill> OverriddenPair(bool fighter) {
  const Job line = fighter ? JOB_FIGHTER : JOB_PAGE;
  Skill fountain;
  fountain.set_name("Fountain");
  fountain.set_kind(SKILL_KIND_AUTO_ATTACK);
  PlaceIn(fountain, JOB_ADVANCEMENT_SWORDMAN);
  fountain.set_max_level(10);
  fountain.set_cast_interval_seconds(2.9);
  fountain.mutable_base()->set_skill_pct(1.0);
  LineOverride* own = fountain.add_line_overrides();
  own->set_line(line);
  own->mutable_skill()->mutable_base()->set_skill_pct(3.0);

  Skill spider;
  spider.set_name("Spider");
  spider.set_kind(SKILL_KIND_ACTIVE);
  PlaceIn(spider, JOB_ADVANCEMENT_SWORDMAN);
  spider.set_max_level(10);
  spider.mutable_buff()->set_duration_seconds(30.0);
  BuffPulse* legs = spider.mutable_buff()->mutable_pulse();
  legs->set_label("Legs");
  legs->set_cast_interval_seconds(3.0);
  legs->mutable_base()->set_skill_pct(1.0);
  LineOverride* lines = spider.add_line_overrides();
  lines->set_line(line);
  lines->mutable_skill()
      ->mutable_buff()
      ->mutable_pulse()
      ->mutable_base()
      ->set_skill_pct(3.0);
  return {{"fountain", fountain}, {"spider", spider}};
}

// The damage of each auto attack, by name.
std::map<std::string, double> AutoDamage(bool fighter) {
  std::map<std::string, Skill> skills = OverriddenPair(fighter);
  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}}, skills);
  state.current_map = "field";
  EquipSword(state);
  AdvanceToFighter(state);
  EXPECT_TRUE(state.character.LearnSkill(skills["fountain"], 1));
  EXPECT_TRUE(state.character.LearnSkill(skills["spider"], 1));
  std::map<std::string, double> damage;
  for (const AttackOption& attack : ComputeCombatParams(state).auto_attacks) {
    damage[attack.name] = attack.damage_per_hit[0];
  }
  return damage;
}

// A Fighter fights with the Fighter line's numbers, in the attack itself and in
// a buff's pulse, and another line's override changes nothing for them.
TEST(ComputeCombatParamsTest, ALineOverrideReachesTheAttackAndThePulse) {
  std::map<std::string, double> own = AutoDamage(/*fighter=*/true);
  std::map<std::string, double> shared = AutoDamage(/*fighter=*/false);
  ASSERT_EQ(own.size(), 2u);
  ASSERT_EQ(shared.size(), 2u);
  EXPECT_NEAR(own["Fountain"] / shared["Fountain"], 3.0, 1e-9);
  EXPECT_NEAR(own["Spider"] / shared["Spider"], 3.0, 1e-9);
}

// A farming-only auto attack fires on a map and sits out a boss fight.
TEST(ComputeBossParamsTest, AFarmingOnlySkillSitsOutBossFights) {
  Skill fountain;
  fountain.set_name("Fountain");
  fountain.set_kind(SKILL_KIND_AUTO_ATTACK);
  PlaceIn(fountain, JOB_ADVANCEMENT_SWORDMAN);
  fountain.set_max_level(10);
  fountain.set_cast_interval_seconds(2.9);
  fountain.set_farming_only(true);
  fountain.mutable_base()->set_skill_pct(1.0);
  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}}, {{"fountain", fountain}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 1);
  ASSERT_TRUE(state.character.LearnSkill(fountain, 1));

  EXPECT_EQ(ComputeCombatParams(state).auto_attacks.size(), 1u);
  BossDifficulty normal;
  normal.set_name("Normal");
  normal.set_time_limit_seconds(300);
  Spawn* snail = normal.add_phases()->add_spawns();
  snail->set_mob("snail");
  snail->set_count(1);
  CombatParams boss = ComputeBossParams(state, "snail_boss", normal, 0);
  ASSERT_TRUE(boss.active);
  EXPECT_TRUE(boss.auto_attacks.empty());
}

// A held attack is priced as a full hold: every pulse plus the final strike.
// The skill's own delay is the earliest release, so the pulses that fit in it
// are the fewest a cast is worth.
TEST(ComputeCombatParamsTest, AHeldSwingIsPricedAsAFullHold) {
  Skill orb;
  orb.set_name("Lightning Orb");
  orb.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(orb, JOB_ADVANCEMENT_SWORDMAN);
  orb.set_max_level(1);
  orb.set_max_enemies(8);
  orb.set_lines(15);
  orb.set_base_delay_ms(960);
  orb.mutable_base()->set_skill_pct(1.35);
  Channel* channel = orb.mutable_channel();
  channel->set_pulse_interval_ms(150);
  channel->set_max_pulses(12);
  channel->set_finish_delay_ms(200);
  channel->set_damage_taken_pct(0.5);
  channel->set_charge_seconds(11.0);
  channel->set_max_charges(5);
  channel->set_pulses_per_charge(4);
  channel->mutable_finish()->set_lines(15);
  channel->mutable_finish()->mutable_base()->set_skill_pct(7.02);
  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}}, {{"lightning_orb", orb}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 1);
  ASSERT_TRUE(state.character.LearnSkill(orb, 1));

  CombatParams params = ComputeCombatParams(state);
  int held = IndexOfAttack(params.attacks, "Lightning Orb");
  ASSERT_GE(held, 0);
  const AttackOption& attack = params.attacks[held];
  double speed = GameSpeedFactor(state.character.proto().level());
  EXPECT_EQ(attack.channel.pulses, 12);
  EXPECT_EQ(attack.channel.min_pulses, 5);
  EXPECT_DOUBLE_EQ(attack.channel.damage_taken_pct, 0.5);
  EXPECT_DOUBLE_EQ(attack.channel.pulse_seconds, 0.15 * speed);
  EXPECT_DOUBLE_EQ(attack.channel.finish_seconds, 0.2 * speed);
  // The charge time is scaled like every other clock here, but what it buys
  // isn't.
  EXPECT_DOUBLE_EQ(attack.channel.charge_seconds, 11.0 * speed);
  EXPECT_EQ(attack.channel.max_charges, 5);
  EXPECT_EQ(attack.channel.pulses_per_charge, 4);
  // Twelve pulses and the finish, which is longer than the minimum.
  EXPECT_DOUBLE_EQ(attack.swing_seconds, 2.0 * speed);
  EXPECT_DOUBLE_EQ(HoldSeconds(attack.channel, 5), attack.channel.min_seconds);
  // One pulse is the first group of lines. The full hold is twelve of them plus
  // the burst, and that's what the attack is priced at.
  ASSERT_EQ(attack.groups.size(), 2u);
  EXPECT_NEAR(attack.damage_per_hit[0],
              12 * attack.groups[0].damage[0] + attack.groups[1].damage[0],
              1e-6);
}

// HEXA Blizzard's points on Lightning Orb's finish reach the finish and leave
// the pulses alone.
TEST(ComputeCombatParamsTest, ABoostCanRaiseAHeldSwingsFinish) {
  Skill orb;
  orb.set_name("Lightning Orb");
  orb.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(orb, JOB_ADVANCEMENT_SWORDMAN);
  orb.set_max_level(1);
  orb.set_lines(15);
  orb.set_base_delay_ms(960);
  orb.mutable_base()->set_skill_pct(1.35);
  Channel* channel = orb.mutable_channel();
  channel->set_pulse_interval_ms(150);
  channel->set_max_pulses(12);
  channel->mutable_finish()->set_lines(15);
  channel->mutable_finish()->mutable_base()->set_skill_pct(7.02);
  Skill blizzard;
  blizzard.set_name("Blizzard");
  blizzard.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(blizzard, JOB_ADVANCEMENT_SWORDMAN);
  blizzard.set_max_level(1);
  SkillBoost* boost = blizzard.add_boost();
  boost->set_skill_name("Lightning Orb");
  boost->set_finish_skill_pct(1.33);

  auto price = [&](bool boosted) {
    std::map<std::string, Skill> book = {{"lightning_orb", orb}};
    if (boosted) {
      book["blizzard"] = blizzard;
    }
    GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                    {{"field", TwoSnailMap()}}, book);
    state.current_map = "field";
    EquipSword(state);
    GrantFirstJobSp(state, 2);
    EXPECT_TRUE(state.character.LearnSkill(orb, 1));
    if (boosted) {
      EXPECT_TRUE(state.character.LearnSkill(blizzard, 1));
    }
    CombatParams params = ComputeCombatParams(state);
    return params.attacks[IndexOfAttack(params.attacks, "Lightning Orb")];
  };
  AttackOption plain = price(false);
  AttackOption raised = price(true);
  ASSERT_EQ(raised.groups.size(), 2u);
  EXPECT_DOUBLE_EQ(raised.groups[0].damage[0], plain.groups[0].damage[0]);
  EXPECT_NEAR(raised.groups[1].damage[0] / plain.groups[1].damage[0],
              (7.02 + 1.33) / 7.02, 1e-6);
}

// Trickblade's shape: a skill that defines a wound, names the attacks that
// leave it, and has a stronger form used while the wound is active, priced as a
// separate attack at the same level.
TEST(ComputeCombatParamsTest, AWoundIsHandedToTheSwingsThatLeaveIt) {
  Skill blow;
  blow.set_name("Sonic Blow");
  blow.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(blow, JOB_ADVANCEMENT_SWORDMAN);
  blow.set_max_level(1);
  blow.set_lines(2);
  blow.mutable_base()->set_skill_pct(1.0);

  Skill blade;
  blade.set_name("Trickblade");
  blade.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(blade, JOB_ADVANCEMENT_SWORDMAN, /*order=*/2);
  blade.set_max_level(1);
  blade.set_max_enemies(10);
  blade.set_lines(5);
  blade.mutable_base()->set_skill_pct(7.02);
  Wound* wound = blade.mutable_wound();
  wound->set_duration_seconds(10.0);
  wound->set_max_stacks(3);
  Wound::Source* source = wound->add_source();
  source->set_skill_name("Sonic Blow");
  source->set_stacks(3);
  WoundForm* form = wound->mutable_form();
  form->set_label("Trickblade: Finish");
  form->set_max_enemies(1);
  form->set_lines(7);
  form->set_casts(5);
  form->set_cooldown_seconds(20.0);
  form->mutable_base()->set_skill_pct(8.58);

  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}},
                  {{"sonic_blow", blow}, {"trickblade", blade}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 2);
  ASSERT_TRUE(state.character.LearnSkill(blow, 1));
  ASSERT_TRUE(state.character.LearnSkill(blade, 1));

  CombatParams params = ComputeCombatParams(state);
  double speed = GameSpeedFactor(state.character.proto().level());
  // The attack that leaves the wound doesn't define it; the skill defining the
  // wound sets it.
  const AttackOption& leaves =
      params.attacks[IndexOfAttack(params.attacks, "Sonic Blow")];
  EXPECT_EQ(leaves.wound_stacks, 3);
  EXPECT_EQ(leaves.wound_max_stacks, 3);
  EXPECT_DOUBLE_EQ(leaves.wound_seconds, 10.0 * speed);
  EXPECT_EQ(leaves.wound_form, nullptr);

  const AttackOption& reads =
      params.attacks[IndexOfAttack(params.attacks, "Trickblade")];
  EXPECT_EQ(reads.wound_stacks, 0);  // it leaves none of its own
  EXPECT_EQ(reads.wound_max_stacks, 3);
  ASSERT_NE(reads.wound_form, nullptr);
  EXPECT_EQ(reads.wound_form->name, "Trickblade: Finish");
  EXPECT_EQ(reads.wound_form->max_enemies, 1);
  EXPECT_DOUBLE_EQ(reads.wound_form->cooldown_seconds, 20.0 * speed);
  // Five strikes of seven lines at 858%, against the normal form's five at
  // 702%.
  EXPECT_GT(reads.wound_form->damage_per_hit[0], reads.damage_per_hit[0]);
}

// Calamitous Cyclone's shape: a hold that heals on two clocks. The skill's
// recovery is per pulse, so it moves to the hold, and a cast released early
// heals less. The final strike heals per line of every one of its strikes.
TEST(ComputeCombatParamsTest, AHoldPaysItsRecoveryPerPulseAndPerFinishLine) {
  Skill cyclone;
  cyclone.set_name("Calamitous Cyclone");
  cyclone.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(cyclone, JOB_ADVANCEMENT_SWORDMAN);
  cyclone.set_max_level(1);
  cyclone.set_max_enemies(12);
  cyclone.set_lines(8);
  cyclone.set_base_delay_ms(870);
  cyclone.mutable_base()->set_skill_pct(2.64);
  cyclone.mutable_base()->set_hp_recover_pct(0.01);
  Channel* channel = cyclone.mutable_channel();
  channel->set_pulse_interval_ms(140);
  channel->set_max_pulses(26);
  channel->set_finish_delay_ms(720);
  SwingHit* finish = channel->mutable_finish();
  finish->set_lines(15);
  finish->set_casts(8);
  finish->mutable_base()->set_skill_pct(5.87);
  finish->mutable_base()->set_hp_recover_pct(0.10);
  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}},
                  {{"calamitous_cyclone", cyclone}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 1);
  ASSERT_TRUE(state.character.LearnSkill(cyclone, 1));

  CombatParams params = ComputeCombatParams(state);
  int held = IndexOfAttack(params.attacks, "Calamitous Cyclone");
  ASSERT_GE(held, 0);
  const AttackOption& attack = params.attacks[held];
  EXPECT_DOUBLE_EQ(attack.channel.hp_recover_pct, 0.01);
  // 10% for each of the 15 final attacks in each of the 8 shockwaves: over
  // twelve times the whole HP pool, which makes the cast a full heal.
  EXPECT_DOUBLE_EQ(attack.hp_recover_pct, 12.0);
}

// Grand Guardian's shape: a hold that grows partway through, so the full hold
// is the opening pulses plus the stronger ones, not one pulse multiplied.
TEST(ComputeCombatParamsTest, AHoldCanGrowPartwayThrough) {
  Skill cross;
  cross.set_name("Grand Guardian");
  cross.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(cross, JOB_ADVANCEMENT_SWORDMAN);
  cross.set_max_level(1);
  cross.set_max_enemies(12);
  cross.set_lines(12);
  cross.set_base_delay_ms(1680);
  cross.mutable_base()->set_skill_pct(2.54);
  Channel* channel = cross.mutable_channel();
  channel->set_pulse_interval_ms(150);
  channel->set_max_pulses(23);
  channel->set_small_pulses(7);
  channel->set_finish_delay_ms(780);
  SwingHit* grown = channel->mutable_grown();
  grown->set_label("Grand Cross");
  grown->set_lines(12);
  grown->mutable_base()->set_skill_pct(4.89);

  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}}, {{"grand_guardian", cross}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 1);
  ASSERT_TRUE(state.character.LearnSkill(cross, 1));

  CombatParams params = ComputeCombatParams(state);
  int held = IndexOfAttack(params.attacks, "Grand Guardian");
  ASSERT_GE(held, 0);
  const AttackOption& attack = params.attacks[held];
  EXPECT_EQ(attack.channel.pulses, 23);
  EXPECT_EQ(attack.channel.small_pulses, 7);
  ASSERT_FALSE(attack.channel.grown.damage.empty());
  // The grown pulse is priced on its own multiplier and kept out of the
  // attack's groups, which are read as one pulse and then the finish.
  EXPECT_EQ(attack.groups.size(), 1u);
  double one = attack.groups.front().damage[0];
  EXPECT_NEAR(attack.channel.grown.damage[0] / one, 4.89 / 2.54, 0.01);
  // Seven of the opening pulse and sixteen of the stronger one, not 23 of
  // either.
  EXPECT_NEAR(attack.damage_per_hit[0],
              7.0 * one + 16.0 * attack.channel.grown.damage[0], 1e-6);
}

// Glacial Fury gives magic attack per Freeze Stack to ice attacks only, so the
// gain is written onto the ice attack alone. It's stored as a share of that
// attack, since damage scales linearly with attack.
TEST(ComputeCombatParamsTest, OnlyAnIceSwingCollectsTheStackedMagicAttack) {
  Skill crush;
  crush.set_name("Freezing Crush");
  crush.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(crush, JOB_ADVANCEMENT_SWORDMAN);
  crush.set_max_level(1);
  crush.set_freeze_stack_cap(5);
  Skill fury;
  fury.set_name("Glacial Fury");
  fury.set_kind(SKILL_KIND_ACTIVE);
  PlaceIn(fury, JOB_ADVANCEMENT_SWORDMAN);
  fury.set_max_level(1);
  fury.set_cooldown_seconds(60.0);
  fury.mutable_buff()->set_duration_seconds(20.0);
  fury.mutable_buff()->mutable_base()->set_freeze_stack_cap_bonus(8);
  fury.mutable_buff()->mutable_base()->set_magic_attack_per_freeze_stack(5);
  Skill beam;
  beam.set_name("Cold Beam");
  beam.set_kind(SKILL_KIND_ATTACK);
  beam.add_tags(SKILL_TAG_ICE);
  PlaceIn(beam, JOB_ADVANCEMENT_SWORDMAN);
  beam.set_max_level(1);
  beam.mutable_base()->set_skill_pct(1.0);
  Skill bolt = beam;
  bolt.set_name("Thunder Bolt");
  bolt.clear_tags();
  bolt.add_tags(SKILL_TAG_LIGHTNING);
  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}},
                  {{"cold_beam", beam},
                   {"freezing_crush", crush},
                   {"glacial_fury", fury},
                   {"thunder_bolt", bolt}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 4);
  ASSERT_TRUE(state.character.LearnSkill(crush, 1));
  ASSERT_TRUE(state.character.LearnSkill(fury, 1));
  ASSERT_TRUE(state.character.LearnSkill(beam, 1));
  ASSERT_TRUE(state.character.LearnSkill(bolt, 1));

  CombatParams params = ComputeCombatParams(state);
  // With the buff down, it adds nothing, and the stack cap is Freezing Crush's.
  EXPECT_EQ(params.FreezeCap(0), 5);
  int ice = IndexOfAttack(params.attacks, "Cold Beam");
  int lightning = IndexOfAttack(params.attacks, "Thunder Bolt");
  ASSERT_GE(ice, 0);
  ASSERT_GE(lightning, 0);
  EXPECT_DOUBLE_EQ(params.attacks[ice].freeze_matt_gain, 0.0);

  // With the buff up, the cap is 13, and the ice attack gains 5 magic attack
  // per stack over whatever it already has.
  ASSERT_EQ(params.buffs.size(), 1u);
  EXPECT_EQ(params.FreezeCap(1), 13);
  EXPECT_GT(params.Attacks(1)[ice].freeze_matt_gain, 0.0);
  EXPECT_DOUBLE_EQ(params.Attacks(1)[lightning].freeze_matt_gain, 0.0);
}

// A skill replaced by a later one in the book stops being offered as an attack,
// not just stops giving bonuses. The replacement defines all of it, so offering
// both would offer the same skill twice.
TEST(ComputeCombatParamsTest, ASupersededSwingIsNotOffered) {
  Skill slash;
  slash.set_name("Slash Blast");
  slash.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(slash, JOB_ADVANCEMENT_SWORDMAN);
  slash.set_max_level(20);
  slash.set_max_enemies(6);
  slash.mutable_base()->set_skill_pct(1.83);
  Skill blast_ii = slash;
  blast_ii.set_name("Slash Blast II");
  blast_ii.set_supersedes_skill_name("Slash Blast");
  blast_ii.mutable_base()->set_skill_pct(3.20);
  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}},
                  {{"slash_blast", slash}, {"slash_blast_ii", blast_ii}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 2);
  ASSERT_TRUE(state.character.LearnSkill(slash, 1));

  // While the replacement is unlearned, the original is still offered.
  CombatParams before = ComputeCombatParams(state);
  ASSERT_EQ(before.attacks.size(), 2u);
  EXPECT_EQ(before.attacks[1].name, "Slash Blast");

  ASSERT_TRUE(state.character.LearnSkill(blast_ii, 1));
  CombatParams params = ComputeCombatParams(state);
  ASSERT_EQ(params.attacks.size(), 2u);
  EXPECT_EQ(params.attacks[1].name, "Slash Blast II");
}

// An attack that opens with a harder hit on one enemy has two damage columns
// from one skill: the spread hit on every mob reached, and the opening hit.
TEST(ComputeCombatParamsTest, ASwingWithAnOpeningHitCarriesBothHalves) {
  Skill burst;
  burst.set_name("Shuriken Burst");
  burst.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(burst, JOB_ADVANCEMENT_SWORDMAN);
  burst.set_max_level(20);
  burst.set_max_enemies(6);
  burst.set_lines(6);
  burst.set_lead_lines(1);
  burst.mutable_base()->set_skill_pct(0.48);
  burst.mutable_per_level()->set_skill_pct(0.03);
  burst.mutable_base()->set_lead_pct(4.08);
  burst.mutable_per_level()->set_lead_pct(0.08);
  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}}, {{"shuriken_burst", burst}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 2);
  ASSERT_TRUE(state.character.LearnSkill(burst, 2));

  CombatParams params = ComputeCombatParams(state);
  ASSERT_EQ(params.attacks.size(), 2u);
  ASSERT_EQ(params.attacks[1].lead_damage.size(), params.types.size());
  // Six lines of 51% against one of 416%: the opening hit is worth more, even
  // though the spread hits six times.
  EXPECT_GT(params.attacks[1].lead_damage[0],
            params.attacks[1].damage_per_hit[0]);
  // Both scale with level, each from its own half of the skill.
  EXPECT_NEAR(
      params.attacks[1].lead_damage[0] / params.attacks[1].damage_per_hit[0],
      4.16 / (6.0 * 0.51), 1e-6);
  // When unset, the opening hit reaches one enemy, the case the field was made
  // for.
  EXPECT_EQ(params.attacks[1].lead_enemies, 1);
}

// The opening hit can reach more than one enemy: Piercing Arrow II's fragment
// bounces onto two of the eight enemies the arrow went through.
TEST(ComputeCombatParamsTest, TheOpeningHitCarriesItsOwnReach) {
  Skill piercing;
  piercing.set_name("Piercing Arrow II");
  piercing.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(piercing, JOB_ADVANCEMENT_SWORDMAN);
  piercing.set_max_level(30);
  piercing.set_max_enemies(8);
  piercing.set_lines(5);
  piercing.set_lead_lines(4);
  piercing.set_lead_enemies(2);
  piercing.mutable_base()->set_skill_pct(3.43);
  piercing.mutable_base()->set_lead_pct(3.50);
  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}},
                  {{"piercing_arrow_ii", piercing}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 1);
  ASSERT_TRUE(state.character.LearnSkill(piercing, 1));

  CombatParams params = ComputeCombatParams(state);
  ASSERT_EQ(params.attacks.size(), 2u);
  EXPECT_EQ(params.attacks[1].max_enemies, 8);
  EXPECT_EQ(params.attacks[1].lead_enemies, 2);
  // Four lines of 350% against five of 343%: the fragment is worth a little
  // less than the arrow, and hits a quarter as many enemies.
  EXPECT_NEAR(
      params.attacks[1].lead_damage[0] / params.attacks[1].damage_per_hit[0],
      (4.0 * 3.50) / (5.0 * 3.43), 1e-6);
}

// Shadow Partner copies an attack's lines and its opening hit, since both are
// part of the same attack. It doesn't copy summons or Final Attacks.
TEST(ComputeCombatParamsTest, TheShadowCopiesTheSwingAndItsOpeningHit) {
  Skill burst;
  burst.set_name("Shuriken Burst");
  burst.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(burst, JOB_ADVANCEMENT_SWORDMAN);
  burst.set_max_level(20);
  burst.set_max_enemies(6);
  burst.set_lines(6);
  burst.set_lead_lines(1);
  burst.mutable_base()->set_skill_pct(0.48);
  burst.mutable_base()->set_lead_pct(4.08);
  Skill mist;
  mist.set_name("Poison Mist");
  mist.set_kind(SKILL_KIND_AUTO_ATTACK);
  PlaceIn(mist, JOB_ADVANCEMENT_SWORDMAN);
  mist.set_max_level(20);
  mist.set_max_enemies(6);
  mist.set_cast_interval_seconds(1.0);
  mist.mutable_base()->set_skill_pct(1.26);
  Skill partner;
  partner.set_name("Shadow Partner");
  partner.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(partner, JOB_ADVANCEMENT_SWORDMAN);
  partner.set_max_level(20);
  partner.mutable_base()->set_mirror_line_pct(0.70);

  double bare[3] = {0.0, 0.0, 0.0};
  double shadowed[3] = {0.0, 0.0, 0.0};
  for (int pass = 0; pass < 2; ++pass) {
    GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                    {{"field", TwoSnailMap()}},
                    {{"shuriken_burst", burst},
                     {"poison_mist", mist},
                     {"shadow_partner", partner}});
    state.current_map = "field";
    EquipSword(state);
    GrantFirstJobSp(state, 3);
    ASSERT_TRUE(state.character.LearnSkill(burst, 1));
    ASSERT_TRUE(state.character.LearnSkill(mist, 1));
    if (pass == 1) {
      ASSERT_TRUE(state.character.LearnSkill(partner, 1));
    }
    CombatParams params = ComputeCombatParams(state);
    ASSERT_EQ(params.attacks.size(), 2u);
    ASSERT_EQ(params.auto_attacks.size(), 1u);
    double* into = pass == 0 ? bare : shadowed;
    into[0] = params.attacks[1].damage_per_hit[0];
    into[1] = params.attacks[1].lead_damage[0];
    into[2] = params.auto_attacks[0].damage_per_hit[0];
  }
  // Six real lines and six shadow ones at 70% each, and the same again for the
  // single-line opening hit.
  EXPECT_NEAR(shadowed[0] / bare[0], 1.70, 1e-9);
  EXPECT_NEAR(shadowed[1] / bare[1], 1.70, 1e-9);
  // The mist pulses on its own clock, so the shadow doesn't copy it.
  EXPECT_NEAR(shadowed[2], bare[2], 1e-9);
}

// Blue Blood's and Demon Impact - Reduce Fury's shapes: Final Damage for
// attacks alone, and two cuts to one cost that multiply.
TEST(ComputeCombatParamsTest, AttackFinalDamageSkipsWhatIsNotSwung) {
  Skill slash;
  slash.set_name("Slash");
  slash.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(slash, JOB_ADVANCEMENT_SWORDMAN);
  slash.set_max_level(20);
  slash.mutable_base()->set_skill_pct(2.00);
  slash.mutable_fury()->set_cost(10);
  Skill aura;
  aura.set_name("Aura");
  aura.set_kind(SKILL_KIND_AUTO_ATTACK);
  PlaceIn(aura, JOB_ADVANCEMENT_SWORDMAN);
  aura.set_max_level(20);
  aura.set_cast_interval_seconds(1.0);
  aura.mutable_base()->set_skill_pct(1.00);
  Skill blood;
  blood.set_name("Blood");
  blood.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(blood, JOB_ADVANCEMENT_SWORDMAN);
  blood.set_max_level(20);
  blood.mutable_base()->set_attack_final_dmg_pct(0.90);
  blood.mutable_base()->set_fury_cost_cut(0.20);
  SkillBoost* boost = blood.add_boost();
  boost->set_skill_name("Slash");
  boost->set_fury_cost_cut(0.50);

  Skill wave;
  wave.set_name("Wave");
  wave.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(wave, JOB_ADVANCEMENT_SWORDMAN);
  wave.set_max_level(20);
  AutoMode* mode = wave.add_auto_mode();
  mode->set_cast_interval_seconds(1.0);
  mode->mutable_base()->set_skill_pct(1.00);
  mode->set_takes_attack_final_dmg(true);

  CombatParams seen[2];
  for (int pass = 0; pass < 2; ++pass) {
    std::unique_ptr<GameState> owned = std::make_unique<GameState>(
        std::map<std::string, EquipPrototype>{},
        std::map<std::string, Scroll>{}, std::map<std::string, ItemPrototype>{},
        std::map<std::string, Mob>{{"snail", MakeMob("Snail", 15)}},
        std::map<std::string, MapData>{{"field", TwoSnailMap()}},
        std::map<std::string, Skill>{{"slash", slash},
                                     {"aura", aura},
                                     {"blood", blood},
                                     {"wave", wave}});
    owned->current_map = "field";
    EquipSword(*owned);
    GrantFirstJobSp(*owned, 4);
    ASSERT_TRUE(owned->character.LearnSkill(slash, 1));
    ASSERT_TRUE(owned->character.LearnSkill(aura, 1));
    ASSERT_TRUE(owned->character.LearnSkill(wave, 1));
    if (pass == 1) {
      ASSERT_TRUE(owned->character.LearnSkill(blood, 1));
    }
    seen[pass] = ComputeCombatParams(*owned);
    ASSERT_EQ(seen[pass].attacks.size(), 2u);
    ASSERT_EQ(seen[pass].auto_attacks.size(), 2u);
  }
  EXPECT_NEAR(seen[1].attacks[1].damage_per_hit[0] /
                  seen[0].attacks[1].damage_per_hit[0],
              1.90, 1e-9);
  EXPECT_NEAR(seen[1].auto_attacks[0].damage_per_hit[0],
              seen[0].auto_attacks[0].damage_per_hit[0], 1e-9);
  EXPECT_NEAR(seen[1].auto_attacks[1].damage_per_hit[0] /
                  seen[0].auto_attacks[1].damage_per_hit[0],
              1.90, 1e-9)
      << "an own-clock hit that asks for it";
  EXPECT_NEAR(seen[1].attacks[1].fury_cost, 4.0, 1e-9);
}

// Life and Death's shape: the shadow copies a mirrored pulse, and a boost
// that skips pulses lifts the swing alone. See BuffPulse.mirrored and
// SkillBoost.skips_pulse.
TEST(ComputeCombatParamsTest,
     AMirroredPulseTakesTheShadowButNotTheSwingsBonus) {
  Skill partner;
  partner.set_name("Shadow Partner");
  partner.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(partner, JOB_ADVANCEMENT_SWORDMAN);
  partner.set_max_level(20);
  partner.mutable_base()->set_mirror_line_pct(0.70);
  Skill barrage;
  barrage.set_name("Barrage");
  barrage.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(barrage, JOB_ADVANCEMENT_SWORDMAN);
  barrage.set_max_level(1);
  SkillBoost* slashes = barrage.add_boost();
  slashes->set_skill_name("Origin");
  slashes->set_skips_pulse(true);
  slashes->mutable_effect()->set_final_dmg_pct(0.20);

  double swing[3] = {0.0, 0.0, 0.0};
  double stars[3] = {0.0, 0.0, 0.0};
  for (int pass = 0; pass < 3; ++pass) {
    Skill origin;
    origin.set_name("Origin");
    origin.set_kind(SKILL_KIND_ATTACK);
    PlaceIn(origin, JOB_ADVANCEMENT_SWORDMAN);
    origin.set_max_level(1);
    origin.set_lines(7);
    origin.mutable_base()->set_skill_pct(5.0);
    origin.mutable_buff()->set_duration_seconds(60.0);
    BuffPulse* star = origin.mutable_buff()->mutable_pulse();
    star->set_label("Star");
    star->set_cast_interval_seconds(2.0);
    star->set_lines(7);
    star->set_mirrored(pass > 0);
    star->mutable_base()->set_skill_pct(6.0);

    GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                    {{"field", TwoSnailMap()}},
                    {{"origin", origin},
                     {"shadow_partner", partner},
                     {"barrage", barrage}});
    state.current_map = "field";
    EquipSword(state);
    GrantFirstJobSp(state, 3);
    ASSERT_TRUE(state.character.LearnSkill(origin, 1));
    ASSERT_TRUE(state.character.LearnSkill(partner, 1));
    if (pass == 2) {
      ASSERT_TRUE(state.character.LearnSkill(barrage, 1));
    }
    CombatParams params = ComputeCombatParams(state);
    const AttackOption* attack = FindAttack(params, "Origin");
    ASSERT_NE(attack, nullptr);
    ASSERT_EQ(params.auto_attacks.size(), 1u);
    swing[pass] = attack->damage_per_hit[0];
    stars[pass] = params.auto_attacks[0].damage_per_hit[0];
  }
  EXPECT_NEAR(stars[1] / stars[0], 1.70, 1e-9);
  EXPECT_NEAR(swing[2] / swing[1], 1.20, 1e-9);
  EXPECT_NEAR(stars[2], stars[1], 1e-9)
      << "the swing's bonus reached the pulse";
}

// An attack GMS keeps the shadow off gets no shadow anywhere: not on its own
// lines, its opening hit, or the extra hit it triggers. See Skill.skips_mirror.
TEST(ComputeCombatParamsTest, ASwingTheShadowSkipsTakesNoneOfItAnywhere) {
  Skill partner;
  partner.set_name("Shadow Partner");
  partner.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(partner, JOB_ADVANCEMENT_SWORDMAN);
  partner.set_max_level(20);
  partner.mutable_base()->set_mirror_line_pct(0.70);

  double swing[2] = {0.0, 0.0};
  double lead[2] = {0.0, 0.0};
  double wide[2] = {0.0, 0.0};
  for (int pass = 0; pass < 2; ++pass) {
    Skill formation;
    formation.set_name("Slash Shadow Formation");
    formation.set_kind(SKILL_KIND_ATTACK);
    PlaceIn(formation, JOB_ADVANCEMENT_SWORDMAN);
    formation.set_max_level(30);
    formation.set_max_enemies(6);
    formation.set_lines(11);
    formation.set_lead_lines(2);
    formation.set_skips_mirror(pass == 0);
    formation.mutable_base()->set_skill_pct(7.33);
    formation.mutable_base()->set_lead_pct(3.00);
    SwingHit* leader = formation.add_extra_hit();
    leader->set_label("Leader's Slash");
    leader->set_lines(15);
    leader->set_max_enemies(8);
    leader->mutable_base()->set_skill_pct(8.20);

    GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                    {{"field", TwoSnailMap()}},
                    {{"formation", formation}, {"shadow_partner", partner}});
    state.current_map = "field";
    EquipSword(state);
    GrantFirstJobSp(state, 2);
    ASSERT_TRUE(state.character.LearnSkill(formation, 1));
    ASSERT_TRUE(state.character.LearnSkill(partner, 1));

    CombatParams params = ComputeCombatParams(state);
    ASSERT_EQ(params.attacks.size(), 2u);
    const AttackOption& attack = params.attacks[1];
    ASSERT_FALSE(attack.wide_hit_damage.empty());
    swing[pass] = attack.damage_per_hit[0];
    lead[pass] = attack.lead_damage[0];
    wide[pass] = attack.wide_hit_damage[0];
  }
  // With the shadow on, every line of all three parts gains 70%. That's what
  // the skipped attack goes without.
  EXPECT_NEAR(swing[1] / swing[0], 1.70, 1e-9);
  EXPECT_NEAR(lead[1] / lead[0], 1.70, 1e-9);
  EXPECT_NEAR(wide[1] / wide[0], 1.70, 1e-9);
}

// A meso drops per line an attack lands, not per enemy it reaches, so a
// four-line attack is worth four times a one-line one. A skill on its own clock
// knocks none loose, since the character didn't attack with it.
TEST(ComputeCombatParamsTest, MesosDropPerLineAndOnlyFromWhatIsSwung) {
  Skill carnival;
  carnival.set_name("Midnight Carnival");
  carnival.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(carnival, JOB_ADVANCEMENT_SWORDMAN);
  carnival.set_max_level(20);
  carnival.set_max_enemies(8);
  carnival.set_lines(4);
  carnival.mutable_base()->set_skill_pct(1.72);
  Skill flare;
  flare.set_name("Dark Flare");
  flare.set_kind(SKILL_KIND_AUTO_ATTACK);
  PlaceIn(flare, JOB_ADVANCEMENT_SWORDMAN);
  flare.set_max_level(20);
  flare.set_max_enemies(3);
  flare.set_cast_interval_seconds(1.5);
  flare.mutable_base()->set_skill_pct(2.08);
  Skill pocket;
  pocket.set_name("Pick Pocket");
  pocket.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(pocket, JOB_ADVANCEMENT_SWORDMAN);
  pocket.set_max_level(10);
  pocket.mutable_base()->set_meso_drop_chance(0.30);
  Skill explosion;
  explosion.set_name("Meso Explosion");
  explosion.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(explosion, JOB_ADVANCEMENT_SWORDMAN);
  explosion.set_max_level(20);
  explosion.set_lines(2);
  explosion.mutable_base()->set_meso_hit_pct(1.00);

  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}},
                  {{"midnight_carnival", carnival},
                   {"dark_flare", flare},
                   {"pick_pocket", pocket},
                   {"meso_explosion", explosion}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 4);
  ASSERT_TRUE(state.character.LearnSkill(carnival, 1));
  ASSERT_TRUE(state.character.LearnSkill(flare, 1));
  ASSERT_TRUE(state.character.LearnSkill(pocket, 1));
  ASSERT_TRUE(state.character.LearnSkill(explosion, 1));

  CombatParams params = ComputeCombatParams(state);
  ASSERT_EQ(params.attacks.size(), 2u);
  ASSERT_EQ(params.auto_attacks.size(), 1u);
  // The basic attack is one line; Midnight Carnival is four. Both have a 30%
  // chance per line of a two-line 100% meso, so the skill is worth four basic
  // attacks' worth.
  ASSERT_FALSE(params.attacks[0].final_attack_damage.empty());
  ASSERT_FALSE(params.attacks[1].final_attack_damage.empty());
  EXPECT_NEAR(params.attacks[1].final_attack_damage[0] /
                  params.attacks[0].final_attack_damage[0],
              4.0, 1e-9);
  EXPECT_TRUE(params.auto_attacks[0].final_attack_damage.empty());

  // The rolls say the same thing: one source rolled once per line, so the
  // four-line attack rolls it four times.
  const AttackOption& poke = params.attacks[0];
  const AttackOption& swing = params.attacks[1];
  ASSERT_EQ(swing.final_attack_rolls.size(), 1u);
  EXPECT_NEAR(swing.final_attack_rolls[0].chance, 0.30, 1e-9);
  EXPECT_EQ(swing.final_attack_rolls[0].count, 4);
  EXPECT_EQ(poke.final_attack_rolls[0].count, 1);
  // A meso is worth the same whichever attack knocked it loose.
  EXPECT_DOUBLE_EQ(swing.final_attack_rolls[0].damage[0],
                   poke.final_attack_rolls[0].damage[0]);
  // The average must match the rolls, or the fight and the sims disagree.
  EXPECT_DOUBLE_EQ(swing.final_attack_damage[0],
                   swing.final_attack_rolls[0].damage[0] * 0.30 * 4);
}

// A share, not points: an attack halving its own chance to knock mesos loose
// halves it at every level. The basic attack beside it rolls Pick Pocket's full
// chance.
TEST(ComputeCombatParamsTest, ASwingCanShakeFewerMesosLoose) {
  Skill stab;
  stab.set_name("Cruel Stab");
  stab.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(stab, JOB_ADVANCEMENT_SWORDMAN);
  stab.set_max_level(30);
  stab.set_max_enemies(8);
  stab.set_lines(6);
  stab.mutable_base()->set_skill_pct(1.92);
  stab.mutable_base()->set_meso_drop_cut(0.50);
  Skill pocket;
  pocket.set_name("Pick Pocket");
  pocket.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(pocket, JOB_ADVANCEMENT_SWORDMAN);
  pocket.set_max_level(10);
  pocket.mutable_base()->set_meso_drop_chance(0.12);
  pocket.mutable_per_level()->set_meso_drop_chance(0.02);
  Skill explosion;
  explosion.set_name("Meso Explosion");
  explosion.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(explosion, JOB_ADVANCEMENT_SWORDMAN);
  explosion.set_max_level(20);
  explosion.set_lines(2);
  explosion.mutable_base()->set_meso_hit_pct(1.00);

  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}},
                  {{"cruel_stab", stab},
                   {"pick_pocket", pocket},
                   {"meso_explosion", explosion}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 8);
  ASSERT_TRUE(state.character.LearnSkill(stab, 1));
  ASSERT_TRUE(state.character.LearnSkill(pocket, 5));
  ASSERT_TRUE(state.character.LearnSkill(explosion, 1));

  CombatParams params = ComputeCombatParams(state);
  ASSERT_EQ(params.attacks.size(), 2u);
  const AttackOption& poke = params.attacks[0];
  const AttackOption& swing = params.attacks[1];
  ASSERT_EQ(poke.final_attack_rolls.size(), 1u);
  ASSERT_EQ(swing.final_attack_rolls.size(), 1u);
  EXPECT_NEAR(poke.final_attack_rolls[0].chance, 0.20, 1e-9);
  EXPECT_NEAR(swing.final_attack_rolls[0].chance, 0.10, 1e-9);
}

// An attack can reduce its own chance to trigger the extra hit, affecting only
// that attack. This is Shurrikane's, and works like the meso cut above: a
// share, so it holds at every level of the Final Attack it reduces.
TEST(ComputeCombatParamsTest, ASwingCanSetOffFewerFinalAttacks) {
  Skill shuriken;
  shuriken.set_name("Shurrikane");
  shuriken.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(shuriken, JOB_ADVANCEMENT_SWORDMAN);
  shuriken.set_max_level(30);
  shuriken.set_max_enemies(6);
  shuriken.set_lines(7);
  shuriken.mutable_base()->set_skill_pct(2.96);
  shuriken.mutable_base()->set_final_attack_chance_cut(0.60);
  Skill mark;
  mark.set_name("Assassin's Mark");
  mark.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(mark, JOB_ADVANCEMENT_SWORDMAN);
  mark.set_max_level(10);
  mark.mutable_base()->set_final_attack_chance(0.22);
  mark.mutable_base()->set_final_attack_pct(0.78);
  mark.mutable_per_level()->set_final_attack_chance(0.02);

  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}},
                  {{"shurrikane", shuriken}, {"assassins_mark", mark}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 6);
  ASSERT_TRUE(state.character.LearnSkill(shuriken, 1));
  ASSERT_TRUE(state.character.LearnSkill(mark, 5));

  CombatParams params = ComputeCombatParams(state);
  ASSERT_EQ(params.attacks.size(), 2u);
  const AttackOption& poke = params.attacks[0];
  const AttackOption& swing = params.attacks[1];
  ASSERT_EQ(poke.final_attack_rolls.size(), 1u);
  ASSERT_EQ(swing.final_attack_rolls.size(), 1u);
  EXPECT_NEAR(poke.final_attack_rolls[0].chance, 0.30, 1e-9);
  EXPECT_NEAR(swing.final_attack_rolls[0].chance, 0.12, 1e-9);
  // The extra hit's value follows the chance, so the sims price it too.
  EXPECT_DOUBLE_EQ(swing.final_attack_damage[0],
                   swing.final_attack_rolls[0].damage[0] * 0.12);
}

// Life and Death's slashes: a swing whose casts each roll the Final Attack
// rolls it once a cast, its extra hits' casts too (Dead Space's gates). See
// Skill.final_attack_per_cast.
TEST(ComputeCombatParamsTest, EachCastCanRollTheFinalAttack) {
  Skill mark;
  mark.set_name("Assassin's Mark");
  mark.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(mark, JOB_ADVANCEMENT_SWORDMAN);
  mark.set_max_level(1);
  mark.mutable_base()->set_final_attack_chance(0.65);
  mark.mutable_base()->set_final_attack_pct(5.0);
  double value[3] = {0.0, 0.0, 0.0};
  for (int pass = 0; pass < 3; ++pass) {
    Skill origin;
    origin.set_name("Origin");
    origin.set_kind(SKILL_KIND_ATTACK);
    PlaceIn(origin, JOB_ADVANCEMENT_SWORDMAN);
    origin.set_max_level(1);
    origin.set_lines(7);
    origin.set_casts(33);
    origin.set_final_attack_per_cast(pass >= 1);
    if (pass == 2) {
      SwingHit* gate = origin.add_extra_hit();
      gate->set_casts(58);
      gate->set_lines(14);
      gate->mutable_base()->set_skill_pct(5.0);
    }
    origin.mutable_base()->set_skill_pct(5.0);
    GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                    {{"field", TwoSnailMap()}},
                    {{"origin", origin}, {"assassins_mark", mark}});
    state.current_map = "field";
    EquipSword(state);
    GrantFirstJobSp(state, 2);
    ASSERT_TRUE(state.character.LearnSkill(origin, 1));
    ASSERT_TRUE(state.character.LearnSkill(mark, 1));
    CombatParams params = ComputeCombatParams(state);
    const AttackOption* swing = FindAttack(params, "Origin");
    ASSERT_NE(swing, nullptr);
    ASSERT_EQ(swing->final_attack_rolls.size(), 1u);
    EXPECT_EQ(swing->final_attack_rolls[0].count, pass == 2   ? 33 + 58
                                                  : pass == 1 ? 33
                                                              : 1);
    value[pass] = swing->final_attack_damage[0];
  }
  EXPECT_NEAR(value[1] / value[0], 33.0, 1e-9);
  EXPECT_NEAR(value[2] / value[0], 91.0, 1e-9);
}

// A Reinforce aimed at a Final Attack's passive boosts only the extra hits. The
// attack that triggered them is unchanged.
TEST(ComputeCombatParamsTest, AFinalAttackReinforceLandsOnTheExtraHitsAlone) {
  Skill final_attack;
  final_attack.set_name("Advanced Final Attack");
  final_attack.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(final_attack, JOB_ADVANCEMENT_SWORDMAN);
  final_attack.set_max_level(30);
  final_attack.mutable_base()->set_final_attack_chance(0.60);
  final_attack.mutable_base()->set_final_attack_pct(1.70);
  Skill hyper;
  hyper.set_name("Advanced Final Attack - Reinforce");
  hyper.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(hyper, JOB_ADVANCEMENT_SWORDMAN);
  hyper.set_max_level(1);
  SkillBoost* boost = hyper.add_boost();
  boost->set_skill_name("Advanced Final Attack");
  boost->mutable_effect()->set_damage_pct(0.10);

  Mob snail = MakeMob("Snail", 15);
  std::map<std::string, Skill> book = {{"advanced_final_attack", final_attack}};
  GameState bare({}, {}, {}, {{"snail", snail}}, {{"field", TwoSnailMap()}},
                 book);
  bare.current_map = "field";
  EquipSword(bare);
  GrantFirstJobSp(bare, 30);
  ASSERT_TRUE(bare.character.LearnSkill(final_attack, 30));

  book["hyper"] = hyper;
  GameState boosted({}, {}, {}, {{"snail", snail}}, {{"field", TwoSnailMap()}},
                    book);
  boosted.current_map = "field";
  EquipSword(boosted);
  GrantFirstJobSp(boosted, 31);
  ASSERT_TRUE(boosted.character.LearnSkill(final_attack, 30));
  ASSERT_TRUE(boosted.character.LearnSkill(hyper, 1));

  CombatParams bare_params = ComputeCombatParams(bare);
  CombatParams paid_params = ComputeCombatParams(boosted);
  const AttackOption& plain = bare_params.attacks[0];
  const AttackOption& paid = paid_params.attacks[0];
  ASSERT_FALSE(plain.final_attack_damage.empty());
  ASSERT_FALSE(paid.final_attack_damage.empty());
  EXPECT_GT(paid.final_attack_damage[0], plain.final_attack_damage[0]);
  EXPECT_NEAR(paid.damage_per_hit[0], plain.damage_per_hit[0], 1e-9);
  // A Reinforce doesn't change the chance; only Opportunity does.
  ASSERT_EQ(paid.final_attack_rolls.size(), 1u);
  EXPECT_NEAR(paid.final_attack_rolls[0].chance, 0.60, 1e-9);
}

// Blood Money boosts the coins, not the Shadower: the thrown meso hits bosses
// harder, and every attack that knocked one loose is unchanged.
TEST(ComputeCombatParamsTest, ABrandedMesoHitsABossHarder) {
  Skill pocket;
  pocket.set_name("Pick Pocket");
  pocket.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(pocket, JOB_ADVANCEMENT_SWORDMAN);
  pocket.set_max_level(10);
  pocket.mutable_base()->set_meso_drop_chance(0.30);
  Skill explosion;
  explosion.set_name("Meso Explosion");
  explosion.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(explosion, JOB_ADVANCEMENT_SWORDMAN);
  explosion.set_max_level(20);
  explosion.set_lines(2);
  explosion.mutable_base()->set_meso_hit_pct(1.00);
  Skill money;
  money.set_name("Blood Money");
  money.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(money, JOB_ADVANCEMENT_SWORDMAN);
  money.set_max_level(20);
  SkillBoost* brand = money.add_boost();
  brand->set_skill_name("Meso Explosion");
  brand->mutable_effect()->set_boss_pct(0.50);

  Mob snail = MakeMob("Snail", 15);
  snail.set_boss(true);
  std::map<std::string, Skill> book = {{"pick_pocket", pocket},
                                       {"meso_explosion", explosion}};
  GameState bare({}, {}, {}, {{"snail", snail}}, {{"field", TwoSnailMap()}},
                 book);
  bare.current_map = "field";
  EquipSword(bare);
  GrantFirstJobSp(bare, 4);
  ASSERT_TRUE(bare.character.LearnSkill(pocket, 1));
  ASSERT_TRUE(bare.character.LearnSkill(explosion, 1));

  book["blood_money"] = money;
  GameState branded({}, {}, {}, {{"snail", snail}}, {{"field", TwoSnailMap()}},
                    book);
  branded.current_map = "field";
  EquipSword(branded);
  GrantFirstJobSp(branded, 5);
  ASSERT_TRUE(branded.character.LearnSkill(pocket, 1));
  ASSERT_TRUE(branded.character.LearnSkill(explosion, 1));
  ASSERT_TRUE(branded.character.LearnSkill(money, 1));

  CombatParams bare_params = ComputeCombatParams(bare);
  CombatParams paid_params = ComputeCombatParams(branded);
  ASSERT_EQ(bare_params.attacks.size(), 1u);
  const AttackOption& plain = bare_params.attacks[0];
  const AttackOption& paid = paid_params.attacks[0];
  ASSERT_FALSE(plain.final_attack_damage.empty());
  ASSERT_FALSE(paid.final_attack_damage.empty());
  EXPECT_NEAR(paid.final_attack_damage[0] / plain.final_attack_damage[0], 1.50,
              1e-9);
  // The attack itself is unchanged.
  EXPECT_NEAR(paid.damage_per_hit[0], plain.damage_per_hit[0], 1e-9);
}

// GMS gives a thrown coin bonus percentage points against non-boss monsters.
// The points belong to the coin, not the character: ordinary monsters take them
// and bosses don't.
TEST(ComputeCombatParamsTest, AThrownMesoPaysPointsToAnOrdinaryMonster) {
  Skill pocket;
  pocket.set_name("Pick Pocket");
  pocket.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(pocket, JOB_ADVANCEMENT_SWORDMAN);
  pocket.set_max_level(10);
  pocket.mutable_base()->set_meso_drop_chance(0.30);
  Skill explosion;
  explosion.set_name("Meso Explosion");
  explosion.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(explosion, JOB_ADVANCEMENT_SWORDMAN);
  explosion.set_max_level(20);
  explosion.set_lines(2);
  explosion.mutable_base()->set_meso_hit_pct(1.00);
  Skill pointed = explosion;
  pointed.mutable_base()->set_normal_skill_pct(0.05);

  // The same pair twice, once against an ordinary snail and once against a
  // boss, with and without the points.
  auto meso_damage = [&](bool boss, const Skill& thrown) {
    Mob snail = MakeMob("Snail", 15);
    snail.set_boss(boss);
    GameState state({}, {}, {}, {{"snail", snail}}, {{"field", TwoSnailMap()}},
                    {{"pick_pocket", pocket}, {"meso_explosion", thrown}});
    state.current_map = "field";
    EquipSword(state);
    GrantFirstJobSp(state, 4);
    EXPECT_TRUE(state.character.LearnSkill(pocket, 1));
    EXPECT_TRUE(state.character.LearnSkill(thrown, 1));
    CombatParams params = ComputeCombatParams(state);
    EXPECT_EQ(params.attacks.size(), 1u);
    EXPECT_FALSE(params.attacks[0].final_attack_damage.empty());
    return params.attacks[0].final_attack_damage[0];
  };

  // Five points on each of the coin's two lines, on a coin worth 200%: a
  // twentieth more, not a share of anything the character has.
  EXPECT_NEAR(meso_damage(false, pointed) / meso_damage(false, explosion), 1.05,
              1e-9);
  // Bosses get none of it.
  EXPECT_NEAR(meso_damage(true, pointed) / meso_damage(true, explosion), 1.00,
              1e-9);
}

// Meso Explosion's hyper skills boost the coins too: damage and ignored defence
// aimed at a thrown skill apply only to the throw. The attack that knocked the
// coin loose is unchanged.
TEST(ComputeCombatParamsTest,
     ABoostedMesoCarriesItsOwnDamageAndIgnoredDefense) {
  Skill pocket;
  pocket.set_name("Pick Pocket");
  pocket.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(pocket, JOB_ADVANCEMENT_SWORDMAN);
  pocket.set_max_level(10);
  pocket.mutable_base()->set_meso_drop_chance(0.30);
  Skill explosion;
  explosion.set_name("Meso Explosion");
  explosion.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(explosion, JOB_ADVANCEMENT_SWORDMAN);
  explosion.set_max_level(20);
  explosion.mutable_base()->set_meso_hit_pct(1.00);
  Skill hyper;
  hyper.set_name("Meso Explosion - Reinforce");
  hyper.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(hyper, JOB_ADVANCEMENT_SWORDMAN);
  hyper.set_max_level(1);
  SkillBoost* boost = hyper.add_boost();
  boost->set_skill_name("Meso Explosion");
  boost->mutable_effect()->set_damage_pct(0.20);
  boost->mutable_effect()->set_ied_pct(1.00);

  Mob armoured = MakeArmouredMob("Snail", 15, 100);
  std::map<std::string, Skill> book = {{"pick_pocket", pocket},
                                       {"meso_explosion", explosion}};
  GameState bare({}, {}, {}, {{"snail", armoured}}, {{"field", TwoSnailMap()}},
                 book);
  bare.current_map = "field";
  EquipSword(bare);
  GrantFirstJobSp(bare, 4);
  ASSERT_TRUE(bare.character.LearnSkill(pocket, 1));
  ASSERT_TRUE(bare.character.LearnSkill(explosion, 1));

  book["meso_explosion_reinforce"] = hyper;
  GameState boosted({}, {}, {}, {{"snail", armoured}},
                    {{"field", TwoSnailMap()}}, book);
  boosted.current_map = "field";
  EquipSword(boosted);
  GrantFirstJobSp(boosted, 5);
  ASSERT_TRUE(boosted.character.LearnSkill(pocket, 1));
  ASSERT_TRUE(boosted.character.LearnSkill(explosion, 1));
  ASSERT_TRUE(boosted.character.LearnSkill(hyper, 1));

  CombatParams bare_params = ComputeCombatParams(bare);
  CombatParams boosted_params = ComputeCombatParams(boosted);
  ASSERT_EQ(bare_params.attacks.size(), 1u);
  const AttackOption& plain = bare_params.attacks[0];
  const AttackOption& paid = boosted_params.attacks[0];
  ASSERT_FALSE(plain.final_attack_damage.empty());
  ASSERT_FALSE(paid.final_attack_damage.empty());
  // Both bonuses apply, and neither affects the attack.
  EXPECT_GT(paid.final_attack_damage[0], plain.final_attack_damage[0] * 1.20);
  EXPECT_NEAR(paid.damage_per_hit[0], plain.damage_per_hit[0], 1e-9);
}

// An attack that sets nothing gets the defaults: no opening hit, and the basic
// attack's speed, not zero.
TEST(ComputeCombatParamsTest, AnOrdinarySwingTakesTheDefaults) {
  Skill slash;
  slash.set_name("Slash Blast");
  slash.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(slash, JOB_ADVANCEMENT_SWORDMAN);
  slash.set_max_level(20);
  slash.mutable_base()->set_skill_pct(1.83);
  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}}, {{"slash_blast", slash}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 1);
  ASSERT_TRUE(state.character.LearnSkill(slash, 1));

  CombatParams params = ComputeCombatParams(state);
  ASSERT_EQ(params.attacks.size(), 2u);
  EXPECT_TRUE(params.attacks[0].lead_damage.empty());
  EXPECT_TRUE(params.attacks[1].lead_damage.empty());
  EXPECT_DOUBLE_EQ(params.attacks[1].swing_seconds,
                   params.attacks[0].swing_seconds);
}

// An attack uses the skill's current level, not the level bought, so bonus
// levels add damage like any other.
TEST(ComputeCombatParamsTest, BonusLevelsReachTheSwing) {
  Skill slash;
  slash.set_name("Slash Blast");
  slash.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(slash, JOB_ADVANCEMENT_SWORDMAN);
  slash.set_max_level(20);
  slash.mutable_base()->set_skill_pct(1.0);
  slash.mutable_per_level()->set_skill_pct(1.0);
  Skill orders;
  orders.set_name("Combat Orders");
  orders.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(orders, JOB_ADVANCEMENT_SWORDMAN);
  orders.set_max_level(10);
  orders.mutable_base()->set_skill_level_bonus(1.0);
  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}},
                  {{"slash_blast", slash}, {"combat_orders", orders}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 5);
  ASSERT_TRUE(state.character.LearnSkill(slash, 1));
  double bought = ComputeCombatParams(state).attacks[1].damage_per_hit[0];

  ASSERT_TRUE(state.character.LearnSkill(orders, 1));
  // Level 2 of a skill worth 100% per level: twice the damage.
  EXPECT_NEAR(ComputeCombatParams(state).attacks[1].damage_per_hit[0],
              bought * 2.0, 1.0);
}

// The damage chain builds the basic attack's damage for a skill with none, so a
// heal cast left in would hit like an attack and trigger a Final Attack.
TEST(ComputeCombatParamsTest, ACastIsOfferedAsASwingButCarriesNoDamage) {
  Skill heal;
  heal.set_name("Heal");
  heal.set_kind(SKILL_KIND_ACTIVE);
  PlaceIn(heal, JOB_ADVANCEMENT_SWORDMAN);
  heal.set_max_level(10);
  heal.set_base_delay_ms(600);
  heal.mutable_base()->set_heal_pct(0.10);
  heal.mutable_per_level()->set_heal_pct(0.10);
  Skill final_attack;
  final_attack.set_name("Final Attack");
  final_attack.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(final_attack, JOB_ADVANCEMENT_SWORDMAN);
  final_attack.set_max_level(1);
  final_attack.mutable_base()->set_final_attack_chance(0.5);
  final_attack.mutable_base()->set_final_attack_pct(1.0);
  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}},
                  {{"heal", heal}, {"final_attack", final_attack}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 5);
  ASSERT_TRUE(state.character.LearnSkill(heal, 4));
  ASSERT_TRUE(state.character.LearnSkill(final_attack, 1));

  CombatParams params = ComputeCombatParams(state);
  ASSERT_EQ(params.attacks.size(), 2u);
  EXPECT_EQ(params.attacks[1].name, "Heal");
  // Four levels at a tenth of the HP pool each.
  EXPECT_DOUBLE_EQ(params.attacks[1].heal_fraction, 0.4);
  EXPECT_GT(params.attacks[0].damage_per_hit[0], 0.0);
  for (double damage : params.attacks[1].damage_per_hit) {
    EXPECT_DOUBLE_EQ(damage, 0.0);
  }
  EXPECT_TRUE(params.attacks[1].final_attack_damage.empty());
  EXPECT_FALSE(params.attacks[0].final_attack_damage.empty());
}

// Blizzard's passive: the same chance and damage as any other Final Attack, but
// tracked separately because it hits one enemy, not each of them. A wide attack
// gets no more of it than a narrow one.
TEST(ComputeCombatParamsTest, AFinalAttackCanStrikeOneEnemyOnly) {
  Skill wide;
  wide.set_name("Blizzard");
  wide.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(wide, JOB_ADVANCEMENT_SWORDMAN);
  wide.set_max_level(30);
  wide.set_base_delay_ms(900);
  wide.set_max_enemies(15);
  wide.mutable_base()->set_skill_pct(3.01);
  wide.set_final_attack_max_enemies(1);
  wide.mutable_base()->set_final_attack_chance(0.60);
  wide.mutable_base()->set_final_attack_pct(2.20);

  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}}, {{"blizzard", wide}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 1);
  ASSERT_TRUE(state.character.LearnSkill(wide, 1));

  CombatParams params = ComputeCombatParams(state);
  ASSERT_EQ(params.attacks.size(), 2u);
  const AttackOption& swing = params.attacks[1];
  ASSERT_EQ(swing.name, "Blizzard");
  // Nothing in the normal bucket; all of it in the single-enemy one.
  EXPECT_TRUE(swing.final_attack_damage.empty());
  EXPECT_TRUE(swing.final_attack_rolls.empty());
  ASSERT_EQ(swing.per_swing_final_attack_rolls.size(), 1u);
  EXPECT_NEAR(swing.per_swing_final_attack_rolls[0].chance, 0.60, 1e-9);
  EXPECT_EQ(swing.per_swing_final_attack_rolls[0].count, 1);
  EXPECT_GT(swing.per_swing_final_attack_rolls[0].damage[0], 0.0);
  EXPECT_EQ(swing.per_swing_final_attack_rolls[0].max_enemies, 1);
}

// Split Shot's shape: a buff that only grants a Final Attack. It needs the
// attack to carry a group tag, and it hits ten enemies behind an attack that
// hits one. Its tag is what tells the two attacks apart.
TEST(ComputeCombatParamsTest, ABuffCanGrantAFinalAttackWithItsOwnReach) {
  Skill snipe;
  snipe.set_name("Snipe");
  snipe.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(snipe, JOB_ADVANCEMENT_SWORDMAN);
  snipe.set_max_level(30);
  snipe.set_base_delay_ms(660);
  snipe.set_max_enemies(1);
  snipe.add_tags(SKILL_TAG_MARKSMANSHIP);
  snipe.mutable_base()->set_skill_pct(3.24);

  Skill sweep;
  sweep.set_name("High Speed Shot");
  sweep.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(sweep, JOB_ADVANCEMENT_SWORDMAN);
  sweep.set_max_level(30);
  sweep.set_base_delay_ms(660);
  sweep.set_max_enemies(12);
  sweep.mutable_base()->set_skill_pct(4.50);

  Skill split;
  split.set_name("Split Shot");
  split.set_kind(SKILL_KIND_ACTIVE);
  PlaceIn(split, JOB_ADVANCEMENT_SWORDMAN);
  split.set_max_level(30);
  split.set_base_delay_ms(120);
  split.set_follows_skill_tag(SKILL_TAG_MARKSMANSHIP);
  split.set_final_attack_max_enemies(10);
  split.mutable_buff()->set_duration_seconds(72.0);
  split.mutable_buff()->mutable_base()->set_final_attack_chance(1.0);
  split.mutable_buff()->mutable_base()->set_final_attack_pct(6.06);
  split.mutable_buff()->mutable_base()->set_final_attack_lines(5);

  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}},
                  {{"snipe", snipe}, {"sweep", sweep}, {"split", split}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 3);
  ASSERT_TRUE(state.character.LearnSkill(snipe, 1));
  ASSERT_TRUE(state.character.LearnSkill(sweep, 1));
  ASSERT_TRUE(state.character.LearnSkill(split, 1));

  CombatParams params = ComputeCombatParams(state);
  ASSERT_EQ(params.buffs.size(), 1u);
  // The buff isn't active in the plain set, so no attack triggers anything.
  for (const AttackOption& attack : params.attacks) {
    EXPECT_TRUE(attack.per_swing_final_attack_rolls.empty()) << attack.name;
  }
  const std::vector<AttackOption>& under = params.Attacks(1);
  const AttackOption* aimed = nullptr;
  const AttackOption* wide = nullptr;
  for (const AttackOption& attack : under) {
    if (attack.name == "Snipe") {
      aimed = &attack;
    } else if (attack.name == "High Speed Shot") {
      wide = &attack;
    }
  }
  ASSERT_NE(aimed, nullptr);
  ASSERT_NE(wide, nullptr);
  // Ten enemies behind an attack that hits one. The follow-up has its own
  // reach, which is why it's a count and not a flag.
  ASSERT_EQ(aimed->per_swing_final_attack_rolls.size(), 1u);
  EXPECT_EQ(aimed->per_swing_final_attack_rolls[0].max_enemies, 10);
  EXPECT_DOUBLE_EQ(aimed->per_swing_final_attack_rolls[0].chance, 1.0);
  // The attack without the group gets none of it.
  EXPECT_TRUE(wide->per_swing_final_attack_rolls.empty());
  EXPECT_TRUE(wide->final_attack_damage.empty());
}

// Jupiter Thunder's three effects on the fight: how fast it spends the stacks,
// the current reaching past the orb, and the stun it leaves. The stun boosts
// the character's other lightning skills, never itself.
TEST(ComputeCombatParamsTest, AStunLeavesAMarkTheOtherLightningCollects) {
  Skill crush;
  crush.set_name("Freezing Crush");
  crush.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(crush, JOB_ADVANCEMENT_SWORDMAN);
  crush.set_max_level(10);
  crush.set_freeze_stack_cap(5);
  crush.mutable_base()->set_crit_dmg_per_freeze_stack(0.001);

  Skill bolt;
  bolt.set_name("Chain Lightning");
  bolt.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(bolt, JOB_ADVANCEMENT_SWORDMAN);
  bolt.set_max_level(30);
  bolt.set_base_delay_ms(660);
  bolt.add_tags(SKILL_TAG_LIGHTNING);
  bolt.mutable_stun()->set_duration_seconds(4.0);
  bolt.mutable_stun()->set_chance(0.9);
  bolt.mutable_base()->set_skill_pct(1.33);

  Skill orb;
  orb.set_name("Jupiter Thunder");
  orb.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(orb, JOB_ADVANCEMENT_SWORDMAN);
  orb.set_max_level(30);
  orb.set_base_delay_ms(810);
  orb.add_tags(SKILL_TAG_LIGHTNING);
  orb.set_max_enemies(1);
  orb.set_lines(8);
  orb.set_freeze_lines_per_spend(5);
  orb.mutable_stun()->set_duration_seconds(4.0);
  orb.mutable_stun()->set_final_dmg_pct(0.12);
  orb.mutable_stun()->set_lifted_tag(SKILL_TAG_LIGHTNING);
  orb.mutable_base()->set_skill_pct(8.71);
  SwingHit* current = orb.add_extra_hit();
  current->set_label("Electric Current");
  current->set_lines(4);
  current->set_max_enemies(2);
  current->mutable_base()->set_skill_pct(5.13);

  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}},
                  {{"freezing_crush", crush},
                   {"chain_lightning", bolt},
                   {"jupiter_thunder", orb}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 3);
  ASSERT_TRUE(state.character.LearnSkill(crush, 1));
  ASSERT_TRUE(state.character.LearnSkill(bolt, 1));
  ASSERT_TRUE(state.character.LearnSkill(orb, 1));

  CombatParams params = ComputeCombatParams(state);
  const AttackOption* shock = nullptr;
  const AttackOption* chain = nullptr;
  for (const AttackOption& attack : params.attacks) {
    if (attack.name == "Jupiter Thunder") {
      shock = &attack;
    } else if (attack.name == "Chain Lightning") {
      chain = &attack;
    }
  }
  ASSERT_NE(shock, nullptr);
  ASSERT_NE(chain, nullptr);

  // The orb's stun gives the bonus and Chain Lightning collects it. The bolt's
  // own stun gives nothing, so it doesn't replace the orb.
  EXPECT_GT(shock->stun_seconds, 0.0);
  EXPECT_DOUBLE_EQ(shock->stun_lift_pct, 0.12);
  EXPECT_DOUBLE_EQ(shock->stun_chance, 1.0);  // none stated: certain
  EXPECT_FALSE(shock->collects_stun_lift);
  EXPECT_TRUE(chain->collects_stun_lift);
  EXPECT_GT(chain->stun_seconds, 0.0);
  EXPECT_DOUBLE_EQ(chain->stun_chance, 0.9);
  EXPECT_DOUBLE_EQ(chain->stun_lift_pct, 0.0);

  // One stack spent per five lines, while the plain lightning attack spends per
  // line.
  EXPECT_EQ(shock->freeze_lines_per_spend, 5);
  EXPECT_EQ(chain->freeze_lines_per_spend, 1);

  // The current is tracked separately, reaching two enemies where the orb
  // reaches one, and isn't part of the orb's damage to its own target.
  EXPECT_EQ(shock->max_enemies, 1);
  EXPECT_EQ(shock->wide_hit_enemies, 2);
  ASSERT_FALSE(shock->wide_hit_damage.empty());
  EXPECT_GT(shock->wide_hit_damage[0], 0.0);
  ASSERT_EQ(shock->wide_hit_groups.size(), 1u);
  EXPECT_EQ(shock->wide_hit_groups[0].rolls.lines, 4);
  EXPECT_TRUE(chain->wide_hit_damage.empty());
}

// Spirit of Snow's shape: a summon on a cooldown, which is a buff with a pulse.
// Its blizzard is ice whoever cast it, so it builds freeze stacks just like the
// character's own ice attack.
TEST(ComputeCombatParamsTest, ABuffsPulseStrikesWithItsSkillsElement) {
  Skill crush;
  crush.set_name("Freezing Crush");
  crush.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(crush, JOB_ADVANCEMENT_SWORDMAN);
  crush.set_max_level(10);
  crush.set_freeze_stack_cap(5);
  crush.mutable_base()->set_crit_dmg_per_freeze_stack(0.001);

  Skill spirit;
  spirit.set_name("Spirit of Snow");
  spirit.set_kind(SKILL_KIND_ACTIVE);
  PlaceIn(spirit, JOB_ADVANCEMENT_SWORDMAN);
  spirit.set_max_level(30);
  spirit.add_tags(SKILL_TAG_ICE);
  spirit.set_freeze_seconds(8.0);
  spirit.mutable_buff()->set_duration_seconds(30.0);
  BuffPulse* blizzard = spirit.mutable_buff()->mutable_pulse();
  blizzard->set_label("Blizzard");
  blizzard->set_cast_interval_seconds(3.0);
  blizzard->set_lines(12);
  blizzard->set_max_enemies(10);
  blizzard->mutable_base()->set_skill_pct(8.16);

  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}},
                  {{"freezing_crush", crush}, {"spirit_of_snow", spirit}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 2);
  ASSERT_TRUE(state.character.LearnSkill(crush, 1));
  ASSERT_TRUE(state.character.LearnSkill(spirit, 1));

  CombatParams params = ComputeCombatParams(state);
  ASSERT_EQ(params.auto_attacks.size(), 1u);
  const AttackOption& blast = params.auto_attacks[0];
  EXPECT_EQ(blast.name, "Spirit of Snow");
  // One stack per line, and the skill's eight seconds of ice, both read from
  // the skill the pulse belongs to instead of from the pulse.
  EXPECT_EQ(blast.freeze_build, 12);
  EXPECT_EQ(blast.freeze_build_alone, 0);
  EXPECT_DOUBLE_EQ(blast.freeze_seconds,
                   8.0 * GameSpeedFactor(state.character.proto().level()));
  // It never spends the stacks; no summon does.
  EXPECT_FALSE(blast.freeze_spends);
}

// A skill that sets its own stack count replaces stack-per-line entirely:
// Spirit of Snow gives 3 to a lone enemy and 1 to each in a crowd, where twelve
// lines would otherwise give twelve.
TEST(ComputeCombatParamsTest, ASkillCanStateTheFreezeStacksItLeaves) {
  Skill crush;
  crush.set_name("Freezing Crush");
  crush.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(crush, JOB_ADVANCEMENT_SWORDMAN);
  crush.set_max_level(10);
  crush.set_freeze_stack_cap(5);
  crush.mutable_base()->set_crit_dmg_per_freeze_stack(0.001);

  Skill spirit;
  spirit.set_name("Spirit of Snow");
  spirit.set_kind(SKILL_KIND_ACTIVE);
  PlaceIn(spirit, JOB_ADVANCEMENT_SWORDMAN);
  spirit.set_max_level(30);
  spirit.add_tags(SKILL_TAG_ICE);
  spirit.set_freeze_seconds(8.0);
  spirit.mutable_freeze_build()->set_alone(3);
  spirit.mutable_freeze_build()->set_crowd(1);
  spirit.mutable_buff()->set_duration_seconds(30.0);
  BuffPulse* blizzard = spirit.mutable_buff()->mutable_pulse();
  blizzard->set_label("Blizzard");
  blizzard->set_cast_interval_seconds(3.0);
  blizzard->set_lines(12);
  blizzard->set_max_enemies(10);
  blizzard->mutable_base()->set_skill_pct(8.16);

  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}},
                  {{"freezing_crush", crush}, {"spirit_of_snow", spirit}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 2);
  ASSERT_TRUE(state.character.LearnSkill(crush, 1));
  ASSERT_TRUE(state.character.LearnSkill(spirit, 1));

  CombatParams params = ComputeCombatParams(state);
  ASSERT_EQ(params.auto_attacks.size(), 1u);
  EXPECT_EQ(params.auto_attacks[0].freeze_build, 1);
  EXPECT_EQ(params.auto_attacks[0].freeze_build_alone, 3);
}

// Frost Ark's shock follows the orb the character left behind as well as the
// bolts. A summon triggers a Final Attack only when the granting skill says it
// follows an own clock.
TEST(ComputeCombatParamsTest, AFinalAttackCanFollowASummonsOwnClock) {
  Skill bolt;
  bolt.set_name("Chain Lightning");
  bolt.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(bolt, JOB_ADVANCEMENT_SWORDMAN);
  bolt.set_max_level(30);
  bolt.set_base_delay_ms(660);
  bolt.set_max_enemies(6);
  bolt.add_tags(SKILL_TAG_LIGHTNING);
  bolt.mutable_base()->set_skill_pct(1.33);

  Skill orb;
  orb.set_name("Thunder Sphere");
  orb.set_kind(SKILL_KIND_AUTO_ATTACK);
  PlaceIn(orb, JOB_ADVANCEMENT_SWORDMAN);
  orb.set_max_level(20);
  orb.set_max_enemies(6);
  orb.set_cast_interval_seconds(1.8);
  orb.add_tags(SKILL_TAG_LIGHTNING);
  orb.mutable_base()->set_skill_pct(2.01);

  Skill ark;
  ark.set_name("Frost Ark");
  ark.set_kind(SKILL_KIND_ACTIVE);
  PlaceIn(ark, JOB_ADVANCEMENT_SWORDMAN);
  ark.set_max_level(30);
  ark.set_base_delay_ms(120);
  ark.set_follows_skill_tag(SKILL_TAG_LIGHTNING);
  ark.set_follows_own_clock(true);
  ark.set_final_attack_max_enemies(15);
  ark.mutable_buff()->set_duration_seconds(20.0);
  ark.mutable_buff()->mutable_base()->set_final_attack_chance(1.0);
  ark.mutable_buff()->mutable_base()->set_final_attack_pct(1.82);
  ark.mutable_buff()->mutable_base()->set_final_attack_lines(5);

  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}},
                  {{"bolt", bolt}, {"orb", orb}, {"ark", ark}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 3);
  ASSERT_TRUE(state.character.LearnSkill(bolt, 1));
  ASSERT_TRUE(state.character.LearnSkill(orb, 1));
  ASSERT_TRUE(state.character.LearnSkill(ark, 1));

  CombatParams params = ComputeCombatParams(state);
  ASSERT_EQ(params.buffs.size(), 1u);
  ASSERT_EQ(params.AutoAttacks(1).size(), 1u);
  const AttackOption& summoned = params.AutoAttacks(1)[0];
  EXPECT_EQ(summoned.name, "Thunder Sphere");
  // The key point: the orb triggers the ark, over the ark's own number of
  // enemies.
  ASSERT_EQ(summoned.per_swing_final_attack_rolls.size(), 1u);
  EXPECT_EQ(summoned.per_swing_final_attack_rolls[0].max_enemies, 15);
  EXPECT_DOUBLE_EQ(summoned.per_swing_final_attack_rolls[0].chance, 1.0);
  // The character's own lightning attack still triggers it too.
  const AttackOption* swung = nullptr;
  for (const AttackOption& attack : params.Attacks(1)) {
    if (attack.name == "Chain Lightning") {
      swung = &attack;
    }
  }
  ASSERT_NE(swung, nullptr);
  EXPECT_EQ(swung->per_swing_final_attack_rolls.size(), 1u);

  // Without the flag, the orb triggers nothing like any other summon, and the
  // attack is unchanged.
  ark.set_follows_own_clock(false);
  GameState plain({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}},
                  {{"bolt", bolt}, {"orb", orb}, {"ark", ark}});
  plain.current_map = "field";
  EquipSword(plain);
  GrantFirstJobSp(plain, 3);
  ASSERT_TRUE(plain.character.LearnSkill(bolt, 1));
  ASSERT_TRUE(plain.character.LearnSkill(orb, 1));
  ASSERT_TRUE(plain.character.LearnSkill(ark, 1));

  CombatParams bare = ComputeCombatParams(plain);
  ASSERT_EQ(bare.AutoAttacks(1).size(), 1u);
  EXPECT_TRUE(bare.AutoAttacks(1)[0].per_swing_final_attack_rolls.empty());
  for (const AttackOption& attack : bare.Attacks(1)) {
    if (attack.name == "Chain Lightning") {
      EXPECT_EQ(attack.per_swing_final_attack_rolls.size(), 1u);
    }
  }
}

// A Night Lord's mark throws three stars, where an Assassin's throws two. The
// strikes are kept separate instead of merged into one percentage, so each
// rolls its own crit, and three are worth three times one.
TEST(ComputeCombatParamsTest, AFinalAttackLandsItsOwnStrikes) {
  Skill mark;
  mark.set_name("Night Lord's Mark");
  mark.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(mark, JOB_ADVANCEMENT_SWORDMAN);
  mark.set_max_level(10);
  mark.mutable_base()->set_final_attack_chance(0.42);
  mark.mutable_base()->set_final_attack_pct(2.10);

  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}}, {{"mark", mark}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 1);
  ASSERT_TRUE(state.character.LearnSkill(mark, 1));
  CombatParams single = ComputeCombatParams(state);
  ASSERT_FALSE(single.attacks[0].final_attack_damage.empty());
  double one = single.attacks[0].final_attack_damage[0];

  mark.mutable_base()->set_final_attack_lines(3);
  state.MutateSkills([&](auto& skills) { skills["mark"] = mark; });
  CombatParams params = ComputeCombatParams(state);
  const AttackOption& poke = params.attacks[0];
  EXPECT_NEAR(poke.final_attack_damage[0], one * 3.0, 1e-9);
  ASSERT_EQ(poke.final_attack_rolls.size(), 1u);
  // Three strikes but one roll: a single chance decides whether all three land.
  EXPECT_EQ(poke.final_attack_rolls[0].count, 1);
  EXPECT_DOUBLE_EQ(poke.final_attack_damage[0],
                   poke.final_attack_rolls[0].damage[0] * 0.42);
}

// Angel Ray's shape: an attack that heals as it lands. The recovery belongs to
// that attack, so it goes on the option, not the character. A Bishop using Big
// Bang instead heals nothing.
TEST(ComputeCombatParamsTest, AnAttacksRecoveryRidesItsOwnSwing) {
  Skill ray;
  ray.set_name("Angel Ray");
  ray.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(ray, JOB_ADVANCEMENT_SWORDMAN);
  ray.set_max_level(30);
  ray.set_base_delay_ms(660);
  ray.mutable_base()->set_skill_pct(0.80);
  ray.mutable_base()->set_hp_recover_pct(0.03);
  ray.mutable_per_level()->set_hp_recover_pct(0.01);

  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}}, {{"angel_ray", ray}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 3);
  ASSERT_TRUE(state.character.LearnSkill(ray, 3));

  CombatParams params = ComputeCombatParams(state);
  ASSERT_EQ(params.attacks.size(), 2u);
  EXPECT_EQ(params.attacks[1].name, "Angel Ray");
  EXPECT_DOUBLE_EQ(params.attacks[1].hp_recover_pct, 0.05);
  // The basic attack beside it heals nothing, and neither does the character:
  // the skill's recovery stays on its own attack.
  EXPECT_DOUBLE_EQ(params.attacks[0].hp_recover_pct, 0.0);
  EXPECT_DOUBLE_EQ(params.hp_recover_pct, 0.0);
}

// A cast with no effect would cost a turn and give nothing, so it isn't
// offered.
TEST(ComputeCombatParamsTest, ACastWithNothingBehindItIsNoOption) {
  Skill shout;
  shout.set_name("Shout");
  shout.set_kind(SKILL_KIND_ACTIVE);
  PlaceIn(shout, JOB_ADVANCEMENT_SWORDMAN);
  shout.set_max_level(10);
  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}}, {{"shout", shout}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 1);
  ASSERT_TRUE(state.character.LearnSkill(shout, 1));

  CombatParams params = ComputeCombatParams(state);
  ASSERT_EQ(params.attacks.size(), 1u);
  EXPECT_EQ(params.attacks[0].name, "Attack");
}

// A cooldown is a duration like any other here, so the pace scaling stretches
// it along with the attacks.
TEST(ComputeCombatParamsTest, ACooldownStretchesWithEverythingElse) {
  Skill burst;
  burst.set_name("Burst");
  burst.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(burst, JOB_ADVANCEMENT_SWORDMAN);
  burst.set_max_level(20);
  burst.set_base_delay_ms(720);
  burst.set_cooldown_seconds(4.0);
  burst.mutable_base()->set_skill_pct(1.83);
  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}}, {{"burst", burst}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 1);
  ASSERT_TRUE(state.character.LearnSkill(burst, 1));

  CombatParams params = ComputeCombatParams(state);
  ASSERT_EQ(params.attacks.size(), 2u);
  EXPECT_DOUBLE_EQ(params.attacks[0].cooldown_seconds, 0.0);
  EXPECT_DOUBLE_EQ(params.attacks[1].cooldown_seconds,
                   4.0 * GameSpeedFactor(state.character.proto().level()));
}

// GMS sets the attack delay per skill, so two skills with the same weapon can
// attack at different speeds. The weapon's attack speed stage scales both
// alike.
TEST(ComputeCombatParamsTest, EachSwingTakesItsOwnSkillsTime) {
  Skill slow;
  slow.set_name("Slow Swing");
  slow.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(slow, JOB_ADVANCEMENT_SWORDMAN);
  slow.set_max_level(20);
  slow.set_base_delay_ms(1200);
  slow.mutable_base()->set_skill_pct(1.83);
  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}}, {{"slow_swing", slow}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 1);
  ASSERT_TRUE(state.character.LearnSkill(slow, 1));

  CombatParams params = ComputeCombatParams(state);
  ASSERT_EQ(params.attacks.size(), 2u);
  // The basic attack uses the default delay; the skill uses its own, longer
  // one.
  EXPECT_DOUBLE_EQ(
      params.attacks[0].swing_seconds,
      SwingIntervalSeconds(kDefaultSwingDelayMs, ATTACK_SPEED_AVERAGE) *
          GameSpeedFactor(state.character.proto().level()));
  EXPECT_DOUBLE_EQ(params.attacks[1].swing_seconds,
                   SwingIntervalSeconds(1200, ATTACK_SPEED_AVERAGE) *
                       GameSpeedFactor(state.character.proto().level()));
}

// A key-down skill fires at its stated rate however fast the weapon is. That's
// the point of the flag: attack speed has no effect on it.
TEST(ComputeCombatParamsTest, AFixedDelaySwingIgnoresTheAttackSpeedStage) {
  Skill blaster;
  blaster.set_name("Arrow Blaster");
  blaster.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(blaster, JOB_ADVANCEMENT_SWORDMAN);
  blaster.set_max_level(20);
  blaster.set_base_delay_ms(120);
  blaster.set_fixed_delay(true);
  blaster.mutable_base()->set_skill_pct(1.24);

  // The same character and skill with the slowest weapon and the fastest.
  double at_stage[2] = {0.0, 0.0};
  AttackSpeed speeds[2] = {ATTACK_SPEED_SLOWER, ATTACK_SPEED_FASTEST_3};
  for (int i = 0; i < 2; ++i) {
    GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                    {{"field", TwoSnailMap()}}, {{"arrow_blaster", blaster}});
    state.current_map = "field";
    EquipSwordAt(state, speeds[i]);
    GrantFirstJobSp(state, 1);
    ASSERT_TRUE(state.character.LearnSkill(blaster, 1));
    CombatParams params = ComputeCombatParams(state);
    ASSERT_EQ(params.attacks.size(), 2u);
    at_stage[i] = params.attacks[1].swing_seconds;
    // The basic attack beside it still follows the weapon, so the two weapons
    // really do differ. Only the skill stays the same.
    EXPECT_DOUBLE_EQ(params.attacks[1].swing_seconds,
                     0.120 * GameSpeedFactor(state.character.proto().level()));
  }
  EXPECT_DOUBLE_EQ(at_stage[0], at_stage[1]);
}

// An attack GMS lets the player use mid-attack plays no cast animation, so the
// animation in the data isn't what it costs, and a faster weapon has nothing to
// shorten. See Skill.waives_cast.
TEST(ComputeCombatParamsTest, AWaivedCastCostsThePressAndIgnoresTheWeapon) {
  Skill formation;
  formation.set_name("Slash Shadow Formation");
  formation.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(formation, JOB_ADVANCEMENT_SWORDMAN);
  formation.set_max_level(30);
  formation.set_base_delay_ms(600);
  formation.set_waives_cast(true);
  formation.mutable_base()->set_skill_pct(7.33);

  double at_stage[2] = {0.0, 0.0};
  AttackSpeed speeds[2] = {ATTACK_SPEED_SLOWER, ATTACK_SPEED_FASTEST_3};
  for (int i = 0; i < 2; ++i) {
    GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                    {{"field", TwoSnailMap()}}, {{"formation", formation}});
    state.current_map = "field";
    EquipSwordAt(state, speeds[i]);
    GrantFirstJobSp(state, 1);
    ASSERT_TRUE(state.character.LearnSkill(formation, 1));
    CombatParams params = ComputeCombatParams(state);
    ASSERT_EQ(params.attacks.size(), 2u);
    at_stage[i] = params.attacks[1].swing_seconds;
    // Just the key press, not the 600ms of frames still in the data.
    EXPECT_DOUBLE_EQ(at_stage[i],
                     0.120 * GameSpeedFactor(state.character.proto().level()));
  }
  EXPECT_DOUBLE_EQ(at_stage[0], at_stage[1]);
}

TEST(ComputeCombatParamsTest, AnOrdinarySwingStillAnswersToTheWeapon) {
  Skill wind;
  wind.set_name("Wind Arrow");
  wind.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(wind, JOB_ADVANCEMENT_SWORDMAN);
  wind.set_max_level(20);
  wind.set_base_delay_ms(810);
  wind.mutable_base()->set_skill_pct(0.83);

  double at_stage[2] = {0.0, 0.0};
  AttackSpeed speeds[2] = {ATTACK_SPEED_SLOWER, ATTACK_SPEED_FASTEST_3};
  for (int i = 0; i < 2; ++i) {
    GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                    {{"field", TwoSnailMap()}}, {{"wind_arrow", wind}});
    state.current_map = "field";
    EquipSwordAt(state, speeds[i]);
    GrantFirstJobSp(state, 1);
    ASSERT_TRUE(state.character.LearnSkill(wind, 1));
    at_stage[i] = ComputeCombatParams(state).attacks[1].swing_seconds;
  }
  EXPECT_GT(at_stage[0], at_stage[1]);
}

// The magician exception to the test above: GMS casts at the unscaled stage
// whatever the staff's speed. Speed boosts still apply on top, as
// AttackSpeedPassiveShortensTheSwing checks.
TEST(ComputeCombatParamsTest, AMagiciansSwingIgnoresTheWeaponsStage) {
  double at_stage[2] = {0.0, 0.0};
  AttackSpeed speeds[2] = {ATTACK_SPEED_SLOWER, ATTACK_SPEED_FASTEST_3};
  for (int i = 0; i < 2; ++i) {
    GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                    {{"field", TwoSnailMap()}});
    state.current_map = "field";
    EquipSwordAt(state, speeds[i]);
    state.character.AdvanceJob(JOB_MAGICIAN);
    at_stage[i] = ComputeCombatParams(state).attacks.front().swing_seconds;
    EXPECT_DOUBLE_EQ(
        at_stage[i],
        SwingIntervalSeconds(kDefaultSwingDelayMs, kUnscaledAttackSpeedStage) *
            GameSpeedFactor(state.character.proto().level()));
  }
  EXPECT_DOUBLE_EQ(at_stage[0], at_stage[1]);
}

// A skill that fires on its own clock isn't one of the attacks the fight picks
// between. It happens alongside them.
TEST(ComputeCombatParamsTest, AutoAttackSkillsLandOnTheirOwnList) {
  Skill evil_eye;
  evil_eye.set_name("Evil Eye Shock");
  evil_eye.set_kind(SKILL_KIND_AUTO_ATTACK);
  PlaceIn(evil_eye, JOB_ADVANCEMENT_SWORDMAN);
  evil_eye.set_max_level(10);
  evil_eye.set_max_enemies(10);
  evil_eye.set_cast_interval_seconds(12.0);
  evil_eye.mutable_base()->set_skill_pct(1.23);
  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}}, {{"evil_eye_shock", evil_eye}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 1);
  ASSERT_TRUE(state.character.LearnSkill(evil_eye, 1));

  CombatParams params = ComputeCombatParams(state);
  EXPECT_EQ(params.attacks.size(), 1u);  // only the basic attack
  ASSERT_EQ(params.auto_attacks.size(), 1u);
  EXPECT_EQ(params.auto_attacks[0].name, "Evil Eye Shock");
  EXPECT_EQ(params.auto_attacks[0].max_enemies, 10);
  EXPECT_GT(params.auto_attacks[0].damage_per_hit[0], 0.0);
  // Stretched by the pace scaling, like every other duration here.
  EXPECT_DOUBLE_EQ(params.auto_attacks[0].interval_seconds,
                   12.0 * GameSpeedFactor(state.character.proto().level()));
}

// An own-clock part keeps its parent's name, and boosts match by name, so a
// boost reaches both the volley and the turret. GMS aims Hurricane - Reinforce
// and Gritty Gust at both halves of Arrow Blaster.
TEST(ComputeCombatParamsTest, ABoostReachesBothHalvesOfTheSkillItNames) {
  Skill blaster;
  blaster.set_name("Arrow Blaster");
  blaster.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(blaster, JOB_ADVANCEMENT_SWORDMAN);
  blaster.set_max_level(20);
  blaster.set_max_enemies(4);
  blaster.mutable_base()->set_skill_pct(1.24);
  AutoMode* turret = blaster.add_auto_mode();
  turret->set_label("Turret");
  turret->set_cast_interval_seconds(0.21);
  turret->set_max_enemies(4);
  turret->mutable_base()->set_skill_pct(0.66);

  Skill hyper;
  hyper.set_name("Gritty Gust");
  hyper.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(hyper, JOB_ADVANCEMENT_SWORDMAN);
  hyper.set_max_level(1);
  SkillBoost* boost = hyper.add_boost();
  boost->set_skill_name("Arrow Blaster");
  boost->mutable_effect()->set_skill_pct(0.90);

  GameState bare({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                 {{"field", TwoSnailMap()}}, {{"blaster", blaster}});
  bare.current_map = "field";
  EquipSword(bare);
  GrantFirstJobSp(bare, 1);
  ASSERT_TRUE(bare.character.LearnSkill(blaster, 1));

  GameState boosted({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                    {{"field", TwoSnailMap()}},
                    {{"blaster", blaster}, {"hyper", hyper}});
  boosted.current_map = "field";
  EquipSword(boosted);
  GrantFirstJobSp(boosted, 2);
  ASSERT_TRUE(boosted.character.LearnSkill(blaster, 1));
  ASSERT_TRUE(boosted.character.LearnSkill(hyper, 1));

  CombatParams before = ComputeCombatParams(bare);
  CombatParams after = ComputeCombatParams(boosted);
  // The volley: 124% to 214%, so the attack is worth just under twice as much.
  ASSERT_EQ(before.attacks.size(), 2u);
  ASSERT_EQ(after.attacks.size(), 2u);
  EXPECT_NEAR(
      after.attacks[1].damage_per_hit[0] / before.attacks[1].damage_per_hit[0],
      2.14 / 1.24, 1e-6);
  // The turret behind it: 66% to 156%, from the same boost.
  ASSERT_EQ(before.auto_attacks.size(), 1u);
  ASSERT_EQ(after.auto_attacks.size(), 1u);
  EXPECT_NEAR(after.auto_attacks[0].damage_per_hit[0] /
                  before.auto_attacks[0].damage_per_hit[0],
              1.56 / 0.66, 1e-6);
}

// A Mastery core's rebuilt attack supersedes the original and keeps what
// boosted it, as GMS's HEXA skills keep their Hyper passives and V boost: one
// more enemy here. Without inherits_boosts the rebuilt swing gets none of it.
TEST(ComputeCombatParamsTest, AMasteryCoreKeepsTheBoostsOfWhatItSupersedes) {
  for (bool inherits : {true, false}) {
    SCOPED_TRACE(inherits);
    Skill swing;
    swing.set_name("Raging Blow");
    swing.set_kind(SKILL_KIND_ATTACK);
    PlaceIn(swing, JOB_ADVANCEMENT_SWORDMAN);
    swing.set_max_level(1);
    swing.set_max_enemies(4);
    swing.mutable_base()->set_skill_pct(1.24);

    Skill hyper;
    hyper.set_name("Raging Blow - Extra Target");
    hyper.set_kind(SKILL_KIND_PASSIVE);
    PlaceIn(hyper, JOB_ADVANCEMENT_SWORDMAN);
    hyper.set_max_level(1);
    SkillBoost* boost = hyper.add_boost();
    boost->set_skill_name("Raging Blow");
    boost->set_max_enemies(1);

    Skill core;
    core.set_name("HEXA Raging Blow");
    core.set_kind(SKILL_KIND_ATTACK);
    PlaceIn(core, JOB_ADVANCEMENT_HERO_VI);
    core.set_hexa_node(HEXA_NODE_KIND_MASTERY);
    core.set_max_level(kHexaNodeMaxLevel);
    core.set_max_enemies(8);
    core.mutable_base()->set_skill_pct(3.50);
    core.set_supersedes_skill_name("Raging Blow");
    core.set_inherits_boosts(inherits);

    GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                    {{"field", TwoSnailMap()}},
                    {{"swing", swing}, {"hyper", hyper}, {"core", core}});
    state.current_map = "field";
    EquipSword(state);
    GrantFirstJobSp(state, 2);
    ASSERT_TRUE(state.character.LearnSkill(swing, 1));
    ASSERT_TRUE(state.character.LearnSkill(hyper, 1));
    while (state.character.proto().job_stage() < kSixthJobStage) {
      state.character.AdvanceJob(JOB_HERO);
    }
    const HexaPrice price = HexaNodePrice(HEXA_NODE_KIND_MASTERY, 0, 1);
    state.character.AddSolErdaEnergy(price.energy);
    state.character.AddSolErdaFragments(price.fragments);
    ASSERT_TRUE(state.character.LearnSkill(core, 1));

    CombatParams params = ComputeCombatParams(state);
    int found = 0;
    for (const AttackOption& attack : params.attacks) {
      EXPECT_NE(attack.name, "Raging Blow") << "superseded";
      if (attack.name == "HEXA Raging Blow") {
        ++found;
        EXPECT_EQ(attack.max_enemies, inherits ? 9 : 8);
      }
    }
    EXPECT_EQ(found, 1);
  }
}

// A boost node gives damage from level 1, one more enemy at 20 and ignored
// defence at 40. A real node, not a passive: it belongs to no book, so every
// check has to consult the matrix.
TEST(ComputeCombatParamsTest, ABoostNodePaysEachTierAtItsOwnLevel) {
  Skill swing;
  swing.set_name("Raging Blow");
  swing.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(swing, JOB_ADVANCEMENT_SWORDMAN);
  swing.set_max_level(20);
  swing.set_max_enemies(4);
  swing.mutable_base()->set_skill_pct(1.24);

  Skill node;
  node.set_name("Raging Blow Boost");
  node.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(node, JOB_ADVANCEMENT_SWORDMAN);
  node.set_v_node(V_NODE_KIND_BOOST);
  node.set_max_level(MaxVNodeLevel(V_NODE_KIND_BOOST));
  SkillBoost* damage = node.add_boost();
  damage->set_skill_name("Raging Blow");
  damage->mutable_effect()->set_final_dmg_pct(0.02);
  damage->mutable_effect_per_level()->set_final_dmg_pct(0.02);
  SkillBoost* reach = node.add_boost();
  reach->set_skill_name("Raging Blow");
  reach->set_min_level(20);
  reach->set_max_enemies(1);

  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}},
                  {{"swing", swing}, {"node", node}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 1);
  while (state.character.proto().job_stage() < kFifthJobStage) {
    state.character.AdvanceJob(state.character.proto().job());
  }
  state.character.AddVPoints(VNodeCost(V_NODE_KIND_BOOST, 0, 20));
  ASSERT_TRUE(state.character.LearnSkill(swing, 1));

  CombatParams bare = ComputeCombatParams(state);
  ASSERT_TRUE(state.character.LearnSkill(node, 19));
  CombatParams under = ComputeCombatParams(state);
  EXPECT_EQ(under.attacks[1].max_enemies, 4);
  // 38% final damage at 19, which is all the node gives so far.
  EXPECT_NEAR(
      under.attacks[1].damage_per_hit[0] / bare.attacks[1].damage_per_hit[0],
      1.38, 1e-6);

  ASSERT_TRUE(state.character.LearnSkill(node, 1));
  CombatParams over = ComputeCombatParams(state);
  EXPECT_EQ(over.attacks[1].max_enemies, 5);
  EXPECT_NEAR(
      over.attacks[1].damage_per_hit[0] / bare.attacks[1].damage_per_hit[0],
      1.40, 1e-6);
}

// Revenge of the Evil Eye's shape: one skill that fires on its own clock and
// has two more clocks behind it, each hitting a different number of enemies.
// That's why they can't be merged into one attack.
TEST(ComputeCombatParamsTest, ASkillCanCarrySeveralOwnClockHalves) {
  Skill revenge;
  revenge.set_name("Revenge of the Evil Eye");
  revenge.set_kind(SKILL_KIND_AUTO_ATTACK);
  PlaceIn(revenge, JOB_ADVANCEMENT_SWORDMAN);
  revenge.set_max_level(30);
  revenge.set_max_enemies(10);
  revenge.set_cast_interval_seconds(5.0);
  revenge.mutable_base()->set_skill_pct(1.35);
  AutoMode* shock = revenge.add_auto_mode();
  shock->set_label("Evil Eye Shock III");
  shock->set_cast_interval_seconds(10.0);
  shock->set_max_enemies(10);
  shock->mutable_base()->set_skill_pct(3.40);
  AutoMode* auras = revenge.add_auto_mode();
  auras->set_label("Dark Auras");
  auras->set_cast_interval_seconds(10.0);
  auras->set_max_enemies(3);
  auras->mutable_base()->set_skill_pct(2.20);

  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}}, {{"revenge", revenge}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 1);
  ASSERT_TRUE(state.character.LearnSkill(revenge, 1));

  CombatParams params = ComputeCombatParams(state);
  EXPECT_EQ(params.attacks.size(), 1u);  // only the basic attack
  ASSERT_EQ(params.auto_attacks.size(), 3u);
  // The two extra parts are built first, then the skill's own clock. Each keeps
  // its own reach and period.
  double factor = GameSpeedFactor(state.character.proto().level());
  EXPECT_EQ(params.auto_attacks[0].max_enemies, 10);
  EXPECT_EQ(params.auto_attacks[1].max_enemies, 3);
  EXPECT_EQ(params.auto_attacks[2].max_enemies, 10);
  EXPECT_DOUBLE_EQ(params.auto_attacks[0].interval_seconds, 10.0 * factor);
  EXPECT_DOUBLE_EQ(params.auto_attacks[1].interval_seconds, 10.0 * factor);
  EXPECT_DOUBLE_EQ(params.auto_attacks[2].interval_seconds, 5.0 * factor);
  // 340%, then 220%, then the skill's own 135%: each hits for its own damage,
  // not the parent's.
  EXPECT_GT(params.auto_attacks[0].damage_per_hit[0],
            params.auto_attacks[1].damage_per_hit[0]);
  EXPECT_GT(params.auto_attacks[1].damage_per_hit[0],
            params.auto_attacks[2].damage_per_hit[0]);
}

// Weapon Aura's shape: a passive that boosts the character and also has an
// own-clock part that attacks. The fight can't choose to use it, so the check
// that offers attacks must not decide whether its wave fires.
TEST(ComputeCombatParamsTest, APassiveStillFiresItsOwnClockHalf) {
  Skill aura;
  aura.set_name("Weapon Aura");
  aura.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(aura, JOB_ADVANCEMENT_SWORDMAN);
  aura.set_max_level(30);
  aura.mutable_base()->set_ied_pct(0.102);
  AutoMode* wave = aura.add_auto_mode();
  wave->set_label("Aura Wave");
  wave->set_cast_interval_seconds(5.0);
  wave->set_max_enemies(10);
  wave->set_lines(6);
  wave->mutable_base()->set_skill_pct(5.20);

  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}}, {{"aura", aura}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 1);
  ASSERT_TRUE(state.character.LearnSkill(aura, 1));

  CombatParams params = ComputeCombatParams(state);
  EXPECT_EQ(params.attacks.size(), 1u);  // a passive isn't an attack
  ASSERT_EQ(params.auto_attacks.size(), 1u);
  EXPECT_EQ(params.auto_attacks[0].max_enemies, 10);
  EXPECT_DOUBLE_EQ(params.auto_attacks[0].interval_seconds,
                   5.0 * GameSpeedFactor(state.character.proto().level()));
  EXPECT_EQ(params.auto_attacks[0].lines, 6);
}

// A timed buff needs its own damage table, because what it grants (ignoring a
// share of the monster's DEF) can't be applied to a damage number after it's
// computed.
TEST(ComputeCombatParamsTest, ABuffGetsADamageTableOfItsOwn) {
  Skill resonance;
  resonance.set_name("Dark Resonance");
  resonance.set_kind(SKILL_KIND_ACTIVE);
  PlaceIn(resonance, JOB_ADVANCEMENT_SWORDMAN);
  resonance.set_max_level(30);
  resonance.set_cooldown_seconds(70.0);
  Buff* buff = resonance.mutable_buff();
  buff->set_duration_seconds(30.0);
  buff->set_cooldown_reduction_seconds(0.35);
  buff->set_final_attack_triggers(140);
  buff->mutable_base()->set_final_dmg_pct(0.50);
  buff->mutable_base()->set_heal_pct(1.00);

  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}}, {{"dark_resonance", resonance}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 1);
  ASSERT_TRUE(state.character.LearnSkill(resonance, 1));

  CombatParams params = ComputeCombatParams(state);
  double factor = GameSpeedFactor(state.character.proto().level());
  ASSERT_EQ(params.buffs.size(), 1u);
  EXPECT_EQ(params.buffs[0].name, "Dark Resonance");
  // The base Buff Duration every character has lengthens it. The cooldown is
  // unchanged, which is the point of the stat.
  EXPECT_DOUBLE_EQ(params.buffs[0].duration_seconds,
                   30.0 * factor * (1.0 + kBaseBuffDuration));
  EXPECT_DOUBLE_EQ(params.buffs[0].cooldown_seconds, 70.0 * factor);
  EXPECT_DOUBLE_EQ(params.buffs[0].cooldown_reduction_seconds, 0.35 * factor);
  EXPECT_DOUBLE_EQ(params.buffs[0].heal_fraction, 1.00);
  // Presses, so game speed doesn't stretch it.
  EXPECT_EQ(params.buffs[0].final_attack_triggers, 140);

  // One table for the one buff combination, with the same attacks in the same
  // order, hitting half again as hard since the buff is 50% final damage.
  ASSERT_EQ(params.buffs.size(), 1u);
  ASSERT_EQ(params.Attacks(1).size(), params.attacks.size());
  EXPECT_NEAR(params.Attacks(1)[0].damage_per_hit[0],
              1.5 * params.attacks[0].damage_per_hit[0], 1e-9);
  // An out-of-range index returns the character unbuffed, never reads past the
  // end.
  EXPECT_DOUBLE_EQ(params.Attacks(0)[0].damage_per_hit[0],
                   params.attacks[0].damage_per_hit[0]);
  EXPECT_DOUBLE_EQ(params.Attacks(7)[0].damage_per_hit[0],
                   params.attacks[0].damage_per_hit[0]);
}

// Epic Adventure's shape: one buff over the whole party, cast in turn. The
// caster's own cooldown is unchanged. What shortens is the time they spend
// without it, because a partner's cast covers them too.
TEST(ComputeCombatParamsTest, APartySharedBuffComesRoundOncePerHolder) {
  Skill epic;
  epic.set_name("Epic Adventure");
  epic.set_kind(SKILL_KIND_ACTIVE);
  PlaceIn(epic, JOB_ADVANCEMENT_SWORDMAN);
  epic.set_max_level(1);
  epic.set_base_delay_ms(900);
  epic.set_cooldown_seconds(120.0);
  Buff* buff = epic.mutable_buff();
  buff->set_duration_seconds(60.0);
  buff->set_party_shared(true);
  buff->mutable_base()->set_damage_pct(0.10);

  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}}, {{"epic_adventure", epic}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 1);
  ASSERT_TRUE(state.character.LearnSkill(epic, 1));
  double factor = GameSpeedFactor(state.character.proto().level());

  ASSERT_EQ(ComputeCombatParams(state).buffs.size(), 1u);
  EXPECT_DOUBLE_EQ(ComputeCombatParams(state).buffs[0].cooldown_seconds,
                   120.0 * factor);

  // A partner with it takes every other turn, so it's up twice as often.
  std::mt19937 rng(1);
  Character ally = state.character.proto();
  state.party.emplace_back(rng, ally);
  EXPECT_DOUBLE_EQ(ComputeCombatParams(state).buffs[0].cooldown_seconds,
                   60.0 * factor);

  // A partner who never learned it covers nobody.
  ally.mutable_skill_levels()->clear();
  state.party.emplace_back(rng, ally);
  EXPECT_DOUBLE_EQ(ComputeCombatParams(state).buffs[0].cooldown_seconds,
                   60.0 * factor);
}

// Holy Magic Shell's shape: one shell over the caster and the party alike, so
// both sides of the buff have the same number of blocks, at the level of
// whoever cast it.
TEST(ComputeCombatParamsTest, AShellReachesTheCasterAndThePartyAlike) {
  Skill shell;
  shell.set_name("Holy Magic Shell");
  shell.set_kind(SKILL_KIND_ACTIVE);
  PlaceIn(shell, JOB_ADVANCEMENT_SWORDMAN);
  shell.set_max_level(20);
  shell.set_base_delay_ms(120);
  shell.set_cooldown_seconds(90.0);
  Buff* buff = shell.mutable_buff();
  buff->set_duration_seconds(10.25);
  buff->set_duration_seconds_per_level(0.25);
  buff->mutable_base()->set_heal_pct(0.31);
  buff->mutable_ally_base()->set_heal_pct(0.31);
  buff->mutable_shield()->set_party(true);
  buff->mutable_shield()->set_hits(5.5);
  buff->mutable_shield()->set_hits_per_level(0.5);
  buff->mutable_shield()->set_boss_damage_taken_pct(0.10);

  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}}, {{"holy_magic_shell", shell}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 20);

  // A Priest in the party and none in the mirror: the shell reaches this
  // character as someone else's buff, at their level.
  std::mt19937 rng(1);
  Character ally = state.character.proto();
  (*ally.mutable_skill_levels())["Holy Magic Shell"] = 10;
  state.party.emplace_back(rng, ally);

  CombatParams params = ComputeCombatParams(state);
  ASSERT_EQ(params.buffs.size(), 1u);
  EXPECT_EQ(params.buffs[0].shield_hits, 10);
  EXPECT_DOUBLE_EQ(params.buffs[0].boss_damage_taken_pct, 0.10);
  EXPECT_NEAR(params.buffs[0].heal_fraction, 0.31, 1e-9);

  // A shell that isn't a party buff protects only its caster. Divine Shield is
  // the White Knight's own. See Shield.party.
  shell.mutable_buff()->mutable_shield()->set_party(false);
  state.MutateSkills([&](auto& skills) { skills["holy_magic_shell"] = shell; });
  params = ComputeCombatParams(state);
  ASSERT_EQ(params.buffs.size(), 1u);
  EXPECT_EQ(params.buffs[0].shield_hits, 0);
  shell.mutable_buff()->mutable_shield()->set_party(true);
  state.MutateSkills([&](auto& skills) { skills["holy_magic_shell"] = shell; });
  params = ComputeCombatParams(state);

  // Learning it themselves puts the shell on their own clock instead.
  ASSERT_TRUE(state.character.LearnSkill(shell, 20));
  params = ComputeCombatParams(state);
  // One shell, not two: a party grant never doubles up on someone who already
  // has the skill.
  ASSERT_EQ(params.buffs.size(), 1u);
  EXPECT_EQ(params.buffs[0].shield_hits, 15);
  EXPECT_DOUBLE_EQ(params.buffs[0].boss_damage_taken_pct, 0.10);
  EXPECT_NEAR(params.buffs[0].heal_fraction, 0.31, 1e-9);
}

// Holy Magic Shell's three hypers are read from the caster's book, so a party
// member's hypers improve the shell they cast, not the one cast over them.
TEST(ComputeCombatParamsTest, ABoostDeepensTheShellItNames) {
  Skill shell;
  shell.set_name("Holy Magic Shell");
  shell.set_kind(SKILL_KIND_ACTIVE);
  PlaceIn(shell, JOB_ADVANCEMENT_SWORDMAN);
  shell.set_max_level(20);
  shell.set_cooldown_seconds(90.0);
  Buff* buff = shell.mutable_buff();
  buff->set_duration_seconds(10.25);
  buff->set_duration_seconds_per_level(0.25);
  buff->mutable_ally_base()->set_heal_pct(0.31);
  buff->mutable_shield()->set_party(true);
  buff->mutable_shield()->set_hits(5.5);
  buff->mutable_shield()->set_hits_per_level(0.5);
  buff->mutable_shield()->set_boss_damage_taken_pct(0.10);

  Skill hyper;
  hyper.set_name("Holy Magic Shell - Extra Guard");
  hyper.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(hyper, JOB_ADVANCEMENT_SWORDMAN);
  hyper.set_max_level(1);
  SkillBoost* boost = hyper.add_boost();
  boost->set_skill_name("Holy Magic Shell");
  boost->set_shield_hits(2.0);
  boost->set_buff_duration_seconds(5.0);
  boost->set_shield_boss_damage_taken_pct(0.05);

  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}},
                  {{"holy_magic_shell", shell}, {"extra_guard", hyper}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 21);
  ASSERT_TRUE(state.character.LearnSkill(shell, 20));

  CombatParams before = ComputeCombatParams(state);
  ASSERT_EQ(before.buffs.size(), 1u);
  EXPECT_EQ(before.buffs[0].shield_hits, 15);
  // Scaled by pace like every duration here: 15 seconds at this level's pace,
  // plus the base Buff Duration.
  EXPECT_NEAR(before.buffs[0].duration_seconds,
              45.0 * (1.0 + kBaseBuffDuration), 1e-9);

  ASSERT_TRUE(state.character.LearnSkill(hyper, 1));
  CombatParams params = ComputeCombatParams(state);
  ASSERT_EQ(params.buffs.size(), 1u);
  EXPECT_EQ(params.buffs[0].shield_hits, 17);
  EXPECT_NEAR(params.buffs[0].duration_seconds,
              60.0 * (1.0 + kBaseBuffDuration), 1e-9);
  EXPECT_DOUBLE_EQ(params.buffs[0].boss_damage_taken_pct, 0.15);

  // The same shell cast by someone without the hyper: this character gets the
  // shell as its caster actually casts it.
  std::mt19937 rng(1);
  Character ally = state.character.proto();
  ally.mutable_skill_levels()->erase("Holy Magic Shell - Extra Guard");
  CharacterInstance bare(rng, ally);
  std::vector<CharacterInstance> party;
  party.push_back(std::move(bare));
  GameState other({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}},
                  {{"holy_magic_shell", shell}, {"extra_guard", hyper}});
  other.current_map = "field";
  EquipSword(other);
  other.party = std::move(party);
  CombatParams from_ally = ComputeCombatParams(other);
  ASSERT_EQ(from_ally.buffs.size(), 1u);
  EXPECT_EQ(from_ally.buffs[0].shield_hits, 15);
}

// A Vengeance form and the Benevolence skill it replaces share one row in the
// book. The toggle decides which of the two the fight is offered.
TEST(ComputeCombatParamsTest, AToggleSwapsWhichFormIsSwung) {
  Skill heal;
  heal.set_name("Heal");
  heal.set_kind(SKILL_KIND_ACTIVE);
  PlaceIn(heal, JOB_ADVANCEMENT_SWORDMAN);
  heal.set_max_level(10);
  heal.mutable_base()->set_heal_pct(0.10);
  heal.mutable_per_level()->set_heal_pct(0.10);

  Skill wrath;
  wrath.set_name("Angelic Wrath");
  wrath.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(wrath, JOB_ADVANCEMENT_SWORDMAN);
  wrath.set_max_level(10);
  wrath.set_max_enemies(6);
  wrath.set_lines(5);
  wrath.set_replaces_skill_name("Heal");
  wrath.set_toggle_skill_name("Righteously Indignant");
  wrath.mutable_base()->set_skill_pct(2.60);

  Skill toggle;
  toggle.set_name("Righteously Indignant");
  toggle.set_kind(SKILL_KIND_ACTIVE);
  PlaceIn(toggle, JOB_ADVANCEMENT_SWORDMAN);
  toggle.set_max_level(1);
  toggle.set_toggle(true);

  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}},
                  {{"heal", heal}, {"wrath", wrath}, {"toggle", toggle}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 11);
  ASSERT_TRUE(state.character.LearnSkill(heal, 10));
  ASSERT_TRUE(state.character.LearnSkill(toggle, 1));

  CombatParams off = ComputeCombatParams(state);
  ASSERT_EQ(off.attacks.size(), 2u);
  EXPECT_EQ(off.attacks[1].name, "Heal");

  ASSERT_TRUE(state.character.ToggleSkill(toggle));
  CombatParams on = ComputeCombatParams(state);
  ASSERT_EQ(on.attacks.size(), 2u);
  EXPECT_EQ(on.attacks[1].name, "Angelic Wrath")
      << "and it swings at the level Heal was bought to";
  EXPECT_GT(on.attacks[1].damage_per_hit[0], 0.0);
}

// Smokescreen's shape: an ally's buff covers this character on the caster's
// cooldown and at the caster's level. It never changes a damage table; it can
// only reduce damage taken.
TEST(ComputeCombatParamsTest, APartysBuffComesInOnItsCastersClock) {
  Skill smoke;
  smoke.set_name("Smokescreen");
  smoke.set_kind(SKILL_KIND_ACTIVE);
  PlaceIn(smoke, JOB_ADVANCEMENT_SWORDMAN);
  smoke.set_max_level(10);
  smoke.set_base_delay_ms(720);
  smoke.set_cooldown_seconds(120.0);
  Buff* buff = smoke.mutable_buff();
  buff->set_duration_seconds(30.0);
  buff->mutable_base()->set_damage_taken_pct(0.01);
  buff->mutable_per_level()->set_damage_taken_pct(0.01);
  buff->mutable_ally_base()->set_damage_taken_pct(0.01);
  buff->mutable_ally_per_level()->set_damage_taken_pct(0.01);

  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}}, {{"smokescreen", smoke}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 0);
  double factor = GameSpeedFactor(state.character.proto().level());
  EXPECT_TRUE(ComputeCombatParams(state).buffs.empty());

  // The party member has it; the character these params are for doesn't.
  std::mt19937 rng(1);
  Character ally = state.character.proto();
  (*ally.mutable_skill_levels())["Smokescreen"] = 8;
  state.party.emplace_back(rng, ally);

  CombatParams params = ComputeCombatParams(state);
  ASSERT_EQ(params.buffs.size(), 1u);
  EXPECT_EQ(params.buffs[0].name, "Smokescreen");
  EXPECT_DOUBLE_EQ(params.buffs[0].duration_seconds,
                   30.0 * factor * (1.0 + kBaseBuffDuration));
  EXPECT_DOUBLE_EQ(params.buffs[0].cooldown_seconds, 120.0 * factor);
  // The caster's level, not the reader's: eight points is 8% off each hit.
  EXPECT_NEAR(params.buffs[0].damage_taken_pct, 0.08, 1e-9);
  // It gets its own damage table, just like the character's own buffs, since a
  // party buff may grant more than damage reduction.
  EXPECT_EQ(params.buffs.size(), 1u);
  EXPECT_NE(params.Window(1), nullptr);
}

// A party buff's duration comes from its caster: the caster's Buff Duration
// lengthens it, and the reader's doesn't.
TEST(ComputeCombatParamsTest, APartysBuffTakesItsCastersBuffDuration) {
  Skill smoke;
  smoke.set_name("Smokescreen");
  smoke.set_kind(SKILL_KIND_ACTIVE);
  PlaceIn(smoke, JOB_ADVANCEMENT_SWORDMAN);
  smoke.set_max_level(10);
  smoke.set_cooldown_seconds(120.0);
  Buff* buff = smoke.mutable_buff();
  buff->set_duration_seconds(30.0);
  buff->mutable_ally_base()->set_damage_taken_pct(0.01);
  buff->mutable_ally_per_level()->set_damage_taken_pct(0.01);

  Skill mastery;
  mastery.set_name("Buff Mastery");
  mastery.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(mastery, JOB_ADVANCEMENT_SWORDMAN);
  mastery.set_max_level(10);
  mastery.mutable_base()->set_buff_duration_pct(0.05);
  mastery.mutable_per_level()->set_buff_duration_pct(0.05);

  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}},
                  {{"smokescreen", smoke}, {"buff_mastery", mastery}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 18);
  double factor = GameSpeedFactor(state.character.proto().level());

  // The ally has both: their fifty percent, on top of the base every character
  // has, lengthens the 30s cloud.
  std::mt19937 rng(1);
  Character ally = state.character.proto();
  (*ally.mutable_skill_levels())["Smokescreen"] = 8;
  (*ally.mutable_skill_levels())["Buff Mastery"] = 10;
  state.party.emplace_back(rng, ally);

  CombatParams params = ComputeCombatParams(state);
  ASSERT_EQ(params.buffs.size(), 1u);
  EXPECT_DOUBLE_EQ(params.buffs[0].duration_seconds,
                   30.0 * (1.50 + kBaseBuffDuration) * factor);
  // The cooldown is unchanged, as for one's own buff.
  EXPECT_DOUBLE_EQ(params.buffs[0].cooldown_seconds, 120.0 * factor);

  // The reader's own Buff Duration doesn't affect someone else's cast.
  ASSERT_TRUE(state.character.LearnSkill(mastery, 10));
  params = ComputeCombatParams(state);
  ASSERT_EQ(params.buffs.size(), 1u);
  EXPECT_DOUBLE_EQ(params.buffs[0].duration_seconds,
                   30.0 * (1.50 + kBaseBuffDuration) * factor);
}

// Buff Mastery lengthens the buff without changing the cooldown: the buff lasts
// longer but doesn't come back sooner.
TEST(ComputeCombatParamsTest, BuffDurationLengthensTheBuffAndNotTheWait) {
  Skill resonance;
  resonance.set_name("Dark Resonance");
  resonance.set_kind(SKILL_KIND_ACTIVE);
  PlaceIn(resonance, JOB_ADVANCEMENT_SWORDMAN);
  resonance.set_max_level(30);
  resonance.set_cooldown_seconds(70.0);
  Buff* buff = resonance.mutable_buff();
  buff->set_duration_seconds(30.0);
  buff->mutable_base()->set_final_dmg_pct(0.50);

  Skill mastery;
  mastery.set_name("Buff Mastery");
  mastery.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(mastery, JOB_ADVANCEMENT_SWORDMAN);
  mastery.set_max_level(10);
  mastery.mutable_base()->set_buff_duration_pct(0.05);
  mastery.mutable_per_level()->set_buff_duration_pct(0.05);

  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}},
                  {{"dark_resonance", resonance}, {"buff_mastery", mastery}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 11);
  ASSERT_TRUE(state.character.LearnSkill(resonance, 1));
  ASSERT_TRUE(state.character.LearnSkill(mastery, 10));

  CombatParams params = ComputeCombatParams(state);
  double factor = GameSpeedFactor(state.character.proto().level());
  ASSERT_EQ(params.buffs.size(), 1u);
  EXPECT_DOUBLE_EQ(params.buffs[0].duration_seconds,
                   30.0 * (1.50 + kBaseBuffDuration) * factor);
  EXPECT_DOUBLE_EQ(params.buffs[0].cooldown_seconds, 70.0 * factor);
}

// A shedding buff runs as one window per stage: three timers from one cast,
// ending ten seconds apart, each granting one stage. Only the first is charged
// the cast time, since one press starts them all.
TEST(ComputeCombatParamsTest, ASheddingBuffRunsOneWindowPerStage) {
  Skill overdrive;
  overdrive.set_name("Arcane Overdrive");
  overdrive.set_kind(SKILL_KIND_ACTIVE);
  PlaceIn(overdrive, JOB_ADVANCEMENT_SWORDMAN);
  overdrive.set_max_level(30);
  overdrive.set_base_delay_ms(120);
  overdrive.set_cooldown_seconds(120.0);
  Buff* buff = overdrive.mutable_buff();
  buff->set_duration_seconds(30.0);
  buff->set_stages(3);
  buff->set_stage_interval_seconds(10.0);
  buff->mutable_base()->set_final_dmg_pct(0.07);

  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}},
                  {{"arcane_overdrive", overdrive}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 1);
  ASSERT_TRUE(state.character.LearnSkill(overdrive, 1));

  CombatParams params = ComputeCombatParams(state);
  double factor = GameSpeedFactor(state.character.proto().level());
  ASSERT_EQ(params.buffs.size(), 3u);
  EXPECT_DOUBLE_EQ(params.buffs[0].duration_seconds, 10.0 * factor);
  EXPECT_DOUBLE_EQ(params.buffs[1].duration_seconds, 20.0 * factor);
  EXPECT_DOUBLE_EQ(params.buffs[2].duration_seconds, 30.0 * factor);
  for (const BuffOption& stage : params.buffs) {
    EXPECT_EQ(stage.name, "Arcane Overdrive");
    EXPECT_DOUBLE_EQ(stage.cooldown_seconds, 120.0 * factor);
  }
  EXPECT_GT(params.buffs[0].cast_seconds, 0.0);
  EXPECT_DOUBLE_EQ(params.buffs[1].cast_seconds, 0.0);
  EXPECT_DOUBLE_EQ(params.buffs[2].cast_seconds, 0.0);

  // All three active is three stages of the bonus; the last stage alone is one.
  EXPECT_GT(params.Attacks(0b111).front().damage_per_hit.front(),
            params.Attacks(0b100).front().damage_per_hit.front());
  EXPECT_GT(params.Attacks(0b100).front().damage_per_hit.front(),
            params.attacks.front().damage_per_hit.front());
}

// A buff shorter than its stages ends them all when it ends: level 1 Arcane
// Overdrive lasts 15 seconds, so its second and third stages both end there
// instead of outlasting the buff.
TEST(ComputeCombatParamsTest, ASheddingBuffNeverOutlastsItsDuration) {
  Skill overdrive;
  overdrive.set_name("Arcane Overdrive");
  overdrive.set_kind(SKILL_KIND_ACTIVE);
  PlaceIn(overdrive, JOB_ADVANCEMENT_SWORDMAN);
  overdrive.set_max_level(30);
  overdrive.set_base_delay_ms(120);
  overdrive.set_cooldown_seconds(120.0);
  Buff* buff = overdrive.mutable_buff();
  buff->set_duration_seconds(15.0);
  buff->set_stages(3);
  buff->set_stage_interval_seconds(10.0);
  buff->mutable_base()->set_final_dmg_pct(0.07);

  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}},
                  {{"arcane_overdrive", overdrive}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 1);
  ASSERT_TRUE(state.character.LearnSkill(overdrive, 1));

  CombatParams params = ComputeCombatParams(state);
  double factor = GameSpeedFactor(state.character.proto().level());
  ASSERT_EQ(params.buffs.size(), 3u);
  // The stage interval isn't a duration and isn't lengthened. The cap on the
  // last two stages is, so they stop at the buff's own length plus the base.
  EXPECT_DOUBLE_EQ(params.buffs[0].duration_seconds, 10.0 * factor);
  EXPECT_DOUBLE_EQ(params.buffs[1].duration_seconds,
                   15.0 * (1.0 + kBaseBuffDuration) * factor);
  EXPECT_DOUBLE_EQ(params.buffs[2].duration_seconds,
                   15.0 * (1.0 + kBaseBuffDuration) * factor);
}

// HEXA Arcane Overdrive's shape: 21% final damage for the first 15 seconds,
// then 7% for the rest. Two windows from one cast, and while the opening is up
// it grants in place of the buff's own levers, never on top of them.
TEST(ComputeCombatParamsTest, AnOpeningGrantsInPlaceOfTheBuffForItsSeconds) {
  Skill overdrive;
  overdrive.set_name("HEXA Arcane Overdrive");
  overdrive.set_kind(SKILL_KIND_ACTIVE);
  PlaceIn(overdrive, JOB_ADVANCEMENT_SWORDMAN);
  overdrive.set_max_level(30);
  overdrive.set_base_delay_ms(120);
  overdrive.set_cooldown_seconds(120.0);
  Buff* buff = overdrive.mutable_buff();
  buff->set_duration_seconds(60.0);
  buff->mutable_base()->set_final_dmg_pct(0.07);
  buff->mutable_opening()->set_seconds(15.0);
  buff->mutable_opening()->mutable_base()->set_final_dmg_pct(0.21);

  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}},
                  {{"arcane_overdrive", overdrive}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 1);
  ASSERT_TRUE(state.character.LearnSkill(overdrive, 1));

  CombatParams params = ComputeCombatParams(state);
  double factor = GameSpeedFactor(state.character.proto().level());
  ASSERT_EQ(params.buffs.size(), 2u);
  // The opening isn't lengthened by Buff Duration; the buff itself is.
  EXPECT_DOUBLE_EQ(params.buffs[0].duration_seconds, 15.0 * factor);
  EXPECT_DOUBLE_EQ(params.buffs[1].duration_seconds,
                   60.0 * (1.0 + kBaseBuffDuration) * factor);
  EXPECT_GT(params.buffs[0].cast_seconds, 0.0);
  EXPECT_DOUBLE_EQ(params.buffs[1].cast_seconds, 0.0);

  double bare = params.attacks.front().damage_per_hit.front();
  EXPECT_NEAR(params.Attacks(0b11).front().damage_per_hit.front() / bare, 1.21,
              1e-9);
  EXPECT_NEAR(params.Attacks(0b10).front().damage_per_hit.front() / bare, 1.07,
              1e-9);
}

// HEXA Fury of the Wild's shape: the opening and the bird both wait on the
// buff, and the bird's timer starts once the opening's eight half-second ticks
// are spent.
TEST(ComputeCombatParamsTest, ABuffsOwnPulseWaitsForItsOpening) {
  Skill fury;
  fury.set_name("HEXA Fury of the Wild");
  fury.set_kind(SKILL_KIND_ACTIVE);
  PlaceIn(fury, JOB_ADVANCEMENT_SWORDMAN);
  fury.set_max_level(30);
  fury.set_base_delay_ms(120);
  fury.set_cooldown_seconds(120.0);
  Buff* buff = fury.mutable_buff();
  buff->set_duration_seconds(40.0);
  BuffPulse* flames = buff->mutable_opening_pulse();
  flames->set_cast_interval_seconds(0.5);
  flames->set_max_pulses(8);
  flames->set_lines(8);
  flames->set_max_enemies(15);
  flames->mutable_base()->set_skill_pct(6.54);
  BuffPulse* bird = buff->mutable_pulse();
  bird->set_cast_interval_seconds(3.42);
  bird->set_lines(11);
  bird->set_max_enemies(10);
  bird->mutable_base()->set_skill_pct(8.44);

  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}}, {{"fury", fury}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 1);
  ASSERT_TRUE(state.character.LearnSkill(fury, 1));

  CombatParams params = ComputeCombatParams(state);
  double factor = GameSpeedFactor(state.character.proto().level());
  ASSERT_EQ(params.auto_attacks.size(), 2u);
  const AttackOption& opening = params.auto_attacks[0];
  const AttackOption& own = params.auto_attacks[1];
  EXPECT_EQ(opening.max_enemies, 15);
  EXPECT_EQ(opening.max_pulses, 8);
  EXPECT_DOUBLE_EQ(opening.start_delay_seconds, 0.0);
  EXPECT_EQ(own.max_enemies, 10);
  EXPECT_DOUBLE_EQ(own.interval_seconds, 3.42 * factor);
  EXPECT_DOUBLE_EQ(own.start_delay_seconds, 4.0 * factor);
  EXPECT_EQ(opening.needs_buff, 0);
  EXPECT_EQ(own.needs_buff, 0);
}

// GMS marks every 5th job skill notIncBuffDuration, so Buff Duration doesn't
// apply to the V Matrix: the same book lengthens an ordinary buff but not a
// node's.
TEST(ComputeCombatParamsTest, BuffDurationSkipsAVNode) {
  Skill node;
  node.set_name("Arcane Overdrive");
  node.set_kind(SKILL_KIND_ACTIVE);
  PlaceIn(node, JOB_ADVANCEMENT_COMMON);
  node.set_v_node(V_NODE_KIND_COMMON);
  node.set_max_level(MaxVNodeLevel(V_NODE_KIND_COMMON));
  node.set_cooldown_seconds(120.0);
  node.mutable_buff()->set_duration_seconds(30.0);
  node.mutable_buff()->mutable_base()->set_final_dmg_pct(0.20);

  Skill mastery;
  mastery.set_name("Buff Mastery");
  mastery.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(mastery, JOB_ADVANCEMENT_SWORDMAN);
  mastery.set_max_level(10);
  mastery.mutable_base()->set_buff_duration_pct(0.05);
  mastery.mutable_per_level()->set_buff_duration_pct(0.05);

  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}},
                  {{"arcane_overdrive", node}, {"buff_mastery", mastery}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 11);
  while (state.character.proto().job_stage() < kFifthJobStage) {
    state.character.AdvanceJob(state.character.proto().job());
  }
  state.character.AddVPoints(VNodeCost(V_NODE_KIND_COMMON, 0, 1));
  ASSERT_TRUE(state.character.LearnSkill(node, 1));
  ASSERT_TRUE(state.character.LearnSkill(mastery, 10));

  CombatParams params = ComputeCombatParams(state);
  double factor = GameSpeedFactor(state.character.proto().level());
  ASSERT_EQ(params.buffs.size(), 1u);
  EXPECT_DOUBLE_EQ(params.buffs[0].duration_seconds, 30.0 * factor);
}

// GMS marks the HEXA nodes notIncBuffDuration too (HEXA Arcane Overdrive,
// 500001021), so a node's buff keeps its own length under Buff Duration.
TEST(ComputeCombatParamsTest, BuffDurationSkipsAHexaNode) {
  Skill node;
  node.set_name("HEXA Arcane Overdrive");
  node.set_kind(SKILL_KIND_ACTIVE);
  PlaceIn(node, JOB_ADVANCEMENT_HERO_VI);
  node.set_hexa_node(HEXA_NODE_KIND_ARCHETYPE);
  node.set_max_level(kHexaNodeMaxLevel);
  node.set_cooldown_seconds(120.0);
  node.mutable_buff()->set_duration_seconds(30.0);
  node.mutable_buff()->mutable_base()->set_final_dmg_pct(0.20);

  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}}, {{"arcane_overdrive", node}});
  state.current_map = "field";
  EquipSword(state);
  while (state.character.proto().job_stage() < kSixthJobStage) {
    state.character.AdvanceJob(JOB_HERO);
  }
  const HexaPrice price = HexaNodePrice(HEXA_NODE_KIND_ARCHETYPE, 0, 1);
  state.character.AddSolErdaEnergy(price.energy);
  state.character.AddSolErdaFragments(price.fragments);
  ASSERT_TRUE(state.character.LearnSkill(node, 1));

  CombatParams params = ComputeCombatParams(state);
  double factor = GameSpeedFactor(state.character.proto().level());
  ASSERT_EQ(params.buffs.size(), 1u);
  EXPECT_DOUBLE_EQ(params.buffs[0].duration_seconds, 30.0 * factor);
}

// Flame Sweep's shape: the attack leaves a burn on what it hit, priced on its
// own multiplier and given its own slot. Nothing on its own clock leaves one,
// so a summon marks nothing.
TEST(ComputeCombatParamsTest, ASwingCanLeaveABurn) {
  Skill sweep;
  sweep.set_name("Flame Sweep");
  sweep.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(sweep, JOB_ADVANCEMENT_SWORDMAN);
  sweep.set_max_level(30);
  sweep.set_base_delay_ms(780);
  sweep.set_max_enemies(8);
  sweep.set_lines(7);
  sweep.mutable_base()->set_skill_pct(2.00);
  Dot* burn = sweep.mutable_dot();
  burn->set_interval_seconds(1.0);
  burn->set_duration_seconds(5.0);
  burn->set_lines(1);
  burn->mutable_base()->set_skill_pct(2.40);

  Skill summon;
  summon.set_name("Ifrit");
  summon.set_kind(SKILL_KIND_AUTO_ATTACK);
  PlaceIn(summon, JOB_ADVANCEMENT_SWORDMAN);
  summon.set_max_level(20);
  summon.set_max_enemies(3);
  summon.set_cast_interval_seconds(3.0);
  summon.mutable_base()->set_skill_pct(4.30);
  *summon.mutable_dot() = *burn;

  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}},
                  {{"flame_sweep", sweep}, {"ifrit", summon}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 13);
  ASSERT_TRUE(state.character.LearnSkill(sweep, 1));
  ASSERT_TRUE(state.character.LearnSkill(summon, 1));

  CombatParams params = ComputeCombatParams(state);
  double factor = GameSpeedFactor(state.character.proto().level());
  ASSERT_EQ(params.attacks.size(), 2u);
  const AttackOption& swing = params.attacks[1];
  ASSERT_EQ(swing.name, "Flame Sweep");
  ASSERT_EQ(swing.dots.size(), 1u);
  EXPECT_EQ(swing.dots[0].slot, 0);
  ASSERT_EQ(swing.dots[0].damage.size(), 1u);
  EXPECT_DOUBLE_EQ(swing.dots[0].interval_seconds, 1.0 * factor);
  EXPECT_DOUBLE_EQ(swing.dots[0].duration_seconds, 5.0 * factor);
  // Neither was set, so it always applies and burns once.
  EXPECT_DOUBLE_EQ(swing.dots[0].chance, 1.0);
  EXPECT_EQ(swing.dots[0].max_stacks, 1);
  // One line at 240% against the attack's seven at 200%: the burn is priced on
  // its own multiplier, not as a share of the strike that caused it.
  EXPECT_NEAR(swing.dots[0].damage[0] / (swing.damage_per_hit[0] / 7.0), 1.2,
              0.02);

  // A summon leaves the character's poison, not the burn its own skill defines.
  // It writes its own slot, so the two burns never overwrite each other.
  ASSERT_EQ(params.auto_attacks.size(), 1u);
  EXPECT_EQ(params.auto_attacks[0].name, "Ifrit");
  ASSERT_EQ(params.auto_attacks[0].dots.size(), 1u);
  EXPECT_EQ(params.auto_attacks[0].dots[0].slot, 1);

  // A poison is rolled for and stacks, following GMS's ladder: two stacks
  // through level 5, three through 11, four at 12. Checked one level at a time,
  // because a step this shallow is exactly what floors wrongly.
  burn->set_chance(0.32);
  burn->set_chance_per_level(0.02);
  burn->set_max_stacks(2.1666667);
  burn->set_max_stacks_per_level(0.1666667);
  *sweep.mutable_dot() = *burn;
  state.MutateSkills([&](auto& skills) { skills["flame_sweep"] = sweep; });
  const int kStacksAt[12] = {2, 2, 2, 2, 2, 3, 3, 3, 3, 3, 3, 4};
  for (int level = 1; level <= 12; ++level) {
    if (level > 1) {
      ASSERT_TRUE(state.character.LearnSkill(sweep, 1));
    }
    CombatParams at = ComputeCombatParams(state);
    ASSERT_EQ(at.attacks[1].dots.size(), 1u);
    EXPECT_NEAR(at.attacks[1].dots[0].chance, 0.30 + 0.02 * level, 1e-9)
        << "level " << level;
    EXPECT_EQ(at.attacks[1].dots[0].max_stacks, kStacksAt[level - 1])
        << "level " << level;
  }
}

// A poison on the claw belongs to the character: every attack writes the same
// slot, or a monster would carry a poison per attack. The skill's own burn
// takes a slot after it.
TEST(ComputeCombatParamsTest, APassivesBurnRidesEverySwing) {
  Skill venom;
  venom.set_name("Venom");
  venom.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(venom, JOB_ADVANCEMENT_SWORDMAN);
  venom.set_max_level(10);
  Dot* poison = venom.mutable_dot();
  poison->set_interval_seconds(1.0);
  poison->set_duration_seconds(6.0);
  poison->set_chance(0.12);
  poison->set_chance_per_level(0.02);
  poison->mutable_base()->set_skill_pct(0.54);
  poison->mutable_per_level()->set_skill_pct(0.04);

  Skill raid;
  raid.set_name("Sudden Raid");
  raid.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(raid, JOB_ADVANCEMENT_SWORDMAN);
  raid.set_max_level(30);
  raid.set_base_delay_ms(900);
  raid.mutable_base()->set_skill_pct(3.49);
  Dot* own = raid.mutable_dot();
  own->set_interval_seconds(1.0);
  own->set_duration_seconds(10.0);
  own->mutable_base()->set_skill_pct(0.94);
  raid.mutable_wound()->set_max_stacks(3);
  raid.mutable_wound()->mutable_form()->mutable_base()->set_skill_pct(6.0);

  Skill greater;
  greater.set_name("Greater Raid");
  greater.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(greater, JOB_ADVANCEMENT_SWORDMAN);
  greater.set_max_level(20);
  EmpoweredForm* form = greater.add_empowered_form();
  form->set_skill_name("Sudden Raid");
  form->set_casts_per_trigger(4);
  form->set_max_enemies(1);
  form->set_lines(1);
  form->mutable_base()->set_skill_pct(5.0);

  GameState state(
      {}, {}, {}, {{"snail", MakeMob("Snail", 15)}}, {{"field", TwoSnailMap()}},
      {{"venom", venom}, {"sudden_raid", raid}, {"greater_raid", greater}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 12);
  ASSERT_TRUE(state.character.LearnSkill(venom, 10));
  ASSERT_TRUE(state.character.LearnSkill(raid, 1));
  ASSERT_TRUE(state.character.LearnSkill(greater, 1));

  CombatParams params = ComputeCombatParams(state);
  ASSERT_EQ(params.attacks.size(), 2u);
  // The basic attack carries the poison too, since it's on the claw, not a
  // skill.
  ASSERT_EQ(params.attacks[0].dots.size(), 1u);
  EXPECT_EQ(params.attacks[0].dots[0].slot, 0);
  EXPECT_NEAR(params.attacks[0].dots[0].chance, 0.30, 1e-9);
  const AttackOption& swing = params.attacks[1];
  ASSERT_EQ(swing.dots.size(), 2u);
  EXPECT_EQ(swing.dots[0].slot, 0);
  EXPECT_EQ(swing.dots[1].slot, 1);
  // The same poison whichever attack applied it, priced from the bare stats,
  // not from the attack that carried it.
  EXPECT_DOUBLE_EQ(swing.dots[0].damage[0],
                   params.attacks[0].dots[0].damage[0]);
  EXPECT_DOUBLE_EQ(swing.dots[1].chance, 1.0);
  EXPECT_GT(swing.dots[1].damage[0], swing.dots[0].damage[0]);
  // The forms that take the swing's place light it too.
  for (const std::shared_ptr<const AttackOption>& form :
       {swing.empowered, swing.wound_form}) {
    ASSERT_NE(form, nullptr);
    ASSERT_FALSE(form->dots.empty());
    EXPECT_EQ(form->dots[0].slot, 0);
  }
}

// Mist Eruption's half: a boost to the burn a skill leaves. The burn already
// gets the attack's boosts through its stats; only its multiplier is its own.
TEST(ComputeCombatParamsTest, ABoostCanLiftTheNamedSkillsBurn) {
  Skill venom;
  venom.set_name("Venom");
  venom.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(venom, JOB_ADVANCEMENT_SWORDMAN);
  venom.set_max_level(10);
  Dot* poison = venom.mutable_dot();
  poison->set_interval_seconds(1.0);
  poison->set_duration_seconds(6.0);
  poison->mutable_base()->set_skill_pct(0.54);

  Skill mist;
  mist.set_name("Poison Mist");
  mist.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(mist, JOB_ADVANCEMENT_SWORDMAN);
  mist.set_max_level(20);
  mist.set_base_delay_ms(660);
  mist.set_max_enemies(6);
  mist.mutable_base()->set_skill_pct(0.50);
  Dot* fog = mist.mutable_dot();
  fog->set_interval_seconds(1.0);
  fog->set_duration_seconds(9.6);
  fog->set_lines(1);
  fog->mutable_base()->set_skill_pct(2.40);

  // A second burn, so a boost naming one can't be mistaken for boosting all of
  // them.
  Skill haze;
  haze.set_name("Flame Haze");
  haze.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(haze, JOB_ADVANCEMENT_SWORDMAN);
  haze.set_max_level(20);
  haze.set_base_delay_ms(660);
  haze.mutable_base()->set_skill_pct(1.60);
  *haze.mutable_dot() = *fog;

  Skill eruption;
  eruption.set_name("Mist Eruption");
  eruption.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(eruption, JOB_ADVANCEMENT_SWORDMAN);
  eruption.set_max_level(20);
  SkillBoost* boost = eruption.add_boost();
  boost->set_skill_name("Poison Mist");
  boost->set_dot_skill_pct(0.315);
  boost->set_dot_skill_pct_per_level(0.015);
  // The burn's other half is its duration. This is Poison Mist - Aftermath's.
  boost->set_dot_duration_seconds(6.0);

  Mob snail = MakeMob("Snail", 15);
  std::map<std::string, Skill> book = {
      {"venom", venom}, {"poison_mist", mist}, {"flame_haze", haze}};
  GameState bare({}, {}, {}, {{"snail", snail}}, {{"field", TwoSnailMap()}},
                 book);
  bare.current_map = "field";
  EquipSword(bare);
  GrantFirstJobSp(bare, 22);
  ASSERT_TRUE(bare.character.LearnSkill(venom, 10));
  ASSERT_TRUE(bare.character.LearnSkill(mist, 1));
  ASSERT_TRUE(bare.character.LearnSkill(haze, 1));

  book["mist_eruption"] = eruption;
  GameState lifted({}, {}, {}, {{"snail", snail}}, {{"field", TwoSnailMap()}},
                   book);
  lifted.current_map = "field";
  EquipSword(lifted);
  GrantFirstJobSp(lifted, 42);
  ASSERT_TRUE(lifted.character.LearnSkill(venom, 10));
  ASSERT_TRUE(lifted.character.LearnSkill(mist, 1));
  ASSERT_TRUE(lifted.character.LearnSkill(haze, 1));
  ASSERT_TRUE(lifted.character.LearnSkill(eruption, 20));

  CombatParams plain = ComputeCombatParams(bare);
  CombatParams paid = ComputeCombatParams(lifted);
  const AttackOption* bare_mist = FindAttack(plain, "Poison Mist");
  const AttackOption* paid_mist = FindAttack(paid, "Poison Mist");
  ASSERT_NE(bare_mist, nullptr);
  ASSERT_NE(paid_mist, nullptr);
  // The character's poison first, then the skill's own burn.
  ASSERT_EQ(bare_mist->dots.size(), 2u);
  ASSERT_EQ(paid_mist->dots.size(), 2u);
  // 240% + 60 points at Mist Eruption 20, a quarter more per tick.
  EXPECT_NEAR(paid_mist->dots[1].damage[0] / bare_mist->dots[1].damage[0],
              3.00 / 2.40, 1e-6);
  // And six seconds longer, on top of the mist's 9.6.
  EXPECT_NEAR(
      paid_mist->dots[1].duration_seconds / bare_mist->dots[1].duration_seconds,
      15.6 / 9.6, 1e-6);
  // The strike that lays the mist is unchanged; the bonus names the burn.
  EXPECT_NEAR(paid_mist->damage_per_hit[0], bare_mist->damage_per_hit[0], 1e-9);
  // So is the poison on the claw, which belongs to the character, not the
  // skill, and so is the other skill's burn.
  EXPECT_NEAR(paid_mist->dots[0].damage[0], bare_mist->dots[0].damage[0], 1e-9);
  const AttackOption* bare_haze = FindAttack(plain, "Flame Haze");
  const AttackOption* paid_haze = FindAttack(paid, "Flame Haze");
  ASSERT_NE(bare_haze, nullptr);
  ASSERT_NE(paid_haze, nullptr);
  ASSERT_EQ(paid_haze->dots.size(), 2u);
  EXPECT_NEAR(paid_haze->dots[1].damage[0], bare_haze->dots[1].damage[0], 1e-9);
  EXPECT_NEAR(paid_haze->dots[1].duration_seconds,
              bare_haze->dots[1].duration_seconds, 1e-9);
  EXPECT_NEAR(paid_mist->dots[0].duration_seconds,
              bare_mist->dots[0].duration_seconds, 1e-9);
}

// Megiddo Flame's shape: the attack is thrown as scattered strikes, and the
// fight reads the strike count and the reduction a repeat hit takes. The damage
// chain doesn't know about it, since every strike is the same attack.
TEST(ComputeCombatParamsTest, AScatteredSwingCarriesItsStrikesAndItsCut) {
  Skill megiddo;
  megiddo.set_name("Megiddo Flame");
  megiddo.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(megiddo, JOB_ADVANCEMENT_SWORDMAN);
  megiddo.set_max_level(1);
  megiddo.set_base_delay_ms(660);
  megiddo.set_max_enemies(11);
  megiddo.set_lines(4);
  megiddo.mutable_base()->set_skill_pct(3.80);
  megiddo.mutable_scatter()->set_hits(11);
  megiddo.mutable_scatter()->set_repeat_final_dmg_pct(-0.55);

  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}}, {{"megiddo", megiddo}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 1);
  ASSERT_TRUE(state.character.LearnSkill(megiddo, 1));

  CombatParams params = ComputeCombatParams(state);
  const AttackOption* swing = FindAttack(params, "Megiddo Flame");
  ASSERT_NE(swing, nullptr);
  EXPECT_EQ(swing->scatter_hits, 11);
  EXPECT_NEAR(swing->scatter_repeat_kept, 0.45, 1e-9);
  // One strike's damage, not eleven. The count buys more hits, and the fight is
  // what uses them.
  EXPECT_EQ(swing->lines, 4);
}

// Throw Blasting's charms hang on every attack. Throwing one is the character's
// own attack, so the Mark triggers on it, unlike the shuriken an attack merely
// triggers.
TEST(ComputeCombatParamsTest, ALoadSpentByEverySwingHangsOnAllOfThem) {
  Skill quad;
  quad.set_name("Quad Star");
  quad.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(quad, JOB_ADVANCEMENT_ROGUE);
  quad.set_max_level(20);
  quad.add_required_equip_type(EQUIP_TYPE_CLAW);
  quad.set_lines(4);
  quad.mutable_base()->set_skill_pct(3.27);

  Skill showdown = quad;
  showdown.set_name("Showdown");
  showdown.set_max_enemies(6);

  Skill mark;
  mark.set_name("Assassin's Mark");
  mark.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(mark, JOB_ADVANCEMENT_ROGUE);
  mark.set_max_level(1);
  mark.mutable_base()->set_final_attack_chance(0.42);
  mark.mutable_base()->set_final_attack_pct(2.10);

  Skill blasting;
  blasting.set_name("Throw Blasting");
  blasting.set_kind(SKILL_KIND_ACTIVE);
  PlaceIn(blasting, JOB_ADVANCEMENT_ROGUE);
  blasting.set_max_level(20);
  blasting.add_required_equip_type(EQUIP_TYPE_CLAW);
  blasting.set_base_delay_ms(960);
  blasting.mutable_buff()->set_duration_seconds(60.0);
  Magazine* charm = blasting.mutable_buff()->mutable_magazine();
  charm->set_label("Explosive Charm");
  charm->set_charges(46);
  charm->set_charges_per_swing(3);
  charm->set_spent_by_every_swing(true);
  charm->set_recharge_seconds(10.0);
  charm->set_recharge_max(1);
  charm->set_max_enemies(6);
  charm->set_lines(5);
  charm->mutable_base()->set_skill_pct(4.94);

  Skill venom;
  venom.set_name("Venom");
  venom.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(venom, JOB_ADVANCEMENT_ROGUE);
  venom.set_max_level(10);
  venom.mutable_dot()->set_interval_seconds(1.0);
  venom.mutable_dot()->set_duration_seconds(6.0);
  venom.mutable_dot()->set_lines(1);
  venom.mutable_dot()->mutable_base()->set_skill_pct(0.5);

  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}},
                  {{"quad_star", quad},
                   {"showdown", showdown},
                   {"mark", mark},
                   {"throw_blasting", blasting},
                   {"venom", venom}});
  state.current_map = "field";
  EquipClaw(state);
  GrantFirstJobSp(state, 5, JOB_ROGUE);
  ASSERT_TRUE(state.character.LearnSkill(quad, 1));
  ASSERT_TRUE(state.character.LearnSkill(showdown, 1));
  ASSERT_TRUE(state.character.LearnSkill(mark, 1));
  ASSERT_TRUE(state.character.LearnSkill(blasting, 1));
  ASSERT_TRUE(state.character.LearnSkill(venom, 1));

  CombatParams params = ComputeCombatParams(state);
  const AttackOption* load = FindAttack(params, "Explosive Charm");
  ASSERT_NE(load, nullptr);
  // Not offered as a choice: a load triggered by other attacks isn't a button
  // of its own.
  EXPECT_GE(load->spent_by_attack, 0);
  EXPECT_EQ(load->charges, 46);
  EXPECT_EQ(load->charges_per_swing, 3);
  EXPECT_DOUBLE_EQ(load->recharge_seconds,
                   10.0 * GameSpeedFactor(state.character.proto().level()));
  EXPECT_EQ(load->recharge_max, 1);
  // It's what the press throws, so the character's own Final Attack follows it,
  // unlike the strike an attack triggers beside itself.
  EXPECT_FALSE(load->final_attack_rolls.empty());

  const AttackOption* quad_swing = FindAttack(params, "Quad Star");
  const AttackOption* showdown_swing = FindAttack(params, "Showdown");
  ASSERT_NE(quad_swing, nullptr);
  ASSERT_NE(showdown_swing, nullptr);
  ASSERT_NE(quad_swing->loaded, nullptr);
  ASSERT_NE(showdown_swing->loaded, nullptr);
  // The load lights the same poison the swing does.
  ASSERT_EQ(quad_swing->loaded->dots.size(), 1u);
  EXPECT_GE(quad_swing->loaded->dots[0].slot, 0);
  EXPECT_EQ(quad_swing->loaded->dots[0].slot, quad_swing->dots[0].slot);
  // One bank, however many buttons spend it.
  EXPECT_EQ(quad_swing->loaded_attack, showdown_swing->loaded_attack);
  // The basic attack isn't an attack skill, and neither is the load itself.
  EXPECT_EQ(params.attacks[0].name, "Attack");
  EXPECT_EQ(params.attacks[0].loaded, nullptr);
  EXPECT_EQ(load->loaded, nullptr);
}

// Showdown's shuriken: a second attack the first one triggers, with its own
// reach, strikes, scatter and cooldown. Nothing triggers off it, since it isn't
// the character's attack, and a skill on its own clock never has one.
TEST(ComputeCombatParamsTest, ASwingCanSetOffAStrikeOnAWaitOfItsOwn) {
  Skill showdown;
  showdown.set_name("Showdown");
  showdown.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(showdown, JOB_ADVANCEMENT_SWORDMAN);
  showdown.set_max_level(30);
  showdown.set_base_delay_ms(780);
  showdown.set_max_enemies(6);
  showdown.set_lines(2);
  showdown.mutable_base()->set_skill_pct(3.73);
  SideStrike* side = showdown.mutable_side_strike();
  side->set_label("Shuriken");
  side->set_lines(6);
  side->set_cooldown_seconds(5.0);
  side->mutable_base()->set_skill_pct(0.09);
  side->mutable_base()->set_normal_skill_pct(2.00);
  side->mutable_scatter()->set_hits(6);
  side->mutable_scatter()->set_repeat_final_dmg_pct(-0.50);

  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}}, {{"showdown", showdown}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 1);
  ASSERT_TRUE(state.character.LearnSkill(showdown, 1));

  CombatParams params = ComputeCombatParams(state);
  double factor = GameSpeedFactor(state.character.proto().level());
  ASSERT_EQ(params.attacks.size(), 2u);
  const AttackOption& swing = params.attacks[1];
  ASSERT_NE(swing.side, nullptr);
  EXPECT_EQ(swing.side->name, "Shuriken");
  // Reach wasn't set, so it hits as many enemies as the attack that triggered
  // it.
  EXPECT_EQ(swing.side->max_enemies, 6);
  EXPECT_DOUBLE_EQ(swing.side->cooldown_seconds, 5.0 * factor);
  // Six shurikens, each seeking one enemy: they spread out before doubling up,
  // and a second one on the same enemy does half damage.
  EXPECT_EQ(swing.side->scatter_hits, 6);
  EXPECT_NEAR(swing.side->scatter_repeat_kept, 0.50, 1e-9);
  // Six lines of 209% against the attack's two of 373%: the strike is priced on
  // its own multiplier. No mob here is a boss, so it gets the full bonus
  // against ordinary monsters.
  EXPECT_NEAR(swing.side->damage_per_hit[0] / (swing.damage_per_hit[0] / 2.0),
              6.0 * 2.09 / 3.73, 0.02);
  // The strike isn't the character's attack, so the attack's own triggers don't
  // apply to it.
  EXPECT_TRUE(swing.side->final_attack_rolls.empty());
  EXPECT_TRUE(swing.side->dots.empty());
  EXPECT_EQ(params.attacks[0].side, nullptr);
}

// Mighty Mjolnir's shockwave: one side strike landed four times, each rolling
// separately, with no cooldown of its own; the skill's cooldown covers it.
TEST(ComputeCombatParamsTest, ASideStrikeCanBeLandedSeveralTimes) {
  Skill mjolnir;
  mjolnir.set_name("Mighty Mjolnir");
  mjolnir.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(mjolnir, JOB_ADVANCEMENT_SWORDMAN);
  mjolnir.set_max_level(30);
  mjolnir.set_base_delay_ms(570);
  mjolnir.set_cooldown_seconds(12.0);
  mjolnir.set_max_enemies(4);
  mjolnir.set_lines(6);
  mjolnir.mutable_base()->set_skill_pct(2.45);
  SideStrike* side = mjolnir.mutable_side_strike();
  side->set_label("Shockwave");
  side->set_max_enemies(6);
  side->set_lines(9);
  side->set_casts(4);
  side->mutable_base()->set_skill_pct(2.86);

  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}}, {{"mjolnir", mjolnir}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 1);
  ASSERT_TRUE(state.character.LearnSkill(mjolnir, 1));

  CombatParams params = ComputeCombatParams(state);
  ASSERT_EQ(params.attacks.size(), 2u);
  const AttackOption& swing = params.attacks[1];
  ASSERT_NE(swing.side, nullptr);
  // Four shockwaves of nine lines, against the attack's six of 245%.
  EXPECT_NEAR(swing.side->damage_per_hit[0] / (swing.damage_per_hit[0] / 6.0),
              4.0 * 9.0 * 2.86 / 2.45, 0.02);
  // Each rolls separately, so there are four groups, not one of thirty-six
  // lines.
  EXPECT_EQ(swing.side->groups.size(), 4u);
  EXPECT_DOUBLE_EQ(swing.side->cooldown_seconds, 0.0);
}

// HEXA Chain Lightning's current zones: a chance per swing, priced as its
// average share of the strike and set off by every swing.
TEST(ComputeCombatParamsTest, ASideStrikesChanceScalesItsDamage) {
  Skill chain;
  chain.set_name("HEXA Chain Lightning");
  chain.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(chain, JOB_ADVANCEMENT_SWORDMAN);
  chain.set_max_level(30);
  chain.set_base_delay_ms(660);
  chain.set_lines(10);
  chain.mutable_base()->set_skill_pct(2.44);
  SideStrike* side = chain.mutable_side_strike();
  side->set_label("Current Zone");
  side->set_lines(2);
  side->set_casts(4);
  side->set_chance(0.20);
  side->set_chance_per_level(0.05);
  side->mutable_base()->set_skill_pct(0.82);

  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}}, {{"chain", chain}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 2);
  ASSERT_TRUE(state.character.LearnSkill(chain, 2));

  CombatParams params = ComputeCombatParams(state);
  ASSERT_EQ(params.attacks.size(), 2u);
  const AttackOption& swing = params.attacks[1];
  ASSERT_NE(swing.side, nullptr);
  // A quarter of eight lines of 82%, at level 2.
  EXPECT_NEAR(swing.side->damage_per_hit[0] / (swing.damage_per_hit[0] / 10.0),
              0.25 * 4.0 * 2.0 * 0.82 / 2.44, 0.01);
  EXPECT_DOUBLE_EQ(swing.side->cooldown_seconds, 0.0);
}

// A bonus stated on the skill applies to its attack and stops there. GMS gives
// Mighty Mjolnir's extra critical rate to the hammer that seeks a target, not
// to the shockwave behind it. A strike states its own bonuses or has none.
TEST(ComputeCombatParamsTest, ASwingsOwnLeversStopAtTheStrikeItSetsOff) {
  Skill mjolnir;
  mjolnir.set_name("Mighty Mjolnir");
  mjolnir.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(mjolnir, JOB_ADVANCEMENT_SWORDMAN);
  mjolnir.set_max_level(1);
  mjolnir.set_base_delay_ms(570);
  mjolnir.set_cooldown_seconds(36.0);
  mjolnir.set_max_enemies(4);
  mjolnir.set_lines(6);
  mjolnir.mutable_base()->set_skill_pct(2.45);
  SideStrike* side = mjolnir.mutable_side_strike();
  side->set_label("Shockwave");
  side->set_max_enemies(6);
  side->set_lines(9);
  side->mutable_base()->set_skill_pct(2.86);

  GameState bare({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                 {{"field", TwoSnailMap()}}, {{"mjolnir", mjolnir}});
  bare.current_map = "field";
  EquipSword(bare);
  GrantFirstJobSp(bare, 1);
  ASSERT_TRUE(bare.character.LearnSkill(mjolnir, 1));
  CombatParams without = ComputeCombatParams(bare);

  mjolnir.mutable_base()->set_crit_rate(0.50);
  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}}, {{"mjolnir", mjolnir}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 1);
  ASSERT_TRUE(state.character.LearnSkill(mjolnir, 1));
  CombatParams with = ComputeCombatParams(state);

  int i = IndexOfAttack(with.attacks, "Mighty Mjolnir");
  int j = IndexOfAttack(without.attacks, "Mighty Mjolnir");
  ASSERT_GE(i, 0);
  ASSERT_GE(j, 0);
  EXPECT_GT(with.attacks[i].damage_per_hit[0],
            without.attacks[j].damage_per_hit[0]);
  ASSERT_NE(with.attacks[i].side, nullptr);
  ASSERT_NE(without.attacks[j].side, nullptr);
  EXPECT_DOUBLE_EQ(with.attacks[i].side->damage_per_hit[0],
                   without.attacks[j].side->damage_per_hit[0]);
}

// GMS's Showdown - Reinforce boosts the talisman and explicitly excludes the
// shuriken. Anything the book aims at the skill by name stops at the attack.
TEST(ComputeCombatParamsTest, ABoostStopsAtTheStrikeTheSwingSetsOff) {
  Skill showdown;
  showdown.set_name("Showdown");
  showdown.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(showdown, JOB_ADVANCEMENT_SWORDMAN);
  showdown.set_max_level(30);
  showdown.set_base_delay_ms(780);
  showdown.set_max_enemies(6);
  showdown.set_lines(2);
  showdown.mutable_base()->set_skill_pct(3.73);
  SideStrike* side = showdown.mutable_side_strike();
  side->set_label("Shuriken");
  side->set_max_enemies(6);
  side->set_lines(6);
  side->set_cooldown_seconds(5.0);
  side->mutable_base()->set_skill_pct(0.09);

  Skill reinforce;
  reinforce.set_name("Showdown - Reinforce");
  reinforce.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(reinforce, JOB_ADVANCEMENT_SWORDMAN);
  reinforce.set_max_level(1);
  SkillBoost* boost = reinforce.add_boost();
  boost->set_skill_name("Showdown");
  boost->mutable_effect()->set_damage_pct(0.20);

  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}},
                  {{"showdown", showdown}, {"reinforce", reinforce}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 2);
  ASSERT_TRUE(state.character.LearnSkill(showdown, 1));

  CombatParams before = ComputeCombatParams(state);
  ASSERT_TRUE(state.character.LearnSkill(reinforce, 1));
  CombatParams after = ComputeCombatParams(state);

  ASSERT_NE(before.attacks[1].side, nullptr);
  ASSERT_NE(after.attacks[1].side, nullptr);
  EXPECT_NEAR(after.attacks[1].damage_per_hit[0],
              before.attacks[1].damage_per_hit[0] * 1.20, 1e-6);
  EXPECT_DOUBLE_EQ(after.attacks[1].side->damage_per_hit[0],
                   before.attacks[1].side->damage_per_hit[0]);
}

// Mighty Mjolnir's Enhancement raises the whole skill, shockwave included,
// where a strike that doesn't take final damage boosts keeps its own.
TEST(ComputeCombatParamsTest, AStrikeCanTakeTheSkillsFinalDamageBoosts) {
  Skill mjolnir;
  mjolnir.set_name("Mighty Mjolnir");
  mjolnir.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(mjolnir, JOB_ADVANCEMENT_SWORDMAN);
  mjolnir.set_max_level(30);
  mjolnir.set_base_delay_ms(570);
  mjolnir.set_max_enemies(4);
  mjolnir.set_lines(6);
  mjolnir.mutable_base()->set_skill_pct(2.35);
  SideStrike* side = mjolnir.mutable_side_strike();
  side->set_label("Shockwave");
  side->set_max_enemies(6);
  side->set_lines(9);
  side->set_takes_final_damage_boosts(true);
  side->mutable_base()->set_skill_pct(2.75);

  Skill core;
  core.set_name("Mighty Mjolnir Boost");
  core.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(core, JOB_ADVANCEMENT_SWORDMAN);
  core.set_max_level(1);
  SkillBoost* boost = core.add_boost();
  boost->set_skill_name("Mighty Mjolnir");
  boost->mutable_effect()->set_final_dmg_pct(0.60);

  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}},
                  {{"mjolnir", mjolnir}, {"core", core}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 2);
  ASSERT_TRUE(state.character.LearnSkill(mjolnir, 1));

  CombatParams before = ComputeCombatParams(state);
  ASSERT_TRUE(state.character.LearnSkill(core, 1));
  CombatParams after = ComputeCombatParams(state);

  ASSERT_NE(before.attacks[1].side, nullptr);
  ASSERT_NE(after.attacks[1].side, nullptr);
  EXPECT_NEAR(after.attacks[1].damage_per_hit[0],
              before.attacks[1].damage_per_hit[0] * 1.60, 1e-6);
  EXPECT_NEAR(after.attacks[1].side->damage_per_hit[0],
              before.attacks[1].side->damage_per_hit[0] * 1.60, 1e-6);
}

// Puncture's shape: the buff is attached to an attack, so that attack applies
// it instead of it being cast on its own cooldown. The fight needs to know
// which attack applies it, as an index into the attack list.
TEST(ComputeCombatParamsTest, ABuffOnAnAttackIsLaidByThatSwing) {
  Skill puncture;
  puncture.set_name("Puncture");
  puncture.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(puncture, JOB_ADVANCEMENT_SWORDMAN);
  puncture.set_max_level(30);
  puncture.set_base_delay_ms(720);
  puncture.set_max_enemies(8);
  puncture.mutable_base()->set_skill_pct(3.13);
  Buff* wound = puncture.mutable_buff();
  wound->set_duration_seconds(45.0);
  wound->mutable_base()->set_damage_pct(0.25);

  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}}, {{"puncture", puncture}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 1);
  ASSERT_TRUE(state.character.LearnSkill(puncture, 1));

  CombatParams params = ComputeCombatParams(state);
  ASSERT_EQ(params.buffs.size(), 1u);
  // Index 1, after the basic attack: the attack that leaves the wound. No
  // cooldown, since it's reapplied by attacking again.
  ASSERT_EQ(params.attacks.size(), 2u);
  EXPECT_EQ(params.attacks[1].name, "Puncture");
  EXPECT_EQ(params.buffs[0].laid_by_attack, 1);
  EXPECT_DOUBLE_EQ(params.buffs[0].cooldown_seconds, 0.0);

  // A buff on its own cooldown names no attack. The fight tells the two kinds
  // apart by this field alone.
  Skill on_a_wait = puncture;
  on_a_wait.set_kind(SKILL_KIND_ACTIVE);
  on_a_wait.set_cooldown_seconds(70.0);
  state.MutateSkills([&](auto& skills) { skills["puncture"] = on_a_wait; });
  EXPECT_EQ(ComputeCombatParams(state).buffs[0].laid_by_attack, -1);

  // The buff's bleed is gated on it in both the base and buffed tables, so it
  // ticks only where a wound was left. It hits the attack's eight enemies, not
  // a count of its own.
  BuffPulse* tick = wound->mutable_pulse();
  tick->set_label("Wound");
  tick->set_cast_interval_seconds(2.0);
  tick->set_lines(1);
  tick->mutable_base()->set_skill_pct(1.65);
  state.MutateSkills([&](auto& skills) { skills["puncture"] = puncture; });
  CombatParams gated = ComputeCombatParams(state);
  ASSERT_EQ(gated.auto_attacks.size(), 1u);
  EXPECT_EQ(gated.auto_attacks[0].needs_buff, 0);
  EXPECT_EQ(gated.auto_attacks[0].max_enemies, 8);
  EXPECT_DOUBLE_EQ(gated.auto_attacks[0].interval_seconds,
                   2.0 * GameSpeedFactor(state.character.proto().level()));
  // Tagged in the buffed table too, which is built the moment it's read.
  ASSERT_EQ(gated.buffs.size(), 1u);
  ASSERT_EQ(gated.AutoAttacks(1).size(), 1u);
  EXPECT_EQ(gated.AutoAttacks(1)[0].needs_buff, 0);
  // A wound using the attack's reach lands once per tick and never runs out.
  EXPECT_EQ(gated.auto_attacks[0].strikes_per_pulse, 1);
  EXPECT_EQ(gated.auto_attacks[0].max_pulses, 0);

  // Darkness Aura's shape: the pulse has its own recovery, which clearing the
  // attack's triggers must not remove. The aura heals every beat, not only on
  // the cast.
  tick->mutable_base()->set_hp_recover_pct(0.03);
  tick->mutable_per_level()->set_hp_recover_pct(0.01);
  state.MutateSkills([&](auto& skills) { skills["puncture"] = puncture; });
  CombatParams healing = ComputeCombatParams(state);
  ASSERT_EQ(healing.auto_attacks.size(), 1u);
  EXPECT_DOUBLE_EQ(healing.auto_attacks[0].hp_recover_pct, 0.03);
  EXPECT_DOUBLE_EQ(healing.attacks[1].hp_recover_pct, 0.0);

  // Cry Valhalla's shape on the same field: its own reach, three strikes per
  // tick, and a count that runs out before the window ends.
  tick->set_max_enemies(6);
  tick->set_casts(3);
  tick->set_max_pulses(12);
  state.MutateSkills([&](auto& skills) { skills["puncture"] = puncture; });
  CombatParams capped = ComputeCombatParams(state);
  ASSERT_EQ(capped.auto_attacks.size(), 1u);
  EXPECT_EQ(capped.auto_attacks[0].max_enemies, 6);
  EXPECT_EQ(capped.auto_attacks[0].strikes_per_pulse, 3);
  EXPECT_EQ(capped.auto_attacks[0].max_pulses, 12);
}

// Storm of Arrows' shape: the rain has one extra line, built as a one-line
// strike so the fight can land as many as the attack earned.
TEST(ComputeCombatParamsTest, APulseThatGrowsWithTheCrowdCarriesOneMoreLine) {
  Skill storm;
  storm.set_name("Storm of Arrows");
  storm.set_kind(SKILL_KIND_ACTIVE);
  PlaceIn(storm, JOB_ADVANCEMENT_SWORDMAN);
  storm.set_max_level(30);
  storm.set_cooldown_seconds(120.0);
  Buff* buff = storm.mutable_buff();
  buff->set_duration_seconds(70.0);
  BuffPulse* rain = buff->mutable_pulse();
  rain->set_label("Arrow Rain");
  rain->set_cast_interval_seconds(5.0);
  rain->set_max_enemies(10);
  rain->set_lines(7);
  rain->set_lines_per_extra_enemy(2);
  rain->set_max_extra_lines(8);
  rain->mutable_base()->set_skill_pct(16.5);

  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}}, {{"storm_of_arrows", storm}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 1);
  ASSERT_TRUE(state.character.LearnSkill(storm, 1));

  CombatParams params = ComputeCombatParams(state);
  ASSERT_EQ(params.auto_attacks.size(), 1u);
  const AttackOption& pulse = params.auto_attacks[0];
  EXPECT_EQ(pulse.lines, 7);
  EXPECT_EQ(pulse.lines_per_extra_enemy, 2);
  EXPECT_EQ(pulse.max_extra_lines, 8);
  ASSERT_NE(pulse.extra_line, nullptr);
  // One of the rain's seven lines, with the rest of the pulse kept whole.
  EXPECT_EQ(pulse.extra_line->lines, 1);
  EXPECT_EQ(pulse.extra_line->max_enemies, 10);
  ASSERT_FALSE(pulse.damage_per_hit.empty());
  EXPECT_NEAR(pulse.extra_line->damage_per_hit[0],
              pulse.damage_per_hit[0] / 7.0, 1e-6);

  // A ramp without a cap isn't a ramp, so nothing is built.
  rain->clear_max_extra_lines();
  state.MutateSkills([&](auto& skills) { skills["storm_of_arrows"] = storm; });
  EXPECT_EQ(ComputeCombatParams(state).auto_attacks[0].extra_line, nullptr);
}

// Solar Crest's shape: the emblem carries a lone form at its own damage, on the
// same level ladder as the pulse.
TEST(ComputeCombatParamsTest, APulseWithALoneFormCarriesItAtItsOwnDamage) {
  Skill crest;
  crest.set_name("Solar Crest");
  crest.set_kind(SKILL_KIND_ACTIVE);
  PlaceIn(crest, JOB_ADVANCEMENT_SWORDMAN);
  crest.set_max_level(30);
  crest.set_cooldown_seconds(230.0);
  Buff* buff = crest.mutable_buff();
  buff->set_duration_seconds(51.0);
  BuffPulse* emblem = buff->mutable_pulse();
  emblem->set_label("Flame Emblem");
  emblem->set_cast_interval_seconds(2.1);
  emblem->set_max_enemies(2);
  emblem->set_lines(6);
  emblem->mutable_base()->set_skill_pct(2.0);
  emblem->set_lone_skill_pct(3.0);

  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}}, {{"solar_crest", crest}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 1);
  ASSERT_TRUE(state.character.LearnSkill(crest, 1));

  CombatParams params = ComputeCombatParams(state);
  ASSERT_EQ(params.auto_attacks.size(), 1u);
  const AttackOption& pulse = params.auto_attacks[0];
  ASSERT_NE(pulse.lone_target, nullptr);
  ASSERT_FALSE(pulse.damage_per_hit.empty());
  EXPECT_NEAR(pulse.lone_target->damage_per_hit[0],
              pulse.damage_per_hit[0] * 1.5, 1e-6);
  EXPECT_EQ(pulse.lone_target->lines, 6);

  emblem->clear_lone_skill_pct();
  state.MutateSkills([&](auto& skills) { skills["solar_crest"] = crest; });
  EXPECT_EQ(ComputeCombatParams(state).auto_attacks[0].lone_target, nullptr);
}

// Poison Chain's shape: the pulse has one stronger form per stack of poison,
// each the whole strike again at its own damage. The step grows with level,
// like every other number here.
TEST(ComputeCombatParamsTest, ARampedPulseCarriesAFormPerHelping) {
  Skill chain;
  chain.set_name("Poison Chain");
  chain.set_kind(SKILL_KIND_ACTIVE);
  PlaceIn(chain, JOB_ADVANCEMENT_SWORDMAN);
  chain.set_max_level(30);
  chain.set_cooldown_seconds(25.0);
  Buff* buff = chain.mutable_buff();
  buff->set_duration_seconds(20.0);
  BuffPulse* blast = buff->mutable_pulse();
  blast->set_label("Poison Explosion");
  blast->set_cast_interval_seconds(2.0);
  blast->set_lines(5);
  blast->set_max_pulses(9);
  blast->set_max_repeats(3);
  blast->set_skill_pct_per_repeat(0.31);
  blast->set_skill_pct_per_repeat_per_level(0.01);
  blast->set_final_repeat_strike(true);
  blast->mutable_base()->set_skill_pct(1.56);

  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}}, {{"poison_chain", chain}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 1);
  ASSERT_TRUE(state.character.LearnSkill(chain, 1));

  CombatParams params = ComputeCombatParams(state);
  ASSERT_EQ(params.auto_attacks.size(), 1u);
  const AttackOption& pulse = params.auto_attacks[0];
  ASSERT_EQ(pulse.repeats.size(), 3u);
  EXPECT_TRUE(pulse.final_repeat_strike);
  ASSERT_FALSE(pulse.damage_per_hit.empty());
  // 1.56 to start, and 0.31 more on each form at level 1.
  for (int repeat = 1; repeat <= 3; ++repeat) {
    EXPECT_NEAR(pulse.repeats[repeat - 1]->damage_per_hit[0],
                pulse.damage_per_hit[0] * (1.56 + 0.31 * repeat) / 1.56, 1e-6)
        << "repeat " << repeat;
  }

  // A step without a cap isn't a ramp, so nothing is built.
  blast->clear_max_repeats();
  state.MutateSkills([&](auto& skills) { skills["poison_chain"] = chain; });
  EXPECT_TRUE(ComputeCombatParams(state).auto_attacks[0].repeats.empty());
}

// Dark Lord's Omen's shape: each tick throws a volley sized to the crowd plus a
// fixed few strikes. The fixed ones are a separate strike so a lone boss takes
// all of them. The scroll also bursts in its own shape as it leaves.
TEST(ComputeCombatParamsTest, APulseThrowsItsFixedStrikesAndBurstsAsItLeaves) {
  Skill omen;
  omen.set_name("Dark Lord's Omen");
  omen.set_kind(SKILL_KIND_ACTIVE);
  PlaceIn(omen, JOB_ADVANCEMENT_SWORDMAN);
  omen.set_max_level(30);
  omen.set_cooldown_seconds(60.0);
  Buff* buff = omen.mutable_buff();
  buff->set_duration_seconds(12.0);
  BuffPulse* stars = buff->mutable_pulse();
  stars->set_label("Throwing Stars");
  stars->set_cast_interval_seconds(0.99);
  stars->set_lines(6);
  stars->set_max_enemies(7);
  stars->set_max_pulses(12);
  stars->mutable_base()->set_skill_pct(7.27);
  // A bonus the pulse states applies to the whole turret, including the burst.
  // It's what keeps the damage ratio below true.
  stars->mutable_base()->set_crit_rate(0.20);
  stars->mutable_fixed_strikes()->set_hits(7);
  SwingHit* burst = stars->mutable_final_strike();
  burst->set_label("Explosion");
  burst->set_lines(12);
  burst->set_max_enemies(12);
  burst->mutable_base()->set_skill_pct(16.32);

  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}}, {{"omen", omen}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 1);
  ASSERT_TRUE(state.character.LearnSkill(omen, 1));

  CombatParams params = ComputeCombatParams(state);
  ASSERT_EQ(params.auto_attacks.size(), 2u);
  const AttackOption& volley = params.auto_attacks[0];
  const AttackOption& fixed = params.auto_attacks[1];
  // One turret firing two things: same clock, same window, same buff over both.
  EXPECT_EQ(fixed.interval_seconds, volley.interval_seconds);
  EXPECT_EQ(fixed.max_pulses, volley.max_pulses);
  EXPECT_EQ(fixed.needs_buff, volley.needs_buff);
  EXPECT_GE(volley.needs_buff, 0);
  // Six lines earned from the crowd, against seven single strikes spread over
  // it, each worth exactly one volley line.
  EXPECT_EQ(volley.lines, 6);
  EXPECT_EQ(fixed.lines, 1);
  EXPECT_EQ(fixed.scatter_hits, 7);
  EXPECT_EQ(fixed.max_enemies, volley.max_enemies);
  ASSERT_FALSE(volley.damage_per_hit.empty());
  ASSERT_FALSE(fixed.damage_per_hit.empty());
  EXPECT_NEAR(fixed.damage_per_hit[0], volley.damage_per_hit[0] / 6.0, 1e-6);
  // The burst is attached to the volley's clock instead of having its own, and
  // has its own damage, lines and reach.
  ASSERT_NE(volley.final_strike, nullptr);
  EXPECT_EQ(fixed.final_strike, nullptr);
  EXPECT_EQ(volley.final_strike->lines, 12);
  EXPECT_EQ(volley.final_strike->max_enemies, 12);
  EXPECT_NEAR(volley.final_strike->damage_per_hit[0],
              volley.damage_per_hit[0] * (16.32 / 7.27) * 12.0 / 6.0, 1e-6);

  // With no fixed strikes and no burst, nothing extra is built and the volley
  // stands alone.
  stars->clear_fixed_strikes();
  stars->clear_final_strike();
  state.MutateSkills([&](auto& skills) { skills["omen"] = omen; });
  CombatParams bare = ComputeCombatParams(state);
  ASSERT_EQ(bare.auto_attacks.size(), 1u);
  EXPECT_EQ(bare.auto_attacks[0].final_strike, nullptr);
}

// Instinctual Combo's shape: the tear follows Raging Blow instead of a clock,
// so it fires exactly as often as that attack, and speeds up with it when the
// weapon does. A pulse following an attack nobody has leaves no pulse at all.
TEST(ComputeCombatParamsTest, APulseRidesTheSwingItNames) {
  Skill blow;
  blow.set_name("Raging Blow");
  blow.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(blow, JOB_ADVANCEMENT_SWORDMAN);
  blow.set_max_level(30);
  blow.set_base_delay_ms(660);
  blow.set_max_enemies(8);
  blow.mutable_base()->set_skill_pct(3.87);
  Skill instinct;
  instinct.set_name("Instinctual Combo");
  instinct.set_kind(SKILL_KIND_ACTIVE);
  PlaceIn(instinct, JOB_ADVANCEMENT_SWORDMAN);
  instinct.set_max_level(30);
  instinct.set_cooldown_seconds(120.0);
  Buff* buff = instinct.mutable_buff();
  buff->set_duration_seconds(20.0);
  BuffPulse* tear = buff->mutable_pulse();
  tear->set_label("Tear in Space");
  tear->set_paced_by_skill_name("Raging Blow");
  tear->set_lines(6);
  tear->set_casts(3);
  tear->set_max_enemies(6);
  tear->mutable_base()->set_skill_pct(4.0);

  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}},
                  {{"raging_blow", blow}, {"instinctual_combo", instinct}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 2);
  ASSERT_TRUE(state.character.LearnSkill(blow, 1));
  ASSERT_TRUE(state.character.LearnSkill(instinct, 1));

  CombatParams params = ComputeCombatParams(state);
  ASSERT_EQ(params.attacks.size(), 2u);
  ASSERT_EQ(params.attacks[1].name, "Raging Blow");
  ASSERT_EQ(params.auto_attacks.size(), 1u);
  EXPECT_DOUBLE_EQ(params.auto_attacks[0].interval_seconds,
                   params.attacks[1].swing_seconds);
  EXPECT_EQ(params.auto_attacks[0].strikes_per_pulse, 3);
  EXPECT_EQ(params.auto_attacks[0].max_enemies, 6);
  EXPECT_EQ(params.auto_attacks[0].needs_buff, 0);

  // The timing comes from the attack, not the tear's own animation: a slower
  // Raging Blow means a slower tear.
  blow.set_base_delay_ms(900);
  state.MutateSkills([&](auto& skills) { skills["raging_blow"] = blow; });
  CombatParams slower = ComputeCombatParams(state);
  ASSERT_EQ(slower.auto_attacks.size(), 1u);
  EXPECT_GT(slower.auto_attacks[0].interval_seconds,
            params.auto_attacks[0].interval_seconds);
  EXPECT_DOUBLE_EQ(slower.auto_attacks[0].interval_seconds,
                   slower.attacks[1].swing_seconds);

  // And following an attack nobody in the book has does nothing.
  tear->set_paced_by_skill_name("Nothing At All");
  state.MutateSkills(
      [&](auto& skills) { skills["instinctual_combo"] = instinct; });
  EXPECT_TRUE(ComputeCombatParams(state).auto_attacks.empty());
}

// Burning Soul Blade's shape: one buff, two forms, one pulse each. Both pulses
// are in the table, tagged with the form that fires them, so the fight can
// price them without searching. It's in the first job's book so one SP buys it.
TEST(ComputeCombatParamsTest, ABuffWithFormsBuildsAPulseForEach) {
  Skill sword;
  sword.set_name("Burning Soul Blade");
  sword.set_kind(SKILL_KIND_ACTIVE);
  sword.set_max_level(30);
  sword.set_cooldown_seconds(120.0);
  PlaceIn(sword, JOB_ADVANCEMENT_SWORDMAN);
  Buff* summon = sword.mutable_buff();
  Stance* mobile = summon->add_stance();
  mobile->set_label("Mobile");
  mobile->set_duration_seconds(20.0);
  BuffPulse* dense = mobile->mutable_pulse();
  dense->set_cast_interval_seconds(0.81);
  dense->set_lines(12);
  dense->set_max_enemies(8);
  dense->mutable_base()->set_skill_pct(4.70);
  Stance* stationary = summon->add_stance();
  stationary->set_label("Stationary");
  stationary->set_duration_seconds(120.0);
  BuffPulse* thin = stationary->mutable_pulse();
  thin->set_cast_interval_seconds(1.0);
  thin->set_lines(6);
  thin->set_max_enemies(8);
  thin->mutable_base()->set_skill_pct(2.52);

  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}}, {{"sword", sword}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 1);
  ASSERT_TRUE(state.character.LearnSkill(sword, 1));

  CombatParams params = ComputeCombatParams(state);
  double speed = GameSpeedFactor(state.character.proto().level());
  ASSERT_EQ(params.buffs.size(), 1u);
  // The buff's own duration is the longest form's, so a caller asking how long
  // it lasts still gets an answer.
  EXPECT_DOUBLE_EQ(params.buffs[0].duration_seconds, 120.0 * speed);
  ASSERT_EQ(params.buffs[0].stances.size(), 2u);
  EXPECT_DOUBLE_EQ(params.buffs[0].stances[0].duration_seconds, 20.0 * speed);
  EXPECT_DOUBLE_EQ(params.buffs[0].stances[1].duration_seconds, 120.0 * speed);
  EXPECT_DOUBLE_EQ(params.buffs[0].stances[0].pulse_interval_seconds,
                   0.81 * speed);

  // Both pulses are in, each gated on the buff and on its own form.
  ASSERT_EQ(params.auto_attacks.size(), 2u);
  EXPECT_EQ(params.auto_attacks[0].needs_buff, 0);
  EXPECT_EQ(params.auto_attacks[0].needs_buff_stance, 0);
  EXPECT_EQ(params.auto_attacks[1].needs_buff, 0);
  EXPECT_EQ(params.auto_attacks[1].needs_buff_stance, 1);
  EXPECT_EQ(params.buffs[0].stances[0].pulse_attack, 0);
  EXPECT_EQ(params.buffs[0].stances[1].pulse_attack, 1);
  // The dense form lands twice the lines for twice the damage, which makes the
  // choice between forms a real one.
  EXPECT_GT(params.auto_attacks[0].damage_per_hit[0],
            params.auto_attacks[1].damage_per_hit[0]);
  // A pulse that needs a buff isn't counted in what the fight expects to deal
  // before the buff goes up.
  EXPECT_DOUBLE_EQ(params.reference_dps, params.attacks[0].damage_per_hit[0] /
                                             params.attacks[0].swing_seconds);
}

// The Thunder Sphere case. Beam Blade's normal-monster bonus was written for an
// attack, and the orb that has it now isn't one, so this checks that a summon
// gets the bonus at all.
TEST(ComputeCombatParamsTest, ASummonCutsDeeperIntoANormalMonsterToo) {
  Skill orb;
  orb.set_name("Thunder Sphere");
  orb.set_kind(SKILL_KIND_AUTO_ATTACK);
  PlaceIn(orb, JOB_ADVANCEMENT_SWORDMAN);
  orb.set_max_level(10);
  orb.set_cast_interval_seconds(2.0);
  orb.mutable_base()->set_skill_pct(1.00);

  double plain = 0.0;
  for (double normal : {0.0, 1.00}) {
    orb.mutable_base()->set_normal_skill_pct(normal);
    GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                    {{"field", TwoSnailMap()}}, {{"thunder_sphere", orb}});
    state.current_map = "field";
    EquipSword(state);
    GrantFirstJobSp(state, 1);
    ASSERT_TRUE(state.character.LearnSkill(orb, 1));

    CombatParams params = ComputeCombatParams(state);
    ASSERT_EQ(params.auto_attacks.size(), 1u);
    double damage = params.auto_attacks[0].damage_per_hit[0];
    if (normal == 0.0) {
      plain = damage;
      ASSERT_GT(plain, 0.0);
    } else {
      EXPECT_DOUBLE_EQ(damage, 2.0 * plain);
    }
  }
}

// Divine Mark: the hammer and the brand's explosion land as one attack but stay
// two hits, so each keeps its multiplier and only the explosion hits ordinary
// monsters harder.
TEST(ComputeCombatParamsTest, ASwingCanLandTwoHitsPricedSeparately) {
  Skill mark;
  mark.set_name("Divine Mark");
  mark.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(mark, JOB_ADVANCEMENT_SWORDMAN);
  mark.set_max_level(30);
  mark.set_max_enemies(10);
  mark.set_lines(7);
  mark.mutable_base()->set_skill_pct(3.00);
  SwingHit* blast = mark.add_extra_hit();
  blast->set_label("Explosion");
  blast->set_lines(5);
  blast->mutable_base()->set_skill_pct(2.00);
  blast->mutable_base()->set_normal_skill_pct(0.60);

  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}}, {{"divine_mark", mark}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 1);
  ASSERT_TRUE(state.character.LearnSkill(mark, 1));

  CombatParams params = ComputeCombatParams(state);
  ASSERT_EQ(params.attacks.size(), 2u);
  // The snail isn't a boss, so the explosion lands 260% five times beside the
  // hammer's 300% seven times: 21 + 13 basic attacks' worth, against the basic
  // attack's 100% once.
  double poke = params.attacks[0].damage_per_hit[0];
  EXPECT_DOUBLE_EQ(params.attacks[1].damage_per_hit[0], 34.0 * poke);

  // Each part also rolls separately, on its own line count: the hammer's seven
  // and the explosion's five. damage_per_hit is the sum of their expected
  // damages, which keeps the rolled attack and the average one in agreement.
  const AttackOption& swing = params.attacks[1];
  ASSERT_EQ(swing.groups.size(), 2u);
  EXPECT_EQ(swing.groups[0].rolls.lines, 7);
  EXPECT_EQ(swing.groups[1].rolls.lines, 5);
  EXPECT_DOUBLE_EQ(swing.groups[0].damage[0] + swing.groups[1].damage[0],
                   swing.damage_per_hit[0]);

  // The bonus is worth the explosion's five strikes, not the hammer's seven.
  // That's why the two parts are priced separately instead of averaged.
  Skill plain = mark;
  plain.mutable_extra_hit(0)->mutable_base()->clear_normal_skill_pct();
  state.MutateSkills([&](auto& skills) { skills["divine_mark"] = plain; });
  EXPECT_DOUBLE_EQ(ComputeCombatParams(state).attacks[1].damage_per_hit[0],
                   31.0 * poke);
}

// Sword Illusion: one strike priced once and landed twelve times, then five
// explosions. Every strike rolls separately, which is what the damage display
// draws.
TEST(ComputeCombatParamsTest, ASwingCanLandTheSameStrikeSeveralTimes) {
  Skill illusion;
  illusion.set_name("Sword Illusion");
  illusion.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(illusion, JOB_ADVANCEMENT_SWORDMAN);
  illusion.set_max_level(30);
  illusion.set_max_enemies(8);
  illusion.set_lines(4);
  illusion.set_casts(12);
  illusion.mutable_base()->set_skill_pct(1.30);
  SwingHit* burst = illusion.add_extra_hit();
  burst->set_label("Explosion");
  burst->set_lines(5);
  burst->set_casts(5);
  burst->mutable_base()->set_skill_pct(2.60);

  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}}, {{"sword_illusion", illusion}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 1);
  ASSERT_TRUE(state.character.LearnSkill(illusion, 1));

  CombatParams params = ComputeCombatParams(state);
  ASSERT_EQ(params.attacks.size(), 2u);
  const AttackOption& swing = params.attacks[1];
  // 130% four times, twelve times over, and 260% five times five: 62.4 + 65
  // basic attacks' worth, against the basic attack's 100% once.
  double poke = params.attacks[0].damage_per_hit[0];
  EXPECT_NEAR(swing.damage_per_hit[0], 127.4 * poke, 1e-6);
  // Seventeen groups, not two: twelve slashes of four lines and five explosions
  // of five, each rolling its own mastery and crits.
  ASSERT_EQ(swing.groups.size(), 17u);
  EXPECT_EQ(swing.groups[0].rolls.lines, 4);
  EXPECT_EQ(swing.groups[11].rolls.lines, 4);
  EXPECT_EQ(swing.groups[12].rolls.lines, 5);
  double summed = 0.0;
  for (const HitGroup& group : swing.groups) {
    summed += group.damage[0];
  }
  EXPECT_NEAR(summed, swing.damage_per_hit[0], 1e-6);
  // The line count the rest of the fight uses covers every strike, not one. A
  // Final Attack per line and a hit-counting buff both read it.
  EXPECT_EQ(swing.lines, 48);

  // A delay between the strikes splits them up: one strike is priced and the
  // fight is told how many to land, so dead mobs can be cleared between them.
  // See ASequencedSwingClearsTheDeadBetweenItsStrikes in fight_test.
  Skill walled = illusion;
  walled.clear_extra_hit();
  walled.set_cast_interval_ms(210);
  GameState marched({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                    {{"field", TwoSnailMap()}}, {{"bolt_barrage", walled}});
  marched.current_map = "field";
  EquipSword(marched);
  GrantFirstJobSp(marched, 1);
  ASSERT_TRUE(marched.character.LearnSkill(walled, 1));
  CombatParams walls = ComputeCombatParams(marched);
  const AttackOption& wall = walls.attacks[1];
  EXPECT_EQ(wall.strikes_in_sequence, 12);
  // One strike's damage, one group, one strike's lines. The fight handles the
  // twelve now.
  EXPECT_NEAR(wall.damage_per_hit[0], 5.2 * poke, 1e-6);
  ASSERT_EQ(wall.groups.size(), 1u);
  EXPECT_EQ(wall.lines, 4);

  // Merged into one 48-line attack it's worth exactly the same, which is why
  // the two can be told apart by shape alone.
  Skill folded = illusion;
  folded.clear_casts();
  folded.set_lines(48);
  folded.clear_extra_hit();
  SwingHit* whole = folded.add_extra_hit();
  whole->set_label("Explosion");
  whole->set_lines(25);
  whole->mutable_base()->set_skill_pct(2.60);
  state.MutateSkills([&](auto& skills) { skills["sword_illusion"] = folded; });
  CombatParams flattened = ComputeCombatParams(state);
  const AttackOption& flat = flattened.attacks[1];
  EXPECT_NEAR(flat.damage_per_hit[0], swing.damage_per_hit[0], 1e-6);
  EXPECT_EQ(flat.groups.size(), 2u);
}

// Raging Blow's shape: four strikes, of which the last two always crit. Both
// halves have the same multiplier, so the only difference is the certain crit,
// which is why they're kept apart.
TEST(ComputeCombatParamsTest, AHalfOfASwingCanBeCertainToCrit) {
  Skill blow;
  blow.set_name("Raging Blow");
  blow.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(blow, JOB_ADVANCEMENT_SWORDMAN);
  blow.set_max_level(30);
  blow.set_max_enemies(8);
  blow.set_lines(2);
  blow.mutable_base()->set_skill_pct(2.00);
  SwingHit* certain = blow.add_extra_hit();
  certain->set_label("Critical Hits");
  certain->set_lines(2);
  certain->mutable_base()->set_skill_pct(2.00);
  certain->mutable_base()->set_crit_rate(1.00);

  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}}, {{"raging_blow", blow}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 1);
  ASSERT_TRUE(state.character.LearnSkill(blow, 1));

  CombatParams params = ComputeCombatParams(state);
  ASSERT_EQ(params.attacks.size(), 2u);
  // Four basic attacks' worth from the normal half, and four more from the
  // certain half, raised by a full crit instead of the base 5% chance.
  double poke = params.attacks[0].damage_per_hit[0];
  double plain = 1.0 + kBaseCritRate * kBaseCritDamage;
  double certainly = 1.0 + kBaseCritDamage;
  EXPECT_NEAR(params.attacks[1].damage_per_hit[0],
              poke * (4.0 + 4.0 * certainly / plain), 1e-6);

  // The same attack without the certain crit is eight plain basic attacks'
  // worth, which is what the line above is really checking.
  blow.mutable_extra_hit(0)->mutable_base()->clear_crit_rate();
  state.MutateSkills([&](auto& skills) { skills["raging_blow"] = blow; });
  EXPECT_NEAR(ComputeCombatParams(state).attacks[1].damage_per_hit[0],
              poke * 8.0, 1e-6);
}

// Assassinate's shape: six strikes and a finishing blow that alone gets
// Murderous Intent's final damage. The attack's own base has none, so the
// opening lines must come out at the bare multiplier.
TEST(ComputeCombatParamsTest, AHalfOfASwingCanCarryItsOwnFinalDamage) {
  Skill strike;
  strike.set_name("Assassinate");
  strike.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(strike, JOB_ADVANCEMENT_SWORDMAN);
  strike.set_max_level(30);
  strike.set_max_enemies(1);
  strike.set_lines(2);
  strike.mutable_base()->set_skill_pct(2.00);
  SwingHit* blow = strike.add_extra_hit();
  blow->set_label("Finishing Blow");
  blow->set_lines(2);
  blow->mutable_base()->set_skill_pct(2.00);
  blow->mutable_base()->set_final_dmg_pct(0.50);

  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}}, {{"assassinate", strike}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 1);
  ASSERT_TRUE(state.character.LearnSkill(strike, 1));

  CombatParams params = ComputeCombatParams(state);
  ASSERT_EQ(params.attacks.size(), 2u);
  // Four basic attacks' worth from the opening half, and four more from the
  // blow, raised by half again: ten.
  double poke = params.attacks[0].damage_per_hit[0];
  EXPECT_NEAR(params.attacks[1].damage_per_hit[0], poke * 10.0, 1e-6);

  // Set on the attack instead, it applies to both halves, and the same skill is
  // worth twelve. Separating that is why this field exists.
  Skill whole = strike;
  whole.mutable_extra_hit(0)->mutable_base()->clear_final_dmg_pct();
  whole.mutable_base()->set_final_dmg_pct(0.50);
  state.MutateSkills([&](auto& skills) { skills["assassinate"] = whole; });
  EXPECT_NEAR(ComputeCombatParams(state).attacks[1].damage_per_hit[0],
              poke * 12.0, 1e-6);
}

// Greater Vessel of Light's shape: one passive that adds a strike to two
// attacks and widens one of them. The grant is merged into the target skill
// before its attack is built, so the fight's damage already includes it.
TEST(ComputeCombatParamsTest, APassiveHandsStrikesAndReachToSkillsItNames) {
  Skill charge;
  charge.set_name("Divine Charge");
  charge.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(charge, JOB_ADVANCEMENT_SWORDMAN);
  charge.set_max_level(20);
  charge.set_max_enemies(8);
  charge.set_lines(4);
  charge.mutable_base()->set_skill_pct(2.53);
  Skill vessel;
  vessel.set_name("Greater Vessel of Light");
  vessel.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(vessel, JOB_ADVANCEMENT_SWORDMAN);
  vessel.set_max_level(10);
  SkillBoost* boost = vessel.add_boost();
  boost->set_skill_name("Divine Charge");
  boost->set_lines(1);
  boost->set_max_enemies(1);
  boost->set_max_enemies_per_level(0.2);

  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}},
                  {{"divine_charge", charge}, {"vessel", vessel}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 30);
  ASSERT_TRUE(state.character.LearnSkill(charge, 1));

  // Unboosted first: four strikes across eight enemies.
  CombatParams bare = ComputeCombatParams(state);
  ASSERT_EQ(bare.attacks.size(), 2u);
  double one_line = bare.attacks[1].damage_per_hit[0] / 4.0;
  EXPECT_EQ(bare.attacks[1].max_enemies, 8);

  // At level 1 the vessel adds one strike and one enemy.
  ASSERT_TRUE(state.character.LearnSkill(vessel, 1));
  CombatParams params = ComputeCombatParams(state);
  ASSERT_EQ(params.attacks.size(), 2u);
  EXPECT_EQ(params.attacks[1].max_enemies, 9);
  EXPECT_DOUBLE_EQ(params.attacks[1].damage_per_hit[0], 5.0 * one_line);

  // The reach grows on its ladder, at the sixth level.
  ASSERT_TRUE(state.character.LearnSkill(vessel, 4));  // level 5
  EXPECT_EQ(ComputeCombatParams(state).attacks[1].max_enemies, 9);
  ASSERT_TRUE(state.character.LearnSkill(vessel, 1));  // level 6
  EXPECT_EQ(ComputeCombatParams(state).attacks[1].max_enemies, 10);
}

// Heaven's Hammer - Cooldown Cutter's shape: a passive that removes a share of
// the named skill's cooldown, at every level of that skill.
TEST(ComputeCombatParamsTest, ABoostCanShortenTheWaitOfTheSkillItNames) {
  Skill hammer;
  hammer.set_name("Heaven's Hammer");
  hammer.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(hammer, JOB_ADVANCEMENT_SWORDMAN);
  hammer.set_max_level(30);
  hammer.set_max_enemies(15);
  hammer.set_lines(8);
  hammer.set_cooldown_seconds(29.5);
  hammer.set_cooldown_seconds_per_level(-0.5);
  hammer.mutable_base()->set_skill_pct(4.46);
  Skill hyper;
  hyper.set_name("Heaven's Hammer - Cooldown Cutter");
  hyper.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(hyper, JOB_ADVANCEMENT_SWORDMAN);
  hyper.set_max_level(1);
  SkillBoost* boost = hyper.add_boost();
  boost->set_skill_name("Heaven's Hammer");
  boost->set_cooldown_pct(0.30);

  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}},
                  {{"hammer", hammer}, {"hyper", hyper}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 32);
  ASSERT_TRUE(state.character.LearnSkill(hammer, 1));

  double factor = GameSpeedFactor(state.character.proto().level());
  CombatParams bare = ComputeCombatParams(state);
  ASSERT_EQ(bare.attacks.size(), 2u);
  EXPECT_DOUBLE_EQ(bare.attacks[1].cooldown_seconds, 29.5 * factor);

  ASSERT_TRUE(state.character.LearnSkill(hyper, 1));
  EXPECT_DOUBLE_EQ(ComputeCombatParams(state).attacks[1].cooldown_seconds,
                   29.5 * 0.7 * factor);

  // The same share at a higher skill level, where the cooldown is shorter: the
  // cut applies to the whole of it, not to its level-1 value.
  ASSERT_TRUE(state.character.LearnSkill(hammer, 29));
  EXPECT_DOUBLE_EQ(ComputeCombatParams(state).attacks[1].cooldown_seconds,
                   15.0 * 0.7 * factor);
}

// The Shadow Assault Enhancement's shape: more dashes in the one press, each
// taking its own time, and a second off the wait for every three levels.
TEST(ComputeCombatParamsTest, ABoostCanAddDashesAndCutWholeSeconds) {
  Skill assault;
  assault.set_name("Shadow Assault");
  assault.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(assault, JOB_ADVANCEMENT_SWORDMAN);
  assault.set_max_level(30);
  assault.set_max_enemies(12);
  assault.set_lines(6);
  assault.set_casts(4);
  assault.set_cast_interval_ms(420);
  assault.set_base_delay_ms(1680);
  assault.set_cooldown_seconds(60.0);
  assault.mutable_base()->set_skill_pct(7.40);
  Skill core;
  core.set_name("Shadow Assault Boost");
  core.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(core, JOB_ADVANCEMENT_SWORDMAN);
  core.set_max_level(30);
  SkillBoost* boost = core.add_boost();
  boost->set_skill_name("Shadow Assault");
  boost->set_levels_per_cast(15);
  boost->set_cooldown_levels_per_second(3);

  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}},
                  {{"assault", assault}, {"core", core}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 32);
  ASSERT_TRUE(state.character.LearnSkill(assault, 1));

  double factor = GameSpeedFactor(state.character.proto().level());
  CombatParams bare = ComputeCombatParams(state);
  ASSERT_EQ(bare.attacks.size(), 2u);
  EXPECT_EQ(bare.attacks[1].strikes_in_sequence, 4);
  EXPECT_DOUBLE_EQ(bare.attacks[1].cooldown_seconds, 60.0 * factor);
  double bare_swing = bare.attacks[1].swing_seconds;

  // Level 1 takes ceil(1/3), one second; level 4 takes two.
  ASSERT_TRUE(state.character.LearnSkill(core, 1));
  CombatParams one = ComputeCombatParams(state);
  EXPECT_EQ(one.attacks[1].strikes_in_sequence, 5);
  EXPECT_DOUBLE_EQ(one.attacks[1].cooldown_seconds, 59.0 * factor);
  EXPECT_NEAR(one.attacks[1].swing_seconds, bare_swing * 2100.0 / 1680.0, 1e-9);
  ASSERT_TRUE(state.character.LearnSkill(core, 3));
  EXPECT_DOUBLE_EQ(ComputeCombatParams(state).attacks[1].cooldown_seconds,
                   58.0 * factor);
  // A second dash at 16, ceil(16/15).
  ASSERT_TRUE(state.character.LearnSkill(core, 11));
  EXPECT_EQ(ComputeCombatParams(state).attacks[1].strikes_in_sequence, 5);
  ASSERT_TRUE(state.character.LearnSkill(core, 1));
  EXPECT_EQ(ComputeCombatParams(state).attacks[1].strikes_in_sequence, 6);
}

// Creeping Toxin's shape: a summon that upgrades its own pulse instead of
// another skill's attack. That's what a form naming no skill means.
TEST(ComputeCombatParamsTest, ASummonCanUpgradeItsOwnPulse) {
  Skill toxin;
  toxin.set_name("Creeping Toxin");
  toxin.set_kind(SKILL_KIND_AUTO_ATTACK);
  PlaceIn(toxin, JOB_ADVANCEMENT_SWORDMAN);
  toxin.set_max_level(10);
  toxin.set_max_enemies(10);
  toxin.set_cast_interval_seconds(1.0);
  toxin.mutable_base()->set_skill_pct(1.00);
  EmpoweredForm* form = toxin.add_empowered_form();
  form->set_casts_per_trigger(4);
  form->set_lines(4);
  form->mutable_base()->set_skill_pct(2.00);
  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}}, {{"creeping_toxin", toxin}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 1);
  ASSERT_TRUE(state.character.LearnSkill(toxin, 1));

  CombatParams params = ComputeCombatParams(state);
  ASSERT_EQ(params.auto_attacks.size(), 1u);
  const AttackOption& pulse = params.auto_attacks[0];
  EXPECT_EQ(pulse.empowered_every, 4);
  ASSERT_NE(pulse.empowered, nullptr);
  // Eight times the pulse: twice the damage, four lines instead of one.
  EXPECT_DOUBLE_EQ(pulse.empowered->damage_per_hit[0],
                   8.0 * pulse.damage_per_hit[0]);
  // It replaces a pulse, so it runs on the summon's clock and never costs an
  // attack.
  EXPECT_DOUBLE_EQ(pulse.empowered->swing_seconds, 0.0);
  // Reach wasn't set, so it reaches exactly as far as the pulse it replaces.
  EXPECT_EQ(pulse.empowered->max_enemies, 10);
}

// Greater Empowered Arrows' shape: one passive, one SP ladder, two attacks
// upgraded. Each form names the attack it replaces, and neither applies to the
// other.
TEST(ComputeCombatParamsTest, OneSkillCanEmpowerTwoDifferentSwings) {
  Skill piercing;
  piercing.set_name("Piercing Arrow II");
  piercing.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(piercing, JOB_ADVANCEMENT_SWORDMAN);
  piercing.set_max_level(30);
  piercing.set_max_enemies(8);
  piercing.set_lines(5);
  piercing.mutable_base()->set_skill_pct(1.00);
  Skill snipe = piercing;
  snipe.set_name("Snipe");
  snipe.set_max_enemies(1);
  snipe.set_lines(9);

  Skill greater;
  greater.set_name("Greater Empowered Arrows");
  greater.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(greater, JOB_ADVANCEMENT_SWORDMAN);
  greater.set_max_level(20);
  EmpoweredForm* arrow = greater.add_empowered_form();
  arrow->set_skill_name("Piercing Arrow II");
  arrow->set_casts_per_trigger(4);
  arrow->set_max_enemies(10);
  arrow->set_lines(6);
  arrow->mutable_base()->set_skill_pct(2.00);
  EmpoweredForm* shot = greater.add_empowered_form();
  shot->set_skill_name("Snipe");
  shot->set_casts_per_trigger(4);
  shot->set_max_enemies(1);
  shot->set_lines(10);
  shot->mutable_base()->set_skill_pct(3.00);

  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}},
                  {{"piercing_arrow_ii", piercing},
                   {"snipe", snipe},
                   {"greater_empowered_arrows", greater}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 3);
  ASSERT_TRUE(state.character.LearnSkill(piercing, 1));
  ASSERT_TRUE(state.character.LearnSkill(snipe, 1));
  ASSERT_TRUE(state.character.LearnSkill(greater, 1));

  CombatParams params = ComputeCombatParams(state);
  int arrow_at = -1;
  int snipe_at = -1;
  for (int i = 0; i < static_cast<int>(params.attacks.size()); ++i) {
    if (params.attacks[i].name == "Piercing Arrow II") {
      arrow_at = i;
    }
    if (params.attacks[i].name == "Snipe") {
      snipe_at = i;
    }
  }
  ASSERT_GE(arrow_at, 0);
  ASSERT_GE(snipe_at, 0);
  const AttackOption& upgraded_arrow = params.attacks[arrow_at];
  const AttackOption& upgraded_snipe = params.attacks[snipe_at];
  ASSERT_NE(upgraded_arrow.empowered, nullptr);
  ASSERT_NE(upgraded_snipe.empowered, nullptr);
  EXPECT_EQ(upgraded_arrow.empowered->name, "Empowered Piercing Arrow II");
  EXPECT_EQ(upgraded_snipe.empowered->name, "Empowered Snipe");
  // Each form has its own reach and multiplier, not the other's.
  EXPECT_EQ(upgraded_arrow.empowered->max_enemies, 10);
  EXPECT_EQ(upgraded_snipe.empowered->max_enemies, 1);
  // 6 lines of 200% against the arrow's 5 of 100%, and 10 of 300% against the
  // shot's 9 of 100%.
  EXPECT_DOUBLE_EQ(upgraded_arrow.empowered->damage_per_hit[0],
                   2.4 * upgraded_arrow.damage_per_hit[0]);
  EXPECT_DOUBLE_EQ(upgraded_snipe.empowered->damage_per_hit[0],
                   (10.0 * 3.0 / 9.0) * upgraded_snipe.damage_per_hit[0]);
}

// The Marksman's Extra Strike hypers add a strike to the attack's secondary
// hits (the arrow's fragment, and the mark the empowered shot spends), not to
// the attack's own lines.
TEST(ComputeCombatParamsTest, ABoostAddsAStrikeToASwingsSecondHits) {
  Skill piercing;
  piercing.set_name("Piercing Arrow II");
  piercing.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(piercing, JOB_ADVANCEMENT_SWORDMAN);
  piercing.set_max_level(30);
  piercing.set_max_enemies(8);
  piercing.set_lines(5);
  piercing.set_lead_lines(4);
  piercing.set_lead_enemies(2);
  piercing.mutable_base()->set_skill_pct(1.00);
  piercing.mutable_base()->set_lead_pct(2.00);

  Skill greater;
  greater.set_name("Greater Empowered Arrows");
  greater.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(greater, JOB_ADVANCEMENT_SWORDMAN);
  greater.set_max_level(20);
  EmpoweredForm* form = greater.add_empowered_form();
  form->set_skill_name("Piercing Arrow II");
  form->set_casts_per_trigger(4);
  form->set_max_enemies(10);
  form->set_lines(6);
  form->mutable_base()->set_skill_pct(2.00);
  SwingHit* burst = form->add_extra_hit();
  burst->set_label("Fragment");
  burst->set_lines(10);
  burst->mutable_base()->set_skill_pct(2.00);

  Skill extra;
  extra.set_name("Piercing Arrow - Extra Strike");
  extra.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(extra, JOB_ADVANCEMENT_SWORDMAN);
  extra.set_max_level(1);

  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}},
                  {{"piercing_arrow_ii", piercing},
                   {"greater_empowered_arrows", greater},
                   {"piercing_arrow_extra_strike", extra}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 3);
  ASSERT_TRUE(state.character.LearnSkill(piercing, 1));
  ASSERT_TRUE(state.character.LearnSkill(greater, 1));
  ASSERT_TRUE(state.character.LearnSkill(extra, 1));

  CombatParams plain = ComputeCombatParams(state);
  const AttackOption* before = FindAttack(plain, "Piercing Arrow II");
  ASSERT_NE(before, nullptr);
  ASSERT_NE(before->empowered, nullptr);
  double lead = before->lead_damage[0];
  double swing = before->damage_per_hit[0];
  double form_swing = before->empowered->damage_per_hit[0];

  state.MutateSkills([&](auto& skills) {
    SkillBoost* boost = skills["piercing_arrow_extra_strike"].add_boost();
    boost->set_skill_name("Piercing Arrow II");
    boost->set_lines(1);
    boost->set_extra_hit_lines(1);
    boost->set_reach(BOOST_REACH_BOTH);
  });
  CombatParams boosted = ComputeCombatParams(state);
  const AttackOption* after = FindAttack(boosted, "Piercing Arrow II");
  ASSERT_NE(after, nullptr);
  ASSERT_NE(after->empowered, nullptr);
  // Five lines to six, and the fragment's four to five.
  EXPECT_NEAR(after->damage_per_hit[0], swing * 6.0 / 5.0, 1e-9);
  EXPECT_NEAR(after->lead_damage[0], lead * 5.0 / 4.0, 1e-9);
  EXPECT_EQ(after->lead_enemies, 2);
  // The form gains both: six lines to seven, and its explosion's ten to eleven.
  // Its damage is the two combined, so they're checked together.
  EXPECT_NEAR(after->empowered->damage_per_hit[0],
              form_swing * (7.0 * 2.0 + 11.0 * 2.0) / (6.0 * 2.0 + 10.0 * 2.0),
              1e-9);
}

// A boost naming an attack applies to the normal form, to both, or to the
// empowered form only, as its reach field says.
TEST(ComputeCombatParamsTest, ABoostLandsWhereItsReachSays) {
  Skill piercing;
  piercing.set_name("Piercing Arrow II");
  piercing.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(piercing, JOB_ADVANCEMENT_SWORDMAN);
  piercing.set_max_level(30);
  piercing.set_max_enemies(8);
  piercing.set_lines(5);
  piercing.mutable_base()->set_skill_pct(1.00);

  Skill greater;
  greater.set_name("Greater Empowered Arrows");
  greater.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(greater, JOB_ADVANCEMENT_SWORDMAN);
  greater.set_max_level(20);
  EmpoweredForm* form = greater.add_empowered_form();
  form->set_skill_name("Piercing Arrow II");
  form->set_casts_per_trigger(4);
  form->set_max_enemies(10);
  form->set_lines(6);
  form->mutable_base()->set_skill_pct(2.00);

  Skill spread;
  spread.set_name("Piercing Arrow - Spread");
  spread.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(spread, JOB_ADVANCEMENT_SWORDMAN);
  spread.set_max_level(1);
  SkillBoost* boost = spread.add_boost();
  boost->set_skill_name("Piercing Arrow II");
  boost->set_max_enemies(2);
  boost->mutable_effect()->set_damage_pct(0.20);

  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}},
                  {{"piercing_arrow_ii", piercing},
                   {"greater_empowered_arrows", greater},
                   {"piercing_arrow_spread", spread}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 3);
  ASSERT_TRUE(state.character.LearnSkill(piercing, 1));
  ASSERT_TRUE(state.character.LearnSkill(greater, 1));
  ASSERT_TRUE(state.character.LearnSkill(spread, 1));

  // Stopping at the normal form: the empowered form keeps its own reach and
  // damage, as every empowered form did before hypers.
  CombatParams stops = ComputeCombatParams(state);
  const AttackOption* arrow = FindAttack(stops, "Piercing Arrow II");
  ASSERT_NE(arrow, nullptr);
  ASSERT_NE(arrow->empowered, nullptr);
  EXPECT_EQ(arrow->max_enemies, 10);
  EXPECT_EQ(arrow->empowered->max_enemies, 10);
  double plain_form = arrow->empowered->damage_per_hit[0];

  state.MutateSkills([](auto& skills) {
    skills["piercing_arrow_spread"].mutable_boost(0)->set_reach(
        BOOST_REACH_BOTH);
  });
  CombatParams follows = ComputeCombatParams(state);
  arrow = FindAttack(follows, "Piercing Arrow II");
  ASSERT_NE(arrow, nullptr);
  ASSERT_NE(arrow->empowered, nullptr);
  EXPECT_EQ(arrow->max_enemies, 10);
  EXPECT_EQ(arrow->empowered->max_enemies, 12);
  // The 20% bonus for the named skill only, now applied twice.
  EXPECT_NEAR(arrow->empowered->damage_per_hit[0], plain_form * 1.2, 1e-9);

  // Empowered form only: the normal attack is unchanged, which is what the
  // Paladin's Blast node needs for Divine Brand's own tier.
  double plain_swing = arrow->damage_per_hit[0] / 1.2;
  state.MutateSkills([](auto& skills) {
    skills["piercing_arrow_spread"].mutable_boost(0)->set_reach(
        BOOST_REACH_EMPOWERED);
  });
  CombatParams form_only = ComputeCombatParams(state);
  arrow = FindAttack(form_only, "Piercing Arrow II");
  ASSERT_NE(arrow, nullptr);
  ASSERT_NE(arrow->empowered, nullptr);
  EXPECT_EQ(arrow->max_enemies, 8);
  EXPECT_EQ(arrow->empowered->max_enemies, 12);
  EXPECT_NEAR(arrow->damage_per_hit[0], plain_swing, 1e-9);
  EXPECT_NEAR(arrow->empowered->damage_per_hit[0], plain_form * 1.2, 1e-9);
}

// An attack that always crits says so on itself, and it doesn't affect the next
// attack, the same as ignored defence on an attack.
TEST(ComputeCombatParamsTest, ACertainCritRidesOnlyItsOwnSwing) {
  Skill snipe;
  snipe.set_name("Snipe");
  snipe.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(snipe, JOB_ADVANCEMENT_SWORDMAN);
  snipe.set_max_level(30);
  snipe.set_max_enemies(1);
  snipe.mutable_base()->set_skill_pct(1.00);
  snipe.mutable_base()->set_crit_rate(1.0);
  Skill plain = snipe;
  plain.set_name("Plain Shot");
  plain.clear_base();
  plain.mutable_base()->set_skill_pct(1.00);

  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}},
                  {{"snipe", snipe}, {"plain_shot", plain}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 2);
  ASSERT_TRUE(state.character.LearnSkill(snipe, 1));
  ASSERT_TRUE(state.character.LearnSkill(plain, 1));

  CombatParams params = ComputeCombatParams(state);
  int snipe_at = -1;
  int plain_at = -1;
  for (int i = 0; i < static_cast<int>(params.attacks.size()); ++i) {
    if (params.attacks[i].name == "Snipe") {
      snipe_at = i;
    }
    if (params.attacks[i].name == "Plain Shot") {
      plain_at = i;
    }
  }
  ASSERT_GE(snipe_at, 0);
  ASSERT_GE(plain_at, 0);
  // Same multiplier, same lines: the only difference is the certain crit.
  EXPECT_GT(params.attacks[snipe_at].damage_per_hit[0],
            params.attacks[plain_at].damage_per_hit[0]);
  EXPECT_DOUBLE_EQ(params.attacks[snipe_at].groups[0].rolls.crit_rate, 1.0);
  EXPECT_LT(params.attacks[plain_at].groups[0].rolls.crit_rate, 1.0);
}

// A summon lists its ignored defence under GMS's "[Passive Effects]", meaning
// the character keeps it, unlike an attack's, which lasts only for that attack.
// Arrow Illusion is an example.
TEST(ComputeCombatParamsTest, ASummonsIgnoredDefenceFollowsTheCharacter) {
  Skill plain;
  plain.set_name("Plain Shot");
  plain.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(plain, JOB_ADVANCEMENT_SWORDMAN);
  plain.set_max_level(20);
  plain.set_max_enemies(1);
  plain.mutable_base()->set_skill_pct(1.00);
  Skill illusion;
  illusion.set_name("Arrow Illusion");
  illusion.set_kind(SKILL_KIND_AUTO_ATTACK);
  PlaceIn(illusion, JOB_ADVANCEMENT_SWORDMAN);
  illusion.set_max_level(20);
  illusion.set_max_enemies(6);
  illusion.set_cast_interval_seconds(3.0);
  illusion.mutable_base()->set_skill_pct(1.00);
  illusion.mutable_passive()->set_ied_pct(0.30);

  GameState state({}, {}, {}, {{"snail", MakeArmouredMob("Snail", 15, 60)}},
                  {{"field", TwoSnailMap()}},
                  {{"plain_shot", plain}, {"arrow_illusion", illusion}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 2);
  ASSERT_TRUE(state.character.LearnSkill(plain, 1));

  CombatParams before = ComputeCombatParams(state);
  ASSERT_EQ(before.attacks.size(), 2u);
  double swing_before = before.attacks[1].damage_per_hit[0];

  ASSERT_TRUE(state.character.LearnSkill(illusion, 1));
  CombatParams after = ComputeCombatParams(state);
  // The decoy's ignored defence boosts the character's own attack, as GMS's
  // "[Passive Effects]" means. Written in `base`, it would have stayed with the
  // decoy, like Radiant Evil's.
  EXPECT_GT(after.attacks[1].damage_per_hit[0], swing_before);
}

// Bolt Surplus's extra strike applies to the attacks the character chooses
// between and nothing else: not the basic attack, which lands once, and not a
// summon, which they never used.
TEST(ComputeCombatParamsTest, AnExtraStrikeReachesOnlyMultiHitSwings) {
  Skill snipe;
  snipe.set_name("Snipe");
  snipe.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(snipe, JOB_ADVANCEMENT_SWORDMAN);
  snipe.set_max_level(30);
  snipe.set_max_enemies(1);
  snipe.set_lines(9);
  snipe.mutable_base()->set_skill_pct(1.00);
  Skill illusion;
  illusion.set_name("Arrow Illusion");
  illusion.set_kind(SKILL_KIND_AUTO_ATTACK);
  PlaceIn(illusion, JOB_ADVANCEMENT_SWORDMAN);
  illusion.set_max_level(20);
  illusion.set_max_enemies(6);
  illusion.set_lines(4);
  illusion.set_cast_interval_seconds(3.0);
  illusion.mutable_base()->set_skill_pct(1.00);
  Skill surplus;
  surplus.set_name("Bolt Surplus");
  surplus.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(surplus, JOB_ADVANCEMENT_SWORDMAN);
  surplus.set_max_level(10);
  surplus.mutable_base()->set_bonus_attack_lines(1);

  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}},
                  {{"snipe", snipe},
                   {"arrow_illusion", illusion},
                   {"bolt_surplus", surplus}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 3);
  ASSERT_TRUE(state.character.LearnSkill(snipe, 1));
  ASSERT_TRUE(state.character.LearnSkill(illusion, 1));

  CombatParams before = ComputeCombatParams(state);
  ASSERT_EQ(before.attacks.size(), 2u);
  ASSERT_EQ(before.auto_attacks.size(), 1u);
  double poke_before = before.attacks[0].damage_per_hit[0];
  double snipe_before = before.attacks[1].damage_per_hit[0];
  double pulse_before = before.auto_attacks[0].damage_per_hit[0];

  ASSERT_TRUE(state.character.LearnSkill(surplus, 1));
  CombatParams after = ComputeCombatParams(state);
  // Nine lines become ten; the basic attack's one line and the summon's four
  // are unchanged.
  EXPECT_DOUBLE_EQ(after.attacks[1].damage_per_hit[0],
                   snipe_before * 10.0 / 9.0);
  EXPECT_DOUBLE_EQ(after.attacks[0].damage_per_hit[0], poke_before);
  EXPECT_DOUBLE_EQ(after.auto_attacks[0].damage_per_hit[0], pulse_before);
}

// An empowered attack lands its own secondary hit like a normal one: Empowered
// Snipe spends the mark Snipe left on its target.
// HEXA Hurricane's Shootout Mode: a labelled form is a mode of the attack
// itself. It goes by its label, keeps its own animation, and takes every
// bonus aimed at the attack, though no boost names the form.
TEST(ComputeCombatParamsTest, AModeOfAnAttackTakesTheAttacksBoosts) {
  Skill volley;
  volley.set_name("Volley");
  volley.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(volley, JOB_ADVANCEMENT_SWORDMAN);
  volley.set_max_level(30);
  volley.set_base_delay_ms(120);
  volley.set_fixed_delay(true);
  volley.mutable_base()->set_skill_pct(1.00);
  EmpoweredForm* mode = volley.add_empowered_form();
  mode->set_label("Rapid Mode");
  mode->set_casts_per_trigger(2);
  mode->set_base_delay_ms(90);
  mode->mutable_base()->set_skill_pct(2.00);

  Skill reinforce;
  reinforce.set_name("Volley - Reinforce");
  reinforce.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(reinforce, JOB_ADVANCEMENT_SWORDMAN);
  reinforce.set_max_level(1);

  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}},
                  {{"volley", volley}, {"volley_reinforce", reinforce}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 2);
  ASSERT_TRUE(state.character.LearnSkill(volley, 1));
  ASSERT_TRUE(state.character.LearnSkill(reinforce, 1));

  CombatParams plain = ComputeCombatParams(state);
  const AttackOption* before = FindAttack(plain, "Volley");
  ASSERT_NE(before, nullptr);
  ASSERT_NE(before->empowered, nullptr);
  EXPECT_EQ(before->empowered->name, "Rapid Mode");
  EXPECT_EQ(before->empowered->credit, "Volley");
  EXPECT_NEAR(before->empowered->swing_seconds / before->swing_seconds, 0.75,
              1e-9);
  double form_swing = before->empowered->damage_per_hit[0];

  state.MutateSkills([](auto& skills) {
    SkillBoost* boost = skills["volley_reinforce"].add_boost();
    boost->set_skill_name("Volley");
    boost->mutable_effect()->set_damage_pct(0.30);
  });
  CombatParams boosted = ComputeCombatParams(state);
  const AttackOption* after = FindAttack(boosted, "Volley");
  ASSERT_NE(after, nullptr);
  ASSERT_NE(after->empowered, nullptr);
  EXPECT_GT(after->empowered->damage_per_hit[0], form_swing)
      << "a boost naming the attack reaches its mode";
}

TEST(ComputeCombatParamsTest, AnEmpoweredFormLandsItsOwnSecondHit) {
  Skill snipe;
  snipe.set_name("Snipe");
  snipe.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(snipe, JOB_ADVANCEMENT_SWORDMAN);
  snipe.set_max_level(30);
  snipe.set_max_enemies(1);
  snipe.set_lines(9);
  snipe.mutable_base()->set_skill_pct(1.00);

  Skill greater;
  greater.set_name("Greater Empowered Arrows");
  greater.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(greater, JOB_ADVANCEMENT_SWORDMAN);
  greater.set_max_level(20);
  EmpoweredForm* shot = greater.add_empowered_form();
  shot->set_skill_name("Snipe");
  shot->set_casts_per_trigger(4);
  shot->set_max_enemies(1);
  shot->set_lines(10);
  shot->mutable_base()->set_skill_pct(1.00);
  SwingHit* mark = shot->add_extra_hit();
  mark->set_label("Marked Target");
  mark->set_lines(5);
  mark->mutable_base()->set_skill_pct(2.00);

  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}},
                  {{"snipe", snipe}, {"greater_empowered_arrows", greater}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 2);
  ASSERT_TRUE(state.character.LearnSkill(snipe, 1));
  ASSERT_TRUE(state.character.LearnSkill(greater, 1));

  CombatParams params = ComputeCombatParams(state);
  ASSERT_EQ(params.attacks.size(), 2u);
  const AttackOption& shot_at = params.attacks[1];
  ASSERT_NE(shot_at.empowered, nullptr);
  // Ten lines of 100% and five of 200%, against the normal nine of 100%.
  EXPECT_DOUBLE_EQ(shot_at.empowered->damage_per_hit[0],
                   (20.0 / 9.0) * shot_at.damage_per_hit[0]);
  // Each part rolls separately, so the mark is a group beside the attack's.
  EXPECT_EQ(shot_at.empowered->groups.size(), 2u);
}

// A skill timed by attacks landed goes on its own list, apart from those timed
// in seconds. The fight has to count something for these and nothing for the
// others.
TEST(ComputeCombatParamsTest, ASwingClockedSkillLandsOnTheTriggeredList) {
  Skill mirage;
  mirage.set_name("Speed Mirage");
  mirage.set_kind(SKILL_KIND_AUTO_ATTACK);
  PlaceIn(mirage, JOB_ADVANCEMENT_SWORDMAN);
  mirage.set_max_level(20);
  mirage.set_max_enemies(6);
  mirage.set_lines(4);
  mirage.set_attacks_per_cast(4);
  mirage.mutable_base()->set_skill_pct(3.25);
  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}}, {{"speed_mirage", mirage}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 1);
  ASSERT_TRUE(state.character.LearnSkill(mirage, 1));

  CombatParams params = ComputeCombatParams(state);
  EXPECT_EQ(params.attacks.size(), 1u);  // only the basic attack
  EXPECT_TRUE(params.auto_attacks.empty());
  ASSERT_EQ(params.triggered_attacks.size(), 1u);
  EXPECT_EQ(params.triggered_attacks[0].name, "Speed Mirage");
  EXPECT_EQ(params.triggered_attacks[0].attacks_per_cast, 4);
  EXPECT_EQ(params.triggered_attacks[0].max_enemies, 6);
  EXPECT_GT(params.triggered_attacks[0].damage_per_hit[0], 0.0);
  // Counted in attacks, so pace scaling doesn't affect it.
  EXPECT_DOUBLE_EQ(params.triggered_attacks[0].interval_seconds, 0.0);
}

// Inhuman Speed: an own-clock part counted in attacks instead of seconds, and
// silenced by the buff its own skill casts.
TEST(ComputeCombatParamsTest, ASwingClockedHalfIsSilencedByItsOwnBuff) {
  Skill inhuman;
  inhuman.set_name("Inhuman Speed");
  inhuman.set_kind(SKILL_KIND_ACTIVE);
  PlaceIn(inhuman, JOB_ADVANCEMENT_SWORDMAN);
  inhuman.set_max_level(30);
  inhuman.set_cooldown_seconds(120.0);
  inhuman.mutable_buff()->set_duration_seconds(30.0);
  AutoMode* afterimage = inhuman.add_auto_mode();
  afterimage->set_label("Afterimage");
  afterimage->set_attacks_per_cast(10);
  afterimage->set_casts(5);
  afterimage->set_max_enemies(1);
  afterimage->set_lines(3);
  afterimage->set_silent_while_buff_stands(true);
  afterimage->mutable_base()->set_skill_pct(4.16);

  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}}, {{"inhuman", inhuman}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 1);
  ASSERT_TRUE(state.character.LearnSkill(inhuman, 1));

  CombatParams params = ComputeCombatParams(state);
  EXPECT_TRUE(params.auto_attacks.empty());
  ASSERT_EQ(params.triggered_attacks.size(), 1u);
  const AttackOption& half = params.triggered_attacks[0];
  EXPECT_EQ(half.name, "Inhuman Speed");
  EXPECT_EQ(half.attacks_per_cast, 10);
  EXPECT_EQ(half.strikes_per_pulse, 5);  // five shots in the second it's up
  EXPECT_EQ(half.max_enemies, 1);
  EXPECT_GT(half.damage_per_hit[0], 0.0);
  // Counted in attacks, so pace scaling doesn't affect it.
  EXPECT_DOUBLE_EQ(half.interval_seconds, 0.0);
  // And linked to the buff that silences it, in both the base and buffed
  // tables.
  ASSERT_EQ(params.buffs.size(), 1u);
  EXPECT_TRUE(half.silent_while_buff);
  EXPECT_EQ(half.needs_buff, 0);
  ASSERT_EQ(params.TriggeredAttacks(1).size(), 1u);
  EXPECT_TRUE(params.TriggeredAttacks(1)[0].silent_while_buff);
  EXPECT_EQ(params.TriggeredAttacks(1)[0].needs_buff, 0);
}

// A skill on its own clock carries its own levers onto its own hits, as a
// swing does, and onto nothing else: Radiant Evil's 20% IED, Thunder Sphere's
// damage to normal enemies, a pulse's boss damage. A step adds to them.
TEST(ComputeCombatParamsTest, ATimedAttacksOwnLeversReachOnlyItsHits) {
  Skill slash;
  slash.set_name("Slash Blast");
  slash.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(slash, JOB_ADVANCEMENT_SWORDMAN);
  slash.set_max_level(20);
  slash.mutable_base()->set_skill_pct(1.83);
  double timed[2] = {0.0, 0.0};
  double swung[2] = {0.0, 0.0};
  double stepped = 0.0;
  for (int pass = 0; pass < 3; ++pass) {
    Skill eye;
    eye.set_name("Radiant Evil");
    eye.set_kind(SKILL_KIND_AUTO_ATTACK);
    PlaceIn(eye, JOB_ADVANCEMENT_SWORDMAN);
    eye.set_max_level(20);
    eye.set_cast_interval_seconds(2.0);
    eye.mutable_base()->set_skill_pct(1.15);
    if (pass >= 1) {
      eye.mutable_base()->set_ied_pct(0.20);
    }
    if (pass == 2) {
      SkillStep* step = eye.add_step();
      step->set_from_level(1);
      step->mutable_base()->set_ied_pct(0.20);
    }
    GameState state({}, {}, {}, {{"snail", MakeArmouredMob("Snail", 15, 60)}},
                    {{"field", TwoSnailMap()}},
                    {{"slash_blast", slash}, {"radiant_evil", eye}});
    state.current_map = "field";
    EquipSword(state);
    GrantFirstJobSp(state, 2);
    ASSERT_TRUE(state.character.LearnSkill(slash, 1));
    ASSERT_TRUE(state.character.LearnSkill(eye, 1));
    CombatParams params = ComputeCombatParams(state);
    ASSERT_EQ(params.auto_attacks.size(), 1u);
    const AttackOption* swing = FindAttack(params, "Slash Blast");
    ASSERT_NE(swing, nullptr);
    if (pass == 2) {
      stepped = params.auto_attacks[0].damage_per_hit[0];
      continue;
    }
    timed[pass] = params.auto_attacks[0].damage_per_hit[0];
    swung[pass] = swing->damage_per_hit[0];
  }
  // 60% PDR, of which every character ignores 10%: 1 - 0.6 * 0.9 lands bare,
  // 1 - 0.6 * 0.9 * 0.8 with 20% more ignored, and 1 - 0.6 * 0.9 * 0.6 with
  // the step's 20% on top of the base's.
  EXPECT_NEAR(timed[1] / timed[0], 0.568 / 0.46, 1e-9);
  EXPECT_NEAR(stepped / timed[0], 0.676 / 0.46, 1e-9);
  EXPECT_NEAR(swung[1], swung[0], 1e-9);
}

// A Hero at the 6th job holding the shipped Sol Hecate at `level`, with a
// boss to hit. `book` is the three Hecate files, edited or not.
std::unique_ptr<GameState> HecateHero(const std::map<std::string, Skill>& book,
                                      int level) {
  Mob boss = MakeArmouredMob("Snail", 1000000, 60);
  boss.set_boss(true);
  auto owned = std::make_unique<GameState>(
      std::map<std::string, EquipPrototype>{}, std::map<std::string, Scroll>{},
      std::map<std::string, ItemPrototype>{},
      std::map<std::string, Mob>{{"snail", boss}},
      std::map<std::string, MapData>{{"field", TwoSnailMap()}}, book);
  GameState& state = *owned;
  state.current_map = "field";
  EquipSword(state);
  while (state.character.proto().job_stage() < kSixthJobStage) {
    state.character.AdvanceJob(JOB_HERO);
  }
  const HexaPrice price = HexaNodePrice(HEXA_NODE_KIND_COMMON, 0, level);
  state.character.AddSolErdaEnergy(price.energy);
  state.character.AddSolErdaFragments(price.fragments);
  EXPECT_TRUE(state.character.LearnSkill(book.at("sol_hecate"), level));
  return owned;
}

std::map<std::string, Skill> HecateBook() {
  const std::map<std::string, Skill>& skills = TestData<Skill>("skills");
  return {{"sol_hecate", skills.at("sol_hecate")},
          {"sol_hecate_styx", skills.at("sol_hecate_styx")},
          {"sol_hecate_phlegethon", skills.at("sol_hecate_phlegethon")}};
}

// The named attack on the swing list or the timed list, or null.
const AttackOption* AnyAttack(const CombatParams& params,
                              const std::string& name) {
  if (const AttackOption* swung = FindAttack(params, name)) {
    return swung;
  }
  for (const AttackOption& timed : params.auto_attacks) {
    if (timed.name == name) {
      return &timed;
    }
  }
  return nullptr;
}

// A `job` at the 6th job holding the shipped V skill `v_stem` at 30 and the
// line's HEXA node `hexa_stem` at `level`, plus `extra` stems it needs.
std::unique_ptr<GameState> NodeHolder(Job job, const std::string& v_stem,
                                      const std::string& hexa_stem, int level,
                                      const std::vector<std::string>& extra) {
  const std::map<std::string, Skill>& skills = TestData<Skill>("skills");
  std::map<std::string, Skill> book = {{v_stem, skills.at(v_stem)},
                                       {hexa_stem, skills.at(hexa_stem)}};
  for (const std::string& stem : extra) {
    book[stem] = skills.at(stem);
  }
  Mob boss = MakeArmouredMob("Snail", 1000000, 60);
  boss.set_boss(true);
  auto owned = std::make_unique<GameState>(
      std::map<std::string, EquipPrototype>{}, std::map<std::string, Scroll>{},
      std::map<std::string, ItemPrototype>{},
      std::map<std::string, Mob>{{"snail", boss}},
      std::map<std::string, MapData>{{"field", TwoSnailMap()}}, book);
  GameState& state = *owned;
  state.current_map = "field";
  EquipSword(state);
  while (state.character.proto().job_stage() < kSixthJobStage) {
    state.character.AdvanceJob(job);
  }
  state.character.AddVPoints(VNodeCost(V_NODE_KIND_ARCHETYPE, 0, 30));
  EXPECT_TRUE(state.character.LearnSkill(book.at(v_stem), 30));
  const HexaPrice price = HexaNodePrice(HEXA_NODE_KIND_ARCHETYPE, 0, level);
  state.character.AddSolErdaEnergy(price.energy);
  state.character.AddSolErdaFragments(price.fragments);
  EXPECT_TRUE(state.character.LearnSkill(book.at(hexa_stem), level));
  return owned;
}

// HEXA Hurricane as shipped, at 30 behind Hurricane Boost at 60: 575% a shot
// at 120ms, and Shootout Mode's 750% every other shot at 90ms.
TEST(ComputeCombatParamsTest, HexaHurricaneAlternatesWithShootoutMode) {
  const std::map<std::string, Skill>& skills = TestData<Skill>("skills");
  std::map<std::string, Skill> book = {
      {"hurricane_boost", skills.at("hurricane_boost")},
      {"hexa_hurricane", skills.at("hexa_hurricane")}};
  Mob boss = MakeArmouredMob("Snail", 1000000, 60);
  boss.set_boss(true);
  GameState state({}, {}, {}, {{"snail", boss}}, {{"field", TwoSnailMap()}},
                  book);
  state.current_map = "field";
  while (state.character.proto().job_stage() < kSixthJobStage) {
    state.character.AdvanceJob(JOB_BOW_MASTER);
  }
  EquipPrototype bow;
  bow.set_name("Bow");
  bow.set_equip_type(EQUIP_TYPE_BOW);
  bow.set_equip_slot(EQUIP_SLOT_PRIMARY_WEAPON);
  bow.set_attack_speed(ATTACK_SPEED_AVERAGE);
  bow.mutable_base_stats()->set_attack(100);
  state.character.PickUp(std::make_unique<EquipInstance>(bow));
  ASSERT_TRUE(state.character.Equip(0));
  state.character.AddVPoints(VNodeCost(V_NODE_KIND_BOOST, 0, 60));
  ASSERT_TRUE(state.character.LearnSkill(book.at("hurricane_boost"), 60));
  const HexaPrice price = HexaNodePrice(HEXA_NODE_KIND_MASTERY, 0, 30);
  state.character.AddSolErdaEnergy(price.energy);
  state.character.AddSolErdaFragments(price.fragments);
  ASSERT_TRUE(state.character.LearnSkill(book.at("hexa_hurricane"), 30));

  CombatParams params = ComputeCombatParams(state);
  const AttackOption* hurricane = FindAttack(params, "HEXA Hurricane");
  ASSERT_NE(hurricane, nullptr);
  ASSERT_NE(hurricane->empowered, nullptr);
  EXPECT_EQ(hurricane->empowered_every, 2);
  EXPECT_EQ(hurricane->empowered->name, "Shootout Mode");
  EXPECT_NEAR(hurricane->empowered->swing_seconds / hurricane->swing_seconds,
              90.0 / 120.0, 1e-9);
  EXPECT_NEAR(
      hurricane->empowered->damage_per_hit[0] / hurricane->damage_per_hit[0],
      750.0 / 575.0, 1e-9);
}

// HEXA Quad Star as shipped, at 30 behind Quad Star Boost at 60: 670% on 4
// enemies, and every 4th swing Enhanced HEXA Quad Star's 890% on 6.
TEST(ComputeCombatParamsTest, HexaQuadStarEnhancesEveryFourthSwing) {
  const std::map<std::string, Skill>& skills = TestData<Skill>("skills");
  std::map<std::string, Skill> book;
  for (const char* stem : {"quad_star_boost", "hexa_quad_star"}) {
    book[stem] = skills.at(stem);
  }
  Mob boss = MakeArmouredMob("Snail", 1000000, 60);
  boss.set_boss(true);
  GameState state({}, {}, {}, {{"snail", boss}}, {{"field", TwoSnailMap()}},
                  book);
  state.current_map = "field";
  while (state.character.proto().job_stage() < kSixthJobStage) {
    state.character.AdvanceJob(JOB_NIGHT_LORD);
  }
  EquipClaw(state);
  state.character.AddVPoints(VNodeCost(V_NODE_KIND_BOOST, 0, 60));
  ASSERT_TRUE(state.character.LearnSkill(book.at("quad_star_boost"), 60));
  const HexaPrice price = HexaNodePrice(HEXA_NODE_KIND_MASTERY, 0, 30);
  state.character.AddSolErdaEnergy(price.energy);
  state.character.AddSolErdaFragments(price.fragments);
  ASSERT_TRUE(state.character.LearnSkill(book.at("hexa_quad_star"), 30));

  CombatParams params = ComputeCombatParams(state);
  const AttackOption* quad = FindAttack(params, "HEXA Quad Star");
  ASSERT_NE(quad, nullptr);
  ASSERT_NE(quad->empowered, nullptr);
  EXPECT_EQ(quad->empowered_every, 4);
  EXPECT_EQ(quad->empowered->name, "Enhanced HEXA Quad Star");
  EXPECT_EQ(quad->max_enemies, 4);
  EXPECT_EQ(quad->empowered->max_enemies, 6);
  EXPECT_EQ(quad->lines, 4);
  EXPECT_EQ(quad->empowered->lines, 4);
  EXPECT_DOUBLE_EQ(quad->empowered->swing_seconds, quad->swing_seconds);
  EXPECT_NEAR(quad->empowered->damage_per_hit[0] / quad->damage_per_hit[0],
              890.0 / 670.0, 1e-9);
}

// HEXA Assassin's Mark as shipped, behind Night Lord's Mark Boost 60: a flat
// 65% for 310+7x% a star. Death Star's +100%p stops at Night Lord's Mark.
TEST(ComputeCombatParamsTest, HexaAssassinsMarkGoesWithoutDeathStarsPoints) {
  const std::map<std::string, Skill>& skills = TestData<Skill>("skills");
  std::map<std::string, Skill> book;
  for (const char* stem : {"quad_star_boost", "hexa_quad_star", "death_star",
                           "night_lords_mark_boost", "hexa_assassins_mark"}) {
    book[stem] = skills.at(stem);
  }
  Mob boss = MakeArmouredMob("Snail", 1000000, 60);
  boss.set_boss(true);
  GameState state({}, {}, {}, {{"snail", boss}}, {{"field", TwoSnailMap()}},
                  book);
  state.current_map = "field";
  while (state.character.proto().job_stage() < kSixthJobStage) {
    state.character.AdvanceJob(JOB_NIGHT_LORD);
  }
  while (state.character.proto().level() <
             book.at("death_star").required_level() ||
         state.character.hyper_sp() < 1) {
    state.character.LevelUp();
  }
  EquipClaw(state);
  ASSERT_TRUE(state.character.LearnSkill(book.at("death_star"), 1));
  state.character.AddVPoints(2 * VNodeCost(V_NODE_KIND_BOOST, 0, 60));
  ASSERT_TRUE(state.character.LearnSkill(book.at("quad_star_boost"), 60));
  ASSERT_TRUE(
      state.character.LearnSkill(book.at("night_lords_mark_boost"), 60));
  const HexaPrice price = HexaNodePrice(HEXA_NODE_KIND_MASTERY, 0, 30);
  state.character.AddSolErdaEnergy(3 * price.energy);
  state.character.AddSolErdaFragments(3 * price.fragments);
  ASSERT_TRUE(state.character.LearnSkill(book.at("hexa_quad_star"), 30));

  auto mark = [&state]() {
    CombatParams params = ComputeCombatParams(state);
    const AttackOption* quad = FindAttack(params, "HEXA Quad Star");
    EXPECT_NE(quad, nullptr);
    EXPECT_EQ(quad->final_attack_rolls.size(), 1u);
    EXPECT_NEAR(quad->final_attack_rolls[0].chance, 0.65, 1e-9);
    return quad->final_attack_rolls[0].damage[0];
  };
  ASSERT_TRUE(state.character.LearnSkill(book.at("hexa_assassins_mark"), 1));
  const double at_one = mark();
  ASSERT_TRUE(state.character.LearnSkill(book.at("hexa_assassins_mark"), 29));
  EXPECT_NEAR(mark() / at_one, 520.0 / 317.0, 1e-9);
}

// The HEXA Dark Flare node as shipped at 30, behind Showdown Boost 60: Dark
// Flare's 815% every 930ms, +60%p on both HEXA Quad Star throws, HEXA
// Showdown's 980% and Darkness Shuriken's 1420% x6 every 2s. Showdown Boost
// carries to both heirs.
TEST(ComputeCombatParamsTest, HexaDarkFlareNodeBuildsAllThree) {
  const std::map<std::string, Skill>& skills = TestData<Skill>("skills");
  std::map<std::string, Skill> book;
  for (const char* stem :
       {"quad_star_boost", "hexa_quad_star", "showdown_boost",
        "hexa_dark_flare", "hexa_showdown", "darkness_shuriken"}) {
    book[stem] = skills.at(stem);
  }
  Mob boss = MakeArmouredMob("Snail", 1000000, 60);
  boss.set_boss(true);
  GameState state({}, {}, {}, {{"snail", boss}}, {{"field", TwoSnailMap()}},
                  book);
  state.current_map = "field";
  while (state.character.proto().job_stage() < kSixthJobStage) {
    state.character.AdvanceJob(JOB_NIGHT_LORD);
  }
  EquipClaw(state);
  state.character.AddVPoints(2 * VNodeCost(V_NODE_KIND_BOOST, 0, 60));
  ASSERT_TRUE(state.character.LearnSkill(book.at("quad_star_boost"), 60));
  ASSERT_TRUE(state.character.LearnSkill(book.at("showdown_boost"), 60));
  const HexaPrice price = HexaNodePrice(HEXA_NODE_KIND_MASTERY, 0, 30);
  state.character.AddSolErdaEnergy(2 * price.energy);
  state.character.AddSolErdaFragments(2 * price.fragments);
  ASSERT_TRUE(state.character.LearnSkill(book.at("hexa_quad_star"), 30));
  ASSERT_TRUE(state.character.LearnSkill(book.at("hexa_dark_flare"), 30));
  EXPECT_FALSE(state.character.LearnSkill(book.at("darkness_shuriken"), 1));

  CombatParams params = ComputeCombatParams(state);
  const double factor = GameSpeedFactor(state.character.proto().level());
  const AttackOption* quad = FindAttack(params, "HEXA Quad Star");
  ASSERT_NE(quad, nullptr);
  ASSERT_NE(quad->empowered, nullptr);
  EXPECT_NEAR(quad->empowered->damage_per_hit[0] / quad->damage_per_hit[0],
              (890.0 + 60.0) / (670.0 + 60.0), 1e-9);

  const AttackOption* showdown = FindAttack(params, "HEXA Showdown");
  ASSERT_NE(showdown, nullptr);
  EXPECT_EQ(showdown->max_enemies, 7);
  EXPECT_EQ(showdown->lines, 2);

  const AttackOption* flare = nullptr;
  const AttackOption* shuriken = nullptr;
  for (const AttackOption& pulse : params.auto_attacks) {
    if (pulse.name == "HEXA Dark Flare") {
      flare = &pulse;
    }
    if (pulse.name == "Darkness Shuriken") {
      shuriken = &pulse;
    }
  }
  ASSERT_NE(flare, nullptr);
  ASSERT_NE(shuriken, nullptr);
  EXPECT_DOUBLE_EQ(flare->interval_seconds, 0.93 * factor);
  EXPECT_EQ(flare->max_enemies, 6);
  EXPECT_DOUBLE_EQ(shuriken->interval_seconds, 2.0 * factor);
  EXPECT_EQ(shuriken->max_enemies, 1);
  EXPECT_EQ(shuriken->lines, 6);
  // Showdown Boost's 180% final damage (and its IED) reach HEXA Dark Flare,
  // and nothing reaches the shuriken.
  const double raw = (1420.0 * 6) / 815.0;
  EXPECT_GT(flare->damage_per_hit[0] / shuriken->damage_per_hit[0] * raw,
            1.0 + 0.03 * 60);
}

// The HEXA Revenge of the Evil Eye node as shipped at 30, behind Evil Eye Boost
// 60: Revenge at 60% for 148% x5 on 10 with Punishment's 223% x5 on one every
// sixth landing, and HEXA Final Attack at 65% on one. Evil Eye - Reinforce
// reaches Revenge and Punishment both.
TEST(ComputeCombatParamsTest, HexaRevengeNodeRollsBothFinalAttacks) {
  const std::map<std::string, Skill>& skills = TestData<Skill>("skills");
  std::map<std::string, Skill> book;
  for (const char* stem :
       {"revenge_of_the_evil_eye", "evil_eye_boost", "evil_eye_reinforce",
        "hexa_revenge_of_the_evil_eye", "hexa_final_attack"}) {
    book[stem] = skills.at(stem);
  }
  Mob boss = MakeArmouredMob("Snail", 1000000, 60);
  boss.set_boss(true);
  GameState state({}, {}, {}, {{"snail", boss}}, {{"field", TwoSnailMap()}},
                  book);
  state.current_map = "field";
  while (state.character.proto().job_stage() < kSixthJobStage) {
    state.character.AdvanceJob(JOB_DARK_KNIGHT);
  }
  while (state.character.proto().level() <
             book.at("evil_eye_reinforce").required_level() ||
         state.character.hyper_sp() < 1) {
    state.character.LevelUp();
  }
  EquipPrototype spear;
  spear.set_name("Spear");
  spear.set_equip_type(EQUIP_TYPE_SPEAR);
  spear.set_equip_slot(EQUIP_SLOT_PRIMARY_WEAPON);
  spear.set_attack_speed(ATTACK_SPEED_AVERAGE);
  spear.mutable_base_stats()->set_attack(100);
  state.character.PickUp(std::make_unique<EquipInstance>(spear));
  state.character.Equip(0);
  state.character.AddVPoints(VNodeCost(V_NODE_KIND_BOOST, 0, 60));
  ASSERT_TRUE(state.character.LearnSkill(book.at("evil_eye_boost"), 60));
  const HexaPrice price = HexaNodePrice(HEXA_NODE_KIND_MASTERY, 0, 30);
  state.character.AddSolErdaEnergy(price.energy);
  state.character.AddSolErdaFragments(price.fragments);
  ASSERT_TRUE(
      state.character.LearnSkill(book.at("hexa_revenge_of_the_evil_eye"), 30));
  // The rider comes with the node.
  EXPECT_FALSE(state.character.LearnSkill(book.at("hexa_final_attack"), 1));

  auto rolls = [&state]() {
    CombatParams params = ComputeCombatParams(state);
    const AttackOption* swing = FindAttack(params, "Attack");
    EXPECT_NE(swing, nullptr);
    std::vector<FinalAttackRoll> found = swing->per_swing_final_attack_rolls;
    std::sort(found.begin(), found.end(),
              [](const FinalAttackRoll& a, const FinalAttackRoll& b) {
                return a.max_enemies > b.max_enemies;
              });
    return found;
  };
  std::vector<FinalAttackRoll> bare = rolls();
  ASSERT_EQ(bare.size(), 2u);
  const FinalAttackRoll& revenge = bare[0];
  EXPECT_DOUBLE_EQ(revenge.chance, 0.60);
  EXPECT_EQ(revenge.max_enemies, 10);
  EXPECT_EQ(revenge.extra_every, 6);
  EXPECT_EQ(revenge.extra_max_enemies, 1);
  EXPECT_NEAR(revenge.extra_damage[0] / revenge.damage[0], 223.0 / 148.0, 1e-9);
  EXPECT_NEAR(bare[1].chance, 0.65, 1e-6);
  EXPECT_EQ(bare[1].max_enemies, 1);

  ASSERT_TRUE(state.character.LearnSkill(book.at("evil_eye_reinforce"), 1));
  std::vector<FinalAttackRoll> reinforced = rolls();
  ASSERT_EQ(reinforced.size(), 2u);
  EXPECT_GT(reinforced[0].damage[0], 1.1 * revenge.damage[0]);
  EXPECT_GT(reinforced[0].extra_damage[0], 1.1 * revenge.extra_damage[0]);
  EXPECT_DOUBLE_EQ(reinforced[1].damage[0], bare[1].damage[0]);
}

// HEXA Evil Eye Shock as shipped at 30: it takes over from Shock III and the
// Dark Auras, and puts +37%p on Revenge and +55%p on Punishment.
TEST(ComputeCombatParamsTest, HexaEvilEyeShockReplacesShockThree) {
  const std::map<std::string, Skill>& skills = TestData<Skill>("skills");
  std::map<std::string, Skill> book;
  for (const char* stem : {"evil_eye_boost", "hexa_revenge_of_the_evil_eye",
                           "hexa_final_attack", "hexa_evil_eye_shock"}) {
    book[stem] = skills.at(stem);
  }
  Mob boss = MakeArmouredMob("Snail", 1000000, 60);
  boss.set_boss(true);
  GameState state({}, {}, {}, {{"snail", boss}}, {{"field", TwoSnailMap()}},
                  book);
  state.current_map = "field";
  while (state.character.proto().job_stage() < kSixthJobStage) {
    state.character.AdvanceJob(JOB_DARK_KNIGHT);
  }
  EquipPrototype spear;
  spear.set_name("Spear");
  spear.set_equip_type(EQUIP_TYPE_SPEAR);
  spear.set_equip_slot(EQUIP_SLOT_PRIMARY_WEAPON);
  spear.set_attack_speed(ATTACK_SPEED_AVERAGE);
  spear.mutable_base_stats()->set_attack(100);
  state.character.PickUp(std::make_unique<EquipInstance>(spear));
  state.character.Equip(0);
  state.character.AddVPoints(VNodeCost(V_NODE_KIND_BOOST, 0, 60));
  ASSERT_TRUE(state.character.LearnSkill(book.at("evil_eye_boost"), 60));
  const HexaPrice price = HexaNodePrice(HEXA_NODE_KIND_MASTERY, 0, 30);
  state.character.AddSolErdaEnergy(2 * price.energy);
  state.character.AddSolErdaFragments(2 * price.fragments);
  ASSERT_TRUE(
      state.character.LearnSkill(book.at("hexa_revenge_of_the_evil_eye"), 30));

  struct Seen {
    int revenge_modes = 0;
    int shock_parts = 0;
    FinalAttackRoll revenge;
  };
  auto look = [&state]() {
    CombatParams params = ComputeCombatParams(state);
    Seen seen;
    for (const AttackOption& pulse : params.auto_attacks) {
      seen.revenge_modes += pulse.name == "HEXA Revenge of the Evil Eye";
      seen.shock_parts += pulse.name == "HEXA Evil Eye Shock";
    }
    const AttackOption* swing = FindAttack(params, "Attack");
    EXPECT_NE(swing, nullptr);
    for (const FinalAttackRoll& roll : swing->per_swing_final_attack_rolls) {
      if (roll.extra_every > 0) {
        seen.revenge = roll;
      }
    }
    return seen;
  };
  const Seen before = look();
  EXPECT_EQ(before.revenge_modes, 2);
  EXPECT_EQ(before.shock_parts, 0);
  ASSERT_TRUE(state.character.LearnSkill(book.at("hexa_evil_eye_shock"), 30));
  const Seen after = look();
  EXPECT_EQ(after.revenge_modes, 0);
  EXPECT_EQ(after.shock_parts, 2);
  EXPECT_NEAR(after.revenge.damage[0] / before.revenge.damage[0],
              (148.0 + 37.0) / 148.0, 1e-6);
  EXPECT_NEAR(after.revenge.extra_damage[0] / before.revenge.extra_damage[0],
              (223.0 + 55.0) / 223.0, 1e-5);
}

// The HEXA Sudden Raid node as shipped, behind Death Star Boost 60: Sudden
// Raid at 820% on a flat 14s, its points on HEXA Assassin's Mark, and HEXA
// Death Star's Rampant every other cast with six Annihilates.
TEST(ComputeCombatParamsTest, HexaSuddenRaidNodeBuildsBothAndFeedsTheMark) {
  const std::map<std::string, Skill>& skills = TestData<Skill>("skills");
  std::map<std::string, Skill> book;
  for (const char* stem :
       {"quad_star_boost", "hexa_quad_star", "night_lords_mark_boost",
        "hexa_assassins_mark", "death_star_boost", "hexa_sudden_raid",
        "hexa_death_star"}) {
    book[stem] = skills.at(stem);
  }
  Mob boss = MakeArmouredMob("Snail", 1000000, 60);
  boss.set_boss(true);
  GameState state({}, {}, {}, {{"snail", boss}}, {{"field", TwoSnailMap()}},
                  book);
  state.current_map = "field";
  while (state.character.proto().job_stage() < kSixthJobStage) {
    state.character.AdvanceJob(JOB_NIGHT_LORD);
  }
  EquipClaw(state);
  state.character.AddVPoints(3 * VNodeCost(V_NODE_KIND_BOOST, 0, 60));
  for (const char* boost :
       {"quad_star_boost", "night_lords_mark_boost", "death_star_boost"}) {
    ASSERT_TRUE(state.character.LearnSkill(book.at(boost), 60));
  }
  const HexaPrice price = HexaNodePrice(HEXA_NODE_KIND_MASTERY, 0, 30);
  state.character.AddSolErdaEnergy(4 * price.energy);
  state.character.AddSolErdaFragments(4 * price.fragments);
  ASSERT_TRUE(state.character.LearnSkill(book.at("hexa_quad_star"), 30));
  ASSERT_TRUE(state.character.LearnSkill(book.at("hexa_assassins_mark"), 30));
  ASSERT_TRUE(state.character.LearnSkill(book.at("hexa_sudden_raid"), 1));

  auto mark = [&state]() {
    CombatParams params = ComputeCombatParams(state);
    const AttackOption* quad = FindAttack(params, "HEXA Quad Star");
    EXPECT_NE(quad, nullptr);
    EXPECT_EQ(quad->final_attack_rolls.size(), 1u);
    return quad->final_attack_rolls[0].damage[0];
  };
  const double at_one = mark();
  ASSERT_TRUE(state.character.LearnSkill(book.at("hexa_sudden_raid"), 29));
  EXPECT_NEAR(mark() / at_one, (520.0 + 60.0) / (520.0 + 2.0), 1e-9);

  CombatParams params = ComputeCombatParams(state);
  const double factor = GameSpeedFactor(state.character.proto().level());
  const AttackOption* raid = FindAttack(params, "HEXA Sudden Raid");
  ASSERT_NE(raid, nullptr);
  EXPECT_DOUBLE_EQ(raid->cooldown_seconds, 14.0 * factor);
  EXPECT_EQ(raid->max_enemies, 15);
  EXPECT_EQ(raid->lines, 7);

  const AttackOption* star = FindAttack(params, "HEXA Death Star");
  ASSERT_NE(star, nullptr);
  ASSERT_NE(star->empowered, nullptr);
  EXPECT_EQ(star->empowered_every, 2);
  EXPECT_EQ(star->empowered->name, "HEXA Death Star: Rampant");
  EXPECT_DOUBLE_EQ(star->cooldown_seconds, 14.0 * factor);
  // Death Star Boost's extra enemy reaches the star.
  EXPECT_EQ(star->max_enemies, 9);
  // Annihilate keeps its own eight while the boost widens the star, and each
  // of the six is an attack of its own, rolling the mark.
  const AttackOption& rampant = *star->empowered;
  EXPECT_EQ(rampant.max_enemies, 9);
  EXPECT_NEAR(rampant.damage_per_hit[0] / star->damage_per_hit[0],
              838.0 / 940.0, 1e-9);
  EXPECT_TRUE(rampant.wide_hit_damage.empty());
  ASSERT_NE(rampant.follow_up, nullptr);
  EXPECT_EQ(rampant.follow_ups, 6);
  EXPECT_EQ(rampant.follow_up->name, "Annihilate");
  EXPECT_EQ(rampant.follow_up->max_enemies, 8);
  EXPECT_EQ(rampant.follow_up->lines, 7);
  EXPECT_NEAR(rampant.follow_up->damage_per_hit[0] / star->damage_per_hit[0],
              709.0 / 940.0, 1e-9);
  EXPECT_EQ(rampant.follow_up->final_attack_rolls.size(), 1u);
}

// Hurricane's +50%p names only Arrow Stream in GMS's psdSkill, so learning
// HEXA Hurricane leaves HEXA Arrow Stream where it was.
TEST(ComputeCombatParamsTest, HexaArrowStreamGoesWithoutHurricanesPoints) {
  const std::map<std::string, Skill>& skills = TestData<Skill>("skills");
  std::map<std::string, Skill> book;
  for (const char* stem : {"arrow_blaster_boost", "hexa_arrow_stream",
                           "hurricane_boost", "hexa_hurricane"}) {
    book[stem] = skills.at(stem);
  }
  Mob boss = MakeArmouredMob("Snail", 1000000, 60);
  boss.set_boss(true);
  GameState state({}, {}, {}, {{"snail", boss}}, {{"field", TwoSnailMap()}},
                  book);
  state.current_map = "field";
  while (state.character.proto().job_stage() < kSixthJobStage) {
    state.character.AdvanceJob(JOB_BOW_MASTER);
  }
  EquipPrototype bow;
  bow.set_name("Bow");
  bow.set_equip_type(EQUIP_TYPE_BOW);
  bow.set_equip_slot(EQUIP_SLOT_PRIMARY_WEAPON);
  bow.set_attack_speed(ATTACK_SPEED_AVERAGE);
  bow.mutable_base_stats()->set_attack(100);
  state.character.PickUp(std::make_unique<EquipInstance>(bow));
  ASSERT_TRUE(state.character.Equip(0));
  state.character.AddVPoints(2 * VNodeCost(V_NODE_KIND_BOOST, 0, 60));
  ASSERT_TRUE(state.character.LearnSkill(book.at("arrow_blaster_boost"), 60));
  ASSERT_TRUE(state.character.LearnSkill(book.at("hurricane_boost"), 60));
  const HexaPrice price = HexaNodePrice(HEXA_NODE_KIND_MASTERY, 0, 30);
  state.character.AddSolErdaEnergy(2 * price.energy);
  state.character.AddSolErdaFragments(2 * price.fragments);
  ASSERT_TRUE(state.character.LearnSkill(book.at("hexa_arrow_stream"), 30));

  auto stream = [&state]() {
    CombatParams params = ComputeCombatParams(state);
    const AttackOption* attack = FindAttack(params, "HEXA Arrow Stream");
    EXPECT_NE(attack, nullptr);
    return attack->damage_per_hit[0];
  };
  const double before = stream();
  ASSERT_TRUE(state.character.LearnSkill(book.at("hexa_hurricane"), 30));
  EXPECT_DOUBLE_EQ(stream(), before);
}

// HEXA Arrow Stream as shipped at 30, one node behind Arrow Blaster Boost 60:
// 610% with Enhanced Arrow Stream's 650% on a 6-second clock, HEXA Arrow
// Blaster at the node's level, and Advanced Final Attack +378%p.
TEST(ComputeCombatParamsTest, HexaArrowStreamRebuildsArrowBlasterToo) {
  const std::map<std::string, Skill>& skills = TestData<Skill>("skills");
  std::map<std::string, Skill> book;
  for (const char* stem :
       {"arrow_blaster_boost", "hexa_arrow_stream", "hexa_arrow_blaster"}) {
    book[stem] = skills.at(stem);
  }
  Mob boss = MakeArmouredMob("Snail", 1000000, 60);
  boss.set_boss(true);
  GameState state({}, {}, {}, {{"snail", boss}}, {{"field", TwoSnailMap()}},
                  book);
  state.current_map = "field";
  while (state.character.proto().job_stage() < kSixthJobStage) {
    state.character.AdvanceJob(JOB_BOW_MASTER);
  }
  EquipPrototype bow;
  bow.set_name("Bow");
  bow.set_equip_type(EQUIP_TYPE_BOW);
  bow.set_equip_slot(EQUIP_SLOT_PRIMARY_WEAPON);
  bow.set_attack_speed(ATTACK_SPEED_AVERAGE);
  bow.mutable_base_stats()->set_attack(100);
  state.character.PickUp(std::make_unique<EquipInstance>(bow));
  ASSERT_TRUE(state.character.Equip(0));
  state.character.AddVPoints(VNodeCost(V_NODE_KIND_BOOST, 0, 60));
  ASSERT_TRUE(state.character.LearnSkill(book.at("arrow_blaster_boost"), 60));
  const HexaPrice price = HexaNodePrice(HEXA_NODE_KIND_MASTERY, 0, 30);
  state.character.AddSolErdaEnergy(price.energy);
  state.character.AddSolErdaFragments(price.fragments);
  ASSERT_TRUE(state.character.LearnSkill(book.at("hexa_arrow_stream"), 30));
  EXPECT_FALSE(state.character.LearnSkill(book.at("hexa_arrow_blaster"), 1));

  CombatParams params = ComputeCombatParams(state);
  const AttackOption* stream = FindAttack(params, "HEXA Arrow Stream");
  ASSERT_NE(stream, nullptr);
  ASSERT_NE(stream->empowered, nullptr);
  EXPECT_EQ(stream->empowered->name, "Enhanced Arrow Stream");
  EXPECT_EQ(stream->empowered_every, 0);
  EXPECT_DOUBLE_EQ(stream->empowered_cooldown_seconds,
                   6.0 * GameSpeedFactor(state.character.proto().level()));
  EXPECT_NEAR(stream->empowered->damage_per_hit[0] / stream->damage_per_hit[0],
              650.0 / 610.0, 1e-9);
  // Arrow Blaster Boost's extra enemy reaches both.
  EXPECT_EQ(stream->max_enemies, 9);
  EXPECT_EQ(stream->empowered->max_enemies, 13);

  const AttackOption* blaster = FindAttack(params, "HEXA Arrow Blaster");
  ASSERT_NE(blaster, nullptr);
  const AttackOption* turret = nullptr;
  for (const AttackOption& pulse : params.auto_attacks) {
    if (pulse.credit == "HEXA Arrow Blaster") {
      turret = &pulse;
    }
  }
  ASSERT_NE(turret, nullptr);
  EXPECT_NEAR(turret->damage_per_hit[0] / blaster->damage_per_hit[0],
              440.0 / 530.0, 1e-9);

  DerivedStats derived =
      DerivedStatsFor(state.character, state.catalogs.skill_catalog());
  ASSERT_EQ(derived.skill_bonus.count("Advanced Final Attack"), 1u);
  EXPECT_NEAR(derived.skill_bonus.at("Advanced Final Attack").skill_pct, 3.78,
              1e-9);
}

// HEXA Quiver Cartridge's node as shipped at 30 behind Enchanted Quiver Boost
// 60: Magic Arrows at 442% replacing Enchanted Quiver's, HEXA Phoenix on 6+1
// enemies, and Extra Quiver Cartridge's 50 Blood Arrows on Hurricane's beat.
TEST(ComputeCombatParamsTest, HexaQuiverCartridgeRebuildsPhoenixAndLoadsBlood) {
  const std::map<std::string, Skill>& skills = TestData<Skill>("skills");
  std::map<std::string, Skill> book;
  for (const char* stem :
       {"enchanted_quiver", "phoenix", "hurricane", "enchanted_quiver_boost",
        "hexa_quiver_cartridge", "hexa_phoenix", "extra_quiver_cartridge"}) {
    book[stem] = skills.at(stem);
  }
  Mob boss = MakeArmouredMob("Snail", 1000000, 60);
  boss.set_boss(true);
  GameState state({}, {}, {}, {{"snail", boss}}, {{"field", TwoSnailMap()}},
                  book);
  state.current_map = "field";
  // Phoenix (3rd job) and Enchanted Quiver (4th) held at their max, so the
  // node is seen replacing them.
  for (const auto& [stage, stem] : std::vector<std::pair<int, std::string>>{
           {3, "phoenix"}, {4, "enchanted_quiver"}}) {
    while (state.character.proto().job_stage() < stage) {
      state.character.AdvanceJob(JOB_BOW_MASTER);
    }
    while (state.character.sp(stage) < 10) {
      state.character.LevelUp();
    }
    ASSERT_TRUE(state.character.LearnSkill(book.at(stem), 10));
  }
  while (state.character.proto().job_stage() < kSixthJobStage) {
    state.character.AdvanceJob(JOB_BOW_MASTER);
  }
  EquipPrototype bow;
  bow.set_name("Bow");
  bow.set_equip_type(EQUIP_TYPE_BOW);
  bow.set_equip_slot(EQUIP_SLOT_PRIMARY_WEAPON);
  bow.set_attack_speed(ATTACK_SPEED_AVERAGE);
  bow.mutable_base_stats()->set_attack(100);
  state.character.PickUp(std::make_unique<EquipInstance>(bow));
  ASSERT_TRUE(state.character.Equip(0));
  state.character.AddVPoints(VNodeCost(V_NODE_KIND_BOOST, 0, 60));
  ASSERT_TRUE(
      state.character.LearnSkill(book.at("enchanted_quiver_boost"), 60));
  const HexaPrice price = HexaNodePrice(HEXA_NODE_KIND_MASTERY, 0, 30);
  state.character.AddSolErdaEnergy(price.energy);
  state.character.AddSolErdaFragments(price.fragments);
  ASSERT_TRUE(state.character.LearnSkill(book.at("hexa_quiver_cartridge"), 30));
  EXPECT_FALSE(state.character.LearnSkill(book.at("hexa_phoenix"), 1));
  EXPECT_FALSE(
      state.character.LearnSkill(book.at("extra_quiver_cartridge"), 1));

  DerivedStats derived =
      DerivedStatsFor(state.character, state.catalogs.skill_catalog());
  ASSERT_EQ(derived.final_attacks.size(), 1u);
  EXPECT_EQ(derived.final_attacks[0].skill_name, "HEXA Quiver Cartridge");
  EXPECT_DOUBLE_EQ(derived.final_attacks[0].chance, 0.60);
  EXPECT_NEAR(derived.final_attacks[0].damage_pct, 4.42, 1e-9);

  CombatParams params = ComputeCombatParams(state);
  double factor = GameSpeedFactor(state.character.proto().level());
  const AttackOption* phoenix = nullptr;
  const AttackOption* blood = nullptr;
  for (const AttackOption& pulse : params.auto_attacks) {
    if (pulse.credit == "HEXA Phoenix") {
      phoenix = &pulse;
    }
    if (pulse.credit == "Extra Quiver Cartridge") {
      blood = &pulse;
    }
    EXPECT_NE(pulse.credit, "Phoenix");
  }
  ASSERT_NE(phoenix, nullptr);
  EXPECT_EQ(phoenix->max_enemies, 7);
  EXPECT_DOUBLE_EQ(phoenix->interval_seconds, 3.0 * factor);
  ASSERT_NE(blood, nullptr);
  EXPECT_EQ(blood->max_pulses, 50);
  EXPECT_EQ(blood->max_enemies, 1);
  EXPECT_DOUBLE_EQ(
      blood->interval_seconds,
      SwingIntervalSeconds(120, kUnscaledAttackSpeedStage) * factor);
}

// HEXA Speed Mirage's node as shipped at 30 behind Gritty Gust Boost 60:
// Speed Mirage's arrows gain 705%p, and HEXA Gritty Gust replaces Gritty Gust
// at 570% on 12+1 enemies, still giving Arrow Blaster its 90%p.
TEST(ComputeCombatParamsTest, HexaSpeedMirageBoostsAndRebuildsGrittyGust) {
  const std::map<std::string, Skill>& skills = TestData<Skill>("skills");
  std::map<std::string, Skill> book;
  for (const char* stem : {"gritty_gust", "gritty_gust_boost",
                           "hexa_speed_mirage", "hexa_gritty_gust"}) {
    book[stem] = skills.at(stem);
  }
  Mob boss = MakeArmouredMob("Snail", 1000000, 60);
  boss.set_boss(true);
  GameState state({}, {}, {}, {{"snail", boss}}, {{"field", TwoSnailMap()}},
                  book);
  state.current_map = "field";
  while (state.character.proto().job_stage() < kSixthJobStage) {
    state.character.AdvanceJob(JOB_BOW_MASTER);
  }
  while (state.character.proto().level() <
             book.at("gritty_gust").required_level() ||
         state.character.hyper_sp() < 1) {
    state.character.LevelUp();
  }
  EquipPrototype bow;
  bow.set_name("Bow");
  bow.set_equip_type(EQUIP_TYPE_BOW);
  bow.set_equip_slot(EQUIP_SLOT_PRIMARY_WEAPON);
  bow.set_attack_speed(ATTACK_SPEED_AVERAGE);
  bow.mutable_base_stats()->set_attack(100);
  state.character.PickUp(std::make_unique<EquipInstance>(bow));
  ASSERT_TRUE(state.character.Equip(0));
  ASSERT_TRUE(state.character.LearnSkill(book.at("gritty_gust"), 1));
  state.character.AddVPoints(VNodeCost(V_NODE_KIND_BOOST, 0, 60));
  ASSERT_TRUE(state.character.LearnSkill(book.at("gritty_gust_boost"), 60));
  const HexaPrice price = HexaNodePrice(HEXA_NODE_KIND_MASTERY, 0, 30);
  state.character.AddSolErdaEnergy(price.energy);
  state.character.AddSolErdaFragments(price.fragments);
  ASSERT_TRUE(state.character.LearnSkill(book.at("hexa_speed_mirage"), 30));
  EXPECT_FALSE(state.character.LearnSkill(book.at("hexa_gritty_gust"), 1));

  DerivedStats derived =
      DerivedStatsFor(state.character, state.catalogs.skill_catalog());
  ASSERT_EQ(derived.skill_bonus.count("Speed Mirage"), 1u);
  EXPECT_NEAR(derived.skill_bonus.at("Speed Mirage").skill_pct, 7.05, 1e-9);
  ASSERT_EQ(derived.skill_bonus.count("Arrow Blaster"), 1u);
  EXPECT_NEAR(derived.skill_bonus.at("Arrow Blaster").skill_pct, 0.90, 1e-9);

  CombatParams params = ComputeCombatParams(state);
  EXPECT_EQ(FindAttack(params, "Gritty Gust"), nullptr);
  const AttackOption* gust = FindAttack(params, "HEXA Gritty Gust");
  ASSERT_NE(gust, nullptr);
  EXPECT_EQ(gust->max_enemies, 13);
}

// Ascendant Shadow as shipped at 30: 39 flurries of 14 in a fixed 4.56s
// cast, then 7 of 8 every 3s, ten times. The level steps' IED and boss damage
// reach the flurries too, so the two parts keep GMS's 1543:1425 a line.
TEST(ComputeCombatParamsTest, AscendantShadowCastsThenFlurries) {
  const std::map<std::string, Skill>& skills = TestData<Skill>("skills");
  std::map<std::string, Skill> book = {
      {"ascendant_shadow", skills.at("ascendant_shadow")}};
  Mob boss = MakeArmouredMob("Snail", 1000000, 60);
  boss.set_boss(true);
  GameState state({}, {}, {}, {{"snail", boss}}, {{"field", TwoSnailMap()}},
                  book);
  state.current_map = "field";
  while (state.character.proto().job_stage() < kSixthJobStage) {
    state.character.AdvanceJob(JOB_BOW_MASTER);
  }
  EquipPrototype bow;
  bow.set_name("Bow");
  bow.set_equip_type(EQUIP_TYPE_BOW);
  bow.set_equip_slot(EQUIP_SLOT_PRIMARY_WEAPON);
  bow.set_attack_speed(ATTACK_SPEED_FASTER);
  bow.mutable_base_stats()->set_attack(100);
  state.character.PickUp(std::make_unique<EquipInstance>(bow));
  ASSERT_TRUE(state.character.Equip(0));
  const HexaPrice price = HexaNodePrice(HEXA_NODE_KIND_ORIGIN, 0, 30);
  state.character.AddSolErdaEnergy(price.energy);
  state.character.AddSolErdaFragments(price.fragments);
  ASSERT_TRUE(state.character.LearnSkill(book.at("ascendant_shadow"), 30));

  // Never cast while farming, flurries included.
  CombatParams farming = ComputeCombatParams(state);
  EXPECT_EQ(FindAttack(farming, "Ascendant Shadow"), nullptr);
  for (const BuffOption& buff : farming.buffs) {
    EXPECT_NE(buff.name, "Ascendant Shadow");
  }
  for (const AttackOption& pulse : farming.auto_attacks) {
    EXPECT_NE(pulse.credit, "Ascendant Shadow");
  }

  BossDifficulty normal;
  normal.set_name("Normal");
  normal.set_time_limit_seconds(1800);
  Spawn* snail = normal.add_phases()->add_spawns();
  snail->set_mob("snail");
  snail->set_count(1);
  CombatParams params = ComputeBossParams(state, "snail_boss", normal, 0);
  ASSERT_TRUE(params.active);
  // Boss fights run in real time.
  double factor = 1.0;
  const AttackOption* cast = FindAttack(params, "Ascendant Shadow");
  ASSERT_NE(cast, nullptr);
  EXPECT_NEAR(cast->swing_seconds, 4.56 * factor, 1e-9);
  const AttackOption* flurry = nullptr;
  for (const AttackOption& pulse : params.auto_attacks) {
    if (pulse.credit == "Ascendant Shadow") {
      flurry = &pulse;
    }
  }
  ASSERT_NE(flurry, nullptr);
  EXPECT_DOUBLE_EQ(flurry->interval_seconds, 3.0 * factor);
  EXPECT_EQ(flurry->strikes_per_pulse, 7);
  EXPECT_EQ(flurry->max_pulses, 10);
  // damage_per_hit is a whole strike: 546 lines against 8.
  EXPECT_NEAR(flurry->damage_per_hit[0] / cast->damage_per_hit[0],
              (1543.0 * 8) / (1425.0 * 546), 1e-9);
  // The 39 flurries land through the cast at the client's times, equal parts.
  ASSERT_EQ(cast->strike_seconds.size(), 39u);
  EXPECT_NEAR(cast->strike_seconds.front(), 0.66, 1e-9);
  EXPECT_NEAR(cast->strike_seconds.back(), 3.84, 1e-9);
  EXPECT_EQ(cast->groups.size(), 39u);
}

// Flashpoint as shipped at 30: both presses as one fixed 2.64s swing, priced
// as GMS says an Ascent is: no hat, no ring, no buff, no passive final damage,
// no Final Attack. Kept out of farming.
TEST(ComputeCombatParamsTest, FlashpointIgnoresHatsRingsBuffsAndPassiveFd) {
  const std::map<std::string, Skill>& skills = TestData<Skill>("skills");
  Skill rage;
  rage.set_name("Rage");
  rage.set_kind(SKILL_KIND_ACTIVE);
  PlaceIn(rage, JOB_ADVANCEMENT_ARCHER);
  rage.set_max_level(1);
  rage.set_cooldown_seconds(120.0);
  rage.mutable_buff()->set_duration_seconds(60.0);
  rage.mutable_buff()->mutable_base()->set_damage_pct(0.5);
  Skill focus;
  focus.set_name("Focus");
  focus.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(focus, JOB_ADVANCEMENT_ARCHER);
  focus.set_max_level(1);
  focus.mutable_base()->set_final_dmg_pct(0.5);
  std::map<std::string, Skill> book = {{"flashpoint", skills.at("flashpoint")},
                                       {"rage", rage},
                                       {"focus", focus}};
  Mob boss = MakeArmouredMob("Snail", 1000000, 60);
  boss.set_boss(true);
  GameState state({}, {}, {}, {{"snail", boss}}, {{"field", TwoSnailMap()}},
                  book);
  state.current_map = "field";
  while (state.character.proto().job_stage() < kSixthJobStage) {
    state.character.AdvanceJob(JOB_BOW_MASTER);
  }
  GrantFirstJobSp(state, 2, JOB_ARCHER);
  ASSERT_TRUE(state.character.LearnSkill(rage, 1));
  EquipPrototype bow;
  bow.set_name("Bow");
  bow.set_equip_type(EQUIP_TYPE_BOW);
  bow.set_equip_slot(EQUIP_SLOT_PRIMARY_WEAPON);
  bow.mutable_base_stats()->set_attack(100);
  state.character.PickUp(std::make_unique<EquipInstance>(bow));
  ASSERT_TRUE(state.character.Equip(0));
  const HexaPrice price = HexaNodePrice(HEXA_NODE_KIND_ASCENT, 0, 30);
  state.character.AddSolErdaEnergy(price.energy);
  state.character.AddSolErdaFragments(price.fragments);
  ASSERT_TRUE(state.character.LearnSkill(book.at("flashpoint"), 30));
  EXPECT_EQ(FindAttack(ComputeCombatParams(state), "Flashpoint"), nullptr);

  BossDifficulty normal;
  normal.set_name("Normal");
  normal.set_time_limit_seconds(1800);
  Spawn* snail = normal.add_phases()->add_spawns();
  snail->set_mob("snail");
  snail->set_count(1);
  CombatParams before = ComputeBossParams(state, "snail_boss", normal, 0);
  // Passive final damage doesn't reach it either.
  ASSERT_TRUE(state.character.LearnSkill(focus, 1));
  CombatParams bare = ComputeBossParams(state, "snail_boss", normal, 0);
  EXPECT_GT(bare.attacks[0].damage_per_hit[0],
            before.attacks[0].damage_per_hit[0]);
  ASSERT_NE(FindAttack(before, "Flashpoint"), nullptr);
  const AttackOption* flash = FindAttack(bare, "Flashpoint");
  ASSERT_NE(flash, nullptr);
  EXPECT_DOUBLE_EQ(flash->damage_per_hit[0],
                   FindAttack(before, "Flashpoint")->damage_per_hit[0]);
  ASSERT_NE(flash, nullptr);
  EXPECT_TRUE(flash->held);
  EXPECT_NEAR(flash->swing_seconds, 2.64, 1e-9);
  EXPECT_TRUE(flash->final_attack_rolls.empty());

  EquipPrototype hat;
  hat.set_name("Hat");
  hat.set_equip_slot(EQUIP_SLOT_HAT);
  hat.mutable_base_stats()->set_attack(500);
  state.character.PickUp(std::make_unique<EquipInstance>(hat));
  ASSERT_TRUE(state.character.Equip(0));
  CombatParams hatted = ComputeBossParams(state, "snail_boss", normal, 0);
  EXPECT_GT(hatted.attacks[0].damage_per_hit[0],
            bare.attacks[0].damage_per_hit[0]);
  const AttackOption* worn = FindAttack(hatted, "Flashpoint");
  ASSERT_NE(worn, nullptr);
  EXPECT_DOUBLE_EQ(worn->damage_per_hit[0], flash->damage_per_hit[0]);

  int index = static_cast<int>(worn - hatted.attacks.data());
  int rage_bit = -1;
  for (int i = 0; i < static_cast<int>(hatted.buffs.size()); ++i) {
    if (hatted.buffs[i].name == "Rage") {
      rage_bit = i;
    }
  }
  ASSERT_GE(rage_bit, 0);
  const std::vector<AttackOption>& raged = hatted.Attacks(1 << rage_bit);
  EXPECT_GT(raged[0].damage_per_hit[0], hatted.attacks[0].damage_per_hit[0]);
  EXPECT_DOUBLE_EQ(raged[index].damage_per_hit[0], flash->damage_per_hit[0]);
}

// The four lines' 3rd common nodes as shipped, each replacing its V skill.
TEST(ComputeCombatParamsTest, EachLinesThirdCommonNodeReplacesItsVSkill) {
  // The blast goes; the strike runs on its own 1.8-second clock.
  {
    std::unique_ptr<GameState> hero =
        NodeHolder(JOB_HERO, "blitz_shield", "hexa_blitz_shield", 30, {});
    CombatParams params = ComputeCombatParams(*hero);
    double factor = GameSpeedFactor(hero->character.proto().level());
    EXPECT_EQ(FindAttack(params, "Blitz Shield"), nullptr);
    ASSERT_EQ(params.auto_attacks.size(), 1u);
    EXPECT_DOUBLE_EQ(params.auto_attacks[0].interval_seconds, 1.8 * factor);
    EXPECT_EQ(params.auto_attacks[0].max_enemies, 15);
  }
  // 21% for 15 seconds, then 7% to 70.
  {
    std::unique_ptr<GameState> bishop = NodeHolder(
        JOB_BISHOP, "arcane_overdrive", "hexa_arcane_overdrive", 30, {});
    CombatParams params = ComputeCombatParams(*bishop);
    double factor = GameSpeedFactor(bishop->character.proto().level());
    ASSERT_EQ(params.buffs.size(), 2u);
    EXPECT_EQ(params.buffs[0].name, "HEXA Arcane Overdrive");
    EXPECT_DOUBLE_EQ(params.buffs[0].duration_seconds, 15.0 * factor);
    EXPECT_DOUBLE_EQ(params.buffs[1].duration_seconds, 70.0 * factor);
  }
  // Phoenix Flames, then the bird four seconds in.
  {
    std::unique_ptr<GameState> bow_master = NodeHolder(
        JOB_BOW_MASTER, "fury_of_the_wild", "hexa_fury_of_the_wild", 30, {});
    CombatParams params = ComputeCombatParams(*bow_master);
    double factor = GameSpeedFactor(bow_master->character.proto().level());
    ASSERT_EQ(params.buffs.size(), 1u);
    EXPECT_EQ(params.buffs[0].name, "HEXA Fury of the Wild");
    ASSERT_EQ(params.auto_attacks.size(), 2u);
    EXPECT_EQ(params.auto_attacks[0].max_pulses, 8);
    EXPECT_DOUBLE_EQ(params.auto_attacks[1].start_delay_seconds, 4.0 * factor);
  }
  // Twenty fragments on Quad Star's beat, then the Executor.
  {
    std::unique_ptr<GameState> night_lord =
        NodeHolder(JOB_NIGHT_LORD, "shadow_walker", "hexa_shadow_walker", 30,
                   {"quad_star"});
    CombatParams params = ComputeCombatParams(*night_lord);
    ASSERT_EQ(params.buffs.size(), 1u);
    EXPECT_EQ(params.buffs[0].name, "HEXA Shadow Walker");
    ASSERT_EQ(params.auto_attacks.size(), 1u);
    const AttackOption& fragments = params.auto_attacks[0];
    EXPECT_EQ(fragments.max_pulses, 20);
    EXPECT_GT(fragments.interval_seconds, 0.0);
    ASSERT_NE(fragments.final_strike, nullptr);
    EXPECT_EQ(fragments.final_strike->max_enemies, 15);
  }
}

// Sol Hecate's 20% IED and boss damage at 10 and 20 reach the summon, Styx and
// Phlegethon alike (GMS's psdSkill) and nothing else the character does.
TEST(ComputeCombatParamsTest, SolHecatesDefenseAndBossDamageStayOnItsSkills) {
  std::map<std::string, Skill> stripped = HecateBook();
  for (std::pair<const std::string, Skill>& entry : stripped) {
    entry.second.clear_step();
    entry.second.mutable_base()->clear_ied_pct();
    entry.second.mutable_base()->clear_boss_pct();
  }
  const char* kNames[] = {"Sol Hecate", "Sol Hecate: Styx",
                          "Sol Hecate: Phlegethon"};
  for (int level : {9, 19, 30}) {
    std::unique_ptr<GameState> shipped = HecateHero(HecateBook(), level);
    std::unique_ptr<GameState> bare = HecateHero(stripped, level);
    CombatParams with = ComputeCombatParams(*shipped);
    CombatParams without = ComputeCombatParams(*bare);
    double gained[3] = {1.0, 1.0, 1.0};
    for (int i = 0; i < 3; ++i) {
      const AttackOption* paid = AnyAttack(with, kNames[i]);
      const AttackOption* plain = AnyAttack(without, kNames[i]);
      if (level < 30 && i == 2) {
        EXPECT_EQ(paid, nullptr);
        continue;
      }
      ASSERT_NE(paid, nullptr) << kNames[i];
      ASSERT_NE(plain, nullptr) << kNames[i];
      gained[i] = paid->damage_per_hit[0] / plain->damage_per_hit[0];
    }
    if (level == 9) {
      EXPECT_NEAR(gained[0], 1.0, 1e-9);
      EXPECT_NEAR(gained[1], 1.0, 1e-9);
    } else {
      EXPECT_GT(gained[0], 1.0) << level;
      EXPECT_NEAR(gained[1], gained[0], 1e-9) << level;
    }
    if (level == 30) {
      EXPECT_NEAR(gained[2], gained[0], 1e-9);
    }
    EXPECT_NEAR(
        DerivedStatsFor(shipped->character, shipped->catalogs.skill_catalog())
            .ied,
        DerivedStatsFor(bare->character, bare->catalogs.skill_catalog()).ied,
        1e-12);
    EXPECT_NEAR(
        DerivedStatsFor(shipped->character, shipped->catalogs.skill_catalog())
            .boss_pct,
        DerivedStatsFor(bare->character, bare->catalogs.skill_catalog())
            .boss_pct,
        1e-12);
  }
  // The second step is worth more than the first.
  std::unique_ptr<GameState> ten = HecateHero(HecateBook(), 10);
  std::unique_ptr<GameState> twenty = HecateHero(HecateBook(), 20);
  std::unique_ptr<GameState> ten_bare = HecateHero(stripped, 10);
  std::unique_ptr<GameState> twenty_bare = HecateHero(stripped, 20);
  const double at_ten =
      AnyAttack(ComputeCombatParams(*ten), "Sol Hecate")->damage_per_hit[0] /
      AnyAttack(ComputeCombatParams(*ten_bare), "Sol Hecate")
          ->damage_per_hit[0];
  const double at_twenty =
      AnyAttack(ComputeCombatParams(*twenty), "Sol Hecate")->damage_per_hit[0] /
      AnyAttack(ComputeCombatParams(*twenty_bare), "Sol Hecate")
          ->damage_per_hit[0];
  EXPECT_GT(at_ten, 1.0);
  EXPECT_GT(at_twenty, at_ten);
}

// GMS halves the thieves' Styx and Phlegethon for Shadow Partner to double
// back, so the shadow copies the wave, the bloom and all of Phlegethon, but
// not the Death Seed or the summon.
TEST(ComputeCombatParamsTest, TheShadowCopiesSolHecatesSwingsButNotItsSeed) {
  Skill partner;
  partner.set_name("Shadow Partner");
  partner.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(partner, JOB_ADVANCEMENT_SWORDMAN);
  partner.set_max_level(20);
  partner.mutable_base()->set_mirror_line_pct(0.70);

  std::map<std::string, Skill> book = HecateBook();
  book["shadow_partner"] = partner;
  std::unique_ptr<GameState> bare = HecateHero(book, 30);
  std::unique_ptr<GameState> shadowed = HecateHero(book, 30);
  GrantFirstJobSp(*bare, 1);
  GrantFirstJobSp(*shadowed, 1);
  ASSERT_TRUE(shadowed->character.LearnSkill(partner, 1));
  CombatParams without = ComputeCombatParams(*bare);
  CombatParams with = ComputeCombatParams(*shadowed);
  const auto gained = [&](const std::string& name) {
    return AnyAttack(with, name)->damage_per_hit[0] /
           AnyAttack(without, name)->damage_per_hit[0];
  };
  EXPECT_NEAR(gained("Sol Hecate"), 1.0, 1e-9);
  EXPECT_NEAR(gained("Sol Hecate: Phlegethon"), 1.70, 1e-9);
  // The Hero's level-30 shares: the wave 487% x 8, the seed 482% x 16 and the
  // bloom 550% x 49, each line priced alike.
  const double wave = 4.87 * 8;
  const double seed = 4.82 * 16;
  const double bloom = 5.50 * 49;
  EXPECT_NEAR(gained("Sol Hecate: Styx"),
              (1.70 * (wave + bloom) + seed) / (wave + seed + bloom), 1e-9);
}

// Speed Mirage II's shape: a passive that replaces the named skill's clock
// instead of adding to it. Strikes and reach add up; the clock is replaced.
TEST(ComputeCombatParamsTest, ABoostCanResetTheClockItNames) {
  Skill mirage;
  mirage.set_name("Speed Mirage");
  mirage.set_kind(SKILL_KIND_AUTO_ATTACK);
  PlaceIn(mirage, JOB_ADVANCEMENT_SWORDMAN);
  mirage.set_max_level(20);
  mirage.set_max_enemies(6);
  mirage.set_lines(4);
  mirage.set_attacks_per_cast(4);
  mirage.mutable_base()->set_skill_pct(3.25);
  Skill second;
  second.set_name("Speed Mirage II");
  second.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(second, JOB_ADVANCEMENT_SWORDMAN);
  second.set_max_level(20);
  SkillBoost* boost = second.add_boost();
  boost->set_skill_name("Speed Mirage");
  boost->set_lines(12);
  boost->set_attacks_per_cast(7);

  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}},
                  {{"speed_mirage", mirage}, {"speed_mirage_ii", second}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 30);
  ASSERT_TRUE(state.character.LearnSkill(mirage, 1));

  ASSERT_EQ(ComputeCombatParams(state).triggered_attacks.size(), 1u);
  double one_line =
      ComputeCombatParams(state).triggered_attacks[0].damage_per_hit[0] / 4.0;

  ASSERT_TRUE(state.character.LearnSkill(second, 1));
  CombatParams params = ComputeCombatParams(state);
  ASSERT_EQ(params.triggered_attacks.size(), 1u);
  EXPECT_EQ(params.triggered_attacks[0].attacks_per_cast, 7);
  EXPECT_EQ(params.triggered_attacks[0].max_enemies, 6);
  EXPECT_DOUBLE_EQ(params.triggered_attacks[0].damage_per_hit[0],
                   16.0 * one_line);
}

// An attack that lands seven times as often counts as a seventh of an attack,
// so the skill it feeds fires at the same rate whichever attack feeds it.
TEST(ComputeCombatParamsTest, ARapidSwingCountsForLessThanAWholeAttack) {
  Skill blaster;
  blaster.set_name("Arrow Blaster");
  blaster.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(blaster, JOB_ADVANCEMENT_SWORDMAN);
  blaster.set_max_level(20);
  blaster.set_hits_per_attack_count(7);
  blaster.mutable_base()->set_skill_pct(1.24);
  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}}, {{"arrow_blaster", blaster}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 1);
  ASSERT_TRUE(state.character.LearnSkill(blaster, 1));

  CombatParams params = ComputeCombatParams(state);
  ASSERT_EQ(params.attacks.size(), 2u);
  EXPECT_DOUBLE_EQ(params.attacks[0].count_weight, 1.0);  // the basic attack
  EXPECT_DOUBLE_EQ(params.attacks[1].count_weight, 1.0 / 7.0);
}

// A buff on an attack is normally applied by that attack at no cost. One with
// its own key press isn't: the character casts it on the buff's own cooldown
// and pays the animation time.
TEST(ComputeCombatParamsTest, ABuffWithItsOwnPressIsRaisedRatherThanLaid) {
  Skill blaster;
  blaster.set_name("Arrow Blaster");
  blaster.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(blaster, JOB_ADVANCEMENT_SWORDMAN);
  blaster.set_max_level(20);
  blaster.mutable_base()->set_skill_pct(1.24);
  Buff* turret = blaster.mutable_buff();
  turret->set_duration_seconds(60.0);
  turret->set_own_cast_delay_ms(800);
  BuffPulse* firing = turret->mutable_pulse();
  firing->set_label("Turret");
  firing->set_cast_interval_seconds(0.21);
  firing->set_max_enemies(4);
  firing->mutable_base()->set_skill_pct(0.85);
  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}}, {{"arrow_blaster", blaster}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 1);
  ASSERT_TRUE(state.character.LearnSkill(blaster, 1));

  CombatParams params = ComputeCombatParams(state);
  ASSERT_EQ(params.buffs.size(), 1u);
  EXPECT_EQ(params.buffs[0].laid_by_attack, -1);
  EXPECT_DOUBLE_EQ(params.buffs[0].cast_seconds,
                   0.8 * GameSpeedFactor(state.character.proto().level()));
  // And the turret fires only while the buff is up.
  ASSERT_EQ(params.auto_attacks.size(), 1u);
  EXPECT_EQ(params.auto_attacks[0].needs_buff, 0);
}

// Every other buff attached to an attack is still applied by that attack for
// free.
TEST(ComputeCombatParamsTest, ABuffWithoutItsOwnPressStillRidesTheSwing) {
  Skill puncture;
  puncture.set_name("Puncture");
  puncture.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(puncture, JOB_ADVANCEMENT_SWORDMAN);
  puncture.set_max_level(20);
  puncture.set_base_delay_ms(660);
  puncture.mutable_base()->set_skill_pct(1.24);
  puncture.mutable_buff()->set_duration_seconds(30.0);
  puncture.mutable_buff()->mutable_base()->set_damage_pct(0.1);
  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}}, {{"puncture", puncture}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 1);
  ASSERT_TRUE(state.character.LearnSkill(puncture, 1));

  CombatParams params = ComputeCombatParams(state);
  ASSERT_EQ(params.buffs.size(), 1u);
  EXPECT_GE(params.buffs[0].laid_by_attack, 0);
  EXPECT_DOUBLE_EQ(params.buffs[0].cast_seconds, 0.0);
}

// Final Attack follows the character's attacks. A summon firing on its own
// clock isn't one, so its option gets no Final Attack.
TEST(ComputeCombatParamsTest, OnlyOwnSwingsCarryFinalAttack) {
  Skill evil_eye;
  evil_eye.set_name("Evil Eye Shock");
  evil_eye.set_kind(SKILL_KIND_AUTO_ATTACK);
  PlaceIn(evil_eye, JOB_ADVANCEMENT_SWORDMAN);
  evil_eye.set_max_level(10);
  evil_eye.set_cast_interval_seconds(12.0);
  evil_eye.mutable_base()->set_skill_pct(1.23);
  Skill final_attack;
  final_attack.set_name("Final Attack");
  final_attack.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(final_attack, JOB_ADVANCEMENT_SWORDMAN);
  final_attack.set_max_level(20);
  final_attack.mutable_base()->set_final_attack_chance(0.40);
  final_attack.mutable_base()->set_final_attack_pct(1.60);
  GameState state(
      {}, {}, {}, {{"snail", MakeMob("Snail", 15)}}, {{"field", TwoSnailMap()}},
      {{"evil_eye_shock", evil_eye}, {"final_attack", final_attack}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 2);
  ASSERT_TRUE(state.character.LearnSkill(evil_eye, 1));
  ASSERT_TRUE(state.character.LearnSkill(final_attack, 1));

  CombatParams params = ComputeCombatParams(state);
  ASSERT_EQ(params.attacks.size(), 1u);
  ASSERT_EQ(params.auto_attacks.size(), 1u);
  ASSERT_EQ(params.attacks[0].final_attack_damage.size(), params.types.size());
  EXPECT_GT(params.attacks[0].final_attack_damage[0], 0.0);
  EXPECT_TRUE(params.auto_attacks[0].final_attack_damage.empty());
}

// The poison a passive puts on the claw is applied when the character attacks
// with it. A summon on its own clock has no claw, so its pulses leave no
// poison, by the same rule that keeps the shadow and mesos off it.
TEST(ComputeCombatParamsTest, OnlyOwnSwingsCarryTheClawsPoison) {
  Skill evil_eye;
  evil_eye.set_name("Evil Eye Shock");
  evil_eye.set_kind(SKILL_KIND_AUTO_ATTACK);
  PlaceIn(evil_eye, JOB_ADVANCEMENT_SWORDMAN);
  evil_eye.set_max_level(10);
  evil_eye.set_cast_interval_seconds(12.0);
  evil_eye.mutable_base()->set_skill_pct(1.23);
  Skill venom;
  venom.set_name("Venom");
  venom.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(venom, JOB_ADVANCEMENT_SWORDMAN);
  venom.set_max_level(10);
  Dot* poison = venom.mutable_dot();
  poison->set_interval_seconds(1.0);
  poison->set_duration_seconds(8.0);
  poison->mutable_base()->set_skill_pct(1.15);
  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}},
                  {{"evil_eye_shock", evil_eye}, {"venom", venom}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 2);
  ASSERT_TRUE(state.character.LearnSkill(evil_eye, 1));
  ASSERT_TRUE(state.character.LearnSkill(venom, 1));

  CombatParams params = ComputeCombatParams(state);
  ASSERT_EQ(params.attacks.size(), 1u);
  ASSERT_EQ(params.auto_attacks.size(), 1u);
  ASSERT_EQ(params.attacks[0].dots.size(), 1u);
  EXPECT_TRUE(params.attacks[0].dots[0].carried);
  EXPECT_TRUE(params.auto_attacks[0].dots.empty());
}

// A Final Attack that names a tag follows only attacks with that tag. The basic
// attack has none, so it never triggers one.
TEST(ComputeCombatParamsTest, ATaggedFinalAttackFollowsOnlyThatTagsSwings) {
  Skill flame;
  flame.set_name("Flame Orb");
  flame.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(flame, JOB_ADVANCEMENT_SWORDMAN);
  flame.set_max_level(10);
  flame.add_tags(SKILL_TAG_FIRE);
  flame.mutable_base()->set_skill_pct(1.48);
  Skill cold;
  cold.set_name("Cold Beam");
  cold.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(cold, JOB_ADVANCEMENT_SWORDMAN);
  cold.set_max_level(10);
  cold.mutable_base()->set_skill_pct(1.48);
  Skill ignite;
  ignite.set_name("Ignite");
  ignite.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(ignite, JOB_ADVANCEMENT_SWORDMAN);
  ignite.set_max_level(10);
  ignite.set_follows_skill_tag(SKILL_TAG_FIRE);
  ignite.mutable_base()->set_final_attack_chance(0.50);
  ignite.mutable_base()->set_final_attack_pct(1.20);
  GameState state(
      {}, {}, {}, {{"snail", MakeMob("Snail", 15)}}, {{"field", TwoSnailMap()}},
      {{"flame_orb", flame}, {"cold_beam", cold}, {"ignite", ignite}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 3);
  ASSERT_TRUE(state.character.LearnSkill(flame, 1));
  ASSERT_TRUE(state.character.LearnSkill(cold, 1));
  ASSERT_TRUE(state.character.LearnSkill(ignite, 1));

  CombatParams params = ComputeCombatParams(state);
  ASSERT_EQ(params.attacks.size(), 3u);
  for (const AttackOption& attack : params.attacks) {
    if (attack.name == "Flame Orb") {
      EXPECT_FALSE(attack.final_attack_damage.empty()) << attack.name;
    } else {
      EXPECT_TRUE(attack.final_attack_damage.empty()) << attack.name;
    }
  }
}

// Double Stab and Lucky Seven have the same damage and reach; only the weapon
// tells them apart. So an attack the current weapon can't use must not be
// offered to the fight.
TEST(ComputeCombatParamsTest, AttacksTheWeaponCannotSwingAreNotOptions) {
  Skill lucky_seven;
  lucky_seven.set_name("Lucky Seven");
  lucky_seven.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(lucky_seven, JOB_ADVANCEMENT_ROGUE);
  lucky_seven.set_max_level(20);
  lucky_seven.add_required_equip_type(EQUIP_TYPE_CLAW);
  lucky_seven.mutable_base()->set_skill_pct(0.72);
  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}}, {{"lucky_seven", lucky_seven}});
  state.current_map = "field";
  EquipSword(state);  // a one-handed sword, not a claw
  GrantFirstJobSp(state, 1, JOB_ROGUE);
  ASSERT_TRUE(state.character.LearnSkill(lucky_seven, 1));

  // Learned, and still not on the list. The basic attack always is, so the
  // character always has something to attack with.
  CombatParams params = ComputeCombatParams(state);
  ASSERT_EQ(params.attacks.size(), 1u);
  EXPECT_EQ(params.attacks[0].name, "Attack");
}

// A passive that grants a primary stat has no bonus of its own in the damage
// chain. It reaches the attack only by being added to the character's equipment
// stats, which is TotalEquipStats's job.
TEST(ComputeCombatParamsTest, StatGrantingPassivesReachTheSwing) {
  Skill nimble;
  nimble.set_name("Nimble Body");
  nimble.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(nimble, JOB_ADVANCEMENT_ROGUE);
  nimble.set_max_level(20);
  nimble.mutable_base()->set_luk(1);
  nimble.mutable_per_level()->set_luk(1);
  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}}, {{"nimble_body", nimble}});
  state.current_map = "field";
  EquipSword(state);
  // LUK must be a stat this job attacks with, so the character becomes a rogue
  // instead of the default starting job.
  state.character.AdvanceJob(JOB_ROGUE);

  double before = ComputeCombatParams(state).attacks[0].damage_per_hit[0];
  GrantFirstJobSp(state, 20);
  ASSERT_TRUE(state.character.LearnSkill(nimble, 20));
  double after = ComputeCombatParams(state).attacks[0].damage_per_hit[0];
  EXPECT_GT(after, before);  // 20 LUK on a rogue's main stat
}

TEST(ComputeCombatParamsTest, AttackSpeedPassiveShortensTheSwing) {
  Skill haste = SpeedPassive(1);
  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}}, {{"haste", haste}});
  state.current_map = "field";
  EquipSword(state);  // AVERAGE (stage 4)
  // Bought first so both readings are at the same level and the same pace. The
  // test is about the skill, not the level band.
  GrantFirstJobSp(state, 1);
  double slow = ComputeCombatParams(state).attacks.front().swing_seconds;
  ASSERT_TRUE(state.character.LearnSkill(haste, 1));
  double fast = ComputeCombatParams(state).attacks.front().swing_seconds;
  EXPECT_LT(fast, slow);  // +1 stage swings sooner
}

TEST(ComputeCombatParamsTest, AttackSpeedIsCappedAtTheFastestTier) {
  // A huge bonus can't push the attack past the top tier: the same character
  // with a plain FASTEST_3 weapon attacks just as fast.
  Skill haste = SpeedPassive(100);
  GameState fast_state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                       {{"field", TwoSnailMap()}}, {{"haste", haste}});
  fast_state.current_map = "field";
  EquipSwordAt(fast_state, ATTACK_SPEED_AVERAGE);
  GrantFirstJobSp(fast_state, 1);
  ASSERT_TRUE(fast_state.character.LearnSkill(haste, 1));

  GameState cap_state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                      {{"field", TwoSnailMap()}});
  cap_state.current_map = "field";
  EquipSwordAt(cap_state, ATTACK_SPEED_FASTEST_3);
  // Levelled to match the other character, who levelled to get SP. Characters
  // at different levels run at different paces, and this comparison is about
  // the attack-speed cap.
  GrantFirstJobSp(cap_state, 1);

  EXPECT_DOUBLE_EQ(
      ComputeCombatParams(fast_state).attacks.front().swing_seconds,
      ComputeCombatParams(cap_state).attacks.front().swing_seconds);
}

// Pace scaling, read straight from the params. The same character with the same
// weapon on the same map attacks and respawns more slowly after entering a
// slower band. That's all level-based pacing does.
TEST(ComputeCombatParamsTest, TheEncounterStretchesAsTheCharacterLevels) {
  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}});
  state.current_map = "field";
  EquipSword(state);
  ASSERT_EQ(state.character.proto().level(), 1);

  CombatParams early = ComputeCombatParams(state);
  while (state.character.proto().level() < 10) {
    state.character.LevelUp();
  }
  CombatParams later = ComputeCombatParams(state);

  // However the bands are tuned, crossing one must stretch both durations by
  // the same amount, since they run on the same clock.
  double stretch = GameSpeedFactor(10) / GameSpeedFactor(1);
  ASSERT_GT(stretch, 1.0) << "the bands either side of 10 must differ";
  EXPECT_DOUBLE_EQ(later.attacks.front().swing_seconds,
                   stretch * early.attacks.front().swing_seconds);
  EXPECT_DOUBLE_EQ(later.respawn_seconds, stretch * early.respawn_seconds);
  EXPECT_DOUBLE_EQ(later.hit_seconds, stretch * early.hit_seconds);
}

TEST(ComputeCombatParamsTest, ReportsThePlayersPoolAndHowOftenItIsHit) {
  GameState state({}, {}, {}, {{"snail", MakeAttacker("Snail", 15, 20, 1)}},
                  {{"field", TwoSnailMap()}});
  state.current_map = "field";
  EquipSword(state);

  CombatParams params = ComputeCombatParams(state);
  ASSERT_TRUE(params.active);
  EXPECT_EQ(
      params.max_player_hp,
      DerivedStatsFor(state.character, state.catalogs.skill_catalog()).max_hp);
  EXPECT_GT(params.hit_seconds, 0.0);
  // This is the only healing, so a real encounter must include it, or a map
  // could only be survived by clearing it.
  EXPECT_GT(params.beat_heal_fraction, 0.0);
  EXPECT_LE(params.beat_heal_fraction, 1.0);
}

TEST(ComputeCombatParamsTest, EachTypeCarriesWhatItsHitsDoToThePlayer) {
  GameState state({}, {}, {},
                  {{"snail", MakeAttacker("Snail", 15, 20, 1)},
                   {"blue_snail", MakeAttacker("Blue Snail", 20, 200, 1)}},
                  {{"field", TwoSnailMap()}});
  state.current_map = "field";
  EquipSword(state);

  CombatParams params = ComputeCombatParams(state);
  ASSERT_EQ(params.types.size(), 2u);
  EXPECT_GT(params.types[0].damage_to_player, 0.0);
  // The mob that hits ten times harder deals more damage. The map's order
  // doesn't decide anything else about the two.
  EXPECT_GT(params.types[1].damage_to_player, params.types[0].damage_to_player);
}

TEST(ComputeCombatParamsTest, TheCharactersDefenseReducesWhatMobsDo) {
  // A mob hitting hard enough that the character's bare DEF is far from the
  // cap, so armour still has room to matter.
  GameState bare({}, {}, {}, {{"snail", MakeAttacker("Snail", 15, 200, 1)}},
                 {{"field", TwoSnailMap()}});
  bare.current_map = "field";
  EquipSword(bare);

  GameState armoured({}, {}, {}, {{"snail", MakeAttacker("Snail", 15, 200, 1)}},
                     {{"field", TwoSnailMap()}});
  armoured.current_map = "field";
  EquipArmouredSword(armoured, /*def=*/40);

  EXPECT_LT(ComputeCombatParams(armoured).types[0].damage_to_player,
            ComputeCombatParams(bare).types[0].damage_to_player);
}

// The barrier reaches the fight through the same path as armour.
TEST(ComputeCombatParamsTest, ABarrierWeakensWhatMobsSwingWith) {
  Skill curse;
  curse.set_name("Frailty Curse");
  curse.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(curse, JOB_ADVANCEMENT_SWORDMAN);
  curse.set_max_level(20);
  curse.mutable_base()->set_enemy_attack_pct(0.30);

  GameState bare({}, {}, {}, {{"snail", MakeAttacker("Snail", 15, 200, 1)}},
                 {{"field", TwoSnailMap()}}, {{"frailty_curse", curse}});
  bare.current_map = "field";
  EquipSword(bare);

  GameState cursed({}, {}, {}, {{"snail", MakeAttacker("Snail", 15, 200, 1)}},
                   {{"field", TwoSnailMap()}}, {{"frailty_curse", curse}});
  cursed.current_map = "field";
  EquipSword(cursed);
  GrantFirstJobSp(cursed, 1);
  ASSERT_TRUE(cursed.character.LearnSkill(curse, 1));

  EXPECT_LT(ComputeCombatParams(cursed).types[0].damage_to_player,
            ComputeCombatParams(bare).types[0].damage_to_player);
}

// A map in Arcane River, which requires Arcane Force to fight at full strength.
MapData ArcaneMap(int required) {
  MapData map = TwoSnailMap();
  map.set_arcane_force(required);
  return map;
}

// Equips a symbol at `level`, worth 20 Arcane Force plus 10 per level.
void EquipSymbol(GameState& state, int level) {
  EquipPrototype symbol;
  symbol.set_name("Arcane Symbol: Vanishing Journey");
  symbol.set_equip_slot(EQUIP_SLOT_SYMBOL_VANISHING_JOURNEY);
  symbol.mutable_arcane_symbol()->set_meso_cost_base(8);
  Equip state_proto;
  state_proto.set_symbol_level(level);
  state.character.PickUp(std::make_unique<EquipInstance>(symbol, state_proto));
  state.character.Equip(0);
}

// Both sides of the fight scale together: a character short of the requirement
// deals a fraction and takes a multiple, and one over it deals more and takes
// almost nothing.
TEST(ComputeCombatParamsTest, ArcaneForceScalesBothSidesOfTheFight) {
  GameState met({}, {}, {}, {{"snail", MakeAttacker("Snail", 15, 200, 1)}},
                {{"field", ArcaneMap(30)}});
  met.current_map = "field";
  EquipSword(met);
  EquipSymbol(met, /*level=*/1);  // 30 force, exactly what the map asks

  GameState short_of({}, {}, {}, {{"snail", MakeAttacker("Snail", 15, 200, 1)}},
                     {{"field", ArcaneMap(300)}});
  short_of.current_map = "field";
  EquipSword(short_of);
  EquipSymbol(short_of, /*level=*/1);  // 30 of 300, a tenth of the way

  CombatParams full = ComputeCombatParams(met);
  CombatParams starved = ComputeCombatParams(short_of);
  ASSERT_FALSE(full.attacks.empty());
  ASSERT_FALSE(starved.attacks.empty());
  // Meeting 10% deals 30% and takes 2.4x; meeting it fully deals and takes 1x.
  EXPECT_NEAR(starved.attacks[0].damage_per_hit[0],
              full.attacks[0].damage_per_hit[0] * 0.30, 1e-6);
  EXPECT_NEAR(starved.types[0].damage_to_player,
              full.types[0].damage_to_player * 2.4, 1e-6);
}

// Grandis requires Sacred Power, on its own table, and gives V Points like the
// river. The character has none, so 30 required is 30 short: 70% dealt, 1.5x
// taken.
TEST(ComputeCombatParamsTest, SacredPowerScalesTheFightAndPaysVPoints) {
  MapData grandis = TwoSnailMap();
  grandis.set_sacred_power(30);
  GameState asked({}, {}, {}, {{"snail", MakeAttacker("Snail", 15, 200, 1)}},
                  {{"field", grandis}});
  asked.current_map = "field";
  EquipSword(asked);
  GameState bare({}, {}, {}, {{"snail", MakeAttacker("Snail", 15, 200, 1)}},
                 {{"field", TwoSnailMap()}});
  bare.current_map = "field";
  EquipSword(bare);

  CombatParams toll = ComputeCombatParams(asked);
  CombatParams free = ComputeCombatParams(bare);
  ASSERT_FALSE(toll.attacks.empty());
  ASSERT_FALSE(free.attacks.empty());
  EXPECT_NEAR(toll.attacks[0].damage_per_hit[0],
              free.attacks[0].damage_per_hit[0] * 0.70, 1e-6);
  EXPECT_NEAR(toll.types[0].damage_to_player,
              free.types[0].damage_to_player * 1.5, 1e-6);
  EXPECT_TRUE(toll.pays_v_points);
  EXPECT_FALSE(free.pays_v_points);
}

// GMS caps the benefit at half again over the requirement: 150% damage dealt,
// and the monster's hit reduced to the 1-damage minimum.
TEST(ComputeCombatParamsTest, ArcaneForceOverTheRequirementCapsOut) {
  GameState state({}, {}, {}, {{"snail", MakeAttacker("Snail", 15, 200, 1)}},
                  {{"field", ArcaneMap(30)}});
  state.current_map = "field";
  EquipSword(state);
  EquipSymbol(state, /*level=*/3);  // 50 force against 30 asked

  CombatParams params = ComputeCombatParams(state);
  ASSERT_FALSE(params.attacks.empty());
  EXPECT_DOUBLE_EQ(params.types[0].damage_to_player, 1.0)
      << "the floor GMS leaves a monster that can no longer hurt them";
}

// Two phases, so a test can watch one change into the next.
BossDifficulty NormalTwoPhase() {
  BossDifficulty difficulty;
  difficulty.set_name("Normal");
  difficulty.set_time_limit_seconds(300);
  Spawn* arms = difficulty.add_phases()->add_spawns();
  arms->set_mob("arm");
  arms->set_count(8);
  Spawn* body = difficulty.add_phases()->add_spawns();
  body->set_mob("body");
  body->set_count(1);
  return difficulty;
}

// A boss fight runs in real time however high the character's level, and uses
// neither of the clocks that pace farming.
TEST(ComputeBossParamsTest, RunsRealTimeWithNoRespawnAndNoIncomingHits) {
  GameState state({}, {}, {},
                  {{"arm", MakeAttacker("Zakum's Arm", 700000, 2200, 110)},
                   {"body", MakeAttacker("Zakum", 7000000, 9300, 110)}},
                  {});
  EquipSword(state);
  BossDifficulty normal = NormalTwoPhase();

  CombatParams params = ComputeBossParams(state, "zakum", normal, 0);
  ASSERT_TRUE(params.active);
  EXPECT_DOUBLE_EQ(params.respawn_seconds, 0.0);
  EXPECT_DOUBLE_EQ(params.hit_seconds, 0.0);
  ASSERT_EQ(params.types.size(), 1u);
  EXPECT_EQ(params.types[0].mob->name(), "Zakum's Arm");
  EXPECT_EQ(params.types[0].simultaneous, 8);
  // The same attack with the same weapon, but not stretched: on the map it's
  // the boss's interval times the character's pace factor.
  MapData field;
  Spawn* spawn = field.add_spawns();
  spawn->set_mob("arm");
  spawn->set_count(1);
  state.MutateMaps([&](auto& maps) { maps["field"] = field; });
  state.current_map = "field";
  CombatParams mapped = ComputeCombatParams(state);
  double speed = GameSpeedFactor(state.character.proto().level());
  EXPECT_DOUBLE_EQ(mapped.attacks.front().swing_seconds,
                   params.attacks.front().swing_seconds * speed);
  EXPECT_GT(params.attacks.front().damage_per_hit[0], 0.0);
}

// A maxed Sacred Symbol's boss damage reaches the fight against its boss, as
// 1.2x a hit from no damage share, and no other fight.
TEST(ComputeBossParamsTest, AMaxedSymbolHitsItsOwnBossHarder) {
  GameState state({}, {}, {}, {{"arm", MakeMob("Zakum's Arm", 700000)}}, {});
  EquipSword(state);
  EquipPrototype symbol;
  symbol.set_name("Symbol");
  symbol.set_equip_slot(EQUIP_SLOT_SYMBOL_CERNIUM);
  symbol.mutable_sacred_symbol()->set_boss("zakum");
  Equip maxed;
  maxed.set_symbol_level(kMaxSacredSymbolLevel);
  state.character.PickUp(std::make_unique<EquipInstance>(symbol, maxed));
  ASSERT_TRUE(state.character.Equip(state.character.inventory().size() - 1));

  BossDifficulty normal = NormalTwoPhase();
  double own =
      ComputeBossParams(state, "zakum", normal, 0).attacks[0].damage_per_hit[0];
  double other = ComputeBossParams(state, "horntail", normal, 0)
                     .attacks[0]
                     .damage_per_hit[0];
  EXPECT_NEAR(own, other * (1 + kSacredMaxBossDamagePct), 1e-9 * own);
}

// A boss's Arcane Force requirement cuts the damage as a river map's does:
// meeting 10% of it deals 30%.
TEST(ComputeBossParamsTest, ArcaneForceScalesTheDamageDealt) {
  GameState state({}, {}, {}, {{"arm", MakeMob("Zakum's Arm", 700000)}}, {});
  EquipSword(state);
  EquipSymbol(state, /*level=*/1);  // 30 force
  BossDifficulty free = NormalTwoPhase();
  BossDifficulty asking = NormalTwoPhase();
  asking.set_arcane_force(300);

  double full =
      ComputeBossParams(state, "zakum", free, 0).attacks[0].damage_per_hit[0];
  double starved =
      ComputeBossParams(state, "zakum", asking, 0).attacks[0].damage_per_hit[0];
  EXPECT_NEAR(starved, full * 0.30, 1e-9 * full);
}

// A buff window is fought under the same force requirement: each buffed set
// is built from the character alone, and once dropped the requirement, so a
// starved character's bursts landed in full.
TEST(ComputeBossParamsTest, ABuffWindowTakesTheForceCutToo) {
  Skill strike;
  strike.set_name("Strike");
  strike.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(strike, JOB_ADVANCEMENT_SWORDMAN);
  strike.set_max_level(1);
  strike.set_base_delay_ms(600);
  strike.mutable_base()->set_skill_pct(2.0);
  Skill rage;
  rage.set_name("Rage");
  rage.set_kind(SKILL_KIND_ACTIVE);
  PlaceIn(rage, JOB_ADVANCEMENT_SWORDMAN);
  rage.set_max_level(1);
  rage.set_cooldown_seconds(120.0);
  rage.mutable_buff()->set_duration_seconds(60.0);
  rage.mutable_buff()->mutable_base()->set_damage_pct(0.5);
  GameState state({}, {}, {}, {{"arm", MakeMob("Zakum's Arm", 700000)}}, {},
                  {{"strike", strike}, {"rage", rage}});
  EquipSword(state);
  GrantFirstJobSp(state, 2);
  ASSERT_TRUE(state.character.LearnSkill(strike, 1));
  ASSERT_TRUE(state.character.LearnSkill(rage, 1));
  EquipSymbol(state, /*level=*/1);  // 30 force
  BossDifficulty free = NormalTwoPhase();
  BossDifficulty asking = NormalTwoPhase();
  asking.set_arcane_force(300);

  auto struck = [](const std::vector<AttackOption>& attacks) {
    for (const AttackOption& attack : attacks) {
      if (attack.name == "Strike") {
        return attack.damage_per_hit[0];
      }
    }
    return 0.0;
  };
  CombatParams full = ComputeBossParams(state, "zakum", free, 0);
  CombatParams starved = ComputeBossParams(state, "zakum", asking, 0);
  ASSERT_EQ(starved.buffs.size(), 1u);
  const double buffed = struck(full.Attacks(1));
  ASSERT_GT(buffed, struck(full.attacks));
  EXPECT_NEAR(struck(starved.Attacks(1)), buffed * 0.30, 1e-9 * buffed);
}

// A phase asking its own Sacred Power is fought under it, and the phase that
// names none under the difficulty's: 10 short deals 90%, 30 short 70%.
TEST(ComputeBossParamsTest, EachPhaseIsFoughtUnderItsOwnSacredPower) {
  GameState state({}, {}, {},
                  {{"arm", MakeMob("Zakum's Arm", 700000)},
                   {"body", MakeMob("Zakum", 7000000)}},
                  {});
  EquipSword(state);
  BossDifficulty free = NormalTwoPhase();
  BossDifficulty asking = NormalTwoPhase();
  asking.set_sacred_power(10);
  asking.mutable_phases(1)->set_sacred_power(30);
  for (int phase : {0, 1}) {
    double full = ComputeBossParams(state, "zakum", free, phase)
                      .attacks[0]
                      .damage_per_hit[0];
    double cut = ComputeBossParams(state, "zakum", asking, phase)
                     .attacks[0]
                     .damage_per_hit[0];
    EXPECT_NEAR(cut, full * (phase == 0 ? 0.90 : 0.70), 1e-9 * full)
        << "phase " << phase + 1;
  }
}

// The activity decides which Hyper Stat allocation applies: a boss fight uses
// the bossing one, a map the farming one.
TEST(ComputeBossParamsTest, TheFightPicksTheAllocationForTheActivity) {
  GameState state({}, {}, {},
                  {{"arm", MakeMob("Zakum's Arm", 700000)},
                   {"body", MakeMob("Zakum", 7000000)},
                   {"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}});
  state.current_map = "field";
  state.account.SetAutoswapPresets(true);
  state.MirrorAccount();
  Character grown = state.character.ToProto();
  grown.set_level(200);
  state.character.RestoreFrom(grown, state.catalogs.equips_by_name(),
                              state.catalogs.items_by_name());
  EquipSword(state);
  ASSERT_TRUE(state.character.AllocateHyperStat(HYPER_STAT_FIELD_ATTACK,
                                                StatPreset::kSecond, 10));

  BossDifficulty normal = NormalTwoPhase();
  CombatParams boss = ComputeBossParams(state, "zakum", normal, 0);
  CombatParams mapped = ComputeCombatParams(state);
  ASSERT_TRUE(boss.active);
  ASSERT_TRUE(mapped.active);
  EXPECT_GT(boss.attacks.front().damage_per_hit[0],
            mapped.attacks.front().damage_per_hit[0])
      << "30 attack the farming allocation never bought";
}

// Boss drops roll at the Drop preset's rate, whatever preset the fight used,
// since the player gets no chance to change into drop gear before the boss
// dies.
TEST(ComputeBossParamsTest, TheDropPresetRollsTheDrops) {
  GameState state({}, {}, {},
                  {{"arm", MakeMob("Zakum's Arm", 700000)},
                   {"body", MakeMob("Zakum", 7000000)},
                   {"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}});
  state.current_map = "field";
  state.account.SetAutoswapPresets(true);
  state.MirrorAccount();
  EquipSword(state);
  EquipPrototype charm;
  charm.set_name("Drop Charm");
  charm.set_equip_slot(EQUIP_SLOT_PENDANT);
  charm.mutable_base_stats()->set_item_drop_rate(40);
  state.character.PickUp(std::make_unique<EquipInstance>(charm));
  ASSERT_TRUE(state.character.Equip(0, kDropPreset));

  CombatParams params = ComputeBossParams(state, "zakum", NormalTwoPhase(), 0);
  ASSERT_TRUE(params.active);
  EXPECT_DOUBLE_EQ(params.item_drop_pct, 0.0) << "the fight wears no charm";
  EXPECT_DOUBLE_EQ(params.drop_roll_item_drop_pct, 0.40);
}

// With the switch off, the third preset still rolls them. The player is
// fighting in the preset they chose; the drop gear set aside is what the third
// is for.
TEST(ComputeBossParamsTest, TheDropPresetRollsThemWithTheAutoswapOff) {
  GameState state({}, {}, {},
                  {{"arm", MakeMob("Zakum's Arm", 700000)},
                   {"body", MakeMob("Zakum", 7000000)},
                   {"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}});
  state.current_map = "field";
  EquipSword(state);
  EquipPrototype charm;
  charm.set_name("Drop Charm");
  charm.set_equip_slot(EQUIP_SLOT_PENDANT);
  charm.mutable_base_stats()->set_item_drop_rate(40);
  state.character.PickUp(std::make_unique<EquipInstance>(charm));
  ASSERT_TRUE(state.character.Equip(0, kDropPreset));

  CombatParams params = ComputeBossParams(state, "zakum", NormalTwoPhase(), 0);
  ASSERT_TRUE(params.active);
  EXPECT_DOUBLE_EQ(params.drop_roll_item_drop_pct, 0.40);
}

// The Extreme Green Potion is worth one attack speed stage in a boss fight and
// nothing on a map, and that stage can exceed the cap maps impose.
TEST(ComputeBossParamsTest, TheGreenPotionPassesTheSpeedCapInAFightAlone) {
  GameState state({}, {}, {},
                  {{"arm", MakeMob("Zakum's Arm", 700000)},
                   {"body", MakeMob("Zakum", 7000000)},
                   {"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}});
  state.current_map = "field";
  Character grown = state.character.ToProto();
  grown.set_level(200);
  state.character.RestoreFrom(grown, state.catalogs.equips_by_name(),
                              state.catalogs.items_by_name());
  // Already at the cap, the only place the potion helps.
  EquipSwordAt(state, ATTACK_SPEED_FASTEST_3);

  BossDifficulty normal = NormalTwoPhase();
  double capped = ComputeBossParams(state, "zakum", normal, 0)
                      .attacks.front()
                      .swing_seconds;
  double mapped = ComputeCombatParams(state).attacks.front().swing_seconds;

  ASSERT_TRUE(
      state.character.ToggleConsumable(CONSUMABLE_TYPE_EXTREME_GREEN_POTION));
  EXPECT_LT(ComputeBossParams(state, "zakum", normal, 0)
                .attacks.front()
                .swing_seconds,
            capped);
  EXPECT_DOUBLE_EQ(ComputeCombatParams(state).attacks.front().swing_seconds,
                   mapped)
      << "the map is not a boss fight";
}

// The Wild Totem halves the map's respawn interval, and pace scaling applies on
// top. A boss fight has no respawn interval to halve.
TEST(ComputeBossParamsTest, TheWildTotemHalvesTheBeatOnAMapAlone) {
  GameState state({}, {}, {},
                  {{"arm", MakeMob("Zakum's Arm", 700000)},
                   {"body", MakeMob("Zakum", 7000000)},
                   {"snail", MakeMob("Snail", 15)},
                   {"blue_snail", MakeMob("Blue Snail", 20)}},
                  {{"field", TwoSnailMap()}});
  state.current_map = "field";
  Character grown = state.character.ToProto();
  grown.set_level(220);
  state.character.RestoreFrom(grown, state.catalogs.equips_by_name(),
                              state.catalogs.items_by_name());
  EquipSword(state);
  double speed = GameSpeedFactor(220);

  EXPECT_DOUBLE_EQ(ComputeCombatParams(state).respawn_seconds,
                   kRespawnIntervalSeconds * speed);

  ASSERT_TRUE(state.character.ToggleConsumable(CONSUMABLE_TYPE_WILD_TOTEM));
  EXPECT_DOUBLE_EQ(ComputeCombatParams(state).respawn_seconds,
                   kWildTotemRespawnSeconds * speed);
  EXPECT_DOUBLE_EQ(
      ComputeBossParams(state, "zakum", NormalTwoPhase(), 0).respawn_seconds,
      0.0);
}

// The Frenzy Totem sets its own beat at 240, and a boss fight still has none.
TEST(ComputeBossParamsTest, TheFrenzyTotemSetsTheBeatOnAMapAlone) {
  GameState state({}, {}, {},
                  {{"arm", MakeMob("Zakum's Arm", 700000)},
                   {"body", MakeMob("Zakum", 7000000)},
                   {"snail", MakeMob("Snail", 15)},
                   {"blue_snail", MakeMob("Blue Snail", 20)}},
                  {{"field", TwoSnailMap()}});
  state.current_map = "field";
  Character grown = state.character.ToProto();
  grown.set_level(240);
  state.character.RestoreFrom(grown, state.catalogs.equips_by_name(),
                              state.catalogs.items_by_name());
  EquipSword(state);

  ASSERT_TRUE(state.character.ToggleConsumable(CONSUMABLE_TYPE_FRENZY_TOTEM));
  EXPECT_DOUBLE_EQ(ComputeCombatParams(state).respawn_seconds,
                   kFrenzyTotemRespawnSeconds * GameSpeedFactor(240));
  EXPECT_DOUBLE_EQ(
      ComputeBossParams(state, "zakum", NormalTwoPhase(), 0).respawn_seconds,
      0.0);
}

// A boss's parts stand a room apart, so an attack reaches half as many of them.
// Rounded up, so no attack loses the part it was aimed at. This applies only in
// boss fights; the same skill hits a full map's worth on the field.
TEST(ComputeBossParamsTest, ASwingReachesHalfAsManyPartsOfABoss) {
  Skill slash;
  slash.set_name("Slash Blast");
  slash.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(slash, JOB_ADVANCEMENT_SWORDMAN);
  slash.set_max_level(20);
  slash.set_max_enemies(5);
  slash.mutable_base()->set_skill_pct(1.83);
  GameState state({}, {}, {},
                  {{"arm", MakeMob("Zakum's Arm", 700000)},
                   {"body", MakeMob("Zakum", 7000000)},
                   {"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}}, {{"slash_blast", slash}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 1);
  ASSERT_TRUE(state.character.LearnSkill(slash, 1));

  CombatParams mapped = ComputeCombatParams(state);
  ASSERT_EQ(mapped.attacks.size(), 2u);
  EXPECT_EQ(mapped.attacks[1].max_enemies, 5);

  BossDifficulty normal = NormalTwoPhase();
  CombatParams boss = ComputeBossParams(state, "zakum", normal, 0);
  ASSERT_EQ(boss.attacks.size(), 2u);
  EXPECT_EQ(boss.attacks[1].max_enemies, 3) << "five rounds up to three";
  EXPECT_EQ(boss.attacks[0].max_enemies, 1) << "the poke still reaches one";
}

TEST(ComputeBossParamsTest, EveryPhaseIsItsOwnEncounter) {
  GameState state({}, {}, {},
                  {{"arm", MakeMob("Zakum's Arm", 700000)},
                   {"body", MakeMob("Zakum", 7000000)}},
                  {});
  EquipSword(state);
  BossDifficulty normal = NormalTwoPhase();

  CombatParams first = ComputeBossParams(state, "zakum", normal, 0);
  CombatParams second = ComputeBossParams(state, "zakum", normal, 1);
  EXPECT_NE(first.encounter, second.encounter);
  EXPECT_EQ(first.encounter, BossEncounterKey("zakum", "Normal", 0));
  ASSERT_EQ(second.types.size(), 1u);
  EXPECT_EQ(second.types[0].mob->name(), "Zakum");
  EXPECT_EQ(second.types[0].simultaneous, 1);
}

TEST(ComputeBossParamsTest, InactivePastTheLastPhaseAndWithoutAWeapon) {
  GameState state({}, {}, {}, {{"arm", MakeMob("Zakum's Arm", 700000)}}, {});
  BossDifficulty normal = NormalTwoPhase();
  EXPECT_FALSE(ComputeBossParams(state, "zakum", normal, 0).active);
  EquipSword(state);
  EXPECT_TRUE(ComputeBossParams(state, "zakum", normal, 0).active);
  EXPECT_FALSE(ComputeBossParams(state, "zakum", normal, 2).active);
  EXPECT_FALSE(ComputeBossParams(state, "zakum", normal, -1).active);
  // Phase 1 names a mob missing from this catalog, so there's nothing to fight.
  EXPECT_FALSE(ComputeBossParams(state, "zakum", normal, 1).active);
}

// Throwing Star Barrage's shape: a buff that gives another skill extra hits of
// its own while active. Three more sets of stars, each reaching enemies the
// attack itself doesn't, and none copied by the shadow.
TEST(ComputeCombatParamsTest, ABuffCanWidenAnotherSkillWithHitsOfItsOwn) {
  Skill quad;
  quad.set_name("Quad Star");
  quad.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(quad, JOB_ADVANCEMENT_SWORDMAN);
  quad.set_max_level(30);
  quad.set_base_delay_ms(660);
  quad.set_max_enemies(1);
  quad.set_lines(4);
  quad.mutable_base()->set_skill_pct(1.00);

  Skill partner;
  partner.set_name("Shadow Partner");
  partner.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(partner, JOB_ADVANCEMENT_SWORDMAN);
  partner.set_max_level(20);
  partner.mutable_base()->set_mirror_line_pct(0.70);

  double kept[2] = {0.0, 0.0};
  for (int pass = 0; pass < 2; ++pass) {
    Skill barrage;
    barrage.set_name("Throwing Star Barrage");
    barrage.set_kind(SKILL_KIND_ACTIVE);
    PlaceIn(barrage, JOB_ADVANCEMENT_SWORDMAN);
    barrage.set_max_level(30);
    barrage.set_base_delay_ms(120);
    barrage.mutable_buff()->set_duration_seconds(30.0);
    SkillBoost* spread = barrage.mutable_buff()->add_boost();
    spread->set_skill_name("Quad Star");
    SwingHit* stars = spread->add_extra_hit();
    stars->set_label("Spread");
    stars->set_casts(3);
    stars->set_lines(4);
    stars->set_max_enemies(4);
    stars->set_skips_mirror(pass == 0);
    stars->mutable_base()->set_skill_pct(3.79);

    GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                    {{"field", TwoSnailMap()}},
                    {{"quad_star", quad},
                     {"shadow_partner", partner},
                     {"barrage", barrage}});
    state.current_map = "field";
    EquipSword(state);
    GrantFirstJobSp(state, 3);
    ASSERT_TRUE(state.character.LearnSkill(quad, 1));
    ASSERT_TRUE(state.character.LearnSkill(partner, 1));
    ASSERT_TRUE(state.character.LearnSkill(barrage, 1));

    CombatParams params = ComputeCombatParams(state);
    ASSERT_EQ(params.buffs.size(), 1u);
    ASSERT_EQ(params.attacks.size(), 2u);
    // Nothing is added until the barrage is up.
    EXPECT_TRUE(params.attacks[1].wide_hit_damage.empty());
    EXPECT_EQ(params.attacks[1].wide_hit_enemies, 0);

    const std::vector<AttackOption>& under = params.Attacks(1);
    ASSERT_EQ(under.size(), params.attacks.size());
    const AttackOption& widened = under[1];
    ASSERT_FALSE(widened.wide_hit_damage.empty());
    // Three strikes of four stars, tracked separately from the attack: they
    // land on four enemies, where the attack itself hits one.
    EXPECT_EQ(widened.wide_hit_enemies, 4);
    EXPECT_EQ(widened.wide_hit_groups.size(), 3u);
    // The attack itself is unchanged: four lines and their shadow, as before.
    EXPECT_NEAR(widened.damage_per_hit[0], params.attacks[1].damage_per_hit[0],
                1e-9);
    kept[pass] = widened.wide_hit_damage[0] / widened.damage_per_hit[0];
  }
  // Twelve stars at 379%, against the attack's four lines at 100%, each copied
  // by the shadow at 70%.
  EXPECT_NEAR(kept[0], 12 * 3.79 / (4 * 1.70), 1e-9);
  // The same hits with the shadow left on, as for every other skill.
  EXPECT_NEAR(kept[1] / kept[0], 1.70, 1e-9);
}

// The level ladder on a granted hit comes from the granting skill. The attack
// it joins is read at its own level, so a ladder on the hit would count twice.
TEST(ComputeCombatParamsTest, AHandedHitClimbsTheGrantingSkillsLadder) {
  Skill quad;
  quad.set_name("Quad Star");
  quad.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(quad, JOB_ADVANCEMENT_SWORDMAN);
  quad.set_max_level(30);
  quad.set_base_delay_ms(660);
  quad.set_max_enemies(1);
  quad.mutable_base()->set_skill_pct(1.00);

  Skill barrage;
  barrage.set_name("Throwing Star Barrage");
  barrage.set_kind(SKILL_KIND_ACTIVE);
  PlaceIn(barrage, JOB_ADVANCEMENT_SWORDMAN);
  barrage.set_max_level(30);
  barrage.set_base_delay_ms(120);
  barrage.mutable_buff()->set_duration_seconds(30.0);
  SkillBoost* spread = barrage.mutable_buff()->add_boost();
  spread->set_skill_name("Quad Star");
  SwingHit* stars = spread->add_extra_hit();
  stars->set_max_enemies(4);
  stars->mutable_base()->set_skill_pct(1.00);
  stars->mutable_per_level()->set_skill_pct(1.00);

  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}},
                  {{"quad_star", quad}, {"barrage", barrage}});
  state.current_map = "field";
  EquipSword(state);
  GrantFirstJobSp(state, 5);
  ASSERT_TRUE(state.character.LearnSkill(quad, 1));
  ASSERT_TRUE(state.character.LearnSkill(barrage, 4));

  CombatParams params = ComputeCombatParams(state);
  const AttackOption& widened = params.Attacks(1)[1];
  ASSERT_FALSE(widened.wide_hit_damage.empty());
  // 400% at the barrage's fourth level, against an attack still worth 100%.
  EXPECT_NEAR(widened.wide_hit_damage[0] / widened.damage_per_hit[0], 4.0,
              1e-9);
}

// Barbed Lash names Demon Lash alone, and all four of its strikes must hear it.
TEST(ComputeCombatParamsTest, BarbedLashReachesEveryStrikeOfDemonLash) {
  const std::map<std::string, Skill> skills = LoadTestData<Skill>("skills");
  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}}, skills);
  Character demon = state.character.proto();
  demon.set_job(JOB_DEMON_SLAYER_II);
  demon.set_job_stage(2);
  demon.set_level(60);
  (*demon.mutable_skill_levels())["Demon Lash"] = 10;
  (*demon.mutable_skill_levels())["Soul Eater"] = 20;
  state.current_map = "field";
  EquipPrototype axe;
  axe.set_name("Axe");
  axe.set_equip_type(EQUIP_TYPE_ONE_HANDED_AXE);
  axe.set_equip_slot(EQUIP_SLOT_PRIMARY_WEAPON);
  axe.set_attack_speed(ATTACK_SPEED_AVERAGE);
  axe.mutable_base_stats()->set_attack(50);
  axe.mutable_base_stats()->set_max_fury(50);
  std::vector<double> bare;
  for (const int barbed : {0, 25}) {
    (*demon.mutable_skill_levels())["Barbed Lash"] = barbed;
    state.character.RestoreFrom(demon, {}, {});
    state.character.PickUp(std::make_unique<EquipInstance>(axe));
    ASSERT_TRUE(state.character.Equip(0));
    const CombatParams params = ComputeCombatParams(state);
    const AttackOption* lash = FindAttack(params, "Demon Lash");
    ASSERT_NE(lash, nullptr);
    std::vector<double> strikes = {lash->damage_per_hit[0]};
    for (const auto& strike : lash->combo) {
      strikes.push_back(strike->damage_per_hit[0]);
    }
    ASSERT_EQ(strikes.size(), 4u);
    if (barbed == 0) {
      bare = strikes;
      continue;
    }
    EXPECT_NEAR(strikes[0] / bare[0], 190.0 / 110.0, 1e-9);
    EXPECT_NEAR(strikes[1] / bare[1], 190.0 / 110.0, 1e-9);
    EXPECT_NEAR(strikes[2] / bare[2], 180.0 / 100.0, 1e-9);
    EXPECT_NEAR(strikes[3] / bare[3], 180.0 / 100.0, 1e-9);
    const AttackOption* eater = FindAttack(params, "Soul Eater");
    ASSERT_NE(eater, nullptr);
    EXPECT_EQ(eater->channel.pulses, 20) << "60 Fury at 3 a pulse";
  }
}

// The shipped 1st job on the shield every Demon Slayer starts with.
TEST(ComputeCombatParamsTest, TheDemonSlayersBookRunsOnTheShieldsFury) {
  GameState state({}, {}, {}, {{"snail", MakeMob("Snail", 15)}},
                  {{"field", TwoSnailMap()}}, LoadTestData<Skill>("skills"));
  Character demon = state.character.proto();
  demon.set_job(JOB_DEMON);
  state.character.RestoreFrom(demon, {}, {});
  state.current_map = "field";
  EquipPrototype axe;
  axe.set_name("Axe");
  axe.set_equip_type(EQUIP_TYPE_ONE_HANDED_AXE);
  axe.set_equip_slot(EQUIP_SLOT_PRIMARY_WEAPON);
  axe.set_attack_speed(ATTACK_SPEED_AVERAGE);
  axe.mutable_base_stats()->set_attack(50);
  state.character.PickUp(std::make_unique<EquipInstance>(axe));
  GrantFirstJobSp(state, 40, JOB_DEMON_SLAYER);
  state.character.Equip(0);
  EquipPrototype shield;
  shield.set_name("Shield");
  shield.set_equip_type(EQUIP_TYPE_DEMON_AEGIS);
  shield.set_equip_slot(EQUIP_SLOT_SECONDARY);
  shield.mutable_base_stats()->set_max_fury(21);
  state.character.PickUp(std::make_unique<EquipInstance>(shield));
  state.character.Equip(0);
  const std::map<std::string, Skill>& skills = state.catalogs.skills();
  ASSERT_TRUE(state.character.LearnSkill(skills.at("demon_lash"), 10));
  ASSERT_TRUE(state.character.LearnSkill(skills.at("grim_scythe"), 15));

  CombatParams params = ComputeCombatParams(state);
  EXPECT_EQ(params.max_fury, 31);
  const AttackOption* lash = FindAttack(params, "Demon Lash");
  ASSERT_NE(lash, nullptr);
  ASSERT_EQ(lash->combo.size(), 3u);
  EXPECT_EQ(lash->fury_per_hit, 5);
  EXPECT_EQ(lash->fury_on_boss, 10) << "from Fury Unleashed, held for free";
  EXPECT_EQ(lash->combo[2]->max_enemies, 4);
  EXPECT_EQ(lash->combo[2]->fury_on_boss, 10);
  // 100% x4 against 110% x2.
  EXPECT_NEAR(lash->combo[2]->damage_per_hit[0] / lash->damage_per_hit[0],
              400.0 / 220.0, 1e-9);
  const AttackOption* scythe = FindAttack(params, "Grim Scythe");
  ASSERT_NE(scythe, nullptr);
  EXPECT_EQ(scythe->fury_cost, 2);
  EXPECT_EQ(scythe->channel.pulses, 15) << "the odd point buys no pulse";
  EXPECT_EQ(scythe->channel.min_pulses, 1);
}

}  // namespace
}  // namespace ms
