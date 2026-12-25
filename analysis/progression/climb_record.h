// What one branch's climb leaves behind for the reports.
#ifndef MS_ANALYSIS_PROGRESSION_CLIMB_RECORD_H_
#define MS_ANALYSIS_PROGRESSION_CLIMB_RECORD_H_

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "absl/strings/str_cat.h"
#include "analysis/drop_use.h"
#include "analysis/plan/ability_plan.h"
#include "analysis/plan/alt_plan.h"
#include "analysis/plan/buff_plan.h"
#include "analysis/plan/familiar_plan.h"
#include "analysis/plan/gear_plan.h"
#include "analysis/plan/hyper_plan.h"
#include "analysis/plan/skill_plan.h"
#include "analysis/run_stats.h"
#include "analysis/sim_checkpoint.pb.h"
#include "src/character/account/noblesse_plan.h"
#include "src/character/character.h"
#include "src/character/exp_table.h"
#include "src/combat/boss/liberation.h"
#include "src/game_state.h"
#include "src/protos/character.pb.h"
#include "src/protos/equip.pb.h"

namespace ms {

// Levels the table reports running totals at: every tenth up to 140, where the
// SP schedule ends, then every twentieth, and the 6th job's level last.
inline constexpr int kMilestones[] = {
    10,  20,  30,  40,  50,  60,  70,  80,  90,  100,
    110, 120, 130, 140, 160, 180, 200, 220, 240, kSixthJobLevel,
    270, 280, 290, 300};

inline constexpr int kNumMilestones =
    sizeof(kMilestones) / sizeof(kMilestones[0]);

// Where a run's meso came from and went. Combat income no named source claims
// is counted as mob drops, so the rows always add up to the purse.
struct Ledger {
  int64_t etc_sales = 0;
  int64_t boss_clears = 0;
  int64_t gear_bought = 0;  // shop shelves: weapon, off-hand, equips
  GearSpend gear;           // scrolls, stars, cubes, replacements
  BuffSpend buffs;          // per second, per fight, and permanent unlocks
  int64_t alt_meso = 0;     // what alts kept on the way up, handed over
  int boxes_opened = 0;     // AbsoLab, Arcane Umbra, pick and ring boxes
  int dropped_scrolls = 0;  // scrolls paid for with a boss drop
  FamiliarSpend familiars;  // levels, and the Familiar Cubes' meso
  int64_t v_points_spent = 0;
  int64_t hexa_energy_spent = 0;
  int64_t hexa_fragments_spent = 0;
  int looks = 0;
  int zero_spend_looks = 0;

  int64_t named_income() const {
    return etc_sales + gear.sold + boss_clears + alt_meso;
  }
};

// Tracks income and spending separately: a climb that just bought a weapon
// looks poor on its balance alone.
struct Purse {
  int64_t earned = 0;
  int64_t spent = 0;
  int64_t held = 0;

