#ifndef MS_SRC_FRONTEND_PANELS_UPGRADE_MENU_H_
#define MS_SRC_FRONTEND_PANELS_UPGRADE_MENU_H_

#include <map>
#include <string>

#include "src/account.h"
#include "src/character/character.h"
#include "src/frontend/screens/upgrade/scroll_panel.h"
#include "src/frontend/types.h"
#include "src/frontend/widgets/lists/item_menu.h"
#include "src/item/equip_instance.h"
#include "src/protos/equip.pb.h"
#include "src/protos/item.pb.h"

namespace ms {

// Indices of the seven shared upgrade entries inside an ItemMenu.
struct UpgradeMenuEntries {
  int scroll;
  int star_force;
  int cube;
  int flame;
  int hammer;
  int soul;
  int polish;
};

void HideLockedUpgrades(ItemMenu& menu, const UpgradeMenuEntries& entries,
                        const CharacterInstance& character,
                        const AccountInstance& account);

void HideAllUpgrades(ItemMenu& menu, const UpgradeMenuEntries& entries);

// Hides upgrades `item` can never take and disables those temporarily blocked.
void ApplyItemUpgradeAvailability(
    ItemMenu& menu, const UpgradeMenuEntries& entries,
    const CharacterInstance& character, const EquipInstance& item,
    const std::map<std::string, ItemPrototype>* items);

// Highlights newly unlocked upgrades whose trail leads here.
void HighlightUpgradeTrail(ItemMenu& menu, const UpgradeMenuEntries& entries,
                           const CharacterInstance& character,
                           const AccountInstance& account);

// Records trail progress for `selected` and returns the screen it opens, or
// kMain if `selected` is not an upgrade entry (or no scroll matches `proto`).
Screen ChooseUpgradeMenuEntry(int selected, const UpgradeMenuEntries& entries,
                              const EquipPrototype& proto,
                              const CharacterInstance& character,
                              AccountInstance& account,
                              ScrollPanel& scroll_panel);

}  // namespace ms

#endif  // MS_SRC_FRONTEND_PANELS_UPGRADE_MENU_H_
