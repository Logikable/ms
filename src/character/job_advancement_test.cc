#include "src/character/job_advancement.h"

#include <gtest/gtest.h>

#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "src/character/job_name.h"
#include "src/game_state.h"
#include "src/protos/character.pb.h"
#include "src/protos/equip.pb.h"
#include "src/testing/data_files.h"

namespace ms {
namespace {

std::map<std::string, EquipPrototype> LoadEquips() {
  return LoadTestData<EquipPrototype>("equip");
}

// A state with the real equip catalog, so the starting gear is what the game
// actually gives.
class JobAdvancementTest : public testing::Test {
 protected:
  GameState state_{LoadEquips(), {}, {}, {}, {}};
};

// One job a character can advance into: which job, at what level, and which
// stage the advancement is.
struct Advanceable {
  Job job = JOB_UNSPECIFIED;
  int level = 0;
  int stage = 0;
};

// Every job a character can advance into. The levels are the thresholds in
// character.cc's kAdvancementLevels. A stage with no branches yet adds nothing.
std::vector<Advanceable> AdvanceableJobs() {
  const int kLevelForStage[] = {0, 10, 30, 60, 100};
  std::vector<Advanceable> jobs;
  for (Job from :
       {JOB_BEGINNER, JOB_SWORDMAN, JOB_ARCHER, JOB_MAGICIAN, JOB_ROGUE}) {
    for (int stage = 1; stage <= 4; ++stage) {
      for (Job job : JobChoicesForStage(from, stage)) {
        jobs.push_back({job, kLevelForStage[stage], stage});
      }
    }
  }
  return jobs;
}

// Every starter equip key exists in data/equip at its advancement's level;
// 2nd jobs get only their off-hand; 3rd and 4th jobs hand over nothing.
TEST_F(JobAdvancementTest, StarterEquipsMatchTheCatalogAndAdvancementTiers) {
  for (const Advanceable& entry : AdvanceableJobs()) {
    std::vector<std::string> names = StarterEquipsFor(entry.job);
    if (entry.stage > 2) {
      EXPECT_TRUE(names.empty())
          << Job_Name(entry.job) << " is handed gear it should have bought";
      continue;
    }
    EXPECT_FALSE(names.empty())
        << Job_Name(entry.job) << " advances with nothing";
    for (const std::string& name : names) {
      ASSERT_NE(state_.catalogs.equips().find(name),
                state_.catalogs.equips().end())
          << name << " is not in data/equip";
      EXPECT_EQ(state_.catalogs.equips().at(name).required_level(), entry.level)
          << name << " is not level " << entry.level << " gear";
    }
    if (entry.stage == 2) {
      ASSERT_EQ(names.size(), 1u)
          << Job_Name(entry.job) << " advances with the wrong number of items";
      EXPECT_EQ(state_.catalogs.equips().at(names[0]).equip_slot(),
                EQUIP_SLOT_SECONDARY)
          << Job_Name(entry.job)
          << " is handed something it should have bought";
    }
  }
}

TEST_F(JobAdvancementTest, TheFirstAdvancementSetsJobStageAndStats) {
  int before = state_.character.proto().job_stage();
  PerformJobAdvancement(state_, JOB_MAGICIAN);
  EXPECT_EQ(state_.character.proto().job(), JOB_MAGICIAN);
  EXPECT_EQ(state_.character.proto().job_stage(), before + 1);
  EXPECT_EQ(state_.character.proto().allocated_stats().int_(), 25);
  EXPECT_EQ(state_.character.proto().allocated_stats().str(), 4);
}

// The 2nd advancement picks a branch using the same stat, so a reset would only
// make the player put every point back.
// One name at every stage, so only the advancement says which book it opens,
// and the line stops at its last written one.
TEST_F(JobAdvancementTest, ADemonSlayerKeepsTheNameToTheLinesEnd) {
  EXPECT_EQ(JobChoicesForStage(JOB_DEMON_SLAYER, 2),
            std::vector<Job>{JOB_DEMON_SLAYER_II});
  EXPECT_EQ(JobChoicesForStage(JOB_DEMON_SLAYER_II, 3),
            std::vector<Job>{JOB_DEMON_SLAYER_III});
  EXPECT_EQ(JobChoicesForStage(JOB_DEMON_SLAYER_III, 4),
            std::vector<Job>{JOB_DEMON_SLAYER_IV});
  EXPECT_EQ(JobName(JOB_DEMON_SLAYER_II), JobName(JOB_DEMON_SLAYER));
  EXPECT_EQ(AdvancementName(JOB_DEMON_SLAYER, 1), "Demon Slayer");
  EXPECT_EQ(AdvancementName(JOB_DEMON_SLAYER_II, 2), "Demon Slayer II");
  EXPECT_EQ(AdvancementName(JOB_DEMON_SLAYER_III, 3), "Demon Slayer III");
  EXPECT_EQ(AdvancementName(JOB_DEMON_SLAYER_IV, 4), "Demon Slayer IV");
  EXPECT_EQ(AdvancementName(JOB_DEMON_SLAYER_IV, 5), "Demon Slayer V");
}

TEST_F(JobAdvancementTest, TheSecondAdvancementLeavesTheStatsAlone) {
  PerformJobAdvancement(state_, JOB_SWORDMAN);
  for (int i = 0; i < 5; ++i) {
    state_.character.LevelUp();
  }
  while (state_.character.AllocateStat(STAT_FIELD_STR)) {
  }
  int str = state_.character.proto().allocated_stats().str();
  int ap = state_.character.proto().ap();
  ASSERT_GT(str, 25) << "nothing was spent, so nothing could be taken back";

  PerformJobAdvancement(state_, JOB_FIGHTER);
  EXPECT_EQ(state_.character.proto().allocated_stats().str(), str);
  EXPECT_EQ(state_.character.proto().ap(), ap);
}

// The gear goes in the bag, not on the character: equipping it is the first
// thing the game asks a new job to do. A Rogue receives both weapons and stars.
TEST_F(JobAdvancementTest, StarterGearLandsInTheBag) {
  PerformJobAdvancement(state_, JOB_SWORDMAN);
  ASSERT_EQ(state_.character.inventory().size(), 1);
  EXPECT_EQ(state_.character.inventory().equip_instance(0)->prototype().name(),
            state_.catalogs.equips().at("long_sword").name());
  ASSERT_TRUE(state_.character.equipped().count(EQUIP_SLOT_PRIMARY_WEAPON));
  EXPECT_EQ(state_.character.equipped()
                .at(EQUIP_SLOT_PRIMARY_WEAPON)
                ->prototype()
                .name(),
            state_.catalogs.equips().at("sword").name());

  GameState rogue(state_.catalogs.equips(), {}, {}, {}, {});
  PerformJobAdvancement(rogue, JOB_ROGUE);
  EXPECT_EQ(rogue.character.inventory().size(), 3);
}

}  // namespace
}  // namespace ms
