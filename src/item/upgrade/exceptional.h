#ifndef MS_SRC_ITEM_UPGRADE_EXCEPTIONAL_H_
#define MS_SRC_ITEM_UPGRADE_EXCEPTIONAL_H_

#include <cstdint>
#include <optional>

#include "src/protos/equip.pb.h"

namespace ms {

// One Exceptional Enhancement attempt's odds and meso.
struct ExceptionalTry {
  double chance = 0.0;
  int64_t meso = 0;
};

// The attempt from `stage` to stage + 1 with `hammers` hammers, from GMS's
// table: the first stage is sure and free with one; past it, one or two
// hammers. nullopt for any other count or a stage past the table.
std::optional<ExceptionalTry> ExceptionalTryAt(int stage, int hammers);

// What `stages` stages of `rule` add.
EquipStats ExceptionalStats(const ExceptionalEnhancement& rule, int stages);

}  // namespace ms

#endif  // MS_SRC_ITEM_UPGRADE_EXCEPTIONAL_H_
