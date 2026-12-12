#include "src/frontend/screens/trade/shop_panel.h"

#include <gtest/gtest.h>

#include <limits>
#include <map>
#include <memory>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include "ftxui/component/event.hpp"
#include "ftxui/dom/elements.hpp"
#include "ftxui/screen/screen.hpp"
#include "src/character/character.h"
#include "src/frontend/testing/screen_text.h"
#include "src/frontend/widgets/chrome.h"
#include "src/frontend/widgets/text/colors.h"
#include "src/item/equip_instance.h"
#include "src/item/item.h"
#include "src/protos/character.pb.h"
#include "src/protos/equip.pb.h"
#include "src/protos/item.pb.h"

namespace ms {
namespace {

EquipPrototype MakeItem(const std::string& name, int level, int price,
                        EquipJobCategory job = EQUIP_JOB_CATEGORY_UNIVERSAL,
                        EquipType type = EQUIP_TYPE_ONE_HANDED_SWORD,
                        EquipSlot slot = EQUIP_SLOT_PRIMARY_WEAPON) {
  EquipPrototype e;
  e.set_name(name);
  e.set_equip_slot(slot);
  e.set_equip_type(type);
  e.set_required_level(level);
  e.set_shop_price(price);
  e.add_equip_job_categories(job);
  return e;
}

// An item the shop doesn't stock: it has no price at all, which differs from a
// price of zero, since the shop gives some items away for nothing.
EquipPrototype MakeUnpricedItem(
    const std::string& name, int level,
    EquipJobCategory job = EQUIP_JOB_CATEGORY_UNIVERSAL,
    EquipType type = EQUIP_TYPE_ONE_HANDED_SWORD,
    EquipSlot slot = EQUIP_SLOT_PRIMARY_WEAPON);

// The same item on the token shelf: it names a token instead of a price, which
// is what puts it there.
EquipPrototype MakeTokenItem(
    const std::string& name, int level, const std::string& token, int count,
    EquipJobCategory job = EQUIP_JOB_CATEGORY_UNIVERSAL,
    EquipType type = EQUIP_TYPE_ONE_HANDED_SWORD,
    EquipSlot slot = EQUIP_SLOT_PRIMARY_WEAPON) {
  EquipPrototype e = MakeUnpricedItem(name, level, job, type, slot);
  TokenPrice* price = e.add_token_prices();
  price->set_token_item(token);
  price->set_count(count);
  return e;
}

EquipPrototype MakeUnpricedItem(const std::string& name, int level,
                                EquipJobCategory job, EquipType type,
                                EquipSlot slot) {
  EquipPrototype e = MakeItem(name, level, /*price=*/0, job, type, slot);
  e.clear_shop_price();
  return e;
}

ItemPrototype MakeToken(const std::string& name, CurrencyColor color,
                        const std::string& mark = "●") {
  ItemPrototype p;
  p.set_name(name);
  p.set_currency_mark(mark);
  p.set_currency_color(color);
  return p;
}

ItemPrototype MakeStackable(const std::string& name, int price, int stack) {
  ItemPrototype p;
  p.set_name(name);
  p.set_shop_price(price);
  p.set_max_stack(stack);
  return p;
}

class ShopPanelTest : public testing::Test {
 protected:
  // Measured from the element rather than with ftxui::Dimension::Fit, which
  // clips to a test's 80-column fallback terminal.
  ftxui::Screen Draw(const ShopPanel& panel) {
    ftxui::Element element = panel.Render();
    element->ComputeRequirement();
    ftxui::Screen screen = ftxui::Screen::Create(
        ftxui::Dimension::Fixed(element->requirement().min_x),
        ftxui::Dimension::Fixed(element->requirement().min_y));
    ftxui::Render(screen, element);
    return screen;
  }

  std::string Render(const ShopPanel& panel) {
    return Draw(panel).ToString();
  }

  // The index of the first rendered row containing `needle`, or -1.
  int RowIndexWith(const ShopPanel& panel, const std::string& needle) {
    std::string rendered = Render(panel);
    int row = 0;
    size_t start = 0;
    while (start <= rendered.size()) {
      size_t end = rendered.find('\n', start);
      if (end == std::string::npos) {
        end = rendered.size();
      }
      if (rendered.substr(start, end - start).find(needle) !=
          std::string::npos) {
        return row;
      }
      start = end + 1;
      row++;
    }
    return -1;
  }

  int RenderHeight(const ShopPanel& panel) {
    ftxui::Element element = panel.Render();
    element->ComputeRequirement();
    return element->requirement().min_y;
  }

  int RenderWidth(const ShopPanel& panel) {
    ftxui::Element element = panel.Render();
    element->ComputeRequirement();
    return element->requirement().min_x;
  }

  // The panel centred on a terminal of the given size, returning every row, so
  // anything drawn outside the window isn't clipped before it is read.
  std::vector<std::string> ScreenRows(const ShopPanel& panel, int width = 100,
                                      int height = 40) {
    ftxui::Screen screen = ftxui::Screen::Create(
        ftxui::Dimension::Fixed(width), ftxui::Dimension::Fixed(height));
    ftxui::Render(screen, ftxui::center(panel.Render()));
    std::vector<std::string> rows;
    for (int y = 0; y < height; ++y) {
      std::string row;
      for (int x = 0; x < width; ++x) {
        // Unpainted cells hold an empty string rather than a space.
        const std::string& cell = screen.PixelAt(x, y).character;
        if (cell.empty()) {
          row += " ";
        } else {
          row += cell;
        }
      }
      rows.push_back(std::move(row));
    }
    return rows;
  }

  // The index of the first row containing `needle`, or -1.
  static int IndexWith(const std::vector<std::string>& rows,
                       const std::string& needle) {
    for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
      if (rows[i].find(needle) != std::string::npos) {
        return i;
      }
    }
    return -1;
  }

