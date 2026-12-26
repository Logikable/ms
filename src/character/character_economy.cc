#include "src/character/character.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "absl/algorithm/container.h"
#include "src/character/consumables.h"
#include "src/character/matrix/hexa_stat.h"
#include "src/item/currency.h"
#include "src/item/equip_instance.h"
#include "src/item/item.h"
#include "src/item/ring_box.h"
#include "src/item/shop.h"
#include "src/protos/character.pb.h"
#include "src/protos/equip.pb.h"
#include "src/protos/item.pb.h"

namespace ms {

bool CharacterInstance::PickUp(std::unique_ptr<EquipTabItem> item) {
  if (inventory_.full()) {
    return false;
  }
  inventory_.add(std::move(item));
  return true;
}

void CharacterInstance::ClearEquipInventory() {
  inventory_ = InventoryInstance();
}

int CharacterInstance::RoomFor(const EquipPrototype& proto) const {
  // The item doesn't matter: every copy takes one slot.
  (void)proto;
  return inventory_.room();
}

int64_t CharacterInstance::CountItem(const ItemPrototype& proto) const {
  return IsCurrency(proto) ? currencies_.Count(proto.name())
                           : CountItem(proto.name());
}

int64_t CharacterInstance::CountItem(const std::string& name) const {
  // Check the purse first, and the bag only for names not in the purse. Nothing
  // is in both, and a currency the character has none of returns zero from
  // either.
  if (currencies_.Holds(name)) {
    return currencies_.Count(name);
  }
  return etc_items_.Count(name);
}

bool CharacterInstance::SpendItem(const std::string& name, int64_t count) {
  if (currencies_.Holds(name)) {
    return currencies_.Spend(name, count);
  }
  return etc_items_.Spend(name, count);
}

int CharacterInstance::CountOwned(const EquipPrototype& proto) const {
  // Matched by name, which identifies an equip everywhere. Every preset's own
  // items count: a copy kept for bossing is owned as much as the one used for
  // farming.
  int owned = 0;
  for (const std::map<EquipSlot, EquipInstance>& gear : worn_) {
    for (const std::pair<const EquipSlot, EquipInstance>& item : gear) {
      if (item.second.name() == proto.name()) {
        ++owned;
      }
    }
  }
  for (int i = 0; i < inventory_.size(); ++i) {
    // Traces are excluded two ways: equip_instance() returns nullptr, and the
    // name has a suffix that wouldn't match. The check is explicit rather than
    // relying on the suffix, which is only for display.
    const EquipInstance* item = inventory_.equip_instance(i);
    if (item != nullptr && item->name() == proto.name()) {
      ++owned;
    }
  }
  return owned;
}

int CharacterInstance::RoomFor(const ItemPrototype& proto) const {
  // A currency has no limit: it is a number in the save, not a row in a bag.
  if (IsCurrency(proto)) {
    return INT_MAX;
  }
  return etc_items_.RoomFor(proto);
}

int CharacterInstance::AddItem(const ItemPrototype& proto, int count) {
  if (count <= 0) {
    return 0;
  }
  if (IsCurrency(proto)) {
    currencies_.Add(proto, count);
    return count;
  }
  return etc_items_.Add(proto, count);
}

int CharacterInstance::TakeStack(int index, int count) {
  return etc_items_.Take(index, count);
}

std::unique_ptr<EquipTabItem> CharacterInstance::TakeEquip(int index) {
  if (index < 0 || index >= inventory_.size()) {
    return nullptr;
  }
  return inventory_.remove_equip(index);
}

bool CharacterInstance::SpendMeso(int64_t amount) {
  if (amount <= 0 || character_.meso() < amount) {
    return amount <= 0;
  }
  character_.set_meso(character_.meso() - amount);
  return true;
}

void CharacterInstance::AddMeso(int64_t amount) {
  if (amount <= 0) {
    return;
  }
  character_.set_meso(character_.meso() + amount);
}

bool CharacterInstance::ConsumableOwned(ConsumableType type) const {
  return absl::c_linear_search(character_.consumables().owned(), type);
}

bool CharacterInstance::ConsumableActive(ConsumableType type) const {
  return absl::c_linear_search(character_.consumables().active(), type);
}

bool CharacterInstance::ConsumableInEffect(ConsumableType type) const {
  const ConsumableInfo* info = ConsumableInfoFor(type);
  if (info == nullptr || character_.level() < info->unlock_level ||
      !ConsumableActive(type)) {
    return false;
  }
  if (info->respawn_seconds <= 0.0) {
    return true;
  }
  for (const ConsumableInfo& other : AllConsumables()) {
    if (other.respawn_seconds > 0.0 &&
        other.respawn_seconds < info->respawn_seconds &&
        character_.level() >= other.unlock_level &&
        ConsumableActive(other.type)) {
      return false;
    }
  }
  return true;
}

bool CharacterInstance::ToggleConsumable(ConsumableType type) {
  const ConsumableInfo* info = ConsumableInfoFor(type);
  if (info == nullptr || character_.level() < info->unlock_level) {
    return false;
  }
  auto& active = *character_.mutable_consumables()->mutable_active();
  if (auto it = absl::c_find(active, type); it != active.end()) {
    active.erase(it);
    return false;
  }
  if (info->respawn_seconds > 0.0) {
    for (const ConsumableInfo& other : AllConsumables()) {
      if (other.respawn_seconds > 0.0) {
        if (auto it = absl::c_find(active, other.type); it != active.end()) {
          active.erase(it);
        }
      }
    }
  }
  active.Add(type);
  return true;
}

bool CharacterInstance::BuyConsumable(ConsumableType type) {
  const ConsumableInfo* info = ConsumableInfoFor(type);
  if (info == nullptr || character_.level() < info->unlock_level ||
      ConsumableOwned(type) || character_.meso() < info->permanent_price) {
    return false;
  }
  character_.set_meso(character_.meso() - info->permanent_price);
  character_.mutable_consumables()->add_owned(type);
  return true;
}

int64_t CharacterInstance::ChargeConsumable(ConsumableType type, double procs) {
  const ConsumableInfo* info = ConsumableInfoFor(type);
  if (info == nullptr || procs <= 0.0 || ConsumableOwned(type) ||
      !ConsumableInEffect(type)) {
    return 0;
  }
  consumable_debt_ += info->price * procs;
  // A nudge before the floor: three ticks at a thousand a second add up to
  // 999.999... in binary, and a debt just under a whole meso should count as
  // one.
  constexpr double kMesoEpsilon = 1e-6;
  int64_t owed =
      static_cast<int64_t>(std::floor(consumable_debt_ + kMesoEpsilon));
  consumable_debt_ -= owed;
  int64_t taken = std::min(owed, character_.meso());
  character_.set_meso(character_.meso() - taken);
  return taken;
}

int64_t CharacterInstance::ChargeFarmingConsumables(double seconds) {
  int64_t taken = 0;
  for (const ConsumableInfo& info : AllConsumables()) {
    if (info.per_second) {
      taken += ChargeConsumable(info.type, seconds);
    }
  }
  return taken;
}

void CharacterInstance::AddHonor(int64_t amount) {
  if (amount <= 0) {
    return;
  }
  character_.set_honor(character_.honor() + amount);
}

void CharacterInstance::AddVPoints(int64_t amount) {
  if (amount <= 0) {
    return;
  }
  // A refund can leave the pool past the cap; a gain never takes that away.
  character_.set_v_points(
      std::min(character_.v_points() + amount,
               std::max(kMaxVPoints, character_.v_points())));
}

void CharacterInstance::AddSolErdaEnergy(int64_t amount) {
  if (amount > 0) {
    character_.set_sol_erda_energy(character_.sol_erda_energy() + amount);
  }
}

void CharacterInstance::AddSolErdaFragments(int64_t amount) {
  if (amount > 0) {
    character_.set_sol_erda_fragments(character_.sol_erda_fragments() + amount);
  }
}

bool CharacterInstance::SpendSolErda(int64_t energy, int64_t fragments) {
  if (energy < 0 || fragments < 0 || character_.sol_erda_energy() < energy ||
      character_.sol_erda_fragments() < fragments) {
    return false;
  }
  character_.set_sol_erda_energy(character_.sol_erda_energy() - energy);
  character_.set_sol_erda_fragments(character_.sol_erda_fragments() -
                                    fragments);
  return true;
}

bool CharacterInstance::OpenHexaStatNode(HexaStat primary, HexaStat first,
                                         HexaStat second) {
  HexaStats stats = character_.hexa_stats();
  if (!HexaStatNextNodeOpens(stats, character_.level(),
                             character_.job_stage())) {
    return false;
  }
  HexaStatNode& node = *stats.add_nodes();
  node.set_primary(primary);
  node.set_first(first);
  node.set_second(second);
  const HexaStatPrice price = HexaStatOpenPrice(stats.nodes_size() - 1);
  if (!HexaStatsAllowed(stats) ||
      !SpendSolErda(price.energy, price.fragments)) {
    return false;
  }
  *character_.mutable_hexa_stats() = std::move(stats);
  return true;
}

bool CharacterInstance::SetHexaStats(const HexaStats& stats) {
  if (!HexaStatsAllowed(stats) ||
      stats.nodes_size() > HexaStatNodesOpen(character_.level())) {
    return false;
  }
  *character_.mutable_hexa_stats() = stats;
  return true;
}

bool CharacterInstance::EnhanceHexaStatNode(int index) {
  if (index < 0 || index >= character_.hexa_stats().nodes_size()) {
    return false;
  }
  HexaStatNode& node = *character_.mutable_hexa_stats()->mutable_nodes(index);
  const int64_t price = HexaStatEnhancePrice(node);
  if (price <= 0 || !SpendSolErda(0, price)) {
    return false;
  }
  return RollHexaStatLevel(node, *rng_);
}

bool CharacterInstance::ResetHexaStatNode(int index) {
  if (index < 0 || index >= character_.hexa_stats().nodes_size()) {
    return false;
  }
  HexaStatNode& node = *character_.mutable_hexa_stats()->mutable_nodes(index);
  if (HexaStatNodeLevels(node) < kHexaStatResetLevel) {
    return false;
  }
  node.set_primary_level(0);
  node.set_first_level(0);
  node.set_second_level(0);
  return true;
}

bool CharacterInstance::ReselectHexaStatNode(int index, HexaStat primary,
                                             HexaStat first, HexaStat second) {
  if (index < 0 || index >= character_.hexa_stats().nodes_size()) {
    return false;
  }
  HexaStats stats = character_.hexa_stats();
  HexaStatNode& node = *stats.mutable_nodes(index);
  node.set_primary(primary);
  node.set_first(first);
  node.set_second(second);
  if (!HexaStatsAllowed(stats)) {
    return false;
  }
  *character_.mutable_hexa_stats() = std::move(stats);
  return true;
}

bool CharacterInstance::SpendVPoints(int64_t amount) {
  if (amount <= 0 || character_.v_points() < amount) {
    return amount <= 0;
  }
  character_.set_v_points(character_.v_points() - amount);
  return true;
}

int64_t CharacterInstance::SellStackable(int index, int count) {
  if (index < 0 || index >= etc_items_.size()) {
    return 0;
  }
  const StackableItem& stack = etc_items_[index];
  int price = stack.prototype().sell_price();
  BuyBackEntry entry;
  entry.mutable_stack()->set_name(stack.name());
  entry.set_unit_price(price);
  count = etc_items_.Take(index, count);
  if (count <= 0) {
    return 0;
  }
  entry.mutable_stack()->set_count(count);
  int64_t earned = static_cast<int64_t>(count) * price;
  AddMeso(earned);
  RecordSale(std::move(entry));
  return earned;
}

int64_t CharacterInstance::SellEquip(int index) {
  if (index < 0 || index >= inventory_.size()) {
    return 0;
  }
  // A trace records a destroyed item and isn't a copy of it, so it sells for
  // what the record is worth. Selling one is how the player gets rid of it
  // after giving up on recovering it.
  bool is_trace = inventory_.equip_instance(index) == nullptr;
  int64_t earned = is_trace ? 0 : SellPrice(inventory_[index].prototype());
  // SavedState rather than equip_state, so the shelf can tell a trace from a
  // live item when it gives the row back.
  BuyBackEntry entry;
  *entry.mutable_equip() = inventory_[index].SavedState();
  entry.set_unit_price(earned);
  inventory_.remove_equip(index);
  AddMeso(earned);
  RecordSale(std::move(entry));
  return earned;
}

void CharacterInstance::RecordSale(BuyBackEntry entry) {
  // Newest first, so the row the player wants is the first one. The shelf has
  // only kBuyBackSlots rows, so moving the new entry to the front is cheap
  // enough without a deque.
  *character_.add_buy_backs() = std::move(entry);
  for (int i = character_.buy_backs_size() - 1; i > 0; --i) {
    character_.mutable_buy_backs()->SwapElements(i, i - 1);
  }
  if (character_.buy_backs_size() > kBuyBackSlots) {
    character_.mutable_buy_backs()->DeleteSubrange(
        kBuyBackSlots, character_.buy_backs_size() - kBuyBackSlots);
  }
}

bool CharacterInstance::BuyBack(
    int index, int count, const std::map<std::string, EquipPrototype>& equips,
    const std::map<std::string, ItemPrototype>& items) {
  if (index < 0 || index >= character_.buy_backs_size()) {
    return false;
  }
  // Copied before anything is removed: `entry` would be a reference into the
  // shelf, and removing the row would leave it pointing at the next one.
  const BuyBackEntry entry = character_.buy_backs(index);
  if (entry.has_equip()) {
    return BuyBackEquip(index, entry, equips);
  }
  return BuyBackStack(index, entry, count, items);
}

bool CharacterInstance::BuyBackEquip(
    int index, const BuyBackEntry& entry,
    const std::map<std::string, EquipPrototype>& equips) {
  const EquipPrototype* proto =
      FindEquipByName(equips, entry.equip().equip_name());
  // Can't return an item that has since been removed from data/, just as
  // loading a save naming it would drop it.
  if (proto == nullptr || entry.unit_price() > character_.meso() ||
      inventory_.full()) {
    return false;
  }
  character_.set_meso(character_.meso() - entry.unit_price());
  PickUp(EquipItemFromState(*proto, entry.equip()));
  character_.mutable_buy_backs()->DeleteSubrange(index, 1);
  return true;
}

bool CharacterInstance::BuyBackStack(
    int index, const BuyBackEntry& entry, int count,
    const std::map<std::string, ItemPrototype>& items) {
  count = std::clamp(count, 0, entry.stack().count());
  const ItemPrototype* proto = FindItemByName(items, entry.stack().name());
  if (count <= 0 || proto == nullptr) {
    return false;
  }
  int64_t cost = static_cast<int64_t>(count) * entry.unit_price();
  if (cost > character_.meso() || count > RoomFor(*proto)) {
    return false;
  }
  character_.set_meso(character_.meso() - cost);
  AddItem(*proto, count);
  // Buying back part of a row leaves the rest in its place on the shelf. The
  // shelf is a history, and buying some back doesn't make it a newer sale.
  int left = entry.stack().count() - count;
  if (left > 0) {
    character_.mutable_buy_backs(index)->mutable_stack()->set_count(left);
  } else {
    character_.mutable_buy_backs()->DeleteSubrange(index, 1);
  }
  return true;
}

bool CharacterInstance::Buy(const EquipPrototype& proto, int count) {
  // Checks whether a price exists, not its size: a price of zero means the item
  // is free, not that it isn't sold.
  if (count <= 0 || !proto.has_shop_price()) {
    return false;
  }
  // The whole cost is checked at once rather than per copy, so a purchase the
  // character can't finish never charges for part of it.
  int64_t cost = static_cast<int64_t>(count) * proto.shop_price();
  if (cost > character_.meso()) {
    return false;
  }
  // Space is checked first for the same reason: a purchase the bag can't hold
  // must not charge for the part that would fit.
  if (count > RoomFor(proto)) {
    return false;
  }
  character_.set_meso(character_.meso() - cost);
  for (int i = 0; i < count; ++i) {
    PickUp(std::make_unique<EquipInstance>(proto));
  }
  return true;
}

bool CharacterInstance::BuyWithToken(const EquipPrototype& proto,
                                     const std::string& token_key,
                                     const ItemPrototype& token, int count) {
  int price = TokenPriceIn(proto, token_key);
  // A mark is what makes an item a currency, so a token without one buys
  // nothing.
  if (count <= 0 || price <= 0 || token.currency_mark().empty()) {
    return false;
  }
  // Space first, then the whole price at once. SpendItem is all or nothing, so
  // a purchase the character can't finish never spends tokens on part of it.
  if (count > RoomFor(proto)) {
    return false;
  }
  if (!SpendItem(token.name(), static_cast<int64_t>(count) * price)) {
    return false;
  }
  for (int i = 0; i < count; ++i) {
    PickUp(std::make_unique<EquipInstance>(proto));
  }
  return true;
}

bool CharacterInstance::OpenBox(const ItemPrototype& box,
                                const EquipPrototype& pick) {
  if (!(BoxHolds(box, pick) || RingBoxHolds(box, pick)) || !MeetsJob(pick) ||
      RoomFor(pick) < 1 || !SpendItem(box.name(), 1)) {
    return false;
  }
  PickUp(std::make_unique<EquipInstance>(pick));
  return true;
}

const EquipPrototype* CharacterInstance::OpenRingBox(
    const ItemPrototype& box, const std::string& skill,
    const std::map<std::string, EquipPrototype>& equips) {
  if (!box.has_ring_box()) {
    return nullptr;
  }
  const EquipPrototype* ring =
      RingAt(skill, RollRingLevel(box.ring_box(), *rng_), equips);
  if (ring == nullptr || !OpenBox(box, *ring)) {
    return nullptr;
  }
  return ring;
}

bool CharacterInstance::OpenBox(const ItemPrototype& box,
                                const std::string& item_key,
                                const ItemPrototype& item) {
  if (!RingBoxHolds(box, item_key) || RoomFor(item) < 1 ||
      !SpendItem(box.name(), 1)) {
    return false;
  }
  AddItem(item, 1);
  return true;
}

bool CharacterInstance::Buy(const ItemPrototype& proto, int count) {
  if (count <= 0 || proto.shop_price() <= 0) {
    return false;
  }
  int64_t cost = static_cast<int64_t>(count) * proto.shop_price();
  if (cost > character_.meso() || count > RoomFor(proto)) {
    return false;
  }
  character_.set_meso(character_.meso() - cost);
  AddItem(proto, count);
  return true;
}

std::vector<const EquipTrace*> CharacterInstance::traces() const {
  return inventory_.traces();
}

}  // namespace ms
