#include <gtest/gtest.h>

#include <cstddef>
#include <map>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include "analysis/sim_jobs.h"
#include "analysis/sim_world.h"
#include "src/combat/encounter.h"
#include "src/combat/fight.h"
#include "src/game_state.h"

namespace ms {
namespace {

// A skill reset, preset or level can change every list a running fight indexes
// into. Mostly a target for the sanitizers: no other test or sim swaps the
// character mid-fight.
TEST(LoadoutSwapTest, AFightSurvivesAnyChangeOfCharacter) {
  const Catalogs catalogs = LoadCatalogs();
  const std::vector<std::string> maps = HuntingGrounds(catalogs);
  const std::vector<std::string> grounds = {maps[maps.size() / 3], maps.back()};
  const std::map<std::string, Boss>::const_iterator boss =
      catalogs.bosses.find("lucid");
  ASSERT_NE(boss, catalogs.bosses.end());
  // The params point into the states they were read from.
  std::vector<std::unique_ptr<GameState>> kept;
  std::vector<std::vector<CombatParams>> fights(grounds.size() + 1);
  for (Job branch : EveryBranch()) {
    for (int level : {35, 110, 210}) {
      kept.emplace_back(new GameState(NewState(catalogs, 7)));
      GameState& state = *kept.back();
      GrowTo(state, level, PathTo(branch));
      for (std::size_t i = 0; i < grounds.size(); ++i) {
        fights[i].push_back(ComputeCombatParams(state, grounds[i]));
      }
      state.bosses = catalogs.bosses;
      fights.back().push_back(ComputeBossParams(
          state, boss->first, boss->second.difficulties(0), 0));
    }
  }
  std::mt19937 rng(11);
  for (const std::vector<CombatParams>& characters : fights) {
    CombatSim sim;
    std::size_t who = 0;
    double dealt = 0.0;
    for (int step = 0; step < 4000; ++step) {
      if (rng() % 12 == 0) {
        who = rng() % characters.size();
        if (rng() % 4 == 0) {
          sim.ResetCooldowns(characters[who]);
        }
      }
      ASSERT_TRUE(characters[who].active);
      sim.Advance(characters[who], 0.05 + (rng() % 100) / 200.0);
      dealt += sim.view().damage_this_step;
    }
    EXPECT_GT(dealt, 0.0);
  }
}

}  // namespace
}  // namespace ms
