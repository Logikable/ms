/* hexa_share_sim: what each HEXA node is worth in a fight, for the node table
 * in //src/character:converted_stat.
 *
 * Fights a lone dummy with every node at 30, then with one node at a time held
 * at 0, 1 and 15, and prints each node's loss as a share of the summed losses.
 * Below that, how well the table's rule (a base share plus the summed shares)
 * predicts whole matrices held at one level.
 *
 *   bazelisk run -c opt //analysis/sims:hexa_share_sim
 */
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <iterator>
#include <map>
#include <numeric>
#include <string>
#include <vector>

#include "absl/flags/flag.h"
#include "absl/flags/parse.h"
#include "analysis/parallel.h"
#include "analysis/sim_jobs.h"
#include "analysis/sim_world.h"
#include "src/character/character.h"
#include "src/character/converted_stat.h"
#include "src/character/exp_table.h"
#include "src/character/matrix/hexa_matrix.h"
#include "src/combat/boss/boss_run.h"
#include "src/combat/damage_breakdown.h"
#include "src/game_state.h"
#include "src/protos/boss.pb.h"
#include "src/protos/skill.pb.h"

ABSL_FLAG(int, level, 260,
          "Character level of every branch's ceiling. Max mode has bought no "
          "node past the free Origin at 260, so each can be set.");
ABSL_FLAG(double, seconds, 1200.0, "Fight seconds per measurement.");
ABSL_FLAG(int, seeds, 4, "Fights averaged per measurement.");

