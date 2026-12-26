#include "src/embedded_catalogs.h"

#include <utility>

#include "src/build_config.h"
#include "src/embedded_data.h"
#include "src/proto_loader.h"
#include "src/protos/bis.pb.h"
#include "src/protos/boss.pb.h"
#include "src/protos/equip.pb.h"
#include "src/protos/equip_set.pb.h"
#include "src/protos/item.pb.h"
#include "src/protos/map.pb.h"
#include "src/protos/mob.pb.h"
#include "src/protos/scroll.pb.h"
#include "src/protos/skill.pb.h"

namespace ms {

const Catalogs& EmbeddedCatalogs() {
  static const Catalogs kCatalogs = []() {
    RawCatalogs raw;
    raw.equips = LoadTextProtoMap<EquipPrototype>(EmbeddedEquips());
    raw.scrolls = LoadTextProtoMap<Scroll>(EmbeddedScrolls());
    raw.items = LoadTextProtoMap<ItemPrototype>(EmbeddedItems());
    raw.mobs = LoadTextProtoMap<Mob>(EmbeddedMobs());
    raw.maps = LoadTextProtoMap<MapData>(EmbeddedMaps());
    raw.skills = LoadTextProtoMap<Skill>(EmbeddedSkills());
    raw.equip_sets = LoadTextProtoMap<EquipSet>(EmbeddedSets());
    raw.bosses = LoadTextProtoMap<Boss>(EmbeddedBosses());
    if (!kWebBuild) {
      for (auto& [job, table] : LoadTextProtoMap<BisTable>(EmbeddedBis())) {
        raw.bis_tables.push_back(std::move(table));
      }
    }
    return Catalogs::Finalize(std::move(raw));
  }();
  return kCatalogs;
}

}  // namespace ms
