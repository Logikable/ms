/* Which of the four lines a job belongs to.
 *
 * Level-up gains, equip category, beginner book, primary stat, mastery floor
 * and the stat the swing uses all depend on the branch, so adding a job means
 * adding it here, not to seven switch statements.
 *
 * A separate library from character, for the same reason as job_name.h: combat
 * needs the answer too, without depending on a whole character.
 */
#ifndef MS_SRC_CHARACTER_JOB_BRANCH_H_
#define MS_SRC_CHARACTER_JOB_BRANCH_H_

#include <array>

#include "src/protos/character.pb.h"

namespace ms {

// The four lines, plus the beginner every character starts as; kNone is only
// for JOB_UNSPECIFIED. The beginner is its own branch because callers disagree
// about it: beginners swing on STR like a warrior, level like no other branch,
// and wear gear only a beginner can.
enum class JobBranch { kNone, kBeginner, kWarrior, kMagician, kArcher, kRogue };

// The family a character is created into, which decides the 1st jobs they can
// take and never changes.
enum class JobOrigin { kExplorer, kDemon };

struct FirstJob {
  JobOrigin origin;
  JobBranch branch;
  Job job;
  JobAdvancement advancement;
};

struct JobLine {
  JobBranch branch;
  Job first;
  Job second;
  Job third;
  Job fourth;
  JobAdvancement adv2;
  JobAdvancement adv3;
  JobAdvancement adv4;
  JobAdvancement adv5;
  JobAdvancement adv6;
};

// Every 1st job: the Explorers' in STR/DEX/INT/LUK display order, then the
// Demons'.
inline constexpr std::array<FirstJob, 5> kFirstJobs = {{
    {JobOrigin::kExplorer, JobBranch::kWarrior, JOB_SWORDMAN,
     JOB_ADVANCEMENT_SWORDMAN},
    {JobOrigin::kExplorer, JobBranch::kArcher, JOB_ARCHER,
     JOB_ADVANCEMENT_ARCHER},
    {JobOrigin::kExplorer, JobBranch::kMagician, JOB_MAGICIAN,
     JOB_ADVANCEMENT_MAGICIAN},
    {JobOrigin::kExplorer, JobBranch::kRogue, JOB_ROGUE, JOB_ADVANCEMENT_ROGUE},
    {JobOrigin::kDemon, JobBranch::kWarrior, JOB_DEMON_SLAYER,
     JOB_ADVANCEMENT_DEMON_SLAYER},
}};

// The ten Explorer job lines in display order, then the Demons'. A line whose
// later books aren't written leaves those jobs and advancements UNSPECIFIED.
inline constexpr std::array<JobLine, 11> kJobLines = {{
    {JobBranch::kWarrior, JOB_SWORDMAN, JOB_FIGHTER, JOB_CRUSADER, JOB_HERO,
     JOB_ADVANCEMENT_FIGHTER, JOB_ADVANCEMENT_CRUSADER, JOB_ADVANCEMENT_HERO,
     JOB_ADVANCEMENT_HERO_V, JOB_ADVANCEMENT_HERO_VI},
    {JobBranch::kWarrior, JOB_SWORDMAN, JOB_PAGE, JOB_WHITE_KNIGHT, JOB_PALADIN,
     JOB_ADVANCEMENT_PAGE, JOB_ADVANCEMENT_WHITE_KNIGHT,
     JOB_ADVANCEMENT_PALADIN, JOB_ADVANCEMENT_PALADIN_V,
     JOB_ADVANCEMENT_PALADIN_VI},
    {JobBranch::kWarrior, JOB_SWORDMAN, JOB_SPEARMAN, JOB_BERSERKER,
     JOB_DARK_KNIGHT, JOB_ADVANCEMENT_SPEARMAN, JOB_ADVANCEMENT_BERSERKER,
     JOB_ADVANCEMENT_DARK_KNIGHT, JOB_ADVANCEMENT_DARK_KNIGHT_V,
     JOB_ADVANCEMENT_DARK_KNIGHT_VI},
    {JobBranch::kArcher, JOB_ARCHER, JOB_HUNTER, JOB_RANGER, JOB_BOW_MASTER,
     JOB_ADVANCEMENT_HUNTER, JOB_ADVANCEMENT_RANGER, JOB_ADVANCEMENT_BOW_MASTER,
     JOB_ADVANCEMENT_BOW_MASTER_V, JOB_ADVANCEMENT_BOW_MASTER_VI},
    {JobBranch::kArcher, JOB_ARCHER, JOB_CROSSBOWMAN, JOB_SNIPER, JOB_MARKSMAN,
     JOB_ADVANCEMENT_CROSSBOWMAN, JOB_ADVANCEMENT_SNIPER,
     JOB_ADVANCEMENT_MARKSMAN, JOB_ADVANCEMENT_MARKSMAN_V,
     JOB_ADVANCEMENT_MARKSMAN_VI},
    {JobBranch::kMagician, JOB_MAGICIAN, JOB_ICE_LIGHTNING_WIZARD,
     JOB_ICE_LIGHTNING_MAGE, JOB_ICE_LIGHTNING_ARCH_MAGE,
     JOB_ADVANCEMENT_ICE_LIGHTNING_WIZARD, JOB_ADVANCEMENT_ICE_LIGHTNING_MAGE,
     JOB_ADVANCEMENT_ICE_LIGHTNING_ARCH_MAGE,
     JOB_ADVANCEMENT_ICE_LIGHTNING_ARCH_MAGE_V,
     JOB_ADVANCEMENT_ICE_LIGHTNING_ARCH_MAGE_VI},
    {JobBranch::kMagician, JOB_MAGICIAN, JOB_FIRE_POISON_WIZARD,
     JOB_FIRE_POISON_MAGE, JOB_FIRE_POISON_ARCH_MAGE,
     JOB_ADVANCEMENT_FIRE_POISON_WIZARD, JOB_ADVANCEMENT_FIRE_POISON_MAGE,
     JOB_ADVANCEMENT_FIRE_POISON_ARCH_MAGE,
     JOB_ADVANCEMENT_FIRE_POISON_ARCH_MAGE_V,
     JOB_ADVANCEMENT_FIRE_POISON_ARCH_MAGE_VI},
    {JobBranch::kMagician, JOB_MAGICIAN, JOB_CLERIC, JOB_PRIEST, JOB_BISHOP,
     JOB_ADVANCEMENT_CLERIC, JOB_ADVANCEMENT_PRIEST, JOB_ADVANCEMENT_BISHOP,
     JOB_ADVANCEMENT_BISHOP_V, JOB_ADVANCEMENT_BISHOP_VI},
    {JobBranch::kRogue, JOB_ROGUE, JOB_ASSASSIN, JOB_HERMIT, JOB_NIGHT_LORD,
     JOB_ADVANCEMENT_ASSASSIN, JOB_ADVANCEMENT_HERMIT,
     JOB_ADVANCEMENT_NIGHT_LORD, JOB_ADVANCEMENT_NIGHT_LORD_V,
     JOB_ADVANCEMENT_NIGHT_LORD_VI},
    {JobBranch::kRogue, JOB_ROGUE, JOB_BANDIT, JOB_CHIEF_BANDIT, JOB_SHADOWER,
     JOB_ADVANCEMENT_BANDIT, JOB_ADVANCEMENT_CHIEF_BANDIT,
     JOB_ADVANCEMENT_SHADOWER, JOB_ADVANCEMENT_SHADOWER_V,
     JOB_ADVANCEMENT_SHADOWER_VI},
    {JobBranch::kWarrior, JOB_DEMON_SLAYER, JOB_DEMON_SLAYER_II,
     JOB_DEMON_SLAYER_III, JOB_DEMON_SLAYER_IV, JOB_ADVANCEMENT_DEMON_SLAYER_II,
     JOB_ADVANCEMENT_DEMON_SLAYER_III, JOB_ADVANCEMENT_DEMON_SLAYER_IV,
     JOB_ADVANCEMENT_DEMON_SLAYER_V, JOB_ADVANCEMENT_UNSPECIFIED},
}};

static_assert(Job_ARRAYSIZE == 41, "a new job needs an entry in kJobLines");
static_assert(JobAdvancement_ARRAYSIZE == 63,
              "a new advancement needs an entry in kJobLines");

// The branch `job` belongs to, at any stage of its line.
JobBranch BranchOf(Job job);

JobOrigin OriginOf(Job job);

// The 1st job `job` came through, or JOB_UNSPECIFIED for a beginner. Link
// skills are grouped by it: one skill for every line under a 1st job.
Job FirstJobOf(Job job);

// The job a character of `origin` starts as.
Job BeginnerOf(JobOrigin origin);

// Whether `job` has not taken a 1st job yet, whatever its origin.
bool IsBeginner(Job job);

// Whether `job` spends Demon Fury: a Demon Slayer at any stage. A Demon Avenger
// shares the shields but not the gauge.
bool UsesFury(Job job);

// The line within that branch, named by its 2nd job: JOB_FIGHTER for a Fighter,
// a Crusader and a Hero alike. The 3rd and 4th advancements continue a line
// instead of branching, so the 2nd job determines the rest.
//
// JOB_UNSPECIFIED for a character who hasn't taken a 2nd advancement yet,
// except a Demon, whose 1st job already decides the line and names it. Link
// skills are counted per line; see //src/character/account:link.
Job LineOf(Job job);

// The job stage whose SP pool buys skills of `advancement` (1 = 1st job).
// Returns 0 for JOB_ADVANCEMENT_UNSPECIFIED.
int StageForAdvancement(JobAdvancement advancement);

// The job an advancement turns a character into. It is the inverse of
// AdvancementForJobStage: several jobs share an advancement at stage 1, but
// only one reaches it at its own stage.
Job JobForAdvancement(JobAdvancement advancement);

}  // namespace ms

#endif  // MS_SRC_CHARACTER_JOB_BRANCH_H_
