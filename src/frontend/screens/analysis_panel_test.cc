#include "src/frontend/screens/analysis_panel.h"

#include <gtest/gtest.h>

#include <string>

#include "ftxui/dom/node.hpp"
#include "ftxui/screen/screen.hpp"
#include "src/combat/boss/battle_analysis.h"
#include "src/frontend/testing/screen_text.h"
#include "src/game_state.h"

namespace ms {
namespace {

GameState EmptyState() {
  return GameState({}, {}, {}, {}, {});
}

std::string Render(const AnalysisPanel& panel) {
  ftxui::Screen screen = ftxui::Screen::Create(ftxui::Dimension::Fixed(60),
                                               ftxui::Dimension::Fixed(20));
  ftxui::Render(screen, panel.Render());
  return screen.ToString();
}

// One minute of farming, so every rate is a round multiple of its input.
void MeasureAMinute(BattleAnalysis& analysis) {
  analysis.Start();
  AnalysisSample beat;
  beat.respawned = true;
  analysis.Advance(beat);
  AnalysisSample tick;
  tick.seconds = 1.0;
  tick.damage = 1000.0;
  tick.kills = 2;
  tick.meso = 5000;
  tick.exp = 700;
  for (int i = 0; i < 60; ++i) {
    analysis.Advance(tick);
  }
}

TEST(AnalysisPanelTest, TheStatusRowSaysWhatTheToolIsDoing) {
  GameState state = EmptyState();
  BattleAnalysis analysis;
  AnalysisPanel panel(state, analysis);
  EXPECT_NE(Render(panel).find("Stopped"), std::string::npos);

  analysis.Start();
  EXPECT_NE(Render(panel).find("Waiting for Respawn to Start"),
            std::string::npos);

  AnalysisSample beat;
  beat.respawned = true;
  analysis.Advance(beat);
  EXPECT_NE(Render(panel).find("Running"), std::string::npos);

  analysis.Stop();
  EXPECT_NE(Render(panel).find("Waiting for Respawn to Stop"),
            std::string::npos);
}

// The window fits its widest row, so a rate that gained a digit would push the
// numbers into the border.
TEST(AnalysisPanelTest, TheRatesKeepOffTheRightBorder) {
  GameState state = EmptyState();
  BattleAnalysis analysis;
  MeasureAMinute(analysis);
  AnalysisPanel panel(state, analysis);
  EXPECT_TRUE(RowsTouchingTheRightBorder(panel.Render()).empty());
}
}  // namespace
}  // namespace ms
