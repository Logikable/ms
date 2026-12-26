#include "src/skill_catalog.h"

#include <gtest/gtest.h>

#include <map>
#include <string>
#include <vector>

#include "src/character/skill_placement.h"
#include "src/protos/character.pb.h"
#include "src/protos/skill.pb.h"

namespace ms {
namespace {

TEST(SkillCatalogTest, EmptyCatalogIsSafe) {
  SkillCatalog empty;
  EXPECT_TRUE(empty.all().empty());
  EXPECT_TRUE(empty.boost_heirs().empty());
  EXPECT_EQ(empty.FindByName("anything"), nullptr);
  EXPECT_TRUE(empty.for_job(JOB_HERO).empty());
  EXPECT_TRUE(empty.for_job(JOB_BEGINNER).empty());
  EXPECT_TRUE(empty.for_job(JOB_UNSPECIFIED).empty());
  EXPECT_TRUE(empty.for_job(static_cast<Job>(-1)).empty());
  EXPECT_TRUE(empty.replaces_skills().empty());
  EXPECT_TRUE(empty.bonus_level_skills().empty());
  EXPECT_TRUE(empty.ally_bonus_level_skills().empty());
  EXPECT_TRUE(empty.arcane_force_skills().empty());
}

TEST(SkillCatalogTest, BucketsPreserveKeyOrderAndCoverSpecialSkills) {
  std::map<std::string, Skill> skills;

  // Key order deliberately interleaves global/common/job/link/equip/line skills.
  {
    Skill& s = skills["01_beginner_account"];
    s.set_name("Blessing of the Fairy");
    PlaceIn(s, JOB_ADVANCEMENT_BEGINNER);
    s.set_account_levels_per_level(10);
  }
  {
    Skill& s = skills["02_hero_mastery"];
    s.set_name("Sword Mastery");
    PlaceIn(s, JOB_ADVANCEMENT_FIGHTER);
    s.mutable_base()->set_mastery(0.5);
  }
  {
    Skill& s = skills["03_common_v_buff"];
    s.set_name("Decent Combat Orders");
    s.set_v_node(V_NODE_KIND_COMMON);
    PlaceIn(s, JOB_ADVANCEMENT_COMMON);
    s.mutable_base()->set_skill_level_bonus(1.0);
    s.mutable_buff()->set_duration_seconds(180.0);
  }
  {
    Skill& s = skills["04_link"];
    s.set_name("Invincible Belief");
    s.set_link_line(JOB_FIGHTER);
  }
  {
    Skill& s = skills["05_equip_granted"];
    s.set_name("Ring of Restraint");
    s.set_granted_by_equip(true);
    s.mutable_buff()->set_duration_seconds(15.0);
  }
  {
    Skill& s = skills["06_line_held"];
    s.set_name("Explorer Override");
    s.set_line_held(true);
    s.add_required_equip_type(EQUIP_TYPE_BOW);
    LineOverride* ov = s.add_line_overrides();
    ov->set_line(JOB_FIGHTER);
    ov->mutable_skill()->mutable_base()->set_attack(30);
    ov->mutable_skill()->add_required_equip_type(EQUIP_TYPE_TWO_HANDED_SWORD);
  }
  {
    Skill& s = skills["07_bow_only"];
    s.set_name("Hurricane");
    PlaceIn(s, JOB_ADVANCEMENT_BOW_MASTER);
    s.mutable_base()->set_arcane_force(30);
    s.set_supersedes_skill_name("Arrow Stream");
    s.set_inherits_boosts(true);
    s.add_boost()->set_skill_name("Hurricane");
  }
  {
    Skill& s = skills["08_replaces_toggle"];
    s.set_name("Vengeance Form");
    PlaceIn(s, JOB_ADVANCEMENT_BISHOP);
    s.set_replaces_skill_name("Angel Ray");
    s.set_toggle_skill_name("Vengeance of Angel");
    s.mutable_ally_base()->set_skill_level_bonus(2.0);
  }
  {
    Skill& s = skills["09_dup_name_a"];
    s.set_name("Shared Name");
    PlaceIn(s, JOB_ADVANCEMENT_HERO);
  }
  {
    Skill& s = skills["10_dup_name_b"];
    s.set_name("Shared Name");
    PlaceIn(s, JOB_ADVANCEMENT_PALADIN);
  }

  const SkillCatalog catalog = SkillCatalog::Build(std::move(skills));

  // FindByName keeps the first match in catalog key order.
  const Skill* found = catalog.FindByName("Shared Name");
  ASSERT_NE(found, nullptr);
  EXPECT_EQ(found, &catalog.all().at("09_dup_name_a"));
  EXPECT_EQ(catalog.FindByName("Missing"), nullptr);

  // BoostHeirs captures inherits_boosts + supersedes_skill_name.
  ASSERT_EQ(catalog.boost_heirs().count("Arrow Stream"), 1u);
  EXPECT_EQ(catalog.boost_heirs().at("Arrow Stream"),
            std::vector<std::string>({"Hurricane"}));

  // Hero sees beginner, Fighter mastery, common V, link, equip, line-held
  // (Fighter line), and Hero's own dup_name_a — in exact catalog key order,
  // excluding Bow Master / Bishop / Paladin skills.
  std::vector<std::string> hero_names;
  const SkillCatalog::JobSkill* hero_override = nullptr;
  for (const SkillCatalog::JobSkill& entry : catalog.for_job(JOB_HERO)) {
    hero_names.push_back(entry.raw->name());
    if (entry.raw->name() == "Explorer Override") {
      hero_override = &entry;
    }
  }
  EXPECT_EQ(hero_names,
            std::vector<std::string>({"Blessing of the Fairy", "Sword Mastery",
                                      "Decent Combat Orders",
                                      "Invincible Belief", "Ring of Restraint",
                                      "Explorer Override", "Shared Name"}));
  ASSERT_NE(hero_override, nullptr);
  EXPECT_NE(hero_override->for_job, hero_override->raw);
  // Raw preserves line_overrides for LineSkillLevel; for_job replaces repeated
  // fields and clears line_overrides.
  EXPECT_EQ(hero_override->raw->line_overrides_size(), 1);
  EXPECT_EQ(hero_override->for_job->line_overrides_size(), 0);
  EXPECT_EQ(hero_override->for_job->base().attack(), 30);
  ASSERT_EQ(hero_override->for_job->required_equip_type_size(), 1);
  EXPECT_EQ(hero_override->for_job->required_equip_type(0),
            EQUIP_TYPE_TWO_HANDED_SWORD);

  // Beginner and UNSPECIFIED still get beginner/common/link/equip skills.
  std::vector<std::string> beginner_names;
  for (const SkillCatalog::JobSkill& entry : catalog.for_job(JOB_BEGINNER)) {
    beginner_names.push_back(entry.raw->name());
  }
  EXPECT_EQ(beginner_names,
            std::vector<std::string>({"Blessing of the Fairy",
                                      "Decent Combat Orders",
                                      "Invincible Belief",
                                      "Ring of Restraint"}));
  EXPECT_EQ(catalog.for_job(JOB_UNSPECIFIED).size(), beginner_names.size());

  // Specialized buckets.
  ASSERT_EQ(catalog.account_for_job(JOB_HERO).size(), 1u);
  EXPECT_EQ(catalog.account_for_job(JOB_HERO)[0].raw->name(),
            "Blessing of the Fairy");
  ASSERT_EQ(catalog.mastery_for_job(JOB_HERO).size(), 1u);
  EXPECT_EQ(catalog.mastery_for_job(JOB_HERO)[0]->name(), "Sword Mastery");
  EXPECT_TRUE(catalog.mastery_for_job(JOB_BOW_MASTER).empty());

  ASSERT_EQ(catalog.supersedes_for_job(JOB_BOW_MASTER).size(), 1u);
  EXPECT_EQ(catalog.supersedes_for_job(JOB_BOW_MASTER)[0]->name(), "Hurricane");
  EXPECT_TRUE(catalog.supersedes_for_job(JOB_HERO).empty());

  ASSERT_EQ(catalog.replaces_skills().size(), 1u);
  EXPECT_EQ(catalog.replaces_skills()[0]->name(), "Vengeance Form");

  ASSERT_EQ(catalog.boost_for_job(JOB_BOW_MASTER).size(), 1u);
  EXPECT_EQ(catalog.boost_for_job(JOB_BOW_MASTER)[0]->name(), "Hurricane");
  EXPECT_TRUE(catalog.boost_for_job(JOB_HERO).empty());

  ASSERT_EQ(catalog.buffs_for_job(JOB_HERO).size(), 2u);
  EXPECT_EQ(catalog.buffs_for_job(JOB_HERO)[0]->name(), "Decent Combat Orders");
  EXPECT_EQ(catalog.buffs_for_job(JOB_HERO)[1]->name(), "Ring of Restraint");

  ASSERT_EQ(catalog.ally_grants_for_job(JOB_BISHOP).size(), 1u);
  EXPECT_EQ(catalog.ally_grants_for_job(JOB_BISHOP)[0]->name(),
            "Vengeance Form");
  EXPECT_TRUE(catalog.ally_grants_for_job(JOB_HERO).empty());

  ASSERT_EQ(catalog.bonus_level_skills().size(), 1u);
  EXPECT_EQ(catalog.bonus_level_skills()[0]->name(), "Decent Combat Orders");
  ASSERT_EQ(catalog.ally_bonus_level_skills().size(), 1u);
  EXPECT_EQ(catalog.ally_bonus_level_skills()[0]->name(), "Vengeance Form");
  ASSERT_EQ(catalog.arcane_force_skills().size(), 1u);
  EXPECT_EQ(catalog.arcane_force_skills()[0]->name(), "Hurricane");

  // Copies share the exact same backing Skill pointers.
  const SkillCatalog copy = catalog;
  EXPECT_EQ(copy.FindByName("Shared Name"), catalog.FindByName("Shared Name"));
}

}  // namespace
}  // namespace ms
