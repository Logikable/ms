#include "src/frontend/screens/trade/bank_panel.h"

#include <gtest/gtest.h>

#include <map>
#include <memory>
#include <string>
#include <vector>

#include "ftxui/dom/elements.hpp"
#include "ftxui/screen/screen.hpp"
#include "src/frontend/testing/panel_test_base.h"
#include "src/frontend/testing/screen_text.h"
#include "src/item/equip_instance.h"
#include "src/item/item.h"
#include "src/protos/item.pb.h"

namespace ms {
namespace {

ItemPrototype Stack(const std::string& name, ItemKind kind, int max_stack) {
  ItemPrototype proto;
  proto.set_name(name);
  proto.set_kind(kind);
  proto.set_max_stack(max_stack);
  return proto;
}

class BankPanelTest : public PanelTest {
 protected:
  void SetUp() override {
    PanelTest::SetUp();
    UnlockEverything();
    items_[kSpellTraceName] = Stack(kSpellTraceName, ITEM_KIND_SPELL_TRACE, 0);
    items_["chaos"] = Stack("Chaos Scroll", ITEM_KIND_UNSPECIFIED, 100);
    items_["shell"] = Stack("Green Snail Shell", ITEM_KIND_UNSPECIFIED, 100);
    c_.AddMeso(1234567);
    c_.AddItem(items_[kSpellTraceName], 900);
    c_.AddItem(items_["chaos"], 12);
    c_.AddItem(items_["shell"], 40);
    c_.AddVPoints(5000);
    c_.PickUp(std::make_unique<EquipInstance>(sword_));
    panel_ = std::make_unique<BankPanel>(c_, account_, items_);
    panel_->Reset();
  }

  std::string Text() {
    ftxui::Screen screen = ftxui::Screen::Create(ftxui::Dimension::Fixed(120),
                                                 ftxui::Dimension::Fixed(40));
    ftxui::Render(screen, ftxui::center(panel_->Render()));
    return ScreenText(screen);
  }

  // Down onto the first row of whichever half has the cursor.
  // Down from the top row into the list, past the bank's page row.
  void ToList() {
    panel_->MoveRow(1);
    if (panel_->cursor().kind == BankCursor::Kind::kTab) {
      panel_->MoveRow(1);
    }
  }

  // Right until the cursor is on the given stop of the top row.
  void ToStop(int times) {
    for (int i = 0; i < times; ++i) {
      panel_->MoveCursor(1);
    }
  }

  const BankInstance& bank() const {
    return account_.bank();
  }

