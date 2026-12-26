/* One attempt at a boss: its phases in order, the time limit, and the pauses
 * between phases.
 *
 * The fight uses the same CombatSim as farming, so bosses get the same damage
 * model, skill choice and buffs; only the encounter differs. Nothing respawns,
 * nothing hits back, and it runs in real time. See ComputeBossParams.
 *
 * A run keeps no game state of its own. It reads the character from the
 * GameState it is stepped with and pays through the same reward code as
 * farming, so boss rewards stay consistent with mob rewards.
 */
#ifndef MS_SRC_COMBAT_BOSS_RUN_H_
#define MS_SRC_COMBAT_BOSS_RUN_H_

#include <cstdint>
#include <map>
#include <memory>
#include <random>
#include <string>
#include <string_view>
#include <vector>

#include "src/combat/boss/arena_spots.h"
#include "src/combat/boss/boss_timing.h"
#include "src/combat/boss/phase_rules.h"
#include "src/combat/boss/placement.h"
#include "src/combat/constants.h"
#include "src/combat/damage_breakdown.h"
#include "src/combat/encounter.h"
#include "src/combat/fight.h"
#include "src/combat/fight_authority.h"
#include "src/game_state.h"
#include "src/protos/boss.pb.h"
#include "src/protos/boss_options.pb.h"

namespace ms {

class BossArena;

// One line of a clear's reward: an item's display name and how many reached the
// bag.
struct BossRewardItem {
  std::string name;
  int64_t count = 0;
  // From DropIsPrize: gear, a token, a box or a scroll. The reward card lists
  // these separately from the regular clear rewards.
  bool prize = false;
  // The table's drop rate for it, before any drop rate bonus. The card sorts by
  // this, so the rarest drop is listed first in its group.
  double chance = 0.0;
};

// What a cleared fight actually paid, not what the table offers. A drop can
// miss its roll, and a full bag can lose one that hit.
struct BossReward {
  int64_t meso = 0;
  int64_t exp = 0;
  // Only paid by bosses with a daily or weekly limit. A boss the player can
  // fight as often as they like doesn't give it.
  int64_t honor = 0;
  int64_t sol_erda_energy = 0;
  std::vector<BossRewardItem> items;
  // Skills this clear opened, by display name: only a first clear of the boss
  // opens any. See Skill.unlock_boss.
  std::vector<std::string> skills;
  // Noblesse SP this clear earned: only a first solo clear of a difficulty
  // earns any, and beating one first pays for those below it too.
  int noblesse_sp = 0;
  // The item drop rate the drops were rolled at, 2.5 for +250%.
  double item_drop_pct = 0.0;
};

// One player in a fight as the arena draws them: where they stand and what they
// are charging. Players whose client has disconnected aren't included.
struct FightMember {
  // Empty for the local player, who is always first.
  std::string name;
  // Which of the phase's player spots they stand on, or -1 if the phase has
  // none.
  int spot = -1;
  std::string attack_name;
  double attack_fraction = 0.0;
  // Number of active buffs.
  int buff_count = 0;
};

// How much of a boss run's presentation and per-hit recording to maintain.
enum class BossRunMode {
  // Arena slots, floating damage numbers, and per-hit damage-line recording.
  kVisual,
  // No arena slots or floating damage numbers; still records damage lines for
  // breakdown() (and outgoing party damage when an authority is attached).
  kHeadlessWithBreakdown,
  // No arena slots, no floating damage numbers, and no solo damage-line
  // recording. Party runs still record damage lines so the server receives
  // them.
  kHeadless,
};

class BossRun {
 public:
  // `boss` and `authority` must outlive the run. An invalid `difficulty_index`
  // makes a run that is already over. A null `authority` means a solo fight
  // that tracks its own phases, timer and monster HP. A practice run pays
  // nothing, and the caller doesn't record a clear for it. A solo run with
  // `void_drops` rolls no equips; a party's server deals around them itself.
  BossRun(std::string boss_key, const Boss& boss, int difficulty_index,
          FightAuthority* authority = nullptr,
          const BossOptions& options = BossOptions(),
          BossRunMode mode = BossRunMode::kVisual);
  ~BossRun();

