/* Mutable live equipment instance (subclass of EquipTabItem in item.h).
 */
#ifndef MS_SRC_ITEM_EQUIP_INSTANCE_H_
#define MS_SRC_ITEM_EQUIP_INSTANCE_H_

#include <cstdint>
#include <memory>
#include <random>

#include "src/item/item.h"
#include "src/item/upgrade/flame.h"
#include "src/item/upgrade/potential.h"
#include "src/item/upgrade/soul.h"
#include "src/protos/equip.pb.h"
#include "src/protos/scroll.pb.h"

namespace ms {

enum ScrollOutcome : int { kScrollSuccess, kScrollFail, kScrollNoSlots };

// GMS cutoffs: T1 < 75, T2 75-114, T3 >= 115.
ScrollTier TierForLevel(int required_level);

ScrollTarget TargetForSlot(EquipSlot slot);

enum StarForceOutcome {
  kStarForceSuccess,
  kStarForceFail,
  kStarForceDestroy,
  kStarForceNoMeso  // Refused before rolling; nothing spent.
};

constexpr int kMaxStarForce = 30;

// Rates in hundredths of a percent (10000 = 100%).
struct StarForceRate {
  int success;
  int destroy;
};

// Rebuilds an EquipInstance or EquipTrace from saved state's `trace` flag.
std::unique_ptr<EquipTabItem> EquipItemFromState(const EquipPrototype& proto,
                                                 const Equip& state);

enum class RollOutcome {
  kRefused,  // Nothing spent.
  kFailed,
  kSucceeded,
};

class EquipInstance : public EquipTabItem {
 public:
  // Omitted state initializes via FreshEquip(prototype).
  explicit EquipInstance(const EquipPrototype& prototype,
                         const Equip& state = {});
  std::unique_ptr<EquipTabItem> Clone() const override;

  ScrollOutcome Scroll(const ms::Scroll& scroll, std::mt19937& rng);

  // Caller removes the item on kStarForceDestroy; returns kStarForceFail at
  // max_stars().
  StarForceOutcome StarForce(std::mt19937& rng);

  // Free roll; caller charges meso. Returns false if !CanCube().
  bool Cube(CubeType cube, std::mt19937& rng);

  void SetPotential(PotentialTrack track, const Potential& potential) {
    *MutablePotentialOf(state_, track) = potential;
  }

  bool CanCube() const {
    return SlotTakesPotential(prototype_.equip_slot()) &&
           Supports(prototype_, UPGRADE_CUBE);
  }

  bool CanFlame() const {
    return SlotTakesFlame(prototype_.equip_slot()) &&
           Supports(prototype_, UPGRADE_FLAME);
  }

  void SetFlame(const FlameLines& lines) {
    *state_.mutable_flame() = lines;
  }

  bool CanTakeSoul() const {
    return TakesSoul(prototype_);
  }

  void SetSoul(const Soul& soul) {
    *state_.mutable_soul() = soul;
  }

  // {0, 0} if out of range.
  static StarForceRate RateAt(int stars);

  // Stars restored from a destroyed trace (0 below 15 stars).
  static int RecoveryStars(int original_stars);

  bool CanStarForce() const {
    return Supports(prototype_, UPGRADE_STAR_FORCE) &&
           state_.remaining_upgrade_slots() == 0 &&
           state_.stars() < max_stars();
  }
};

}  // namespace ms

#endif  // MS_SRC_ITEM_EQUIP_INSTANCE_H_
