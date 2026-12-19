#include "src/item/upgrade/exceptional.h"

#include <cstdint>
#include <optional>
#include <vector>

#include "src/item/equip_stats.h"
#include "src/protos/equip.pb.h"

namespace ms {

std::optional<ExceptionalTry> ExceptionalTryAt(int stage, int hammers) {
  // GMS: 1->2 is 50% for 2.5B a hammer, 2->3 is 25% for 5B a hammer.
  if (stage == 0) {
    return hammers == 1 ? std::optional<ExceptionalTry>({1.0, 0})
                        : std::nullopt;
  }
  if ((stage != 1 && stage != 2) || hammers < 1 || hammers > 2) {
    return std::nullopt;
  }
  const double chance = stage == 1 ? 0.5 : 0.25;
  const int64_t meso = stage == 1 ? 2'500'000'000 : 5'000'000'000;
  return ExceptionalTry{chance * hammers, meso * hammers};
}

EquipStats ExceptionalStats(const ExceptionalEnhancement& rule, int stages) {
  std::vector<EquipStats> sources(stages, rule.per_stage());
  return SumEquipStats(sources);
}

}  // namespace ms
