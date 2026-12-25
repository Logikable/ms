#include "src/frontend/widgets/prompts/confirm_prompt.h"

#include <utility>

#include "ftxui/component/event.hpp"
#include "ftxui/dom/elements.hpp"
#include "src/frontend/widgets/chrome.h"
#include "src/frontend/widgets/text/keys.h"

namespace ms {

void ConfirmPrompt::Open(bool cancel_selected) {
  open_ = true;
  cancel_selected_ = cancel_selected;
}

void ConfirmPrompt::Close() {
  open_ = false;
  cancel_selected_ = false;
}

void ConfirmPrompt::FocusCancel() {
  cancel_selected_ = true;
}

ConfirmChoice ConfirmPrompt::OnEvent(ftxui::Event event, bool confirm_enabled) {
  if (!open_) {
    return ConfirmChoice::kPending;
  }
  if (IsBack(event)) {
    Close();
    return ConfirmChoice::kCancelled;
  }
  if (event == ftxui::Event::ArrowLeft) {
    cancel_selected_ = false;
    return ConfirmChoice::kPending;
  }
  if (event == ftxui::Event::ArrowRight) {
    cancel_selected_ = true;
    return ConfirmChoice::kPending;
  }
  if (IsForward(event)) {
    if (cancel_selected_) {
      Close();
      return ConfirmChoice::kCancelled;
    }
    if (!confirm_enabled) {
      return ConfirmChoice::kPending;
    }
    Close();
    return ConfirmChoice::kConfirmed;
  }
  return ConfirmChoice::kPending;
}

ftxui::Element ConfirmButtons(ConfirmFocus focus) {
  return ConfirmButtons(focus, /*confirm_enabled=*/true);
}

ftxui::Element ConfirmButtons(ConfirmFocus focus, bool confirm_enabled) {
  return ButtonRow("Confirm", "Cancel", focus == ConfirmFocus::kConfirm,
                   focus == ConfirmFocus::kCancel, confirm_enabled);
}

ConfirmFocus ConfirmPrompt::focus() const {
  return cancel_selected_ ? ConfirmFocus::kCancel : ConfirmFocus::kConfirm;
}

ftxui::Element ConfirmPrompt::Render() const {
  return ConfirmButtons(cancel_selected_ ? ConfirmFocus::kCancel
                                         : ConfirmFocus::kConfirm);
}

ftxui::Element ConfirmPrompt::RenderWindow() const {
  return ThemedWindow("", Render() | ftxui::hcenter);
}

void ActionConfirm::Reset() {
  confirm_.Close();
  cancel_selected_ = false;
}

ConfirmChoice ActionConfirm::OnEvent(ftxui::Event event, bool enabled,
                                     bool confirm_enabled) {
  if (confirm_.open()) {
    ConfirmChoice choice = confirm_.OnEvent(std::move(event), confirm_enabled);
    return choice == ConfirmChoice::kConfirmed ? choice
                                               : ConfirmChoice::kPending;
  }
  if (event == ftxui::Event::ArrowLeft) {
    cancel_selected_ = false;
  } else if (event == ftxui::Event::ArrowRight) {
    cancel_selected_ = true;
  } else if (IsForward(event)) {
    if (OnCancel(enabled)) {
      return ConfirmChoice::kCancelled;
    }
    confirm_.Open();
  }
  return ConfirmChoice::kPending;
}

ftxui::Element ActionConfirm::RenderButtons(const std::string& label,
                                            bool enabled) const {
  const bool on_cancel = OnCancel(enabled);
  return CenteredRow(ButtonRow(label, "Cancel", !on_cancel, on_cancel, enabled));
}

ftxui::Element ActionConfirm::RenderBelow() const {
  if (confirm_.open()) {
    return confirm_.RenderWindow();
  }
  return ftxui::text("") | ftxui::size(ftxui::HEIGHT, ftxui::EQUAL,
                                       ConfirmPrompt::kWindowHeight);
}

}  // namespace ms
