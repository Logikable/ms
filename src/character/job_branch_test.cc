#include "src/character/job_branch.h"

#include <gtest/gtest.h>

#include "src/protos/character.pb.h"

namespace ms {
namespace {

TEST(JobBranchTest, EveryStageOfALineAnswersTheSameBranch) {
  EXPECT_EQ(BranchOf(JOB_SWORDMAN), JobBranch::kWarrior);
  EXPECT_EQ(BranchOf(JOB_FIGHTER), JobBranch::kWarrior);
  EXPECT_EQ(BranchOf(JOB_WHITE_KNIGHT), JobBranch::kWarrior);
  EXPECT_EQ(BranchOf(JOB_HERO), JobBranch::kWarrior);
  EXPECT_EQ(BranchOf(JOB_MAGICIAN), JobBranch::kMagician);
  EXPECT_EQ(BranchOf(JOB_BISHOP), JobBranch::kMagician);
  EXPECT_EQ(BranchOf(JOB_ARCHER), JobBranch::kArcher);
  EXPECT_EQ(BranchOf(JOB_MARKSMAN), JobBranch::kArcher);
  EXPECT_EQ(BranchOf(JOB_ROGUE), JobBranch::kRogue);
  EXPECT_EQ(BranchOf(JOB_SHADOWER), JobBranch::kRogue);
}

// The beginner is its own branch because callers disagree about it; treating it
// as a warrior would quietly change what a level 1 character wears.
TEST(JobBranchTest, TheBeginnerIsItsOwnBranchAndNothingElseIsNone) {
  EXPECT_EQ(BranchOf(JOB_BEGINNER), JobBranch::kBeginner);
  EXPECT_EQ(BranchOf(JOB_UNSPECIFIED), JobBranch::kNone);
  for (int i = 0; i < Job_ARRAYSIZE; ++i) {
    Job job = static_cast<Job>(i);
    if (!Job_IsValid(i) || job == JOB_UNSPECIFIED) {
      continue;
    }
    EXPECT_NE(BranchOf(job), JobBranch::kNone) << Job_Name(job);
  }
}

// An Explorer picks a line at the 2nd job; a Demon's 1st job is one already.
TEST(JobBranchTest, ADemonSlayersLineStartsAtTheFirstJob) {
  EXPECT_EQ(LineOf(JOB_SWORDMAN), JOB_UNSPECIFIED);
  EXPECT_EQ(LineOf(JOB_DEMON_SLAYER), JOB_DEMON_SLAYER);
  EXPECT_EQ(BranchOf(JOB_DEMON_SLAYER), JobBranch::kWarrior);
  EXPECT_EQ(OriginOf(JOB_DEMON_SLAYER), JobOrigin::kDemon);
  EXPECT_EQ(OriginOf(JOB_HERO), JobOrigin::kExplorer);
  EXPECT_EQ(FirstJobOf(JOB_HERO), JOB_SWORDMAN);
  EXPECT_EQ(FirstJobOf(JOB_DEMON), JOB_UNSPECIFIED);
  EXPECT_EQ(LineOf(JOB_DEMON_SLAYER_II), JOB_DEMON_SLAYER);
  EXPECT_EQ(OriginOf(JOB_DEMON_SLAYER_II), JobOrigin::kDemon);
  EXPECT_TRUE(UsesFury(JOB_DEMON_SLAYER_II));
}

// A line with unwritten books names JOB_UNSPECIFIED for them, which must not
// make a job out of it.
TEST(JobBranchTest, AnUnfinishedLineLeavesNoJobBehindIt) {
  EXPECT_EQ(LineOf(JOB_UNSPECIFIED), JOB_UNSPECIFIED);
  EXPECT_EQ(FirstJobOf(JOB_UNSPECIFIED), JOB_UNSPECIFIED);
  EXPECT_EQ(StageForAdvancement(JOB_ADVANCEMENT_UNSPECIFIED), 0);
}

}  // namespace
}  // namespace ms
