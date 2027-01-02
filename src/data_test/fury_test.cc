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

}  // namespace
}  // namespace ms
