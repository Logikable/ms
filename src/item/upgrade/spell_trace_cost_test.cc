#include "src/item/upgrade/spell_trace_cost.h"

#include <gtest/gtest.h>

#include "src/protos/scroll.pb.h"

namespace ms {
namespace {

Scroll StatScroll(ScrollTarget target, int rate) {
  Scroll scroll;
  scroll.set_target(target);
  scroll.set_success_rate(rate);
  return scroll;
}

// A level uses the band below it, not an exact match: the table has a row every
// ten levels and equipment can be any level in between.
TEST(SpellTraceCostTest, ALevelReadsTheBandBelowIt) {
  EXPECT_EQ(SpellTraceCost(80, TraceCategory::kArmor, 100), 8);
  EXPECT_EQ(SpellTraceCost(85, TraceCategory::kArmor, 100), 8);
  EXPECT_EQ(SpellTraceCost(89, TraceCategory::kArmor, 100), 8);
  EXPECT_EQ(SpellTraceCost(90, TraceCategory::kArmor, 100), 10);
  // A level below every band still has a price, since the first row starts at
  // 0.
  EXPECT_EQ(SpellTraceCost(1, TraceCategory::kArmor, 100), 1);
}

// The wiki has no rows for 170-199 or 210-249, so those levels use the band
// below, as GMS does.
TEST(SpellTraceCostTest, AGapHoldsTheBandBelowIt) {
  EXPECT_EQ(SpellTraceCost(160, TraceCategory::kWeapon, 100),
            SpellTraceCost(199, TraceCategory::kWeapon, 100));
  EXPECT_EQ(SpellTraceCost(200, TraceCategory::kWeapon, 100),
            SpellTraceCost(249, TraceCategory::kWeapon, 100));
}

// The key behaviour: one scroll, two prices, because the price depends on the
// item.
TEST(SpellTraceCostTest, TheItemLevelSetsThePrice) {
  Scroll scroll = StatScroll(SCROLL_TARGET_ARMOUR, 30);
  EXPECT_EQ(TraceCost(scroll, 70), 8);
  EXPECT_EQ(TraceCost(scroll, 100), 20);
  EXPECT_LT(TraceCost(scroll, 70), TraceCost(scroll, 100));
}

// Only "never less": GMS's table prices low armour at 1 and 2 traces, which
// can't separate three rates.
TEST(SpellTraceCostTest, RiskAndWeaponsNeverCostLess) {
  const int kLevels[] = {1, 10, 30, 60, 70, 100, 150};
  for (int level : kLevels) {
    for (TraceCategory category :
         {TraceCategory::kArmor, TraceCategory::kWeapon}) {
      EXPECT_LE(SpellTraceCost(level, category, 100),
                SpellTraceCost(level, category, 70))
          << "at level " << level;
      EXPECT_LE(SpellTraceCost(level, category, 70),
                SpellTraceCost(level, category, 30))
          << "at level " << level;
      if (level >= 30) {
        EXPECT_LT(SpellTraceCost(level, category, 100),
                  SpellTraceCost(level, category, 30))
            << "at level " << level;
      }
    }
    for (int rate : {100, 70, 30}) {
      EXPECT_LE(SpellTraceCost(level, TraceCategory::kArmor, rate),
                SpellTraceCost(level, TraceCategory::kWeapon, rate))
          << "at level " << level << ", " << rate << "%";
    }
  }
}

// A Clean Slate isn't priced by band, since GMS doesn't sell one for traces, so
// it keeps the cost in its own file whatever the item.
TEST(SpellTraceCostTest, ACleanSlateCarriesItsOwnPrice) {
  Scroll slate;
  slate.set_scroll_category(SCROLL_CATEGORY_CLEAN_SLATE);
  slate.set_success_rate(100);
  slate.set_trace_cost(100);
  EXPECT_EQ(TraceCost(slate, 70), 100);
  EXPECT_EQ(TraceCost(slate, 150), 100);
}

// The same rule for anything else GMS doesn't sell: there's no band price, so
// the file's own price is used instead of the scroll being free.
TEST(SpellTraceCostTest, AnUnsoldScrollFallsBackToItsFile) {
  Scroll armour = StatScroll(SCROLL_TARGET_ARMOUR, 15);  // none below Lv100
  armour.set_trace_cost(40);
  EXPECT_EQ(TraceCost(armour, 90), 40);
  // GMS sells 15% armour from Lv100 up, where the band price applies again.
  EXPECT_EQ(TraceCost(armour, 100), 24);
  EXPECT_EQ(TraceCost(armour, 200),
            SpellTraceCost(200, TraceCategory::kArmor, 15));
}

// Accessories have their own GMS column, between armour and weapons at every
// level the game reaches.
TEST(SpellTraceCostTest, AnAccessoryReadsItsOwnColumn) {
  Scroll scroll = StatScroll(SCROLL_TARGET_ACCESSORY, 100);
  scroll.set_trace_cost(9999);
  EXPECT_EQ(TraceCost(scroll, 100), 18);
  EXPECT_EQ(TraceCost(scroll, 110), 22);
  // Between the two at every level the game reaches. Not above: GMS's table
  // puts the 150 band's accessories below its armour, and these are the wiki's
  // numbers, not our own rule.
  for (int level : {70, 100, 110, 140}) {
    EXPECT_GE(SpellTraceCost(level, TraceCategory::kAccessory, 100),
              SpellTraceCost(level, TraceCategory::kArmor, 100))
        << "at level " << level;
    EXPECT_LE(SpellTraceCost(level, TraceCategory::kAccessory, 100),
              SpellTraceCost(level, TraceCategory::kWeapon, 100))
        << "at level " << level;
  }
}

// A stat scroll's own trace_cost is unused. Leaving one in a file mustn't
// change what the player pays, or the two prices could drift apart unnoticed.
TEST(SpellTraceCostTest, AStatScrollIgnoresItsWrittenPrice) {
  Scroll scroll = StatScroll(SCROLL_TARGET_WEAPON, 70);
  scroll.set_trace_cost(9999);
  EXPECT_EQ(TraceCost(scroll, 70), 8);
}

// Every sold (category, rate) cell must be non-zero in every band; a 0 cell
// makes both SpendItem(0) in the TUI and Buy(trace, 0) in the sim reject the
// scroll, locking items like Lv 250 Eternal Gloves at 0 stars.
TEST(SpellTraceCostTest, EveryBandHasPositiveCostForEverySoldCategory) {
  constexpr int kBands[] = {0,   20,  30,  40,  50,  60,  70,  80,  90,
                            100, 110, 120, 130, 140, 150, 160, 200, 250};
  constexpr TraceCategory kCategories[] = {
      TraceCategory::kArmor, TraceCategory::kGloves, TraceCategory::kWeapon,
      TraceCategory::kAccessory, TraceCategory::kHeart};
  for (int level : kBands) {
    for (TraceCategory category : kCategories) {
      for (int rate : {100, 70, 30}) {
        EXPECT_GT(SpellTraceCost(level, category, rate), 0)
            << "level=" << level << " category=" << static_cast<int>(category)
            << " rate=" << rate;
      }
      if (category == TraceCategory::kWeapon ||
          (level >= 100 && (category == TraceCategory::kArmor ||
                            category == TraceCategory::kGloves))) {
        EXPECT_GT(SpellTraceCost(level, category, 15), 0)
            << "level=" << level << " category=" << static_cast<int>(category)
            << " rate=15";
      } else {
        EXPECT_EQ(SpellTraceCost(level, category, 15), 0)
            << "level=" << level << " category=" << static_cast<int>(category)
            << " rate=15";
      }
    }
    for (int rate : {100, 70, 30}) {
      EXPECT_LE(SpellTraceCost(level, TraceCategory::kArmor, rate),
                SpellTraceCost(level, TraceCategory::kWeapon, rate))
          << "level=" << level << " rate=" << rate;
    }
  }
  // Lv 250 must strictly exceed Lv 200 across every sold non-heart cell.
  for (TraceCategory category :
       {TraceCategory::kArmor, TraceCategory::kGloves, TraceCategory::kWeapon,
        TraceCategory::kAccessory}) {
    for (int rate : {100, 70, 30, 15}) {
      if (rate == 15 && category == TraceCategory::kAccessory) {
        continue;
      }
      EXPECT_GT(SpellTraceCost(250, category, rate),
                SpellTraceCost(200, category, rate))
          << "category=" << static_cast<int>(category) << " rate=" << rate;
    }
  }
}

TEST(SpellTraceCostTest, HeartsUseTheirOwnTableAndBandBelowRule) {
  // Below lowest heart tier clamps to the Lv 100 band (same rule as kBands).
  EXPECT_EQ(SpellTraceCost(70, TraceCategory::kHeart, 100), 36);
  EXPECT_EQ(SpellTraceCost(100, TraceCategory::kHeart, 100), 36);
  EXPECT_EQ(SpellTraceCost(100, TraceCategory::kHeart, 70), 47);
  EXPECT_EQ(SpellTraceCost(100, TraceCategory::kHeart, 30), 56);
  EXPECT_EQ(SpellTraceCost(120, TraceCategory::kHeart, 30), 56);
  EXPECT_EQ(SpellTraceCost(129, TraceCategory::kHeart, 100), 36);
  // 130-199 uses the Lv 130 band.
  EXPECT_EQ(SpellTraceCost(130, TraceCategory::kHeart, 100), 200);
  EXPECT_EQ(SpellTraceCost(130, TraceCategory::kHeart, 70), 260);
  EXPECT_EQ(SpellTraceCost(130, TraceCategory::kHeart, 30), 310);
  EXPECT_EQ(SpellTraceCost(160, TraceCategory::kHeart, 30), 310);
  EXPECT_EQ(SpellTraceCost(199, TraceCategory::kHeart, 30), 310);
  // 200+ uses the Lv 200 band (Total Control = Lv 200).
  EXPECT_EQ(SpellTraceCost(200, TraceCategory::kHeart, 100), 725);
  EXPECT_EQ(SpellTraceCost(200, TraceCategory::kHeart, 70), 940);
  EXPECT_EQ(SpellTraceCost(200, TraceCategory::kHeart, 30), 1125);
  EXPECT_EQ(SpellTraceCost(250, TraceCategory::kHeart, 30), 1125);
  // No 15% heart scroll.
  EXPECT_EQ(SpellTraceCost(200, TraceCategory::kHeart, 15), 0);
  // TraceCost routes SCROLL_TARGET_HEART to the heart table, not accessory.
  Scroll heart = StatScroll(SCROLL_TARGET_HEART, 30);
  EXPECT_EQ(TraceCost(heart, 200), 1125);
}

}  // namespace
}  // namespace ms
