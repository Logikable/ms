#include "src/combat/drop.h"

#include <gtest/gtest.h>

#include <map>
#include <memory>
#include <string>

#include "src/game_state.h"
#include "src/protos/equip.pb.h"
#include "src/protos/item.pb.h"
#include "src/protos/map.pb.h"
#include "src/protos/mob.pb.h"
#include "src/protos/scroll.pb.h"

namespace ms {
namespace {

// A catalog with one of each kind of thing a boss drop table can name.
std::unique_ptr<GameState> MakeState() {
  EquipPrototype ring;
  ring.set_name("Silver Blossom Ring");
  ItemPrototype shard;
  shard.set_name("Zakum's Soul Shard");
  shard.set_kind(ITEM_KIND_SOUL_SHARD);
  ItemPrototype token;
  token.set_name("Cygnus Shoulder Token");
  token.set_kind(ITEM_KIND_TOKEN);
  ItemPrototype box;
  box.set_name("Black Jade Boss Ring Box");
  box.mutable_ring_box();
  ItemPrototype scroll;
  scroll.set_name("Premium Scroll for Accessory");
  Scroll premium;
  premium.set_paid_with("Premium Scroll for Accessory");
  // One item paying for two scroll rows, neither under the item's own key.
  ItemPrototype magical;
  magical.set_name("Magical Scroll for Weapon");
  Scroll magical_att;
  magical_att.set_paid_with("Magical Scroll for Weapon");
  // An item of no special kind, like a hammer or a grindstone.
  ItemPrototype hammer;
  hammer.set_name("Exceptional Hammer (Belt)");
  ItemPrototype trace;
  trace.set_name("Spell Trace");
  trace.set_kind(ITEM_KIND_SPELL_TRACE);
  return std::make_unique<GameState>(
      std::map<std::string, EquipPrototype>{{"ring", ring}},
      std::map<std::string, Scroll>{{"scroll", premium},
                                    {"magical_att", magical_att}},
      std::map<std::string, ItemPrototype>{{"shard", shard},
                                           {"token", token},
                                           {"box", box},
                                           {"scroll", scroll},
                                           {"magical", magical},
                                           {"hammer", hammer},
                                           {"trace", trace}},
      std::map<std::string, Mob>{}, std::map<std::string, MapData>{});
}

MobDrop Item(const std::string& key) {
  MobDrop drop;
  drop.set_item(key);
  return drop;
}

MobDrop Equip(const std::string& key) {
  MobDrop drop;
  drop.set_equip(key);
  return drop;
}

TEST(DropNameTest, ReadsWhicheverCatalogHoldsIt) {
  std::unique_ptr<GameState> state = MakeState();
  EXPECT_EQ(DropName(*state, Equip("ring")), "Silver Blossom Ring");
  EXPECT_EQ(DropName(*state, Item("shard")), "Zakum's Soul Shard");
  EXPECT_EQ(DropName(*state, Equip("nothing")), "");
  EXPECT_EQ(DropName(*state, Item("nothing")), "");
}

TEST(DropIsPrizeTest, EverythingButShardsAndTracesIsThePrize) {
  std::unique_ptr<GameState> state = MakeState();
  EXPECT_TRUE(DropIsPrize(*state, Equip("ring")));
  EXPECT_TRUE(DropIsPrize(*state, Item("token")));
  EXPECT_TRUE(DropIsPrize(*state, Item("box")));
  EXPECT_TRUE(DropIsPrize(*state, Item("scroll")));
  EXPECT_TRUE(DropIsPrize(*state, Item("magical")));
  EXPECT_TRUE(DropIsPrize(*state, Item("hammer")));
  EXPECT_FALSE(DropIsPrize(*state, Item("shard")));
  EXPECT_FALSE(DropIsPrize(*state, Item("trace")));
  EXPECT_FALSE(DropIsPrize(*state, Item("nothing")));
}

}  // namespace
}  // namespace ms
