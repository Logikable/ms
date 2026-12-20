#include "analysis/econ_config.h"

#include <gtest/gtest.h>

#include <map>
#include <string>

#include "src/protos/boss.pb.h"
#include "src/protos/item.pb.h"

namespace ms {
namespace {

std::map<std::string, ItemPrototype> SampleItems() {
  std::map<std::string, ItemPrototype> items;
  items["kalos_residual_determination"].set_kind(ITEM_KIND_TOKEN);
  items["enduring_vengeance"].set_kind(ITEM_KIND_TOKEN);
  items["shard"].set_kind(ITEM_KIND_SOUL_SHARD);
  return items;
}

Boss SampleKalos() {
  Boss boss;
  boss.set_name("Kalos");
  for (const char* name : {"Easy", "Normal", "Chaos", "Extreme"}) {
    BossDifficulty* d = boss.add_difficulties();
    d->set_name(name);
    MobDrop* cur = d->add_drops();
    cur->set_item("kalos_residual_determination");
    cur->set_per_kill(0.05);
    MobDrop* shard = d->add_drops();
    shard->set_item("shard");
    shard->set_per_kill(1.0);
    MobDrop* eq = d->add_drops();
    eq->set_equip("pitched_item");
    eq->set_per_kill(0.03);
  }
  return boss;
}

TEST(EconConfigTest, ParsesGrandisModes) {
  GrandisCurrencyMode mode = GrandisCurrencyMode::kFlat;
  int rolls = 0;
  EXPECT_TRUE(ParseGrandisCurrencyMode("", &mode, &rolls));
  EXPECT_EQ(mode, GrandisCurrencyMode::kDefault);
  EXPECT_TRUE(ParseGrandisCurrencyMode("by_difficulty", &mode, &rolls));
  EXPECT_EQ(mode, GrandisCurrencyMode::kByDifficulty);
  EXPECT_TRUE(ParseGrandisCurrencyMode("x2", &mode, &rolls));
  EXPECT_EQ(mode, GrandisCurrencyMode::kFlat);
  EXPECT_EQ(rolls, 2);
  EXPECT_TRUE(ParseGrandisCurrencyMode("x20", &mode, &rolls));
  EXPECT_EQ(rolls, 20);
  EXPECT_FALSE(ParseGrandisCurrencyMode("x0", &mode, &rolls));
  EXPECT_FALSE(ParseGrandisCurrencyMode("bogus", &mode, &rolls));
}

TEST(EconConfigTest, AppliesByDifficultyAndRateWithoutTouchingShards) {
  std::map<std::string, Boss> bosses = {{"kalos", SampleKalos()}};
  EconConfig cfg;
  cfg.grandis_mode = GrandisCurrencyMode::kByDifficulty;
  cfg.boss_drop_mult = 5.0;
  ApplyBossEconomy(cfg, SampleItems(), bosses);
  const Boss& kalos = bosses.at("kalos");
  for (int d = 0; d < 4; ++d) {
    EXPECT_EQ(kalos.difficulties(d).drops(0).rolls(), d + 1);
    EXPECT_DOUBLE_EQ(kalos.difficulties(d).drops(0).per_kill(), 0.25);
    EXPECT_DOUBLE_EQ(kalos.difficulties(d).drops(1).per_kill(), 1.0);
    EXPECT_DOUBLE_EQ(kalos.difficulties(d).drops(2).per_kill(), 0.15);
  }
}

TEST(EconConfigTest, AppliesFlatRollsAndExtraScaled) {
  std::map<std::string, Boss> bosses = {{"kalos", SampleKalos()}};
  EconConfig cfg;
  cfg.grandis_mode = GrandisCurrencyMode::kFlat;
  cfg.grandis_flat_rolls = 20;
  ApplyBossEconomy(cfg, SampleItems(), bosses);
  for (int d = 0; d < 4; ++d) {
    EXPECT_EQ(bosses.at("kalos").difficulties(d).drops(0).rolls(), 20);
  }
  EXPECT_EQ(ExtraScaled(100, 1.0), 0);
  EXPECT_EQ(ExtraScaled(100, 2.0), 100);
  EXPECT_EQ(ExtraScaled(100, 5.0), 400);
  EXPECT_EQ(ExtraScaled(0, 10.0), 0);
}

TEST(EconConfigTest, AppliesBellonaRollsWithoutChangingOtherBosses) {
  Boss bellona;
  bellona.set_name("Bellona");
  for (const char* name : {"Easy", "Normal", "Hard"}) {
    BossDifficulty* d = bellona.add_difficulties();
    d->set_name(name);
    MobDrop* cur = d->add_drops();
    cur->set_item("enduring_vengeance");
    cur->set_per_kill(0.05);
  }
  std::map<std::string, Boss> bosses = {{"kalos", SampleKalos()},
                                        {"bellona", bellona}};
  EconConfig cfg;
  cfg.bellona_currency_rolls = 4;
  ApplyBossEconomy(cfg, SampleItems(), bosses);
  for (int d = 0; d < 4; ++d) {
    EXPECT_EQ(bosses.at("kalos").difficulties(d).drops(0).rolls(), 0);
  }
  for (int d = 0; d < 3; ++d) {
    EXPECT_EQ(bosses.at("bellona").difficulties(d).drops(0).rolls(), 4);
  }

  cfg.grandis_mode = GrandisCurrencyMode::kByDifficulty;
  cfg.bellona_currency_rolls = 2;
  ApplyBossEconomy(cfg, SampleItems(), bosses);
  for (int d = 0; d < 4; ++d) {
    EXPECT_EQ(bosses.at("kalos").difficulties(d).drops(0).rolls(), d + 1);
  }
  for (int d = 0; d < 3; ++d) {
    EXPECT_EQ(bosses.at("bellona").difficulties(d).drops(0).rolls(), 2);
  }
}

}  // namespace
}  // namespace ms