  // The index of the last row containing `needle`, for finding a window's
  // bottom border once a menu has drawn its own.
  static int LastIndexWith(const std::vector<std::string>& rows,
                           const std::string& needle) {
    for (int i = static_cast<int>(rows.size()) - 1; i >= 0; --i) {
      if (rows[i].find(needle) != std::string::npos) {
        return i;
      }
    }
    return -1;
  }

  // The colour of the cell containing `cell`, on the row containing
  // `row_needle`. Reads pixels, not escape codes, which describe ftxui's
  // fallback palette. Per cell, since a row has three things that turn red for
  // different reasons.
  ftxui::Color CellColor(const ShopPanel& panel, const std::string& row_needle,
                         const std::string& cell) {
    ftxui::Screen screen = Draw(panel);
    for (int y = 0; y < screen.dimy(); ++y) {
      std::string row;
      // A row is searched as bytes and read as columns, which differ: a border
      // is one column but three bytes, so the byte where a match starts is
      // nowhere near the column it is drawn in.
      std::vector<int> column_of_byte;
      for (int x = 0; x < screen.dimx(); ++x) {
        // Unpainted cells hold an empty string, not a space. Dropping them
        // would join text that isn't actually adjacent.
        std::string ch = screen.PixelAt(x, y).character;
        if (ch.empty()) {
          ch = " ";
        }
        row += ch;
        column_of_byte.insert(column_of_byte.end(), ch.size(), x);
      }
      if (row.find(row_needle) == std::string::npos) {
        continue;
      }
      size_t at = row.find(cell);
      EXPECT_NE(at, std::string::npos)
          << "'" << cell << "' is not on the '" << row_needle << "' row";
      if (at == std::string::npos) {
        return ftxui::Color::Default;
      }
      return screen.PixelAt(column_of_byte[at], y).foreground_color;
    }
    ADD_FAILURE() << "no row holding '" << row_needle << "'";
    return ftxui::Color::Default;
  }

  // The column of the last drawn character on the row containing `row_needle`.
  // Used to check whether two cells are right-aligned: a coin and a token mark
  // have different byte and column counts, so the row's text can't answer it.
  int RightEdgeOf(const ShopPanel& panel, const std::string& row_needle) {
    ftxui::Screen screen = Draw(panel);
    for (int y = 0; y < screen.dimy(); ++y) {
      std::string row;
      for (int x = 0; x < screen.dimx(); ++x) {
        std::string ch = screen.PixelAt(x, y).character;
        row += ch.empty() ? " " : ch;
      }
      if (row.find(row_needle) == std::string::npos) {
        continue;
      }
      // Past the border and the scroll bar's column, both drawn whatever the
      // cost cell says.
      for (int x = screen.dimx() - 1; x >= 0; --x) {
        const std::string& ch = screen.PixelAt(x, y).character;
        if (!ch.empty() && ch != " " && ch != "│" && ch != "┃" && ch != "╹") {
          return x;
        }
      }
    }
    ADD_FAILURE() << "no row holding '" << row_needle << "'";
    return -1;
  }

  CharacterInstance MakeCharacter(int64_t meso, int level = 1,
                                  Job job = JOB_SWORDMAN, int stage = 1) {
    Character proto;
    proto.set_level(level);
    proto.set_job(job);
    // The character's advancement, not just their job line: an off-hand
    // requires the branch, and a 2nd job is a stage as well as a job.
    proto.set_job_stage(stage);
    CharacterInstance c(rng_, std::move(proto));
    c.AddMeso(meso);
    return c;
  }

  // Moves along the bar to `tab` from wherever the panel opened. Up puts the
  // cursor on the bar, and Left and Right only work from there. Up twice, since
  // the pay row is between the list and the tab bar.
  static void OpenShelf(ShopPanel& panel, ShopTab tab) {
    panel.OnEvent(ftxui::Event::ArrowUp);
    panel.OnEvent(ftxui::Event::ArrowUp);
    for (int i = 0; i < tab; ++i) {
      panel.OnEvent(ftxui::Event::ArrowRight);
    }
  }

  // Puts the cursor on the Token half of the open tab's pay row.
  static void OpenTokenShelf(ShopPanel& panel, ShopTab tab) {
    OpenShelf(panel, tab);
    panel.OnEvent(ftxui::Event::ArrowDown);  // tab bar to pay bar
    panel.OnEvent(ftxui::Event::ArrowRight);
  }

  // `count` universal weapons, one per level so they list in name order.
  static std::map<std::string, EquipPrototype> ManyItems(int count) {
    std::map<std::string, EquipPrototype> many;
    for (int i = 0; i < count; ++i) {
      std::string suffix = i < 10 ? "0" + std::to_string(i) : std::to_string(i);
      many["k" + suffix] = MakeItem("Item " + suffix, 10 + i, 100);
    }
    return many;
  }

