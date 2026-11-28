#include "src/frontend/screens/hexa/hexa_stat_card.h"

#include <algorithm>
#include <cstdio>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "ftxui/dom/elements.hpp"
#include "src/character/matrix/hexa_stat.h"
#include "src/frontend/widgets/chrome.h"
#include "src/frontend/widgets/text/colors.h"
#include "src/frontend/widgets/text/format.h"
#include "src/frontend/widgets/text/game_names.h"
#include "src/frontend/widgets/text/text_columns.h"
#include "src/protos/character.pb.h"

namespace ms {
namespace {

constexpr char kChanceHeading[] = "Chance";
constexpr char kLevelHeading[] = "Level";
// "35.0%" and "10/10" both fit under their headings.
constexpr int kChanceWidth = 6;
constexpr int kLevelWidth = 5;
constexpr int kGap = 2;

std::string StatText(HexaStat stat, int level, bool primary,
                     StatField main_stat) {
  const std::string bonus = HexaStatBonusText(stat, level, primary);
  return HexaStatName(stat, main_stat) + (bonus.empty() ? "" : " " + bonus);
}

// Every stat at every level in both places, so the columns sit in the same
// place on every card.
int StatWidth(StatField main_stat) {
  int widest = 0;
  for (int i = HEXA_STAT_UNSPECIFIED + 1; i <= HexaStat_MAX; ++i) {
    for (int level = 1; level <= kHexaStatMaxLevel; ++level) {
      for (bool primary : {true, false}) {
        widest =
            std::max(widest, TextColumns(StatText(static_cast<HexaStat>(i),
                                                  level, primary, main_stat)));
      }
    }
  }
  return widest;
}

// A full node rolls nothing, so it shows a dash rather than three 0.0%s; a
// single stat at 10 in a node still rolling reads 0.0%.
std::string ChanceText(double chance, bool node_full) {
  if (node_full) {
    return "—";
  }
  char buffer[16];
  std::snprintf(buffer, sizeof(buffer), "%.1f%%", chance * 100.0);
  return buffer;
}

ftxui::Element Columns(ftxui::Element stat, int stat_width,
                       const std::string& chance, const std::string& level) {
  return ftxui::hbox({
      std::move(stat) | ftxui::size(ftxui::WIDTH, ftxui::EQUAL, stat_width),
      ftxui::text(std::string(kGap, ' ') + PadLeft(chance, kChanceWidth) +
                  std::string(kGap, ' ') + PadLeft(level, kLevelWidth) + " "),
  });
}

// The whole width of a row: the stat, then the chance and level columns.
int RowWidth(int stat_width) {
  return stat_width + kGap + kChanceWidth + kGap + kLevelWidth + 1;
}

// GMS's thin gauge under each stat: the row's width less a column each side,
// rounded down to whole levels, in the stat's own M or A colour.
ftxui::Element LevelBar(int level, ftxui::Color colour, int row_width) {
  const int per_level = (row_width - 2) / kHexaStatMaxLevel;
  const int margin = (row_width - per_level * kHexaStatMaxLevel) / 2;
  std::string filled;
  std::string empty;
  for (int i = 0; i < per_level * level; ++i) {
    filled += "━";
  }
  for (int i = 0; i < per_level * (kHexaStatMaxLevel - level); ++i) {
    empty += "─";
  }
  return ftxui::hbox({
      ftxui::text(std::string(margin, ' ')),
      ftxui::text(filled) | ftxui::color(colour),
      ftxui::text(empty) | ftxui::dim,
      ftxui::filler(),
  });
}

void AddStat(std::vector<ftxui::Element>& rows, bool primary, HexaStat stat,
             int level, double chance, bool node_full, bool lit,
             StatField main_stat, int stat_width) {
  const ftxui::Color tag = primary ? kGold : kGreen;
  ftxui::Element name = ftxui::hbox({
      ftxui::text(" "),
      ftxui::text(primary ? "M: " : "A: ") | ftxui::color(tag),
      ftxui::text(StatText(stat, level, primary, main_stat)),
  });
  ftxui::Element row =
      Columns(std::move(name), stat_width, ChanceText(chance, node_full),
              std::to_string(level) + "/" + std::to_string(kHexaStatMaxLevel));
  rows.push_back(lit ? std::move(row) | ftxui::color(kGold) : std::move(row));
  rows.push_back(LevelBar(level, tag, RowWidth(stat_width)));
}

}  // namespace

std::string HexaStatTitle(int index) {
  return " HEXA Stat " + HexaStatNodeNumeral(index) + " ";
}

ftxui::Element HexaStatTable(const HexaStatNode& node, StatField main_stat,
                             std::optional<HexaStatSlot> lit) {
  // " M: " before the widest stat.
  const int stat_width = 4 + StatWidth(main_stat);
  const bool full = HexaStatNodeLevels(node) >= kHexaStatNodeLevels;
  const HexaStatChances chances = HexaStatLevelChances(node);
  std::vector<ftxui::Element> rows = {
      Columns(ftxui::text("    Stat"), stat_width, kChanceHeading,
              kLevelHeading) |
          ftxui::color(kTheme),
      ThemedSeparator(),
  };
  AddStat(rows, true, node.primary(), node.primary_level(), chances.primary,
          full, lit == HexaStatSlot::kPrimary, main_stat, stat_width);
  AddStat(rows, false, node.first(), node.first_level(), chances.first, full,
          lit == HexaStatSlot::kFirst, main_stat, stat_width);
  AddStat(rows, false, node.second(), node.second_level(), chances.second, full,
          lit == HexaStatSlot::kSecond, main_stat, stat_width);
  return ftxui::vbox(std::move(rows));
}

ftxui::Element HexaStatCard(int index, const HexaStatNode& node,
                            StatField main_stat) {
  return ThemedWindow(HexaStatTitle(index),
                      ftxui::vbox({
                          HexaStatTable(node, main_stat),
                          ThemedSeparator(),
                          CenteredRow(ContinueButton("Close")),
                      }));
}

}  // namespace ms
