/* Currencies (spell traces, shop tokens, soul shards): unbounded balances held
 * outside the Etc tab and keyed by display name.
 */
#ifndef MS_SRC_ITEM_CURRENCY_H_
#define MS_SRC_ITEM_CURRENCY_H_

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "google/protobuf/map.h"
#include "src/protos/item.pb.h"

namespace ms {

bool IsCurrency(const ItemPrototype& proto);

class CurrencyAmount {
 public:
  CurrencyAmount(ItemPrototype prototype, int64_t count)
      : prototype_(std::move(prototype)), count_(count) {
  }

  const std::string& name() const {
    return prototype_.name();
  }
  const ItemPrototype& prototype() const {
    return prototype_;
  }
  int64_t count() const {
    return count_;
  }
  // Does not clamp; callers keep count >= 0.
  void add_count(int64_t delta) {
    count_ += delta;
  }

 private:
  ItemPrototype prototype_;
  int64_t count_;
};

// Sorted non-zero currency balances (zero balances are removed).
class CurrencyPurse {
 public:
  void Add(const ItemPrototype& proto, int64_t count);
  int64_t Count(const std::string& name) const;
  bool Spend(const std::string& name, int64_t count);
  bool Holds(const std::string& name) const;

  const std::vector<CurrencyAmount>& entries() const {
    return entries_;
  }

  // Drops names missing from `by_name`.
  void RestoreFrom(const google::protobuf::Map<std::string, int64_t>& saved,
                   const std::map<std::string, const ItemPrototype*>& by_name);
  google::protobuf::Map<std::string, int64_t> ToProto() const;

 private:
  // Re-sorted on every mutation because balance is a sort key.
  void Sort();

  std::vector<CurrencyAmount> entries_;
};

// Indices into `purse.entries()` matching `kind`.
std::vector<int> CurrenciesOf(const CurrencyPurse& purse, ItemKind kind);

}  // namespace ms

#endif  // MS_SRC_ITEM_CURRENCY_H_
