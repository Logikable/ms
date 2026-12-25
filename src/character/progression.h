/* Account-wide feature unlocks, upgrade discovery trails, and game pacing.
 */
#ifndef MS_SRC_CHARACTER_PROGRESSION_H_
#define MS_SRC_CHARACTER_PROGRESSION_H_

#include <string>
#include <vector>

#include "src/account.h"
#include "src/character/character.h"
#include "src/item/upgrade/potential.h"

namespace ms {

// UI panels, menus, and systems unlocked by account/character progression.
enum class Feature {
  kEquipped,
  kBag,
  kUnequip,
  kScrolling,
  kStarForce,
  kPotential,
  kBonusPotential,
  kBlackCube,
  kWhiteCube,
  kFlame,
  kSoul,
  kSkills,
  kShop,
  kMenu,
  kBoss,
  kMultiplayer,
  kBank,
  kCharacters,
  kLegion,
  kHyperStats,
  kConsumables,
  kSymbols,
  kFamiliars,
  kSacredSymbols,
  kVPoints,
  kLinkSkills,
  kNoblesse,
  kGuildSkills,
  kEquipPresets,
  kCombatStats,
  kDamageStats,
  kAdvancedStats,
};

bool Unlocked(Feature feature, const CharacterInstance& character,
              const AccountInstance& account);

// Minimum unlock level; several features have extra conditions so prefer
// Unlocked().
int UnlockLevel(Feature feature);

std::string FeatureName(Feature feature);

// Item-menu upgrades newly unlocked between `from_level` and `to_level`,
// skipping anything already reached by `account_level`.
std::vector<Feature> UpgradesUnlockedBetween(int from_level, int to_level,
                                             int account_level);

// Gold discovery trails for newly unlocked upgrades, persisted in account
// seen-keys.
bool LeadToWeapon(const CharacterInstance& character,
                  const AccountInstance& account);
void FollowedToWeapon(const CharacterInstance& character,
                      AccountInstance& account);

bool LeadToAction(Feature feature, const CharacterInstance& character,
                  const AccountInstance& account);
void FollowedToAction(Feature feature, AccountInstance& account);

bool LeadToCubeMenu(const CharacterInstance& character,
                    const AccountInstance& account);
void FollowedToCubeMenu(const CharacterInstance& character,
                        AccountInstance& account);

Feature CubeFeature(CubeType cube);
bool CubeUnlocked(CubeType cube, const CharacterInstance& character,
                  const AccountInstance& account);
// False for Red Cube (its trail ends at the Cube menu entry).
bool LeadToCube(CubeType cube, const CharacterInstance& character,
                const AccountInstance& account);
void FollowedToCube(CubeType cube, AccountInstance& account);

enum class LinkTrailStep {
  kSkillsTab,
  kBeginnerPage,
  kLinkRow,
};

bool LeadToLinkSkills(LinkTrailStep step, const CharacterInstance& character,
                      const AccountInstance& account);
void FollowedToLinkSkills(LinkTrailStep step, AccountInstance& account);
// Written to save files; do not rename keys.
std::string LinkTrailKey(LinkTrailStep step);

int HotkeysTipRetireLevel();
bool HotkeysTipVisible(const CharacterInstance& character,
                       const AccountInstance& account);

// Global pacing multiplier over GMS durations (2x at level 1 up to 10x at 230).
double GameSpeedFactor(int level);

}  // namespace ms

#endif  // MS_SRC_CHARACTER_PROGRESSION_H_
