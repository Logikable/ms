#include "src/frontend/cards/advancement_card.h"

#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "ftxui/dom/node.hpp"
#include "ftxui/screen/screen.hpp"
#include "src/frontend/cards/level_up_card.h"
#include "src/frontend/testing/screen_text.h"
#include "src/frontend/widgets/text/colors.h"
#include "src/protos/character.pb.h"

namespace ms {
namespace {

ftxui::Screen RenderCard(Job from, Job to, int to_stage = 1) {
  ftxui::Element card = AdvancementCard(from, to, to_stage);
  ftxui::Screen screen = ftxui::Screen::Create(ftxui::Dimension::Fit(card));
  ftxui::Render(screen, card);
  return screen;
}

// The card reads top to bottom, so the order of the three rows is the meaning:
// the old job, the arrow, then the new job. Reversed, it would say the player
// just became a Beginner.
TEST(AdvancementCardTest, ReadsOldJobThenArrowThenNewJob) {
  ftxui::Screen screen = RenderCard(JOB_BEGINNER, JOB_SWORDMAN);
  int from_row = RowIndexOf(screen, "Beginner");
  int arrow_row = RowIndexOf(screen, "↓");
  int to_row = RowIndexOf(screen, "Swordman");

  ASSERT_GE(from_row, 0);
  ASSERT_GE(arrow_row, 0);
  ASSERT_GE(to_row, 0);
  EXPECT_LT(from_row, arrow_row);
  EXPECT_LT(arrow_row, to_row);
}

TEST(AdvancementCardTest, NamesWhicheverJobsItIsGiven) {
  ftxui::Screen screen = RenderCard(JOB_BEGINNER, JOB_MAGICIAN);
  EXPECT_GE(RowIndexOf(screen, "Magician"), 0);
  EXPECT_LT(RowIndexOf(screen, "Swordman"), 0);
}

// The 5th advancement doesn't change the job, so a card naming both the same
// way would look like nothing happened.
TEST(AdvancementCardTest, TheFifthAdvancementTakesAV) {
  ftxui::Screen screen = RenderCard(JOB_NIGHT_LORD, JOB_NIGHT_LORD, 5);
  EXPECT_NE(ScreenRow(screen, 2).find("Night Lord"), std::string::npos);
  EXPECT_EQ(ScreenRow(screen, 2).find("Night Lord V"), std::string::npos);
  EXPECT_NE(ScreenRow(screen, 4).find("Night Lord V"), std::string::npos);
}

// The 6th starts from the 5th, so its old job carries the V.
TEST(AdvancementCardTest, TheSixthAdvancementStartsFromTheFifth) {
  ftxui::Screen screen = RenderCard(JOB_BOW_MASTER, JOB_BOW_MASTER, 6);
  EXPECT_NE(ScreenRow(screen, 2).find("Bow Master V"), std::string::npos);
  EXPECT_EQ(ScreenRow(screen, 2).find("Bow Master VI"), std::string::npos);
  EXPECT_NE(ScreenRow(screen, 4).find("Bow Master VI"), std::string::npos);
}

// Both cards appear in the same place and gold, seconds apart at level 10, so
// they must match in size: compared against the level-up card directly.
TEST(AdvancementCardTest, IsTheSameSizeAsTheLevelUpCard) {
  ftxui::Element level_up = LevelUpCard(9, 10, 5, 3);
  ftxui::Screen theirs = ftxui::Screen::Create(ftxui::Dimension::Fit(level_up));
  ftxui::Render(theirs, level_up);

  ftxui::Screen ours = RenderCard(JOB_BEGINNER, JOB_SWORDMAN);
  EXPECT_EQ(ours.dimx(), theirs.dimx());
  EXPECT_EQ(ours.dimy(), theirs.dimy());
}

// Three rows of content in a five-row body, so the names aren't against the
// border. The space around the text is much of what makes a card noticeable to
// someone looking at another window.
TEST(AdvancementCardTest, KeepsABlankRowAboveAndBelowTheNames) {
  ftxui::Screen screen = RenderCard(JOB_BEGINNER, JOB_SWORDMAN);
  EXPECT_EQ(RowIndexOf(screen, "Beginner"), 2);
  EXPECT_EQ(RowIndexOf(screen, "Swordman"), 4);
}

}  // namespace
}  // namespace ms
