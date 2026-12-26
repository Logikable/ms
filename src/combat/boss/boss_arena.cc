#include "src/combat/boss/boss_arena.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include "src/combat/boss/arena_spots.h"
#include "src/combat/boss/phase_rules.h"

namespace ms {
namespace {

// A time later than any fight lasts, for events a slot never has.
constexpr double kNeverMoves = std::numeric_limits<double>::infinity();

// A pseudo-random number from a monster ID and a step count. The same inputs
// give the same result on every client, so nothing needs to be sent.
uint32_t Mixed(int id, int step) {
  uint32_t h = static_cast<uint32_t>(id) * 2654435761u +
               static_cast<uint32_t>(step) * 2246822519u;
  h ^= h >> 15;
  h *= 2654435761u;
  h ^= h >> 13;
  return h;
}

bool PlayerMayStand(const BossPhase& phase, int x, int y) {
  for (const ArenaSpot& spot : AllPlayerSpots(phase)) {
    if (spot.x() == x && spot.y() == y) {
      return true;
    }
  }
  return false;
}

// The columns [left, right) and rows a monster may move in.
struct Bounds {
  int left = 0;
  int right = 0;
  int height = 0;
};

// Whether a monster may stand on (x, y): inside its bounds, and not on a
// player spot.
bool MayEnter(const BossPhase& phase, int x, int y, const Bounds& bounds) {
  if (x < bounds.left || x >= bounds.right || y < 0 || y >= bounds.height) {
    return false;
  }
  return !PlayerMayStand(phase, x, y);
}

// Every cell one step of `walk` could move a monster at (x, y) to. Never its
// current cell, so a step always moves it, and never a player spot, since each
// cell holds one bar.
std::vector<ArenaSpot> WalkTargets(const BossPhase& phase,
                                   const ArenaWalk& walk, int x, int y,
                                   const Bounds& bounds) {
  std::vector<ArenaSpot> targets;
  std::vector<ArenaSpot> tried;
  if (walk.range() == ArenaWalk::RANGE_STEP ||
      walk.range() == ArenaWalk::RANGE_ROW_STEP) {
    // Sideways directions first, so a row-only walk just takes the first two.
    const int kSteps[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
    int sides = walk.range() == ArenaWalk::RANGE_ROW_STEP ? 2 : 4;
    for (int side = 0; side < sides; ++side) {
      ArenaSpot to;
      to.set_x(x + kSteps[side][0]);
      to.set_y(y + kSteps[side][1]);
      tried.push_back(to);
    }
  } else {
    for (int cell = bounds.left; cell < bounds.right; ++cell) {
      ArenaSpot to;
      to.set_x(cell);
      to.set_y(y);
      tried.push_back(to);
    }
  }
  for (const ArenaSpot& to : tried) {
    if ((to.x() == x && to.y() == y) ||
        !MayEnter(phase, to.x(), to.y(), bounds)) {
      continue;
    }
    targets.push_back(to);
  }
  return targets;
}

// Where a monster in `zone` may move: its room, or the whole arena.
Bounds BoundsOf(const BossPhase& phase, int zone) {
  ArenaSpot size = ArenaSize(phase);
  const ArenaRoom* room = RoomOf(phase, zone);
  if (room == nullptr) {
    return {0, size.x(), size.y()};
  }
  return {room->x(), room->x() + room->width(), size.y()};
}

bool MobInvulnerable(const BossPhase* phase,
                     const std::map<int, int>& slot_of_mob,
                     const std::vector<int>& slot_spawns, int mob_id,
                     double fight_seconds, double phase_began_at) {
  std::map<int, int>::const_iterator found = slot_of_mob.find(mob_id);
  if (phase == nullptr || found == slot_of_mob.end() ||
      found->second >= static_cast<int>(slot_spawns.size())) {
    return false;
  }
  int spawn = slot_spawns[found->second];
  return spawn >= 0 && spawn < phase->spawns_size() &&
         Invulnerable(phase->spawns(spawn), fight_seconds, phase_began_at);
}

}  // namespace

// The hit showing now: each lasts kDamageStrikeSeconds, and the last one stays
// for the rest of the stack's life.
std::pair<int, int> DamageStack::StrikeAt(double age) const {
  if (strike_starts.empty()) {
    return {0, static_cast<int>(lines.size())};
  }
  int last = static_cast<int>(strike_starts.size()) - 1;
  int at = std::clamp(static_cast<int>(age / kDamageStrikeSeconds), 0, last);
  int end = at == last ? static_cast<int>(lines.size()) : strike_starts[at + 1];
  return {strike_starts[at], end};
}

int DamageStack::TallestStrike() const {
  int tallest = 0;
  for (int i = 0; i < static_cast<int>(strike_starts.size()); ++i) {
    int end = i + 1 < static_cast<int>(strike_starts.size())
                  ? strike_starts[i + 1]
                  : static_cast<int>(lines.size());
    tallest = std::max(tallest, end - strike_starts[i]);
  }
  return strike_starts.empty() ? static_cast<int>(lines.size()) : tallest;
}

std::vector<DamageRow> DamageColumn(const std::vector<DamageWrite>& writes,
                                    int mob_id) {
  std::vector<DamageRow> rows;
  // How long ago each row was written, so a row keeps the newest number that
  // reached it rather than whichever came last in the list.
  std::vector<double> since;
  for (const DamageWrite& write : writes) {
    if (write.mob_id != mob_id || !write.live()) {
      continue;
    }
    if (write.lines.size() > rows.size()) {
      rows.resize(write.lines.size());
      since.resize(write.lines.size(), kDamageStackSeconds);
    }
    for (std::size_t row = 0; row < write.lines.size(); ++row) {
      if (rows[row].filled && write.showing() > since[row]) {
        continue;
      }
      rows[row] = {true, write.lines[row]};
      since[row] = write.showing();
    }
  }
  return rows;
}

void BossArena::ResetPhase() {
  slots_.clear();
  // Mob IDs are only valid within the encounter that assigned them.
  damage_stacks_.clear();
}

void BossArena::SetHuntTargets(std::vector<int> targets) {
  hunt_targets_ = std::move(targets);
}

void BossArena::AgeDamageNumbers(double dt) {
  std::vector<DamageStack> stacks;
  stacks.reserve(damage_stacks_.size());
  for (DamageStack& stack : damage_stacks_) {
    stack.age += dt;
    if (stack.age < kDamageStackSeconds) {
      stacks.push_back(std::move(stack));
    }
  }
  damage_stacks_ = std::move(stacks);
  std::vector<DamageWrite> writes;
  writes.reserve(damage_writes_.size());
  for (DamageWrite& write : damage_writes_) {
    write.age += dt;
    // A write whose delay hasn't passed yet still has its full life ahead.
    if (write.showing() < kDamageStackSeconds) {
      writes.push_back(std::move(write));
    }
  }
  damage_writes_ = std::move(writes);
}

void BossArena::Replace(DamageStack stack) {
  // Remove whatever this source last left here, however old: two stacks from
  // one source would look like one stack flickering.
  damage_stacks_.erase(
      std::remove_if(damage_stacks_.begin(), damage_stacks_.end(),
                     [&stack](const DamageStack& old) {
                       return old.mob_id == stack.mob_id &&
                              old.owner == stack.owner &&
                              old.source == stack.source;
                     }),
      damage_stacks_.end());
  damage_stacks_.push_back(std::move(stack));
}

void BossArena::RecordDamageWrites(const std::vector<DamageLine>& lines) {
  // Lines from one landing arrive together, and consecutive lines with the same
  // hit number make one write. No sorting needed; they stack up the screen in
  // landing order.
  for (std::size_t i = 0; i < lines.size();) {
    int event = lines[i].event;
    // Count hits here rather than reading them from the line: the delay depends
    // on how many hits of this landing came before.
    int strikes = 0;
    for (int strike = -1; i < lines.size() && lines[i].event == event; ++i) {
      if (lines[i].strike != strike) {
        strike = lines[i].strike;
        damage_writes_.push_back(
            {lines[i].mob_id, {}, strikes * kDamageStrikeSeconds, 0.0});
        ++strikes;
      }
      // Round up from zero: a line that landed shows at least 1.
      int64_t damage = std::max<int64_t>(
          1, static_cast<int64_t>(std::llround(lines[i].damage)));
      damage_writes_.back().lines.push_back({damage, lines[i].crit});
    }
  }
  if (static_cast<int>(damage_writes_.size()) > kMaxDamageWrites) {
    damage_writes_.erase(
        damage_writes_.begin(),
        damage_writes_.begin() +
            (static_cast<int>(damage_writes_.size()) - kMaxDamageWrites));
  }
}

void BossArena::AddSharedStacks(const std::vector<SharedLine>& lines,
                                const std::vector<int>& member_of_player,
                                const std::vector<int>& mob_of_slot) {
  std::uniform_int_distribution<int> side(0, 3);
  for (std::size_t i = 0; i < lines.size();) {
    const SharedLine& first = lines[i];
    DamageStack stack;
    stack.owner = first.owner >= 0 && first.owner < static_cast<int>(
                                                        member_of_player.size())
                      ? member_of_player[first.owner]
                      : 0;
    stack.source = first.source;
    stack.preference = side(visual_rng_);
    bool placed =
        first.slot >= 0 && first.slot < static_cast<int>(mob_of_slot.size());
    stack.mob_id = placed ? mob_of_slot[first.slot] : 0;
    int strike = -1;
    for (; i < lines.size() && lines[i].event == first.event &&
           lines[i].owner == first.owner && lines[i].slot == first.slot;
         ++i) {
      if (lines[i].strike != strike) {
        strike = lines[i].strike;
        stack.strike_starts.push_back(static_cast<int>(stack.lines.size()));
      }
      stack.lines.push_back({lines[i].damage, lines[i].crit});
    }
    // Drop stacks for a monster this client has already removed.
    if (placed && stack.owner > 0) {
      Replace(std::move(stack));
    }
  }
  if (static_cast<int>(damage_stacks_.size()) > kMaxDamageStacks) {
    damage_stacks_.erase(
        damage_stacks_.begin(),
        damage_stacks_.begin() +
            (static_cast<int>(damage_stacks_.size()) - kMaxDamageStacks));
  }
}

void BossArena::FillSlots(const BossPhase* phase, const CombatParams& params,
                          const std::vector<MobStatus>& roster,
                          double phase_began_at) {
  // A type's spots are handed out in mob-list order. Mobs of one type are
  // identical, so the order doesn't matter. A type with no spots stands at the
  // origin.
  std::vector<int> placed(params.types.size(), 0);
  for (const MobStatus& mob : roster) {
    const std::vector<ArenaSpot>& spots = params.types[mob.type].spots;
    int taken = placed[mob.type]++;
    ArenaSpot spot;
    if (taken < static_cast<int>(spots.size())) {
      spot = spots[taken];
    }
    BossSlot bar;
    bar.id = mob.id;
    bar.name = mob.name;
    bar.x = spot.x();
    bar.y = spot.y();
    bar.walk = params.types[mob.type].walk;
    bar.giant = params.types[mob.type].giant;
    bar.width = params.types[mob.type].width;
    bar.height = params.types[mob.type].height;
    bar.home_x = bar.x;
    bar.home_y = bar.y;
    bar.hp_bars = params.types[mob.type].hp_bars;
    int spawn = params.types[mob.type].spawn;
    if (phase != nullptr && spawn >= 0 && spawn < phase->spawns_size()) {
      bar.zone = phase->spawns(spawn).zone();
      bar.mob = phase->spawns(spawn).mob();
      if (bar.walk.has_bounce()) {
        bar.bounce_window = phase->spawns(spawn).invulnerable();
      }
    }
    // All timers count from the start of the fight, not the phase, so a monster
    // that appears later picks up its walk where the fight's time already is.
    bar.next_move_at = bar.walk.interval_ms() / 1000.0;
    bar.next_special_at = bar.walk.specials().max_interval_ms() > 0
                              ? SpecialWait(bar, 0)
                              : bar.walk.dash().interval_ms() / 1000.0;
    bar.next_jump_at = bar.walk.jump().interval_ms() / 1000.0;
    bar.next_teleport_at = bar.walk.teleport().interval_ms() / 1000.0;
    // From the phase, as GMS's walls rise from the start of theirs.
    bar.next_home_at = phase_began_at + bar.walk.home_interval_ms() / 1000.0;
    // As Invulnerable counts the window it flies in: one interval in.
    bar.next_bounce_at =
        phase_began_at + bar.bounce_window.interval_ms() / 1000.0;
    bar.ground_y = bar.y;
    bar.hp_fraction = mob.hp_fraction;
    slots_.push_back(std::move(bar));
  }
}

void BossArena::StepSlot(const BossPhase& phase, BossSlot& slot) {
  if (slot.walk.range() == ArenaWalk::RANGE_ABOVE_PLAYER ||
      slot.walk.range() == ArenaWalk::RANGE_OVER_PLAYER) {
    std::optional<ArenaSpot> hunted = HuntedSpot(phase, slot);
    if (!hunted) {
      return;
    }
    const int y = slot.walk.range() == ArenaWalk::RANGE_ABOVE_PLAYER
                      ? hunted->y() - 1
                      : slot.y;
    if (Free(phase, slot, hunted->x(), y)) {
      slot.x = hunted->x();
      slot.y = y;
    }
    return;
  }
  std::vector<ArenaSpot> targets;
  for (const ArenaSpot& to : WalkTargets(phase, slot.walk, slot.x, slot.y,
                                         BoundsOf(phase, slot.zone))) {
    if (Free(phase, slot, to.x(), to.y())) {
      targets.push_back(to);
    }
  }
  if (targets.empty()) {
    return;
  }
  // Pick the target from the step count instead of rolling, so every client
  // moves it the same way.
  const ArenaSpot& to =
      targets[Mixed(slot.id, slot.steps_taken) % targets.size()];
  slot.x = to.x();
  slot.y = to.y();
}

bool BossArena::DashSlot(const BossPhase& phase, BossSlot& slot) {
  int to = slot.x + slot.dash_dx;
  if (!Free(phase, slot, to, slot.y)) {
    return false;
  }
  slot.x = to;
  return true;
}

double BossArena::NextJumpAt(const BossSlot& slot) {
  if (slot.walk.jump().interval_ms() <= 0) {
    return kNeverMoves;
  }
  return slot.airborne ? slot.land_at : slot.next_jump_at;
}

void BossArena::JumpSlot(BossSlot& slot) {
  const ArenaJump& jump = slot.walk.jump();
  if (slot.airborne) {
    slot.y = slot.ground_y;
    slot.airborne = false;
    // Start a fresh interval from the landing: the step it missed while in the
    // air is skipped.
    slot.next_move_at = slot.land_at + slot.walk.interval_ms() / 1000.0;
    return;
  }
  slot.ground_y = slot.y;
  slot.y = jump.y();
  slot.airborne = true;
  slot.land_at = slot.next_jump_at + jump.hang_ms() / 1000.0;
  slot.next_jump_at += jump.interval_ms() / 1000.0;
}

double BossArena::NextTeleportAt(const BossSlot& slot) {
  if (slot.walk.teleport().interval_ms() <= 0) {
    return kNeverMoves;
  }
  return slot.next_teleport_at;
}

void BossArena::TeleportSlot(const BossPhase& phase, BossSlot& slot) {
  slot.next_teleport_at += slot.walk.teleport().interval_ms() / 1000.0;
  // Mid-dash, mid-fall, in the air or bouncing, it skips this one.
  if (slot.dash_left > 0 || slot.falling || slot.airborne || slot.bouncing) {
    return;
  }
  ++slot.steps_taken;
  const std::string& beside = slot.walk.teleport().beside();
  if (!beside.empty()) {
    for (const BossSlot& other : slots_) {
      if (other.id == slot.id || other.mob != beside || !other.alive) {
        continue;
      }
      // The free column nearest it, either side first by the step count.
      int side = Mixed(slot.id, slot.steps_taken) % 2 == 0 ? 1 : -1;
      for (int d = 1; d < ArenaSize(phase).x(); ++d) {
        for (int x : {other.x + side * d, other.x - side * d}) {
          if (Free(phase, slot, x, slot.y)) {
            slot.x = x;
            return;
          }
        }
      }
      return;
    }
    return;
  }
  std::optional<ArenaSpot> hunted = HuntedSpot(phase, slot);
  if (hunted && Free(phase, slot, hunted->x(), slot.y)) {
    slot.x = hunted->x();
  }
}

double BossArena::NextBounceAt(const BossSlot& slot) {
  if (slot.bouncing) {
    return std::min(slot.bounce_step_at, slot.bounce_end_at);
  }
  const SpawnWindow& window = slot.bounce_window;
  if (window.interval_ms() <= 0 || window.open_ms() <= 0 ||
      slot.walk.bounce().step_ms() <= 0) {
    return kNeverMoves;
  }
  return slot.next_bounce_at;
}

void BossArena::BounceSlot(const BossPhase& phase, BossSlot& slot) {
  const double step = slot.walk.bounce().step_ms() / 1000.0;
  if (!slot.bouncing) {
    const double start = slot.next_bounce_at;
    slot.next_bounce_at += slot.bounce_window.interval_ms() / 1000.0;
    // Whatever it was doing ends, on the row it walks.
    if (slot.falling || slot.airborne) {
      slot.y = slot.ground_y;
    }
    slot.falling = false;
    slot.airborne = false;
    slot.dash_left = 0;
    slot.ground_y = slot.y;
    slot.bouncing = true;
    slot.bounce_end_at = start + slot.bounce_window.open_ms() / 1000.0;
    slot.bounce_step_at = start + step;
    slot.bounce_dx = Mixed(slot.id, ++slot.steps_taken) % 2 == 0 ? 1 : -1;
    slot.bounce_dy = -1;
    return;
  }
  if (slot.bounce_step_at >= slot.bounce_end_at) {
    slot.bouncing = false;
    slot.y = slot.ground_y;
    if (!Free(phase, slot, slot.x, slot.y)) {
      slot.x = slot.home_x;
    }
    // The beats it missed in the air are skipped, as after a jump.
    slot.next_move_at = slot.bounce_end_at + slot.walk.interval_ms() / 1000.0;
    slot.next_special_at = std::max(slot.next_special_at, slot.next_move_at);
    return;
  }
  slot.bounce_step_at += step;
  const Bounds bounds = BoundsOf(phase, slot.zone);
  auto inside = [&](int x, int y) {
    return y >= 0 && y <= slot.ground_y && Free(phase, slot, x, y);
  };
  if (!inside(slot.x + slot.bounce_dx, slot.y) ||
      slot.x + slot.bounce_dx < bounds.left ||
      slot.x + slot.bounce_dx >= bounds.right) {
    slot.bounce_dx = -slot.bounce_dx;
  }
  if (!inside(slot.x, slot.y + slot.bounce_dy)) {
    slot.bounce_dy = -slot.bounce_dy;
  }
  const int x = slot.x + slot.bounce_dx;
  const int y = slot.y + slot.bounce_dy;
  if (inside(x, y)) {
    slot.x = x;
    slot.y = y;
  }
}

double BossArena::NextHomeAt(const BossSlot& slot) {
  return slot.walk.home_interval_ms() > 0 ? slot.next_home_at : kNeverMoves;
}

bool BossArena::Free(const BossPhase& phase, const BossSlot& slot, int x,
                     int y) const {
  const Bounds bounds = BoundsOf(phase, slot.zone);
  const int left = x - (slot.width - 1) / 2;
  const int top = y - slot.height + 1;
  for (int cx = left; cx < left + slot.width; ++cx) {
    for (int cy = top; cy <= y; ++cy) {
      if (!MayEnter(phase, cx, cy, bounds)) {
        return false;
      }
    }
  }
  // Bars of one cell may cross, as they always have; a sized one blocks.
  const bool sized = slot.width > 1 || slot.height > 1;
  for (const BossSlot& other : slots_) {
    if (other.id == slot.id || !other.alive ||
        (!sized && other.width == 1 && other.height == 1)) {
      continue;
    }
    // A column apart at least, since a bar is wider than its column and two
    // side by side would be drawn over each other.
    const int other_left = other.x - (other.width - 1) / 2 - 1;
    const int other_top = other.y - other.height + 1;
    if (left < other_left + other.width + 2 && other_left < left + slot.width &&
        top <= other.y && other_top <= y) {
      return false;
    }
  }
  return true;
}

double BossArena::NextMoveAt(const BossSlot& slot) {
  bool specials = slot.walk.specials().max_interval_ms() > 0 ||
                  slot.walk.dash().interval_ms() > 0;
  if (slot.dash_left > 0 || slot.falling) {
    return slot.next_move_at;
  }
  // One that only dashes, as GMS's Black Mage knights do, moves on its dashes.
  if (slot.walk.interval_ms() <= 0) {
    return specials ? slot.next_special_at : kNeverMoves;
  }
  return specials ? std::min(slot.next_move_at, slot.next_special_at)
                  : slot.next_move_at;
}

double BossArena::SpecialWait(const BossSlot& slot, int done) {
  const ArenaSpecials& specials = slot.walk.specials();
  int spread =
      std::max(0, specials.max_interval_ms() - specials.min_interval_ms());
  // Negative steps, so these draws never repeat one a step has used.
  uint32_t drawn = Mixed(slot.id, -1 - 2 * done) % (spread + 1);
  return (specials.min_interval_ms() + static_cast<int>(drawn)) / 1000.0;
}

bool BossArena::StartSpecial(const BossPhase& phase, BossSlot& slot) {
  slot.next_move_at = slot.next_special_at;
  bool fall = false;
  if (slot.walk.specials().max_interval_ms() > 0) {
    ++slot.specials_done;
    slot.next_special_at += SpecialWait(slot, slot.specials_done);
    bool can_dash = slot.walk.has_dash();
    bool can_fall = slot.walk.specials().has_fall();
    fall = can_fall &&
           (!can_dash || Mixed(slot.id, -2 * slot.specials_done) % 2 == 0);
  } else {
    slot.next_special_at += slot.walk.dash().interval_ms() / 1000.0;
  }
  if (fall && StartFall(phase, slot)) {
    return true;
  }
  if (!slot.walk.has_dash()) {
    return false;
  }
  slot.dash_left = std::max(1, slot.walk.dash().cells());
  slot.dash_dx = Mixed(slot.id, slot.steps_taken) % 2 == 0 ? 1 : -1;
  // If already against that wall, turn around instead of standing still for
  // the whole dash.
  if (!Free(phase, slot, slot.x + slot.dash_dx, slot.y)) {
    slot.dash_dx = -slot.dash_dx;
  }
  return false;
}

std::optional<ArenaSpot> BossArena::HuntedSpot(const BossPhase& phase,
                                               const BossSlot& slot) const {
  if (hunt_targets_.empty()) {
    return std::nullopt;
  }
  std::vector<ArenaSpot> spots = AllPlayerSpots(phase);
  // Only players it can see: in a room, those in the same room.
  const Bounds bounds = BoundsOf(phase, slot.zone);
  std::vector<int> seen;
  for (int target : hunt_targets_) {
    if (target >= 0 && target < static_cast<int>(spots.size()) &&
        spots[target].x() >= bounds.left && spots[target].x() < bounds.right) {
      seen.push_back(target);
    }
  }
  if (seen.empty()) {
    return std::nullopt;
  }
  return spots[seen[Mixed(slot.id, slot.steps_taken) % seen.size()]];
}

bool BossArena::StartFall(const BossPhase& phase, BossSlot& slot) {
  std::optional<ArenaSpot> hunted = HuntedSpot(phase, slot);
  if (!hunted || !MayEnter(phase, hunted->x(), 0, BoundsOf(phase, slot.zone))) {
    return false;
  }
  slot.ground_y = slot.y;
  slot.x = hunted->x();
  slot.y = 0;
  slot.falling = slot.y < slot.ground_y;
  return true;
}

void BossArena::FallSlot(const BossPhase& phase, BossSlot& slot) {
  if (MayEnter(phase, slot.x, slot.y + 1, BoundsOf(phase, slot.zone))) {
    ++slot.y;
  }
  slot.falling = slot.y < slot.ground_y && MayEnter(phase, slot.x, slot.y + 1,
                                                    BoundsOf(phase, slot.zone));
}

void BossArena::MoveSlot(const BossPhase& phase, BossSlot& slot) {
  ++slot.steps_taken;
  // With no ordinary step, the move due is the special.
  if (slot.walk.interval_ms() <= 0 && slot.dash_left == 0 && !slot.falling) {
    slot.next_move_at = std::max(slot.next_move_at, slot.next_special_at);
  }
  // A special that is due replaces the next step, and starts from when it was
  // due rather than when the step was.
  bool specials = slot.walk.specials().max_interval_ms() > 0 ||
                  slot.walk.dash().interval_ms() > 0;
  if (specials && slot.dash_left == 0 && !slot.falling &&
      slot.next_special_at <= slot.next_move_at && StartSpecial(phase, slot)) {
    // A fall's first move is its appearance on the top row.
    slot.next_move_at += (slot.falling ? slot.walk.specials().fall().step_ms()
                                       : slot.walk.interval_ms()) /
                         1000.0;
    return;
  }
  if (slot.falling) {
    FallSlot(phase, slot);
  } else if (slot.dash_left > 0) {
    --slot.dash_left;
    if (!DashSlot(phase, slot)) {
      slot.dash_left = 0;  // stopped at the wall; the dash ends
    }
  } else {
    StepSlot(phase, slot);
  }
  int wait = slot.falling         ? slot.walk.specials().fall().step_ms()
             : slot.dash_left > 0 ? slot.walk.dash().step_ms()
                                  : slot.walk.interval_ms();
  slot.next_move_at += wait / 1000.0;
}

void BossArena::DriftSlot(const BossPhase& phase, BossSlot& slot,
                          double elapsed) {
  while (true) {
    // Nothing walks while in the air or bouncing.
    double move =
        slot.airborne || slot.bouncing ? kNeverMoves : NextMoveAt(slot);
    double jump = slot.bouncing ? kNeverMoves : NextJumpAt(slot);
    double teleport = NextTeleportAt(slot);
    double home = slot.bouncing ? kNeverMoves : NextHomeAt(slot);
    double bounce = NextBounceAt(slot);
    if (std::min({move, jump, teleport, home, bounce}) > elapsed) {
      return;
    }
    if (bounce <= std::min({move, jump, teleport, home})) {
      BounceSlot(phase, slot);
    } else if (home <= std::min({move, jump, teleport})) {
      // Whatever it was doing ends there.
      slot.next_home_at += slot.walk.home_interval_ms() / 1000.0;
      slot.x = slot.home_x;
      slot.y = slot.home_y;
      slot.dash_left = 0;
    } else if (teleport < std::min(move, jump)) {
      TeleportSlot(phase, slot);
    } else if (jump <= move) {
      JumpSlot(slot);
    } else {
      MoveSlot(phase, slot);
    }
  }
}

void BossArena::DriftSlots(const BossPhase& phase, double elapsed) {
  for (BossSlot& slot : slots_) {
    if (slot.walk.interval_ms() <= 0 && slot.walk.jump().interval_ms() <= 0 &&
        slot.walk.teleport().interval_ms() <= 0 &&
        slot.walk.dash().interval_ms() <= 0 &&
        slot.walk.home_interval_ms() <= 0 && !slot.walk.has_bounce()) {
      continue;
    }
    DriftSlot(phase, slot, elapsed);
  }
}

void BossArena::SyncSlots(double dt, const BossPhase* phase,
                          const std::vector<MobStatus>& roster,
                          const std::map<int, int>& slot_of_mob,
                          const std::vector<int>& slot_spawns,
                          double fight_seconds, double phase_began_at) {
  for (BossSlot& slot : slots_) {
    std::vector<MobStatus>::const_iterator it =
        std::find_if(roster.begin(), roster.end(),
                     [&slot](const MobStatus& m) { return m.id == slot.id; });
    if (it != roster.end()) {
      slot.hp_fraction = it->hp_fraction;
      slot.shield_fraction = it->shield_fraction;
      slot.invulnerable =
          MobInvulnerable(phase, slot_of_mob, slot_spawns, slot.id,
                          fight_seconds, phase_began_at);
      // A monster can come back: see TakeShields.
      slot.alive = true;
      slot.visible = true;
      slot.dead_for = 0.0;
      continue;
    }
    if (slot.alive) {
      // Just died: the empty bar stays up briefly before the slot goes dark.
      slot.alive = false;
      slot.hp_fraction = 0.0;
      slot.shield_fraction = 0.0;
      slot.invulnerable = false;
      slot.dead_for = 0.0;
    }
    slot.dead_for += dt;
    slot.visible = slot.dead_for < kBossDeathHoldSeconds;
  }
}

}  // namespace ms
