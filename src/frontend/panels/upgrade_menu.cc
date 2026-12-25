#include "src/frontend/panels/upgrade_menu.h"

#include <map>
#include <string>

#include "src/account.h"
#include "src/character/character.h"
#include "src/character/progression.h"
#include "src/frontend/screens/upgrade/scroll_panel.h"
#include "src/frontend/types.h"
#include "src/frontend/widgets/lists/item_menu.h"
#include "src/item/equip_instance.h"
#include "src/item/ring_box.h"
#include "src/protos/equip.pb.h"
#include "src/protos/item.pb.h"

namespace ms {

void HideLockedUpgrades(ItemMenu& menu, const UpgradeMenuEntries& entries,
                        const CharacterInstance& character,
                        const AccountInstance& account) {
  if (!Unlocked(Feature::kScrolling, character, account)) {
    menu.Hide(entries.scroll);
  }
  if (!Unlocked(Feature::kStarForce, character, account)) {
    menu.Hide(entries.star_force);
  }
  if (!Unlocked(Feature::kPotential, character, account)) {
    menu.Hide(entries.cube);
  }
  if (!Unlocked(Feature::kFlame, character, account)) {
    menu.Hide(entries.flame);
  }
  if (!Unlocked(Feature::kSoul, character, account)) {
    menu.Hide(entries.soul);
  }
}

void HideAllUpgrades(ItemMenu& menu, const UpgradeMenuEntries& entries) {
  menu.Hide(entries.scroll);
  menu.Hide(entries.star_force);
  menu.Hide(entries.cube);
  menu.Hide(entries.flame);
  menu.Hide(entries.hammer);
  menu.Hide(entries.soul);
  menu.Hide(entries.polish);
}

void ApplyItemUpgradeAvailability(
    ItemMenu& menu, const UpgradeMenuEntries& entries,
    const CharacterInstance& character, const EquipInstance& item,
    const std::map<std::string, ItemPrototype>* items) {
  if (!Supports(item.prototype(), UPGRADE_SCROLL)) {
    menu.Hide(entries.scroll);
  }
  if (!item.CanCube()) {
    menu.Hide(entries.cube);
  }
  if (!item.CanFlame()) {
    menu.Hide(entries.flame);
  }
  if (!item.CanTakeSoul()) {
    menu.Hide(entries.soul);
  }
  const ItemPrototype* stone =
      items == nullptr ? nullptr : GrindstoneFor(item.prototype(), *items);
  if (stone == nullptr) {
    menu.Hide(entries.polish);
  } else if (character.CountItem(*stone) < 1) {
    menu.Disable(entries.polish);
  }
  if (!item.prototype().has_exceptional()) {
    menu.Hide(entries.hammer);
  } else if (item.equip_state().exceptional_stages() >=
             item.prototype().exceptional().limit()) {
    menu.Disable(entries.hammer);
  }
  if (!Supports(item.prototype(), UPGRADE_STAR_FORCE)) {
    menu.Hide(entries.star_force);
  } else if (!item.CanStarForce()) {
    // Grey rather than hidden: stars unlock after scroll slots are used.
    menu.Disable(entries.star_force);
  }
}

void HighlightUpgradeTrail(ItemMenu& menu, const UpgradeMenuEntries& entries,
                           const CharacterInstance& character,
                           const AccountInstance& account) {
  if (LeadToAction(Feature::kScrolling, character, account)) {
    menu.Highlight(entries.scroll);
  }
  if (LeadToAction(Feature::kStarForce, character, account)) {
    menu.Highlight(entries.star_force);
  }
  if (LeadToCubeMenu(character, account)) {
    menu.Highlight(entries.cube);
  }
  if (LeadToAction(Feature::kFlame, character, account)) {
    menu.Highlight(entries.flame);
  }
  if (LeadToAction(Feature::kSoul, character, account)) {
    menu.Highlight(entries.soul);
  }
}

Screen ChooseUpgradeMenuEntry(int selected, const UpgradeMenuEntries& entries,
                              const EquipPrototype& proto,
                              const CharacterInstance& character,
                              AccountInstance& account,
                              ScrollPanel& scroll_panel) {
  if (selected == entries.scroll) {
    // Recorded even when no scroll matches: pressing the entry ends the trail.
    FollowedToAction(Feature::kScrolling, account);
    return scroll_panel.SetFilterForPrototype(proto) ? kScrollSelect : kMain;
  }
  if (selected == entries.star_force) {
    FollowedToAction(Feature::kStarForce, account);
    return kStarForce;
  }
  if (selected == entries.cube) {
    FollowedToCubeMenu(character, account);
    return kCubing;
  }
  if (selected == entries.flame) {
    FollowedToAction(Feature::kFlame, account);
    return kFlaming;
  }
  if (selected == entries.polish) {
    return kPolish;
  }
  if (selected == entries.hammer) {
    return kHammer;
  }
  if (selected == entries.soul) {
    FollowedToAction(Feature::kSoul, account);
    return kSouling;
  }
  return kMain;
}

}  // namespace ms
