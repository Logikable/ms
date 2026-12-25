#include "analysis/progression/climb.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <future>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "absl/flags/flag.h"
#include "absl/strings/ascii.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/str_join.h"
#include "analysis/drop_use.h"
#include "analysis/exact.h"
#include "analysis/plan/ability_plan.h"
#include "analysis/plan/alt_plan.h"
#include "analysis/plan/buff_plan.h"
#include "analysis/plan/gear_plan.h"
#include "analysis/plan/hyper_plan.h"
#include "analysis/plan/skill_plan.h"
#include "analysis/progression/alts.h"
#include "analysis/progression/bossing.h"
#include "analysis/progression/climb_checkpoint.h"
#include "analysis/progression/climb_notes.h"
#include "analysis/progression/climb_record.h"
#include "analysis/progression/climb_stats.h"
#include "analysis/progression/farm.h"
#include "analysis/progression/flags.h"
#include "analysis/progression/gear_reached.h"
#include "analysis/progression/income.h"
#include "analysis/progression/points.h"
#include "analysis/progression/potentials.h"
#include "analysis/progression/retool.h"
#include "analysis/progression/session.h"
#include "analysis/sim_checkpoint.pb.h"
#include "analysis/sim_gear.h"
#include "analysis/sim_jobs.h"
#include "analysis/sim_world.h"
#include "src/character/account/link.h"
#include "src/character/account/noblesse_plan.h"
#include "src/character/character.h"
#include "src/character/character_stats.h"
#include "src/character/consumables.h"
#include "src/character/dailies.h"
#include "src/character/exp_table.h"
#include "src/character/matrix/hyper_stats.h"
#include "src/character/stat_preset.h"
#include "src/combat/boss/liberation.h"
#include "src/combat/combat.h"
#include "src/combat/encounter.h"
#include "src/game_state.h"
#include "src/item/equip_instance.h"
#include "src/protos/character.pb.h"
#include "src/protos/equip.pb.h"
#include "src/sacred_dailies.h"

