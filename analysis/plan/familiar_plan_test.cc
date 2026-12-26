#include "analysis/plan/familiar_plan.h"

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

#include "analysis/yardstick.h"
#include "gtest/gtest.h"
#include "src/character/account/familiar.h"
#include "src/character/character_stats.h"
#include "src/character/skill_placement.h"
#include "src/character/stat_preset.h"
#include "src/game_state.h"
#include "src/item/equip_instance.h"
#include "src/protos/character.pb.h"
#include "src/protos/familiar.pb.h"
#include "src/protos/skill.pb.h"
#include "src/testing/prototypes.h"

namespace ms {
namespace {

// Damage that only boss damage and ignored defence move, enough to rank lines.
double BossPower(GameState& state) {
  DerivedStats derived =
      DerivedStatsFor(state.character, state.catalogs.skill_catalog(), {}, {},
                      Activity::kBossing);
  return 1.0 + derived.boss_pct + derived.ied;
}

// Puts the character at `level`, where Familiars may or may not be open.
void SetLevel(GameState& state, int level) {
  Character proto = state.character.ToProto();
  proto.set_level(level);
  state.character.RestoreFrom(proto, state.catalogs.equips_by_name(),
                              state.catalogs.items_by_name());
}

// With two equal outcomes, r solves 0.5 * 3 + 0.5 * r - price = r.
TEST(FamiliarReserveTest, APriceLowersTheBar) {
  EXPECT_DOUBLE_EQ(FamiliarReserve({1.0, 3.0}, {0.5, 0.5}, 0.0), 3.0);
  EXPECT_NEAR(FamiliarReserve({1.0, 3.0}, {0.5, 0.5}, 0.5), 2.0, 1e-9);
  EXPECT_NEAR(FamiliarReserve({1.0, 3.0}, {0.5, 0.5}, 5.0), 1.0, 1e-9)
      << "too dear to roll at all";
}

TEST(SpendFamiliarsTest, NothingBeforeFamiliarsOpen) {
  GameState state({}, {}, {}, {}, {});
  SetLevel(state, kFamiliarsLevel - 1);
  FamiliarBook book;
  book.set_exp(1'000'000);
  state.character.set_familiars(book);
  EXPECT_EQ(SpendFamiliars(state, BossPower, {}).levels, 0);
  EXPECT_EQ(state.character.familiars().exp(), 1'000'000);
}

// With no Familiar Bond in the catalog, every step goes to the three mains,
// which end Legendary and summoned in every preset.
TEST(SpendFamiliarsTest, TheMainsClimbToLegendary) {
  GameState state({}, {}, {}, {}, {});
  SetLevel(state, kFamiliarsLevel);
  state.character.AddFamiliarExp(3 * (1'000 + 9'000 + 50'000 + 200'000));
  FamiliarSpend spend = SpendFamiliars(state, BossPower, {});
  EXPECT_EQ(spend.levels, 12);
  EXPECT_EQ(state.character.familiars().exp(), 0);
  for (int i = 0; i < kMaxSummonedFamiliars; ++i) {
    EXPECT_EQ(
        FamiliarLevel(state.character.familiars(), FamiliarRoster()[i].name),
        kFamiliarMaxLevel);
  }
  EXPECT_EQ(state.character.summoned_familiars(StatPreset::kSecond).size(),
            kMaxSummonedFamiliars);
}

// A Familiar Bond whose fourth and fifth levels add nothing the damage reads
// and whose sixth adds ignored defence.
Skill LateBond() {
  Skill bond;
  bond.set_name("Familiar Bond");
  bond.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(bond, JOB_ADVANCEMENT_BEGINNER);
  bond.set_familiar_levels(true);
  bond.set_max_level(6);
  SkillStep* worthless = bond.add_step();
  worthless->set_from_level(4);
  worthless->mutable_base()->set_crit_rate(0.03);
  SkillStep* ied = bond.add_step();
  ied->set_from_level(6);
  ied->mutable_base()->set_ied_pct(0.15);
  return bond;
}

// Levels that are worth nothing alone are still bought on the way to one
// that is.
TEST(SpendFamiliarsTest, BondClimbsPastAWorthlessLevel) {
  GameState state({}, {}, {}, {}, {}, {{"familiar_bond", LateBond()}});
  SetLevel(state, kFamiliarsLevel);
  const int64_t legendary = 1'000 + 9'000 + 50'000 + 200'000;
  state.character.AddFamiliarExp(static_cast<int64_t>(FamiliarRoster().size()) *
                                 legendary);
  SpendFamiliars(state, BossPower, {});
  EXPECT_EQ(
      FamiliarSkillLevel(TotalFamiliarLevels(state.character.familiars())), 6);
}

// Cubes stop on lines worth the reservation value and are paid in meso.
TEST(SpendFamiliarsTest, CubesFollowTheStoppingRule) {
  // Seeded: the cubes roll, and an unseeded stream fails now and then.
  GameState state({}, {}, {}, {}, {}, {}, GameMode::kPlay, {}, /*seed=*/1);
  SetLevel(state, kFamiliarsLevel);
  state.character.AddFamiliarExp(3 * (1'000 + 9'000 + 50'000 + 200'000));
  state.character.AddMeso(100 * kFamiliarCubeMeso);
  FamiliarPrices prices;
  prices.power_per_meso = 0.02 / kFamiliarCubeMeso;
  FamiliarSpend spend = SpendFamiliars(state, BossPower, prices);
  EXPECT_GT(spend.cubes, 0);
  EXPECT_LT(spend.cubes, 100) << "the rule stopped before the meso ran out";
  EXPECT_EQ(spend.meso, spend.cubes * kFamiliarCubeMeso);
  const DerivedStats boss =
      DerivedStatsFor(state.character, state.catalogs.skill_catalog(), {}, {},
                      Activity::kBossing);
  EXPECT_GT(boss.boss_pct + boss.ied, 1.0);
}

// The Drop preset's own familiar climbs to Legendary and is cubed until the
// boss drop roll reads the line, while the boss preset keeps its three mains.
TEST(SpendFamiliarsTest, TheDropPresetGetsADropFamiliar) {
  GameState state({}, {}, {}, {}, {}, {}, GameMode::kPlay, {}, /*seed=*/1);
  SetLevel(state, kFamiliarsLevel);
  state.character.AddFamiliarExp(4 * (1'000 + 9'000 + 50'000 + 200'000));
  state.character.AddMeso(2'000 * kFamiliarCubeMeso);
  FamiliarPrices prices;
  prices.power_per_meso = 1e-12;
  prices.drop_line_power = 1.0;  // far above any line BossPower reads
  SpendFamiliars(state, BossPower, prices);
  const std::string drop = FamiliarRoster()[kMaxSummonedFamiliars].name;
  EXPECT_EQ(FamiliarLevel(state.character.familiars(), drop),
            kFamiliarMaxLevel);
  EXPECT_TRUE(state.character.familiars_boost_boss_drops());
  const auto& dropping = state.character.summoned_familiars(kDropPreset);
  EXPECT_NE(std::find(dropping.begin(), dropping.end(), drop), dropping.end());
  const auto& bossing = state.character.summoned_familiars(StatPreset::kSecond);
  EXPECT_EQ(std::find(bossing.begin(), bossing.end(), drop), bossing.end());
}

TEST(SpendFamiliarsTest,
     FamiliarGuardSkipsCubingAtZeroPriceAndProtectsGoodLines) {
  GameState state({}, {}, {}, {}, {}, {}, GameMode::kPlay, {}, /*seed=*/1);
  SetLevel(state, kFamiliarsLevel);
  FamiliarBook book;
  for (int i = 0; i < kMaxSummonedFamiliars; ++i) {
    Familiar* fam = book.add_familiars();
    fam->set_name(FamiliarRoster()[i].name);
    fam->set_level(kFamiliarMaxLevel);
    FamiliarLine* l1 = fam->add_lines();
    l1->set_type(FAMILIAR_LINE_TYPE_BOSS_DAMAGE_40);
    l1->set_rank(POTENTIAL_RANK_LEGENDARY);
    FamiliarLine* l2 = fam->add_lines();
    l2->set_type(FAMILIAR_LINE_TYPE_IGNORE_DEFENSE_30);
    l2->set_rank(POTENTIAL_RANK_UNIQUE);
  }
  state.character.set_familiars(book);
  state.character.AddMeso(20 * kFamiliarCubeMeso);

  // Zero power_per_meso must not burn cubes chasing an infinite-cost reserve.
  FamiliarPrices zero_price;
  zero_price.power_per_meso = 0.0;
  EXPECT_EQ(SpendFamiliars(state, BossPower, zero_price).cubes, 0);

  // With tiny power_per_meso, reserve demands double-prime (costing >> 20
  // cubes); the 1.5x purse-coverage guard refuses to wipe the held lines.
  FamiliarPrices low_price;
  low_price.power_per_meso = 1e-12;
  EXPECT_EQ(SpendFamiliars(state, BossPower, low_price).cubes, 0);
}

TEST(SpendFamiliarsTest, YardstickOverloadMatchesFullDerivedStats) {
  auto init = [](GameState& s) {
    s.current_map = "field";
    SetLevel(s, kFamiliarsLevel);
    s.character.PickUp(std::make_unique<EquipInstance>(PlainSword()));
    s.character.Equip(0);
    s.character.AddFamiliarExp(20 * 260'000);
    s.character.AddMeso(40 * kFamiliarCubeMeso);
  };
  GameState fast_state({}, {}, {}, {{"snail", SnailMob()}},
                       {{"field", SnailMap()}}, {{"bond", LateBond()}},
                       GameMode::kPlay, {}, /*seed=*/42);
  GameState slow_state({}, {}, {}, {{"snail", SnailMob()}},
                       {{"field", SnailMap()}}, {{"bond", LateBond()}},
                       GameMode::kPlay, {}, /*seed=*/42);
  init(fast_state);
  init(slow_state);
  HeldYardstick fast_yard, slow_yard;
  slow_yard.For(slow_state);
  FamiliarPrices prices{1e-4 / kFamiliarCubeMeso, 0.05, 0};
  const FamiliarSpend fast = SpendFamiliars(fast_state, fast_yard, prices);
  const FamiliarSpend slow = SpendFamiliars(
      slow_state,
      [&slow_yard](GameState& s) {
        const DerivedStats d =
            DerivedStatsFor(s.character, s.catalogs.skill_catalog(), {}, {},
                            Activity::kBossing);
        return WorthOf(s, slow_yard.For(s), TotalEquipStats(s.character, d),
                       PassiveOffenseFor(d));
      },
      prices);
  EXPECT_GT(fast.levels, 0);
  EXPECT_GT(fast.cubes, 0);
  EXPECT_EQ(fast.levels, slow.levels);
  EXPECT_EQ(fast.cubes, slow.cubes);
  EXPECT_EQ(fast.meso, slow.meso);
  EXPECT_EQ(fast_state.character.familiars().SerializeAsString(),
            slow_state.character.familiars().SerializeAsString());
}

}  // namespace
}  // namespace ms
