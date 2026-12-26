#include "analysis/yardstick.h"

#include <algorithm>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "absl/strings/str_cat.h"
#include "analysis/exact.h"
#include "analysis/sim_boss.h"
#include "src/character/character_stats.h"
#include "src/character/progression.h"
#include "src/character/stat_preset.h"
#include "src/combat/encounter.h"
#include "src/combat/measure.h"
#include "src/protos/boss.pb.h"
#include "src/protos/character.pb.h"

namespace ms {
namespace {

// The monster a character with no target fight is ranked against: one of their
// own level, with no defence and no boss flag. The point is only that damage
// still orders the shelf.
Mob StandIn(int level) {
  Mob mob;
  mob.set_name("Yardstick");
  mob.set_level(level);
  return mob;
}

// `aim` when set, else AimedFight's pick.
bool AimOrDefault(const GameState& state, const Fight* aim, Fight* fight) {
  if (aim != nullptr) {
    *fight = *aim;
    return true;
  }
  return AimedFight(state, fight);
}

// Combat params for the target fight, and how many enemies are in it. Uses the
// boss when there is a target fight, not the map, since a boss uses the bossing
// preset, halves reach, and gets a different attack choice than a crowd.
CombatParams AimedParams(const GameState& state, const Fight* aim,
                         int* enemies) {
  Fight fight;
  CombatParams params;
  *enemies = 1;
  if (AimOrDefault(state, aim, &fight) &&
      state.catalogs.bosses().find(fight.first) !=
          state.catalogs.bosses().end()) {
    const BossDifficulty& difficulty =
        state.catalogs.bosses().at(fight.first).difficulties(fight.second);
    params = ComputeBossParams(
        state, fight.first, difficulty,
        BossObjectivePhase(state.catalogs.mobs(), difficulty));
  }
  if (params.active) {
    return params;
  }
  params = ComputeCombatParams(state);
  int crowd = 0;
  for (const CombatType& type : params.types) {
    crowd += type.simultaneous;
  }
  *enemies = std::max(1, crowd);
  return params;
}

// How long to play the fight, in MeasureFight's stretched clock: twice the
// slowest cooldown in the book, or the skill looks always up or never up.
// Capped (see CappedCycle), with the longer cooldowns cut to their share.
double ProfileWindow(const GameState& state) {
  constexpr double kFloorSeconds = 30.0;
  double cycle = 0.0;
  for (const std::pair<const std::string, Skill>& entry :
       state.catalogs.skills()) {
    if (state.character.HasBookFor(entry.second)) {
      cycle = std::max(cycle, entry.second.cooldown_seconds());
    }
  }
  return std::max(kFloorSeconds, 2.0 * CappedCycle(cycle)) *
         GameSpeedFactor(state.character.proto().level());
}

// Catalog entry for an AttackOption, found by name. The damage chain needs the
// skill's own data, which the option no longer carries.
const Skill* SkillNamed(const GameState& state, const std::string& name) {
  for (const std::pair<const std::string, Skill>& entry :
       state.catalogs.skills()) {
    if (entry.second.name() == name) {
      return &entry.second;
    }
  }
  return nullptr;
}

// Smallest share of the fight's damage an attack needs to get its own strand.
// Dropped attacks are folded into the credit given to own-clock damage.
constexpr double kStrandFloor = 0.01;

// Everything the character actually does to `target`, and how often. Each
// strand's rate is the damage the attack dealt divided by what the closed form
// says one landing is worth.
//
// Own-clock damage (summons, periodic effects) is credited across the strands
// in proportion, since it scales with the character rather than any one attack.
std::vector<Strand> StrandsFor(const GameState& state, const Mob& target,
                               const Fight* aim) {
  int enemies = 1;
  CombatParams params = AimedParams(state, aim, &enemies);
  std::vector<Strand> strands;
  if (!params.active || params.attacks.empty()) {
    return strands;
  }
  Sequence played = MeasureFight(params, ProfileWindow(state), enemies);
  if (!Exact()) {
    ToCycleShare(params, &played);
  }
  if (played.seconds <= 0.0 || played.damage <= 0.0) {
    return strands;
  }
  const Character& proto = state.character.proto();
  Fight aimed_fight;
  const Activity activity = (AimOrDefault(state, aim, &aimed_fight) &&
                             state.catalogs.bosses().find(aimed_fight.first) !=
                                 state.catalogs.bosses().end())
                                ? Activity::kBossing
                                : Activity::kFarming;
  DerivedStats derived = DerivedStatsFor(
      state.character, state.catalogs.skill_catalog(), {}, {}, activity);
  EquipStats worn = TotalEquipStats(state.character, derived);
  PassiveOffense passives = PassiveOffenseFor(derived);
  double swung = 0.0;
  for (int i = 0; i < static_cast<int>(played.by_attack.size()); ++i) {
    if (played.by_attack[i].damage < kStrandFloor * played.damage ||
        i >= static_cast<int>(params.attacks.size())) {
      continue;
    }
    const Skill* skill = SkillNamed(state, params.attacks[i].name);
    if (skill == nullptr) {
      continue;
    }
    Strand strand;
    strand.swing = skill;
    strand.level = state.character.skill_level(*skill);
    double each = ExpectedAttackDamage(
        OffenseStatsFor(proto.job(), proto.level(), proto.allocated_stats(),
                        worn, state.character.weapon_type(), skill,
                        strand.level, passives),
        target);
    if (each <= 0.0) {
      continue;
    }
    strand.per_second = played.by_attack[i].damage / (played.seconds * each);
    swung += played.by_attack[i].damage;
    strands.push_back(strand);
  }
  if (swung <= 0.0) {
    return strands;
  }
  // Spread the own-clock and dropped damage across the strands.
  double all = played.damage / swung;
  for (Strand& strand : strands) {
    strand.per_second *= all;
  }
  return strands;
}

// What a held yardstick is recomputed on: the kit and the target.
std::string KitKey(const GameState& state, const Fight* aim) {
  std::string key;
  const Character& proto = state.character.proto();
  absl::StrAppend(&key, proto.job(), "/", proto.level(), "/", state.current_map,
                  "\n");
  Fight fight;
  AimOrDefault(state, aim, &fight);
  absl::StrAppend(&key, fight.first, "/", fight.second, "\n");
  for (const std::pair<const EquipSlot, const EquipInstance*>& item :
       state.character.equipped(AutoswapSlotFor(Activity::kBossing))) {
    absl::StrAppend(&key, item.second->name(), "\n");
  }
  // Sorted: a proto map's order follows its address, so the same kit read
  // twice could make two keys and throw away a yardstick that still held.
  const std::map<std::string, int32_t> learned(proto.skill_levels().begin(),
                                               proto.skill_levels().end());
  for (const std::pair<const std::string, int32_t>& skill : learned) {
    absl::StrAppend(&key, skill.first, "=", skill.second, "\n");
  }
  return key;
}

}  // namespace

Mob ObjectiveBody(const GameState& state, const BossDifficulty& difficulty) {
  int phase = BossObjectivePhase(state.catalogs.mobs(), difficulty);
  const Mob* toughest = nullptr;
  for (const Spawn& spawn : difficulty.phases(phase).spawns()) {
    std::map<std::string, Mob>::const_iterator it =
        state.catalogs.mobs().find(spawn.mob());
    if (it == state.catalogs.mobs().end()) {
      continue;
    }
    if (toughest == nullptr || it->second.max_hp() > toughest->max_hp()) {
      toughest = &it->second;
    }
  }
  return toughest == nullptr ? StandIn(state.character.proto().level())
                             : *toughest;
}

Yardstick YardstickFor(const GameState& state, const Fight* aim) {
  Yardstick yard;
  Fight fight;
  if (AimOrDefault(state, aim, &fight)) {
    std::map<std::string, Boss>::const_iterator boss =
        state.catalogs.bosses().find(fight.first);
    if (boss != state.catalogs.bosses().end()) {
      yard.target =
          ObjectiveBody(state, boss->second.difficulties(fight.second));
    }
  }
  if (yard.target.name().empty()) {
    yard.target = StandIn(state.character.proto().level());
  }
  yard.strands = StrandsFor(state, yard.target, aim);
  return yard;
}

Yardstick CrowdYardstick(const Yardstick& aimed, int level) {
  Yardstick crowd = aimed;
  crowd.target = StandIn(level);
  return crowd;
}

double WorthOf(const GameState& state, const Yardstick& yard,
               const EquipStats& stats, const PassiveOffense& passives) {
  const Character& proto = state.character.proto();
  double rate = 0.0;
  for (const Strand& strand : yard.strands) {
    rate +=
        strand.per_second *
        ExpectedAttackDamage(
            OffenseStatsFor(proto.job(), proto.level(), proto.allocated_stats(),
                            stats, state.character.weapon_type(), strand.swing,
                            strand.level, passives),
            yard.target);
  }
  return rate;
}

const Yardstick& HeldYardstick::For(const GameState& state) {
  const Fight* aim = aim_.has_value() ? &*aim_ : nullptr;
  std::string key = KitKey(state, aim);
  if (!taken_ || key != key_) {
    held_ = YardstickFor(state, aim);
    key_ = std::move(key);
    taken_ = true;
  }
  return held_;
}

bool HeldYardstick::Aimed(const GameState& state, Fight* fight) const {
  return AimOrDefault(state, aim_.has_value() ? &*aim_ : nullptr, fight);
}

}  // namespace ms
