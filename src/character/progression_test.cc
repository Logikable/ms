#include "src/character/progression.h"

#include <gtest/gtest.h>

#include <random>

#include "src/account.h"
#include "src/character/account/link.h"
#include "src/character/character.h"
#include "src/character/exp_table.h"
#include "src/item/upgrade/potential.h"
#include "src/protos/character.pb.h"

namespace ms {
namespace {

class ProgressionTest : public testing::Test {
 protected:
  CharacterInstance MakeCharacter(int level, Job job = JOB_BEGINNER) {
    Character proto;
    proto.set_level(level);
    proto.set_job(job);
    return CharacterInstance(rng_, std::move(proto));
  }

  CharacterInstance MakeAdvanced(int level, Job job, int stage) {
    Character proto;
    proto.set_level(level);
    proto.set_job(job);
    proto.set_job_stage(stage);
    return CharacterInstance(rng_, std::move(proto));
  }

  std::mt19937 rng_{0};
  AccountInstance account_;
};

// --- Unlocked ---

TEST_F(ProgressionTest, ANewCharacterHasOnePanel) {
  CharacterInstance c = MakeCharacter(1);
  EXPECT_FALSE(Unlocked(Feature::kEquipped, c, account_));
  EXPECT_FALSE(Unlocked(Feature::kBag, c, account_));
  EXPECT_FALSE(Unlocked(Feature::kUnequip, c, account_));
  EXPECT_FALSE(Unlocked(Feature::kScrolling, c, account_));
  EXPECT_FALSE(Unlocked(Feature::kStarForce, c, account_));
  EXPECT_FALSE(Unlocked(Feature::kSkills, c, account_));
  EXPECT_FALSE(Unlocked(Feature::kShop, c, account_));
  EXPECT_FALSE(Unlocked(Feature::kCombatStats, c, account_));
  EXPECT_FALSE(Unlocked(Feature::kDamageStats, c, account_));
}

// The stat block is the one thing level alone never unlocks. A Beginner who
// delays advancing passes every threshold in the table and still has nothing to
// see, because those rows are filled by a job.
TEST_F(ProgressionTest, TheStatBlockWaitsForTheAdvancementNotTheLevel) {
  CharacterInstance late = MakeCharacter(kSixthJobLevel);
  EXPECT_FALSE(Unlocked(Feature::kCombatStats, late, account_));
  EXPECT_FALSE(Unlocked(Feature::kDamageStats, late, account_));

  CharacterInstance first = MakeAdvanced(10, JOB_SWORDMAN, 1);
  EXPECT_TRUE(Unlocked(Feature::kCombatStats, first, account_));
  EXPECT_FALSE(Unlocked(Feature::kDamageStats, first, account_));

  CharacterInstance second = MakeAdvanced(30, JOB_FIGHTER, 2);
  EXPECT_TRUE(Unlocked(Feature::kDamageStats, second, account_));
}

// The level it reports is the one its advancement is offered at: the earliest
// it can unlock, which is what a test asking "how early is this" wants.
TEST_F(ProgressionTest, TheStatBlockReportsTheAdvancementLevel) {
  EXPECT_EQ(UnlockLevel(Feature::kCombatStats), 10);
  EXPECT_EQ(UnlockLevel(Feature::kDamageStats), 30);
}

// The named level is the level it unlocks at, not the one after. Checked for
// each feature through UnlockLevel instead of against a copy of the table, so
// moving a gate doesn't require changing this test.
TEST_F(ProgressionTest, AFeatureOpensOnTheLevelItNames) {
  const Feature kLevelGated[] = {
      Feature::kEquipped,  Feature::kBag,         Feature::kUnequip,
      Feature::kShop,      Feature::kScrolling,   Feature::kStarForce,
      Feature::kPotential, Feature::kConsumables, Feature::kFamiliars,
  };
  for (Feature feature : kLevelGated) {
    int level = UnlockLevel(feature);
    SCOPED_TRACE(FeatureName(feature));
    EXPECT_FALSE(Unlocked(feature, MakeCharacter(level - 1), account_));
    EXPECT_TRUE(Unlocked(feature, MakeCharacter(level), account_));
  }
  // The skills tab unlocks on level alone, with or without a job, since every
  // character starts with the beginner's book.
  EXPECT_FALSE(
      Unlocked(Feature::kSkills, MakeCharacter(9, JOB_SWORDMAN), account_));
  EXPECT_TRUE(
      Unlocked(Feature::kSkills, MakeCharacter(10, JOB_BEGINNER), account_));
}

// An upgrade unlocked above the cap could only be used from the workbench, so
// every one must unlock within it.
TEST_F(ProgressionTest, EveryUpgradeFallsInsideTheCap) {
  EXPECT_LE(UnlockLevel(Feature::kScrolling), kSixthJobLevel);
  EXPECT_LE(UnlockLevel(Feature::kStarForce), kSixthJobLevel);
}

// --- what the account opens ---

// The point of the account: a player who has been through the early game once
// starts their next character with all of it unlocked at level 1. The account
// is a minimum, not a maximum: a character ahead of it unlocks on their own.
TEST_F(ProgressionTest, ASecondCharacterStartsWithTheAccountsUnlocks) {
  account_.RecordProgress(3, 0);
  EXPECT_TRUE(Unlocked(Feature::kShop,
                       MakeCharacter(UnlockLevel(Feature::kShop)), account_));

  account_.RecordProgress(140, 4);
  CharacterInstance fresh = MakeCharacter(1);

  const Feature kAll[] = {
      Feature::kEquipped,      Feature::kBag,         Feature::kUnequip,
      Feature::kMenu,          Feature::kSkills,      Feature::kShop,
      Feature::kScrolling,     Feature::kStarForce,   Feature::kBoss,
      Feature::kMultiplayer,   Feature::kCombatStats, Feature::kDamageStats,
      Feature::kAdvancedStats,
  };
  for (Feature feature : kAll) {
    SCOPED_TRACE(FeatureName(feature));
    EXPECT_TRUE(Unlocked(feature, fresh, account_));
  }
  EXPECT_FALSE(Unlocked(Feature::kPotential, fresh, account_))
      << "an account that stopped at 140 never reached cubing";

  account_.RecordProgress(UnlockLevel(Feature::kFamiliars), 4);
  EXPECT_TRUE(Unlocked(Feature::kFamiliars, fresh, account_));
}

// In unlock order: following the menu clears every cube unlocked so far.
// Each cube past Red has a shelf row that stays gold until one is used, for
// every character on the account, and the Cube menu leads until it is opened.
// The Black and White Cubes unlock together, so one visit to the menu serves
// both.
TEST_F(ProgressionTest, EachCubeRowLeadsUntilOneIsUsed) {
  const std::pair<CubeType, Feature> kCubesLed[] = {
      {CubeType::kGreen, Feature::kBonusPotential},
      {CubeType::kBlack, Feature::kBlackCube},
      {CubeType::kWhite, Feature::kWhiteCube},
  };
  EXPECT_EQ(UnlockLevel(Feature::kBlackCube), 230);
  EXPECT_EQ(UnlockLevel(Feature::kWhiteCube), 230);
  int menu_followed_at = 0;
  for (const auto& [cube, feature] : kCubesLed) {
    const int level = UnlockLevel(feature);
    CharacterInstance below = MakeCharacter(level - 1);
    EXPECT_FALSE(CubeUnlocked(cube, below, account_));
    EXPECT_FALSE(LeadToCube(cube, below, account_));
    CharacterInstance first = MakeCharacter(level);
    EXPECT_TRUE(CubeUnlocked(cube, first, account_));
    EXPECT_TRUE(LeadToCube(cube, first, account_));
    if (menu_followed_at < level) {
      FollowedToCubeMenu(below, account_);
      EXPECT_TRUE(LeadToCubeMenu(first, account_)) << level;
      FollowedToCubeMenu(first, account_);
      menu_followed_at = level;
    }
    EXPECT_FALSE(LeadToCubeMenu(first, account_)) << level;
    FollowedToCube(cube, account_);
    EXPECT_FALSE(LeadToCube(cube, first, account_));
    EXPECT_FALSE(LeadToCube(cube, MakeCharacter(1), account_));
  }
  EXPECT_FALSE(LeadToCube(CubeType::kRed, MakeCharacter(260), account_))
      << "Red's trail ends at the menu";
}

// --- the upgrades a climb opened ---

// Checks the whole range past what the account already reached, announcing
// only item-menu upgrades.
TEST_F(ProgressionTest, UpgradesUnlockedBetweenReadsTheSpanPastTheAccount) {
  int level = UnlockLevel(Feature::kScrolling);
  std::vector<Feature> opened =
      UpgradesUnlockedBetween(level - 1, level, /*account_level=*/0);
  ASSERT_EQ(opened.size(), 1u);
  EXPECT_EQ(FeatureName(opened[0]), "Scrolling");

  EXPECT_EQ(
      UpgradesUnlockedBetween(level - 5, level + 5, /*account_level=*/0).size(),
      1u);
  EXPECT_TRUE(
      UpgradesUnlockedBetween(level, level + 5, /*account_level=*/0).empty())
      << "a climb starting on the unlock has already been through it";
  EXPECT_TRUE(UpgradesUnlockedBetween(level - 5, level - 1, /*account_level=*/0)
                  .empty());
  EXPECT_TRUE(
      UpgradesUnlockedBetween(level - 1, level, /*account_level=*/140).empty());
  EXPECT_EQ(
      UpgradesUnlockedBetween(1, kSixthJobLevel, /*account_level=*/50).size(),
      7u)
      << "star force, cubing, all three cubes after Red, souls "
         "and flames are ahead of an account that stopped at 50";
  EXPECT_TRUE(UpgradesUnlockedBetween(1, UnlockLevel(Feature::kShop),
                                      /*account_level=*/0)
                  .empty());
  EXPECT_EQ(
      UpgradesUnlockedBetween(1, kSixthJobLevel, /*account_level=*/0).size(),
      8u)
      << "scrolling, star force, cubing, all three cubes after "
         "Red, souls and flames, in the order they arrive";
}

TEST_F(ProgressionTest, EveryFeatureHasAName) {
  const Feature kAll[] = {
      Feature::kEquipped,       Feature::kBag,       Feature::kUnequip,
      Feature::kScrolling,      Feature::kStarForce, Feature::kPotential,
      Feature::kSkills,         Feature::kShop,      Feature::kLinkSkills,
      Feature::kBonusPotential, Feature::kBlackCube, Feature::kWhiteCube,
      Feature::kFlame,          Feature::kSoul,      Feature::kGuildSkills,
      Feature::kNoblesse,
  };
  for (Feature feature : kAll) {
    EXPECT_FALSE(FeatureName(feature).empty());
  }
}

// Flames' trail is the menu entry alone, gold for the account until pressed.
TEST_F(ProgressionTest, TheFlameEntryLeadsFrom180UntilPressed) {
  EXPECT_EQ(UnlockLevel(Feature::kFlame), 180);
  CharacterInstance below = MakeCharacter(179);
  EXPECT_FALSE(Unlocked(Feature::kFlame, below, account_));
  EXPECT_FALSE(LeadToAction(Feature::kFlame, below, account_));
  CharacterInstance first = MakeCharacter(180);
  EXPECT_TRUE(LeadToAction(Feature::kFlame, first, account_));
  FollowedToAction(Feature::kFlame, account_);
  EXPECT_FALSE(LeadToAction(Feature::kFlame, first, account_));
  account_.RecordProgress(180, 4);
  EXPECT_FALSE(LeadToAction(Feature::kFlame, MakeCharacter(1), account_))
      << "one character following it clears it for all";
}

// --- the gold trail ---

// Link skills open once the account reaches the first rung, and its three
// markers clear one step at a time.
TEST_F(ProgressionTest,
       TheLinkTrailWaitsForTheFirstRungAndWalksOneStepAtATime) {
  EXPECT_EQ(UnlockLevel(Feature::kLinkSkills), kLinkSkillsLevel);
  EXPECT_FALSE(Unlocked(Feature::kLinkSkills,
                        MakeAdvanced(kLinkSkillsLevel - 1, JOB_CRUSADER, 3),
                        account_))
      << "nobody on the account has paid the first rung";

  const LinkTrailStep kSteps[] = {LinkTrailStep::kSkillsTab,
                                  LinkTrailStep::kBeginnerPage,
                                  LinkTrailStep::kLinkRow};
  CharacterInstance hero = MakeAdvanced(10, JOB_SWORDMAN, 1);
  for (LinkTrailStep step : kSteps) {
    EXPECT_FALSE(LeadToLinkSkills(step, hero, account_))
        << "led before the account opened them";
  }

  account_.RecordProgress(kLinkSkillsLevel, 4);
  EXPECT_TRUE(Unlocked(Feature::kLinkSkills, MakeCharacter(1), account_))
      << "a Beginner has the row too";
  EXPECT_TRUE(Unlocked(Feature::kLinkSkills, hero, account_));
  for (LinkTrailStep step : kSteps) {
    EXPECT_TRUE(LeadToLinkSkills(step, hero, account_));
  }
  FollowedToLinkSkills(LinkTrailStep::kSkillsTab, account_);
  EXPECT_FALSE(LeadToLinkSkills(LinkTrailStep::kSkillsTab, hero, account_));
  EXPECT_TRUE(LeadToLinkSkills(LinkTrailStep::kBeginnerPage, hero, account_))
      << "one step walked is not the next";
  EXPECT_NE(LinkTrailKey(LinkTrailStep::kBeginnerPage),
            LinkTrailKey(LinkTrailStep::kLinkRow));
}

// Each upgrade lights when it opens, clears step by step per account, and
// star force only lights the menu entry without re-lighting the weapon.
TEST_F(ProgressionTest, UpgradeTrailsOpenClearAndStayWalkedForAlts) {
  CharacterInstance before =
      MakeCharacter(UnlockLevel(Feature::kScrolling) - 1);
  EXPECT_FALSE(LeadToWeapon(before, account_));
  EXPECT_FALSE(LeadToAction(Feature::kScrolling, before, account_));

  CharacterInstance c = MakeCharacter(UnlockLevel(Feature::kScrolling));
  EXPECT_TRUE(LeadToWeapon(c, account_));
  EXPECT_TRUE(LeadToAction(Feature::kScrolling, c, account_));

  FollowedToWeapon(c, account_);
  EXPECT_FALSE(LeadToWeapon(c, account_));
  EXPECT_TRUE(LeadToAction(Feature::kScrolling, c, account_));

  FollowedToAction(Feature::kScrolling, account_);
  EXPECT_FALSE(LeadToAction(Feature::kScrolling, c, account_));

  CharacterInstance second = MakeCharacter(1);
  EXPECT_FALSE(LeadToWeapon(second, account_));
  EXPECT_FALSE(LeadToAction(Feature::kScrolling, second, account_));

  while (c.proto().level() < UnlockLevel(Feature::kStarForce)) {
    c.LevelUp();
  }
  EXPECT_TRUE(LeadToAction(Feature::kStarForce, c, account_));
  EXPECT_FALSE(LeadToWeapon(c, account_))
      << "star force lit the weapon as well";
  EXPECT_FALSE(LeadToAction(Feature::kScrolling, c, account_))
      << "the one already followed stays followed";
}

// A player who never opened the menu at 40 still sees the weapon's gold at 120:
// a step stays highlighted until the player follows it, and star force doesn't
// change that either way.
TEST_F(ProgressionTest, AnUnwalkedFirstStepOutlastsTheNextUpgrade) {
  CharacterInstance c = MakeCharacter(UnlockLevel(Feature::kStarForce));
  EXPECT_TRUE(LeadToWeapon(c, account_));
  FollowedToWeapon(c, account_);
  EXPECT_FALSE(LeadToWeapon(c, account_));
  EXPECT_TRUE(LeadToAction(Feature::kStarForce, c, account_))
      << "opening the menu is not pressing the entry";
}

// Only upgrades have trails. A tab that highlights itself when it unlocks isn't
// being led to.
TEST_F(ProgressionTest, AFeatureWithoutATrailIsNeverGold) {
  CharacterInstance c = MakeCharacter(kSixthJobLevel);
  EXPECT_FALSE(LeadToAction(Feature::kShop, c, account_));
  EXPECT_FALSE(LeadToAction(Feature::kBag, c, account_));
}

// Taking something off needs somewhere to put it, so the two unlock together.
TEST_F(ProgressionTest, UnequipOpensWithTheBag) {
  EXPECT_EQ(UnlockLevel(Feature::kUnequip), UnlockLevel(Feature::kBag));
}

// Hyper Stat points come from this character's own levels, so the account's
// progress doesn't unlock the tab for a new character.
TEST_F(ProgressionTest, HyperStatsWaitForThisCharactersOwnLevel) {
  const int level = UnlockLevel(Feature::kHyperStats);
  account_.RecordProgress(kSixthJobLevel, /*job_stage=*/4);
  EXPECT_FALSE(
      Unlocked(Feature::kHyperStats, MakeCharacter(level - 1), account_));
  EXPECT_TRUE(Unlocked(Feature::kHyperStats, MakeCharacter(level), account_));
}

// --- GameSpeedFactor ---

// The game only gets slower. A band that dipped would make a level-up speed the
// game up, the opposite of the ladder's purpose.
TEST_F(ProgressionTest, ThePaceNeverQuickens) {
  for (int level = 2; level <= 300; ++level) {
    EXPECT_GE(GameSpeedFactor(level), GameSpeedFactor(level - 1))
        << "at level " << level;
  }
}

// --- the hotkeys tip ---

// The tip outlasts the panels it explains, stands at every level before
// retiring, and is gone once the account reaches that level.
TEST_F(ProgressionTest, TheTipStandsUntilItRetiresOrTheAccountReachesIt) {
  EXPECT_GT(HotkeysTipRetireLevel(), UnlockLevel(Feature::kEquipped));
  EXPECT_GT(HotkeysTipRetireLevel(), UnlockLevel(Feature::kBag));
  for (int level = 1; level < HotkeysTipRetireLevel(); ++level) {
    CharacterInstance c = MakeCharacter(level);
    EXPECT_TRUE(HotkeysTipVisible(c, account_))
        << "should still be up at " << level;
  }
  EXPECT_FALSE(
      HotkeysTipVisible(MakeCharacter(HotkeysTipRetireLevel()), account_));
  EXPECT_FALSE(
      HotkeysTipVisible(MakeCharacter(HotkeysTipRetireLevel() + 20), account_));

  account_.RecordProgress(HotkeysTipRetireLevel(), 1);
  EXPECT_FALSE(HotkeysTipVisible(MakeCharacter(1), account_));
}

}  // namespace
}  // namespace ms
