#include "src/frontend/widgets/chrome.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "ftxui/dom/elements.hpp"
#include "ftxui/dom/node.hpp"
#include "ftxui/screen/screen.hpp"
#include "ftxui/screen/string.hpp"
#include "src/frontend/widgets/buff_dots.h"
#include "src/frontend/widgets/text/colors.h"
#include "src/frontend/widgets/text/format.h"
#include "src/frontend/widgets/text/text_columns.h"
#include "src/item/item.h"
#include "src/protos/equip.pb.h"
#include "src/protos/item.pb.h"

namespace ms {
namespace {

// The horizontal line ftxui draws a border with, for padding a title to one end
// of it.
constexpr char kBorderRun[] = "\u2500";

constexpr int kSlotWidth = 10;
constexpr int kInfoWidth = 20;
constexpr int kScrollWidth = 6;

// Fills a row with background colour rather than block glyphs, so the label can
// sit on top without both needing the same characters. The label uses one
// colour over the filled part and another past it. One row per label line, all
// filled the same, so a two-line bar is one bar.
class ProgressBarNode : public ftxui::Node {
 public:
  ProgressBarNode(float frac, ftxui::Color fill,
                  std::vector<std::string> labels, ftxui::Color label_on_fill,
                  ftxui::Color label_off_fill, int buff_count,
                  ftxui::Color empty = kBarEmpty,
                  std::vector<double> dividers = {}, float shield = 0.0f)
      : frac_(std::clamp(frac, 0.0f, 1.0f)),
        shield_(std::max(0.0f, shield)),
        fill_(fill),
        empty_(empty),
        labels_(std::move(labels)),
        label_on_fill_(label_on_fill),
        label_off_fill_(label_off_fill),
        buff_count_(buff_count),
        dividers_(std::move(dividers)) {
    if (labels_.empty()) {
      labels_.push_back("");
    }
  }

  // Fills every row of its box, the labels in the middle ones.
  void Stretch() {
    stretch_ = true;
  }

  void ComputeRequirement() override {
    requirement_.min_x = 1;
    requirement_.min_y = static_cast<int>(labels_.size());
    if (stretch_) {
      requirement_.flex_grow_y = 1;
      requirement_.flex_shrink_y = 1;
    }
  }

  void Render(ftxui::Screen& screen) override {
    const int width = box_.x_max - box_.x_min + 1;
    const int fill_end = box_.x_min + static_cast<int>(frac_ * width);
    // At least a cell, so a 1% shield on a narrow bar still shows, and over
    // the fill's end where there's no room past it, as on a full bar.
    const int shield_width =
        shield_ > 0.0f ? std::min(width, std::max(1, static_cast<int>(std::ceil(
                                                         shield_ * width))))
                       : 0;
    const int shield_start =
        std::max(box_.x_min, std::min(fill_end, box_.x_max + 1 - shield_width));
    const int shield_end = shield_start + shield_width;
    const std::vector<std::vector<std::string>> dots =
        BuffDots(width, labels_, buff_count_);
    const int count = static_cast<int>(labels_.size());
    const int rows = stretch_ ? box_.y_max - box_.y_min + 1 : count;
    const int first = stretch_ ? std::max(0, (rows - count) / 2) : 0;
    const std::vector<std::string> blank(width, "");
    for (int row = 0; row < rows; ++row) {
      const int y = box_.y_min + row;
      if (y > box_.y_max) {
        return;
      }
      const int line = row - first;
      const bool labelled = line >= 0 && line < count;
      RenderRow(screen, y, width, fill_end, shield_start, shield_end,
                labelled ? labels_[line] : std::string(),
                labelled ? dots[line] : blank);
    }
  }

