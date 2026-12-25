/* Holds //src/character:converted_stat's written numbers to the skill books. */
#include <gtest/gtest.h>

#include <map>
#include <string>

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

GameState MaxAt280(const Catalogs& catalogs, Job branch) {
  return NewMaxState(catalogs, AdvancementForJobStage(branch, StageOf(branch)),
                     280, 1);
}

TEST(ConvertedStatBooksTest, EveryJobsFinalDamageIsItsBooks) {
  const Catalogs catalogs = LoadCatalogs();
  for (Job branch : EveryBranch()) {
    if (StageOf(branch) != 4) {
      continue;
    }
    GameState state = MaxAt280(catalogs, branch);
    const Job job = state.character.proto().job();
    const OffenseStats offense =
        CharacterOffense(state.character, state.skills, Activity::kBossing);
    EXPECT_NEAR((1.0 + offense.final_dmg_pct) / kGenesis,
                1.0 + BookFinalDamage(job), 0.002)
        << BranchName(branch);
  }
}

// A node renamed or left out of the table would drop out of the score.
TEST(ConvertedStatBooksTest, EveryNodeCounts) {
  const Catalogs catalogs = LoadCatalogs();
  for (Job branch : EveryBranch()) {
    if (!SixthJobWritten(branch)) {
      continue;
    }
    GameState state = MaxAt280(catalogs, branch);
    LearnHexaTo(state, 30);
    const Job job = state.character.proto().job();
    std::map<std::string, int> nodes;
    for (const auto& [key, skill] : state.skills) {
      if (skill.hexa_node() != 0 && !skill.farming_only() &&
          state.character.skill_level(skill) > 0) {
        nodes[skill.name()] = state.character.skill_level(skill);
      }
    }
    EXPECT_NEAR(HexaDamageShare(job, 1.0, nodes), 1.0, 1e-9)
        << BranchName(branch);
    for (const auto& [name, level] : nodes) {
      std::map<std::string, int> without = nodes;
      without.erase(name);
      EXPECT_LT(HexaDamageShare(job, 1.0, without), 1.0 - 1e-6)
          << BranchName(branch) << ": " << name;
    }
  }
}

}  // namespace
}  // namespace ms
