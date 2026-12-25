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
  return EnhanceWindow(kTitle, std::move(rows), prompt_, Affordable());
}

ConfirmChoice HammerPanel::OnEvent(ftxui::Event event) {
  return prompt_.OnEvent(std::move(event), Affordable());
}

void HammerPanel::ResetConfirm() {
  prompt_.Reset();
}

ftxui::Element HammerPanel::RenderResult(const HammerResult& r) const {
  return RollResultWindow(r.equip_name, r.outcome, StageText(r.stage_before),
                          StageText(r.stage_before + 1));
}

}  // namespace ms
