#include "src/frontend/screens/settings/options_panel.h"

#include <gtest/gtest.h>

#include <string>

#include "ftxui/dom/elements.hpp"
#include "ftxui/screen/screen.hpp"
#include "src/account.h"
#include "src/build_config.h"
#include "src/frontend/testing/screen_text.h"
#include "src/version.h"

namespace ms {
namespace {

class OptionsPanelTest : public testing::Test {
 protected:
  std::string Render() {
    ftxui::Screen screen = ftxui::Screen::Create(ftxui::Dimension::Fixed(60),
                                                 ftxui::Dimension::Fixed(14));
    ftxui::Render(screen, panel_.Render());
    return screen.ToString();
  }

  // Puts the cursor on `option`, whose value is its row number.
  void SelectOption(Option option) {
    panel_.Reset();
    panel_.MoveRow(static_cast<int>(option));
  }

  AccountInstance account_;
  OptionsPanel panel_{account_};
};

TEST_F(OptionsPanelTest, ListsTheSettingsAndTheCloseButton) {
  std::string out = Render();
  EXPECT_NE(out.find("Options"), std::string::npos);
  EXPECT_NE(out.find("Panel Title Blink"), std::string::npos);
  EXPECT_NE(out.find("Close"), std::string::npos);
  // There is no Option/State header; the names alone say what the rows are.
  EXPECT_EQ(out.find("State"), std::string::npos);
}

TEST_F(OptionsPanelTest, GmsCombatPowerShipsOff) {
  EXPECT_EQ(panel_.selected_option(), Option::kGmsCombatPower);
  EXPECT_NE(Render().find("GMS Combat Power"), std::string::npos);
  EXPECT_FALSE(account_.gms_combat_power());
  panel_.Toggle();
  EXPECT_TRUE(account_.gms_combat_power());
  panel_.Toggle();
  EXPECT_FALSE(account_.gms_combat_power());
}

TEST_F(OptionsPanelTest, BlinkShipsOffAndEnterThrowsIt) {
  SelectOption(Option::kPanelTitleBlink);
  EXPECT_FALSE(account_.panel_title_blink());
  EXPECT_NE(Render().find("[ ]"), std::string::npos);
  panel_.Toggle();
  EXPECT_TRUE(account_.panel_title_blink());
  EXPECT_NE(Render().find("[✓]"), std::string::npos);
  panel_.Toggle();
  EXPECT_FALSE(account_.panel_title_blink());
}

TEST_F(OptionsPanelTest, AutoswapShipsOffAndEnterThrowsIt) {
  panel_.MoveRow(1);
  ASSERT_EQ(panel_.selected_option(), Option::kAutoswapPresets);
  EXPECT_NE(Render().find("Autoswap Presets"), std::string::npos);
  EXPECT_FALSE(account_.autoswap_presets());
  panel_.Toggle();
  EXPECT_TRUE(account_.autoswap_presets());
  panel_.Toggle();
  EXPECT_FALSE(account_.autoswap_presets());
}

TEST_F(OptionsPanelTest, BuffIndicatorsShipOffAndEnterThrowsThem) {
  SelectOption(Option::kBuffIndicators);
  EXPECT_NE(Render().find("Buff Indicators"), std::string::npos);
  EXPECT_FALSE(account_.buff_indicators());
  panel_.Toggle();
  EXPECT_TRUE(account_.buff_indicators());
  panel_.Toggle();
  EXPECT_FALSE(account_.buff_indicators());
}

TEST_F(OptionsPanelTest, InnerAbilityEmojiShipsOn) {
  SelectOption(Option::kInnerAbilityEmoji);
  EXPECT_NE(Render().find("Inner Ability Emoji"), std::string::npos);
  EXPECT_TRUE(account_.inner_ability_emoji());
  panel_.Toggle();
  EXPECT_FALSE(account_.inner_ability_emoji());
  panel_.Toggle();
  EXPECT_TRUE(account_.inner_ability_emoji());
}

TEST_F(OptionsPanelTest, CursorWrapsThroughCloseAndBack) {
  EXPECT_FALSE(panel_.on_close());
  EXPECT_EQ(panel_.selected_option(), Option::kGmsCombatPower);
  for (int i = 0; i < kOptionCount; ++i) {
    panel_.MoveRow(1);
  }
  EXPECT_TRUE(panel_.on_close());
  panel_.MoveRow(1);
  EXPECT_FALSE(panel_.on_close());
  // Up from the first setting wraps to Close, at the other end of the ring.
  panel_.MoveRow(-1);
  EXPECT_TRUE(panel_.on_close());
}

TEST_F(OptionsPanelTest, CloseChangesNothing) {
  panel_.Reset();
  panel_.MoveRow(-1);
  ASSERT_TRUE(panel_.on_close());
  panel_.Toggle();
  panel_.Adjust(1);
  EXPECT_FALSE(account_.panel_title_blink());
  EXPECT_EQ(account_.map_bgm_volume(), kDefaultBgmVolume);
}

TEST_F(OptionsPanelTest, ResetPutsTheCursorBackOnTheFirstSetting) {
  panel_.MoveRow(1);
  panel_.Reset();
  EXPECT_FALSE(panel_.on_close());
  EXPECT_EQ(panel_.selected_option(), Option::kGmsCombatPower);
}

// The list is drawn at a fixed height, so a build without music keeps the size
// of the panel the player knows.
TEST_F(OptionsPanelTest, KeepsItsHeight) {
  ftxui::Element card = panel_.Render();
  ftxui::Screen screen = ftxui::Screen::Create(ftxui::Dimension::Fit(card));
  ftxui::Render(screen, card);
  // Two borders, ten list rows, the rule above the bottom row, and Close.
  EXPECT_EQ(screen.dimy(), 14);
}

// The version sits in the bottom right corner, on Close's row, one blank cell
// inside the border, and Close stays centred.
TEST_F(OptionsPanelTest, TheVersionIsInTheCornerOnClosesRow) {
  ftxui::Element card = panel_.Render();
  ftxui::Screen screen = ftxui::Screen::Create(ftxui::Dimension::Fit(card));
  ftxui::Render(screen, card);
  std::string version = std::string("v") + kGameVersion;
  const int y = screen.dimy() - 2;
  // The column `text` starts in on that row, or -1.
  auto column = [&screen, y](const std::string& text) {
    for (int x = 0; x + static_cast<int>(text.size()) <= screen.dimx(); ++x) {
      bool match = true;
      for (int i = 0; i < static_cast<int>(text.size()) && match; ++i) {
        match = screen.PixelAt(x + i, y).character == text.substr(i, 1);
      }
      if (match) {
        return x;
      }
    }
    return -1;
  };
  const int close = column("Close");
  const int at = column(version);
  ASSERT_GE(close, 0);
  ASSERT_GE(at, 0);
  EXPECT_EQ(at + static_cast<int>(version.size()), screen.dimx() - 2);
  EXPECT_NEAR(close + 2.5, screen.dimx() / 2.0, 1.5) << "Close stays centred";
}

// A rule follows Autoswap Presets, and another follows the display settings
// when the music settings come after them.
TEST_F(OptionsPanelTest, RulesSplitTheGroups) {
  const std::string out = Render();
  auto line_after = [&out](const std::string& name) {
    size_t start = out.find('\n', out.find(name)) + 1;
    return out.substr(start, out.find('\n', start) - start);
  };
  EXPECT_NE(line_after("Autoswap Presets").find("─"), std::string::npos);
  EXPECT_EQ(line_after("GMS Combat Power").find("─"), std::string::npos);
  EXPECT_LT(out.find("GMS Combat Power"), out.find("Autoswap Presets"));
  EXPECT_LT(out.find("Autoswap Presets"), out.find("Panel Title Blink"));
  EXPECT_LT(out.find("Panel Title Blink"), out.find("Buff Indicators"));
  EXPECT_LT(out.find("Buff Indicators"), out.find("Inner Ability Emoji"));
  EXPECT_EQ(line_after("Inner Ability Emoji").find("─") != std::string::npos,
            kAudioEnabled);
}

class OptionsAudioTest : public OptionsPanelTest {
 protected:
  void SetUp() override {
    if (!kAudioEnabled) {
      GTEST_SKIP() << "built with --define=audio=off";
    }
  }
};

// The music source is chosen on the Jukebox screen, not with a switch here.
TEST_F(OptionsAudioTest, NoJukeboxSwitch) {
  EXPECT_EQ(Render().find("Jukebox"), std::string::npos);
}

// Mute sits above the volumes, ships off, and leaves them as they were.
TEST_F(OptionsAudioTest, MuteShipsOffAndEnterThrowsIt) {
  SelectOption(Option::kMute);
  ASSERT_EQ(panel_.selected_option(), Option::kMute);
  EXPECT_LT(Render().find("Mute"), Render().find("Map BGM Volume"));
  EXPECT_FALSE(account_.mute());
  panel_.Toggle();
  EXPECT_TRUE(account_.mute());
  EXPECT_EQ(account_.map_bgm_volume(), kDefaultBgmVolume);
  panel_.Toggle();
  EXPECT_FALSE(account_.mute());
}

TEST_F(OptionsAudioTest, ArrowsMoveOnlyTheVolumeSelected) {
  SelectOption(Option::kMapBgmVolume);
  panel_.Adjust(5);
  EXPECT_EQ(account_.map_bgm_volume(), kDefaultBgmVolume + 5);
  EXPECT_EQ(account_.boss_bgm_volume(), kDefaultBgmVolume);

  SelectOption(Option::kBossBgmVolume);
  panel_.Adjust(-4);
  EXPECT_EQ(account_.boss_bgm_volume(), kDefaultBgmVolume - 4);
  EXPECT_EQ(account_.map_bgm_volume(), kDefaultBgmVolume + 5);
}

// A held key reaches the end of the scale and stays there.
TEST_F(OptionsAudioTest, VolumeStopsAtBothEnds) {
  SelectOption(Option::kMapBgmVolume);
  for (int i = 0; i < kMaxBgmVolume + 20; ++i) {
    panel_.Adjust(1);
  }
  EXPECT_EQ(account_.map_bgm_volume(), kMaxBgmVolume);
  EXPECT_NE(Render().find("100"), std::string::npos);
  for (int i = 0; i < kMaxBgmVolume + 20; ++i) {
    panel_.Adjust(-1);
  }
  EXPECT_EQ(account_.map_bgm_volume(), 0);
}

TEST_F(OptionsAudioTest, EnterOnAVolumeThrowsNoSwitch) {
  SelectOption(Option::kMapBgmVolume);
  panel_.Toggle();
  EXPECT_FALSE(account_.panel_title_blink());
  EXPECT_EQ(account_.map_bgm_volume(), kDefaultBgmVolume);
}

TEST_F(OptionsPanelTest, TheRowsKeepOffTheRightBorder) {
  panel_.Reset();
  EXPECT_TRUE(RowsTouchingTheRightBorder(panel_.Render()).empty());
}
}  // namespace
}  // namespace ms
