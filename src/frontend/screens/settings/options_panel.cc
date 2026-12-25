#include "src/frontend/screens/settings/options_panel.h"

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

#include "ftxui/component/event.hpp"
#include "ftxui/dom/elements.hpp"
#include "src/frontend/widgets/chrome.h"
#include "src/frontend/widgets/lists/item_menu.h"
#include "src/frontend/widgets/text/colors.h"
#include "src/frontend/widgets/text/keys.h"
#include "src/protos/account.pb.h"
#include "src/version.h"

namespace ms {
namespace {

std::string OptionName(Option option) {
  switch (option) {
    case Option::kPowerDisplay:
      return "Power Display";
    case Option::kPanelTitleBlink:
      return "Panel Title Blink";
    case Option::kAutoswapPresets:
      return "Autoswap Presets";
    case Option::kBuffIndicators:
      return "Buff Indicators";
    case Option::kInnerAbilityEmoji:
      return "Inner Ability Emoji";
    case Option::kMute:
      return "Mute";
    case Option::kMapBgmVolume:
      return "Map BGM Volume";
    case Option::kBossBgmVolume:
      return "Boss BGM Volume";
    case Option::kSignOut:
      return "Sign Out";
  }
  return "";
}

// In PowerDisplay's order, from the first real value.
std::vector<std::string> PowerDisplayNames() {
  return {"Custom CP", "GMS CP", "HEXA Converted"};
}

// The settings before Sign Out.
constexpr int kSettingCount = kAudioEnabled ? 8 : 5;

Option OptionAt(int row) {
  return row < kSettingCount ? static_cast<Option>(row) : Option::kSignOut;
}

// Whether a rule is drawn under `option`: after what changes the numbers,
// after how the screen looks when the music follows, and before Sign Out.
bool RuleAfter(Option option) {
  return option == Option::kAutoswapPresets ||
         (option == Option::kInnerAbilityEmoji && kAudioEnabled) ||
         (option == OptionAt(kSettingCount - 1) && kWebBuild);
}

// `text` right-aligned in `width` columns, with a gutter after it.
std::string RightAligned(const std::string& text, int width) {
  std::string padded(std::max<int>(0, width - 1 - text.size()), ' ');
  return padded + text + " ";
}

}  // namespace

OptionsPanel::OptionsPanel(AccountInstance& account)
    : account_(account), dropdown_(PowerDisplayNames()) {
}

void OptionsPanel::Reset() {
  row_ = 0;
  dropdown_open_ = false;
}

void OptionsPanel::OpenDropdown() {
  dropdown_.Reset();
  dropdown_.Select(account_.power_display() - POWER_DISPLAY_CUSTOM_CP);
  dropdown_open_ = true;
}

void OptionsPanel::OnDropdownEvent(const ftxui::Event& event) {
  if (event == ftxui::Event::ArrowUp) {
    dropdown_.Up();
  } else if (event == ftxui::Event::ArrowDown) {
    dropdown_.Down();
  } else if (IsBack(event)) {
    dropdown_open_ = false;
  } else if (IsForward(event)) {
    account_.SetPowerDisplay(static_cast<PowerDisplay>(POWER_DISPLAY_CUSTOM_CP +
                                                       dropdown_.selected()));
    dropdown_open_ = false;
  }
}

ftxui::Element OptionsPanel::RenderDropdown() const {
  if (!dropdown_open_) {
    return ftxui::text("");
  }
  // Over the value, so the current pick is replaced by the list it came from.
  // One row up, so the first entry sits on the row itself.
  return dropdown_.Render(std::max(0, dropdown_row_.y_min - 1),
                          dropdown_row_.x_min + kNameWidth);
}

void OptionsPanel::MoveRow(int delta) {
  // The Close button is one more stop after the settings.
  row_ = StepCursor(row_, delta, kOptionCount + 1);
}

Option OptionsPanel::selected_option() const {
  return OptionAt(row_);
}

bool OptionsPanel::IsVolume(Option option) {
  return option == Option::kMapBgmVolume || option == Option::kBossBgmVolume;
}

bool OptionsPanel::IsOn(Option option) const {
  switch (option) {
    case Option::kPowerDisplay:
      return false;
    case Option::kPanelTitleBlink:
      return account_.panel_title_blink();
    case Option::kAutoswapPresets:
      return account_.autoswap_presets();
    case Option::kBuffIndicators:
      return account_.buff_indicators();
    case Option::kInnerAbilityEmoji:
      return account_.inner_ability_emoji();
    case Option::kMute:
      return account_.mute();
    case Option::kMapBgmVolume:
    case Option::kBossBgmVolume:
    case Option::kSignOut:
      return false;
  }
  return false;
}

int OptionsPanel::VolumeOf(Option option) const {
  switch (option) {
    case Option::kMapBgmVolume:
      return account_.map_bgm_volume();
    case Option::kBossBgmVolume:
      return account_.boss_bgm_volume();
    case Option::kPowerDisplay:
    case Option::kPanelTitleBlink:
    case Option::kAutoswapPresets:
    case Option::kBuffIndicators:
    case Option::kInnerAbilityEmoji:
    case Option::kMute:
    case Option::kSignOut:
      return 0;
  }
  return 0;
}

void OptionsPanel::Toggle() {
  if (on_close() || IsVolume(selected_option())) {
    return;
  }
  switch (selected_option()) {
    case Option::kPowerDisplay:
      OpenDropdown();
      return;
    case Option::kPanelTitleBlink:
      account_.SetPanelTitleBlink(!account_.panel_title_blink());
      return;
    case Option::kAutoswapPresets:
      account_.SetAutoswapPresets(!account_.autoswap_presets());
      return;
    case Option::kBuffIndicators:
      account_.SetBuffIndicators(!account_.buff_indicators());
      return;
    case Option::kInnerAbilityEmoji:
      account_.SetInnerAbilityEmoji(!account_.inner_ability_emoji());
      return;
    case Option::kMute:
      account_.SetMute(!account_.mute());
      return;
    case Option::kMapBgmVolume:
    case Option::kBossBgmVolume:
    case Option::kSignOut:
      return;
  }
}

void OptionsPanel::Adjust(int delta) {
  if (on_close() || !IsVolume(selected_option())) {
    return;
  }
  // The account clamps, so a held key reaches the end and stays there.
  switch (selected_option()) {
    case Option::kMapBgmVolume:
      account_.SetMapBgmVolume(account_.map_bgm_volume() + delta);
      return;
    case Option::kBossBgmVolume:
      account_.SetBossBgmVolume(account_.boss_bgm_volume() + delta);
      return;
    case Option::kPowerDisplay:
    case Option::kPanelTitleBlink:
    case Option::kAutoswapPresets:
    case Option::kBuffIndicators:
    case Option::kInnerAbilityEmoji:
    case Option::kMute:
    case Option::kSignOut:
      return;
  }
}

ftxui::Element OptionsPanel::RenderBar(int volume) const {
  float filled = static_cast<float>(volume) / kMaxBgmVolume;
  return ftxui::hbox({
      ProgressBar(filled, kTheme, "") |
          ftxui::size(ftxui::WIDTH, ftxui::EQUAL, kBarWidth),
      ftxui::text(RightAligned(std::to_string(volume), kValueWidth)),
  });
}

ftxui::Element OptionsPanel::RenderRow(Option option, int row) const {
  bool selected = row == row_ && !on_close();
  // Only the name shows the cursor, not the whole row: the value beside it is
  // what the keys change, and a bar can't be inverted, since inverting it swaps
  // filled and empty and reads as the opposite volume.
  ftxui::Element name = ftxui::text(" " + OptionName(option)) |
                        ftxui::size(ftxui::WIDTH, ftxui::EQUAL, kNameWidth);
  if (selected) {
    name = std::move(name) | ftxui::inverted;
  }
  // Sign Out is an action, not a setting: nothing beside it.
  ftxui::Element value =
      option == Option::kSignOut ? ftxui::text("")
      : option == Option::kPowerDisplay
          ? ftxui::text(PowerDisplayNames()[account_.power_display() -
                                            POWER_DISPLAY_CUSTOM_CP]) |
                ftxui::center
      : IsVolume(option)
          ? RenderBar(VolumeOf(option))
          : ftxui::text(IsOn(option) ? kCheckedBox : kUncheckedBox) |
                ftxui::center;
  value =
      std::move(value) | ftxui::size(ftxui::WIDTH, ftxui::EQUAL, kValueColumn);
  ftxui::Element line = ftxui::hbox({std::move(name), std::move(value)});
  if (option == Option::kPowerDisplay) {
    line = std::move(line) | ftxui::reflect(dropdown_row_);
  }
  return line;
}

ftxui::Element OptionsPanel::Render() const {
  ftxui::Elements rows;
  for (int i = 0; i < kOptionCount; ++i) {
    rows.push_back(RenderRow(OptionAt(i), i));
    if (RuleAfter(OptionAt(i))) {
      rows.push_back(ThemedSeparator());
    }
  }
  while (static_cast<int>(rows.size()) < kListRows) {
    rows.push_back(ftxui::text(""));
  }
  rows.push_back(ThemedSeparator());
  // The version sits in the corner, on Close's row, without pushing it off
  // centre.
  rows.push_back(ftxui::dbox({
      CenteredRow(ActionButton("Close", on_close())),
      ftxui::hbox({ftxui::filler(),
                   ftxui::vbox({ftxui::filler(),
                                ftxui::text(std::string("v") + kGameVersion) |
                                    ftxui::dim}),
                   ftxui::text(" ")}),
  }));
  return ThemedWindow(" Options ", ftxui::vbox(std::move(rows)));
}

}  // namespace ms
