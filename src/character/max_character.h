/* Benchmark character state (--mode=max) at each level, derived from
 * progression_sim sweeps. Fixed per level (only %stat and ATT/M.ATT follow the
 * job); levels between checkpoints use the band below.
 */
#ifndef MS_SRC_CHARACTER_MAX_CHARACTER_H_
#define MS_SRC_CHARACTER_MAX_CHARACTER_H_

#include <map>
#include <string>
#include <vector>

#include "src/character/character.h"
#include "src/item/upgrade/flame.h"
#include "src/item/upgrade/potential.h"
#include "src/protos/boss.pb.h"
#include "src/protos/character.pb.h"
#include "src/protos/equip.pb.h"
#include "src/protos/familiar.pb.h"
#include "src/protos/item.pb.h"
#include "src/protos/mob.pb.h"
#include "src/protos/skill.pb.h"
#include "src/skill_catalog.h"

namespace ms {

struct MaxGear {
  int stars = 0;
  int weapon_stars = 0;
  // Checkpoint level for potentials, or 0 before cubing unlocks.
  int potential_level = 0;
};

MaxGear MaxGearForLevel(int level);

// Catalog keys worn for bossing (beyond job weapon/secondary/ammo), in equip
// order.
std::vector<std::string> MaxOutfit(Job job, int level);

struct MaxFarmPiece {
  EquipSlot slot = EQUIP_SLOT_UNSPECIFIED;
  const char* key = nullptr;
  bool meso = false;
  bool drop = false;
};

std::vector<MaxFarmPiece> MaxFarmOutfit(int level);

// Legendary meso/drop lines plus primary stat; empty when neither flag is set.
Potential MaxFarmPotential(const MaxFarmPiece& piece, StatField primary);

// 0 when the symbol is not yet held.
int MaxSymbolLevel(EquipSlot slot, int level);

Potential MaxPotentialFor(EquipSlot slot, const MaxGear& gear,
                          StatField primary, PotentialTrack track);

FlameLines MaxFlameFor(const EquipPrototype& proto, int level,
                       StatField primary, StatField secondary);

// Allocates Noblesse SP, Legion, Hyper Stats, and weapon soul by expected hit
// on MaxBossTarget. Call SpendMaxLegion before SpendMaxHyperStats.
void SpendMaxNoblesse(CharacterInstance& character, const SkillCatalog& skills,
                      const std::map<std::string, Boss>& bosses,
                      const std::map<std::string, Mob>& mobs);
void SpendMaxNoblesse(CharacterInstance& character,
                      const std::map<std::string, Skill>& skills,
                      const std::map<std::string, Boss>& bosses,
                      const std::map<std::string, Mob>& mobs);

void SpendMaxLegion(CharacterInstance& character, const SkillCatalog& skills,
                    const std::map<std::string, Boss>& bosses,
                    const std::map<std::string, Mob>& mobs);
void SpendMaxLegion(CharacterInstance& character,
                    const std::map<std::string, Skill>& skills,
                    const std::map<std::string, Boss>& bosses,
                    const std::map<std::string, Mob>& mobs);

void SpendMaxHyperStats(CharacterInstance& character,
                        const SkillCatalog& skills,
                        const std::map<std::string, Boss>& bosses,
                        const std::map<std::string, Mob>& mobs);
void SpendMaxHyperStats(CharacterInstance& character,
                        const std::map<std::string, Skill>& skills,
                        const std::map<std::string, Boss>& bosses,
                        const std::map<std::string, Mob>& mobs);

void WearMaxSoul(CharacterInstance& character, const SkillCatalog& skills,
                 const std::map<std::string, Boss>& bosses,
                 const std::map<std::string, Mob>& mobs,
                 const std::map<std::string, ItemPrototype>& items);
void WearMaxSoul(CharacterInstance& character,
                 const std::map<std::string, Skill>& skills,
                 const std::map<std::string, Boss>& bosses,
                 const std::map<std::string, Mob>& mobs,
                 const std::map<std::string, ItemPrototype>& items);

// First solo-clear level, or 0 if not yet cleared.
int MaxClearLevel(const std::string& boss, const std::string& difficulty);

struct MaxAlt {
  Job line = JOB_UNSPECIFIED;
  int level = 0;
};
// Link-skill alts on lines other than `played_line`.
std::vector<MaxAlt> MaxAlts(Job played_line, int level);

int MaxMatrixLevel(const Skill& node, int level);
int MaxHexaMatrixLevel(const Skill& node, int level);
HexaStats MaxHexaStats(int level);
FamiliarBook MaxFamiliars(StatField primary, int level);
AbilityPreset MaxAbilityPreset(Activity preset, StatField primary, int level);

// Picks the top three bossing Inner Ability lines from Legendary rank on
// (excludes lines invisible to a single hit, like Buff Duration / Attack Speed).
void SpendMaxBossAbility(CharacterInstance& character,
                         const SkillCatalog& skills,
                         const std::map<std::string, Boss>& bosses,
                         const std::map<std::string, Mob>& mobs);
void SpendMaxBossAbility(CharacterInstance& character,
                         const std::map<std::string, Skill>& skills,
                         const std::map<std::string, Boss>& bosses,
                         const std::map<std::string, Mob>& mobs);

// Highest-PDR boss mob unlocked at `level`, or nullptr if none.
const Mob* MaxBossTarget(const std::map<std::string, Boss>& bosses,
                         const std::map<std::string, Mob>& mobs, int level);

// Single plain swing at MaxBossTarget (blind to cooldowns and buffs).
double MaxBossSwingRate(CharacterInstance& character,
                        const SkillCatalog& skills,
                        const std::map<std::string, Boss>& bosses,
                        const std::map<std::string, Mob>& mobs);
double MaxBossSwingRate(CharacterInstance& character,
                        const std::map<std::string, Skill>& skills,
                        const std::map<std::string, Boss>& bosses,
                        const std::map<std::string, Mob>& mobs);

}  // namespace ms

#endif  // MS_SRC_CHARACTER_MAX_CHARACTER_H_
