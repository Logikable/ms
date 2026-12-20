#ifndef MS_ANALYSIS_POWER_ABLATION_H_
#define MS_ANALYSIS_POWER_ABLATION_H_

#include <map>
#include <string>
#include <vector>

#include "analysis/plan/alt_plan.h"
#include "src/character/account/legion.h"
#include "src/character/account/link.h"
#include "src/character/character.h"
#include "src/game_state.h"
#include "src/protos/character.pb.h"
#include "src/protos/skill.pb.h"

namespace ms {

enum class PowerTier { kYear1, kMax };
enum class PowerSchedule { kImmediate, kRealistic };

struct PowerConfig {
  PowerTier tier = PowerTier::kYear1;
  PowerSchedule schedule = PowerSchedule::kImmediate;
  double start_day = 0.0;
  bool conservative = false;
  bool legion = false;
  bool links = false;
  bool consumables = false;
  bool artifact = false;
  bool champion = false;
  bool noblesse = false;
  bool event_buff = false;
  bool misc = false;
  bool v273_hexa = false;
  bool heroic_fd = false;

  bool any() const {
    return conservative || legion || links || consumables || artifact ||
           champion || noblesse || event_buff || misc || v273_hexa || heroic_fd;
  }
};

struct PowerBonusPair {
  PowerBonus always;
  PowerBonus boss;
  PowerBonus consumables;
};

PowerTier ParsePowerTier(const std::string& name);
PowerSchedule ParsePowerSchedule(const std::string& name);
PowerConfig AllMissingPower(PowerTier tier);

// Computes the stat bonuses active for `character` under `config` at sim `day`.
PowerBonusPair ComputePowerBonus(const CharacterInstance& character,
                                 const std::map<std::string, Skill>& skills,
                                 const PowerConfig& config, double day = 365.0);

// Builds the Legion roster (excluding the played character) from real `alts`,
// optionally topping up according to `config` and `day`.
std::vector<LegionMember> BuildLegionRoster(
    const AltLevels& alts, Job main_job, int main_level,
    const PowerConfig& config, double day = 365.0,
    const std::vector<LegionMember>* mules = nullptr);

// Builds the LinkTally from real `alts`, optionally topping up Explorer lines
// according to `config` and `day`.
LinkTally BuildLinkTally(const AltLevels& alts, Job main_job, int main_level,
                         const PowerConfig& config, double day = 365.0);

// Minimum Noblesse SP earned when `config.noblesse` is enabled at `day`, or 0.
int NoblesseSpFloor(int main_level, const PowerConfig& config,
                    double day = 365.0);

// Applies roster, links, Noblesse SP floor, and stat bonuses onto `state`.
// Returns true when any active bonus, Legion roster, or Noblesse floor changed.
bool ApplyPowerConfig(GameState& state, const AltLevels& alts,
                      const PowerConfig& config, double day = 365.0,
                      const std::vector<LegionMember>* mules = nullptr);

// Single-line summary of the active bonus pair for verification output.
std::string FormatPowerBonus(const PowerBonus& bonus);

// Header line matching lines appended by AppendPowerDecomposition.
std::string PowerDecompositionHeader();

// Evaluates the live `state` at `day` against the 5 target bosses (plus a SHEET
// summary row), measuring both existing-system removal ratios and marginal
// addition multipliers for each missing system.
void AppendPowerDecomposition(const GameState& state, const AltLevels& alts,
                              const std::string& branch, unsigned int seed,
                              int day, std::string* out,
                              const std::vector<LegionMember>* mules = nullptr);

}  // namespace ms

#endif  // MS_ANALYSIS_POWER_ABLATION_H_
