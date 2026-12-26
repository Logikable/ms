// Checks that every map and boss phase names music the build includes. A typo
// or renamed file fails silently at run time: the only symptom is a quiet map.
#include <gtest/gtest.h>

#include <map>
#include <set>
#include <string>
#include <string_view>

#include "src/audio/tracks.h"
#include "src/protos/boss.pb.h"
#include "src/protos/map.pb.h"
#include "src/testing/data_files.h"

namespace ms {
namespace {

std::set<std::string> EmbeddedTracks() {
  std::set<std::string> names;
  for (std::string_view name : BgmTrackNames()) {
    names.emplace(name);
  }
  return names;
}

TEST(BgmTest, EveryMapNamesATrackInTheBuild) {
  std::set<std::string> tracks = EmbeddedTracks();
  if (tracks.empty()) {
    GTEST_SKIP() << "built with --define=audio=off";
  }
  const std::map<std::string, MapData>& maps = TestData<MapData>("maps");
  // An empty catalog would pass every check below, so require a minimum count
  // and one specific map.
  ASSERT_GE(maps.size(), 60u);
  ASSERT_EQ(maps.at("right_around_lith_harbor").bgm(), "AboveTheTreetops");
  for (const auto& [stem, map] : maps) {
    EXPECT_FALSE(map.bgm().empty()) << stem << " names no music";
    EXPECT_TRUE(tracks.count(map.bgm()) > 0)
        << stem << " names a track this build has not got: " << map.bgm();
  }
}

TEST(BgmTest, EveryBossOpensOnATrackInTheBuild) {
  std::set<std::string> tracks = EmbeddedTracks();
  if (tracks.empty()) {
    GTEST_SKIP() << "built with --define=audio=off";
  }
  const std::map<std::string, Boss>& bosses = TestData<Boss>("bosses");
  ASSERT_GE(bosses.size(), 10u);
  ASSERT_EQ(bosses.at("horntail").difficulties(0).phases(2).bgm(), "HonTale");
  for (const auto& [stem, boss] : bosses) {
    for (const BossDifficulty& difficulty : boss.difficulties()) {
      ASSERT_GT(difficulty.phases_size(), 0) << stem;
      // Only the first phase needs one. A later phase with none keeps a
      // one-track boss playing the track it started with.
      EXPECT_FALSE(difficulty.phases(0).bgm().empty())
          << stem << " " << difficulty.name() << " opens on no music";
      for (const BossPhase& phase : difficulty.phases()) {
        for (const PhaseForm& form : phase.forms()) {
          EXPECT_GT(form.seconds(), 0) << stem << " " << form.name();
          EXPECT_NE(form.hp_bar(), HP_BAR_COLOR_UNSPECIFIED)
              << stem << " " << form.name();
          EXPECT_TRUE(form.bgm().empty() || tracks.count(form.bgm()) > 0)
              << stem
              << " names a track this build has not got: " << form.bgm();
        }
        if (phase.bgm().empty()) {
          continue;
        }
        EXPECT_TRUE(tracks.count(phase.bgm()) > 0)
            << stem << " names a track this build has not got: " << phase.bgm();
      }
    }
  }
}

}  // namespace
}  // namespace ms
