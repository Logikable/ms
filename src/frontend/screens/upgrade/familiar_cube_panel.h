/* FamiliarCubePanel is the left half of a familiar's cubing screen: a shelf of
 * one card (the Red Familiar Card) and its confirmation dialog. Familiars have
 * one pair of lines and no rank to climb (rank is their level).
 *
 * Confirm rerolls and leaves the window open, so the player watches the lines
 * change, over the CP the question opened on and the change since. Once the
 * purse is short the price turns red, Confirm greys, and the cursor moves off
 * it.
 */
#ifndef MS_SRC_FRONTEND_SCREENS_FAMILIAR_CUBE_PANEL_H_
#define MS_SRC_FRONTEND_SCREENS_FAMILIAR_CUBE_PANEL_H_

#include <cstdint>
#include <optional>
#include <string>

#include "ftxui/component/event.hpp"
#include "ftxui/dom/elements.hpp"
#include "src/frontend/widgets/chrome.h"
#include "src/frontend/widgets/prompts/reroll_prompt.h"
#include "src/protos/familiar.pb.h"

namespace ms {

// The card's name, which is the cube's on the shelf and the dialog's title.
inline constexpr char kFamiliarCubeName[] = "Red Familiar Card";

class FamiliarCubePanel {
 public:
  // The familiar the card would go into and the purse that pays for it.
  // Called every frame, so a reroll's lines and smaller purse arrive here.
  void SetFamiliar(const Familiar* familiar, int64_t meso);
  // Question closed. Call when the screen opens.
  void Reset();
  // The shelf. `focused` highlights the title; it is off while the card beside
  // it has the arrows.
  ftxui::Element Render(bool focused) const;
  // The question, for the caller to centre over the whole screen.
  ftxui::Element RenderConfirm() const;
  bool IsConfirming() const {
    return prompt_.open();
  }
  // Enter opens the question; inside it, Confirm is kReroll and Cancel
  // kClosed. Escape outside the question is the caller's.
  RerollAction OnEvent(ftxui::Event event);
  void SetRunningCombatPower(RunningCombatPower power) {
    running_ = power;
  }
  // The familiar when the question opened, while it is open, and whether a
  // roll has been bought since.
  const Familiar* opened_with() const;
  bool rolled() const {
    return rolled_;
  }

 private:
  bool Affordable() const;

  const Familiar* familiar_ = nullptr;
  int64_t meso_ = 0;
  RunningCombatPower running_;
  std::optional<Familiar> opened_with_;
  bool rolled_ = false;
  RerollPrompt prompt_;
};

}  // namespace ms

#endif  // MS_SRC_FRONTEND_SCREENS_FAMILIAR_CUBE_PANEL_H_
