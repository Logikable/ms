/* The Enhance HEXA Stat panel: the node's card, the Fragments held and the
 * next level's price, then [Enhance] and [Cancel]. Every [Enhance] asks
 * "Enhance a random stat?" in a prompt laid over the panel.
 *
 * The stat the last enhance raised is drawn gold for four seconds, or until
 * the next key, as the level-up card's gold is. The panel spends nothing: the
 * caller enhances on kEnhance and says which stat rose with Light().
 */
#ifndef MS_SRC_FRONTEND_SCREENS_HEXA_HEXA_STAT_ENHANCE_PANEL_H_
#define MS_SRC_FRONTEND_SCREENS_HEXA_HEXA_STAT_ENHANCE_PANEL_H_

#include <cstdint>
#include <optional>

#include "ftxui/component/event.hpp"
#include "ftxui/dom/elements.hpp"
#include "src/character/matrix/hexa_stat.h"
#include "src/frontend/widgets/prompts/confirm_prompt.h"
#include "src/protos/character.pb.h"

namespace ms {

// The stat `after` has one level more of than `before`, for Light(). Empty
// when no level was added.
std::optional<HexaStatSlot> HexaStatRaised(const HexaStatNode& before,
                                           const HexaStatNode& after);

class HexaStatEnhancePanel {
 public:
  enum class Result { kPending, kEnhance, kCancel };

  // The cursor on [Enhance], nothing gold, the prompt closed.
  void Open();

  // `can_enhance` is whether the node has room and the Fragments cover its
  // price; without it [Enhance] is grey and the cursor sits on [Cancel].
  // Every key but the ticker's clears the gold. kEnhance only from the
  // prompt's [Confirm].
  Result OnEvent(const ftxui::Event& event, bool can_enhance);

  void Light(HexaStatSlot slot);
  // Runs the gold's four seconds down.
  void Advance(double seconds);
  std::optional<HexaStatSlot> lit() const {
    return lit_;
  }
  bool confirm_open() const {
    return confirm_.open();
  }

  // Node `index` holding `fragments`, named for a job whose primary stat is
  // `main_stat`.
  ftxui::Element Render(int index, const HexaStatNode& node,
                        StatField main_stat, int64_t fragments) const;
  // The question and the price, for an Overlay while confirm_open().
  ftxui::Element RenderPrompt(const HexaStatNode& node) const;

 private:
  ConfirmPrompt confirm_;
  bool cancel_focused_ = false;
  std::optional<HexaStatSlot> lit_;
  double lit_seconds_ = 0.0;
};

}  // namespace ms

#endif  // MS_SRC_FRONTEND_SCREENS_HEXA_HEXA_STAT_ENHANCE_PANEL_H_
