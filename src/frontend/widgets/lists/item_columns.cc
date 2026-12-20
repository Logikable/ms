#include "src/frontend/widgets/lists/item_columns.h"

#include <algorithm>
#include <string>

#include "src/frontend/widgets/text/format.h"

namespace ms {
namespace {

// Each column's width, set by the widest thing in it: "Equip Slot", "Lv150",
// "Magician", an attack figure next to a stat figure, and the "Scroll" heading
// over "7/7" and "25*". The potential columns set their own limits (see
// kItemPotentialWidth).
constexpr int kSlotWidth = 10;
constexpr int kLevelWidth = 5;
constexpr int kJobWidth = 8;
constexpr int kStatsWidth = 20;
constexpr int kScrollWidth = 6;
constexpr int kStarsWidth = 5;
// "EX" over "1/3".
constexpr int kExceptionalWidth = 3;

// Whether the mechanic behind `column` is unlocked. The name and slot columns
// always show, since every item has both.
bool Eligible(ItemColumn column, const ItemListOptions& options) {
  switch (column) {
    case ItemColumn::kLevel:
    case ItemColumn::kJob:
      return options.bag;
    case ItemColumn::kScroll:
      return options.scrolling;
    case ItemColumn::kStars:
      return options.star_force;
    case ItemColumn::kPotential:
      return options.potential;
    case ItemColumn::kBonusPotential:
      return options.bonus_potential;
    case ItemColumn::kFlame:
      return options.flame;
    case ItemColumn::kExceptional:
      return options.exceptional;
    default:
      return true;
  }
}

// Shows `column` if it fits in `left`, taking its room.
bool PlaceColumn(ItemColumn column, int& left, ItemColumns& columns) {
  // Mark it shown before measuring, because Width returns zero for a hidden
  // column.
  columns.shown[static_cast<int>(column)] = true;
  int cost = kItemCellGap + columns.Width(column);
  // The bonus column renames the main one, which widens to its new header.
  int main_grows = 0;
  if (column == ItemColumn::kBonusPotential &&
      columns.Shows(ItemColumn::kPotential)) {
    main_grows = std::max(0, kItemMainPotentialWidth - columns.potential_width);
    cost += main_grows;
  }
  if (cost > left) {
    columns.shown[static_cast<int>(column)] = false;
    return false;
  }
  columns.potential_width += main_grows;
  left -= cost;
  return true;
}

// Widens effect column `column` to hold `lines` whole effects if that fits in
// `left`, taking its room.
bool GrowColumn(ItemColumn column, int lines, const ItemListOptions& options,
                int& left, ItemColumns& columns) {
  const bool flame = column == ItemColumn::kFlame;
  const bool main = column == ItemColumn::kPotential;
  int& width = flame  ? columns.flame_width
               : main ? columns.potential_width
                      : columns.bonus_potential_width;
  const EffectWidths& rows = flame  ? options.flame_effects
                             : main ? options.potential_effects
                                    : options.bonus_potential_effects;
  // A measured column grows only as far as its rows use, and a step its rows
  // don't use costs nothing.
  int want = rows.measured ? rows.For(lines)
                           : EffectsWidth(lines, flame ? kItemFlameWidth
                                                       : kItemPotentialWidth);
  if (want - width > left) {
    return false;
  }
  left -= std::max(0, want - width);
  width = std::max(width, want);
  return true;
}

// Takes the ranking's steps until one doesn't fit, and returns the room left.
// A step further down might fit, but taking it would show things in an order
// the player didn't ask for.
int FillColumns(int left, const ItemListOptions& options,
                ItemColumns& columns) {
  for (const ItemColumnStep& step : kItemColumnRanking) {
    if (step.lines == 1) {
      if (step.column == ItemColumn::kName || !Eligible(step.column, options)) {
        continue;
      }
      if (!PlaceColumn(step.column, left, columns)) {
        break;
      }
    } else {
      if (!columns.Shows(step.column)) {
        continue;
      }
      if (!GrowColumn(step.column, step.lines, options, left, columns)) {
        break;
      }
    }
  }
  return left;
}

}  // namespace

int ItemColumns::Width(ItemColumn column) const {
  if (!Shows(column)) {
    return 0;
  }
  switch (column) {
    case ItemColumn::kName:
      return name_width;
    case ItemColumn::kSlot:
      return kSlotWidth;
    case ItemColumn::kLevel:
      return kLevelWidth;
    case ItemColumn::kJob:
      return kJobWidth;
    case ItemColumn::kStats:
      return kStatsWidth;
    case ItemColumn::kScroll:
      return kScrollWidth;
    case ItemColumn::kStars:
      return kStarsWidth;
    case ItemColumn::kExceptional:
      return kExceptionalWidth;
    case ItemColumn::kPotential:
      return potential_width;
    case ItemColumn::kBonusPotential:
      return bonus_potential_width;
    case ItemColumn::kFlame:
      return flame_width;
  }
  return 0;
}

const char* ItemColumns::Header(ItemColumn column) const {
  switch (column) {
    case ItemColumn::kName:
      return "Name";
    case ItemColumn::kSlot:
      return "Equip Slot";
    case ItemColumn::kLevel:
      return "Level";
    case ItemColumn::kJob:
      return "Job";
    case ItemColumn::kStats:
      return "Stats";
    case ItemColumn::kScroll:
      return "Scroll";
    case ItemColumn::kStars:
      return "Stars";
    case ItemColumn::kExceptional:
      return "EX";
    case ItemColumn::kPotential:
      return Shows(ItemColumn::kBonusPotential) ? "Main Potential"
                                                : "Potential";
    case ItemColumn::kBonusPotential:
      return "Bonus Potential";
    case ItemColumn::kFlame:
      return "Flame";
  }
  return "";
}

int ItemColumns::TotalWidth() const {
  int total = kItemListCursor + kItemListGutter;
  for (int i = 0; i < kNumItemColumns; ++i) {
    ItemColumn column = static_cast<ItemColumn>(i);
    if (!Shows(column)) {
      continue;
    }
    // The name follows the cursor column, which serves as its gap.
    total += Width(column) + (column == ItemColumn::kName ? 0 : kItemCellGap);
  }
  return total;
}

int EffectWidths::For(int count) const {
  if (widths.empty()) {
    return 0;
  }
  return widths[std::min(count, static_cast<int>(widths.size())) - 1];
}

ItemColumns FitItemColumns(int width, const ItemListOptions& options) {
  ItemColumns columns;
  // A measured column starts as wide as its header and its widest first
  // effect, rather than the widest effect any item could carry.
  if (options.potential_effects.measured) {
    columns.potential_width = std::max<int>(std::string("Potential").size(),
                                            options.potential_effects.For(1));
  }
  if (options.bonus_potential_effects.measured) {
    columns.bonus_potential_width = std::max(
        kItemBonusPotentialWidth, options.bonus_potential_effects.For(1));
  }
  if (options.flame_effects.measured) {
    columns.flame_width = std::max<int>(std::string("Flame").size(),
                                        options.flame_effects.For(1));
  }
  // The name is placed before anything is measured, since a list needs names.
  // Every other column depends on the room left.
  columns.shown[static_cast<int>(ItemColumn::kName)] = true;
  int left = FillColumns(width - columns.TotalWidth(), options, columns);
  columns.name_width =
      std::clamp(kItemNameWidth + left, kItemNameWidth, kItemNameMax);
  return columns;
}

std::string ItemListHeader(const ItemColumns& columns) {
  std::string header(kItemListCursor, ' ');
  for (int i = 0; i < kNumItemColumns; ++i) {
    ItemColumn column = static_cast<ItemColumn>(i);
    if (!columns.Shows(column)) {
      continue;
    }
    if (column != ItemColumn::kName) {
      header.append(kItemCellGap, ' ');
    }
    header += PadRight(columns.Header(column), columns.Width(column));
  }
  // The last column's padding is blank up to the border, so it is trimmed.
  header.erase(header.find_last_not_of(' ') + 1);
  return header;
}

}  // namespace ms
