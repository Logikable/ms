#include "analysis/progression/report_drops.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "absl/strings/str_cat.h"
#include "absl/strings/str_format.h"
#include "analysis/drop_use.h"
#include "analysis/plan/ability_plan.h"
#include "analysis/plan/hyper_plan.h"
#include "analysis/plan/skill_plan.h"
#include "analysis/progression/climb_record.h"
#include "analysis/progression/report_format.h"
#include "analysis/sim_format.h"
#include "analysis/sim_jobs.h"
#include "analysis/sim_world.h"
#include "analysis/star_force_curve.h"
#include "src/character/account/noblesse_plan.h"
#include "src/combat/boss/liberation.h"
#include "src/game_state.h"
#include "src/item/equip_instance.h"
#include "src/item/item.h"
#include "src/protos/boss.pb.h"
#include "src/protos/character.pb.h"
#include "src/protos/equip.pb.h"
#include "src/protos/mob.pb.h"

namespace ms {
namespace {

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

template <typename RowMap>
std::map<std::string, std::string> CollectDropRates(const Catalogs& catalogs,
                                                    const RowMap& rows) {
  std::map<std::string, std::string> rates;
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
  return rates;
}

}  // namespace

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
  std::map<std::string, std::string> rates = CollectDropRates(catalogs, rows);
  std::map<std::string, const EquipPrototype*> pieces;
  for (const auto& [key, equip] : catalogs.equips) {
    pieces[equip.name()] = &equip;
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

namespace {

// One line: how many of `runs` met a target, and where the typical run met it.
void PrintTarget(const std::string& label, int met, int total,
                 const std::string& typical) {
  std::printf("  %-46s %2d/%-2d runs   %s\n", label.c_str(), met, total,
              typical.c_str());
}

}  // namespace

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

}  // namespace ms
