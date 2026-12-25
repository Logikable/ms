#include "src/frontend/widgets/text/skill_book.h"

#include <gtest/gtest.h>

#include <map>
#include <string>
#include <vector>

#include "src/character/skill_placement.h"
#include "src/protos/character.pb.h"
#include "src/protos/skill.pb.h"

namespace ms {
namespace {

TEST(TagForTest, EveryKindGetsAFourColumnTag) {
  Skill skill;
  skill.set_kind(SKILL_KIND_ATTACK);
  EXPECT_EQ(std::string(TagFor(skill).text), "A:  ");
  skill.set_kind(SKILL_KIND_ACTIVE);
  EXPECT_EQ(std::string(TagFor(skill).text), "A:  ");
  skill.set_kind(SKILL_KIND_AUTO_ATTACK);
  EXPECT_EQ(std::string(TagFor(skill).text), "AA: ");
  skill.set_kind(SKILL_KIND_PASSIVE);
  EXPECT_EQ(std::string(TagFor(skill).text), "P:  ");
  // A skill with no kind gets blanks rather than a wrong tag.
  skill.set_kind(SKILL_KIND_UNSPECIFIED);
  EXPECT_EQ(std::string(TagFor(skill).text), "    ");
}

Skill PageSkill(const std::string& name, int order) {
  Skill skill;
  skill.set_name(name);
  PlaceIn(skill, JOB_ADVANCEMENT_CLERIC, order);
  skill.set_max_level(10);
  return skill;
}

std::vector<std::string> NamesOf(const std::vector<const Skill*>& page) {
  std::vector<std::string> names;
  for (const Skill* skill : page) {
    names.push_back(skill->name());
  }
  return names;
}

// A Vengeance form takes the row of the skill it replaces, but only while its
// toggle is on. With the toggle off it isn't on the page.
TEST(SkillBooksTest, TheSwitchDecidesWhichFormIsListed) {
  Skill form = PageSkill("Angelic Wrath", 2);
  form.set_replaces_skill_name("Heal");
  form.set_toggle_skill_name("Righteously Indignant");
  std::map<std::string, Skill> catalog = {
      {"bless", PageSkill("Bless", 1)},
      {"heal", PageSkill("Heal", 2)},
      {"holy_arrow", PageSkill("Holy Arrow", 3)},
      {"angelic_wrath", form}};

  SkillBooks books(catalog);
  EXPECT_EQ(NamesOf(books.Page(JOB_ADVANCEMENT_CLERIC)),
            (std::vector<std::string>{"Bless", "Heal", "Holy Arrow"}));
  google::protobuf::RepeatedPtrField<std::string> toggles;
  toggles.Add("Righteously Indignant");
  EXPECT_EQ(NamesOf(books.PageWithForms(JOB_ADVANCEMENT_CLERIC, /*hyper=*/false,
                                        toggles)),
            (std::vector<std::string>{"Bless", "Angelic Wrath", "Holy Arrow"}));
}

Skill Node(const std::string& name, VNodeKind kind, JobAdvancement book,
           int order) {
  Skill skill;
  skill.set_name(name);
  skill.set_v_node(kind);
  PlaceIn(skill, book, order);
  return skill;
}

// The matrix page runs from the rarest nodes to the most common: the job's
// actives, their boosts, the line's nodes, then the commons. Each block keeps
// its own skill_order, since the blocks come from different books.
TEST(SkillBooksTest, TheJobsOwnLeadAndTheCommonsSitAtTheFoot) {
  std::map<std::string, Skill> catalog = {
      {"lift",
       Node("Rope Lift", V_NODE_KIND_COMMON, JOB_ADVANCEMENT_COMMON, 9)},
      {"erda",
       Node("Erda Fountain", V_NODE_KIND_COMMON, JOB_ADVANCEMENT_COMMON, 1)},
      {"skin", Node("Impenetrable Skin", V_NODE_KIND_ARCHETYPE,
                    JOB_ADVANCEMENT_DARK_KNIGHT_V, 8)},
      {"boost_b",
       Node("Boost B", V_NODE_KIND_BOOST, JOB_ADVANCEMENT_DARK_KNIGHT_V, 6)},
      {"radiant",
       Node("Radiant Evil", V_NODE_KIND_JOB, JOB_ADVANCEMENT_DARK_KNIGHT_V, 2)},
      {"aura", Node("Weapon Aura", V_NODE_KIND_ARCHETYPE,
                    JOB_ADVANCEMENT_DARK_KNIGHT_V, 7)},
      {"boost_a",
       Node("Boost A", V_NODE_KIND_BOOST, JOB_ADVANCEMENT_DARK_KNIGHT_V, 5)},
      {"dark", Node("Dark Synthesis", V_NODE_KIND_JOB,
                    JOB_ADVANCEMENT_DARK_KNIGHT_V, 1)},
  };
  EXPECT_EQ(
      NamesOf(SkillBooks(catalog).VNodes(JOB_ADVANCEMENT_DARK_KNIGHT_V)),
      (std::vector<std::string>{"Dark Synthesis", "Radiant Evil", "Boost A",
                                "Boost B", "Weapon Aura", "Impenetrable Skin",
                                "Erda Fountain", "Rope Lift"}));
}

// The page draws a rule between blocks, so the four read as separate lists.
TEST(SkillBooksTest, TheSectionsOfThePageAreReported) {
  std::map<std::string, Skill> catalog = {
      {"erda",
       Node("Erda Fountain", V_NODE_KIND_COMMON, JOB_ADVANCEMENT_COMMON, 1)},
      {"lift",
       Node("Rope Lift", V_NODE_KIND_COMMON, JOB_ADVANCEMENT_COMMON, 2)},
      {"skin", Node("Impenetrable Skin", V_NODE_KIND_ARCHETYPE,
                    JOB_ADVANCEMENT_DARK_KNIGHT_V, 8)},
      {"boost_a",
       Node("Boost A", V_NODE_KIND_BOOST, JOB_ADVANCEMENT_DARK_KNIGHT_V, 5)},
      {"boost_b",
       Node("Boost B", V_NODE_KIND_BOOST, JOB_ADVANCEMENT_DARK_KNIGHT_V, 6)},
      {"dark", Node("Dark Synthesis", V_NODE_KIND_JOB,
                    JOB_ADVANCEMENT_DARK_KNIGHT_V, 1)},
  };
  std::vector<const Skill*> nodes =
      SkillBooks(catalog).VNodes(JOB_ADVANCEMENT_DARK_KNIGHT_V);
  EXPECT_EQ(VNodeSectionBreaks(nodes), (std::vector<int>{1, 3, 4}));

  // A page missing a block gets no rule for it. A job with no nodes of its own
  // starts with the common nodes and needs no rules at all.
  std::map<std::string, Skill> commons_only = {
      {"erda",
       Node("Erda Fountain", V_NODE_KIND_COMMON, JOB_ADVANCEMENT_COMMON, 1)},
      {"lift",
       Node("Rope Lift", V_NODE_KIND_COMMON, JOB_ADVANCEMENT_COMMON, 2)},
  };
  EXPECT_TRUE(VNodeSectionBreaks(
                  SkillBooks(commons_only).VNodes(JOB_ADVANCEMENT_BISHOP_V))
                  .empty());
}

// Only 5th jobs of an archetype node's line list it, so a magician's matrix
// never has Weapon Aura.
TEST(SkillBooksTest, AnotherLinesArchetypeNodeIsNotOnThePage) {
  std::map<std::string, Skill> catalog = {
      {"erda",
       Node("Erda Fountain", V_NODE_KIND_COMMON, JOB_ADVANCEMENT_COMMON, 1)},
      {"aura", Node("Weapon Aura", V_NODE_KIND_ARCHETYPE,
                    JOB_ADVANCEMENT_DARK_KNIGHT_V, 7)},
  };
  EXPECT_EQ(NamesOf(SkillBooks(catalog).VNodes(JOB_ADVANCEMENT_BISHOP_V)),
            (std::vector<std::string>{"Erda Fountain"}));
  EXPECT_EQ(NamesOf(SkillBooks(catalog).VNodes(JOB_ADVANCEMENT_DARK_KNIGHT_V)),
            (std::vector<std::string>{"Weapon Aura", "Erda Fountain"}));
}

// A job with no nodes of its own written yet still has a matrix of common
// nodes.
TEST(SkillBooksTest, AJobWithNoNodesOfItsOwnStillHoldsTheCommons) {
  std::map<std::string, Skill> catalog = {
      {"erda",
       Node("Erda Fountain", V_NODE_KIND_COMMON, JOB_ADVANCEMENT_COMMON, 1)},
      {"slash", PageSkill("Slash Blast", 1)},
  };
  EXPECT_EQ(NamesOf(SkillBooks(catalog).VNodes(JOB_ADVANCEMENT_HERO_V)),
            (std::vector<std::string>{"Erda Fountain"}));
}

// A node a boss unlocks joins the common block once that boss is beaten, in
// its own place in the order.
TEST(SkillBooksTest, ABossLockedNodeWaitsForTheBoss) {
  Skill spider = Node("True Arachnid Reflection", V_NODE_KIND_COMMON,
                      JOB_ADVANCEMENT_COMMON, 2);
  spider.set_unlock_boss("will");
  std::map<std::string, Skill> catalog = {
      {"erda",
       Node("Erda Fountain", V_NODE_KIND_COMMON, JOB_ADVANCEMENT_COMMON, 1)},
      {"spider", spider},
      {"lift",
       Node("Rope Lift", V_NODE_KIND_COMMON, JOB_ADVANCEMENT_COMMON, 3)},
  };
  EXPECT_EQ(NamesOf(SkillBooks(catalog).VNodes(JOB_ADVANCEMENT_HERO_V)),
            (std::vector<std::string>{"Erda Fountain", "Rope Lift"}));
  google::protobuf::RepeatedPtrField<std::string> defeated;
  defeated.Add("will");
  EXPECT_EQ(
      NamesOf(SkillBooks(catalog).VNodes(JOB_ADVANCEMENT_HERO_V, defeated)),
      (std::vector<std::string>{"Erda Fountain", "True Arachnid Reflection",
                                "Rope Lift"}));
}

}  // namespace
}  // namespace ms
