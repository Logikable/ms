#include "src/character/progression.h"

#include <algorithm>
#include <cstddef>
#include <string>
#include <vector>

#include "absl/log/log.h"
#include "src/account.h"
#include "src/character/account/familiar.h"
#include "src/character/account/guild.h"
#include "src/character/account/legion.h"
#include "src/character/account/link.h"
#include "src/character/character.h"
#include "src/character/consumables.h"
#include "src/character/exp_table.h"
#include "src/character/force/sacred_power.h"
#include "src/character/matrix/hyper_stats.h"
#include "src/item/upgrade/flame.h"
#include "src/item/upgrade/potential.h"
#include "src/item/upgrade/soul.h"
#include "src/protos/character.pb.h"

namespace ms {
namespace {

struct Unlock {
  Feature feature;
  int level;
};

// Zakum's level, the first boss.
constexpr int kBossLevel = 110;

// The early game in one place, in the order the player sees it.
constexpr Unlock kUnlocks[] = {
    // Level 2 unlocks nothing (first level-up introduces AP alone).
    {Feature::kEquipped, 3},
    {Feature::kBag, 4},
    // Move together with kBag so unequipped items land in a visible panel.
    {Feature::kUnequip, 4},
    // Replaces the hotkeys tip in the bottom-right corner at the same level.
    {Feature::kMenu, 5},
    {Feature::kSkills, 10},
    {Feature::kShop, 20},
    {Feature::kMultiplayer, 25},
    {Feature::kCharacters, 30},
    {Feature::kBank, 30},
    {Feature::kScrolling, 40},
    {Feature::kBoss, kBossLevel},
    {Feature::kStarForce, 80},
    {Feature::kPotential, kPotentialUnlockLevel},
    {Feature::kBonusPotential, kBonusPotentialUnlockLevel},
    {Feature::kBlackCube, kBlackCubeUnlockLevel},
    {Feature::kWhiteCube, kWhiteCubeUnlockLevel},
    {Feature::kFlame, kFlameUnlockLevel},
    {Feature::kSoul, kSoulUnlockLevel},
    {Feature::kHyperStats, kHyperStatUnlockLevel},
    {Feature::kLegion, kLegionLevel},
    {Feature::kConsumables, kConsumableUnlockLevel},
    {Feature::kSymbols, 200},
    {Feature::kVPoints, 200},
    {Feature::kFamiliars, kFamiliarsLevel},
    {Feature::kSacredSymbols, kGrandisLevel},
    {Feature::kEquipPresets, kPotentialUnlockLevel},
    // Only the trail waits for kLinkSkillsLevel; the skills work from level 1.
    {Feature::kLinkSkills, kLinkSkillsLevel},
    {Feature::kGuildSkills, kGuildSkillsLevel},
    {Feature::kNoblesse, kBossLevel},
};

// Gated by job advancement rather than level (a Beginner stays locked).
struct StageUnlock {
  Feature feature;
  int stage;
};

constexpr StageUnlock kStageUnlocks[] = {
    {Feature::kCombatStats, 1},
    {Feature::kDamageStats, 2},
    {Feature::kAdvancedStats, 3},
};

// Upgrade discovery trails in unlock order. Slugs are written into save files;
// do not rename.
struct UpgradeInfo {
  Feature feature;
  const char* slug;
  // True if the trail starts on the equipped weapon before its item menu.
  bool from_weapon;
};

constexpr UpgradeInfo kUpgrades[] = {
    {Feature::kScrolling, "scrolling", true},
    {Feature::kStarForce, "star_force", false},
    {Feature::kSoul, "soul", false},
    {Feature::kPotential, "potential", false},
    {Feature::kFlame, "flame", false},
    {Feature::kBonusPotential, "bonus_potential", false},
    {Feature::kBlackCube, "black_cube", false},
    {Feature::kWhiteCube, "white_cube", false},
};

// Each cube's unlock feature and shelf-row gold-trail key (null for none).
// Keys are written into saves.
struct CubeInfo {
  CubeType cube;
  Feature feature;
  const char* lead_key;
};

constexpr CubeInfo kCubeInfo[] = {
    {CubeType::kRed, Feature::kPotential, nullptr},
    {CubeType::kBlack, Feature::kBlackCube, "lead_cube:black"},
    {CubeType::kGreen, Feature::kBonusPotential, "lead_cube:green"},
    {CubeType::kWhite, Feature::kWhiteCube, "lead_cube:white"},
};

const CubeInfo& InfoForCube(CubeType cube) {
  for (const CubeInfo& info : kCubeInfo) {
    if (info.cube == cube) {
      return info;
    }
  }
  LOG(FATAL) << "Cube " << static_cast<int>(cube) << " has no feature";
}

std::string WeaponLeadKey(const char* slug) {
  return std::string("lead_weapon:") + slug;
}

std::string ActionLeadKey(const char* slug) {
  return std::string("lead_action:") + slug;
}

// The Link Skills trail, in the order it's followed.
constexpr const char* kLinkTrailSlugs[] = {"tab", "page", "row"};

// The lowest level of each pacing band and its multiplier. Read from the bottom
// up: the last band the level reaches applies.
struct Speed {
  int level;
  double factor;
};

constexpr Speed kSpeeds[] = {
    {1, 2.0},   {10, 3.0},  {30, 4.0},  {60, 5.0},
    {100, 6.0}, {140, 7.0}, {200, 8.0}, {230, 10.0},
};

}  // namespace

int UnlockLevel(Feature feature) {
  for (const Unlock& unlock : kUnlocks) {
    if (unlock.feature == feature) {
      return unlock.level;
    }
  }
  for (const StageUnlock& unlock : kStageUnlocks) {
    if (unlock.feature == feature) {
      // The level its advancement is offered at, the earliest it can unlock.
      // Whether it has unlocked depends on the character, not the level.
      return NextAdvancementLevel(unlock.stage - 1);
    }
  }
  LOG(FATAL) << "Feature " << static_cast<int>(feature)
             << " has no unlock level";
}

bool Unlocked(Feature feature, const CharacterInstance& character,
              const AccountInstance& account) {
  for (const StageUnlock& unlock : kStageUnlocks) {
    if (unlock.feature == feature) {
      int stage =
          std::max(character.proto().job_stage(), account.max_job_stage());
      return stage >= unlock.stage;
    }
  }
  int level = std::max(character.proto().level(), account.max_level());
  if (level < UnlockLevel(feature)) {
    return false;
  }
  if (feature == Feature::kHyperStats) {
    // Checked against this character's level: the points come from their own
    // levels, so an account-wide unlock would show a new character fourteen
    // rows with nothing to spend.
    return character.proto().level() >= UnlockLevel(feature);
  }
  return true;
}

std::string FeatureName(Feature feature) {
  switch (feature) {
    case Feature::kEquipped:
      return "Equipment";
    case Feature::kBag:
      return "the Bag";
    case Feature::kUnequip:
      return "Unequipping";
    case Feature::kScrolling:
      return "Scrolling";
    case Feature::kStarForce:
      return "Star Force";
    case Feature::kPotential:
      return "Potential";
    case Feature::kBonusPotential:
      return "Bonus Potential";
    case Feature::kBlackCube:
      return "the Black Cube";
    case Feature::kWhiteCube:
      return "the White Cube";
    case Feature::kFlame:
      return "Flames";
    case Feature::kSoul:
      return "Soul Weapons";
    case Feature::kSkills:
      return "Skills";
    case Feature::kShop:
      return "the Shop";
    case Feature::kMenu:
      return "the Menu";
    case Feature::kBoss:
      return "Bosses";
    case Feature::kMultiplayer:
      return "Multiplayer";
    case Feature::kBank:
      return "Bank";
    case Feature::kCharacters:
      return "Characters";
    case Feature::kLegion:
      return "the Legion";
    case Feature::kHyperStats:
      return "Hyper Stats";
    case Feature::kConsumables:
      return "Buffs";
    case Feature::kSymbols:
      return "Arcane Symbols";
    case Feature::kSacredSymbols:
      return "Sacred Symbols";
    case Feature::kFamiliars:
      return "Familiars";
    case Feature::kVPoints:
      return "V Points";
    case Feature::kEquipPresets:
      return "Equip Presets";
    case Feature::kLinkSkills:
      return "Link Skills";
    case Feature::kGuildSkills:
      return "Guild Skills";
    case Feature::kNoblesse:
      return "Noblesse Skills";
    case Feature::kCombatStats:
      return "Combat Stats";
    case Feature::kDamageStats:
      return "Damage Stats";
    case Feature::kAdvancedStats:
      return "Advanced Stats";
  }
  LOG(FATAL) << "Feature " << static_cast<int>(feature) << " has no name";
}

std::vector<Feature> UpgradesUnlockedBetween(int from_level, int to_level,
                                             int account_level) {
  std::vector<Feature> opened;
  int from = std::max(from_level, account_level);
  for (const UpgradeInfo& upgrade : kUpgrades) {
    int level = UnlockLevel(upgrade.feature);
    if (from < level && level <= to_level) {
      opened.push_back(upgrade.feature);
    }
  }
  return opened;
}

bool LeadToWeapon(const CharacterInstance& character,
                  const AccountInstance& account) {
  for (const UpgradeInfo& led : kUpgrades) {
    if (led.from_weapon && Unlocked(led.feature, character, account) &&
        !account.Seen(WeaponLeadKey(led.slug))) {
      return true;
    }
  }
  return false;
}

void FollowedToWeapon(const CharacterInstance& character,
                      AccountInstance& account) {
  for (const UpgradeInfo& led : kUpgrades) {
    if (led.from_weapon && Unlocked(led.feature, character, account)) {
      account.MarkSeen(WeaponLeadKey(led.slug));
    }
  }
}

bool LeadToAction(Feature feature, const CharacterInstance& character,
                  const AccountInstance& account) {
  for (const UpgradeInfo& led : kUpgrades) {
    if (led.feature == feature) {
      return Unlocked(feature, character, account) &&
             !account.Seen(ActionLeadKey(led.slug));
    }
  }
  return false;
}

void FollowedToAction(Feature feature, AccountInstance& account) {
  for (const UpgradeInfo& led : kUpgrades) {
    if (led.feature == feature) {
      account.MarkSeen(ActionLeadKey(led.slug));
    }
  }
}

bool LeadToCubeMenu(const CharacterInstance& character,
                    const AccountInstance& account) {
  for (const CubeInfo& info : kCubeInfo) {
    if (LeadToAction(info.feature, character, account)) {
      return true;
    }
  }
  return false;
}

void FollowedToCubeMenu(const CharacterInstance& character,
                        AccountInstance& account) {
  for (const CubeInfo& info : kCubeInfo) {
    if (Unlocked(info.feature, character, account)) {
      FollowedToAction(info.feature, account);
    }
  }
}

Feature CubeFeature(CubeType cube) {
  return InfoForCube(cube).feature;
}

bool CubeUnlocked(CubeType cube, const CharacterInstance& character,
                  const AccountInstance& account) {
  return Unlocked(CubeFeature(cube), character, account);
}

bool LeadToCube(CubeType cube, const CharacterInstance& character,
                const AccountInstance& account) {
  const char* key = InfoForCube(cube).lead_key;
  return key != nullptr && CubeUnlocked(cube, character, account) &&
         !account.Seen(key);
}

void FollowedToCube(CubeType cube, AccountInstance& account) {
  if (const char* key = InfoForCube(cube).lead_key) {
    account.MarkSeen(key);
  }
}

std::string LinkTrailKey(LinkTrailStep step) {
  return std::string("lead_link:") + kLinkTrailSlugs[static_cast<int>(step)];
}

bool LeadToLinkSkills(LinkTrailStep step, const CharacterInstance& character,
                      const AccountInstance& account) {
  return Unlocked(Feature::kLinkSkills, character, account) &&
         !account.Seen(LinkTrailKey(step));
}

void FollowedToLinkSkills(LinkTrailStep step, AccountInstance& account) {
  account.MarkSeen(LinkTrailKey(step));
}

int HotkeysTipRetireLevel() {
  // The level where the menu panel replaces the tip in the corner. Derived
  // instead of written out, so the corner can never show both or neither.
  return UnlockLevel(Feature::kMenu);
}

bool HotkeysTipVisible(const CharacterInstance& character,
                       const AccountInstance& account) {
  int level = std::max(character.proto().level(), account.max_level());
  return level < HotkeysTipRetireLevel();
}

double GameSpeedFactor(int level) {
  double factor = kSpeeds[0].factor;
  for (const Speed& speed : kSpeeds) {
    if (level >= speed.level) {
      factor = speed.factor;
    }
  }
  return factor;
}

}  // namespace ms
