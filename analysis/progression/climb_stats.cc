#include "analysis/progression/climb_stats.h"

#include <algorithm>
#include <cstddef>
#include <map>
#include <string>
#include <utility>

#include "absl/strings/ascii.h"
#include "absl/strings/str_cat.h"
#include "analysis/plan/ability_plan.h"
#include "analysis/plan/gear_plan.h"
#include "analysis/plan/hyper_plan.h"
#include "analysis/plan/skill_plan.h"
#include "analysis/progression/climb_record.h"
#include "analysis/progression/farm.h"
#include "analysis/progression/session.h"
#include "analysis/run_stats.h"
#include "analysis/sim_gear.h"
#include "analysis/sim_world.h"
#include "src/character/account/familiar.h"
#include "src/character/account/legion.h"
#include "src/character/account/link.h"
#include "src/character/account/noblesse_plan.h"
#include "src/character/character.h"
#include "src/character/inner_ability.h"
#include "src/character/matrix/hyper_stats.h"
#include "src/character/stat_preset.h"
#include "src/combat/boss/liberation.h"
#include "src/game_state.h"
#include "src/item/equip_instance.h"
#include "src/item/upgrade/flame.h"
#include "src/item/upgrade/potential.h"
#include "src/protos/character.pb.h"
#include "src/protos/equip.pb.h"

namespace ms {
namespace {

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
    if (log.first_clear_seconds >= 0.0) {
      stats.Add(absl::StrCat("boss_first_clear_day/", log.label),
                log.first_clear_seconds / kDaySeconds);
      stats.Add(absl::StrCat("boss_first_clear_level/", log.label),
                log.first_clear_level);
    }
  }
}

}  // namespace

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

  return stats;
}

}  // namespace ms
