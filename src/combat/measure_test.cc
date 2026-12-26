#include "src/combat/measure.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "src/combat/encounter.h"
#include "src/protos/mob.pb.h"

namespace ms {
namespace {

Mob MakeMob(const std::string& name, int64_t max_hp) {
  Mob mob;
  mob.set_name(name);
  mob.set_max_hp(max_hp);
  return mob;
}

// One attack dealing `damage` to one monster every `swing` seconds, hitting up
// to `reach` monsters at once.
CombatParams MakeParams(const Mob* mob, double swing, double damage,
                        int reach = 1) {
  CombatParams params;
  params.active = true;
  params.encounter = "field";
  params.respawn_seconds = 1e9;
  CombatType type;
  type.mob = mob;
  type.simultaneous = 1;
  params.types.push_back(type);
  AttackOption attack;
  attack.max_enemies = reach;
  attack.swing_seconds = swing;
  attack.damage_per_hit = {damage};
  params.attacks.push_back(std::move(attack));
  return params;
}

TEST(MeasureFightTest, TheRateIsTheDamageOverTheHorizon) {
  Mob mob = MakeMob("Snail", 10);
  CombatParams params = MakeParams(&mob, 2.0, 50.0);

  Sequence played = MeasureFight(params, 100.0);
  EXPECT_NEAR(played.seconds, 100.0, 1e-6);
  EXPECT_NEAR(played.damage, 50 * 50.0, 1e-6);
  EXPECT_EQ(played.main_attack, 0);
  ASSERT_EQ(played.by_attack.size(), 1u);
  EXPECT_NEAR(played.by_attack[0].damage, played.damage, 1e-6);
}

// The crowd size is whatever the caller asks for, not what the map holds.
TEST(MeasureFightTest, TheCrowdIsTheOneAskedFor) {
  Mob mob = MakeMob("Snail", 10);
  CombatParams params = MakeParams(&mob, 1.0, 10.0, /*reach=*/6);

  EXPECT_NEAR(MeasureFight(params, 10.0, 1).damage, 10 * 10.0, 1e-6);
  EXPECT_NEAR(MeasureFight(params, 10.0, 4).damage, 10 * 40.0, 1e-6);
  // The attack hits six, so a bigger crowd adds nothing.
  EXPECT_NEAR(MeasureFight(params, 10.0, 12).damage, 10 * 60.0, 1e-6);
}

// Two runs of the same build give the same result exactly. A sim comparing
// scrolls needs to see the scroll's effect, not random noise.
TEST(MeasureFightTest, TwoRunsAgreeExactly) {
  Mob mob = MakeMob("Snail", 10);
  CombatParams params = MakeParams(&mob, 1.0, 25.0);
  HitGroup group;
  group.damage = {25.0};
  group.rolls.lines = 4;
  group.rolls.mastery = 0.4;
  group.rolls.crit_rate = 0.5;
  group.rolls.crit_dmg = 1.0;
  params.attacks[0].groups.push_back(group);

  EXPECT_EQ(MeasureFight(params, 100.0).damage,
            MeasureFight(params, 100.0).damage);
}

// A summon's damage is added to the attacks' damage, not substituted for it,
// and reported separately so the caller can see where the damage came from.
TEST(MeasureFightTest, AnOwnClockCastIsCountedApart) {
  Mob mob = MakeMob("Snail", 10);
  CombatParams params = MakeParams(&mob, 1.0, 10.0);
  AttackOption summon;
  summon.max_enemies = 1;
  summon.interval_seconds = 2.0;
  summon.damage_per_hit = {30.0};
  params.auto_attacks.push_back(summon);

  Sequence played = MeasureFight(params, 100.0);
  EXPECT_NEAR(played.by_attack[0].damage, 100 * 10.0, 1e-6);
  EXPECT_NEAR(played.own_clock_damage, 50 * 30.0, 1e-6);
  EXPECT_NEAR(played.damage, played.by_attack[0].damage + 50 * 30.0, 1e-6);
}

// Two summons on one clock are reported as two named rows, heaviest first. A
// single combined row wouldn't say which summon did the damage.
TEST(MeasureFightTest, EveryOwnClockSourceIsNamedApart) {
  Mob mob = MakeMob("Snail", 10);
  CombatParams params = MakeParams(&mob, 1.0, 10.0);
  AttackOption phoenix;
  phoenix.name = "Phoenix";
  phoenix.max_enemies = 1;
  phoenix.interval_seconds = 2.0;
  phoenix.damage_per_hit = {30.0};
  params.auto_attacks.push_back(phoenix);
  AttackOption blaster = phoenix;
  blaster.name = "Arrow Blaster";
  blaster.interval_seconds = 5.0;
  blaster.damage_per_hit = {80.0};
  params.auto_attacks.push_back(blaster);

  Sequence played = MeasureFight(params, 100.0);
  ASSERT_EQ(played.own_clock_by_source.size(), 2u);
  EXPECT_EQ(played.own_clock_by_source[0].first, "Arrow Blaster");
  EXPECT_NEAR(played.own_clock_by_source[0].second, 20 * 80.0, 1e-6);
  EXPECT_EQ(played.own_clock_by_source[1].first, "Phoenix");
  EXPECT_NEAR(played.own_clock_by_source[1].second, 50 * 30.0, 1e-6);
  EXPECT_NEAR(played.own_clock_by_source[0].second +
                  played.own_clock_by_source[1].second,
              played.own_clock_damage, 1e-6);
}

// Damage that rides on an attack, such as a Final Attack or the burn it left,
// is included in that attack's total and also reported separately within it.
TEST(MeasureFightTest, WhatRidesASwingIsSplitOutOfIt) {
  Mob mob = MakeMob("Snail", 10);
  CombatParams params = MakeParams(&mob, 1.0, 10.0);
  FinalAttackRoll follow;
  follow.chance = 1.0;
  follow.damage = {4.0};
  params.attacks[0].final_attack_rolls.push_back(follow);
  params.attacks[0].final_attack_damage = {4.0};
  DotApplication burn;
  burn.damage = {1.0};
  burn.interval_seconds = 1.0;
  burn.duration_seconds = 100.0;
  burn.slot = 0;
  params.attacks[0].dots.push_back(burn);

  Sequence played = MeasureFight(params, 100.0, 1);
  EXPECT_NEAR(played.by_attack[0].final_attack_damage, 100 * 4.0, 1e-6);
  EXPECT_NEAR(played.by_attack[0].burn_damage, 99 * 1.0, 1e-6);
  // Both are already included in the attack's own total.
  EXPECT_NEAR(played.by_attack[0].damage,
              100 * 10.0 + played.by_attack[0].final_attack_damage +
                  played.by_attack[0].burn_damage,
              1e-6);
}

// A buff active for two seconds out of every ten reports an uptime of one
// fifth, which is what a pulse gated on it is worth.
TEST(MeasureFightTest, ABuffReportsTheShareItStood) {
  Mob mob = MakeMob("Snail", 10);
  CombatParams params = MakeParams(&mob, 1.0, 10.0);
  BuffOption buff;
  buff.duration_seconds = 2.0;
  buff.cooldown_seconds = 10.0;
  params.buffs.push_back(std::move(buff));
  AttackSet set;
  set.attacks = params.attacks;
  params.buffed[1] = std::move(set);

  Sequence played = MeasureFight(params, 1000.0);
  ASSERT_EQ(played.buff_uptime.size(), 1u);
  EXPECT_NEAR(played.buff_uptime[0], 0.2, 0.01);
}

// A hold's length depends on the target's HP. Against kMeasuredMobHp the orb
// runs all twelve pulses; against a real monster it stops at its minimum of
// five and measures at a fraction of its worth.
TEST(MeasureFightTest, AHoldRunsItsFullLengthAgainstAMeasurementDummy) {
  auto measure = [](int64_t hp) {
    Mob mob = MakeMob("Dummy", hp);
    CombatParams params = MakeParams(&mob, 0.0, 0.0);
    AttackOption& orb = params.attacks[0];
    orb.channel.pulses = 12;
    orb.channel.min_pulses = 5;
    orb.channel.pulse_seconds = 0.15;
    orb.channel.finish_seconds = 0.2;
    orb.channel.min_seconds = 0.96;
    orb.groups.push_back({{10.0}, SwingRolls{}});
    orb.damage_per_hit = {12 * 10.0};
    orb.swing_seconds = HoldSeconds(orb.channel, orb.channel.pulses);
    return MeasureFight(params, 96.0).damage;
  };
  EXPECT_NEAR(measure(kMeasuredMobHp), 48 * 120.0, 1e-6);  // 2s a hold
  EXPECT_NEAR(measure(1), 100 * 50.0, 1e-6);               // 0.96s a hold
}

// Three swings kill three mobs one at a time; the dead stay dead.
TEST(MeasureClearTest, TheClearEndsWithTheLastKill) {
  Mob mob = MakeMob("Snail", 100);
  CombatParams params = MakeParams(&mob, 2.0, 100.0);

  EXPECT_NEAR(MeasureClear(params, 3, 100.0), 6.0, 1e-6);
  // A swing wide enough for the crowd kills it at once.
  params.attacks[0].max_enemies = 3;
  EXPECT_NEAR(MeasureClear(params, 3, 100.0), 2.0, 1e-6);
}

TEST(MeasureClearTest, AClearPastTheLimitStopsThere) {
  Mob mob = MakeMob("Snail", 1000);
  CombatParams params = MakeParams(&mob, 2.0, 100.0);

  EXPECT_NEAR(MeasureClear(params, 2, 10.0), 10.0, 1e-6);
}

TEST(MeasureFightTest, NothingToFightMeasuresNothing) {
  CombatParams params;
  Sequence played = MeasureFight(params, 100.0);
  EXPECT_EQ(played.damage, 0.0);
  EXPECT_EQ(played.main_attack, -1);
}

// A 120s run casts a 360s Origin once; a long fight casts it a third as
// often, and swings the filler in the time it no longer spends casting.
TEST(MeasureFightTest, AnAttackPastTheRunIsCutToItsCycleShare) {
  CombatParams params;
  AttackOption filler;
  filler.swing_seconds = 1.0;
  AttackOption origin;
  origin.name = "Origin";
  origin.swing_seconds = 4.0;
  origin.cooldown_seconds = 360.0;
  params.attacks = {filler, origin};
  Sequence played;
  played.seconds = 120.0;
  played.main_attack = 0;
  played.by_attack = {AttackTally{11600.0, 116}, AttackTally{30000.0, 1}};
  played.own_clock_by_source = {{"Origin", 6000.0}};
  played.own_clock_damage = 6000.0;
  played.damage = 11600.0 + 30000.0 + 6000.0;

  ToCycleShare(params, &played);
  EXPECT_NEAR(played.damage, (120.0 - 4.0 / 3.0) * 100.0 + 36000.0 / 3.0, 1e-6);
  EXPECT_NEAR(played.own_clock_damage, 2000.0, 1e-6);

  // Nothing outlasts a run as long as its longest cooldown.
  Sequence whole = played;
  whole.seconds = 360.0;
  const double before = whole.damage;
  ToCycleShare(params, &whole);
  EXPECT_EQ(whole.damage, before);
}

// A measured fight never lets an Ascent out; MeasureAscents prices the
// fight's three uses, and WithAscents spends them against the body.
TEST(MeasureFightTest, AscentsArePricedApartAndSpentAgainstTheBody) {
  Mob mob = MakeMob("Zakum", 1000000);
  CombatParams params = MakeParams(&mob, 1.0, 100.0);
  AttackOption ascent;
  ascent.max_enemies = 1;
  ascent.swing_seconds = 2.0;
  ascent.damage_per_hit = {10000.0};
  ascent.held = true;
  params.attacks.push_back(std::move(ascent));

  Sequence played = MeasureFight(params, 100.0);
  EXPECT_NEAR(played.damage, 100 * 100.0, 1e-6);

  // Each 2s cast deals 10,000 where the filler would have dealt 200.
  const double ascents = MeasureAscents(params, 100.0, played.damage);
  EXPECT_NEAR(ascents, 3 * (10000.0 - 200.0), 1e-6);
  EXPECT_NEAR(WithAscents(100.0, 100000.0, ascents),
              100000.0 / ((100000.0 - ascents) / 100.0), 1e-9);
  EXPECT_EQ(WithAscents(100.0, 100000.0, 0.0), 100.0);
  // A fight that would outlast its 600s limit ends there, the uses with it.
  EXPECT_NEAR(WithAscents(100.0, 100000.0, ascents, 600.0),
              100.0 + ascents / 600.0, 1e-9);
  EXPECT_NEAR(WithAscents(100.0, 100000.0, ascents, 2000.0),
              WithAscents(100.0, 100000.0, ascents), 1e-9);
}

// Combining the two runs matches MeasureFight + MeasureAscents bit-for-bit,
// including when a burst buff holds back the first two Ascent releases and
// swing boundaries do not divide the quarter-horizon evenly.
TEST(MeasureFightTest, CombinedMeasurementMatchesSeparateRunsBitForBit) {
  Mob mob = MakeMob("Zakum", 1000000);
  CombatParams params = MakeParams(&mob, 0.72, 100.0);
  AttackOption ascent;
  ascent.name = "Ascent";
  ascent.max_enemies = 1;
  ascent.swing_seconds = 1.9;
  ascent.damage_per_hit = {15000.0};
  ascent.held = true;
  params.attacks.push_back(ascent);

  BuffOption burst;
  burst.name = "Burst";
  burst.duration_seconds = 20.0;
  burst.cooldown_seconds = 120.0;
  params.buffs.push_back(burst);
  AttackSet buffed;
  buffed.attacks = params.attacks;
  buffed.attacks[0].damage_per_hit[0] = 250.0;
  params.buffed[1] = buffed;

  for (double horizon : {100.0, 360.0, 1200.0}) {
    Sequence separate = MeasureFight(params, horizon);
    const double separate_ascents =
        MeasureAscents(params, horizon, separate.damage);
    double combined_ascents = -1.0;
    Sequence combined =
        MeasureFightWithAscents(params, horizon, &combined_ascents);
    EXPECT_EQ(combined.damage, separate.damage);
    EXPECT_EQ(combined.seconds, separate.seconds);
    EXPECT_EQ(combined_ascents, separate_ascents);
  }
}

}  // namespace
}  // namespace ms