  std::mt19937 rng_{0};
  std::map<std::string, EquipPrototype> equips_{
      {"long_sword", MakeItem("Long Sword", 10, 5000)},
      {"machete", MakeItem("Machete", 20, 10000, EQUIP_JOB_CATEGORY_WARRIOR)},
      {"gladius", MakeItem("Gladius", 30, 20000, EQUIP_JOB_CATEGORY_WARRIOR)},
      {"scimitar", MakeItem("Scimitar", 30, 20000, EQUIP_JOB_CATEGORY_WARRIOR,
                            EQUIP_TYPE_TWO_HANDED_SWORD)},
      // A thief's, so a warrior never sees it.
      {"subi",
       MakeItem("Subi Throwing-Stars", 10, 1000, EQUIP_JOB_CATEGORY_THIEF,
                EQUIP_TYPE_THROWING_STAR, EQUIP_SLOT_PROJECTILE)},
      // The off-hands of two warrior branches, so tests can check both what the
      // shelf shows and what it holds back.
      {"medallion",
       MakeItem("Powers Medallion", 30, 10000, EQUIP_JOB_CATEGORY_WARRIOR,
                EQUIP_TYPE_MEDALLION, EQUIP_SLOT_SECONDARY)},
      {"rosary", MakeItem("Holy Rosary", 30, 10000, EQUIP_JOB_CATEGORY_WARRIOR,
                          EQUIP_TYPE_ROSARY, EQUIP_SLOT_SECONDARY)},
      {"heirloom", MakeUnpricedItem("Heirloom", 10)},
      // The token shelves: one weapon and one off-hand that only a token can
      // buy.
      {"frozen_sword", MakeTokenItem("Frozen Sword", 120, "weapon_token",
                                     /*count=*/1, EQUIP_JOB_CATEGORY_WARRIOR)},
      // Nine tokens, at a level without a nine in it, so the price is the only
      // 9 on its row and a test can read its colour alone.
      {"frozen_axe", MakeTokenItem("Frozen Axe", 130, "weapon_token",
                                   /*count=*/9, EQUIP_JOB_CATEGORY_WARRIOR)},
      {"frozen_medal",
       MakeTokenItem("Frozen Medal", 120, "secondary_token", /*count=*/1,
                     EQUIP_JOB_CATEGORY_WARRIOR, EQUIP_TYPE_MEDALLION,
                     EQUIP_SLOT_SECONDARY)},
      // A second currency on the same shelf: the Equips shelf uses one token
      // for the off-hands and another for the shoulders.
      {"frozen_shoulder",
       MakeTokenItem("Frozen Shoulder", 140, "shoulder_token", /*count=*/2,
                     EQUIP_JOB_CATEGORY_WARRIOR, EQUIP_TYPE_UNSPECIFIED,
                     EQUIP_SLOT_SHOULDER)},
  };

  std::map<std::string, ItemPrototype> items_{
      {"spell_trace", MakeStackable("Spell Trace", 5000, 30000)},
      // Unpriced, so the Etc shelf never shows it.
      {"shell", MakeStackable("Snail Shell", 0, 200)},
      {"weapon_token", MakeToken("Weapon Token", CURRENCY_COLOR_THEME)},
      {"secondary_token", MakeToken("Secondary Token", CURRENCY_COLOR_ORANGE)},
      {"shoulder_token",
       MakeToken("Shoulder Token", CURRENCY_COLOR_THEME, "▲")},
  };

