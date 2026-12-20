/* PolishPanel draws a grindstone polish of one Special Skill Ring, laid out
 * like Star Force: the ring's name, "Lv.4 → Lv.5", what its skill gains while
 * active, the chance of success, the stones and meso held and the attempt's
 * cost, and an [Enhance] / [Cancel] row with the same confirm bar. One stone
 * an attempt, unlike GMS: its chance and price per stone are the same however
 * many go in, so more at once saves nothing.
 */
#ifndef MS_SRC_FRONTEND_SCREENS_UPGRADE_POLISH_PANEL_H_
#define MS_SRC_FRONTEND_SCREENS_UPGRADE_POLISH_PANEL_H_

#include <cstdint>
#include <string>
#include <vector>

#include "ftxui/component/event.hpp"
#include "ftxui/dom/elements.hpp"
#include "src/frontend/types.h"
#include "src/frontend/widgets/prompts/confirm_prompt.h"
#include "src/item/equip_instance.h"
#include "src/protos/item.pb.h"
#include "src/protos/skill.pb.h"

namespace ms {

// What `skill` gains from `level` to the next while active, as label and value
// pairs: "ATT" "+17%", "Duration" "+5s".
std::vector<std::pair<std::string, std::string>> RingSkillGains(
    const Skill& skill, int level);

class PolishPanel {
 public:
  // `stone` is the grindstone that works on the ring, `skill` the skill it
  // grants; the panel draws nothing to buy without both.
  void SetItem(const EquipInstance* ring, const ItemPrototype* stone,
               const Skill* skill, int64_t meso, int64_t stones);
  ftxui::Element Render() const;
  ftxui::Element RenderResult(const PolishResult& r) const;
  // As StarForcePanel::OnEvent.
  ConfirmChoice OnEvent(ftxui::Event event);
  void ResetConfirm();
  bool IsConfirming() const {
    return confirm_.open();
  }

 private:
  int64_t Cost() const;
  bool Affordable() const;
  bool OnCancel() const;

  const EquipInstance* ring_ = nullptr;
  const ItemPrototype* stone_ = nullptr;
  const Skill* skill_ = nullptr;
  int64_t meso_ = 0;
  int64_t stones_ = 0;
  ConfirmPrompt confirm_;
  bool cancel_selected_ = false;
};

}  // namespace ms

#endif  // MS_SRC_FRONTEND_SCREENS_UPGRADE_POLISH_PANEL_H_