 private:
  void RenderRow(ftxui::Screen& screen, int y, int width, int fill_end,
                 int shield_start, int shield_end, const std::string& label,
                 const std::vector<std::string>& dots) {
    for (int x = box_.x_min; x <= box_.x_max; ++x) {
      ftxui::Pixel& px = screen.PixelAt(x, y);
      const std::string& dot = dots[x - box_.x_min];
      px.character = dot.empty() ? " " : dot;
      const bool shield = x >= shield_start && x < shield_end;
      px.background_color = shield ? kHpShield : x < fill_end ? fill_ : empty_;
      px.foreground_color = LabelOn(x, fill_end, shield_end);
    }
    const int label_len = static_cast<int>(label.size());
    const int label_x = box_.x_min + (width - label_len) / 2;
    for (int i = 0; i < label_len; ++i) {
      int x = label_x + i;
      if (x < box_.x_min || x > box_.x_max) {
        continue;
      }
      ftxui::Pixel& px = screen.PixelAt(x, y);
      px.character = std::string(1, label[i]);
      px.foreground_color = LabelOn(x, fill_end, shield_end);
    }
    // Only on blank cells: labels come padded, and a letter wins a shared
    // cell.
    for (double divider : dividers_) {
      const int x = box_.x_min + static_cast<int>(std::lround(divider * width));
      if (x > box_.x_min && x < box_.x_max &&
          screen.PixelAt(x, y).character == " ") {
        screen.PixelAt(x, y).character = "│";
      }
    }
  }

  // The label's colour at column `x`: dark on the fill, light past it, and
  // light on a black fill, where dark wouldn't show.
  ftxui::Color LabelOn(int x, int fill_end, int shield_end) const {
    if (x < std::max(fill_end, shield_end)) {
      return x < fill_end && fill_ == kHpBlack ? label_off_fill_
                                               : label_on_fill_;
    }
    return label_off_fill_;
  }

  float frac_;
  bool stretch_ = false;
  ftxui::Color fill_;
  ftxui::Color empty_;
  std::vector<std::string> labels_;
  ftxui::Color label_on_fill_;
  ftxui::Color label_off_fill_;
  int buff_count_;
  std::vector<double> dividers_;
  // Past the fill, as a fraction of the width; see ProgressBar.
  float shield_ = 0.0f;
};

// Lays out its child at the child's own size from the top-left of the parent's
// box, and tells the parent it needs no space.
class FloatingNode : public ftxui::Node {
 public:
  explicit FloatingNode(ftxui::Element child)
      : ftxui::Node(ftxui::Elements{std::move(child)}) {
  }

  void ComputeRequirement() override {
    ftxui::Node::ComputeRequirement();
    // The child already measured itself above; this discards that so the parent
    // is sized as if the child weren't there.
    requirement_ = ftxui::Requirement();
  }

  void SetBox(ftxui::Box box) override {
    ftxui::Node::SetBox(box);
    children_[0]->SetBox(NaturalBox());
  }

  void Render(ftxui::Screen& screen) override {
    // Laid out again because how far it can run off isn't known until the
    // screen is available, and SetBox runs before that.
    children_[0]->SetBox(FitToScreen(NaturalBox(), screen));
    children_[0]->Render(screen);
  }

 private:
  // The child at full size in the parent box's top-left corner, extending past
  // the parent wherever it is larger.
  ftxui::Box NaturalBox() const {
    const ftxui::Requirement& req = children_[0]->requirement();
    ftxui::Box box;
    box.x_min = box_.x_min;
    box.x_max = box_.x_min + req.min_x - 1;
    box.y_min = box_.y_min;
    box.y_max = box_.y_min + req.min_y - 1;
    return box;
  }

  // Moves a box back until its bottom-right corner is on screen, since a float
  // that leaves the terminal isn't drawn. A box too big to fit gives up its
  // top-left instead, since an overlay is positioned by the empty space there.
  static ftxui::Box FitToScreen(ftxui::Box box, const ftxui::Screen& screen) {
    int over_x = std::max(0, box.x_max - (screen.dimx() - 1));
    box.x_min -= over_x;
    box.x_max -= over_x;
    int over_y = std::max(0, box.y_max - (screen.dimy() - 1));
    box.y_min -= over_y;
    box.y_max -= over_y;
    return box;
  }
};

// A titled rule opens on its title's leading space, which ftxui can't join to
// the window's left border the way it joins a plain rule. The space is marked
// with automerge, which ftxui ignores on a non-box glyph, and the window that
// holds it draws its own left border there as a tee once the border is down.
class TitledRuleNode : public ftxui::Node {
 public:
  explicit TitledRuleNode(ftxui::Element child)
      : ftxui::Node(ftxui::Elements{std::move(child)}) {
  }

