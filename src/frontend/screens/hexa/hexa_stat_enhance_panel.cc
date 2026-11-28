#include "src/frontend/screens/hexa/hexa_stat_enhance_panel.h"

#include <cstdint>
#include <optional>
#include <string>
#include <utility>

#include "ftxui/component/event.hpp"
#include "ftxui/dom/elements.hpp"
#include "ftxui/dom/node.hpp"
#include "src/character/matrix/hexa_stat.h"
#include "src/frontend/screens/hexa/hexa_stat_card.h"
#include "src/frontend/widgets/chrome.h"
#include "src/frontend/widgets/prompts/confirm_prompt.h"
#include "src/frontend/widgets/text/format.h"
#include "src/frontend/widgets/text/keys.h"
#include "src/frontend/widgets/text/text_columns.h"
#include "src/protos/character.pb.h"

namespace ms {
namespace {

// The level-up card's four seconds.
constexpr double kLitSeconds = 4.0;

}  // namespace

std::optional<HexaStatSlot> HexaStatRaised(const HexaStatNode& before,
                                           const HexaStatNode& after) {
  if (after.primary_level() > before.primary_level()) {
    return HexaStatSlot::kPrimary;
  }
  if (after.first_level() > before.first_level()) {
    return HexaStatSlot::kFirst;
  }
  if (after.second_level() > before.second_level()) {
    return HexaStatSlot::kSecond;
  }
  return std::nullopt;
}

void HexaStatEnhancePanel::Open() {
  confirm_.Close();
  cancel_focused_ = false;
  lit_.reset();
  lit_seconds_ = 0.0;
}

HexaStatEnhancePanel::Result HexaStatEnhancePanel::OnEvent(
    const ftxui::Event& event, bool can_enhance) {
  if (event == ftxui::Event::Custom) {
    return Result::kPending;
  }
  lit_.reset();
  if (confirm_.open()) {
    return confirm_.OnEvent(event, can_enhance) == ConfirmChoice::kConfirmed
               ? Result::kEnhance
               : Result::kPending;
  }
  if (IsBack(event)) {
    return Result::kCancel;
  }
  if (event == ftxui::Event::ArrowLeft || event == ftxui::Event::ArrowRight) {
    cancel_focused_ = event == ftxui::Event::ArrowRight;
    return Result::kPending;
  }
  if (!IsForward(event)) {
    return Result::kPending;
  }
  if (cancel_focused_ || !can_enhance) {
    return Result::kCancel;
  }
  confirm_.Open();
  return Result::kPending;
}

void HexaStatEnhancePanel::Light(HexaStatSlot slot) {
  lit_ = slot;
  lit_seconds_ = kLitSeconds;
}

void HexaStatEnhancePanel::Advance(double seconds) {
  lit_seconds_ -= seconds;
  if (lit_seconds_ <= 0.0) {
    lit_.reset();
  }
}

ftxui::Element HexaStatEnhancePanel::Render(int index, const HexaStatNode& node,
                                            StatField main_stat,
                                            int64_t fragments) const {
  const int64_t price = HexaStatEnhancePrice(node);
  const bool affordable = fragments >= price;
  const bool can_enhance = price > 0 && affordable;
  const bool on_cancel = cancel_focused_ || !can_enhance;
  // A full node has no next level to price.
  const std::string cost = price > 0 ? FormatFragments(price) : "—";
  // The purse's column holds still as it is spent.
  constexpr int64_t kWidestQuietPurse = 99'999;
  ftxui::Element panel = ThemedWindow(
      HexaStatTitle(index),
      ftxui::vbox({
          HexaStatTable(node, main_stat, lit_),
          ThemedSeparator(),
          PriceBlock(FormatFragments(fragments), cost, affordable,
                     TextColumns(FormatFragments(kWidestQuietPurse))),
          ThemedSeparator(),
          CenteredRow(ButtonRow("Enhance", "Cancel", !on_cancel, on_cancel,
                                can_enhance)),
      }));
  ftxui::Element prompt = DialogWindow(
      "", {CenteredRow("Enhance a random stat?"), CenteredRow(cost)},
      confirm_.Render());
  if (!confirm_.open()) {
    prompt->ComputeRequirement();
    prompt = ftxui::text("") | ftxui::size(ftxui::HEIGHT, ftxui::EQUAL,
                                           prompt->requirement().min_y);
  }
  return ftxui::vbox({std::move(panel), std::move(prompt)});
}

}  // namespace ms
