/* Holds //src/character:converted_stat's written numbers to the skill books. */
#include <gtest/gtest.h>

#include <map>
#include <string>
#include <utility>

#include "analysis/sim_jobs.h"
#include "analysis/sim_world.h"
#include "src/character/character_stats.h"
#include "src/character/converted_stat.h"
#include "src/character/exp_table.h"
#include "src/combat/damage.h"
#include "src/game_state.h"

namespace ms {
namespace {

// The Genesis weapon's final damage, which max mode wears by 280.
constexpr double kGenesis = 1.10;

struct MaxSnapshot {
  Job job = JOB_UNSPECIFIED;
  double final_dmg_pct = 0.0;
  std::map<std::string, int> hexa_nodes;
};

class ConvertedStatBooksTest : public ::testing::Test {
 protected:
  static void SetUpTestSuite() {
    const Catalogs catalogs = LoadCatalogs();
    for (Job branch : EveryBranch()) {
      if (StageOf(branch) != 4 && !SixthJobWritten(branch)) {
        continue;
      }
      GameState state = NewMaxState(
          catalogs, AdvancementForJobStage(branch, StageOf(branch)), 280, 1);
      MaxSnapshot snap;
      snap.job = state.character.proto().job();
      snap.final_dmg_pct =
          CharacterOffense(state.character, state.catalogs.skill_catalog(),
                           Activity::kBossing)
              .final_dmg_pct;
      if (SixthJobWritten(branch)) {
        LearnHexaTo(state, 30);
        for (const auto& [key, skill] : state.catalogs.skills()) {
          if (skill.hexa_node() != 0 && !skill.farming_only() &&
              state.character.skill_level(skill) > 0) {
            snap.hexa_nodes[skill.name()] = state.character.skill_level(skill);
          }
        }
      }
      snapshots_.emplace(branch, std::move(snap));
    }
  }
  static void TearDownTestSuite() {
    snapshots_.clear();
  }
  static std::map<Job, MaxSnapshot> snapshots_;
};

std::map<Job, MaxSnapshot> ConvertedStatBooksTest::snapshots_;

TEST_F(ConvertedStatBooksTest, EveryJobsFinalDamageIsItsBooks) {
  for (Job branch : EveryBranch()) {
    if (StageOf(branch) != 4) {
      continue;
    }
    const MaxSnapshot& snap = snapshots_.at(branch);
    EXPECT_NEAR((1.0 + snap.final_dmg_pct) / kGenesis,
                1.0 + BookFinalDamage(snap.job), 0.002)
        << BranchName(branch);
  }
}

// A node renamed or left out of the table would drop out of the score.
TEST_F(ConvertedStatBooksTest, EveryNodeCounts) {
  for (Job branch : EveryBranch()) {
    if (!SixthJobWritten(branch)) {
      continue;
    }
    const MaxSnapshot& snap = snapshots_.at(branch);
    EXPECT_NEAR(HexaDamageShare(snap.job, 1.0, snap.hexa_nodes), 1.0, 1e-9)
        << BranchName(branch);
    for (const auto& [name, level] : snap.hexa_nodes) {
      std::map<std::string, int> without = snap.hexa_nodes;
      without.erase(name);
      EXPECT_LT(HexaDamageShare(snap.job, 1.0, without), 1.0 - 1e-6)
          << BranchName(branch) << ": " << name;
    }
  }
}

}  // namespace
}  // namespace ms
