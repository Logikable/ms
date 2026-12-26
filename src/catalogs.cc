#include "src/catalogs.h"

#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "src/item/item.h"
#include "src/item/upgrade/soul.h"

namespace ms {
namespace {

template <typename T>
const T& EmptyValue() {
  static const T kEmpty;
  return kEmpty;
}

template <typename T>
const T& DerefOrEmpty(const std::shared_ptr<const T>& ptr) {
  return ptr != nullptr ? *ptr : EmptyValue<T>();
}

template <typename T>
std::shared_ptr<const T> Share(T value) {
  if (value.empty()) {
    return nullptr;
  }
  return std::make_shared<const T>(std::move(value));
}

}  // namespace

Catalogs Catalogs::Finalize(RawCatalogs raw) {
  FillTokenShelves(raw.equips, raw.items);
  FillBowAttack(raw.equips);
  FillShardLevels(raw.bosses, raw.items);

  Catalogs built;
  built.equips_ = Share(std::move(raw.equips));
  built.scrolls_ = Share(std::move(raw.scrolls));
  built.items_ = Share(std::move(raw.items));
  built.mobs_ = Share(std::move(raw.mobs));
  built.maps_ = Share(std::move(raw.maps));
  built.skills_ = SkillCatalog::Build(std::move(raw.skills));
  built.equip_sets_ = Share(std::move(raw.equip_sets));
  built.bosses_ = Share(std::move(raw.bosses));
  built.bis_tables_ = Share(std::move(raw.bis_tables));
  if (built.equips_ != nullptr) {
    built.equips_by_name_ =
        Share(IndexByDisplayName(*built.equips_));
  }
  if (built.items_ != nullptr) {
    built.items_by_name_ =
        Share(IndexByDisplayName(*built.items_));
  }
  return built;
}

Catalogs Catalogs::WithoutBosses() const {
  Catalogs copy = *this;
  copy.bosses_.reset();
  return copy;
}

Catalogs Catalogs::WithEquips(
    std::map<std::string, EquipPrototype> equips) const {
  FillBowAttack(equips);
  Catalogs copy = *this;
  copy.equips_ = Share(std::move(equips));
  copy.equips_by_name_ = copy.equips_ != nullptr
                             ? Share(IndexByDisplayName(*copy.equips_))
                             : nullptr;
  return copy;
}

Catalogs Catalogs::WithScrolls(std::map<std::string, Scroll> scrolls) const {
  Catalogs copy = *this;
  copy.scrolls_ = Share(std::move(scrolls));
  return copy;
}

Catalogs Catalogs::WithItems(std::map<std::string, ItemPrototype> items) const {
  FillTokenShelves(equips(), items);
  FillShardLevels(bosses(), items);
  Catalogs copy = *this;
  copy.items_ = Share(std::move(items));
  copy.items_by_name_ = copy.items_ != nullptr
                            ? Share(IndexByDisplayName(*copy.items_))
                            : nullptr;
  return copy;
}

Catalogs Catalogs::WithMobs(std::map<std::string, Mob> mobs) const {
  Catalogs copy = *this;
  copy.mobs_ = Share(std::move(mobs));
  return copy;
}

Catalogs Catalogs::WithMaps(std::map<std::string, MapData> maps) const {
  Catalogs copy = *this;
  copy.maps_ = Share(std::move(maps));
  return copy;
}

Catalogs Catalogs::WithSkills(std::map<std::string, Skill> skills) const {
  Catalogs copy = *this;
  copy.skills_ = SkillCatalog::Build(std::move(skills));
  return copy;
}

Catalogs Catalogs::WithEquipSets(
    std::map<std::string, EquipSet> equip_sets) const {
  Catalogs copy = *this;
  copy.equip_sets_ = Share(std::move(equip_sets));
  return copy;
}

Catalogs Catalogs::WithBosses(std::map<std::string, Boss> bosses) const {
  Catalogs copy = *this;
  copy.bosses_ = Share(std::move(bosses));
  return copy;
}

Catalogs Catalogs::WithBisTables(std::vector<BisTable> bis_tables) const {
  Catalogs copy = *this;
  copy.bis_tables_ = Share(std::move(bis_tables));
  return copy;
}

const std::map<std::string, EquipPrototype>& Catalogs::equips() const {
  return DerefOrEmpty(equips_);
}

const std::map<std::string, Scroll>& Catalogs::scrolls() const {
  return DerefOrEmpty(scrolls_);
}

const std::map<std::string, ItemPrototype>& Catalogs::items() const {
  return DerefOrEmpty(items_);
}

const std::map<std::string, Mob>& Catalogs::mobs() const {
  return DerefOrEmpty(mobs_);
}

const std::map<std::string, MapData>& Catalogs::maps() const {
  return DerefOrEmpty(maps_);
}

const std::map<std::string, EquipSet>& Catalogs::equip_sets() const {
  return DerefOrEmpty(equip_sets_);
}

const std::map<std::string, Boss>& Catalogs::bosses() const {
  return DerefOrEmpty(bosses_);
}

const std::vector<BisTable>& Catalogs::bis_tables() const {
  return DerefOrEmpty(bis_tables_);
}

const std::map<std::string, const EquipPrototype*>& Catalogs::equips_by_name()
    const {
  return DerefOrEmpty(equips_by_name_);
}

const std::map<std::string, const ItemPrototype*>& Catalogs::items_by_name()
    const {
  return DerefOrEmpty(items_by_name_);
}

}  // namespace ms