  // The shopper most tests use: enough meso that the price never matters, at
  // level 1 with no job yet. Tests that need another build their own and leave
  // these two alone.
  CharacterInstance shopper_ = MakeCharacter(100000);
  ShopPanel shop_{shopper_, equips_, items_};
};

// The cost column holds the largest price an item can have, so no price is cut
// short and no price widens the window.
TEST_F(ShopPanelTest, TheCostColumnHoldsAnyPrice) {
  int width = RenderWidth(shop_);
  std::map<std::string, EquipPrototype> equips = equips_;
  equips["dear_sword"] =
      MakeItem("Dear Sword", 0, std::numeric_limits<int32_t>::max());
  ShopPanel shop(shopper_, equips, items_);
  EXPECT_NE(Render(shop).find("2,147,483,647"), std::string::npos);
  EXPECT_EQ(RenderWidth(shop), width);
}

TEST_F(ShopPanelTest, OpensOnTheFirstItemAndWalksTheList) {
  ASSERT_NE(shop_.selected_item(), nullptr);
  EXPECT_EQ(shop_.selected_item()->name(), "Long Sword");
  EXPECT_NE(Render(shop_).find("> Long Sword"), std::string::npos);
  shop_.OnEvent(ftxui::Event::ArrowDown);
  EXPECT_EQ(shop_.selected_item()->name(), "Machete");
  shop_.OnEvent(ftxui::Event::ArrowUp);
  EXPECT_EQ(shop_.selected_item()->name(), "Long Sword");
}

// --- the two tab bars are stops in the same ring ---

// The caret and the white chip are never both on screen, so the caret's
// position shows which of the three has the keys.
TEST_F(ShopPanelTest, ArrowUpFromTheFirstItemLandsOnTheBars) {
  ASSERT_NE(Render(shop_).find("> Long Sword"), std::string::npos);
  shop_.OnEvent(ftxui::Event::ArrowUp);
  EXPECT_EQ(Render(shop_).find("> Long Sword"), std::string::npos);
}

TEST_F(ShopPanelTest, ArrowUpFromTheTopBarLandsOnTheLastItem) {
  shop_.OnEvent(ftxui::Event::ArrowUp);  // first item to pay bar
  shop_.OnEvent(ftxui::Event::ArrowUp);  // pay bar to tab bar
  shop_.OnEvent(ftxui::Event::ArrowUp);  // tab bar to the last item
  EXPECT_EQ(shop_.selected_item()->name(), "Scimitar");
  EXPECT_NE(Render(shop_).find("> Scimitar"), std::string::npos);
}

TEST_F(ShopPanelTest, DownFromTheLastItemReturnsToTheBar) {
  shop_.OnEvent(ftxui::Event::ArrowUp);  // straight to the last item
  shop_.OnEvent(ftxui::Event::ArrowUp);
  shop_.OnEvent(ftxui::Event::ArrowUp);
  ASSERT_NE(Render(shop_).find("> Scimitar"), std::string::npos);
  shop_.OnEvent(ftxui::Event::ArrowDown);  // past the bottom to the tab bar
  EXPECT_EQ(Render(shop_).find("> Scimitar"), std::string::npos);
}

TEST_F(ShopPanelTest, ResetPutsTheCursorBackInTheList) {
  shop_.OnEvent(ftxui::Event::ArrowUp);  // first item to tab bar
  shop_.Reset();
  EXPECT_NE(Render(shop_).find("> Long Sword"), std::string::npos);
}

// --- the stock is what this character could hold ---

// The stock depends on the class, so advancing has to change it. Reset does
// this, and it runs every time the screen opens.
TEST_F(ShopPanelTest, ResetRestocksAfterAJobAdvancement) {
  CharacterInstance c = MakeCharacter(100000, /*level=*/99, JOB_BEGINNER);
  ShopPanel panel(c, equips_, items_);
  ASSERT_EQ(Render(panel).find("Machete"), std::string::npos)
      << "a beginner is no class for a warrior weapon";
  c.AdvanceJob(JOB_SWORDMAN);
  panel.Reset();
  EXPECT_NE(Render(panel).find("Machete"), std::string::npos);
}

// Show All lives in the Options window, which Tab reaches. Enter lifts the
// filter, and an item only it lists shows its type in red.
TEST_F(ShopPanelTest, ShowAllLiftsTheFilterUntilReset) {
  CharacterInstance c = MakeCharacter(100000, /*level=*/1, JOB_SWORDMAN);
  ShopPanel panel(c, equips_, items_);
  ASSERT_NE(Render(panel).find("[ ] Show All"), std::string::npos);
  EXPECT_TRUE(panel.OnEvent(ftxui::Event::Tab));
  EXPECT_TRUE(panel.OnEvent(ftxui::Event::ArrowDown)) << "held by Options";
  panel.OpenMenu();
  EXPECT_FALSE(panel.menu_open()) << "no item has the cursor";
  EXPECT_TRUE(panel.OnEvent(ftxui::Event::Return));
  std::string rendered = Render(panel);
  EXPECT_NE(rendered.find(std::string(kCheckedBox) + " Show All"),
            std::string::npos);
  EXPECT_NE(rendered.find("Subi"), std::string::npos);
  EXPECT_EQ(CellColor(panel, "Subi", "Throwing Star"), kRed);
  EXPECT_NE(CellColor(panel, "Machete", "One-Handed"), kRed);
  EXPECT_EQ(rendered.find("> "), std::string::npos) << "the list lost focus";

  panel.OnEvent(ftxui::Event::TabReverse);
  EXPECT_FALSE(panel.OnEvent(ftxui::Event::Return)) << "Enter is the caller's";
  EXPECT_NE(Render(panel).find("> "), std::string::npos);
  panel.Reset();
  rendered = Render(panel);
  EXPECT_NE(rendered.find("[ ] Show All"), std::string::npos);
  EXPECT_EQ(rendered.find("Subi"), std::string::npos);
}

TEST_F(ShopPanelTest, MenuEntriesGoToTheirScreens) {
  shop_.OpenMenu();
  EXPECT_EQ(shop_.OnMenuEvent(ftxui::Event::Return), kShopInspect)
      << "the menu opens on Inspect";

  shop_.OpenMenu();
  shop_.OnMenuEvent(ftxui::Event::ArrowDown);
  EXPECT_EQ(shop_.OnMenuEvent(ftxui::Event::Return), kShopBuy);

  shop_.OpenMenu();
  shop_.OnMenuEvent(ftxui::Event::ArrowDown);
  shop_.OnMenuEvent(ftxui::Event::ArrowDown);
  EXPECT_EQ(shop_.OnMenuEvent(ftxui::Event::Return), kShop);
}

// Whatever the entry, the menu closes on the way out, or it would still be over
// the list behind the screen it opened.
TEST_F(ShopPanelTest, ChoosingAnEntryClosesTheMenu) {
  shop_.OpenMenu();
  shop_.OnMenuEvent(ftxui::Event::Return);
  EXPECT_FALSE(shop_.menu_open());
  EXPECT_EQ(Render(shop_).find("Inspect"), std::string::npos);
}

TEST_F(ShopPanelTest, EscapeClosesTheMenuAndStaysInTheShop) {
  shop_.OpenMenu();
  EXPECT_EQ(shop_.OnMenuEvent(ftxui::Event::Escape), kShop);
  EXPECT_FALSE(shop_.menu_open());
}

TEST_F(ShopPanelTest, TheMenuStaysUpWhileWalkingIt) {
  shop_.OpenMenu();
  EXPECT_EQ(shop_.OnMenuEvent(ftxui::Event::ArrowDown), kShopMenu);
  EXPECT_EQ(shop_.OnMenuEvent(ftxui::Event::ArrowUp), kShopMenu);
  EXPECT_EQ(shop_.OnMenuEvent(ftxui::Event::Character('x')), kShopMenu)
      << "the menu is modal over the list";
  EXPECT_TRUE(shop_.menu_open());
}

// The menu is drawn floating, so however far down the list it opens, it takes
// no room from the panel and can't stretch it. Checks every item, including the
// last, where the overlay extends furthest past the window.
TEST_F(ShopPanelTest, TheMenuDoesNotGrowThePanel) {
  int closed = RenderHeight(shop_);
  for (int i = 0; i < 4; ++i) {
    shop_.OpenMenu();
    EXPECT_EQ(RenderHeight(shop_), closed)
        << "the menu grew the panel with the cursor on item " << i;
    shop_.OnMenuEvent(ftxui::Event::Escape);
    shop_.OnEvent(ftxui::Event::ArrowDown);
  }
}

// This is why it floats: on the last item the menu extends below the shop
// instead of being held inside it, so it still opens on its item's row.
TEST_F(ShopPanelTest, TheMenuDrawsPastTheBottomBorder) {
  CharacterInstance c = MakeCharacter(100000);
  std::map<std::string, EquipPrototype> many = ManyItems(30);
  ShopPanel panel(c, many, items_);
  panel.OnEvent(ftxui::Event::ArrowUp);  // first item to pay bar
  panel.OnEvent(ftxui::Event::ArrowUp);  // pay bar to tab bar
  panel.OnEvent(ftxui::Event::ArrowUp);  // tab bar to the last item
  // Measured with the menu closed: the window is one height whatever it holds,
  // so its bottom border doesn't depend on the menu.
  int border = IndexWith(ScreenRows(panel), "\u2570");
  ASSERT_GE(border, 0);
  panel.OpenMenu();
  int last_entry = IndexWith(ScreenRows(panel), "Close");
  ASSERT_GE(last_entry, 0);
  EXPECT_GT(last_entry, border) << "the menu is being held inside the window "
                                   "instead of hanging out of it";
}

// The menu opens on the cursor's row wherever that is. Checked at the bottom of
// a list long enough that there is no room below.
TEST_F(ShopPanelTest, TheMenuOpensBesideTheLastItem) {
  CharacterInstance c = MakeCharacter(100000);
  std::map<std::string, EquipPrototype> many = ManyItems(12);
  ShopPanel panel(c, many, items_);
  for (int i = 0; i < 11; ++i) {
    panel.OnEvent(ftxui::Event::ArrowDown);
  }
  ASSERT_EQ(panel.selected_item()->name(), "Item 11");
  panel.OpenMenu();
  std::vector<std::string> rows = ScreenRows(panel);
  // The menu's top border is on the selected item's row, so its first entry is
  // on the row below.
  int item_row = IndexWith(rows, "> Item 11");
  int entry_row = IndexWith(rows, "Inspect");
  ASSERT_GE(item_row, 0);
  ASSERT_GE(entry_row, 0);
  EXPECT_EQ(entry_row, item_row + 1);
}

// The same on an item with plenty of room below it, so the placement isn't only
// right at one end of the list.
TEST_F(ShopPanelTest, TheMenuOpensBesideTheFirstItem) {
  CharacterInstance c = MakeCharacter(100000);
  std::map<std::string, EquipPrototype> many = ManyItems(12);
  ShopPanel panel(c, many, items_);
  panel.OpenMenu();
  std::vector<std::string> rows = ScreenRows(panel);
  int item_row = IndexWith(rows, "> Item 00");
  int entry_row = IndexWith(rows, "Inspect");
  ASSERT_GE(item_row, 0);
  ASSERT_GE(entry_row, 0);
  EXPECT_EQ(entry_row, item_row + 1);
}

// Extending out of the window is fine; extending off the terminal isn't, since
// none of it would be drawn. On a screen with only one row to spare, the menu
// gives up its placement and moves up to sit on the last row.
TEST_F(ShopPanelTest, TheMenuSlidesBackOntoAShortScreen) {
  for (int i = 0; i < 3; ++i) {
    shop_.OnEvent(ftxui::Event::ArrowDown);
  }
  shop_.OpenMenu();
  constexpr int kHeight = 13;
  std::vector<std::string> rows = ScreenRows(shop_, /*width=*/100, kHeight);
  // The lowest bottom-left corner on screen is the menu's own, and it must be
  // on screen.
  EXPECT_EQ(LastIndexWith(rows, "\u2570"), kHeight - 1);
  EXPECT_NE(IndexWith(rows, "Close"), -1);
}

// Shorter still, and the menu and the rows above it no longer fit together. It
// stays whole and lets the blank space that positions it run off the top,
// rather than keeping its placement and losing its last entry.
TEST_F(ShopPanelTest, TheMenuStaysWholeOnAShortTerminal) {
  for (int i = 0; i < 3; ++i) {
    shop_.OnEvent(ftxui::Event::ArrowDown);
  }
  shop_.OpenMenu();
  constexpr int kHeight = 12;
  std::vector<std::string> rows = ScreenRows(shop_, /*width=*/100, kHeight);
  EXPECT_EQ(LastIndexWith(rows, "\u2570"), kHeight - 1);
  EXPECT_NE(IndexWith(rows, "Inspect"), -1);
  EXPECT_NE(IndexWith(rows, "Close"), -1);
}

// --- a list longer than the window ---

// Fifteen rows on screen at once, so a warrior's list, the longest of any
// class, nearly fits, and the window still fits a modest terminal.
constexpr int kVisibleRows = 15;

// The cursor stays in the middle of the window, so there is always list on both
// sides to read. This is ScrollWindowStart, which every list uses.
TEST_F(ShopPanelTest, KeepsTheCursorInTheMiddleOfTheWindow) {
  CharacterInstance c = MakeCharacter(100000);
  std::map<std::string, EquipPrototype> many = ManyItems(30);
  ShopPanel panel(c, many, items_);
  for (int i = 0; i < 10; ++i) {
    panel.OnEvent(ftxui::Event::ArrowDown);
  }
  std::string rendered = Render(panel);
  EXPECT_NE(rendered.find("> Item 10"), std::string::npos);
  EXPECT_NE(rendered.find("Item 03"), std::string::npos) << "seven above it";
  EXPECT_EQ(rendered.find("Item 02"), std::string::npos);
  EXPECT_NE(rendered.find("Item 17"), std::string::npos) << "seven below it";
}

// Wrapping around the ring is the one move that goes a long way at once.
TEST_F(ShopPanelTest, WrappingToTheLastItemScrollsToTheFoot) {
  CharacterInstance c = MakeCharacter(100000);
  std::map<std::string, EquipPrototype> many = ManyItems(30);
  ShopPanel panel(c, many, items_);
  panel.OnEvent(ftxui::Event::ArrowUp);  // first item to pay bar
  panel.OnEvent(ftxui::Event::ArrowUp);  // pay bar to tab bar
  panel.OnEvent(ftxui::Event::ArrowUp);  // tab bar to the last item
  std::string rendered = Render(panel);
  EXPECT_NE(rendered.find("> Item 29"), std::string::npos);
  EXPECT_EQ(rendered.find("Item 14"), std::string::npos);
}

TEST_F(ShopPanelTest, ResetScrollsBackToTheTop) {
  CharacterInstance c = MakeCharacter(100000);
  std::map<std::string, EquipPrototype> many = ManyItems(30);
  ShopPanel panel(c, many, items_);
  for (int i = 0; i < 20; ++i) {
    panel.OnEvent(ftxui::Event::ArrowDown);
  }
  panel.Reset();
  EXPECT_NE(Render(panel).find("> Item 00"), std::string::npos);
}

// One width, for the same reasons and more: the open tab, the price of its most
// expensive item, and how much meso the player has must not change it. A
// centred window that changes width shifts sideways under the reader.
TEST_F(ShopPanelTest, ThePanelIsOneWidthWhateverItHolds) {
  CharacterInstance poor = MakeCharacter(500, /*level=*/60, JOB_FIGHTER,
                                         /*stage=*/2);
  CharacterInstance rich = MakeCharacter(1000000000, /*level=*/60, JOB_FIGHTER,
                                         /*stage=*/2);
  ShopPanel panel(poor, equips_, items_);
  int width = RenderWidth(panel);
  for (int tab = 0; tab < kNumShopTabs; ++tab) {
    ShopPanel stepped(poor, equips_, items_);
    OpenShelf(stepped, static_cast<ShopTab>(tab));
    EXPECT_EQ(RenderWidth(stepped), width) << "on tab " << tab;
  }
  ShopPanel wealthy(rich, equips_, items_);
  EXPECT_EQ(RenderWidth(wealthy), width) << "a big meso counter widened it";

  // A price three digits longer than anything the catalog stocks today.
  std::map<std::string, EquipPrototype> dear = equips_;
  dear["dear"] = MakeItem("Fafnir Windwing Shooter", 100, 9999999);
  ShopPanel expensive(rich, dear, items_);
  EXPECT_EQ(RenderWidth(expensive), width) << "a dear item widened it";
  EXPECT_NE(Render(expensive).find("9,999,999"), std::string::npos)
      << "and its price is still shown in full";
  // Both prices end in the same column. Each row has exactly one coin, so the
  // bytes it takes are the same on both and the offsets can be compared.
  std::vector<std::string> rows = ScreenRows(expensive);
  int dear_row = -1;
  int cheap_row = -1;
  for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
    if (rows[i].find("9,999,999") != std::string::npos) {
      dear_row = i;
    } else if (rows[i].find("5,000") != std::string::npos) {
      cheap_row = i;
    }
  }
  ASSERT_GE(dear_row, 0);
  ASSERT_GE(cheap_row, 0);
  EXPECT_EQ(rows[dear_row].find_last_of("0123456789"),
            rows[cheap_row].find_last_of("0123456789"))
      << "the prices are not aligned on the same column";
}

