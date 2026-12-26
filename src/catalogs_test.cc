#include "src/catalogs.h"

#include <gtest/gtest.h>

#include <map>
#include <string>

#include "src/character/skill_placement.h"
#include "src/protos/boss.pb.h"
#include "src/protos/character.pb.h"
#include "src/protos/equip.pb.h"
#include "src/protos/item.pb.h"
#include "src/protos/skill.pb.h"

namespace ms {
namespace {

TEST(CatalogsTest, DefaultCatalogsAreEmpty) {
  Catalogs empty;
  EXPECT_TRUE(empty.equips().empty());
  EXPECT_TRUE(empty.scrolls().empty());
  EXPECT_TRUE(empty.items().empty());
  EXPECT_TRUE(empty.mobs().empty());
  EXPECT_TRUE(empty.maps().empty());
  EXPECT_TRUE(empty.skills().empty());
  EXPECT_TRUE(empty.equip_sets().empty());
  EXPECT_TRUE(empty.bosses().empty());
  EXPECT_TRUE(empty.bis_tables().empty());
  EXPECT_TRUE(empty.equips_by_name().empty());
  EXPECT_TRUE(empty.items_by_name().empty());
}

TEST(CatalogsTest, FinalizeRunsFillsAndSharesPerMapBacking) {
  RawCatalogs raw;

  EquipPrototype bow;
  bow.set_name("Test Bow");
  bow.set_equip_slot(EQUIP_SLOT_PRIMARY_WEAPON);
  bow.set_equip_type(EQUIP_TYPE_BOW);
  bow.set_required_level(150);
  bow.mutable_base_stats()->set_attack(180);
  raw.equips["test_bow"] = bow;

  EquipPrototype sword;
  sword.set_name("Test Sword");
  sword.set_equip_slot(EQUIP_SLOT_PRIMARY_WEAPON);
  sword.set_equip_type(EQUIP_TYPE_TWO_HANDED_SWORD);
  sword.set_required_level(150);
  sword.mutable_base_stats()->set_attack(200);
  TokenPrice* tp = sword.add_token_prices();
  tp->set_token_item("boss_coin");
  tp->set_count(5);
  raw.equips["test_sword"] = sword;

  ItemPrototype coin;
  coin.set_name("Boss Coin");
  coin.set_kind(ITEM_KIND_TOKEN);
  raw.items["boss_coin"] = coin;

  ItemPrototype shard;
  shard.set_name("Zakum Shard");
  shard.set_kind(ITEM_KIND_SOUL_SHARD);
  raw.items["zakum_shard"] = shard;

  Boss boss;
  boss.set_name("Zakum");
  BossDifficulty* diff = boss.add_difficulties();
  diff->set_name("Normal");
  diff->set_unlock_level(110);
  diff->add_drops()->set_item("zakum_shard");
  raw.bosses["zakum"] = boss;

  Skill passive;
  passive.set_name("Sword Mastery");
  PlaceIn(passive, JOB_ADVANCEMENT_FIGHTER);
  raw.skills["sword_mastery"] = passive;

  const Catalogs c = Catalogs::Finalize(std::move(raw));

  // Finalize ran FillBowAttack, FillTokenShelves, FillShardLevels, and indices.
  EXPECT_EQ(c.equips().at("test_sword").bow_attack(), 180);
  EXPECT_EQ(c.items().at("boss_coin").currency_level(), 150);
  EXPECT_EQ(c.items().at("zakum_shard").currency_level(), 110);
  ASSERT_EQ(c.equips_by_name().count("Test Sword"), 1u);
  EXPECT_EQ(c.equips_by_name().at("Test Sword"), &c.equips().at("test_sword"));
  ASSERT_EQ(c.items_by_name().count("Boss Coin"), 1u);
  EXPECT_EQ(c.items_by_name().at("Boss Coin"), &c.items().at("boss_coin"));
  EXPECT_EQ(c.skill_catalog().FindByName("Sword Mastery"),
            &c.skills().at("sword_mastery"));

  // WithoutBosses empties bosses while sharing every other backing map.
  const Catalogs no_bosses = c.WithoutBosses();
  EXPECT_TRUE(no_bosses.bosses().empty());
  EXPECT_EQ(&no_bosses.equips(), &c.equips());
  EXPECT_EQ(&no_bosses.items(), &c.items());
  EXPECT_EQ(&no_bosses.skills(), &c.skills());
  EXPECT_EQ(no_bosses.items().at("zakum_shard").currency_level(), 110);

  // Per-map copy-on-write never reallocates equips or items.
  std::map<std::string, Skill> next_skills = c.skills();
  next_skills.erase("sword_mastery");
  const Catalogs updated = c.WithSkills(std::move(next_skills));
  EXPECT_EQ(&updated.equips(), &c.equips());
  EXPECT_EQ(&updated.items(), &c.items());
  EXPECT_EQ(&updated.equips_by_name(), &c.equips_by_name());
  EXPECT_EQ(&updated.items_by_name(), &c.items_by_name());
  EXPECT_EQ(updated.skill_catalog().FindByName("Sword Mastery"), nullptr);
  EXPECT_NE(c.skill_catalog().FindByName("Sword Mastery"), nullptr);
}

}  // namespace
}  // namespace ms
