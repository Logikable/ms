/* Shared, immutable game catalogs with per-map copy-on-write ownership and
 * prebuilt display-name / skill indices.
 *
 * Each catalog map lives in its own shared_ptr<const ...> so mutating one map
 * via With* (for tests or one-off sims) never reallocates equips or items, and
 * copying Catalogs across GameStates or background workers does zero map
 * copies.
 */
#ifndef MS_SRC_CATALOGS_H_
#define MS_SRC_CATALOGS_H_

#include <map>
#include <memory>
#include <string>
#include <vector>

#include "src/protos/bis.pb.h"
#include "src/protos/boss.pb.h"
#include "src/protos/equip.pb.h"
#include "src/protos/equip_set.pb.h"
#include "src/protos/item.pb.h"
#include "src/protos/map.pb.h"
#include "src/protos/mob.pb.h"
#include "src/protos/scroll.pb.h"
#include "src/protos/skill.pb.h"
#include "src/skill_catalog.h"

namespace ms {

// Mutable input bundle consumed by Catalogs::Finalize().
struct RawCatalogs {
  std::map<std::string, EquipPrototype> equips;
  std::map<std::string, Scroll> scrolls;
  std::map<std::string, ItemPrototype> items;
  std::map<std::string, Mob> mobs;
  std::map<std::string, MapData> maps;
  std::map<std::string, Skill> skills;
  std::map<std::string, EquipSet> equip_sets;
  std::map<std::string, Boss> bosses;
  std::vector<BisTable> bis_tables;
};

class Catalogs {
 public:
  // Empty catalogs (zero heap allocation).
  Catalogs() = default;

  // Runs load-time catalog fills (FillTokenShelves, FillBowAttack,
  // FillShardLevels) and builds SkillCatalog plus display-name indices.
  static Catalogs Finalize(RawCatalogs raw);

  // Shares every map except an empty bosses map (used by ClimbAlt).
  Catalogs WithoutBosses() const;

  // Per-map copy-on-write builders. Mutating one map leaves all other shared
  // maps (including equips and items) untouched at the same addresses.
  Catalogs WithEquips(std::map<std::string, EquipPrototype> equips) const;
  Catalogs WithScrolls(std::map<std::string, Scroll> scrolls) const;
  Catalogs WithItems(std::map<std::string, ItemPrototype> items) const;
  Catalogs WithMobs(std::map<std::string, Mob> mobs) const;
  Catalogs WithMaps(std::map<std::string, MapData> maps) const;
  Catalogs WithSkills(std::map<std::string, Skill> skills) const;
  Catalogs WithEquipSets(std::map<std::string, EquipSet> equip_sets) const;
  Catalogs WithBosses(std::map<std::string, Boss> bosses) const;
  Catalogs WithBisTables(std::vector<BisTable> bis_tables) const;

  const std::map<std::string, EquipPrototype>& equips() const;
  const std::map<std::string, Scroll>& scrolls() const;
  const std::map<std::string, ItemPrototype>& items() const;
  const std::map<std::string, Mob>& mobs() const;
  const std::map<std::string, MapData>& maps() const;
  const SkillCatalog& skill_catalog() const {
    return skills_;
  }
  const std::map<std::string, Skill>& skills() const {
    return skills_.all();
  }
  const std::map<std::string, EquipSet>& equip_sets() const;
  const std::shared_ptr<const std::map<std::string, EquipSet>>& equip_sets_ptr()
      const {
    return equip_sets_;
  }
  const std::map<std::string, Boss>& bosses() const;
  const std::vector<BisTable>& bis_tables() const;
  const std::map<std::string, const EquipPrototype*>& equips_by_name() const;
  const std::map<std::string, const ItemPrototype*>& items_by_name() const;

 private:
  std::shared_ptr<const std::map<std::string, EquipPrototype>> equips_;
  std::shared_ptr<const std::map<std::string, Scroll>> scrolls_;
  std::shared_ptr<const std::map<std::string, ItemPrototype>> items_;
  std::shared_ptr<const std::map<std::string, Mob>> mobs_;
  std::shared_ptr<const std::map<std::string, MapData>> maps_;
  SkillCatalog skills_;
  std::shared_ptr<const std::map<std::string, EquipSet>> equip_sets_;
  std::shared_ptr<const std::map<std::string, Boss>> bosses_;
  std::shared_ptr<const std::vector<BisTable>> bis_tables_;
  std::shared_ptr<const std::map<std::string, const EquipPrototype*>>
      equips_by_name_;
  std::shared_ptr<const std::map<std::string, const ItemPrototype*>>
      items_by_name_;
};

}  // namespace ms

#endif  // MS_SRC_CATALOGS_H_
