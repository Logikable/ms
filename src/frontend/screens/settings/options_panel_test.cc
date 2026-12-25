#include "src/frontend/screens/settings/options_panel.h"

#include <gtest/gtest.h>

#include <string>

#include "ftxui/component/event.hpp"
#include "ftxui/dom/elements.hpp"
#include "ftxui/screen/screen.hpp"
#include "src/account.h"
#include "src/build_config.h"
#include "src/frontend/testing/screen_text.h"
#include "src/protos/account.pb.h"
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

TEST_F(OptionsPanelTest, PowerDisplayIsPickedFromItsDropdown) {
  EXPECT_EQ(panel_.selected_option(), Option::kPowerDisplay);
  EXPECT_EQ(account_.power_display(), POWER_DISPLAY_CUSTOM_CP);
  panel_.Toggle();
  ASSERT_TRUE(panel_.dropdown_open());
  panel_.OnDropdownEvent(ftxui::Event::ArrowDown);
  EXPECT_EQ(account_.power_display(), POWER_DISPLAY_CUSTOM_CP)
      << "only Enter picks";
  panel_.OnDropdownEvent(ftxui::Event::ArrowDown);
  panel_.OnDropdownEvent(ftxui::Event::Return);
  EXPECT_FALSE(panel_.dropdown_open());
  EXPECT_EQ(account_.power_display(), POWER_DISPLAY_HEXA_CONVERTED);
  EXPECT_NE(Render().find("HEXA Converted"), std::string::npos);

  // It reopens on the pick, and Escape keeps it.
  panel_.Toggle();
  panel_.OnDropdownEvent(ftxui::Event::ArrowUp);
  panel_.OnDropdownEvent(ftxui::Event::Escape);
  EXPECT_FALSE(panel_.dropdown_open());
  EXPECT_EQ(account_.power_display(), POWER_DISPLAY_HEXA_CONVERTED);
  panel_.Toggle();
  panel_.OnDropdownEvent(ftxui::Event::ArrowUp);
  panel_.OnDropdownEvent(ftxui::Event::Return);
  EXPECT_EQ(account_.power_display(), POWER_DISPLAY_GMS_CP);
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
  EXPECT_EQ(panel_.selected_option(), Option::kPowerDisplay);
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
  EXPECT_EQ(panel_.selected_option(), Option::kPowerDisplay);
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

class OptionsAudioTest : public OptionsPanelTest {
 protected:
  void SetUp() override {
    if (!kAudioEnabled) {
      GTEST_SKIP() << "built with --define=audio=off";
    }
  }
};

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