  void ComputeRequirement() override {
    ftxui::Node::ComputeRequirement();
    requirement_ = children_[0]->requirement();
  }

  void SetBox(ftxui::Box box) override {
    ftxui::Node::SetBox(box);
    children_[0]->SetBox(box);
  }

  void Render(ftxui::Screen& screen) override {
    ftxui::Node::Render(screen);
    screen.PixelAt(box_.x_min, box_.y_min).automerge = true;
  }
};

// The window's side of TitledRuleNode.
class TeeTitledRulesNode : public ftxui::Node {
 public:
  explicit TeeTitledRulesNode(ftxui::Element window)
      : ftxui::Node(ftxui::Elements{std::move(window)}) {
  }

  void ComputeRequirement() override {
    ftxui::Node::ComputeRequirement();
    requirement_ = children_[0]->requirement();
  }

  void SetBox(ftxui::Box box) override {
    ftxui::Node::SetBox(box);
    children_[0]->SetBox(box);
  }

  void Render(ftxui::Screen& screen) override {
    ftxui::Node::Render(screen);
    for (int y = box_.y_min + 1; y < box_.y_max; ++y) {
      const ftxui::Pixel& inside = screen.PixelAt(box_.x_min + 1, y);
      if (inside.automerge && inside.character == " ") {
        screen.PixelAt(box_.x_min, y).character = "├";
      }
    }
  }
};

// The overlay's own left edge, and the half glyph that can be left outside it.
// See ClearUnder.
class ClearUnderNode : public ftxui::Node {
 public:
  explicit ClearUnderNode(ftxui::Element child)
      : ftxui::Node(ftxui::Elements{std::move(child)}) {
  }

  void ComputeRequirement() override {
    ftxui::Node::ComputeRequirement();
    requirement_ = children_[0]->requirement();
  }

  void SetBox(ftxui::Box box) override {
    ftxui::Node::SetBox(box);
    children_[0]->SetBox(box);
  }

