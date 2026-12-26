#include "analysis/progression/potentials.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "absl/flags/flag.h"
#include "absl/log/log.h"
#include "absl/strings/match.h"
#include "absl/strings/numbers.h"
#include "analysis/plan/cube_plan.h"
#include "analysis/plan/flame_plan.h"
#include "analysis/progression/climb_record.h"
#include "analysis/progression/flags.h"
#include "analysis/sim_checkpoint.pb.h"
#include "analysis/sim_gear.h"
#include "analysis/yardstick.h"
#include "src/character/account/familiar.h"
#include "src/character/account/legion.h"
#include "src/character/account/link.h"
#include "src/character/character.h"
#include "src/character/force/symbol.h"
#include "src/character/inner_ability.h"
#include "src/character/matrix/hyper_stats.h"
#include "src/character/stat_preset.h"
#include "src/game_state.h"
#include "src/item/equip_instance.h"
#include "src/item/upgrade/flame.h"
#include "src/item/upgrade/potential.h"
#include "src/protos/character.pb.h"
#include "src/protos/equip.pb.h"
#include "src/protos/equip_set.pb.h"
#include "src/protos/mob.pb.h"
#include "src/protos/scroll.pb.h"
#include "src/protos/skill.pb.h"

namespace ms {

std::vector<int> PotentialLevels() {
  std::vector<int> levels;
  for (const std::string& text : absl::GetFlag(FLAGS_potential_levels)) {
    int level = 0;
    if (absl::SimpleAtoi(text, &level)) {
      levels.push_back(level);
    } else {
      LOG(WARNING) << "not a level in --potential_levels: " << text;
    }
  }
  std::sort(levels.begin(), levels.end());
  return levels;
}

std::string WithoutPrefix(const std::string& name, const std::string& prefix) {
  return name.rfind(prefix, 0) == 0 ? name.substr(prefix.size()) : name;
}

namespace {

// The set `proto` counts toward, by its short name, or "" for none.
std::string SetLabelOf(const GameState& state, const EquipPrototype& proto) {
  for (const std::pair<const std::string, EquipSet>& entry :
       state.character.equip_sets()) {
    for (const EquipSetMember& member : entry.second.members()) {
      bool named = member.has_family() && member.family() == proto.set_family();
      for (const std::string& name : member.items().name()) {
        named = named || name == proto.name();
      }
      if (!named) {
        continue;
      }
      std::string label = WithoutPrefix(EquipSetName_Name(entry.second.name()),
                                        "EQUIP_SET_NAME_");
      for (const char* line : {"_WARRIOR", "_BOWMAN", "_MAGICIAN", "_THIEF"}) {
        if (absl::EndsWith(label, line)) {
          label.resize(label.size() - std::strlen(line));
        }
      }
      static const std::map<std::string, std::string>* const kShort =
          new std::map<std::string, std::string>{
              {"FROZEN", "Frozen"},        {"BOSS_ACCESSORY", "BossAcc"},
              {"ROOT_ABYSS", "CRA"},       {"ABSOLAB", "Abso"},
              {"DAWN_BOSS", "Dawn"},       {"ARCANE_UMBRA", "Arcane"},
              {"PITCHED_BOSS", "Pitched"}, {"ETERNAL", "Eternal"},
              {"ANTIQUE_TOTEM", "Totem"}};
      std::map<std::string, std::string>::const_iterator it =
          kShort->find(label);
      return it == kShort->end() ? label : it->second;
    }
  }
  return "";
}

// Whether a flame line of `stat` grants `field`; the paired lines grant both.
bool FlameGrants(FlameStat stat, StatField field) {
  switch (stat) {
    case FLAME_STAT_STR:
      return field == STAT_FIELD_STR;
    case FLAME_STAT_DEX:
      return field == STAT_FIELD_DEX;
    case FLAME_STAT_INT:
      return field == STAT_FIELD_INT;
    case FLAME_STAT_LUK:
      return field == STAT_FIELD_LUK;
    case FLAME_STAT_STR_DEX:
      return field == STAT_FIELD_STR || field == STAT_FIELD_DEX;
    case FLAME_STAT_STR_INT:
      return field == STAT_FIELD_STR || field == STAT_FIELD_INT;
    case FLAME_STAT_STR_LUK:
      return field == STAT_FIELD_STR || field == STAT_FIELD_LUK;
    case FLAME_STAT_DEX_INT:
      return field == STAT_FIELD_DEX || field == STAT_FIELD_INT;
    case FLAME_STAT_DEX_LUK:
      return field == STAT_FIELD_DEX || field == STAT_FIELD_LUK;
    case FLAME_STAT_INT_LUK:
      return field == STAT_FIELD_INT || field == STAT_FIELD_LUK;
    default:
      return false;
  }
}

// Flame score weighted by the character's current marginal damage ratios
// (`weights`, each per +1 main stat). Boss and Damage lines stay out, as in
// the usual score. Report-only; never feeds a decision.
int FlameScoreOf(const EquipPrototype& proto, const FlameLines& flame, Job job,
                 const FlameWeights& weights) {
  const StatField main = PrimaryStatField(job);
  const StatField secondary = SecondaryStatField(job);
  const FlameStat attack =
      main == STAT_FIELD_INT ? FLAME_STAT_MAGIC_ATTACK : FLAME_STAT_ATTACK;
  double score = 0.0;
  for (const FlameLine& line : flame) {
    const int value = FlameLineValue(line, proto);
    if (FlameGrants(line.stat(), main)) {
      score += value;
    }
    if (FlameGrants(line.stat(), secondary)) {
      score += value * weights.secondary;
    }
    if (line.stat() == attack) {
      score += value * weights.attack;
    }
    if (line.stat() == FLAME_STAT_ALL_STAT) {
      score += value * weights.all_stat;
    }
  }
  return static_cast<int>(std::lround(score));
}

// A potential's %main stat (All Stats counting), or its %ATT (%MATT for a
// mage) on weaponry, on either track.
int StatPercentOf(const Potential& potential, EquipSlot slot, int item_level,
                  Job job) {
  const StatField main = PrimaryStatField(job);
  std::set<PotentialLineType> counted;
  if (PotentialGroupOf(slot) == PotentialGroup::kWeaponry) {
    counted = {main == STAT_FIELD_INT ? POTENTIAL_LINE_TYPE_MAGIC_ATTACK_PCT
                                      : POTENTIAL_LINE_TYPE_ATTACK_PCT};
  } else {
    counted = {POTENTIAL_LINE_TYPE_ALL_STATS_PCT,
               POTENTIAL_LINE_TYPE_BONUS_ALL_STATS_PCT};
    switch (main) {
      case STAT_FIELD_STR:
        counted.insert(
            {POTENTIAL_LINE_TYPE_STR_PCT, POTENTIAL_LINE_TYPE_BONUS_STR_PCT});
        break;
      case STAT_FIELD_DEX:
        counted.insert(
            {POTENTIAL_LINE_TYPE_DEX_PCT, POTENTIAL_LINE_TYPE_BONUS_DEX_PCT});
        break;
      case STAT_FIELD_INT:
        counted.insert(
            {POTENTIAL_LINE_TYPE_INT_PCT, POTENTIAL_LINE_TYPE_BONUS_INT_PCT});
        break;
      case STAT_FIELD_LUK:
        counted.insert(
            {POTENTIAL_LINE_TYPE_LUK_PCT, POTENTIAL_LINE_TYPE_BONUS_LUK_PCT});
        break;
      default:
        break;
    }
  }
  int percent = 0;
  for (const PotentialLine& line : potential.lines()) {
    if (counted.count(line.type()) > 0) {
      percent += PotentialLineValue(line.type(), line.rank(), item_level);
    }
  }
  return percent;
}

// Appends what `item`, worn in `at`, holds on both tracks, and its stars.
void AddSlotPotential(const GameState& held, EquipSlot at,
                      const EquipInstance& item, bool farm,
                      const FlameWeights& weights, CheckpointPotentials& now) {
  CheckpointSlotPotential& slot = *now.add_slots();
  slot.set_slot(at);
  slot.set_plain(!item.CanCube() && item.max_stars() == 0);
  slot.set_farm(farm);
  slot.set_item(item.prototype().name());
  slot.set_item_level(item.prototype().required_level());
  *slot.mutable_main() = item.equip_state().main_potential();
  *slot.mutable_bonus() = item.equip_state().bonus_potential();
  slot.set_stars(item.stars());
  if (IsSymbol(item.prototype())) {
    slot.set_symbol_level(SymbolLevel(item.equip_state()));
  }
  *slot.mutable_flame() = item.equip_state().flame();
  const Equip& state = item.equip_state();
  slot.set_scroll_successes(state.scroll_successes());
  slot.set_scroll_attack(std::max(state.scroll_stats().attack(),
                                  state.scroll_stats().magic_attack()));
  slot.set_open_slots(state.remaining_upgrade_slots());
  const Job job = held.character.proto().job();
  slot.set_set(SetLabelOf(held, item.prototype()));
  // A weapon's flame is read by its ATT tier, which the score would swamp.
  if (PotentialGroupOf(at) != PotentialGroup::kWeaponry) {
    slot.set_flame_score(
        FlameScoreOf(item.prototype(), state.flame(), job, weights));
  }
  slot.set_main_percent(StatPercentOf(state.main_potential(), at,
                                      item.prototype().required_level(), job));
  slot.set_bonus_percent(StatPercentOf(state.bonus_potential(), at,
                                       item.prototype().required_level(), job));
}

}  // namespace

CheckpointPotentials PotentialsNow(const GameState& state, int level,
                                   double seconds) {
  CheckpointPotentials now;
  now.set_level(level);
  now.set_seconds(seconds);
  // 0-PDR same-level stand-in with a single 100% swing: every target and skill
  // multiplier cancels in FlameWeightsFor's ratios, so this stays positive even
  // below a boss's defence wall and touches no shopper state.
  Yardstick probe;
  probe.target.set_level(state.character.proto().level());
  probe.strands.push_back({/*swing=*/nullptr, /*level=*/0, /*per_second=*/1.0});
  const FlameWeights weights =
      FlameWeightsFor(state, CubeBasisFor(state, probe));
  now.set_flame_secondary_weight(weights.secondary);
  now.set_flame_attack_weight(weights.attack);
  now.set_flame_all_stat_weight(weights.all_stat);
  for (StatPreset gear : {kBossGear, kFarmGear}) {
    const bool farm = gear == kFarmGear;
    for (const std::pair<const EquipSlot, const EquipInstance*>& entry :
         state.character.equipped(gear)) {
      const bool plain =
          !entry.second->CanCube() && entry.second->max_stars() == 0;
      if (farm && (plain || state.character.WornAt(kBossGear, entry.first) ==
                                entry.second)) {
        continue;
      }
      AddSlotPotential(state, entry.first, *entry.second, farm, weights, now);
    }
  }
  const CharacterInstance& character = state.character;
  for (const std::pair<const std::string, Skill>& entry :
       state.catalogs.skills()) {
    if (entry.second.v_node() != V_NODE_KIND_UNSPECIFIED &&
        character.skill_level(entry.second) > 0) {
      (*now.mutable_v_nodes())[entry.first] =
          character.skill_level(entry.second);
    }
    if (entry.second.hexa_node() != HEXA_NODE_KIND_UNSPECIFIED &&
        character.skill_level(entry.second) > 0) {
      (*now.mutable_hexa_nodes())[entry.first] =
          character.skill_level(entry.second);
    }
  }
  *now.mutable_hexa_stats() = character.hexa_stats();
  for (const std::pair<const Job, int>& line :
       character.link_tally().best_by_line()) {
    (*now.mutable_link_lines())[line.first] = line.second;
  }
  now.set_noblesse_sp(character.noblesse_sp_earned());
  *now.mutable_familiars() = state.character.familiars();
  now.mutable_familiars()->clear_exp();
  for (const std::string& name :
       PresetOf(character.proto().summoned_familiars(),
                AutoswapSlotFor(Activity::kBossing))
           .names()) {
    now.add_bossing_familiars(name);
  }
  for (const std::pair<const std::string, Scroll>& entry :
       state.catalogs.scrolls()) {
    const std::string& item = entry.second.paid_with();
    if (!item.empty()) {
      (*now.mutable_scroll_items_held())[item] = character.CountItem(item);
    }
  }
  now.set_ability_farming(
      character.ability(AutoswapSlotFor(Activity::kFarming)).rank());
  now.set_ability_bossing(
      character.ability(AutoswapSlotFor(Activity::kBossing)).rank());
  return now;
}

void NotePotentials(const GameState& state, int level, double seconds,
                    Climb& climb) {
  for (int wanted : PotentialLevels()) {
    if (level < wanted) {
      break;
    }
    bool taken = false;
    for (const CheckpointPotentials& held : climb.potentials_at) {
      taken = taken || (!held.end() && held.level() == wanted);
    }
    if (!taken) {
      climb.potentials_at.push_back(PotentialsNow(state, wanted, seconds));
    }
  }
}

}  // namespace ms