// The panel is one height whatever the tab holds. It is centred, so a shelf
// that shrank the window would move the title and column header up the screen
// whenever the player moved along the bar.
TEST_F(ShopPanelTest, ThePanelIsOneHeightHoweverManyRows) {
  CharacterInstance c = MakeCharacter(100000);
  std::map<std::string, EquipPrototype> nothing;
  std::map<std::string, EquipPrototype> few = ManyItems(2);
  std::map<std::string, EquipPrototype> full = ManyItems(kVisibleRows);
  std::map<std::string, EquipPrototype> over = ManyItems(60);
  ShopPanel empty(c, nothing, items_);
  ShopPanel small(c, few, items_);
  ShopPanel exact(c, full, items_);
  ShopPanel big(c, over, items_);
  EXPECT_EQ(RenderHeight(small), RenderHeight(exact));
  EXPECT_EQ(RenderHeight(empty), RenderHeight(exact));
  EXPECT_EQ(RenderHeight(big), RenderHeight(exact));
}

TEST_F(ShopPanelTest, DrawsAScrollBarOnlyWhenThereIsMoreToSee) {
  CharacterInstance c = MakeCharacter(100000);
  std::map<std::string, EquipPrototype> fits = ManyItems(kVisibleRows);
  std::map<std::string, EquipPrototype> over = ManyItems(30);
  ShopPanel small(c, fits, items_);
  ShopPanel big(c, over, items_);
  EXPECT_EQ(Render(small).find("\u2503"), std::string::npos)
      << "nothing is off screen, so there is nothing to indicate";
  EXPECT_NE(Render(big).find("\u2503"), std::string::npos);
}