  // Makes this run mission `index` of the `count` the Liberation fights: under
  // `rules`, titled with its place in the run, and paying nothing, since the
  // Liberation pays once at its end. Call before the first Advance.
  void MakeMission(const MissionRules& rules, int index, int count);

  // Advances the run by `elapsed_seconds` of real time, paying the character
  // for anything that died. Does nothing once the run is finished.
  void Advance(GameState& state, double elapsed_seconds);
  // Ends the run as a clear in `seconds` without playing it, paying what a won
  // fight pays. For a sim that has already settled the outcome; a solo run
  // only. Does nothing once the run has ended, won or lost.
  void ClaimClear(GameState& state, double seconds);
  // Gives up the run. The screen returns immediately instead of pausing, since
  // the player chose to leave. A run already won or timed out keeps its result
  // and only skips the end pause: a win has paid, so it must count as a clear.
  void Abort();
  // Moves the player one spot in the pressed direction. Does nothing once the
  // fight is over, or if the phase has nowhere else to stand.
  void MovePlayer(int dx, int dy);
  // The spot that press would move the player to, or -1 if it would do
  // nothing. The arena marks these, so the player sees where each arrow goes.
  int move_target(int dx, int dy) const;

  BossRunState state() const {
    return state_;
  }
  // True once the run has finished and its end pause has passed: time for the
  // screen to return.
  bool done() const;
  // True if every phase was cleared, even during the end pause.
  bool won() const {
    return state_ == BossRunState::kWon;
  }
  // The fight's name, e.g. "Normal Zakum".
  const std::string& title() const {
    return title_;
  }
  // Whether this is a practice run, which pays nothing and uses no clear. The
  // caller checks this before recording a clear.
  bool practice() const {
    return options_.practice();
  }
  // Whether this is one of the Liberation's missions; see MakeMission.
  bool mission() const {
    return mission_;
  }
  // The boss's name without the difficulty, used in the prompt when leaving.
  const std::string& boss_name() const {
    return boss_name_;
  }
  // The current phase, starting from 1.
  int phase() const {
    return phase_ + 1;
  }
  // This phase's music track, or the last one a phase set: a phase without one
  // keeps the previous track playing.
  std::string_view bgm() const;
  int phase_count() const {
    return phases_;
  }
  // What the fight paid. Empty until it is won.
  const BossReward& reward() const {
    return reward_;
  }
  // How long the clear took, from the end of the countdown to the last
  // monster's death, including phase gaps. 0 until it is won.
  double clear_seconds() const {
    return clear_seconds_;
  }
  // This player's damage by skill, and the seconds of actual fighting it covers
  // (excluding the countdown and phase gaps).
  const DamageBreakdown& breakdown() const {
    return breakdown_;
  }
  // Every player's rows, this player's first with no name. Other players' rows
  // arrive when a party fight ends, as each last reported them.
  std::vector<PlayerBreakdown> breakdowns() const;
  // The current phase's remaining HP as a fraction of its starting total. Every
  // monster in the phase counts, so eight arms at half HP reads 50%.
  double phase_hp_fraction() const {
    return phase_hp_fraction_;
  }
  // The phase's shields on the same scale, drawn past its HP.
  double phase_shield_fraction() const {
    return phase_shield_fraction_;
  }
  // What the screen's top bar shows: the phase, or in a phase with a spawn
  // whose bar is cut (Spawn.hp_dividers, Kaling's 25/50/75%), that spawn
  // alone with its cuts, as the client's phase3HpBar does.
  double heading_hp_fraction() const {
    return heading_hp_fraction_;
  }
  double heading_shield_fraction() const {
    return heading_shield_fraction_;
  }
  const std::vector<int>& heading_dividers() const {
    return heading_dividers_;
  }
  // Seconds left on the fight's timer. Starts when the countdown ends and stops
  // when the fight does.
  double seconds_left() const {
    return seconds_left_;
  }
  // Seconds since the countdown ended, phase gaps included. Not the time limit
  // less seconds_left(): a phase with its own clock cuts that.
  double FightSeconds() const;
  // Seconds left in the countdown before the fight starts. 0 once it has
  // started.
  double countdown_left() const {
    return countdown_left_;
  }
  // Time since the run started, countdown included. For arena animations that
  // don't depend on the fight.
  double elapsed_seconds() const {
    return elapsed_seconds_;
  }
  // The form the current phase is in, by the seconds since it began, or null
  // for a phase without forms.
  const PhaseForm* current_form() const;
  // Whether the current phase is drawn black on white (BossPhase.white_arena).
  bool white_arena() const;
  // Visual arena state (slots, wandering animation, floating damage numbers),
  // or null when running in a headless mode.
  const BossArena* arena() const {
    return arena_.get();
  }
  // Everyone in the fight, local player first. Just one for a solo fight.
  const std::vector<FightMember>& members() const {
    return members_;
  }
  // How many ways the reward is split: everyone in the fight when it began, or
  // 1 for a solo fight.
  int share_count() const {
    return share_count_;
  }
  // Where the player has moved to in this phase, and the arena's size in cells.
  // If the phase doesn't set a size, it is measured from the spots, with no
  // margin.
  ArenaSpot player_spot() const;
  // Every spot the player can stand on this phase, including their current one,
  // open or closed. Empty if the phase has none.
  std::vector<ArenaSpot> player_spots() const;
  // Whether spot `index` of player_spots() can be stood on now. A timed spot
  // is drawn only while it is open.
  bool spot_open(int index) const;
  // The part of the arena this player sees: from column view_left(),
  // arena_width() wide. All of it, unless they stand in a room of their own.
  int view_left() const;
  int arena_width() const;
  int arena_height() const;
  // The attack being charged and its progress, for the player's charge bar.
  const std::string& attack_name() const {
    return sim_.view().attack_name;
  }
  double attack_fraction() const {
    return sim_.view().attack_fraction;
  }

