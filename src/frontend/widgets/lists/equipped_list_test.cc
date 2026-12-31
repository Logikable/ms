#include "src/frontend/widgets/lists/equipped_list.h"

#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "src/frontend/panel_widths.h"
#include "src/frontend/testing/panel_test_base.h"
#include "src/frontend/widgets/lists/item_columns.h"
#include "src/frontend/widgets/lists/item_row.h"
#include "src/frontend/widgets/text/text_columns.h"
#include "src/item/equip_instance.h"
#include "src/item/item.h"
#include "src/protos/character.pb.h"
#include "src/protos/equip.pb.h"

namespace ms {
namespace {

class EquippedListTest : public PanelTest {
 protected:
  // The equipped list's columns at `width`, with every feature unlocked.
  ItemColumns Columns(int width = kRightColumnMin - 2) {
    return FitItemColumns(width, {/*bag=*/false, /*scrolling=*/true,
                                  /*star_force=*/true, /*potential=*/true});
  }

  // The rows for a character of `job` wearing `item`, in a panel `width`
  // columns wide.
  std::vector<EquippedRow> RowsWearing(Job job, const EquipPrototype& item,
                                       int width = kRightColumnMin - 2) {
    Character proto;
    proto.set_level(60);
    proto.set_job(job);
    proto.set_job_stage(2);
    CharacterInstance c(rng_, std::move(proto));
    c.PickUp(std::make_unique<EquipInstance>(item));
    c.Equip(0);
    return EquippedRows(c, /*selected=*/-1,
                        std::chrono::steady_clock::duration::zero(),
                        Columns(width));
  }