// The bar shows where in the list the window is, so it must move with it.
TEST_F(ShopPanelTest, TheScrollBarFollowsTheWindow) {
  CharacterInstance c = MakeCharacter(100000);
  std::map<std::string, EquipPrototype> many = ManyItems(60);
  ShopPanel panel(c, many, items_);
  int at_top = RowIndexWith(panel, "\u2503");
  ASSERT_GE(at_top, 0);
  panel.OnEvent(ftxui::Event::ArrowUp);  // first item to pay bar
  panel.OnEvent(ftxui::Event::ArrowUp);  // pay bar to tab bar
  panel.OnEvent(ftxui::Event::ArrowUp);  // tab bar to the last item
  EXPECT_GT(RowIndexWith(panel, "\u2503"), at_top);
}

// The menu is placed at the cursor's row in the window, not its position in the
// stock, which is why the panel keeps the scroll offset itself.
TEST_F(ShopPanelTest, TheMenuOpensBesideAScrolledRow) {
  CharacterInstance c = MakeCharacter(100000);
  std::map<std::string, EquipPrototype> many = ManyItems(30);
  ShopPanel panel(c, many, items_);
  for (int i = 0; i < 25; ++i) {
    panel.OnEvent(ftxui::Event::ArrowDown);
  }
  ASSERT_EQ(panel.selected_item()->name(), "Item 25");
  panel.OpenMenu();
  std::vector<std::string> rows = ScreenRows(panel);
  int item_row = IndexWith(rows, "> Item 25");
  int entry_row = IndexWith(rows, "Inspect");
  ASSERT_GE(item_row, 0);
  ASSERT_GE(entry_row, 0);
  EXPECT_EQ(entry_row, item_row + 1);
}

TEST_F(ShopPanelTest, ResetTakesDownAnOpenMenu) {
  shop_.OpenMenu();
  shop_.Reset();
  EXPECT_FALSE(shop_.menu_open());
}

// --- the Equips tab ---

// --- the Etc tab ---

// --- the pay row ---

