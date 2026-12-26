/* Equip-tab item hierarchy:
 *   Item          — abstract base for inventory items.
 *   EquipTabItem  — read-only base holding EquipPrototype + Equip state.
 *   EquipTrace    — destroyed item snapshot (appends " Trace" to name).
 *   EquipInstance — mutable subclass in equip_instance.h.
 */
#ifndef MS_SRC_ITEM_ITEM_H_
#define MS_SRC_ITEM_ITEM_H_

#include <map>
#include <memory>
#include <string>
#include <vector>

#include "src/item/equip_stats.h"
#include "src/protos/equip.pb.h"
#include "src/protos/item.pb.h"

namespace ms {

// Capacity of each bag and bank tab (equips per copy; stackables per stack).
inline constexpr int kTabCapacity = 128;

// Matched by display name across boundaries.
constexpr char kSpellTraceName[] = "Spell Trace";

// Abbreviated display name when column header provides context; falls back to
// full name.
const std::string& ShortName(const ItemPrototype& proto);

bool Supports(const EquipPrototype& proto, Upgrade upgrade);
bool IsGenesisWeapon(const EquipPrototype& proto);
bool TakesUpgradeSlots(const EquipPrototype& proto);

// Extra slots built into every scrollable item (GMS's retired Golden Hammers).
constexpr int kBuiltInUpgradeSlots = 2;

// Fresh copy initialized from `proto.dropped_as()` with remaining upgrade
// slots.
Equip FreshEquip(const EquipPrototype& proto);

// Always prefer over proto.upgrade_slots() (adds kBuiltInUpgradeSlots).
int TotalUpgradeSlots(const EquipPrototype& proto);

// 10% of shop_price for stocked items, else explicit sell_price (0 if unset).
int SellPrice(const EquipPrototype& proto);

std::vector<EquipSlot> SlotFamily(EquipSlot slot);
EquipSlot BaseSlot(EquipSlot slot);
int SlotIndex(EquipSlot slot);
// True only for slots that allow duplicate items (pets).
bool FamilyTakesCopies(EquipSlot slot);
// Same item, or two levels of one Special Skill Ring.
bool CountsAsCopy(const EquipPrototype& a, const EquipPrototype& b);

// Maps display name -> prototype pointer (catalogs are keyed by file stem).
template <typename Proto>
std::map<std::string, const Proto*> IndexByDisplayName(
    const std::map<std::string, Proto>& catalog) {
  std::map<std::string, const Proto*> by_name;
  for (const std::pair<const std::string, Proto>& entry : catalog) {
    by_name[entry.second.name()] = &entry.second;
  }
  return by_name;
}

const EquipPrototype* FindEquipByName(
    const std::map<std::string, EquipPrototype>& equips,
    const std::string& name);
const ItemPrototype* FindItemByName(
    const std::map<std::string, ItemPrototype>& items, const std::string& name);

// Populates each token's currency_level and currency_slot from `equips`.
void FillTokenShelves(const std::map<std::string, EquipPrototype>& equips,
                      std::map<std::string, ItemPrototype>& items);

// Populates each weapon's bow_attack from the same-level bow in `equips`.
void FillBowAttack(std::map<std::string, EquipPrototype>& equips);

class Item {
 public:
  virtual ~Item() = default;
  virtual const std::string& name() const = 0;
};

class StackableItem : public Item {
 public:
  StackableItem(ItemPrototype prototype, int count)
      : prototype_(std::move(prototype)), count_(count) {
  }

  const std::string& name() const override {
    return prototype_.name();
  }
  const ItemPrototype& prototype() const {
    return prototype_;
  }
  int count() const {
    return count_;
  }
  // prototype.max_stack() when > 0, else 200.
  int max_stack() const;
  // Does not clamp; callers keep count in [0, max_stack()].
  void add_count(int delta);

 private:
  ItemPrototype prototype_;
  int count_;
};

class EquipTabItem : public Item {
 public:
  // Star-only gains; pass stars >= 0 to query another star count (-1 =
  // current).
  EquipStats StarForceStatGains(int stars = -1) const;
  EquipStats FlameStatGains() const;
  // Base + scroll + star force + flame + flat soul stats.
  EquipStats stats() const;
  static int MaxStarsForLevel(int required_level);

  const std::string& name() const override {
    return prototype_.name();
  }
  const EquipPrototype& prototype() const {
    return prototype_;
  }
  const Equip& equip_state() const {
    return state_;
  }
  virtual bool is_trace() const {
    return false;
  }
  virtual std::unique_ptr<EquipTabItem> Clone() const = 0;
  // Returns state with `trace` flag set for serialization (equip_state() keeps
  // it clear so trace recovery can copy it into a live item).
  Equip SavedState() const;
  const Potential& potential() const {
    return state_.main_potential();
  }
  const Potential& bonus_potential() const {
    return state_.bonus_potential();
  }
  int stars() const {
    return state_.stars();
  }
  int max_stars() const {
    return MaxStarsForLevel(prototype_.required_level());
  }

 protected:
  EquipTabItem(EquipPrototype prototype, Equip state)
      : prototype_(std::move(prototype)), state_(std::move(state)) {
  }
  EquipPrototype prototype_;
  Equip state_;
};

class EquipTrace : public EquipTabItem {
 public:
  EquipTrace(EquipPrototype prototype, Equip state);
  const std::string& name() const override {
    return display_name_;
  }
  bool is_trace() const override {
    return true;
  }
  std::unique_ptr<EquipTabItem> Clone() const override;

 private:
  std::string display_name_;
};

}  // namespace ms

#endif  // MS_SRC_ITEM_ITEM_H_