  EquipPrototype Weapon(EquipType type) {
    EquipPrototype item;
    item.set_name("Test Weapon");
    item.set_equip_slot(EQUIP_SLOT_PRIMARY_WEAPON);
    item.set_equip_type(type);
    item.set_required_level(10);
    item.add_equip_job_categories(EQUIP_JOB_CATEGORY_UNIVERSAL);
    return item;
  }
};

// A staff has both attack stats. The row shows the one the wearer's damage
// uses, not whichever the item lists first.
TEST_F(EquippedListTest, ShowsTheAttackTheJobSwingsWith) {
  EquipPrototype staff = Weapon(EQUIP_TYPE_STAFF);
  staff.mutable_base_stats()->set_attack(20);
  staff.mutable_base_stats()->set_magic_attack(75);
  staff.mutable_base_stats()->set_int_(30);

  // Wide enough for the stats column, which a narrow panel drops first.
  std::vector<EquippedRow> mage =
      RowsWearing(JOB_ICE_LIGHTNING_WIZARD, staff, /*width=*/120);
  ASSERT_EQ(mage.size(), 1u);
  EXPECT_NE(mage[0].text.text.find("+75 MATT"), std::string::npos)
      << mage[0].text.text;
  EXPECT_NE(mage[0].text.text.find("+30 INT"), std::string::npos)
      << mage[0].text.text;
  EXPECT_EQ(mage[0].slot, EQUIP_SLOT_PRIMARY_WEAPON);
  EXPECT_FALSE(mage[0].inactive);
}

// A four-digit MATT fills its half of the column without touching the INT.
TEST_F(EquippedListTest, FourDigitStatsStayApart) {
  EquipPrototype staff = Weapon(EQUIP_TYPE_STAFF);
  staff.mutable_base_stats()->set_magic_attack(1234);
  staff.mutable_base_stats()->set_int_(1567);

  std::vector<EquippedRow> mage =
      RowsWearing(JOB_ICE_LIGHTNING_WIZARD, staff, /*width=*/120);
  ASSERT_EQ(mage.size(), 1u);
  EXPECT_NE(mage[0].text.text.find("+1234 MATT +1567 INT"), std::string::npos)
      << mage[0].text.text;
}

// Arrows without a bow are worn but do nothing, so the list shows them dimmed.
// The row still says what the item is.
TEST_F(EquippedListTest, MarksAmmunitionWithNothingToDrawIt) {
  EquipPrototype arrows;
  arrows.set_name("Bronze Arrow");
  arrows.set_equip_slot(EQUIP_SLOT_PROJECTILE);
  arrows.set_equip_type(EQUIP_TYPE_ARROW_FOR_BOW);
  arrows.add_equip_job_categories(EQUIP_JOB_CATEGORY_UNIVERSAL);
  arrows.mutable_base_stats()->set_attack(10);

  std::vector<EquippedRow> rows = RowsWearing(JOB_HUNTER, arrows);
  ASSERT_EQ(rows.size(), 1u);
  EXPECT_TRUE(rows[0].inactive);
  EXPECT_NE(rows[0].text.text.find("Bronze Arrow"), std::string::npos);
}

// Callers split the row at the end of the name cell to colour the name
// separately from the columns after it. A name too long for its column is cut,
// and the split must still land where the columns begin.
TEST_F(EquippedListTest, ReportsWhereTheNameCellEnds) {
  EquipPrototype sword = Weapon(EQUIP_TYPE_ONE_HANDED_SWORD);
  sword.set_name("Frozen Blade of the Frigid North Wind Eternal");
  sword.mutable_base_stats()->set_attack(50);

  std::vector<EquippedRow> rows = RowsWearing(JOB_FIGHTER, sword);
  ASSERT_EQ(rows.size(), 1u);
  CellSpan name = rows[0].text.Span(ItemColumn::kName);
  EXPECT_EQ(name.offset, 0);
  // A panel at its narrowest cuts the name to fit its column.
  const int width = Columns().name_width;
  ASSERT_LT(width, static_cast<int>(sword.name().size()));
  EXPECT_EQ(rows[0].text.text.substr(0, name.bytes),
            sword.name().substr(0, width));
  // The columns follow the name cell, starting with the slot.
  EXPECT_NE(rows[0].text.text.substr(name.bytes).find("Weapon"),
            std::string::npos);
}

TEST_F(EquippedListTest, IsEmptyWithNothingWorn) {
  CharacterInstance c = MakeCharacter();
  EXPECT_TRUE(EquippedRows(c, -1, std::chrono::steady_clock::duration::zero(),
                           Columns())
                  .empty());
}

// The name column grows with the panel, and the header above it grows with the
// rows.
TEST_F(EquippedListTest, AWideNameColumnHoldsTheWholeName) {
  EquipPrototype wordy = Weapon(EQUIP_TYPE_ONE_HANDED_SWORD);
  wordy.set_name("Metallic Blue Book (Antistrophe)");

  // Both widths draw the same columns: the narrow one leaves the name at its
  // shortest, the wide one fits the whole name but not the stats.
  std::vector<EquippedRow> narrow = RowsWearing(JOB_FIGHTER, wordy, 98);
  std::vector<EquippedRow> wide = RowsWearing(JOB_FIGHTER, wordy, 110);
  ASSERT_EQ(narrow.size(), 1u);
  ASSERT_EQ(wide.size(), 1u);
  EXPECT_EQ(narrow[0].text.text.find("Metallic Blue Book (Antistrophe)"),
            std::string::npos)
      << "the narrow column cuts it, which is what this compares against";
  EXPECT_NE(wide[0].text.text.find("Metallic Blue Book (Antistrophe)"),
            std::string::npos);
  // The header shifts with them, so the columns are still labelled correctly.
  EXPECT_EQ(TextColumns(ItemListHeader(Columns(110))) -
                TextColumns(ItemListHeader(Columns(98))),
            Columns(110).name_width - Columns(98).name_width);
}

// Worn items list down the body, then accessories, then carried items. Not the
// enum's order: the rings and second pendant sit with their families.
TEST_F(EquippedListTest, ListsWhatIsWornInTheWindowsOrder) {
  const std::vector<EquipSlot> kExpected = {
      EQUIP_SLOT_PRIMARY_WEAPON,
      EQUIP_SLOT_SECONDARY,
      EQUIP_SLOT_HAT,
      EQUIP_SLOT_TOP,
      EQUIP_SLOT_BOTTOM,
      EQUIP_SLOT_SHOES,
      EQUIP_SLOT_GLOVES,
      EQUIP_SLOT_CAPE,
      EQUIP_SLOT_SHOULDER,
      EQUIP_SLOT_BELT,
      EQUIP_SLOT_FACE_ACCESSORY,
      EQUIP_SLOT_EYE_ACCESSORY,
      EQUIP_SLOT_EARRINGS,
      EQUIP_SLOT_PENDANT,
      EQUIP_SLOT_PENDANT_2,
      EQUIP_SLOT_RING,
      EQUIP_SLOT_RING_2,
      EQUIP_SLOT_RING_3,
      EQUIP_SLOT_RING_4,
      EQUIP_SLOT_EMBLEM,
      EQUIP_SLOT_BADGE,
      EQUIP_SLOT_MEDAL,
      EQUIP_SLOT_POCKET,
      EQUIP_SLOT_PROJECTILE,
      EQUIP_SLOT_TOTEM,
      EQUIP_SLOT_TOTEM_2,
      EQUIP_SLOT_TOTEM_3,
      EQUIP_SLOT_HEART,
  };

  Character proto;
  proto.set_level(60);
  proto.set_job(JOB_FIGHTER);
  proto.set_job_stage(2);
  CharacterInstance c(rng_, std::move(proto));
  // Worn in reverse of the expected order, so the output order comes from the
  // list, not the order they were equipped.
  for (std::vector<EquipSlot>::const_reverse_iterator it = kExpected.rbegin();
       it != kExpected.rend(); ++it) {
    EquipPrototype item;
    item.set_name(EquipSlot_Name(*it));
    item.set_equip_slot(BaseSlot(*it));
    c.PickUp(std::make_unique<EquipInstance>(item));
    ASSERT_TRUE(c.Equip(0)) << EquipSlot_Name(*it);
  }

  std::vector<EquippedRow> rows = EquippedRows(
      c, -1, std::chrono::steady_clock::duration::zero(), Columns());
  std::vector<EquipSlot> worn;
  for (const EquippedRow& row : rows) {
    worn.push_back(row.slot);
  }
  EXPECT_EQ(worn, kExpected);
  // Rows in a slot family say which slot they are; other rows don't.
  EXPECT_NE(rows[17].text.text.find("Ring 3"), std::string::npos)
      << rows[17].text.text;
  EXPECT_NE(rows[14].text.text.find("Pendant 2"), std::string::npos)
      << rows[14].text.text;
}

// The list is fitted to the right column's minimum width in panel_widths.h, and
// at that width it still shows the name, the slot and the upgrades. Two
// potential lines outrank the scroll count, which takes what is left.
TEST_F(EquippedListTest, TheHeadersFitTheRightColumnMinimum) {
  ItemColumns columns = Columns();
  EXPECT_LE(TextColumns(ItemListHeader(columns)) + kItemListGutter + 2,
            kRightColumnMin);
  for (ItemColumn column : {ItemColumn::kName, ItemColumn::kSlot,
                            ItemColumn::kStars, ItemColumn::kPotential}) {
    EXPECT_TRUE(columns.Shows(column));
  }
  EXPECT_EQ(columns.potential_width, EffectsWidth(2, kItemPotentialWidth));
  EXPECT_LE(
      TextColumns(SymbolHeader(SymbolKind::kSacred)) + kItemListGutter + 2,
      kRightColumnMin);
}

}  // namespace
}  // namespace ms
