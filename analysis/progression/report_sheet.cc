#include "analysis/progression/report_sheet.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "absl/strings/ascii.h"
#include "absl/strings/str_cat.h"
#include "analysis/plan/ability_plan.h"
#include "analysis/plan/hyper_plan.h"
#include "analysis/plan/skill_plan.h"
#include "analysis/progression/climb_record.h"
#include "analysis/progression/farm.h"
#include "analysis/progression/report_bosses.h"
#include "analysis/progression/report_climb.h"
#include "analysis/progression/report_format.h"
#include "analysis/sim_format.h"
#include "analysis/sim_gear.h"
#include "analysis/sim_jobs.h"
#include "analysis/sim_world.h"
#include "src/character/account/familiar.h"
#include "src/character/account/legion.h"
#include "src/character/account/link.h"
#include "src/character/account/noblesse_plan.h"
#include "src/character/character_stats.h"
#include "src/character/force/symbol.h"
#include "src/character/inner_ability.h"
#include "src/character/matrix/hyper_stats.h"
#include "src/character/stat_preset.h"
#include "src/combat/boss/liberation.h"
#include "src/combat/damage.h"
#include "src/game_state.h"
#include "src/item/currency.h"
#include "src/item/equip_instance.h"
#include "src/item/item.h"
#include "src/protos/character.pb.h"
#include "src/protos/equip.pb.h"
#include "src/protos/skill.pb.h"

namespace ms {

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

namespace {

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

}  // namespace

void PrintCharacterSheet(const Catalogs& catalogs, Job branch,
                         const Climb& climb) {
  GameState state = NewState(catalogs, 1);
  state.bosses = catalogs.bosses;
  state.character.RestoreFrom(climb.final_character, state.equips, state.items);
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

}  // namespace ms
