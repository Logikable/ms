/* StarForcePanel draws the star force screen for one item: the item name, its
 * current stars, the stat gains, the odds and the cost of an attempt. At the
 * bottom is an [Enhance] / [Cancel] row: Enter on Enhance opens the inline
 * confirm bar, a second Enter confirms, and Enter on Cancel leaves. OnEvent
 * returns the ConfirmChoice every dialog returns.
 *
 * A player who can't afford the attempt isn't stopped at the confirm bar: the
 * price is red, [Enhance] is greyed and unreachable, and the cursor is already
 * on [Cancel].
 */
#ifndef MS_SRC_FRONTEND_SCREENS_STAR_FORCE_PANEL_H_
#define MS_SRC_FRONTEND_SCREENS_STAR_FORCE_PANEL_H_

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "ftxui/component/event.hpp"
#include "ftxui/dom/elements.hpp"
#include "src/frontend/types.h"
#include "src/frontend/widgets/prompts/confirm_prompt.h"
#include "src/item/equip_instance.h"

namespace ms {

// Centred two-column rows: labels left-aligned, values right-aligned.
std::vector<ftxui::Element> AlignedPairs(
    const std::vector<std::pair<std::string, std::string>>& pairs);

// One row per stat that grows from `before` to `after`.
std::vector<ftxui::Element> StatGainRows(const EquipStats& before,
                                         const EquipStats& after);

// Frames `rows` with an [Enhance]/[Cancel] footer and the reserved confirm bar
// below, keeping the inner width at least kConfirmButtonsWidth.
ftxui::Element EnhanceWindow(const std::string& title,
                             std::vector<ftxui::Element> rows,
                             const ActionConfirm& prompt, bool affordable);

// Result dialog for single-roll upgrades (Hammer, Polish).
ftxui::Element RollResultWindow(const std::string& equip_name,
                                RollOutcome outcome, const std::string& before,
                                const std::string& after);

class StarForcePanel {
 public:
  // The item together with the purse that pays for it, since the cost and the
  // money available are read together, and one without the other would show a
  // price nobody checked.
  void SetItem(const EquipInstance* item, int64_t meso);
  ftxui::Element Render() const;
  ftxui::Element RenderResult(const StarForceResult& r) const;
  // Enter presses the button or advances the confirm bar, Esc cancels the
  // confirm, and Left and Right switch buttons. kCancelled means [Cancel], on
  // which the caller closes the screen; the prompt's own Cancel returns
  // kPending.
  ConfirmChoice OnEvent(ftxui::Event event);
  void ResetConfirm();
  bool IsConfirming() const {
    return prompt_.open();
  }

 private:
  int64_t Cost() const;
  bool Affordable() const;

  const EquipInstance* item_ = nullptr;
  int64_t meso_ = 0;
  ActionConfirm prompt_;
};

}  // namespace ms

#endif  // MS_SRC_FRONTEND_SCREENS_STAR_FORCE_PANEL_H_
