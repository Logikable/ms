#include "analysis/sim_boss.h"

#include <algorithm>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "src/combat/boss/boss_run.h"
#include "src/combat/boss/liberation.h"
#include "src/game_state.h"
#include "src/protos/boss.pb.h"
#include "src/protos/mob.pb.h"
#include "src/spawn.h"

namespace ms {
namespace {

// Time step for simulated fights. Coarser than the screen's 60 a second because
// a sim runs a fight thousands of times; measured drift is at most two seconds
// on a two-minute kill.
constexpr double kStepSeconds = 1.0 / 20.0;

// Total HP of every monster in a phase.
int64_t PhaseHp(const std::map<std::string, Mob>& mobs,
                const BossPhase& phase) {
  int64_t hp = 0;
  for (const Spawn& spawn : phase.spawns()) {
    std::map<std::string, Mob>::const_iterator it = mobs.find(spawn.mob());
    if (it != mobs.end()) {
      hp += static_cast<int64_t>(HpCount(spawn)) * it->second.max_hp();
    }
  }
  return hp;
}

std::vector<int64_t> PhaseHps(const std::map<std::string, Mob>& mobs,
                              const BossDifficulty& difficulty) {
  std::vector<int64_t> phase_hp;
  phase_hp.reserve(difficulty.phases_size());
  for (const BossPhase& phase : difficulty.phases()) {
    phase_hp.push_back(PhaseHp(mobs, phase));
  }
  return phase_hp;
}

// When a losing player gives up: once progress shows the fight can't be
// finished within the limit. Not checked before kFirstLook, so an opening spent
// moving isn't mistaken for a rout.
constexpr double kGiveUpFactor = 1.5;
constexpr double kFirstLook = 120.0;

// Fraction of the fight's starting HP still left, each phase weighted by its
// HP rather than counted as an equal share.
double LeftStanding(const BossRun& run, const std::vector<int64_t>& phase_hp) {
  int64_t total = 0;
  double left = 0.0;
  for (int i = 0; i < static_cast<int>(phase_hp.size()); ++i) {
    total += phase_hp[i];
    if (i + 1 > run.phase()) {
      left += phase_hp[i];
    } else if (i + 1 == run.phase()) {
      left += run.phase_hp_fraction() * phase_hp[i];
    }
  }
  return total > 0 ? left / total : 0.0;
}

// Whether the fight is already lost: progress in `elapsed` says the rest can't
// be finished within `clock`.
bool WalkedOut(double left, double elapsed, double clock) {
  if (elapsed < kFirstLook) {
    return false;
  }
  double done = 1.0 - left;
  return done <= 0.0 || elapsed / done > clock * kGiveUpFactor;
}

}  // namespace

BossOutcome FightBoss(GameState& state, const std::string& boss_key,
                      int difficulty_index) {
  std::map<std::string, Boss>::const_iterator found =
      state.catalogs.bosses().find(boss_key);
  if (found == state.catalogs.bosses().end() ||
      difficulty_index >= found->second.difficulties_size()) {
    return BossOutcome();
  }
  double clock =
      found->second.difficulties(difficulty_index).time_limit_seconds();
  const std::vector<int64_t> phase_hp =
      PhaseHps(state.catalogs.mobs(),
               found->second.difficulties(difficulty_index));
  BossRun run(boss_key, found->second, difficulty_index, /*authority=*/nullptr,
              BossOptions(), BossRunMode::kHeadless);
  bool walked_out = false;
  while (!run.done()) {
    run.Advance(state, kStepSeconds);
    if (WalkedOut(LeftStanding(run, phase_hp), run.FightSeconds(), clock)) {
      walked_out = true;
      break;
    }
  }
  BossOutcome outcome;
  outcome.won = run.won();
  outcome.seconds = run.FightSeconds();
  outcome.reward = run.reward();
  if (!outcome.won) {
    outcome.left = LeftStanding(run, phase_hp);
    // A fight that ran out on its own has no clock left to carry the pace
    // over: a phase's clock can end it long before the fight's.
    outcome.left_at_clock = outcome.left;
    if (walked_out) {
      double pace = (1.0 - outcome.left) / std::max(outcome.seconds, 1.0);
      outcome.left_at_clock = std::max(0.0, 1.0 - pace * clock);
    }
  }
  return outcome;
}

BossOutcome FightLiberation(GameState& state) {
  BossOutcome outcome;
  const EquipPrototype* genesis = GenesisWeaponFor(state);
  if (genesis == nullptr) {
    outcome.left = outcome.left_at_clock = 1.0;
    return outcome;
  }
  for (int i = 0; i < kLiberationMissionCount; ++i) {
    std::unique_ptr<BossRun> run = LiberationMissionRun(
        state, i, BossOptions(), BossRunMode::kHeadless);
    if (run == nullptr) {
      outcome.left = outcome.left_at_clock = 1.0;
      return outcome;
    }
    const LiberationMission& mission = kLiberationMissions[i];
    const Boss& boss = state.catalogs.bosses().at(mission.boss);
    const BossDifficulty& difficulty =
        boss.difficulties(BossDifficultyIndex(boss, mission.difficulty));
    const std::vector<int64_t> phase_hp = PhaseHps(state.catalogs.mobs(), difficulty);
    while (!run->done() &&
           !WalkedOut(LeftStanding(*run, phase_hp), run->FightSeconds(),
                      difficulty.time_limit_seconds())) {
      run->Advance(state, kStepSeconds);
    }
    outcome.seconds += run->FightSeconds();
    if (!run->won()) {
      outcome.left =
          (kLiberationMissionCount - i - 1 + LeftStanding(*run, phase_hp)) /
          kLiberationMissionCount;
      outcome.left_at_clock = outcome.left;
      return outcome;
    }
  }
  outcome.won = GrantLiberation(state, *genesis);
  if (outcome.won) {
    outcome.reward.items.push_back({genesis->name(), 1, /*prize=*/true, 1.0});
  }
  return outcome;
}

BossOutcome ClaimBoss(GameState& state, const std::string& boss_key,
                      int difficulty_index, double seconds) {
  std::map<std::string, Boss>::const_iterator found =
      state.catalogs.bosses().find(boss_key);
  if (found == state.catalogs.bosses().end() ||
      difficulty_index >= found->second.difficulties_size()) {
    return BossOutcome();
  }
  BossRun run(boss_key, found->second, difficulty_index, /*authority=*/nullptr,
              BossOptions(), BossRunMode::kHeadless);
  run.ClaimClear(state, seconds);
  BossOutcome outcome;
  outcome.won = run.won();
  outcome.seconds = run.clear_seconds();
  outcome.reward = run.reward();
  return outcome;
}

int64_t BossTotalHp(const std::map<std::string, Mob>& mobs,
                    const BossDifficulty& difficulty) {
  int64_t hp = 0;
  for (const BossPhase& phase : difficulty.phases()) {
    hp += PhaseHp(mobs, phase);
  }
  return hp;
}

int BossPdr(const std::map<std::string, Mob>& mobs,
            const BossDifficulty& difficulty) {
  int pdr = 0;
  for (const BossPhase& phase : difficulty.phases()) {
    for (const Spawn& spawn : phase.spawns()) {
      std::map<std::string, Mob>::const_iterator it = mobs.find(spawn.mob());
      if (it != mobs.end()) {
        pdr = std::max(pdr, it->second.pdr());
      }
    }
  }
  return pdr;
}

std::vector<std::pair<std::string, int>> UnlockedBosses(const GameState& state,
                                                        int level) {
  std::vector<std::pair<int, std::pair<std::string, int>>> open;
  for (const std::pair<const std::string, Boss>& entry : state.catalogs.bosses()) {
    for (int i = 0; i < entry.second.difficulties_size(); ++i) {
      const BossDifficulty& difficulty = entry.second.difficulties(i);
      if (difficulty.coming_soon() || difficulty.unlock_level() > level) {
        continue;
      }
      open.push_back({difficulty.unlock_level(), {entry.first, i}});
    }
  }
  std::sort(open.begin(), open.end());
  std::vector<std::pair<std::string, int>> fights;
  for (const std::pair<int, std::pair<std::string, int>>& entry : open) {
    fights.push_back(entry.second);
  }
  return fights;
}

bool AimedFight(const GameState& state, std::pair<std::string, int>* fight) {
  int level = state.character.proto().level();
  std::vector<std::pair<std::string, int>> open = UnlockedBosses(state, level);
  if (!open.empty()) {
    // Aim at the next progression boss: the lowest-HP unlocked difficulty
    // that has not yet been cleared (counting a clear of any equal-or-higher
    // HP difficulty on the same boss as having cleared easier ones).
    bool found = false;
    int64_t best_hp = 0;
    std::pair<std::string, int> best;
    for (const std::pair<std::string, int>& candidate : open) {
      const Boss& boss = state.catalogs.bosses().at(candidate.first);
      const BossDifficulty& diff = boss.difficulties(candidate.second);
      const int64_t hp = BossTotalHp(state.catalogs.mobs(), diff);
      bool cleared = false;
      for (int j = 0; j < boss.difficulties_size(); ++j) {
        const BossDifficulty& other = boss.difficulties(j);
        if (BossTotalHp(state.catalogs.mobs(), other) >= hp &&
            state.character.BossClearedAt(candidate.first, other.name()) > 0) {
          cleared = true;
          break;
        }
      }
      if (cleared) {
        continue;
      }
      if (!found || hp < best_hp) {
        found = true;
        best_hp = hp;
        best = candidate;
      }
    }
    if (found) {
      *fight = best;
      return true;
    }
    *fight = open.back();
    return true;
  }
  int soonest = 0;
  for (const std::pair<const std::string, Boss>& entry : state.catalogs.bosses()) {
    for (int i = 0; i < entry.second.difficulties_size(); ++i) {
      const BossDifficulty& difficulty = entry.second.difficulties(i);
      if (difficulty.coming_soon() || difficulty.unlock_level() <= level) {
        continue;
      }
      if (soonest == 0 || difficulty.unlock_level() < soonest) {
        soonest = difficulty.unlock_level();
        *fight = {entry.first, i};
      }
    }
  }
  return soonest > 0;
}

double AimedDefence(const GameState& state) {
  std::pair<std::string, int> fight;
  if (!AimedFight(state, &fight)) {
    return 0.0;
  }
  std::map<std::string, Boss>::const_iterator boss =
      state.catalogs.bosses().find(fight.first);
  if (boss == state.catalogs.bosses().end()) {
    return 0.0;
  }
  return BossPdr(state.catalogs.mobs(), boss->second.difficulties(fight.second)) / 100.0;
}

int BossObjectivePhase(const std::map<std::string, Mob>& mobs,
                       const BossDifficulty& difficulty) {
  int best = 0;
  int64_t most = -1;
  for (int i = 0; i < difficulty.phases_size(); ++i) {
    int64_t hp = PhaseHp(mobs, difficulty.phases(i));
    if (hp > most) {
      most = hp;
      best = i;
    }
  }
  return best;
}

int BossDifficultyIndex(const Boss& boss, const std::string& name) {
  if (name.empty()) {
    return 0;
  }
  for (int i = 0; i < boss.difficulties_size(); ++i) {
    if (boss.difficulties(i).name() == name) {
      return i;
    }
  }
  return -1;
}

}  // namespace ms
