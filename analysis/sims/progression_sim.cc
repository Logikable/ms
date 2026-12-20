/* progression_sim: what a character reaches by the level cap. Reports how long
 * the climb takes, what it paid, and what the character is wearing at the end.
 *
 * It uses the real engine but skips ahead rather than ticking. Nothing that
 * decides earnings changes between two steps of the same level on the same map,
 * so the map is played until it settles and then for a cooldown cycle to
 * measure its rate, and the stretch until the next level or look is passed to
 * AwardCombatRewards at once. Every kill is still rolled for drops. What's lost
 * is HP drift within a stretch.
 *
 * The sweep plays what the player does between fights:
 *
 *   - every AP on the job's primary stat, and every SP into whichever
 *     skill measures best on the map being farmed;
 *   - honor spent rerolling both Inner Ability presets;
 *   - the whole Etc tab sold at each level;
 *   - the daily symbol claim;
 *   - the best weapon they can use and afford, its type measured;
 *   - remaining meso spent on scrolls and stars, weapon first;
 *   - and the map that pays the most among those they survive.
 *
 * The player opens the game a handful of times a day, less often as the climb
 * slows (see LooksPerDay), and the character farms the whole time.
 * `--attention=0` has the player act at every level instead.
 *
 * Three sections, each behind its own flag:
 *
 *   --playtime  how long each branch takes to each level, and what it
 *               earned on the way.
 *   --ledger    where the meso went and what the character has to show
 *               for it; --buffs picks off, rent or buy for potions.
 *   --boss_report
 *               the level and playtime of each fight's first clear, and
 *               how far the branches that never won got. Read it with
 *               --total_days, which gives every branch one time budget.
 *
 * The sweep climbs the branches that take a 4th advancement; --branch picks any
 * one. A run far slower than usual is a bug to chase.
 *
 * --checkpoint_at saves each climb at a level and resumes the next run there,
 * identical to a full climb. Files are stamped with the binary and named for
 * the flags that shaped the climb.
 *
 *   bazelisk run //analysis/sims:progression_sim
 *   bazelisk run //analysis/sims:progression_sim -- --detail
 *   bazelisk run //analysis/sims:progression_sim -- --checkpoint_at=160
 *   bazelisk run //analysis/sims:progression_sim -- --branch=DARK_KNIGHT
 *   bazelisk run //analysis/sims:progression_sim -- --total_days=30 --runs=3
 */
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <functional>
#include <future>
#include <limits>
#include <map>
#include <memory>
#include <numeric>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "absl/flags/flag.h"
#include "absl/flags/parse.h"
#include "absl/log/log.h"
#include "absl/strings/ascii.h"
#include "absl/strings/match.h"
#include "absl/strings/numbers.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/str_format.h"
#include "absl/strings/str_join.h"
#include "absl/strings/str_split.h"
#include "absl/types/span.h"
#include "analysis/checkpoint.h"
#include "analysis/drop_use.h"
#include "analysis/drop_value.h"
#include "analysis/econ_config.h"
#include "analysis/exact.h"
#include "analysis/fidelity.h"
#include "analysis/meso_rate.h"
#include "analysis/parallel.h"
#include "analysis/plan/ability_plan.h"
#include "analysis/plan/alt_plan.h"
#include "analysis/plan/buff_plan.h"
#include "analysis/plan/cube_plan.h"
#include "analysis/plan/familiar_plan.h"
#include "analysis/plan/gear_plan.h"
#include "analysis/plan/hyper_plan.h"
#include "analysis/plan/legion_plan.h"
#include "analysis/plan/skill_plan.h"
#include "analysis/policy_config.h"
#include "analysis/power_ablation.h"
#include "analysis/run_stats.h"
#include "analysis/sim_boss.h"
#include "analysis/sim_format.h"
#include "analysis/sim_gear.h"
#include "analysis/sim_jobs.h"
#include "analysis/sim_world.h"
#include "analysis/star_force_curve.h"
#include "analysis/yardstick.h"
#include "src/character/account/familiar.h"
#include "src/character/account/legion.h"
#include "src/character/account/link.h"
#include "src/character/account/noblesse_plan.h"
#include "src/character/boss_reset.h"
#include "src/character/character.h"
#include "src/character/character_stats.h"
#include "src/character/consumables.h"
#include "src/character/dailies.h"
#include "src/character/exp_table.h"
#include "src/character/force/arcane_force.h"
#include "src/character/force/sacred_power.h"
#include "src/character/force/symbol.h"
#include "src/character/honor.h"
#include "src/character/inner_ability.h"
#include "src/character/job_advancement.h"
#include "src/character/job_branch.h"
#include "src/character/matrix/hexa_matrix.h"
#include "src/character/matrix/hyper_stats.h"
#include "src/character/progression.h"
#include "src/combat/boss/boss_run.h"
#include "src/combat/boss/liberation.h"
#include "src/combat/combat.h"
#include "src/combat/constants.h"
#include "src/combat/damage.h"
#include "src/combat/encounter.h"
#include "src/combat/fight.h"
#include "src/combat/loot.h"
#include "src/combat/measure.h"
#include "src/embedded_data.h"
#include "src/fidelity_config.h"
#include "src/game_state.h"
#include "src/item/bank.h"
#include "src/item/currency.h"
#include "src/item/equip_instance.h"
#include "src/item/item.h"
#include "src/item/shop.h"
#include "src/item/upgrade/flame.h"
#include "src/item/upgrade/potential.h"
#include "src/map_force.h"
#include "src/map_level.h"
#include "src/proto_loader.h"
#include "src/protos/character.pb.h"
#include "src/protos/equip.pb.h"
#include "src/protos/equip_set.pb.h"
#include "src/protos/familiar.pb.h"
#include "src/protos/item.pb.h"
#include "src/protos/map.pb.h"
#include "src/protos/mob.pb.h"
#include "src/protos/scroll.pb.h"
#include "src/protos/skill.pb.h"
#include "src/sacred_dailies.h"
#include "src/spawn.h"

ABSL_FLAG(bool, exact, false,
          "Take none of the speed cuts that trade accuracy for time: the "
          "baseline every cut is checked against, within 5%.");
ABSL_FLAG(double, step, 0.5,
          "Seconds the fight is advanced by per tick. Comfortably finer than a "
          "swing (0.66s) or a mob hit (1.5s), which is all the resolution the "
          "climb needs: against 0.1s the playtimes move by under 2% and the "
          "sweep takes a third as long.");
ABSL_FLAG(int, settle_beats, 4,
          "Respawns a map is played for before its rate is measured, so the "
          "full map's opening burst isn't counted.");
ABSL_FLAG(double, measure_seconds, 120.0,
          "Game seconds a map's rate is measured over once it has settled: one "
          "cycle of the usual 120s cooldown, about 16 respawns (32 under the "
          "Wild Totem).");
ABSL_FLAG(double, give_up_hours, 2000.0,
          "Playtime after which a branch is written off as stuck.");
ABSL_FLAG(bool, detail, false,
          "Also print the map and the weapon each level was spent on.");
// Fixes the random stream, so a real change isn't hidden in roll noise. Change
// it to see how much of a number is the seed.
ABSL_FLAG(int, seed, 20260813, "The random stream every climb draws from.");
ABSL_FLAG(bool, playtime, true, "Print how long the climb takes.");
ABSL_FLAG(std::string, buffs, "auto",
          "What the player does about the potions: auto (on when they pay, "
          "bought when the horizon says they pay twice over), off, rent or "
          "buy.");
ABSL_FLAG(bool, ledger, true,
          "Print what the climb spent and what it is wearing at the cap.");
ABSL_FLAG(int, star_ceiling, ms::kMaxStarForce,
          "A star the shopper will not go past whatever its arithmetic says. "
          "Here so one run can be pinned against another: the shopper decides "
          "where to stop by price, and stops well short of this.");
ABSL_FLAG(int, cube_samples, ms::kCubeSamples,
          "Rolls each cube and flame run's stopping rule is solved from. Few "
          "price a run near the best of them, far below what it takes.");
ABSL_FLAG(bool, cubes, true,
          "Whether the shopper cubes. Off is the counterfactual: the same "
          "climb with every cube's meso left for the stars.");
ABSL_FLAG(bool, flames, true,
          "Whether the shopper uses Rebirth Flames. Off is the counterfactual, "
          "as --cubes is.");
ABSL_FLAG(bool, hold_dropped_scrolls, false,
          "Whether a boss-gear slot a dropped scroll fits is left open for one "
          "once a fight cleared drops it, instead of traced. Its stars wait "
          "with it.");
ABSL_FLAG(bool, familiars, true,
          "Whether the player levels, summons and cubes familiars. Off is the "
          "counterfactual, as --cubes is.");
ABSL_FLAG(int, scroll_rate, 100,
          "Success rate of the scrolls bought, as a whole percent. A lower "
          "rate pays more per slot it lands and wastes the rest, which on a "
          "drop-only piece is a slot nothing gets back.");
ABSL_FLAG(bool, clean_slates, true,
          "Whether the shopper may grind a slot at a lower rate, a Clean Slate "
          "giving back each failure. Off is the counterfactual: --scroll_rate "
          "alone.");
ABSL_FLAG(bool, endgame, true,
          "Print what the days after the cap add up to: the best money map "
          "farmed and the dailies run, with the purse still spending.");
ABSL_FLAG(bool, alts, true,
          "Level alts for their link skills once the main reaches the Link "
          "Skills level, whenever one pays for the farming hours it costs.");
ABSL_FLAG(double, endgame_days, 7.0,
          "Days played at the cap for the endgame section.");
ABSL_FLAG(double, total_days, 120.0,
          "Stop every branch this many days after it started -- the climb and "
          "the days after the cap are one budget, which is what makes a fight "
          "nobody beats a wall rather than a run that stopped short. 0 leaves "
          "--give_up_hours and --endgame_days to say where each half stops on "
          "its own.");
ABSL_FLAG(bool, drop_use, false,
          "Print, for every boss drop, what dropped and what was used while it "
          "still mattered, over every run, against its drop rate.");
ABSL_FLAG(bool, boss_report, true,
          "Print where each fight falls across the branches: the level of the "
          "first clear, the clock at it, and how far the branches that never "
          "won it got.");
ABSL_FLAG(bool, dailies, true,
          "Run each unlocked boss once a day, on the climb and after it. A "
          "run that misses the limit pays nothing and still costs the whole "
          "of it, which is what trying too early spends.");
ABSL_FLAG(double, attention, 1.0,
          "Scales how often the player opens the game. 1 is the table in "
          "LooksPerDay; a larger number is a more attentive player, and 0 "
          "puts them there at every level, which is what this sim used to "
          "assume.");
ABSL_FLAG(bool, wall_times, false,
          "Print each climb's own running time to stderr, split at the cap, "
          "for finding the climb a sweep waits on.");
ABSL_FLAG(int, runs, 1,
          "Climbs per branch, each on its own seed. Drops are rolled, so one "
          "climb says almost nothing about whether a set completes.");
ABSL_FLAG(bool, fix_bag_overflow, true,
          "Corrected-baseline fix (a): sell maxed worn symbols, obsolete "
          "unworn equips and excess free pets; ensure boom recovery and daily "
          "symbol claims never fail on a full bag.");
ABSL_FLAG(bool, fix_accessory_overwrite, true,
          "Corrected-baseline fix (b): never let BuyAccessories buy or equip "
          "a shop/token item over an equal-or-higher-level worn piece (e.g. "
          "Gold Maple Leaf Emblem over Mitra's Rage).");
ABSL_FLAG(bool, fix_frenzy_purchase, true,
          "Corrected-baseline fix (c): hold back meso from gear and familiar "
          "spending to buy permanent-worthy rented buffs (notably Frenzy "
          "Totem at 50B) outright instead of renting indefinitely.");
ABSL_FLAG(bool, policy_smart_equip, true,
          "Policy fix: fix multi-slot WearBestFromBag (rings/pendants "
          "replace weakest slot); gate high-star boss gear swaps on spares; "
          "defer non-empty AfterFighting swaps to Restock; re-check Ring of "
          "Restraint after 6th job and starring.");
ABSL_FLAG(bool, policy_safe_stars, true,
          "Policy fix: open multi-slot Eternal pick_boxes and leftover Life "
          "Boss Ring Boxes (for Grindstone of Life), count/open box and "
          "pick_box spares in Star Force recovery, block uncovered booms on "
          "drop-only gear, and finish <=22* before gambling 23*+.");
ABSL_FLAG(bool, policy_sacred_force, true,
          "Policy fix 3: handle Sacred Symbols in ForceRunOffer (including "
          "Lv11 +20% boss damage and farming map SAC), value Grand Sacred "
          "Symbols' meso/drop income, and remeasure sacred shares on SAC "
          "change.");
ABSL_FLAG(bool, policy_hexa_ia_legion, true,
          "Policy fix 4: HEXA bossing priority + Sol Janus Lv1 + ROI-competed "
          "HEXA Stats + fragment saving; Farming +20% Meso IA before Bossing "
          "Unique sublines; Crit-capped Legion board; Lv285-protected 42-char "
          "Legion mule building to Rank 12.");
ABSL_FLAG(bool, policy_unblock_23star, true,
          "Policy fix 5: only hold back >22* starring in safe_stars when a "
          "sub-22* piece actually has enough spares to attempt its next star.");
ABSL_FLAG(bool, policy_familiar_guard, true,
          "Policy fix 6: use exact Legendary/Drop familiar roll distributions, "
          "skip cubing at zero cube price, and require 1.5x expected cost in "
          "hand before re-cubing a familiar with positive held lines.");
ABSL_FLAG(bool, policy_roi_budget, true,
          "Policy fix 7: 10* farm-only star cap, full-shelf power_per_meso "
          "floor (ignoring >22* offers unreachable before horizon), 3-day "
          "lookahead saving in BuyFrom (skipped in final 5 days), and "
          "multi-slot Replaceable.");
ABSL_FLAG(bool, policy_boss_tracking, true,
          "Policy fix 8: switch PowerNow/Yardstick/RaisesTheStage to Bossing "
          "preset, retry lost bosses on boss-DPS/SAC/AF upgrades, aim at the "
          "next uncleared progression boss, and run Sol Erda + Restock before "
          "bossing at cap.");
ABSL_FLAG(bool, policy_endgame_tuning, true,
          "Policy fix 9: tighten Bossing Unique IA sublines to top-2, retry "
          "lost bosses at 2% power gain, remeasure Hyper/Legion/IA at 5% "
          "power growth, and allow post-Lv285 Lv140->200 Legion mule upgrades.");
ABSL_FLAG(int, checkpoint_at, 0,
          "Write each branch's climb down the moment it reaches this level, "
          "and start the next run there instead of climbing to it again. 0 "
          "climbs the whole ladder every time. A file is stamped with the "
          "binary that wrote it and thrown away by any other, so a checkpoint "
          "cannot outlive the change it was cut through -- which also means "
          "the first run after a build climbs the whole way.");
ABSL_FLAG(std::string, ability_rank, "legendary",
          "The Inner Ability rank a character rolls up to before they hold "
          "any line through a reset. A lock buys nothing while what they are "
          "short of is a rank, and the ladder to Legendary costs more honor "
          "than a climb to the cap is paid.");
ABSL_FLAG(std::vector<std::string>, potential_levels,
          std::vector<std::string>({"140", "170", "200", "230", "260"}),
          "Levels at which to record every worn piece's main and bonus "
          "potential, for the table the report ends on. The end of the run is "
          "always recorded too.");
ABSL_FLAG(std::string, potential_dump, "",
          "A file to write every recorded potential to, line by line, for "
          "reading outside the report.");
ABSL_FLAG(
    std::string, stats_out, "",
    "Write every run's stats to this file, one per line, for "
    "//analysis/sims:stats_report. Can't be combined with --checkpoint_at: a "
    "resumed climb has lost its tallies.");
ABSL_FLAG(std::string, branch, "",
          "One branch to climb, as its Job enum name without the JOB_ prefix "
          "(DARK_KNIGHT). Any branch at all, including the ones that stop at "
          "their 2nd or 3rd job and the sweep leaves out. Empty climbs the "
          "sweep, which waits on the slowest of them however many cores are "
          "free -- so name one when one is the question.");
ABSL_FLAG(int, threads, 0,
          "Cap ParallelFor worker pool size (0 = hardware_concurrency).");
ABSL_FLAG(std::string, baseline_dump, "",
          "Prefix for read-only baseline TSV instrumentation outputs.");
ABSL_FLAG(std::vector<std::string>, snapshot_days,
          std::vector<std::string>({"60", "120", "180", "270", "365"}),
          "Sim days at which --baseline_dump captures full snapshots.");
ABSL_FLAG(std::vector<std::string>, boss_gap_days,
          std::vector<std::string>({"120", "365"}),
          "Snapshot days on which --baseline_dump runs full BossRun gap "
          "binary search.");
ABSL_FLAG(bool, sixth_job_only, false,
          "When --branch is empty, climb only branches with 6th job written.");
ABSL_FLAG(bool, econ_stats, false,
          "Emit economy diagnostics and day-120/180/270/365 snapshots to "
          "--stats_out (also enabled automatically when any --econ_* flag is "
          "active).");
ABSL_FLAG(double, econ_meso_mult, 1.0,
          "Scale meso income (mob, Etc, boss, sold gear) and perceived rates.");
ABSL_FLAG(bool, econ_unlimited_meso, false,
          "Keep meso topped up before every spend and unlock/enable buffs.");
ABSL_FLAG(
    int, econ_max_rolls_per_offer, 0,
    "Cap cube/flame/star rolls per offer per spend pass (0 = unlimited).");
ABSL_FLAG(bool, econ_free_star_replacement, false,
          "Restore boomed items without consuming a spare or meso.");
ABSL_FLAG(
    std::string, econ_grandis_currency, "",
    "Grandis boss currency rolls: '', 'by_difficulty' (1/2/3/4), or 'xN'.");
ABSL_FLAG(int, econ_bellona_currency_rolls, 0,
          "Override Bellona currency (enduring_vengeance) rolls "
          "(0 = use grandis setting).");
ABSL_FLAG(double, econ_boss_drop_mult, 1.0,
          "Scale non-soul-shard boss drop per_kill rates.");
ABSL_FLAG(int, econ_boss_clears_per_day, 1,
          "Allowed clears per boss per daily reset.");
ABSL_FLAG(int, econ_symbol_daily_mult, 1,
          "Multiply daily Arcane and Sacred symbol copies claimed.");
ABSL_FLAG(bool, econ_full_sacred_shares, false,
          "Treat every Sacred daily share as 1.0 once in 6th job.");
ABSL_FLAG(bool, econ_max_symbols, false,
          "Grant maxed Arcane (Lv200+) and Sacred (Lv260+) symbols.");
ABSL_FLAG(double, econ_hexa_mult, 1.0,
          "Scale Sol Erda energy and fragment gains from mobs and bosses.");
ABSL_FLAG(int, econ_exp_mult, 1,
          "Set GameState::exp_multiplier for combat EXP.");
ABSL_FLAG(bool, fid_boss_sol_erda, false,
          "Divide boss Sol Erda Energy by 7 (30 for Black Mage) to match daily "
          "reset cadence.");
ABSL_FLAG(bool, fid_boss_minor, false,
          "Fix Chaos/Extreme Kalos P1 PDR 330->380, Extreme Kaling Taowu "
          "shield 1%->2%, and Damien N/H live wiki HP.");
ABSL_FLAG(bool, fid_wap_meso, false,
          "Remove Wealth Acquisition Potion's double-counted additive +20% "
          "meso (keep 1.20x multiplicative meso and +20% drop).");
ABSL_FLAG(bool, fid_equip_drop_cap, false,
          "Enforce GMS +200% soft cap on equipment-potential Item Drop Rate.");
ABSL_FLAG(bool, fid_heroic_fd, false,
          "Apply GMS Heroic passive Final Damage (15/20/25/35/45% by level).");
ABSL_FLAG(bool, fid_emblem_no_boss, false,
          "Forbid Boss Damage% lines on Emblem main and bonus potential.");
ABSL_FLAG(bool, fid_daily_exp, false,
          "Award GMS v273 Arcane/Tenebris/Grandis daily-quest EXP once per sim "
          "day (main only).");
ABSL_FLAG(bool, fid_exp_level_mult, false,
          "Apply GMS v273 mob level-difference EXP multiplier (1.2x at +/-1, "
          "1.1x at +/-2..4, 1.05x at +/-5..9, penalties beyond +/-10).");
ABSL_FLAG(bool, fid_eternal_supply, false,
          "Grant GMS Heroic fixed Eternal piece supply for the 4 missing "
          "Grandis bosses (Malefic Star, Limbo, Baldrix, Jupiter) when proxy "
          "clear/level/SAC thresholds are met.");
ABSL_FLAG(bool, fid_trace_restore, false,
          "Enable GMS-only Core Restoration (Star Specks) and Trace "
          "Restoration (weekly solo boss mission points) when no spare copy "
          "is held.");
ABSL_FLAG(std::string, power_tier, "year1", "");
ABSL_FLAG(bool, power_legion, false, "");
ABSL_FLAG(bool, power_links, false, "");
ABSL_FLAG(bool, power_consumables, false, "");
ABSL_FLAG(bool, power_artifact, false, "");
ABSL_FLAG(bool, power_champion, false, "");
ABSL_FLAG(bool, power_noblesse, false, "");
ABSL_FLAG(bool, power_event, false, "");
ABSL_FLAG(bool, power_misc, false, "");
ABSL_FLAG(bool, power_v273_hexa, false, "");
ABSL_FLAG(bool, power_heroic_fd, false, "");
ABSL_FLAG(bool, power_all, false, "");
ABSL_FLAG(std::string, power_schedule, "immediate", "");
ABSL_FLAG(double, power_start_day, 0.0, "");
ABSL_FLAG(bool, power_conservative, false, "");
ABSL_FLAG(bool, power_telemetry, false, "");
ABSL_FLAG(std::string, power_decompose_out, "", "");

namespace ms {
namespace {

constexpr int64_t kUnlimitedMesoTarget = 1'000'000'000'000'000'000LL;
constexpr int64_t kUnlimitedMesoFloor = 500'000'000'000'000'000LL;

EconConfig EconConfigFromFlags() {
  EconConfig cfg;
  cfg.meso_mult = std::max(0.0, absl::GetFlag(FLAGS_econ_meso_mult));
  cfg.unlimited_meso = absl::GetFlag(FLAGS_econ_unlimited_meso);
  cfg.max_rolls_per_offer =
      std::max(0, absl::GetFlag(FLAGS_econ_max_rolls_per_offer));
  cfg.free_star_replacement = absl::GetFlag(FLAGS_econ_free_star_replacement);
  const std::string mode_text = absl::GetFlag(FLAGS_econ_grandis_currency);
  if (!ParseGrandisCurrencyMode(mode_text, &cfg.grandis_mode,
                                &cfg.grandis_flat_rolls)) {
    LOG(FATAL) << "Invalid --econ_grandis_currency '" << mode_text << "'";
  }
  cfg.bellona_currency_rolls =
      std::max(0, absl::GetFlag(FLAGS_econ_bellona_currency_rolls));
  cfg.boss_drop_mult = std::max(0.0, absl::GetFlag(FLAGS_econ_boss_drop_mult));
  cfg.boss_clears_per_day =
      std::max(1, absl::GetFlag(FLAGS_econ_boss_clears_per_day));
  cfg.symbol_daily_mult =
      std::max(1, absl::GetFlag(FLAGS_econ_symbol_daily_mult));
  cfg.full_sacred_shares = absl::GetFlag(FLAGS_econ_full_sacred_shares);
  cfg.max_symbols = absl::GetFlag(FLAGS_econ_max_symbols);
  cfg.hexa_mult = std::max(0.0, absl::GetFlag(FLAGS_econ_hexa_mult));
  cfg.exp_mult = std::max(1, absl::GetFlag(FLAGS_econ_exp_mult));
  return cfg;
}

double MesoIncomeScale() {
  return absl::GetFlag(FLAGS_econ_unlimited_meso)
             ? 1.0
             : std::max(0.0, absl::GetFlag(FLAGS_econ_meso_mult));
}

bool AnyEconFlagEnabled() {
  return absl::GetFlag(FLAGS_econ_meso_mult) != 1.0 ||
         absl::GetFlag(FLAGS_econ_unlimited_meso) ||
         absl::GetFlag(FLAGS_econ_max_rolls_per_offer) > 0 ||
         absl::GetFlag(FLAGS_econ_free_star_replacement) ||
         !absl::GetFlag(FLAGS_econ_grandis_currency).empty() ||
         absl::GetFlag(FLAGS_econ_bellona_currency_rolls) > 0 ||
         absl::GetFlag(FLAGS_econ_boss_drop_mult) != 1.0 ||
         absl::GetFlag(FLAGS_econ_boss_clears_per_day) != 1 ||
         absl::GetFlag(FLAGS_econ_symbol_daily_mult) != 1 ||
         absl::GetFlag(FLAGS_econ_full_sacred_shares) ||
         absl::GetFlag(FLAGS_econ_max_symbols) ||
         absl::GetFlag(FLAGS_econ_hexa_mult) != 1.0 ||
         absl::GetFlag(FLAGS_econ_exp_mult) != 1;
}

bool AnyEconStatsEnabled() {
  return absl::GetFlag(FLAGS_econ_stats) || AnyEconFlagEnabled();
}

bool AnyFidelityFlagEnabled() {
  return absl::GetFlag(FLAGS_fid_boss_sol_erda) ||
         absl::GetFlag(FLAGS_fid_boss_minor) ||
         absl::GetFlag(FLAGS_fid_wap_meso) ||
         absl::GetFlag(FLAGS_fid_equip_drop_cap) ||
         absl::GetFlag(FLAGS_fid_heroic_fd) ||
         absl::GetFlag(FLAGS_fid_emblem_no_boss) ||
         absl::GetFlag(FLAGS_fid_daily_exp) ||
         absl::GetFlag(FLAGS_fid_exp_level_mult) ||
         absl::GetFlag(FLAGS_fid_eternal_supply) ||
         absl::GetFlag(FLAGS_fid_trace_restore);
}

// How a map's rate is measured; see MeasureYield. `seconds` is in game seconds,
// stretched by GameSpeedFactor on the way in.
struct ProbeWindow {
  int settle_beats = 4;
  double seconds = 120.0;
};

// Levels the table reports running totals at: every tenth up to 140, where the
// SP schedule ends, then every twentieth, and the 6th job's level last.
constexpr int kMilestones[] = {
    10,  20,  30,  40,  50,  60,  70,  80,  90,  100,
    110, 120, 130, 140, 160, 180, 200, 220, 240, kSixthJobLevel,
    270, 280, 290, 300};
constexpr int kNumMilestones = sizeof(kMilestones) / sizeof(kMilestones[0]);

// The rank a character rerolls the ability up to before locking anything.
AbilityRank AbilityRankWanted() {
  const std::string& named = absl::GetFlag(FLAGS_ability_rank);
  AbilityRank rank = ABILITY_RANK_UNSPECIFIED;
  if (!AbilityRank_Parse("ABILITY_RANK_" + absl::AsciiStrToUpper(named),
                         &rank) ||
      rank == ABILITY_RANK_UNSPECIFIED) {
    LOG(FATAL) << "Unknown --ability_rank '" << named << "'";
  }
  return rank;
}

// Spends everything the last level gave.
void SpendPoints(CharacterInstance& character) {
  while (character.AllocateStat(PrimaryStatField(character.proto().job()))) {
  }
}

// Spends whatever the ranking left. A declined point is one with no measurable
// gain, such as a utility skill; spending it in catalog order beats leaving it.
// Noblesse SP is left to SpendNoblessePoints, which ranks every point.
void LearnTheRest(GameState& state) {
  for (const std::pair<const std::string, Skill>& entry : state.skills) {
    // HEXA nodes have their own spender, SpendSolErda.
    if (entry.second.guild() == GUILD_SKILL_NOBLESSE ||
        entry.second.hexa_node() != HEXA_NODE_KIND_UNSPECIFIED) {
      continue;
    }
    while (state.character.LearnSkill(entry.second)) {
    }
  }
}

// How long the book's ranking is played out. Shorter than a weapon tryout,
// since a ranking only needs to settle an order, and it's redone at every level
// of every climb.
constexpr double kBookSeconds = 10.0;

// How many cycles of the slowest cooldown a ranking window covers. One is
// enough to see a buff go up and come down; the window is half a run's cost.
constexpr double kBookCycles = 1.0;

// Seconds in a day, which a daily reset waits out. The game is idle, so a day
// of playtime is a day.
constexpr double kDaySeconds = 24.0 * 60.0 * 60.0;

// Wall-clock time the run's seconds start from, for things the game gates on
// its own reset: 2026-01-01 at the reset hour, in UTC (see main), so a day is
// always 24 hours and rolls over with the sim's boss day.
constexpr int64_t kSimEpoch = 1767225600 + kBossResetHour * 60 * 60;

// How long to play a character out. A window shorter than a buff's cycle
// measures a lever that extends the buff at exactly zero.
//
// It's based on the character's book, not the learned buffs, so SpendBook's two
// candidates are compared over the same window. `seconds` is in game seconds
// and is stretched on the way out for MeasureFight.
double WindowFor(const GameState& state, double seconds) {
  double cycle = 0.0;
  for (const std::pair<const std::string, Skill>& entry : state.skills) {
    const Skill& skill = entry.second;
    if (skill.has_buff() && state.character.HasBookFor(skill)) {
      cycle = std::max(cycle, skill.cooldown_seconds());
    }
  }
  return std::max(seconds, kBookCycles * CappedCycle(cycle)) *
         GameSpeedFactor(state.character.proto().level());
}

// Meso value of one point of damage on the map: what the mobs pay divided by
// what killing them costs, weighted by how many of each are present. A measured
// fight keeps HP from dropping, so kills are derived from damage.
double MesoPerDamage(const GameState& state, const DropBasis& basis,
                     const CombatParams& params, double item_drop_pct) {
  double paid = 0.0;
  double body = 0.0;
  for (const CombatType& type : params.types) {
    if (type.mob == nullptr || type.mob->boss() || type.mob->max_hp() <= 0) {
      continue;
    }
    double count = std::max(1, type.simultaneous);
    paid +=
        count * MesoPerKill(*type.mob, DropsPerKill(state, basis, *type.mob),
                            item_drop_pct);
    body += count * type.mob->max_hp();
  }
  return body > 0.0 ? paid / body : 0.0;
}

// Meso per second the character earns on the map, counting damage and the drop
// and meso levers. It ignores the respawn cap; BuffYield handles that with a
// played fight.
double CrowdRateOver(const GameState& state, const DropBasis& basis,
                     double seconds) {
  CombatParams params = ComputeCombatParams(state);
  if (!params.active || params.types.empty()) {
    return 0.0;
  }
  int enemies = 0;
  for (const CombatType& type : params.types) {
    enemies += type.simultaneous;
  }
  enemies = std::max(1, enemies);
  Sequence played = MeasureFight(params, WindowFor(state, seconds), enemies);
  if (!Exact()) {
    ToCycleShare(params, &played);
  }
  if (played.seconds <= 0.0) {
    return 0.0;
  }
  DerivedStats derived = DerivedStatsFor(state.character, state.skills);
  return played.damage / played.seconds *
         MesoPerDamage(state, basis, params, derived.item_drop_pct) *
         (1.0 + MesoBonus(derived)) * derived.meso_final_mult;
}

double CrowdRate(const GameState& state, const DropBasis& basis) {
  return CrowdRateOver(state, basis, kBookSeconds);
}

// What one clear of `difficulty` pays: flat meso, unaffected by %meso, plus
// drops at the drop rate, valued via //analysis:drop_value.
double BossPayout(const GameState& state, const DropBasis& basis,
                  const BossDifficulty& difficulty, double item_drop_pct) {
  double paid = difficulty.meso() * MesoIncomeScale();
  for (const MobDrop& drop : difficulty.drops()) {
    double rate = BossDropRate(drop, item_drop_pct) * DropRolls(drop);
    if (rate <= 0.0) {
      continue;
    }
    if (drop.has_item()) {
      std::map<std::string, ItemPrototype>::const_iterator it =
          state.items.find(drop.item());
      if (it != state.items.end()) {
        paid += rate * ItemDropValue(basis, drop.item(), it->second);
      }
      continue;
    }
    if (!drop.has_equip()) {
      continue;
    }
    std::map<std::string, EquipPrototype>::const_iterator it =
        state.equips.find(drop.equip());
    if (it != state.equips.end()) {
      paid += rate * EquipDropValue(state, basis, it->second);
    }
  }
  return paid;
}

// Meso per second from the target fight: a clear's payout over how long it
// takes. In meso, like the crowd rate, so the book can weigh the two.
double BossRateOver(const GameState& state, const DropBasis& basis,
                    double seconds) {
  std::pair<std::string, int> fight;
  if (!AimedFight(state, &fight)) {
    return 0.0;
  }
  const BossDifficulty& difficulty =
      state.bosses.at(fight.first).difficulties(fight.second);
  int phase = BossObjectivePhase(state.mobs, difficulty);
  CombatParams params =
      ComputeBossParams(state, fight.first, difficulty, phase);
  if (!params.active) {
    return 0.0;
  }
  const double window = WindowFor(state, seconds);
  Sequence played = MeasureFight(params, window);
  int64_t body = BossTotalHp(state.mobs, difficulty);
  if (played.seconds <= 0.0 || body <= 0) {
    return 0.0;
  }
  const double ascents = MeasureAscents(params, window, played.damage);
  if (!Exact()) {
    ToCycleShare(params, &played);
  }
  double dps =
      WithAscents(played.damage / played.seconds, static_cast<double>(body),
                  ascents, difficulty.time_limit_seconds());
  double drop_pct = DerivedStatsFor(state.character, state.skills, {},
                                    state.party, Activity::kBossing)
                        .item_drop_pct;
  return BossPayout(state, basis, difficulty, drop_pct) * dps / body;
}

double BossRate(const GameState& state, const DropBasis& basis) {
  return BossRateOver(state, basis, kBookSeconds);
}

// Ranks the book on both rates at once: ranked on the map alone, the Hero
// reaches Hilla with nothing that kills her. The geometric mean, not a sum, so
// a build that can't hurt a boss can't score on the map alone. If one rate has
// nothing to measure, the other is used alone.
double BookRate(const GameState& state, const DropBasis& basis) {
  // Two fights that only read the character, so they're played side by side.
  double rates[2] = {0.0, 0.0};
  ParallelFor(2, [&](int i) {
    rates[i] = i == 0 ? CrowdRate(state, basis) : BossRate(state, basis);
  });
  const double crowd = rates[0];
  const double boss = rates[1];
  if (crowd <= 0.0) {
    return boss;
  }
  if (boss <= 0.0) {
    return crowd;
  }
  return std::sqrt(crowd * boss);
}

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

// Pieces of the set under `key` the character wears; 0 if the catalog doesn't
// have the set.
int PiecesWorn(const GameState& state, const std::string& key) {
  std::map<std::string, EquipSet>::const_iterator it =
      state.character.equip_sets().find(key);
  if (it == state.character.equip_sets().end()) {
    return 0;
  }
  return state.character.PiecesWornOf(it->second);
}

// Total pieces in the set, which the worn count is read against. Taken from the
// set rather than written here, so a new piece is counted automatically.
int SetSize(const GameState& state, const std::string& key) {
  std::map<std::string, EquipSet>::const_iterator it =
      state.character.equip_sets().find(key);
  return it == state.character.equip_sets().end()
             ? 0
             : it->second.complete_pieces();
}

// The weapon's stars and remaining upgrade slots. -1 each when empty-handed,
// which shows as an empty row rather than zero.
std::pair<int, int> WeaponUpgrades(const GameState& state) {
  WornGear::const_iterator it =
      state.character.equipped().find(EQUIP_SLOT_PRIMARY_WEAPON);
  if (it == state.character.equipped().end()) {
    return {-1, -1};
  }
  return {it->second->stars(),
          it->second->equip_state().remaining_upgrade_slots()};
}

// Sells the Etc tab, keeping items the shop pays nothing for. Currencies aren't
// in the tab, but a worthless drop is still better kept than put on the
// buy-back shelf.
int64_t SellDrops(CharacterInstance& character) {
  int64_t earned = 0;
  int i = 0;
  while (i < static_cast<int>(character.stackables().size())) {
    const StackableItem& stack = character.stackables()[i];
    int count = stack.count();
    if (stack.prototype().sell_price() <= 0) {
      ++i;
      continue;
    }
    earned += character.SellStackable(i, count);
  }
  return earned;
}

// What the current encounter pays per second, and what it kills.
struct Yield {
  std::vector<double> kills_per_second;  // parallel to CombatParams::types
  double exp_per_second = 0.0;
  bool died = false;
};

// Plays the encounter without banking anything and reports the rate it settles
// at: the opening respawns go unmeasured, since a full map pays a burst no
// steady farm sees. The rate holds until the level or map changes, so the
// climb measures once and awards a whole stretch, giving up HP drift within it.
Yield MeasureYield(const GameState& state, const CombatParams& params,
                   const ProbeWindow& window, double step) {
  Yield yield;
  yield.kills_per_second.assign(params.types.size(), 0.0);
  if (!params.active || params.types.empty()) {
    yield.died = true;
    return yield;
  }
  const double settle = window.settle_beats * params.respawn_seconds;
  const double measure = std::max(
      step, window.seconds * GameSpeedFactor(state.character.proto().level()));
  std::vector<int64_t> total(params.types.size(), 0);
  double exp = 0.0;
  double measured = 0.0;
  CombatSim sim;
  for (double elapsed = 0.0; measured < measure; elapsed += step) {
    sim.Advance(params, step);
    if (sim.view().died_this_step) {
      yield.died = true;
      return yield;
    }
    if (elapsed < settle) {
      continue;
    }
    measured += step;
    const std::vector<int64_t>& kills = sim.view().kills_this_step;
    for (std::size_t i = 0; i < params.types.size(); ++i) {
      total[i] += kills[i];
      const double mult = GetFidelityConfig().exp_level_mult
                              ? ExpLevelMultiplier(params.player_level -
                                                   params.types[i].mob->level())
                              : 1.0;
      exp += kills[i] * params.types[i].mob->exp() * mult;
    }
  }
  for (std::size_t i = 0; i < params.types.size(); ++i) {
    yield.kills_per_second[i] = total[i] / measured;
  }
  yield.exp_per_second = exp * (1.0 + params.exp_pct) / measured;
  return yield;
}

// Result of probing one map.
struct Probe {
  double exp_per_second = 0.0;
  double meso_per_second = 0.0;
  bool died = false;
  // Highest missing unlocked Arcane Symbol slot this map can expect to drop
  // within a day of farming, or EQUIP_SLOT_UNSPECIFIED.
  EquipSlot symbol_slot = EQUIP_SLOT_UNSPECIFIED;
};

// What `map` pays with the character as they are. The fight runs straight from
// CombatParams rather than AdvanceCombat, so the probe costs no EXP, meso or
// HP.
Probe ProbeMap(const GameState& state, const DropBasis& basis,
               const std::string& map, const ProbeWindow& window, double step,
               const std::vector<EquipSlot>& missing_symbols = {},
               double drop_pct = 0.0) {
  CombatParams params = ComputeCombatParams(state, map);

  Probe probe;
  Yield yield = MeasureYield(state, params, window, step);
  if (yield.died) {
    probe.died = true;  // nothing to fight is as bad as unusable
    return probe;
  }
  probe.exp_per_second = yield.exp_per_second;
  // The character's own levers are included because drop rate doesn't affect
  // every map equally: it raises Etc drops without limit but the meso drop only
  // to certain.
  probe.meso_per_second = MesoPerSecondFor(
      state, CrowdFor(state, basis, params, yield.kills_per_second));
  if (!missing_symbols.empty()) {
    std::map<EquipSlot, double> drops_per_day;
    for (std::size_t i = 0; i < params.types.size(); ++i) {
      if (params.types[i].mob == nullptr || yield.kills_per_second[i] <= 0.0) {
        continue;
      }
      for (const MobDrop& drop : params.types[i].mob->drops()) {
        if (drop.equip().empty() || drop.per_kill() <= 0.0) {
          continue;
        }
        std::map<std::string, EquipPrototype>::const_iterator eq_it =
            state.equips.find(drop.equip());
        if (eq_it == state.equips.end()) {
          continue;
        }
        const EquipSlot slot = eq_it->second.equip_slot();
        if (std::find(missing_symbols.begin(), missing_symbols.end(), slot) ==
            missing_symbols.end()) {
          continue;
        }
        drops_per_day[slot] += yield.kills_per_second[i] * drop.per_kill() *
                               DropRolls(drop) * (1.0 + drop_pct) * kDaySeconds;
      }
    }
    for (EquipSlot slot : missing_symbols) {
      std::map<EquipSlot, double>::const_iterator it = drops_per_day.find(slot);
      if (it != drops_per_day.end() && it->second >= 1.0) {
        probe.symbol_slot = slot;
        break;  // missing_symbols is ordered highest slot first
      }
    }
  }
  return probe;
}

// How far a map's level may sit from the character's for PickMapFor to probe
// it. Wide above, since a map over the character's level pays the farming gap
// bonus: at +25 a Marksman missed the 260s maps and took 13 days longer.
constexpr double kMapLevelsBelow = 30.0;
constexpr double kMapLevelsAbove = 40.0;

// Moves the character to the map, among those they survive, that pays best for
// what they're farming. Leaves them where they are if every map kills them,
// which the give-up clock then catches.
// How many of the last full probe's best maps a re-pick probes, unless exact.
// A new item moves the character's rate on every map about alike, so the
// order rarely changes beyond the top few; a new level re-probes them all.
constexpr std::size_t kNearMaps = 4;

void PickMapFor(GameState& state, const std::vector<std::string>& all,
                const ProbeWindow& window, double step, double power_per_meso,
                HeldYardstick& held, bool for_meso,
                std::vector<std::string>* ranked = nullptr, bool full = true) {
  // ClaimableSymbols only grants Arcane dailies up to HighestSymbolOwned. Fast
  // leveling can jump straight from Arcana to Tenebris/Grandis and miss Esfera
  // for the entire run (-440 AF, -30% FD on Extreme Black Mage). Main climbs
  // (state.bosses non-empty) detour briefly to farm the highest missing Arcane
  // Symbol whenever a map drops it within ~1 day; alts never do.
  const std::vector<EquipSlot> missing_symbols =
      state.bosses.empty() ? std::vector<EquipSlot>{}
                           : MissingArcaneSymbolSlots(state);
  std::vector<std::string> near;
  const bool partial = !full && !Exact() && missing_symbols.empty() &&
                       ranked != nullptr && !ranked->empty();
  if (partial) {
    near = *ranked;
    if (std::find(near.begin(), near.end(), state.current_map) == near.end()) {
      near.push_back(state.current_map);
    }
  }
  const std::vector<std::string>& candidates = partial ? near : all;
  // One basis for every map: a drop's value depends on the character, not the
  // map that dropped it.
  DropBasis basis = DropBasisFor(state, power_per_meso, held);
  const double drop_pct =
      missing_symbols.empty()
          ? 0.0
          : DerivedStatsFor(state.character, state.skills).item_drop_pct;
  const int level = state.character.proto().level();
  std::vector<const std::string*> probed;
  for (const std::string& map : candidates) {
    // Only maps near the character's level are probed: every probe plays a
    // fight, and a map far below pays little while one far above kills.
    std::map<std::string, MapData>::const_iterator data = state.maps.find(map);
    const bool drops_missing =
        !missing_symbols.empty() && data != state.maps.end() &&
        MapDropsAnySymbolSlot(state, data->second, missing_symbols);
    if (!drops_missing && data != state.maps.end() &&
        map != state.current_map) {
      const double at = MapLevel(state.mobs, data->second);
      if (at < level - kMapLevelsBelow || at > level + kMapLevelsAbove) {
        continue;
      }
    }
    probed.push_back(&map);
  }
  // Each probe only reads the character, so they're played side by side.
  std::vector<Probe> probes(probed.size());
  ParallelFor(static_cast<int>(probed.size()), [&](int i) {
    probes[i] = ProbeMap(state, basis, *probed[i], window, step,
                         missing_symbols, drop_pct);
  });
  std::string best;
  double best_rate = 0.0;
  EquipSlot best_symbol_slot = EQUIP_SLOT_UNSPECIFIED;
  std::string best_symbol;
  double best_symbol_rate = 0.0;
  std::vector<std::pair<double, std::string>> order;
  for (std::size_t i = 0; i < probed.size(); ++i) {
    const std::string& map = *probed[i];
    const Probe& probe = probes[i];
    double rate = for_meso ? probe.meso_per_second : probe.exp_per_second;
    if (probe.died || rate <= 0.0) {
      continue;
    }
    order.push_back({-rate, map});
    if (probe.symbol_slot != EQUIP_SLOT_UNSPECIFIED &&
        (probe.symbol_slot > best_symbol_slot ||
         (probe.symbol_slot == best_symbol_slot && rate > best_symbol_rate))) {
      best_symbol_slot = probe.symbol_slot;
      best_symbol_rate = rate;
      best_symbol = map;
    }
    if (rate <= best_rate) {
      continue;
    }
    best_rate = rate;
    best = map;
  }
  if (!best_symbol.empty()) {
    best = best_symbol;
  }
  if (!best.empty()) {
    state.current_map = best;
  }
  if (ranked != nullptr && !partial) {
    std::stable_sort(
        order.begin(), order.end(),
        [](const auto& a, const auto& b) { return a.first < b.first; });
    ranked->clear();
    for (std::size_t i = 0; i < order.size() && i < kNearMaps; ++i) {
      ranked->push_back(order[i].second);
    }
  }
}

// While climbing: the most EXP per second.
void PickMap(GameState& state, const std::vector<std::string>& candidates,
             const ProbeWindow& window, double step, double power_per_meso,
             HeldYardstick& held, std::vector<std::string>* ranked = nullptr,
             bool full = true) {
  PickMapFor(state, candidates, window, step, power_per_meso, held,
             /*for_meso=*/false, ranked, full);
}

// At the cap, where there's no EXP left to earn: the most meso per second.
void PickMoneyMap(GameState& state, const std::vector<std::string>& candidates,
                  const ProbeWindow& window, double step, double power_per_meso,
                  HeldYardstick& held) {
  PickMapFor(state, candidates, window, step, power_per_meso, held,
             /*for_meso=*/true);
}

// The last weapon scout's choice, and the level it was made at.
struct WeaponScout {
  EquipType settled = EQUIP_TYPE_UNSPECIFIED;
  int settled_at = 0;
};

// How many levels a chosen weapon type is trusted for. Scouting tries ten
// weapon types for a simulated minute each. It's re-scouted at every
// advancement regardless.
constexpr int kScoutEveryLevels = 5;

// The state the last map choice was made in: level and worn gear. Stars and
// scrolls change at nearly every look, so they're left out.
struct MapChoice {
  int level = 0;
  std::string worn;
  // The last full probe's best maps, which a re-pick on new gear probes.
  std::vector<std::string> ranked;
  // The character's damage when the money map was last chosen. At the cap the
  // level stops changing, so the endgame re-picks on damage growth instead.
  int64_t power = 0;
};

// One line per slot with just the item's name. Both decisions below re-run on
// this: a different item counts as a change, a star on the same item doesn't.
// The familiars boss fights summon, as Climb::familiars has them.
std::string FamiliarsSummoned(const CharacterInstance& character) {
  const FamiliarBook& book = character.familiars();
  std::string text =
      "Bond " + std::to_string(FamiliarSkillLevel(TotalFamiliarLevels(book)));
  for (const std::string& name : character.summoned_familiars(
           character.SlotFor(PresetKind::kFamiliars, Activity::kBossing))) {
    text += (text.find(';') == std::string::npos ? "; " : ", ") + name + " L" +
            std::to_string(FamiliarLevel(book, name));
    if (const Familiar* familiar = FindFamiliar(book, name)) {
      for (const FamiliarLine& line : familiar->lines()) {
        // The enum's name less its 19-letter FAMILIAR_LINE_TYPE_ prefix.
        text += " " + FamiliarLineType_Name(line.type()).substr(19);
      }
    }
  }
  return text;
}

// The Special Skill Rings boss fights wear, as "Ring of Restraint Lv. 4,
// Continuous Ring Lv. 3", or "none".
std::string SkillRingsWorn(const CharacterInstance& character) {
  std::string rings;
  for (const std::pair<const EquipSlot, const EquipInstance*>& worn :
       character.equipped(kBossGear)) {
    if (worn.second->prototype().has_equipment_skill()) {
      rings += (rings.empty() ? "" : ", ") + worn.second->name();
    }
  }
  return rings.empty() ? "none" : rings;
}

std::string WornNames(const GameState& state) {
  std::string worn;
  for (StatPreset gear : {kFarmGear, kBossGear}) {
    for (const std::pair<const EquipSlot, const EquipInstance*>& item :
         state.character.equipped(gear)) {
      absl::StrAppend(&worn, item.second->name(), "\n");
    }
  }
  return worn;
}

// The character's current Farming-preset Combat Power (kept explicit for
// telemetry even when PowerNow uses the Bossing preset).
int64_t FarmCombatPower(const GameState& state) {
  const Character& proto = state.character.proto();
  DerivedStats derived = DerivedStatsFor(state.character, state.skills);
  return CombatPower(
      OffenseStatsFor(proto.job(), proto.level(), proto.allocated_stats(),
                      TotalEquipStats(state.character, derived),
                      state.character.weapon_type(), /*attack_skill=*/nullptr,
                      /*attack_level=*/0, PassiveOffenseFor(derived)),
      /*vs_boss=*/true);
}

// The character's current damage against a boss.
int64_t PowerNow(const GameState& state) {
  const Character& proto = state.character.proto();
  const Activity activity =
      Policy().boss_tracking ? Activity::kBossing : Activity::kFarming;
  DerivedStats derived =
      DerivedStatsFor(state.character, state.skills, {}, {}, activity);
  return CombatPower(
      OffenseStatsFor(proto.job(), proto.level(), proto.allocated_stats(),
                      TotalEquipStats(state.character, derived),
                      state.character.weapon_type(), /*attack_skill=*/nullptr,
                      /*attack_level=*/0, PassiveOffenseFor(derived)),
      /*vs_boss=*/true);
}

// How much stronger the character must get before the worth tables, the matrix
// and the money map are redone, since the ranking changes with the kit. Double
// rather than half again: past 230 cubes lift a character that far every few
// days, and each redo is hundreds of measured fights.
constexpr double kRemeasureGrowth = 2.0;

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
constexpr double kReplanGrowth = 4.0;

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

// Fragments gained before the HEXA Matrix is topped up again: about a day's
// farming, and more than most single levels cost, so a top-up usually buys.
// Three days' worth unless exact, since each top-up prices every node.
int64_t HexaTopUpFragments() {
  return Exact() ? 200 : 600;
}

PlanKey PlanKeyFor(const GameState& state) {
  PlanKey key;
  const Character& proto = state.character.proto();
  key.worn = WornNames(state);
  for (const std::pair<const std::string, Skill>& entry : state.skills) {
    if (entry.second.v_node() != V_NODE_KIND_UNSPECIFIED) {
      continue;
    }
    int level = state.character.skill_level(entry.second);
    if (level > 0) {
      absl::StrAppend(&key.skills, entry.first, "=", level, "\n");
    }
  }
  key.map = state.current_map;
  AimedFight(state, &key.fight);
  key.points = proto.hyper_sp() + proto.v_points();
  for (const std::pair<const int32_t, int32_t>& pool : proto.sp_by_stage()) {
    key.points += pool.second;
  }
  return key;
}

// Takes the path's next advancement when the level allows, and wears the
// starter gear it comes with.
void AdvanceIfReady(GameState& state, const std::vector<Job>& path, int* taken,
                    WeaponScout& scout) {
  if (!state.character.CanAdvanceJob() ||
      *taken >= static_cast<int>(path.size())) {
    return;
  }
  Job job = path[(*taken)++];
  PerformJobAdvancement(state, job);
  scout.settled = EQUIP_TYPE_UNSPECIFIED;
  for (const std::string& key : StarterEquipsFor(job)) {
    std::map<std::string, EquipPrototype>::const_iterator it =
        state.equips.find(key);
    if (it != state.equips.end()) {
      EquipByName(state.character, it->second.name());
    }
  }
}

// Spends the book, then the matrix, on the drop-valued rate.
void ReplanBook(GameState& state, GearShopper& shopper, ToggleChoice& toggles,
                MatrixChoice& matrix) {
  DropBasis basis =
      DropBasisFor(state, shopper.power_per_meso(), shopper.yardstick());
  SpendBookWithToggles(
      state, [&basis](GameState& inner) { return BookRate(inner, basis); },
      &toggles);
  // Plan the matrix after the book, on the same rate. See MatrixChoice.
  double defence = AimedDefence(state);
  int64_t power = PowerNow(state);
  bool replan = !matrix.planned || defence != matrix.defence ||
                power >= matrix.power * kReplanGrowth;
  if (replan && state.character.v_matrix_unlocked()) {
    matrix = {true, defence, power};
  }
  SpendVMatrix(
      state, [&basis](GameState& inner) { return BookRate(inner, basis); },
      replan, &matrix.memo);
}

// The HEXA Matrix and HEXA Stats, on the book's rate, once enough Fragments
// have come in since the last top-up.
void SpendSolErda(GameState& state, GearShopper& shopper, MatrixChoice& matrix,
                  Ledger& ledger) {
  const int64_t fragments = state.character.sol_erda_fragments();
  if (state.character.proto().job_stage() < kSixthJobStage ||
      fragments < matrix.hexa_fragments + HexaTopUpFragments()) {
    return;
  }
  DropBasis basis =
      DropBasisFor(state, shopper.power_per_meso(), shopper.yardstick());
  const int64_t energy = state.character.sol_erda_energy();
  // HEXA Stats score off bossing alone (the user's call): a stat is chosen
  // once and kept, and bossing is what it's chosen for.
  const SkillRate bossing = [&basis](GameState& inner) {
    const double boss = BossRate(inner, basis);
    return boss > 0.0 ? boss : BookRate(inner, basis);
  };
  if (Policy().hexa_ia_legion) {
    // Unlock Sol Janus: Dawn Lv1 first when affordable for fast mobbing.
    for (const std::pair<const std::string, Skill>& entry : state.skills) {
      if (entry.second.name() == "Sol Janus: Dawn") {
        if (state.character.skill_level(entry.second) == 0 &&
            state.character.LevelsAffordable(entry.second) >= 1) {
          state.character.LearnSkill(entry.second, 1);
        }
        break;
      }
    }
    SpendHexaMatrix(state, bossing, &matrix.hexa_memo, &bossing);
  } else {
    SpendHexaMatrix(
        state, [&basis](GameState& inner) { return BookRate(inner, basis); },
        &matrix.hexa_memo, &bossing);
  }
  matrix.hexa_fragments = state.character.sol_erda_fragments();
  ledger.hexa_energy_spent += energy - state.character.sol_erda_energy();
  ledger.hexa_fragments_spent += fragments - matrix.hexa_fragments;
}

// The familiar EXP and cubes. Before the shelf, priced at the rate its last
// pass paid: a Familiar Cube buys far more damage per meso than the shelf's
// marginal offer, and after it the purse is empty.
void SpendOnFamiliars(GameState& state, GearShopper& shopper,
                      const FamiliarPrices& prices, Ledger& ledger) {
  if (!absl::GetFlag(FLAGS_familiars)) {
    return;
  }
  FamiliarSpend spend = SpendFamiliars(
      state, [&shopper](GameState& inner) { return shopper.Power(inner); },
      prices);
  ledger.familiars.levels += spend.levels;
  ledger.familiars.cubes += spend.cubes;
  ledger.familiars.meso += spend.meso;
}

// Everything the player does at a look, in the order that makes each step feed
// the next: the advancement first, then the points it gives, then drops sold
// for meso, then the weapon that meso buys, and only then where to farm.
struct DayPowerSnap {
  int day = 0;
  int64_t boss_cp = 0;
  int64_t gms_cp = 0;
  double dpm_chaos_kalos = 0.0;
  int64_t meso_held = 0;
  int64_t meso_earned = 0;
  double stars_mean = 0.0;
  int arcane_force = 0;
  int sacred_power = 0;
  int level = 0;
};

struct EconMetrics {
  int64_t meso_bonus_added = 0;
  int64_t meso_unlimited_refilled = 0;
  int64_t hexa_energy_bonus = 0;
  int64_t hexa_fragments_bonus = 0;
  int64_t symbol_copies_claimed = 0;
  int64_t boss_clears_total = 0;
  double boss_time_seconds = 0.0;
  int64_t boss_items_dropped = 0;
  std::map<std::string, int64_t> grandis_dropped;
  double power_now_max = 0.0;
  int64_t peak_boss_cp = 0;
  int peak_boss_cp_day = 0;
  int bag_first_full_day = 0;
  int days_bag_full = 0;
  int days_bag_full_120 = 0;
  int daily_symbols_blocked_bag_full = 0;
  int hexa_maxed_day = 0;
  int v_points_capped_hits = 0;
  int familiar_exp_capped_hits = 0;
  int days_wanted_unaffordable = 0;
  int days_wanted_unaffordable_120 = 0;
  int days_no_offer_with_meso = 0;
  int days_no_offer_with_meso_120 = 0;
  int days_no_offer_ge1b_120 = 0;
  int days_no_offer_ge10b_120 = 0;
  int days_no_offer_ge100b_120 = 0;
  int days_held_gt_1d_120 = 0;
  int days_held_gt_7d_120 = 0;
  int days_held_gt_30d_120 = 0;
  int days_zero_spend_120 = 0;
  int days_with_waiting_trace = 0;
  int days_with_waiting_trace_120 = 0;
  int slot_days_waiting_trace_120 = 0;
  int star_slot_days_blocked_no_spare = 0;
  int star_slot_days_blocked_no_spare_120 = 0;
  int star_slot_days_capped_no_spare = 0;
  int star_slot_days_capped_no_spare_120 = 0;
  int star_slot_days_penalized_no_spare_120 = 0;
  int star_slot_days_blocked_by_meso_120 = 0;
  std::vector<DayPowerSnap> day_snaps;
};

void TopUpUnlimitedMeso(CharacterInstance& character, const EconConfig& econ,
                        EconMetrics& metrics) {
  if (!econ.unlimited_meso || character.meso() >= kUnlimitedMesoFloor) {
    return;
  }
  const int64_t add = kUnlimitedMesoTarget - character.meso();
  character.AddMeso(add);
  metrics.meso_unlimited_refilled += add;
}

int64_t ApplyMesoBonus(CharacterInstance& character, const EconConfig& econ,
                       EconMetrics& metrics, int64_t base) {
  if (econ.unlimited_meso || econ.meso_mult == 1.0) {
    return 0;
  }
  const int64_t extra = ExtraScaled(base, econ.meso_mult);
  if (extra > 0) {
    character.AddMeso(extra);
    metrics.meso_bonus_added += extra;
  }
  return extra;
}

// Measures live-state boss DPM (including Ascent skills) against `boss_key` /
// `difficulty_name`. Returns 0 if the fight is missing or inactive.
double MeasureLiveBossDpm(const GameState& state, const std::string& boss_key,
                          const std::string& difficulty_name,
                          double* required_dpm = nullptr) {
  auto it = state.bosses.find(boss_key);
  if (it == state.bosses.end()) {
    return 0.0;
  }
  const int idx = BossDifficultyIndex(it->second, difficulty_name);
  if (idx < 0) {
    return 0.0;
  }
  const BossDifficulty& diff = it->second.difficulties(idx);
  const int64_t body = BossTotalHp(state.mobs, diff);
  if (required_dpm != nullptr && diff.time_limit_seconds() > 0) {
    *required_dpm =
        static_cast<double>(body) / diff.time_limit_seconds() * 60.0;
  }
  const int phase = BossObjectivePhase(state.mobs, diff);
  const CombatParams params = ComputeBossParams(state, boss_key, diff, phase);
  if (!params.active) {
    return 0.0;
  }
  constexpr double kWindow = 30.0 * 60.0;
  const Sequence played = MeasureFight(params, kWindow);
  if (played.seconds <= 0.0) {
    return 0.0;
  }
  const double ascents = MeasureAscents(params, kWindow, played.damage);
  const double dps =
      WithAscents(played.damage / played.seconds, static_cast<double>(body),
                  ascents, diff.time_limit_seconds());
  return dps * 60.0;
}

double MeanBossStars(const CharacterInstance& character) {
  int pieces = 0;
  int stars = 0;
  for (const auto& [slot, item] : character.equipped(kBossGear)) {
    if (Supports(item->prototype(), UPGRADE_STAR_FORCE) &&
        item->max_stars() > 0) {
      ++pieces;
      stars += item->stars();
    }
  }
  return pieces == 0 ? 0.0 : static_cast<double>(stars) / pieces;
}

void Retool(GameState& state, const std::vector<Job>& path, int* taken,
            const std::vector<std::string>& maps, const ProbeWindow& window,
            double step, Purse& purse, GearShopper& shopper, WeaponScout& scout,
            PlanKey& planned, ToggleChoice& toggles, MatrixChoice& matrix,
            MapChoice& mapped, Ledger& ledger, std::string* ring_memo,
            const FamiliarPrices& familiar_prices, const EconConfig& econ,
            EconMetrics& econ_metrics) {
  AdvanceIfReady(state, path, taken, scout);
  SpendPoints(state.character);
  const int64_t etc = SellDrops(state.character);
  ledger.etc_sales +=
      etc + ApplyMesoBonus(state.character, econ, econ_metrics, etc);
  TopUpUnlimitedMeso(state.character, econ, econ_metrics);
  purse.Note(state.character);
  ledger.boxes_opened += OpenBoxes(state);
  PolishRings(state);
  UseExceptionalHammers(state);
  // Restore boomed pieces before WearBestFromBag or Outfit can equip a fresh
  // 0-star drop/box copy or spend a waiting trace's tokens on a new piece.
  GearSpend recovered = shopper.RecoverWaiting(state);
  // Wear dropped gear before buying, so the weapon measurement sees the rest of
  // the outfit. Spare symbols are absorbed at the same time to free bag rows.
  WearBestFromBag(state.character);
  CollectSymbols(state.character);
  int level = state.character.proto().level();
  if (scout.settled == EQUIP_TYPE_UNSPECIFIED ||
      level - scout.settled_at >= kScoutEveryLevels) {
    scout.settled = SettledWeaponType(state, /*budget=*/true);
    scout.settled_at = level;
  }
  // Measured around the shelf rather than inside it: Outfit buys the weapon,
  // off-hand and shop equipment, and the ledger wants all three under shop
  // spending.
  TopUpUnlimitedMeso(state.character, econ, econ_metrics);
  int64_t before_shelf = state.character.meso();
  Outfit(state, /*budget=*/true, scout.settled);
  ledger.gear_bought +=
      std::max<int64_t>(0, before_shelf - state.character.meso());
  WearSkillRings(
      state, [&shopper](GameState& inner) { return shopper.Power(inner); },
      ring_memo);
  // Plan the book after the weapon, since a point's value depends on the weapon
  // in hand. Only replan when the PlanKey changed.
  if (!(PlanKeyFor(state) == planned)) {
    int64_t points = state.character.v_points();
    ReplanBook(state, shopper, toggles, matrix);
    ledger.v_points_spent += points - state.character.v_points();
  }
  SpendSolErda(state, shopper, matrix, ledger);
  LearnTheRest(state);
  // Record the key after the free skills, since the key reads their levels.
  // Recorded before, every look would find a key the last look couldn't have
  // stored and replan regardless.
  planned = PlanKeyFor(state);
  // After the weapon, because scrolling last tier's weapon wastes meso: the
  // next weapon replaces it, slots and stars included. Dropped scrolls first,
  // so a trace doesn't take a slot one of them would fill for free.
  ledger.dropped_scrolls += UseDroppedScrolls(state);
  TopUpUnlimitedMeso(state.character, econ, econ_metrics);
  SpendOnFamiliars(state, shopper, familiar_prices, ledger);
  const GearSpend pass_spend = shopper.Spend(state);
  ledger.buffs.bought += pass_spend.consumable_unlocks;
  ++ledger.looks;
  if (pass_spend.meso() == 0 && recovered.meso() == 0 &&
      pass_spend.consumable_unlocks == 0) {
    ++ledger.zero_spend_looks;
  }
  ApplyMesoBonus(state.character, econ, econ_metrics, pass_spend.sold);
  TopUpUnlimitedMeso(state.character, econ, econ_metrics);
  purse.Note(state.character);
  std::string worn = WornNames(state);
  const int now_level = state.character.proto().level();
  if (mapped.level != now_level || mapped.worn != worn) {
    const bool full = mapped.level != now_level;
    mapped.level = now_level;
    mapped.worn = std::move(worn);
    PickMap(state, maps, window, step, shopper.power_per_meso(),
            shopper.yardstick(), &mapped.ranked, full);
  }
}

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
std::string FightKey(const std::string& boss, int difficulty) {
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
const char* const kFrozenPieces[] = {"Frozen Top",    "Frozen Bottom",
                                     "Frozen Hat",    "Frozen Cape",
                                     "Frozen Gloves", "Frozen Boots"};
constexpr int kNumFrozenPieces = 6;
const char* const kFrozenTokens[] = {"Frozen Weapon Token",
                                     "Frozen Secondary Token"};
// The same two tokens by catalog key, as mob drop lists name them.
const char* const kFrozenTokenKeys[] = {"frozen_weapon_token",
                                        "frozen_secondary_token"};
constexpr int kNumFrozenTokens = 2;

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

struct BaselineDailyRow {
  int day = 0;
  double exact_day = 0.0;
  int level = 0;
  std::string current_map;
  int64_t boss_cp = 0;
  int64_t farm_cp = 0;
  int farm_cp_i32 = 0;
  int64_t gms_cp = 0;
  int arcane_force = 0;
  int sacred_power = 0;
  int64_t meso_held = 0;
  int64_t meso_earned_net = 0;
  int64_t meso_earned_gross = 0;
  int64_t meso_bosses = 0;
  int64_t spent_shop_gear = 0;
  int64_t spent_scrolls = 0;
  int64_t spent_stars = 0;
  int64_t spent_cubes = 0;
  int64_t spent_flames = 0;
  int64_t spent_symbols = 0;
  int64_t spent_replacements = 0;
  int64_t spent_copies = 0;
  int64_t spent_buffs_rent = 0;
  int64_t spent_buffs_own = 0;
  int64_t spent_familiars = 0;
  int star_attempts = 0;
  int star_destroys = 0;
  int booms = 0;
  int worn_star_pieces = 0;
  int worn_stars_sum = 0;
  int worn_stars_22plus = 0;
  int boss_worn_count = 0;
  int cubes_bought = 0;
  int flames_bought = 0;
  int64_t sol_erda_energy_earned = 0;
  int64_t sol_erda_frags_earned = 0;
  int64_t sol_erda_frags_spent = 0;
  int hexa_total_lv = 0;
  int64_t boss_clears_total = 0;
  int looks_total = 0;
  int zero_spend_looks = 0;
  double shopper_ppm = 0.0;
  int equip_bag_size = 0;
  int equip_bag_traces = 0;
  int equip_bag_symbols = 0;
  int bank_used = 0;
  int etc_stacks = 0;
  std::string emblem_worn;
  int frenzy_owned = 0;
};

struct BaselineGearRow {
  std::string snap_label;
  double exact_day = 0.0;
  std::string preset;
  std::string slot;
  std::string item_name;
  std::string set_label;
  int item_level = 0;
  int stars = 0;
  int max_stars = 0;
  int scroll_successes = 0;
  int open_slots = 0;
  int scroll_att = 0;
  int symbol_level = 0;
  int symbol_exp = 0;
  int symbol_next = 0;
  std::string main_rank;
  int main_pct = 0;
  std::string main_lines;
  std::string bonus_rank;
  int bonus_pct = 0;
  std::string bonus_lines;
  int flame_score = 0;
  std::string flame_lines;
  int spares_held = 0;
  int held_spares_used = 0;
};

struct BaselineBossGapRow {
  std::string snap_label;
  double exact_day = 0.0;
  std::string boss_key;
  std::string difficulty;
  std::string label;
  int unlock_level = 0;
  int char_level = 0;
  int max_mob_level = 0;
  int entry_ok = 0;
  int req_af = 0;
  int owned_af = 0;
  int req_sf_max = 0;
  int owned_sf = 0;
  double force_mult_min = 1.0;
  double force_mult_max = 1.0;
  double level_mult_min = 1.0;
  int boss_pdr = 0;
  double char_ied = 0.0;
  double ied_mult = 1.0;
  int64_t total_hp = 0;
  int time_limit_s = 0;
  double req_dpm = 0.0;
  int cleared_so_far = 0;
  int attempts_so_far = 0;
  double best_done_so_far = 0.0;
  double first_clear_day = -1.0;
  double raw_dpm = 0.0;
  double raw_implied_s = 0.0;
  double raw_gap_ratio = 0.0;
  double raw_gap_if_full_force = 0.0;
  double raw_gap_if_max_force = 0.0;
  double raw_gap_if_equal_level = 0.0;
  int full_sim_ran = 0;
  int sim_won = 0;
  double sim_clear_s = 0.0;
  double sim_done_frac = 0.0;
  int sim_phase_reached = 0;
  double sim_exact_gap_ratio = -1.0;
  double mechanics_tax_ratio = -1.0;
  std::string blocking_gate;
};

struct BaselineSnapSummary {
  std::string snap_label;
  double exact_day = 0.0;
  int level = 0;
  int job_stage = 0;
  std::string current_map;
  int64_t boss_cp = 0;
  int64_t farm_cp = 0;
  int farm_cp_i32 = 0;
  int64_t gms_cp = 0;
  int boss_primary = 0;
  int boss_secondary = 0;
  int boss_attack = 0;
  double boss_dmg_pct = 0.0;
  double boss_boss_pct = 0.0;
  double boss_final_dmg_pct = 0.0;
  double boss_crit_rate = 0.0;
  double boss_crit_dmg = 0.0;
  double boss_ied = 0.0;
  double boss_mastery = 0.0;
  double farm_meso_pct = 0.0;
  double farm_drop_pct = 0.0;
  double boss_drop_pct = 0.0;
  double shopper_ppm = 0.0;
  int arcane_force = 0;
  int sacred_power = 0;
  int arcane_sym_sum = 0;
  int sacred_sym_sum = 0;
  int grand_sacred_lv = 0;
  int legion_level = 0;
  int legion_rank = 0;
  int legion_points = 0;
  int noblesse_sp = 0;
  int alts_count = 0;
  std::string links_str;
  std::string familiars_str;
  std::string rings_str;
  std::string soul_str;
  int64_t meso_held = 0;
  int64_t meso_earned_net = 0;
  int64_t meso_earned_gross = 0;
  int64_t meso_mobs_gross = 0;
  int64_t meso_etc = 0;
  int64_t meso_gear_sold = 0;
  int64_t meso_bosses = 0;
  int64_t meso_alts = 0;
  int64_t spent_shop_gear = 0;
  int64_t spent_scrolls = 0;
  int64_t spent_stars = 0;
  int64_t spent_cubes = 0;
  int64_t spent_flames = 0;
  int64_t spent_symbols = 0;
  int64_t spent_replacements = 0;
  int64_t spent_copies = 0;
  int64_t spent_buffs_rent = 0;
  int64_t spent_buffs_own = 0;
  int64_t spent_familiars = 0;
  int worn_star_pieces = 0;
  int worn_stars_sum = 0;
  int worn_stars_17plus = 0;
  int worn_stars_20plus = 0;
  int worn_stars_22plus = 0;
  int boss_worn_count = 0;
  int star_attempts = 0;
  int star_fails = 0;
  int star_destroys = 0;
  int booms = 0;
  int stars_gained = 0;
  int cubes_red = 0;
  int cubes_black = 0;
  int cubes_black_kept = 0;
  int cubes_green = 0;
  int cubes_white = 0;
  int cubes_white_kept = 0;
  int cubes_farm = 0;
  int flames_burning = 0;
  int flames_black = 0;
  int flames_black_kept = 0;
  int symbol_levels = 0;
  int familiars_levels = 0;
  int familiars_cubes = 0;
  int boxes_opened = 0;
  int dropped_scrolls = 0;
  int64_t honor_spent = 0;
  int64_t honor_held = 0;
  int64_t v_points_spent = 0;
  int64_t v_points_held = 0;
  int64_t sol_erda_energy_held = 0;
  int64_t sol_erda_energy_spent = 0;
  int64_t sol_erda_energy_earned = 0;
  int64_t sol_erda_frags_held = 0;
  int64_t sol_erda_frags_spent = 0;
  int64_t sol_erda_frags_earned = 0;
  int hexa_nodes_total_lv = 0;
  int hexa_nodes_maxed = 0;
  std::string hexa_nodes_str;
  std::string hexa_stats_str;
  int equip_bag_size = 0;
  int equip_bag_traces = 0;
  int equip_bag_symbols = 0;
  int bank_used = 0;
  int etc_stacks = 0;
  int looks_total = 0;
  int zero_spend_looks = 0;
  int frenzy_owned = 0;
  std::string held_spares_used_str;
  std::string spares_held_str;
  std::string traces_held_str;
  std::string currencies_held_str;
};

struct BaselinePeakState {
  bool recorded = false;
  int64_t boss_cp = -1;
  double exact_day = 0.0;
  Character proto;
  AltLevels alts;
  std::vector<LegionMember> legion_mules;
  Legion legion;
  int noblesse_sp_earned = 0;
  int account_max_level = 0;
  std::map<std::string, BossLog> boss_logs;
  BaselineSnapSummary summary;
  std::vector<BaselineGearRow> gear;
};

struct BaselineData {
  std::vector<BaselineDailyRow> daily;
  std::vector<BaselineSnapSummary> summaries;
  std::vector<BaselineGearRow> gear;
  std::vector<BaselineBossGapRow> boss_gaps;
  BaselinePeakState peak;
  double bag_first_full_day = -1.0;
  int bag_first_full_level = 0;
  int bag_first_full_symbols = 0;
  int bag_first_full_traces = 0;
  int64_t bag_first_full_boss_cp = 0;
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
  bool has_power_flags = false;
  Legion final_legion;
  std::vector<LegionMember> final_legion_roster;
  LinkTally final_link_tally;
  int final_noblesse_sp = 0;
  PowerBonus final_always_bonus;
  PowerBonus final_boss_bonus;
  PowerBonus final_consumables_bonus;
  std::string decompose_rows;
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
  EconMetrics econ;
  int fid_boss_sol_erda_edits = 0;
  int fid_boss_minor_edits = 0;
  int64_t fid_daily_exp_total = 0;
  int fid_daily_exp_days = 0;
  EternalSupplyTracker fid_eternal;
  int fid_eternal_dropped_full = 0;
  TraceRestorePool fid_trace;
  RunStats stats;
  unsigned int seed = 0;
  BaselineData baseline;
};

// Counts this step's kills against the tokens they could have dropped.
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

// Kills over a stretch of `seconds`. `carry` holds the fractional kills left
// from the last stretch, so a mob killed every two minutes is still killed
// thirty times an hour instead of being rounded away at every jump.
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

// Records any Frozen piece or token picked up since the last look. Called
// before the level's shopping, so a counted token hasn't been spent yet.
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

// Every daily clear the climb has made so far, over all bosses.
int64_t ClearsSoFar(const Climb& climb) {
  int64_t clears = 0;
  for (const std::pair<const std::string, BossLog>& entry : climb.bosses) {
    clears += entry.second.clears;
  }
  return clears;
}

// Records playtime, meso and worn gear at every milestone this level just
// reached. Called after the level's shopping, so a milestone shows what the
// character left it with rather than arrived with.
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

// The levels --potential_levels names, in order.
std::vector<int> PotentialLevels() {
  std::vector<int> levels;
  for (const std::string& text : absl::GetFlag(FLAGS_potential_levels)) {
    int level = 0;
    if (absl::SimpleAtoi(text, &level)) {
      levels.push_back(level);
    } else {
      LOG(WARNING) << "not a level in --potential_levels: " << text;
    }
  }
  std::sort(levels.begin(), levels.end());
  return levels;
}

std::string WithoutPrefix(const std::string& name, const std::string& prefix) {
  return name.rfind(prefix, 0) == 0 ? name.substr(prefix.size()) : name;
}

// The set `proto` counts toward, by its short name, or "" for none.
std::string SetLabelOf(const GameState& state, const EquipPrototype& proto) {
  for (const std::pair<const std::string, EquipSet>& entry :
       state.character.equip_sets()) {
    for (const EquipSetMember& member : entry.second.members()) {
      bool named = member.has_family() && member.family() == proto.set_family();
      for (const std::string& name : member.items().name()) {
        named = named || name == proto.name();
      }
      if (!named) {
        continue;
      }
      std::string label = WithoutPrefix(EquipSetName_Name(entry.second.name()),
                                        "EQUIP_SET_NAME_");
      for (const char* line : {"_WARRIOR", "_BOWMAN", "_MAGICIAN", "_THIEF"}) {
        if (absl::EndsWith(label, line)) {
          label.resize(label.size() - std::strlen(line));
        }
      }
      static const std::map<std::string, std::string>* const kShort =
          new std::map<std::string, std::string>{
              {"FROZEN", "Frozen"},        {"BOSS_ACCESSORY", "BossAcc"},
              {"ROOT_ABYSS", "CRA"},       {"ABSOLAB", "Abso"},
              {"DAWN_BOSS", "Dawn"},       {"ARCANE_UMBRA", "Arcane"},
              {"PITCHED_BOSS", "Pitched"}, {"ETERNAL", "Eternal"},
              {"ANTIQUE_TOTEM", "Totem"}};
      std::map<std::string, std::string>::const_iterator it =
          kShort->find(label);
      return it == kShort->end() ? label : it->second;
    }
  }
  return "";
}

// Whether a flame line of `stat` grants `field`; the paired lines grant both.
bool FlameGrants(FlameStat stat, StatField field) {
  switch (stat) {
    case FLAME_STAT_STR:
      return field == STAT_FIELD_STR;
    case FLAME_STAT_DEX:
      return field == STAT_FIELD_DEX;
    case FLAME_STAT_INT:
      return field == STAT_FIELD_INT;
    case FLAME_STAT_LUK:
      return field == STAT_FIELD_LUK;
    case FLAME_STAT_STR_DEX:
      return field == STAT_FIELD_STR || field == STAT_FIELD_DEX;
    case FLAME_STAT_STR_INT:
      return field == STAT_FIELD_STR || field == STAT_FIELD_INT;
    case FLAME_STAT_STR_LUK:
      return field == STAT_FIELD_STR || field == STAT_FIELD_LUK;
    case FLAME_STAT_DEX_INT:
      return field == STAT_FIELD_DEX || field == STAT_FIELD_INT;
    case FLAME_STAT_DEX_LUK:
      return field == STAT_FIELD_DEX || field == STAT_FIELD_LUK;
    case FLAME_STAT_INT_LUK:
      return field == STAT_FIELD_INT || field == STAT_FIELD_LUK;
    default:
      return false;
  }
}

// The community's flame score, not this game's power: main stat, an eighth
// of the secondary, 4 per ATT (MATT for a mage) and 10 per All Stats %. Boss
// and Damage lines count nothing, as there.
int FlameScoreOf(const EquipPrototype& proto, const FlameLines& flame,
                 Job job) {
  const StatField main = PrimaryStatField(job);
  const StatField secondary = SecondaryStatField(job);
  const FlameStat attack =
      main == STAT_FIELD_INT ? FLAME_STAT_MAGIC_ATTACK : FLAME_STAT_ATTACK;
  double score = 0.0;
  for (const FlameLine& line : flame) {
    const int value = FlameLineValue(line, proto);
    if (FlameGrants(line.stat(), main)) {
      score += value;
    }
    if (FlameGrants(line.stat(), secondary)) {
      score += value / 8.0;
    }
    if (line.stat() == attack) {
      score += 4.0 * value;
    }
    if (line.stat() == FLAME_STAT_ALL_STAT) {
      score += 10.0 * value;
    }
  }
  return static_cast<int>(std::lround(score));
}

// A potential's %main stat (All Stats counting), or its %ATT (%MATT for a
// mage) on weaponry, on either track.
int StatPercentOf(const Potential& potential, EquipSlot slot, int item_level,
                  Job job) {
  const StatField main = PrimaryStatField(job);
  std::set<PotentialLineType> counted;
  if (IsWeaponryGroup(PotentialGroupOf(slot))) {
    counted = {main == STAT_FIELD_INT ? POTENTIAL_LINE_TYPE_MAGIC_ATTACK_PCT
                                      : POTENTIAL_LINE_TYPE_ATTACK_PCT};
  } else {
    counted = {POTENTIAL_LINE_TYPE_ALL_STATS_PCT,
               POTENTIAL_LINE_TYPE_BONUS_ALL_STATS_PCT};
    switch (main) {
      case STAT_FIELD_STR:
        counted.insert(
            {POTENTIAL_LINE_TYPE_STR_PCT, POTENTIAL_LINE_TYPE_BONUS_STR_PCT});
        break;
      case STAT_FIELD_DEX:
        counted.insert(
            {POTENTIAL_LINE_TYPE_DEX_PCT, POTENTIAL_LINE_TYPE_BONUS_DEX_PCT});
        break;
      case STAT_FIELD_INT:
        counted.insert(
            {POTENTIAL_LINE_TYPE_INT_PCT, POTENTIAL_LINE_TYPE_BONUS_INT_PCT});
        break;
      case STAT_FIELD_LUK:
        counted.insert(
            {POTENTIAL_LINE_TYPE_LUK_PCT, POTENTIAL_LINE_TYPE_BONUS_LUK_PCT});
        break;
      default:
        break;
    }
  }
  int percent = 0;
  for (const PotentialLine& line : potential.lines()) {
    if (counted.count(line.type()) > 0) {
      percent += PotentialLineValue(line.type(), line.rank(), item_level);
    }
  }
  return percent;
}

// Appends what `item`, worn in `at`, holds on both tracks, and its stars.
void AddSlotPotential(const GameState& held, EquipSlot at,
                      const EquipInstance& item, bool farm,
                      CheckpointPotentials& now) {
  CheckpointSlotPotential& slot = *now.add_slots();
  slot.set_slot(at);
  slot.set_plain(!item.CanCube() && item.max_stars() == 0);
  slot.set_farm(farm);
  slot.set_item(item.prototype().name());
  slot.set_item_level(item.prototype().required_level());
  *slot.mutable_main() = item.equip_state().main_potential();
  *slot.mutable_bonus() = item.equip_state().bonus_potential();
  slot.set_stars(item.stars());
  if (IsSymbol(item.prototype())) {
    slot.set_symbol_level(SymbolLevel(item.equip_state()));
  }
  *slot.mutable_flame() = item.equip_state().flame();
  const Equip& state = item.equip_state();
  slot.set_scroll_successes(state.scroll_successes());
  slot.set_scroll_attack(std::max(state.scroll_stats().attack(),
                                  state.scroll_stats().magic_attack()));
  slot.set_open_slots(state.remaining_upgrade_slots());
  const Job job = held.character.proto().job();
  slot.set_set(SetLabelOf(held, item.prototype()));
  // A weapon's flame is read by its ATT tier, which the score would swamp.
  if (!IsWeaponryGroup(PotentialGroupOf(at))) {
    slot.set_flame_score(FlameScoreOf(item.prototype(), state.flame(), job));
  }
  slot.set_main_percent(StatPercentOf(state.main_potential(), at,
                                      item.prototype().required_level(), job));
  slot.set_bonus_percent(StatPercentOf(state.bonus_potential(), at,
                                       item.prototype().required_level(), job));
}

// Both potentials and the stars on every piece boss fights wear, then on every
// farm piece they don't that takes a cube or a star, and the account beside
// them, as they stand now.
CheckpointPotentials PotentialsNow(const GameState& state, int level,
                                   double seconds) {
  CheckpointPotentials now;
  now.set_level(level);
  now.set_seconds(seconds);
  for (StatPreset gear : {kBossGear, kFarmGear}) {
    const bool farm = gear == kFarmGear;
    for (const std::pair<const EquipSlot, const EquipInstance*>& entry :
         state.character.equipped(gear)) {
      const bool plain =
          !entry.second->CanCube() && entry.second->max_stars() == 0;
      if (farm && (plain || state.character.WornAt(kBossGear, entry.first) ==
                                entry.second)) {
        continue;
      }
      AddSlotPotential(state, entry.first, *entry.second, farm, now);
    }
  }
  const CharacterInstance& character = state.character;
  for (const std::pair<const std::string, Skill>& entry : state.skills) {
    if (entry.second.v_node() != V_NODE_KIND_UNSPECIFIED &&
        character.skill_level(entry.second) > 0) {
      (*now.mutable_v_nodes())[entry.first] =
          character.skill_level(entry.second);
    }
    if (entry.second.hexa_node() != HEXA_NODE_KIND_UNSPECIFIED &&
        character.skill_level(entry.second) > 0) {
      (*now.mutable_hexa_nodes())[entry.first] =
          character.skill_level(entry.second);
    }
  }
  *now.mutable_hexa_stats() = character.hexa_stats();
  for (const std::pair<const Job, int>& line :
       character.link_tally().best_by_line()) {
    (*now.mutable_link_lines())[line.first] = line.second;
  }
  now.set_noblesse_sp(character.noblesse_sp_earned());
  *now.mutable_familiars() = state.character.familiars();
  now.mutable_familiars()->clear_exp();
  for (const std::string& name :
       PresetOf(character.proto().summoned_familiars(),
                AutoswapSlotFor(Activity::kBossing))
           .names()) {
    now.add_bossing_familiars(name);
  }
  for (const std::pair<const std::string, Scroll>& entry : state.scrolls) {
    const std::string& item = entry.second.paid_with();
    if (!item.empty()) {
      (*now.mutable_scroll_items_held())[item] = character.CountItem(item);
    }
  }
  now.set_ability_farming(
      character.ability(AutoswapSlotFor(Activity::kFarming)).rank());
  now.set_ability_bossing(
      character.ability(AutoswapSlotFor(Activity::kBossing)).rank());
  return now;
}

// Records the potentials at every --potential_levels level this one reaches.
// Called after the level's shopping, like NoteMilestones.
void NotePotentials(const GameState& state, int level, double seconds,
                    Climb& climb) {
  for (int wanted : PotentialLevels()) {
    if (level < wanted) {
      break;
    }
    bool taken = false;
    for (const CheckpointPotentials& held : climb.potentials_at) {
      taken = taken || (!held.end() && held.level() == wanted);
    }
    if (!taken) {
      climb.potentials_at.push_back(PotentialsNow(state, wanted, seconds));
    }
  }
}

// The most of its clock a fight's fastest clear, scaled to today's power, may
// take for the clear to be claimed without playing it; see FightOnce. The
// margin is what lets a small dip in power still claim it.
constexpr double kSettledShare = 0.9;

// Fights one boss once and returns the playtime it took. A failed run pays
// nothing but still costs the time the player spent.
double FightOnce(GameState& state, const std::pair<std::string, int>& fight,
                 int level, int64_t power, double now, Climb& climb,
                 const EconConfig& econ, bool force_claim_repeat,
                 double repeat_seconds, BossOutcome* result,
                 bool rented_other = false) {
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
  TopUpUnlimitedMeso(state.character, econ, climb.econ);
  EnterFightWithBuffs(state, &climb.ledger.buffs);
  int64_t before_fight = state.character.meso();
  // A fight whose fastest clear, scaled by how the character's power has moved
  // since, comes in well under its clock is claimed rather than played: the
  // daily farm of a boss long outgrown was most of the days at the cap.
  const double expected = log.best_power > 0 && power > 0
                              ? log.best_seconds * log.best_power / power
                              : 0.0;
  const bool settled =
      !rented_other &&
      (force_claim_repeat ||
       (log.clears > 0 && expected > 0.0 &&
        expected <= kSettledShare * difficulty.time_limit_seconds()));
  const double claim_sec = force_claim_repeat ? repeat_seconds : expected;
  BossOutcome outcome =
      settled ? ClaimBoss(state, fight.first, fight.second, claim_sec)
              : FightBoss(state, fight.first, fight.second);
  const int64_t gained =
      std::max<int64_t>(0, state.character.meso() - before_fight);
  climb.ledger.boss_clears +=
      gained + ApplyMesoBonus(state.character, econ, climb.econ, gained);
  climb.econ.boss_time_seconds += outcome.seconds;
  *result = outcome;
  log.best_done = std::max(log.best_done, 1.0 - outcome.left_at_clock);
  if (!outcome.won) {
    return outcome.seconds;
  }
  ++log.clears;
  ++climb.econ.boss_clears_total;
  const int64_t extra_energy =
      ExtraScaled(outcome.reward.sol_erda_energy, econ.hexa_mult);
  if (extra_energy > 0) {
    state.character.AddSolErdaEnergy(extra_energy);
    climb.econ.hexa_energy_bonus += extra_energy;
  }
  for (const BossRewardItem& item : outcome.reward.items) {
    climb.econ.boss_items_dropped += item.count;
    for (const char* key :
         {"kalos_residual_determination", "echo_of_ancient_resolve",
          "ferocious_beast_entanglement_ring", "enduring_vengeance"}) {
      auto it = state.items.find(key);
      if (it != state.items.end() && it->second.name() == item.name) {
        climb.econ.grandis_dropped[key] += item.count;
      }
    }
  }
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
  if (Policy().boss_tracking) {
    state.character.RecordBossClear(
        fight.first, difficulty.name(),
        kSimEpoch + static_cast<int64_t>(now + outcome.seconds));
  }
  return outcome.seconds;
}

// How often the player opens the game: a few sessions a day, thinning out as
// the climb slows. This only decides when the player is there to sell, spend,
// change map, advance and fight a boss.
constexpr double kLookGap = 30.0 * 60.0;  // between looks inside one session

// Looks per day by level, interpolated between anchors. A new character is
// watched closely; one past 200 is opened once a day, for the dailies and the
// bosses, as a GMS player at that stage does.
struct LookAnchor {
  int level;
  double per_day;
};
constexpr LookAnchor kAttention[] = {{1, 48.0},  {30, 24.0}, {60, 12.0},
                                     {100, 5.0}, {150, 2.0}, {200, 1.0}};
constexpr int kNumAttention = sizeof(kAttention) / sizeof(kAttention[0]);

double LooksPerDay(int level) {
  double scale = absl::GetFlag(FLAGS_attention);
  if (kAttention[0].level >= level) {
    return kAttention[0].per_day * scale;
  }
  for (int i = 1; i < kNumAttention; ++i) {
    if (level > kAttention[i].level) {
      continue;
    }
    const LookAnchor& lo = kAttention[i - 1];
    const LookAnchor& hi = kAttention[i];
    double t = static_cast<double>(level - lo.level) / (hi.level - lo.level);
    return (lo.per_day + t * (hi.per_day - lo.per_day)) * scale;
  }
  return kAttention[kNumAttention - 1].per_day * scale;
}

// When the player next opens the game. One look starts the day and the rest
// come together in an evening, half an hour apart: twelve looks a day is one at
// breakfast and eleven after work. `left` is how many evening looks remain.
double NextLook(double now, int level, int* left, std::mt19937& rng) {
  if (*left > 0) {
    --*left;
    return now + kLookGap;
  }
  double looks = std::max(1.0, LooksPerDay(level));
  *left = static_cast<int>(looks) - 1;
  double burst = *left * kLookGap;
  double gap = std::max(kLookGap, kDaySeconds / looks * (looks - *left));
  if (burst + gap > kDaySeconds) {
    gap = std::max(kLookGap, kDaySeconds - burst);
  }
  // Jittered so two runs of a branch don't open the game at the same moments
  // for the whole climb.
  std::uniform_real_distribution<double> jitter(0.75, 1.25);
  return now + gap * jitter(rng);
}

// The player's state for one fight: whether today's clear is done, and what
// they're waiting on before the next attempt.
struct FightState {
  // Whether the last attempt lost. A fight never tried, or won last time, is
  // always worth a try once its lockout clears.
  bool lost = false;
  bool cleared_today = false;
  int clears_today = 0;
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
// Whether a fight `climb` has cleared drops the item named `name`.
bool FightsClearedDrop(const Climb& climb, const GameState& state,
                       const std::string& name) {
  for (const std::pair<const std::string, BossLog>& entry : climb.bosses) {
    const BossLog& log = entry.second;
    std::map<std::string, Boss>::const_iterator boss =
        state.bosses.find(log.boss);
    if (log.clears == 0 || boss == state.bosses.end() ||
        log.difficulty >= boss->second.difficulties_size()) {
      continue;
    }
    for (const MobDrop& drop :
         boss->second.difficulties(log.difficulty).drops()) {
      std::map<std::string, ItemPrototype>::const_iterator item =
          state.items.find(drop.item());
      if (item != state.items.end() && item->second.name() == name) {
        return true;
      }
    }
  }
  return false;
}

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
  double step = 0.5;
  ProbeWindow window;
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
  std::map<std::string, FightState> fights;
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
  EconConfig econ;
  int64_t prev_day_earned = 0;
  int64_t prev_day_spent = 0;
  // Meso reserved for purchasing an active permanent-worthy rented buff.
  int64_t meso_reserve = 0;
  // Non-null only for main runs when --baseline_dump is set.
  const Catalogs* baseline_catalogs = nullptr;
  std::vector<int> baseline_snap_days;
  std::set<int> baseline_gap_days;
  std::size_t baseline_next_snap = 0;
  // Last sim day index on which --fid_daily_exp was paid (independent of bag
  // room so equip-tab overflow does not drop daily-quest EXP).
  int fid_last_exp_day = -1;
  int fid_last_eternal_day = -1;
  int fid_last_trace_day = -1;
  PowerConfig power;
  std::string branch_name;
  bool capture_decompose = false;
  bool decomposed_120 = false;
  int64_t peak_cp = 0;
  int64_t peak_farm_cp = 0;
  int peak_cp_day = 0;
  int bag_full_day = 0;
  Character peak_character;
  Legion peak_legion;
  std::vector<LegionMember> peak_legion_roster;
  LinkTally peak_link_tally;
  int peak_noblesse_sp = 0;
  int peak_account_level = 0;
  AltLevels peak_alts;
  std::vector<LegionMember> peak_mules;
  std::map<int, int> legion_at_day;
  std::map<int, double> always_boss_at_day;
  std::map<int, int> boss_att_at_day;
  std::map<int, int> nob_at_day;
};

PowerConfig PowerConfigFromFlags() {
  const PowerTier tier = ParsePowerTier(absl::GetFlag(FLAGS_power_tier));
  PowerConfig cfg =
      absl::GetFlag(FLAGS_power_all) ? AllMissingPower(tier) : PowerConfig{};
  cfg.tier = tier;
  cfg.schedule = ParsePowerSchedule(absl::GetFlag(FLAGS_power_schedule));
  cfg.start_day = absl::GetFlag(FLAGS_power_start_day);
  cfg.conservative = absl::GetFlag(FLAGS_power_conservative);
  cfg.legion |= absl::GetFlag(FLAGS_power_legion);
  cfg.links |= absl::GetFlag(FLAGS_power_links);
  cfg.consumables |= absl::GetFlag(FLAGS_power_consumables);
  cfg.artifact |= absl::GetFlag(FLAGS_power_artifact);
  cfg.champion |= absl::GetFlag(FLAGS_power_champion);
  cfg.noblesse |= absl::GetFlag(FLAGS_power_noblesse);
  cfg.event_buff |= absl::GetFlag(FLAGS_power_event);
  cfg.misc |= absl::GetFlag(FLAGS_power_misc);
  cfg.v273_hexa |= absl::GetFlag(FLAGS_power_v273_hexa);
  cfg.heroic_fd |= absl::GetFlag(FLAGS_power_heroic_fd);
  return cfg;
}

void SyncPower(Session& run, double day) {
  if (!run.power.any()) {
    return;
  }
  if (ApplyPowerConfig(run.state, run.alts, run.power, day,
                       &run.legion_mules)) {
    for (std::pair<const std::string, FightState>& entry : run.fights) {
      entry.second.lost = false;
    }
  }
}

// Converts the --buffs flag to a BuffMode.
BuffMode BuffModeFromFlag() {
  std::string mode = absl::GetFlag(FLAGS_buffs);
  if (mode == "off") {
    return BuffMode::kOff;
  }
  if (mode == "rent") {
    return BuffMode::kRent;
  }
  if (mode == "buy") {
    return BuffMode::kBuy;
  }
  if (mode != "auto") {
    LOG(FATAL) << "--buffs must be auto, off, rent or buy";
  }
  return BuffMode::kAuto;
}

// What the player knows about buffs right now: how much of the run is left, and
// how often they've been entering fights.
BuffPolicy BuffPolicyFor(const Session& run) {
  BuffPolicy policy;
  policy.mode = BuffModeFromFlag();
  policy.seconds_left = std::max(0.0, run.horizon - run.seconds);
  if (run.seconds > 0.0) {
    policy.boss_entries_per_second =
        run.climb.ledger.buffs.entries / run.seconds;
  }
  return policy;
}

// Makes the buff decisions for the current encounter from the yield already
// measured. Each totem needs a fight on its own spawn interval, since only a
// fight shows whether the character was waiting on respawns.
void PlanBuffsFor(Session& run, const CombatParams& params,
                  const Yield& yield) {
  if (run.econ.unlimited_meso && BuffModeFromFlag() != BuffMode::kOff) {
    TopUpUnlimitedMeso(run.state.character, run.econ, run.climb.econ);
    CharacterInstance& character = run.state.character;
    const int level = character.proto().level();
    ConsumableType best_totem = CONSUMABLE_TYPE_UNSPECIFIED;
    double best_respawn = 0.0;
    for (const ConsumableInfo& info : AllConsumables()) {
      if (level >= info.unlock_level && info.respawn_seconds > 0.0 &&
          (best_totem == CONSUMABLE_TYPE_UNSPECIFIED ||
           info.respawn_seconds < best_respawn)) {
        best_totem = info.type;
        best_respawn = info.respawn_seconds;
      }
    }
    bool bought_any = false;
    for (const ConsumableInfo& info : AllConsumables()) {
      if (level < info.unlock_level) {
        continue;
      }
      if (info.respawn_seconds > 0.0 && info.type != best_totem) {
        continue;
      }
      if (!character.ConsumableActive(info.type)) {
        character.ToggleConsumable(info.type);
      }
      if (!character.ConsumableOwned(info.type) &&
          character.BuyConsumable(info.type)) {
        run.climb.ledger.buffs.bought += info.permanent_price;
        bought_any = true;
      }
    }
    if (bought_any) {
      for (std::pair<const std::string, FightState>& entry : run.fights) {
        entry.second.lost = false;
      }
    }
    SyncPower(run, run.seconds / kDaySeconds);
    run.meso_reserve = 0;
    run.shopper.SetMesoReserve(0);
    return;
  }
  BuffYield rates;
  rates.crowd = CrowdFor(run.state,
                         DropBasisFor(run.state, run.shopper.power_per_meso(),
                                      run.shopper.yardstick()),
                         params, yield.kills_per_second);
  // The yield already covers whichever interval the character is on (bare,
  // or the totem in effect), so only the others are played.
  const CharacterInstance& character = run.state.character;
  int level = character.proto().level();
  ConsumableType current = CONSUMABLE_TYPE_UNSPECIFIED;
  std::vector<const ConsumableInfo*> totems;
  for (const ConsumableInfo& info : AllConsumables()) {
    if (info.respawn_seconds > 0.0 && level >= info.unlock_level) {
      totems.push_back(&info);
      if (character.ConsumableInEffect(info.type)) {
        current = info.type;
      }
    }
  }
  // Index 0 is the bare map, then one per totem. Sized up front so the spans
  // into these stay valid; a fight the character died in is left out.
  std::vector<Yield> counters(totems.size() + 1);
  std::vector<const Yield*> played(totems.size() + 1, nullptr);
  for (size_t i = 0; !totems.empty() && i < played.size(); ++i) {
    ConsumableType option =
        i == 0 ? CONSUMABLE_TYPE_UNSPECIFIED : totems[i - 1]->type;
    if (option == current) {
      played[i] = &yield;
      continue;
    }
    CombatParams other = params;
    other.respawn_seconds =
        (i == 0 ? kRespawnIntervalSeconds : totems[i - 1]->respawn_seconds) *
        GameSpeedFactor(level);
    counters[i] = MeasureYield(run.state, other, run.window, run.step);
    if (!counters[i].died) {
      played[i] = &counters[i];
    }
  }
  if (!totems.empty() && played[0] != nullptr) {
    rates.kills_without_totem =
        absl::MakeConstSpan(played[0]->kills_per_second);
    for (size_t i = 1; i < played.size(); ++i) {
      if (played[i] != nullptr) {
        rates.totems.push_back(
            {totems[i - 1]->type,
             absl::MakeConstSpan(played[i]->kills_per_second)});
      }
    }
  }
  const BuffPolicy buff_policy = BuffPolicyFor(run);
  if (run.econ.meso_mult != 1.0) {
    for (double& k : rates.crowd.kills_per_second) {
      k *= run.econ.meso_mult;
    }
    for (Yield& c : counters) {
      for (double& k : c.kills_per_second) {
        k *= run.econ.meso_mult;
      }
    }
    std::vector<double> scaled_yield = yield.kills_per_second;
    for (double& k : scaled_yield) {
      k *= run.econ.meso_mult;
    }
    if (rates.kills_without_totem.data() == yield.kills_per_second.data()) {
      rates.kills_without_totem = absl::MakeConstSpan(scaled_yield);
    }
    for (BuffYield::TotemKills& t : rates.totems) {
      if (t.kills.data() == yield.kills_per_second.data()) {
        t.kills = absl::MakeConstSpan(scaled_yield);
      }
    }
    PlanBuffs(run.state, buff_policy, rates, &run.climb.ledger.buffs);
  } else {
    PlanBuffs(run.state, buff_policy, rates, &run.climb.ledger.buffs);
  }
  SyncPower(run, run.seconds / kDaySeconds);
  run.meso_reserve =
      (Policy().fix_frenzy_purchase && run.stop_level == kMaxLevel)
          ? BuffMesoReserve(run.state, buff_policy)
          : 0;
  run.shopper.SetMesoReserve(run.meso_reserve);
}

// What one more 100% of the Drop preset's rate adds to the boss loot over the
// next `seconds`: each boss once a day, at the difficulty cleared that pays
// most. Gear is judged by tier (see DropBasis::by_tier).
double LootPerDrop(Session& run, double seconds) {
  bool cleared = false;
  for (const std::pair<const std::string, BossLog>& entry : run.climb.bosses) {
    cleared = cleared || entry.second.clears > 0;
  }
  if (!cleared) {
    return 0.0;
  }
  const DropBasis basis =
      DropBasisFor(run.state, run.shopper.power_per_meso(),
                   run.shopper.yardstick(), /*by_tier=*/true);
  const double drop_pct = DerivedStatsFor(run.state.character, run.state.skills,
                                          {}, {}, Activity::kBossing, kDropGear)
                              .item_drop_pct;
  std::map<std::string, double> best;
  for (const std::pair<const std::string, BossLog>& entry : run.climb.bosses) {
    const BossLog& log = entry.second;
    if (log.clears == 0) {
      continue;
    }
    // The Liberation drops nothing, and is no catalog boss.
    if (log.boss == kLiberationKey) {
      continue;
    }
    double& slot = best[log.boss];
    slot = std::max(
        slot, ClearLootPerDropRate(
                  run.state, basis,
                  run.state.bosses.at(log.boss).difficulties(log.difficulty),
                  drop_pct, seconds / kDaySeconds));
  }
  double total = 0.0;
  for (const std::pair<const std::string, double>& entry : best) {
    total += entry.second;
  }
  return total;
}

// Gives the shopper what it needs to value %meso and %drop potential lines. The
// Crowd holds its own copies, since the fight it came from doesn't survive
// between looks.
void SetShopperIncome(Session& run, const CombatParams& params,
                      const Yield& yield) {
  const DropBasis basis = DropBasisFor(run.state, run.shopper.power_per_meso(),
                                       run.shopper.yardstick());
  Crowd crowd = CrowdFor(run.state, basis, params, yield.kills_per_second);
  double mult =
      DerivedStatsFor(run.state.character, run.state.skills).meso_final_mult;
  CubeIncome income;
  income.seconds_left = std::max(0.0, run.horizon - run.seconds);
  const double meso_scale = MesoIncomeScale();
  income.rate = [crowd, mult, meso_scale](double meso_bonus, double drop_pct) {
    return MesoPerSecond(crowd, meso_bonus, mult, drop_pct) * meso_scale;
  };
  income.loot_per_drop = LootPerDrop(run, income.seconds_left);
  run.shopper.SetIncome(income);
}

// What the familiar plan prices with: the shelf's last rate, and the boss
// loot +100% drop rate brings over the rest of the run.
FamiliarPrices FamiliarPricesFor(Session& run) {
  FamiliarPrices prices;
  prices.power_per_meso = run.shopper.power_per_meso();
  prices.drop_line_power =
      LootPerDrop(run, std::max(0.0, run.horizon - run.seconds)) *
      prices.power_per_meso;
  prices.meso_reserve = run.meso_reserve;
  return prices;
}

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

// Upgrade progress on worn gear: pieces that take upgrades, pieces with every
// slot used, and total stars. The shopper has no target, so where it stopped is
// the answer.
struct GearReached {
  int pieces = 0;
  int scrolled = 0;
  int stars = 0;
};

// A line as the table shows it: "12% ATT", "40% boss". Uses the enum's own name
// with prefix and suffix trimmed, since //analysis shouldn't depend on the
// frontend's naming just to print eight rows.
std::string LineText(const PotentialLine& line, int item_level) {
  return absl::StrCat(PotentialLineValue(line.type(), line.rank(), item_level),
                      " ",
                      WithoutPrefix(PotentialLineType_Name(line.type()),
                                    "POTENTIAL_LINE_TYPE_"));
}

// Final potential on every worn piece that takes one.
std::vector<PotentialRow> PotentialsWorn(const GameState& state) {
  std::vector<PotentialRow> rows;
  for (const std::pair<const EquipSlot, const EquipInstance*>& entry :
       state.character.equipped()) {
    if (!entry.second->CanCube()) {
      continue;
    }
    const EquipInstance& item = *entry.second;
    int level = item.prototype().required_level();
    PotentialRow row;
    row.slot = WithoutPrefix(EquipSlot_Name(entry.first), "EQUIP_SLOT_");
    row.item = item.prototype().name();
    row.rank = item.potential().rank();
    row.replaceable = Replaceable(state, entry.first);
    for (const PotentialLine& line : item.potential().lines()) {
      row.lines.push_back(LineText(line, level));
    }
    rows.push_back(row);
  }
  return rows;
}

GearReached ReachedOnGear(const GameState& state) {
  GearReached reached;
  for (const std::pair<const EquipSlot, const EquipInstance*>& entry :
       state.character.equipped()) {
    const EquipInstance& item = *entry.second;
    bool takes_star =
        Supports(item.prototype(), UPGRADE_STAR_FORCE) && item.max_stars() > 0;
    bool takes_scroll = TakesUpgradeSlots(item.prototype());
    if (!takes_scroll && !takes_star) {
      continue;  // an off-hand or pocket item, which takes neither
    }
    ++reached.pieces;
    reached.stars += item.stars();
    if (item.equip_state().remaining_upgrade_slots() == 0) {
      ++reached.scrolled;
    }
  }
  return reached;
}

// Spends the Hyper Stat points from leveling on both presets. Unlike Inner
// Ability, points come per level and cost nothing to move, so there's no pool
// to split.
void SpendHyperPoints(Session& run) {
  if (run.state.character.proto().level() < kHyperStatUnlockLevel) {
    return;
  }
  int64_t power = PowerNow(run.state);
  std::pair<std::string, int> aim;
  AimedFight(run.state, &aim);
  const double remeasure =
      Policy().endgame_tuning ? 1.05 : kRemeasureGrowth;
  if (!run.hyper_measured || aim != run.hyper_aim ||
      power >= run.hyper_power * remeasure) {
    // One basis for the whole table: a Hyper Stat point changes the character's
    // damage, not what a kill drops.
    DropBasis basis = DropBasisFor(run.state, run.shopper.power_per_meso(),
                                   run.shopper.yardstick());
    run.hyper_farming = MeasureHyperWorth(
        run.state, StatPreset::kFirst, [&basis](GameState& state) {
          return CrowdRateOver(state, basis, kBookSeconds);
        });
    run.hyper_bossing = MeasureHyperWorth(
        run.state, StatPreset::kSecond, [&basis](GameState& state) {
          return BossRateOver(state, basis, kBookSeconds);
        });
    run.hyper_measured = true;
    run.hyper_power = power;
    run.hyper_aim = aim;
  }
  // Redone every look, not only when the table is re-measured: the pool grows a
  // level at a time, and a new point can make it worth moving an old one.
  SpendHyperStats(run.state, StatPreset::kFirst, run.hyper_farming);
  SpendHyperStats(run.state, StatPreset::kSecond, run.hyper_bossing);
}

// Spends the Legion's points on both presets, before the Hyper Stats whose
// best allocation reads its crit and Ignore Defense. Redone every look from
// the tables, like the Hyper Stats.
void SpendLegionPlan(Session& run) {
  if (!run.state.character.legion_unlocked()) {
    return;
  }
  const LegionSummary summary = run.state.character.legion_summary();
  int64_t power = PowerNow(run.state);
  std::pair<std::string, int> aim;
  AimedFight(run.state, &aim);
  const double remeasure =
      Policy().endgame_tuning ? 1.05 : kRemeasureGrowth;
  if (!run.legion_measured || aim != run.legion_aim ||
      power >= run.legion_power * remeasure ||
      summary.points != run.legion_points || summary.rank != run.legion_rank) {
    DropBasis basis = DropBasisFor(run.state, run.shopper.power_per_meso(),
                                   run.shopper.yardstick());
    run.legion_farming = MeasureLegionWorth(
        run.state, StatPreset::kFirst, [&basis](GameState& state) {
          return CrowdRateOver(state, basis, kBookSeconds);
        });
    run.legion_bossing = MeasureLegionWorth(
        run.state, StatPreset::kSecond, [&basis](GameState& state) {
          return BossRateOver(state, basis, kBookSeconds);
        });
    run.legion_measured = true;
    run.legion_power = power;
    run.legion_aim = aim;
    run.legion_points = summary.points;
    run.legion_rank = summary.rank;
  }
  SpendLegionByWorth(run.state.character, StatPreset::kFirst,
                     run.legion_farming);
  SpendLegionByWorth(run.state.character, StatPreset::kSecond,
                     run.legion_bossing);
}

// Spends Noblesse SP a new solo clear paid, a level at a time where it raises
// the aimed fight's rate most. What is already bought stays: re-planning from
// nothing would cost a measured fight per skill per point at every clear.
void SpendNoblessePoints(Session& run) {
  SyncPower(run, run.seconds / kDaySeconds);
  if (run.state.character.noblesse_sp() <= 0) {
    return;
  }
  DropBasis basis = DropBasisFor(run.state, run.shopper.power_per_meso(),
                                 run.shopper.yardstick());
  SpendNoblesseSp(run.state.character, run.state.skills,
                  [&run, &basis](CharacterInstance&) {
                    return BossRateOver(run.state, basis, kBookSeconds);
                  });
}

// Spends collected honor on the bossing Inner Ability preset, and once that has
// settled, on the farming one: there's one pool, and splitting it early would
// finish neither. Farming was once never rolled, and kept the Rare preset a
// character starts with to the cap.
//
// New gear doesn't force a re-measure here: a fresh table can name a different
// target line and restart a chase that a dry pool leaves half done. Forcing it
// cost a Cygnus clear and gained nothing.
void SpendHonor(Session& run) {
  if (!run.state.character.inner_ability_unlocked()) {
    return;
  }
  int64_t power = PowerNow(run.state);
  std::pair<std::string, int> aim;
  AimedFight(run.state, &aim);
  const double remeasure =
      Policy().endgame_tuning ? 1.05 : kRemeasureGrowth;
  if (!run.ability_measured || aim != run.ability_aim ||
      power >= run.ability_power * remeasure) {
    DropBasis basis = DropBasisFor(run.state, run.shopper.power_per_meso(),
                                   run.shopper.yardstick());
    // Measured over a buff cycle rather than the ten seconds the book uses.
    // Buff Duration is one of the lines being valued, and it's invisible in any
    // window where no buff expires. See WindowFor.
    run.farming_worth = MeasureAbilityWorth(
        run.state, StatPreset::kFirst, [&basis](GameState& state) {
          return CrowdRateOver(state, basis, kBookSeconds);
        });
    run.bossing_worth = MeasureAbilityWorth(
        run.state, StatPreset::kSecond, [&basis](GameState& state) {
          return BossRateOver(state, basis, kBookSeconds);
        });
    run.ability_measured = true;
    run.ability_power = power;
    run.ability_aim = aim;
    run.climb.farming_worth = run.farming_worth;
    run.climb.bossing_worth = run.bossing_worth;
  }
  if (Policy().hexa_ia_legion) {
    // Roll Bossing Line 1 (Legendary) first, then immediately roll Farming
    // Line 1 (+20% Meso Obtained) before chasing expensive Unique sublines
    // on Bossing — otherwise Bossing Lines 2-3 starve Farming +20% Meso for
    // 80-150 days.
    const bool boss_basic =
        AbilityBasicSettled(run.state.character.ability(StatPreset::kSecond),
                            AbilityRankWanted(), run.bossing_worth);
    const bool farm_basic =
        AbilityBasicSettled(run.state.character.ability(StatPreset::kFirst),
                            AbilityRankWanted(), run.farming_worth);
    if (!boss_basic) {
      run.climb.ability_honor_spent +=
          SpendHonorOnAbility(run.state, AbilityRankWanted(),
                              StatPreset::kSecond, run.bossing_worth);
    } else if (!farm_basic) {
      run.climb.ability_honor_spent +=
          SpendHonorOnAbility(run.state, AbilityRankWanted(),
                              StatPreset::kFirst, run.farming_worth);
    } else {
      run.climb.ability_honor_spent +=
          SpendHonorOnAbility(run.state, AbilityRankWanted(),
                              StatPreset::kSecond, run.bossing_worth);
      if (AbilitySettled(run.state.character.ability(StatPreset::kSecond),
                         AbilityRankWanted(), run.bossing_worth)) {
        run.climb.ability_honor_spent +=
            SpendHonorOnAbility(run.state, AbilityRankWanted(),
                                StatPreset::kFirst, run.farming_worth);
      }
    }
    return;
  }
  run.climb.ability_honor_spent += SpendHonorOnAbility(
      run.state, AbilityRankWanted(), StatPreset::kSecond, run.bossing_worth);
  if (AbilitySettled(run.state.character.ability(StatPreset::kSecond),
                     AbilityRankWanted(), run.bossing_worth)) {
    run.climb.ability_honor_spent += SpendHonorOnAbility(
        run.state, AbilityRankWanted(), StatPreset::kFirst, run.farming_worth);
  }
}

// After a fight: restore any boomed piece whose spare/tokens just dropped,
// then wear any remaining upgrades. What it paid waits for the next look's
// shopping, as a player spends once a session rather than after every boss.
void AfterFighting(Session& run) {
  run.shopper.RecoverWaiting(run.state);
  WearBestFromBag(run.state.character, /*empty_only=*/Policy().smart_equip);
  run.purse.Note(run.state.character);
}

// Fraction of a fight that must be left for the loser to give up for the day. A
// near miss is close enough to retry soon; a rout waits for something to
// change.
constexpr double kNearMiss = 0.25;
// How long to wait before retrying a near miss, and how much stronger the
// character must be for any loss to be worth retrying without waiting.
constexpr double kRetrySeconds = 30.0 * 60.0;
constexpr double kRetryPowerGain = 1.05;

// Whether this fight is worth attempting now: always, unless the last attempt
// lost. After a loss, only once something has changed: a level, kRetryPowerGain
// more damage, or, after a near miss, kRetrySeconds to rule out bad luck.
bool WorthATry(const Session& run, const FightState& fight, bool levelled,
               int64_t power, double yard_power, int sacred_power,
               int arcane_force) {
  if (fight.cleared_today ||
      fight.clears_today >= run.econ.boss_clears_per_day) {
    return false;
  }
  if (!fight.lost) {
    return true;
  }
  const double retry_gain =
      Policy().endgame_tuning ? 1.02 : kRetryPowerGain;
  if (levelled || power >= fight.power_at_last_try * retry_gain) {
    return true;
  }
  if (Policy().boss_tracking &&
      ((fight.yard_power_at_last_try > 0.0 &&
        yard_power >= fight.yard_power_at_last_try * retry_gain) ||
       sacred_power > fight.sacred_at_last_try ||
       arcane_force > fight.arcane_at_last_try)) {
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
    FightState& f = run.fights[FightKey(boss.first, index)];
    ++f.clears_today;
    if (f.clears_today >= run.econ.boss_clears_per_day) {
      f.cleared_today = true;
    }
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

// Whether Other Consumables is unlocked, allowed by --buffs, unowned, and off,
// so a single fight may rent it on demand.
bool CanRentOtherConsumables(const GameState& state, int level,
                             const ConsumableInfo** info_out) {
  const ConsumableInfo* info =
      ConsumableInfoFor(CONSUMABLE_TYPE_OTHER_CONSUMABLES);
  if (info == nullptr || BuffModeFromFlag() == BuffMode::kOff ||
      level < info->unlock_level ||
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
  FightState& fight = run.fights[kLiberationKey];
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

// Attempts every open fight worth trying, wears what dropped, and returns
// whether any was fought. A loss costs only playtime: the daily limit is used
// by a clear, not an attempt.
bool TakeOnBosses(Session& run, int level, bool levelled) {
  if (!absl::GetFlag(FLAGS_dailies)) {
    return false;
  }
  if (run.seconds >= run.next_daily) {
    run.next_daily += kDaySeconds;
    for (std::pair<const std::string, FightState>& entry : run.fights) {
      entry.second.cleared_today = false;
      entry.second.clears_today = 0;
      entry.second.recalled_today = false;
    }
  }
  const int64_t power64 = PowerNow(run.state);
  run.climb.econ.power_now_max =
      std::max(run.climb.econ.power_now_max, static_cast<double>(power64));
  const int64_t power = power64;
  const double yard_power =
      Policy().boss_tracking ? run.shopper.Power(run.state) : 0.0;
  const int sacred_power =
      Policy().boss_tracking ? run.state.character.sacred_power() : 0;
  const int arcane_force =
      Policy().boss_tracking
          ? OwnedArcaneForce(run.state.character, run.state.skills,
                             Activity::kBossing)
          : 0;
  double spent = 0.0;
  const ConsumableInfo* other = nullptr;
  const bool can_rent_other = CanRentOtherConsumables(run.state, level, &other);
  std::optional<DropBasis> drop_basis;
  double drop_pct = 0.0;
  for (const std::pair<std::string, std::vector<int>>& boss :
       OpenLadders(run.state, level)) {
    int won_index = -1;
    double won_seconds = 0.0;
    bool won_rented = false;
    while (spent < kDaySeconds) {
      bool cleared_this_pass = false;
      for (int index : boss.second) {
        if (won_index >= 0 && index != won_index) {
          continue;
        }
        FightState& fight = run.fights[FightKey(boss.first, index)];
        if (!WorthATry(run, fight, levelled, power, yard_power, sacred_power,
                       arcane_force)) {
          continue;
        }
        fight.power_at_last_try = power;
        fight.yard_power_at_last_try = yard_power;
        fight.sacred_at_last_try = sacred_power;
        fight.arcane_at_last_try = arcane_force;
        BossOutcome outcome;
        const bool repeat = won_index == index && !won_rented;
        spent += FightOnce(run.state, {boss.first, index}, level, power,
                           run.seconds + spent, run.climb, run.econ, repeat,
                           won_seconds, &outcome);
        bool rented = false;
        if (!outcome.won && can_rent_other &&
            run.state.character.meso() >= other->price) {
          const double done = 1.0 - outcome.left_at_clock;
          const Boss& boss_proto = run.state.bosses.at(boss.first);
          const BossDifficulty& difficulty = boss_proto.difficulties(index);
          if (done > 0.0 &&
              done * OtherConsumablesMultiplier(
                         run.state, run.shopper.yardstick(), difficulty) >=
                  1.0) {
            if (!drop_basis.has_value()) {
              drop_basis = DropBasisFor(run.state, run.shopper.power_per_meso(),
                                        run.shopper.yardstick(),
                                        /*by_tier=*/true);
              drop_pct = DerivedStatsFor(run.state.character, run.state.skills,
                                         {}, {}, Activity::kBossing, kDropGear)
                             .item_drop_pct;
            }
            const double payout =
                BossPayout(run.state, *drop_basis, difficulty, drop_pct);
            double fallback = 0.0;
            for (int lower : boss.second) {
              if (lower >= index) {
                continue;
              }
              std::map<std::string, BossLog>::const_iterator lower_log =
                  run.climb.bosses.find(FightKey(boss.first, lower));
              if (lower_log != run.climb.bosses.end() &&
                  lower_log->second.clears > 0) {
                fallback = std::max(
                    fallback,
                    BossPayout(run.state, *drop_basis,
                               boss_proto.difficulties(lower), drop_pct));
              }
            }
            if (payout - fallback > static_cast<double>(other->price)) {
              run.state.character.ToggleConsumable(other->type);
              spent += FightOnce(run.state, {boss.first, index}, level, power,
                                 run.seconds + spent, run.climb, run.econ,
                                 /*force_claim_repeat=*/false, 0.0, &outcome,
                                 /*rented_other=*/true);
              run.state.character.ToggleConsumable(other->type);
              rented = true;
            }
          }
        }
        fight.lost = !outcome.won;
        if (outcome.won) {
          CloseForToday(run, boss);
          won_index = index;
          won_seconds = outcome.seconds;
          won_rented = rented;
          cleared_this_pass = true;
          break;
        }
        fight.retry_at = run.seconds + spent + kRetrySeconds;
        fight.near_miss = outcome.left <= kNearMiss;
        if (fight.near_miss && !fight.recalled_today) {
          fight.recalled_today = true;
          run.next_look = std::min(run.next_look, fight.retry_at);
        }
      }
      if (!cleared_this_pass || run.econ.boss_clears_per_day <= 1) {
        break;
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
  if (absl::GetFlag(FLAGS_fid_eternal_supply) && run.stop_level == kMaxLevel) {
    const int day = static_cast<int>(run.seconds / kDaySeconds);
    if (day > run.fid_last_eternal_day) {
      EternalProxyState proxy;
      proxy.level = run.state.character.proto().level();
      proxy.sacred_power = run.state.character.sacred_power(Activity::kBossing);
      for (const auto& [k, log] : run.climb.bosses) {
        if (log.clears <= 0 || log.best_seconds <= 0.0) {
          continue;
        }
        if (log.label == "Normal Kaling") {
          proxy.best_normal_kaling_sec = log.best_seconds;
        } else if (log.label == "Normal Bellona") {
          proxy.best_normal_bellona_sec = log.best_seconds;
        } else if (log.label == "Hard Kaling") {
          proxy.best_hard_kaling_sec = log.best_seconds;
        } else if (log.label == "Hard First Adversary") {
          proxy.best_hard_fa_sec = log.best_seconds;
        } else if (log.label == "Extreme Kalos the Guardian") {
          proxy.best_extreme_kalos_sec = log.best_seconds;
        } else if (log.label == "Hard Bellona") {
          proxy.best_hard_bellona_sec = log.best_seconds;
        } else if (log.label == "Extreme Kaling") {
          proxy.best_extreme_kaling_sec = log.best_seconds;
        }
      }
      while (run.fid_last_eternal_day < day) {
        ++run.fid_last_eternal_day;
        EternalGrant g = run.climb.fid_eternal.AdvanceDay(proxy);
        if (g.htbs > 0) {
          auto it = run.state.items.find("kalos_residual_determination");
          if (it != run.state.items.end()) {
            int took = run.state.character.AddItem(it->second, g.htbs);
            run.climb.fid_eternal_dropped_full += g.htbs - took;
          }
        }
        if (g.sgc > 0) {
          auto it = run.state.items.find("enduring_vengeance");
          if (it != run.state.items.end()) {
            int took = run.state.character.AddItem(it->second, g.sgc);
            run.climb.fid_eternal_dropped_full += g.sgc - took;
          }
        }
      }
    }
  }
  return true;
}

// Saving and loading a climb. Each of these copies a struct field by field, so
// a field added above without a line here is lost on resume.
template <typename Field, typename T>
void SaveArray(const T* from, int count, Field* to) {
  for (int i = 0; i < count; ++i) {
    to->Add(from[i]);
  }
}

template <typename Field, typename T>
void LoadArray(const Field& from, int count, T* to) {
  for (int i = 0; i < count && i < from.size(); ++i) {
    to[i] = from.Get(i);
  }
}

void SaveWorth(const AbilityWorth& worth, CheckpointWorth* to) {
  for (int type = 0; type < AbilityLineType_ARRAYSIZE; ++type) {
    for (int rank = 0; rank < AbilityRank_ARRAYSIZE; ++rank) {
      to->add_rate(worth.rate[type][rank]);
    }
  }
}

void LoadWorth(const CheckpointWorth& from, AbilityWorth* worth) {
  int i = 0;
  for (int type = 0; type < AbilityLineType_ARRAYSIZE; ++type) {
    for (int rank = 0; rank < AbilityRank_ARRAYSIZE; ++rank, ++i) {
      if (i < from.rate_size()) {
        worth->rate[type][rank] = from.rate(i);
      }
    }
  }
}

void SaveHyperWorth(const HyperWorth& worth, CheckpointWorth* to) {
  for (const auto& field : worth.rate) {
    for (double rate : field) {
      to->add_rate(rate);
    }
  }
}

void LoadHyperWorth(const CheckpointWorth& from, HyperWorth* worth) {
  int i = 0;
  for (auto& field : worth->rate) {
    for (double& rate : field) {
      if (i < from.rate_size()) {
        rate = from.rate(i);
      }
      ++i;
    }
  }
}

void SaveAim(const std::pair<std::string, int>& aim, CheckpointAim* to) {
  to->set_boss(aim.first);
  to->set_difficulty(aim.second);
}

std::pair<std::string, int> LoadAim(const CheckpointAim& from) {
  return {from.boss(), from.difficulty()};
}

void SaveBossLogs(const Climb& climb, CheckpointClimb* to) {
  for (const std::pair<const std::string, BossLog>& entry : climb.bosses) {
    CheckpointBossLog* log = to->add_bosses();
    log->set_fight(entry.first);
    log->set_label(entry.second.label);
    log->set_boss(entry.second.boss);
    log->set_difficulty(entry.second.difficulty);
    log->set_unlock_level(entry.second.unlock_level);
    log->set_attempts(entry.second.attempts);
    log->set_clears(entry.second.clears);
    log->set_first_attempt_level(entry.second.first_attempt_level);
    log->set_first_clear_level(entry.second.first_clear_level);
    log->set_first_clear_seconds(entry.second.first_clear_seconds);
    log->set_best_done(entry.second.best_done);
    log->set_best_seconds(entry.second.best_seconds);
    log->set_best_power(entry.second.best_power);
  }
}

void LoadBossLogs(const CheckpointClimb& from, Climb* climb) {
  for (const CheckpointBossLog& saved : from.bosses()) {
    BossLog& log = climb->bosses[saved.fight()];
    log.label = saved.label();
    log.boss = saved.boss();
    log.difficulty = saved.difficulty();
    log.unlock_level = saved.unlock_level();
    log.attempts = saved.attempts();
    log.clears = saved.clears();
    log.first_attempt_level = saved.first_attempt_level();
    log.first_clear_level = saved.first_clear_level();
    log.first_clear_seconds = saved.first_clear_seconds();
    log.best_done = saved.best_done();
    log.best_seconds = saved.best_seconds();
    log.best_power = saved.best_power();
  }
}

void SaveStint(const Stint& stint, CheckpointStint* to) {
  to->set_level(stint.level);
  to->set_seconds(stint.seconds);
  to->set_map(stint.map);
  to->set_weapon(stint.weapon);
}

Stint LoadStint(const CheckpointStint& from) {
  return {from.level(), from.seconds(), from.map(), from.weapon()};
}

void SaveMilestone(const Milestone& milestone, CheckpointMilestone* to) {
  to->set_seconds(milestone.seconds);
  to->set_meso(milestone.meso);
  to->set_spent(milestone.spent);
  to->set_stars(milestone.stars);
  to->set_slots(milestone.slots);
  to->set_frozen(milestone.frozen);
  to->set_boss_set(milestone.boss_set);
  to->set_honor(milestone.honor);
  to->set_level_honor(milestone.level_honor);
  to->set_boss_honor(milestone.boss_honor);
}

Milestone LoadMilestone(const CheckpointMilestone& from) {
  return {from.seconds(),     from.meso(),      from.spent(),    from.stars(),
          from.slots(),       from.frozen(),    from.boss_set(), from.honor(),
          from.level_honor(), from.boss_honor()};
}

void SaveToken(const TokenProgress& token, CheckpointToken* to) {
  to->set_level(token.level);
  to->set_kills(token.kills);
  to->set_log_miss(token.log_miss);
}

TokenProgress LoadToken(const CheckpointToken& from) {
  return {from.level(), from.kills(), from.log_miss()};
}

void SaveClimb(const Climb& climb, CheckpointClimb* to) {
  for (const Milestone& milestone : climb.milestones) {
    SaveMilestone(milestone, to->add_milestones());
  }
  to->set_ability_honor_spent(climb.ability_honor_spent);
  *to->mutable_ability_farming() = climb.ability_farming;
  *to->mutable_ability_bossing() = climb.ability_bossing;
  SaveWorth(climb.farming_worth, to->mutable_farming_worth());
  SaveWorth(climb.bossing_worth, to->mutable_bossing_worth());
  to->set_ten_star_level(climb.ten_star_level);
  to->set_frozen_set_level(climb.frozen_set_level);
  SaveBossLogs(climb, to);
  SaveArray(climb.frozen_level, kNumFrozenPieces, to->mutable_frozen_level());
  for (const TokenProgress& token : climb.tokens) {
    SaveToken(token, to->add_tokens());
  }
  for (const Stint& stint : climb.stints) {
    SaveStint(stint, to->add_stints());
  }
  for (const CheckpointPotentials& potentials : climb.potentials_at) {
    *to->add_potentials() = potentials;
  }
}

void LoadClimb(const CheckpointClimb& from, Climb* climb) {
  for (int i = 0; i < kNumMilestones && i < from.milestones_size(); ++i) {
    climb->milestones[i] = LoadMilestone(from.milestones(i));
  }
  climb->ability_honor_spent = from.ability_honor_spent();
  climb->ability_farming = from.ability_farming();
  climb->ability_bossing = from.ability_bossing();
  LoadWorth(from.farming_worth(), &climb->farming_worth);
  LoadWorth(from.bossing_worth(), &climb->bossing_worth);
  climb->ten_star_level = from.ten_star_level();
  climb->frozen_set_level = from.frozen_set_level();
  LoadBossLogs(from, climb);
  LoadArray(from.frozen_level(), kNumFrozenPieces, climb->frozen_level);
  for (int i = 0; i < kNumFrozenTokens && i < from.tokens_size(); ++i) {
    climb->tokens[i] = LoadToken(from.tokens(i));
  }
  for (const CheckpointStint& stint : from.stints()) {
    climb->stints.push_back(LoadStint(stint));
  }
  climb->potentials_at.assign(from.potentials().begin(),
                              from.potentials().end());
}

// The two random streams, serialized the way their own library does it.
std::string SaveRng(const std::mt19937& rng) {
  std::ostringstream text;
  text << rng;
  return text.str();
}

void LoadRng(const std::string& saved, std::mt19937* rng) {
  std::istringstream text(saved);
  text >> *rng;
}

// Gives the character the link tally `alts` make, and fills the presets with
// what it opens, and puts the alts in the Legion. An alt is named by its line,
// which is all its job effect reads.
void WearAlts(GameState& state, const AltLevels& alts,
              const std::vector<LegionMember>* mules = nullptr,
              const PowerConfig& power = PowerConfig{}, double day = 365.0) {
  const int level = state.character.account_max_level();
  const Job job = state.character.proto().job();
  state.character.set_link_tally(BuildLinkTally(alts, job, level, power, day));
  state.character.ReconcileLinkSkills(state.skills);
  state.character.set_legion_roster(
      BuildLegionRoster(alts, job, level, power, day, mules));
}

// Pays what the alts are owed out of a stretch of `seconds`, and returns what
// is left for the main to farm.
double PayAltDebt(Session& run, double seconds) {
  double owed = std::min(run.alt_debt, seconds);
  run.alt_debt -= owed;
  return seconds - owed;
}

SimCheckpoint SaveRun(const Session& run, const ClimbCursor& cursor) {
  SimCheckpoint saved;
  saved.set_stamp(run.saves->stamp);
  saved.set_branch(run.key);
  saved.set_seed(run.seed);
  saved.set_level(cursor.level);
  *saved.mutable_character() = run.state.character.ToProto();
  saved.set_current_map(run.state.current_map);
  saved.set_taken(run.taken);
  saved.set_earned(run.purse.earned);
  saved.set_spent(run.purse.spent);
  saved.set_held(run.purse.held);
  saved.set_scout_weapon(run.scout.settled);
  saved.set_scout_level(run.scout.settled_at);
  saved.set_seconds(run.seconds);
  saved.set_next_daily(run.next_daily);
  saved.set_next_look(run.next_look);
  saved.set_looks_left(run.looks_left);
  for (const std::pair<const std::string, FightState>& entry : run.fights) {
    CheckpointFight* fight = saved.add_fights();
    fight->set_fight(entry.first);
    fight->set_lost(entry.second.lost);
    fight->set_cleared_today(entry.second.cleared_today);
    fight->set_near_miss(entry.second.near_miss);
    fight->set_recalled_today(entry.second.recalled_today);
    fight->set_retry_at(entry.second.retry_at);
    fight->set_power_at_last_try(entry.second.power_at_last_try);
  }
  saved.set_ability_measured(run.ability_measured);
  saved.set_ability_power(run.ability_power);
  SaveAim(run.ability_aim, saved.mutable_ability_aim());
  saved.set_hyper_measured(run.hyper_measured);
  saved.set_hyper_power(run.hyper_power);
  SaveAim(run.hyper_aim, saved.mutable_hyper_aim());
  SaveHyperWorth(run.hyper_farming, saved.mutable_hyper_farming());
  SaveHyperWorth(run.hyper_bossing, saved.mutable_hyper_bossing());
  CheckpointLegion& legion = *saved.mutable_legion();
  legion.set_measured(run.legion_measured);
  legion.set_power(run.legion_power);
  SaveAim(run.legion_aim, legion.mutable_aim());
  legion.set_points(run.legion_points);
  legion.set_rank(run.legion_rank);
  for (double rate : run.legion_farming.per_point) {
    legion.add_farming(rate);
  }
  for (double rate : run.legion_bossing.per_point) {
    legion.add_bossing(rate);
  }
  *legion.mutable_allocation() = run.state.character.legion();
  saved.set_matrix_planned(run.matrix.planned);
  saved.set_matrix_power(run.matrix.power);
  saved.set_matrix_defence(run.matrix.defence);
  saved.mutable_matrix_relative()->insert(run.matrix.memo.relative.begin(),
                                          run.matrix.memo.relative.end());
  saved.set_world_rng(SaveRng(run.state.rng));
  saved.set_run_rng(SaveRng(run.rng));
  SaveClimb(run.climb, saved.mutable_climb());
  for (const AltBought& alt : run.climb.alts) {
    CheckpointAlt* to = saved.add_alts();
    to->set_line(alt.line);
    to->set_level(alt.level);
    to->set_at(alt.at);
    to->set_seconds(alt.seconds);
  }
  saved.set_alt_debt(run.alt_debt);
  saved.set_next_alt_look(run.next_alt_look);
  saved.set_level_began(cursor.level_began);
  SaveStint(cursor.stint, saved.mutable_stint());
  for (double carried : cursor.carry) {
    saved.add_carry(carried);
  }
  return saved;
}

void LoadRun(const SimCheckpoint& saved, Session& run, ClimbCursor* cursor) {
  run.state.character.RestoreFrom(saved.character(), run.state.equips,
                                  run.state.items);
  run.state.current_map = saved.current_map();
  run.taken = saved.taken();
  run.purse.earned = saved.earned();
  run.purse.spent = saved.spent();
  run.purse.held = saved.held();
  run.scout.settled = static_cast<EquipType>(saved.scout_weapon());
  run.scout.settled_at = saved.scout_level();
  run.seconds = saved.seconds();
  run.next_daily = saved.next_daily();
  run.next_look = saved.next_look();
  run.looks_left = saved.looks_left();
  for (const CheckpointFight& saved_fight : saved.fights()) {
    FightState& fight = run.fights[saved_fight.fight()];
    fight.lost = saved_fight.lost();
    fight.cleared_today = saved_fight.cleared_today();
    fight.near_miss = saved_fight.near_miss();
    fight.recalled_today = saved_fight.recalled_today();
    fight.retry_at = saved_fight.retry_at();
    fight.power_at_last_try = saved_fight.power_at_last_try();
  }
  run.ability_measured = saved.ability_measured();
  run.ability_power = saved.ability_power();
  run.ability_aim = LoadAim(saved.ability_aim());
  run.hyper_measured = saved.hyper_measured();
  run.hyper_power = saved.hyper_power();
  run.hyper_aim = LoadAim(saved.hyper_aim());
  LoadHyperWorth(saved.hyper_farming(), &run.hyper_farming);
  LoadHyperWorth(saved.hyper_bossing(), &run.hyper_bossing);
  const CheckpointLegion& legion = saved.legion();
  run.legion_measured = legion.measured();
  run.legion_power = legion.power();
  run.legion_aim = LoadAim(legion.aim());
  run.legion_points = legion.points();
  run.legion_rank = legion.rank();
  for (int i = 0; i < LegionStat_ARRAYSIZE; ++i) {
    run.legion_farming.per_point[i] =
        i < legion.farming_size() ? legion.farming(i) : 0.0;
    run.legion_bossing.per_point[i] =
        i < legion.bossing_size() ? legion.bossing(i) : 0.0;
  }
  run.state.character.set_legion(legion.allocation());
  run.matrix = {saved.matrix_planned(), saved.matrix_defence(),
                saved.matrix_power()};
  run.matrix.memo.relative.insert(saved.matrix_relative().begin(),
                                  saved.matrix_relative().end());
  LoadRng(saved.world_rng(), &run.state.rng);
  LoadRng(saved.run_rng(), &run.rng);
  LoadClimb(saved.climb(), &run.climb);
  run.farming_worth = run.climb.farming_worth;
  run.bossing_worth = run.climb.bossing_worth;
  for (const CheckpointAlt& alt : saved.alts()) {
    const Job line = static_cast<Job>(alt.line());
    run.climb.alts.push_back({line, alt.level(), alt.at(), alt.seconds()});
    run.alts[line] = std::max(run.alts[line], alt.level());
  }
  run.alt_debt = saved.alt_debt();
  run.next_alt_look = saved.next_alt_look();
  // The tally lives on the account, not the character the checkpoint holds.
  WearAlts(run.state, run.alts, nullptr, run.power, run.seconds / kDaySeconds);
  SyncPower(run, run.seconds / kDaySeconds);
  cursor->level = saved.level();
  cursor->level_began = saved.level_began();
  cursor->stint = LoadStint(saved.stint());
  cursor->carry.assign(saved.carry().begin(), saved.carry().end());
}

// Saves the climb the first time it reaches the checkpoint level.
void NoteCheckpoint(Session& run, const ClimbCursor& cursor) {
  if (run.saved || run.saves == nullptr || run.saves->level <= 0 ||
      cursor.level < run.saves->level) {
    return;
  }
  run.saved = true;
  WriteCheckpoint(run.saves->dir, run.key, SaveRun(run, cursor));
}

// Loads a saved climb, if this build wrote one for this branch and seed. A
// resumed run has nothing left to save.
bool ResumeClimb(Session& run, ClimbCursor* cursor) {
  SimCheckpoint saved;
  if (run.saves == nullptr || run.saves->level <= 0 ||
      !ReadCheckpoint(run.saves->dir, run.key, run.saves->stamp, &saved)) {
    return false;
  }
  LoadRun(saved, run, cursor);
  run.saved = true;
  return true;
}

// When the climb gives up, whether or not it reached the cap. Under
// --total_days the whole run has one budget, and the climb may use all of it.
double GiveUpAt() {
  double total = absl::GetFlag(FLAGS_total_days);
  if (total > 0.0) {
    return total * kDaySeconds;
  }
  return absl::GetFlag(FLAGS_give_up_hours) * 3600.0;
}

constexpr double kSacredRemeasureDays = 7.0;

// The daily symbol claim, taken at a look before bag cleanup, so its symbols go
// straight into the worn ones. Refused when the bag is full, and retried at the
// next look, as a player would.
void GrantMaxSymbols(Session& run) {
  CharacterInstance& character = run.state.character;
  const int level = character.proto().level();
  for (const auto& [key, proto] : run.state.equips) {
    if (!IsSymbol(proto)) {
      continue;
    }
    const bool ok = IsArcaneSymbol(proto)
                        ? (level >= kArcaneForceHyperLevel &&
                           ReachedSymbolArea(character, proto))
                        : (level >= kGrandisLevel &&
                           level >= proto.sacred_symbol().area_level());
    if (!ok) {
      continue;
    }
    const EquipSlot slot = proto.equip_slot();
    const EquipInstance* worn = character.WornAt(kFarmGear, slot);
    if (worn != nullptr && SymbolMaxed(proto, worn->equip_state())) {
      continue;
    }
    if (worn != nullptr && character.Unequip(slot, kFarmGear)) {
      character.TakeEquip(character.inventory().size() - 1);
    }
    if (character.inventory().full()) {
      continue;
    }
    const int copies = 1 + SymbolExpRoom(proto, 1);
    if (character.PickUp(std::make_unique<EquipInstance>(
            proto, PackedSymbol(proto, copies)))) {
      character.Equip(character.inventory().size() - 1, kFarmGear);
      run.climb.econ.symbol_copies_claimed += copies;
    }
  }
}

void ClaimDailySymbols(Session& run) {
  const int64_t now = kSimEpoch + static_cast<int64_t>(run.seconds);
  if (run.econ.max_symbols) {
    GrantMaxSymbols(run);
  } else {
    const CharacterInstance& character = run.state.character;
    const bool available = DailiesAvailable(character.DailiesClaimedAt(), now);
    if (character.proto().job_stage() >= kSixthJobStage && available) {
      if (run.econ.full_sacred_shares) {
        const int level = character.proto().level();
        for (const auto& [key, proto] : run.state.equips) {
          if (IsSacredSymbol(proto) &&
              level >= proto.sacred_symbol().area_level()) {
            run.sacred_shares[proto.name()] = 1.0;
          }
        }
      } else {
        const int level = character.proto().level();
        const int sacred_power = character.sacred_power();
        if (Exact() || level != run.sacred_level ||
            (Policy().sacred_force && sacred_power != run.sacred_power) ||
            run.seconds - run.sacred_seconds >=
                kSacredRemeasureDays * kDaySeconds) {
          run.sacred_shares = SacredShares(MeasureSacredAreas(run.state));
          run.sacred_level = level;
          run.sacred_power = sacred_power;
          run.sacred_seconds = run.seconds;
        }
      }
    }
    if (available) {
      if (run.econ.symbol_daily_mult <= 1) {
        const std::vector<DailyReward> claimable =
            ClaimableSymbols(character, run.state.equips, run.sacred_shares);
        if (ClaimDailies(run.state.character, run.state.equips, now,
                         run.sacred_shares)) {
          for (const DailyReward& reward : claimable) {
            run.climb.econ.symbol_copies_claimed += reward.copies;
          }
        } else if (!claimable.empty()) {
          ++run.climb.econ.daily_symbols_blocked_bag_full;
        }
      } else {
        const std::vector<DailyReward> claimable =
            ClaimableSymbols(character, run.state.equips, run.sacred_shares);
        if (claimable.empty() || run.state.character.inventory().room() <
                                     static_cast<int>(claimable.size())) {
          if (!claimable.empty()) {
            ++run.climb.econ.daily_symbols_blocked_bag_full;
          }
        } else {
          for (const DailyReward& reward : claimable) {
            const int cap = 1 + SymbolExpRoom(*reward.proto, 1);
            const int copies =
                std::min(cap, reward.copies * run.econ.symbol_daily_mult);
            run.state.character.PickUp(std::make_unique<EquipInstance>(
                *reward.proto, PackedSymbol(*reward.proto, copies)));
            run.climb.econ.symbol_copies_claimed += copies;
          }
          run.state.character.RecordDailiesClaim(now);
        }
      }
    }
  }
  if (absl::GetFlag(FLAGS_fid_daily_exp) && run.stop_level == kMaxLevel) {
    const int day = static_cast<int>(run.seconds / kDaySeconds);
    while (run.fid_last_exp_day < day) {
      ++run.fid_last_exp_day;
      const int64_t daily_exp =
          DailyQuestExpForLevel(run.state.character.proto().level());
      if (daily_exp > 0) {
        AwardExp(run.state, daily_exp);
        run.climb.fid_daily_exp_total += daily_exp;
        ++run.climb.fid_daily_exp_days;
      }
    }
  }
  if (absl::GetFlag(FLAGS_fid_trace_restore) && run.stop_level == kMaxLevel) {
    const int day = static_cast<int>(run.seconds / kDaySeconds);
    while (run.fid_last_trace_day < day) {
      ++run.fid_last_trace_day;
      run.climb.fid_trace.AddDailyStarSpecks(
          run.state.character.proto().level());
      std::map<std::string, double> best_weekly;
      double best_bm = 0.0;
      for (const auto& [k, log] : run.climb.bosses) {
        if (log.clears <= 0) {
          continue;
        }
        auto [w, m] = TraceRestorePool::BossMissionPointsFor(log.label);
        if (w > best_weekly[log.boss]) {
          best_weekly[log.boss] = w;
        }
        if (m > best_bm) {
          best_bm = m;
        }
      }
      double weekly_sum = 0.0;
      for (const auto& [b, w] : best_weekly) {
        weekly_sum += w;
      }
      run.climb.fid_trace.AddDailyBossMissionPoints(weekly_sum, best_bm);
    }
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
  if (Policy().fix_bag_overflow) {
    // Absorb dropped mob symbols first so they don't fill the bag and block
    // the daily symbol claim.
    CollectSymbols(run.state.character);
  }
  ClaimDailySymbols(run);
  const int64_t buff_unlocks_before = run.climb.ledger.buffs.bought;
  Retool(run.state, run.path, &run.taken, run.maps, run.window, run.step,
         run.purse, run.shopper, run.scout, run.planned, run.toggles,
         run.matrix, run.mapped, run.climb.ledger, &run.ring_memo,
         FamiliarPricesFor(run), run.econ, run.climb.econ);
  if (run.climb.ledger.buffs.bought > buff_unlocks_before) {
    NoteBuffsBought(run);
    for (std::pair<const std::string, FightState>& entry : run.fights) {
      entry.second.lost = false;
    }
  }
  if (Policy().fix_bag_overflow &&
      DailiesAvailable(run.state.character.DailiesClaimedAt(),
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

// Meso a second the character makes on the map as they stand, from a played
// fight.
double FarmRate(Session& run, const DropBasis& basis) {
  CombatParams params = ComputeCombatParams(run.state);
  Yield yield = MeasureYield(run.state, params, run.window, run.step);
  if (yield.died) {
    return 0.0;
  }
  return MesoPerSecondFor(run.state, CrowdFor(run.state, basis, params,
                                              yield.kills_per_second)) *
         MesoIncomeScale();
}

// What taking `step` is worth in meso, net of the farming it costs: the map's
// extra income over the rest of the run, plus the boss damage priced at what
// the shelf charges for as much. Measured by playing both fights with the alt
// in place, since two of the four link skills are buffs no closed form sees.
double EvaluateRosterWorth(Session& run, const DropBasis& basis,
                           const AltLevels& next_alts,
                           const std::vector<LegionMember>& next_mules,
                           double seconds_cost, int64_t meso_kept, double rate,
                           double boss, double power) {
  const Legion prev_legion = run.state.character.legion();
  const LegionSummary old_summary = run.state.character.legion_summary();
  WearAlts(run.state, next_alts, &next_mules, run.power,
           run.seconds / kDaySeconds);
  if (Policy().hexa_ia_legion && run.state.character.legion_unlocked()) {
    const LegionSummary new_summary = run.state.character.legion_summary();
    const bool new_outer =
        !run.legion_measured ||
        LegionStatCap(LEGION_STAT_CRIT_DAMAGE, new_summary.rank) >
            LegionStatCap(LEGION_STAT_CRIT_DAMAGE, old_summary.rank);
    if (new_outer) {
      const LegionWorth farm_w = MeasureLegionWorth(
          run.state, StatPreset::kFirst, [&basis](GameState& state) {
            return CrowdRateOver(state, basis, kBookSeconds);
          });
      const LegionWorth boss_w = MeasureLegionWorth(
          run.state, StatPreset::kSecond, [&basis](GameState& state) {
            return BossRateOver(state, basis, kBookSeconds);
          });
      SpendLegionByWorth(run.state.character, StatPreset::kFirst, farm_w);
      SpendLegionByWorth(run.state.character, StatPreset::kSecond, boss_w);
    } else {
      SpendLegionByWorth(run.state.character, StatPreset::kFirst,
                         run.legion_farming);
      SpendLegionByWorth(run.state.character, StatPreset::kSecond,
                         run.legion_bossing);
    }
  }
  double after[2] = {0.0, 0.0};
  ParallelFor(2, [&](int i) {
    after[i] = i == 0 ? FarmRate(run, basis)
                      : BossRateOver(run.state, basis, kBookSeconds);
  });
  const double rate_after = after[0];
  const double boss_after = after[1];
  WearAlts(run.state, run.alts, &run.legion_mules, run.power,
           run.seconds / kDaySeconds);
  if (Policy().hexa_ia_legion) {
    run.state.character.set_legion(prev_legion);
  }

  double kept = static_cast<double>(std::max<int64_t>(0, meso_kept));
  double left =
      std::max(0.0, run.horizon - run.seconds - run.alt_debt - seconds_cost);
  double worth = (rate_after - rate) * left + kept - seconds_cost * rate;
  double per_meso = run.shopper.power_per_meso();
  if (boss > 0.0 && per_meso > 0.0) {
    worth += (boss_after / boss - 1.0) * power / per_meso;
  }
  return worth;
}

double AltWorth(Session& run, const DropBasis& basis, const AltStep& step,
                double rate, double boss, double power) {
  AltLevels with = run.alts;
  with[step.line] = step.level;
  return EvaluateRosterWorth(run, basis, with, run.legion_mules, step.seconds,
                             step.meso, rate, boss, power);
}

// Once a day from the Link Skills level, takes the alt rung worth the most, if
// any is worth its hours. Those hours come out of the main's farming; see
// Session::alt_debt. The rates are measured afresh rather than taken from the
// look, whose fight predates what the look just bought.
void ConsiderAlts(Session& run) {
  if (run.ladders == nullptr || run.seconds < run.next_alt_look ||
      run.state.character.proto().level() < kLinkSkillsLevel) {
    return;
  }
  run.next_alt_look = run.seconds + kDaySeconds;
  if (Policy().hexa_ia_legion && run.alt_debt > 0.0) {
    return;
  }
  std::vector<AltStep> steps =
      AltSteps(run.ladders->get(), run.alts, run.state.character.proto().job());
  // Wait until 6th Job (Lv260) before building non-link Legion mules so early
  // leveling, 6th Job unlock and daily Sacred Symbol start are never delayed.
  // Past day 240, protect Lv285 boss level parity before taking more mule debt.
  const int main_level = run.state.character.proto().level();
  const bool lv285_safe =
      main_level >= 285 || run.seconds < 240.0 * kDaySeconds;
  const bool try_mules = Policy().hexa_ia_legion &&
                         run.state.character.legion_unlocked() &&
                         main_level >= 260 && lv285_safe;
  if (steps.empty() && !try_mules) {
    return;
  }
  DropBasis basis = DropBasisFor(run.state, run.shopper.power_per_meso(),
                                 run.shopper.yardstick());
  double rate = FarmRate(run, basis);
  double boss = BossRateOver(run.state, basis, kBookSeconds);
  double power = run.shopper.Power(run.state);
  const AltStep* best = nullptr;
  double best_worth = 0.0;
  for (const AltStep& step : steps) {
    double worth = AltWorth(run, basis, step, rate, boss, power);
    if (worth > best_worth) {
      best = &step;
      best_worth = worth;
    }
  }
  struct MuleBatch {
    std::vector<LegionMember> next_mules;
    double seconds = 0.0;
    int64_t meso = 0;
    Job label_line = JOB_UNSPECIFIED;
    int label_level = 0;
  };
  std::optional<MuleBatch> best_mule;
  if (try_mules) {
    const AltLadders& ladders = run.ladders->get();
    static constexpr Job kMuleLines[] = {JOB_FIGHTER,
                                         JOB_PAGE,
                                         JOB_SPEARMAN,
                                         JOB_FIRE_POISON_WIZARD,
                                         JOB_ICE_LIGHTNING_WIZARD,
                                         JOB_CLERIC,
                                         JOB_HUNTER,
                                         JOB_CROSSBOWMAN,
                                         JOB_ASSASSIN,
                                         JOB_BANDIT};
    std::vector<Job> avail_lines;
    for (Job line : kMuleLines) {
      auto it = ladders.find(line);
      if (it != ladders.end() && it->second.seconds[1] > 0.0 &&
          it->second.seconds_140 > it->second.seconds[1] &&
          it->second.seconds_200 > it->second.seconds_140) {
        avail_lines.push_back(line);
      }
    }
    const int max_alts = kLegionLevelsCounted - 1;
    const int cur_alts =
        static_cast<int>(run.alts.size() + run.legion_mules.size());
    const LegionSummary summary = run.state.character.legion_summary();
    // Outer Legion grid expands only on even ranks (4, 6, 8, 10, 12 = 2k..6k).
    // Aiming at the next even rank avoids stalling on odd stepping-stone ranks
    // (e.g. Rank 8 -> Rank 9) that add zero outer-grid squares.
    const int target_rank = summary.rank < 12
                                ? std::min(12, ((summary.rank / 2) + 1) * 2)
                                : summary.rank + 1;
    const int next_rank_level = target_rank * kLegionLevelPerRank;
    const int deficit = std::max(1, next_rank_level - summary.legion_level);

    // Candidate A: add fast Lv120 mules (~0.5d each, 2.6x more Legion levels
    // per day of alt_debt than Lv140) to cross the next outer-grid rank quickly
    // (reaching Rank 12 / 6,000 Legion = full 40/40 outer grid in ~16 days).
    const int max_add = 10;
    if (!avail_lines.empty() && cur_alts < max_alts) {
      const int add_count = std::clamp((deficit + 119) / 120, 1,
                                       std::min(max_add, max_alts - cur_alts));
      MuleBatch batch;
      batch.next_mules = run.legion_mules;
      for (int i = 0; i < add_count; ++i) {
        const Job line =
            avail_lines[(run.legion_mules.size() + i) % avail_lines.size()];
        const AltLadder& ladder = ladders.at(line);
        batch.next_mules.push_back({line, 120});
        batch.seconds += ladder.seconds[1];
        batch.meso += std::max<int64_t>(0, ladder.meso[1]);
        batch.label_line = line;
        batch.label_level = 120;
      }
      const double worth =
          EvaluateRosterWorth(run, basis, run.alts, batch.next_mules,
                              batch.seconds, batch.meso, rate, boss, power);
      if (worth > best_worth) {
        best_worth = worth;
        best = nullptr;
        best_mule = std::move(batch);
      }
    }
    // Candidate B: upgrade Lv120 mules -> Lv140 (+20 levels and +1 Legion point
    // each). Before Rank 12, allow once all 41 slots are filled and main is
    // Lv275+ to unlock the 40/40 outer grid; once Rank 12 is reached, wait for
    // main Lv285+ so extra points never steal Lv285 boss level parity.
    const bool allow_up140 =
        (summary.rank < 12 && cur_alts >= max_alts && main_level >= 275) ||
        (summary.rank >= 12 && main_level >= 285);
    if (allow_up140) {
      int up140 = 0;
      for (const LegionMember& m : run.legion_mules) {
        if (m.level < 140 && ladders.count(m.job) > 0 &&
            ladders.at(m.job).seconds_140 > ladders.at(m.job).seconds[1]) {
          ++up140;
        }
      }
      if (up140 > 0) {
        const int max_up = 6;
        const int up_count =
            summary.rank < 12
                ? std::min(up140, std::max(max_up, (12 * kLegionLevelPerRank -
                                                    summary.legion_level + 19) /
                                                       20))
                : std::min(max_up, up140);
        MuleBatch batch;
        batch.next_mules = run.legion_mules;
        int upgraded = 0;
        for (LegionMember& m : batch.next_mules) {
          if (upgraded >= up_count) {
            break;
          }
          if (m.level >= 140 || ladders.count(m.job) == 0) {
            continue;
          }
          const AltLadder& ladder = ladders.at(m.job);
          if (ladder.seconds_140 <= ladder.seconds[1]) {
            continue;
          }
          m.level = 140;
          batch.seconds += ladder.seconds_140 - ladder.seconds[1];
          batch.meso += std::max<int64_t>(0, ladder.meso_140 - ladder.meso[1]);
          batch.label_line = m.job;
          batch.label_level = 140;
          ++upgraded;
        }
        if (upgraded > 0) {
          const double worth =
              EvaluateRosterWorth(run, basis, run.alts, batch.next_mules,
                                  batch.seconds, batch.meso, rate, boss, power);
          if (worth > best_worth) {
            best_worth = worth;
            best = nullptr;
            best_mule = std::move(batch);
          }
        }
      }
    }
    if (Policy().endgame_tuning && summary.rank >= 12 && summary.rank < 16 &&
        main_level >= 285) {
      int best_idx = -1;
      double best_dt = std::numeric_limits<double>::max();
      for (std::size_t i = 0; i < run.legion_mules.size(); ++i) {
        const LegionMember& m = run.legion_mules[i];
        if (m.level < 140 || m.level >= 200 || ladders.count(m.job) == 0) {
          continue;
        }
        const AltLadder& ladder = ladders.at(m.job);
        if (ladder.seconds_200 <= ladder.seconds_140) {
          continue;
        }
        const double dt = ladder.seconds_200 - ladder.seconds_140;
        if (dt < best_dt) {
          best_dt = dt;
          best_idx = static_cast<int>(i);
        }
      }
      if (best_idx >= 0) {
        MuleBatch batch;
        batch.next_mules = run.legion_mules;
        LegionMember& target = batch.next_mules[best_idx];
        const AltLadder& ladder = ladders.at(target.job);
        target.level = 200;
        batch.seconds = ladder.seconds_200 - ladder.seconds_140;
        batch.meso = std::max<int64_t>(0, ladder.meso_200 - ladder.meso_140);
        batch.label_line = target.job;
        batch.label_level = 200;
        const double worth = EvaluateRosterWorth(
            run, basis, run.alts, batch.next_mules, batch.seconds, batch.meso,
            rate, boss, power);
        if (worth > best_worth) {
          best_worth = worth;
          best = nullptr;
          best_mule = std::move(batch);
        }
      }
    }
  }
  if (best_mule.has_value()) {
    run.legion_mules = std::move(best_mule->next_mules);
    WearAlts(run.state, run.alts, &run.legion_mules, run.power,
             run.seconds / kDaySeconds);
    run.legion_measured = false;
    run.alt_debt += best_mule->seconds;
    const int64_t kept = std::max<int64_t>(0, best_mule->meso);
    run.state.character.AddMeso(kept);
    run.climb.ledger.alt_meso += kept;
    run.purse.Note(run.state.character);
    run.climb.alts.push_back({best_mule->label_line, best_mule->label_level,
                              run.seconds, best_mule->seconds});
    return;
  }
  if (best == nullptr) {
    return;
  }
  run.alts[best->line] = best->level;
  WearAlts(run.state, run.alts, &run.legion_mules, run.power,
           run.seconds / kDaySeconds);
  run.alt_debt += best->seconds;
  int64_t kept = run.econ.unlimited_meso ? 0 : std::max<int64_t>(0, best->meso);
  run.state.character.AddMeso(kept);
  run.climb.ledger.alt_meso += kept;
  run.purse.Note(run.state.character);
  run.climb.alts.push_back(
      {best->line, best->level, run.seconds, best->seconds});
}

// Charges `farmed` seconds to the current map and closes any day the clock
// just passed.
void RecordDayPowerSnap(Session& run, int day) {
  for (const DayPowerSnap& existing : run.climb.econ.day_snaps) {
    if (existing.day == day) {
      return;
    }
  }
  const CharacterInstance& character = run.state.character;
  DayPowerSnap snap;
  snap.day = day;
  snap.boss_cp =
      CharacterCombatPower(character, run.state.skills, Activity::kBossing);
  snap.gms_cp =
      GmsCharacterCombatPower(character, run.state.skills, Activity::kBossing);
  snap.dpm_chaos_kalos = MeasureLiveBossDpm(run.state, "kalos", "Chaos");
  snap.meso_held = character.meso();
  snap.meso_earned = run.purse.earned;
  snap.stars_mean = MeanBossStars(character);
  snap.arcane_force =
      OwnedArcaneForce(character, run.state.skills, Activity::kBossing);
  snap.sacred_power = character.sacred_power();
  snap.level = character.proto().level();
  run.climb.econ.day_snaps.push_back(snap);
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
    const int day_num = static_cast<int>(days.size());
    if (run.power.any() &&
        ApplyPowerConfig(run.state, run.alts, run.power,
                         static_cast<double>(day_num), &run.legion_mules)) {
      for (std::pair<const std::string, FightState>& entry : run.fights) {
        entry.second.lost = false;
      }
      SpendNoblessePoints(run);
      SpendLegionPlan(run);
      SpendHyperPoints(run);
    }
    const bool track_power = run.power.any() ||
                             absl::GetFlag(FLAGS_power_telemetry) ||
                             run.capture_decompose;
    if (track_power) {
      if (day_num == 29 || day_num == 30 || day_num == 60 || day_num == 119 ||
          day_num == 120 || day_num == 239 || day_num == 240) {
        run.legion_at_day[day_num] = character.legion_summary().legion_level;
        run.always_boss_at_day[day_num] =
            character.always_power_bonus().boss_pct;
        run.boss_att_at_day[day_num] = character.boss_power_bonus().attack;
        run.nob_at_day[day_num] = character.noblesse_sp_earned();
      }
      if (run.bag_full_day == 0 &&
          character.inventory().size() >= kTabCapacity) {
        run.bag_full_day = day_num;
      }
      const int64_t farm_cp = FarmCombatPower(run.state);
      if (farm_cp > run.peak_farm_cp) {
        run.peak_farm_cp = farm_cp;
      }
      const int64_t boss_cp =
          CharacterCombatPower(character, run.state.skills, Activity::kBossing);
      if (boss_cp > run.peak_cp) {
        run.peak_cp = boss_cp;
        run.peak_cp_day = day_num;
        if (run.capture_decompose) {
          run.peak_character = character.ToProto();
          run.peak_legion = character.legion();
          run.peak_legion_roster = character.legion_roster();
          run.peak_link_tally = character.link_tally();
          run.peak_noblesse_sp = character.noblesse_sp_earned();
          run.peak_account_level = character.account_max_level();
          run.peak_alts = run.alts;
          run.peak_mules = run.legion_mules;
        }
      }
      if (run.capture_decompose && !run.decomposed_120 && day_num == 120) {
        run.decomposed_120 = true;
        AppendPowerDecomposition(run.state, run.alts, run.branch_name, run.seed,
                                 120, &run.climb.decompose_rows,
                                 &run.legion_mules);
      }
    }
    if (AnyEconStatsEnabled()) {
      const int day = day_num;
      const bool late = day >= 120;
      const int64_t held = character.meso();
      const int64_t day_earned = run.purse.earned - run.prev_day_earned;
      const int64_t day_spent = run.purse.spent - run.prev_day_spent;
      run.prev_day_earned = run.purse.earned;
      run.prev_day_spent = run.purse.spent;
      EconMetrics& m = run.climb.econ;
      const GearShopper::ShelfSnapshot& snap = run.shopper.last_shelf();
      if (snap.has_unaffordable_offer) {
        ++m.days_wanted_unaffordable;
        if (late) {
          ++m.days_wanted_unaffordable_120;
        }
      } else if (held > 0) {
        ++m.days_no_offer_with_meso;
        if (late) {
          ++m.days_no_offer_with_meso_120;
          if (held >= 1'000'000'000LL) {
            ++m.days_no_offer_ge1b_120;
          }
          if (held >= 10'000'000'000LL) {
            ++m.days_no_offer_ge10b_120;
          }
          if (held >= 100'000'000'000LL) {
            ++m.days_no_offer_ge100b_120;
          }
        }
      }
      if (late) {
        if (day_earned > 0) {
          if (held > day_earned) {
            ++m.days_held_gt_1d_120;
          }
          if (held > 7 * day_earned) {
            ++m.days_held_gt_7d_120;
          }
          if (held > 30 * day_earned) {
            ++m.days_held_gt_30d_120;
          }
        }
        if (day_spent == 0) {
          ++m.days_zero_spend_120;
        }
        m.star_slot_days_blocked_by_meso_120 += snap.star_slots_blocked_by_meso;
        m.star_slot_days_penalized_no_spare_120 +=
            snap.star_slots_penalized_no_spare;
        m.star_slot_days_blocked_no_spare_120 +=
            snap.star_slots_blocked_no_spare;
        m.star_slot_days_capped_no_spare_120 += snap.star_slots_capped_no_spare;
        m.slot_days_waiting_trace_120 += snap.waiting_traces;
      }
      m.star_slot_days_blocked_no_spare += snap.star_slots_blocked_no_spare;
      m.star_slot_days_capped_no_spare += snap.star_slots_capped_no_spare;
      if (snap.waiting_traces > 0) {
        ++m.days_with_waiting_trace;
        if (late) {
          ++m.days_with_waiting_trace_120;
        }
      }
      if (character.inventory().full()) {
        if (m.bag_first_full_day == 0) {
          m.bag_first_full_day = day;
        }
        ++m.days_bag_full;
        if (late) {
          ++m.days_bag_full_120;
        }
      }
      const int64_t boss_cp_now =
          CharacterCombatPower(character, run.state.skills, Activity::kBossing);
      if (boss_cp_now > m.peak_boss_cp) {
        m.peak_boss_cp = boss_cp_now;
        m.peak_boss_cp_day = day;
      }
      m.power_now_max =
          std::max(m.power_now_max, static_cast<double>(PowerNow(run.state)));
      if (m.hexa_maxed_day == 0 &&
          character.proto().job_stage() >= kSixthJobStage) {
        int hsum = 0;
        int hmax = 0;
        for (const auto& [skey, skill] : run.state.skills) {
          if (skill.hexa_node() != HEXA_NODE_KIND_UNSPECIFIED &&
              character.HasBookFor(skill)) {
            hsum += character.skill_level(skill);
            hmax += std::min(skill.max_level(),
                             MaxHexaNodeLevel(skill.hexa_node()));
          }
        }
        if (hmax > 0 && hsum >= hmax) {
          m.hexa_maxed_day = day;
        }
      }
      if (day == 120 || day == 180 || day == 270 || day == 365) {
        RecordDayPowerSnap(run, day);
      }
    }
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

// Skips the run ahead by `horizon` and pays out what the stretch earned.
void ApplyCombatBonuses(Session& run, const RewardTally& tally) {
  ApplyMesoBonus(run.state.character, run.econ, run.climb.econ, tally.meso);
  const int64_t ee = ExtraScaled(tally.sol_erda_energy, run.econ.hexa_mult);
  const int64_t ef = ExtraScaled(tally.sol_erda_fragments, run.econ.hexa_mult);
  if (ee > 0) {
    run.state.character.AddSolErdaEnergy(ee);
    run.climb.econ.hexa_energy_bonus += ee;
  }
  if (ef > 0) {
    run.state.character.AddSolErdaFragments(ef);
    run.climb.econ.hexa_fragments_bonus += ef;
  }
  if (run.state.character.v_points() >= kMaxVPoints) {
    ++run.climb.econ.v_points_capped_hits;
  }
  if (run.state.character.familiars().exp() >= kFamiliarExpCap) {
    ++run.climb.econ.familiar_exp_capped_hits;
  }
}

void EarnOver(Session& run, const CombatParams& params, const Yield& yield,
              double horizon, ClimbCursor& cursor) {
  double farmed = PayAltDebt(run, horizon);
  std::vector<int64_t> kills = KillsOver(yield, farmed, &cursor.carry);
  const RewardTally tally = AwardCombatRewards(run.state, params, kills);
  ApplyCombatBonuses(run, tally);
  NoteTokenChances(params, kills, run.climb);
  TopUpUnlimitedMeso(run.state.character, run.econ, run.climb.econ);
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

std::string SanitizeTsv(std::string s) {
  for (char& ch : s) {
    if (ch == '\t' || ch == '\n' || ch == '\r') {
      ch = ' ';
    }
  }
  return s;
}

std::string BaselineRankLetter(PotentialRank rank) {
  switch (rank) {
    case POTENTIAL_RANK_RARE:
      return "R";
    case POTENTIAL_RANK_EPIC:
      return "E";
    case POTENTIAL_RANK_UNIQUE:
      return "U";
    case POTENTIAL_RANK_LEGENDARY:
      return "L";
    default:
      return "-";
  }
}

std::vector<int> ParseDayList(const std::vector<std::string>& raw) {
  std::vector<int> days;
  for (const std::string& text : raw) {
    int day = 0;
    if (absl::SimpleAtoi(text, &day) && day > 0) {
      days.push_back(day);
    }
  }
  std::sort(days.begin(), days.end());
  days.erase(std::unique(days.begin(), days.end()), days.end());
  return days;
}

void CountInventoryAndBank(const GameState& state,
                           std::map<std::string, int>* spares,
                           std::map<std::string, int>* traces, int* bag_traces,
                           int* bag_symbols, int* bank_used) {
  const InventoryInstance& bag = state.character.inventory();
  *bag_traces = 0;
  *bag_symbols = 0;
  for (int i = 0; i < bag.size(); ++i) {
    const EquipInstance* item = bag.equip_instance(i);
    if (item == nullptr) {
      ++(*bag_traces);
      if (traces != nullptr) {
        ++(*traces)[bag[i].prototype().name()];
      }
      continue;
    }
    if (IsSymbol(item->prototype())) {
      ++(*bag_symbols);
    }
    if (spares != nullptr) {
      ++(*spares)[item->prototype().name()];
    }
  }
  *bank_used = 0;
  const BankInstance& bank = state.account.bank();
  for (int page = 0; page < kBankPages; ++page) {
    const InventoryInstance& held = bank.page(page);
    *bank_used += held.size();
    for (int i = 0; i < held.size(); ++i) {
      const EquipInstance* item = held.equip_instance(i);
      if (item == nullptr) {
        if (traces != nullptr) {
          ++(*traces)[held[i].prototype().name()];
        }
      } else if (spares != nullptr) {
        ++(*spares)[item->prototype().name()];
      }
    }
  }
}

std::string FormatIntMap(const std::map<std::string, int>& counts) {
  std::vector<std::string> parts;
  for (const auto& [name, count] : counts) {
    if (count > 0) {
      parts.push_back(absl::StrCat(name, "=", count));
    }
  }
  return absl::StrJoin(parts, "; ");
}

int HexaTotalLevels(const GameState& state, int* maxed_out = nullptr,
                    std::string* nodes_str = nullptr) {
  const CharacterInstance& character = state.character;
  int total = 0;
  int maxed = 0;
  std::vector<std::string> parts;
  for (const auto& [key, skill] : state.skills) {
    if (skill.hexa_node() == HEXA_NODE_KIND_UNSPECIFIED) {
      continue;
    }
    const int lv = character.skill_level(skill);
    if (lv <= 0) {
      continue;
    }
    total += lv;
    if (lv >= SkillMaxLevel(skill)) {
      ++maxed;
    }
    if (nodes_str != nullptr) {
      parts.push_back(absl::StrCat(skill.name(), "=", lv));
    }
  }
  if (maxed_out != nullptr) {
    *maxed_out = maxed;
  }
  if (nodes_str != nullptr) {
    *nodes_str = absl::StrJoin(parts, "; ");
  }
  return total;
}

void CountWornBossStars(const CharacterInstance& character, int* pieces,
                        int* stars_sum, int* ge17, int* ge20, int* ge22) {
  *pieces = 0;
  *stars_sum = 0;
  *ge17 = 0;
  *ge20 = 0;
  *ge22 = 0;
  for (const auto& [slot, item] : character.equipped(kBossGear)) {
    if (!Supports(item->prototype(), UPGRADE_STAR_FORCE) ||
        item->max_stars() <= 0) {
      continue;
    }
    ++(*pieces);
    const int s = item->stars();
    *stars_sum += s;
    if (s >= 17) {
      ++(*ge17);
    }
    if (s >= 20) {
      ++(*ge20);
    }
    if (s >= 22) {
      ++(*ge22);
    }
  }
}

BaselineDailyRow CaptureDailyRow(const Session& run, int day) {
  const GameState& state = run.state;
  const CharacterInstance& character = state.character;
  const Ledger& ledger = run.climb.ledger;
  const GearSpend& gear = run.shopper.life();
  BaselineDailyRow row;
  row.day = day;
  row.exact_day = run.seconds / kDaySeconds;
  row.level = character.proto().level();
  row.current_map = state.current_map;
  row.boss_cp =
      CharacterCombatPower(character, state.skills, Activity::kBossing);
  row.farm_cp = FarmCombatPower(state);
  row.farm_cp_i32 = static_cast<int>(row.farm_cp);
  row.gms_cp =
      GmsCharacterCombatPower(character, state.skills, Activity::kBossing);
  row.arcane_force =
      OwnedArcaneForce(character, state.skills, Activity::kBossing);
  row.sacred_power = character.sacred_power(Activity::kBossing);
  row.meso_held = character.meso();
  row.meso_earned_net = run.purse.earned;
  row.meso_earned_gross = run.purse.earned + ledger.buffs.drained;
  row.meso_bosses = ledger.boss_clears;
  row.spent_shop_gear = ledger.gear_bought;
  row.spent_scrolls = gear.scrolls;
  row.spent_stars = gear.stars;
  row.spent_cubes = gear.cubes;
  row.spent_flames = gear.flames;
  row.spent_symbols = gear.symbols;
  row.spent_replacements = gear.replacements;
  row.spent_copies = gear.copies;
  row.spent_buffs_rent = ledger.buffs.drained;
  row.spent_buffs_own = ledger.buffs.bought;
  row.spent_familiars = ledger.familiars.meso;
  row.star_attempts = gear.star_attempts;
  row.star_destroys = gear.star_destroys;
  row.booms = gear.booms;
  int ge17 = 0;
  int ge20 = 0;
  CountWornBossStars(character, &row.worn_star_pieces, &row.worn_stars_sum,
                     &ge17, &ge20, &row.worn_stars_22plus);
  row.boss_worn_count = static_cast<int>(character.equipped(kBossGear).size());
  row.cubes_bought = gear.cubes_bought;
  row.flames_bought =
      gear.bought_by_flame[static_cast<int>(FlameType::kBurning)] +
      gear.bought_by_flame[static_cast<int>(FlameType::kBlack)];
  row.sol_erda_energy_earned =
      character.sol_erda_energy() + ledger.hexa_energy_spent;
  row.sol_erda_frags_earned =
      character.sol_erda_fragments() + ledger.hexa_fragments_spent;
  row.sol_erda_frags_spent = ledger.hexa_fragments_spent;
  row.hexa_total_lv = HexaTotalLevels(state);
  row.boss_clears_total = ClearsSoFar(run.climb);
  row.looks_total = ledger.looks;
  row.zero_spend_looks = ledger.zero_spend_looks;
  row.shopper_ppm = run.shopper.power_per_meso();
  row.equip_bag_size = character.inventory().size();
  CountInventoryAndBank(state, nullptr, nullptr, &row.equip_bag_traces,
                        &row.equip_bag_symbols, &row.bank_used);
  row.etc_stacks = static_cast<int>(character.stackables().size());
  const EquipInstance* emblem = character.WornAt(kBossGear, EQUIP_SLOT_EMBLEM);
  row.emblem_worn = emblem == nullptr ? "none" : emblem->prototype().name();
  row.frenzy_owned =
      character.ConsumableOwned(CONSUMABLE_TYPE_FRENZY_TOTEM) ? 1 : 0;
  return row;
}

std::vector<BaselineGearRow> CaptureGearRows(
    const Session& run, const std::string& snap_label,
    const std::map<std::string, int>& spares) {
  const GameState& state = run.state;
  const CharacterInstance& character = state.character;
  const GearSpend& gear = run.shopper.life();
  const Job job = character.proto().job();
  std::vector<BaselineGearRow> rows;
  auto add_item = [&](const std::string& preset_name, EquipSlot slot,
                      const EquipInstance& item) {
    BaselineGearRow row;
    row.snap_label = snap_label;
    row.exact_day = run.seconds / kDaySeconds;
    row.preset = preset_name;
    row.slot = WithoutPrefix(EquipSlot_Name(slot), "EQUIP_SLOT_");
    row.item_name = item.prototype().name();
    row.set_label = SetLabelOf(state, item.prototype());
    if (row.set_label.empty()) {
      row.set_label = "-";
    }
    row.item_level = item.prototype().required_level();
    row.stars = item.stars();
    row.max_stars = item.max_stars();
    const Equip& eq = item.equip_state();
    row.scroll_successes = eq.scroll_successes();
    row.open_slots = eq.remaining_upgrade_slots();
    row.scroll_att =
        std::max(eq.scroll_stats().attack(), eq.scroll_stats().magic_attack());
    if (IsSymbol(item.prototype())) {
      row.symbol_level = SymbolLevel(eq);
      row.symbol_exp = eq.symbol_exp();
      row.symbol_next =
          SymbolExpToNextLevel(item.prototype(), row.symbol_level);
    }
    row.main_rank = BaselineRankLetter(eq.main_potential().rank());
    row.main_pct =
        StatPercentOf(eq.main_potential(), slot, row.item_level, job);
    std::vector<std::string> main_l;
    for (const PotentialLine& line : eq.main_potential().lines()) {
      main_l.push_back(absl::StrCat(LineText(line, row.item_level), ":",
                                    BaselineRankLetter(line.rank())));
    }
    row.main_lines = absl::StrJoin(main_l, ", ");
    row.bonus_rank = BaselineRankLetter(eq.bonus_potential().rank());
    row.bonus_pct =
        StatPercentOf(eq.bonus_potential(), slot, row.item_level, job);
    std::vector<std::string> bonus_l;
    for (const PotentialLine& line : eq.bonus_potential().lines()) {
      bonus_l.push_back(absl::StrCat(LineText(line, row.item_level), ":",
                                     BaselineRankLetter(line.rank())));
    }
    row.bonus_lines = absl::StrJoin(bonus_l, ", ");
    if (!IsWeaponryGroup(PotentialGroupOf(slot))) {
      row.flame_score = FlameScoreOf(item.prototype(), eq.flame(), job);
    }
    std::vector<std::string> flame_l;
    for (const FlameLine& line : eq.flame()) {
      flame_l.push_back(
          absl::StrCat(FlameStatName(line.stat()), " T", line.tier()));
    }
    row.flame_lines = absl::StrJoin(flame_l, ", ");
    auto sp = spares.find(row.item_name);
    row.spares_held = sp == spares.end() ? 0 : sp->second;
    auto bu = gear.held_spares_used.find(row.item_name);
    row.held_spares_used = bu == gear.held_spares_used.end() ? 0 : bu->second;
    rows.push_back(std::move(row));
  };
  for (const auto& [slot, item] : character.equipped(kBossGear)) {
    add_item("boss", slot, *item);
  }
  for (const auto& [slot, item] : character.equipped(kFarmGear)) {
    if (character.WornAt(kBossGear, slot) != item) {
      add_item("farm", slot, *item);
    }
  }
  return rows;
}

BaselineSnapSummary CaptureSnapSummary(const Session& run,
                                       const std::string& snap_label,
                                       std::map<std::string, int>* spares_out) {
  const GameState& state = run.state;
  const CharacterInstance& character = state.character;
  const Ledger& ledger = run.climb.ledger;
  const GearSpend& gear = run.shopper.life();
  BaselineSnapSummary s;
  s.snap_label = snap_label;
  s.exact_day = run.seconds / kDaySeconds;
  s.level = character.proto().level();
  s.job_stage = character.proto().job_stage();
  s.current_map = state.current_map;
  s.boss_cp = CharacterCombatPower(character, state.skills, Activity::kBossing);
  s.farm_cp = FarmCombatPower(state);
  s.farm_cp_i32 = static_cast<int>(s.farm_cp);
  s.gms_cp =
      GmsCharacterCombatPower(character, state.skills, Activity::kBossing);
  const OffenseStats off =
      CharacterOffense(character, state.skills, Activity::kBossing);
  s.boss_primary = off.primary;
  s.boss_secondary = off.secondary;
  s.boss_attack = off.attack;
  s.boss_dmg_pct = off.damage_pct;
  s.boss_boss_pct = off.boss_pct;
  s.boss_final_dmg_pct = off.final_dmg_pct;
  s.boss_crit_rate = off.crit_rate + kBaseCritRate;
  s.boss_crit_dmg = off.crit_dmg + kBaseCritDamage;
  s.boss_ied = off.ied;
  s.boss_mastery = off.mastery;
  const DerivedStats farm_d = DerivedStatsFor(character, state.skills);
  s.farm_meso_pct = MesoBonus(farm_d);
  s.farm_drop_pct = farm_d.item_drop_pct;
  s.boss_drop_pct = DerivedStatsFor(character, state.skills, {}, {},
                                    Activity::kBossing, kDropGear)
                        .item_drop_pct;
  s.shopper_ppm = run.shopper.power_per_meso();
  s.arcane_force =
      OwnedArcaneForce(character, state.skills, Activity::kBossing);
  s.sacred_power = character.sacred_power(Activity::kBossing);
  for (const auto& [slot, item] : character.equipped(kBossGear)) {
    const EquipPrototype& proto = item->prototype();
    if (!IsSymbol(proto)) {
      continue;
    }
    const int lv = SymbolLevel(item->equip_state());
    if (IsArcaneSymbol(proto)) {
      s.arcane_sym_sum += lv;
    } else if (IsGrandSacredSymbol(proto)) {
      s.grand_sacred_lv += lv;
    } else if (IsSacredSymbol(proto)) {
      s.sacred_sym_sum += lv;
    }
  }
  const LegionSummary legion = character.legion_summary();
  s.legion_level = legion.legion_level;
  s.legion_rank = legion.rank;
  s.legion_points = legion.points;
  s.noblesse_sp = character.noblesse_sp_earned();
  s.alts_count = static_cast<int>(run.alts.size());
  std::vector<std::string> link_parts;
  for (const auto& [line, lv] : character.link_tally().best_by_line()) {
    link_parts.push_back(
        absl::StrCat(WithoutPrefix(Job_Name(line), "JOB_"), "=", lv));
  }
  s.links_str = absl::StrJoin(link_parts, "; ");
  s.familiars_str = FamiliarsSummoned(character);
  s.rings_str = SkillRingsWorn(character);
  if (const EquipInstance* weapon =
          character.WornAt(kBossGear, EQUIP_SLOT_PRIMARY_WEAPON)) {
    const Soul& soul = weapon->equip_state().soul();
    if (soul.line() != SOUL_LINE_UNSPECIFIED) {
      s.soul_str =
          absl::StrCat(soul.boss(), " ",
                       WithoutPrefix(SoulLine_Name(soul.line()), "SOUL_LINE_"));
    } else {
      s.soul_str = "none";
    }
  } else {
    s.soul_str = "none";
  }
  s.meso_held = character.meso();
  s.meso_earned_net = run.purse.earned;
  s.meso_earned_gross = run.purse.earned + ledger.buffs.drained;
  s.meso_etc = ledger.etc_sales;
  s.meso_gear_sold = gear.sold;
  s.meso_bosses = ledger.boss_clears;
  s.meso_alts = ledger.alt_meso;
  s.meso_mobs_gross =
      s.meso_earned_gross -
      (ledger.etc_sales + gear.sold + ledger.boss_clears + ledger.alt_meso);
  s.spent_shop_gear = ledger.gear_bought;
  s.spent_scrolls = gear.scrolls;
  s.spent_stars = gear.stars;
  s.spent_cubes = gear.cubes;
  s.spent_flames = gear.flames;
  s.spent_symbols = gear.symbols;
  s.spent_replacements = gear.replacements;
  s.spent_copies = gear.copies;
  s.spent_buffs_rent = ledger.buffs.drained;
  s.spent_buffs_own = ledger.buffs.bought;
  s.spent_familiars = ledger.familiars.meso;
  CountWornBossStars(character, &s.worn_star_pieces, &s.worn_stars_sum,
                     &s.worn_stars_17plus, &s.worn_stars_20plus,
                     &s.worn_stars_22plus);
  s.boss_worn_count = static_cast<int>(character.equipped(kBossGear).size());
  s.star_attempts = gear.star_attempts;
  s.star_fails = gear.star_fails;
  s.star_destroys = gear.star_destroys;
  s.booms = gear.booms;
  s.stars_gained = gear.stars_gained;
  s.cubes_red = gear.bought_by_cube[static_cast<int>(CubeType::kRed)];
  s.cubes_black = gear.bought_by_cube[static_cast<int>(CubeType::kBlack)];
  s.cubes_black_kept = gear.kept_by_cube[static_cast<int>(CubeType::kBlack)];
  s.cubes_green = gear.bought_by_cube[static_cast<int>(CubeType::kGreen)];
  s.cubes_white = gear.bought_by_cube[static_cast<int>(CubeType::kWhite)];
  s.cubes_white_kept = gear.kept_by_cube[static_cast<int>(CubeType::kWhite)];
  s.cubes_farm = gear.farm_cubes_bought;
  s.flames_burning =
      gear.bought_by_flame[static_cast<int>(FlameType::kBurning)];
  s.flames_black = gear.bought_by_flame[static_cast<int>(FlameType::kBlack)];
  s.flames_black_kept = gear.kept_by_flame[static_cast<int>(FlameType::kBlack)];
  s.symbol_levels = gear.symbol_levels;
  s.familiars_levels = ledger.familiars.levels;
  s.familiars_cubes = ledger.familiars.cubes;
  s.boxes_opened = ledger.boxes_opened;
  s.dropped_scrolls = ledger.dropped_scrolls;
  s.honor_spent = run.climb.ability_honor_spent;
  s.honor_held = character.honor();
  s.v_points_spent = ledger.v_points_spent;
  s.v_points_held = character.v_points();
  s.sol_erda_energy_held = character.sol_erda_energy();
  s.sol_erda_energy_spent = ledger.hexa_energy_spent;
  s.sol_erda_energy_earned = s.sol_erda_energy_held + s.sol_erda_energy_spent;
  s.sol_erda_frags_held = character.sol_erda_fragments();
  s.sol_erda_frags_spent = ledger.hexa_fragments_spent;
  s.sol_erda_frags_earned = s.sol_erda_frags_held + s.sol_erda_frags_spent;
  s.hexa_nodes_total_lv =
      HexaTotalLevels(state, &s.hexa_nodes_maxed, &s.hexa_nodes_str);
  std::vector<std::string> hstats;
  for (const HexaStatNode& node : character.hexa_stats().nodes()) {
    hstats.push_back(absl::StrCat(
        WithoutPrefix(HexaStat_Name(node.primary()), "HEXA_STAT_"), "/",
        WithoutPrefix(HexaStat_Name(node.first()), "HEXA_STAT_"), "/",
        WithoutPrefix(HexaStat_Name(node.second()), "HEXA_STAT_"), "=",
        node.primary_level(), "/", node.first_level(), "/",
        node.second_level()));
  }
  s.hexa_stats_str = absl::StrJoin(hstats, "; ");
  s.equip_bag_size = character.inventory().size();
  std::map<std::string, int> spares;
  std::map<std::string, int> traces;
  CountInventoryAndBank(state, &spares, &traces, &s.equip_bag_traces,
                        &s.equip_bag_symbols, &s.bank_used);
  s.etc_stacks = static_cast<int>(character.stackables().size());
  s.looks_total = ledger.looks;
  s.zero_spend_looks = ledger.zero_spend_looks;
  s.frenzy_owned =
      character.ConsumableOwned(CONSUMABLE_TYPE_FRENZY_TOTEM) ? 1 : 0;
  s.held_spares_used_str = FormatIntMap(gear.held_spares_used);
  s.spares_held_str = FormatIntMap(spares);
  s.traces_held_str = FormatIntMap(traces);
  std::vector<std::string> currs;
  for (const CurrencyAmount& entry : character.currencies().entries()) {
    if (entry.count() > 0 && entry.prototype().kind() != ITEM_KIND_SOUL_SHARD) {
      currs.push_back(
          absl::StrCat(entry.prototype().name(), "=", entry.count()));
    }
  }
  s.currencies_held_str = absl::StrJoin(currs, "; ");
  if (spares_out != nullptr) {
    *spares_out = std::move(spares);
  }
  return s;
}

void PopulateProbeState(GameState& probe, const Catalogs& catalogs,
                        const Character& char_proto, const AltLevels& alts,
                        const std::vector<LegionMember>& legion_mules,
                        const Legion& legion, int noblesse_sp_earned,
                        int account_max_level) {
  probe.bosses = catalogs.bosses;
  probe.character.RestoreFrom(char_proto, probe.equips, probe.items);
  probe.character.set_account_max_level(account_max_level);
  probe.character.set_noblesse_sp_earned(noblesse_sp_earned);
  probe.character.set_legion(legion);
  WearAlts(probe, alts, &legion_mules);
}

int64_t BaselinePhaseHp(const std::map<std::string, Mob>& mobs,
                        const BossPhase& phase) {
  int64_t hp = 0;
  for (const Spawn& spawn : phase.spawns()) {
    auto it = mobs.find(spawn.mob());
    if (it != mobs.end()) {
      hp += static_cast<int64_t>(HpCount(spawn)) * it->second.max_hp();
    }
  }
  return hp;
}

int BaselinePhaseMaxLevel(const std::map<std::string, Mob>& mobs,
                          const BossPhase& phase) {
  int lv = 0;
  for (const Spawn& spawn : phase.spawns()) {
    auto it = mobs.find(spawn.mob());
    if (it != mobs.end()) {
      lv = std::max(lv, it->second.level());
    }
  }
  return lv;
}

double BaselineLeftStanding(const BossRun& run,
                            const std::vector<int64_t>& phase_hp) {
  int64_t total = 0;
  double left = 0.0;
  for (int i = 0; i < static_cast<int>(phase_hp.size()); ++i) {
    total += phase_hp[i];
    if (i + 1 > run.phase()) {
      left += phase_hp[i];
    } else if (i + 1 == run.phase()) {
      left += run.phase_hp_fraction() * phase_hp[i];
    }
  }
  return total > 0 ? left / total : 0.0;
}

struct FullBossSimTrial {
  bool won = false;
  double seconds = 0.0;
  double done_frac = 0.0;
  int phase_reached = 0;
};

FullBossSimTrial RunFullBossSim(GameState& sim_state,
                                const std::string& boss_key, int diff_idx,
                                const std::vector<int64_t>& phase_hp,
                                double damage_factor) {
  constexpr double kStep = 1.0 / 20.0;
  sim_state.rng.seed(1);
  const Boss& boss = sim_state.bosses.at(boss_key);
  BossRun boss_run(boss_key, boss, diff_idx);
  MissionRules rules;
  rules.damage_factor = damage_factor;
  boss_run.MakeMission(rules, 0, 1);
  while (!boss_run.done()) {
    boss_run.Advance(sim_state, kStep);
  }
  FullBossSimTrial res;
  res.won = boss_run.won();
  res.seconds = boss_run.FightSeconds();
  res.done_frac =
      res.won ? 1.0 : (1.0 - BaselineLeftStanding(boss_run, phase_hp));
  res.phase_reached = boss_run.phase();
  return res;
}

std::vector<BaselineBossGapRow> EvaluateSnapshotBosses(
    const Catalogs& catalogs, const Character& char_proto,
    const AltLevels& alts, const std::vector<LegionMember>& legion_mules,
    const Legion& legion, int noblesse_sp_earned, int account_max_level,
    int64_t expected_boss_cp, const std::map<std::string, BossLog>& boss_logs,
    const std::string& snap_label, double exact_day, bool run_full_sim) {
  struct TargetBossSpec {
    const char* key;
    const char* diff;
    bool full_sim;
  };
  static constexpr TargetBossSpec kBossSpecs[] = {
      {"lotus", "Extreme", true},         {"black_mage", "Hard", false},
      {"black_mage", "Extreme", true},    {"seren", "Normal", false},
      {"seren", "Hard", false},           {"seren", "Extreme", true},
      {"kalos", "Easy", false},           {"kalos", "Normal", false},
      {"kalos", "Chaos", true},           {"kalos", "Extreme", false},
      {"first_adversary", "Easy", false}, {"first_adversary", "Normal", false},
      {"first_adversary", "Hard", true},  {"kaling", "Easy", false},
      {"kaling", "Normal", true},         {"kaling", "Hard", true},
      {"bellona", "Easy", false},         {"bellona", "Normal", true},
      {"bellona", "Hard", false},
  };
  constexpr int kCount = static_cast<int>(std::size(kBossSpecs));
  std::vector<BaselineBossGapRow> rows(kCount);
  // Verify fidelity of the cloned state once.
  {
    GameState check = NewState(catalogs, 1);
    PopulateProbeState(check, catalogs, char_proto, alts, legion_mules, legion,
                       noblesse_sp_earned, account_max_level);
    const int64_t got_cp =
        CharacterCombatPower(check.character, check.skills, Activity::kBossing);
    if (expected_boss_cp > 0 && got_cp != expected_boss_cp) {
      LOG(FATAL) << "Baseline probe state CP mismatch: got " << got_cp
                 << " vs live " << expected_boss_cp;
    }
  }
  ParallelFor(kCount, [&](int idx) {
    const TargetBossSpec& spec = kBossSpecs[idx];
    auto boss_it = catalogs.bosses.find(spec.key);
    if (boss_it == catalogs.bosses.end()) {
      return;
    }
    const Boss& boss = boss_it->second;
    const int diff_idx = BossDifficultyIndex(boss, spec.diff);
    if (diff_idx < 0) {
      return;
    }
    const BossDifficulty& diff = boss.difficulties(diff_idx);
    GameState probe = NewState(catalogs, 1);
    PopulateProbeState(probe, catalogs, char_proto, alts, legion_mules, legion,
                       noblesse_sp_earned, account_max_level);
    BaselineBossGapRow& row = rows[idx];
    row.snap_label = snap_label;
    row.exact_day = exact_day;
    row.boss_key = spec.key;
    row.difficulty = spec.diff;
    row.label = absl::StrCat(spec.diff, " ", boss.name());
    row.unlock_level = diff.unlock_level();
    row.char_level = probe.character.proto().level();
    row.entry_ok = row.char_level >= row.unlock_level ? 1 : 0;
    row.req_af = diff.arcane_force();
    row.owned_af =
        OwnedArcaneForce(probe.character, probe.skills, Activity::kBossing);
    row.owned_sf = probe.character.sacred_power(Activity::kBossing);
    row.boss_pdr = BossPdr(probe.mobs, diff);
    const OffenseStats boss_off =
        CharacterOffense(probe.character, probe.skills, Activity::kBossing);
    row.char_ied = boss_off.ied;
    row.ied_mult =
        std::max(0.0, 1.0 - (row.boss_pdr / 100.0) * (1.0 - row.char_ied));
    row.total_hp = BossTotalHp(probe.mobs, diff);
    row.time_limit_s = diff.time_limit_seconds();
    row.req_dpm =
        row.time_limit_s > 0 ? row.total_hp / (row.time_limit_s / 60.0) : 0.0;

    auto log_it = boss_logs.find(FightKey(spec.key, diff_idx));
    if (log_it != boss_logs.end()) {
      row.cleared_so_far = log_it->second.clears > 0 ? 1 : 0;
      row.attempts_so_far = log_it->second.attempts;
      row.best_done_so_far = log_it->second.best_done;
      row.first_clear_day =
          log_it->second.first_clear_seconds >= 0.0
              ? log_it->second.first_clear_seconds / kDaySeconds
              : -1.0;
    }

    constexpr double kMeasureWindow = 30.0 * 60.0;
    row.force_mult_min = 10.0;
    row.force_mult_max = 0.0;
    row.level_mult_min = 10.0;
    std::vector<int64_t> phase_hp;
    double implied_s = 0.0;
    double implied_s_full_force = 0.0;
    double implied_s_max_force = 0.0;
    double implied_s_equal_lv = 0.0;
    bool any_zero_dps = false;
    bool any_zero_lm = false;
    for (int p = 0; p < diff.phases_size(); ++p) {
      const int64_t php = BaselinePhaseHp(probe.mobs, diff.phases(p));
      phase_hp.push_back(php);
      const int pmob_lv = BaselinePhaseMaxLevel(probe.mobs, diff.phases(p));
      row.max_mob_level = std::max(row.max_mob_level, pmob_lv);
      const int psf = PhaseSacredPower(diff, p);
      row.req_sf_max = std::max(row.req_sf_max, psf);
      const MapForce mf = BossForceFor(diff, p, probe.character, probe.skills);
      const double f_act = mf.factors.damage_dealt;
      row.force_mult_min = std::min(row.force_mult_min, f_act);
      row.force_mult_max = std::max(row.force_mult_max, f_act);
      const double f_max =
          mf.required > 0 ? (diff.arcane_force() > 0 ? 1.50 : 1.25) : 1.0;
      const double lm_act = LevelMultiplier(row.char_level, pmob_lv);
      row.level_mult_min = std::min(row.level_mult_min, lm_act);

      CombatParams params = ComputeBossParams(probe, spec.key, diff, p);
      if (!params.active) {
        any_zero_dps = true;
        continue;
      }
      Sequence played = MeasureFight(params, kMeasureWindow);
      const double ascents =
          MeasureAscents(params, kMeasureWindow, played.damage);
      const double base_dps =
          played.seconds > 0.0 ? played.damage / played.seconds : 0.0;
      const double phase_share_tl =
          row.total_hp > 0
              ? static_cast<double>(row.time_limit_s) * php / row.total_hp
              : static_cast<double>(row.time_limit_s);
      const double dps =
          WithAscents(base_dps, static_cast<double>(php),
                      ascents * php / std::max<int64_t>(1, row.total_hp),
                      std::max(1.0, phase_share_tl));
      if (dps <= 0.0) {
        any_zero_dps = true;
        continue;
      }
      const double dt = php / dps;
      implied_s += dt;
      implied_s_full_force += dt * std::min(1.0, f_act);
      implied_s_max_force += dt * (f_act / f_max);
      if (lm_act > 0.0) {
        implied_s_equal_lv += dt * (std::min(1.1, lm_act) / 1.1);
      } else {
        any_zero_lm = true;
      }
    }
    if (row.force_mult_min > 9.0) {
      row.force_mult_min = 1.0;
    }
    if (row.level_mult_min > 9.0) {
      row.level_mult_min = 1.0;
    }

    if (!any_zero_dps && implied_s > 0.0) {
      row.raw_implied_s = implied_s;
      row.raw_dpm = row.total_hp / (implied_s / 60.0);
      row.raw_gap_ratio = implied_s / row.time_limit_s;
      row.raw_gap_if_full_force = implied_s_full_force / row.time_limit_s;
      row.raw_gap_if_max_force = implied_s_max_force / row.time_limit_s;
      row.raw_gap_if_equal_level =
          any_zero_lm ? -1.0 : implied_s_equal_lv / row.time_limit_s;
    } else {
      row.raw_implied_s = -1.0;
      row.raw_gap_ratio = -1.0;
      row.raw_gap_if_full_force = -1.0;
      row.raw_gap_if_max_force = -1.0;
      row.raw_gap_if_equal_level = -1.0;
    }

    if (run_full_sim && spec.full_sim) {
      row.full_sim_ran = 1;
      FullBossSimTrial base =
          RunFullBossSim(probe, spec.key, diff_idx, phase_hp, 1.0);
      row.sim_won = base.won ? 1 : 0;
      row.sim_clear_s = base.seconds;
      row.sim_done_frac = base.done_frac;
      row.sim_phase_reached = base.phase_reached;
      if (base.won) {
        row.sim_exact_gap_ratio = base.seconds / row.time_limit_s;
      } else {
        double lo = 1.0;
        double hi = row.raw_gap_ratio > 1.2
                        ? std::min(512.0, row.raw_gap_ratio * 1.5)
                        : 2.0;
        bool found = false;
        while (hi <= 4096.0) {
          FullBossSimTrial t =
              RunFullBossSim(probe, spec.key, diff_idx, phase_hp, hi);
          if (t.won) {
            found = true;
            break;
          }
          lo = hi;
          hi *= 2.0;
        }
        if (found) {
          for (int iter = 0; iter < 10; ++iter) {
            const double mid = 0.5 * (lo + hi);
            FullBossSimTrial t =
                RunFullBossSim(probe, spec.key, diff_idx, phase_hp, mid);
            if (t.won) {
              hi = mid;
            } else {
              lo = mid;
            }
          }
          row.sim_exact_gap_ratio = hi;
        } else {
          row.sim_exact_gap_ratio = 9999.0;
        }
      }
      if (row.raw_gap_ratio > 0.0 && row.sim_exact_gap_ratio > 0.0) {
        row.mechanics_tax_ratio = row.sim_exact_gap_ratio / row.raw_gap_ratio;
      }
    }

    // Classify primary blocking gate(s).
    if (row.cleared_so_far) {
      row.blocking_gate = "cleared";
    } else if (!row.entry_ok) {
      row.blocking_gate = "entry_level";
    } else if (row.sim_won && row.attempts_so_far == 0) {
      row.blocking_gate = "never_attempted";
    } else if (row.sim_won) {
      row.blocking_gate = "not_retried_or_walkout";
    } else {
      std::vector<std::string> gates;
      if (row.attempts_so_far == 0) {
        gates.push_back("never_attempted");
      }
      if (row.force_mult_min < 0.999) {
        gates.push_back("force");
      }
      if (row.level_mult_min < 1.099) {
        gates.push_back("level");
      }
      if (row.raw_gap_if_full_force > 1.0 || row.sim_exact_gap_ratio > 1.0 ||
          row.raw_gap_ratio > 1.0 || row.raw_gap_ratio < 0.0) {
        gates.push_back("damage");
      }
      row.blocking_gate = gates.empty() ? "unknown" : absl::StrJoin(gates, "+");
    }
  });
  return rows;
}

void RecordBaselineTick(Session& run, bool force_end = false) {
  if (run.baseline_catalogs == nullptr) {
    return;
  }
  BaselineData& bd = run.climb.baseline;
  const GameState& state = run.state;
  const CharacterInstance& character = state.character;
  const double cur_day = run.seconds / kDaySeconds;

  // Track exact first moment the Equip tab hits capacity.
  if (bd.bag_first_full_day < 0.0 &&
      character.inventory().size() >= kTabCapacity) {
    bd.bag_first_full_day = cur_day;
    bd.bag_first_full_level = character.proto().level();
    int bank_used = 0;
    CountInventoryAndBank(state, nullptr, nullptr, &bd.bag_first_full_traces,
                          &bd.bag_first_full_symbols, &bank_used);
    bd.bag_first_full_boss_cp =
        CharacterCombatPower(character, state.skills, Activity::kBossing);
  }

  // Track peak bossing CombatPower across the run.
  const int64_t bcp =
      CharacterCombatPower(character, state.skills, Activity::kBossing);
  if (bcp > bd.peak.boss_cp) {
    bd.peak.recorded = true;
    bd.peak.boss_cp = bcp;
    bd.peak.exact_day = cur_day;
    bd.peak.proto = character.ToProto();
    bd.peak.alts = run.alts;
    bd.peak.legion_mules = run.legion_mules;
    bd.peak.legion = character.legion();
    bd.peak.noblesse_sp_earned = character.noblesse_sp_earned();
    bd.peak.account_max_level = character.account_max_level();
    bd.peak.boss_logs = run.climb.bosses;
    std::map<std::string, int> spares;
    bd.peak.summary = CaptureSnapSummary(run, "peak", &spares);
    bd.peak.gear = CaptureGearRows(run, "peak", spares);
  }

  // Daily time series.
  while (run.seconds >=
         static_cast<double>(bd.daily.size() + 1) * kDaySeconds) {
    bd.daily.push_back(
        CaptureDailyRow(run, static_cast<int>(bd.daily.size()) + 1));
  }
  if (force_end) {
    const int target_days =
        static_cast<int>(std::round(absl::GetFlag(FLAGS_total_days)));
    if (target_days > 0 && static_cast<int>(bd.daily.size()) < target_days &&
        cur_day >= target_days - 0.5) {
      bd.daily.push_back(CaptureDailyRow(run, target_days));
    }
  }

  // Scheduled snapshots.
  while (run.baseline_next_snap < run.baseline_snap_days.size()) {
    const int target_day = run.baseline_snap_days[run.baseline_next_snap];
    if (!force_end &&
        run.seconds < static_cast<double>(target_day) * kDaySeconds) {
      break;
    }
    if (force_end && cur_day + 0.5 < static_cast<double>(target_day)) {
      break;
    }
    const std::string label = absl::StrCat("d", target_day);
    std::map<std::string, int> spares;
    bd.summaries.push_back(CaptureSnapSummary(run, label, &spares));
    std::vector<BaselineGearRow> g = CaptureGearRows(run, label, spares);
    bd.gear.insert(bd.gear.end(), std::make_move_iterator(g.begin()),
                   std::make_move_iterator(g.end()));
    const bool full_sim = run.baseline_gap_days.count(target_day) > 0;
    std::vector<BaselineBossGapRow> gaps = EvaluateSnapshotBosses(
        *run.baseline_catalogs, character.ToProto(), run.alts, run.legion_mules,
        character.legion(), character.noblesse_sp_earned(),
        character.account_max_level(), bcp, run.climb.bosses, label, cur_day,
        full_sim);
    bd.boss_gaps.insert(bd.boss_gaps.end(),
                        std::make_move_iterator(gaps.begin()),
                        std::make_move_iterator(gaps.end()));
    ++run.baseline_next_snap;
  }

  // At run end, also append the peak-CP snapshot + boss gaps.
  if (force_end && bd.peak.recorded) {
    bd.summaries.push_back(bd.peak.summary);
    bd.gear.insert(bd.gear.end(), bd.peak.gear.begin(), bd.peak.gear.end());
    std::vector<BaselineBossGapRow> gaps = EvaluateSnapshotBosses(
        *run.baseline_catalogs, bd.peak.proto, bd.peak.alts,
        bd.peak.legion_mules, bd.peak.legion, bd.peak.noblesse_sp_earned,
        bd.peak.account_max_level, bd.peak.boss_cp, bd.peak.boss_logs, "peak",
        bd.peak.exact_day, /*run_full_sim=*/true);
    bd.boss_gaps.insert(bd.boss_gaps.end(),
                        std::make_move_iterator(gaps.begin()),
                        std::make_move_iterator(gaps.end()));
  }
}

void ClimbToCap(Session& run) {
  double give_up = GiveUpAt();
  run.horizon = give_up;
  ClimbCursor cursor;
  BeginClimb(run, cursor);
  CombatParams params = ComputeCombatParams(run.state);
  while (cursor.level < run.stop_level && run.seconds < give_up) {
    NoteCheckpoint(run, cursor);
    Yield yield = MeasureYield(run.state, params, run.window, run.step);
    if (yield.died || yield.exp_per_second <= 0.0) {
      // No map they can survive, or nothing to earn on it. Pick a map again,
      // and if there's still none, let the give-up clock end the run rather
      // than spinning.
      PickMap(run.state, run.maps, run.window, run.step,
              run.shopper.power_per_meso(), run.shopper.yardstick());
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
    double to_level = (ExpToNextLevel(cursor.level) - proto.exp()) /
                      (yield.exp_per_second * std::max(1, run.econ.exp_mult));
    double horizon = std::min(std::max(to_level, run.step),
                              std::max(run.next_look - run.seconds, run.step));
    horizon = std::min(horizon, give_up - run.seconds);
    EarnOver(run, params, yield, horizon, cursor);

    int reached = run.state.character.proto().level();
    bool levelled = reached != cursor.level;
    bool watching = absl::GetFlag(FLAGS_attention) <= 0.0;
    bool looked = false;
    if (watching ? levelled : run.seconds >= run.next_look) {
      if (!watching) {
        run.next_look =
            NextLook(run.seconds, reached, &run.looks_left, run.rng);
      }
      TakeLook(run, params, yield);
      if (absl::GetFlag(FLAGS_fid_daily_exp)) {
        reached = run.state.character.proto().level();
        levelled = reached != cursor.level;
      }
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
      PickMap(run.state, run.maps, run.window, run.step,
              run.shopper.power_per_meso(), run.shopper.yardstick(),
              &run.mapped.ranked, /*full=*/false);
    }
    if (looked) {
      params = ComputeCombatParams(run.state);
      cursor.stint.map = run.state.current_map;
      cursor.stint.weapon = HeldWeaponName(run.state.character);
    }
    RecordBaselineTick(run);
  }
}

// The endgame's look, replacing the climb's. The Etc tab is sold off first, as
// in the climb's Retool: it holds 128 stacks, and twenty days of drops fill it.
void RestockAtCap(Session& run, const CombatParams& params,
                  const Yield& yield) {
  const int64_t etc = SellDrops(run.state.character);
  run.climb.ledger.etc_sales +=
      etc + ApplyMesoBonus(run.state.character, run.econ, run.climb.econ, etc);
  TopUpUnlimitedMeso(run.state.character, run.econ, run.climb.econ);
  if (Policy().fix_bag_overflow) {
    CollectSymbols(run.state.character);
  }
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
  TopUpUnlimitedMeso(run.state.character, run.econ, run.climb.econ);
  int64_t before_shelf = run.state.character.meso();
  Outfit(run.state, /*budget=*/true);
  run.climb.ledger.gear_bought +=
      std::max<int64_t>(0, before_shelf - run.state.character.meso());
  WearSkillRings(
      run.state, [&run](GameState& inner) { return run.shopper.Power(inner); },
      &run.ring_memo);
  if (Policy().boss_tracking) {
    if (!(PlanKeyFor(run.state) == run.planned)) {
      int64_t points = run.state.character.v_points();
      ReplanBook(run.state, run.shopper, run.toggles, run.matrix);
      run.climb.ledger.v_points_spent +=
          points - run.state.character.v_points();
      run.planned = PlanKeyFor(run.state);
    }
    SpendSolErda(run.state, run.shopper, run.matrix, run.climb.ledger);
  } else if (run.econ.exp_mult > 1) {
    SpendSolErda(run.state, run.shopper, run.matrix, run.climb.ledger);
  }
  // Before the shopper, so a trace doesn't take a slot one of them would fill.
  run.climb.ledger.dropped_scrolls += UseDroppedScrolls(run.state);
  TopUpUnlimitedMeso(run.state.character, run.econ, run.climb.econ);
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
    for (std::pair<const std::string, FightState>& entry : run.fights) {
      entry.second.lost = false;
    }
  }
  ApplyMesoBonus(run.state.character, run.econ, run.climb.econ,
                 pass_spend.sold);
  TopUpUnlimitedMeso(run.state.character, run.econ, run.climb.econ);
  if (Policy().fix_bag_overflow &&
      DailiesAvailable(run.state.character.DailiesClaimedAt(),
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
  if (power >= run.mapped.power * kRemeasureGrowth) {
    run.mapped.power = power;
    PickMoneyMap(run.state, run.maps, run.window, run.step,
                 run.shopper.power_per_meso(), run.shopper.yardstick());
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
  double total = absl::GetFlag(FLAGS_total_days);
  double horizon =
      total > 0.0 ? total * kDaySeconds
                  : began + absl::GetFlag(FLAGS_endgame_days) * kDaySeconds;
  // The endgame's end is the run's end. The climb was weighing permanent
  // purchases against a give-up clock nobody reaches.
  run.horizon = horizon;
  int level = run.state.character.proto().level();
  int64_t earned_at_cap = run.purse.earned;
  int64_t spent_at_cap = run.purse.spent;

  PickMoneyMap(run.state, run.maps, run.window, run.step,
               run.shopper.power_per_meso(), run.shopper.yardstick());
  run.climb.money_map = run.state.current_map;
  CombatParams params = ComputeCombatParams(run.state);
  // Looks come on the climb's schedule for the cap's level: a player at the cap
  // opens the game no more often than one grinding toward it.
  std::vector<double> carry;
  while (run.seconds < horizon) {
    Yield yield = MeasureYield(run.state, params, run.window, run.step);
    if (yield.died) {
      PickMoneyMap(run.state, run.maps, run.window, run.step,
                   run.shopper.power_per_meso(), run.shopper.yardstick());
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
    jump = std::max(jump, run.step);
    double farmed = PayAltDebt(run, jump);
    std::vector<int64_t> kills = KillsOver(yield, farmed, &carry);
    const RewardTally tally = AwardCombatRewards(run.state, params, kills);
    ApplyCombatBonuses(run, tally);
    TopUpUnlimitedMeso(run.state.character, run.econ, run.climb.econ);
    DrinkBuffs(run.state, farmed, &run.climb.ledger.buffs);
    run.purse.Note(run.state.character);
    run.seconds += jump;
    NoteFarmed(run, farmed);
    bool fought = false;
    if (Policy().boss_tracking) {
      if (run.seconds >= run.next_look) {
        run.next_look = NextLook(run.seconds, level, &run.looks_left, run.rng);
        RestockAtCap(run, params, yield);
        fought = true;
      }
      if (TakeOnBosses(run, level, /*levelled=*/false)) {
        fought = true;
      }
    } else {
      fought = TakeOnBosses(run, level, /*levelled=*/false);
      if (run.seconds >= run.next_look) {
        run.next_look = NextLook(run.seconds, level, &run.looks_left, run.rng);
        RestockAtCap(run, params, yield);
        fought = true;
      }
    }
    if (fought) {
      params = ComputeCombatParams(run.state);
    }
    RecordBaselineTick(run);
  }
  NoteEndgame(run, began, earned_at_cap, spent_at_cap);
}

// Every flag that affects how a character climbs, for the checkpoint's file
// name, so two settings keep two files. Flags that only affect printing or what
// happens after the cap are left out.
std::string ClimbSettings() {
  return absl::StrCat(
      absl::GetFlag(FLAGS_step), ";", absl::GetFlag(FLAGS_settle_beats), ";",
      absl::GetFlag(FLAGS_measure_seconds), ";",
      absl::GetFlag(FLAGS_give_up_hours), ";", absl::GetFlag(FLAGS_total_days),
      ";", absl::GetFlag(FLAGS_star_ceiling), ";",
      absl::GetFlag(FLAGS_scroll_rate), ";", absl::GetFlag(FLAGS_clean_slates),
      ";", absl::GetFlag(FLAGS_hold_dropped_scrolls), ";",
      absl::GetFlag(FLAGS_cubes), ";", absl::GetFlag(FLAGS_dailies), ";",
      absl::GetFlag(FLAGS_exact), ";", absl::GetFlag(FLAGS_attention), ";",
      absl::GetFlag(FLAGS_ability_rank), ";",
      absl::GetFlag(FLAGS_checkpoint_at), ";",
      absl::GetFlag(FLAGS_fix_bag_overflow), ";",
      absl::GetFlag(FLAGS_fix_accessory_overwrite), ";",
      absl::GetFlag(FLAGS_fix_frenzy_purchase), ";",
      absl::GetFlag(FLAGS_policy_smart_equip), ";",
      absl::GetFlag(FLAGS_policy_safe_stars), ";",
      absl::GetFlag(FLAGS_policy_sacred_force), ";",
      absl::GetFlag(FLAGS_policy_hexa_ia_legion), ";",
      absl::GetFlag(FLAGS_policy_unblock_23star), ";",
      absl::GetFlag(FLAGS_policy_familiar_guard), ";",
      absl::GetFlag(FLAGS_policy_roi_budget), ";",
      absl::GetFlag(FLAGS_policy_boss_tracking), ";",
      absl::GetFlag(FLAGS_policy_endgame_tuning), ";",
      absl::GetFlag(FLAGS_econ_meso_mult), ";",
      absl::GetFlag(FLAGS_econ_unlimited_meso), ";",
      absl::GetFlag(FLAGS_econ_max_rolls_per_offer), ";",
      absl::GetFlag(FLAGS_econ_free_star_replacement), ";",
      absl::GetFlag(FLAGS_econ_grandis_currency), ";",
      absl::GetFlag(FLAGS_econ_bellona_currency_rolls), ";",
      absl::GetFlag(FLAGS_econ_boss_drop_mult), ";",
      absl::GetFlag(FLAGS_econ_boss_clears_per_day), ";",
      absl::GetFlag(FLAGS_econ_symbol_daily_mult), ";",
      absl::GetFlag(FLAGS_econ_full_sacred_shares), ";",
      absl::GetFlag(FLAGS_econ_max_symbols), ";",
      absl::GetFlag(FLAGS_econ_hexa_mult), ";",
      absl::GetFlag(FLAGS_econ_exp_mult), ";",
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

// Plays the character forward to the level cap, or until the give-up clock runs
// out.
// Slots where `preset` wears its own piece rather than the boss preset's.
int OwnPieces(const CharacterInstance& character, StatPreset preset) {
  int own = 0;
  for (int slot = EquipSlot_MIN; slot <= EquipSlot_MAX; ++slot) {
    if (!EquipSlot_IsValid(slot)) {
      continue;
    }
    const EquipInstance* worn =
        character.WornAt(preset, static_cast<EquipSlot>(slot));
    if (worn != nullptr &&
        worn != character.WornAt(kBossGear, static_cast<EquipSlot>(slot))) {
      ++own;
    }
  }
  return own;
}

// Every stat --stats_out writes for one run. Times are in days of playtime.
void AddSpendStats(RunStats& stats, const Climb& climb) {
  const Ledger& ledger = climb.ledger;
  const GearSpend& gear = ledger.gear;
  stats.Add("meso/earned", static_cast<double>(climb.endgame_earned_total));
  stats.Add("meso/held", static_cast<double>(climb.meso_held));
  for (int day : {1, 3, 7, 14, 30, 60, 90, 120}) {
    if (day <= static_cast<int>(climb.earned_by_day.size())) {
      stats.Add(absl::StrCat("meso/earned_by_day_", day),
                static_cast<double>(climb.earned_by_day[day - 1]));
    }
  }
  for (int day : {90, 135, 180, 270, 365}) {
    if (day <= static_cast<int>(climb.energy_by_day.size())) {
      stats.Add(absl::StrCat("sol_erda/energy_by_day_", day),
                static_cast<double>(climb.energy_by_day[day - 1]));
      stats.Add(absl::StrCat("sol_erda/fragments_by_day_", day),
                static_cast<double>(climb.fragments_by_day[day - 1]));
      stats.Add(absl::StrCat("sol_erda/energy_spent_by_day_", day),
                static_cast<double>(climb.energy_spent_by_day[day - 1]));
      stats.Add(absl::StrCat("sol_erda/fragments_spent_by_day_", day),
                static_cast<double>(climb.fragments_spent_by_day[day - 1]));
      stats.Add(absl::StrCat("level/by_day_", day),
                climb.level_by_day[day - 1]);
    }
  }
  stats.Add("meso/etc_sales", static_cast<double>(ledger.etc_sales));
  stats.Add("meso/boss_clears", static_cast<double>(ledger.boss_clears));
  stats.Add("meso/alts_kept", static_cast<double>(ledger.alt_meso));
  stats.Add("spent/shop_gear", static_cast<double>(ledger.gear_bought));
  stats.Add("spent/scrolls", static_cast<double>(gear.scrolls));
  stats.Add("spent/stars", static_cast<double>(gear.stars));
  stats.Add("spent/cubes", static_cast<double>(gear.cubes));
  stats.Add("spent/flames", static_cast<double>(gear.flames));
  stats.Add("spent/symbols", static_cast<double>(gear.symbols));
  stats.Add("spent/replacements", static_cast<double>(gear.replacements));
  stats.Add("spent/farm_copies", static_cast<double>(gear.copies));
  stats.Add("spent/buff_rent", static_cast<double>(ledger.buffs.drained));
  stats.Add("spent/buff_unlocks", static_cast<double>(ledger.buffs.bought));
  stats.Add("spent/familiars", static_cast<double>(ledger.familiars.meso));
}

void AddUpgradeStats(RunStats& stats, const Climb& climb) {
  const Ledger& ledger = climb.ledger;
  const GearSpend& gear = ledger.gear;
  const char* const cube_names[] = {"red", "black", "green", "white"};
  for (std::size_t i = 0; i < std::size(kCubes); ++i) {
    const char* name = cube_names[static_cast<int>(kCubes[i].type)];
    stats.Add(absl::StrCat("cubes_bought/", name), gear.bought_by_cube[i]);
    stats.Add(absl::StrCat("cubes_kept/", name), gear.kept_by_cube[i]);
  }
  stats.Add("cubes_bought/farm_pieces", gear.farm_cubes_bought);
  for (std::size_t i = 0; i < std::size(kFlames); ++i) {
    std::string name = absl::AsciiStrToLower(FlameName(kFlames[i].type));
    stats.Add(absl::StrCat("flames_bought/", name), gear.bought_by_flame[i]);
    stats.Add(absl::StrCat("flames_kept/", name), gear.kept_by_flame[i]);
  }
  stats.Add("stars/attempts", gear.star_attempts);
  stats.Add("stars/passes",
            gear.star_attempts - gear.star_fails - gear.star_destroys);
  stats.Add("stars/fails", gear.star_fails);
  stats.Add("stars/booms", gear.star_destroys);
  stats.Add("stars/gained", gear.stars_gained);
  stats.Add("stars/worn_mean",
            climb.endgame_pieces == 0
                ? 0.0
                : static_cast<double>(climb.endgame_stars_worn) /
                      climb.endgame_pieces);
  stats.Add("scrolls/slots_filled", gear.slots_filled);
  stats.Add("scrolls/dropped_used", ledger.dropped_scrolls);
  stats.Add("boxes_opened", ledger.boxes_opened);
  stats.Add("symbol_levels", gear.symbol_levels);
  stats.Add("souls", gear.souls);
  stats.Add("familiars/levels", ledger.familiars.levels);
  stats.Add("familiars/cubes", ledger.familiars.cubes);
}

void AddAltStats(RunStats& stats, const Climb& climb) {
  double alt_seconds = 0.0;
  std::map<Job, int> alt_levels;
  for (const AltBought& alt : climb.alts) {
    alt_seconds += alt.seconds;
    alt_levels[alt.line] = std::max(alt_levels[alt.line], alt.level);
  }
  int levels = 0;
  int rungs = 0;
  for (const auto& [line, level] : alt_levels) {
    levels += level;
    rungs += LinkRungsFor(level);
  }
  stats.Add("alts/created", static_cast<double>(alt_levels.size()));
  stats.Add("alts/levels", levels);
  stats.Add("alts/link_rungs", rungs);
  stats.Add("alts/farming_days", alt_seconds / kDaySeconds);
}

void AddHyperStats(RunStats& stats, const CharacterInstance& character) {
  for (int field = HyperStatField_MIN; field <= HyperStatField_MAX; ++field) {
    if (!HyperStatField_IsValid(field) ||
        field == HYPER_STAT_FIELD_UNSPECIFIED) {
      continue;
    }
    std::string name = absl::AsciiStrToLower(
        HyperStatField_Name(field).substr(sizeof("HYPER_STAT_FIELD_") - 1));
    for (const auto& [label, preset] :
         {std::pair<const char*, StatPreset>{"farm", kFarmGear},
          {"boss", kBossGear}}) {
      stats.Add(
          absl::StrCat("hyper_", label, "/", name),
          HyperStatLevel(PresetOf(character.proto().hyper_stats(), preset),
                         static_cast<HyperStatField>(field)));
    }
  }
}

void AddWhereStats(RunStats& stats, const Climb& climb,
                   const Catalogs& catalogs) {
  for (const auto& [name, at] : climb.buff_bought_at) {
    stats.Add(absl::StrCat("buff_bought_day/", name), at / kDaySeconds);
  }
  // Maps passed through in a few hours are the climb's stepping stones, noise
  // beside the ones it settles on.
  for (const auto& [key, seconds] : climb.map_seconds) {
    if (seconds < kDaySeconds / 2.0) {
      continue;
    }
    auto map = catalogs.maps.find(key);
    stats.Add(
        absl::StrCat("map_days/",
                     map == catalogs.maps.end() ? key : map->second.name()),
        seconds / kDaySeconds);
  }
  stats.Add("maps_farmed", static_cast<double>(climb.map_seconds.size()));
  for (const auto& [key, log] : climb.bosses) {
    stats.Add(absl::StrCat("boss_attempts/", log.label), log.attempts);
    stats.Add(absl::StrCat("boss_clears/", log.label), log.clears);
    if (AnyFidelityFlagEnabled() || AnyEconStatsEnabled()) {
      stats.Add(absl::StrCat("boss_best_done/", log.label), log.best_done);
    }
    if (log.first_clear_seconds >= 0.0) {
      stats.Add(absl::StrCat("boss_first_clear_day/", log.label),
                log.first_clear_seconds / kDaySeconds);
      stats.Add(absl::StrCat("boss_first_clear_level/", log.label),
                log.first_clear_level);
    }
  }
}

RunStats StatsOf(const Catalogs& catalogs, const Session& run,
                 const Climb& climb) {
  RunStats stats;
  const CharacterInstance& character = run.state.character;
  for (int i = 0; i < kNumMilestones; ++i) {
    if (climb.milestones[i].seconds >= 0.0) {
      stats.Add(absl::StrCat("level_day/", kMilestones[i]),
                climb.milestones[i].seconds / kDaySeconds);
    }
  }
  stats.Add("level", character.proto().level());

  AddSpendStats(stats, climb);
  AddUpgradeStats(stats, climb);

  stats.Add("honor/spent", static_cast<double>(climb.ability_honor_spent));
  stats.Add("honor/held", static_cast<double>(character.honor()));
  stats.Add("v_points/spent", static_cast<double>(climb.ledger.v_points_spent));
  stats.Add("v_points/held", static_cast<double>(character.v_points()));

  AddAltStats(stats, climb);

  stats.Add("gear/farm_own_pieces", OwnPieces(character, kFarmGear));
  stats.Add("gear/drop_own_pieces", OwnPieces(character, kDropGear));
  stats.Add("gear/farm_splits", climb.ledger.gear.farm_splits);
  stats.Add("gear/farm_meso", climb.farm_meso);
  stats.Add("gear/farm_drop", climb.farm_drop);
  stats.Add("gear/boss_drop", climb.loot_drop);

  AddHyperStats(stats, character);
  AddWhereStats(stats, climb, catalogs);

  if (AnyEconStatsEnabled()) {
    const EconMetrics& m = climb.econ;
    const GearSpend& g = climb.ledger.gear;
    stats.Add("econ/meso_bonus_added", static_cast<double>(m.meso_bonus_added));
    stats.Add("econ/meso_unlimited_refilled",
              static_cast<double>(m.meso_unlimited_refilled +
                                  g.unlimited_meso_refilled));
    stats.Add("econ/meso_refused_offers", g.meso_refused_offers);
    stats.Add("econ/free_replacements", g.free_replacements);
    stats.Add("econ/free_replacements_no_spare", g.free_replacements_no_spare);
    stats.Add("econ/free_replacements_bag_full", g.free_replacements_bag_full);
    stats.Add("econ/roll_cap_hits", g.roll_cap_hits);
    stats.Add("econ/weapon_star_stops_no_spare", g.weapon_star_stops_no_spare);
    stats.Add("econ/booms_unrecovered_no_spare", g.booms_unrecovered_no_spare);
    stats.Add("econ/booms_unrecovered_bag_full", g.booms_unrecovered_bag_full);
    stats.Add("econ/hexa_energy_bonus",
              static_cast<double>(m.hexa_energy_bonus));
    stats.Add("econ/hexa_fragments_bonus",
              static_cast<double>(m.hexa_fragments_bonus));
    stats.Add("econ/symbol_copies_claimed",
              static_cast<double>(m.symbol_copies_claimed));
    stats.Add("econ/boss_clears_total",
              static_cast<double>(m.boss_clears_total));
    stats.Add("econ/boss_time_days", m.boss_time_seconds / kDaySeconds);
    stats.Add("econ/boss_items_dropped",
              static_cast<double>(m.boss_items_dropped));
    for (const auto& [k, v] : m.grandis_dropped) {
      stats.Add(absl::StrCat("econ/grandis_dropped/", k),
                static_cast<double>(v));
    }
    stats.Add("econ/power_now_max", m.power_now_max);
    stats.Add("econ/boss_cp_max", static_cast<double>(m.peak_boss_cp));
    stats.Add("econ/boss_cp_max_day", m.peak_boss_cp_day);
    stats.Add("econ/bag_first_full_day", m.bag_first_full_day);
    stats.Add("econ/days_bag_full", m.days_bag_full);
    stats.Add("econ/days_bag_full_120", m.days_bag_full_120);
    stats.Add("econ/daily_symbols_blocked_bag_full",
              m.daily_symbols_blocked_bag_full);
    stats.Add("econ/hexa_maxed_day", m.hexa_maxed_day);
    stats.Add("econ/v_points_capped_hits", m.v_points_capped_hits);
    stats.Add("econ/familiar_exp_capped_hits", m.familiar_exp_capped_hits);
    stats.Add("econ/days_wanted_unaffordable", m.days_wanted_unaffordable);
    stats.Add("econ/days_wanted_unaffordable_120",
              m.days_wanted_unaffordable_120);
    stats.Add("econ/days_no_offer_with_meso", m.days_no_offer_with_meso);
    stats.Add("econ/days_no_offer_with_meso_120",
              m.days_no_offer_with_meso_120);
    stats.Add("econ/days_no_offer_ge1b_120", m.days_no_offer_ge1b_120);
    stats.Add("econ/days_no_offer_ge10b_120", m.days_no_offer_ge10b_120);
    stats.Add("econ/days_no_offer_ge100b_120", m.days_no_offer_ge100b_120);
    stats.Add("econ/days_held_gt_1d_120", m.days_held_gt_1d_120);
    stats.Add("econ/days_held_gt_7d_120", m.days_held_gt_7d_120);
    stats.Add("econ/days_held_gt_30d_120", m.days_held_gt_30d_120);
    stats.Add("econ/days_zero_spend_120", m.days_zero_spend_120);
    stats.Add("econ/days_with_waiting_trace", m.days_with_waiting_trace);
    stats.Add("econ/days_with_waiting_trace_120",
              m.days_with_waiting_trace_120);
    stats.Add("econ/slot_days_waiting_trace_120",
              m.slot_days_waiting_trace_120);
    stats.Add("econ/star_slot_days_blocked_no_spare",
              m.star_slot_days_blocked_no_spare);
    stats.Add("econ/star_slot_days_blocked_no_spare_120",
              m.star_slot_days_blocked_no_spare_120);
    stats.Add("econ/star_slot_days_capped_no_spare",
              m.star_slot_days_capped_no_spare);
    stats.Add("econ/star_slot_days_capped_no_spare_120",
              m.star_slot_days_capped_no_spare_120);
    stats.Add("econ/star_slot_days_penalized_no_spare_120",
              m.star_slot_days_penalized_no_spare_120);
    stats.Add("econ/star_slot_days_blocked_by_meso_120",
              m.star_slot_days_blocked_by_meso_120);
    for (const DayPowerSnap& s : m.day_snaps) {
      stats.Add(absl::StrCat("power/boss_cp_day_", s.day),
                static_cast<double>(s.boss_cp));
      stats.Add(absl::StrCat("power/gms_cp_day_", s.day),
                static_cast<double>(s.gms_cp));
      stats.Add(absl::StrCat("power/dpm_chaos_kalos_day_", s.day),
                s.dpm_chaos_kalos);
      stats.Add(absl::StrCat("meso/held_day_", s.day),
                static_cast<double>(s.meso_held));
      if (s.day != 120) {
        stats.Add(absl::StrCat("meso/earned_by_day_", s.day),
                  static_cast<double>(s.meso_earned));
      }
      stats.Add(absl::StrCat("stars/mean_day_", s.day), s.stars_mean);
      stats.Add(absl::StrCat("force/arcane_day_", s.day), s.arcane_force);
      stats.Add(absl::StrCat("force/sacred_day_", s.day), s.sacred_power);
      if (s.day == 120) {
        stats.Add("level/by_day_120", s.level);
      }
    }
    const std::pair<const char*, const char*> targets[] = {
        {"kalos", "Chaos"},          {"kaling", "Hard"},
        {"first_adversary", "Hard"}, {"seren", "Extreme"},
        {"black_mage", "Extreme"},   {"bellona", "Normal"},
        {"kalos", "Normal"},         {"kaling", "Normal"},
    };
    for (const auto& [bkey, dname] : targets) {
      double req = 0.0;
      const double dpm = MeasureLiveBossDpm(run.state, bkey, dname, &req);
      stats.Add(absl::StrCat("dpm_end/", bkey, "_", dname), dpm);
      stats.Add(absl::StrCat("dpm_end_req/", bkey, "_", dname), req);
    }
    int boss_pieces = 0;
    int boss_stars = 0;
    int boss_min = 99;
    int boss_max = 0;
    int ge_17 = 0;
    int ge_22 = 0;
    int arcane_sum = 0;
    int sacred_sum = 0;
    int eternal_worn = 0;
    int pitched_worn = 0;
    for (const auto& [slot, item] : character.equipped(kBossGear)) {
      if (IsArcaneSymbol(item->prototype())) {
        arcane_sum += SymbolLevel(item->equip_state());
        continue;
      }
      if (IsSacredSymbol(item->prototype())) {
        if (!IsGrandSacredSymbol(item->prototype())) {
          sacred_sum += SymbolLevel(item->equip_state());
        }
        continue;
      }
      const std::string set_label = SetLabelOf(run.state, item->prototype());
      if (set_label == "Eternal") {
        ++eternal_worn;
      } else if (set_label == "Pitched") {
        ++pitched_worn;
      }
      if (Supports(item->prototype(), UPGRADE_STAR_FORCE) &&
          item->max_stars() > 0) {
        ++boss_pieces;
        const int st = item->stars();
        boss_stars += st;
        boss_min = std::min(boss_min, st);
        boss_max = std::max(boss_max, st);
        ge_17 += st >= 17 ? 1 : 0;
        ge_22 += st >= 22 ? 1 : 0;
        stats.Add(
            absl::StrCat("stars/slot_",
                         WithoutPrefix(EquipSlot_Name(slot), "EQUIP_SLOT_")),
            st);
      }
    }
    stats.Add("stars/boss_worn_count", boss_pieces);
    stats.Add(
        "stars/boss_mean",
        boss_pieces == 0 ? 0.0 : static_cast<double>(boss_stars) / boss_pieces);
    stats.Add("stars/boss_min", boss_pieces == 0 ? 0 : boss_min);
    stats.Add("stars/boss_max", boss_max);
    stats.Add("stars/count_ge_17", ge_17);
    stats.Add("stars/count_ge_22", ge_22);
    stats.Add("stars/eternal_worn", eternal_worn);
    stats.Add("stars/pitched_worn", pitched_worn);
    stats.Add("stars/waiting_traces", run.shopper.waiting_count());
    stats.Add("stars/waiting_traces_with_spare",
              run.shopper.waiting_with_spare_count(run.state));
    stats.Add("econ/symbols_arcane_sum", arcane_sum);
    stats.Add("econ/symbols_sacred_sum", sacred_sum);
    stats.Add("level/end", character.proto().level());
    stats.Add("bag/equip_used", character.inventory().size());
    int bank_used = 0;
    for (int page = 0; page < kBankPages; ++page) {
      bank_used += run.state.account.bank().page(page).size();
    }
    stats.Add("bag/bank_used", bank_used);
    int hexa_sum = 0;
    int hexa_max = 0;
    for (const auto& [skey, skill] : run.state.skills) {
      if (skill.hexa_node() != HEXA_NODE_KIND_UNSPECIFIED &&
          character.HasBookFor(skill)) {
        hexa_sum += character.skill_level(skill);
        hexa_max +=
            std::min(skill.max_level(), MaxHexaNodeLevel(skill.hexa_node()));
      }
    }
    stats.Add("hexa/nodes_sum", hexa_sum);
    stats.Add("hexa/nodes_max", hexa_max);
    int hexa_stat_sum = 0;
    for (const HexaStatNode& node : character.hexa_stats().nodes()) {
      hexa_stat_sum +=
          node.primary_level() + node.first_level() + node.second_level();
    }
    stats.Add("hexa/stat_levels_sum", hexa_stat_sum);
  }
  // Live-character day-365 telemetry (with Legion & links still attached,
  // avoiding the RestoreFrom drop in FinalDpm/PrintCharacterSheet). Emitted
  // only when at least one --fid_* switch is enabled so default output stays
  // byte-identical to master.
  if (AnyFidelityFlagEnabled()) {
    const Character& proto = character.proto();
    const DerivedStats boss_d = DerivedStatsFor(character, run.state.skills, {},
                                                {}, Activity::kBossing);
    const int64_t boss_cp = CombatPower(
        OffenseStatsFor(proto.job(), proto.level(), proto.allocated_stats(),
                        TotalEquipStats(character, boss_d),
                        character.weapon_type(), /*attack_skill=*/nullptr,
                        /*attack_level=*/0, PassiveOffenseFor(boss_d)),
        /*vs_boss=*/true);
    stats.Add("fid/boss_cp", static_cast<double>(boss_cp));
    stats.Add("fid/sacred_power",
              static_cast<double>(character.sacred_power(Activity::kBossing)));
    stats.Add("fid/bag_size",
              static_cast<double>(character.inventory().size()));
    stats.Add("fid/bag_cap", static_cast<double>(character.inventory().size() +
                                                 character.inventory().room()));
    stats.Add("fid/boss_sol_erda_edits",
              static_cast<double>(climb.fid_boss_sol_erda_edits));
    stats.Add("fid/boss_minor_edits",
              static_cast<double>(climb.fid_boss_minor_edits));
    stats.Add("fid/wap_meso_fixed",
              GetFidelityConfig().fix_wap_meso ? 1.0 : 0.0);
    stats.Add("fid/equip_drop_cap",
              GetFidelityConfig().equip_drop_cap ? 1.0 : 0.0);
    stats.Add("fid/heroic_fd_pct", GetFidelityConfig().heroic_fd
                                       ? HeroicFinalDamage(proto.level())
                                       : 0.0);
    stats.Add("fid/emblem_no_boss",
              GetFidelityConfig().emblem_no_boss ? 1.0 : 0.0);
    stats.Add("fid/daily_exp_total",
              static_cast<double>(climb.fid_daily_exp_total));
    stats.Add("fid/daily_exp_days",
              static_cast<double>(climb.fid_daily_exp_days));
    stats.Add("fid/exp_level_mult",
              GetFidelityConfig().exp_level_mult ? 1.0 : 0.0);
    stats.Add("fid/eternal_extra_htbs",
              static_cast<double>(climb.fid_eternal.total_htbs));
    stats.Add("fid/eternal_extra_sgc",
              static_cast<double>(climb.fid_eternal.total_sgc));
    stats.Add("fid/eternal_dropped_full",
              static_cast<double>(climb.fid_eternal_dropped_full));
    stats.Add("fid/eternal_days_malefic",
              static_cast<double>(climb.fid_eternal.days_malefic));
    stats.Add("fid/eternal_days_limbo",
              static_cast<double>(climb.fid_eternal.days_limbo));
    stats.Add("fid/eternal_days_baldrix",
              static_cast<double>(climb.fid_eternal.days_baldrix));
    stats.Add("fid/eternal_days_jupiter",
              static_cast<double>(climb.fid_eternal.days_jupiter));
    stats.Add("fid/trace_pts_earned", climb.fid_trace.trace_points_earned);
    stats.Add("fid/trace_pts_left", climb.fid_trace.trace_points);
    stats.Add("fid/trace_restored_core",
              static_cast<double>(climb.fid_trace.restored_core));
    stats.Add("fid/trace_restored_pts",
              static_cast<double>(climb.fid_trace.restored_pts));
    stats.Add("fid/trace_restored_eternal",
              static_cast<double>(climb.fid_trace.restored_eternal));
    stats.Add("fid/trace_restored_pitched",
              static_cast<double>(climb.fid_trace.restored_pitched));
    stats.Add("fid/trace_restored_arcane",
              static_cast<double>(climb.fid_trace.restored_arcane));
    stats.Add("fid/trace_restored_bag_full",
              static_cast<double>(climb.fid_trace.restored_while_bag_full));
    stats.Add("fid/trace_skipped_bag_blocked",
              static_cast<double>(climb.fid_trace.skipped_bag_blocked));
    const std::pair<const char*, const char*> kTargets[] = {
        {"kalos", "Chaos"},          {"kaling", "Hard"},
        {"first_adversary", "Hard"}, {"seren", "Extreme"},
        {"black_mage", "Extreme"},
    };
    for (const auto& [bkey, dname] : kTargets) {
      auto bit = run.state.bosses.find(bkey);
      if (bit == run.state.bosses.end()) {
        continue;
      }
      for (int di = 0; di < bit->second.difficulties_size(); ++di) {
        const BossDifficulty& diff = bit->second.difficulties(di);
        if (diff.name() != dname) {
          continue;
        }
        const int phase = BossObjectivePhase(run.state.mobs, diff);
        CombatParams bp = ComputeBossParams(run.state, bkey, diff, phase);
        double dpm = 0.0;
        if (bp.active) {
          Sequence seq = MeasureFight(bp, 1200.0);
          if (seq.seconds > 0.0) {
            dpm = seq.damage / seq.seconds * 60.0;
          }
        }
        stats.Add(
            absl::StrCat("fid/target_dpm/", dname, " ", bit->second.name()),
            dpm);
      }
    }
  }
  if (run.power.any() || absl::GetFlag(FLAGS_power_telemetry)) {
    const LegionSummary leg = character.legion_summary();
    stats.Add("power/level", character.proto().level());
    stats.Add("power/legion_level", leg.legion_level);
    stats.Add("power/legion_rank", leg.rank);
    stats.Add("power/legion_points", leg.points);
    stats.Add("power/noblesse_sp_earned", character.noblesse_sp_earned());
    stats.Add("power/sac", character.sacred_power(Activity::kBossing));
    stats.Add("power/af", OwnedArcaneForce(character, run.state.skills,
                                           Activity::kBossing));
    stats.Add("power/cp",
              static_cast<double>(CharacterCombatPower(
                  character, run.state.skills, Activity::kBossing)));
    stats.Add("power/gms_cp",
              static_cast<double>(GmsCharacterCombatPower(
                  character, run.state.skills, Activity::kBossing)));
    stats.Add("power/bag_used", character.inventory().size());
    stats.Add("power/bag_cap", kTabCapacity);
    stats.Add("power/bag_full_day", run.bag_full_day);
    stats.Add("power/peak_cp", static_cast<double>(run.peak_cp));
    stats.Add("power/peak_farm_cp", static_cast<double>(run.peak_farm_cp));
    stats.Add("power/peak_cp_day", run.peak_cp_day);
    const PowerBonus& ab = character.always_power_bonus();
    const PowerBonus& bb = character.boss_power_bonus();
    const PowerBonus& cb = character.consumables_power_bonus();
    const bool oc_on =
        character.ConsumableInEffect(CONSUMABLE_TYPE_OTHER_CONSUMABLES);
    stats.Add("power/always_attack", ab.attack);
    stats.Add("power/always_boss_pct", ab.boss_pct);
    stats.Add("power/always_dmg_pct", ab.damage_pct);
    stats.Add("power/always_cd_pct", ab.crit_dmg);
    stats.Add("power/always_ied_pct", ab.ied);
    stats.Add("power/always_fd_pct", ab.final_dmg_pct);
    stats.Add("power/boss_attack", bb.attack);
    stats.Add("power/boss_att_pct", bb.attack_pct);
    stats.Add("power/boss_boss_pct", bb.boss_pct);
    stats.Add("power/boss_cd_pct", bb.crit_dmg);
    stats.Add("power/boss_ied_pct", bb.ied);
    stats.Add("power/other_consumables_in_effect", oc_on ? 1 : 0);
    stats.Add("power/cons_active_attack", oc_on ? 0 : cb.attack);
    stats.Add("power/exclude_vip", bb.exclude_vip ? 1 : 0);
    for (const auto& [d, v] : run.legion_at_day) {
      stats.Add(absl::StrCat("power/legion_d", d), v);
    }
    for (const auto& [d, v] : run.always_boss_at_day) {
      stats.Add(absl::StrCat("power/always_boss_d", d), v);
    }
    for (const auto& [d, v] : run.boss_att_at_day) {
      stats.Add(absl::StrCat("power/boss_att_d", d), v);
    }
    for (const auto& [d, v] : run.nob_at_day) {
      stats.Add(absl::StrCat("power/nob_d", d), v);
    }
    const std::pair<const char*, const char*> targets[] = {
        {"kalos", "Chaos"},          {"seren", "Extreme"},
        {"black_mage", "Extreme"},   {"kaling", "Hard"},
        {"first_adversary", "Hard"},
    };
    for (const auto& [bkey, bdiff] : targets) {
      auto bit = catalogs.bosses.find(bkey);
      if (bit == catalogs.bosses.end()) {
        continue;
      }
      const int didx = BossDifficultyIndex(bit->second, bdiff);
      if (didx < 0) {
        continue;
      }
      auto lit = climb.bosses.find(FightKey(bkey, didx));
      if (lit != climb.bosses.end()) {
        stats.Add(absl::StrCat("power/boss_best_done_", bkey, "_", bdiff),
                  lit->second.best_done);
      }
      const BossDifficulty& diff = bit->second.difficulties(didx);
      const int phase = BossObjectivePhase(catalogs.mobs, diff);
      CombatParams params = ComputeBossParams(run.state, bkey, diff, phase);
      if (!params.active) {
        continue;
      }
      Sequence played = MeasureFight(params, 1200.0);
      if (played.seconds <= 0.0) {
        continue;
      }
      const int64_t body = BossTotalHp(catalogs.mobs, diff);
      const double asc = MeasureAscents(params, 1200.0, played.damage);
      const double dps =
          WithAscents(played.damage / played.seconds, static_cast<double>(body),
                      asc, diff.time_limit_seconds());
      stats.Add(absl::StrCat("power/dpm_", bkey, "_", bdiff), dps * 60.0);
    }
  }
  return stats;
}

int g_fid_boss_sol_erda_edits = 0;
int g_fid_boss_minor_edits = 0;

Climb Play(const Catalogs& catalogs, Job branch,
           const std::vector<std::string>& maps, unsigned int seed,
           const Checkpointing& saves,
           const std::shared_future<AltLadders>* ladders) {
  GameState state = NewState(catalogs, seed);
  // A plain field rather than a constructor argument, so a sim that fights
  // bosses must opt in. This one runs the dailies.
  const EconConfig econ = EconConfigFromFlags();
  state.bosses = catalogs.bosses;
  state.exp_multiplier = econ.exp_mult;
  ApplyBossEconomy(econ, catalogs.items, state.bosses);
  Climb climb;
  climb.fid_boss_sol_erda_edits = g_fid_boss_sol_erda_edits;
  climb.fid_boss_minor_edits = g_fid_boss_minor_edits;
  if (absl::GetFlag(FLAGS_drop_use)) {
    climb.drop_tracker = std::make_shared<DropUse>(state);
  }
  GearPlan plan;
  plan.star_ceiling = absl::GetFlag(FLAGS_star_ceiling);
  plan.samples = absl::GetFlag(FLAGS_cube_samples);
  plan.scroll_rate = absl::GetFlag(FLAGS_scroll_rate);
  plan.clean_slates = absl::GetFlag(FLAGS_clean_slates);
  plan.cubes = absl::GetFlag(FLAGS_cubes);
  plan.flames = absl::GetFlag(FLAGS_flames);
  const BuffMode buff_mode = BuffModeFromFlag();
  plan.buy_consumables =
      buff_mode == BuffMode::kAuto || buff_mode == BuffMode::kBuy;
  plan.free_star_replacement = econ.free_star_replacement;
  plan.unlimited_meso = econ.unlimited_meso;
  plan.max_rolls_per_offer = econ.max_rolls_per_offer;
  if (absl::GetFlag(FLAGS_hold_dropped_scrolls)) {
    plan.holds = [&climb, &state](const std::string& paid_with) {
      return FightsClearedDrop(climb, state, paid_with);
    };
  }

  Session run = {state,          maps,
                 PathTo(branch), 0,
                 Purse(),        GearShopper(plan),
                 WeaponScout(),  PlanKey(),
                 ToggleChoice(), MapChoice(),
                 climb};
  if (absl::GetFlag(FLAGS_fid_trace_restore)) {
    run.shopper.SetTraceRestore(&climb.fid_trace);
  }
  run.step = absl::GetFlag(FLAGS_step);
  run.window = {absl::GetFlag(FLAGS_settle_beats),
                absl::GetFlag(FLAGS_measure_seconds)};
  run.rng.seed(seed);
  run.saves = &saves;
  state.MirrorAccount();
  run.key = ClimbKey(branch, seed);
  run.seed = seed;
  climb.seed = seed;
  run.ladders = ladders;
  run.econ = econ;
  TopUpUnlimitedMeso(run.state.character, run.econ, run.climb.econ);
  if (!absl::GetFlag(FLAGS_baseline_dump).empty()) {
    run.baseline_catalogs = &catalogs;
    run.baseline_snap_days = ParseDayList(absl::GetFlag(FLAGS_snapshot_days));
    const std::vector<int> gap_days =
        ParseDayList(absl::GetFlag(FLAGS_boss_gap_days));
    run.baseline_gap_days.insert(gap_days.begin(), gap_days.end());
  }
  run.power = PowerConfigFromFlags();
  run.branch_name = BranchName(branch);
  run.capture_decompose = !absl::GetFlag(FLAGS_power_decompose_out).empty();
  SyncPower(run, run.seconds / kDaySeconds);
  const std::chrono::steady_clock::time_point began =
      std::chrono::steady_clock::now();
  ClimbToCap(run);
  const std::chrono::steady_clock::time_point capped =
      std::chrono::steady_clock::now();
  if (absl::GetFlag(FLAGS_endgame) &&
      state.character.proto().level() >= kSixthJobLevel) {
    FarmAtCap(run);
  }
  RecordBaselineTick(run, /*force_end=*/true);
  if (absl::GetFlag(FLAGS_wall_times)) {
    const std::chrono::duration<double> climbing = capped - began;
    const std::chrono::duration<double> farming =
        std::chrono::steady_clock::now() - capped;
    std::fprintf(stderr, "%s seed %u: climb %.1fs, cap %.1fs\n",
                 BranchName(branch).c_str(), seed, climbing.count(),
                 farming.count());
  }
  if (run.seconds >= 365.0 * kDaySeconds - 60.0) {
    RecordDayPowerSnap(run, 365);
  }
  const int64_t end_cp =
      CharacterCombatPower(state.character, state.skills, Activity::kBossing);
  if (end_cp > climb.econ.peak_boss_cp) {
    climb.econ.peak_boss_cp = end_cp;
    climb.econ.peak_boss_cp_day = static_cast<int>(run.seconds / kDaySeconds);
  }
  climb.econ.power_now_max =
      std::max(climb.econ.power_now_max, static_cast<double>(PowerNow(state)));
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
  SyncPower(run, run.seconds / kDaySeconds);
  if (run.capture_decompose) {
    const int end_day =
        static_cast<int>(std::llround(run.seconds / kDaySeconds));
    AppendPowerDecomposition(run.state, run.alts, run.branch_name, run.seed,
                             end_day, &climb.decompose_rows, &run.legion_mules);
    if (run.peak_cp > 0 && run.peak_cp_day != end_day &&
        run.peak_cp_day != 120) {
      TestOptions peak_opts;
      peak_opts.autoswap_presets = state.character.autoswap_presets();
      GameState peak(state.equips, state.scrolls, state.items, state.mobs,
                     state.maps, state.skills, GameMode::kPlay, peak_opts, 1,
                     state.character.equip_sets(), state.bosses);
      peak.account = state.account;
      peak.current_map = state.current_map;
      peak.character.RestoreFrom(run.peak_character, peak.equips, peak.items);
      peak.character.set_account_max_level(run.peak_account_level);
      peak.character.set_noblesse_sp_earned(run.peak_noblesse_sp);
      peak.character.set_link_tally(run.peak_link_tally);
      peak.character.set_legion(run.peak_legion);
      peak.character.set_legion_roster(run.peak_legion_roster);
      if (run.power.any()) {
        ApplyPowerConfig(peak, run.peak_alts, run.power,
                         static_cast<double>(run.peak_cp_day), &run.peak_mules);
      }
      AppendPowerDecomposition(peak, run.peak_alts, run.branch_name, run.seed,
                               run.peak_cp_day, &climb.decompose_rows,
                               &run.peak_mules);
    }
  }
  // Use ToProto, not proto(). The live containers hold the gear, and the
  // backing message has none of it.
  climb.final_character = state.character.ToProto();
  climb.has_power_flags = run.power.any();
  if (climb.has_power_flags) {
    climb.final_legion = state.character.legion();
    climb.final_legion_roster = state.character.legion_roster();
    climb.final_link_tally = state.character.link_tally();
    climb.final_noblesse_sp = state.character.noblesse_sp_earned();
    climb.final_always_bonus = state.character.always_power_bonus();
    climb.final_boss_bonus = state.character.boss_power_bonus();
    climb.final_consumables_bonus = state.character.consumables_power_bonus();
  }
  climb.endgame_earned_total = run.purse.earned;
  climb.meso_held = state.character.meso();
  if (!absl::GetFlag(FLAGS_stats_out).empty()) {
    climb.stats = StatsOf(catalogs, run, climb);
    climb.stats.branch = BranchName(branch);
    climb.stats.seed = seed;
  }
  return climb;
}

// Climbs one line's alt to the last link rung, burning against a main already
// there. No bosses and no cubes: an alt is leveled, not geared.
AltLadder ClimbAlt(const Catalogs& catalogs, Job branch,
                   const std::vector<std::string>& maps, unsigned int seed) {
  GameState state = NewState(catalogs, seed);
  state.inactive_characters.emplace_back().mutable_character()->set_level(
      kLinkRungLevels[kLinkRungsPerLine - 1]);
  const EconConfig econ = EconConfigFromFlags();
  state.exp_multiplier = econ.exp_mult;
  Climb climb;
  GearPlan plan;
  plan.star_ceiling = absl::GetFlag(FLAGS_star_ceiling);
  plan.samples = absl::GetFlag(FLAGS_cube_samples);
  plan.scroll_rate = absl::GetFlag(FLAGS_scroll_rate);
  plan.clean_slates = absl::GetFlag(FLAGS_clean_slates);
  plan.cubes = false;
  plan.flames = false;
  plan.unlimited_meso = econ.unlimited_meso;
  plan.max_rolls_per_offer = econ.max_rolls_per_offer;
  Session run = {state,          maps,
                 PathTo(branch), 0,
                 Purse(),        GearShopper(plan),
                 WeaponScout(),  PlanKey(),
                 ToggleChoice(), MapChoice(),
                 climb};
  run.econ = econ;
  TopUpUnlimitedMeso(run.state.character, run.econ, run.climb.econ);
  run.step = absl::GetFlag(FLAGS_step);
  run.window = {absl::GetFlag(FLAGS_settle_beats),
                absl::GetFlag(FLAGS_measure_seconds)};
  run.rng.seed(seed);
  run.seed = seed;
  run.stop_level = kLinkRungLevels[kLinkRungsPerLine - 1];
  ClimbToCap(run);
  return climb.rungs;
}

// Formats seconds as readable playtime: hours and minutes up to a day, then
// days and hours.
std::string Clock(double seconds) {
  if (seconds < 0.0) {
    return "-";
  }
  int minutes = static_cast<int>(seconds / 60.0 + 0.5);
  char text[32];
  if (minutes < 24 * 60) {
    std::snprintf(text, sizeof(text), "%dh%02dm", minutes / 60, minutes % 60);
  } else {
    std::snprintf(text, sizeof(text), "%dd%02dh", minutes / (24 * 60),
                  (minutes / 60) % 24);
  }
  return text;
}

// Formats a fight's length in minutes and seconds, rather than the hours used
// for playtime.
std::string FightClock(double seconds) {
  int whole = static_cast<int>(seconds + 0.5);
  char text[32];
  std::snprintf(text, sizeof(text), "%d:%02d", whole / 60, whole % 60);
  return text;
}

void PrintDetail(const Catalogs& catalogs, const Climb& climb) {
  std::printf("    %5s  %8s  %-26s  %s\n", "level", "took", "map", "weapon");
  for (const Stint& stint : climb.stints) {
    std::string map = catalogs.maps.count(stint.map) > 0
                          ? catalogs.maps.at(stint.map).name()
                          : stint.map;
    std::printf("    %5d  %8s  %-26s  %s\n", stint.level,
                Clock(stint.seconds).c_str(), map.c_str(),
                stint.weapon.c_str());
  }
  std::printf("\n");
}

// Token odds from the kills, a steadier reading than whether this seed dropped
// them. Tokens only drop within a level band, so a climb that hurries through
// it gets fewer chances.
void PrintTokenOdds(const Job* branches, const std::vector<Climb>& climbs,
                    int count) {
  std::printf(
      "\nThe chance a climb makes those kills and comes away with nothing, "
      "since one seed\ndropping a token says little at a rate this long. "
      "Kills are "
      "off the mobs that carry one.\n\n");
  std::printf("%-13s  %11s", "branch", "band kills");
  for (const char* token : kFrozenTokens) {
    std::printf(
        "  %18s",
        (std::string("no ") + (token + std::strlen("Frozen "))).c_str());
  }
  std::printf("\n%s\n", std::string(26 + 20 * kNumFrozenTokens, '-').c_str());
  for (int i = 0; i < count; ++i) {
    if (PathTo(branches[i]).size() < 3) {
      continue;
    }
    std::printf("%-13s  %11lld", BranchName(branches[i]).c_str(),
                static_cast<long long>(climbs[i].tokens[0].kills));
    for (int token = 0; token < kNumFrozenTokens; ++token) {
      std::printf("  %17.1f%%",
                  100.0 * std::exp(climbs[i].tokens[token].log_miss));
    }
    std::printf("\n");
  }
}

// Playtime to each milestone, one row per branch.
void PrintPlaytime(const Catalogs& catalogs, const std::vector<Job>& branches,
                   const std::vector<Climb>& climbs) {
  std::printf(
      "Playtime to each level, played at the best map the character survives "
      "and the best weapon the shop will sell them.\n\n");
  std::printf("%-13s", "branch");
  for (int level : kMilestones) {
    std::printf("  %8s", ("Lv" + std::to_string(level)).c_str());
  }
  std::printf("\n%s\n", std::string(13 + 10 * kNumMilestones, '-').c_str());
  for (int i = 0; i < static_cast<int>(branches.size()); ++i) {
    std::printf("%-13s", BranchName(branches[i]).c_str());
    for (int m = 0; m < kNumMilestones; ++m) {
      std::printf("  %8s", Clock(climbs[i].milestones[m].seconds).c_str());
    }
    std::printf("\n");
    if (absl::GetFlag(FLAGS_detail)) {
      PrintDetail(catalogs, climbs[i]);
    }
  }
}

// Total income by each milestone. Income, not balance: what the shop took went
// on the weapon that made the rest faster.
void PrintMeso(const std::vector<Job>& branches,
               const std::vector<Climb>& climbs) {
  std::printf(
      "\nMeso earned by each level -- kills and the Etc tab together, before "
      "the shop takes any of it.\n\n");
  std::printf("%-13s", "branch");
  for (int level : kMilestones) {
    std::printf("  %8s", ("Lv" + std::to_string(level)).c_str());
  }
  std::printf("\n%s\n", std::string(13 + 10 * kNumMilestones, '-').c_str());
  for (int i = 0; i < static_cast<int>(branches.size()); ++i) {
    std::printf("%-13s", BranchName(branches[i]).c_str());
    for (int m = 0; m < kNumMilestones; ++m) {
      char money[16];
      FormatShort(static_cast<double>(climbs[i].milestones[m].meso), money,
                  sizeof(money));
      std::printf("  %8s", climbs[i].milestones[m].seconds < 0.0 ? "-" : money);
    }
    std::printf("\n");
  }
}

// The honor pool at each milestone, and its sources at the two levels that
// matter: 160, where Inner Ability unlocks, and the cap.
void PrintHonor(const std::vector<Job>& branches,
                const std::vector<Climb>& climbs) {
  std::printf(
      "\nHonor paid by each level, whether or not it is still in the pool. "
      "Nothing earns it faster\nand nothing but a reset spends it, so this is "
      "the whole of what the Ability is bought with.\n\n");
  std::printf("%-13s", "branch");
  for (int level : kMilestones) {
    std::printf("  %8s", ("Lv" + std::to_string(level)).c_str());
  }
  std::printf("\n%s\n", std::string(13 + 10 * kNumMilestones, '-').c_str());
  for (int i = 0; i < static_cast<int>(branches.size()); ++i) {
    std::printf("%-13s", BranchName(branches[i]).c_str());
    for (int m = 0; m < kNumMilestones; ++m) {
      char honor[16];
      FormatShort(static_cast<double>(climbs[i].milestones[m].honor), honor,
                  sizeof(honor));
      std::printf("  %8s", climbs[i].milestones[m].seconds < 0.0 ? "-" : honor);
    }
    std::printf("\n");
  }

  std::printf(
      "\nWhere it came from. The levels pay the same to everybody, so the "
      "spread is the dailies a\nclimb was strong enough to take and the kills "
      "it took to get there.\n\n");
  std::printf("%-13s", "branch");
  for (int m = 0; m < kNumMilestones; ++m) {
    if (kMilestones[m] != 160 && kMilestones[m] != 200) {
      continue;
    }
    std::printf("  %9s %9s %9s %9s",
                ("at Lv" + std::to_string(kMilestones[m])).c_str(), "levels",
                "bosses", "mobs");
  }
  std::printf("\n%s\n", std::string(13 + 2 * 4 * 10, '-').c_str());
  for (int i = 0; i < static_cast<int>(branches.size()); ++i) {
    std::printf("%-13s", BranchName(branches[i]).c_str());
    for (int m = 0; m < kNumMilestones; ++m) {
      if (kMilestones[m] != 160 && kMilestones[m] != 200) {
        continue;
      }
      const Climb& climb = climbs[i];
      if (climb.milestones[m].seconds < 0.0) {
        std::printf("  %9s %9s %9s %9s", "-", "-", "-", "-");
        continue;
      }
      int64_t mobs = climb.milestones[m].honor -
                     climb.milestones[m].level_honor -
                     climb.milestones[m].boss_honor;
      std::printf("  %9lld %9lld %9lld %9lld",
                  static_cast<long long>(climb.milestones[m].honor),
                  static_cast<long long>(climb.milestones[m].level_honor),
                  static_cast<long long>(climb.milestones[m].boss_honor),
                  static_cast<long long>(mobs));
    }
    std::printf("\n");
  }
}

// A line as the table shows it: its type, its rank as an initial, and its value
// (flat for stats and attack, whole percents for the rest).
std::string AbilityLineText(const AbilityLine& line) {
  std::string type =
      absl::AsciiStrToLower(AbilityLineType_Name(line.type())
                                .substr(std::strlen("ABILITY_LINE_TYPE_")));
  char text[64];
  std::snprintf(text, sizeof(text), "%s(%c) %d", type.c_str(),
                AbilityRank_Name(line.rank())[std::strlen("ABILITY_RANK_")],
                AbilityLineValue(line.type(), line.rank()));
  return text;
}

// The line types this preset rated highest, best first. Read at Unique, where
// every type except Attack Speed rolls, so there's one order rather than four.
std::vector<std::string> RatedTypes(const AbilityWorth& worth, AbilityRank rank,
                                    int most) {
  std::vector<std::pair<double, std::string>> ranked;
  for (int t = ABILITY_LINE_TYPE_STR; t < AbilityLineType_ARRAYSIZE; ++t) {
    double rate = worth.rate[t][rank];
    if (rate <= 0.0) {
      continue;
    }
    ranked.push_back(
        {-rate, absl::AsciiStrToLower(
                    AbilityLineType_Name(static_cast<AbilityLineType>(t))
                        .substr(std::strlen("ABILITY_LINE_TYPE_")))});
  }
  std::sort(ranked.begin(), ranked.end());
  std::vector<std::string> names;
  for (int i = 0; i < static_cast<int>(ranked.size()) && i < most; ++i) {
    names.push_back(ranked[i].second);
  }
  return names;
}

// One preset: the rank reached and the final lines, against what it was aiming
// for.
void PrintAbilityRow(const char* label, const AbilityPreset& preset,
                     const AbilityWorth& worth) {
  std::string rank = absl::AsciiStrToLower(
      AbilityRank_Name(preset.rank()).substr(std::strlen("ABILITY_RANK_")));
  std::printf("  %-9s %-10s", label, rank.c_str());
  for (const AbilityLine& line : preset.lines()) {
    std::printf("  %-22s", AbilityLineText(line).c_str());
  }
  std::printf("\n  %-9s %-10s", "", "rated");
  // At the preset's own rank, the only rank its top line can have, and the only
  // rank where Attack Speed exists.
  for (const std::string& name : RatedTypes(worth, preset.rank(), 3)) {
    std::printf("  %-22s", name.c_str());
  }
  std::printf("\n");
}

// What the honor was spent on. Honor buys nothing else, so this is all a climb
// has to show for every level, boss and monster that paid it.
void PrintAbility(const std::vector<Job>& branches,
                  const std::vector<Climb>& climbs) {
  std::printf(
      "\nThe Inner Ability each climb rolled itself into. What a line is "
      "worth is measured on the\ncharacter who rolls for it -- the crowd for "
      "farming, the fight for bossing, taken again\nwhenever they outgrow "
      "it -- and the pool is spent chasing the one line %s can\nput in the "
      "top slot, the only slot that ever carries the ability's rank.\n",
      absl::GetFlag(FLAGS_ability_rank).c_str());
  for (int i = 0; i < static_cast<int>(branches.size()); ++i) {
    const Climb& climb = climbs[i];
    char honor[16];
    FormatShort(static_cast<double>(climb.ability_honor_spent), honor,
                sizeof(honor));
    std::printf("\n%s, %s honor spent\n", BranchName(branches[i]).c_str(),
                honor);
    PrintAbilityRow("farming", climb.ability_farming, climb.farming_worth);
    PrintAbilityRow("bossing", climb.ability_bossing, climb.bossing_worth);
  }
}

// Where the Frozen Set came from, for branches that climb far enough to see it.
void PrintFrozenDrops(const std::vector<Job>& branches,
                      const std::vector<Climb>& climbs) {
  std::printf(
      "\nThe level each Frozen piece first dropped at, and each token first "
      "fell, for the branches\nthat take their 3rd advancement. A dash is a "
      "climb that reached the cap without it.\n\n");
  std::printf("%-13s", "branch");
  for (const char* piece : kFrozenPieces) {
    std::printf("  %8s", piece + std::strlen("Frozen "));
  }
  for (const char* token : kFrozenTokens) {
    std::printf("  %15s", token + std::strlen("Frozen "));
  }
  std::printf(
      "\n%s\n",
      std::string(13 + 10 * kNumFrozenPieces + 17 * kNumFrozenTokens, '-')
          .c_str());
  for (int i = 0; i < static_cast<int>(branches.size()); ++i) {
    if (PathTo(branches[i]).size() < 3) {
      continue;
    }
    std::printf("%-13s", BranchName(branches[i]).c_str());
    for (int piece = 0; piece < kNumFrozenPieces; ++piece) {
      int level = climbs[i].frozen_level[piece];
      std::printf("  %8s",
                  level == 0 ? "-" : ("Lv" + std::to_string(level)).c_str());
    }
    for (int token = 0; token < kNumFrozenTokens; ++token) {
      int level = climbs[i].tokens[token].level;
      std::printf("  %15s",
                  level == 0 ? "-" : ("Lv" + std::to_string(level)).c_str());
    }
    std::printf("\n");
  }
}

// One ledger row: what the branch had earned and spent by `level`, and what it
// wore when it left.
void PrintLedgerRow(const Climb& climb, int m) {
  char earned[16];
  char spent[16];
  FormatShort(static_cast<double>(climb.milestones[m].meso), earned,
              sizeof(earned));
  FormatShort(static_cast<double>(climb.milestones[m].spent), spent,
              sizeof(spent));
  char weapon[16];
  if (climb.milestones[m].stars < 0) {
    std::snprintf(weapon, sizeof(weapon), "%s", "-");
  } else {
    std::snprintf(weapon, sizeof(weapon), "%d*/%d open",
                  climb.milestones[m].stars, climb.milestones[m].slots);
  }
  std::printf("  %5d  %9s  %9s  %13s  %8d  %10d\n", kMilestones[m], earned,
              spent, weapon, climb.milestones[m].frozen,
              climb.milestones[m].boss_set);
}

// Where the meso went, and what the branch has to show for it.
void PrintLedger(const std::vector<Job>& branches,
                 const std::vector<Climb>& climbs) {
  std::printf(
      "\nWhat each climb earned, what the shop took back, and what they were "
      "standing in when they\nleft the level. The weapon column is its stars "
      "and the upgrade slots still open in it.\n");
  for (int i = 0; i < static_cast<int>(branches.size()); ++i) {
    std::printf("\n%s\n", BranchName(branches[i]).c_str());
    std::printf("  %5s  %9s  %9s  %13s  %8s  %10s\n", "level", "earned",
                "spent", "weapon", "Frozen", "Boss acc.");
    std::printf("  %s\n", std::string(62, '-').c_str());
    for (int m = 0; m < kNumMilestones; ++m) {
      if (climbs[i].milestones[m].seconds >= 0.0) {
        PrintLedgerRow(climbs[i], m);
      }
    }
    std::printf(
        "  weapon reached 10 stars: %s      Frozen Set complete: %s\n",
        climbs[i].ten_star_level == 0
            ? "never"
            : ("Lv" + std::to_string(climbs[i].ten_star_level)).c_str(),
        climbs[i].frozen_set_level == 0
            ? "never"
            : ("Lv" + std::to_string(climbs[i].frozen_set_level)).c_str());
  }
}

// The fight a log describes, looked up in the catalog, or null if the catalog
// no longer has it.
const BossDifficulty* FightIn(const Catalogs& catalogs, const BossLog& log) {
  std::map<std::string, Boss>::const_iterator boss =
      catalogs.bosses.find(log.boss);
  if (boss == catalogs.bosses.end() ||
      log.difficulty >= boss->second.difficulties_size()) {
    return nullptr;
  }
  return &boss->second.difficulties(log.difficulty);
}

// One boss's row: the fastest clear time against the fight's time limit.
void PrintReadinessRow(const Catalogs& catalogs, const BossLog& log) {
  const BossDifficulty* difficulty = FightIn(catalogs, log);
  if (difficulty == nullptr) {
    return;
  }
  int clock = difficulty->time_limit_seconds();
  char rate[16];
  FormatShort(BossTotalHp(catalogs.mobs, *difficulty) / log.best_seconds, rate,
              sizeof(rate));
  std::printf("  %-18s %8s %9s %7.0f%% %10s %9lld\n", log.label.c_str(),
              FightClock(log.best_seconds).c_str(), FightClock(clock).c_str(),
              100.0 * log.best_seconds / clock, rate,
              static_cast<long long>(log.best_power));
}

// How much of each fight's time limit the branch needed: a clear at nine tenths
// of the limit could be lost to the next balance change.
// The value `share` of the way up `values` (0.5 the median, 0.9 the ninetieth
// percentile), by nearest rank.
double ShareOf(std::vector<double> values, double share) {
  if (values.empty()) {
    return 0.0;
  }
  std::sort(values.begin(), values.end());
  const int rank = static_cast<int>(std::ceil(share * values.size())) - 1;
  return values[std::clamp(rank, 0, static_cast<int>(values.size()) - 1)];
}

// Copies a drop-only piece takes from 0 stars to `to`: the piece itself and a
// spare for every boom, on average and in nine runs of ten. Blank where the
// piece can't go that high.
std::string CopiesTo(const EquipPrototype* proto, int to) {
  if (proto == nullptr || !Supports(*proto, UPGRADE_STAR_FORCE) ||
      EquipInstance::MaxStarsForLevel(proto->required_level()) < to) {
    return "-";
  }
  return absl::StrFormat(
      "%.1f/%d", StarForceRunTo(proto->required_level(), 0, to).booms + 1.0,
      StarForceBoomsCovering(0, to, 0.9) + 1);
}

// Whole days, or "never" for a run that got no copy.
std::string Days(double days) {
  return std::isinf(days) ? "never" : absl::StrFormat("%.0f", days);
}

// How long the boss preset's pieces a dropped scroll fits took to fill every
// upgrade slot, by the scroll's drop, over every run.
void PrintScrollWaits(const std::vector<std::vector<Climb>>& runs) {
  struct Rows {
    std::vector<double> days;  // infinite for a piece never filled
    int never = 0;
  };
  std::map<std::string, Rows> rows;
  int total = 0;
  for (const std::vector<Climb>& branch : runs) {
    for (const Climb& climb : branch) {
      ++total;
      for (const ScrollWait& wait : climb.scroll_waits) {
        Rows& row = rows[wait.scroll];
        if (wait.full_day < 0.0) {
          ++row.never;
          row.days.push_back(std::numeric_limits<double>::infinity());
        } else {
          row.days.push_back(wait.full_day - wait.start_day);
        }
      }
    }
  }
  std::printf(
      "\nPieces the boss preset wore that a dropped scroll fits, over %d runs, "
      "by the best scroll's drop:\ndays from first worn to every upgrade slot "
      "filled (by any scroll), median/nine in ten/worst,\nand how many were "
      "never filled by the run's end.\n\n",
      total);
  std::printf("  %-32s %7s %18s %6s\n", "scroll drop", "pieces", "days to full",
              "never");
  std::printf("  %s\n", std::string(66, '-').c_str());
  for (const auto& [name, row] : rows) {
    std::printf("  %-32s %7zu %18s %6d\n", name.c_str(), row.days.size(),
                absl::StrCat(Days(ShareOf(row.days, 0.5)), "/",
                             Days(ShareOf(row.days, 0.9)), "/",
                             Days(ShareOf(row.days, 1.0)))
                    .c_str(),
                row.never);
  }
}

// Every boss drop but soul shards over every whole run: what dropped, what is
// still held unworn at the end, and what went in between.
void PrintLeftovers(const std::vector<std::vector<Climb>>& runs) {
  struct Rows {
    std::vector<double> dropped, gone, left;
    bool equipment = false;
  };
  std::map<std::string, Rows> rows;
  int total = 0;
  for (const std::vector<Climb>& branch : runs) {
    for (const Climb& climb : branch) {
      ++total;
      for (const DropLeftover& leftover : climb.leftovers) {
        Rows& row = rows[leftover.name];
        row.equipment = leftover.equipment;
        row.dropped.push_back(static_cast<double>(leftover.dropped));
        row.left.push_back(static_cast<double>(leftover.left));
        row.gone.push_back(static_cast<double>(
            std::max<int64_t>(0, leftover.dropped - leftover.left)));
      }
    }
  }
  std::printf(
      "\nEvery boss drop but soul shards over the whole of each of %d runs: "
      "what dropped, what went\n(used, opened, spent or applied; for a piece "
      "also worn, boomed or sold), and what is left\nunworn in the bag and "
      "the bank at the end. Each median/nine in ten.\n\n",
      total);
  std::printf("  %-38s %5s %11s %11s %11s\n", "drop", "kind", "dropped", "went",
              "left");
  std::printf("  %s\n", std::string(80, '-').c_str());
  auto pair = [](const std::vector<double>& values) {
    return absl::StrFormat("%.0f/%.0f", ShareOf(values, 0.5),
                           ShareOf(values, 0.9));
  };
  for (const auto& [name, row] : rows) {
    if (ShareOf(row.dropped, 1.0) <= 0.0) {
      continue;
    }
    std::printf("  %-38s %5s %11s %11s %11s\n", name.c_str(),
                row.equipment ? "equip" : "item", pair(row.dropped).c_str(),
                pair(row.gone).c_str(), pair(row.left).c_str());
  }
}

// Every boss drop over every run: the days it mattered, what dropped then (the
// median run) against what was used (nine runs in ten use no more), and the
// boss drop rate the clears rolled at, beside the rates the tables give it.
void PrintDropUse(const Catalogs& catalogs,
                  const std::vector<std::vector<Climb>>& runs) {
  struct Rows {
    std::vector<double> start, end, dropped, used, low, high;
    // Days from the window opening to the first copy; a run that got none
    // counts as never.
    std::vector<double> wait;
    // The longest run of days without a copy while it mattered.
    std::vector<double> drought;
    int worn = 0;
  };
  std::map<std::string, Rows> rows;
  int total = 0;
  for (const std::vector<Climb>& branch : runs) {
    for (const Climb& climb : branch) {
      ++total;
      for (const DropUseResult& result : climb.drop_use) {
        Rows& row = rows[result.name];
        row.start.push_back(result.start_day);
        row.end.push_back(result.end_day);
        row.dropped.push_back(static_cast<double>(result.dropped));
        row.used.push_back(static_cast<double>(result.used));
        row.low.push_back(100.0 * result.low_drop);
        row.high.push_back(100.0 * result.high_drop);
        row.worn += result.worn ? 1 : 0;
        if (result.worn) {
          row.drought.push_back(result.longest_drought);
        }
        row.wait.push_back(result.first_day < 0.0
                               ? std::numeric_limits<double>::infinity()
                               : result.first_day - result.start_day);
      }
    }
  }
  // The table rates, by drop name, and the piece behind a name.
  std::map<std::string, std::string> rates;
  std::map<std::string, const EquipPrototype*> pieces;
  for (const auto& [key, equip] : catalogs.equips) {
    pieces[equip.name()] = &equip;
  }
  for (const auto& [key, boss] : catalogs.bosses) {
    for (const BossDifficulty& difficulty : boss.difficulties()) {
      if (difficulty.coming_soon()) {
        continue;
      }
      for (const MobDrop& drop : difficulty.drops()) {
        std::string name;
        if (drop.has_equip() && catalogs.equips.count(drop.equip()) > 0) {
          name = catalogs.equips.at(drop.equip()).name();
        } else if (catalogs.items.count(drop.item()) > 0) {
          name = catalogs.items.at(drop.item()).name();
        }
        if (rows.count(name) == 0) {
          continue;
        }
        std::string& rate = rates[name];
        rate += absl::StrFormat(
            "%s%s %s %g%%", rate.empty() ? "" : ", ", difficulty.name(),
            boss.name(), 100.0 * drop.per_kill() * std::max(1, drop.rolls()));
      }
    }
  }
  std::vector<std::pair<double, std::string>> order;
  for (const auto& [name, row] : rows) {
    order.push_back({ShareOf(row.start, 0.5), name});
  }
  std::sort(order.begin(), order.end());
  std::printf(
      "\nEvery boss drop while it mattered: from the first clear of a boss "
      "that drops it to the\nlast look the boss preset still wore something it "
      "is "
      "for (a run that never wore it: its first clear alone). Over all %d "
      "runs: the median window, what\ndropped in it (median "
      "run) against what was used (no more in nine runs of ten) -- for a\n"
      "piece the most copies worn at once plus the held copies booms took, "
      "for a currency or\nbox what left the bag; dropped is the median run "
      "and the run nine in ten beat. To 17/22/23* is the copies a "
      "drop-only piece takes from 0 stars,\nmean/nine in ten. Drop is the "
      "boss drop rate the window's clears rolled at, median\nlowest to median "
      "highest. 1st copy is the days from the window opening to the first "
      "copy,\nmedian/nine in ten. Drought is the most days a run that wore it "
      "went without a copy,\nnine in ten/worst.\n\n",
      total);
  std::printf("  %-34s %5s %5s %13s %11s %9s %9s %8s %9s %9s %9s %12s  %s\n",
              "drop", "runs", "worn", "days", "1st copy", "drought", "dropped",
              "used p90", "to 17*", "to 22*", "to 23*", "drop", "rate");
  std::printf("  %s\n", std::string(188, '-').c_str());
  for (const auto& [start, name] : order) {
    const Rows& row = rows.at(name);
    std::map<std::string, const EquipPrototype*>::const_iterator piece =
        pieces.find(name);
    const EquipPrototype* proto =
        piece == pieces.end() ? nullptr : piece->second;
    const bool equipment = proto != nullptr;
    std::printf(
        "  %-34s %5zu %5d %13s %11s %9s %9s %8.0f %9s %9s %9s %12s  %s\n",
        name.c_str(), row.start.size(), row.worn,
        absl::StrFormat("%.0f-%.0f", start, ShareOf(row.end, 0.5)).c_str(),
        absl::StrCat(Days(ShareOf(row.wait, 0.5)), "/",
                     Days(ShareOf(row.wait, 0.9)))
            .c_str(),
        row.drought.empty()
            ? ""
            : absl::StrFormat("%.0f/%.0f", ShareOf(row.drought, 0.9),
                              ShareOf(row.drought, 1.0))
                  .c_str(),
        absl::StrFormat("%.0f/%.0f", ShareOf(row.dropped, 0.5),
                        ShareOf(row.dropped, 0.1))
            .c_str(),
        ShareOf(row.used, 0.9), equipment ? CopiesTo(proto, 17).c_str() : "",
        equipment ? CopiesTo(proto, 22).c_str() : "",
        equipment ? CopiesTo(proto, 23).c_str() : "",
        absl::StrFormat("%.0f-%.0f%%", ShareOf(row.low, 0.5),
                        ShareOf(row.high, 0.5))
            .c_str(),
        rates[name].c_str());
  }
}

void PrintBossReadiness(const Catalogs& catalogs,
                        const std::vector<Job>& branches,
                        const std::vector<Climb>& climbs) {
  std::printf(
      "\nWhat the quickest clear of each fight took, against the clock it "
      "allows. A boss never beaten\nis left out; the table above says which "
      "those were.\n");
  for (int i = 0; i < static_cast<int>(branches.size()); ++i) {
    std::printf("\n%s\n", BranchName(branches[i]).c_str());
    std::printf("  %-18s %8s %9s %8s %10s %9s\n", "fight", "best", "clock",
                "of it", "HP/s", "CP");
    std::printf("  %s\n", std::string(67, '-').c_str());
    for (const std::pair<const std::string, BossLog>& entry :
         climbs[i].bosses) {
      if (entry.second.best_seconds > 0.0) {
        PrintReadinessRow(catalogs, entry.second);
      }
    }
  }
}

// Every fight a player can actually enter, in unlock order. Read from the
// catalog rather than the climbs, so a fight no branch reached still gets a
// row.
struct FightRow {
  std::string key;
  std::string boss;  // catalog key alone; the key above joins it
  std::string label;
  int unlock_level = 0;
  const BossDifficulty* difficulty = nullptr;
};

std::vector<FightRow> LiveFights(const Catalogs& catalogs) {
  std::vector<FightRow> fights;
  for (const std::pair<const std::string, Boss>& entry : catalogs.bosses) {
    for (int i = 0; i < entry.second.difficulties_size(); ++i) {
      const BossDifficulty& difficulty = entry.second.difficulties(i);
      if (difficulty.coming_soon()) {
        continue;
      }
      fights.push_back(
          {FightKey(entry.first, i), entry.first,
           absl::StrCat(difficulty.name(), " ", entry.second.name()),
           difficulty.unlock_level(), &difficulty});
    }
  }
  std::sort(fights.begin(), fights.end(),
            [](const FightRow& a, const FightRow& b) {
              return a.unlock_level != b.unlock_level
                         ? a.unlock_level < b.unlock_level
                         : a.label < b.label;
            });
  return fights;
}

// The fights plus the Liberation, which is no catalog boss and so has no
// difficulty: only the clear matrix reads a row without one.
std::vector<FightRow> WithLiberation(std::vector<FightRow> fights) {
  FightRow liberation{kLiberationKey, kLiberationKey,
                      absl::StrCat("Genesis ", kLiberationName),
                      kLiberationLevel, nullptr};
  fights.insert(std::upper_bound(fights.begin(), fights.end(), liberation,
                                 [](const FightRow& a, const FightRow& b) {
                                   return a.unlock_level < b.unlock_level;
                                 }),
                liberation);
  return fights;
}

// The last level a climb reached, which for a run that ran out of time is where
// it stopped rather than the cap.
int LevelReached(const Climb& climb) {
  return climb.stints.empty() ? 1 : climb.stints.back().level;
}

// The level the boss tables report clears past by playtime: 300, where every
// branch climbs.
int ReportCap() {
  return kMaxLevel;
}

// Playtime when the climb first reached `level`, or -1 if it never did.
double SecondsReaching(const Climb& climb, int level) {
  if (LevelReached(climb) < level) {
    return -1.0;
  }
  double seconds = 0.0;
  for (const Stint& stint : climb.stints) {
    if (stint.level < level) {
      seconds += stint.seconds;
    }
  }
  return seconds;
}

// One branch's standing with one fight at the end of its run.
struct FightStanding {
  int level = 0;            // level of the first clear, 0 if never won
  double seconds = -1.0;    // playtime at that clear
  double after_cap = -1.0;  // how much of that came after the cap
  double best_done = 0.0;   // most of the fight any attempt would clear
  int attempts = 0;
  int reached = 0;  // level the branch itself reached
};

FightStanding StandingOn(const Climb& climb, const std::string& key) {
  FightStanding standing;
  standing.reached = LevelReached(climb);
  std::map<std::string, BossLog>::const_iterator log = climb.bosses.find(key);
  if (log == climb.bosses.end()) {
    return standing;
  }
  standing.attempts = log->second.attempts;
  standing.best_done = log->second.best_done;
  standing.level = log->second.first_clear_level;
  standing.seconds = log->second.first_clear_seconds;
  const double cap = SecondsReaching(climb, ReportCap());
  if (standing.level > 0 && cap >= 0.0 && standing.seconds > cap) {
    standing.after_cap = standing.seconds - cap;
  }
  return standing;
}

// When a clear happened in a character's life. A fight beaten at the cap is
// reported by playtime instead of level, since every branch that waits that
// long would otherwise show the same capped level.
struct ClearPoint {
  int level = 0;            // 0 if never won
  double after_cap = -1.0;  // playtime past the cap at the clear
};

std::string ClearCell(const ClearPoint& point) {
  if (point.level == 0) {
    return "never";
  }
  if (point.level < ReportCap()) {
    return absl::StrCat("Lv", point.level);
  }
  return absl::StrCat("+", Clock(std::max(point.after_cap, 0.0)));
}

// The main table: every fight against every branch, one cell each. A summary
// like a median or spread would hide what the table is read for: which branches
// are in the "never" column.
void PrintClearMatrix(const std::vector<FightRow>& fights,
                      const std::vector<Job>& branches,
                      const std::vector<Climb>& climbs) {
  std::printf("  %-20s %6s %8s", "fight", "opens", "cleared");
  for (Job branch : branches) {
    std::printf(" %7s", BranchAbbrev(branch).c_str());
  }
  std::printf("\n  %s\n", std::string(33 + 8 * branches.size(), '-').c_str());
  for (const FightRow& fight : fights) {
    std::vector<std::string> cells;
    int cleared = 0;
    for (const Climb& climb : climbs) {
      FightStanding standing = StandingOn(climb, fight.key);
      cells.push_back(ClearCell({standing.level, standing.after_cap}));
      cleared += standing.level > 0 ? 1 : 0;
    }
    std::printf("  %-20s %6s %4d/%-3d", fight.label.c_str(),
                absl::StrCat("Lv", fight.unlock_level).c_str(), cleared,
                static_cast<int>(branches.size()));
    for (const std::string& cell : cells) {
      std::printf(" %7s", cell.c_str());
    }
    std::printf("\n");
  }
}

// One fight, branch by branch, fastest first. The two time columns matter once
// a fight unlocks at the cap and every level column shows the same.
void PrintFightDetail(const Catalogs& catalogs, const FightRow& fight,
                      const std::vector<Job>& branches,
                      const std::vector<Climb>& climbs) {
  char hp[16];
  FormatShort(BossTotalHp(catalogs.mobs, *fight.difficulty), hp, sizeof(hp));
  std::printf("\n%s -- opens Lv%d, %s HP, %s clock\n", fight.label.c_str(),
              fight.unlock_level, hp,
              FightClock(fight.difficulty->time_limit_seconds()).c_str());
  std::printf("  %-15s %11s %13s %11s %10s %6s\n", "branch", "first clear",
              "total played", "after cap", "most down", "tries");

  std::vector<std::pair<double, int>> order;
  for (int i = 0; i < static_cast<int>(branches.size()); ++i) {
    FightStanding standing = StandingOn(climbs[i], fight.key);
    order.push_back({standing.level > 0
                         ? standing.seconds
                         : std::numeric_limits<double>::infinity(),
                     i});
  }
  std::sort(order.begin(), order.end());

  for (const std::pair<double, int>& row : order) {
    FightStanding standing = StandingOn(climbs[row.second], fight.key);
    std::string when = "never";
    if (standing.level > 0) {
      when = absl::StrCat("Lv", standing.level);
    } else if (standing.attempts == 0) {
      // Never unlocked for them: they stopped below its required level.
      when = absl::StrCat("<Lv", fight.unlock_level);
    }
    char done[16];
    std::snprintf(done, sizeof(done), "%.0f%%", 100.0 * standing.best_done);
    std::printf("  %-15s %11s %13s %11s %10s %6d\n",
                BranchName(branches[row.second]).c_str(), when.c_str(),
                Clock(standing.level > 0 ? standing.seconds : -1.0).c_str(),
                Clock(standing.after_cap).c_str(),
                standing.attempts == 0 ? "-" : done, standing.attempts);
  }
}

// The hardest fight in the game: the last one on the ladder, by unlock level
// and then HP. Null if the catalog has no fights.
const FightRow* HardestFight(const Catalogs& catalogs,
                             const std::vector<FightRow>& fights) {
  const FightRow* hardest = nullptr;
  int64_t hardest_hp = 0;
  for (const FightRow& fight : fights) {
    int64_t body = BossTotalHp(catalogs.mobs, *fight.difficulty);
    if (hardest == nullptr ||
        std::make_pair(fight.unlock_level, body) >
            std::make_pair(hardest->unlock_level, hardest_hp)) {
      hardest = &fight;
      hardest_hp = body;
    }
  }
  return hardest;
}

// How long a build is played to measure its throughput: an endgame fight's time
// limit, long enough for every cooldown to come around several times.
constexpr double kDpmSeconds = 30.0 * 60.0;

void RestoreFinalCharacter(const Catalogs& catalogs, const Climb& climb,
                           GameState& state) {
  state.bosses = catalogs.bosses;
  state.character.RestoreFrom(climb.final_character, state.equips, state.items);
  if (!climb.has_power_flags) {
    return;
  }
  state.character.set_legion(climb.final_legion);
  state.character.set_legion_roster(climb.final_legion_roster);
  state.character.set_link_tally(climb.final_link_tally);
  state.character.set_noblesse_sp_earned(climb.final_noblesse_sp);
  state.character.set_power_bonus(climb.final_always_bonus,
                                  climb.final_boss_bonus,
                                  climb.final_consumables_bonus);
}

// Damage per minute one branch's final build deals to `fight`, or 0 if it can't
// fight at all.
double FinalDpm(const Catalogs& catalogs, const FightRow& fight,
                const Climb& climb) {
  GameState state = NewState(catalogs, 1);
  RestoreFinalCharacter(catalogs, climb, state);
  int phase = BossObjectivePhase(state.mobs, *fight.difficulty);
  CombatParams params =
      ComputeBossParams(state, fight.boss, *fight.difficulty, phase);
  if (!params.active) {
    return 0.0;
  }
  Sequence played = MeasureFight(params, kDpmSeconds);
  return played.seconds > 0.0 ? played.damage / played.seconds * 60.0 : 0.0;
}

// Every branch's final build against the hardest fight, measured rather than
// fought, so a branch that never won still shows a throughput. Played for
// kDpmSeconds, since a boss runs in real seconds at any level.
void PrintFinalDpm(const Catalogs& catalogs,
                   const std::vector<FightRow>& fights,
                   const std::vector<Job>& branches,
                   const std::vector<Climb>& climbs) {
  const FightRow* fight = HardestFight(catalogs, fights);
  if (fight == nullptr) {
    return;
  }
  int64_t body = BossTotalHp(catalogs.mobs, *fight->difficulty);
  char hp[16];
  FormatShort(static_cast<double>(body), hp, sizeof(hp));
  std::printf(
      "\nWhat each branch's final build does to %s, measured rather than "
      "cleared: its parts stood\nup for %s and never falling, at the bossing "
      "preset. %s to take down, so the clear that\nimplies is what the "
      "throughput asks for with nothing left to the clock.\n\n",
      fight->label.c_str(), FightClock(kDpmSeconds).c_str(), hp);
  std::printf("  %-16s %10s %10s\n", "branch", "DPM", "implies");
  std::printf("  %s\n", std::string(38, '-').c_str());

  std::vector<std::pair<double, int>> order;
  for (int i = 0; i < static_cast<int>(branches.size()); ++i) {
    order.push_back({FinalDpm(catalogs, *fight, climbs[i]), i});
  }
  std::sort(order.begin(), order.end(), std::greater<std::pair<double, int>>());
  for (const std::pair<double, int>& row : order) {
    char dpm[16];
    FormatShort(row.first, dpm, sizeof(dpm));
    std::printf(
        "  %-16s %10s %10s\n", BranchName(branches[row.second]).c_str(), dpm,
        Clock(row.first > 0.0 ? body / (row.first / 60.0) : -1.0).c_str());
  }
}

// When each fight happens in a character's life: the level of the first clear,
// or the playtime for fights that unlock at the cap.
void PrintBossTimeline(const Catalogs& catalogs,
                       const std::vector<Job>& branches,
                       const std::vector<Climb>& climbs) {
  std::printf(
      "\nWhere each fight falls, over the typical run of every branch: the "
      "level its first clear\ncame at. A cell reading +Nh is a clear at the "
      "cap, timed from Lv%d, since every branch\nthat waited that long would "
      "otherwise print the same level.\n\n",
      ReportCap());
  std::vector<FightRow> fights = LiveFights(catalogs);
  PrintClearMatrix(WithLiberation(fights), branches, climbs);
  PrintFinalDpm(catalogs, fights, branches, climbs);
  for (const FightRow& fight : fights) {
    PrintFightDetail(catalogs, fight, branches, climbs);
  }
}

// What each branch's ignored defence leaves of its target fight's defence. Once
// defence is no longer cancelled, every line floors at 1 damage, so a branch at
// 0% isn't really fighting the boss. This is the character's ignored defence; a
// skill with its own faces a different number.
void PrintDefence(const Catalogs& catalogs, const std::vector<Job>& branches,
                  const std::vector<Climb>& climbs) {
  std::printf(
      "\nWhat each branch's ignored defence leaves of the fight their points "
      "are aimed at. The\nfactor multiplies the whole swing and clamps at "
      "zero, so a branch reading 0%% is on the\n1-damage floor rather than "
      "merely behind.\n\n");
  std::printf("%-16s  %8s  %26s  %8s  %8s\n", "branch", "IED", "aimed at",
              "its DEF", "left");
  std::printf("  %s\n", std::string(74, '-').c_str());
  for (int i = 0; i < static_cast<int>(branches.size()); ++i) {
    GameState state = NewState(catalogs, 1);
    RestoreFinalCharacter(catalogs, climbs[i], state);
    DerivedStats derived = DerivedStatsFor(state.character, state.skills, {},
                                           state.party, Activity::kBossing);
    std::pair<std::string, int> fight;
    if (!AimedFight(state, &fight)) {
      continue;
    }
    const BossDifficulty& difficulty =
        state.bosses[fight.first].difficulties(fight.second);
    double pdr = BossPdr(state.mobs, difficulty) / 100.0;
    double left = std::max(0.0, 1.0 - pdr * (1.0 - derived.ied));
    std::string aimed =
        absl::StrCat(difficulty.name(), " ", state.bosses[fight.first].name());
    std::printf("%-16s  %7.0f%%  %26s  %7.0f%%  %7.0f%%\n",
                BranchName(branches[i]).c_str(), 100.0 * derived.ied,
                aimed.c_str(), 100.0 * pdr, 100.0 * left);
  }
}

// Cubing results: what each branch paid, how many cubes rolled something worth
// keeping, and for the branch printed in full, the lines on every cubed piece.
void PrintCubing(const std::vector<Job>& branches,
                 const std::vector<Climb>& climbs) {
  std::printf(
      "\nWhat the cubing came to. Red and Green always replace; kept is the "
      "Black and White\nrolls taken, the rest the price of the chance. Farm is "
      "cubes on "
      "pieces worn only while farming;\nsplit is copies put on for farming "
      "alone. meso%% and drop%% are what farming\nends the run with, loot%% "
      "the drop rate boss drops roll at.\n\n");
  std::printf("%-13s %9s %7s %7s %7s %7s %7s %7s %7s %7s %5s %6s %6s %6s\n",
              "branch", "meso", "red", "black", "kept", "green", "white",
              "kept", "farm", "kept", "split", "meso%", "drop%", "loot%");
  for (int i = 0; i < static_cast<int>(branches.size()); ++i) {
    const GearSpend& gear = climbs[i].ledger.gear;
    char meso[16];
    FormatShort(static_cast<double>(gear.cubes), meso, sizeof(meso));
    auto bought = [&](CubeType cube) {
      return gear.bought_by_cube[static_cast<int>(cube)];
    };
    auto kept = [&](CubeType cube) {
      return gear.kept_by_cube[static_cast<int>(cube)];
    };
    std::printf(
        "%-13s %9s %7d %7d %7d %7d %7d %7d %7d %7d %5d %5.0f%% %5.0f%% "
        "%5.0f%%\n",
        BranchName(branches[i]).c_str(), meso, bought(CubeType::kRed),
        bought(CubeType::kBlack), kept(CubeType::kBlack),
        bought(CubeType::kGreen), bought(CubeType::kWhite),
        kept(CubeType::kWhite), gear.farm_cubes_bought, gear.farm_cubes_kept,
        gear.farm_splits, 100.0 * climbs[i].farm_meso,
        100.0 * climbs[i].farm_drop, 100.0 * climbs[i].loot_drop);
  }
  int weakest = 0;
  for (int i = 1; i < static_cast<int>(climbs.size()); ++i) {
    if (climbs[i].ledger.gear.cubes > climbs[weakest].ledger.gear.cubes) {
      weakest = i;
    }
  }
  if (climbs[weakest].potentials.empty()) {
    return;
  }
  std::printf(
      "\n%s's potentials, as the run left them. A piece marked "
      "\"replaceable\" was\ndiscounted: the catalog still offers "
      "something better for that slot.\n\n",
      BranchName(branches[weakest]).c_str());
  for (const PotentialRow& row : climbs[weakest].potentials) {
    std::printf(
        "  %-18s %-27s %-10s %-13s %s\n", row.slot.c_str(), row.item.c_str(),
        WithoutPrefix(PotentialRank_Name(row.rank), "POTENTIAL_RANK_").c_str(),
        row.replaceable ? "replaceable" : "",
        absl::StrJoin(row.lines, ", ").c_str());
  }
}

// Flaming results: what each branch paid on each flame, how many Black rolls
// were worth keeping, and which flame each slot was bought, over every branch.
void PrintFlaming(const std::vector<Job>& branches,
                  const std::vector<Climb>& climbs) {
  std::printf(
      "\nWhat the flaming came to. Burning always replaces; kept is the Black "
      "rolls taken.\n\n");
  std::printf("%-13s %9s %9s %9s %7s %7s %7s\n", "branch", "meso", "burning",
              "black", "burning", "black", "kept");
  std::map<EquipSlot, std::array<int, std::size(kFlames)>> by_slot;
  for (int i = 0; i < static_cast<int>(branches.size()); ++i) {
    const GearSpend& gear = climbs[i].ledger.gear;
    const int burning =
        gear.bought_by_flame[static_cast<int>(FlameType::kBurning)];
    const int black = gear.bought_by_flame[static_cast<int>(FlameType::kBlack)];
    char meso[16];
    char burning_meso[16];
    char black_meso[16];
    FormatShort(static_cast<double>(gear.flames), meso, sizeof(meso));
    FormatShort(
        static_cast<double>(burning) * FlameOf(FlameType::kBurning).cost,
        burning_meso, sizeof(burning_meso));
    FormatShort(static_cast<double>(black) * FlameOf(FlameType::kBlack).cost,
                black_meso, sizeof(black_meso));
    std::printf("%-13s %9s %9s %9s %7d %7d %7d\n",
                BranchName(branches[i]).c_str(), meso, burning_meso, black_meso,
                burning, black,
                gear.kept_by_flame[static_cast<int>(FlameType::kBlack)]);
    for (const auto& [slot, counts] : gear.flames_by_slot) {
      for (size_t f = 0; f < counts.size(); ++f) {
        by_slot[slot][f] += counts[f];
      }
    }
  }
  if (by_slot.empty()) {
    return;
  }
  std::printf("\n  %-18s %9s %9s\n", "slot", "burning", "black");
  for (const auto& [slot, counts] : by_slot) {
    std::printf("  %-18s %9d %9d\n",
                WithoutPrefix(EquipSlot_Name(slot), "EQUIP_SLOT_").c_str(),
                counts[static_cast<int>(FlameType::kBurning)],
                counts[static_cast<int>(FlameType::kBlack)]);
  }
}

// A potential's rank as one letter, "-" for none.
std::string RankLetter(PotentialRank rank) {
  switch (rank) {
    case POTENTIAL_RANK_RARE:
      return "R";
    case POTENTIAL_RANK_EPIC:
      return "E";
    case POTENTIAL_RANK_UNIQUE:
      return "U";
    case POTENTIAL_RANK_LEGENDARY:
      return "L";
    default:
      return "-";
  }
}

// How many branches hold each rank, highest first: "L7 U2 -1".
std::string RankCounts(const std::vector<PotentialRank>& ranks) {
  std::map<int, int> counts;
  for (PotentialRank rank : ranks) {
    ++counts[-static_cast<int>(rank)];
  }
  std::vector<std::string> parts;
  for (const std::pair<const int, int>& entry : counts) {
    parts.push_back(absl::StrCat(
        RankLetter(static_cast<PotentialRank>(-entry.first)), entry.second));
  }
  return absl::StrJoin(parts, " ");
}

// How many branches hold each count, highest first: "17x3 15x7".
std::string CountsOf(const std::vector<int>& values) {
  std::map<int, int, std::greater<int>> counts;
  for (int value : values) {
    ++counts[value];
  }
  std::vector<std::string> parts;
  for (const std::pair<const int, int>& entry : counts) {
    parts.push_back(absl::StrCat(entry.first, "x", entry.second));
  }
  return absl::StrJoin(parts, " ");
}

// The median, then the range when the branches differ: "33 27-36".
std::string Spread(std::vector<int> values) {
  if (values.empty()) {
    return "";
  }
  std::sort(values.begin(), values.end());
  const int median = values[values.size() / 2];
  if (values.front() == values.back()) {
    return absl::StrCat(median);
  }
  return absl::StrCat(median, " ", values.front(), "-", values.back());
}

// How many branches hold each name, most first: "Arcane7 Abso3".
std::string NameCounts(const std::vector<std::string>& names) {
  std::map<std::string, int> counts;
  for (const std::string& name : names) {
    ++counts[name];
  }
  std::vector<std::pair<int, std::string>> ordered;
  for (const std::pair<const std::string, int>& entry : counts) {
    ordered.push_back({-entry.second, entry.first});
  }
  std::sort(ordered.begin(), ordered.end());
  std::vector<std::string> parts;
  for (const std::pair<int, std::string>& entry : ordered) {
    parts.push_back(absl::StrCat(entry.second, -entry.first));
  }
  return absl::StrJoin(parts, " ");
}

// The recorded potentials at `level` (or the run's end, with level 0), or null
// if the climb never got there.
const CheckpointPotentials* PotentialsAt(const Climb& climb, int level) {
  for (const CheckpointPotentials& held : climb.potentials_at) {
    if (level == 0 ? held.end() : !held.end() && held.level() == level) {
      return &held;
    }
  }
  return nullptr;
}

// Sets, main and bonus ranks and %stat, stars and flame scores on every slot
// at each --potential_levels level, counted across branches. The lines
// themselves go to --potential_dump.
void PrintPotentialLevels(const std::vector<Job>& branches,
                          const std::vector<Climb>& climbs) {
  std::vector<int> levels = PotentialLevels();
  levels.push_back(0);
  for (int level : levels) {
    std::map<EquipSlot, std::vector<PotentialRank>> main;
    std::map<EquipSlot, std::vector<PotentialRank>> bonus;
    std::map<EquipSlot, std::vector<int>> stars;
    std::map<EquipSlot, std::vector<int>> flames;
    std::map<EquipSlot, std::vector<int>> main_percent;
    std::map<EquipSlot, std::vector<int>> bonus_percent;
    std::map<EquipSlot, std::vector<std::string>> sets;
    std::map<EquipSlot, std::vector<int>> symbol_levels;
    int reached = 0;
    for (const Climb& climb : climbs) {
      const CheckpointPotentials* held = PotentialsAt(climb, level);
      if (held == nullptr) {
        continue;
      }
      ++reached;
      for (const CheckpointSlotPotential& slot : held->slots()) {
        if (slot.farm() || slot.plain()) {
          continue;  // the table is the boss gear, which max mode copies
        }
        if (slot.symbol_level() > 0) {
          symbol_levels[slot.slot()].push_back(slot.symbol_level());
          continue;
        }
        main[slot.slot()].push_back(slot.main().rank());
        bonus[slot.slot()].push_back(slot.bonus().rank());
        stars[slot.slot()].push_back(slot.stars());
        flames[slot.slot()].push_back(slot.flame_score());
        main_percent[slot.slot()].push_back(slot.main_percent());
        bonus_percent[slot.slot()].push_back(slot.bonus_percent());
        sets[slot.slot()].push_back(slot.set().empty() ? "-" : slot.set());
      }
    }
    std::printf("\nPotentials %s, %d of %zu branches:\n\n",
                level == 0 ? "where the run ended"
                           : absl::StrCat("at level ", level).c_str(),
                reached, branches.size());
    if (reached == 0) {
      continue;
    }
    std::printf("  %-15s %-18s %-12s %-9s %-12s %-9s %-24s %s\n", "slot", "set",
                "main", "main %", "bonus", "bonus %", "stars", "flame score");
    for (const std::pair<const EquipSlot, std::vector<PotentialRank>>& entry :
         main) {
      std::printf(
          "  %-15s %-18s %-12s %-9s %-12s %-9s %-24s %s\n",
          WithoutPrefix(EquipSlot_Name(entry.first), "EQUIP_SLOT_").c_str(),
          NameCounts(sets[entry.first]).c_str(),
          RankCounts(entry.second).c_str(),
          Spread(main_percent[entry.first]).c_str(),
          RankCounts(bonus[entry.first]).c_str(),
          Spread(bonus_percent[entry.first]).c_str(),
          CountsOf(stars[entry.first]).c_str(),
          Spread(flames[entry.first]).c_str());
    }
    for (const std::pair<const EquipSlot, std::vector<int>>& entry :
         symbol_levels) {
      std::printf(
          "  %-18s level %s\n",
          WithoutPrefix(EquipSlot_Name(entry.first), "EQUIP_SLOT_").c_str(),
          CountsOf(entry.second).c_str());
    }
  }
}

// One line per potential recorded, tab-separated: branch, level ("end" for the
// run's end), days, slot, item, item level, stars, track, rank and
// lines, each with its rank after a colon. A flamed piece adds a "flame" track,
// rank "-", its lines "STR T6", and every piece a "scroll" track: scrolls
// taken, attack, open slots. The account follows as slot ACCOUNT, then a key, a
// name and a value.
void DumpPotentials(const std::string& path, const std::vector<Job>& branches,
                    const std::vector<Climb>& climbs) {
  std::ofstream out(path);
  if (!out) {
    LOG(WARNING) << "can't write --potential_dump to " << path;
    return;
  }
  for (std::size_t i = 0; i < branches.size(); ++i) {
    for (const CheckpointPotentials& held : climbs[i].potentials_at) {
      for (const CheckpointSlotPotential& slot : held.slots()) {
        out << BranchName(branches[i]) << '\t'
            << (held.end() ? absl::StrCat("end:", held.level())
                           : absl::StrCat(held.level()))
            << '\t' << held.seconds() / kDaySeconds << '\t'
            << (slot.farm() ? "FARM_" : "")
            << WithoutPrefix(EquipSlot_Name(slot.slot()), "EQUIP_SLOT_") << '\t'
            << slot.item() << '\t' << slot.item_level() << '\t' << slot.stars()
            << "\tscroll\t-\t" << slot.scroll_successes() << " took, +"
            << slot.scroll_attack() << " att, " << slot.open_slots()
            << " open\n";
        for (const Potential* potential : {&slot.main(), &slot.bonus()}) {
          std::vector<std::string> lines;
          for (const PotentialLine& line : potential->lines()) {
            lines.push_back(absl::StrCat(LineText(line, slot.item_level()), ":",
                                         RankLetter(line.rank())));
          }
          out << BranchName(branches[i]) << '\t'
              << (held.end() ? absl::StrCat("end:", held.level())
                             : absl::StrCat(held.level()))
              << '\t' << held.seconds() / kDaySeconds << '\t'
              << (slot.farm() ? "FARM_" : "")
              << WithoutPrefix(EquipSlot_Name(slot.slot()), "EQUIP_SLOT_")
              << '\t' << slot.item() << '\t' << slot.item_level() << '\t'
              << slot.stars() << '\t'
              << (potential == &slot.main() ? "main" : "bonus") << '\t'
              << RankLetter(potential->rank()) << '\t'
              << absl::StrJoin(lines, ", ") << '\n';
        }
        if (slot.flame_size() == 0) {
          continue;
        }
        std::vector<std::string> lines;
        for (const FlameLine& line : slot.flame()) {
          lines.push_back(
              absl::StrCat(FlameStatName(line.stat()), " T", line.tier()));
        }
        out << BranchName(branches[i]) << '\t'
            << (held.end() ? absl::StrCat("end:", held.level())
                           : absl::StrCat(held.level()))
            << '\t' << held.seconds() / kDaySeconds << '\t'
            << (slot.farm() ? "FARM_" : "")
            << WithoutPrefix(EquipSlot_Name(slot.slot()), "EQUIP_SLOT_") << '\t'
            << slot.item() << '\t' << slot.item_level() << '\t' << slot.stars()
            << "\tflame\t-\t" << absl::StrJoin(lines, ", ") << '\n';
      }
      const std::string at =
          absl::StrCat(BranchName(branches[i]), "\t",
                       held.end() ? absl::StrCat("end:", held.level())
                                  : absl::StrCat(held.level()),
                       "\t", held.seconds() / kDaySeconds, "\tACCOUNT\t");
      for (const auto& [node, level] : held.v_nodes()) {
        out << at << "v_node\t" << node << '\t' << level << '\n';
      }
      for (const auto& [line, level] : held.link_lines()) {
        out << at << "link\t" << Job_Name(static_cast<Job>(line)) << '\t'
            << level << '\n';
      }
      for (const auto& [node, level] : held.hexa_nodes()) {
        out << at << "hexa_node\t" << node << '\t' << level << '\n';
      }
      for (const HexaStatNode& node : held.hexa_stats().nodes()) {
        out << at << "hexa_stat\t" << HexaStat_Name(node.primary()) << ' '
            << HexaStat_Name(node.first()) << ' '
            << HexaStat_Name(node.second()) << '\t' << node.primary_level()
            << ' ' << node.first_level() << ' ' << node.second_level() << '\n';
      }
      out << at << "noblesse_sp\t-\t" << held.noblesse_sp() << '\n';
      for (const Familiar& familiar : held.familiars().familiars()) {
        std::vector<std::string> lines;
        for (const FamiliarLine& line : familiar.lines()) {
          lines.push_back(
              absl::StrCat(FamiliarLineType_Name(line.type()).substr(19), ":",
                           RankLetter(line.rank())));
        }
        out << at << "familiar\t" << familiar.name() << '\t' << familiar.level()
            << ' ' << absl::StrJoin(lines, " ") << '\n';
      }
      for (const std::string& name : held.bossing_familiars()) {
        out << at << "summoned\tbossing\t" << name << '\n';
      }
      for (const auto& [item, count] : held.scroll_items_held()) {
        out << at << "scroll_item_held\t" << item << '\t' << count << '\n';
      }
      out << at << "ability\tfarming\t"
          << AbilityRank_Name(held.ability_farming()) << '\n';
      out << at << "ability\tbossing\t"
          << AbilityRank_Name(held.ability_bossing()) << '\n';
    }
  }
}

// Where every branch's meso came from and went. Mob drops are the remainder:
// combat income no named source claims.
void PrintMesoLedger(const std::vector<Job>& branches,
                     const std::vector<Climb>& climbs) {
  std::printf(
      "\nWhere the meso came from and where it went, over the whole run. Mobs "
      "is the remainder --\neverything the purse was paid that no named "
      "source claims.\n\n");
  const char* kHeads[] = {"mobs",      "Etc sold", "gear sold", "bosses",
                          "shelf",     "scrolls",  "stars",     "cubes",
                          "flames",    "symbols",  "copies",    "buffs",
                          "buffs own", "familiars"};
  std::printf("%-13s", "branch");
  for (const char* head : kHeads) {
    std::printf(" %9s", head);
  }
  std::printf(" %9s\n", "held");
  for (int i = 0; i < static_cast<int>(branches.size()); ++i) {
    const Ledger& ledger = climbs[i].ledger;
    int64_t earned = climbs[i].endgame_earned_total;
    int64_t rows[] = {earned - ledger.named_income(),
                      ledger.etc_sales,
                      ledger.gear.sold,
                      ledger.boss_clears,
                      ledger.gear_bought,
                      ledger.gear.scrolls,
                      ledger.gear.stars,
                      ledger.gear.cubes,
                      ledger.gear.flames,
                      ledger.gear.symbols,
                      ledger.gear.replacements,
                      ledger.buffs.drained,
                      ledger.buffs.bought,
                      ledger.familiars.meso};
    std::printf("%-13s", BranchName(branches[i]).c_str());
    for (int64_t value : rows) {
      char text[16];
      FormatShort(static_cast<double>(value), text, sizeof(text));
      std::printf(" %9s", text);
    }
    char held[16];
    FormatShort(static_cast<double>(climbs[i].meso_held), held, sizeof(held));
    std::printf(" %9s\n", held);
  }
}

// What each kind of run was quoted at when the shopper chose it, against what
// it took. The shopper ranks runs by gain per quoted meso, so a kind quoted
// low is bought ahead of the rest.
void PrintRunQuotes(const std::vector<Job>& branches,
                    const std::vector<Climb>& climbs) {
  std::printf(
      "\nEach kind of run as the shopper quoted it and as it paid, over the "
      "whole run.\n\n%-13s %26s %26s %26s\n",
      "branch", "stars: runs quoted paid", "cubes: runs quoted paid",
      "flames: runs quoted paid");
  for (int i = 0; i < static_cast<int>(branches.size()); ++i) {
    const GearSpend& gear = climbs[i].ledger.gear;
    std::printf("%-13s", BranchName(branches[i]).c_str());
    for (const RunQuotes* kind :
         {&gear.star_quotes, &gear.cube_quotes, &gear.flame_quotes}) {
      char quoted[16];
      char paid[16];
      FormatShort(static_cast<double>(kind->quoted), quoted, sizeof(quoted));
      FormatShort(static_cast<double>(kind->paid), paid, sizeof(paid));
      std::printf(" %6d %8s %8s x%-4.1f", kind->runs, quoted, paid,
                  kind->quoted == 0 ? 0.0
                                    : static_cast<double>(kind->paid) /
                                          static_cast<double>(kind->quoted));
    }
    std::printf("\n");
  }
  std::printf(
      "\nThe same runs on the boss gear, as damage per billion meso: what the "
      "shopper\nranked them on (quoted gain over quoted cost), and what they "
      "did (gain over paid).\n\n%-13s %21s %21s %21s\n",
      "branch", "stars: ranked did", "cubes: ranked did", "flames: ranked did");
  for (int i = 0; i < static_cast<int>(branches.size()); ++i) {
    const GearSpend& gear = climbs[i].ledger.gear;
    std::printf("%-13s", BranchName(branches[i]).c_str());
    for (const RunQuotes* kind :
         {&gear.star_quotes, &gear.cube_quotes, &gear.flame_quotes}) {
      auto per = [](double gain, int64_t meso) {
        return meso <= 0 ? 0.0 : gain / (static_cast<double>(meso) / 1e9);
      };
      std::printf(" %10.3g %10.3g", per(kind->quoted_gain, kind->quoted),
                  per(kind->gained, kind->paid));
    }
    std::printf("\n");
  }
}

// The branch that got least far through the boss roster: the unbeaten share of
// every fight the game opens, summed, with a fight never reached counting in
// full.
int WeakestBranch(const Catalogs& catalogs, const std::vector<Climb>& climbs) {
  std::vector<FightRow> fights = LiveFights(catalogs);
  int weakest = 0;
  double most_left = -1.0;
  for (int i = 0; i < static_cast<int>(climbs.size()); ++i) {
    double left = 0.0;
    for (const FightRow& fight : fights) {
      left += 1.0 - StandingOn(climbs[i], fight.key).best_done;
    }
    if (left > most_left) {
      most_left = left;
      weakest = i;
    }
  }
  return weakest;
}

// Every skill the character has levels in, hypers marked, in book order.
void PrintBook(const GameState& state) {
  // Read from the character's own skill map, keyed by name. Several branches
  // have their own copy of a skill name (two Endures, three Final Attacks), so
  // walking the catalog would call them all learned.
  std::vector<std::pair<int, std::string>> learned;
  for (const std::pair<const std::string, int32_t>& held :
       state.character.proto().skill_levels()) {
    if (held.second <= 0) {
      continue;
    }
    int order = 0;
    bool hyper = false;
    for (const std::pair<const std::string, Skill>& entry : state.skills) {
      JobAdvancement book = state.character.BookHeldFor(entry.second);
      if (entry.second.name() == held.first &&
          book != JOB_ADVANCEMENT_UNSPECIFIED) {
        order = SkillOrderIn(entry.second, book);
        hyper = entry.second.hyper();
        break;
      }
    }
    learned.push_back(
        {order, absl::StrCat(held.first, " ", held.second, hyper ? "H" : "")});
  }
  std::sort(learned.begin(), learned.end());
  std::printf("\n  Book (%d skills, %d hyper SP unspent)\n",
              static_cast<int>(learned.size()), state.character.hyper_sp());
  for (int i = 0; i < static_cast<int>(learned.size()); ++i) {
    std::printf("%s%-28s", i % 3 == 0 ? "    " : "", learned[i].second.c_str());
    if (i % 3 == 2) {
      std::printf("\n");
    }
  }
  if (learned.size() % 3 != 0) {
    std::printf("\n");
  }
}

// Bag contents: the equip tab by piece and the Etc tab by stack. Both are
// capacities the shopper can run into, so counts matter as much as contents.
void PrintBag(const GameState& state) {
  std::map<std::string, int> equips;
  const InventoryInstance& bag = state.character.inventory();
  for (int i = 0; i < bag.size(); ++i) {
    equips[bag.equip_instance(i) == nullptr
               ? absl::StrCat(bag[i].prototype().name(), " (trace)")
               : bag[i].prototype().name()]++;
  }
  std::printf("\n  Equip tab (%d of %d slots)\n", bag.size(), kTabCapacity);
  for (const std::pair<const std::string, int>& entry : equips) {
    std::printf("    %-40s x%d\n", entry.first.c_str(), entry.second);
  }
  const std::vector<StackableItem>& etc = state.character.stackables();
  std::printf("  Etc tab (%d of %d stacks)\n", static_cast<int>(etc.size()),
              kTabCapacity);
  for (const StackableItem& stack : etc) {
    std::printf("    %-40s x%d\n", stack.prototype().name().c_str(),
                stack.count());
  }
  const std::vector<CurrencyAmount>& purse =
      state.character.currencies().entries();
  std::printf("  Currencies (%d)\n", static_cast<int>(purse.size()));
  for (const CurrencyAmount& held : purse) {
    std::printf("    %-40s x%lld\n", held.prototype().name().c_str(),
                static_cast<long long>(held.count()));
  }
}

// One equipped piece as a player reads it off the panel: name, slots used and
// stars.
void PrintWornRow(const EquipInstance& item) {
  const EquipPrototype& proto = item.prototype();
  // A symbol takes neither scrolls nor stars. It has a level and duplicates
  // banked toward the next, so the two columns show those instead.
  if (IsSymbol(proto)) {
    const ms::Equip& worn = item.equip_state();
    int level = SymbolLevel(worn);
    char rung[16];
    std::snprintf(rung, sizeof(rung), "Lv%d", level);
    char banked[16];
    std::snprintf(banked, sizeof(banked), "%d/%d", worn.symbol_exp(),
                  SymbolExpToNextLevel(proto, level));
    std::printf("    %-30s Lv%-4d %-8s %s\n", proto.name().c_str(),
                proto.required_level(), banked, rung);
    return;
  }
  int slots = TotalUpgradeSlots(proto);
  char stars[16];
  std::snprintf(stars, sizeof(stars), "%d*", item.stars());
  char scrolled[16];
  std::snprintf(scrolled, sizeof(scrolled), "%d/%d",
                slots - item.equip_state().remaining_upgrade_slots(), slots);
  std::printf("    %-30s Lv%-4d %-8s %s\n", proto.name().c_str(),
              proto.required_level(), scrolled, stars);
}

// A Hyper Stat allocation, listing stats with points in them. Sorted by field
// number, since a proto map iterates in any order and two runs of the sim
// should diff cleanly.
void PrintHyperRow(const char* label, const HyperStatPreset& preset) {
  std::vector<std::pair<int, int32_t>> spread;
  for (const std::pair<const int, int32_t>& entry : preset.levels()) {
    if (entry.second > 0) {
      spread.push_back(entry);
    }
  }
  std::sort(spread.begin(), spread.end());
  std::printf("    %-9s", label);
  int spent = 0;
  for (const std::pair<int, int32_t>& entry : spread) {
    HyperStatField field = static_cast<HyperStatField>(entry.first);
    std::printf("  %s %d",
                absl::AsciiStrToLower(HyperStatField_Name(field).substr(
                                          std::strlen("HYPER_STAT_FIELD_")))
                    .c_str(),
                entry.second);
    spent += HyperStatTotalCost(entry.second);
  }
  std::printf("   (%d points)\n", spent);
}

// The whole character, printed for reading rather than as a table: what a
// player would see with every panel open.
void PrintCharacterSheet(const Catalogs& catalogs, Job branch,
                         const Climb& climb) {
  GameState state = NewState(catalogs, 1);
  RestoreFinalCharacter(catalogs, climb, state);
  const Character& proto = state.character.proto();
  DerivedStats derived = DerivedStatsFor(state.character, state.skills);

  std::printf(
      "\nThe weakest branch's character, as the run left them -- most of a "
      "boss roster still\nstanding is usually one thing gone wrong rather "
      "than ten, and this is where to look.\n\n");
  char held[16];
  FormatShort(static_cast<double>(state.character.meso()), held, sizeof(held));
  std::printf("%s, Lv%d, %s played, %s meso held, %lld CombatPower\n",
              BranchName(branch).c_str(), proto.level(),
              Clock(climb.milestones[kNumMilestones - 1].seconds).c_str(), held,
              static_cast<long long>(PowerNow(state)));
  // Both presets: they differ in every lever a fight reads, and quoting the
  // farming preset against bosses makes a branch look ready for fights it can't
  // touch.
  DerivedStats bossing = DerivedStatsFor(state.character, state.skills, {},
                                         state.party, Activity::kBossing);
  std::printf("  HP %d   MP %d\n", derived.max_hp, derived.max_mp);
  const std::pair<const char*, const DerivedStats*> presets[] = {
      {"farming", &derived}, {"bossing", &bossing}};
  for (const std::pair<const char*, const DerivedStats*>& preset : presets) {
    std::printf(
        "    %-7s  crit %.0f%% at %.0f%%   boss %.0f%%   IED %.0f%%   "
        "damage %.0f%%\n",
        preset.first, 100.0 * preset.second->crit_rate,
        100.0 * preset.second->crit_dmg, 100.0 * preset.second->boss_pct,
        100.0 * preset.second->ied, 100.0 * preset.second->damage_pct);
  }

  std::printf("\n  Worn\n");
  for (const std::pair<const EquipSlot, const EquipInstance*>& entry :
       state.character.equipped()) {
    PrintWornRow(*entry.second);
  }
  // The list above is the farming preset; boss fights swap accessories.
  bool headed = false;
  for (const std::pair<const EquipSlot, const EquipInstance*>& entry :
       state.character.equipped(kBossGear)) {
    if (state.character.WornAt(kFarmGear, entry.first) == entry.second) {
      continue;
    }
    if (!headed) {
      std::printf("\n  Worn for bosses in place of the above\n");
      headed = true;
    }
    PrintWornRow(*entry.second);
  }

  std::printf("\n  Hyper Stats (%d points paid, by preset)\n",
              state.character.hyper_stat_points());
  PrintHyperRow("farming", PresetOf(proto.hyper_stats(), StatPreset::kFirst));
  PrintHyperRow("bossing", PresetOf(proto.hyper_stats(), StatPreset::kSecond));

  std::printf("\n  Inner Ability (%s honor held)\n",
              std::to_string(state.character.honor()).c_str());
  PrintAbilityRow("farming", climb.ability_farming, climb.farming_worth);
  PrintAbilityRow("bossing", climb.ability_bossing, climb.bossing_worth);

  PrintBook(state);
  PrintBag(state);
}

void DumpBaseline(const std::string& prefix, const Catalogs& catalogs,
                  const std::vector<Job>& branches,
                  const std::vector<std::vector<Climb>>& runs) {
  // 1. Boss timeline across every branch and seed.
  {
    std::ofstream out(prefix + "_boss_timeline.tsv");
    if (!out) {
      LOG(FATAL) << "can't write " << prefix << "_boss_timeline.tsv";
    }
    out << "branch\tseed\tboss_key\tdifficulty\tlabel\tunlock_level\ttotal_hp\t"
           "time_limit_s\tattempts\tclears\tfirst_attempt_level\t"
           "first_clear_level\tfirst_clear_day\tbest_done\tbest_clear_s\t"
           "best_power_i32\n";
    const std::vector<FightRow> fights = WithLiberation(LiveFights(catalogs));
    for (std::size_t b = 0; b < branches.size(); ++b) {
      const std::string bname = BranchName(branches[b]);
      for (const Climb& climb : runs[b]) {
        for (const FightRow& fight : fights) {
          const int64_t hp =
              fight.difficulty == nullptr
                  ? 0
                  : BossTotalHp(catalogs.mobs, *fight.difficulty);
          const int tl = fight.difficulty == nullptr
                             ? 0
                             : fight.difficulty->time_limit_seconds();
          const std::string diff_name = fight.difficulty == nullptr
                                            ? "Liberation"
                                            : fight.difficulty->name();
          auto it = climb.bosses.find(fight.key);
          int attempts = 0;
          int clears = 0;
          int first_att_lv = 0;
          int first_clr_lv = 0;
          double first_clr_day = -1.0;
          double best_done = 0.0;
          double best_s = 0.0;
          int best_p = 0;
          if (it != climb.bosses.end()) {
            attempts = it->second.attempts;
            clears = it->second.clears;
            first_att_lv = it->second.first_attempt_level;
            first_clr_lv = it->second.first_clear_level;
            first_clr_day = it->second.first_clear_seconds >= 0.0
                                ? it->second.first_clear_seconds / kDaySeconds
                                : -1.0;
            best_done = it->second.best_done;
            best_s = it->second.best_seconds;
            best_p = it->second.best_power;
          }
          out << bname << '\t' << climb.seed << '\t' << fight.boss << '\t'
              << diff_name << '\t' << fight.label << '\t' << fight.unlock_level
              << '\t' << hp << '\t' << tl << '\t' << attempts << '\t' << clears
              << '\t' << first_att_lv << '\t' << first_clr_lv << '\t'
              << absl::StrFormat("%.4f", first_clr_day) << '\t'
              << absl::StrFormat("%.6f", best_done) << '\t'
              << absl::StrFormat("%.2f", best_s) << '\t' << best_p << '\n';
        }
      }
    }
  }

  // 2. Run-level highlights (bag full day, peak CP vs final CP).
  {
    std::ofstream out(prefix + "_run_meta.tsv");
    if (!out) {
      LOG(FATAL) << "can't write " << prefix << "_run_meta.tsv";
    }
    out << "branch\tseed\tbag_first_full_day\tbag_first_full_level\t"
           "bag_first_full_symbols\tbag_first_full_traces\t"
           "bag_first_full_boss_cp\tpeak_boss_cp_day\tpeak_boss_cp\t"
           "final_boss_cp\tfinal_level\tfinal_bag_size\tfinal_booms\n";
    for (std::size_t b = 0; b < branches.size(); ++b) {
      const std::string bname = BranchName(branches[b]);
      for (const Climb& climb : runs[b]) {
        const BaselineData& bd = climb.baseline;
        const int64_t final_bcp =
            bd.daily.empty() ? 0 : bd.daily.back().boss_cp;
        const int final_lv = bd.daily.empty() ? 0 : bd.daily.back().level;
        const int final_bag =
            bd.daily.empty() ? 0 : bd.daily.back().equip_bag_size;
        out << bname << '\t' << climb.seed << '\t'
            << absl::StrFormat("%.4f", bd.bag_first_full_day) << '\t'
            << bd.bag_first_full_level << '\t' << bd.bag_first_full_symbols
            << '\t' << bd.bag_first_full_traces << '\t'
            << bd.bag_first_full_boss_cp << '\t'
            << absl::StrFormat("%.4f", bd.peak.exact_day) << '\t'
            << bd.peak.boss_cp << '\t' << final_bcp << '\t' << final_lv << '\t'
            << final_bag << '\t' << climb.booms << '\n';
      }
    }
  }

  // 3. Daily trajectory.
  {
    std::ofstream out(prefix + "_daily.tsv");
    if (!out) {
      LOG(FATAL) << "can't write " << prefix << "_daily.tsv";
    }
    out << "branch\tseed\tday\texact_day\tlevel\tcurrent_map\tboss_cp\t"
           "farm_cp\tfarm_cp_i32\tgms_cp\tarcane_force\tsacred_power\t"
           "meso_held\tmeso_earned_net\tmeso_earned_gross\tmeso_bosses\t"
           "spent_shop_gear\tspent_scrolls\tspent_stars\tspent_cubes\t"
           "spent_flames\tspent_symbols\tspent_replacements\tspent_copies\t"
           "spent_buffs_rent\tspent_buffs_own\tspent_familiars\t"
           "star_attempts\tstar_destroys\tbooms\tworn_star_pieces\t"
           "worn_stars_sum\tworn_stars_22plus\tboss_worn_count\tcubes_bought\t"
           "flames_bought\tsol_erda_energy_earned\tsol_erda_frags_earned\t"
           "sol_erda_frags_spent\thexa_total_lv\tboss_clears_total\t"
           "looks_total\tzero_spend_looks\tshopper_ppm\tequip_bag_size\t"
           "equip_bag_traces\tequip_bag_symbols\tbank_used\tetc_stacks\t"
           "emblem_worn\tfrenzy_owned\n";
    for (std::size_t b = 0; b < branches.size(); ++b) {
      const std::string bname = BranchName(branches[b]);
      for (const Climb& climb : runs[b]) {
        for (const BaselineDailyRow& r : climb.baseline.daily) {
          out << bname << '\t' << climb.seed << '\t' << r.day << '\t'
              << absl::StrFormat("%.4f", r.exact_day) << '\t' << r.level << '\t'
              << SanitizeTsv(r.current_map) << '\t' << r.boss_cp << '\t'
              << r.farm_cp << '\t' << r.farm_cp_i32 << '\t' << r.gms_cp << '\t'
              << r.arcane_force << '\t' << r.sacred_power << '\t' << r.meso_held
              << '\t' << r.meso_earned_net << '\t' << r.meso_earned_gross
              << '\t' << r.meso_bosses << '\t' << r.spent_shop_gear << '\t'
              << r.spent_scrolls << '\t' << r.spent_stars << '\t'
              << r.spent_cubes << '\t' << r.spent_flames << '\t'
              << r.spent_symbols << '\t' << r.spent_replacements << '\t'
              << r.spent_copies << '\t' << r.spent_buffs_rent << '\t'
              << r.spent_buffs_own << '\t' << r.spent_familiars << '\t'
              << r.star_attempts << '\t' << r.star_destroys << '\t' << r.booms
              << '\t' << r.worn_star_pieces << '\t' << r.worn_stars_sum << '\t'
              << r.worn_stars_22plus << '\t' << r.boss_worn_count << '\t'
              << r.cubes_bought << '\t' << r.flames_bought << '\t'
              << r.sol_erda_energy_earned << '\t' << r.sol_erda_frags_earned
              << '\t' << r.sol_erda_frags_spent << '\t' << r.hexa_total_lv
              << '\t' << r.boss_clears_total << '\t' << r.looks_total << '\t'
              << r.zero_spend_looks << '\t'
              << absl::StrFormat("%.6g", r.shopper_ppm) << '\t'
              << r.equip_bag_size << '\t' << r.equip_bag_traces << '\t'
              << r.equip_bag_symbols << '\t' << r.bank_used << '\t'
              << r.etc_stacks << '\t' << SanitizeTsv(r.emblem_worn) << '\t'
              << r.frenzy_owned << '\n';
        }
      }
    }
  }

  // 4. Snapshot summaries.
  {
    std::ofstream out(prefix + "_snap_summary.tsv");
    if (!out) {
      LOG(FATAL) << "can't write " << prefix << "_snap_summary.tsv";
    }
    out << "branch\tseed\tsnap\texact_day\tlevel\tjob_stage\tcurrent_map\t"
           "boss_cp\tfarm_cp\tfarm_cp_i32\tgms_cp\tboss_primary\t"
           "boss_secondary\tboss_attack\tboss_dmg_pct\tboss_boss_pct\t"
           "boss_final_dmg_pct\tboss_crit_rate\tboss_crit_dmg\tboss_ied\t"
           "boss_mastery\tfarm_meso_pct\tfarm_drop_pct\tboss_drop_pct\t"
           "shopper_ppm\tarcane_force\tsacred_power\tarcane_sym_sum\t"
           "sacred_sym_sum\tgrand_sacred_lv\tlegion_level\tlegion_rank\t"
           "legion_points\tnoblesse_sp\talts_count\tlinks\tfamiliars\trings\t"
           "soul\tmeso_held\tmeso_earned_net\tmeso_earned_gross\t"
           "meso_mobs_gross\tmeso_etc\tmeso_gear_sold\tmeso_bosses\t"
           "meso_alts\tspent_shop_gear\tspent_scrolls\tspent_stars\t"
           "spent_cubes\tspent_flames\tspent_symbols\tspent_replacements\t"
           "spent_copies\tspent_buffs_rent\tspent_buffs_own\tspent_familiars\t"
           "worn_star_pieces\tworn_stars_sum\tworn_stars_17plus\t"
           "worn_stars_20plus\tworn_stars_22plus\tboss_worn_count\t"
           "star_attempts\tstar_fails\tstar_destroys\tbooms\tstars_gained\t"
           "cubes_red\tcubes_black\tcubes_black_kept\tcubes_green\t"
           "cubes_white\tcubes_white_kept\tcubes_farm\tflames_burning\t"
           "flames_black\tflames_black_kept\tsymbol_levels\tfamiliars_levels\t"
           "familiars_cubes\tboxes_opened\tdropped_scrolls\thonor_spent\t"
           "honor_held\tv_points_spent\tv_points_held\tsol_erda_energy_held\t"
           "sol_erda_energy_spent\tsol_erda_energy_earned\tsol_erda_frags_"
           "held\t"
           "sol_erda_frags_spent\tsol_erda_frags_earned\thexa_nodes_total_lv\t"
           "hexa_nodes_maxed\thexa_nodes\thexa_stats\tequip_bag_size\t"
           "equip_bag_traces\tequip_bag_symbols\tbank_used\tetc_stacks\t"
           "looks_total\tzero_spend_looks\tfrenzy_owned\theld_spares_used\t"
           "spares_held\ttraces_held\tcurrencies_held\n";
    for (std::size_t b = 0; b < branches.size(); ++b) {
      const std::string bname = BranchName(branches[b]);
      for (const Climb& climb : runs[b]) {
        for (const BaselineSnapSummary& s : climb.baseline.summaries) {
          out << bname << '\t' << climb.seed << '\t' << s.snap_label << '\t'
              << absl::StrFormat("%.4f", s.exact_day) << '\t' << s.level << '\t'
              << s.job_stage << '\t' << SanitizeTsv(s.current_map) << '\t'
              << s.boss_cp << '\t' << s.farm_cp << '\t' << s.farm_cp_i32 << '\t'
              << s.gms_cp << '\t' << s.boss_primary << '\t' << s.boss_secondary
              << '\t' << s.boss_attack << '\t'
              << absl::StrFormat("%.4f", s.boss_dmg_pct) << '\t'
              << absl::StrFormat("%.4f", s.boss_boss_pct) << '\t'
              << absl::StrFormat("%.4f", s.boss_final_dmg_pct) << '\t'
              << absl::StrFormat("%.4f", s.boss_crit_rate) << '\t'
              << absl::StrFormat("%.4f", s.boss_crit_dmg) << '\t'
              << absl::StrFormat("%.6f", s.boss_ied) << '\t'
              << absl::StrFormat("%.4f", s.boss_mastery) << '\t'
              << absl::StrFormat("%.4f", s.farm_meso_pct) << '\t'
              << absl::StrFormat("%.4f", s.farm_drop_pct) << '\t'
              << absl::StrFormat("%.4f", s.boss_drop_pct) << '\t'
              << absl::StrFormat("%.6g", s.shopper_ppm) << '\t'
              << s.arcane_force << '\t' << s.sacred_power << '\t'
              << s.arcane_sym_sum << '\t' << s.sacred_sym_sum << '\t'
              << s.grand_sacred_lv << '\t' << s.legion_level << '\t'
              << s.legion_rank << '\t' << s.legion_points << '\t'
              << s.noblesse_sp << '\t' << s.alts_count << '\t'
              << SanitizeTsv(s.links_str) << '\t'
              << SanitizeTsv(s.familiars_str) << '\t'
              << SanitizeTsv(s.rings_str) << '\t' << SanitizeTsv(s.soul_str)
              << '\t' << s.meso_held << '\t' << s.meso_earned_net << '\t'
              << s.meso_earned_gross << '\t' << s.meso_mobs_gross << '\t'
              << s.meso_etc << '\t' << s.meso_gear_sold << '\t' << s.meso_bosses
              << '\t' << s.meso_alts << '\t' << s.spent_shop_gear << '\t'
              << s.spent_scrolls << '\t' << s.spent_stars << '\t'
              << s.spent_cubes << '\t' << s.spent_flames << '\t'
              << s.spent_symbols << '\t' << s.spent_replacements << '\t'
              << s.spent_copies << '\t' << s.spent_buffs_rent << '\t'
              << s.spent_buffs_own << '\t' << s.spent_familiars << '\t'
              << s.worn_star_pieces << '\t' << s.worn_stars_sum << '\t'
              << s.worn_stars_17plus << '\t' << s.worn_stars_20plus << '\t'
              << s.worn_stars_22plus << '\t' << s.boss_worn_count << '\t'
              << s.star_attempts << '\t' << s.star_fails << '\t'
              << s.star_destroys << '\t' << s.booms << '\t' << s.stars_gained
              << '\t' << s.cubes_red << '\t' << s.cubes_black << '\t'
              << s.cubes_black_kept << '\t' << s.cubes_green << '\t'
              << s.cubes_white << '\t' << s.cubes_white_kept << '\t'
              << s.cubes_farm << '\t' << s.flames_burning << '\t'
              << s.flames_black << '\t' << s.flames_black_kept << '\t'
              << s.symbol_levels << '\t' << s.familiars_levels << '\t'
              << s.familiars_cubes << '\t' << s.boxes_opened << '\t'
              << s.dropped_scrolls << '\t' << s.honor_spent << '\t'
              << s.honor_held << '\t' << s.v_points_spent << '\t'
              << s.v_points_held << '\t' << s.sol_erda_energy_held << '\t'
              << s.sol_erda_energy_spent << '\t' << s.sol_erda_energy_earned
              << '\t' << s.sol_erda_frags_held << '\t' << s.sol_erda_frags_spent
              << '\t' << s.sol_erda_frags_earned << '\t'
              << s.hexa_nodes_total_lv << '\t' << s.hexa_nodes_maxed << '\t'
              << SanitizeTsv(s.hexa_nodes_str) << '\t'
              << SanitizeTsv(s.hexa_stats_str) << '\t' << s.equip_bag_size
              << '\t' << s.equip_bag_traces << '\t' << s.equip_bag_symbols
              << '\t' << s.bank_used << '\t' << s.etc_stacks << '\t'
              << s.looks_total << '\t' << s.zero_spend_looks << '\t'
              << s.frenzy_owned << '\t' << SanitizeTsv(s.held_spares_used_str)
              << '\t' << SanitizeTsv(s.spares_held_str) << '\t'
              << SanitizeTsv(s.traces_held_str) << '\t'
              << SanitizeTsv(s.currencies_held_str) << '\n';
        }
      }
    }
  }

  // 5. Snapshot gear per slot.
  {
    std::ofstream out(prefix + "_snap_gear.tsv");
    if (!out) {
      LOG(FATAL) << "can't write " << prefix << "_snap_gear.tsv";
    }
    out << "branch\tseed\tsnap\texact_day\tpreset\tslot\titem_name\tset_label\t"
           "item_level\tstars\tmax_stars\tscroll_successes\topen_slots\t"
           "scroll_att\tsymbol_level\tsymbol_exp\tsymbol_next\tmain_rank\t"
           "main_pct\tmain_lines\tbonus_rank\tbonus_pct\tbonus_lines\t"
           "flame_score\tflame_lines\tspares_held\theld_spares_used\n";
    for (std::size_t b = 0; b < branches.size(); ++b) {
      const std::string bname = BranchName(branches[b]);
      for (const Climb& climb : runs[b]) {
        for (const BaselineGearRow& g : climb.baseline.gear) {
          out << bname << '\t' << climb.seed << '\t' << g.snap_label << '\t'
              << absl::StrFormat("%.4f", g.exact_day) << '\t' << g.preset
              << '\t' << g.slot << '\t' << SanitizeTsv(g.item_name) << '\t'
              << SanitizeTsv(g.set_label) << '\t' << g.item_level << '\t'
              << g.stars << '\t' << g.max_stars << '\t' << g.scroll_successes
              << '\t' << g.open_slots << '\t' << g.scroll_att << '\t'
              << g.symbol_level << '\t' << g.symbol_exp << '\t' << g.symbol_next
              << '\t' << g.main_rank << '\t' << g.main_pct << '\t'
              << SanitizeTsv(g.main_lines) << '\t' << g.bonus_rank << '\t'
              << g.bonus_pct << '\t' << SanitizeTsv(g.bonus_lines) << '\t'
              << g.flame_score << '\t' << SanitizeTsv(g.flame_lines) << '\t'
              << g.spares_held << '\t' << g.held_spares_used << '\n';
        }
      }
    }
  }

  // 6. Snapshot boss gaps.
  {
    std::ofstream out(prefix + "_snap_bosses.tsv");
    if (!out) {
      LOG(FATAL) << "can't write " << prefix << "_snap_bosses.tsv";
    }
    out << "branch\tseed\tsnap\texact_day\tboss_key\tdifficulty\tlabel\t"
           "unlock_level\tchar_level\tmax_mob_level\tentry_ok\treq_af\t"
           "owned_af\treq_sf_max\towned_sf\tforce_mult_min\tforce_mult_max\t"
           "level_mult_min\tboss_pdr\tchar_ied\tied_mult\ttotal_hp\t"
           "time_limit_s\treq_dpm\tcleared_so_far\tattempts_so_far\t"
           "best_done_so_far\tfirst_clear_day\traw_dpm\traw_implied_s\t"
           "raw_gap_ratio\traw_gap_if_full_force\traw_gap_if_max_force\t"
           "raw_gap_if_equal_level\tfull_sim_ran\tsim_won\tsim_clear_s\t"
           "sim_done_frac\tsim_phase_reached\tsim_exact_gap_ratio\t"
           "mechanics_tax_ratio\tblocking_gate\n";
    for (std::size_t b = 0; b < branches.size(); ++b) {
      const std::string bname = BranchName(branches[b]);
      for (const Climb& climb : runs[b]) {
        for (const BaselineBossGapRow& r : climb.baseline.boss_gaps) {
          out << bname << '\t' << climb.seed << '\t' << r.snap_label << '\t'
              << absl::StrFormat("%.4f", r.exact_day) << '\t' << r.boss_key
              << '\t' << r.difficulty << '\t' << SanitizeTsv(r.label) << '\t'
              << r.unlock_level << '\t' << r.char_level << '\t'
              << r.max_mob_level << '\t' << r.entry_ok << '\t' << r.req_af
              << '\t' << r.owned_af << '\t' << r.req_sf_max << '\t'
              << r.owned_sf << '\t' << absl::StrFormat("%.4f", r.force_mult_min)
              << '\t' << absl::StrFormat("%.4f", r.force_mult_max) << '\t'
              << absl::StrFormat("%.4f", r.level_mult_min) << '\t' << r.boss_pdr
              << '\t' << absl::StrFormat("%.6f", r.char_ied) << '\t'
              << absl::StrFormat("%.6f", r.ied_mult) << '\t' << r.total_hp
              << '\t' << r.time_limit_s << '\t'
              << absl::StrFormat("%.6g", r.req_dpm) << '\t' << r.cleared_so_far
              << '\t' << r.attempts_so_far << '\t'
              << absl::StrFormat("%.6f", r.best_done_so_far) << '\t'
              << absl::StrFormat("%.4f", r.first_clear_day) << '\t'
              << absl::StrFormat("%.6g", r.raw_dpm) << '\t'
              << absl::StrFormat("%.2f", r.raw_implied_s) << '\t'
              << absl::StrFormat("%.4f", r.raw_gap_ratio) << '\t'
              << absl::StrFormat("%.4f", r.raw_gap_if_full_force) << '\t'
              << absl::StrFormat("%.4f", r.raw_gap_if_max_force) << '\t'
              << absl::StrFormat("%.4f", r.raw_gap_if_equal_level) << '\t'
              << r.full_sim_ran << '\t' << r.sim_won << '\t'
              << absl::StrFormat("%.2f", r.sim_clear_s) << '\t'
              << absl::StrFormat("%.6f", r.sim_done_frac) << '\t'
              << r.sim_phase_reached << '\t'
              << absl::StrFormat("%.4f", r.sim_exact_gap_ratio) << '\t'
              << absl::StrFormat("%.4f", r.mechanics_tax_ratio) << '\t'
              << r.blocking_gate << '\n';
        }
      }
    }
  }
}

// The branches to climb: those that take a 4th advancement, or the one(s)
// --branch names (comma-separated). A branch that stops earlier was never built
// to reach the cap, so measuring it past its own advancement measures a build
// nobody plays.
std::vector<Job> BranchesToClimb() {
  const std::string& name = absl::GetFlag(FLAGS_branch);
  if (!name.empty()) {
    std::vector<Job> wanted;
    for (absl::string_view part :
         absl::StrSplit(name, ',', absl::SkipEmpty())) {
      wanted.push_back(
          ParseBranch(std::string(absl::StripAsciiWhitespace(part))));
    }
    return wanted;
  }
  std::vector<Job> wanted;
  for (Job branch : EveryBranch()) {
    if (StageOf(branch) >= 4 &&
        (!absl::GetFlag(FLAGS_sixth_job_only) || SixthJobWritten(branch))) {
      wanted.push_back(branch);
    }
  }
  return wanted;
}

// The run the tables report for a branch: the one with the median time to the
// cap. An average of several climbs is a climb nobody played, and the tables
// should read as one character's.
int TypicalRun(const std::vector<Climb>& runs) {
  std::vector<std::pair<double, int>> by_time;
  for (int i = 0; i < static_cast<int>(runs.size()); ++i) {
    double capped = runs[i].milestones[kNumMilestones - 1].seconds;
    // Never reached sorts last, not first.
    by_time.push_back(
        {capped < 0.0 ? std::numeric_limits<double>::infinity() : capped, i});
  }
  std::sort(by_time.begin(), by_time.end());
  return by_time[by_time.size() / 2].second;
}

// One line: how many of `runs` met a target, and where the typical run met it.
void PrintTarget(const std::string& label, int met, int total,
                 const std::string& typical) {
  std::printf("  %-46s %2d/%-2d runs   %s\n", label.c_str(), met, total,
              typical.c_str());
}

// Whether the character can afford the gear the cap requires, stated against
// the targets rather than left for the reader to work out from the tables.
void PrintTargets(const std::vector<Job>& branches,
                  const std::vector<std::vector<Climb>>& runs) {
  std::printf(
      "\nWhat each branch reached, over every run of it. The last column is "
      "the typical run --\nthe one whose climb to the cap took the middling "
      "time.\n");
  for (int i = 0; i < static_cast<int>(branches.size()); ++i) {
    const std::vector<Climb>& all = runs[i];
    const Climb& typical = all[TypicalRun(all)];
    int total = static_cast<int>(all.size());
    std::printf("\n%s\n", BranchName(branches[i]).c_str());

    int ten_star = 0;
    int frozen = 0;
    for (const Climb& climb : all) {
      ten_star += climb.ten_star_level > 0 ? 1 : 0;
      frozen += climb.frozen_set_level > 0 ? 1 : 0;
    }
    PrintTarget("weapon at 10 stars by the cap", ten_star, total,
                typical.ten_star_level == 0
                    ? "never"
                    : "Lv" + std::to_string(typical.ten_star_level));
    PrintTarget(
        "Frozen Set complete by the cap", frozen, total,
        typical.frozen_set_level == 0
            ? std::to_string(typical.milestones[kNumMilestones - 1].frozen) +
                  " of " + std::to_string(typical.frozen_set_size)
            : "Lv" + std::to_string(typical.frozen_set_level));

    if (typical.endgame_seconds > 0.0) {
      char earned[16];
      FormatShort(static_cast<double>(typical.endgame_earned), earned,
                  sizeof(earned));
      std::printf(
          "  %-46s %-12s %d* weapon, %d of %d Frozen, %d Boss acc.\n",
          ("after " + Clock(typical.endgame_seconds) + " at the cap").c_str(),
          (std::string(earned) + " earned").c_str(), typical.endgame_stars,
          typical.endgame_frozen, typical.frozen_set_size,
          typical.endgame_boss_set);
      char spent[16];
      FormatShort(static_cast<double>(typical.endgame_spent), spent,
                  sizeof(spent));
      std::printf(
          "  %-46s %-12s %d of %d pieces scrolled out, %.1f* mean, %d "
          "booms, %d souls (%s)\n",
          "  spent on gear", spent, typical.endgame_scrolled,
          typical.endgame_pieces,
          typical.endgame_pieces == 0
              ? 0.0
              : static_cast<double>(typical.endgame_stars_worn) /
                    typical.endgame_pieces,
          typical.booms, typical.souls, typical.soul.c_str());
      std::printf(
          "  %-46s %d boxes opened, %d dropped scrolls used, rings: %s\n",
          "  from boss boxes", typical.ledger.boxes_opened,
          typical.ledger.dropped_scrolls, typical.rings.c_str());
      std::printf("  %-46s %d levels, %d cubes: %s\n", "  familiars",
                  typical.ledger.familiars.levels,
                  typical.ledger.familiars.cubes, typical.familiars.c_str());
      std::printf("  %-46s %s\n", "  farmed", typical.money_map.c_str());
    }
  }
}

// One alt climb per line a main could level, for each distinct run seed in the
// sweep, so every (branch, seed) run depends only on its own seed regardless of
// --runs or --seed offset.
std::vector<AltLadders> ClimbAlts(const Catalogs& catalogs,
                                  const std::vector<std::string>& maps,
                                  unsigned int base_seed, int per_branch) {
  // One alt a line: the line's link skill is the same whichever branch
  // carries it.
  std::map<Job, Job> by_line;
  for (Job branch : EveryBranch()) {
    if (StageOf(branch) >= 4) {
      by_line[LineOf(branch)] = branch;
    }
  }
  std::vector<Job> lines;
  for (const std::pair<const Job, Job>& entry : by_line) {
    lines.push_back(entry.second);
  }
  const int line_count = static_cast<int>(lines.size());
  std::vector<AltLadder> climbed(per_branch * line_count);
  ParallelFor(per_branch * line_count, [&](int k) {
    const int run_index = k / line_count;
    const int line_index = k % line_count;
    climbed[k] =
        ClimbAlt(catalogs, lines[line_index], maps, base_seed + run_index);
  });
  std::vector<AltLadders> by_run(per_branch);
  for (int r = 0; r < per_branch; ++r) {
    for (int i = 0; i < line_count; ++i) {
      by_run[r][LineOf(lines[i])] = climbed[r * line_count + i];
    }
  }
  return by_run;
}

// What each line's alt takes to reach each rung, then which rungs each main
// took and what they cost it.
void PrintAlts(const AltLadders& ladders, const std::vector<Job>& branches,
               const std::vector<Climb>& climbs) {
  if (ladders.empty()) {
    return;
  }
  std::printf(
      "\nAlts, climbed once per line with burning: playtime and meso kept on "
      "reaching each\nlink rung.\n\n%-13s",
      "line");
  for (int level : kLinkRungLevels) {
    std::printf(" %9s %9s", absl::StrCat("Lv", level).c_str(), "kept");
  }
  std::printf("\n");
  for (const std::pair<const Job, AltLadder>& entry : ladders) {
    std::printf("%-13s", BranchName(entry.first).c_str());
    for (int rung = 0; rung < kLinkRungsPerLine; ++rung) {
      char kept[16];
      FormatShort(static_cast<double>(entry.second.meso[rung]), kept,
                  sizeof(kept));
      std::printf(" %9s %9s", Clock(entry.second.seconds[rung]).c_str(), kept);
    }
    std::printf("\n");
  }
  std::printf(
      "\nThe rungs each main took, when, and the farming they cost it.\n\n");
  std::printf("%-13s %9s %9s  %s\n", "branch", "farming", "kept", "rungs");
  for (int i = 0; i < static_cast<int>(branches.size()); ++i) {
    double cost = 0.0;
    std::vector<std::string> taken;
    for (const AltBought& alt : climbs[i].alts) {
      cost += alt.seconds;
      taken.push_back(absl::StrCat(BranchName(alt.line), " ", alt.level, " d",
                                   static_cast<int>(alt.at / kDaySeconds)));
    }
    char kept[16];
    FormatShort(static_cast<double>(climbs[i].ledger.alt_meso), kept,
                sizeof(kept));
    std::printf("%-13s %9s %9s  %s\n", BranchName(branches[i]).c_str(),
                Clock(cost).c_str(), kept,
                taken.empty() ? "-" : absl::StrJoin(taken, ", ").c_str());
  }
}

// Where this sweep's climbs are saved. Computed once, because preparing the
// directory deletes another build's files, and two threads doing that at once
// would delete each other's.
Checkpointing PrepareCheckpoints() {
  Checkpointing saves;
  saves.level = absl::GetFlag(FLAGS_checkpoint_at);
  if (saves.level <= 0) {
    return saves;
  }
  saves.stamp = CheckpointStamp();
  saves.dir = PrepareCheckpointDir("progression_sim", saves.stamp);
  if (saves.dir.empty()) {
    LOG(WARNING) << "no checkpoint directory; climbing the whole way";
    saves.level = 0;
  }
  return saves;
}

void Run() {
  Catalogs catalogs = LoadCatalogs();
  g_fid_boss_sol_erda_edits = 0;
  g_fid_boss_minor_edits = 0;
  if (absl::GetFlag(FLAGS_fid_boss_sol_erda)) {
    g_fid_boss_sol_erda_edits = ApplyFidelityBossSolErda(catalogs.bosses);
  }
  if (absl::GetFlag(FLAGS_fid_boss_minor)) {
    g_fid_boss_minor_edits =
        ApplyFidelityBossMinor(catalogs.mobs, catalogs.bosses);
  }
  std::vector<std::string> maps = HuntingGrounds(catalogs);
  std::vector<Job> branches = BranchesToClimb();
  int per_branch = std::max(1, absl::GetFlag(FLAGS_runs));

  // Each run climbs its own character, so they all run at once. Rows are
  // printed afterwards in the table's order, not the order threads finished.
  int count = static_cast<int>(branches.size());
  const std::string stats_out = absl::GetFlag(FLAGS_stats_out);
  if (!stats_out.empty() && absl::GetFlag(FLAGS_checkpoint_at) > 0) {
    LOG(ERROR) << "--stats_out can't be combined with --checkpoint_at";
    return;
  }
  Checkpointing saves = PrepareCheckpoints();
  // The alt climbs go first, on the whole pool: run beside the mains, they
  // shared one thread with sixteen climbs, and every main waited ~20s on them
  // at the Link Skills level.
  const bool alts = absl::GetFlag(FLAGS_alts);
  const unsigned int base_seed =
      static_cast<unsigned int>(absl::GetFlag(FLAGS_seed));
  std::vector<std::promise<AltLadders>> climbed(per_branch);
  std::vector<std::shared_future<AltLadders>> ladders;
  ladders.reserve(per_branch);
  for (int r = 0; r < per_branch; ++r) {
    ladders.push_back(climbed[r].get_future().share());
  }
  if (alts) {
    std::vector<AltLadders> by_run =
        ClimbAlts(catalogs, maps, base_seed, per_branch);
    for (int r = 0; r < per_branch; ++r) {
      climbed[r].set_value(std::move(by_run[r]));
    }
  }
  std::vector<std::vector<Climb>> runs(count, std::vector<Climb>(per_branch));
  // Longest first, so the last climbs to finish aren't the slow ones: a job
  // with its 6th written climbs past 260 and plays its HEXA Matrix, about
  // half as long again as the rest. Which climb lands in which slot doesn't
  // change: the order only schedules.
  std::vector<int> order(count * per_branch);
  std::iota(order.begin(), order.end(), 0);
  std::stable_partition(order.begin(), order.end(), [&](int i) {
    return SixthJobWritten(branches[i % count]);
  });
  ParallelFor(count * per_branch, [&](int k) {
    const int i = order[k];
    const int run_index = i / count;
    unsigned int seed = base_seed + run_index;
    runs[i % count][run_index] =
        Play(catalogs, branches[i % count], maps, seed, saves,
             alts ? &ladders[run_index] : nullptr);
  });

  if (!stats_out.empty()) {
    std::string rows;
    for (const std::vector<Climb>& branch : runs) {
      for (const Climb& climb : branch) {
        AppendStatsRows(climb.stats, &rows);
      }
    }
    std::ofstream(stats_out) << rows;
  }

  const std::string decompose_out = absl::GetFlag(FLAGS_power_decompose_out);
  if (!decompose_out.empty()) {
    std::string rows = PowerDecompositionHeader();
    for (const std::vector<Climb>& branch : runs) {
      for (const Climb& climb : branch) {
        rows.append(climb.decompose_rows);
      }
    }
    std::ofstream(decompose_out) << rows;
  }

  std::vector<Climb> typical;
  for (int i = 0; i < count; ++i) {
    typical.push_back(runs[i][TypicalRun(runs[i])]);
  }

  if (absl::GetFlag(FLAGS_playtime)) {
    PrintPlaytime(catalogs, branches, typical);
    PrintMeso(branches, typical);
    PrintHonor(branches, typical);
    PrintAbility(branches, typical);
  }
  if (absl::GetFlag(FLAGS_ledger)) {
    PrintLedger(branches, typical);
  }

  // The Frozen table skips branches that stop at their 2nd job (only reachable
  // through --branch): a 2nd job stays off the top maps, and the cape only
  // drops up there.
  PrintFrozenDrops(branches, typical);
  PrintTokenOdds(branches.data(), typical, count);
  PrintTargets(branches, runs);
  if (absl::GetFlag(FLAGS_boss_report)) {
    PrintBossTimeline(catalogs, branches, typical);
    PrintMesoLedger(branches, typical);
    PrintRunQuotes(branches, typical);
    PrintAlts(alts ? ladders[0].get() : AltLadders(), branches, typical);
    PrintCubing(branches, typical);
    PrintFlaming(branches, typical);
    PrintPotentialLevels(branches, typical);
    PrintDefence(catalogs, branches, typical);
    int weakest = WeakestBranch(catalogs, typical);
    PrintCharacterSheet(catalogs, branches[weakest], typical[weakest]);
  }
  PrintBossReadiness(catalogs, branches, typical);
  if (absl::GetFlag(FLAGS_drop_use)) {
    PrintDropUse(catalogs, runs);
    PrintLeftovers(runs);
    PrintScrollWaits(runs);
  }
  if (!absl::GetFlag(FLAGS_potential_dump).empty()) {
    DumpPotentials(absl::GetFlag(FLAGS_potential_dump), branches, typical);
  }
  if (!absl::GetFlag(FLAGS_baseline_dump).empty()) {
    DumpBaseline(absl::GetFlag(FLAGS_baseline_dump), catalogs, branches, runs);
  }
}

}  // namespace
}  // namespace ms

int main(int argc, char** argv) {
  absl::ParseCommandLine(argc, argv);
  if (absl::GetFlag(FLAGS_threads) > 0) {
    ms::SetParallelThreads(absl::GetFlag(FLAGS_threads));
  }
  ms::SetExact(absl::GetFlag(FLAGS_exact));
  ms::PolicyConfig policy;
  policy.fix_bag_overflow = absl::GetFlag(FLAGS_fix_bag_overflow);
  policy.fix_accessory_overwrite = absl::GetFlag(FLAGS_fix_accessory_overwrite);
  policy.fix_frenzy_purchase = absl::GetFlag(FLAGS_fix_frenzy_purchase);
  policy.smart_equip = absl::GetFlag(FLAGS_policy_smart_equip);
  policy.safe_stars = absl::GetFlag(FLAGS_policy_safe_stars);
  policy.sacred_force = absl::GetFlag(FLAGS_policy_sacred_force);
  policy.hexa_ia_legion = absl::GetFlag(FLAGS_policy_hexa_ia_legion);
  policy.unblock_23star = absl::GetFlag(FLAGS_policy_unblock_23star);
  policy.familiar_guard = absl::GetFlag(FLAGS_policy_familiar_guard);
  policy.roi_budget = absl::GetFlag(FLAGS_policy_roi_budget);
  policy.boss_tracking = absl::GetFlag(FLAGS_policy_boss_tracking);
  policy.endgame_tuning = absl::GetFlag(FLAGS_policy_endgame_tuning);
  ms::SetPolicy(policy);
  {
    ms::FidelityConfig cfg;
    cfg.fix_wap_meso = absl::GetFlag(FLAGS_fid_wap_meso);
    cfg.equip_drop_cap = absl::GetFlag(FLAGS_fid_equip_drop_cap);
    cfg.heroic_fd = absl::GetFlag(FLAGS_fid_heroic_fd);
    cfg.emblem_no_boss = absl::GetFlag(FLAGS_fid_emblem_no_boss);
    cfg.exp_level_mult = absl::GetFlag(FLAGS_fid_exp_level_mult);
    ms::SetFidelityConfig(cfg);
  }
  // The daily reset reads local time; see kSimEpoch.
  setenv("TZ", "UTC", /*overwrite=*/1);
  tzset();
  ms::Run();
  return 0;
}
