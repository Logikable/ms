/* Visual presentation state for a boss run: monster slots, their wandering
 * animation, and floating damage numbers.
 *
 * Kept separate from BossRun (which forward-declares BossArena) so headless
 * sims and non-UI callers neither pay for visual updates nor parse these types.
 */
#ifndef MS_SRC_COMBAT_BOSS_ARENA_H_
#define MS_SRC_COMBAT_BOSS_ARENA_H_

#include <cstdint>
#include <map>
#include <optional>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include "src/combat/damage_ledger.h"
#include "src/combat/encounter.h"
#include "src/combat/fight_authority.h"
#include "src/combat/fight_view.h"
#include "src/protos/boss.pb.h"

namespace ms {

// How long a dead monster's bar stays on screen. Its slot is never refilled,
// since the player saw it die there.
inline constexpr double kBossDeathHoldSeconds = 1.0;

// How long a stack of damage numbers stays on screen.
inline constexpr double kDamageStackSeconds = 0.9;
// How long each hit in a stack shows before the next replaces it. One frame of
// a boss fight, so a twelve-slash attack flashes through all twelve.
inline constexpr double kDamageStrikeSeconds = 0.03;
// Maximum stacks kept at once, so the list can't grow forever if drawing falls
// behind. The oldest are dropped first.
inline constexpr int kMaxDamageStacks = 64;
// Same limit for the local player's own damage writes, which are one per hit:
// one attack across ten bars makes a write per slash per bar.
inline constexpr int kMaxDamageWrites = 512;

// One damage number.
struct DamageNumber {
  int64_t damage = 0;
  bool crit = false;
};

// What one attack from one party member dealt to one monster, in order. Drawn
// bottom-up, so a cramped corner cuts off the top rather than the whole stack.
// Not used for the local player, whose numbers go into rows above the monster
// (see DamageWrite).
struct DamageStack {
  // The monster hit, by its slot's permanent ID.
  int mob_id = 0;
  // Who dealt it, as an index into the run's members. Never 0 (the local
  // player); other players' numbers are drawn dim.
  int owner = 0;
  // What dealt it. A monster holds at most one stack per player per source; a
  // new landing replaces that source's old stack.
  DamageSource source;
  std::vector<DamageNumber> lines;
  // Where each hit begins in `lines`: one entry for a single hit, twelve for
  // twelve slashes. Never empty while `lines` isn't. Drawers use StrikeAt.
  std::vector<int> strike_starts;
  // Seconds on screen, in real time: it is an animation, so game speed doesn't
  // apply.
  double age = 0.0;
  // The half-open range of `lines` showing at `age`. Each hit replaces the last
  // every kDamageStrikeSeconds, and the last one stays until the end.
  std::pair<int, int> StrikeAt(double age) const;
  // The most lines in any one hit. The drawer reserves this much space, so a
  // flashing stack doesn't change shape.
  int TallestStrike() const;

  // Which side of the bar to try first. Picked once when the stack is made;
  // picking per frame would make it jump around.
  int preference = 0;
};

// One hit of the local player's damage, written into the rows above the
// monster: line i goes to row i, counting up from the bar. A write owns rows,
// not a block, so a one-line attack after a fifteen-line one replaces only the
// bottom row and leaves the other fourteen.
struct DamageWrite {
  // The monster hit, by its slot's permanent ID.
  int mob_id = 0;
  std::vector<DamageNumber> lines;
  // Delay after the attack before this hit shows. Twelve slashes make twelve
  // writes at once, each kDamageStrikeSeconds after the last.
  double delay = 0.0;
  // Seconds since the attack landed, in real time: it is an animation, so game
  // speed doesn't apply.
  double age = 0.0;

