/* Shop stock derived directly from item/equip catalog prices (meso or tokens,
 * never both). Callers handle job filtering.
 */
#ifndef MS_SRC_ITEM_SHOP_H_
#define MS_SRC_ITEM_SHOP_H_

#include <map>
#include <string>
#include <vector>

#include "src/protos/equip.pb.h"
#include "src/protos/item.pb.h"

namespace ms {

enum Payment { kPaidInMeso, kPaidInTokens };

// Weapons and projectiles, ordered by level, weapon type, price, name.
std::vector<std::string> ShopWeaponStock(
    const std::map<std::string, EquipPrototype>& equips, Payment payment);

// Non-weapon, non-pet equips (secondaries, armor, accessories).
std::vector<std::string> ShopEquipStock(
    const std::map<std::string, EquipPrototype>& equips, Payment payment);

// Pets ordered by shelf_order (meso only).
std::vector<std::string> ShopPetStock(
    const std::map<std::string, EquipPrototype>& equips);

// True for matching weapons/ammo or non-weapons; empty `weapons` fits all.
bool FitsWeapons(const EquipPrototype& proto,
                 const std::vector<EquipType>& weapons);

// Meso-priced stackables ordered by price, name.
std::vector<std::string> ShopEtcStock(
    const std::map<std::string, ItemPrototype>& items);

// Token cost for `token` (file stem), or 0 if not accepted.
int TokenPriceIn(const EquipPrototype& proto, const std::string& token);

bool BoxHolds(const ItemPrototype& box, const EquipPrototype& pick);
std::vector<std::string> BoxStock(
    const ItemPrototype& box,
    const std::map<std::string, EquipPrototype>& equips);

}  // namespace ms

#endif  // MS_SRC_ITEM_SHOP_H_
