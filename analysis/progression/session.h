// Everything one run of one branch carries while it plays.
#ifndef MS_ANALYSIS_PROGRESSION_SESSION_H_
#define MS_ANALYSIS_PROGRESSION_SESSION_H_

#include <cstdint>
#include <future>
#include <map>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include "analysis/plan/ability_plan.h"
#include "analysis/plan/alt_plan.h"
#include "analysis/plan/gear_plan.h"
#include "analysis/plan/hyper_plan.h"
#include "analysis/plan/legion_plan.h"
#include "analysis/plan/skill_plan.h"
#include "analysis/progression/climb_record.h"
#include "analysis/progression/farm.h"
#include "src/character/account/legion.h"
#include "src/character/account/noblesse_plan.h"
#include "src/character/boss_reset.h"
#include "src/character/exp_table.h"
#include "src/game_state.h"
#include "src/protos/character.pb.h"
#include "src/protos/equip.pb.h"

namespace ms {

// Wall-clock time the run's seconds start from, for things the game gates on
// its own reset: 2026-01-01 at the reset hour, in UTC (see main), so a day is
// always 24 hours and rolls over with the sim's boss day.
inline constexpr int64_t kSimEpoch = 1767225600 + kBossResetHour * 60 * 60;

// The last weapon scout's choice, and the level it was made at.
struct WeaponScout {
  EquipType settled = EQUIP_TYPE_UNSPECIFIED;
  int settled_at = 0;
};

// How many levels a chosen weapon type is trusted for. Scouting tries ten
// weapon types for a simulated minute each. It's re-scouted at every
// advancement regardless.
inline constexpr int kScoutEveryLevels = 5;

// How much stronger the character must get before the worth tables are
// re-measured, since the ranking changes with the kit.
inline constexpr double kRemeasureGrowth = 1.05;

// The same for the money map. Double rather than half again: past 230 cubes
// lift a character that far every few days, and a redo probes every map.
inline constexpr double kRemapGrowth = 2.0;

// What the book and the matrix were last planned against. Planning is the most
// expensive thing a look does, so if two looks agree on every field, the second
// plan is skipped. Node levels are left out: a key the matrix plan's own output
// changes would gate nothing.
struct PlanKey {
  std::string worn;    // one line per slot, with the item's name
  std::string skills;  // book skill levels, V nodes excluded
  std::string map;
  std::pair<std::string, int> fight;
  int64_t points = 0;  // unspent SP, Hyper SP and V Points, summed

