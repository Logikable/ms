#include "analysis/progression/bossing.h"

#include <algorithm>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "absl/strings/str_cat.h"
#include "analysis/drop_value.h"
#include "analysis/plan/ability_plan.h"
#include "analysis/plan/buff_plan.h"
#include "analysis/plan/hyper_plan.h"
#include "analysis/plan/skill_plan.h"
#include "analysis/progression/climb_record.h"
#include "analysis/progression/farm.h"
#include "analysis/progression/session.h"
#include "analysis/sim_boss.h"
#include "analysis/sim_gear.h"
#include "analysis/yardstick.h"
#include "src/character/account/noblesse_plan.h"
#include "src/character/character_stats.h"
#include "src/character/consumables.h"
#include "src/character/stat_preset.h"
#include "src/combat/boss/liberation.h"
#include "src/game_state.h"
#include "src/protos/boss.pb.h"
#include "src/protos/character.pb.h"
#include "src/protos/equip.pb.h"
#include "src/protos/mob.pb.h"

namespace ms {
namespace {

// The most of its clock a fight's fastest clear, scaled to today's power, may
// take for the clear to be claimed without playing it; see FightOnce. The
// margin is what lets a small dip in power still claim it.
constexpr double kSettledShare = 0.9;

// Fights one boss once and returns the playtime it took. A failed run pays
// nothing but still costs the time the player spent.
double FightOnce(GameState& state, const std::pair<std::string, int>& fight,
                 int level, int64_t power, double now, Climb& climb,
                 BossOutcome* result, bool rented_other = false) {
  const Boss& boss = state.bosses[fight.first];
  const BossDifficulty& difficulty = boss.difficulties(fight.second);
  BossLog& log = climb.bosses[FightKey(fight.first, fight.second)];
  if (log.attempts == 0) {
    log.label = absl::StrCat(difficulty.name(), " ", boss.name());
    log.boss = fight.first;
    log.difficulty = fight.second;
    log.unlock_level = difficulty.unlock_level();
    log.first_attempt_level = level;
  }
  ++log.attempts;
  // Buff costs are charged on entry and counted before reading meso for the
  // clear, since what a fight pays isn't what it cost.
  EnterFightWithBuffs(state, &climb.ledger.buffs);
  int64_t before_fight = state.character.meso();
  // A fight whose fastest clear, scaled by how the character's power has moved
  // since, comes in well under its clock is claimed rather than played: the
  // daily farm of a boss long outgrown was most of the days at the cap.
  const double expected = log.best_power > 0 && power > 0
                              ? log.best_seconds * log.best_power / power
                              : 0.0;
  const bool settled =
      !rented_other && log.clears > 0 && expected > 0.0 &&
      expected <= kSettledShare * difficulty.time_limit_seconds();
  BossOutcome outcome =
      settled ? ClaimBoss(state, fight.first, fight.second, expected)
              : FightBoss(state, fight.first, fight.second);
  climb.ledger.boss_clears +=
      std::max<int64_t>(0, state.character.meso() - before_fight);
  *result = outcome;
  log.best_done = std::max(log.best_done, 1.0 - outcome.left_at_clock);
  if (!outcome.won) {
    return outcome.seconds;
  }
  ++log.clears;
  if (climb.drop_tracker != nullptr) {
    climb.drop_tracker->Clear(fight.first, difficulty.name(), outcome.reward,
                              (now + outcome.seconds) / kDaySeconds);
  }
  if (log.first_clear_level == 0) {
    log.first_clear_level = level;
    log.first_clear_seconds = now + outcome.seconds;
  }
  if (!rented_other &&
      (log.best_seconds == 0.0 || outcome.seconds < log.best_seconds)) {
    log.best_seconds = outcome.seconds;
    log.best_power = power;
  }
  state.character.RecordBossClear(
      fight.first, difficulty.name(),
      kSimEpoch + static_cast<int64_t>(now + outcome.seconds));
  return outcome.seconds;
}

// After a fight: restore any boomed piece whose spare/tokens just dropped,
// then wear any remaining upgrades. What it paid waits for the next look's
// shopping, as a player spends once a session rather than after every boss.
void AfterFighting(Session& run) {
  run.shopper.RecoverWaiting(run.state);
  WearBestFromBag(run.state.character, /*empty_only=*/true);
  run.purse.Note(run.state.character);
}

// Fraction of a fight that must be left for the loser to give up for the day. A
// near miss is close enough to retry soon; a rout waits for something to
// change.
constexpr double kNearMiss = 0.25;

// How long to wait before retrying a near miss, and how much stronger the
// character must be for any loss to be worth retrying without waiting.
constexpr double kRetrySeconds = 30.0 * 60.0;

constexpr double kRetryPowerGain = 1.02;

// Whether this fight is worth attempting now: always, unless the last attempt
// lost. After a loss, only once something has changed: a level, kRetryPowerGain
// more damage, or, after a near miss, kRetrySeconds to rule out bad luck.
bool WorthATry(const Session& run, const BossRetry& fight, bool levelled,
               int64_t power, double yard_power, int sacred_power,
               int arcane_force) {
  if (fight.cleared_today) {
    return false;
  }
  if (!fight.lost) {
    return true;
  }
  if (levelled || power >= fight.power_at_last_try * kRetryPowerGain) {
    return true;
  }
  if ((fight.yard_power_at_last_try > 0.0 &&
       yard_power >= fight.yard_power_at_last_try * kRetryPowerGain) ||
      sacred_power > fight.sacred_at_last_try ||
      arcane_force > fight.arcane_at_last_try) {
    return true;
  }
  // Time alone is a reason only after a near miss. Retrying a rout every half
  // hour is something no player does, and since a loss uses the whole time
  // limit, it would be most of this sim's running time.
  return fight.near_miss && run.seconds >= fight.retry_at;
}

// Every fight open at this level, grouped by boss with the hardest difficulty
// first. Bosses come in the order they first unlocked, which is the order a
// player met them.
std::vector<std::pair<std::string, std::vector<int>>> OpenLadders(
    const GameState& state, int level) {
  std::vector<std::pair<std::string, std::vector<int>>> ladders;
  std::map<std::string, int> where;
  for (const std::pair<std::string, int>& open : UnlockedBosses(state, level)) {
    std::map<std::string, int>::iterator seen = where.find(open.first);
    if (seen == where.end()) {
      where[open.first] = static_cast<int>(ladders.size());
      ladders.push_back({open.first, {open.second}});
      continue;
    }
    ladders[seen->second].second.push_back(open.second);
  }
  // UnlockedBosses returns them easiest first, and the ladder is walked the
  // other way.
  for (std::pair<std::string, std::vector<int>>& ladder : ladders) {
    std::reverse(ladder.second.begin(), ladder.second.end());
  }
  return ladders;
}

// A clear locks the boss for the day at every difficulty, not just the one won:
// the lockout is per boss.
void CloseForToday(Session& run,
                   const std::pair<std::string, std::vector<int>>& boss) {
  for (int index : boss.second) {
    run.fights[FightKey(boss.first, index)].cleared_today = true;
  }
}

// Boss damage multiplier from toggling Other Consumables on against
// `difficulty`'s objective phase. Always restores the buff to off.
double OtherConsumablesMultiplier(GameState& state, HeldYardstick& held,
                                  const BossDifficulty& difficulty) {
  Yardstick fight_yard = held.For(state);
  if (fight_yard.strands.empty()) {
    return 1.0;
  }
  const int phase = BossObjectivePhase(state.mobs, difficulty);
  const Mob* toughest = nullptr;
  for (const Spawn& spawn : difficulty.phases(phase).spawns()) {
    std::map<std::string, Mob>::const_iterator it =
        state.mobs.find(spawn.mob());
    if (it == state.mobs.end()) {
      continue;
    }
    if (toughest == nullptr || it->second.max_hp() > toughest->max_hp()) {
      toughest = &it->second;
    }
  }
  if (toughest != nullptr) {
    fight_yard.target = *toughest;
  }
  DerivedStats off = DerivedStatsFor(state.character, state.skills, {}, {},
                                     Activity::kBossing);
  const double without =
      WorthOf(state, fight_yard, TotalEquipStats(state.character, off),
              PassiveOffenseFor(off));
  if (without <= 0.0) {
    return 1.0;
  }
  state.character.ToggleConsumable(CONSUMABLE_TYPE_OTHER_CONSUMABLES);
  DerivedStats on = DerivedStatsFor(state.character, state.skills, {}, {},
                                    Activity::kBossing);
  const double with =
      WorthOf(state, fight_yard, TotalEquipStats(state.character, on),
              PassiveOffenseFor(on));
  state.character.ToggleConsumable(CONSUMABLE_TYPE_OTHER_CONSUMABLES);
  return with / without;
}

// Whether Other Consumables is unlocked, unowned, and off,
// so a single fight may rent it on demand.
bool CanRentOtherConsumables(const GameState& state, int level,
                             const ConsumableInfo** info_out) {
  const ConsumableInfo* info =
      ConsumableInfoFor(CONSUMABLE_TYPE_OTHER_CONSUMABLES);
  if (info == nullptr || level < info->unlock_level ||
      state.character.ConsumableOwned(info->type) ||
      state.character.ConsumableActive(info->type)) {
    return false;
  }
  *info_out = info;
  return true;
}

// The Liberation, once it opens and until it is won: retried like any fight
// after a loss, and its weapon worn the moment it is paid. Returns the
// playtime it took.
double TryLiberation(Session& run, int level, bool levelled, int64_t power,
                     double yard_power, int sacred_power, int arcane_force) {
  GameState& state = run.state;
  if (level < kLiberationLevel || Liberated(state.character) ||
      GenesisWeaponFor(state) == nullptr) {
    return 0.0;
  }
  BossRetry& fight = run.fights[kLiberationKey];
  if (!WorthATry(run, fight, levelled, power, yard_power, sacred_power,
                 arcane_force)) {
    return 0.0;
  }
  fight.power_at_last_try = power;
  fight.yard_power_at_last_try = yard_power;
  fight.sacred_at_last_try = sacred_power;
  fight.arcane_at_last_try = arcane_force;
  BossLog& log = run.climb.bosses[kLiberationKey];
  if (log.attempts == 0) {
    log.label = std::string("Genesis ") + kLiberationName;
    log.boss = kLiberationKey;
    log.unlock_level = kLiberationLevel;
    log.first_attempt_level = level;
  }
  ++log.attempts;
  BossOutcome outcome = FightLiberation(state);
  double total_seconds = outcome.seconds;
  // If unowned Other Consumables is available and Liberation got past the
  // early missions (failing on Will, Lucid, or Verus Hilla), rent it once:
  // the Genesis Weapon is worth far more than the 10M entry cost.
  const ConsumableInfo* other = nullptr;
  if (!outcome.won && CanRentOtherConsumables(state, level, &other) &&
      state.character.meso() >= other->price &&
      outcome.left <= 3.0 / kLiberationMissionCount) {
    state.character.ToggleConsumable(other->type);
    run.climb.ledger.buffs.drained +=
        state.character.ChargeConsumable(other->type, 1);
    ++log.attempts;
    outcome = FightLiberation(state);
    state.character.ToggleConsumable(other->type);
    total_seconds += outcome.seconds;
  }
  log.best_done = std::max(log.best_done, 1.0 - outcome.left_at_clock);
  fight.lost = !outcome.won;
  fight.retry_at = run.seconds + total_seconds + kRetrySeconds;
  fight.near_miss = outcome.left <= kNearMiss;
  if (outcome.won) {
    ++log.clears;
    log.first_clear_level = level;
    log.first_clear_seconds = run.seconds + total_seconds;
    log.best_seconds = outcome.seconds;
    log.best_power = power;
    // Paid fresh into the bag, and worn over whatever weapon was: nothing of
    // its level is better.
    const InventoryInstance& bag = state.character.inventory();
    for (int i = bag.size() - 1; i >= 0; --i) {
      if (bag[i].prototype().lucky_item()) {
        state.character.Equip(i, kFarmGear);
        break;
      }
    }
  }
  return total_seconds;
}

// What a boss's drops are priced by, taken the first time a look needs it.
struct RentBasis {
  std::optional<DropBasis> drops;
  double drop_pct = 0.0;
};

// Whether renting `other` for one more try at `boss`'s difficulty `index` turns
// a loss that took off `done` of its HP into a clear worth the rent, over the
// best lower difficulty the climb has cleared.
bool RentPays(Session& run, RentBasis& rent, const ConsumableInfo& other,
              const std::pair<std::string, std::vector<int>>& boss, int index,
              double done) {
  const Boss& proto = run.state.bosses.at(boss.first);
  const BossDifficulty& difficulty = proto.difficulties(index);
  if (done <= 0.0 ||
      done * OtherConsumablesMultiplier(run.state, run.shopper.yardstick(),
                                        difficulty) <
          1.0) {
    return false;
  }
  if (!rent.drops.has_value()) {
    rent.drops = DropBasisFor(run.state, run.shopper.power_per_meso(),
                              run.shopper.yardstick(), /*by_tier=*/true);
    rent.drop_pct = DerivedStatsFor(run.state.character, run.state.skills, {},
                                    {}, Activity::kBossing, kDropGear)
                        .item_drop_pct;
  }
  double fallback = 0.0;
  for (int lower : boss.second) {
    if (lower >= index) {
      continue;
    }
    std::map<std::string, BossLog>::const_iterator log =
        run.climb.bosses.find(FightKey(boss.first, lower));
    if (log != run.climb.bosses.end() && log->second.clears > 0) {
      fallback = std::max(fallback,
                          BossPayout(run.state, *rent.drops,
                                     proto.difficulties(lower), rent.drop_pct));
    }
  }
  return BossPayout(run.state, *rent.drops, difficulty, rent.drop_pct) -
             fallback >
         static_cast<double>(other.price);
}

}  // namespace

bool TakeOnBosses(Session& run, int level, bool levelled) {
  if (run.seconds >= run.next_daily) {
    run.next_daily += kDaySeconds;
    for (std::pair<const std::string, BossRetry>& entry : run.fights) {
      entry.second.cleared_today = false;
      entry.second.recalled_today = false;
    }
  }
  const int64_t power = PowerNow(run.state);
  const double yard_power = run.shopper.Power(run.state);
  const int sacred_power = run.state.character.sacred_power();
  const int arcane_force = OwnedArcaneForce(
      run.state.character, run.state.skills, Activity::kBossing);
  double spent = 0.0;
  const ConsumableInfo* other = nullptr;
  const bool can_rent_other = CanRentOtherConsumables(run.state, level, &other);
  RentBasis rent;
  for (const std::pair<std::string, std::vector<int>>& boss :
       OpenLadders(run.state, level)) {
    if (spent >= kDaySeconds) {
      break;
    }
    for (int index : boss.second) {
      BossRetry& fight = run.fights[FightKey(boss.first, index)];
      if (!WorthATry(run, fight, levelled, power, yard_power, sacred_power,
                     arcane_force)) {
        continue;
      }
      fight.power_at_last_try = power;
      fight.yard_power_at_last_try = yard_power;
      fight.sacred_at_last_try = sacred_power;
      fight.arcane_at_last_try = arcane_force;
      BossOutcome outcome;
      spent += FightOnce(run.state, {boss.first, index}, level, power,
                         run.seconds + spent, run.climb, &outcome);
      if (!outcome.won && can_rent_other &&
          run.state.character.meso() >= other->price &&
          RentPays(run, rent, *other, boss, index,
                   1.0 - outcome.left_at_clock)) {
        run.state.character.ToggleConsumable(other->type);
        spent += FightOnce(run.state, {boss.first, index}, level, power,
                           run.seconds + spent, run.climb, &outcome,
                           /*rented_other=*/true);
        run.state.character.ToggleConsumable(other->type);
      }
      fight.lost = !outcome.won;
      if (outcome.won) {
        CloseForToday(run, boss);
        break;
      }
      fight.retry_at = run.seconds + spent + kRetrySeconds;
      fight.near_miss = outcome.left <= kNearMiss;
      if (fight.near_miss && !fight.recalled_today) {
        fight.recalled_today = true;
        run.next_look = std::min(run.next_look, fight.retry_at);
      }
    }
  }
  spent += TryLiberation(run, level, levelled, power, yard_power, sacred_power,
                         arcane_force);
  if (spent <= 0.0) {
    return false;
  }
  run.seconds += spent;
  AfterFighting(run);
  return true;
}

}  // namespace ms
