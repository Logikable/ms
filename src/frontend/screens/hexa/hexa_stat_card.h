/* The HEXA Stat card, from Inspect on a HEXA tab node: the node's
 * numeral in the title, then its main stat and two additional ones, each with
 * its amount, the chance the next enhance raises it, its level, and a bar
 * under it filled to that level. Read-only.
 *
 * HexaStatTable is the card without its window and button, for the Enhance
 * panel to build on.
 */
#ifndef MS_SRC_FRONTEND_SCREENS_HEXA_HEXA_STAT_CARD_H_
#define MS_SRC_FRONTEND_SCREENS_HEXA_HEXA_STAT_CARD_H_

#include <optional>
#include <string>

#include "ftxui/dom/elements.hpp"
#include "src/character/matrix/hexa_stat.h"
#include "src/protos/character.pb.h"

namespace ms {

// The window title for node `index` (0 for the first): " HEXA Stat II ".
std::string HexaStatTitle(int index);

// The heading, then each stat's row and bar, named for a job whose primary
// stat is `main_stat`. `lit` draws that stat's row gold: the one the last
// enhance raised.
ftxui::Element HexaStatTable(const HexaStatNode& node, StatField main_stat,
                             std::optional<HexaStatSlot> lit = std::nullopt);

// Node `index` (0 for the first).
ftxui::Element HexaStatCard(int index, const HexaStatNode& node,
                            StatField main_stat);

}  // namespace ms

#endif  // MS_SRC_FRONTEND_SCREENS_HEXA_HEXA_STAT_CARD_H_
