#include "src/frontend/widgets/lists/item_columns.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdlib>
#include <iterator>
#include <string>
#include <vector>

#include "src/frontend/widgets/text/text_columns.h"

namespace ms {
namespace {

ItemListOptions AllUnlocked() {
  ItemListOptions options = {
      /*bag=*/false,      /*scrolling=*/true,       /*star_force=*/true,
      /*potential=*/true, /*bonus_potential=*/true, /*flame=*/true};
  options.exceptional = true;
  return options;
}

ItemListOptions Bag() {
  ItemListOptions options = AllUnlocked();
  options.bag = true;
  return options;
}

// The columns drawn, in drawing order.
std::vector<ItemColumn> Drawn(const ItemColumns& columns) {
  std::vector<ItemColumn> drawn;
  for (int i = 0; i < kNumItemColumns; ++i) {
    ItemColumn column = static_cast<ItemColumn>(i);
    if (columns.Shows(column)) {
      drawn.push_back(column);
    }
  }
  return drawn;
}

TEST(ItemColumnsTest, WideEnoughForEverything) {
  ItemColumns columns = FitItemColumns(250, Bag());
  EXPECT_EQ(
      Drawn(columns),
      (std::vector<ItemColumn>{
          ItemColumn::kName, ItemColumn::kSlot, ItemColumn::kLevel,
          ItemColumn::kJob, ItemColumn::kStats, ItemColumn::kScroll,
          ItemColumn::kStars, ItemColumn::kExceptional, ItemColumn::kPotential,
          ItemColumn::kBonusPotential, ItemColumn::kFlame}));
  // The stretchable columns stop at their widest: three potential effects, four
  // flame ones, and the longest name in the game.
  EXPECT_EQ(columns.potential_width, kItemPotentialMax);
  EXPECT_EQ(columns.bonus_potential_width, kItemPotentialMax);
  EXPECT_EQ(columns.flame_width, kItemFlameMax);
  EXPECT_EQ(columns.name_width, kItemNameMax);
}

// Columns are taken in priority order, so a narrowing panel always loses the
// lowest-ranked column first.
TEST(ItemColumnsTest, DropsInPriorityOrder) {
  std::vector<ItemColumn> lost;
  ItemColumns wide = FitItemColumns(250, Bag());
  for (int width = 249; width >= 40; --width) {
    ItemColumns columns = FitItemColumns(width, Bag());
    for (ItemColumn column : Drawn(wide)) {
      if (!columns.Shows(column) &&
          std::find(lost.begin(), lost.end(), column) == lost.end()) {
        lost.push_back(column);
      }
    }
    // A column that has gone never comes back.
    for (ItemColumn column : lost) {
      EXPECT_FALSE(columns.Shows(column));
    }
  }
  // The priority in reverse, down to the slot, which goes last because 40
  // columns can't hold a name and a slot together.
  EXPECT_EQ(lost, (std::vector<ItemColumn>{
                      ItemColumn::kStats, ItemColumn::kJob, ItemColumn::kLevel,
                      ItemColumn::kScroll, ItemColumn::kExceptional,
                      ItemColumn::kFlame, ItemColumn::kStars,
                      ItemColumn::kBonusPotential, ItemColumn::kPotential,
                      ItemColumn::kSlot}));
}

// A column ranked below one that didn't fit stays out, however narrow it is.
TEST(ItemColumnsTest, NarrowerColumnDoesNotSlipPastAWiderOne) {
  for (int width = 40; width <= 200; ++width) {
    ItemColumns columns = FitItemColumns(width, Bag());
    bool dropped = false;
    for (const ItemColumnStep& step : kItemColumnRanking) {
      if (step.lines != 1) {
        continue;
      }
      if (!columns.Shows(step.column)) {
        dropped = true;
      } else {
        EXPECT_FALSE(dropped) << "width " << width;
      }
    }
  }
}

// A mechanic the account hasn't unlocked has no column, and the room goes to
// the columns ranked below it.
TEST(ItemColumnsTest, GatesEachColumnOnItsMechanic) {
  ItemColumns none = FitItemColumns(85, ItemListOptions{});
  EXPECT_FALSE(none.Shows(ItemColumn::kScroll));
  EXPECT_FALSE(none.Shows(ItemColumn::kStars));
  EXPECT_FALSE(none.Shows(ItemColumn::kPotential));
  EXPECT_FALSE(none.Shows(ItemColumn::kBonusPotential));
  // The stats column is the first thing a narrow panel drops, so the three
  // unlocks are what push it out.
  EXPECT_TRUE(none.Shows(ItemColumn::kStats));
  EXPECT_FALSE(FitItemColumns(85, AllUnlocked()).Shows(ItemColumn::kStats));

  // Level and job appear only in the bag, since the equipped list is already
  // wearing the item.
  ItemColumns worn = FitItemColumns(200, AllUnlocked());
  EXPECT_FALSE(worn.Shows(ItemColumn::kLevel));
  EXPECT_FALSE(worn.Shows(ItemColumn::kJob));
  EXPECT_TRUE(FitItemColumns(200, Bag()).Shows(ItemColumn::kLevel));
}

// How many of the ranking's steps `columns` reached, checking that they are a
// prefix of it. Unmeasured effect columns grow a widest effect at a time.
int Reached(const ItemColumns& columns, int width) {
  int reached = 0;
  bool stopped = false;
  for (const ItemColumnStep& step : kItemColumnRanking) {
    bool taken = columns.Shows(step.column);
    if (taken && step.lines > 1) {
      int effect = step.column == ItemColumn::kFlame ? kItemFlameWidth
                                                     : kItemPotentialWidth;
      taken = columns.Width(step.column) >= EffectsWidth(step.lines, effect);
    }
    if (taken) {
      EXPECT_FALSE(stopped) << "width " << width;
      ++reached;
    } else {
      stopped = true;
    }
  }
  return reached;
}

// The steps are taken in ranking order, effects a whole one at a time, and the
// name gets only what is left: it grows a column per column of panel until the
// next step fits, which takes all the room back.
TEST(ItemColumnsTest, StepsAreTakenInRankingOrder) {
  ItemColumns before = FitItemColumns(39, Bag());
  int reached_before = Reached(before, 39);
  for (int width = 40; width <= 250; ++width) {
    ItemColumns columns = FitItemColumns(width, Bag());
    EXPECT_LE(columns.TotalWidth(), width);
    int reached = Reached(columns, width);
    EXPECT_GE(reached, reached_before) << "width " << width;
    if (reached > reached_before) {
      EXPECT_EQ(columns.name_width, kItemNameWidth) << "width " << width;
    } else {
      EXPECT_EQ(columns.name_width,
                std::min(before.name_width + 1, kItemNameMax))
          << "width " << width;
    }
    before = columns;
    reached_before = reached;
  }
  EXPECT_EQ(reached_before, static_cast<int>(std::size(kItemColumnRanking)));
}

// A flame's second line outranks the scroll count and the gates and stats.
TEST(ItemColumnsTest, SecondLinesComeBeforeTheScrollCount) {
  for (int width = 40; width <= 250; ++width) {
    ItemColumns columns = FitItemColumns(width, Bag());
    if (columns.Shows(ItemColumn::kScroll)) {
      EXPECT_GE(columns.flame_width, EffectsWidth(2, kItemFlameWidth))
          << "width " << width;
      EXPECT_GE(columns.potential_width, EffectsWidth(2, kItemPotentialWidth))
          << "width " << width;
    }
  }
}

// A locked potential column takes no room, so the leftover goes to the name, as
// it did before the mechanic unlocked.
TEST(ItemColumnsTest, NameTakesTheRoomWithNoPotentialColumn) {
  ItemColumns columns = FitItemColumns(200, ItemListOptions{/*bag=*/true});
  EXPECT_FALSE(columns.Shows(ItemColumn::kPotential));
  EXPECT_EQ(columns.name_width, kItemNameMax);
}

// A panel too narrow for anything else still lists names, since a row without a
// name is useless.
TEST(ItemColumnsTest, KeepsTheNameAtAnyWidth) {
  ItemColumns columns = FitItemColumns(10, Bag());
  EXPECT_TRUE(columns.Shows(ItemColumn::kName));
  EXPECT_EQ(columns.name_width, kItemNameWidth);
}

// The potential column is the one that grows, so its header moves with it and
// the row still ends inside the panel.
TEST(ItemColumnsTest, HeaderFollowsTheWidenedPotentialColumn) {
  // At 92 columns every first line fits with nothing left over.
  ItemColumns narrow = FitItemColumns(92, Bag());
  ItemColumns wide = FitItemColumns(200, Bag());
  EXPECT_TRUE(narrow.Shows(ItemColumn::kFlame));
  EXPECT_EQ(narrow.potential_width, kItemMainPotentialWidth);
  EXPECT_EQ(narrow.bonus_potential_width, kItemBonusPotentialWidth);
  EXPECT_GT(wide.potential_width, narrow.potential_width);
  EXPECT_LE(TextColumns(ItemListHeader(wide)) + kItemListGutter, 200);
}

// Each drawn column gets one label, starting where its cell starts.
TEST(ItemColumnsTest, HeaderStandsOverTheColumns) {
  ItemColumns columns = FitItemColumns(200, Bag());
  std::string header = ItemListHeader(columns);
  EXPECT_EQ(header.substr(0, kItemListCursor + 4),
            std::string(kItemListCursor, ' ') + "Name");
  int at = kItemListCursor + columns.name_width;
  for (int i = 1; i < kNumItemColumns; ++i) {
    ItemColumn column = static_cast<ItemColumn>(i);
    if (!columns.Shows(column)) {
      continue;
    }
    at += kItemCellGap;
    EXPECT_EQ(header.substr(at, std::string(columns.Header(column)).size()),
              columns.Header(column));
    at += columns.Width(column);
  }
  // No trailing blanks: the last label ends the row.
  EXPECT_EQ(header.back(), 'e');  // "...Flame"
  EXPECT_LE(TextColumns(header) + kItemListGutter, 200);
}

// The bonus column renames the main one and widens it to fit the new name. A
// list with no room for the bonus column keeps the plain name.
TEST(ItemColumnsTest, BonusPotentialRenamesTheMainColumn) {
  // A 120-column terminal's equipped list: both potentials push Scroll off.
  ItemColumns both = FitItemColumns(83, AllUnlocked());
  EXPECT_TRUE(both.Shows(ItemColumn::kBonusPotential));
  EXPECT_TRUE(both.Shows(ItemColumn::kStars));
  EXPECT_FALSE(both.Shows(ItemColumn::kScroll));
  EXPECT_STREQ(both.Header(ItemColumn::kPotential), "Main Potential");
  EXPECT_STREQ(both.Header(ItemColumn::kBonusPotential), "Bonus Potential");
  EXPECT_FALSE(both.Shows(ItemColumn::kFlame)) << "ranked below Stars";
  EXPECT_EQ(both.potential_width, kItemMainPotentialWidth);
  EXPECT_EQ(both.bonus_potential_width, kItemBonusPotentialWidth);

  ItemColumns main_only = FitItemColumns(60, AllUnlocked());
  EXPECT_TRUE(main_only.Shows(ItemColumn::kPotential));
  EXPECT_FALSE(main_only.Shows(ItemColumn::kBonusPotential));
  EXPECT_STREQ(main_only.Header(ItemColumn::kPotential), "Potential");

  // Without the main column the bonus one stands alone under its own name.
  ItemListOptions bonus_only;
  bonus_only.bonus_potential = true;
  ItemColumns alone = FitItemColumns(83, bonus_only);
  EXPECT_FALSE(alone.Shows(ItemColumn::kPotential));
  EXPECT_TRUE(alone.Shows(ItemColumn::kBonusPotential));
  EXPECT_NE(ItemListHeader(alone).find("Bonus Potential"), std::string::npos);
}

// A measured column takes only what its rows use: two effects at most here, so
// the third-effect steps cost nothing and the room passes to the flame column
// and then the name.
TEST(ItemColumnsTest, AColumnTakesOnlyWhatItsRowsUse) {
  ItemListOptions options = Bag();
  options.potential_effects = {true, {7, 16}};
  options.bonus_potential_effects = {true, {7}};
  options.flame_effects = {true, {7, 15, 24, 33}};
  ItemColumns columns = FitItemColumns(250, options);
  EXPECT_EQ(columns.potential_width, kItemMainPotentialWidth + 2);
  EXPECT_EQ(columns.bonus_potential_width, kItemBonusPotentialWidth)
      << "never narrower than its header";
  EXPECT_EQ(columns.flame_width, 33);
  EXPECT_EQ(columns.name_width, kItemNameMax);

  // No flamed item: the column is as wide as "-" needs, its header.
  options.flame_effects = {true, {1}};
  EXPECT_EQ(FitItemColumns(250, options).flame_width, 5);
}

}  // namespace
}  // namespace ms
