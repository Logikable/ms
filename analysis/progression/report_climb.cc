#include "analysis/progression/report_climb.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "absl/flags/flag.h"
#include "absl/strings/ascii.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/str_join.h"
#include "analysis/plan/ability_plan.h"
#include "analysis/plan/alt_plan.h"
#include "analysis/plan/gear_plan.h"
#include "analysis/plan/hyper_plan.h"
#include "analysis/plan/skill_plan.h"
#include "analysis/progression/climb_record.h"
#include "analysis/progression/farm.h"
#include "analysis/progression/flags.h"
#include "analysis/progression/report_format.h"
#include "analysis/sim_format.h"
#include "analysis/sim_jobs.h"
#include "analysis/sim_world.h"
#include "src/character/account/link.h"
#include "src/character/account/noblesse_plan.h"
#include "src/character/inner_ability.h"
#include "src/combat/boss/liberation.h"
#include "src/game_state.h"
#include "src/protos/boss.pb.h"
#include "src/protos/character.pb.h"

namespace ms {
namespace {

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

}  // namespace

void PrintTokenOdds(const std::vector<Job>& branches,
                    const std::vector<Climb>& climbs) {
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
  for (int i = 0; i < static_cast<int>(branches.size()); ++i) {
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

namespace {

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

}  // namespace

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

void PrintAbility(const std::vector<Job>& branches,
                  const std::vector<Climb>& climbs) {
  std::printf(
      "\nThe Inner Ability each climb rolled itself into. What a line is "
      "worth is measured on the\ncharacter who rolls for it -- the crowd for "
      "farming, the fight for bossing, taken again\nwhenever they outgrow "
      "it -- and the pool is spent chasing the one line legendary can\nput in "
      "the "
      "top slot, the only slot that ever carries the ability's rank.\n");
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

namespace {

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

}  // namespace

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

}  // namespace ms