// Equips alone has a third shelf, Pets, holding the pets and nothing else.
// Leaving Equips from it lands on Meso, since Weapon's row has no Pets.
TEST_F(ShopPanelTest, PetsAreAShelfOfTheirOwnUnderEquips) {
  std::map<std::string, EquipPrototype> equips = {
      {"ring", MakeItem("Gold Ring", 10, 100, EQUIP_JOB_CATEGORY_UNIVERSAL,
                        EQUIP_TYPE_UNSPECIFIED, EQUIP_SLOT_RING)},
      {"pet", MakeItem("Lil Nezuko", 0, 0, EQUIP_JOB_CATEGORY_UNIVERSAL,
                       EQUIP_TYPE_UNSPECIFIED, EQUIP_SLOT_PET)},
      {"sword", MakeItem("Long Sword", 10, 100)}};
  CharacterInstance c = MakeCharacter(100000);
  ShopPanel panel(c, equips, items_);
  EXPECT_EQ(Render(panel).find("Pets"), std::string::npos) << "on Weapon";

  OpenShelf(panel, kShopEquipsTab);
  ASSERT_EQ(Render(panel).find("Lil Nezuko"), std::string::npos)
      << "not on the Meso shelf";
  panel.OnEvent(ftxui::Event::ArrowDown);  // tab bar to pay bar
  panel.OnEvent(ftxui::Event::ArrowRight);
  panel.OnEvent(ftxui::Event::ArrowRight);
  panel.OnEvent(ftxui::Event::ArrowRight);  // the end of the row stops
  std::string rendered = Render(panel);
  EXPECT_NE(rendered.find("Lil Nezuko"), std::string::npos);
  EXPECT_EQ(rendered.find("Gold Ring"), std::string::npos);
  panel.OnEvent(ftxui::Event::ArrowDown);
  ASSERT_NE(panel.selected_item(), nullptr);
  EXPECT_EQ(panel.selected_item()->name(), "Lil Nezuko");
  EXPECT_EQ(panel.selected_token(), nullptr) << "paid in meso";

  panel.OnEvent(ftxui::Event::ArrowUp);  // the pet to the pay bar
  panel.OnEvent(ftxui::Event::ArrowUp);  // to the tab bar
  panel.OnEvent(ftxui::Event::ArrowLeft);
  EXPECT_NE(Render(panel).find("Long Sword"), std::string::npos);
}

// An item either of two tokens buys has a row for each, priced in that token,
// and the selection says which one the player is on.
TEST_F(ShopPanelTest, AnItemTwoTokensBuyHasARowForEach) {
  std::map<std::string, EquipPrototype> equips = {
      {"umbra", MakeTokenItem("Umbra Sword", 120, "weapon_token", /*count=*/1,
                              EQUIP_JOB_CATEGORY_WARRIOR)}};
  TokenPrice* price = equips["umbra"].add_token_prices();
  price->set_token_item("shoulder_token");
  price->set_count(4);
  CharacterInstance c = MakeCharacter(100000, 120, JOB_FIGHTER, /*stage=*/2);
  ShopPanel panel(c, equips, items_);
  OpenTokenShelf(panel, kShopWeaponTab);

  std::vector<std::string> rows = ScreenRows(panel);
  int first = IndexWith(rows, "● 1");
  EXPECT_GE(first, 0);
  EXPECT_EQ(IndexWith(rows, "▲ 4"), first + 1);
  panel.OnEvent(ftxui::Event::ArrowDown);  // pay bar to the first row
  ASSERT_NE(panel.selected_price(), nullptr);
  EXPECT_EQ(panel.selected_price()->token_item(), "weapon_token");
  EXPECT_EQ(panel.selected_token()->name(), "Weapon Token");
  panel.OnEvent(ftxui::Event::ArrowDown);
  ASSERT_NE(panel.selected_price(), nullptr);
  EXPECT_EQ(panel.selected_price()->count(), 4);
  EXPECT_EQ(panel.selected_token()->name(), "Shoulder Token");
  EXPECT_EQ(panel.selected_item()->name(), "Umbra Sword");
}

// The panel appears with a token shelf, and its columns are kept under every
// other tab: the shop is centred, and a panel that came and went would shift
// the whole window sideways on every step along the pay bar.
TEST_F(ShopPanelTest, ThePanelStandsOnlyOverATokenShelf) {
  CharacterInstance c = MakeCharacter(100000, 140, JOB_FIGHTER, /*stage=*/2);
  ShopPanel panel(c, equips_, items_);
  int width = RenderWidth(panel);
  int height = RenderHeight(panel);
  EXPECT_EQ(Render(panel).find("Tokens"), std::string::npos)
      << "the weapon shelf opens on meso";

  OpenTokenShelf(panel, kShopEquipsTab);
  EXPECT_NE(Render(panel).find("Tokens"), std::string::npos);
  EXPECT_EQ(RenderWidth(panel), width);
  EXPECT_EQ(RenderHeight(panel), height) << "the two windows close on a line";
}

// A shelf that uses one token still shows it on its Cost column.
TEST_F(ShopPanelTest, AShelfOfOneCurrencyMarksItsCostColumn) {
  CharacterInstance c = MakeCharacter(100000, 140, JOB_FIGHTER, /*stage=*/2);
  ShopPanel panel(c, equips_, items_);
  OpenTokenShelf(panel, kShopWeaponTab);
  EXPECT_NE(Render(panel).find("● Cost"), std::string::npos);
}

// The Cost column is right-aligned in screen columns, so the header, a meso
// price and a token price all end in the same place, even though a coin is two
// columns and four bytes and a token's mark is one column and three bytes.
TEST_F(ShopPanelTest, EveryCostCellEndsInTheSameColumn) {
  CharacterInstance c = MakeCharacter(100000, 120, JOB_FIGHTER, /*stage=*/2);
  ShopPanel meso(c, equips_, items_);
  int header = RightEdgeOf(meso, "Cost");
  EXPECT_GT(header, 0);
  EXPECT_EQ(RightEdgeOf(meso, "Long Sword"), header);

  ShopPanel tokens(c, equips_, items_);
  OpenTokenShelf(tokens, kShopWeaponTab);
  EXPECT_EQ(RightEdgeOf(tokens, "Cost"), header);
  ASSERT_NE(tokens.selected_item(), nullptr);
  EXPECT_EQ(RightEdgeOf(tokens, tokens.selected_item()->name()), header);
}

