#include "analysis/progression/gear_reached.h"

#include <map>
#include <string>
#include <utility>
#include <vector>

#include "absl/strings/str_cat.h"
#include "analysis/plan/cube_plan.h"
#include "analysis/progression/climb_record.h"
#include "analysis/progression/potentials.h"
#include "analysis/sim_gear.h"
#include "src/character/account/familiar.h"
#include "src/character/character.h"
#include "src/character/stat_preset.h"
#include "src/game_state.h"
#include "src/item/equip_instance.h"
#include "src/item/item.h"
#include "src/item/upgrade/potential.h"
#include "src/protos/equip.pb.h"
#include "src/protos/equip_set.pb.h"
#include "src/protos/familiar.pb.h"

namespace ms {

int PiecesWorn(const GameState& state, const std::string& key) {
  std::map<std::string, EquipSet>::const_iterator it =
      state.character.equip_sets().find(key);
  if (it == state.character.equip_sets().end()) {
    return 0;
  }
  return state.character.PiecesWornOf(it->second);
}

int SetSize(const GameState& state, const std::string& key) {
  std::map<std::string, EquipSet>::const_iterator it =
      state.character.equip_sets().find(key);
  return it == state.character.equip_sets().end()
             ? 0
             : it->second.complete_pieces();
}

std::pair<int, int> WeaponUpgrades(const GameState& state) {
  WornGear::const_iterator it =
      state.character.equipped().find(EQUIP_SLOT_PRIMARY_WEAPON);
  if (it == state.character.equipped().end()) {
    return {-1, -1};
  }
  return {it->second->stars(),
          it->second->equip_state().remaining_upgrade_slots()};
}

std::string FamiliarsSummoned(const CharacterInstance& character) {
  const FamiliarBook& book = character.familiars();
  std::string text =
      "Bond " + std::to_string(FamiliarSkillLevel(TotalFamiliarLevels(book)));
  for (const std::string& name : character.summoned_familiars(
           character.SlotFor(PresetKind::kFamiliars, Activity::kBossing))) {
    text += (text.find(';') == std::string::npos ? "; " : ", ") + name + " L" +
            std::to_string(FamiliarLevel(book, name));
    if (const Familiar* familiar = FindFamiliar(book, name)) {
      for (const FamiliarLine& line : familiar->lines()) {
        // The enum's name less its 19-letter FAMILIAR_LINE_TYPE_ prefix.
        text += " " + FamiliarLineType_Name(line.type()).substr(19);
      }
    }
  }
  return text;
}

std::string SkillRingsWorn(const CharacterInstance& character) {
  std::string rings;
  for (const std::pair<const EquipSlot, const EquipInstance*>& worn :
       character.equipped(kBossGear)) {
    if (worn.second->prototype().has_equipment_skill()) {
      rings += (rings.empty() ? "" : ", ") + worn.second->name();
    }
  }
  return rings.empty() ? "none" : rings;
}

std::string WornNames(const GameState& state) {
  std::string worn;
  for (StatPreset gear : {kFarmGear, kBossGear}) {
    for (const std::pair<const EquipSlot, const EquipInstance*>& item :
         state.character.equipped(gear)) {
      absl::StrAppend(&worn, item.second->name(), "\n");
    }
  }
  return worn;
}

std::string LineText(const PotentialLine& line, int item_level) {
  return absl::StrCat(PotentialLineValue(line.type(), line.rank(), item_level),
                      " ",
                      WithoutPrefix(PotentialLineType_Name(line.type()),
                                    "POTENTIAL_LINE_TYPE_"));
}

std::vector<PotentialRow> PotentialsWorn(const GameState& state) {
  std::vector<PotentialRow> rows;
  for (const std::pair<const EquipSlot, const EquipInstance*>& entry :
       state.character.equipped()) {
    if (!entry.second->CanCube()) {
      continue;
    }
    const EquipInstance& item = *entry.second;
    int level = item.prototype().required_level();
    PotentialRow row;
    row.slot = WithoutPrefix(EquipSlot_Name(entry.first), "EQUIP_SLOT_");
    row.item = item.prototype().name();
    row.rank = item.potential().rank();
    row.replaceable = Replaceable(state, entry.first);
    for (const PotentialLine& line : item.potential().lines()) {
      row.lines.push_back(LineText(line, level));
    }
    rows.push_back(row);
  }
  return rows;
}

GearReached ReachedOnGear(const GameState& state) {
  GearReached reached;
  for (const std::pair<const EquipSlot, const EquipInstance*>& entry :
       state.character.equipped()) {
    const EquipInstance& item = *entry.second;
    bool takes_star =
        Supports(item.prototype(), UPGRADE_STAR_FORCE) && item.max_stars() > 0;
    bool takes_scroll = TakesUpgradeSlots(item.prototype());
    if (!takes_scroll && !takes_star) {
      continue;  // an off-hand or pocket item, which takes neither
    }
    ++reached.pieces;
    reached.stars += item.stars();
    if (item.equip_state().remaining_upgrade_slots() == 0) {
      ++reached.scrolled;
    }
  }
  return reached;
}

}  // namespace ms
