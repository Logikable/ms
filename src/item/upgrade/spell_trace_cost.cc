#include "src/item/upgrade/spell_trace_cost.h"

#include "absl/log/log.h"
#include "src/protos/scroll.pb.h"

namespace ms {
namespace {

// Costs are [rate][category]: rates in the order 100, 70, 30, 15; categories in
// the order armor, gloves, weapon, accessory. A 0 means GMS doesn't sell that
// scroll.
struct Band {
  int min_level;
  int cost[4][4];
};

struct HeartBand {
  int min_level;
  int cost[3];  // 100, 70, 30% (no 15% heart scroll in GMS).
};

// Owner-supplied GMS/KMS heart costs (matches maplespecup.com 2026-10-08).
// Uses the same band-below lookup as kBands (levels below 100 clamp to the
// lowest row, 100; 100-129 -> 100; 130-199 -> 130; 200+ -> 200).
const HeartBand kHeartBands[] = {
    {100, {36, 47, 56}},
    {130, {200, 260, 310}},
    {200, {725, 940, 1125}},
};

// Two judgement calls on cells StrategyWiki marks "?": level 20-29 accessories
// use 2/3/3, the only values that keep the column increasing between
// neighbouring rows; level 250-259 publishes Armor (850/1100/1325/1560,
// StrategyWiki rev 1117739, 2025-04-06) and Gloves (1135/1475/1770/2080,
// Namu Wiki 주문의 흔적 / maplespecup.com scroll-calculator-data.js
// 2026-10-08, KMS 1.2.419; GMS matches KMS 1:1 on Spell Trace costs). No
// authoritative GMS/KMS table publishes Lv 250 Weapon or Accessory (Destiny
// weapons arrive pre-scrolled; Brilliant accessories use Premium/iCOG), so
// those two columns keep the Lv 150-200 category-to-armor ratios rounded to 5
// (Weapon = 5/3, Accessory = 5/6; 15% Weapon = 1.2 * 30%; no 15% accessory
// scroll exists in GMS). Leaving any sold cell 0 rejected scrolling in both
// the TUI (SpendItem(0)) and the sim (Buy(trace, 0)). Bands the wiki skips use
// the band below, as GMS does.
const Band kBands[] = {
    {0, {{1, 1, 1, 1}, {2, 1, 2, 2}, {2, 2, 3, 2}, {0, 0, 4, 0}}},
    {20, {{2, 1, 2, 2}, {2, 2, 3, 3}, {3, 2, 4, 3}, {0, 0, 5, 0}}},
    {30, {{3, 2, 3, 3}, {4, 3, 4, 4}, {5, 4, 5, 4}, {0, 0, 6, 0}}},
    {40, {{4, 3, 4, 3}, {5, 4, 5, 4}, {6, 5, 6, 5}, {0, 0, 7, 0}}},
    {50, {{5, 4, 5, 4}, {6, 5, 6, 5}, {7, 6, 7, 6}, {0, 0, 8, 0}}},
    {60, {{5, 4, 5, 5}, {6, 6, 7, 6}, {7, 7, 8, 7}, {0, 0, 10, 0}}},
    {70, {{6, 5, 7, 6}, {7, 7, 8, 7}, {8, 8, 10, 9}, {0, 0, 12, 0}}},
    {80, {{8, 11, 14, 12}, {11, 14, 18, 15}, {13, 17, 22, 18}, {0, 0, 26, 0}}},
    {90, {{10, 14, 17, 15}, {14, 18, 23, 19}, {17, 22, 28, 23}, {0, 0, 33, 0}}},
    {100,
     {{13, 17, 22, 18}, {17, 23, 28, 24}, {20, 27, 34, 28}, {24, 32, 40, 0}}},
    {110,
     {{16, 20, 26, 22}, {20, 27, 34, 28}, {24, 33, 40, 34}, {29, 38, 48, 0}}},
    {120,
     {{57, 75, 93, 80},
      {72, 96, 120, 100},
      {87, 117, 144, 120},
      {104, 139, 174, 0}}},
    {130,
     {{72, 96, 120, 100},
      {93, 123, 156, 130},
      {114, 150, 186, 155},
      {133, 178, 222, 0}}},
    {140,
     {{90, 120, 144, 125},
      {117, 156, 192, 160},
      {138, 186, 228, 195},
      {166, 221, 276, 0}}},
    {150,
     {{185, 245, 300, 155},
      {240, 320, 390, 200},
      {290, 380, 480, 240},
      {342, 456, 575, 0}}},
    {160,
     {{220, 295, 370, 185},
      {285, 385, 480, 240},
      {345, 460, 575, 285},
      {414, 550, 690, 0}}},
    {200,
     {{435, 580, 725, 360},
      {565, 750, 940, 470},
      {675, 900, 1125, 560},
      {910, 1080, 1350, 0}}},
    {250,
     {{850, 1135, 1415, 710},
      {1100, 1475, 1835, 915},
      {1325, 1770, 2210, 1105},
      {1560, 2080, 2650, 0}}},
};

// -1 for a rate GMS doesn't sell, which is priced the same as a blank cell: no
// price.
int RateRow(int success_rate) {
  switch (success_rate) {
    case 100:
      return 0;
    case 70:
      return 1;
    case 30:
      return 2;
    case 15:
      return 3;
    default:
      return -1;
  }
}

TraceCategory CategoryFor(ScrollTarget target) {
  static_assert(ScrollTarget_ARRAYSIZE == 7,
                "a new ScrollTarget needs a trace category here");
  switch (target) {
    case SCROLL_TARGET_ARMOUR:
      return TraceCategory::kArmor;
    case SCROLL_TARGET_WEAPON:
      return TraceCategory::kWeapon;
    case SCROLL_TARGET_ACCESSORY:
      return TraceCategory::kAccessory;
    case SCROLL_TARGET_HEART:
      return TraceCategory::kHeart;
    case SCROLL_TARGET_GLOVES:
      return TraceCategory::kGloves;
    // A pet's only scroll is a dropped item, which costs no traces.
    case SCROLL_TARGET_PET:
    case SCROLL_TARGET_UNSPECIFIED:
    default:
      break;
  }
  LOG(FATAL) << "asked the band table to price a scroll that goes on nothing";
}

}  // namespace

int SpellTraceCost(int required_level, TraceCategory category,
                   int success_rate) {
  int row = RateRow(success_rate);
  if (row < 0) {
    return 0;
  }
  if (category == TraceCategory::kHeart) {
    if (row >= 3) {
      return 0;
    }
    const HeartBand* found = &kHeartBands[0];
    for (const HeartBand& band : kHeartBands) {
      if (band.min_level <= required_level) {
        found = &band;
      }
    }
    return found->cost[row];
  }
  const Band* found = &kBands[0];
  for (const Band& band : kBands) {
    if (band.min_level <= required_level) {
      found = &band;
    }
  }
  return found->cost[row][static_cast<int>(category)];
}

int TraceCost(const Scroll& scroll, int required_level) {
  if (!scroll.paid_with().empty()) {
    return 0;
  }
  // A scroll for no particular equipment type (the Clean Slate) isn't sold by
  // GMS for traces, so there's no band to read.
  if (scroll.target() == SCROLL_TARGET_UNSPECIFIED) {
    return scroll.trace_cost();
  }
  int banded = SpellTraceCost(required_level, CategoryFor(scroll.target()),
                              scroll.success_rate());
  return banded > 0 ? banded : scroll.trace_cost();
}

}  // namespace ms
