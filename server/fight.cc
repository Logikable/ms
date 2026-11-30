#include "server/fight.h"

#include <algorithm>
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "src/combat/boss/arena_spots.h"
#include "src/combat/boss/boss_timing.h"
#include "src/combat/boss/phase_rules.h"
#include "src/combat/boss/placement.h"
#include "src/combat/loot.h"
#include "src/protos/boss.pb.h"
#include "src/protos/mob.pb.h"
#include "src/spawn.h"

namespace ms {

PartyFight::PartyFight(std::string id, std::string boss_key, const Boss& boss,
                       int difficulty_index,
                       const std::map<std::string, Mob>& mobs,
                       const Party& party, const BossOptions& options)
    : id_(std::move(id)),
      boss_key_(std::move(boss_key)),
      boss_(&boss),
      difficulty_index_(difficulty_index),
      mobs_(&mobs),
      options_(options) {
  options_.clear_void_drops();
  for (const PartyMember& member : party.members()) {
    FightPlayer player;
    player.account_id = member.player().account_id();
    player.name = member.player().name();
    player.void_drops = member.player().boss_options().void_drops();
    players_.push_back(std::move(player));
  }
  share_count_ = static_cast<int>(players_.size());
  const BossDifficulty* chosen = difficulty();
  if (chosen == nullptr) {
    Finish(PartyFightState::kAbandoned);
    return;
  }
  phases_ = chosen->phases_size();
  seconds_left_ = chosen->time_limit_seconds();
  countdown_left_ = kBossCountdownSeconds;
  EnterPhase(0);
  if (hp_.empty()) {
    // The phase names no mob the catalog has, so there is nothing to fight.
    Finish(PartyFightState::kAbandoned);
  }
}

const BossDifficulty* PartyFight::difficulty() const {
  if (boss_ == nullptr || difficulty_index_ < 0 ||
      difficulty_index_ >= boss_->difficulties_size()) {
    return nullptr;
  }
  return &boss_->difficulties(difficulty_index_);
}

const BossPhase* PartyFight::current_phase() const {
  const BossDifficulty* chosen = difficulty();
  if (chosen == nullptr || phase_ < 0 || phase_ >= chosen->phases_size()) {
    return nullptr;
  }
  return &chosen->phases(phase_);
}

FightPlayer* PartyFight::Find(const std::string& account_id) {
  for (FightPlayer& player : players_) {
    if (player.account_id == account_id) {
      return &player;
    }
  }
  return nullptr;
}

void PartyFight::EnterPhase(int phase) {
  phase_ = phase;
  hp_.clear();
  max_hp_.clear();
  spawn_of_slot_.clear();
  const BossPhase* current = current_phase();
  if (current == nullptr) {
    return;
  }
  clock_cut_ += CutToPhaseClock(*current, seconds_left_);
  // Build the mob list the same way clients do, so slot numbers mean the same
  // mob on both ends.
  for (int index = 0; index < current->spawns_size(); ++index) {
    const Spawn& spawn = current->spawns(index);
    std::map<std::string, Mob>::const_iterator it = mobs_->find(spawn.mob());
    if (it == mobs_->end()) {
      continue;
    }
    for (int i = 0; i < SpawnCount(spawn); ++i) {
      max_hp_.push_back(it->second.max_hp());
      hp_.push_back(it->second.max_hp());
      spawn_of_slot_.push_back(index);
    }
  }
  hp_fractions_.assign(hp_.size(), 1.0);
  shields_.assign(hp_.size(), 0.0);
  shield_hp_.assign(hp_.size(), 0.0);
  shields_left_.assign(hp_.size(), 0.0);
  shields_until_ = FightSeconds();
  phase_began_at_ = shields_until_;
  guards_.assign(hp_.size(), GuardState());
  zones_alive_.clear();
  // Give each player their own spot, in party order. This assumes each phase
  // has at least as many spots as the party has members.
  int spots = current->player_spots_size();
  for (int i = 0; i < static_cast<int>(players_.size()); ++i) {
    players_[i].spot = spots > 0 ? std::min(i, spots - 1) : -1;
    players_[i].lines.clear();
  }
  PlaceAll(/*fresh=*/true);
}

std::vector<bool> PartyFight::SlotsAlive() const {
  std::vector<bool> alive;
  for (double hp : hp_) {
    alive.push_back(hp > 0.0);
  }
  return alive;
}

void PartyFight::PlaceAll(bool fresh) {
  const BossPhase* current = current_phase();
  if (current == nullptr ||
      current->placement() == ZONE_PLACEMENT_UNSPECIFIED) {
    return;
  }
  zones_alive_ = ZonesAlive(*current, spawn_of_slot_, SlotsAlive());
  std::vector<FightPlayer*> present;
  std::vector<int> zones;
  for (FightPlayer& player : players_) {
    if (player.present) {
      present.push_back(&player);
      zones.push_back(fresh ? 0 : ZoneOfSpot(*current, player.spot));
    }
  }
  std::vector<int> placed =
      PlacePlayers(current->placement(), zones_alive_, zones, rng_);
  // Who stays keeps their spot, so those moving pick around them.
  std::vector<int> taken;
  for (std::size_t i = 0; i < present.size(); ++i) {
    if (!fresh && placed[i] == zones[i]) {
      taken.push_back(present[i]->spot);
    }
  }
  for (std::size_t i = 0; i < present.size(); ++i) {
    if (!fresh && placed[i] == zones[i]) {
      continue;
    }
    int spot = FreeSpotInZone(*current, placed[i], taken);
    if (spot >= 0) {
      present[i]->spot = spot;
    }
    taken.push_back(present[i]->spot);
  }
  ++placements_;
}

void PartyFight::RunRules() {
  const BossPhase* current = current_phase();
  if (current == nullptr || !HasSlotRules(*current)) {
    return;
  }
  const double now = FightSeconds();
  std::vector<bool> alive = SlotsAlive();
  std::vector<double> gained =
      ShieldsBetween(*current, spawn_of_slot_, alive, shields_left_,
                     phase_began_at_, shields_until_, now);
  std::vector<bool> ending = SelfShieldsEnding(
      *current, spawn_of_slot_, phase_began_at_, shields_until_, now);
  shields_until_ = now;
  for (std::size_t slot = 0; slot < ending.size(); ++slot) {
    if (!ending[slot] || hp_[slot] <= 0.0) {
      continue;
    }
    if (!ShieldVanishes(*current, spawn_of_slot_, static_cast<int>(slot))) {
      hp_[slot] = std::min(max_hp_[slot], hp_[slot] + shield_hp_[slot]);
      hp_fractions_[slot] =
          max_hp_[slot] > 0.0 ? hp_[slot] / max_hp_[slot] : 0.0;
    }
    shield_hp_[slot] = 0.0;
    shields_left_[slot] = 0.0;
  }
  AdvanceGuards(*current, spawn_of_slot_, hp_fractions_, now, guards_);
  for (std::size_t slot = 0; slot < gained.size(); ++slot) {
    if (gained[slot] <= 0.0) {
      continue;
    }
    shields_[slot] += gained[slot];
    shield_hp_[slot] += gained[slot] * max_hp_[slot];
    shields_left_[slot] =
        max_hp_[slot] > 0.0 ? shield_hp_[slot] / max_hp_[slot] : 0.0;
  }
  if (current->placement() != ZONE_PLACEMENT_UNSPECIFIED &&
      ZonesAlive(*current, spawn_of_slot_, alive) != zones_alive_) {
    PlaceAll(/*fresh=*/false);
  }
}

bool PartyFight::AnyoneAlive() const {
  for (double hp : hp_) {
    if (hp > 0.0) {
      return true;
    }
  }
  return false;
}

bool PartyFight::over() const {
  switch (state_) {
    case PartyFightState::kWon:
    case PartyFightState::kTimedOut:
    case PartyFightState::kAbandoned:
      return true;
    default:
      return false;
  }
}

bool PartyFight::done() const {
  return over() && hold_left_ <= 0.0;
}

void PartyFight::Finish(PartyFightState outcome) {
  state_ = outcome;
  if (outcome == PartyFightState::kWon) {
    DealDrops();
  }
  // Skip the end pause for an abandoned fight. Nobody is left to see it, and
  // a drain should not wait on it.
  hold_left_ =
      outcome == PartyFightState::kAbandoned ? 0.0 : kBossEndHoldSeconds;
}

void PartyFight::DealDrops() {
  // A practice clear pays nothing. The server skips the roll itself rather
  // than relying on clients to discard what it deals.
  if (options_.practice()) {
    return;
  }
  const BossDifficulty* chosen = difficulty();
  std::vector<FightPlayer*> paid;
  std::vector<FightPlayer*> equip_paid;
  double best_drop_pct = 0.0;
  for (FightPlayer& player : players_) {
    if (player.present) {
      paid.push_back(&player);
      best_drop_pct = std::max(best_drop_pct, player.item_drop_pct);
      if (!player.void_drops) {
        equip_paid.push_back(&player);
      }
    }
  }
  if (chosen == nullptr || paid.empty()) {
    return;
  }
  for (const MobDrop& drop : chosen->drops()) {
    const std::vector<FightPlayer*>& takers =
        drop.has_equip() ? equip_paid : paid;
    if (takers.empty()) {
      continue;
    }
    // Everyone whose pity is due gets a copy of their own. The rest share one
    // roll at the party's best rate (the pity players' rates included), one
    // fight's roll where a map rolls each kill; BossDropRate decides how drop
    // rate affects each drop.
    const std::string key = drop.has_equip() ? drop.equip() : drop.item();
    std::vector<int64_t> won(takers.size());
    std::vector<size_t> rollers;
    for (size_t i = 0; i < takers.size(); ++i) {
      if (takers[i]->pity_due.count(key) > 0) {
        won[i] = 1;
      } else {
        rollers.push_back(i);
      }
    }
    if (!rollers.empty()) {
      int64_t rolled =
          RollDrops(BossDropRate(drop, best_drop_pct), DropRolls(drop), rng_);
      std::uniform_int_distribution<size_t> who(0, rollers.size() - 1);
      for (int64_t i = 0; i < rolled; ++i) {
        // Pick a player for each copy, so two copies can go to two players.
        ++won[rollers[who(rng_)]];
      }
    }
    for (size_t i = 0; i < takers.size(); ++i) {
      if (won[i] == 0) {
        continue;
      }
      FightAward& award = takers[i]->awards.emplace_back();
      if (drop.has_equip()) {
        award.set_equip(drop.equip());
      } else {
        award.set_item(drop.item());
      }
      award.set_count(won[i]);
    }
  }
}

void PartyFight::Hit(const std::string& account_id, int slot, double damage) {
  if (state_ != PartyFightState::kFighting || damage <= 0.0) {
    return;
  }
  if (slot < 0 || slot >= static_cast<int>(hp_.size())) {
    return;
  }
  FightPlayer* player = Find(account_id);
  if (player == nullptr || !player->present) {
    return;
  }
  // A client scales its own damage by its zone and crowd (SlotRules), so its
  // lines arrive as dealt; what the server alone can judge is applied here.
  const BossPhase* current = current_phase();
  double floor = 0.0;
  if (current != nullptr && HasSlotRules(*current)) {
    const Spawn& spawn = current->spawns(spawn_of_slot_[slot]);
    if (Invulnerable(spawn, FightSeconds(), phase_began_at_)) {
      return;
    }
    floor = std::min(
        hp_[slot],
        HpFloor(*current, spawn_of_slot_, SlotsAlive(), slot) * max_hp_[slot]);
  }
  const double soaked = std::min(shield_hp_[slot], damage);
  shield_hp_[slot] -= soaked;
  shields_left_[slot] =
      max_hp_[slot] > 0.0 ? shield_hp_[slot] / max_hp_[slot] : 0.0;
  hp_[slot] = std::max(floor, hp_[slot] - (damage - soaked));
  hp_fractions_[slot] = max_hp_[slot] > 0.0 ? hp_[slot] / max_hp_[slot] : 0.0;
  if (current != nullptr) {
    for (int other : HpPartners(*current, spawn_of_slot_, slot)) {
      hp_[other] = hp_[slot];
      hp_fractions_[other] = hp_fractions_[slot];
      shield_hp_[other] = shield_hp_[slot];
      shields_left_[other] = shields_left_[slot];
    }
    std::vector<bool> leaving =
        Vanishing(*current, spawn_of_slot_, hp_fractions_);
    for (std::size_t other = 0; other < leaving.size(); ++other) {
      if (leaving[other]) {
        hp_[other] = 0.0;
        hp_fractions_[other] = 0.0;
      }
    }
  }
}

void PartyFight::Report(const std::string& account_id,
                        const FightUpdate& update) {
  FightPlayer* player = Find(account_id);
  if (player == nullptr || !player->present) {
    return;
  }
  player->attack_name = update.attack_name();
  player->attack_fraction = update.attack_fraction();
  player->buff_count = update.buff_count();
  player->item_drop_pct = update.item_drop_pct();
  player->pity_due.clear();
  player->pity_due.insert(update.pity_due().begin(), update.pity_due().end());
  // Each report carries the full table, so take it even from a report that
  // crossed a phase change.
  if (update.breakdown_size() > 0) {
    player->breakdown.assign(update.breakdown().begin(),
                             update.breakdown().end());
  }
  if (update.placements() == placements_) {
    MoveTo(account_id, update.spot());
  }
  if (update.phase() != phase_) {
    // This report's slots refer to the previous phase's mobs, so its damage
    // would hit the wrong ones.
    return;
  }
  for (const FightDamage& line : update.lines()) {
    Hit(account_id, line.slot(), static_cast<double>(line.damage()));
    player->lines.push_back(line);
  }
}

void PartyFight::TakeLines() {
  for (FightPlayer& player : players_) {
    player.lines.clear();
  }
}

bool PartyFight::MoveTo(const std::string& account_id, int spot) {
  const BossPhase* current = current_phase();
  if (over() || current == nullptr || spot < 0 ||
      spot >= static_cast<int>(AllPlayerSpots(*current).size())) {
    return false;
  }
  std::vector<int> closed =
      ClosedSpots(*current, FightSeconds(),
                  PhaseGuardOpenedAt(*current, spawn_of_slot_, guards_));
  if (std::find(closed.begin(), closed.end(), spot) != closed.end()) {
    return false;
  }
  FightPlayer* moving = Find(account_id);
  if (moving == nullptr || !moving->present) {
    return false;
  }
  for (const FightPlayer& player : players_) {
    if (player.present && player.spot == spot &&
        player.account_id != account_id) {
      return false;
    }
  }
  moving->spot = spot;
  return true;
}

void PartyFight::Disconnect(const std::string& account_id) {
  FightPlayer* player = Find(account_id);
  if (player == nullptr) {
    return;
  }
  player->present = false;
  if (over()) {
    return;
  }
  for (const FightPlayer& other : players_) {
    if (other.present) {
      return;
    }
  }
  Finish(PartyFightState::kAbandoned);
}

double PartyFight::FightSeconds() const {
  const BossDifficulty* chosen = difficulty();
  if (chosen == nullptr) {
    return 0.0;
  }
  return std::max(0.0,
                  chosen->time_limit_seconds() - seconds_left_ - clock_cut_);
}

void PartyFight::DropFromClosedSpots() {
  const BossPhase* current = current_phase();
  if (current == nullptr) {
    return;
  }
  // Party order, which every client drops in too. A player who left holds no
  // spot.
  std::vector<int> standing;
  for (const FightPlayer& player : players_) {
    standing.push_back(player.present ? player.spot : -1);
  }
  standing = ms::DropFromClosedSpots(
      *current, FightSeconds(),
      PhaseGuardOpenedAt(*current, spawn_of_slot_, guards_), standing);
  for (std::size_t i = 0; i < players_.size(); ++i) {
    if (players_[i].present) {
      players_[i].spot = standing[i];
    }
  }
}

void PartyFight::RunPhase(double dt) {
  seconds_left_ = std::max(0.0, seconds_left_ - dt);
  RunRules();
  DropFromClosedSpots();
  if (AnyoneAlive()) {
    if (seconds_left_ <= 0.0) {
      Finish(PartyFightState::kTimedOut);
    }
    return;
  }
  if (phase_ + 1 >= phases_) {
    Finish(PartyFightState::kWon);
    return;
  }
  state_ = PartyFightState::kPhaseGap;
  hold_left_ = kBossPhaseGapSeconds;
}

void PartyFight::Advance(double elapsed_seconds) {
  if (done()) {
    return;
  }
  double dt = std::max(0.0, elapsed_seconds);
  if (state_ == PartyFightState::kCountdown) {
    countdown_left_ -= dt;
    if (countdown_left_ > 0.0) {
      return;
    }
    // Carry the overshoot into the fight, so a slow step does not cost the
    // party time.
    dt = -countdown_left_;
    countdown_left_ = 0.0;
    state_ = PartyFightState::kFighting;
  }
  switch (state_) {
    case PartyFightState::kFighting:
      RunPhase(dt);
      return;
    case PartyFightState::kPhaseGap:
      // The timer keeps running between phases, as in solo play.
      seconds_left_ = std::max(0.0, seconds_left_ - dt);
      hold_left_ -= dt;
      if (hold_left_ > 0.0) {
        return;
      }
      EnterPhase(phase_ + 1);
      if (hp_.empty()) {
        Finish(PartyFightState::kAbandoned);
        return;
      }
      state_ = PartyFightState::kFighting;
      RunPhase(-hold_left_);
      return;
    default:
      hold_left_ = std::max(0.0, hold_left_ - dt);
      return;
  }
}

std::vector<double> PartyFight::guard_next_at() const {
  const BossPhase* current = current_phase();
  if (current == nullptr) {
    return std::vector<double>(guards_.size(), -1.0);
  }
  return GuardNextStrikes(*current, spawn_of_slot_, guards_);
}

}  // namespace ms
