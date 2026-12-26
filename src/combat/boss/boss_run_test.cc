#include "src/combat/boss/boss_run.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <cstdlib>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "src/character/honor.h"
#include "src/character/matrix/hexa_matrix.h"
#include "src/character/matrix/hyper_stats.h"
#include "src/character/skill_placement.h"
#include "src/combat/boss/boss_arena.h"
#include "src/combat/test_authority.h"
#include "src/game_state.h"
#include "src/item/equip_instance.h"
#include "src/protos/boss.pb.h"
#include "src/protos/equip.pb.h"
#include "src/protos/item.pb.h"
#include "src/protos/mob.pb.h"
#include "src/protos/skill.pb.h"
#include "src/testing/prototypes.h"

namespace ms {
namespace {

// `count` lines with damage counting up from `base`, so a test can tell which
// row it is reading and which write put the number there.
std::vector<DamageNumber> Numbers(int count, int64_t base) {
  std::vector<DamageNumber> lines;
  for (int i = 0; i < count; ++i) {
    lines.push_back({base + i, false});
  }
  return lines;
}

Mob MakeMob(const std::string& name, int max_hp, int64_t exp) {
  Mob mob;
  mob.set_name(name);
  mob.set_level(110);
  mob.set_max_hp(max_hp);
  mob.set_exp(exp);
  mob.set_boss(true);
  return mob;
}

// Two arms then a body, weak enough that an attack or two clears each.
Boss TwoPhaseBoss(int time_limit = 300) {
  Boss boss;
  boss.set_name("Zakum");
  BossDifficulty* normal = boss.add_difficulties();
  normal->set_name("Normal");
  normal->set_time_limit_seconds(time_limit);
  BossPhase* first = normal->add_phases();
  Spawn* arms = first->add_spawns();
  arms->set_mob("arm");
  for (int i = 0; i < 2; ++i) {
    arms->add_spots()->set_x(i * 4);
  }
  ArenaSpot* first_stand = first->add_player_spots();
  first_stand->set_x(2);
  first_stand->set_y(1);
  BossPhase* second = normal->add_phases();
  Spawn* body = second->add_spawns();
  body->set_mob("body");
  body->add_spots()->set_x(2);
  ArenaSpot* second_stand = second->add_player_spots();
  second_stand->set_x(2);
  second_stand->set_y(1);
  return boss;
}

// The two items a rewarding fight can drop, keyed as its table names them.
std::map<std::string, ItemPrototype> DropItems() {
  ItemPrototype shard;
  shard.set_name("Zakum's Soul Shard");
  shard.set_kind(ITEM_KIND_SOUL_SHARD);
  shard.set_max_stack(100);
  ItemPrototype token;
  token.set_name("Cygnus Shoulder Token");
  token.set_kind(ITEM_KIND_TOKEN);
  token.set_max_stack(100);
  return {{"shard", shard}, {"token", token}};
}

std::map<std::string, EquipPrototype> DropEquips() {
  EquipPrototype mark;
  mark.set_name("Condensed Power Crystal");
  mark.set_equip_slot(EQUIP_SLOT_FACE_ACCESSORY);
  return {{"mark", mark}};
}

// The same fight with rewards: fixed meso, a certain drop, and a rolled one.
Boss RewardingBoss(double mark_chance = 0.5) {
  Boss boss = TwoPhaseBoss();
  BossDifficulty* normal = boss.mutable_difficulties(0);
  normal->set_meso(3062500);
  normal->set_exp(4611597);
  MobDrop* mark = normal->add_drops();
  mark->set_equip("mark");
  mark->set_per_kill(mark_chance);
  MobDrop* shard = normal->add_drops();
  shard->set_item("shard");
  shard->set_per_kill(1.0);
  return boss;
}

std::unique_ptr<GameState> MakeState(int arm_hp = 1, int body_hp = 1) {
  std::unique_ptr<GameState> state = std::make_unique<GameState>(
      DropEquips(), std::map<std::string, Scroll>{}, DropItems(),
      std::map<std::string, Mob>{{"arm", MakeMob("Zakum's Arm", arm_hp, 0)},
                                 {"body", MakeMob("Zakum", body_hp, 4750740)}},
      std::map<std::string, MapData>{});
  EquipPrototype sword = PlainSword();
  state->character.PickUp(std::make_unique<EquipInstance>(sword));
  state->character.Equip(0);
  return state;
}

// Gives the character `rate` percent Item Drop Rate on their hat.
void WearDropGear(GameState& state, int rate) {
  EquipPrototype hat;
  hat.set_name("Lucky Hat");
  hat.set_equip_slot(EQUIP_SLOT_HAT);
  hat.mutable_base_stats()->set_item_drop_rate(rate);
  state.character.PickUp(std::make_unique<EquipInstance>(hat));
  state.character.Equip(0);
}

// Runs the fight to its end, or until it is clearly never going to end.
void RunToEnd(BossRun& run, GameState& state, double step = 0.1,
              int max_steps = 20000) {
  for (int i = 0; i < max_steps && !run.done(); ++i) {
    run.Advance(state, step);
  }
}

// Zakum's arena: the arms down the middle, a floor of three spots under them,
// and a ledge above each end.
BossPhase ZakumArenaPhase() {
  BossPhase phase;
  phase.set_arena_width(7);
  phase.set_arena_height(6);
  // The middle of the floor first, since the phase starts the player there.
  const int kSpots[5][2] = {{3, 5}, {0, 3}, {6, 3}, {0, 5}, {6, 5}};
  for (const int (&spot)[2] : kSpots) {
    ArenaSpot* at = phase.add_player_spots();
    at->set_x(spot[0]);
    at->set_y(spot[1]);
  }
  return phase;
}

// Indices into ZakumArenaPhase's spots, in the order it lists them.
constexpr int kFloorMiddle = 0;
constexpr int kLedgeLeft = 1;
constexpr int kLedgeRight = 2;
constexpr int kFloorLeft = 3;
constexpr int kFloorRight = 4;

// The same arena, as a fight the player can walk around in.
Boss WalkableBoss() {
  Boss boss = TwoPhaseBoss();
  BossDifficulty* normal = boss.mutable_difficulties(0);
  BossPhase arena = ZakumArenaPhase();
  for (int i = 0; i < normal->phases_size(); ++i) {
    BossPhase* phase = normal->mutable_phases(i);
    *phase->mutable_player_spots() = arena.player_spots();
    phase->set_arena_width(arena.arena_width());
    phase->set_arena_height(arena.arena_height());
  }
  return boss;
}

// Left and right walk along the floor. A press with nothing in that direction
// does nothing.
TEST(BossRunTest, TheFloorWalksLeftAndRightAndStopsAtItsEnds) {
  BossPhase phase = ZakumArenaPhase();
  EXPECT_EQ(NextPlayerSpot(phase, kFloorMiddle, -1, 0), kFloorLeft);
  EXPECT_EQ(NextPlayerSpot(phase, kFloorLeft, -1, 0), kFloorLeft);
  EXPECT_EQ(NextPlayerSpot(phase, kFloorMiddle, 1, 0), kFloorRight);
  EXPECT_EQ(NextPlayerSpot(phase, kFloorRight, 1, 0), kFloorRight);
}

// Each ledge is up from the floor spot beneath it, and down leads back.
TEST(BossRunTest, TheLedgesAreUpFromTheFloorTheyStandOver) {
  BossPhase phase = ZakumArenaPhase();
  EXPECT_EQ(NextPlayerSpot(phase, kFloorLeft, 0, -1), kLedgeLeft);
  EXPECT_EQ(NextPlayerSpot(phase, kLedgeLeft, 0, 1), kFloorLeft);
  EXPECT_EQ(NextPlayerSpot(phase, kFloorRight, 0, -1), kLedgeRight);
  EXPECT_EQ(NextPlayerSpot(phase, kLedgeRight, 0, 1), kFloorRight);
  EXPECT_EQ(NextPlayerSpot(phase, kLedgeLeft, 0, -1), kLedgeLeft)
      << "nothing over the ledge";
}

// Sideways from a ledge goes to the other ledge, in line with it: the floor's
// middle is nearer but two rows down, which costs more.
TEST(BossRunTest, SidewaysFromALedgePrefersTheSpotInLine) {
  BossPhase phase = ZakumArenaPhase();
  EXPECT_EQ(NextPlayerSpot(phase, kLedgeLeft, 1, 0), kLedgeRight);
  EXPECT_EQ(NextPlayerSpot(phase, kLedgeRight, -1, 0), kLedgeLeft);
  EXPECT_EQ(NextPlayerSpot(phase, kLedgeLeft, -1, 0), kLedgeLeft);
  EXPECT_EQ(NextPlayerSpot(phase, kLedgeLeft, 0, 1), kFloorLeft);
}

// With nothing in line, the press takes the nearest spot that way, however
// far to the side: a key does nothing only when nothing lies that way.
TEST(BossRunTest, WithNothingInLineAPressTakesTheNearestSpotThatWay) {
  BossPhase phase = ZakumArenaPhase();
  phase.mutable_player_spots()->DeleteSubrange(kLedgeRight, 1);
  // Indices after the ledge shift down by one.
  EXPECT_EQ(NextPlayerSpot(phase, kLedgeLeft, 1, 0), kFloorMiddle);
  // Across by three and down by two: further across than along still counts.
  EXPECT_EQ(NextPlayerSpot(phase, kFloorMiddle, 0, -1), kLedgeLeft);
}

// Horntail's arena: six spots down the two edges, around a dragon filling the
// middle.
BossPhase HorntailArenaPhase() {
  BossPhase phase;
  phase.set_arena_width(9);
  phase.set_arena_height(6);
  // The bottom-left corner first, since the phase starts the player there.
  const int kSpots[6][2] = {{0, 4}, {0, 0}, {8, 0}, {0, 2}, {8, 2}, {8, 4}};
  for (const int (&spot)[2] : kSpots) {
    ArenaSpot* at = phase.add_player_spots();
    at->set_x(spot[0]);
    at->set_y(spot[1]);
  }
  return phase;
}

// From a corner, pressing across goes to the far corner, in line with it, not
// the nearer spot under the tail.
TEST(BossRunTest, APressPrefersTheSpotInLine) {
  BossPhase phase = HorntailArenaPhase();
  constexpr int kBottomLeft = 0;
  constexpr int kTopLeft = 1;
  constexpr int kTopRight = 2;
  constexpr int kMiddleLeft = 3;
  constexpr int kBottomRight = 5;
  EXPECT_EQ(NextPlayerSpot(phase, kTopLeft, 1, 0), kTopRight);
  EXPECT_EQ(NextPlayerSpot(phase, kBottomLeft, 1, 0), kBottomRight);
  EXPECT_EQ(NextPlayerSpot(phase, kTopLeft, 0, 1), kMiddleLeft)
      << "down the edge one spot at a time";
  EXPECT_EQ(NextPlayerSpot(phase, kMiddleLeft, 0, 1), kBottomLeft);
}

// The two ledges are the same distance from the middle of the floor, so Up
// goes to the side the player last moved toward: left before they have moved.
TEST(BossRunTest, ATieGoesToTheSideThePlayerLeans) {
  BossPhase phase = ZakumArenaPhase();
  EXPECT_EQ(NextPlayerSpot(phase, kFloorMiddle, 0, -1), kLedgeLeft);
  EXPECT_EQ(NextPlayerSpot(phase, kFloorMiddle, 0, -1, {}, 1, 1), kLedgeRight);
}

// Walking is remembered within a phase. Each new phase starts the player where
// it says, since the last phase was a different arena.
TEST(BossRunTest, WalkingIsRememberedWithinAPhaseAndResetByTheNext) {
  std::unique_ptr<GameState> state = MakeState();
  Boss boss = WalkableBoss();
  BossRun run("zakum", boss, 0);
  EXPECT_EQ(run.player_spot().x(), 3);
  run.MovePlayer(-1, 0);
  EXPECT_EQ(run.player_spot().x(), 0);
  EXPECT_EQ(run.player_spot().y(), 5);
  run.MovePlayer(0, -1);
  EXPECT_EQ(run.player_spot().y(), 3) << "the ledge, and still there";

  RunToEnd(run, *state);
  EXPECT_TRUE(run.won());
  // Phase 2 put them back in the middle of its own floor.
  EXPECT_EQ(run.player_spot().x(), 3);
  EXPECT_EQ(run.player_spot().y(), 5);
}

// The run remembers which way the player last moved, and a tie leans that
// way. move_target says where a press would go without moving anyone.
TEST(BossRunTest, ATieInAFightLeansTheWayThePlayerLastMoved) {
  Boss boss = WalkableBoss();
  BossRun run("zakum", boss, 0);
  EXPECT_EQ(run.move_target(0, -1), kLedgeLeft);
  EXPECT_EQ(run.move_target(0, 1), -1) << "nothing under the floor";
  run.MovePlayer(-1, 0);
  run.MovePlayer(1, 0);
  EXPECT_EQ(run.move_target(0, -1), kLedgeRight);
  run.MovePlayer(0, -1);
  EXPECT_EQ(run.player_spot().x(), 6);
}

// The arena's size covers every spot the player can stand on as well as the
// bars, so a phase that asks for no room still fits them all.
TEST(BossRunTest, TheArenaHoldsEverySpotThePlayerMayStandOn) {
  std::unique_ptr<GameState> state = MakeState();
  Boss boss = TwoPhaseBoss();
  BossPhase* phase = boss.mutable_difficulties(0)->mutable_phases(0);
  ArenaSpot* far = phase->add_player_spots();
  far->set_x(8);
  far->set_y(3);
  BossRun run("zakum", boss, 0);
  EXPECT_EQ(run.arena_width(), 9);
  EXPECT_EQ(run.arena_height(), 4);
}

// A timed spot can be reached only while it is open, is drawn only then, and
// drops whoever stands on it when it closes. A giant's flag reaches its bar.
TEST(BossRunTest, TimedSpotsDropThePlayer) {
  std::unique_ptr<GameState> state = MakeState(1000000000, 1);
  Boss boss = TwoPhaseBoss();
  BossPhase* phase = boss.mutable_difficulties(0)->mutable_phases(0);
  phase->mutable_spawns(0)->set_giant(true);
  ArenaSpot* left = phase->add_player_spots();
  left->set_x(0);
  left->set_y(1);
  TimedSpots* timed = phase->mutable_timed_spots();
  timed->set_interval_ms(10000);
  timed->set_open_ms(5000);
  timed->add_spots()->set_x(1);
  BossRun run("zakum", boss, 0);
  run.Advance(*state, kBossCountdownSeconds);
  ASSERT_EQ(run.player_spots().size(), 3u);
  EXPECT_TRUE(run.arena()->slots()[0].giant);
  EXPECT_FALSE(run.spot_open(2));
  run.MovePlayer(0, -1);
  EXPECT_EQ(run.player_spot().y(), 1) << "climbed onto a closed spot";

  for (int i = 0; i < 21; ++i) {
    run.Advance(*state, 0.5);
  }
  EXPECT_TRUE(run.spot_open(2));
  run.MovePlayer(0, -1);
  EXPECT_EQ(run.player_spot().x(), 1);
  EXPECT_EQ(run.player_spot().y(), 0);

  for (int i = 0; i < 10; ++i) {
    run.Advance(*state, 0.5);
  }
  EXPECT_FALSE(run.spot_open(2));
  // The two floor spots beside it tie, and the one nearer the middle wins.
  EXPECT_EQ(run.player_spot().x(), 2);
  EXPECT_EQ(run.player_spot().y(), 1);
}

// Darknell's shape: one body on row 4 over a floor of five, taking turns
// between specials every `min_ms` to `max_ms` and otherwise standing still.
Boss SpecialsBoss(bool dash, bool fall, int min_ms, int max_ms) {
  Boss boss = TwoPhaseBoss();
  BossDifficulty* normal = boss.mutable_difficulties(0);
  normal->mutable_phases()->DeleteSubrange(1, 1);
  BossPhase* phase = normal->mutable_phases(0);
  phase->clear_player_spots();
  for (int x : {6, 0, 8, 2, 4}) {
    ArenaSpot* stand = phase->add_player_spots();
    stand->set_x(x);
    stand->set_y(5);
  }
  phase->set_arena_width(9);
  phase->set_arena_height(6);
  Spawn* body = phase->mutable_spawns(0);
  body->clear_spots();
  ArenaSpot* at = body->add_spots();
  at->set_x(4);
  at->set_y(4);
  ArenaWalk* walk = body->mutable_walk();
  walk->set_interval_ms(1000000);
  walk->set_range(ArenaWalk::RANGE_ROW_STEP);
  if (dash) {
    walk->mutable_dash()->set_cells(4);
    walk->mutable_dash()->set_step_ms(120);
  }
  if (fall) {
    walk->mutable_specials()->mutable_fall()->set_step_ms(60);
  }
  walk->mutable_specials()->set_min_interval_ms(min_ms);
  walk->mutable_specials()->set_max_interval_ms(max_ms);
  return boss;
}

// A fall appears on the top row over the player and drops a row every step
// until it is back on the row it walks.
TEST(BossRunTest, AFallDropsOntoThePlayerARowAtATime) {
  std::unique_ptr<GameState> state = MakeState(1000000000, 1);
  Boss boss = SpecialsBoss(false, true, 1000, 1000);
  BossRun run("zakum", boss, 0);
  run.Advance(*state, kBossCountdownSeconds);
  run.Advance(*state, 1.03);
  ASSERT_EQ(run.arena()->slots().size(), 1u);
  EXPECT_EQ(run.arena()->slots()[0].x, 6);
  EXPECT_EQ(run.arena()->slots()[0].y, 0);
  run.Advance(*state, 0.06);
  EXPECT_EQ(run.arena()->slots()[0].y, 1);
  run.Advance(*state, 0.5);
  EXPECT_EQ(run.arena()->slots()[0].x, 6);
  EXPECT_EQ(run.arena()->slots()[0].y, 4);
  EXPECT_FALSE(run.arena()->slots()[0].falling);
}

// Verus Hilla's teleport: on each beat she appears on the cell over the
// player, wherever they have moved, and stays there between beats.
TEST(BossRunTest, ATeleportLandsOverThePlayerOnEachBeat) {
  std::unique_ptr<GameState> state = MakeState(1000000000, 1);
  Boss boss = SpecialsBoss(false, false, 0, 0);
  ArenaWalk* walk = boss.mutable_difficulties(0)
                        ->mutable_phases(0)
                        ->mutable_spawns(0)
                        ->mutable_walk();
  walk->Clear();
  walk->set_interval_ms(5000);
  walk->set_range(ArenaWalk::RANGE_ABOVE_PLAYER);
  BossRun run("zakum", boss, 0);
  run.Advance(*state, kBossCountdownSeconds);
  run.Advance(*state, 4.9);
  ASSERT_EQ(run.arena()->slots().size(), 1u);
  EXPECT_EQ(run.arena()->slots()[0].x, 4) << "she moved before the beat";
  run.Advance(*state, 0.2);
  EXPECT_EQ(run.arena()->slots()[0].x, 6);
  EXPECT_EQ(run.arena()->slots()[0].y, 4);

  run.MovePlayer(-1, 0);
  ASSERT_EQ(run.player_spot().x(), 4);
  run.Advance(*state, 4.0);
  EXPECT_EQ(run.arena()->slots()[0].x, 6) << "she followed between beats";
  run.Advance(*state, 1.0);
  EXPECT_EQ(run.arena()->slots()[0].x, 4);
  EXPECT_EQ(run.arena()->slots()[0].y, 4);
}

// Kaling's last phase: she keeps her row and takes the hunted player's column.
TEST(BossRunTest, AnOverPlayerWalkKeepsItsRow) {
  std::unique_ptr<GameState> state = MakeState(1000000000, 1);
  Boss boss = SpecialsBoss(false, false, 0, 0);
  Spawn* spawn =
      boss.mutable_difficulties(0)->mutable_phases(0)->mutable_spawns(0);
  spawn->mutable_spots(0)->set_y(0);
  ArenaWalk* walk = spawn->mutable_walk();
  walk->Clear();
  walk->set_interval_ms(5000);
  walk->set_range(ArenaWalk::RANGE_OVER_PLAYER);
  BossRun run("zakum", boss, 0);
  run.Advance(*state, kBossCountdownSeconds);
  run.Advance(*state, 5.1);
  ASSERT_EQ(run.arena()->slots().size(), 1u);
  EXPECT_EQ(run.arena()->slots()[0].x, 6);
  EXPECT_EQ(run.arena()->slots()[0].y, 0);
}

// A lone boss that can't be hit holds its HP and its phase until the window
// closes: the Guardian Angel Slime leaves for her wave.
TEST(BossRunTest, ALoneBossOutOfReachWaitsOutItsWindow) {
  std::unique_ptr<GameState> state = MakeState();
  state->MutateMobs(
      [](auto& mobs) { mobs["arm"].set_max_hp(int64_t{1} << 36); });
  Boss boss = TwoPhaseBoss();
  SpawnWindow* window = boss.mutable_difficulties(0)
                            ->mutable_phases(0)
                            ->mutable_spawns(0)
                            ->mutable_invulnerable();
  window->set_interval_ms(10000);
  window->set_open_ms(5000);
  BossRun run("zakum", boss, 0);
  run.Advance(*state, kBossCountdownSeconds);
  for (int i = 0; i < 34; ++i) {
    run.Advance(*state, 0.3);
  }
  ASSERT_EQ(run.phase(), 1);
  const double before = run.arena()->slots()[0].hp_fraction;
  EXPECT_LT(before, 1.0);
  for (int i = 0; i < 15; ++i) {
    run.Advance(*state, 0.3);
  }
  EXPECT_EQ(run.phase(), 1);
  EXPECT_DOUBLE_EQ(run.arena()->slots()[0].hp_fraction, before);
  EXPECT_TRUE(run.arena()->slots()[0].invulnerable);
  for (int i = 0; i < 10; ++i) {
    run.Advance(*state, 0.3);
  }
  EXPECT_LT(run.arena()->slots()[0].hp_fraction, before)
      << "hits resume once it's back";
  EXPECT_FALSE(run.arena()->slots()[0].invulnerable);
}

// Seren's Dawn shield rises as the heading turns to Dawn, in the phase after
// a gap, and what holds at its end heals her.
TEST(BossRunTest, AFormsShieldRisesWithItsForm) {
  std::unique_ptr<GameState> state = MakeState(1, 1);
  state->MutateMobs(
      [](auto& mobs) { mobs["body"].set_max_hp(int64_t{1} << 40); });
  Boss boss = TwoPhaseBoss();
  BossPhase* second = boss.mutable_difficulties(0)->mutable_phases(1);
  for (const char* name : {"Noon", "Dawn"}) {
    PhaseForm* form = second->add_forms();
    form->set_name(name);
    form->set_seconds(5);
  }
  SelfShield* shield = second->mutable_spawns(0)->mutable_self_shield();
  shield->set_percent(50);
  shield->set_form("Dawn");
  BossRun run("zakum", boss, 0);
  run.Advance(*state, kBossCountdownSeconds);
  bool shielded_before_dawn = false;
  bool shielded_in_dawn = false;
  for (int i = 0; i < 400 && !run.done(); ++i) {
    run.Advance(*state, 0.03);
    if (run.phase() != 2 || run.arena()->slots().empty()) {
      continue;
    }
    const PhaseForm* form = run.current_form();
    const bool dawn = form != nullptr && form->name() == "Dawn";
    const bool shielded = run.arena()->slots()[0].shield_fraction > 0.0;
    shielded_before_dawn = shielded_before_dawn || (shielded && !dawn);
    shielded_in_dawn = shielded_in_dawn || (shielded && dawn);
  }
  EXPECT_TRUE(shielded_in_dawn);
  EXPECT_FALSE(shielded_before_dawn);
}

// Lotus walks his row and, on the teleport's own beat, blinks over the player.
TEST(BossRunTest, ATeleportBlinksOverThePlayerBetweenSteps) {
  std::unique_ptr<GameState> state = MakeState(1000000000, 1);
  Boss boss = SpecialsBoss(false, false, 0, 0);
  ArenaWalk* walk = boss.mutable_difficulties(0)
                        ->mutable_phases(0)
                        ->mutable_spawns(0)
                        ->mutable_walk();
  walk->Clear();
  walk->set_interval_ms(1000000);
  walk->set_range(ArenaWalk::RANGE_ROW_STEP);
  walk->mutable_teleport()->set_interval_ms(8000);
  BossRun run("zakum", boss, 0);
  run.Advance(*state, kBossCountdownSeconds);
  run.Advance(*state, 7.9);
  ASSERT_EQ(run.arena()->slots().size(), 1u);
  EXPECT_EQ(run.arena()->slots()[0].x, 4) << "it blinked before the beat";
  run.Advance(*state, 0.2);
  EXPECT_EQ(run.arena()->slots()[0].x, 6);
  EXPECT_EQ(run.arena()->slots()[0].y, 4) << "a teleport keeps its row";

  run.MovePlayer(-1, 0);
  run.Advance(*state, 7.9);
  EXPECT_EQ(run.arena()->slots()[0].x, 6) << "it followed between beats";
  run.Advance(*state, 0.2);
  EXPECT_EQ(run.arena()->slots()[0].x, 4);
}

// Given both, the specials take turns at random and the waits vary.
TEST(BossRunTest, SpecialsPickBetweenTheDashAndTheFall) {
  std::unique_ptr<GameState> state = MakeState(1000000000, 1);
  Boss boss = SpecialsBoss(true, true, 1000, 2000);
  BossRun run("zakum", boss, 0);
  run.Advance(*state, kBossCountdownSeconds);
  bool fell = false;
  bool dashed = false;
  for (int i = 0; i < 2000; ++i) {
    run.Advance(*state, 0.03);
    const BossSlot& slot = run.arena()->slots()[0];
    fell = fell || slot.y == 0;
    dashed = dashed || (slot.y == 4 && slot.x != 4 && slot.x != 6);
  }
  EXPECT_TRUE(fell);
  EXPECT_TRUE(dashed);
}

TEST(BossRunTest, NothingHappensUntilTheCountdownIsUp) {
  std::unique_ptr<GameState> state = MakeState();
  Boss boss = TwoPhaseBoss();
  BossRun run("zakum", boss, 0);
  EXPECT_EQ(run.state(), BossRunState::kCountdown);
  EXPECT_DOUBLE_EQ(run.countdown_left(), kBossCountdownSeconds);
  EXPECT_EQ(run.title(), "Normal Zakum");
  EXPECT_EQ(run.phase(), 1);
  EXPECT_EQ(run.phase_count(), 2);

  run.Advance(*state, kBossCountdownSeconds - 0.5);
  EXPECT_EQ(run.state(), BossRunState::kCountdown);
  // The monsters are already on screen at full HP, and the clock hasn't
  // started. The three seconds are for looking at what's about to be fought.
  ASSERT_EQ(run.arena()->slots().size(), 2u);
  EXPECT_DOUBLE_EQ(run.arena()->slots()[0].hp_fraction, 1.0);
  EXPECT_DOUBLE_EQ(run.phase_hp_fraction(), 1.0);
  EXPECT_DOUBLE_EQ(run.seconds_left(), 300.0);

  run.Advance(*state, 0.5);
  EXPECT_EQ(run.state(), BossRunState::kFighting);
  EXPECT_DOUBLE_EQ(run.countdown_left(), 0.0);
}

// Each arm gets its own bar, placed where its spawn's spot says. When the phase
// asks for no room, the arena is sized to fit the spots.
TEST(BossRunTest, EveryArmGetsItsOwnBarWhereItsPhasePutsIt) {
  std::unique_ptr<GameState> state = MakeState(1000000000, 1);
  Boss boss = TwoPhaseBoss();
  BossRun run("zakum", boss, 0);
  run.Advance(*state, kBossCountdownSeconds);

  ASSERT_EQ(run.arena()->slots().size(), 2u);
  EXPECT_EQ(run.arena()->slots()[0].name, "Zakum's Arm");
  EXPECT_TRUE(run.arena()->slots()[0].alive);
  EXPECT_NE(run.arena()->slots()[0].id, run.arena()->slots()[1].id);
  EXPECT_NEAR(run.phase_hp_fraction(), 1.0, 0.001);
  EXPECT_EQ(run.arena()->slots()[0].x, 0);
  EXPECT_EQ(run.arena()->slots()[1].x, 4);
  EXPECT_EQ(run.player_spot().x(), 2);
  EXPECT_EQ(run.player_spot().y(), 1);
  // No margin: the arena ends at the rightmost cell, with the player's row
  // under it.
  EXPECT_EQ(run.arena_width(), 5);
  EXPECT_EQ(run.arena_height(), 2);
}

// Vellum's walk: a monster with an interval moves along its row on the run's
// clock. It never lands where it already stands, and never leaves the arena or
// its row. The bar beside it, with no interval, stays put.
TEST(BossRunTest, AMonsterWithAnIntervalWalksItsRowAndTheRestStandStill) {
  std::unique_ptr<GameState> state = MakeState(1000000000, 1);
  Boss boss = TwoPhaseBoss();
  Spawn* arms =
      boss.mutable_difficulties(0)->mutable_phases(0)->mutable_spawns(0);
  arms->mutable_walk()->set_interval_ms(30000);
  arms->mutable_walk()->set_range(ArenaWalk::RANGE_ROW);
  // A second spawn with no walk settings, which should stand still.
  Spawn* still = boss.mutable_difficulties(0)->mutable_phases(0)->add_spawns();
  still->set_mob("arm");
  still->add_spots()->set_x(3);
  BossRun run("zakum", boss, 0);
  run.Advance(*state, kBossCountdownSeconds);
  ASSERT_EQ(run.arena()->slots().size(), 3u);
  int home = run.arena()->slots()[0].x;
  int width = run.arena_width();

  std::vector<int> seen;
  int last = home;
  for (int step = 0; step < 8; ++step) {
    run.Advance(*state, 30.0);
    int now = run.arena()->slots()[0].x;
    EXPECT_NE(now, last) << "step " << step << " left it where it was";
    EXPECT_GE(now, 0);
    EXPECT_LT(now, width);
    EXPECT_EQ(run.arena()->slots()[0].y, 0) << "it left its row";
    EXPECT_EQ(run.arena()->slots()[2].x, 3) << "the bar with no interval moved";
    seen.push_back(now);
    last = now;
  }
  EXPECT_GT(std::set<int>(seen.begin(), seen.end()).size(), 1u)
      << "it walked between only one cell and its home";
}

// The Black Mage's knights: two tall monsters on one HP pool, standing apart in
// a 9x6 room with the player between them on the floor.
Boss KnightsBoss() {
  Boss boss;
  boss.set_name("Black Mage");
  BossDifficulty* hard = boss.add_difficulties();
  hard->set_name("Hard");
  hard->set_time_limit_seconds(1200);
  BossPhase* phase = hard->add_phases();
  phase->set_arena_width(9);
  phase->set_arena_height(6);
  for (const char* mob : {"arm", "twin"}) {
    Spawn* knight = phase->add_spawns();
    knight->set_mob(mob);
    ArenaSpot* spot = knight->add_spots();
    spot->set_x(std::string(mob) == "arm" ? 2 : 6);
    spot->set_y(4);
    knight->mutable_size()->set_width(1);
    knight->mutable_size()->set_height(4);
  }
  phase->mutable_spawns(1)->set_shares_hp("arm");
  ArenaSpot* stand = phase->add_player_spots();
  stand->set_x(4);
  stand->set_y(5);
  return boss;
}

// A hit on either knight takes from both: the front one is the only one hit,
// yet both bars fall together.
TEST(BossRunTest, MonstersSharingHpFallTogether) {
  std::unique_ptr<GameState> state = MakeState(1000000000, 1);
  state->MutateMobs([](auto& mobs) {
    mobs["twin"] = MakeMob("Tanadian Ruin", 1000000000, 0);
  });
  Boss boss = KnightsBoss();
  BossRun run("black_mage", boss, 0);
  run.Advance(*state, kBossCountdownSeconds + 5.0);
  ASSERT_EQ(run.arena()->slots().size(), 2u);
  EXPECT_LT(run.arena()->slots()[0].hp_fraction, 1.0);
  EXPECT_DOUBLE_EQ(run.arena()->slots()[0].hp_fraction,
                   run.arena()->slots()[1].hp_fraction);
  EXPECT_EQ(run.arena()->slots()[0].height, 4);
}

// The dive lands in the free column nearest the other knight, one clear of
// it, and the wall sends both home.
TEST(BossRunTest, AKnightDivesBesideTheOtherAndGoesHomeAtTheWall) {
  std::unique_ptr<GameState> state = MakeState(1000000000, 1);
  state->MutateMobs([](auto& mobs) {
    mobs["twin"] = MakeMob("Tanadian Ruin", 1000000000, 0);
  });
  Boss boss = KnightsBoss();
  BossPhase* phase = boss.mutable_difficulties(0)->mutable_phases(0);
  ArenaWalk* dive = phase->mutable_spawns(0)->mutable_walk();
  dive->mutable_teleport()->set_interval_ms(30000);
  dive->mutable_teleport()->set_beside("twin");
  dive->set_home_interval_ms(40000);
  ArenaWalk* rush = phase->mutable_spawns(1)->mutable_walk();
  rush->mutable_dash()->set_interval_ms(35000);
  rush->mutable_dash()->set_cells(1);
  rush->mutable_dash()->set_step_ms(100);
  BossRun run("black_mage", boss, 0);
  run.Advance(*state, kBossCountdownSeconds + 29.0);
  EXPECT_EQ(run.arena()->slots()[0].x, 2);
  run.Advance(*state, 2.0);
  EXPECT_EQ(std::abs(run.arena()->slots()[0].x - run.arena()->slots()[1].x), 2)
      << "beside the other knight, a column between them";
  run.Advance(*state, 4.5);
  EXPECT_NE(run.arena()->slots()[1].x, 6) << "the rush moved it";
  EXPECT_GE(std::abs(run.arena()->slots()[1].x - run.arena()->slots()[0].x), 2)
      << "up against the other";
  run.Advance(*state, 5.0);
  EXPECT_EQ(run.arena()->slots()[0].x, 2) << "home at the wall";
}

// Steps are derived from the clock, not rolled. Two runs of the same fight put
// the monster on the same cell at the same time, so party members see it in the
// same place without sending anything.
TEST(BossRunTest, TheWalkIsTheSameOnEveryClientAndOnlyMovesOnTheBeat) {
  std::unique_ptr<GameState> first_state = MakeState(1000000000, 1);
  std::unique_ptr<GameState> second_state = MakeState(1000000000, 1);
  Boss boss = TwoPhaseBoss();
  boss.mutable_difficulties(0)
      ->mutable_phases(0)
      ->mutable_spawns(0)
      ->mutable_walk()
      ->set_interval_ms(30000);
  BossRun first("zakum", boss, 0);
  BossRun second("zakum", boss, 0);
  first.Advance(*first_state, kBossCountdownSeconds);
  second.Advance(*second_state, kBossCountdownSeconds);
  int home = first.arena()->slots()[0].x;

  // Just short of a whole interval: still where it started.
  first.Advance(*first_state, 29.0);
  EXPECT_EQ(first.arena()->slots()[0].x, home);
  first.Advance(*first_state, 1.5);
  EXPECT_NE(first.arena()->slots()[0].x, home);

  // The other run gets there in one step and lands on the same cell.
  second.Advance(*second_state, 30.5);
  EXPECT_EQ(second.arena()->slots()[0].x, first.arena()->slots()[0].x);
  EXPECT_EQ(second.arena()->slots()[1].x, first.arena()->slots()[1].x);
}

// Papulatus's roam: a monster whose walk steps instead of pacing moves one cell
// at a time in any of the four directions, and never onto a cell the player can
// stand on.
TEST(BossRunTest, ASteppingMonsterRoamsTheRoomAndKeepsOffThePlayersCells) {
  std::unique_ptr<GameState> state = MakeState(1000000000, 1);
  Boss boss = TwoPhaseBoss();
  BossPhase* phase = boss.mutable_difficulties(0)->mutable_phases(0);
  phase->set_arena_width(5);
  phase->set_arena_height(3);
  phase->clear_player_spots();
  for (int x = 0; x < 5; x += 2) {
    ArenaSpot* stand = phase->add_player_spots();
    stand->set_x(x);
    stand->set_y(2);
  }
  Spawn* arms = phase->mutable_spawns(0);
  arms->mutable_walk()->set_interval_ms(500);
  arms->mutable_walk()->set_range(ArenaWalk::RANGE_STEP);
  BossRun run("zakum", boss, 0);
  run.Advance(*state, kBossCountdownSeconds);

  std::set<std::pair<int, int>> seen;
  int last_x = run.arena()->slots()[0].x;
  int last_y = run.arena()->slots()[0].y;
  for (int step = 0; step < 200; ++step) {
    run.Advance(*state, 0.5);
    const BossSlot& slot = run.arena()->slots()[0];
    EXPECT_EQ(std::abs(slot.x - last_x) + std::abs(slot.y - last_y), 1)
        << "step " << step << " was not one cell";
    EXPECT_GE(slot.x, 0);
    EXPECT_LT(slot.x, 5);
    EXPECT_GE(slot.y, 0);
    EXPECT_LT(slot.y, 3);
    EXPECT_FALSE(slot.y == 2 && slot.x % 2 == 0)
        << "it stood where the player stands";
    seen.insert({slot.x, slot.y});
    last_x = slot.x;
    last_y = slot.y;
  }
  // Every cell except the three the player can stand on.
  EXPECT_EQ(seen.size(), 12u);
}

// A walk kept to its own row: one cell left or right, never up or down, so a
// monster pacing above the players never comes down among them.
TEST(BossRunTest, ARowStepMonsterKeepsToItsOwnRow) {
  std::unique_ptr<GameState> state = MakeState(1000000000, 1);
  Boss boss = TwoPhaseBoss();
  BossPhase* phase = boss.mutable_difficulties(0)->mutable_phases(0);
  phase->set_arena_width(5);
  phase->set_arena_height(3);
  phase->clear_player_spots();
  Spawn* arms = phase->mutable_spawns(0);
  arms->mutable_walk()->set_interval_ms(500);
  arms->mutable_walk()->set_range(ArenaWalk::RANGE_ROW_STEP);
  BossRun run("zakum", boss, 0);
  run.Advance(*state, kBossCountdownSeconds);

  int row = run.arena()->slots()[0].y;
  int last_x = run.arena()->slots()[0].x;
  std::set<int> seen;
  for (int step = 0; step < 100; ++step) {
    run.Advance(*state, 0.5);
    const BossSlot& slot = run.arena()->slots()[0];
    EXPECT_EQ(slot.y, row) << "step " << step << " left the row";
    EXPECT_EQ(std::abs(slot.x - last_x), 1) << "step " << step;
    seen.insert(slot.x);
    last_x = slot.x;
  }
  EXPECT_EQ(seen.size(), 5u) << "it paced the whole row";
}

// Two runs of the same stepping fight move the monster the same way. A run
// advanced in one go ends where one advanced beat by beat does.
TEST(BossRunTest, TheRoamIsTheSameOnEveryClientHoweverItIsStepped) {
  std::unique_ptr<GameState> beat_state = MakeState(1000000000, 1);
  std::unique_ptr<GameState> leap_state = MakeState(1000000000, 1);
  Boss boss = TwoPhaseBoss();
  BossPhase* phase = boss.mutable_difficulties(0)->mutable_phases(0);
  phase->set_arena_width(5);
  phase->set_arena_height(3);
  Spawn* arms = phase->mutable_spawns(0);
  arms->mutable_walk()->set_interval_ms(500);
  arms->mutable_walk()->set_range(ArenaWalk::RANGE_STEP);
  BossRun beat("zakum", boss, 0);
  BossRun leap("zakum", boss, 0);
  beat.Advance(*beat_state, kBossCountdownSeconds);
  leap.Advance(*leap_state, kBossCountdownSeconds);

  for (int step = 0; step < 40; ++step) {
    beat.Advance(*beat_state, 0.5);
  }
  leap.Advance(*leap_state, 20.0);
  EXPECT_EQ(leap.arena()->slots()[0].x, beat.arena()->slots()[0].x);
  EXPECT_EQ(leap.arena()->slots()[0].y, beat.arena()->slots()[0].y);
}

// Damien's dash: every dash interval, the monster skips its walk step and runs
// a cell at a time, the full length, in one direction. A run advanced in one go
// ends where one advanced beat by beat does.
TEST(BossRunTest, ADashRunsItsCellsOneWayOnItsOwnClock) {
  std::unique_ptr<GameState> state = MakeState(1000000000, 1);
  std::unique_ptr<GameState> leap_state = MakeState(1000000000, 1);
  Boss boss = TwoPhaseBoss();
  BossPhase* phase = boss.mutable_difficulties(0)->mutable_phases(0);
  phase->set_arena_width(9);
  phase->set_arena_height(2);
  ArenaWalk* walk = phase->mutable_spawns(0)->mutable_walk();
  walk->set_interval_ms(30000);
  walk->set_range(ArenaWalk::RANGE_ROW);
  walk->mutable_dash()->set_interval_ms(10000);
  walk->mutable_dash()->set_cells(4);
  walk->mutable_dash()->set_step_ms(120);
  BossRun run("zakum", boss, 0);
  BossRun leap("zakum", boss, 0);
  run.Advance(*state, kBossCountdownSeconds);
  leap.Advance(*leap_state, kBossCountdownSeconds);

  // The next walk step is a long way off, so only the dash moves him.
  run.Advance(*state, 9.9);
  ASSERT_EQ(run.arena()->slots()[0].x, 0) << "he moved before his dash was due";
  // He's against the left wall, so the dash turns around instead of standing
  // still, and moves him a cell every 120ms.
  for (int cell = 1; cell <= 4; ++cell) {
    run.Advance(*state, 0.12);
    EXPECT_EQ(run.arena()->slots()[0].x, cell) << "cell " << cell;
  }
  run.Advance(*state, 5.0);
  EXPECT_EQ(run.arena()->slots()[0].x, 4) << "the dash ran past its length";

  leap.Advance(*leap_state, 15.38);
  EXPECT_EQ(leap.arena()->slots()[0].x, run.arena()->slots()[0].x);
  EXPECT_EQ(leap.arena()->slots()[1].x, run.arena()->slots()[1].x);
}

// A dash into a wall stops there. The remaining cells are lost, not spent
// elsewhere, and the walk continues from where he stopped.
TEST(BossRunTest, ADashStopsAtTheWallAndStaysThere) {
  std::unique_ptr<GameState> state = MakeState(1000000000, 1);
  Boss boss = TwoPhaseBoss();
  BossPhase* phase = boss.mutable_difficulties(0)->mutable_phases(0);
  phase->set_arena_width(3);
  phase->set_arena_height(2);
  Spawn* arms = phase->mutable_spawns(0);
  arms->clear_spots();
  arms->add_spots()->set_x(0);
  ArenaWalk* walk = arms->mutable_walk();
  walk->set_interval_ms(30000);
  walk->set_range(ArenaWalk::RANGE_ROW);
  walk->mutable_dash()->set_interval_ms(10000);
  walk->mutable_dash()->set_cells(4);
  walk->mutable_dash()->set_step_ms(120);
  BossRun run("zakum", boss, 0);
  run.Advance(*state, kBossCountdownSeconds);

  // Two cells of room and four cells of dash: at the fight's tenth second he's
  // against the far wall.
  run.Advance(*state, 11.0);
  EXPECT_EQ(run.arena()->slots()[0].x, 2);
  run.Advance(*state, 5.0);
  EXPECT_EQ(run.arena()->slots()[0].x, 2) << "the wall did not stop the dash";
}

// The Guardian Angel Slime's jump: she leaves her row, stays up for the whole
// hang time, then lands back on the cell she left. A run advanced in one go
// ends where one advanced beat by beat does.
TEST(BossRunTest, AJumpLeavesTheRowAndLandsOnTheCellItLeft) {
  std::unique_ptr<GameState> state = MakeState(1000000000, 1);
  std::unique_ptr<GameState> leap_state = MakeState(1000000000, 1);
  Boss boss = TwoPhaseBoss();
  BossPhase* phase = boss.mutable_difficulties(0)->mutable_phases(0);
  phase->set_arena_width(9);
  phase->set_arena_height(6);
  ArenaWalk* walk = phase->mutable_spawns(0)->mutable_walk();
  walk->set_interval_ms(10000);
  walk->set_range(ArenaWalk::RANGE_ROW_STEP);
  walk->mutable_jump()->set_interval_ms(30000);
  walk->mutable_jump()->set_y(3);
  walk->mutable_jump()->set_hang_ms(660);
  BossRun run("zakum", boss, 0);
  BossRun leap("zakum", boss, 0);
  run.Advance(*state, kBossCountdownSeconds);
  leap.Advance(*leap_state, kBossCountdownSeconds);

  run.Advance(*state, 29.9);
  ASSERT_EQ(run.arena()->slots()[0].y, 0)
      << "she left the row before the jump was due";
  int column = run.arena()->slots()[0].x;
  run.Advance(*state, 0.2);
  EXPECT_EQ(run.arena()->slots()[0].y, 3) << "the jump did not reach its row";
  EXPECT_EQ(run.arena()->slots()[0].x, column) << "she walked while in the air";
  run.Advance(*state, 0.5);
  EXPECT_EQ(run.arena()->slots()[0].y, 3) << "she came down inside the hang";
  run.Advance(*state, 0.2);
  EXPECT_EQ(run.arena()->slots()[0].y, 0) << "she stayed up past the hang";
  EXPECT_EQ(run.arena()->slots()[0].x, column)
      << "she landed off the cell she left";
  // The step due at 30s was used up by the jump, instead of firing the moment
  // she landed.
  run.Advance(*state, 5.0);
  EXPECT_EQ(run.arena()->slots()[0].x, column)
      << "the walk did not give up its beat";

  leap.Advance(*leap_state, 35.8);
  EXPECT_EQ(leap.arena()->slots()[0].y, run.arena()->slots()[0].y);
  EXPECT_EQ(leap.arena()->slots()[0].x, run.arena()->slots()[0].x);
}

// Bellona's Rampage Pendulum: while her invulnerable window is open she flies
// about above her row, turning off the walls, and drops back to it as it shuts.
// A run advanced in one go ends where one advanced beat by beat does.
TEST(BossRunTest, ABounceFliesTheWindowAndLandsOnItsRow) {
  std::unique_ptr<GameState> state = MakeState(1000000000, 1);
  std::unique_ptr<GameState> leap_state = MakeState(1000000000, 1);
  Boss boss = TwoPhaseBoss();
  BossPhase* phase = boss.mutable_difficulties(0)->mutable_phases(0);
  phase->set_arena_width(9);
  phase->set_arena_height(6);
  Spawn* bellona = phase->mutable_spawns(0);
  bellona->clear_spots();
  ArenaSpot* spot = bellona->add_spots();
  spot->set_x(4);
  spot->set_y(4);
  bellona->mutable_invulnerable()->set_interval_ms(60000);
  bellona->mutable_invulnerable()->set_open_ms(4000);
  ArenaWalk* walk = bellona->mutable_walk();
  walk->set_interval_ms(100000);
  walk->set_range(ArenaWalk::RANGE_ROW_STEP);
  walk->mutable_bounce()->set_step_ms(150);
  BossRun run("zakum", boss, 0);
  BossRun leap("zakum", boss, 0);
  run.Advance(*state, kBossCountdownSeconds);
  leap.Advance(*leap_state, kBossCountdownSeconds);

  run.Advance(*state, 59.9);
  ASSERT_EQ(run.arena()->slots()[0].y, 4)
      << "she left her row before the window";
  std::set<int> rows;
  std::set<int> columns;
  for (int beat = 0; beat < 26; ++beat) {
    run.Advance(*state, 0.15);
    rows.insert(run.arena()->slots()[0].y);
    columns.insert(run.arena()->slots()[0].x);
    EXPECT_LE(run.arena()->slots()[0].y, 4) << "she flew below her row";
    // The frame reads the rules a step behind.
    if (beat > 0) {
      EXPECT_TRUE(run.arena()->slots()[0].invulnerable) << "beat " << beat;
    }
  }
  EXPECT_GT(rows.count(0), 0u) << "she never reached the top";
  EXPECT_TRUE(columns.count(0) > 0 || columns.count(8) > 0)
      << "she never reached a wall";
  run.Advance(*state, 0.3);
  EXPECT_EQ(run.arena()->slots()[0].y, 4) << "she stayed up past the window";
  run.Advance(*state, 0.1);
  EXPECT_FALSE(run.arena()->slots()[0].invulnerable);

  leap.Advance(*leap_state, 64.2);
  EXPECT_EQ(leap.arena()->slots()[0].y, run.arena()->slots()[0].y);
  EXPECT_EQ(leap.arena()->slots()[0].x, run.arena()->slots()[0].x);
}

// A jump runs on its own clock, so a monster that only jumps (with no walk
// interval) still jumps.
TEST(BossRunTest, AMonsterThatOnlyJumpsStillJumps) {
  std::unique_ptr<GameState> state = MakeState(1000000000, 1);
  Boss boss = TwoPhaseBoss();
  BossPhase* phase = boss.mutable_difficulties(0)->mutable_phases(0);
  phase->set_arena_width(9);
  phase->set_arena_height(6);
  ArenaJump* jump = phase->mutable_spawns(0)->mutable_walk()->mutable_jump();
  jump->set_interval_ms(5000);
  jump->set_y(3);
  jump->set_hang_ms(660);
  BossRun run("zakum", boss, 0);
  run.Advance(*state, kBossCountdownSeconds);
  int column = run.arena()->slots()[0].x;

  run.Advance(*state, 5.1);
  EXPECT_EQ(run.arena()->slots()[0].y, 3);
  run.Advance(*state, 0.6);
  EXPECT_EQ(run.arena()->slots()[0].y, 0);
  EXPECT_EQ(run.arena()->slots()[0].x, column)
      << "a monster with no walk moved";
  // The next jump comes on its own interval, not timed from the landing.
  run.Advance(*state, 4.5);
  EXPECT_EQ(run.arena()->slots()[0].y, 3);
}

// A dead bar keeps its slot for a moment, then leaves it empty. The arms beside
// it never move.
TEST(BossRunTest, ADeadBarFadesAndItsSlotStaysEmpty) {
  std::unique_ptr<GameState> state = MakeState(1, 1000000000);
  Boss boss = TwoPhaseBoss();
  BossRun run("zakum", boss, 0);
  run.Advance(*state, kBossCountdownSeconds);
  ASSERT_EQ(run.arena()->slots().size(), 2u);
  int first_id = run.arena()->slots()[0].id;

  for (int i = 0; i < 200 && run.arena()->slots()[0].alive; ++i) {
    run.Advance(*state, 0.05);
  }
  ASSERT_EQ(run.arena()->slots().size(), 2u);
  EXPECT_EQ(run.arena()->slots()[0].id, first_id);
  EXPECT_FALSE(run.arena()->slots()[0].alive);
  EXPECT_TRUE(run.arena()->slots()[0].visible);
  EXPECT_DOUBLE_EQ(run.arena()->slots()[0].hp_fraction, 0.0);

  run.Advance(*state, kBossDeathHoldSeconds);
  EXPECT_FALSE(run.arena()->slots()[0].visible);
  EXPECT_EQ(run.arena()->slots().size(), 2u);
}

TEST(BossRunTest, TheBodyArrivesAfterTheArmsAndTheClearPaysItsExp) {
  std::unique_ptr<GameState> state = MakeState();
  int64_t before = state->character.proto().exp();
  Boss boss = TwoPhaseBoss();
  BossRun run("zakum", boss, 0);
  RunToEnd(run, *state);

  EXPECT_TRUE(run.won());
  EXPECT_TRUE(run.done());
  EXPECT_EQ(run.phase(), 2);
  // The arms give no EXP, so all of it is from the body.
  EXPECT_GT(state->character.proto().exp() + state->character.proto().level(),
            before);
  EXPECT_EQ(state->character.proto().meso(), 0)
      << "a boss should pay no field meso";
}

// A phase with no track plays the last one named at or above it. A fight with
// none, or a difficulty that doesn't exist, plays nothing.
TEST(BossRunTest, APhasePlaysTheLastTrackNamedAtOrAboveIt) {
  Boss boss = TwoPhaseBoss();
  EXPECT_EQ(BossRun("zakum", boss, 0).bgm(), "");
  EXPECT_EQ(BossRun("zakum", boss, 5).bgm(), "");

  boss.mutable_difficulties(0)->mutable_phases(0)->set_bgm("arms");
  std::unique_ptr<GameState> state = MakeState();
  BossRun carried("zakum", boss, 0);
  EXPECT_EQ(carried.bgm(), "arms");
  RunToEnd(carried, *state);
  EXPECT_EQ(carried.bgm(), "arms");  // the body names none

  boss.mutable_difficulties(0)->mutable_phases(1)->set_bgm("body");
  std::unique_ptr<GameState> again = MakeState();
  BossRun own("zakum", boss, 0);
  RunToEnd(own, *again);
  EXPECT_EQ(own.bgm(), "body");
}

// Seren's forms: each holds for its seconds from the phase's start, then the
// next, looping back to the first; each plays its own track, and a form naming
// none keeps the phase's.
TEST(BossRunTest, APhaseCyclesItsFormsOnItsOwnClock) {
  std::unique_ptr<GameState> state = MakeState(1000000000, 1);
  Boss boss = TwoPhaseBoss();
  BossPhase* phase = boss.mutable_difficulties(0)->mutable_phases(0);
  phase->set_bgm("phase");
  PhaseForm* noon = phase->add_forms();
  noon->set_name("Noon");
  noon->set_seconds(10);
  noon->set_hp_bar(HP_BAR_COLOR_GOLD);
  noon->set_bgm("noon");
  PhaseForm* dusk = phase->add_forms();
  dusk->set_name("Dusk");
  dusk->set_seconds(5);
  dusk->set_hp_bar(HP_BAR_COLOR_ORANGE);
  BossRun run("zakum", boss, 0);
  run.Advance(*state, kBossCountdownSeconds);
  ASSERT_NE(run.current_form(), nullptr);
  EXPECT_EQ(run.current_form()->name(), "Noon");
  EXPECT_EQ(run.bgm(), "noon");
  for (int i = 0; i < 21; ++i) {  // 10.5s into the phase
    run.Advance(*state, 0.5);
  }
  EXPECT_EQ(run.current_form()->name(), "Dusk");
  EXPECT_EQ(run.bgm(), "phase");
  for (int i = 0; i < 10; ++i) {  // 15.5s: round to Noon again
    run.Advance(*state, 0.5);
  }
  EXPECT_EQ(run.current_form()->name(), "Noon");

  EXPECT_EQ(BossRun("zakum", TwoPhaseBoss(), 0).current_form(), nullptr);
}

// Running out of time is the only way the player can lose.
// One phase: an arm in zone 1, which only spot 1 is in, and the body anywhere,
// holding at half until the arm dies. The player starts on spot 0.
Boss ZonedBoss() {
  Boss boss;
  boss.set_name("Zakum");
  BossDifficulty* normal = boss.add_difficulties();
  normal->set_name("Normal");
  normal->set_time_limit_seconds(300);
  BossPhase* phase = normal->add_phases();
  Spawn* arm = phase->add_spawns();
  arm->set_mob("arm");
  arm->set_zone(1);
  arm->add_spots()->set_x(4);
  Spawn* body = phase->add_spawns();
  body->set_mob("body");
  body->add_hp_steps(50);
  body->add_spots()->set_x(2);
  for (int x : {0, 4}) {
    ArenaSpot* spot = phase->add_player_spots();
    spot->set_x(x);
    spot->set_y(1);
  }
  phase->add_zones()->add_spots(1);
  return boss;
}

double HpOf(const BossRun& run, const std::string& name) {
  for (const BossSlot& slot : run.arena()->slots()) {
    if (slot.name == name) {
      return slot.hp_fraction;
    }
  }
  return -1.0;
}

TEST(BossRunTest, AZonedMonsterTakesHitsOnlyFromItsZone) {
  std::unique_ptr<GameState> state = MakeState(1000000000, 20);
  Boss boss = ZonedBoss();
  BossRun run("zakum", boss, 0);
  run.Advance(*state, kBossCountdownSeconds);
  for (int i = 0; i < 100; ++i) {
    run.Advance(*state, 0.1);
  }
  EXPECT_DOUBLE_EQ(HpOf(run, "Zakum's Arm"), 1.0);
  // Held at its step while the arm stands, so the phase goes on.
  EXPECT_DOUBLE_EQ(HpOf(run, "Zakum"), 0.5);
  EXPECT_EQ(run.state(), BossRunState::kFighting);

  run.MovePlayer(1, 0);
  for (int i = 0; i < 100; ++i) {
    run.Advance(*state, 0.1);
  }
  EXPECT_LT(HpOf(run, "Zakum's Arm"), 1.0);
  EXPECT_DOUBLE_EQ(HpOf(run, "Zakum"), 0.5);
}

// The arm, out of reach in its zone, leaves once the body falls to 20%, and
// the body's death wins the fight without it.
TEST(BossRunTest, AVanishingMonsterLeavesWithoutHoldingThePhase) {
  std::unique_ptr<GameState> state = MakeState(1000000000, 20);
  Boss boss = ZonedBoss();
  Spawn* body =
      boss.mutable_difficulties(0)->mutable_phases(0)->mutable_spawns(1);
  body->clear_hp_steps();
  Spawn* arm =
      boss.mutable_difficulties(0)->mutable_phases(0)->mutable_spawns(0);
  arm->mutable_vanish()->set_mob("body");
  arm->mutable_vanish()->set_hp_pct(20);
  BossRun run("zakum", boss, 0);
  run.Advance(*state, kBossCountdownSeconds);
  bool armed_below_a_fifth = false;
  while (!run.done() && run.state() == BossRunState::kFighting) {
    run.Advance(*state, 0.05);
    const double body_hp = HpOf(run, "Zakum");
    armed_below_a_fifth |=
        body_hp >= 0.0 && body_hp <= 0.2 && HpOf(run, "Zakum's Arm") > 0.0;
  }
  EXPECT_FALSE(armed_below_a_fifth);
  EXPECT_TRUE(run.won());
}

// The body shields the arm every second; the arm, hit from its zone, ends
// healthier for it.
TEST(BossRunTest, AShieldInASoloRunLandsOnItsClock) {
  std::vector<double> arm;
  for (bool shielded : {false, true}) {
    std::unique_ptr<GameState> state = MakeState(1000000, 1000);
    Boss boss = ZonedBoss();
    BossPhase* phase = boss.mutable_difficulties(0)->mutable_phases(0);
    phase->mutable_player_spots()->SwapElements(0, 1);
    phase->mutable_zones(0)->set_spots(0, 0);
    if (shielded) {
      SpawnShield* shield = phase->mutable_spawns(1)->mutable_shield();
      shield->set_interval_ms(1000);
      shield->set_percent(10);
      shield->add_mobs("arm");
    }
    BossRun run("zakum", boss, 0);
    run.Advance(*state, kBossCountdownSeconds);
    for (int i = 0; i < 50; ++i) {
      run.Advance(*state, 0.1);
    }
    arm.push_back(HpOf(run, "Zakum's Arm"));
  }
  EXPECT_LT(arm[0], 1.0);
  EXPECT_GT(arm[1], arm[0]);
}

// Two rooms side by side, three columns each: the arm alone in the first,
// the body in the second. Each room has two spots on its floor.
Boss RoomsBoss() {
  Boss boss;
  boss.set_name("Zakum");
  BossDifficulty* normal = boss.add_difficulties();
  normal->set_name("Normal");
  normal->set_time_limit_seconds(300);
  BossPhase* phase = normal->add_phases();
  phase->set_arena_width(6);
  phase->set_arena_height(2);
  phase->set_placement(ZONE_PLACEMENT_SPREAD);
  for (int room = 0; room < 2; ++room) {
    Spawn* spawn = phase->add_spawns();
    spawn->set_mob(room == 0 ? "arm" : "body");
    spawn->set_zone(room + 1);
    spawn->add_spots()->set_x(3 * room + 1);
    PhaseZone* zone = phase->add_zones();
    zone->mutable_room()->set_x(3 * room);
    zone->mutable_room()->set_width(3);
    zone->mutable_room()->set_bgm(room == 0 ? "spring" : "summer");
    for (int x : {0, 2}) {
      zone->add_spots(phase->player_spots_size());
      ArenaSpot* spot = phase->add_player_spots();
      spot->set_x(3 * room + x);
      spot->set_y(1);
    }
  }
  return boss;
}

TEST(BossRunTest, APlayerSeesOnlyTheRoomTheyArePlacedIn) {
  std::unique_ptr<GameState> state = MakeState(20, 1000000000);
  Boss boss = RoomsBoss();
  BossRun run("zakum", boss, 0);
  run.Advance(*state, kBossCountdownSeconds);
  EXPECT_EQ(run.view_left(), 0);
  EXPECT_EQ(run.arena_width(), 3);
  EXPECT_EQ(run.bgm(), "spring");

  for (int i = 0; i < 200 && HpOf(run, "Zakum's Arm") > 0.0; ++i) {
    run.Advance(*state, 0.1);
  }
  run.Advance(*state, 0.1);
  // The arm's room is empty now, so the player walks to the body's, which
  // takes the phase gap's pause.
  EXPECT_EQ(run.view_left(), 0);
  run.Advance(*state, kBossPhaseGapSeconds - 0.2);
  EXPECT_EQ(run.view_left(), 0);
  run.Advance(*state, 0.2);
  EXPECT_EQ(run.view_left(), 3);
  EXPECT_EQ(run.player_spot().x(), 3);
  EXPECT_EQ(run.bgm(), "summer");
  EXPECT_EQ(run.state(), BossRunState::kFighting);
}

TEST(BossRunTest, ARoomsWallsHoldThePlayerAndItsMonster) {
  std::unique_ptr<GameState> state = MakeState(1000000000, 1000000000);
  Boss boss = RoomsBoss();
  BossPhase* phase = boss.mutable_difficulties(0)->mutable_phases(0);
  ArenaWalk* walk = phase->mutable_spawns(0)->mutable_walk();
  walk->set_interval_ms(100);
  walk->set_range(ArenaWalk::RANGE_ROW);
  BossRun run("zakum", boss, 0);
  run.Advance(*state, kBossCountdownSeconds);
  run.MovePlayer(1, 0);
  run.MovePlayer(1, 0);
  EXPECT_EQ(run.player_spot().x(), 2);
  std::set<int> walked;
  for (int i = 0; i < 50; ++i) {
    run.Advance(*state, 0.1);
    for (const BossSlot& slot : run.arena()->slots()) {
      if (slot.name == "Zakum's Arm") {
        walked.insert(slot.x);
      }
    }
  }
  EXPECT_EQ(walked, (std::set<int>{0, 1, 2}));
}

TEST(BossRunTest, RunningOutOfTimeEndsTheFight) {
  std::unique_ptr<GameState> state = MakeState(1000000000, 1);
  Boss boss = TwoPhaseBoss(5);
  BossRun run("zakum", boss, 0);
  RunToEnd(run, *state);

  EXPECT_EQ(run.state(), BossRunState::kTimedOut);
  EXPECT_FALSE(run.won());
  EXPECT_DOUBLE_EQ(run.seconds_left(), 0.0);
  EXPECT_EQ(run.phase(), 1);
}

// A phase with its own clock cuts the fight's to it as the phase begins, and
// running that out loses the fight. The fight's own time keeps counting from
// the start, and a clock longer than what is left changes nothing.
TEST(BossRunTest, APhaseClockCutsTheFightsClockAndLosesIt) {
  std::unique_ptr<GameState> state = MakeState(40, 1000000000);
  Boss boss = TwoPhaseBoss();
  boss.mutable_difficulties(0)->mutable_phases(1)->set_time_limit_seconds(10);
  BossRun run("zakum", boss, 0);
  while (!run.done() && run.phase() < 2) {
    run.Advance(*state, 0.05);
  }
  ASSERT_EQ(run.phase(), 2);
  EXPECT_LE(run.seconds_left(), 10.0);
  const double started = run.FightSeconds();
  EXPECT_GT(started, kBossPhaseGapSeconds);
  RunToEnd(run, *state);
  EXPECT_EQ(run.state(), BossRunState::kTimedOut);
  EXPECT_EQ(run.phase(), 2);
  EXPECT_NEAR(run.FightSeconds(), started + 10.0, 0.1);

  boss.mutable_difficulties(0)->mutable_phases(1)->set_time_limit_seconds(400);
  std::unique_ptr<GameState> again = MakeState(40, 1000000000);
  BossRun longer("zakum", boss, 0);
  while (!longer.done() && longer.phase() < 2) {
    longer.Advance(*again, 0.05);
  }
  EXPECT_NEAR(longer.seconds_left() + longer.FightSeconds(), 300.0, 1e-9);
}

// Hard Lucid's last phase readies every cooldown: a buff spent in the first
// phase goes up again in a second that resets them, and only then.
TEST(BossRunTest, APhaseThatResetsCooldownsReadiesThem) {
  Skill rage;
  rage.set_name("Rage");
  rage.set_kind(SKILL_KIND_ACTIVE);
  PlaceIn(rage, JOB_ADVANCEMENT_SWORDMAN);
  rage.set_max_level(1);
  rage.set_cooldown_seconds(1000.0);
  rage.mutable_buff()->set_duration_seconds(0.5);
  rage.mutable_buff()->mutable_base()->set_damage_pct(0.1);
  for (bool reset : {false, true}) {
    GameState state(DropEquips(), {}, DropItems(),
                    {{"arm", MakeMob("Zakum's Arm", 40, 0)},
                     {"body", MakeMob("Zakum", 1000000000, 0)}},
                    {}, {{"rage", rage}});
    while (state.character.proto().level() < 30) {
      state.character.LevelUp();
    }
    state.character.AdvanceJob(JOB_SWORDMAN);
    ASSERT_TRUE(state.character.LearnSkill(rage, 1));
    state.character.PickUp(std::make_unique<EquipInstance>(PlainSword()));
    state.character.Equip(0);
    Boss boss = TwoPhaseBoss();
    boss.mutable_difficulties(0)->mutable_phases(1)->set_reset_cooldowns(reset);
    BossRun run("zakum", boss, 0);
    bool raised = false;
    while (!run.done() && run.phase() < 2) {
      run.Advance(state, 0.05);
      raised = raised || run.members()[0].buff_count > 0;
    }
    ASSERT_EQ(run.phase(), 2);
    ASSERT_TRUE(raised);
    run.Advance(state, 0.05);
    run.Advance(state, 0.05);
    EXPECT_EQ(run.members()[0].buff_count, reset ? 1 : 0);
  }
}

// A win holds its last moment on screen, but an abort doesn't. The player chose
// to leave, so there's nothing left to watch.
TEST(BossRunTest, AbortingEndsItWithNoClosingBeat) {
  std::unique_ptr<GameState> state = MakeState(1000000000, 1);
  Boss boss = TwoPhaseBoss();
  BossRun run("zakum", boss, 0);
  run.Advance(*state, kBossCountdownSeconds);
  run.Abort();
  EXPECT_EQ(run.state(), BossRunState::kAborted);
  EXPECT_TRUE(run.done());

  // A finished run doesn't advance.
  double left = run.seconds_left();
  run.Advance(*state, 10.0);
  EXPECT_DOUBLE_EQ(run.seconds_left(), left);
}

// Leaving during the end pause once dropped the clear after it had paid, so a
// daily boss could be farmed without limit.
TEST(BossRunTest, AbortingAPaidWinStillCountsAsAClear) {
  std::unique_ptr<GameState> state = MakeState();
  Boss boss = RewardingBoss(/*mark_chance=*/0.0);
  BossRun run("zakum", boss, 0);
  for (int i = 0; i < 100000 && !run.won(); ++i) {
    run.Advance(*state, 0.05);
  }
  ASSERT_TRUE(run.won());
  ASSERT_FALSE(run.done());
  run.Abort();
  EXPECT_TRUE(run.won());
  EXPECT_TRUE(run.done());
}

// A clear pays the reward table, and the run remembers what it paid so the
// clear card can list it.
TEST(BossRunTest, AClearPaysTheMesoAndTheCertainDrop) {
  std::unique_ptr<GameState> state = MakeState();
  Boss boss = RewardingBoss(/*mark_chance=*/0.0);
  BossRun run("zakum", boss, 0);
  RunToEnd(run, *state);

  ASSERT_TRUE(run.won());
  EXPECT_EQ(state->character.proto().meso(), 3062500);
  EXPECT_EQ(run.reward().meso, 3062500);
  EXPECT_EQ(run.reward().exp, 4611597);
  EXPECT_EQ(run.reward().honor, kBossClearHonor);
  // The reward, on top of what the levels gained from the fight's EXP are
  // worth.
  EXPECT_EQ(
      state->character.honor(),
      kBossClearHonor + HonorForLevels(1, state->character.proto().level()));
  ASSERT_EQ(run.reward().items.size(), 1u);
  EXPECT_EQ(run.reward().items[0].name, "Zakum's Soul Shard");
  EXPECT_EQ(run.reward().items[0].count, 1);
  EXPECT_EQ(state->character.CountItem(DropItems().at("shard")), 1);
}

// A clear's Sol Erda Energy is the whole table's for each member.
TEST(BossRunTest, AClearPaysItsSolErdaEnergy) {
  std::unique_ptr<GameState> state = MakeState();
  Boss boss = RewardingBoss(/*mark_chance=*/0.0);
  boss.mutable_difficulties(0)->set_sol_erda_energy(120);
  BossRun run("zakum", boss, 0);
  RunToEnd(run, *state);

  ASSERT_TRUE(run.won());
  EXPECT_EQ(run.reward().sol_erda_energy, 120);
  EXPECT_EQ(state->character.sol_erda_energy(), 120);
}

// A sim claims a clear it has already settled instead of playing it, so a
// claim must pay exactly what the played clear does.
TEST(BossRunTest, AClaimedClearPaysWhatAPlayedOneDoes) {
  std::unique_ptr<GameState> played = MakeState();
  std::unique_ptr<GameState> claimed = MakeState();
  Boss boss = RewardingBoss(/*mark_chance=*/0.0);
  BossRun fought("zakum", boss, 0);
  RunToEnd(fought, *played);
  BossRun claim("zakum", boss, 0);
  claim.ClaimClear(*claimed, 90.0);

  ASSERT_TRUE(claim.won());
  EXPECT_DOUBLE_EQ(claim.clear_seconds(), 90.0);
  EXPECT_EQ(claimed->character.proto().meso(),
            played->character.proto().meso());
  EXPECT_EQ(claimed->character.proto().level(),
            played->character.proto().level());
  EXPECT_EQ(claimed->character.proto().exp(), played->character.proto().exp());
  EXPECT_EQ(claimed->character.honor(), played->character.honor());
  EXPECT_EQ(claimed->character.CountItem(DropItems().at("shard")), 1);

  claim.ClaimClear(*claimed, 90.0);
  EXPECT_EQ(claimed->character.proto().meso(), played->character.proto().meso())
      << "a finished run pays once";
}

// A practice run is only the fight. It still keeps time, since beating the
// clock is the point.
TEST(BossRunTest, APracticeClearPaysNothingAndStillTimesItself) {
  std::unique_ptr<GameState> state = MakeState();
  Boss boss = RewardingBoss(/*mark_chance=*/1.0);
  int64_t exp = state->character.proto().exp();
  BossOptions practice_only;
  practice_only.set_practice(true);
  BossRun run("zakum", boss, 0, /*authority=*/nullptr, practice_only);
  RunToEnd(run, *state);

  ASSERT_TRUE(run.won());
  EXPECT_TRUE(run.practice());
  EXPECT_GT(run.clear_seconds(), 0.0);
  EXPECT_EQ(run.reward().meso, 0);
  EXPECT_EQ(run.reward().exp, 0);
  EXPECT_EQ(run.reward().honor, 0);
  EXPECT_TRUE(run.reward().items.empty());
  EXPECT_EQ(state->character.proto().meso(), 0);
  EXPECT_EQ(state->character.proto().exp(), exp);
  EXPECT_EQ(state->character.honor(), 0);
  EXPECT_EQ(state->character.CountOwned(DropEquips().at("mark")), 0);
}

// A drop with several rolls rolls each one, so a sure drop rolled four times
// pays four, and the reward card counts them.
TEST(BossRunTest, EachRollOfADropPays) {
  std::unique_ptr<GameState> state = MakeState();
  Boss boss = RewardingBoss(/*mark_chance=*/1.0);
  boss.mutable_difficulties(0)->mutable_drops(0)->set_rolls(4);
  boss.mutable_difficulties(0)->mutable_drops(1)->set_rolls(4);
  BossRun run("zakum", boss, 0);
  RunToEnd(run, *state);

  ASSERT_TRUE(run.won());
  EXPECT_EQ(state->character.CountOwned(DropEquips().at("mark")), 4);
  ASSERT_EQ(run.reward().items.size(), 2);
  for (const BossRewardItem& item : run.reward().items) {
    EXPECT_EQ(item.count, 4) << item.name;
  }
}

// A drop that never rolls still pays on its pity kill and only that one, and a
// practice run doesn't count toward it.
TEST(BossRunTest, PityPaysTheKillItNames) {
  std::unique_ptr<GameState> state = MakeState();
  Boss boss = RewardingBoss(/*mark_chance=*/0.0);
  MobDrop* mark = nullptr;
  for (MobDrop& drop : *boss.mutable_difficulties(0)->mutable_drops()) {
    if (drop.has_equip()) {
      mark = &drop;
    }
  }
  ASSERT_NE(mark, nullptr);
  mark->set_pity(2);
  BossOptions practice_only;
  practice_only.set_practice(true);
  BossRun practice("zakum", boss, 0, /*authority=*/nullptr, practice_only);
  RunToEnd(practice, *state);
  for (int clear = 1; clear <= 3; ++clear) {
    BossRun run("zakum", boss, 0);
    RunToEnd(run, *state);
    ASSERT_TRUE(run.won());
    EXPECT_EQ(state->character.CountOwned(DropEquips().at("mark")),
              clear >= 2 ? 1 : 0)
        << clear;
  }
}

// A pity kill pays exactly one, unrolled, even of a drop that would roll
// several.
TEST(BossRunTest, APityKillPaysOneUnrolled) {
  std::unique_ptr<GameState> state = MakeState();
  Boss boss = RewardingBoss(/*mark_chance=*/1.0);
  for (MobDrop& drop : *boss.mutable_difficulties(0)->mutable_drops()) {
    drop.set_rolls(4);
    drop.set_pity(1);
  }
  BossRun run("zakum", boss, 0);
  RunToEnd(run, *state);
  ASSERT_TRUE(run.won());
  EXPECT_EQ(state->character.CountOwned(DropEquips().at("mark")), 1);
  BossRun next("zakum", boss, 0);
  RunToEnd(next, *state);
  EXPECT_EQ(state->character.CountOwned(DropEquips().at("mark")), 5);
}

// Void drops keeps a sure equip from dropping and pays everything else. The
// kill doesn't count toward the equip's pity, which would spend it on nothing.
TEST(BossRunTest, VoidDropsPaysAllButEquips) {
  std::unique_ptr<GameState> state = MakeState();
  Boss boss = RewardingBoss(/*mark_chance=*/1.0);
  for (MobDrop& drop : *boss.mutable_difficulties(0)->mutable_drops()) {
    drop.set_pity(5);
  }
  BossOptions no_equips;
  no_equips.set_void_drops(true);
  BossRun run("zakum", boss, 0, /*authority=*/nullptr, no_equips);
  RunToEnd(run, *state);

  ASSERT_TRUE(run.won());
  EXPECT_GT(run.reward().meso, 0);
  EXPECT_GT(run.reward().exp, 0);
  ASSERT_EQ(run.reward().items.size(), 1);
  EXPECT_EQ(run.reward().items[0].name, "Zakum's Soul Shard");
  EXPECT_EQ(state->character.CountOwned(DropEquips().at("mark")), 0);
  ASSERT_EQ(state->account.boss_pity().size(), 1);
  EXPECT_NE(state->account.boss_pity()[0].drop(), "mark");
  EXPECT_TRUE(state->character.HasDefeated("zakum"));
}

// The first clear records the boss, names the skills it opens and pays its
// Noblesse SP; a second does neither, and a practice clear records nothing.
TEST(BossRunTest, OnlyFirstRealClearPaysNoblesse) {
  std::unique_ptr<GameState> state = MakeState();
  Skill spider;
  spider.set_name("True Arachnid Reflection");
  spider.set_unlock_boss("zakum");
  state->MutateSkills([&](auto& skills) { skills[spider.name()] = spider; });
  Boss boss = RewardingBoss(/*mark_chance=*/0.0);
  state->MutateBosses([&](auto& bosses) { bosses["zakum"] = boss; });

  BossOptions practice_only;
  practice_only.set_practice(true);
  BossRun practice("zakum", boss, 0, /*authority=*/nullptr, practice_only);
  RunToEnd(practice, *state);
  ASSERT_TRUE(practice.won());
  EXPECT_FALSE(state->character.HasDefeated("zakum"));
  EXPECT_EQ(practice.reward().noblesse_sp, 0);
  EXPECT_TRUE(state->account.solo_clears().empty());

  BossRun first("zakum", boss, 0);
  RunToEnd(first, *state);
  ASSERT_TRUE(first.won());
  EXPECT_TRUE(state->character.HasDefeated("zakum"));
  EXPECT_EQ(first.reward().skills,
            std::vector<std::string>({"True Arachnid Reflection"}));
  EXPECT_EQ(first.reward().noblesse_sp, 1);
  EXPECT_EQ(state->character.noblesse_sp(), 1);

  BossRun second("zakum", boss, 0);
  RunToEnd(second, *state);
  ASSERT_TRUE(second.won());
  EXPECT_TRUE(second.reward().skills.empty());
  EXPECT_EQ(second.reward().noblesse_sp, 0);
}

// Paid once: not once per phase, and not again while the win is on screen.
TEST(BossRunTest, TheRewardIsPaidOnlyOnce) {
  std::unique_ptr<GameState> state = MakeState();
  Boss boss = RewardingBoss(/*mark_chance=*/1.0);
  BossRun run("zakum", boss, 0);
  RunToEnd(run, *state);
  for (int i = 0; i < 20; ++i) {
    run.Advance(*state, 1.0);
  }

  EXPECT_EQ(state->character.proto().meso(), 3062500);
  EXPECT_EQ(run.reward().items.size(), 2u);
  EXPECT_EQ(state->character.CountOwned(DropEquips().at("mark")), 1);
}

// The clear card shows the fight's own time, not counting the countdown.
TEST(BossRunTest, AClearRemembersHowLongItTook) {
  std::unique_ptr<GameState> state = MakeState();
  Boss boss = RewardingBoss(/*mark_chance=*/0.0);
  BossRun run("zakum", boss, 0);
  RunToEnd(run, *state);

  ASSERT_TRUE(run.won());
  EXPECT_GT(run.clear_seconds(), 0.0);
  EXPECT_DOUBLE_EQ(
      run.clear_seconds(),
      boss.difficulties(0).time_limit_seconds() - run.seconds_left());
}

// The breakdown counts every line the player landed, including overkill, over
// the seconds they fought. The countdown and the gaps between phases don't
// count.
TEST(BossRunTest, TheBreakdownCountsEveryLineOverTheFightingSeconds) {
  std::unique_ptr<GameState> state = MakeState(40, 200);
  Boss boss = TwoPhaseBoss();
  BossRun run("zakum", boss, 0);
  RunToEnd(run, *state);

  ASSERT_TRUE(run.won());
  const DamageBreakdown& breakdown = run.breakdown();
  std::vector<BreakdownRow> rows = breakdown.Rows();
  ASSERT_EQ(rows.size(), 1u);
  EXPECT_EQ(rows[0].skill, "Attack");
  EXPECT_GE(rows[0].damage, 2 * 40 + 200);
  EXPECT_GT(rows[0].casts, 0);
  EXPECT_GE(rows[0].lines, rows[0].casts);
  EXPECT_NEAR(breakdown.seconds(), run.clear_seconds() - kBossPhaseGapSeconds,
              0.2);
}

TEST(BossRunTest, AFightThatRanOutOfTimePaysNothing) {
  std::unique_ptr<GameState> state = MakeState(1000000000, 1);
  Boss boss = RewardingBoss(/*mark_chance=*/1.0);
  boss.mutable_difficulties(0)->set_time_limit_seconds(5);
  BossRun run("zakum", boss, 0);
  RunToEnd(run, *state);

  ASSERT_EQ(run.state(), BossRunState::kTimedOut);
  EXPECT_EQ(run.clear_seconds(), 0.0);
  EXPECT_EQ(state->character.proto().meso(), 0);
  EXPECT_EQ(run.reward().meso, 0);
  EXPECT_EQ(run.reward().exp, 0);
  EXPECT_TRUE(run.reward().items.empty());
}

// Drop rate raises the chance of gear but never adds a copy. The mark the table
// guarantees is still one mark, however much drop gear is worn.
TEST(BossRunTest, DropRateDoesNotDoubleACertainPieceOfGear) {
  std::unique_ptr<GameState> state = MakeState();
  WearDropGear(*state, 200);

  Boss boss = RewardingBoss(/*mark_chance=*/1.0);
  boss.mutable_difficulties(0)->mutable_drops(1)->set_per_kill(0.0);
  BossRun run("zakum", boss, 0);
  RunToEnd(run, *state);

  ASSERT_TRUE(run.won());
  ASSERT_EQ(run.reward().items.size(), 1u);
  EXPECT_EQ(run.reward().items[0].count, 1);
  EXPECT_EQ(state->character.CountOwned(DropEquips().at("mark")), 1);
}

// A stackable does get extra copies: at 250% drop rate, the certain shard is
// two outright and a coin flip for a third.
TEST(BossRunTest, DropRateStacksACertainShard) {
  std::unique_ptr<GameState> state = MakeState();
  WearDropGear(*state, 150);

  Boss boss = RewardingBoss(/*mark_chance=*/0.0);
  BossRun run("zakum", boss, 0);
  RunToEnd(run, *state);

  ASSERT_TRUE(run.won());
  ASSERT_EQ(run.reward().items.size(), 1u);
  EXPECT_GE(run.reward().items[0].count, 2);
  EXPECT_LE(run.reward().items[0].count, 3);
  EXPECT_FALSE(run.reward().items[0].prize);
  EXPECT_EQ(state->character.CountItem(DropItems().at("shard")),
            run.reward().items[0].count);
}

// The card lists prizes separately from other drops, with their drop rate, so
// it can mark which rows the player came for and show the rarest first.
TEST(BossRunTest, AClearMarksWhichDropsArePrizesAndAtWhatRate) {
  std::unique_ptr<GameState> state = MakeState();
  Boss boss = RewardingBoss(/*mark_chance=*/1.0);
  BossRun run("zakum", boss, 0);
  RunToEnd(run, *state);

  ASSERT_EQ(run.reward().items.size(), 2u);
  EXPECT_TRUE(run.reward().items[0].prize);
  EXPECT_DOUBLE_EQ(run.reward().items[0].chance, 1.0);
  EXPECT_FALSE(run.reward().items[1].prize);
  EXPECT_DOUBLE_EQ(run.reward().items[1].chance, 1.0);
}

// A token counts as a prize too, since the shop trades it for gear. It's listed
// with the gear, not with the drops every clear pays.
TEST(BossRunTest, ATokenIsAPrize) {
  std::unique_ptr<GameState> state = MakeState();
  Boss boss = RewardingBoss(/*mark_chance=*/0.0);
  boss.mutable_difficulties(0)->mutable_drops(1)->set_item("token");
  BossRun run("zakum", boss, 0);
  RunToEnd(run, *state);

  ASSERT_EQ(run.reward().items.size(), 1u);
  EXPECT_EQ(run.reward().items[0].name, "Cygnus Shoulder Token");
  EXPECT_TRUE(run.reward().items[0].prize);
}

// A drop that fails its roll isn't on the card. Over many runs it lands about
// half the time, as the table says.
TEST(BossRunTest, AChanceDropIsRolledFor) {
  int landed = 0;
  for (int i = 0; i < 200; ++i) {
    std::unique_ptr<GameState> state = MakeState();
    Boss boss = RewardingBoss(/*mark_chance=*/0.5);
    BossRun run("zakum", boss, 0);
    RunToEnd(run, *state);
    ASSERT_TRUE(run.won());
    // The shard is certain, so a second row must be the accessory.
    if (run.reward().items.size() == 2u) {
      ++landed;
      EXPECT_EQ(run.reward().items[0].name, "Condensed Power Crystal");
    }
  }
  EXPECT_GT(landed, 60);
  EXPECT_LT(landed, 140);
}

// Hitting a monster shows damage numbers over it, and a monster nothing hit
// shows none.
TEST(BossRunTest, ASwingWritesNumbersOverWhatItHit) {
  std::unique_ptr<GameState> state = MakeState(1000000, 1);
  Boss boss = TwoPhaseBoss();
  BossRun run("zakum", boss, 0);
  EXPECT_TRUE(run.arena()->damage_writes().empty()) << "nothing has swung yet";

  run.Advance(*state, kBossCountdownSeconds + 1.0);
  ASSERT_FALSE(run.arena()->damage_writes().empty());
  ASSERT_FALSE(run.arena()->slots().empty());
  for (const DamageWrite& write : run.arena()->damage_writes()) {
    EXPECT_EQ(write.mob_id, run.arena()->slots()[0].id)
        << "one arm was in reach";
    EXPECT_FALSE(write.lines.empty());
    for (const DamageNumber& line : write.lines) {
      EXPECT_GE(line.damage, 1);
    }
  }
  EXPECT_FALSE(
      DamageColumn(run.arena()->damage_writes(), run.arena()->slots()[0].id)
          .empty());
  EXPECT_TRUE(
      DamageColumn(run.arena()->damage_writes(), run.arena()->slots()[1].id)
          .empty())
      << "the other arm was never hit";
}

// Each row above a monster keeps the newest number written to it, so a short
// attack after a tall one takes the bottom rows and leaves the rest showing.
TEST(BossRunTest, AShortAttackTakesTheBottomRowsAndLeavesTheRest) {
  std::vector<DamageWrite> writes;
  writes.push_back({7, Numbers(10, 100), 0.0, 0.25});
  writes.push_back({7, Numbers(6, 200), 0.0, 0.15});
  writes.push_back({7, Numbers(2, 300), 0.0, 0.05});

  std::vector<DamageRow> column = DamageColumn(writes, 7);
  ASSERT_EQ(column.size(), 10u) << "as tall as the tallest live write";
  for (int row = 0; row < 10; ++row) {
    ASSERT_TRUE(column[row].filled) << "row " << row;
    // The bottom two rows are from the last attack, the next four from the one
    // before it, and the top four still from the first.
    int64_t want = row < 2 ? 300 + row : row < 6 ? 200 + row : 100 + row;
    EXPECT_EQ(column[row].number.damage, want) << "row " << row;
  }

  // The first attack's time runs out first, and only the rows no later attack
  // reached disappear.
  writes[0].age = kDamageStackSeconds;
  column = DamageColumn(writes, 7);
  ASSERT_EQ(column.size(), 6u);
  EXPECT_EQ(column[0].number.damage, 300);
  EXPECT_EQ(column[5].number.damage, 205);
}

// A hit's numbers wait their turn. All the writes from one attack are queued
// together and appear one after another, so an attack with twelve hits flashes.
TEST(BossRunTest, AStrikeShowsNothingUntilItIsDue) {
  std::vector<DamageWrite> writes;
  writes.push_back({7, Numbers(1, 100), 0.0, 0.01});
  writes.push_back({7, Numbers(1, 200), kDamageStrikeSeconds, 0.01});

  std::vector<DamageRow> column = DamageColumn(writes, 7);
  ASSERT_EQ(column.size(), 1u);
  EXPECT_EQ(column[0].number.damage, 100) << "the second strike is not due";

  writes[0].age = writes[1].age = kDamageStrikeSeconds + 0.01;
  column = DamageColumn(writes, 7);
  ASSERT_EQ(column.size(), 1u);
  EXPECT_EQ(column[0].number.damage, 200) << "and now it is the fresher one";
}

// The numbers are an animation: they expire on their own, whether or not
// anything else happens.
TEST(BossRunTest, AWriteFadesAfterItsTime) {
  std::unique_ptr<GameState> state = MakeState(1000000, 1);
  Boss boss = TwoPhaseBoss();
  BossRun run("zakum", boss, 0);
  run.Advance(*state, kBossCountdownSeconds + 1.0);
  ASSERT_FALSE(run.arena()->damage_writes().empty());

  run.Advance(*state, kDamageStackSeconds);
  for (const DamageWrite& write : run.arena()->damage_writes()) {
    EXPECT_LT(write.showing(), kDamageStackSeconds);
  }
}

// A phase change clears the numbers. Their ids belong to the previous phase's
// encounter, and the new arena is a different one.
TEST(BossRunTest, APhaseChangeClearsTheNumbers) {
  std::unique_ptr<GameState> state = MakeState(1, 1000000);
  Boss boss = TwoPhaseBoss();
  BossRun run("zakum", boss, 0);
  run.Advance(*state, kBossCountdownSeconds);
  for (int i = 0; i < 200 && run.phase() == 1; ++i) {
    run.Advance(*state, 0.1);
  }
  ASSERT_EQ(run.phase(), 2);

  // Everything on screen belongs to the current phase. The arms left numbers,
  // and none survived the change.
  ASSERT_FALSE(run.arena()->slots().empty());
  for (const DamageWrite& write : run.arena()->damage_writes()) {
    EXPECT_EQ(write.mob_id, run.arena()->slots()[0].id);
  }
}

// In a party the fall aims where the server last put the players, not where
// this client has already moved, so every client aims at the same column.
TEST(BossRunTest, FollowedFallAimsAtServerSpots) {
  std::unique_ptr<GameState> state = MakeState(1000000000, 1);
  Boss boss = SpecialsBoss(false, true, 1000, 1000);
  TestAuthority authority(1);
  authority.fight_.players[0].spot = 1;
  authority.fight_.players[1].present = false;
  authority.fight_.seconds_left = 300.0;
  BossRun run("zakum", boss, 0, &authority);
  run.Advance(*state, 0.03);
  ASSERT_EQ(run.player_spot().x(), 6) << "this client's own position";
  authority.fight_.seconds_left = 300.0 - 1.03;
  run.Advance(*state, 0.03);
  ASSERT_EQ(run.arena()->slots().size(), 1u);
  EXPECT_EQ(run.arena()->slots()[0].x, 0);
  EXPECT_EQ(run.arena()->slots()[0].y, 0);
}

// The server's shield saved an arm this client had already reaped: it comes
// back, bar and all, at the server's HP.
TEST(BossRunTest, AFollowedRunBringsBackAMonsterAShieldSaved) {
  std::unique_ptr<GameState> state = MakeState(1000000, 1000000);
  Boss boss = TwoPhaseBoss();
  TestAuthority authority(2);
  BossRun run("zakum", boss, 0, &authority);
  run.Advance(*state, 0.1);
  authority.fight_.hp_fractions[0] = 0.0;
  run.Advance(*state, 0.1);
  ASSERT_FALSE(run.arena()->slots()[0].alive);

  authority.fight_.hp_fractions[0] = 0.3;
  authority.fight_.shields = {0.05, 0.0};
  authority.fight_.shields_left = {0.05, 0.0};
  run.Advance(*state, 0.1);
  EXPECT_TRUE(run.arena()->slots()[0].alive);
  EXPECT_TRUE(run.arena()->slots()[0].visible);
  EXPECT_NEAR(run.arena()->slots()[0].hp_fraction, 0.3, 0.01);
  EXPECT_GT(run.arena()->slots()[0].shield_fraction, 0.0);
  EXPECT_GT(run.phase_shield_fraction(), 0.0);
}

// A player keeps the spot they walked to, unless the server has placed the
// party again since.
TEST(BossRunTest, AFollowedRunTakesTheServersPlacement) {
  std::unique_ptr<GameState> state = MakeState(1000000000, 1000000000);
  Boss boss = ZonedBoss();
  TestAuthority authority(2);
  authority.fight_.players[1].present = false;
  BossRun run("zakum", boss, 0, &authority);
  run.Advance(*state, 0.1);
  ASSERT_EQ(run.player_spot().x(), 0);
  authority.fight_.players[0].spot = 1;
  run.Advance(*state, 0.1);
  EXPECT_EQ(run.player_spot().x(), 0);
  authority.fight_.placements = 1;
  run.Advance(*state, 0.1);
  EXPECT_EQ(run.player_spot().x(), 4);
}

TEST(BossRunTest, AFollowedRunWaitsToBeToldAnything) {
  std::unique_ptr<GameState> state = MakeState(1000000, 1000000);
  Boss boss = TwoPhaseBoss();
  TestAuthority authority(2);
  authority.open_ = false;
  BossRun run("zakum", boss, 0, &authority);

  run.Advance(*state, 10.0);
  EXPECT_EQ(run.state(), BossRunState::kCountdown);
  EXPECT_EQ(run.seconds_left(), 300.0);
  EXPECT_TRUE(authority.reported_.empty());
}

// A followed run reports its whole damage table as it goes, and ends showing
// everyone's: its own first and unnamed, then the rest as the authority lists
// them.
TEST(BossRunTest, AFollowedRunReportsItsBreakdownAndEndsOnEveryones) {
  std::unique_ptr<GameState> state = MakeState(1000000, 1000000);
  Boss boss = TwoPhaseBoss();
  TestAuthority authority(2);
  authority.fight_.players[0].account_id = "me";
  authority.fight_.players[1].account_id = "them";
  BossRun run("zakum", boss, 0, &authority);
  for (int step = 0; step < 20; ++step) {
    run.Advance(*state, 0.1);
  }
  ASSERT_EQ(authority.reported_breakdown_.size(), 1u);
  EXPECT_EQ(authority.reported_breakdown_[0].skill, "Attack");

  authority.fight_.state = BossRunState::kWon;
  authority.fight_.breakdowns = {{"me", "Dagger", {{"Attack", 1.0, 1, 1}}},
                                 {"them", "Wand", {{"Blizzard", 5.0, 1, 2}}}};
  run.Advance(*state, 0.1);
  std::vector<PlayerBreakdown> all = run.breakdowns();
  ASSERT_EQ(all.size(), 2u);
  EXPECT_EQ(all[0].name, "");
  EXPECT_DOUBLE_EQ(TotalDamage(all[0].rows), run.breakdown().total());
  EXPECT_EQ(all[1].name, "Wand");
  EXPECT_EQ(all[1].rows[0].skill, "Blizzard");
}

TEST(BossRunTest, AFollowedRunShowsTheMonstersThroughTheCountIn) {
  std::unique_ptr<GameState> state = MakeState(1000000, 1000000);
  Boss boss = TwoPhaseBoss();
  TestAuthority authority(2);
  authority.fight_.state = BossRunState::kCountdown;
  authority.fight_.countdown_left = 2.0;
  BossRun run("zakum", boss, 0, &authority);

  run.Advance(*state, 0.1);
  run.Advance(*state, 0.1);
  EXPECT_EQ(run.state(), BossRunState::kCountdown);
  ASSERT_EQ(run.arena()->slots().size(), 2u);
  EXPECT_DOUBLE_EQ(run.arena()->slots()[0].hp_fraction, 1.0);
  EXPECT_TRUE(authority.reported_.empty());
}

TEST(BossRunTest, AFollowedRunTakesTheClockAndThePhaseItIsGiven) {
  std::unique_ptr<GameState> state = MakeState(1000000, 1000000);
  Boss boss = TwoPhaseBoss();
  TestAuthority authority(2);
  authority.fight_.seconds_left = 42.0;
  BossRun run("zakum", boss, 0, &authority);
  run.Advance(*state, 0.1);

  EXPECT_EQ(run.state(), BossRunState::kFighting);
  EXPECT_EQ(run.seconds_left(), 42.0);
  EXPECT_EQ(run.phase(), 1);
  ASSERT_EQ(run.members().size(), 2u);
  // This player comes first, whoever the server lists first.
  EXPECT_TRUE(run.members()[0].name.empty());
  EXPECT_EQ(run.members()[1].name, "Wand");
  EXPECT_EQ(run.members()[1].spot, 1);

  authority.fight_.phase = 1;
  authority.fight_.hp_fractions.assign(1, 1.0);
  run.Advance(*state, 0.1);
  EXPECT_EQ(run.phase(), 2);
}

// The total of everything a run has reported to the party.
int64_t Landed(const std::vector<SharedLine>& lines) {
  int64_t total = 0;
  for (const SharedLine& line : lines) {
    total += line.damage;
  }
  return total;
}

TEST(BossRunTest, AFollowedRunReportsWhatItLanded) {
  std::unique_ptr<GameState> state = MakeState(1000000, 1000000);
  Boss boss = TwoPhaseBoss();
  TestAuthority authority(2);
  BossRun run("zakum", boss, 0, &authority);
  for (int i = 0; i < 40 && authority.reported_.empty(); ++i) {
    run.Advance(*state, 0.1);
  }

  ASSERT_FALSE(authority.reported_.empty());
  EXPECT_EQ(authority.reported_phase_, 0);
  EXPECT_EQ(authority.reported_spot_, 0);
  EXPECT_FALSE(authority.reported_attack_.empty());
  // Match by slot, not monster id, since each client hands out its own ids.
  for (const SharedLine& line : authority.reported_) {
    EXPECT_GE(line.slot, 0);
    EXPECT_LT(line.slot, 2);
    EXPECT_GT(line.damage, 0);
  }
  // The same numbers the player saw, so the two can't drift apart.
  int64_t drawn = 0;
  for (const DamageWrite& write : run.arena()->damage_writes()) {
    for (const DamageNumber& number : write.lines) {
      drawn += number.damage;
    }
  }
  EXPECT_GT(drawn, 0);
}

// The screen runs at kBossFightStep and the network at kFightPublishInterval,
// so a fight advanced at the screen's rate must still report at the network's.
TEST(BossRunTest, AFollowedRunReportsOnTheWiresBeatAndLosesNoLine) {
  std::unique_ptr<GameState> state = MakeState(1000000, 1000000);
  Boss boss = TwoPhaseBoss();
  TestAuthority authority(2);
  BossRun run("zakum", boss, 0, &authority);

  const double kStep = kBossFightStep.count() / 1000.0;
  const double kSeconds = 3.0;
  for (int i = 0; i < static_cast<int>(kSeconds / kStep); ++i) {
    run.Advance(*state, kStep);
  }

  // One report per network beat, not one per step (a step is shorter).
  int beats = static_cast<int>(kSeconds * 1000 / kFightPublishInterval.count());
  EXPECT_NEAR(authority.reports_, beats, 1);
  EXPECT_LT(authority.reports_, static_cast<int>(kSeconds / kStep));

  // No lines are lost between reports: the same fight advanced one beat at a
  // time reports every line the faster-stepped one did.
  TestAuthority slow(2);
  BossRun paced("zakum", boss, 0, &slow);
  const double kBeat = kFightPublishInterval.count() / 1000.0;
  for (int i = 0; i < static_cast<int>(kSeconds / kBeat); ++i) {
    paced.Advance(*state, kBeat);
  }
  EXPECT_EQ(Landed(authority.reported_), Landed(slow.reported_));
  EXPECT_GT(Landed(authority.reported_), 0);
}

TEST(BossRunTest, TheSharedRosterSaysWhatIsLeft) {
  std::unique_ptr<GameState> state = MakeState(1000000, 1000000);
  Boss boss = TwoPhaseBoss();
  TestAuthority authority(2);
  BossRun run("zakum", boss, 0, &authority);
  run.Advance(*state, 0.1);
  ASSERT_EQ(run.arena()->slots().size(), 2u);

  // The party's damage to the first monster, which this client never attacked.
  authority.fight_.hp_fractions[0] = 0.25;
  run.Advance(*state, 0.1);
  EXPECT_NEAR(run.arena()->slots()[0].hp_fraction, 0.25, 0.001);

  authority.fight_.hp_fractions[0] = 0.0;
  run.Advance(*state, 0.1);
  EXPECT_FALSE(run.arena()->slots()[0].alive);
}

TEST(BossRunTest, EverybodysNumbersAreDrawnAndHeldApart) {
  std::unique_ptr<GameState> state = MakeState(1000000, 1000000);
  Boss boss = TwoPhaseBoss();
  TestAuthority authority(2);
  BossRun run("zakum", boss, 0, &authority);
  // Far enough in that this player has landed an attack of their own.
  for (int i = 0; i < 40 && run.arena()->damage_writes().empty(); ++i) {
    run.Advance(*state, 0.1);
  }
  authority.OtherLanded(0, 1234);
  run.Advance(*state, 0.1);

  EXPECT_FALSE(run.arena()->damage_writes().empty()) << "mine are written rows";
  ASSERT_EQ(run.arena()->damage_stacks().size(), 1u)
      << "and theirs a stack beside";
  EXPECT_EQ(run.arena()->damage_stacks()[0].owner, 1);
  ASSERT_EQ(run.arena()->damage_stacks()[0].lines.size(), 1u);
  EXPECT_EQ(run.arena()->damage_stacks()[0].lines[0].damage, 1234);

  // One stack per player per source: a player's new numbers replace their own
  // old ones, and never touch this player's.
  authority.OtherLanded(0, 4321);
  run.Advance(*state, 0.1);
  ASSERT_EQ(run.arena()->damage_stacks().size(), 1u);
  EXPECT_EQ(run.arena()->damage_stacks()[0].lines[0].damage, 4321);
  for (const DamageWrite& write : run.arena()->damage_writes()) {
    for (const DamageNumber& number : write.lines) {
      EXPECT_NE(number.damage, 4321);
    }
  }
}

TEST(BossRunTest, AWalkPassesOverSomebodyElsesSpot) {
  std::unique_ptr<GameState> state = MakeState(1000000, 1000000);
  Boss boss = WalkableBoss();
  TestAuthority authority(2);
  authority.fight_.players[1].spot = kFloorRight;
  BossRun run("zakum", boss, 0, &authority);
  run.Advance(*state, 0.1);
  ASSERT_EQ(run.members()[0].spot, kFloorMiddle);

  // The right end of the floor is taken, so walking right skips past it to the
  // ledge above instead of stopping short or standing on someone.
  run.MovePlayer(1, 0);
  EXPECT_EQ(run.members()[0].spot, kLedgeRight);
  run.MovePlayer(0, 1);
  EXPECT_EQ(run.members()[0].spot, kFloorMiddle)
      << "someone is under the ledge, so Down lands beside them";
}

TEST(BossRunTest, APlayerWhoLeavesGoesFromTheArena) {
  std::unique_ptr<GameState> state = MakeState(1000000, 1000000);
  Boss boss = WalkableBoss();
  TestAuthority authority(2);
  authority.fight_.players[1].spot = kFloorRight;
  BossRun run("zakum", boss, 0, &authority);
  run.Advance(*state, 0.1);
  ASSERT_EQ(run.members().size(), 2u);

  authority.fight_.players[1].present = false;
  authority.OtherLanded(0, 1234);
  run.Advance(*state, 0.1);

  // Their panel is removed, nothing more of theirs is drawn, and the spot they
  // stood on is free to walk to again.
  ASSERT_EQ(run.members().size(), 1u);
  for (const DamageStack& stack : run.arena()->damage_stacks()) {
    EXPECT_EQ(stack.owner, 0);
  }
  run.MovePlayer(1, 0);
  EXPECT_EQ(run.members()[0].spot, kFloorRight);
}

TEST(BossRunTest, ASharedClearPaysEachOfThemAShare) {
  std::unique_ptr<GameState> state = MakeState(1000000, 1000000);
  Boss boss = RewardingBoss(/*mark_chance=*/0.0);
  TestAuthority authority(2);
  authority.fight_.share_count = 2;
  BossRun run("zakum", boss, 0, &authority);
  run.Advance(*state, 0.1);

  authority.fight_.state = BossRunState::kWon;
  run.Advance(*state, 0.1);
  ASSERT_TRUE(run.won());
  EXPECT_EQ(run.share_count(), 2);
  // Half the meso, and all of the EXP and honor.
  EXPECT_EQ(run.reward().meso, boss.difficulties(0).meso() / 2);
  EXPECT_EQ(run.reward().exp, boss.difficulties(0).exp());
  EXPECT_EQ(run.reward().honor, kBossClearHonor);
  // The authority hands out the drops. It gave none, so none were paid, even
  // though the table says the shard is certain.
  EXPECT_TRUE(run.reward().items.empty());
}

// A shared run rolls nothing. It pays exactly the drops it was given.
TEST(BossRunTest, ASharedClearPaysTheDropsItWasDealt) {
  std::unique_ptr<GameState> state = MakeState(1000000, 1000000);
  Boss boss = RewardingBoss(/*mark_chance=*/1.0);
  TestAuthority authority(2);
  authority.fight_.share_count = 2;
  SharedAward award;
  award.drop.set_item("shard");
  award.count = 3;
  authority.fight_.awards.push_back(award);
  BossRun run("zakum", boss, 0, &authority);
  run.Advance(*state, 0.1);

  authority.fight_.state = BossRunState::kWon;
  run.Advance(*state, 0.1);
  ASSERT_TRUE(run.won());
  ASSERT_EQ(run.reward().items.size(), 1u);
  EXPECT_EQ(run.reward().items[0].name, "Zakum's Soul Shard");
  EXPECT_EQ(run.reward().items[0].count, 3);
  EXPECT_EQ(state->character.CountItem(DropItems().at("shard")), 3);
  // The mark is certain in the table but wasn't given, so it wasn't paid.
  EXPECT_EQ(state->character.CountOwned(DropEquips().at("mark")), 0);
}

// The run tells the authority its Item Drop Rate, because the clear rolls
// against the best one in the party, and only the drops its pity makes due.
TEST(BossRunTest, ASharedRunReportsItsDropRateAndPity) {
  std::unique_ptr<GameState> state = MakeState(1000000, 1000000);
  WearDropGear(*state, 50);

  Boss boss = RewardingBoss();
  boss.mutable_difficulties(0)->mutable_drops(0)->set_pity(2);
  boss.mutable_difficulties(0)->mutable_drops(1)->set_pity(1);
  TestAuthority authority(2);
  BossRun run("zakum", boss, 0, &authority);
  run.Advance(*state, 0.1);

  EXPECT_DOUBLE_EQ(authority.reported_drop_pct_, 0.5);
  EXPECT_EQ(authority.reported_pity_, std::vector<std::string>({"shard"}));
}

// A 6th job Bow Master with a plain filler and an Ascent that takes
// `ascent_share` of TwoPhaseBoss in one cast.
std::unique_ptr<GameState> AscentHolder(double ascent_share) {
  Skill filler;
  filler.set_name("Volley");
  filler.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(filler, JOB_ADVANCEMENT_ARCHER);
  filler.set_max_level(1);
  filler.set_base_delay_ms(600);
  filler.set_lines(5);
  filler.mutable_base()->set_skill_pct(1.0);
  Skill ascent;
  ascent.set_name("Ascent");
  ascent.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(ascent, JOB_ADVANCEMENT_BOW_MASTER_VI);
  ascent.set_hexa_node(HEXA_NODE_KIND_ASCENT);
  ascent.set_max_level(1);
  ascent.set_base_delay_ms(1000);
  ascent.set_fixed_delay(true);
  ascent.set_lines(100);
  ascent.mutable_base()->set_skill_pct(1.0);
  std::unique_ptr<GameState> state = std::make_unique<GameState>(
      DropEquips(), std::map<std::string, Scroll>{}, DropItems(),
      std::map<std::string, Mob>{{"arm", MakeMob("Zakum's Arm", 1, 0)},
                                 {"body", MakeMob("Zakum", 1, 0)}},
      std::map<std::string, MapData>{},
      std::map<std::string, Skill>{{"volley", filler}, {"ascent", ascent}});
  while (state->character.proto().job_stage() < kSixthJobStage) {
    state->character.AdvanceJob(JOB_BOW_MASTER);
  }
  while (state->character.sp(1) < 1) {
    state->character.LevelUp();
  }
  EXPECT_TRUE(state->character.LearnSkill(filler, 1));
  const HexaPrice price = HexaNodePrice(HEXA_NODE_KIND_ASCENT, 0, 1);
  state->character.AddSolErdaEnergy(price.energy);
  state->character.AddSolErdaFragments(price.fragments);
  EXPECT_TRUE(state->character.LearnSkill(ascent, 1));
  EquipPrototype bow;
  bow.set_name("Bow");
  bow.set_equip_type(EQUIP_TYPE_BOW);
  bow.set_equip_slot(EQUIP_SLOT_PRIMARY_WEAPON);
  bow.mutable_base_stats()->set_attack(100);
  state->character.PickUp(std::make_unique<EquipInstance>(bow));
  state->character.Equip(0);
  // A low-level character, so the monsters match it.
  state->MutateMobs([&](auto& mobs) {
    for (const char* mob : {"arm", "body"}) {
      mobs[mob].set_level(state->character.proto().level());
    }
  });
  // Each monster gets HP enough that one Ascent is `ascent_share` of the
  // fight's three (two arms and the body).
  Boss boss = TwoPhaseBoss();
  CombatParams params =
      ComputeBossParams(*state, "zakum", boss.difficulties(0), 0);
  double cast = 0.0;
  for (const AttackOption& attack : params.attacks) {
    if (attack.name == "Ascent") {
      cast = attack.damage_per_hit[0];
    }
  }
  EXPECT_GT(cast, 0.0);
  int64_t hp = static_cast<int64_t>(cast / ascent_share / 3.0);
  state->MutateMobs([&](auto& mobs) {
    for (const char* mob : {"arm", "body"}) {
      mobs[mob].set_max_hp(hp);
    }
  });
  return state;
}

// Ascent casts the fight's breakdown counts.
int64_t AscentsLanded(const BossRun& run) {
  for (const BreakdownRow& row : run.breakdown().Rows()) {
    if (row.skill == "Ascent") {
      return row.casts;
    }
  }
  return 0;
}

// The whole fight's HP when an Ascent was aimed, read the step before. Uses
// back to back read as one.
std::vector<double> AscentMarks(BossRun& run, GameState& state,
                                const std::vector<int64_t>& phase_hp) {
  std::vector<double> marks;
  double total = 0.0;
  for (int64_t hp : phase_hp) {
    total += static_cast<double>(hp);
  }
  double before = 1.0;
  bool aiming = false;
  for (int step = 0; step < 200000 && !run.done(); ++step) {
    run.Advance(state, 0.05);
    bool now = run.members()[0].attack_name == "Ascent";
    if (now && !aiming) {
      marks.push_back(before);
    }
    aiming = now;
    double left = 0.0;
    // phase() counts from 1.
    const int phase = run.phase() - 1;
    for (int i = 0; i < static_cast<int>(phase_hp.size()); ++i) {
      if (i == phase) {
        left += run.phase_hp_fraction() * static_cast<double>(phase_hp[i]);
      } else if (i > phase) {
        left += static_cast<double>(phase_hp[i]);
      }
    }
    before = left / total;
  }
  return marks;
}

// The three uses go out as the whole fight passes 75, 50 and 25%, each read
// just under its mark, so the opening pace reads as it always has.
TEST(BossRunTest, AscentsGoOutAtTheQuarterMarks) {
  std::unique_ptr<GameState> state = AscentHolder(0.1);
  Boss boss = TwoPhaseBoss(/*time_limit=*/100000);
  BossRun run("zakum", boss, 0);
  int64_t hp = state->catalogs.mobs().at("arm").max_hp();
  std::vector<double> marks = AscentMarks(run, *state, {2 * hp, hp});
  EXPECT_EQ(run.state(), BossRunState::kWon);
  ASSERT_EQ(marks.size(), 3u);
  for (int k = 0; k < 3; ++k) {
    EXPECT_LT(marks[k], 0.75 - 0.25 * k);
    EXPECT_GT(marks[k], 0.75 - 0.25 * k - 0.05);
  }
  EXPECT_EQ(AscentsLanded(run), 3);
}

// A phase on its own clock takes every use as it opens, and the first phase
// spends none, though it passes two marks.
TEST(BossRunTest, ATimedPhaseTakesEveryAscent) {
  std::unique_ptr<GameState> state = AscentHolder(0.1);
  Boss boss = TwoPhaseBoss(/*time_limit=*/100000);
  boss.mutable_difficulties(0)->mutable_phases(1)->set_time_limit_seconds(600);
  BossRun run("zakum", boss, 0);
  int64_t hp = state->catalogs.mobs().at("arm").max_hp();
  std::vector<double> marks = AscentMarks(run, *state, {2 * hp, hp});
  // Back to back from the body's full third, so aimed once without a break.
  ASSERT_EQ(marks.size(), 1u);
  EXPECT_NEAR(marks[0], 1.0 / 3.0, 1e-9);
  EXPECT_EQ(AscentsLanded(run), 3);
}

// A phase that dies mid-cast hands the rest of the cast to the next one: the
// Origin is pressed once in the fight and each strike lands once. Restarted
// as the body appeared, a 360s Origin went out again every phase.
TEST(BossRunTest, ACastCutByAPhaseEndCarriesOn) {
  Skill origin;
  origin.set_name("Origin");
  origin.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(origin, JOB_ADVANCEMENT_ARCHER);
  origin.set_max_level(1);
  origin.set_base_delay_ms(4000);
  origin.set_fixed_delay(true);
  origin.set_cooldown_seconds(360.0);
  origin.set_max_enemies(2);
  origin.set_lines(10);
  origin.set_casts(4);
  for (int ms : {1000, 2000, 3000, 3900}) {
    origin.add_strike_ms(ms);
  }
  origin.mutable_base()->set_skill_pct(10.0);
  std::unique_ptr<GameState> state = std::make_unique<GameState>(
      DropEquips(), std::map<std::string, Scroll>{}, DropItems(),
      std::map<std::string, Mob>{{"arm", MakeMob("Zakum's Arm", 1, 0)},
                                 {"body", MakeMob("Zakum", 1, 0)}},
      std::map<std::string, MapData>{},
      std::map<std::string, Skill>{{"origin", origin}});
  state->character.AdvanceJob(JOB_ARCHER);
  while (state->character.sp(1) < 1) {
    state->character.LevelUp();
  }
  ASSERT_TRUE(state->character.LearnSkill(origin, 1));
  EquipPrototype bow;
  bow.set_name("Bow");
  bow.set_equip_type(EQUIP_TYPE_BOW);
  bow.set_equip_slot(EQUIP_SLOT_PRIMARY_WEAPON);
  bow.mutable_base_stats()->set_attack(100);
  state->character.PickUp(std::make_unique<EquipInstance>(bow));
  state->character.Equip(0);
  state->MutateMobs([&](auto& mobs) {
    for (const char* mob : {"arm", "body"}) {
      mobs[mob].set_level(state->character.proto().level());
    }
  });
  Boss boss = TwoPhaseBoss(/*time_limit=*/30);
  CombatParams params =
      ComputeBossParams(*state, "zakum", boss.difficulties(0), 0);
  double strike = 0.0;
  for (const AttackOption& attack : params.attacks) {
    if (attack.name == "Origin") {
      strike = attack.damage_per_hit[0] / 4.0;
    }
  }
  ASSERT_GT(strike, 0.0);
  // Each strike fells an arm, so the phase ends on the second; the body
  // outlasts the fight.
  state->MutateMobs([&](auto& mobs) {
    mobs["arm"].set_max_hp(static_cast<int64_t>(strike * 0.9));
    mobs["body"].set_max_hp(static_cast<int64_t>(strike * 1000.0));
  });

  BossRun run("zakum", boss, 0);
  for (int step = 0; step < 100000 && !run.done(); ++step) {
    run.Advance(*state, 0.05);
  }
  ASSERT_GE(run.phase(), 2);
  int64_t strikes = 0;
  for (const BreakdownRow& row : run.breakdown().Rows()) {
    if (row.skill == "Origin") {
      strikes = row.casts;
    }
  }
  EXPECT_EQ(strikes, 4);
}

TEST(BossRunTest, HeadlessModesMatchVisualOutcomeAndGateArenaAndBreakdown) {
  Boss boss = RewardingBoss(/*mark_chance=*/0.0);
  auto visual_state = MakeState(/*arm_hp=*/10, /*body_hp=*/10);
  auto breakdown_state = MakeState(/*arm_hp=*/10, /*body_hp=*/10);
  auto headless_state = MakeState(/*arm_hp=*/10, /*body_hp=*/10);

  BossRun visual("zakum", boss, 0, nullptr, BossOptions(),
                 BossRunMode::kVisual);
  BossRun with_bd("zakum", boss, 0, nullptr, BossOptions(),
                  BossRunMode::kHeadlessWithBreakdown);
  BossRun headless("zakum", boss, 0, nullptr, BossOptions(),
                   BossRunMode::kHeadless);

  ASSERT_NE(visual.arena(), nullptr);
  EXPECT_EQ(with_bd.arena(), nullptr);
  EXPECT_EQ(headless.arena(), nullptr);

  // Mid-fight phase HP updates identically without an arena.
  for (int i = 0; i < 60 && visual.phase_hp_fraction() == 1.0; ++i) {
    visual.Advance(*visual_state, 0.1);
    with_bd.Advance(*breakdown_state, 0.1);
    headless.Advance(*headless_state, 0.1);
  }
  EXPECT_LT(headless.phase_hp_fraction(), 1.0);
  EXPECT_DOUBLE_EQ(headless.phase_hp_fraction(), visual.phase_hp_fraction());

  RunToEnd(visual, *visual_state, 0.05);
  RunToEnd(with_bd, *breakdown_state, 0.05);
  RunToEnd(headless, *headless_state, 0.05);

  ASSERT_TRUE(visual.won());
  ASSERT_TRUE(with_bd.won());
  ASSERT_TRUE(headless.won());
  EXPECT_EQ(headless.phase(), 2);
  EXPECT_DOUBLE_EQ(with_bd.clear_seconds(), visual.clear_seconds());
  EXPECT_DOUBLE_EQ(headless.clear_seconds(), visual.clear_seconds());
  EXPECT_EQ(headless.reward().meso, visual.reward().meso);
  EXPECT_EQ(headless.reward().exp, visual.reward().exp);
  EXPECT_EQ(with_bd.breakdown().total(), visual.breakdown().total());
  EXPECT_GT(with_bd.breakdown().total(), 0.0);
  EXPECT_TRUE(headless.breakdown().Rows().empty());
}

TEST(BossRunTest, SharedHeadlessRunStillReportsDamageAndTransitionsPhase) {
  auto state = MakeState(/*arm_hp=*/100000, /*body_hp=*/100000);
  Boss boss = TwoPhaseBoss();
  TestAuthority authority(2);
  authority.fight_.state = BossRunState::kFighting;
  BossRun run("zakum", boss, 0, &authority, BossOptions(),
              BossRunMode::kHeadless);
  EXPECT_EQ(run.arena(), nullptr);

  for (int i = 0; i < 40; ++i) {
    run.Advance(*state, 0.1);
  }
  int64_t reported = 0;
  for (const SharedLine& line : authority.reported_) {
    reported += line.damage;
  }
  EXPECT_GT(reported, 0);
  EXPECT_FALSE(authority.reported_breakdown_.empty());

  // Transition to phase 2 resets phase_started_ and clears stale landed lines.
  authority.fight_.phase = 1;
  authority.fight_.hp_fractions = {1.0};
  run.Advance(*state, 0.1);
  EXPECT_EQ(run.phase(), 2);
  EXPECT_DOUBLE_EQ(run.phase_hp_fraction(), 1.0);
}

}  // namespace
}  // namespace ms