namespace ms {
namespace {

// Where the run stops, whether or not it reached the cap: the climb and the
// days after it share one budget.
double EndOfRun() {
  return absl::GetFlag(FLAGS_total_days) * kDaySeconds;
}

constexpr double kSacredRemeasureDays = 7.0;

void ClaimDailySymbols(Session& run) {
  const int64_t now = kSimEpoch + static_cast<int64_t>(run.seconds);
  const CharacterInstance& character = run.state.character;
  const bool available = DailiesAvailable(character.DailiesClaimedAt(), now);
  if (character.proto().job_stage() >= kSixthJobStage && available) {
    const int level = character.proto().level();
    const int sacred_power = character.sacred_power();
    if (Exact() || level != run.sacred_level ||
        sacred_power != run.sacred_power ||
        run.seconds - run.sacred_seconds >=
            kSacredRemeasureDays * kDaySeconds) {
      run.sacred_shares = SacredShares(MeasureSacredAreas(run.state));
      run.sacred_level = level;
      run.sacred_power = sacred_power;
      run.sacred_seconds = run.seconds;
    }
  }
  if (available) {
    ClaimDailies(run.state.character, run.state.equips, now, run.sacred_shares);
  }
}

void NoteBuffsBought(Session& run) {
  for (const ConsumableInfo& info : AllConsumables()) {
    if (run.state.character.ConsumableOwned(info.type)) {
      run.climb.buff_bought_at.emplace(info.name, run.seconds);
    }
  }
}

// What every look does after shopping for drops: buy the gear the character can
// now afford, then spend waiting points.
void Restock(Session& run) {
  // Absorb dropped mob symbols first so they don't fill the bag and block
  // the daily symbol claim.
  CollectSymbols(run.state.character);
  ClaimDailySymbols(run);
  const int64_t buff_unlocks_before = run.climb.ledger.buffs.bought;
  Retool(run.state, run.path, &run.taken, run.maps, run.purse, run.shopper,
         run.scout, run.planned, run.toggles, run.matrix, run.mapped,
         run.climb.ledger, &run.ring_memo, FamiliarPricesFor(run));
  if (run.climb.ledger.buffs.bought > buff_unlocks_before) {
    NoteBuffsBought(run);
    for (std::pair<const std::string, BossRetry>& entry : run.fights) {
      entry.second.lost = false;
    }
  }
  if (DailiesAvailable(run.state.character.DailiesClaimedAt(),
                       kSimEpoch + static_cast<int64_t>(run.seconds))) {
    ClaimDailySymbols(run);
    WearBestFromBag(run.state.character);
    CollectSymbols(run.state.character);
  }
  if (run.climb.drop_tracker != nullptr) {
    run.climb.drop_tracker->Look(run.state, run.shopper.life().held_spares_used,
                                 run.seconds / kDaySeconds);
  }
  SpendNoblessePoints(run);
  SpendLegionPlan(run);
  SpendHyperPoints(run);
  SpendHonor(run);
}

void NoteFarmed(Session& run, double farmed) {
  run.climb.map_seconds[run.state.current_map] += farmed;
  std::vector<int64_t>& days = run.climb.earned_by_day;
  const CharacterInstance& character = run.state.character;
  while (run.seconds >= static_cast<double>(days.size() + 1) * kDaySeconds) {
    days.push_back(run.purse.earned);
    const Ledger& ledger = run.climb.ledger;
    run.climb.energy_by_day.push_back(character.sol_erda_energy() +
                                      ledger.hexa_energy_spent);
    run.climb.fragments_by_day.push_back(character.sol_erda_fragments() +
                                         ledger.hexa_fragments_spent);
    run.climb.fragments_spent_by_day.push_back(ledger.hexa_fragments_spent);
    run.climb.energy_spent_by_day.push_back(ledger.hexa_energy_spent);
    run.climb.level_by_day.push_back(character.proto().level());
  }
}

// The player opens the game. The potion plan and the shopper's income come
// before gear: a buff that pays for itself multiplies every later meso. Alts
// come last, priced against the shelf the shopper just walked.
void TakeLook(Session& run, const CombatParams& params, const Yield& yield) {
  PlanBuffsFor(run, params, yield);
  NoteBuffsBought(run);
  SetShopperIncome(run, params, yield);
  run.purse.Note(run.state.character);
  Restock(run);
  ConsiderAlts(run);
}

// Resumes the climb from a checkpoint, or starts it from scratch.
void BeginClimb(Session& run, ClimbCursor& cursor) {
  if (ResumeClimb(run, &cursor)) {
    return;
  }
  Restock(run);
  run.next_look = NextLook(run.seconds, run.state.character.proto().level(),
                           &run.looks_left, run.rng);
  cursor.level = run.state.character.proto().level();
  cursor.stint = {cursor.level, 0.0, run.state.current_map,
                  HeldWeaponName(run.state.character)};
}

void EarnOver(Session& run, const CombatParams& params, const Yield& yield,
              double horizon, ClimbCursor& cursor) {
  double farmed = PayAltDebt(run, horizon);
  std::vector<int64_t> kills = KillsOver(yield, farmed, &cursor.carry);
  AwardCombatRewards(run.state, params, kills);
  NoteTokenChances(params, kills, run.climb);
  // The stretch is skipped rather than ticked, so potions are charged for it
  // here; AdvanceCombat, which does it in the game, never runs.
  DrinkBuffs(run.state, farmed, &run.climb.ledger.buffs);
  run.purse.Note(run.state.character);
  run.seconds += horizon;
  NoteFarmed(run, farmed);
}

// Closes the stint for the level just finished and starts the next one.
void NoteLevelReached(Session& run, ClimbCursor& cursor, int reached) {
  cursor.stint.seconds = run.seconds - cursor.level_began;
  run.climb.stints.push_back(cursor.stint);
  cursor.level_began = run.seconds;
  cursor.level = reached;
  NoteFrozenDrops(run.state, cursor.level, run.climb);
  NoteMilestones(run.state, cursor.level, run.seconds, run.purse, run.climb);
  NotePotentials(run.state, cursor.level, run.seconds, run.climb);
  for (int rung = 0; rung < kLinkRungsPerLine; ++rung) {
    if (reached >= kLinkRungLevels[rung] &&
        run.climb.rungs.seconds[rung] < 0.0) {
      run.climb.rungs.seconds[rung] = run.seconds;
      run.climb.rungs.meso[rung] = run.state.character.meso();
    }
  }
  if (reached >= 140 && run.climb.rungs.seconds_140 < 0.0) {
    run.climb.rungs.seconds_140 = run.seconds;
    run.climb.rungs.meso_140 = run.state.character.meso();
  }
  if (reached >= 200 && run.climb.rungs.seconds_200 < 0.0) {
    run.climb.rungs.seconds_200 = run.seconds;
    run.climb.rungs.meso_200 = run.state.character.meso();
  }
  cursor.stint = {cursor.level, 0.0, run.state.current_map,
                  HeldWeaponName(run.state.character)};
}

// Plays the character forward to the level cap, or until the give-up clock runs
// out.
void ClimbToCap(Session& run) {
  double give_up = EndOfRun();
  run.horizon = give_up;
  ClimbCursor cursor;
  BeginClimb(run, cursor);
  CombatParams params = ComputeCombatParams(run.state);
  while (cursor.level < run.stop_level && run.seconds < give_up) {
    NoteCheckpoint(run, cursor);
    Yield yield = MeasureYield(run.state, params);
    if (yield.died || yield.exp_per_second <= 0.0) {
      // No map they can survive, or nothing to earn on it. Pick a map again,
      // and if there's still none, let the give-up clock end the run rather
      // than spinning.
      PickMap(run.state, run.maps, run.shopper.power_per_meso(),
              run.shopper.yardstick());
      CombatParams again = ComputeCombatParams(run.state);
      if (again.encounter == params.encounter) {
        run.seconds = give_up;
        break;
      }
      params = again;
      continue;
    }
    // Skip to the next thing that changes anything: the next level, or the
    // player's next look. Nothing else changes in between.
    const Character& proto = run.state.character.proto();
    double to_level =
        (ExpToNextLevel(cursor.level) - proto.exp()) / yield.exp_per_second;
    double horizon = std::min(std::max(to_level, kStep),
                              std::max(run.next_look - run.seconds, kStep));
    horizon = std::min(horizon, give_up - run.seconds);
    EarnOver(run, params, yield, horizon, cursor);

    int reached = run.state.character.proto().level();
    bool levelled = reached != cursor.level;
    bool looked = false;
    if (run.seconds >= run.next_look) {
      run.next_look = NextLook(run.seconds, reached, &run.looks_left, run.rng);
      TakeLook(run, params, yield);
      looked = true;
    }
    if (levelled) {
      NoteLevelReached(run, cursor, reached);
      // The character got stronger whether or not anyone was watching, and the
      // fight is built from their current state.
      looked = true;
    }
    // After retooling, so fights use the gear this look bought rather than what
    // the last look left.
    if (looked && TakeOnBosses(run, reached, levelled)) {
      PickMap(run.state, run.maps, run.shopper.power_per_meso(),
              run.shopper.yardstick(), &run.mapped.ranked, /*full=*/false);
    }
    if (looked) {
      params = ComputeCombatParams(run.state);
      cursor.stint.map = run.state.current_map;
      cursor.stint.weapon = HeldWeaponName(run.state.character);
    }
  }
}

// The endgame's look, replacing the climb's. The Etc tab is sold off first, as
// in the climb's Retool: it holds 128 stacks, and twenty days of drops fill it.
void RestockAtCap(Session& run, const CombatParams& params,
                  const Yield& yield) {
  run.climb.ledger.etc_sales += SellDrops(run.state.character);
  CollectSymbols(run.state.character);
  ClaimDailySymbols(run);
  // The boxes, rings and dropped scrolls come from fights cleared at the cap,
  // so the endgame must spend them as the climb's Retool does.
  run.climb.ledger.boxes_opened += OpenBoxes(run.state);
  PolishRings(run.state);
  UseExceptionalHammers(run.state);
  // Restore boomed pieces before WearBestFromBag or Outfit can equip a fresh
  // 0-star drop/box copy or spend a waiting trace's tokens on a new piece.
  GearSpend recovered = run.shopper.RecoverWaiting(run.state);
  WearBestFromBag(run.state.character);
  CollectSymbols(run.state.character);
  // Before the shelf, for the same reason the climb does it before Retool.
  PlanBuffsFor(run, params, yield);
  NoteBuffsBought(run);
  SetShopperIncome(run, params, yield);
  run.purse.Note(run.state.character);
  int64_t before_shelf = run.state.character.meso();
  Outfit(run.state, /*budget=*/true);
  run.climb.ledger.gear_bought +=
      std::max<int64_t>(0, before_shelf - run.state.character.meso());
  WearSkillRings(
      run.state, [&run](GameState& inner) { return run.shopper.Power(inner); },
      &run.ring_memo);
  if (!(PlanKeyFor(run.state) == run.planned)) {
    int64_t points = run.state.character.v_points();
    ReplanBook(run.state, run.shopper, run.toggles, run.matrix);
    run.climb.ledger.v_points_spent += points - run.state.character.v_points();
    run.planned = PlanKeyFor(run.state);
  }
  SpendSolErda(run.state, run.shopper, run.matrix, run.climb.ledger);
  // Before the shopper, so a trace doesn't take a slot one of them would fill.
  run.climb.ledger.dropped_scrolls += UseDroppedScrolls(run.state);
  SpendOnFamiliars(run.state, run.shopper, FamiliarPricesFor(run),
                   run.climb.ledger);
  const GearSpend pass_spend = run.shopper.Spend(run.state);
  ++run.climb.ledger.looks;
  if (pass_spend.meso() == 0 && recovered.meso() == 0 &&
      pass_spend.consumable_unlocks == 0) {
    ++run.climb.ledger.zero_spend_looks;
  }
  if (pass_spend.consumable_unlocks > 0) {
    run.climb.ledger.buffs.bought += pass_spend.consumable_unlocks;
    NoteBuffsBought(run);
    for (std::pair<const std::string, BossRetry>& entry : run.fights) {
      entry.second.lost = false;
    }
  }
  if (DailiesAvailable(run.state.character.DailiesClaimedAt(),
                       kSimEpoch + static_cast<int64_t>(run.seconds))) {
    ClaimDailySymbols(run);
    WearBestFromBag(run.state.character);
    CollectSymbols(run.state.character);
  }
  run.purse.Note(run.state.character);
  // As the climb's Restock does: without it every drop's window closed on the
  // day the character reached the cap.
  if (run.climb.drop_tracker != nullptr) {
    run.climb.drop_tracker->Look(run.state, run.shopper.life().held_spares_used,
                                 run.seconds / kDaySeconds);
  }
  SpendNoblessePoints(run);
  SpendLegionPlan(run);
  SpendHyperPoints(run);
  SpendHonor(run);
  ConsiderAlts(run);
  // Only re-picked once the character has outgrown the last answer. Probing
  // the maps plays a fight on each, and would otherwise be most of the
  // section's cost.
  int64_t power = PowerNow(run.state);
  if (power >= run.mapped.power * kRemapGrowth) {
    run.mapped.power = power;
    PickMoneyMap(run.state, run.maps, run.shopper.power_per_meso(),
                 run.shopper.yardstick());
  }
  run.climb.money_map = run.state.current_map;
}

// Records what the endgame section reached, read from the character once its
// days are played out.
void NoteEndgame(Session& run, double began, int64_t earned_at_cap,
                 int64_t spent_at_cap) {
  std::pair<int, int> weapon = WeaponUpgrades(run.state);
  run.climb.endgame_seconds = run.seconds - began;
  run.climb.endgame_earned = run.purse.earned - earned_at_cap;
  run.climb.endgame_spent = run.purse.spent - spent_at_cap;
  run.climb.endgame_stars = weapon.first;
  run.climb.endgame_frozen = PiecesWorn(run.state, "frozen");
  run.climb.frozen_set_size = SetSize(run.state, "frozen");
  run.climb.endgame_boss_set = PiecesWorn(run.state, "boss_accessory");
  GearReached reached = ReachedOnGear(run.state);
  run.climb.endgame_pieces = reached.pieces;
  run.climb.endgame_scrolled = reached.scrolled;
  run.climb.endgame_stars_worn = reached.stars;
  run.climb.potentials = PotentialsWorn(run.state);
}

// Plays the days after the cap: the map that pays the most meso per second
// rather than EXP, dailies as they come due, and meso still spent on whatever
// is affordable.
void FarmAtCap(Session& run) {
  double began = run.seconds;
  const double horizon = EndOfRun();
  // The endgame's end is the run's end. The climb was weighing permanent
  // purchases against a give-up clock nobody reaches.
  run.horizon = horizon;
  int level = run.state.character.proto().level();
  int64_t earned_at_cap = run.purse.earned;
  int64_t spent_at_cap = run.purse.spent;

  PickMoneyMap(run.state, run.maps, run.shopper.power_per_meso(),
               run.shopper.yardstick());
  run.climb.money_map = run.state.current_map;
  CombatParams params = ComputeCombatParams(run.state);
  // Looks come on the climb's schedule for the cap's level: a player at the cap
  // opens the game no more often than one grinding toward it.
  std::vector<double> carry;
  while (run.seconds < horizon) {
    Yield yield = MeasureYield(run.state, params);
    if (yield.died) {
      PickMoneyMap(run.state, run.maps, run.shopper.power_per_meso(),
                   run.shopper.yardstick());
      CombatParams again = ComputeCombatParams(run.state);
      if (again.encounter == params.encounter) {
        break;  // no map left they can survive
      }
      params = again;
      continue;
    }
    // Skipped ahead the same way as the climb, but to the next look alone,
    // since the clock is the only thing that moves here.
    double jump = std::min(run.next_look, horizon) - run.seconds;
    jump = std::max(jump, kStep);
    double farmed = PayAltDebt(run, jump);
    std::vector<int64_t> kills = KillsOver(yield, farmed, &carry);
    AwardCombatRewards(run.state, params, kills);
    DrinkBuffs(run.state, farmed, &run.climb.ledger.buffs);
    run.purse.Note(run.state.character);
    run.seconds += jump;
    NoteFarmed(run, farmed);
    bool fought = false;
    if (run.seconds >= run.next_look) {
      run.next_look = NextLook(run.seconds, level, &run.looks_left, run.rng);
      RestockAtCap(run, params, yield);
      fought = true;
    }
    if (TakeOnBosses(run, level, /*levelled=*/false)) {
      fought = true;
    }
    if (fought) {
      params = ComputeCombatParams(run.state);
    }
  }
  NoteEndgame(run, began, earned_at_cap, spent_at_cap);
}

// Every flag that affects how a character climbs, for the checkpoint's file
// name, so two settings keep two files. Flags that only affect printing or what
// happens after the cap are left out.
std::string ClimbSettings() {
  return absl::StrCat(
      absl::GetFlag(FLAGS_total_days), ";", Exact(), ";",
      absl::GetFlag(FLAGS_checkpoint_at), ";",
      absl::StrJoin(absl::GetFlag(FLAGS_potential_levels), ","));
}

// A climb's file name: branch, seed and settings, which together are everything
// that makes two climbs differ.
std::string ClimbKey(Job branch, unsigned int seed) {
  char settled[24];
  std::snprintf(settled, sizeof(settled), "%08x",
                static_cast<unsigned int>(
                    std::hash<std::string>()(ClimbSettings()) & 0xffffffffu));
  return absl::StrCat(
      absl::AsciiStrToLower(Job_Name(branch).substr(std::strlen("JOB_"))), "_",
      seed, "_", settled);
}

}  // namespace

Climb Play(const Catalogs& catalogs, Job branch,
           const std::vector<std::string>& maps, unsigned int seed,
           const Checkpointing& saves,
           const std::shared_future<AltLadders>* ladders) {
  GameState state = NewState(catalogs, seed);
  // A plain field rather than a constructor argument, so a sim that fights
  // bosses must opt in. This one runs the dailies.
  state.bosses = catalogs.bosses;
  Climb climb;
  if (absl::GetFlag(FLAGS_drop_use)) {
    climb.drop_tracker = std::make_shared<DropUse>(state);
  }
  GearPlan plan;
  plan.buy_consumables = true;

  Session run = {state,          maps,
                 PathTo(branch), 0,
                 Purse(),        GearShopper(plan),
                 WeaponScout(),  PlanKey(),
                 ToggleChoice(), MapChoice(),
                 climb};
  run.rng.seed(seed);
  run.saves = &saves;
  state.MirrorAccount();
  run.key = ClimbKey(branch, seed);
  run.seed = seed;
  climb.seed = seed;
  run.ladders = ladders;
  ClimbToCap(run);
  if (absl::GetFlag(FLAGS_endgame) &&
      state.character.proto().level() >= kSixthJobLevel) {
    FarmAtCap(run);
  }
  // Read the shopper's lifetime totals where every run ends, not where the
  // endgame section does: it spends at every level of the climb, and a run that
  // never reaches the cap would report none of it.
  climb.ledger.gear = run.shopper.life();
  if (climb.drop_tracker != nullptr) {
    climb.drop_use = climb.drop_tracker->Finish();
    climb.leftovers = climb.drop_tracker->Leftovers(state);
    climb.scroll_waits = climb.drop_tracker->ScrollWaits();
    climb.drop_tracker.reset();
  }
  const DerivedStats farming = DerivedStatsFor(state.character, state.skills);
  climb.farm_meso = MesoBonus(farming);
  climb.farm_drop = farming.item_drop_pct;
  climb.loot_drop = DerivedStatsFor(state.character, state.skills, {}, {},
                                    Activity::kBossing, kDropGear)
                        .item_drop_pct;
  CheckpointPotentials end =
      PotentialsNow(state, state.character.proto().level(), run.seconds);
  end.set_end(true);
  climb.potentials_at.push_back(std::move(end));
  climb.booms = run.shopper.life().booms;
  climb.souls = run.shopper.life().souls;
  climb.rings = SkillRingsWorn(state.character);
  climb.familiars = FamiliarsSummoned(state.character);
  if (const EquipInstance* weapon =
          state.character.WornAt(kBossGear, EQUIP_SLOT_PRIMARY_WEAPON)) {
    const Soul& soul = weapon->equip_state().soul();
    if (soul.line() != SOUL_LINE_UNSPECIFIED) {
      climb.soul = soul.boss() + " " +
                   SoulLine_Name(soul.line()).substr(sizeof("SOUL_LINE_") - 1);
    }
  }
  climb.ability_farming = state.character.ability(StatPreset::kFirst);
  climb.ability_bossing = state.character.ability(StatPreset::kSecond);
  // Use ToProto, not proto(). The live containers hold the gear, and the
  // backing message has none of it.
  climb.final_character = state.character.ToProto();
  climb.endgame_earned_total = run.purse.earned;
  climb.meso_held = state.character.meso();
  if (!absl::GetFlag(FLAGS_stats_out).empty()) {
    climb.stats = StatsOf(catalogs, run, climb);
    climb.stats.branch = BranchName(branch);
    climb.stats.seed = seed;
  }
  return climb;
}

AltLadder ClimbAlt(const Catalogs& catalogs, Job branch,
                   const std::vector<std::string>& maps, unsigned int seed) {
  GameState state = NewState(catalogs, seed);
  state.inactive_characters.emplace_back().mutable_character()->set_level(
      kLinkRungLevels[kLinkRungsPerLine - 1]);
  Climb climb;
  GearPlan plan;
  plan.cubes = false;
  plan.flames = false;
  Session run = {state,          maps,
                 PathTo(branch), 0,
                 Purse(),        GearShopper(plan),
                 WeaponScout(),  PlanKey(),
                 ToggleChoice(), MapChoice(),
                 climb};
  run.rng.seed(seed);
  run.seed = seed;
  run.stop_level = kLinkRungLevels[kLinkRungsPerLine - 1];
  ClimbToCap(run);
  return climb.rungs;
}

}  // namespace ms