  bool operator==(const PlanKey& other) const {
    return points == other.points && worn == other.worn &&
           skills == other.skills && map == other.map && fight == other.fight;
  }
};

// How much stronger the character must get before the matrix is replanned
// against an unchanged wall. Further than the worth tables: a replan past 230
// is near a thousand measured fights, and the top-ups between follow the
// values as they move.
inline constexpr double kReplanGrowth = 4.0;

// What the matrix was last planned from scratch against. A full replan costs
// hundreds of measured fights, so like the worth tables it waits for a target
// behind a different defence wall or a character who has outgrown the plan; in
// between, new points go on top. The wall rather than the boss: a replan is
// for levers the wall zeroed, and most bosses past 190 share one.
struct MatrixChoice {
  bool planned = false;
  double defence = 0.0;
  int64_t power = 0;
  MatrixMemo memo;
  // The HEXA Matrix, which is never replanned (GMS has no reset): Fragments
  // held after the last top-up, which waits for HexaTopUpFragments() more.
  int64_t hexa_fragments = -1;
  MatrixMemo hexa_memo;
};

// When the player next opens the game. One look starts the day and the rest
// come together in an evening, half an hour apart: twelve looks a day is one at
// breakfast and eleven after work. `left` is how many evening looks remain.
double NextLook(double now, int level, int* left, std::mt19937& rng);

// The player's state for one fight: whether today's clear is done, and what
// they're waiting on before the next attempt.
struct BossRetry {
  // Whether the last attempt lost. A fight never tried, or won last time, is
  // always worth a try once its lockout clears.
  bool lost = false;
  bool cleared_today = false;
  // Whether the last loss was close. Only a near miss is retried on time alone;
  // see WorthATry.
  bool near_miss = false;
  // Whether a near miss already brought the player back early today. Once a
  // day: a player retries a near miss that evening, not every half hour until
  // it falls.
  bool recalled_today = false;
  double retry_at = 0.0;
  int64_t power_at_last_try = 0;
  double yard_power_at_last_try = 0.0;
  int sacred_at_last_try = 0;
  int arcane_at_last_try = 0;
};

// Everything one run of one branch carries while it plays. Kept together
// because the two halves, the climb and the days after it, differ only in what
// they farm for and when they stop.
struct Session {
  GameState& state;
  const std::vector<std::string>& maps;
  std::vector<Job> path;
  int taken = 0;
  Purse purse;
  GearShopper shopper;
  WeaponScout scout;
  // What the book and the matrix were last planned against; see PlanKey.
  PlanKey planned;
  // The toggles the character settled on, so the book isn't spent both ways at
  // every look; see SpendBookWithToggles.
  ToggleChoice toggles;
  // The state the current map was chosen in; see MapChoice.
  MapChoice mapped;
  Climb& climb;
  // Playtime so far, when the next reset is due, and when the run ends.
  // Permanent purchases are weighed against the end, so it's rewritten when the
  // endgame section takes over.
  double seconds = 0.0;
  double next_daily = kDaySeconds;
  double horizon = 0.0;
  // When the player next opens the game, and how many evening looks remain.
  // Seeded from the run so two climbs of a branch differ.
  double next_look = 0.0;
  int looks_left = 0;
  std::mt19937 rng;
  // The state of each fight, by boss key.
  std::map<std::string, BossRetry> fights;
  // Value of a line of each type and rank, measured the first time the
  // character reaches the level that unlocks Inner Ability.
  AbilityWorth farming_worth;
  AbilityWorth bossing_worth;
  // The Hyper Stat worth table, one per preset. The two are allocated
  // separately, since what helps against a crowd isn't what helps against a
  // boss.
  HyperWorth hyper_farming;
  HyperWorth hyper_bossing;
  bool hyper_measured = false;
  int64_t hyper_power = 0;
  // The fight the tables above were measured against. Ignored defence's value
  // depends on the fight, and triples between Cygnus and Lotus, so a new target
  // is as good a reason to re-measure as a stronger character.
  std::pair<std::string, int> hyper_aim;
  // The Legion's tables, re-measured as the Hyper Stats' are and also when
  // its points or rank move.
  LegionWorth legion_farming;
  LegionWorth legion_bossing;
  bool legion_measured = false;
  int64_t legion_power = 0;
  std::pair<std::string, int> legion_aim;
  int legion_points = 0;
  // The Sacred dailies' last measured shares, and when; see ClaimDailySymbols.
  std::map<std::string, double> sacred_shares;
  int sacred_level = 0;
  int sacred_power = 0;
  double sacred_seconds = -1.0;
  int legion_rank = 0;
  std::pair<std::string, int> ability_aim;
  bool ability_measured = false;
  // The CombatPower the worth table was measured at, so it can be re-measured
  // once the character has outgrown it.
  int64_t ability_power = 0;
  MatrixChoice matrix;
  // Where this climb is saved, and under what name.
  const Checkpointing* saves = nullptr;
  std::string key;
  unsigned int seed = 0;
  bool saved = false;
  // Every line's alt climb, still running beside this one when the run
  // begins, or null when alts aren't leveled; the alts
  // standing; and the seconds still owed to them, which the next stretches
  // play on the alts before the main earns anything.
  const std::shared_future<AltLadders>* ladders = nullptr;
  AltLevels alts;
  std::vector<LegionMember> legion_mules;
  double alt_debt = 0.0;
  double next_alt_look = 0.0;
  // Where the climb stops: the cap, or the last link rung for an alt.
  int stop_level = kMaxLevel;
  // The Special Skill Rings last weighed; see WearSkillRings.
  std::string ring_memo;
  // Meso reserved for purchasing an active permanent-worthy rented buff.
  int64_t meso_reserve = 0;
};

// Progress within a level: the loop's state that is in neither the Session nor
// the Climb. Kept together so a checkpoint can save it and a resumed run can
// continue mid-level.
struct ClimbCursor {
  int level = 0;
  double level_began = 0.0;
  Stint stint;
  // Fractional kills carried over from the last jump.
  std::vector<double> carry;
};

}  // namespace ms

#endif  // MS_ANALYSIS_PROGRESSION_SESSION_H_
