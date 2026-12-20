#ifndef MS_SRC_FIDELITY_CONFIG_H_
#define MS_SRC_FIDELITY_CONFIG_H_

namespace ms {

// Runtime switches restoring GMS v273 behavior for diagnosis counterfactuals.
// All fields default to false so normal gameplay and sims are unchanged.
struct FidelityConfig {
  bool heroic_fd = false;
  bool fix_wap_meso = false;
  bool equip_drop_cap = false;
  bool emblem_no_boss = false;
  bool exp_level_mult = false;
};

// Returns the active fidelity configuration (set once at startup before any
// ParallelFor; tests may use ScopedFidelityConfig).
const FidelityConfig& GetFidelityConfig();
void SetFidelityConfig(const FidelityConfig& config);

class ScopedFidelityConfig {
 public:
  explicit ScopedFidelityConfig(const FidelityConfig& config)
      : prev_(GetFidelityConfig()) {
    SetFidelityConfig(config);
  }
  ~ScopedFidelityConfig() {
    SetFidelityConfig(prev_);
  }
  ScopedFidelityConfig(const ScopedFidelityConfig&) = delete;
  ScopedFidelityConfig& operator=(const ScopedFidelityConfig&) = delete;

 private:
  FidelityConfig prev_;
};

// GMS v252-v273 Heroic world passive Final Damage bonus (skill 80000186).
double HeroicFinalDamage(int level);

// GMS v273 mob level-difference EXP final multiplier (player_level -
// mob_level).
double ExpLevelMultiplier(int level_diff);

}  // namespace ms

#endif  // MS_SRC_FIDELITY_CONFIG_H_
