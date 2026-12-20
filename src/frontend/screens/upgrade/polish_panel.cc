#include "src/frontend/screens/upgrade/polish_panel.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "ftxui/component/event.hpp"
#include "ftxui/dom/elements.hpp"
#include "src/combat/damage.h"
#include "src/frontend/widgets/chrome.h"
#include "src/frontend/widgets/prompts/confirm_prompt.h"
#include "src/frontend/widgets/text/colors.h"
#include "src/frontend/widgets/text/format.h"
#include "src/frontend/widgets/text/keys.h"
#include "src/item/equip_instance.h"
#include "src/item/ring_box.h"

namespace ms {
namespace {

constexpr char kTitle[] = " Polish ";

std::string LevelText(int level) {
  return "Lv." + std::to_string(level);
}

int Level(const EquipInstance& ring) {
  return ring.prototype().equipment_skill().level();
}

// A skill's effect at `level` while it is up, and how long that is (0 for a
// passive).
SkillEffect ActiveEffect(const Skill& skill, int level, double* seconds) {
  if (skill.has_buff()) {
    *seconds = BuffSecondsAt(skill.buff(), level);
    return BuffEffectAt(skill.buff(), level);
  }
  *seconds = 0.0;
  return EffectAt(skill.base(), skill.per_level(), level);
}

std::string Percent(double share) {
  return std::to_string(static_cast<int>(std::lround(share * 100))) + "%";
}

}  // namespace

std::vector<std::pair<std::string, std::string>> RingSkillGains(
    const Skill& skill, int level) {
  double before_seconds = 0.0;
  double after_seconds = 0.0;
  const SkillEffect before = ActiveEffect(skill, level, &before_seconds);
  const SkillEffect after = ActiveEffect(skill, level + 1, &after_seconds);
  std::vector<std::pair<std::string, std::string>> gains;
  // attack_pct is both attacks; the screen names each, as GMS's tooltip does.
  const double attack = after.attack_pct() - before.attack_pct();
  if (attack > 1e-9) {
    gains.push_back({"ATT", "+" + Percent(attack)});
    gains.push_back({"MATT", "+" + Percent(attack)});
  }
  const double boss = after.boss_pct() - before.boss_pct();
  if (boss > 1e-9) {
    gains.push_back({"Boss Damage", "+" + Percent(boss)});
  }
  const double seconds = after_seconds - before_seconds;
  if (seconds > 1e-9) {
    gains.push_back(
        {"Duration", "+" + std::to_string(std::lround(seconds)) + "s"});
  }
  return gains;
}

void PolishPanel::SetItem(const EquipInstance* ring, const ItemPrototype* stone,
                          const Skill* skill, int64_t meso, int64_t stones) {
  ring_ = ring;
  stone_ = stone;
  skill_ = skill;
  meso_ = meso;
  stones_ = stones;
}

int64_t PolishPanel::Cost() const {
  return stone_ == nullptr ? 0 : PolishCost(stone_->grindstone(), 1);
}

bool PolishPanel::Affordable() const {
  return stone_ != nullptr && stones_ >= 1 && meso_ >= Cost();
}

bool PolishPanel::OnCancel() const {
  return cancel_selected_ || !Affordable();
}

ftxui::Element PolishPanel::Render() const {
  if (ring_ == nullptr || stone_ == nullptr || skill_ == nullptr) {
    return ThemedWindow(kTitle, EmptyState("nothing to polish"));
  }
  const int level = Level(*ring_);
  std::vector<ftxui::Element> rows;
  rows.push_back(CenteredRow(ring_->prototype().name()));
  rows.push_back(CenteredRow(LevelText(level) + " → " + LevelText(level + 1)));
  rows.push_back(ThemedSeparator());
  const auto gains = RingSkillGains(*skill_, level);
  int label_width = 0;
  int value_width = 0;
  for (const auto& [label, value] : gains) {
    label_width = std::max(label_width, static_cast<int>(label.size()));
    value_width = std::max(value_width, static_cast<int>(value.size()));
  }
  for (const auto& [label, value] : gains) {
    rows.push_back(CenteredRow(PadRight(label, label_width) + "  " +
                               PadLeft(value, value_width)));
  }
  rows.push_back(ThemedSeparator());
  rows.push_back(CenteredRow("Success  " +
                             Percent(PolishChance(stone_->grindstone(), 1))) |
                 ftxui::color(kGreen));
  rows.push_back(ThemedSeparator());
  rows.push_back(CenteredRow(ftxui::hbox({
      ftxui::text("Grindstones  "),
      RedUnless(ftxui::text(std::to_string(stones_)), stones_ >= 1),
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

ConfirmChoice PolishPanel::OnEvent(ftxui::Event event) {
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

void PolishPanel::ResetConfirm() {
  confirm_.Close();
  cancel_selected_ = false;
}

ftxui::Element PolishPanel::RenderResult(const PolishResult& r) const {
  std::string outcome_text = " FAILED ";
  ftxui::Color outcome_color = kMutedYellow;
  ftxui::Color accent = kTheme;
  std::string level_text = LevelText(r.level_before);
  if (r.outcome == RollOutcome::kSucceeded) {
    outcome_text = " SUCCESS ";
    outcome_color = kYellow;
    accent = kYellow;
    level_text += " → " + LevelText(r.level_before + 1);
  } else if (r.outcome == RollOutcome::kRefused) {
    // A backstop: the button is greyed while the attempt can't be paid for.
    outcome_text = " CAN'T PAY ";
    outcome_color = kRed;
  }
  return ResultWindow(
      " Result ", r.equip_name,
      {
          CenteredRow(outcome_text) | ftxui::color(outcome_color),
          CenteredRow(level_text),
      },
      accent);
}

}  // namespace ms
