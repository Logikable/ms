// third_party/ftxui_row_diff.patch: a frame sent as only its changed rows must
// leave the terminal showing what the whole frame would have.
#include <gtest/gtest.h>

#include <cstdlib>
#include <random>
#include <string>
#include <vector>

#include "ftxui/screen/color.hpp"
#include "ftxui/screen/screen.hpp"
#include "ftxui/screen/string.hpp"

namespace ms {
namespace {

constexpr int kWidth = 12;
constexpr int kHeight = 6;

// Opens the pixels the frame loop keeps.
class Frame : public ftxui::Screen {
 public:
  Frame() : Screen(kWidth, kHeight) {
  }
  const std::vector<std::vector<ftxui::Pixel>>& pixels() const {
    return pixels_;
  }
};

// As much of a terminal as a frame uses: rows by address, new lines, styles
// and wide characters. A cell is its character and the styles in force.
class Terminal {
 public:
  void Write(const std::string& bytes) {
    for (size_t i = 0; i < bytes.size();) {
      if (bytes[i] == '\x1b') {
        const size_t end = bytes.find_first_of("mH", i);
        ASSERT_NE(end, std::string::npos);
        Escape(bytes.substr(i + 2, end - i - 2), bytes[end]);
        i = end + 1;
      } else if (bytes[i] == '\r') {
        x_ = 0;
        ++i;
      } else if (bytes[i] == '\n') {
        ++y_;
        ++i;
      } else {
        size_t end = i + 1;
        while (end < bytes.size() && (bytes[end] & 0xC0) == 0x80) {
          ++end;
        }
        Put(bytes.substr(i, end - i));
        i = end;
      }
    }
  }
  const std::vector<std::vector<std::string>>& cells() const {
    return cells_;
  }

 private:
  void Escape(const std::string& code, char kind) {
    if (kind == 'H') {
      y_ = std::atoi(code.c_str()) - 1;
      x_ = std::atoi(code.substr(code.find(';') + 1).c_str()) - 1;
    } else if (code == "1") {
      bold_ = "bold ";
    } else if (code == "22") {
      bold_.clear();
    } else if (code == "7") {
      inverted_ = "inverted ";
    } else if (code == "27") {
      inverted_.clear();
    } else if (code[0] == '4' || code.substr(0, 2) == "10") {
      background_ = code;
    } else {
      foreground_ = code;
    }
  }
  void Put(const std::string& character) {
    ASSERT_LT(y_, kHeight);
    ASSERT_LT(x_, kWidth);
    cells_[y_][x_++] =
        character + " " + bold_ + inverted_ + foreground_ + "/" + background_;
    if (ftxui::string_width(character) == 2 && x_ < kWidth) {
      cells_[y_][x_++] = "";
    }
  }

  int x_ = 0;
  int y_ = 0;
  std::string bold_;
  std::string inverted_;
  std::string foreground_ = "39";
  std::string background_ = "49";
  std::vector<std::vector<std::string>> cells_{
      kHeight, std::vector<std::string>(kWidth)};
};

// Changes a few cells of `frame` at random, wide characters included.
void Scribble(Frame& frame, std::mt19937& rng) {
  const std::vector<std::string> characters = {"a", "b", " ", "─", "◼", "界"};
  const std::vector<ftxui::Color> colors = {
      ftxui::Color::Default, ftxui::Color::Red, ftxui::Color::RGB(1, 2, 3)};
  for (int i = rng() % 4; i > 0; --i) {
    const int x = rng() % (kWidth - 1);
    const int y = rng() % kHeight;
    // A layout never puts anything on a wide character's second cell.
    if (x > 0 && ftxui::string_width(frame.at(x - 1, y)) == 2) {
      continue;
    }
    ftxui::Pixel& pixel = frame.PixelAt(x, y);
    pixel.character = characters[rng() % characters.size()];
    if (ftxui::string_width(pixel.character) == 2) {
      frame.at(x + 1, y).clear();
    }
    pixel.bold = rng() % 2 == 0;
    pixel.inverted = rng() % 2 == 0;
    pixel.foreground_color = colors[rng() % colors.size()];
    pixel.background_color = colors[rng() % colors.size()];
  }
}

TEST(FrameRowsTest, ChangedRowsLeaveWhatTheWholeFrameWould) {
  std::mt19937 rng(1);
  Frame frame;
  Terminal changed;
  changed.Write(frame.ToString());
  for (int i = 0; i < 2000; ++i) {
    const std::vector<std::vector<ftxui::Pixel>> drawn = frame.pixels();
    Scribble(frame, rng);
    changed.Write(frame.ToStringChanges(drawn));
    Terminal whole;
    whole.Write(frame.ToString());
    ASSERT_EQ(changed.cells(), whole.cells()) << "frame " << i;
  }
}

TEST(FrameRowsTest, SendsOnlyTheRowThatMoved) {
  Frame frame;
  const std::vector<std::vector<ftxui::Pixel>> drawn = frame.pixels();
  EXPECT_EQ(frame.ToStringChanges(drawn), "");
  frame.PixelAt(3, 2).character = "x";
  EXPECT_EQ(frame.ToStringChanges(drawn), "\x1B[3;1H   x        ");
}

}  // namespace
}  // namespace ms
