#ifndef MS_ANALYSIS_FIDELITY_H_
#define MS_ANALYSIS_FIDELITY_H_

#include <cstdint>
#include <map>
#include <string>

#include "src/protos/boss.pb.h"
#include "src/protos/equip.pb.h"
#include "src/protos/equip_set.pb.h"
#include "src/protos/mob.pb.h"

namespace ms {

// Divides boss Sol Erda Energy by 30 (black_mage, monthly) or 7 (all others,
// weekly) to match daily reset cadence (matching crystal meso). Returns the
// number of boss difficulties updated.
int ApplyFidelityBossSolErda(std::map<std::string, Boss>& bosses);

// Applies minor easier-than-GMS boss data fixes: Chaos/Extreme Kalos P1 PDR
// 330 -> 380, Extreme Kaling Taowu shield 1% -> 2%, and Damien N/H live wiki HP
// (575.4B/246.6B, 17.262T/7.398T). Returns count of fields updated.
int ApplyFidelityBossMinor(std::map<std::string, Mob>& mobs,
                           std::map<std::string, Boss>& bosses);

// Total GMS v273 once-per-day-per-world EXP across all unlocked Arcane River,
// Tenebris, and Grandis daily quests at `level` (maplestorywiki.net rev
// 544189-556221).
int64_t DailyQuestExpForLevel(int level);

// Progress snapshot used to gate proxy Eternal piece supply for the 4 GMS v273
// bosses absent from ms (Malefic Star, Limbo, Baldrix, Jupiter). A clear time
// > 0 means that proxy boss has been cleared at least once (fastest seconds).
struct EternalProxyState {
  int level = 0;
  int sacred_power = 0;
  double best_normal_kaling_sec = 0.0;
  double best_normal_bellona_sec = 0.0;
  double best_hard_kaling_sec = 0.0;
  double best_hard_fa_sec = 0.0;
  double best_extreme_kalos_sec = 0.0;
  double best_hard_bellona_sec = 0.0;
  double best_extreme_kaling_sec = 0.0;
};

struct EternalGrant {
  int htbs = 0;  // Hat/Top/Bottom/Shoulder (kalos_residual_determination)
  int sgc = 0;   // Shoes/Gloves/Cape (enduring_vengeance)
};

// Accumulates GMS Heroic instanced fixed Eternal piece rates (1/7 Normal, 2/7
// Hard per day) for Malefic Star, Limbo, Baldrix, and Jupiter when the player
// meets level, SAC requirement, and an equivalent-HP proxy boss clear.
class EternalSupplyTracker {
 public:
  EternalGrant AdvanceDay(const EternalProxyState& s);

  int days_malefic = 0;
  int days_limbo = 0;
  int days_baldrix = 0;
  int days_jupiter = 0;
  int total_htbs = 0;
  int total_sgc = 0;

 private:
  double acc_htbs_ = 0.0;
  double acc_sgc_ = 0.0;
};

enum class TraceTier {
  kNone,
  kStandard,
  kDawn,
  kPitched,
  kEternal,
  kBrilliant,
};

struct TraceCostSpec {
  TraceTier tier = TraceTier::kNone;
  int trace_points = 0;  // 0 if not eligible.
  bool core_eligible = false;
  int shining_specks = 0;
};

// Classifies an equipment prototype for GMS Core Restoration & Trace
// Restoration (Star_Force_Enhancement.wiki rev 556180). Badges are ineligible.
TraceCostSpec ClassifyTraceItem(const EquipPrototype& proto,
                                const std::map<std::string, EquipSet>& sets);

// Models GMS-only Core Restoration (12 Mysterious Star Speck Boxes/day;
// community mean 1.31 Star Specks + 0.09 Shining Star Specks per box) and Trace
// Restoration (weekly solo boss missions capped at 126 pts/wk + monthly Black
// Mage 42/50 pts/mo; pool cap 5,000 pts per GMS v269).
class TraceRestorePool {
 public:
  void AddDailyStarSpecks(int level);
  void AddDailyBossMissionPoints(double weekly_pts, double monthly_bm_pts);
  int AvailableRestores(const EquipPrototype& proto,
                        const std::map<std::string, EquipSet>& sets) const;
  bool ConsumeRestore(const EquipPrototype& proto,
                      const std::map<std::string, EquipSet>& sets);

  static std::pair<double, double> BossMissionPointsFor(
      const std::string& label);

  double star_specks = 0.0;
  double shining_specks = 0.0;
  double trace_points = 0.0;
  double trace_points_earned = 0.0;
  int restored_core = 0;
  int restored_pts = 0;
  int restored_eternal = 0;
  int restored_pitched = 0;
  int restored_arcane = 0;
  int restored_while_bag_full = 0;
  int skipped_bag_blocked = 0;
};

}  // namespace ms

#endif  // MS_ANALYSIS_FIDELITY_H_