  std::mt19937 rng_{1};
  CharacterInstance c_ = MakeCharacter(210);
  AccountInstance account_;
  std::map<std::string, ItemPrototype> items_;
  std::unique_ptr<BankPanel> panel_;
};

// The cursor starts on the bag's Equip chip, Tab moves to the bank, and each
// half keeps its own tab and row.
TEST_F(BankPanelTest, TabCrossesAndEachHalfKeepsItsPlace) {
  EXPECT_EQ(panel_->zone(), BankZone::kBag);
  EXPECT_EQ(panel_->cursor().kind, BankCursor::Kind::kTab);
  EXPECT_FALSE(panel_->on_etc_tab());

  panel_->MoveCursor(1);
  EXPECT_TRUE(panel_->on_etc_tab()) << "standing on the chip opens the tab";

  panel_->NextZone();
  EXPECT_EQ(panel_->zone(), BankZone::kBank);
  EXPECT_FALSE(panel_->on_etc_tab()) << "the bank's own tab, not the bag's";

  panel_->NextZone();
  EXPECT_EQ(panel_->zone(), BankZone::kBag);
  EXPECT_TRUE(panel_->on_etc_tab());
}

// The top row is a ring of five: the two chips, then the three balances.
TEST_F(BankPanelTest, TheTopRowWalksChipsThenBalances) {
  ToStop(2);
  BankCursor cursor = panel_->cursor();
  EXPECT_EQ(cursor.kind, BankCursor::Kind::kCurrency);
  EXPECT_EQ(cursor.currency, BankCurrency::kMeso);
  EXPECT_EQ(panel_->held(BankCurrency::kMeso), 1234567);
  EXPECT_TRUE(panel_->on_etc_tab())
      << "the tab the cursor passed through stays open";

  ToStop(1);
  EXPECT_EQ(panel_->cursor().currency, BankCurrency::kSpellTraces);
  EXPECT_EQ(panel_->held(BankCurrency::kSpellTraces), 900);

  ToStop(1);
  EXPECT_EQ(panel_->cursor().currency, BankCurrency::kVPoints);
  EXPECT_EQ(panel_->held(BankCurrency::kVPoints), 5000);
  EXPECT_NE(Text().find("5,000 VP"), std::string::npos);

  ToStop(1);
  EXPECT_EQ(panel_->cursor().kind, BankCursor::Kind::kTab) << "round the ring";
}

// Below the 5th job the V Points cell and its stop aren't there.
TEST_F(BankPanelTest, VPointsWaitForTheFifthJob) {
  CharacterInstance young = MakeCharacter(199);
  AccountInstance account;
  BankPanel panel(young, account, items_);
  panel.Reset();
  for (int i = 0; i < 4; ++i) {
    panel.MoveCursor(1);
  }
  EXPECT_EQ(panel.cursor().kind, BankCursor::Kind::kTab) << "a ring of four";
}

// Down enters the list, and Up from its first row returns to the chip of the
// tab being shown, not wherever the cursor was on the top row.
TEST_F(BankPanelTest, UpOffTheListReturnsToTheOpenTabsChip) {
  ToStop(2);  // the meso cell
  panel_->MoveRow(1);
  EXPECT_EQ(panel_->cursor().kind, BankCursor::Kind::kRow);
  EXPECT_EQ(panel_->cursor().index, 0);

  panel_->MoveRow(-1);
  EXPECT_EQ(panel_->cursor().kind, BankCursor::Kind::kTab);
  panel_->MoveRow(-1);
  EXPECT_EQ(panel_->cursor().kind, BankCursor::Kind::kRow)
      << "up off the bar goes round to the last row";
}

TEST_F(BankPanelTest, MovingAnEquipCrossesAndBackAgain) {
  ToList();
  ASSERT_EQ(panel_->cursor().kind, BankCursor::Kind::kRow);
  EXPECT_EQ(panel_->MoveSelected(), "");
  EXPECT_EQ(c_.inventory().size(), 0);
  ASSERT_EQ(bank().page(0).size(), 1);
  EXPECT_EQ(bank().page(0)[0].name(), "Sword");
  EXPECT_EQ(panel_->cursor().kind, BankCursor::Kind::kTab)
      << "nothing left to stand on, so the cursor climbs to the chip";

  panel_->NextZone();
  ToList();
  EXPECT_EQ(panel_->MoveSelected(), "");
  EXPECT_EQ(bank().page(0).size(), 0);
  EXPECT_EQ(c_.inventory().size(), 1);
  panel_->MoveCursor(1);
  EXPECT_EQ(panel_->cursor().kind, BankCursor::Kind::kTab)
      << "an emptied page leaves the cursor on the page row";
}

// Down from the bank's top row stops at the pages, Right opens the next one,
// and an item moved in lands on the page that is open.
TEST_F(BankPanelTest, TheBankShowsOnePageAtATime) {
  account_.mutable_bank().AddEquip(0, std::make_unique<EquipInstance>(sword_));
  panel_->NextZone();
  panel_->MoveRow(1);
  EXPECT_EQ(panel_->cursor().kind, BankCursor::Kind::kTab);
  panel_->MoveRow(1);
  EXPECT_EQ(panel_->cursor().kind, BankCursor::Kind::kRow);
  panel_->MoveRow(-1);
  panel_->MoveCursor(1);
  panel_->MoveRow(1);
  EXPECT_EQ(panel_->cursor().kind, BankCursor::Kind::kTab)
      << "page 2 is empty, so Down goes round to the top row";
  EXPECT_FALSE(panel_->on_etc_tab());
  panel_->MoveRow(-1);
  EXPECT_EQ(panel_->cursor().kind, BankCursor::Kind::kTab) << "the pages";
  EXPECT_EQ(panel_->selected_equip(), nullptr);

  panel_->NextZone();
  ToList();
  EXPECT_EQ(panel_->MoveSelected(), "");
  EXPECT_EQ(bank().page(1).size(), 1);
  EXPECT_EQ(bank().page(0).size(), 1);

  // The Etc tab has no pages.
  ItemPrototype shell;
  shell.set_name("Green Snail Shell");
  shell.set_max_stack(100);
  account_.mutable_bank().AddItem(shell, 1);
  panel_->NextZone();
  panel_->MoveRow(-1);  // the pages -> the Equip chip
  panel_->MoveCursor(1);
  ASSERT_TRUE(panel_->on_etc_tab());
  panel_->MoveRow(1);
  EXPECT_EQ(panel_->cursor().kind, BankCursor::Kind::kRow);
}

// A whole stack row moves at once, and the cursor lands on the row that moved
// up.
TEST_F(BankPanelTest, MovingAStackTakesTheWholeRow) {
  panel_->MoveCursor(1);  // the Etc chip
  ToList();
  int rows = static_cast<int>(c_.stackables().size());
  ASSERT_EQ(rows, 2) << "the two drops; the traces are a balance, not a row";

  EXPECT_EQ(panel_->MoveSelected(), "");
  EXPECT_EQ(static_cast<int>(c_.stackables().size()), rows - 1);
  EXPECT_EQ(bank().stacks().size(), 1);
  EXPECT_EQ(panel_->cursor().kind, BankCursor::Kind::kRow)
      << "the next row slid up into this place";
  EXPECT_EQ(panel_->cursor().index, 0);

  // And back out of the bank's own Etc tab.
  panel_->NextZone();
  panel_->MoveCursor(1);
  ToList();
  EXPECT_EQ(panel_->MoveSelected(), "");
  EXPECT_EQ(static_cast<int>(c_.stackables().size()), rows);
  EXPECT_TRUE(bank().stacks().empty());
}

// A symbol is bound to the character who levelled it, so it can never go into
// the account's bank. Only the way in is checked, so one banked before the rule
// existed can still come back out.
TEST_F(BankPanelTest, ASymbolWillNotGoIntoTheBank) {
  EquipPrototype symbol;
  symbol.set_name("Arcane Symbol: Vanishing Journey");
  symbol.set_equip_slot(EQUIP_SLOT_SYMBOL_VANISHING_JOURNEY);
  symbol.mutable_arcane_symbol()->set_meso_cost_base(8);
  c_.PickUp(std::make_unique<EquipInstance>(symbol));

  ToList();
  panel_->MoveRow(1);
  ASSERT_EQ(panel_->cursor().index, 1);
  EXPECT_EQ(panel_->MoveSelected(), "Symbols can't be stored.");
  EXPECT_EQ(c_.inventory().size(), 2) << "and nothing left the bag";
  EXPECT_EQ(bank().page(0).size(), 0);

  account_.mutable_bank().AddEquip(0, std::make_unique<EquipInstance>(symbol));
  panel_->NextZone();
  ToList();
  EXPECT_EQ(panel_->MoveSelected(), "");
  EXPECT_EQ(bank().page(0).size(), 0);
  EXPECT_EQ(c_.inventory().size(), 3);
}

TEST_F(BankPanelTest, ABoxGoesIntoTheBank) {
  ItemPrototype box;
  box.set_name("AbsoLab Armor Box");
  box.mutable_box()->add_token_items("absolab_coin");
  c_.AddItem(box, 1);
  panel_->MoveCursor(1);  // the Etc chip
  ToList();
  panel_->MoveRow(2);
  ASSERT_EQ(panel_->selected_stack()->name(), "AbsoLab Armor Box");
  panel_->MoveSelected();
  EXPECT_EQ(c_.CountItem(box), 0);
  EXPECT_EQ(bank().stacks().size(), 1);
}

TEST_F(BankPanelTest, AFullTabRefusesAndSaysWhich) {
  for (int i = 0; i < kBankPageCapacity; ++i) {
    account_.mutable_bank().AddEquip(0,
                                     std::make_unique<EquipInstance>(sword_));
  }
  ToList();
  EXPECT_EQ(panel_->MoveSelected(), "This page is full.");
  EXPECT_EQ(c_.inventory().size(), 1) << "and nothing left the bag";

  // The other way: a full bag refuses what the bank offers.
  while (!c_.inventory().full()) {
    c_.PickUp(std::make_unique<EquipInstance>(sword_));
  }
  panel_->NextZone();
  ToList();
  EXPECT_EQ(panel_->MoveSelected(), "Inventory full.");
  EXPECT_EQ(bank().page(0).size(), kBankPageCapacity);
}

TEST_F(BankPanelTest, BalancesCrossBothWays) {
  ToStop(2);
  panel_->MoveCurrency(BankCurrency::kMeso, 34567);
  EXPECT_EQ(c_.meso(), 1200000);
  EXPECT_EQ(bank().meso(), 34567);

  ToStop(1);
  panel_->MoveCurrency(BankCurrency::kSpellTraces, 400);
  EXPECT_EQ(c_.CountItem(kSpellTraceName), 500);
  EXPECT_EQ(bank().CountCurrency(kSpellTraceName), 400);

  ToStop(1);
  panel_->MoveCurrency(BankCurrency::kVPoints, 1500);
  EXPECT_EQ(c_.v_points(), 3500);
  EXPECT_EQ(bank().v_points(), 1500);

  // Asking for more than is held is clamped to what is there, and nothing is
  // created.
  panel_->NextZone();
  ToStop(2);
  panel_->MoveCurrency(BankCurrency::kMeso, 99999999);
  EXPECT_EQ(bank().meso(), 0);
  EXPECT_EQ(c_.meso(), 1234567);
  panel_->MoveCurrency(BankCurrency::kVPoints, 99999);
  EXPECT_EQ(bank().v_points(), 0);
  EXPECT_EQ(c_.v_points(), 5000);
}

// A withdrawal stops at the bag's cap and leaves the rest in the bank, rather
// than losing it.
TEST_F(BankPanelTest, VPointsLeaveTheBankOnlyAsFarAsTheCap) {
  account_.mutable_bank().AddVPoints(kMaxVPoints);
  panel_->NextZone();
  panel_->MoveCurrency(BankCurrency::kVPoints, kMaxVPoints);
  EXPECT_EQ(c_.v_points(), kMaxVPoints);
  EXPECT_EQ(bank().v_points(), 5000);
}

TEST_F(BankPanelTest, SortFilesTheHalfTheCursorIsIn) {
  account_.mutable_bank().AddEquip(0, std::make_unique<EquipInstance>(sword_));
  EquipPrototype hat;
  hat.set_name("Hat");
  hat.set_equip_slot(EQUIP_SLOT_HAT);
  hat.add_equip_job_categories(EQUIP_JOB_CATEGORY_UNIVERSAL);
  account_.mutable_bank().AddEquip(0, std::make_unique<EquipInstance>(hat));

  panel_->NextZone();
  panel_->SortActiveTab();
  EXPECT_EQ(bank().page(0)[0].name(), "Hat")
      << "the beginner can wear it, and what can be worn leads";
}

// Both halves draw, both are labelled, and the screen fits the shortest
// terminal the game supports.
TEST_F(BankPanelTest, BothHalvesDrawAndTheScreenFits) {
  std::string screen = Text();
  EXPECT_NE(screen.find("Inventory"), std::string::npos);
  EXPECT_NE(screen.find("Bank"), std::string::npos);
  EXPECT_NE(screen.find("Sword"), std::string::npos);
  EXPECT_NE(screen.find("1,234,567"), std::string::npos);

  ftxui::Element element = panel_->Render();
  element->ComputeRequirement();
  EXPECT_LE(element->requirement().min_y, 30);
  EXPECT_LE(element->requirement().min_x, 120);
}

TEST_F(BankPanelTest, TheMenusOpenOnWhatTheCursorIsOn) {
  panel_->OpenMenu();
  EXPECT_FALSE(panel_->menu_open()) << "a chip has no item menu";

  panel_->OpenTabMenu();
  EXPECT_TRUE(panel_->tab_menu_open());
  EXPECT_EQ(panel_->tab_menu_selected(), kBankTabMenuSort);
  panel_->CloseMenu();

  ToList();
  panel_->OpenMenu();
  ASSERT_TRUE(panel_->menu_open());
  EXPECT_FALSE(panel_->tab_menu_open()) << "never both at once";
  EXPECT_EQ(panel_->menu_selected(), kBankMenuInspect);
  panel_->OnMenuEvent(ftxui::Event::ArrowDown);
  EXPECT_EQ(panel_->menu_selected(), kBankMenuMove);
  EXPECT_NE(Text().find("Move"), std::string::npos);
}

// The tab menu hangs at the half's left edge, under the tab it sorts; the item
// menu stays over the item's stats.
TEST_F(BankPanelTest, TheTabMenuHangsUnderTheTabBar) {
  auto sort_column = [this]() {
    ftxui::Element element = panel_->Render();
    ftxui::Screen screen = ftxui::Screen::Create(ftxui::Dimension::Fixed(120),
                                                 ftxui::Dimension::Fixed(30));
    ftxui::Render(screen, element);
    for (int y = 0; y < screen.dimy(); ++y) {
      for (int x = 0; x + 3 < screen.dimx(); ++x) {
        if (screen.PixelAt(x, y).character == "S" &&
            screen.PixelAt(x + 1, y).character == "o" &&
            screen.PixelAt(x + 2, y).character == "r" &&
            screen.PixelAt(x + 3, y).character == "t") {
          return x;
        }
      }
    }
    return -1;
  };
  panel_->OpenTabMenu();
  const int column = sort_column();
  ASSERT_GE(column, 0);
  EXPECT_LT(column, 10);
}

TEST_F(BankPanelTest, InspectReachesTheItemInEitherHalf) {
  ToList();
  ASSERT_NE(panel_->selected_equip(), nullptr);
  EXPECT_EQ(panel_->selected_equip()->name(), "Sword");
  EXPECT_EQ(panel_->selected_stack(), nullptr);

  panel_->MoveRow(-1);
  panel_->MoveCursor(1);  // the Etc chip
  ToList();
  EXPECT_EQ(panel_->selected_equip(), nullptr);
  ASSERT_NE(panel_->selected_stack(), nullptr);

  account_.mutable_bank().AddEquip(0, std::make_unique<EquipInstance>(sword_));
  panel_->NextZone();
  ToList();
  ASSERT_NE(panel_->selected_equip(), nullptr);
  EXPECT_EQ(panel_->selected_equip()->name(), "Sword");
}

// Two windows side by side, each fitted to its own rows. A full purse is the
// widest thing either shows.
TEST_F(BankPanelTest, NeitherHalfWeldsARowToItsRightBorder) {
  EXPECT_TRUE(RowsTouchingTheRightBorder(panel_->Render()).empty());
}
}  // namespace
}  // namespace ms
