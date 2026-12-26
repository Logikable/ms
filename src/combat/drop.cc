#include "src/combat/drop.h"

#include <map>
#include <string>
#include <utility>

#include "src/game_state.h"
#include "src/protos/equip.pb.h"
#include "src/protos/item.pb.h"
#include "src/protos/mob.pb.h"
#include "src/protos/scroll.pb.h"

namespace ms {

std::string DropName(const GameState& state, const MobDrop& drop) {
  if (drop.has_equip()) {
    std::map<std::string, EquipPrototype>::const_iterator it =
        state.catalogs.equips().find(drop.equip());
    return it == state.catalogs.equips().end() ? "" : it->second.name();
  }
  std::map<std::string, ItemPrototype>::const_iterator it =
      state.catalogs.items().find(drop.item());
  return it == state.catalogs.items().end() ? "" : it->second.name();
}

bool DropIsPrize(const GameState& state, const MobDrop& drop) {
  if (drop.has_equip()) {
    return true;
  }
  std::map<std::string, ItemPrototype>::const_iterator it =
      state.catalogs.items().find(drop.item());
  if (it == state.catalogs.items().end()) {
    return false;
  }
  if (it->second.kind() == ITEM_KIND_TOKEN ||
      it->second.opens_into_case() != ItemPrototype::OPENS_INTO_NOT_SET) {
    return true;
  }
  // By what the scroll spends, not by key: one Magical Scroll item pays for
  // two scroll rows, ATT and MATT, and neither shares its key.
  for (const std::pair<const std::string, Scroll>& entry :
       state.catalogs.scrolls()) {
    if (entry.second.paid_with() == it->second.name()) {
      return true;
    }
  }
  return false;
}

}  // namespace ms
