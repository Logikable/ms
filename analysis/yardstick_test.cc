#include "analysis/yardstick.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <map>
#include <memory>
#include <string>

#include "src/character/character_stats.h"
#include "src/character/skill_placement.h"
#include "src/game_state.h"
#include "src/item/equip_instance.h"
#include "src/protos/boss.pb.h"
#include "src/protos/equip.pb.h"
#include "src/protos/map.pb.h"
#include "src/protos/mob.pb.h"
#include "src/protos/skill.pb.h"
#include "src/testing/prototypes.h"

namespace ms {
namespace {

EquipPrototype Sword(AttackSpeed speed, int attack,
                     const std::string& name = "Sword") {
  EquipPrototype sword;
  sword.set_name(name);
  sword.set_equip_type(EQUIP_TYPE_ONE_HANDED_SWORD);
  sword.set_equip_slot(EQUIP_SLOT_PRIMARY_WEAPON);
  sword.set_attack_speed(speed);
  // Set both attack and magic attack, so the attack lands whatever the starting
  // job.
  sword.mutable_base_stats()->set_attack(attack);
  sword.mutable_base_stats()->set_magic_attack(attack);
  return sword;
}

Skill SlashBlast() {
  Skill slash;
  slash.set_name("Slash Blast");
  slash.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(slash, JOB_ADVANCEMENT_SWORDMAN);
  slash.set_max_level(20);
  slash.set_max_enemies(6);
  slash.mutable_base()->set_skill_pct(1.83);
  return slash;
}

// A character on a field of snails with a sword and one attack skill. Strands
// are looked up by name in the catalog, so the basic attack produces none: an
// empty book ranks every candidate equal.
std::unique_ptr<GameState> ArmedOnAField(
    AttackSpeed speed = ATTACK_SPEED_AVERAGE, int attack = 100) {
  Skill slash = SlashBlast();
  auto state = std::make_unique<GameState>(
      std::map<std::string, EquipPrototype>{}, std::map<std::string, Scroll>{},
      std::map<std::string, ItemPrototype>{},
      std::map<std::string, Mob>{{"snail", SnailMob()}},
      std::map<std::string, MapData>{{"field", SnailMap()}},
      std::map<std::string, Skill>{{"slash_blast", slash}});
  state->current_map = "field";
  state->character.PickUp(
      std::make_unique<EquipInstance>(Sword(speed, attack)));
  state->character.Equip(0);
  while (state->character.proto().job_stage() < 1) {
    if (state->character.CanAdvanceJob()) {
      state->character.AdvanceJob(JOB_SWORDMAN);
    } else {
      state->character.LevelUp();
    }
  }
  while (state->character.sp(1) < 1) {
    state->character.LevelUp();
  }
  state->character.LearnSkill(slash, 1);
  return state;
}

// --- YardstickFor ---

// A character below the first boss has no fight to aim at, and must still rank
// gear by damage.
TEST(YardstickForTest, StandsInAMonsterOfTheirOwnLevel) {
  std::unique_ptr<GameState> state = ArmedOnAField();
  state->character.LevelUp();
  state->character.LevelUp();

  Yardstick yard = YardstickFor(*state);
  EXPECT_EQ(yard.target.level(), state->character.proto().level());
  EXPECT_FALSE(yard.target.boss());
  // No defence, so nothing bought is wasted against it.
  EXPECT_EQ(yard.target.pdr(), 0);
}

TEST(YardstickForTest, CarriesTheSwingsTheFightReallyLands) {
  std::unique_ptr<GameState> state = ArmedOnAField();

  Yardstick yard = YardstickFor(*state);
  ASSERT_FALSE(yard.strands.empty());
  for (const Strand& strand : yard.strands) {
    EXPECT_NE(strand.swing, nullptr);
    EXPECT_GT(strand.per_second, 0.0) << "a strand nothing swings is no strand";
  }
}

// The rate is solved from the played fight, so a weapon that attacks twice as
// often must give the same skill a higher rate.
TEST(YardstickForTest, AFasterWeaponLandsTheSameSwingMoreOften) {
  std::unique_ptr<GameState> slow = ArmedOnAField(ATTACK_SPEED_SLOWER);
  std::unique_ptr<GameState> fast = ArmedOnAField(ATTACK_SPEED_FASTEST_3);

  Yardstick slow_yard = YardstickFor(*slow);
  Yardstick fast_yard = YardstickFor(*fast);
  ASSERT_FALSE(slow_yard.strands.empty());
  ASSERT_FALSE(fast_yard.strands.empty());
  EXPECT_GT(fast_yard.strands.front().per_second,
            slow_yard.strands.front().per_second);
}

// --- WorthOf ---

TEST(WorthOfTest, RisesWithTheAttackItIsHanded) {
  std::unique_ptr<GameState> state = ArmedOnAField();
  Yardstick yard = YardstickFor(*state);
  DerivedStats derived =
      DerivedStatsFor(state->character, state->catalogs.skill_catalog());
  PassiveOffense passives = PassiveOffenseFor(derived);

  EquipStats worn = TotalEquipStats(state->character, derived);
  EquipStats better = worn;
  better.set_attack(worn.attack() + 50);

  double before = WorthOf(*state, yard, worn, passives);
  EXPECT_GT(before, 0.0);
  EXPECT_GT(WorthOf(*state, yard, better, passives), before);
}

// A character with no attack ranks every candidate equal, which is correct:
// nothing they buy changes damage they can't deal.
TEST(WorthOfTest, IsNothingWithoutAStrand) {
  std::unique_ptr<GameState> state = ArmedOnAField();
  DerivedStats derived =
      DerivedStatsFor(state->character, state->catalogs.skill_catalog());

  Yardstick bare;
  bare.target = YardstickFor(*state).target;
  EXPECT_EQ(WorthOf(*state, bare, TotalEquipStats(state->character, derived),
                    PassiveOffenseFor(derived)),
            0.0);
}

// --- HeldYardstick ---
//
// A kit change the key misses serves a stale yardstick for the rest of the
// pass. Each test changes one thing the key claims to watch.

TEST(HeldYardstickTest, RetakesWhenTheCharacterLevels) {
  std::unique_ptr<GameState> state = ArmedOnAField();
  HeldYardstick held;
  int before = held.For(*state).target.level();

  state->character.LevelUp();
  EXPECT_EQ(held.For(*state).target.level(), before + 1);
}

TEST(HeldYardstickTest, RetakesWhenTheWeaponChanges) {
  std::unique_ptr<GameState> state = ArmedOnAField(ATTACK_SPEED_SLOWER);
  HeldYardstick held;
  ASSERT_FALSE(held.For(*state).strands.empty());
  double before = held.For(*state).strands.front().per_second;

  // Use a different prototype, as a real swap would. The key lists worn item
  // names, so two items with the same name look like the same kit.
  state->character.PickUp(std::make_unique<EquipInstance>(
      Sword(ATTACK_SPEED_FASTEST_3, 100, "Quick Sword")));
  state->character.Equip(0);
  EXPECT_GT(held.For(*state).strands.front().per_second, before);
}

TEST(HeldYardstickTest, HoldsWhatItTookWhileTheKitStands) {
  std::unique_ptr<GameState> state = ArmedOnAField();
  HeldYardstick held;
  const Yardstick& first = held.For(*state);
  ASSERT_FALSE(first.strands.empty());
  const std::uintptr_t cached_strands =
      reinterpret_cast<std::uintptr_t>(first.strands.data());
  int level = first.target.level();
  std::size_t strands = first.strands.size();

  // Meso isn't part of the kit, so gaining it must return the cached yardstick
  // without rebuilding its strand vector.
  state->character.AddMeso(1'000'000);
  const Yardstick& again = held.For(*state);
  EXPECT_EQ(reinterpret_cast<std::uintptr_t>(again.strands.data()),
            cached_strands);
  EXPECT_EQ(again.target.level(), level);
  EXPECT_EQ(again.strands.size(), strands);
}

// A one-phase boss of one `body` that opens at `unlock`.
Boss OneBodyBoss(GameState& state, const std::string& body, int unlock) {
  Mob mob = SnailMob();
  mob.set_name(body);
  mob.set_boss(true);
  mob.set_max_hp(1'000'000'000);
  state.MutateMobs([&](auto& mobs) { mobs[body] = mob; });
  Boss boss;
  boss.set_name(body);
  BossDifficulty* normal = boss.add_difficulties();
  normal->set_name("Normal");
  normal->set_unlock_level(unlock);
  normal->set_time_limit_seconds(1800);
  BossPhase* phase = normal->add_phases();
  Spawn* spawn = phase->add_spawns();
  spawn->set_mob(body);
  spawn->add_spots()->set_x(2);
  ArenaSpot* stand = phase->add_player_spots();
  stand->set_x(2);
  stand->set_y(1);
  return boss;
}

// --goals ranks against the fight the player is on, which may not be the one
// AimedFight would pick.
TEST(HeldYardstickTest, AnAimedFightIsJudgedInsteadOfTheDefault) {
  std::unique_ptr<GameState> state = ArmedOnAField();
  Boss open = OneBodyBoss(*state, "Open Body", 1);
  Boss other = OneBodyBoss(*state, "Other Body", 1);
  state->MutateBosses([&](auto& bosses) {
    bosses["open"] = open;
    bosses["other"] = other;
  });
  HeldYardstick held;
  Fight fight;
  ASSERT_TRUE(held.Aimed(*state, &fight));
  const std::string defaulted = fight.first;
  const std::string aimed = defaulted == "open" ? "other" : "open";
  EXPECT_EQ(held.For(*state).target.name(),
            state->catalogs.bosses().at(defaulted).name());

  held.Aim({aimed, 0});
  ASSERT_TRUE(held.Aimed(*state, &fight));
  EXPECT_EQ(fight.first, aimed);
  EXPECT_EQ(held.For(*state).target.name(),
            state->catalogs.bosses().at(aimed).name())
      << "a held yardstick taken before the aim must be retaken";
}

TEST(YardstickForTest, UsesBossingGearForStrandRate) {
  std::unique_ptr<GameState> state = ArmedOnAField(ATTACK_SPEED_AVERAGE, 100);
  state->character.set_autoswap_presets(true);
  Boss open = OneBodyBoss(*state, "Open Body", 1);
  state->MutateBosses([&](auto& bosses) { bosses["open"] = open; });
  // Equip a much stronger weapon on the Bossing preset only.
  state->character.PickUp(std::make_unique<EquipInstance>(
      Sword(ATTACK_SPEED_AVERAGE, 500, "Boss Sword")));
  ASSERT_TRUE(state->character.Equip(state->character.inventory().size() - 1,
                                     StatPreset::kSecond));
  const Yardstick split = YardstickFor(*state);
  // Worn for everything, the same sword must price a swing the same way.
  ASSERT_TRUE(
      state->character.Unequip(EQUIP_SLOT_PRIMARY_WEAPON, StatPreset::kSecond));
  ASSERT_TRUE(state->character.Equip(state->character.inventory().size() - 1));
  const Yardstick shared = YardstickFor(*state);
  ASSERT_FALSE(split.strands.empty());
  ASSERT_FALSE(shared.strands.empty());
  // Read under the farming gear instead, the played damage of 500 ATT over the
  // closed form of 100 would be about five times this.
  EXPECT_NEAR(split.strands.front().per_second,
              shared.strands.front().per_second,
              shared.strands.front().per_second * 0.05);
}

}  // namespace
}  // namespace ms
