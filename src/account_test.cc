#include "src/account.h"

#include <gtest/gtest.h>

#include "src/protos/account.pb.h"
#include "src/protos/achievement.pb.h"

namespace ms {
namespace {

TEST(AccountTest, SeenKeysLatch) {
  AccountInstance account;
  EXPECT_FALSE(account.Seen("skills"));

  account.MarkSeen("skills");
  account.MarkSeen("skills");
  EXPECT_TRUE(account.Seen("skills"));
  EXPECT_FALSE(account.Seen("shop"));
  EXPECT_EQ(account.proto().seen_keys_size(), 1);
}

TEST(AccountTest, ASoloClearIsRecordedOnce) {
  AccountInstance account;
  EXPECT_TRUE(account.RecordSoloClear("lotus", "Normal"));
  EXPECT_FALSE(account.RecordSoloClear("lotus", "Normal"));
  EXPECT_TRUE(account.RecordSoloClear("lotus", "Hard"));
  EXPECT_EQ(account.solo_clears().size(), 2);
}

TEST(AccountTest, ProgressOnlyClimbs) {
  AccountInstance account;
  account.RecordProgress(40, 2);
  EXPECT_EQ(account.max_level(), 40);
  EXPECT_EQ(account.max_job_stage(), 2);

  // A second character starting over doesn't lower the account's progress.
  account.RecordProgress(1, 0);
  EXPECT_EQ(account.max_level(), 40);
  EXPECT_EQ(account.max_job_stage(), 2);

  account.RecordProgress(60, 3);
  EXPECT_EQ(account.max_level(), 60);
  EXPECT_EQ(account.max_job_stage(), 3);
}

// A save from before Power Display kept GMS Combat Power as a switch.
TEST(AccountTest, PowerDisplayReadsTheSwitchItReplaced) {
  Account proto;
  EXPECT_EQ(AccountInstance(proto).power_display(), POWER_DISPLAY_CUSTOM_CP);
  proto.mutable_options()->set_gms_combat_power(true);
  AccountInstance account(proto);
  EXPECT_EQ(account.power_display(), POWER_DISPLAY_GMS_CP);
  account.SetPowerDisplay(POWER_DISPLAY_CUSTOM_CP);
  EXPECT_EQ(account.power_display(), POWER_DISPLAY_CUSTOM_CP);
}

TEST(AccountTest, KeepsWhatTheServerIssued) {
  AccountInstance account;
  EXPECT_TRUE(account.multiplayer_account_id().empty());
  EXPECT_TRUE(account.multiplayer_token().empty());

  account.SetMultiplayerAccount("abc123", "a-token");
  EXPECT_EQ(account.multiplayer_account_id(), "abc123");
  EXPECT_EQ(account.multiplayer_token(), "a-token");
}

TEST(AccountTest, WrapsTheProtoItWasGiven) {
  Account proto;
  proto.set_max_level(30);
  proto.add_seen_keys("bag");
  proto.mutable_keybinds();

  AccountInstance account(proto);
  EXPECT_EQ(account.max_level(), 30);
  EXPECT_TRUE(account.Seen("bag"));
}

TEST(AccountTest, BgmVolumesDefaultToTenAndClamp) {
  AccountInstance account;
  EXPECT_EQ(account.map_bgm_volume(), kDefaultBgmVolume);
  EXPECT_EQ(account.boss_bgm_volume(), kDefaultBgmVolume);

  account.SetMapBgmVolume(55);
  account.SetBossBgmVolume(0);
  EXPECT_EQ(account.map_bgm_volume(), 55);
  // Zero is a volume the player chose, not an unset field using the default.
  EXPECT_EQ(account.boss_bgm_volume(), 0);

  account.SetMapBgmVolume(-5);
  account.SetBossBgmVolume(500);
  EXPECT_EQ(account.map_bgm_volume(), 0);
  EXPECT_EQ(account.boss_bgm_volume(), kMaxBgmVolume);
}

TEST(AccountTest, AnAchievementIsRecordedOnceAtItsFirstTime) {
  AccountInstance account;
  EXPECT_FALSE(account.HasAchievement(ACHIEVEMENT_LEVEL_300));
  EXPECT_TRUE(account.RecordAchievement(ACHIEVEMENT_LEVEL_300, 100));
  EXPECT_FALSE(account.RecordAchievement(ACHIEVEMENT_LEVEL_300, 200));
  EXPECT_TRUE(account.HasAchievement(ACHIEVEMENT_LEVEL_300));
  ASSERT_EQ(account.achievements().size(), 1);
  EXPECT_EQ(account.achievements()[0].earned_unix_seconds(), 100);
}

}  // namespace
}  // namespace ms