 private:
  const BossDifficulty* difficulty() const;
  // The damage table for the current phase, rebuilt only when an input changes.
  // See params_. A sealed mission dresses the character for the build, hence
  // the mutable state.
  const CombatParams& PhaseParams(GameState& state);
  // The current phase, or null once the run is over.
  const BossPhase* current_phase() const;
  // The room this player stands in, or null.
  const ArenaRoom* SelfRoom() const;
  // Sends this player to the zone the phase's placement gives them, if it
  // moved them. Solo runs only; a party's server places everyone.
  void PlaceSelf();
  // Puts this player on `spot`. Into another room it takes the phase gap's
  // pause first, standing where they were: the walk between rooms.
  void MoveSelf(int spot);
  // Counts down a walk between rooms, arriving when it ends.
  void WalkBetweenRooms(double dt);
  // Records the local player's latest damage into the breakdown and, in a party
  // fight, the outgoing damage list, then forwards the lines to `arena_`.
  void CollectDamageLines();
  // Builds the slot-index maps, guard state, and shield clocks for a new phase.
  void InitPhaseSlots(const CombatParams& params);
  // Brings in a new phase's monsters and their bars before its first step, so
  // that step's choices see the phase's rules. Does nothing mid-phase.
  void FillBeforeTheStep(const CombatParams& params);
  // Syncs visual monster bars with the sim roster when `arena_` is active.
  void SyncArena(double dt);
  // Hands the sim this step's phase rules: who this player reaches, what each
  // monster takes and holds at, and in a solo run the shields due since the
  // last step. Does nothing for a phase without rules.
  void ApplyPhaseRules(const CombatParams& params);
  // Takes out the monsters whose Spawn.vanish has come. Solo only: a party's
  // server zeroes their HP and says so.
  void RemoveVanished(const CombatParams& params);
  // Adds the shields the server gave since the last step, bringing back a
  // monster this client reaped that the server says a shield saved.
  void TakeShields(const CombatParams& params, const SharedFight& shared);
  // Whether each slot's monster still stands, by the sim's roster.
  std::vector<bool> SlotsAlive() const;
  // Each slot's HP and shield, as fractions of max HP, by the sim's roster; 0
  // for a dead one.
  std::vector<double> SlotHpFractions() const;
  std::vector<double> SlotShieldFractions() const;
  // When the phase's guard last opened, for its timed spots.
  double GuardOpenedAt() const;
  // Where everyone present stands, this player first.
  std::vector<int> PartySpots() const;
  // Computes the phase's remaining HP as a fraction of its full HP.
  void ComputePhaseHp(const CombatParams& params);
  // Lets the sim cast the fight's Ascent uses: one each time the whole fight's
  // HP passes a quarter mark (75/50/25%), so the opening pace still reads true
  // and every use lands before the kill. A phase on its own clock (Hard
  // Lucid's last) takes every use left as it opens, and the marks wait for it.
  void ReleaseAscents(const GameState& state);
  // Readies the player's cooldowns if a phase that resets them just started.
  void ResetCooldownsIfDue(const CombatParams& params);
  // Advances one phase of the fight, moving on when all its monsters are dead.
  void RunPhase(GameState& state, double dt);
  // Pays the difficulty's reward once for a clear and records what was
  // received. Meso is divided by share_count_; EXP is paid in full to everyone.
  // `awards` holds the drops.
  void PayReward(GameState& state, const std::vector<SharedAward>& awards);
  // Rolls drops for a solo fight, each against this character's item drop rate.
  // In a party the server rolls them, so a guaranteed drop is guaranteed and a
  // single drop goes to exactly one player.
  std::vector<SharedAward> RollAwards(GameState& state,
                                      double item_drop_pct) const;
  // One step of a party fight: read the server's state, simulate local attacks,
  // report the damage, and draw everyone else's.
  void AdvanceShared(GameState& state, double dt);
  // Copies the phase, timer and player positions from the server.
  void TakeShared(const SharedFight& shared);
  // Drops everyone standing on a closed spot, the same way the server does.
  void DropShared(const SharedFight& shared);
  // Runs the local fight against the shared monsters: this player's attacks
  // land, monster HP is capped to the server's values, and the damage is
  // reported.
  void RunSharedPhase(GameState& state, double dt, const SharedFight& shared);
  // Sends this run's damage to the party. Uses the network interval rather than
  // the faster screen refresh.
  void ReportToParty(double dt);
  // Advances a solo fight, with its own countdown, phases and timer.
  void RunAlone(GameState& state, double dt);
  // Puts the local player first in the members, so their stacks have owner 0.
  void StandSelf();
  // Spots other players are standing on, which movement skips over.
  std::vector<int> TakenSpots() const;
  // Ends the run with `outcome`, then pauses before returning, unless the run
  // was aborted.
  void Finish(BossRunState outcome);
  // Puts the player on the phase's first spot. Each phase is a new arena, so
  // the previous position doesn't carry over.
  void StandPlayerAtStart();

