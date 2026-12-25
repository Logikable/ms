#include "analysis/progression/report_gear.h"

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <fstream>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "absl/log/log.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/str_join.h"
#include "analysis/plan/ability_plan.h"
#include "analysis/plan/gear_plan.h"
#include "analysis/plan/hyper_plan.h"
#include "analysis/plan/skill_plan.h"
#include "analysis/progression/climb_record.h"
#include "analysis/progression/farm.h"
#include "analysis/progression/gear_reached.h"
#include "analysis/progression/potentials.h"
#include "analysis/sim_boss.h"
#include "analysis/sim_checkpoint.pb.h"
#include "analysis/sim_format.h"
#include "analysis/sim_jobs.h"
#include "analysis/sim_world.h"
#include "src/character/account/noblesse_plan.h"
#include "src/character/character_stats.h"
#include "src/character/stat_preset.h"
#include "src/combat/boss/liberation.h"
#include "src/game_state.h"
#include "src/item/upgrade/flame.h"
#include "src/item/upgrade/potential.h"
#include "src/protos/boss.pb.h"
#include "src/protos/character.pb.h"
#include "src/protos/equip.pb.h"
#include "src/protos/familiar.pb.h"

namespace ms {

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
    state.bosses = catalogs.bosses;
    state.character.RestoreFrom(climbs[i].final_character, state.equips,
                                state.items);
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

namespace {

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

}  // namespace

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

}  // namespace ms