namespace ms {
namespace {

constexpr char kFight[] = "lotus";
constexpr int kDifficulty = 1;
constexpr double kStepSeconds = 0.02;

double Fight(GameState& state, int64_t hp) {
  Boss boss = state.catalogs.bosses().at(kFight);
  BossDifficulty& fight = *boss.mutable_difficulties(kDifficulty);
  fight.set_time_limit_seconds(86400);
  BossPhase first = fight.phases(0);
  first.set_time_limit_seconds(0);
  Spawn lone = first.spawns(0);
  lone.set_count(1);
  first.clear_spawns();
  *first.add_spawns() = lone;
  fight.clear_phases();
  *fight.add_phases() = first;
  state.MutateMobs([&](auto& mobs) { mobs.at(lone.mob()).set_max_hp(hp); });
  BossOptions options;
  options.set_practice(true);
  BossRun run(kFight, boss, kDifficulty, /*authority=*/nullptr, options,
              BossRunMode::kHeadlessWithBreakdown);
  while (!run.done() &&
         run.breakdown().seconds() < absl::GetFlag(FLAGS_seconds)) {
    run.Advance(state, kStepSeconds);
  }
  return run.breakdown().total() / run.breakdown().seconds();
}

// Every node to the level `level_of` gives it. A node at 0 leaves the catalog,
// since max mode has already learned the Origin.
void SetNodes(GameState& state,
              const std::function<int(const std::string&)>& level_of) {
  state.MutateSkills([&](auto& skills) {
    for (auto it = skills.begin(); it != skills.end();) {
      const Skill& skill = it->second;
      const bool node = skill.hexa_node() != HEXA_NODE_KIND_UNSPECIFIED;
      const std::string& core = node ? skill.name() : skill.hexa_core();
      it = !core.empty() && level_of(core) == 0 ? skills.erase(it)
                                                : std::next(it);
    }
  });
  CharacterInstance& character = state.character;
  // Repeated, since a node can need another first.
  for (bool grew = true; grew;) {
    grew = false;
    for (const auto& [key, skill] : state.catalogs.skills()) {
      if (skill.hexa_node() == HEXA_NODE_KIND_UNSPECIFIED) {
        continue;
      }
      const int have = character.skill_level(skill);
      const int to = level_of(skill.name());
      if (have >= to) {
        continue;
      }
      const HexaPrice price = HexaNodePrice(skill.hexa_node(), have, to);
      character.AddSolErdaEnergy(price.energy);
      character.AddSolErdaFragments(price.fragments);
      grew = character.LearnSkill(skill, to - have) || grew;
    }
  }
}

double Dps(const Catalogs& catalogs, Job branch,
           const std::function<int(const std::string&)>& level_of) {
  std::vector<double> dealt(absl::GetFlag(FLAGS_seeds));
  ParallelFor(static_cast<int>(dealt.size()), [&](int i) {
    const int seed = i + 1;
    GameState state =
        NewMaxState(catalogs, AdvancementForJobStage(branch, StageOf(branch)),
                    absl::GetFlag(FLAGS_level), seed);
    SetNodes(state, level_of);
    // Ascents go out as the HP falls, so the dummy's HP is what one run
    // deals.
    const double dps = Fight(state, int64_t{1} << 57);
    dealt[i] = Fight(
        state, static_cast<int64_t>(dps * absl::GetFlag(FLAGS_seconds) * 1.05));
  });
  return std::accumulate(dealt.begin(), dealt.end(), 0.0) / dealt.size();
}

void Run() {
  Catalogs catalogs = LoadCatalogs();
  for (Job branch : EveryBranch()) {
    if (!SixthJobWritten(branch)) {
      continue;
    }
    GameState state =
        NewMaxState(catalogs, AdvancementForJobStage(branch, StageOf(branch)),
                    absl::GetFlag(FLAGS_level), 1);
    LearnHexaTo(state, 30);
    std::vector<std::string> nodes;
    for (const auto& [key, skill] : state.catalogs.skills()) {
      if (skill.hexa_node() != HEXA_NODE_KIND_UNSPECIFIED &&
          !skill.farming_only() && state.character.skill_level(skill) > 0) {
        nodes.push_back(skill.name());
      }
    }
    const double full =
        Dps(catalogs, branch, [](const std::string&) { return 30; });
    constexpr int kHeld[] = {0, 1, 15};
    std::vector<std::vector<double>> losses(nodes.size(),
                                            std::vector<double>(3));
    ParallelFor(static_cast<int>(nodes.size()) * 3, [&](int i) {
      const double dps = Dps(catalogs, branch, [&](const std::string& name) {
        return name == nodes[i / 3] ? kHeld[i % 3] : 30;
      });
      losses[i / 3][i % 3] = 1.0 - dps / full;
    });
    std::map<std::string, std::vector<double>> loss;
    double total = 0.0;
    for (std::size_t i = 0; i < nodes.size(); ++i) {
      loss[nodes[i]] = losses[i];
      total += losses[i][0];
    }
    std::printf("\n%s: share of the gain, at 1, at 15\n",
                BranchName(branch).c_str());
    for (const std::string& node : nodes) {
      const std::vector<double>& l = loss[node];
      std::printf("  {\"%s\", %.3f, %.2f, %.2f},\n", node.c_str(), l[0] / total,
                  1.0 - l[1] / l[0], 1.0 - l[2] / l[0]);
    }
    const double bare =
        Dps(catalogs, branch, [](const std::string&) { return 0; }) / full;
    std::printf("  no nodes %.3f\n", bare);
    for (int level : {1, 10, 20, 29}) {
      const double dps =
          Dps(catalogs, branch, [&](const std::string&) { return level; });
      double gained = 0.0;
      for (const std::string& node : nodes) {
        const std::vector<double>& l = loss[node];
        gained +=
            l[0] / total *
            HexaNodeProgress(std::clamp(1.0 - l[1] / l[0], 0.0, 1.0), level);
      }
      std::printf("  all at %d: %.3f, by the rule %.3f\n", level, dps / full,
                  bare + (1.0 - bare) * gained);
    }
  }
}

}  // namespace
}  // namespace ms

int main(int argc, char** argv) {
  absl::ParseCommandLine(argc, argv);
  ms::Run();
  return 0;
}