  void Render(ftxui::Screen& screen) override {
    ftxui::Node::Render(screen);
    // The column just outside the overlay's left border. A two-column glyph
    // starting there keeps both columns when the screen is printed (ftxui skips
    // the cell after one), so the border would never be drawn. It is blanked,
    // since half a glyph can't be drawn.
    const int x = box_.x_min - 1;
    if (x < 0) {
      return;
    }
    const int last = std::min(box_.y_max, screen.dimy() - 1);
    for (int y = std::max(0, box_.y_min); y <= last; ++y) {
      ftxui::Pixel& pixel = screen.PixelAt(x, y);
      if (ftxui::string_width(pixel.character) == 2) {
        pixel.character = " ";
      }
    }
  }
};

}  // namespace

ftxui::Color HpBarFill(HpBarColor color) {
  static_assert(HpBarColor_ARRAYSIZE == 14,
                "a new HP bar colour needs a colour to draw it in");
  switch (color) {
    case HP_BAR_COLOR_PINK:
      return kHpPink;
    case HP_BAR_COLOR_YELLOW:
      return kHpYellow;
    case HP_BAR_COLOR_GREEN:
      return kHpGreen;
    case HP_BAR_COLOR_GOLD:
      return kHpGold;
    case HP_BAR_COLOR_ORANGE:
      return kHpOrange;
    case HP_BAR_COLOR_BLUE:
      return kHpBlue;
    case HP_BAR_COLOR_VIOLET:
      return kHpViolet;
    case HP_BAR_COLOR_AMBER:
      return kHpAmber;
    case HP_BAR_COLOR_TEAL:
      return kHpTeal;
    case HP_BAR_COLOR_PURPLE:
      return kHpPurple;
    case HP_BAR_COLOR_WHITE:
      return kHpWhite;
    case HP_BAR_COLOR_BLACK:
      return kHpBlack;
    default:
      return kRed;
  }
}

ftxui::Color MarkColor(CurrencyColor color) {
  static_assert(CurrencyColor_ARRAYSIZE == 8,
                "a new currency colour needs a colour to draw its mark in");
  switch (color) {
    case CURRENCY_COLOR_THEME:
      return kTheme;
    case CURRENCY_COLOR_ORANGE:
      return kOrange;
    case CURRENCY_COLOR_PURPLE:
      return kPurple;
    case CURRENCY_COLOR_GOLD:
      return kGold;
    case CURRENCY_COLOR_GREEN:
      return kGreen;
    case CURRENCY_COLOR_PINK:
      return kPink;
    case CURRENCY_COLOR_CRIMSON:
      return kCrimson;
    default:
      return kTheme;
  }
}

ftxui::Color RarityColor(AbilityRank rank) {
  static_assert(AbilityRank_ARRAYSIZE == 5,
                "a new Inner Ability rank needs a colour");
  switch (rank) {
    case ABILITY_RANK_EPIC:
      return kEpic.ToColor();
    case ABILITY_RANK_UNIQUE:
      return kUnique.ToColor();
    case ABILITY_RANK_LEGENDARY:
      return kLegendary.ToColor();
    default:
      return kRare.ToColor();
  }
}

ftxui::Color RarityColor(PotentialRank rank) {
  static_assert(PotentialRank_ARRAYSIZE == 5,
                "a new potential rank needs a colour");
  switch (rank) {
    case POTENTIAL_RANK_EPIC:
      return kEpic.ToColor();
    case POTENTIAL_RANK_UNIQUE:
      return kUnique.ToColor();
    case POTENTIAL_RANK_LEGENDARY:
      return kLegendary.ToColor();
    default:
      return kRare.ToColor();
  }
}

ftxui::Element ProgressBar(float frac, ftxui::Color fill,
                           const std::string& label) {
  return ProgressBar(frac, fill, std::vector<std::string>{label});
}

ftxui::Element ProgressBar(float frac, ftxui::Color fill,
                           const std::string& label, ftxui::Color label_color,
                           int buff_count) {
  return std::make_shared<ProgressBarNode>(
      frac, fill, std::vector<std::string>{label}, label_color, label_color,
      buff_count);
}

ftxui::Element ProgressBar(float frac, ftxui::Color fill,
                           const std::vector<std::string>& labels,
                           int buff_count) {
  return std::make_shared<ProgressBarNode>(
      frac, fill, labels, ftxui::Color::Black, ftxui::Color::White, buff_count);
}

ftxui::Element ProgressBar(float frac, ftxui::Color fill, ftxui::Color empty,
                           const std::vector<std::string>& labels,
                           std::vector<double> dividers, float shield) {
  return std::make_shared<ProgressBarNode>(
      frac, fill, labels, ftxui::Color::Black, ftxui::Color::White, 0, empty,
      std::move(dividers), shield);
}

ftxui::Element TallProgressBar(float frac, ftxui::Color fill,
                               ftxui::Color empty,
                               const std::vector<std::string>& labels,
                               float shield) {
  auto bar = std::make_shared<ProgressBarNode>(
      frac, fill, labels, ftxui::Color::Black, ftxui::Color::White, 0, empty,
      std::vector<double>{}, shield);
  bar->Stretch();
  return bar;
}

ftxui::Element Floating(ftxui::Element element) {
  return std::make_shared<FloatingNode>(std::move(element));
}

ftxui::Element ClearUnder(ftxui::Element element) {
  return std::make_shared<ClearUnderNode>(std::move(element) |
                                          ftxui::clear_under);
}

ftxui::Element ResultWindow(const std::string& title,
                            const std::string& subject,
                            std::vector<ftxui::Element> body,
                            ftxui::Color accent) {
  std::vector<ftxui::Element> rows;
  rows.push_back(CenteredRow(subject));
  rows.push_back(AccentSeparator(accent));
  for (ftxui::Element& row : body) {
    rows.push_back(std::move(row));
  }
  rows.push_back(AccentSeparator(accent));
  rows.push_back(CenteredRow(ContinueButton()));
  return AccentWindow(title, ftxui::vbox(std::move(rows)), accent);
}

ftxui::Element DialogWindow(const std::string& title,
                            std::vector<ftxui::Element> body,
                            ftxui::Element buttons, ftxui::Color accent) {
  std::vector<ftxui::Element> rows = std::move(body);
  rows.push_back(AccentSeparator(accent));
  rows.push_back(CenteredRow(std::move(buttons)));
  return AccentWindow(title, ftxui::vbox(std::move(rows)), accent);
}

ftxui::Element HighlightRow(ftxui::Element row, bool on_cursor) {
  if (!on_cursor) {
    return row;
  }
  // bgcolor paints the whole box it is given, and a row in a vbox gets the
  // list's full width, so the band reaches the panel's border without any
  // sizing.
  return std::move(row) | ftxui::bgcolor(kSelectedRow);
}

ftxui::Element EmptyState(const std::string& what, int gutter) {
  return ftxui::text(std::string(gutter, ' ') + "(" + what + ")");
}

std::string AdvanceTabKey(int stage) {
  return "advance:" + std::to_string(stage);
}

std::string EquipGiftTabKey(int stage) {
  return "equip_gift:" + std::to_string(stage);
}

ftxui::Element TabChip(const std::string& label, bool active, bool row_focused,
                       bool unseen) {
  ftxui::Element chip = ftxui::text(" " + label + " ");
  if (active && row_focused) {
    return chip | ftxui::color(ftxui::Color::Black) |
           ftxui::bgcolor(ftxui::Color::White);
  }
  chip = chip | ftxui::color(unseen ? kYellow : kTheme);
  if (active) {
    chip = chip | ftxui::inverted;
  }
  return chip;
}

// The marks shown where a bar runs off its edge. The right one's column is
// always reserved, so the tabs stay still as the bar scrolls; the left one's is
// only used once something is off that edge, so two stacked bars line up.
namespace {

constexpr char kMoreLeft[] = "‹";   // a single left angle
constexpr char kMoreRight[] = "›";  // and its mirror
constexpr int kMoreWidth = 1;

int ChipWidth(const TabSpec& tab) {
  return ftxui::string_width(tab.label) + 2;  // TabChip pads a space each side
}

// The leftmost tab a view of `tabs` can start at and still reach `active`
// within `budget` columns. Using the leftmost makes it depend only on the
// selection: stepping right moves the view as little as possible, and stepping
// back returns it exactly where it was.
int FirstVisible(const std::vector<TabSpec>& tabs, int active, int budget) {
  int first = 0;
  while (first < active) {
    int used = 0;
    for (int i = first; i <= active; ++i) {
      used += ChipWidth(tabs[i]);
    }
    if (used <= budget) {
      break;
    }
    ++first;
  }
  return first;
}

ftxui::Element MoreMark(const char* glyph, bool show) {
  return ftxui::text(show ? glyph : " ") | ftxui::color(kTheme);
}

}  // namespace

int TabBarWidth(const std::vector<TabSpec>& tabs) {
  int whole = 0;
  for (const TabSpec& tab : tabs) {
    whole += ChipWidth(tab);
  }
  return whole;
}

ftxui::Element TabBar(const std::vector<TabSpec>& tabs, int active,
                      bool row_focused, int width) {
  int end = static_cast<int>(tabs.size());
  int whole = TabBarWidth(tabs);
  // A bar that fits is drawn as before, with no marks. Otherwise their columns
  // would indent every bar for the sake of the ones that scroll.
  bool scrolls = width > 0 && whole > width;

  int first = 0;
  int last = end - 1;
  if (scrolls) {
    int budget = width - kMoreWidth;  // the right mark's own column
    first = FirstVisible(tabs, std::clamp(active, 0, last), budget);
    if (first > 0) {
      // Something is off the left edge, so that mark takes a column too. The
      // order matters: a bar still showing its first tab doesn't pay for a mark
      // it doesn't draw.
      budget -= kMoreWidth;
      first = FirstVisible(tabs, std::clamp(active, 0, last), budget);
    }
    int used = 0;
    for (last = first; last < end; ++last) {
      used += ChipWidth(tabs[last]);
      if (used > budget) {
        break;
      }
    }
    --last;  // the one that did not fit, or the end of the list
    // A budget too small for even one tab still shows the selected tab: a bar
    // that draws nothing says less than one that overflows.
    last = std::max(last, first);
  }

  std::vector<ftxui::Element> chips;
  if (scrolls && first > 0) {
    chips.push_back(MoreMark(kMoreLeft, true));
  }
  for (int i = first; i <= last; ++i) {
    chips.push_back(
        TabChip(tabs[i].label, i == active, row_focused, tabs[i].unseen));
  }
  if (scrolls) {
    chips.push_back(MoreMark(kMoreRight, last < end - 1));
  }
  return ftxui::hbox(std::move(chips));
}

ftxui::Element ActionButton(const std::string& label, bool focused) {
  ftxui::Element button = ftxui::text("[" + label + "]");
  if (focused) {
    button = button | ftxui::inverted;
  }
  return button;
}

ftxui::Element ContinueButton(const std::string& label) {
  return ActionButton(label, /*focused=*/true);
}

ftxui::Element ButtonRow(const std::string& go, const std::string& leave,
                         bool go_focused, bool leave_focused, bool go_enabled) {
  ftxui::Element go_button = ActionButton(go, go_focused);
  if (!go_enabled) {
    go_button = std::move(go_button) | ftxui::dim;
  }
  return ftxui::hbox({
      ftxui::text(" "),
      std::move(go_button),
      ftxui::text("   "),
      ActionButton(leave, leave_focused),
      ftxui::text(" "),
  });
}

int ScrollWindowStart(int total, int selected, int visible) {
  if (visible <= 0 || total <= visible) {
    return 0;
  }
  // (visible - 1) / 2 rather than visible / 2, as yframe uses: with an even
  // window the cursor sits a row above the middle either way.
  int first = selected - (visible - 1) / 2;
  return std::max(0, std::min(first, total - visible));
}

std::vector<ftxui::Element> ScrollBarCells(int total, int first_visible,
                                           int visible) {
  if (visible <= 0 || total <= visible) {
    return {};
  }
  // Counted in half rows, so the thumb can start and end halfway through a
  // cell. This is ftxui's own arithmetic, kept so the bar matches the bag's.
  int size = std::max(1, 2 * visible * visible / total);
  int start = 2 * first_visible * visible / total;
  std::vector<ftxui::Element> cells;
  for (int row = 0; row < visible; ++row) {
    bool top = start <= 2 * row && 2 * row <= start + size;
    bool bottom = start <= 2 * row + 1 && 2 * row + 1 <= start + size;
    const char* glyph = top ? (bottom ? "┃" : "╹") : (bottom ? "╻" : " ");
    cells.push_back(ftxui::text(glyph));
  }
  return cells;
}

ftxui::Element ScrollBar(int total, int first_visible, int visible) {
  std::vector<ftxui::Element> cells =
      ScrollBarCells(total, first_visible, visible);
  if (cells.empty()) {
    return ftxui::text("");
  }
  return ftxui::vbox(std::move(cells));
}

ftxui::Color PanelAccent(bool highlighted) {
  return highlighted ? kYellow : kTheme;
}

bool TitleChipLit(std::chrono::steady_clock::time_point now) {
  return (now.time_since_epoch() / kTitleBlinkHalf) % 2 == 0;
}

ftxui::Element AccentWindow(const std::string& title, ftxui::Element content,
                            ftxui::Color accent, bool focused, bool blink,
                            std::chrono::steady_clock::time_point now,
                            TitleAlign align) {
  ftxui::Element title_el = ftxui::text(title) | ftxui::color(accent);
  if (focused && (!blink || TitleChipLit(now))) {
    title_el = title_el | ftxui::inverted;
  }
  if (align == TitleAlign::kRight) {
    // Padded with the border's own character rather than spaces, so the space
    // before the title looks like the border it sits in. The padding is kept
    // out of the lit tab, which is only about the name.
    content->ComputeRequirement();
    int pad = std::max(0, content->requirement().min_x - TextColumns(title));
    std::string run;
    for (int i = 0; i < pad; ++i) {
      run += kBorderRun;
    }
    title_el = ftxui::hbox({
        ftxui::text(run) | ftxui::color(accent),
        std::move(title_el),
    });
  }
  return std::make_shared<TeeTitledRulesNode>(ftxui::window(
             std::move(title_el),
             std::move(content) | ftxui::color(ftxui::Color::White))) |
         ftxui::color(accent);
}

ftxui::Element ThemedWindow(const std::string& title, ftxui::Element content,
                            bool focused, bool blink,
                            std::chrono::steady_clock::time_point now,
                            TitleAlign align) {
  return AccentWindow(title, std::move(content), kTheme, focused, blink, now,
                      align);
}

ftxui::Element CenteredRow(ftxui::Element row) {
  // hcenter alone doesn't do this: it centres within the width set by the
  // window's widest row, and that row is always flush against both borders.
  return ftxui::hbox({
             ftxui::text(" "),
             std::move(row),
             ftxui::text(" "),
         }) |
         ftxui::hcenter;
}

ftxui::Element CenteredRow(const std::string& text) {
  return CenteredRow(ftxui::text(text));
}

ftxui::Element AccentSeparator(ftxui::Color accent) {
  return ftxui::separator() | ftxui::color(accent);
}

ftxui::Element TitledSeparator(const std::string& title, ftxui::Color accent) {
  // A separator one row high draws as a horizontal rule, so flex stretches it
  // across the rest of the row.
  return std::make_shared<TitledRuleNode>(ftxui::hbox({
             ftxui::text(title),
             ftxui::separator() | ftxui::flex,
         })) |
         ftxui::color(accent);
}

ftxui::Element PanelSeparator(bool highlighted) {
  return AccentSeparator(PanelAccent(highlighted));
}

ftxui::Element OptionChip(const std::string& label, bool on, bool on_cursor,
                          bool moot) {
  ftxui::Element chip = ftxui::text((on ? kCheckedBox : kUncheckedBox) +
                                    std::string(" ") + label);
  if (moot) {
    chip = std::move(chip) | ftxui::dim;
  }
  // A switch is a control rather than a row, so it inverts like every other
  // button in the game.
  return on_cursor ? std::move(chip) | ftxui::inverted : chip;
}

ftxui::Element RedUnless(ftxui::Element cell, bool ok) {
  return ok ? cell : std::move(cell) | ftxui::color(kRed);
}

ftxui::Element CombatPowerDeltaValue(int64_t delta) {
  if (delta == 0) {
    return ftxui::text("0");
  }
  return ftxui::text((delta > 0 ? "+" : "-") +
                     FormatWithCommas(std::abs(delta))) |
         ftxui::color(delta > 0 ? kGreen : kRed);
}

ftxui::Element CombatPowerDeltaRow(std::optional<int64_t> delta,
                                   const std::string& label) {
  ftxui::Element value = delta.has_value() ? CombatPowerDeltaValue(*delta)
                                           : ftxui::text("\u2014") | ftxui::dim;
  return ftxui::hbox({ftxui::text(" " + label + " \u0394"), ftxui::filler(),
                      std::move(value), ftxui::text(" ")});
}

void AppendRunningCombatPower(std::vector<ftxui::Element>& rows,
                              const RunningCombatPower& power,
                              const std::string& label) {
  ftxui::Element start = power.start.has_value()
                             ? ftxui::text(FormatWithCommas(*power.start))
                             : ftxui::text("\u2014") | ftxui::dim;
  rows.push_back(ftxui::hbox({ftxui::text(" Start " + label), ftxui::filler(),
                              std::move(start), ftxui::text(" ")}));
  rows.push_back(CombatPowerDeltaRow(power.delta, label));
}

ftxui::Element PriceBlock(int64_t held, int64_t cost, bool affordable) {
  // The width the column is held to, whatever the character's meso is now.
  constexpr int64_t kWidestQuietPurse = 100'000'000'000;
  return PriceBlock(FormatMeso(held), FormatMeso(cost), affordable,
                    TextColumns(FormatMeso(kWidestQuietPurse)));
}

ftxui::Element PriceBlock(const std::string& held, const std::string& cost,
                          bool affordable, int min_width) {
  const int width = std::max({min_width, TextColumns(held), TextColumns(cost)});
  constexpr int kLabelWidth = 4;  // "Held", "Cost"
  return ftxui::vbox({
      CenteredRow(PadRight("Held", kLabelWidth) + "  " + PadLeft(held, width)),
      CenteredRow(ftxui::hbox({
          ftxui::text(PadRight("Cost", kLabelWidth) + "  "),
          RedUnless(ftxui::text(PadLeft(cost, width)), affordable),
      })),
  });
}

ftxui::Element ThemedSeparator() {
  return AccentSeparator(kTheme);
}

}  // namespace ms
