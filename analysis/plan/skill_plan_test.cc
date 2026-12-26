#include "analysis/plan/skill_plan.h"

#include <gtest/gtest.h>

#include <map>
#include <memory>
#include <string>

#include "src/character/matrix/hexa_matrix.h"
#include "src/character/matrix/hexa_stat.h"
#include "src/character/matrix/sol_erda.h"
#include "src/character/matrix/v_matrix.h"
#include "src/character/skill_placement.h"
#include "src/game_state.h"
#include "src/protos/character.pb.h"
#include "src/protos/skill.pb.h"

namespace ms {
namespace {

Skill CommonNode(const std::string& name) {
  Skill skill;
  skill.set_name(name);
  skill.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(skill, JOB_ADVANCEMENT_COMMON);
  skill.set_v_node(V_NODE_KIND_COMMON);
  skill.set_max_level(MaxVNodeLevel(V_NODE_KIND_COMMON));
  return skill;
}

// A 5th job character with two common nodes available and `v_points` to spend.
std::unique_ptr<GameState> FifthJob(int64_t v_points) {
  auto state = std::make_unique<GameState>(
      std::map<std::string, EquipPrototype>{}, std::map<std::string, Scroll>{},
      std::map<std::string, ItemPrototype>{}, std::map<std::string, Mob>{},
      std::map<std::string, MapData>{},
      std::map<std::string, Skill>{{"rope_lift", CommonNode("Rope Lift")},
                                   {"blink", CommonNode("Blink")}});
  Character proto;
  proto.set_level(200);
  proto.set_job(JOB_DARK_KNIGHT);
  proto.set_job_stage(5);
  proto.set_v_points(v_points);
  state->character.RestoreFrom(proto, state->catalogs.equips_by_name(), state->catalogs.items_by_name());
  return state;
}

// Blink is worth twice as much as Rope Lift per level, so a plan from scratch
// buys only Blink. A node's first level costs seven points, each later level
// four.
TEST(SpendVMatrixTest, AReplanRefundsAndAnUnreplannedPlanStands) {
  std::unique_ptr<GameState> fresh = FifthJob(22);
  const auto& skills = fresh->catalogs.skills();
  const SkillRate rate_of = [&skills](const CharacterInstance& c) {
    return c.skill_level(skills.at("rope_lift")) +
           2.0 * c.skill_level(skills.at("blink"));
  };

  ASSERT_TRUE(fresh->character.LearnSkill(skills.at("rope_lift")));
  SpendVMatrix(*fresh, rate_of);
  EXPECT_EQ(fresh->character.skill_level(skills.at("rope_lift")), 0);
  EXPECT_EQ(fresh->character.skill_level(skills.at("blink")), 4);

  // Without a replan, Rope Lift keeps its level and the remaining fifteen
  // points buy three levels of Blink.
  std::unique_ptr<GameState> kept = FifthJob(22);
  ASSERT_TRUE(
      kept->character.LearnSkill(kept->catalogs.skills().at("rope_lift")));
  SpendVMatrix(*kept, rate_of, /*replan=*/false);
  EXPECT_EQ(
      kept->character.skill_level(kept->catalogs.skills().at("rope_lift")), 1);
  EXPECT_EQ(kept->character.skill_level(kept->catalogs.skills().at("blink")),
            3);
}

Skill MasteryNode(const std::string& name) {
  Skill skill;
  skill.set_name(name);
  skill.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(skill, JOB_ADVANCEMENT_DARK_KNIGHT_VI);
  skill.set_hexa_node(HEXA_NODE_KIND_MASTERY);
  skill.set_max_level(kHexaNodeMaxLevel);
  return skill;
}

// A whole Mastery costs 83 Sol Erda and 2,252 Fragments. The spender maxes
// the node that measures, leaves the one that doesn't, and opens and rolls
// all three HEXA Stat nodes, each on a primary of its own.
TEST(SpendHexaMatrixTest, BuysWhatMeasuresAndNothingThatDoesnt) {
  auto state = std::make_unique<GameState>(
      std::map<std::string, EquipPrototype>{}, std::map<std::string, Scroll>{},
      std::map<std::string, ItemPrototype>{}, std::map<std::string, Mob>{},
      std::map<std::string, MapData>{},
      std::map<std::string, Skill>{{"good", MasteryNode("Good")},
                                   {"idle", MasteryNode("Idle")}});
  Character proto;
  proto.set_level(270);
  proto.set_job(JOB_DARK_KNIGHT);
  proto.set_job_stage(6);
  proto.set_sol_erda_energy(200 * kEnergyPerSolErda);
  proto.set_sol_erda_fragments(20000);
  state->character.RestoreFrom(proto, state->catalogs.equips_by_name(), state->catalogs.items_by_name());
  const Skill& good = state->catalogs.skills().at("good");
  SpendHexaMatrix(*state, [&good](const CharacterInstance& inner) {
    return 1.0 + inner.skill_level(good);
  });
  EXPECT_EQ(state->character.skill_level(state->catalogs.skills().at("good")), 30);
  EXPECT_EQ(state->character.skill_level(state->catalogs.skills().at("idle")), 0);
  const HexaStats& stats = state->character.hexa_stats();
  ASSERT_EQ(stats.nodes_size(), kHexaStatNodes);
  for (const HexaStatNode& node : stats.nodes()) {
    EXPECT_EQ(HexaStatNodeLevels(node), kHexaStatNodeLevels);
  }
  EXPECT_TRUE(HexaStatsAllowed(stats));
  EXPECT_GE(state->character.sol_erda_fragments(), 0);
}

// A node that measured nothing once isn't written off: when it measures, a
// later call with the same memo prices and buys it, though another node's
// score leads it.
TEST(SpendHexaMatrixTest, ANodeThatMeasuredNothingIsPricedAgain) {
  auto state = std::make_unique<GameState>(
      std::map<std::string, EquipPrototype>{}, std::map<std::string, Scroll>{},
      std::map<std::string, ItemPrototype>{}, std::map<std::string, Mob>{},
      std::map<std::string, MapData>{},
      std::map<std::string, Skill>{{"good", MasteryNode("Good")},
                                   {"late", MasteryNode("Late")}});
  Character proto;
  proto.set_level(270);
  proto.set_job(JOB_DARK_KNIGHT);
  proto.set_job_stage(6);
  proto.set_sol_erda_energy(200 * kEnergyPerSolErda);
  proto.set_sol_erda_fragments(20000);
  state->character.RestoreFrom(proto, state->catalogs.equips_by_name(), state->catalogs.items_by_name());
  const Skill& good = state->catalogs.skills().at("good");
  const Skill& late = state->catalogs.skills().at("late");
  MatrixMemo memo;
  SpendHexaMatrix(
      *state, [&good](const CharacterInstance& inner) {
        return 1.0 + inner.skill_level(good);
      },
      &memo);
  ASSERT_EQ(state->character.skill_level(good), 30);
  ASSERT_EQ(state->character.skill_level(late), 0);
  SpendHexaMatrix(
      *state, [&good, &late](const CharacterInstance& inner) {
        return 1.0 + inner.skill_level(good) + inner.skill_level(late);
      },
      &memo);
  EXPECT_EQ(state->character.skill_level(late), 30);
}

// A node worth nothing until its last level is still started: the purse buys
// what it can toward it, and the next top-up finishes it.
TEST(SpendHexaMatrixTest, ANodeThatPaysOnlyWholeIsBoughtTowardIt) {
  auto state = std::make_unique<GameState>(
      std::map<std::string, EquipPrototype>{}, std::map<std::string, Scroll>{},
      std::map<std::string, ItemPrototype>{}, std::map<std::string, Mob>{},
      std::map<std::string, MapData>{},
      std::map<std::string, Skill>{{"late", MasteryNode("Late")}});
  Character proto;
  proto.set_level(260);
  proto.set_job(JOB_DARK_KNIGHT);
  proto.set_job_stage(6);
  proto.set_sol_erda_energy(200 * kEnergyPerSolErda);
  proto.set_sol_erda_fragments(1000);
  state->character.RestoreFrom(proto, state->catalogs.equips_by_name(), state->catalogs.items_by_name());
  // Each level short of the top costs a little; the top pays for them all.
  const Skill& late = state->catalogs.skills().at("late");
  const SkillRate rate = [&late](const CharacterInstance& inner) {
    const int level = inner.skill_level(late);
    return level == kHexaNodeMaxLevel ? 100.0 : 1.0 - 0.001 * level;
  };
  SpendHexaMatrix(*state, rate);
  const int started = state->character.skill_level(state->catalogs.skills().at("late"));
  EXPECT_GT(started, 0);
  EXPECT_LT(started, kHexaNodeMaxLevel);
  state->character.AddSolErdaFragments(5000);
  SpendHexaMatrix(*state, rate);
  EXPECT_EQ(state->character.skill_level(state->catalogs.skills().at("late")),
            kHexaNodeMaxLevel);
}

// Wherever the rolls land a node's levels, the reselect moves the one stat
// that measures onto the slot they made worth most.
TEST(SpendHexaMatrixTest, ReselectsEachNodeOntoItsBestSlots) {
  auto state = std::make_unique<GameState>(
      std::map<std::string, EquipPrototype>{}, std::map<std::string, Scroll>{},
      std::map<std::string, ItemPrototype>{}, std::map<std::string, Mob>{},
      std::map<std::string, MapData>{}, std::map<std::string, Skill>{});
  Character proto;
  proto.set_level(270);
  proto.set_job(JOB_DARK_KNIGHT);
  proto.set_job_stage(6);
  proto.set_sol_erda_energy(200 * kEnergyPerSolErda);
  proto.set_sol_erda_fragments(20000);
  state->character.RestoreFrom(proto, state->catalogs.equips_by_name(), state->catalogs.items_by_name());
  const SkillRate boss = [](const CharacterInstance& inner) {
    return 1.0 +
           HexaStatTotalsFor(inner.hexa_stats(), inner.proto().level())
               .boss_pct;
  };
  SpendHexaMatrix(*state, boss);
  const HexaStats held = state->character.hexa_stats();
  ASSERT_EQ(held.nodes_size(), kHexaStatNodes);
  const double kept = boss(state->character);
  const HexaStat choices[] = {HEXA_STAT_CRIT_DAMAGE,    HEXA_STAT_BOSS_DAMAGE,
                              HEXA_STAT_IGNORE_DEFENSE, HEXA_STAT_DAMAGE,
                              HEXA_STAT_ATTACK,         HEXA_STAT_MAIN_STAT};
  for (int node = 0; node < kHexaStatNodes; ++node) {
    for (HexaStat primary : choices) {
      for (HexaStat first : choices) {
        for (HexaStat second : choices) {
          HexaStats trial = held;
          trial.mutable_nodes(node)->set_primary(primary);
          trial.mutable_nodes(node)->set_first(first);
          trial.mutable_nodes(node)->set_second(second);
          if (state->character.SetHexaStats(trial)) {
            EXPECT_LE(boss(state->character), kept) << "node " << node;
          }
        }
      }
    }
  }
}

TEST(SpendHexaMatrixTest, SavesForHigherRoiSkillOverJunk) {
  Skill cheap = MasteryNode("cheap");
  Skill big = MasteryNode("big");
  big.set_hexa_node(HEXA_NODE_KIND_ENHANCEMENT);
  std::map<std::string, Skill> skills = {{"cheap", cheap}, {"big", big}};
  auto state = std::make_unique<GameState>(
      std::map<std::string, EquipPrototype>{}, std::map<std::string, Scroll>{},
      std::map<std::string, ItemPrototype>{}, std::map<std::string, Mob>{},
      std::map<std::string, MapData>{}, skills);
  Character proto;
  proto.set_level(270);
  proto.set_job(JOB_DARK_KNIGHT);
  proto.set_job_stage(6);
  proto.set_sol_erda_energy(50 * kEnergyPerSolErda);
  // Enough for cheap Mastery Lv1 (50 frags), short of big Enhancement Lv1 (75).
  proto.set_sol_erda_fragments(55);
  state->character.RestoreFrom(proto, state->catalogs.equips_by_name(), state->catalogs.items_by_name());
  const Skill& cheap_ref = state->catalogs.skills().at("cheap");
  const Skill& big_ref = state->catalogs.skills().at("big");
  const SkillRate rate = [&cheap_ref,
                          &big_ref](const CharacterInstance& inner) {
    return 1.0 + 0.001 * inner.skill_level(cheap_ref) +
           0.50 * inner.skill_level(big_ref);
  };
  SpendHexaMatrix(*state, rate);
  // Must save fragments for `big` instead of spending on low-ROI `cheap`.
  EXPECT_EQ(state->character.skill_level(cheap_ref), 0);
  EXPECT_EQ(state->character.sol_erda_fragments(), 55);
}

// Reusing offers across SpendHexaStats with a live memo buys high-ROI skill
// levels first, then opens and rolls HEXA Stats, then spends leftover
// fragments on lower-ROI skills in the second pass.
TEST(SpendHexaMatrixTest, ReusesMemoAcrossHexaStatsAndSecondPass) {
  Skill good = MasteryNode("good");
  Skill inert = MasteryNode("inert");
  Skill tail = MasteryNode("tail");
  std::map<std::string, Skill> skills = {
      {"good", good}, {"inert", inert}, {"tail", tail}};
  auto state = std::make_unique<GameState>(
      std::map<std::string, EquipPrototype>{}, std::map<std::string, Scroll>{},
      std::map<std::string, ItemPrototype>{}, std::map<std::string, Mob>{},
      std::map<std::string, MapData>{}, skills);
  Character proto;
  proto.set_level(270);
  proto.set_job(JOB_DARK_KNIGHT);
  proto.set_job_stage(6);
  proto.set_sol_erda_energy(200 * kEnergyPerSolErda);
  proto.set_sol_erda_fragments(5000);
  state->character.RestoreFrom(proto, state->catalogs.equips_by_name(),
                               state->catalogs.items_by_name());
  const Skill& good_ref = state->catalogs.skills().at("good");
  const Skill& inert_ref = state->catalogs.skills().at("inert");
  const Skill& tail_ref = state->catalogs.skills().at("tail");
  const SkillRate score = [&](const CharacterInstance& c) {
    const double stat_bonus =
        HexaStatTotalsFor(c.hexa_stats(), c.proto().level()).boss_pct;
    return 1.0 + stat_bonus + 0.08 * c.skill_level(good_ref) +
           0.00005 * c.skill_level(tail_ref);
  };
  MatrixMemo memo;
  SpendHexaMatrix(*state, score, &memo);
  EXPECT_EQ(state->character.skill_level(good_ref), kHexaNodeMaxLevel);
  EXPECT_EQ(state->character.skill_level(inert_ref), 0);
  EXPECT_GT(state->character.skill_level(tail_ref), 0);
  EXPECT_EQ(state->character.hexa_stats().nodes_size(), kHexaStatNodes);
  EXPECT_GT(memo.relative.count("tail"), 0u);
  EXPECT_EQ(memo.relative.count("inert"), 0u);
}

}  // namespace
}  // namespace ms