  // Seconds this write has been showing; negative until its delay passes.
  double showing() const {
    return age - delay;
  }
  // Whether it's on screen: its delay has passed and it hasn't faded.
  bool live() const {
    return showing() >= 0.0 && showing() < kDamageStackSeconds;
  }
};

// One row of the numbers above a monster. Empty if nothing was written there or
// its number faded.
struct DamageRow {
  bool filled = false;
  DamageNumber number;
};

// The numbers above `mob_id`, row 0 nearest the bar. Each row shows the newest
// live write that reaches it, so a tall attack keeps its upper rows while
// shorter ones change below. As tall as the tallest live write; callers with
// less room draw what fits.
std::vector<DamageRow> DamageColumn(const std::vector<DamageWrite>& writes,
                                    int mob_id);

// One monster's bar. Created when the phase starts and never reused: a dead
// monster's slot fades and then empties, so the bars beside it never shift.
struct BossSlot {
  int id = 0;
  std::string name;
  // Its position. It starts where the phase spawned it and stays there, unless
  // it has a walk.
  int x = 0;
  int y = 0;
  // How it wanders. An unset walk means it stands still.
  ArenaWalk walk;
  // Drawn at twice the height and half again the width of a usual bar.
  bool giant = false;
  // The cells it covers, (x, y) being the bottom of its middle column.
  int width = 1;
  int height = 1;
  // Its spawn's mob, by data file stem, for a teleport landing beside it.
  std::string mob;
  // The cell it spawned on, which a home return takes it back to, and when the
  // next return is due.
  int home_x = 0;
  int home_y = 0;
  double next_home_at = 0.0;
  // The bars its HP is drawn as, the first emptied first; empty for one.
  std::vector<HpBarColor> hp_bars;
  // The phase zone it stands in (Spawn.zone); 0 for none.
  int zone = 0;
  // How many moves of its walk it has made; each new move follows from these.
  // Stored so each move costs one move's work instead of replaying thousands.
  int steps_taken = 0;
  // When the next move and the next dash or special are due, in run seconds.
  // Set from the walk when the slot is created, so a monster arriving in a
  // later phase follows the time already spent.
  double next_move_at = 0.0;
  double next_special_at = 0.0;
  // Cells left in the current dash, and its direction.
  int dash_left = 0;
  int dash_dx = 0;
  // Mid-fall: it drops a row per step until it is back on `ground_y`.
  bool falling = false;
  // Specials made so far, which the next wait and choice are drawn from.
  int specials_done = 0;
  // A jump: the row it left, and when it lands. Walking pauses until it lands,
  // so it always lands where it jumped from. A fall lands on `ground_y` too.
  bool airborne = false;
  int ground_y = 0;
  double next_jump_at = 0.0;
  double land_at = 0.0;
  double next_teleport_at = 0.0;
  // A bounce (ArenaWalk.bounce): the spawn's invulnerable window it flies in,
  // when the next starts, and while one runs, its heading, its next cell and
  // its end. It returns to `ground_y`.
  SpawnWindow bounce_window;
  double next_bounce_at = 0.0;
  bool bouncing = false;
  int bounce_dx = 0;
  int bounce_dy = 0;
  double bounce_step_at = 0.0;
  double bounce_end_at = 0.0;
  double hp_fraction = 0.0;
  // Its shield, as a fraction of its max HP, drawn past its HP.
  double shield_fraction = 0.0;
  // It can't be hit at all just now (Spawn.invulnerable or its entry), which
  // its frame shows in red. A guard only cuts hits, so it doesn't count.
  bool invulnerable = false;
  bool alive = true;
  // False once a dead bar's display time runs out. The slot stays in the list
  // as an empty gap.
  bool visible = true;
  // Seconds since this monster died, for how long its empty bar stays up.
  double dead_for = 0.0;
};

class BossArena {
 public:
  // Clears the previous phase's slots and party stacks. Local damage writes
  // are left to fade naturally across the transition.
  void ResetPhase();
  // Creates a bar for each monster in a new phase, at its spawn position.
  void FillSlots(const BossPhase* phase, const CombatParams& params,
                 const std::vector<MobStatus>& roster, double phase_began_at);
  // Updates the bars from the fight's mob list: living monsters keep their bar,
  // and dead ones start fading in place.
  void SyncSlots(double dt, const BossPhase* phase,
                 const std::vector<MobStatus>& roster,
                 const std::map<int, int>& slot_of_mob,
                 const std::vector<int>& slot_spawns, double fight_seconds,
                 double phase_began_at);
  // Sets the spots a fall or teleport may aim at: every present player's, as
  // the server last reported them in a party so each client aims identically.
  void SetHuntTargets(std::vector<int> targets);
  // Moves walking monsters to where they should be at `elapsed` fight seconds.
  void DriftSlots(const BossPhase& phase, double elapsed);
  // Ages every damage number on screen by `dt` and removes expired ones.
  void AgeDamageNumbers(double dt);
  // Turns the local player's latest damage lines into writes, one per hit per
  // monster.
  void RecordDamageWrites(const std::vector<DamageLine>& lines);
  // Records other players' damage stacks. Lines for a monster already absent
  // are dropped.
  void AddSharedStacks(const std::vector<SharedLine>& lines,
                       const std::vector<int>& member_of_player,
                       const std::vector<int>& mob_of_slot);

  // Every bar in the current phase, in spawn order.
  const std::vector<BossSlot>& slots() const {
    return slots_;
  }
  // Other players' damage numbers still on screen, oldest first.
  const std::vector<DamageStack>& damage_stacks() const {
    return damage_stacks_;
  }
  // The local player's damage numbers still on screen, oldest first.
  const std::vector<DamageWrite>& damage_writes() const {
    return damage_writes_;
  }

 private:
  void Replace(DamageStack stack);
  void DriftSlot(const BossPhase& phase, BossSlot& slot, double elapsed);
  static double NextMoveAt(const BossSlot& slot);
  void MoveSlot(const BossPhase& phase, BossSlot& slot);
  void StepSlot(const BossPhase& phase, BossSlot& slot);
  std::optional<ArenaSpot> HuntedSpot(const BossPhase& phase,
                                      const BossSlot& slot) const;
  bool DashSlot(const BossPhase& phase, BossSlot& slot);
  bool StartSpecial(const BossPhase& phase, BossSlot& slot);
  bool StartFall(const BossPhase& phase, BossSlot& slot);
  void FallSlot(const BossPhase& phase, BossSlot& slot);
  static double SpecialWait(const BossSlot& slot, int done);
  static double NextJumpAt(const BossSlot& slot);
  static void JumpSlot(BossSlot& slot);
  static double NextTeleportAt(const BossSlot& slot);
  static double NextBounceAt(const BossSlot& slot);
  void BounceSlot(const BossPhase& phase, BossSlot& slot);
  static double NextHomeAt(const BossSlot& slot);
  bool Free(const BossPhase& phase, const BossSlot& slot, int x, int y) const;
  void TeleportSlot(const BossPhase& phase, BossSlot& slot);

  std::vector<int> hunt_targets_;
  std::vector<BossSlot> slots_;
  std::vector<DamageStack> damage_stacks_;
  std::vector<DamageWrite> damage_writes_;
  // Chooses which side of a bar each party stack prefers. Kept isolated from
  // BossRun's placement RNG with the default seed so runs stay deterministic
  // and visual-only draws cannot affect combat placement.
  std::mt19937 visual_rng_;
};

}  // namespace ms

#endif  // MS_SRC_COMBAT_BOSS_ARENA_H_
