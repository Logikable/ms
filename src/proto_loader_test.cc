#include "src/proto_loader.h"

#include <filesystem>
#include <fstream>
#include <map>
#include <string>

#include "gtest/gtest.h"
#include "src/protos/equip.pb.h"
#include "src/protos/item.pb.h"
#include "src/protos/map.pb.h"
#include "src/protos/mob.pb.h"

namespace ms {
namespace {

std::string WriteTempFile(const std::string& name, const std::string& content) {
  std::string path = std::string(testing::TempDir()) + "/" + name;
  std::ofstream f(path);
  f << content;
  return path;
}

TEST(ProtoLoaderTest, LoadsValidTextProto) {
  std::string path =
      WriteTempFile("equip.textproto", "name: \"Sword\"\nupgrade_slots: 7\n");
  EquipPrototype equip;
  LoadTextProto(path, &equip);
  EXPECT_EQ(equip.name(), "Sword");
  EXPECT_EQ(equip.upgrade_slots(), 7);
}

TEST(LoadTextProtoDirTest, LoadsAllTextprotosKeyedByStem) {
  std::string dir = std::string(testing::TempDir()) + "/proto_dir_test";
  std::filesystem::create_directory(dir);
  std::filesystem::create_directory(dir + "/warrior");
  std::filesystem::create_directory(dir + "/thief");
  WriteTempFile("proto_dir_test/a.textproto", "name: \"A\"\n");
  WriteTempFile("proto_dir_test/b.textproto", "name: \"B\"\n");
  WriteTempFile("proto_dir_test/ignored.txt", "not a proto");
  WriteTempFile("proto_dir_test/warrior/gladius.textproto",
                "name: \"Gladius\"\n");
  WriteTempFile("proto_dir_test/thief/garnier.textproto",
                "name: \"Garnier\"\n");

  std::map<std::string, EquipPrototype> result =
      LoadTextProtoDir<EquipPrototype>(dir);
  ASSERT_EQ(result.size(), 4);
  EXPECT_EQ(result.at("a").name(), "A");
  EXPECT_EQ(result.at("b").name(), "B");
  EXPECT_EQ(result.at("gladius").name(), "Gladius");
  EXPECT_EQ(result.at("garnier").name(), "Garnier");
}

TEST(LoadTextProtoDirTest, FatalOnSameStemInTwoSubfolders) {
  std::string dir = std::string(testing::TempDir()) + "/dupe_dir_test";
  std::filesystem::create_directory(dir);
  std::filesystem::create_directory(dir + "/warrior");
  std::filesystem::create_directory(dir + "/thief");
  WriteTempFile("dupe_dir_test/warrior/machete.textproto",
                "name: \"Machete\"\n");
  WriteTempFile("dupe_dir_test/thief/machete.textproto", "name: \"Machete\"\n");

  EXPECT_DEATH(LoadTextProtoDir<EquipPrototype>(dir),
               "Duplicate textproto name 'machete'");
}

TEST(LoadTextProtoDirTest, LoadsTypedTextprotosKeyedByStem) {
  std::string mob_dir = std::string(testing::TempDir()) + "/mob_dir_test";
  std::filesystem::create_directory(mob_dir);
  WriteTempFile("mob_dir_test/snail.textproto",
                "name: \"Snail\"\nlevel: 1\nattack: 2\nmax_hp: 15\nexp: 3\n"
                "drops { item: \"green_snail_shell\" per_kill: 0.4 }\n");
  std::map<std::string, Mob> mobs = LoadTextProtoDir<Mob>(mob_dir);
  ASSERT_EQ(mobs.size(), 1);
  const Mob& snail = mobs.at("snail");
  EXPECT_EQ(snail.name(), "Snail");
  EXPECT_EQ(snail.level(), 1);
  EXPECT_EQ(snail.attack(), 2);
  EXPECT_EQ(snail.max_hp(), 15);
  EXPECT_EQ(snail.exp(), 3);
  ASSERT_EQ(snail.drops_size(), 1);
  EXPECT_EQ(snail.drops(0).item(), "green_snail_shell");
  EXPECT_EQ(snail.drops(0).per_kill(), 0.4);

  std::string map_dir = std::string(testing::TempDir()) + "/map_dir_test";
  std::filesystem::create_directory(map_dir);
  WriteTempFile("map_dir_test/lith.textproto",
                "name: \"Lith\"\nspawns { mob: \"snail\" count: 2 }\n"
                "spawns { mob: \"blue_snail\" count: 4 }\n");
  std::map<std::string, MapData> maps = LoadTextProtoDir<MapData>(map_dir);
  ASSERT_EQ(maps.size(), 1);
  const MapData& lith = maps.at("lith");
  EXPECT_EQ(lith.name(), "Lith");
  ASSERT_EQ(lith.spawns_size(), 2);
  EXPECT_EQ(lith.spawns(0).mob(), "snail");
  EXPECT_EQ(lith.spawns(0).count(), 2);
  EXPECT_EQ(lith.spawns(1).mob(), "blue_snail");
  EXPECT_EQ(lith.spawns(1).count(), 4);

  std::string item_dir = std::string(testing::TempDir()) + "/item_dir_test";
  std::filesystem::create_directory(item_dir);
  WriteTempFile("item_dir_test/green_snail_shell.textproto",
                "name: \"Green Snail Shell\"\nsell_price: 2\n");
  std::map<std::string, ItemPrototype> items =
      LoadTextProtoDir<ItemPrototype>(item_dir);
  ASSERT_EQ(items.size(), 1);
  const ItemPrototype& shell = items.at("green_snail_shell");
  EXPECT_EQ(shell.name(), "Green Snail Shell");
  EXPECT_EQ(shell.sell_price(), 2);
  EXPECT_EQ(shell.max_stack(), 0);  // blank in data; default resolved elsewhere
}

TEST(ProtoLoaderTest, FatalOnMissingFile) {
  EquipPrototype equip;
  EXPECT_DEATH(LoadTextProto("/nonexistent/path.textproto", &equip),
               "Cannot open textproto");
}

TEST(ProtoLoaderTest, FatalOnInvalidTextProto) {
  std::string path = WriteTempFile("bad.textproto", "not valid proto {{{\n");
  EquipPrototype equip;
  EXPECT_DEATH(LoadTextProto(path, &equip), "Failed to parse textproto");
}

}  // namespace
}  // namespace ms