// The shop is centred, so a row that came and went with the tab would move the
// whole window up the screen.
TEST_F(ShopPanelTest, TheWindowIsOneHeightUnderEveryTab) {
  ftxui::Element weapon = shop_.Render();
  weapon->ComputeRequirement();
  int rows = weapon->requirement().min_y;
  for (int tab = 0; tab < kNumShopTabs; ++tab) {
    ShopPanel other(shopper_, equips_, items_);
    OpenShelf(other, static_cast<ShopTab>(tab));
    ftxui::Element element = other.Render();
    element->ComputeRequirement();
    EXPECT_EQ(element->requirement().min_y, rows) << "tab " << tab;
  }
}

// --- the buy-back shelf ---

// The shelf has both kinds of item at once, so the columns must show an equip
// and a stack without either looking like the other.
TEST_F(ShopPanelTest, TheBuyBackShelfShowsBothKindsOfRow) {
  CharacterInstance c = MakeCharacter(100000);
  EquipPrototype sword = MakeItem("Gladius", 30, 20000);
  sword.set_sell_price(2000);
  ItemPrototype shell = MakeStackable("Green Snail Shell", 0, 200);
  shell.set_sell_price(7);
  c.PickUp(std::make_unique<EquipInstance>(sword));
  c.SellEquip(0);
  c.AddItem(shell, 40);
  c.SellStackable(0, 40);

  ShopPanel panel(c, equips_, items_);
  OpenShelf(panel, kShopBuyBackTab);
  std::string rendered = Render(panel);
  EXPECT_NE(rendered.find("Qty"), std::string::npos);
  // The stack shows its count; the equip, being one item, shows none. Each is
  // priced at what one of it sold for.
  EXPECT_NE(rendered.find("Green Snail Shell"), std::string::npos);
  EXPECT_NE(rendered.find("40"), std::string::npos);
  EXPECT_NE(rendered.find("Gladius"), std::string::npos);
  EXPECT_EQ(rendered.find("One-Handed Sword"), std::string::npos)
      << "the shelf has no type column";
  EXPECT_NE(rendered.find("2,000"), std::string::npos);
  // Newest on top: the stack was sold second.
  EXPECT_LT(RowIndexWith(panel, "Green Snail Shell"),
            RowIndexWith(panel, "Gladius"));
}

// Exactly one of the three "what is selected" functions returns something, or a
// caller asking all three would act on the wrong one.
TEST_F(ShopPanelTest, OnlyTheShelfAnswersOnTheShelf) {
  CharacterInstance c = MakeCharacter(100000);
  EquipPrototype sword = MakeItem("Gladius", 30, 20000);
  sword.set_sell_price(2000);
  c.PickUp(std::make_unique<EquipInstance>(sword));
  c.SellEquip(0);

  ShopPanel panel(c, equips_, items_);
  OpenShelf(panel, kShopBuyBackTab);
  EXPECT_NE(panel.selected_buy_back(), nullptr);
  EXPECT_EQ(panel.selected_item(), nullptr);
  EXPECT_EQ(panel.selected_stackable(), nullptr);

  // Stepped back rather than opened again, because OpenShelf steps right from
  // wherever the cursor is, and it is on the last tab.
  for (int i = 0; i < kShopBuyBackTab; ++i) {
    panel.OnEvent(ftxui::Event::ArrowLeft);
  }
  EXPECT_NE(panel.selected_item(), nullptr);
  EXPECT_EQ(panel.selected_buy_back(), nullptr);
}

// The menu leads to Inspect and Buy, and the shelf offers both.
TEST_F(ShopPanelTest, TheMenuOpensOnAShelfRow) {
  CharacterInstance c = MakeCharacter(100000);
  EquipPrototype sword = MakeItem("Gladius", 30, 20000);
  sword.set_sell_price(2000);
  c.PickUp(std::make_unique<EquipInstance>(sword));
  c.SellEquip(0);

  ShopPanel panel(c, equips_, items_);
  OpenShelf(panel, kShopBuyBackTab);
  panel.OnEvent(ftxui::Event::ArrowDown);  // the bar to the one row
  panel.OpenMenu();
  EXPECT_TRUE(panel.menu_open());
}

// The shelf has names half again as long as its name column (the magician books
// reach 32 characters). A name is cut to the column and scrolls while its row
// is selected, instead of widening the window or being lost.
TEST_F(ShopPanelTest, ALongNameIsCutToItsColumnAndNotPastIt) {
  const std::string kLongest = "Metallic Blue Book (Antistrophe)";
  std::map<std::string, EquipPrototype> shelf = equips_;
  shelf["metallic"] = MakeItem(kLongest, 10, 5000);

  CharacterInstance c = MakeCharacter(100000);
  ShopPanel panel(c, shelf, items_);
  ShopPanel plain(c, equips_, items_);
  std::string rendered = Render(panel);

  EXPECT_EQ(rendered.find(kLongest), std::string::npos)
      << "the whole name fits, so this test proves nothing";
  EXPECT_NE(rendered.find(kLongest.substr(0, 26)), std::string::npos);
  EXPECT_EQ(RenderWidth(panel), RenderWidth(plain))
      << "a long name widened the shop";
}

// Every shelf: the token shelves have a balance panel beside the window, and
// the widest row on the shelf sets the width of the whole screen.
TEST_F(ShopPanelTest, NoShelfWeldsARowToTheRightBorder) {
  CharacterInstance c = MakeCharacter(34567, /*level=*/200);
  ShopPanel panel(c, equips_, items_);
  for (int tab = 0; tab < kNumShopTabs; ++tab) {
    panel.Reset();
    panel.OnEvent(ftxui::Event::ArrowUp);
    panel.OnEvent(ftxui::Event::ArrowUp);
    for (int step = 0; step < tab; ++step) {
      panel.OnEvent(ftxui::Event::ArrowRight);
    }
    EXPECT_TRUE(RowsTouchingTheRightBorder(panel.Render()).empty()) << tab;
  }
}
}  // namespace
}  // namespace ms