  std::string boss_key_;
  const Boss* boss_ = nullptr;
  MissionRules rules_;
  bool mission_ = false;
  int difficulty_index_ = 0;
  std::string title_;
  BossOptions options_;
  BossRunMode mode_ = BossRunMode::kVisual;
  std::string boss_name_;
  int phases_ = 0;

  BossRunState state_ = BossRunState::kCountdown;
  bool phase_started_ = false;
  int phase_ = 0;
  double countdown_left_ = kBossCountdownSeconds;
  double seconds_left_ = 0.0;
  // Seconds a phase's own clock took off seconds_left_ (CutToPhaseClock).
  double clock_cut_ = 0.0;
  // Set when a phase that resets cooldowns starts; the next step does it, since
  // that is where the phase's params are.
  bool cooldowns_due_ = false;
  double clear_seconds_ = 0.0;
  DamageBreakdown breakdown_;
  // Party damage breakdowns from the server, and this player's account ID.
  std::vector<PlayerBreakdown> shared_breakdowns_;
  std::string self_account_;
  double elapsed_seconds_ = 0.0;
  // elapsed_seconds_ when the current phase began, which its forms count from.
  double phase_began_ = 0.0;
  // Seconds left in the current pause: between phases, or at the end before the
  // screen returns.
  double hold_left_ = 0.0;
  double phase_hp_fraction_ = 0.0;
  double heading_hp_fraction_ = 0.0;
  double heading_shield_fraction_ = 0.0;
  std::vector<int> heading_dividers_;
  // A walk to another room: the spot it ends on (-1 for none) and the seconds
  // left.
  int walking_to_ = -1;
  double walk_left_ = 0.0;
  double phase_shield_fraction_ = 0.0;
  // Ascent uses not yet released to the sim. See ReleaseAscents.
  int ascents_left_ = kAscentUsesPerBossFight;
  // The phase's damage table, and the phase and level it was built for. Nothing
  // that feeds it changes within a phase, and rebuilding it every frame took
  // 94% of a daily-boss sim's time. GameState.party is seated before the run
  // and left alone until it ends. Level is tracked too, since a clear pays EXP
  // while the last phase is still running.
  CombatParams params_;
  int params_phase_ = -1;
  int params_level_ = 0;
  // Which of the phase's player spots the player is on. -1 if the phase has
  // none; the player then stands at the origin and can't move.
  int player_at_ = -1;
  // Which way the player last moved across and up or down, which settles a
  // press with two spots equally near. Left and down until they move.
  int lean_x_ = -1;
  int lean_y_ = 1;
  std::unique_ptr<BossArena> arena_;
  // The server for a party fight, or null for a solo fight.
  FightAuthority* authority_ = nullptr;
  std::vector<FightMember> members_;
  int share_count_ = 1;
  // Maps between mob IDs and slots. Mob IDs are local to this client; slot
  // numbers are the same on every client.
  std::map<int, int> slot_of_mob_;
  std::vector<int> mob_of_slot_;
  // Each slot's spawn in the phase and type in the params, for its rules.
  std::vector<int> slot_spawns_;
  std::vector<int> slot_types_;
  // The fight time shields have been given through.
  double shields_until_ = 0.0;
  // FightSeconds() when the phase began.
  double phase_began_at_ = 0.0;
  // Each slot's guard: kept here alone, taken from the server in a party.
  std::vector<GuardState> guards_;
  // A party fight's shields this client has added, per slot, and the server's
  // placement count it has followed.
  std::vector<double> shields_taken_;
  int placements_seen_ = 0;
  // Which zones had a monster standing when the player was last placed; empty
  // until the phase's first placement.
  std::vector<bool> zones_alive_;
  // Which member each server player is. The local player is always first here,
  // while the server lists players in party order.
  std::vector<int> member_of_player_;
  // Damage dealt since the last report. Rounded the same way as the numbers on
  // screen, so the server's HP matches what players saw.
  std::vector<SharedLine> landed_;
  // Seconds until the next report. 0 sends on the next step, which is how a
  // fight and each new phase start.
  double report_due_ = 0.0;
  // The Drop preset's rate from the last step, sent to the server for the
  // party's best-rate rule. Kept for a clear that happens on a step with no new
  // value.
  double item_drop_pct_ = 0.0;
  // What this player's pity makes certain on the clear, for the party's server.
  std::vector<std::string> pity_due_;
  // Used by PlaceSelf() (solo zone placement). Uses the default seed so a run
  // plays out the same way every time; visual stack placement uses BossArena's
  // own isolated RNG.
  std::mt19937 rng_;
  BossReward reward_;
  CombatSim sim_;
};

// Liberation mission `index` as a run of its boss, or null when the catalog
// lacks that boss or difficulty. `state` must outlive the run.
std::unique_ptr<BossRun> LiberationMissionRun(
    const GameState& state, int index, const BossOptions& options,
    BossRunMode mode = BossRunMode::kVisual);

}  // namespace ms

#endif  // MS_SRC_COMBAT_BOSS_RUN_H_
