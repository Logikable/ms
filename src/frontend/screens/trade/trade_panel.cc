#include "src/frontend/screens/trade/trade_panel.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <numeric>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "ftxui/dom/elements.hpp"
#include "src/character/character.h"
#include "src/character/progression.h"
#include "src/frontend/widgets/chrome.h"
#include "src/frontend/widgets/lists/inventory_list.h"
#include "src/frontend/widgets/lists/item_columns.h"
#include "src/frontend/widgets/text/colors.h"
#include "src/frontend/widgets/text/format.h"
#include "src/frontend/widgets/text/keys.h"
#include "src/frontend/widgets/text/text_columns.h"
#include "src/item/inventory.h"
#include "src/item/item.h"
#include "src/item/tradeable.h"

namespace ms {
namespace {

// Each offer window's width, borders included, and the bag's below the pair.
constexpr int kOfferWidth = 54;
constexpr int kBagWidth = 2 * (kOfferWidth + 2) - 2;

// The rows an offer keeps for its items, and the rows the bag shows at once.
// Both are fixed, since a window that grew with its contents would move the
// other one's border.
constexpr int kOfferRows = 6;
constexpr int kBagRows = 10;

// The currency cells. Wide enough for the largest either can hold (a hundred
// billion meso and a million traces), so a growing number never moves the one
// beside it.
constexpr int kMesoCell = 20;
constexpr int kTraceCell = 14;
constexpr int kVPointCell = 13;

// The stops on your top row.
enum TopStop : int {
  kMesoStop = 0,
  kTraceStop = 1,
  kVPointStop = 2,
};

// An offer row's two columns, and the cursor column before them.
constexpr int kOfferNameCell = 37;
constexpr int kOfferCountCell = 12;

// Where a menu opens inside its window: past the name at the start of a row, so
// it covers the item's value rather than which item it is.
constexpr int kMenuColumn = 40;

// The acceptance mark, which keeps its column either way so nothing beside it
// moves when a player accepts.
ftxui::Element AcceptMark(bool accepted) {
  if (!accepted) {
    return ftxui::text(" ");
  }
  return ftxui::text("✓") | ftxui::color(kGreen) | ftxui::bold;
}

// Your own currencies, with the cursor's on the selection band: meso first,
// where the eye already is, then traces and V Points to its right.
ftxui::Element MyCurrencyCells(int64_t meso, int64_t traces,
                               std::optional<int64_t> v_points, int cursor) {
  std::vector<ftxui::Element> cells = {
      HighlightRow(ftxui::text(PadRight(FormatMeso(meso), kMesoCell)) |
                       ftxui::color(kTheme),
                   cursor == kMesoStop),
      ftxui::text("  "),
      HighlightRow(
          ftxui::text(PadRight(FormatSpellTraces(traces), kTraceCell)) |
              ftxui::color(kTheme),
          cursor == kTraceStop),
  };
  if (v_points.has_value()) {
    cells.push_back(ftxui::text("  "));
    cells.push_back(HighlightRow(
        ftxui::text(PadRight(FormatVPoints(*v_points), kVPointCell)) |
            ftxui::color(kTheme),
        cursor == kVPointStop));
  }
  return ftxui::hbox(std::move(cells));
}

// The other player's, mirrored: meso against their window's right border, so
// the two offers read outward from the middle.
ftxui::Element TheirCurrencyCells(int64_t meso, int64_t traces,
                                  std::optional<int64_t> v_points) {
  std::vector<ftxui::Element> cells;
  if (v_points.has_value()) {
    cells.push_back(
        ftxui::text(PadLeft(FormatVPoints(*v_points), kVPointCell)) |
        ftxui::color(kTheme));
    cells.push_back(ftxui::text("  "));
  }
  cells.push_back(ftxui::text(PadLeft(FormatSpellTraces(traces), kTraceCell)) |
                  ftxui::color(kTheme));
  cells.push_back(ftxui::text("  "));
  cells.push_back(ftxui::text(PadLeft(FormatMeso(meso), kMesoCell)) |
                  ftxui::color(kTheme));
  return ftxui::hbox(std::move(cells));
}

}  // namespace

std::string TradeCurrencyName(TradeCurrency currency) {
  switch (currency) {
    case TradeCurrency::kMeso:
      return "Meso";
    case TradeCurrency::kSpellTraces:
      return "Spell Traces";
    case TradeCurrency::kVPoints:
      return "V Points";
  }
  return "";
}

std::string FormatTradeCurrency(TradeCurrency currency, int64_t amount) {
  switch (currency) {
    case TradeCurrency::kMeso:
      return FormatMeso(amount);
    case TradeCurrency::kSpellTraces:
      return FormatSpellTraces(amount);
    case TradeCurrency::kVPoints:
      return FormatVPoints(amount);
  }
  return "";
}

TradeOffer OwnTradeOffer::ToWire(const CharacterInstance& character) const {
  TradeOffer offer;
  offer.set_meso(meso);
  offer.set_spell_traces(spell_traces);
  offer.set_v_points(v_points);
  for (int index : equips) {
    if (index < 0 || index >= character.inventory().size()) {
      continue;
    }
    // SavedState rather than equip_state: whether an item is a trace is
    // recorded in its C++ type, and the other end receives only the fields.
    *offer.add_equips() = character.inventory()[index].SavedState();
  }
  for (const TradeStack& stack : stacks) {
    *offer.add_stacks() = stack;
  }
  return offer;
}

TradePanel::TradePanel(const CharacterInstance& character,
                       const AccountInstance& account)
    : character_(character),
      account_(account),
      menu_({"Inspect", "Offer", "Remove", "Close"}) {
}

void TradePanel::SetTrade(const TradeState& trade) {
  trade_ = trade;
}

void TradePanel::Reset() {
  own_ = OwnTradeOffer();
  zone_ = TradeZone::kMine;
  top_ = 0;
  own_list_ = false;
  on_accept_ = false;
  own_row_ = 0;
  their_row_ = 0;
  bag_row_ = 0;
  etc_tab_ = false;
  menu_open_ = false;
}

void TradePanel::OpenMenu() {
  TradeCursor::Kind kind = cursor().kind;
  menu_.Reset();
  switch (kind) {
    case TradeCursor::Kind::kBag:
      menu_.Hide(kTradeMenuRemove);
      break;
    case TradeCursor::Kind::kOffered:
      menu_.Hide(kTradeMenuOffer);
      break;
    case TradeCursor::Kind::kTheirs:
      menu_.Hide(kTradeMenuOffer);
      menu_.Hide(kTradeMenuRemove);
      break;
    default:
      return;
  }
  menu_open_ = true;
}

MenuKey TradePanel::OnMenuEvent(const ftxui::Event& event) {
  const MenuKey key = menu_.OnEvent(event);
  if (key != MenuKey::kNone) {
    CloseMenu();
  }
  return key;
}

ftxui::Box& TradePanel::CursorBox(TradeZone zone) const {
  // Only the window with the cursor reports its row. Every list marks its
  // selected row so the frame scrolls to it, and otherwise the last list drawn
  // would decide where a menu opens.
  return zone == zone_ ? cursor_box_ : scratch_box_;
}

int TradePanel::MenuRow() const {
  // Read from the render rather than computed from the cursor, since every list
  // here scrolls, and a position in the data stops matching the screen row as
  // soon as one does. One row back from it, so the highlighted menu entry sits
  // beside what the menu is about rather than below it.
  return cursor_box_.y_min - panel_box_.y_min - 1;
}

int TradePanel::MenuColumn() const {
  if (zone_ == TradeZone::kTheirs) {
    return kOfferWidth + 2 + kMenuColumn;
  }
  return kMenuColumn;
}

int TradePanel::ClampedRow(int row, int rows) const {
  if (rows <= 0) {
    return 0;
  }
  return std::max(0, std::min(row, rows - 1));
}

bool TradePanel::in_list() const {
  return zone_ != TradeZone::kMine || own_list_;
}

std::vector<int> TradePanel::BagRows() const {
  std::vector<int> rows;
  if (!etc_tab_) {
    const InventoryInstance& bag = character_.inventory();
    for (int i = 0; i < bag.size(); ++i) {
      if (!CanTrade(bag[i].prototype())) {
        continue;
      }
      if (std::find(own_.equips.begin(), own_.equips.end(), i) ==
          own_.equips.end()) {
        rows.push_back(i);
      }
    }
    return rows;
  }
  // The spell trace is left out even though it can be traded: it has its own
  // line at the top of the offer, and two ways into one balance would not add
  // up.
  const std::vector<StackableItem>& stacks = character_.stackables();
  for (int i = 0; i < static_cast<int>(stacks.size()); ++i) {
    if (CanTrade(stacks[i].prototype()) && stack_left(i) > 0) {
      rows.push_back(i);
    }
  }
  return rows;
}

int TradePanel::stack_left(int index) const {
  const std::vector<StackableItem>& stacks = character_.stackables();
  if (index < 0 || index >= static_cast<int>(stacks.size())) {
    return 0;
  }
  int left = stacks[index].count();
  for (const TradeStack& put_up : own_.stacks) {
    if (put_up.name() == stacks[index].name()) {
      left -= put_up.count();
    }
  }
  return std::max(0, left);
}

int TradePanel::stack_offered(int index) const {
  const std::vector<StackableItem>& stacks = character_.stackables();
  if (index < 0 || index >= static_cast<int>(stacks.size())) {
    return 0;
  }
  int up = 0;
  for (const TradeStack& put_up : own_.stacks) {
    if (put_up.name() == stacks[index].name()) {
      up += put_up.count();
    }
  }
  return up;
}

void TradePanel::NextZone(int delta) {
  constexpr int kZones = 3;
  int zone = (static_cast<int>(zone_) + delta % kZones + kZones) % kZones;
  zone_ = static_cast<TradeZone>(zone);
  // Your own window is the only one entered above its list; the other two are
  // just a list.
  own_list_ = false;
  on_accept_ = false;
}

void TradePanel::MoveCursor(int delta) {
  if (zone_ == TradeZone::kMine && !own_list_) {
    if (on_accept_) {
      return;
    }
    const int stops = can_offer_v_points() ? kVPointStop + 1 : kVPointStop;
    top_ = StepCursor(std::min(top_, stops - 1), delta, stops);
    return;
  }
  if (zone_ == TradeZone::kBag) {
    etc_tab_ = !etc_tab_;
    bag_row_ = 0;
  }
}

void TradePanel::MoveRow(int delta) {
  if (zone_ == TradeZone::kTheirs) {
    // From the row drawn, which their withdrawing an item can leave short.
    const int rows =
        trade_.theirs().equips_size() + trade_.theirs().stacks_size();
    their_row_ = ClampedRow(ClampedRow(their_row_, rows) + delta, rows);
    return;
  }
  if (zone_ == TradeZone::kBag) {
    // From the row drawn: putting up the last row leaves bag_row_ past the end.
    const int rows = static_cast<int>(BagRows().size());
    bag_row_ = ClampedRow(ClampedRow(bag_row_, rows) + delta, rows);
    return;
  }
  // Your window is one ring, top to bottom: the currencies, what you have put
  // up, then Accept.
  const int items = own_.items();
  if (on_accept_) {
    on_accept_ = false;
    if (delta < 0 && items > 0) {
      own_list_ = true;
      own_row_ = items - 1;
    }
    return;
  }
  if (!own_list_) {
    if (delta > 0 && items > 0) {
      own_list_ = true;
      own_row_ = 0;
    } else {
      on_accept_ = true;
    }
    return;
  }
  own_row_ = ClampedRow(own_row_, items);
  if (delta < 0 && own_row_ == 0) {
    own_list_ = false;
    return;
  }
  if (delta > 0 && own_row_ == items - 1) {
    own_list_ = false;
    on_accept_ = true;
    return;
  }
  own_row_ = ClampedRow(own_row_ + delta, items);
}

TradeCursor TradePanel::cursor() const {
  TradeCursor cursor;
  switch (zone_) {
    case TradeZone::kMine:
      if (!own_list_) {
        if (on_accept_) {
          cursor.kind = TradeCursor::Kind::kAccept;
          return cursor;
        }
        cursor.kind = TradeCursor::Kind::kCurrency;
        cursor.currency = top_ == kMesoStop    ? TradeCurrency::kMeso
                          : top_ == kTraceStop ? TradeCurrency::kSpellTraces
                                               : TradeCurrency::kVPoints;
        return cursor;
      }
      if (own_.items() == 0) {
        return cursor;
      }
      cursor.kind = TradeCursor::Kind::kOffered;
      cursor.index = ClampedRow(own_row_, own_.items());
      return cursor;
    case TradeZone::kTheirs: {
      int rows = trade_.theirs().equips_size() + trade_.theirs().stacks_size();
      if (rows == 0) {
        return cursor;
      }
      cursor.kind = TradeCursor::Kind::kTheirs;
      cursor.index = ClampedRow(their_row_, rows);
      return cursor;
    }
    case TradeZone::kBag: {
      std::vector<int> rows = BagRows();
      if (rows.empty()) {
        return cursor;
      }
      cursor.kind = TradeCursor::Kind::kBag;
      cursor.index = rows[ClampedRow(bag_row_, static_cast<int>(rows.size()))];
      return cursor;
    }
  }
  return cursor;
}

int64_t TradePanel::held(TradeCurrency currency) const {
  switch (currency) {
    case TradeCurrency::kMeso:
      return character_.meso();
    case TradeCurrency::kSpellTraces:
      return character_.CountItem(kSpellTraceName);
    case TradeCurrency::kVPoints:
      return character_.v_points();
  }
  return 0;
}

int64_t TradePanel::offered(TradeCurrency currency) const {
  switch (currency) {
    case TradeCurrency::kMeso:
      return own_.meso;
    case TradeCurrency::kSpellTraces:
      return own_.spell_traces;
    case TradeCurrency::kVPoints:
      return own_.v_points;
  }
  return 0;
}

void TradePanel::PutUpCurrency(TradeCurrency currency, int64_t amount) {
  switch (currency) {
    case TradeCurrency::kMeso:
      own_.meso = amount;
      return;
    case TradeCurrency::kSpellTraces:
      own_.spell_traces = amount;
      return;
    case TradeCurrency::kVPoints:
      own_.v_points = amount;
      return;
  }
}

bool TradePanel::can_offer_v_points() const {
  return Unlocked(Feature::kVPoints, character_, account_);
}

bool TradePanel::shows_v_points() const {
  return can_offer_v_points() || trade_.theirs().v_points() > 0;
}

void TradePanel::PutUpEquip(int index) {
  const InventoryInstance& bag = character_.inventory();
  if (index < 0 || index >= bag.size() || !CanTrade(bag[index].prototype())) {
    return;
  }
  if (std::find(own_.equips.begin(), own_.equips.end(), index) !=
      own_.equips.end()) {
    return;
  }
  own_.equips.push_back(index);
}

void TradePanel::PutUpStack(int index, int count) {
  const std::vector<StackableItem>& stacks = character_.stackables();
  if (index < 0 || index >= static_cast<int>(stacks.size())) {
    return;
  }
  const std::string& name = stacks[index].name();
  for (std::vector<TradeStack>::iterator it = own_.stacks.begin();
       it != own_.stacks.end(); ++it) {
    if (it->name() != name) {
      continue;
    }
    // A stack already offered is changed rather than added to, and removed
    // entirely at zero.
    if (count <= 0) {
      own_.stacks.erase(it);
    } else {
      it->set_count(count);
    }
    return;
  }
  if (count <= 0) {
    return;
  }
  TradeStack stack;
  stack.set_name(name);
  stack.set_count(count);
  own_.stacks.push_back(std::move(stack));
}

void TradePanel::TakeBack(int row) {
  int equips = static_cast<int>(own_.equips.size());
  if (row < 0 || row >= own_.items()) {
    return;
  }
  if (row < equips) {
    own_.equips.erase(own_.equips.begin() + row);
  } else {
    own_.stacks.erase(own_.stacks.begin() + (row - equips));
  }
  own_row_ = ClampedRow(own_row_, own_.items());
  own_list_ = own_.items() > 0 && own_list_;
}

std::vector<TradePanel::OfferRow> TradePanel::MyRows() const {
  std::vector<OfferRow> rows;
  for (int index : own_.equips) {
    if (index < 0 || index >= character_.inventory().size()) {
      continue;
    }
    rows.push_back({character_.inventory()[index].name(), ""});
  }
  for (const TradeStack& stack : own_.stacks) {
    rows.push_back({stack.name(), FormatWithCommas(stack.count())});
  }
  return rows;
}

std::vector<TradePanel::OfferRow> TradePanel::TheirRows() const {
  std::vector<OfferRow> rows;
  for (const Equip& equip : trade_.theirs().equips()) {
    rows.push_back({equip.equip_name(), ""});
  }
  for (const TradeStack& stack : trade_.theirs().stacks()) {
    rows.push_back({stack.name(), FormatWithCommas(stack.count())});
  }
  return rows;
}

ftxui::Element TradePanel::RenderOfferTable(const std::vector<OfferRow>& rows,
                                            int cursor, bool focused,
                                            ftxui::Box& cursor_box) const {
  const int height = kOfferRows + 2;  // the header and its rule
  if (rows.empty()) {
    // No header over an empty list, as on an empty bag tab. Column names tell
    // rows apart, and there are no rows.
    return ftxui::vbox({EmptyState("nothing", /*gutter=*/2), ftxui::filler()}) |
           ftxui::size(ftxui::HEIGHT, ftxui::EQUAL, height);
  }
  std::vector<ftxui::Element> list;
  for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
    // The caret and the band show only while this window has the cursor, since
    // drawing them in every window would show the selection in three places.
    // The band is needed because the quantity is a name's width away, and a
    // mark on the name alone wouldn't cover it.
    ftxui::Element row = HighlightRow(
        ftxui::hbox({
            ftxui::text(focused && i == cursor ? "> " : "  "),
            ftxui::text(PadRight(rows[i].name, kOfferNameCell)),
            ftxui::text(PadLeft(rows[i].quantity, kOfferCountCell)),
            ftxui::filler(),
        }),
        focused && i == cursor);
    if (i == cursor) {
      // The frame scrolls to this row. It is marked whether or not this window
      // has focus so the view doesn't jump when focus returns, and reflected so
      // a menu knows which row to open beside.
      row = std::move(row) | ftxui::focus | ftxui::reflect(cursor_box);
    }
    list.push_back(std::move(row));
  }
  return ftxui::vbox({
             ftxui::hbox({
                 ftxui::text("  "),
                 ftxui::text(PadRight("Name", kOfferNameCell)),
                 ftxui::text(PadLeft("Quantity", kOfferCountCell)),
                 ftxui::filler(),
             }),
             ThemedSeparator(),
             // Only the rows scroll. The header and its rule stay in place.
             ftxui::vbox(std::move(list)) | ftxui::vscroll_indicator |
                 ftxui::yframe | ftxui::flex,
         }) |
         ftxui::size(ftxui::HEIGHT, ftxui::EQUAL, height);
}

