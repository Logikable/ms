#include "analysis/progression/climb_notes.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "analysis/plan/ability_plan.h"
#include "analysis/plan/hyper_plan.h"
#include "analysis/plan/skill_plan.h"
#include "analysis/progression/climb_record.h"
#include "analysis/progression/farm.h"
#include "analysis/progression/gear_reached.h"
#include "src/character/account/noblesse_plan.h"
#include "src/character/honor.h"
#include "src/combat/encounter.h"
#include "src/combat/loot.h"
#include "src/game_state.h"
#include "src/protos/mob.pb.h"

namespace ms {

void NoteTokenChances(const CombatParams& params,
                      const std::vector<int64_t>& kills, Climb& climb) {
  for (std::size_t i = 0; i < params.types.size(); ++i) {
    if (kills[i] <= 0) {
      continue;
    }
    for (const MobDrop& drop : params.types[i].mob->drops()) {
      for (int token = 0; token < kNumFrozenTokens; ++token) {
        if (drop.item() != kFrozenTokenKeys[token] || drop.per_kill() <= 0.0) {
          continue;
        }
        climb.tokens[token].kills += kills[i];
        climb.tokens[token].log_miss +=
            kills[i] * DropRolls(drop) * std::log1p(-drop.per_kill());
      }
    }
  }
}

std::vector<int64_t> KillsOver(const Yield& yield, double seconds,
                               std::vector<double>* carry) {
  carry->resize(yield.kills_per_second.size(), 0.0);
  std::vector<int64_t> kills(yield.kills_per_second.size(), 0);
  for (std::size_t i = 0; i < kills.size(); ++i) {
    double want = yield.kills_per_second[i] * seconds + (*carry)[i];
    kills[i] = static_cast<int64_t>(want);
    (*carry)[i] = want - kills[i];
  }
  return kills;
}

void NoteFrozenDrops(const GameState& state, int level, Climb& climb) {
  const InventoryInstance& bag = state.character.inventory();
  for (int i = 0; i < bag.size(); ++i) {
    for (int piece = 0; piece < kNumFrozenPieces; ++piece) {
      if (climb.frozen_level[piece] == 0 &&
          bag[i].prototype().name() == kFrozenPieces[piece]) {
        climb.frozen_level[piece] = level;
      }
    }
  }
  for (int token = 0; token < kNumFrozenTokens; ++token) {
    if (climb.tokens[token].level == 0 &&
        state.character.currencies().Count(kFrozenTokens[token]) > 0) {
      climb.tokens[token].level = level;
    }
  }
}

namespace {

// Every daily clear the climb has made so far, over all bosses.
int64_t ClearsSoFar(const Climb& climb) {
  int64_t clears = 0;
  for (const std::pair<const std::string, BossLog>& entry : climb.bosses) {
    clears += entry.second.clears;
  }
  return clears;
}

}  // namespace

void NoteMilestones(const GameState& state, int level, double seconds,
                    const Purse& purse, Climb& climb) {
  std::pair<int, int> weapon = WeaponUpgrades(state);
  int frozen = PiecesWorn(state, "frozen");
  if (climb.ten_star_level == 0 && weapon.first >= 10) {
    climb.ten_star_level = level;
  }
  if (climb.frozen_set_level == 0 && frozen >= SetSize(state, "frozen")) {
    climb.frozen_set_level = level;
  }
  for (int i = 0; i < kNumMilestones; ++i) {
    if (level < kMilestones[i] || climb.milestones[i].seconds >= 0.0) {
      continue;
    }
    climb.milestones[i].seconds = seconds;
    climb.milestones[i].meso = purse.earned;
    climb.milestones[i].spent = purse.spent;
    climb.milestones[i].stars = weapon.first;
    climb.milestones[i].slots = weapon.second;
    climb.milestones[i].frozen = frozen;
    climb.milestones[i].boss_set = PiecesWorn(state, "boss_accessory");
    // Total paid rather than held: this is the pool's only spender, so what
    // went out is known exactly.
    climb.milestones[i].honor =
        state.character.honor() + climb.ability_honor_spent;
    climb.milestones[i].level_honor = HonorForLevels(1, level);
    climb.milestones[i].boss_honor = kBossClearHonor * ClearsSoFar(climb);
  }
}

}  // namespace ms
