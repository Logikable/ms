/* HammerPanel draws the Exceptional Enhancement screen for one item, laid out
 * like Star Force: the item's name, "⚒ +0 → ⚒ +1", what the stage adds, the
 * odds, the hammers and meso held and the attempt's cost, and an [Enhance] /
 * [Cancel] row with the same confirm bar. One hammer an attempt: GMS's second
 * hammer doubles both chance and price, which saves nothing.
 */
#ifndef MS_SRC_FRONTEND_SCREENS_UPGRADE_HAMMER_PANEL_H_
#define MS_SRC_FRONTEND_SCREENS_UPGRADE_HAMMER_PANEL_H_

#include <cstdint>

#include "ftxui/component/event.hpp"
#include "ftxui/dom/elements.hpp"
#include "src/frontend/types.h"
#include "src/frontend/widgets/prompts/confirm_prompt.h"
#include "src/item/equip_instance.h"

namespace ms {

// The mark for an Exceptional Enhancement stage, where Star Force has ★.
inline constexpr char kHammerMark[] = "⚒";

class HammerPanel {
 public:
  void SetItem(const EquipInstance* item, int64_t meso, int64_t hammers);
  ftxui::Element Render() const;
  ftxui::Element RenderResult(const HammerResult& r) const;
  // As StarForcePanel::OnEvent.
  ConfirmChoice OnEvent(ftxui::Event event);
  void ResetConfirm();
  bool IsConfirming() const {
    return confirm_.open();
  }

 private:
  int Stage() const;
  bool AtLimit() const;
  int64_t Cost() const;
  // A hammer in hand and the meso for the attempt.
  bool Affordable() const;
  bool OnCancel() const;

  const EquipInstance* item_ = nullptr;
  int64_t meso_ = 0;
  int64_t hammers_ = 0;
  ConfirmPrompt confirm_;
  bool cancel_selected_ = false;
};

}  // namespace ms

#endif  // MS_SRC_FRONTEND_SCREENS_UPGRADE_HAMMER_PANEL_H_