ftxui::Element TradePanel::RenderMyTopRow() const {
  std::optional<int64_t> v_points;
  if (can_offer_v_points()) {
    v_points = own_.v_points;
  }
  return ftxui::hbox({
      ftxui::text(" "),
      MyCurrencyCells(own_.meso, own_.spell_traces, v_points,
                      own_list_ || on_accept_ ? -1 : top_),
      ftxui::filler(),
      AcceptMark(trade_.mine_accepted()),
      ftxui::text(" "),
  });
}

ftxui::Element TradePanel::RenderTheirTopRow() const {
  std::optional<int64_t> v_points;
  if (shows_v_points()) {
    v_points = trade_.theirs().v_points();
  }
  return ftxui::hbox({
      ftxui::text(" "),
      AcceptMark(trade_.theirs_accepted()),
      ftxui::filler(),
      TheirCurrencyCells(trade_.theirs().meso(), trade_.theirs().spell_traces(),
                         v_points),
      ftxui::text(" "),
  });
}

ftxui::Element TradePanel::RenderMine() const {
  ftxui::Element body =
      ftxui::vbox({
          RenderMyTopRow(),
          ThemedSeparator(),
          RenderOfferTable(
              MyRows(),
              own_.items() == 0 ? -1 : ClampedRow(own_row_, own_.items()),
              zone_ == TradeZone::kMine && own_list_,
              CursorBox(TradeZone::kMine)),
          ThemedSeparator(),
          ftxui::hbox(
              {ftxui::filler(),
               ActionButton("Accept", zone_ == TradeZone::kMine && on_accept_),
               ftxui::filler()}),
      }) |
      ftxui::size(ftxui::WIDTH, ftxui::EQUAL, kOfferWidth);
  return ThemedWindow(" " + character_.username() + " ", std::move(body),
                      zone_ == TradeZone::kMine);
}

