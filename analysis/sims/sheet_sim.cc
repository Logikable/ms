/* sheet_sim: a max-mode character's stat window, split the way a stat
 * calculator asks for it (base, percent, and what the percent skips), so the
 * same character can be typed into one by hand and the answers compared.
 *
 *   bazelisk run //analysis/sims:sheet_sim -- --job=bow_master --level=280
 */
#include <cstdio>
#include <map>
#include <string>

#include "absl/flags/flag.h"
#include "absl/flags/parse.h"
#include "analysis/sim_jobs.h"
#include "analysis/sim_world.h"
#include "src/character/character.h"
#include "src/character/character_stats.h"
#include "src/character/converted_stat.h"
#include "src/combat/damage.h"
#include "src/game_state.h"

ABSL_FLAG(std::string, job, "bow_master", "Branch, as --job spells it.");
ABSL_FLAG(int, level, 280, "Character level.");
ABSL_FLAG(bool, bis, false, "Print --mode=bis's character instead.");
ABSL_FLAG(int, hexa, 0, "Raise every HEXA node reached to this level.");

namespace ms {
namespace {

void Run() {
  Catalogs catalogs = LoadCatalogs();
  Job branch = ParseBranch(absl::GetFlag(FLAGS_job));
  int level = absl::GetFlag(FLAGS_level);
  const JobAdvancement advancement =
      AdvancementForJobStage(branch, StageOf(branch));
  GameState state = absl::GetFlag(FLAGS_bis)
                        ? NewBisState(catalogs, advancement, level, 1)
                        : NewMaxState(catalogs, advancement, level, 1);
  if (absl::GetFlag(FLAGS_hexa) > 0) {
    LearnHexaTo(state, absl::GetFlag(FLAGS_hexa));
  }
  const CharacterInstance& c = state.character;
  DerivedStats d = DerivedStatsFor(c, state.catalogs.skill_catalog(), {}, {},
                                   Activity::kBossing);
  OffenseStats o =
      CharacterOffense(c, state.catalogs.skill_catalog(), Activity::kBossing);
  const EquipStats& worn = c.equip_stats(d.gear);
  std::printf("== %s %d\n", BranchName(branch).c_str(), level);
  std::printf("primary %d secondary %d\n", o.primary, o.secondary);
  const AllocatedStats& ap = c.proto().allocated_stats();
  const int total[4] = {ap.str() + worn.str() + d.skill_stats.str(),
                        ap.dex() + worn.dex() + d.skill_stats.dex(),
                        ap.int_() + worn.int_() + d.skill_stats.int_(),
                        ap.luk() + worn.luk() + d.skill_stats.luk()};
  const char* names[4] = {"STR", "DEX", "INT", "LUK"};
  for (int i = 0; i < 4; ++i) {
    std::printf("%s base %d pct %.1f flat %d total %d\n", names[i],
                d.stat_base[i], 100 * d.stat_share[i],
                total[i] - d.stat_base[i] - d.stat_from_pct[i], total[i]);
  }
  std::printf("ATT base %d pct %.1f | MATT base %d pct %.1f | total %d\n",
              worn.attack() + d.skill_stats.attack(), 100 * d.attack_pct,
              worn.magic_attack() + d.skill_stats.magic_attack(),
              100 * d.magic_attack_pct, o.attack);
  std::printf("dmg %.1f boss %.1f ied %.2f critrate %.1f critdmg %.2f\n",
              100 * o.damage_pct, 100 * o.boss_pct, 100 * o.ied,
              100 * o.crit_rate, 100 * o.crit_dmg);
  std::printf("fd %.2f ier %.1f buffdur %.1f cdr %.1f mastery %.1f\n",
              100 * o.final_dmg_pct, 100 * o.ier, 100 * d.buff_duration_pct,
              d.cooldown_reduction_seconds, 100 * o.mastery);
  std::printf("HEXA Converted %lld\n", static_cast<long long>(HexaConverted(
                                           c, state.catalogs.skill_catalog())));
  for (const auto& [key, skill] : state.catalogs.skills()) {
    if (skill.hexa_node() != 0 && c.skill_level(skill) > 0) {
      std::printf("hexa kind %d %s: %d\n", skill.hexa_node(),
                  skill.name().c_str(), c.skill_level(skill));
    }
  }
}

}  // namespace
}  // namespace ms

int main(int argc, char** argv) {
  absl::ParseCommandLine(argc, argv);
  ms::Run();
  return 0;
}
