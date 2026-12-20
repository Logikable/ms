#include "src/frontend/screens/upgrade/hammer_panel.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "ftxui/component/event.hpp"
#include "ftxui/dom/elements.hpp"
#include "src/frontend/screens/upgrade/star_force_panel.h"
#include "src/frontend/widgets/chrome.h"
#include "src/frontend/widgets/prompts/confirm_prompt.h"
#include "src/frontend/widgets/text/colors.h"
#include "src/frontend/widgets/text/format.h"
#include "src/frontend/widgets/text/keys.h"
#include "src/item/equip_instance.h"
#include "src/item/upgrade/exceptional.h"

namespace ms {
namespace {

constexpr char kTitle[] = " Hammer ";

std::string StageText(int stage) {
  return std::string(kHammerMark) + " +" + std::to_string(stage);
}

std::string Percent(double chance) {
  return std::to_string(static_cast<int>(chance * 100 + 0.5)) + "%";
}

}  // namespace

void HammerPanel::SetItem(const EquipInstance* item, int64_t meso,
                          int64_t hammers) {
  item_ = item;
  meso_ = meso;
  hammers_ = hammers;
}

int HammerPanel::Stage() const {
  return item_ == nullptr ? 0 : item_->equip_state().exceptional_stages();
}

bool HammerPanel::AtLimit() const {
  return item_ == nullptr ||
         Stage() >= item_->prototype().exceptional().limit();
}

int64_t HammerPanel::Cost() const {
  const std::optional<ExceptionalTry> attempt = ExceptionalTryAt(Stage(), 1);
  return attempt.has_value() ? attempt->meso : 0;
}

bool HammerPanel::Affordable() const {
  return hammers_ >= 1 && meso_ >= Cost();
}

bool HammerPanel::OnCancel() const {
  return cancel_selected_ || !Affordable();
}

ftxui::Element HammerPanel::Render() const {
  if (item_ == nullptr) {
    return ThemedWindow(kTitle, EmptyState("no item"));
  }
  const std::string& name = item_->prototype().name();
  const int stage = Stage();
  if (AtLimit()) {
    return ThemedWindow(kTitle, ftxui::vbox({
                                    CenteredRow(name),
                                    CenteredRow(StageText(stage) + " (max)"),
                                    ThemedSeparator(),
                                    CenteredRow("Every stage is won."),
                                }));
  }
  const ExceptionalEnhancement& rule = item_->prototype().exceptional();
  std::vector<ftxui::Element> rows;
  rows.push_back(CenteredRow(name));
  rows.push_back(CenteredRow(StageText(stage) + " → " + StageText(stage + 1)));
  rows.push_back(ThemedSeparator());
  for (ftxui::Element& row : StatGainRows(ExceptionalStats(rule, stage),
                                          ExceptionalStats(rule, stage + 1))) {
    rows.push_back(std::move(row));
  }
  rows.push_back(ThemedSeparator());
  rows.push_back(
      CenteredRow("Success  " + Percent(ExceptionalTryAt(stage, 1)->chance)) |
      ftxui::color(kGreen));
  rows.push_back(ThemedSeparator());
  rows.push_back(CenteredRow(ftxui::hbox({
      ftxui::text("Hammers  "),
      RedUnless(ftxui::text(std::to_string(hammers_)), hammers_ >= 1),
  })));
  rows.push_back(PriceBlock(meso_, Cost(), meso_ >= Cost()));
  rows.push_back(ThemedSeparator());
  rows.push_back(CenteredRow(ButtonRow("Enhance", "Cancel",
                                       /*go_focused=*/!OnCancel(),
                                       /*leave_focused=*/OnCancel(),
                                       /*go_enabled=*/Affordable())));
  ftxui::Element content =
      ftxui::vbox(std::move(rows)) |
      ftxui::size(ftxui::WIDTH, ftxui::GREATER_THAN, kConfirmButtonsWidth);
  ftxui::Element main = ThemedWindow(kTitle, std::move(content));
  ftxui::Element below =
      confirm_.open()
          ? confirm_.RenderWindow()
          : (ftxui::text("") | ftxui::size(ftxui::HEIGHT, ftxui::EQUAL,
                                           ConfirmPrompt::kWindowHeight));
  return ftxui::vbox({std::move(main), std::move(below)});
}

ConfirmChoice HammerPanel::OnEvent(ftxui::Event event) {
  if (confirm_.open()) {
    ConfirmChoice choice = confirm_.OnEvent(std::move(event));
    return choice == ConfirmChoice::kConfirmed ? choice
                                               : ConfirmChoice::kPending;
  }
  if (event == ftxui::Event::ArrowLeft) {
    cancel_selected_ = false;
  } else if (event == ftxui::Event::ArrowRight) {
    cancel_selected_ = true;
  } else if (IsForward(event)) {
    if (OnCancel()) {
      return ConfirmChoice::kCancelled;
    }
    confirm_.Open();
  }
  return ConfirmChoice::kPending;
}

void HammerPanel::ResetConfirm() {
  confirm_.Close();
  cancel_selected_ = false;
}

ftxui::Element HammerPanel::RenderResult(const HammerResult& r) const {
  std::string outcome_text = " FAILED ";
  ftxui::Color outcome_color = kMutedYellow;
  ftxui::Color accent = kTheme;
  std::string stage_text = StageText(r.stage_before);
  if (r.outcome == RollOutcome::kSucceeded) {
    outcome_text = " SUCCESS ";
    outcome_color = kYellow;
    accent = kYellow;
    stage_text += " → " + StageText(r.stage_before + 1);
  } else if (r.outcome == RollOutcome::kRefused) {
    // A backstop: the button is greyed while the attempt can't be paid for.
    outcome_text = " CAN'T PAY ";
    outcome_color = kRed;
  }
  return ResultWindow(
      " Result ", r.equip_name,
      {
          CenteredRow(outcome_text) | ftxui::color(outcome_color),
          CenteredRow(stage_text),
      },
      accent);
}

}  // namespace ms
