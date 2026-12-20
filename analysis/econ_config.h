#ifndef MS_ANALYSIS_ECON_CONFIG_H_
#define MS_ANALYSIS_ECON_CONFIG_H_

#include <cstdint>
#include <map>
#include <string>

#include "src/protos/boss.pb.h"
#include "src/protos/item.pb.h"

namespace ms {

enum class GrandisCurrencyMode {
  kDefault,
  kByDifficulty,
  kFlat,
};

struct EconConfig {
  double meso_mult = 1.0;
  bool unlimited_meso = false;
  int max_rolls_per_offer = 0;
  bool free_star_replacement = false;
  GrandisCurrencyMode grandis_mode = GrandisCurrencyMode::kDefault;
  int grandis_flat_rolls = 1;
  int bellona_currency_rolls = 0;
  double boss_drop_mult = 1.0;
  int boss_clears_per_day = 1;
  int symbol_daily_mult = 1;
  bool full_sacred_shares = false;
  bool max_symbols = false;
  double hexa_mult = 1.0;
  int exp_mult = 1;
};

// Parses "", "by_difficulty", or "x<N>" (N >= 1).
bool ParseGrandisCurrencyMode(const std::string& text,
                              GrandisCurrencyMode* mode, int* flat_rolls);

bool IsGrandisCurrencyKey(const std::string& key);

// Applies Grandis currency roll overrides and boss drop rate scaling to a
// per-run mutable boss catalog. Leaves soul shards unchanged when scaling rate.
void ApplyBossEconomy(const EconConfig& config,
                      const std::map<std::string, ItemPrototype>& items,
                      std::map<std::string, Boss>& bosses);

// Extra amount to add so `base + ExtraScaled(base, mult) == round(base *
// mult)`.
int64_t ExtraScaled(int64_t base, double mult);

}  // namespace ms

#endif  // MS_ANALYSIS_ECON_CONFIG_H_