ftxui::Element TradePanel::RenderTheirs() const {
  // Their name appears only once they have joined. Until then the window is an
  // empty seat rather than someone sitting in it.
  std::string title;
  if (trade_.partner_joined()) {
    title = " " + trade_.partner_name() + " ";
  }
  ftxui::Element body =
      ftxui::vbox({
          RenderTheirTopRow(),
          ThemedSeparator(),
          RenderOfferTable(
              TheirRows(),
              ClampedRow(their_row_, static_cast<int>(TheirRows().size())),
              zone_ == TradeZone::kTheirs, CursorBox(TradeZone::kTheirs)),
          // Matches your Accept row, so the two windows stay the same height.
          ThemedSeparator(),
          ftxui::text(""),
      }) |
      ftxui::size(ftxui::WIDTH, ftxui::EQUAL, kOfferWidth);
  return ThemedWindow(title, std::move(body), zone_ == TradeZone::kTheirs,
                      /*blink=*/false, std::chrono::steady_clock::now(),
                      TitleAlign::kRight);
}

ftxui::Element TradePanel::RenderBag() const {
  std::vector<int> bag = BagRows();
  const bool focused = zone_ == TradeZone::kBag;
  int cursor = ClampedRow(bag_row_, static_cast<int>(bag.size()));
  // The tab is part of the key, so the same row on the other tab counts as a
  // different name and starts from the beginning.
  name_clock_.Follow((etc_tab_ ? kTabStride : 0) + cursor, focused);

  ftxui::Element list;
  if (etc_tab_) {
    // What is left of each stack rather than its full count, since an offered
    // stack is partly on the table and partly still yours.
    std::vector<StackableItem> left;
    left.reserve(bag.size());
    for (int index : bag) {
      left.emplace_back(character_.stackables()[index].prototype(),
                        stack_left(index));
    }
    std::vector<int> rows(left.size());
    std::iota(rows.begin(), rows.end(), 0);
    list =
        RenderStackList(left, rows, cursor, focused, CursorBox(TradeZone::kBag),
                        /*highlighted=*/false, name_clock_.Elapsed());
  } else {
    ItemListOptions options =
        EquipListOptions(character_, account_, character_.inventory());
    list = RenderEquipList(character_, character_.inventory(), bag, cursor,
                           focused, FitItemColumns(kBagWidth, options),
                           CursorBox(TradeZone::kBag), /*highlighted=*/false,
                           name_clock_.Elapsed());
  }
  std::vector<TabSpec> tabs = {{"Equip"}, {"Etc"}};
  ftxui::Element body =
      ftxui::vbox({
          // The bar never has the cursor here: Left and Right switch tabs from
          // the list, so nothing has to move out of it first.
          RenderBagTabBar(
              tabs, etc_tab_ ? 1 : 0,
              RenderBalances(
                  held(TradeCurrency::kMeso) - own_.meso,
                  held(TradeCurrency::kSpellTraces) - own_.spell_traces,
                  character_, account_, kBalancesReadOnly,
                  can_offer_v_points()
                      ? std::optional<int64_t>(held(TradeCurrency::kVPoints) -
                                               own_.v_points)
                      : std::nullopt),
              /*row_selected=*/false, /*highlighted=*/false, ftxui::text(""),
              kBagWidth, bar_box_),
          // The header, its rule and the rows, which make up the list.
          std::move(list) |
              ftxui::size(ftxui::HEIGHT, ftxui::EQUAL, kBagRows + 2),
      }) |
      ftxui::size(ftxui::WIDTH, ftxui::EQUAL, kBagWidth);
  return ThemedWindow(" Inventory ", std::move(body), focused);
}

ftxui::Element TradePanel::Render() const {
  // Reflected so a menu can be placed beside a row inside it. The lists report
  // where they landed on the screen, and a floating menu is placed from the
  // panel's own corner.
  ftxui::Element screen = ftxui::vbox({
                              ftxui::hbox({RenderMine(), RenderTheirs()}),
                              RenderBag(),
                          }) |
                          ftxui::reflect(panel_box_);
  if (!menu_open_) {
    return screen;
  }
  return ftxui::dbox({
      std::move(screen),
      Floating(menu_.Render(MenuRow(), MenuColumn())),
  });
}

}  // namespace ms
