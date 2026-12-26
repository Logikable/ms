#include "src/map_level.h"

#include <gtest/gtest.h>

#include <map>
#include <string>

#include "src/protos/map.pb.h"
#include "src/protos/mob.pb.h"

namespace ms {
namespace {

std::map<std::string, Mob> MakeMobs() {
  std::map<std::string, Mob> mobs;
  mobs["snail"].set_level(2);
  mobs["golem"].set_level(60);
  return mobs;
}

Spawn* AddSpawn(MapData& map, const std::string& mob, int count) {
  Spawn* spawn = map.add_spawns();
  spawn->set_mob(mob);
  spawn->set_count(count);
  return spawn;
}

TEST(MapLevelTest, WeighsEachMobByCountAndSpots) {
  MapData map;
  AddSpawn(map, "snail", 9);
  AddSpawn(map, "golem", 1);
  // A single straggler mustn't pull the map's level away from the crowd: the
  // mean is (9*2 + 60) / 10, not (2 + 60) / 2.
  EXPECT_DOUBLE_EQ(MapLevel(MakeMobs(), map), 7.8);

  // Boss phases list a spot per monster instead of a count.
  MapData spotted;
  Spawn* snails = AddSpawn(spotted, "snail", 0);
  snails->add_spots();
  snails->add_spots();
  snails->add_spots();
  AddSpawn(spotted, "golem", 1);
  EXPECT_DOUBLE_EQ(MapLevel(MakeMobs(), spotted), (3 * 2 + 60) / 4.0);
}

// A town or a map with only unknown mob names has level 0; unknown spawns are
// ignored alongside real ones.
TEST(MapLevelTest, TownAndUnknownSpawnsAreSkipped) {
  EXPECT_DOUBLE_EQ(MapLevel(MakeMobs(), MapData()), 0.0);

  MapData map;
  AddSpawn(map, "golem", 1);
  AddSpawn(map, "nothing_by_that_name", 99);
  EXPECT_DOUBLE_EQ(MapLevel(MakeMobs(), map), 60.0);

  MapData unknown_only;
  AddSpawn(unknown_only, "nothing_by_that_name", 99);
  EXPECT_DOUBLE_EQ(MapLevel(MakeMobs(), unknown_only), 0.0);
}

}  // namespace
}  // namespace ms