  void Note(const CharacterInstance& character) {
    int64_t now = character.meso();
    if (now > held) {
      earned += now - held;
    } else {
      spent += held - now;
    }
    held = now;
  }
};

// Totals for one fight (one boss at one difficulty) over a run. Kept separate
// by difficulty because Hard Hilla isn't Hilla: they unlock sixty levels apart,
// and a branch can be far from one while farming the other.
struct BossLog {
  std::string label;  // "Normal Zakum", as a player names the fight
  std::string boss;   // catalog key, for looking the fight up again
  int difficulty = 0;
  int unlock_level = 0;
  int attempts = 0;
  int clears = 0;
  // Level of the first attempt, which isn't the unlock level: resets come once
  // a day, and a climb can pass several levels in one.
  int first_attempt_level = 0;
  int first_clear_level = 0;          // 0 if never won
  double first_clear_seconds = -1.0;  // playtime at that clear
  // Most of the fight any attempt would have cleared by the time limit; 1.0
  // once won. A walk-out counts at its pace, not at the HP it left behind.
  double best_done = 0.0;
  // The fastest clear and the character's damage at the time. Zero if never
  // won.
  double best_seconds = 0.0;
  int64_t best_power = 0;
};

// Log key for a fight: the boss plus the difficulty, since the log has a row
// for each.
inline std::string FightKey(const std::string& boss, int difficulty) {
  return absl::StrCat(boss, "/", difficulty);
}

// Where climbs are saved and loaded, computed once for the sweep.
struct Checkpointing {
  std::string dir;  // empty if the run doesn't checkpoint
  std::string stamp;
  int level = 0;  // checkpoint level, 0 for off
};

// One worn piece's final potential, for the end-of-run table.
struct PotentialRow {
  std::string slot;
  std::string item;
  PotentialRank rank = POTENTIAL_RANK_UNSPECIFIED;
  // The lines, already named and valued, like "12% ATT" or "40% boss".
  std::vector<std::string> lines;
  // Whether the shopper was discounting this piece as likely to be replaced.
  bool replaceable = false;
};

// One level of one branch's climb, for --detail.
struct Stint {
  int level = 0;
  double seconds = 0.0;
  std::string map;
  std::string weapon;
};

// The Frozen Set's pieces in the order they become wearable, and the two tokens
// the last two pieces are bought with. Named rather than derived so the table
// reads the same however the catalog is iterated.
inline const char* const kFrozenPieces[] = {"Frozen Top",    "Frozen Bottom",
                                            "Frozen Hat",    "Frozen Cape",
                                            "Frozen Gloves", "Frozen Boots"};

inline constexpr int kNumFrozenPieces = 6;

inline const char* const kFrozenTokens[] = {"Frozen Weapon Token",
                                            "Frozen Secondary Token"};

// The same two tokens by catalog key, as mob drop lists name them.
inline const char* const kFrozenTokenKeys[] = {"frozen_weapon_token",
                                               "frozen_secondary_token"};

inline constexpr int kNumFrozenTokens = 2;

// What one milestone level recorded: when the climb reached it, what the
// character wore, and what they'd been paid by then.
struct Milestone {
  // Playtime in seconds when the level was reached, or -1 if never reached.
  // Every other field here is read against this.
  double seconds = -1.0;
  // Total meso the character had been paid, and how much the shop took back.
  int64_t meso = 0;
  int64_t spent = 0;
  // What they wore: the weapon's stars and remaining slots, and how many pieces
  // of each set.
  int stars = 0;
  int slots = 0;
  int frozen = 0;
  int boss_set = 0;
  // Total honor the pool received (what it holds plus what was spent on
  // rerolls), and the two sources that can be named: levels and daily clears.
  // The remainder came from monster drops.
  int64_t honor = 0;
  int64_t level_honor = 0;
  int64_t boss_honor = 0;
};

// Result for one Frozen token over a climb.
struct TokenProgress {
  // Level it first dropped at, or 0 if it never did. This is the only indicator
  // of whether a climb ever gets the tier it buys.
  int level = 0;
  // Kills of mobs that carry it, and the log of the chance that all of them
  // came up empty. At a rate this low, that says more than whether one climb
  // got it.
  int64_t kills = 0;
  double log_miss = 0.0;
};

// One alt rung taken: whose line, the level it stopped at, when, and the
// farming seconds it cost the main.
struct AltBought {
  Job line = JOB_UNSPECIFIED;
  int level = 0;
  double at = 0.0;
  double seconds = 0.0;
};

// Result of one branch's climb.
struct Climb {
  // One per kMilestones entry, in order.
  Milestone milestones[kNumMilestones];
  // Inner Ability results: honor spent on rerolls, and each preset's lines at
  // the end of the run.
  int64_t ability_honor_spent = 0;
  AbilityPreset ability_farming;
  AbilityPreset ability_bossing;
  // How each preset valued the line types, which the locking above was based
  // on.
  AbilityWorth farming_worth;
  AbilityWorth bossing_worth;
  // Level the weapon first had ten stars, and level the Frozen Set was first
  // complete. 0 if the climb reached the cap without it.
  int ten_star_level = 0;
  int frozen_set_level = 0;
  // Daily boss totals by boss key, in unlock order.
  std::map<std::string, BossLog> bosses;
  // What each boss drop paid and was used for while it mattered; see DropUse.
  // Shared so a Climb stays copyable; only the main climb has one.
  std::shared_ptr<DropUse> drop_tracker;
  std::vector<DropUseResult> drop_use;
  std::vector<DropLeftover> leftovers;
  std::vector<ScrollWait> scroll_waits;
  // Where the endgame ended: days played past the cap, what they paid, and what
  // the character wore at the end.
  double endgame_seconds = 0.0;
  int64_t endgame_earned = 0;
  int64_t endgame_spent = 0;
  int endgame_stars = 0;
  int endgame_frozen = 0;
  // Total pieces in the set, which endgame_frozen is read against.
  int frozen_set_size = 0;
  int endgame_boss_set = 0;
  // Worn pieces that take upgrades at all, how many have every slot used, and
  // total stars across them. This shows where the shopper stopped, since
  // nothing told it where to.
  int endgame_pieces = 0;
  int endgame_scrolled = 0;
  int endgame_stars_worn = 0;
  // Pieces destroyed and restored over the whole climb, which shows whether
  // stars past 15 were worth the risk.
  int booms = 0;
  // Souls rolled over the climb, and the one the boss weapon ends on, as
  // "Lucid BOSS_DAMAGE" ("none" for no soul).
  int souls = 0;
  std::string soul = "none";
  // The Special Skill Rings boss fights end on, as "Restraint 4, Continuous 3".
  std::string rings = "none";
  // The familiars boss fights summon and Familiar Bond's level, as "Bond 5;
  // Snail L4 IGNORE_DEFENSE_40 BOSS_DAMAGE_40, ...".
  std::string familiars = "none";
  // Total meso paid over the whole run and meso held at the end: the two ends
  // of the ledger below.
  int64_t endgame_earned_total = 0;
  int64_t meso_held = 0;
  // Where the meso came from and went. Recorded at end of run like the endgame
  // fields above, so no checkpoint carries it.
  Ledger ledger;
  // What the farm gear's potentials and everything else add to meso and drops
  // at the end, as fractions: MesoBonus's result and the drop rate.
  double farm_meso = 0.0;
  double farm_drop = 0.0;
  // The drop rate every boss drop rolls at, off the Drop preset.
  double loot_drop = 0.0;
  // Final potential on each worn slot that takes one, one row per slot, already
  // in display order.
  std::vector<PotentialRow> potentials;
  // The final character, printed as a character sheet for the weakest branch.
  Character final_character;
  std::string money_map;
  // Level each Frozen piece first dropped at, or 0 if it never did. Drop rates
  // are set so every piece arrives before the level cap; this checks that by
  // farming.
  int frozen_level[kNumFrozenPieces] = {0};
  // One per kFrozenTokens entry, in order.
  TokenProgress tokens[kNumFrozenTokens];
  std::vector<Stint> stints;
  // Both potentials on every worn piece at each --potential_levels level
  // reached, in order, then where the run ended.
  std::vector<CheckpointPotentials> potentials_at;
  // Playtime and meso held on first reaching each link rung, which is what an
  // alt's climb is run for.
  AltLadder rungs;
  // The alt rungs the main took, in order.
  std::vector<AltBought> alts;
  // For --stats_out: meso earned by the end of each day, farming seconds by
  // map key, and when each permanent buff was bought.
  std::vector<int64_t> earned_by_day;
  // Sol Erda energy and Fragments earned and spent, and the level, at the end
  // of each day.
  std::vector<int64_t> energy_by_day;
  std::vector<int64_t> fragments_by_day;
  std::vector<int64_t> energy_spent_by_day;
  std::vector<int64_t> fragments_spent_by_day;
  std::vector<int> level_by_day;
  std::map<std::string, double> map_seconds;
  std::map<std::string, double> buff_bought_at;
  RunStats stats;
  unsigned int seed = 0;
};

}  // namespace ms

#endif  // MS_ANALYSIS_PROGRESSION_CLIMB_RECORD_H_
