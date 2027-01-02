// The Demon Slayer's Fury against the shipped book: every buff that costs it is
// paid for when it is due, Boundless Rage above all, which also waits for some
// attack to be worth the Fury it saves. That wait is the trap: a later skill
// that beats every spender would leave Rage standing ready for the whole fight.
#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "src/character/character.h"
#include "src/character/progression.h"
#include "src/combat/encounter.h"
#include "src/combat/fight.h"
#include "src/combat/measure.h"
#include "src/embedded_data.h"
#include "src/game_state.h"
#include "src/proto_loader.h"
#include "src/protos/map.pb.h"
#include "src/protos/mob.pb.h"

namespace ms {
namespace {

constexpr double kGameSeconds = 600.0;
// Lash earns the dearest buff in about two seconds; a cast or two on top.
constexpr double kLongestWait = 5.0;

std::unique_ptr<GameState> DemonSlayerAt(int level) {
  TestOptions options;
  options.job = JOB_ADVANCEMENT_DEMON_SLAYER_IV;
  options.level = level;
  options.playable_roster = false;
  return std::make_unique<GameState>(
      LoadTextProtoMap<EquipPrototype>(EmbeddedEquips()),
      LoadTextProtoMap<Scroll>(EmbeddedScrolls()),
      LoadTextProtoMap<ItemPrototype>(EmbeddedItems()),
      LoadTextProtoMap<Mob>(EmbeddedMobs()),
      LoadTextProtoMap<MapData>(EmbeddedMaps()),
      LoadTextProtoMap<Skill>(EmbeddedSkills()), GameMode::kMax, options, 1,
      LoadTextProtoMap<EquipSet>(EmbeddedSets()),
      LoadTextProtoMap<Boss>(EmbeddedBosses()));
}

Mob Dummy(int level, bool boss) {
  Mob mob;
  mob.set_name("Dummy");
  mob.set_level(level);
  mob.set_max_hp(kMeasuredMobHp);
  mob.set_pdr(boss ? 50 : 10);
  mob.set_boss(boss);
  return mob;
}

MapData Dummies(int count) {
  MapData map;
  map.set_name("Dummies");
  Spawn* spawn = map.add_spawns();
  spawn->set_mob("dummy");
  spawn->set_count(count);
  return map;
}

void ExpectNoBuffWaits(const CombatParams& params, int enemies, double speed) {
  ASSERT_TRUE(params.active);
  const Sequence played = MeasureFight(params, kGameSeconds * speed, enemies);
  int paid = 0;
  bool rage = false;
  for (std::size_t i = 0; i < params.buffs.size(); ++i) {
    const BuffOption& buff = params.buffs[i];
    if (buff.fury_cost <= 0.0) {
      continue;
    }
    ++paid;
    rage = rage || buff.frees_fury;
    EXPECT_LE(played.buff_longest_wait[i], kLongestWait * speed) << buff.name;
    const double most =
        std::min(1.0, buff.duration_seconds / std::max(buff.duration_seconds,
                                                       buff.cooldown_seconds));
    EXPECT_GE(played.buff_uptime[i], 0.9 * most) << buff.name;
  }
  EXPECT_TRUE(rage);
  EXPECT_GE(paid, 3);
}

TEST(FuryTest, EveryBuffIsPaidForWhenDue) {
  for (const int level : {139, 160, 200, 260}) {
    std::unique_ptr<GameState> state = DemonSlayerAt(level);
    for (const int enemies : {1, 2, 4, 6, 8, 12, 15}) {
      SCOPED_TRACE(testing::Message() << level << " against " << enemies);
      ExpectNoBuffWaits(ComputeCombatParams(*state, Dummies(enemies),
                                            Dummy(level, false), "dummies"),
                        enemies, GameSpeedFactor(level));
    }
    SCOPED_TRACE(testing::Message() << level << " against a boss");
    ExpectNoBuffWaits(ComputeBossParams(*state, Dummy(level, true), "dummy"), 1,
                      1.0);
  }
}

// Mobs that die and come back, so Fury's worth falls as each pack nears death.
TEST(FuryTest, NoBuffWaitsWhileFarming) {
  for (const int level : {139, 200, 260}) {
    std::unique_ptr<GameState> state = DemonSlayerAt(level);
    for (const int enemies : {1, 4, 8, 15}) {
      for (const int swings : {2, 5, 20}) {
        SCOPED_TRACE(testing::Message() << level << " against " << enemies
                                        << " lasting " << swings);
        Mob mob = Dummy(level, false);
        CombatParams params =
            ComputeCombatParams(*state, Dummies(enemies), mob, "dummies");
        ASSERT_TRUE(params.active);
        double best = 0.0;
        for (const AttackOption& attack : params.attacks) {
          if (attack.cooldown_seconds <= 0.0) {
            best = std::max(best, attack.damage_per_hit[0]);
          }
        }
        mob.set_max_hp(static_cast<int64_t>(best * swings));
        params = ComputeCombatParams(*state, Dummies(enemies), mob, "dummies");
        const double step = 0.1 * GameSpeedFactor(level);
        CombatSim sim;
        for (int i = 0; i < 6000; ++i) {
          sim.Advance(params, step);
        }
        for (std::size_t i = 0; i < params.buffs.size(); ++i) {
          EXPECT_LE(sim.LongestWait(i), kLongestWait * GameSpeedFactor(level))
              << params.buffs[i].name;
        }
      }
    }
  }
}

const AttackOption* Named(const std::vector<AttackOption>& attacks,
                          const std::string& name) {
  for (const AttackOption& attack : attacks) {
    if (attack.name == name) {
      return &attack;
    }
  }
  return nullptr;
}

// Demon Awakening's Lash isn't Demon Lash by name, but takes what names it.
TEST(FuryTest, TheEnhancedLashTakesDemonLashsBoosts) {
  std::unique_ptr<GameState> state = DemonSlayerAt(260);
  const CombatParams params =
      ComputeCombatParams(*state, Dummies(1), Dummy(260, false), "dummies");
  const AttackOption* lash = Named(params.attacks, "Enhanced Demon Lash");
  const AttackOption* plain = Named(params.attacks, "Demon Lash");
  ASSERT_NE(lash, nullptr);
  ASSERT_NE(plain, nullptr);
  EXPECT_EQ(lash->charges, 60);
  ASSERT_EQ(lash->combo.size(), 3u);
  // GMS's 6, and one each from Spread and the Boost.
  EXPECT_EQ(lash->max_enemies, 8);
  EXPECT_EQ(lash->combo[2]->max_enemies, 8);
  EXPECT_EQ(lash->fury_per_hit, plain->fury_per_hit);
}

// Spirit of Rage bites at 1.98s and every 1.08s until its 16 seconds are out.
TEST(FuryTest, TheSerpentBitesForAsLongAsItStands) {
  std::unique_ptr<GameState> state = DemonSlayerAt(260);
  const CombatParams params =
      ComputeCombatParams(*state, Dummies(1), Dummy(260, false), "dummies");
  const AttackOption* serpent = Named(params.auto_attacks, "Spirit of Rage");
  ASSERT_NE(serpent, nullptr);
  EXPECT_EQ(serpent->max_pulses, 13);
  ASSERT_NE(serpent->final_strike, nullptr);
  EXPECT_EQ(serpent->final_strike->lines, 15);
}

TEST(FuryTest, BothOfOrthrusReturnFuryOnTheirOwnClocks) {
  std::unique_ptr<GameState> state = DemonSlayerAt(260);
  const CombatParams params =
      ComputeCombatParams(*state, Dummies(1), Dummy(260, false), "dummies");
  std::vector<double> fury;
  std::vector<double> clocks;
  for (const AttackOption& attack : params.auto_attacks) {
    if (attack.name == "Orthrus") {
      EXPECT_GE(attack.needs_buff, 0);
      fury.push_back(attack.fury_per_use);
      clocks.push_back(attack.interval_seconds / GameSpeedFactor(260));
    }
  }
  EXPECT_EQ(fury, (std::vector<double>{8.0, 12.0}));
  EXPECT_EQ(clocks, (std::vector<double>{2.0, 3.0}));
}

TEST(FuryTest, RavenStormAndDemonBaneAreCastUntouched) {
  std::unique_ptr<GameState> state = DemonSlayerAt(260);
  const CombatParams params =
      ComputeBossParams(*state, Dummy(260, true), "dummy");
  for (const char* name : {"Raven Storm", "Demon Bane"}) {
    const AttackOption* attack = Named(params.attacks, name);
    ASSERT_NE(attack, nullptr) << name;
    EXPECT_EQ(attack->channel.damage_taken_pct, 1.0) << name;
  }
}

}  // namespace
}  // namespace ms
