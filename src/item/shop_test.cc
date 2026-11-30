#include "src/item/shop.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <tuple>
#include <vector>

#include "src/character/exp_table.h"
#include "src/protos/equip.pb.h"
#include "src/protos/item.pb.h"
#include "src/testing/data_files.h"

namespace ms {
namespace {

std::map<std::string, EquipPrototype> LoadEquips() {
  return LoadTestData<EquipPrototype>("equip");
}

EquipPrototype MakeItem(const std::string& name, int level, int price) {
  EquipPrototype e;
  e.set_name(name);
  e.set_required_level(level);
  e.set_shop_price(price);
  e.set_equip_slot(EQUIP_SLOT_PRIMARY_WEAPON);
  return e;
}

// An item the shop doesn't stock, meaning one with no price at all, not a price
// of zero.
EquipPrototype MakeUnpriced(const std::string& name, int level) {
  EquipPrototype e = MakeItem(name, level, 0);
  e.clear_shop_price();
  return e;
}

EquipPrototype MakeItem(const std::string& name, int level, int price,
                        EquipType type) {
  EquipPrototype e = MakeItem(name, level, price);
  e.set_equip_type(type);
  return e;
}

// Setting a price is what stocks an item, and zero is a price: the shop gives
// one item away free, and an item with no price isn't sold.
TEST(ShopTest, StocksOnlyPricedItemsAndZeroIsAPrice) {
  std::map<std::string, EquipPrototype> equips{
      {"free", MakeItem("Free", 10, 0)},
      {"sold", MakeItem("Sold", 10, 5000)},
      {"unsold", MakeUnpriced("Unsold", 10)},
  };
  std::vector<std::string> expected{"free", "sold"};
  EXPECT_EQ(ShopWeaponStock(equips, kPaidInMeso), expected);
}

// Each case keeps earlier sort keys equal and lists the catalog keys opposite
// to the answer, so sorting by key alone wouldn't pass.
TEST(ShopTest, SortsByLevelBeforeAnythingElse) {
  // The pricier item comes first because of its lower level, despite its type,
  // price and name.
  std::map<std::string, EquipPrototype> equips{
      {"a", MakeItem("Anvil", 30, 5000, EQUIP_TYPE_BOW)},
      {"b", MakeItem("Zebra", 10, 9000, EQUIP_TYPE_SPEAR)},
  };
  std::vector<std::string> expected{"b", "a"};
  EXPECT_EQ(ShopWeaponStock(equips, kPaidInMeso), expected);
}

TEST(ShopTest, SortsByWeaponTypeWithinALevel) {
  std::map<std::string, EquipPrototype> equips{
      {"a", MakeItem("Anvil", 10, 5000, EQUIP_TYPE_SPEAR)},
      {"b", MakeItem("Zebra", 10, 5000, EQUIP_TYPE_BOW)},
  };
  std::vector<std::string> expected{"b", "a"};
  EXPECT_EQ(ShopWeaponStock(equips, kPaidInMeso), expected);
}

TEST(ShopTest, SortsByPriceWithinAWeaponType) {
  std::map<std::string, EquipPrototype> equips{
      {"a", MakeItem("Anvil", 10, 9000, EQUIP_TYPE_BOW)},
      {"b", MakeItem("Zebra", 10, 5000, EQUIP_TYPE_BOW)},
  };
  std::vector<std::string> expected{"b", "a"};
  EXPECT_EQ(ShopWeaponStock(equips, kPaidInMeso), expected);
}

TEST(ShopTest, SortsByNameWithinAPrice) {
  std::map<std::string, EquipPrototype> equips{
      {"a", MakeItem("Zebra", 10, 5000, EQUIP_TYPE_BOW)},
      {"b", MakeItem("Anvil", 10, 5000, EQUIP_TYPE_BOW)},
  };
  std::vector<std::string> expected{"b", "a"};
  EXPECT_EQ(ShopWeaponStock(equips, kPaidInMeso), expected);
}

// The shipped shelves, checked pair by pair against the header's four keys.
// Checks sortedness instead of a copied list: a copy would need rewriting for
// every new tier and adds nothing the rule doesn't.
TEST(ShopTest, BothShelvesReadInColumnOrder) {
  std::map<std::string, EquipPrototype> equips = LoadEquips();
  for (const std::vector<std::string>& shelf :
       {ShopWeaponStock(equips, kPaidInMeso),
        ShopEquipStock(equips, kPaidInMeso)}) {
    ASSERT_FALSE(shelf.empty());
    for (int i = 1; i < static_cast<int>(shelf.size()); ++i) {
      const EquipPrototype& above = equips.at(shelf[i - 1]);
      const EquipPrototype& below = equips.at(shelf[i]);
      std::tuple<int, int, int, std::string> keys_above{
          above.required_level(), above.equip_type(), above.shop_price(),
          above.name()};
      std::tuple<int, int, int, std::string> keys_below{
          below.required_level(), below.equip_type(), below.shop_price(),
          below.name()};
      EXPECT_LT(keys_above, keys_below)
          << shelf[i - 1] << " is listed above " << shelf[i];
    }
  }
}

// Stars share the weapon shelf, sorted into their own tier. Worn items have
// their own shelf: a medallion among swords would look like a weapon.
TEST(ShopTest, TheWeaponShelfCarriesTheStarsAndNothingWorn) {
  std::map<std::string, EquipPrototype> equips = LoadEquips();
  int stars = 0;
  for (const std::string& key : ShopWeaponStock(equips, kPaidInMeso)) {
    EquipSlot slot = equips.at(key).equip_slot();
    EXPECT_TRUE(slot == EQUIP_SLOT_PRIMARY_WEAPON ||
                slot == EQUIP_SLOT_PROJECTILE)
        << key << " is on the weapon shelf";
    stars += slot == EQUIP_SLOT_PROJECTILE ? 1 : 0;
  }
  EXPECT_GT(stars, 0) << "the stars have fallen off the weapon shelf";
}

// The shelves split everything the shop stocks: every worn item that isn't a
// weapon, thrown or a pet is on the Equips shelf, so nothing falls between them
// or appears on two.
TEST(ShopTest, TheShelvesSplitEverythingTheShopStocks) {
  std::map<std::string, EquipPrototype> equips = LoadEquips();
  std::set<std::string> shelved;
  for (const std::string& key : ShopPetStock(equips)) {
    EXPECT_TRUE(shelved.insert(key).second) << key << " is shelved twice";
  }
  for (Payment payment : {kPaidInMeso, kPaidInTokens}) {
    for (const std::string& key : ShopWeaponStock(equips, payment)) {
      EXPECT_TRUE(shelved.insert(key).second) << key << " is shelved twice";
    }
    for (const std::string& key : ShopEquipStock(equips, payment)) {
      EquipSlot slot = equips.at(key).equip_slot();
      EXPECT_NE(slot, EQUIP_SLOT_PRIMARY_WEAPON) << key;
      EXPECT_NE(slot, EQUIP_SLOT_PROJECTILE) << key;
      EXPECT_TRUE(shelved.insert(key).second) << key << " is shelved twice";
    }
  }
  int stocked = 0;
  for (const std::pair<const std::string, EquipPrototype>& entry : equips) {
    if (entry.second.has_shop_price() || !entry.second.token_prices().empty()) {
      ++stocked;
      EXPECT_EQ(shelved.count(entry.first), 1u)
          << entry.first << " is priced but on no shelf";
    }
  }
  EXPECT_EQ(static_cast<int>(shelved.size()), stocked);
}

// The pets list in the order the user gave, all free, all sold for meso.
TEST(ShopTest, ThePetShelfIsTheGivenOrderAndFree) {
  std::map<std::string, EquipPrototype> equips = LoadEquips();
  const std::vector<std::string> kOrder = {
      "brown_kitty",        "black_kitty",
      "brown_puppy",        "husky",
      "pink_bunny",         "white_bunny",
      "white_tiger",        "lil_orange_mushroom",
      "lil_green_mushroom", "lil_blue_mushroom",
      "lil_tanjiro",        "lil_nezuko",
      "lil_zenitsu",        "lil_frieren",
      "lil_fern",           "lil_stark",
      "lil_saitama",        "lil_genos",
      "lil_tatsumaki",
  };
  EXPECT_EQ(ShopPetStock(equips), kOrder);
  for (const std::string& key : kOrder) {
    EXPECT_EQ(equips.at(key).shop_price(), 0) << key;
    EXPECT_TRUE(equips.at(key).token_prices().empty()) << key;
  }
}

// Nothing for sale is above the cap: the player could never use it, and an
// endgame item here would be an unrequested balance change.
TEST(ShopTest, NothingAboveTheSixthJobLevelIsForSale) {
  std::map<std::string, EquipPrototype> equips = LoadEquips();
  for (const std::vector<std::string>& shelf :
       {ShopWeaponStock(equips, kPaidInMeso),
        ShopEquipStock(equips, kPaidInMeso)}) {
    for (const std::string& key : shelf) {
      EXPECT_LE(equips.at(key).required_level(), kSixthJobLevel)
          << key << " is for sale";
    }
  }
}

// The token shelf is the same shelf read for a different price: an item has one
// price or the other, so neither list can contain anything from the other.
TEST(ShopTest, TheTokenShelvesHoldWhatATokenBuys) {
  std::map<std::string, EquipPrototype> equips = LoadEquips();
  std::vector<std::string> weapons = ShopWeaponStock(equips, kPaidInTokens);
  std::vector<std::string> worn = ShopEquipStock(equips, kPaidInTokens);
  EXPECT_EQ(weapons.size(), 40u) << "a weapon per type at each of the four "
                                    "token tiers";
  EXPECT_EQ(worn.size(), 108u)
      << "ten Frozen and ten Princess No off-hands, four Cygnus shoulders, "
         "and three pieces of Root Abyss, seven each of AbsoLab and Arcane "
         "Umbra armour and four of Eternal per branch";
  for (const std::vector<std::string>& shelf : {weapons, worn}) {
    for (const std::string& key : shelf) {
      const EquipPrototype& proto = equips.at(key);
      EXPECT_FALSE(proto.token_prices().empty()) << key << " costs no token";
      EXPECT_FALSE(proto.has_shop_price())
          << key << " is on the meso shelf too";
    }
  }
  for (const std::string& key : ShopWeaponStock(equips, kPaidInMeso)) {
    EXPECT_TRUE(equips.at(key).token_prices().empty())
        << key << " is on the meso shelf and the token shelf at once";
  }
}

// A token buys the tier above everything meso buys for the same slot, so a
// token is never the worse buy. Per slot, since the meso shelf's rings and
// secondaries stop at different levels.
TEST(ShopTest, ATokenTierIsAboveEveryMesoTierOfItsSlot) {
  std::map<std::string, EquipPrototype> equips = LoadEquips();
  std::map<EquipSlot, int> highest;
  for (const std::vector<std::string>& shelf :
       {ShopWeaponStock(equips, kPaidInMeso),
        ShopEquipStock(equips, kPaidInMeso)}) {
    for (const std::string& key : shelf) {
      const EquipPrototype& proto = equips.at(key);
      highest[proto.equip_slot()] =
          std::max(highest[proto.equip_slot()], proto.required_level());
    }
  }
  int checked = 0;
  for (const std::vector<std::string>& shelf :
       {ShopWeaponStock(equips, kPaidInTokens),
        ShopEquipStock(equips, kPaidInTokens)}) {
    for (const std::string& key : shelf) {
      ++checked;
      const EquipPrototype& proto = equips.at(key);
      EXPECT_GT(proto.required_level(), highest[proto.equip_slot()]) << key;
    }
  }
  EXPECT_GT(checked, 0) << "nothing is bought with a token";
}

ItemPrototype MakeStackable(const std::string& name, int price) {
  ItemPrototype p;
  p.set_name(name);
  p.set_shop_price(price);
  return p;
}

// The same rule as the equip shelf: a price stocks an item, and an item with no
// price isn't sold.
TEST(ShopEtcStockTest, OnlyPricedItemsAreStocked) {
  std::map<std::string, ItemPrototype> items;
  items["trace"] = MakeStackable("Spell Trace", 5000);
  items["shell"] = MakeStackable("Snail Shell", 0);
  EXPECT_EQ(ShopEtcStock(items), std::vector<std::string>{"trace"});
}

TEST(ShopEtcStockTest, CheapestFirstThenByName) {
  std::map<std::string, ItemPrototype> items;
  items["c"] = MakeStackable("Zinc", 10);
  items["a"] = MakeStackable("Alum", 10);
  items["b"] = MakeStackable("Brass", 5);
  EXPECT_EQ(ShopEtcStock(items), (std::vector<std::string>{"b", "a", "c"}));
}

// Uses the shipped catalog, so a missing shop_price on the trace would be
// caught here.
TEST(ShopEtcStockTest, TheSpellTraceIsStocked) {
  std::map<std::string, ItemPrototype> items =
      LoadTestData<ItemPrototype>("items");
  std::vector<std::string> stock = ShopEtcStock(items);
  ASSERT_EQ(stock.size(), 1u) << "the Etc shelf holds more than the trace now";
  EXPECT_EQ(stock[0], "spell_trace");
  EXPECT_EQ(items.at("spell_trace").shop_price(), 5000);
  EXPECT_EQ(items.at("spell_trace").kind(), ITEM_KIND_SPELL_TRACE)
      << "what buys it lands in the purse, not on a tab";
}

EquipPrototype TokenPiece(const std::string& name, EquipSlot slot,
                          const std::string& token) {
  EquipPrototype e;
  e.set_name(name);
  e.set_required_level(160);
  e.set_equip_slot(slot);
  TokenPrice* price = e.add_token_prices();
  price->set_token_item(token);
  price->set_count(2);
  return e;
}

ItemPrototype ArmorBox() {
  ItemPrototype box;
  box.set_name("Box");
  box.mutable_box()->add_token_items("coin");
  box.mutable_box()->add_slots(EQUIP_SLOT_SHOES);
  box.mutable_box()->add_slots(EQUIP_SLOT_HAT);
  return box;
}

// A box holds what its token buys in its slots, in the box's slot order, and
// nothing bought with another token, in another slot, or for meso.
TEST(BoxStockTest, TheTokenShelfInTheBoxsSlots) {
  EquipPrototype meso_hat = MakeItem("Meso Hat", 160, 100);
  meso_hat.set_equip_slot(EQUIP_SLOT_HAT);
  std::map<std::string, EquipPrototype> equips{
      {"hat", TokenPiece("Hat", EQUIP_SLOT_HAT, "coin")},
      {"shoes", TokenPiece("Shoes", EQUIP_SLOT_SHOES, "coin")},
      {"cape", TokenPiece("Cape", EQUIP_SLOT_CAPE, "coin")},
      {"other", TokenPiece("Other", EQUIP_SLOT_HAT, "other_coin")},
      {"meso_hat", meso_hat},
  };
  ItemPrototype box = ArmorBox();
  std::vector<std::string> expected{"shoes", "hat"};
  EXPECT_EQ(BoxStock(box, equips), expected);
  EXPECT_TRUE(BoxHolds(box, equips.at("hat")));
  EXPECT_FALSE(BoxHolds(box, equips.at("cape")));
  EXPECT_FALSE(BoxHolds(box, equips.at("other")));
  EXPECT_FALSE(BoxHolds(box, equips.at("meso_hat")));
  ItemPrototype not_a_box;
  EXPECT_TRUE(BoxStock(not_a_box, equips).empty());
  EXPECT_FALSE(BoxHolds(not_a_box, equips.at("hat")));
  // A second token adds its shelf, and a piece either token buys comes once.
  box.mutable_box()->add_token_items("other_coin");
  equips["both"] = TokenPiece("Both", EQUIP_SLOT_HAT, "coin");
  TokenPrice* second = equips["both"].add_token_prices();
  second->set_token_item("other_coin");
  second->set_count(2);
  expected = {"shoes", "both", "hat", "other"};
  EXPECT_EQ(BoxStock(box, equips), expected);
}

// A pick box holds what it names, in its order, whatever buys it.
TEST(BoxStockTest, APickBoxHoldsWhatItNames) {
  EquipPrototype red = MakeItem("Red", 160, 0);
  EquipPrototype blue = MakeItem("Blue", 160, 0);
  std::map<std::string, EquipPrototype> equips{
      {"red", red},
      {"blue", blue},
      {"hat", TokenPiece("Hat", EQUIP_SLOT_HAT, "coin")}};
  ItemPrototype box;
  box.mutable_pick_box()->add_equips("Blue");
  box.mutable_pick_box()->add_equips("Red");
  std::vector<std::string> expected{"blue", "red"};
  EXPECT_EQ(BoxStock(box, equips), expected);
  EXPECT_TRUE(BoxHolds(box, red));
  EXPECT_FALSE(BoxHolds(box, equips.at("hat")));
}

// A weapon for each of the ten branches, and seven pieces for each of the four
// lines.
TEST(BoxStockTest, TheAbsoLabBoxesAreStocked) {
  std::map<std::string, EquipPrototype> equips = LoadEquips();
  std::map<std::string, ItemPrototype> items =
      LoadTestData<ItemPrototype>("items");
  EXPECT_EQ(BoxStock(items.at("absolab_weapon_box"), equips).size(), 10u);
  EXPECT_EQ(BoxStock(items.at("absolab_armor_box"), equips).size(), 28u);
  // Arcane Umbra: one weapon per branch even though both coins buy it, and
  // seven armour pieces per line.
  EXPECT_EQ(BoxStock(items.at("arcane_umbra_weapon_box"), equips).size(), 10u);
  EXPECT_EQ(BoxStock(items.at("arcane_umbra_armor_box"), equips).size(), 28u);
  EXPECT_EQ(
      BoxStock(items.at("wills_cursed_spellbook_selection_box"), equips).size(),
      4u);
}

TEST(FitsWeaponsTest, WeaponsAmmoAndTheRest) {
  auto make = [](EquipSlot slot, EquipType type) {
    EquipPrototype e;
    e.set_equip_slot(slot);
    e.set_equip_type(type);
    return e;
  };
  EquipPrototype crossbow =
      make(EQUIP_SLOT_PRIMARY_WEAPON, EQUIP_TYPE_CROSSBOW);
  EquipPrototype bow = make(EQUIP_SLOT_PRIMARY_WEAPON, EQUIP_TYPE_BOW);
  EquipPrototype bolts =
      make(EQUIP_SLOT_PROJECTILE, EQUIP_TYPE_ARROW_FOR_CROSSBOW);
  EquipPrototype arrows = make(EQUIP_SLOT_PROJECTILE, EQUIP_TYPE_ARROW_FOR_BOW);
  EquipPrototype thimble = make(EQUIP_SLOT_SECONDARY, EQUIP_TYPE_BOW_THIMBLE);
  std::vector<EquipType> marksman = {EQUIP_TYPE_CROSSBOW};
  EXPECT_TRUE(FitsWeapons(crossbow, marksman));
  EXPECT_TRUE(FitsWeapons(bolts, marksman));
  EXPECT_FALSE(FitsWeapons(bow, marksman));
  EXPECT_FALSE(FitsWeapons(arrows, marksman));
  EXPECT_TRUE(FitsWeapons(thimble, marksman)) << "secondaries filter elsewhere";
  EXPECT_TRUE(FitsWeapons(bow, {})) << "a 1st job sees every weapon";
  EXPECT_TRUE(FitsWeapons(arrows, {}));
}

}  // namespace
}  // namespace ms
