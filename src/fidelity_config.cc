#include "src/fidelity_config.h"

#include <algorithm>
#include <atomic>

namespace ms {
namespace {

std::atomic<bool> g_heroic_fd{false};
std::atomic<bool> g_fix_wap_meso{false};
std::atomic<bool> g_equip_drop_cap{false};
std::atomic<bool> g_emblem_no_boss{false};
std::atomic<bool> g_exp_level_mult{false};

}  // namespace

const FidelityConfig& GetFidelityConfig() {
  thread_local FidelityConfig cfg;
  cfg.heroic_fd = g_heroic_fd.load(std::memory_order_relaxed);
  cfg.fix_wap_meso = g_fix_wap_meso.load(std::memory_order_relaxed);
  cfg.equip_drop_cap = g_equip_drop_cap.load(std::memory_order_relaxed);
  cfg.emblem_no_boss = g_emblem_no_boss.load(std::memory_order_relaxed);
  cfg.exp_level_mult = g_exp_level_mult.load(std::memory_order_relaxed);
  return cfg;
}

void SetFidelityConfig(const FidelityConfig& config) {
  g_heroic_fd.store(config.heroic_fd, std::memory_order_relaxed);
  g_fix_wap_meso.store(config.fix_wap_meso, std::memory_order_relaxed);
  g_equip_drop_cap.store(config.equip_drop_cap, std::memory_order_relaxed);
  g_emblem_no_boss.store(config.emblem_no_boss, std::memory_order_relaxed);
  g_exp_level_mult.store(config.exp_level_mult, std::memory_order_relaxed);
}

double HeroicFinalDamage(int level) {
  if (level >= 250) {
    return 0.45;
  }
  if (level >= 200) {
    return 0.35;
  }
  if (level >= 150) {
    return 0.25;
  }
  if (level >= 100) {
    return 0.20;
  }
  return 0.15;
}

double ExpLevelMultiplier(int level_diff) {
  const int abs_diff = level_diff < 0 ? -level_diff : level_diff;
  if (abs_diff <= 1) {
    return 1.20;
  }
  if (abs_diff <= 4) {
    return 1.10;
  }
  if (abs_diff <= 9) {
    return 1.05;
  }
  if (abs_diff == 10) {
    return 1.00;
  }
  if (level_diff < 0) {
    // 11..20 levels below: 0.99 down to 0.90 (-0.01/level).
    if (abs_diff <= 20) {
      return 1.00 - 0.01 * (abs_diff - 10);
    }
    // 21..40 levels below: 0.70 down to 0.10 (-0.03/level? wiki: 0.70..0.10).
    if (abs_diff <= 40) {
      return std::max(0.10, 0.70 - 0.03 * (abs_diff - 21));
    }
    return 0.10;
  }
  // 11..20 levels above: 0.99 down to 0.95 (approx -0.005/level, 19-20 = 0.95).
  if (abs_diff <= 20) {
    return std::max(0.95, 1.00 - 0.005 * (abs_diff - 10));
  }
  // 21..40 levels above: 0.89 down to 0.70 (-0.01/level).
  if (abs_diff <= 40) {
    return std::max(0.70, 0.89 - 0.01 * (abs_diff - 21));
  }
  return 0.70;
}

}  // namespace ms
