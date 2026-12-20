#include "analysis/econ_config.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <string>

#include "absl/strings/numbers.h"
#include "absl/strings/string_view.h"
#include "src/protos/boss.pb.h"
#include "src/protos/item.pb.h"
#include "src/protos/mob.pb.h"

namespace ms {
namespace {

bool IsSoulShard(const std::map<std::string, ItemPrototype>& items,
                 const MobDrop& drop) {
  if (!drop.has_item()) {
    return false;
  }
  auto it = items.find(drop.item());
  return it != items.end() && it->second.kind() == ITEM_KIND_SOUL_SHARD;
}

}  // namespace

bool ParseGrandisCurrencyMode(const std::string& text,
                              GrandisCurrencyMode* mode, int* flat_rolls) {
  if (text.empty()) {
    *mode = GrandisCurrencyMode::kDefault;
    *flat_rolls = 1;
    return true;
  }
  if (text == "by_difficulty") {
    *mode = GrandisCurrencyMode::kByDifficulty;
    *flat_rolls = 1;
    return true;
  }
  int n = 0;
  if (text.size() >= 2 && (text[0] == 'x' || text[0] == 'X') &&
      absl::SimpleAtoi(absl::string_view(text).substr(1), &n) && n >= 1) {
    *mode = GrandisCurrencyMode::kFlat;
    *flat_rolls = n;
    return true;
  }
  return false;
}

bool IsGrandisCurrencyKey(const std::string& key) {
  return key == "kalos_residual_determination" ||
         key == "echo_of_ancient_resolve" ||
         key == "ferocious_beast_entanglement_ring" ||
         key == "enduring_vengeance";
}

void ApplyBossEconomy(const EconConfig& config,
                      const std::map<std::string, ItemPrototype>& items,
                      std::map<std::string, Boss>& bosses) {
  const bool change_rolls =
      config.grandis_mode != GrandisCurrencyMode::kDefault;
  const bool change_bellona = config.bellona_currency_rolls > 0;
  const bool change_rate = config.boss_drop_mult != 1.0;
  if (!change_rolls && !change_bellona && !change_rate) {
    return;
  }
  for (auto& [boss_key, boss] : bosses) {
    for (int d = 0; d < boss.difficulties_size(); ++d) {
      BossDifficulty* diff = boss.mutable_difficulties(d);
      for (int i = 0; i < diff->drops_size(); ++i) {
        MobDrop* drop = diff->mutable_drops(i);
        if (drop->has_item()) {
          if (change_rolls && IsGrandisCurrencyKey(drop->item())) {
            if (config.grandis_mode == GrandisCurrencyMode::kByDifficulty) {
              drop->set_rolls(d + 1);
            } else if (config.grandis_mode == GrandisCurrencyMode::kFlat) {
              drop->set_rolls(std::max(1, config.grandis_flat_rolls));
            }
          }
          if (change_bellona && drop->item() == "enduring_vengeance") {
            drop->set_rolls(config.bellona_currency_rolls);
          }
        }
        if (change_rate && drop->per_kill() > 0.0 &&
            !IsSoulShard(items, *drop)) {
          drop->set_per_kill(drop->per_kill() * config.boss_drop_mult);
        }
      }
    }
  }
}

int64_t ExtraScaled(int64_t base, double mult) {
  if (base <= 0 || mult == 1.0) {
    return 0;
  }
  return static_cast<int64_t>(
      std::llround(static_cast<double>(base) * (mult - 1.0)));
}

}  // namespace ms
