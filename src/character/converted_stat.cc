#include "src/character/converted_stat.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>

#include "src/character/character.h"
#include "src/character/character_stats.h"
#include "src/character/job_branch.h"
#include "src/character/matrix/hexa_matrix.h"
#include "src/character/stat_preset.h"
#include "src/combat/constants.h"
#include "src/combat/damage.h"
#include "src/protos/character.pb.h"
#include "src/protos/skill.pb.h"

namespace ms {
namespace {

// The PDR of Grandis bosses, which the score is quoted against.
constexpr double kBossPdr = 3.80;

struct CurvePoint {
  double damage;
  double score;
};

// Eight Bow Master stat lines and the score each was given with every node at
// 30, weakest first. Damage is against the sixth, max mode's Bow Master at 280
// (kReferenceDamage in our formula, final damage left out).
constexpr std::array<CurvePoint, 8> kCurve = {{
    {0.0223, 7350},
    {0.0522, 16377},
    {0.1095, 28696},
    {0.2170, 39302},
    {0.6481, 61409},
    {1.0000, 73460},
    {2.6429, 105310},
    {5.4389, 126930},
}};
constexpr double kReferenceDamage = 6.5758e+10;

// What the readings gave each job. All ten were read on the reference stat
// line, once each, with no nodes.
struct JobFit {
  // The line's 2nd job; see LineOf.
  Job line;
  // What the job's class passives make of the same stat line, against Bow
  // Master's.
  double scale;
  // The share of its maxed damage it deals with no nodes.
  double no_nodes;
  // Our final damage with the 4th job book full and no Genesis weapon, which
  // the score counts as the job's own.
  double final_damage;
};
constexpr JobFit kJobFits[] = {
    {JOB_FIGHTER, 1.100, 0.408, 2.2486},
    {JOB_PAGE, 1.168, 0.346, 0.7717},
    {JOB_SPEARMAN, 1.063, 0.406, 1.8009},
    {JOB_HUNTER, 1.000, 0.430, 0.6123},
    {JOB_CROSSBOWMAN, 1.017, 0.491, 0.7868},
    {JOB_ASSASSIN, 1.144, 0.409, 0.7059},
    {JOB_BANDIT, 1.013, 0.428, 0.6712},
    {JOB_FIRE_POISON_WIZARD, 1.021, 0.467, 1.8879},
    {JOB_ICE_LIGHTNING_WIZARD, 0.983, 0.429, 2.0035},
    {JOB_CLERIC, 1.016, 0.348, 2.3038},
};
// For a character with no 2nd job, whose score is next to nothing.
constexpr JobFit kNoLine = {JOB_UNSPECIFIED, 1.0, 0.42, 0.0};

const JobFit& FitFor(Job job) {
  const Job line = LineOf(job);
  for (const JobFit& fit : kJobFits) {
    if (fit.line == line) {
      return fit;
    }
  }
  return kNoLine;
}

// One node's part of what a maxed matrix adds, and the share of that part its
// first level gives. Measured by //analysis/sims:hexa_share_sim, 2026-12-24;
// re-run it when a node's skill changes.
struct NodeWorth {
  Job job;
  const char* node;
  double share;
  double at_one;
};
constexpr NodeWorth kNodes[] = {
    {JOB_DARK_KNIGHT, "Calamitous Cyclone Boost", 0.037, 0.24},
    {JOB_DARK_KNIGHT, "Dark Halidom", 0.028, 0.00},
    {JOB_DARK_KNIGHT, "Darkness Aura Boost", 0.017, 0.16},
    {JOB_DARK_KNIGHT, "Dead Space", 0.071, 0.63},
    {JOB_DARK_KNIGHT, "HEXA Blitz Shield", 0.059, 0.14},
    {JOB_DARK_KNIGHT, "HEXA Dark Impale", 0.195, 0.35},
    {JOB_DARK_KNIGHT, "HEXA Evil Eye Shock", 0.151, 0.19},
    {JOB_DARK_KNIGHT, "HEXA Gungnir's Descent", 0.222, 0.44},
    {JOB_DARK_KNIGHT, "HEXA Revenge of the Evil Eye", 0.002, 0.20},
    {JOB_DARK_KNIGHT, "Radiant Evil Boost", 0.004, 0.18},
    {JOB_DARK_KNIGHT, "Sol Hecate", 0.130, 0.31},
    {JOB_DARK_KNIGHT, "Spear of Darkness Boost", 0.086, 0.18},
    {JOB_BOW_MASTER, "Ascendant Shadow", 0.114, 0.34},
    {JOB_BOW_MASTER, "Flashpoint", 0.031, 0.00},
    {JOB_BOW_MASTER, "HEXA Arrow Stream", 0.111, 0.26},
    {JOB_BOW_MASTER, "HEXA Fury of the Wild", 0.062, 0.38},
    {JOB_BOW_MASTER, "HEXA Hurricane", 0.167, 0.51},
    {JOB_BOW_MASTER, "HEXA Quiver Cartridge", 0.123, 0.35},
    {JOB_BOW_MASTER, "HEXA Speed Mirage", 0.054, 0.14},
    {JOB_BOW_MASTER, "Inhuman Speed Boost", 0.065, 0.22},
    {JOB_BOW_MASTER, "Quiver Barrage Boost", 0.064, 0.19},
    {JOB_BOW_MASTER, "Silhouette Mirage Boost", 0.035, 0.43},
    {JOB_BOW_MASTER, "Sol Hecate", 0.126, 0.25},
    {JOB_BOW_MASTER, "Storm of Arrows Boost", 0.049, 0.18},
    {JOB_ICE_LIGHTNING_ARCH_MAGE, "Bolt Barrage Boost", 0.037, 0.12},
    {JOB_ICE_LIGHTNING_ARCH_MAGE, "Frost Ark Boost", 0.039, 0.10},
    {JOB_ICE_LIGHTNING_ARCH_MAGE, "Frozen Lightning", 0.074, 0.22},
    {JOB_ICE_LIGHTNING_ARCH_MAGE, "HEXA Arcane Overdrive", 0.056, 0.17},
    {JOB_ICE_LIGHTNING_ARCH_MAGE, "HEXA Chain Lightning", 0.104, 0.33},
    {JOB_ICE_LIGHTNING_ARCH_MAGE, "HEXA Frozen Orb", 0.102, 0.28},
    {JOB_ICE_LIGHTNING_ARCH_MAGE, "HEXA Lightning Orb", 0.187, 0.74},
    {JOB_ICE_LIGHTNING_ARCH_MAGE, "HEXA Thunder Sphere", 0.087, 0.08},
    {JOB_ICE_LIGHTNING_ARCH_MAGE, "Jupiter Thunder Boost", 0.064, 0.23},
    {JOB_ICE_LIGHTNING_ARCH_MAGE, "Parabolic Bolt", 0.044, 0.06},
    {JOB_ICE_LIGHTNING_ARCH_MAGE, "Sol Hecate", 0.161, 0.23},
    {JOB_ICE_LIGHTNING_ARCH_MAGE, "Spirit of Snow Boost", 0.047, 0.12},
    {JOB_NIGHT_LORD, "Dark Lord's Omen Boost", 0.061, 0.21},
    {JOB_NIGHT_LORD, "Deep Strike", 0.041, 0.00},
    {JOB_NIGHT_LORD, "HEXA Assassin's Mark", 0.116, 0.13},
    {JOB_NIGHT_LORD, "HEXA Dark Flare", 0.083, 0.22},
    {JOB_NIGHT_LORD, "HEXA Quad Star", 0.150, 0.50},
    {JOB_NIGHT_LORD, "HEXA Shadow Walker", 0.041, 0.38},
    {JOB_NIGHT_LORD, "HEXA Sudden Raid", 0.085, 0.07},
    {JOB_NIGHT_LORD, "Life and Death", 0.108, 0.24},
    {JOB_NIGHT_LORD, "Shurrikane Boost", 0.034, 0.32},
    {JOB_NIGHT_LORD, "Sol Hecate", 0.155, 0.40},
    {JOB_NIGHT_LORD, "Throw Blasting Boost", 0.058, 0.16},
    {JOB_NIGHT_LORD, "Throwing Star Barrage Boost", 0.067, 0.00},
};

// Bow Master's no-node share read 0.39 on three weak stat lines and 0.43 on the
// reference: the drift between them, over the log of the damage. Only Bow
// Master was read at both ends, so every job is given its drift.
constexpr double kWeakDamage = 0.11;
constexpr double kWeakShare = 0.905;

// kCurve in logs, with the slopes of a monotone cubic through it.
struct Spline {
  std::array<double, kCurve.size()> x{};
  std::array<double, kCurve.size()> y{};
  std::array<double, kCurve.size()> slope{};
};

Spline MakeSpline() {
  constexpr std::size_t kLast = kCurve.size() - 1;
  Spline spline;
  for (std::size_t i = 0; i <= kLast; ++i) {
    spline.x[i] = std::log(kCurve[i].damage);
    spline.y[i] = std::log(kCurve[i].score);
  }
  auto width = [&](std::size_t i) { return spline.x[i + 1] - spline.x[i]; };
  auto chord = [&](std::size_t i) {
    return (spline.y[i + 1] - spline.y[i]) / width(i);
  };
  spline.slope[0] = chord(0);
  spline.slope[kLast] = chord(kLast - 1);
  for (std::size_t i = 1; i < kLast; ++i) {
    const double before = width(i - 1);
    const double after = width(i);
    spline.slope[i] = 3.0 * (before + after) /
                      ((2.0 * after + before) / chord(i - 1) +
                       (after + 2.0 * before) / chord(i));
  }
  return spline;
}

}  // namespace

double ConvertedScore(double damage) {
  if (damage <= 0.0) {
    return 0.0;
  }
  static const Spline spline = MakeSpline();
  constexpr std::size_t kLast = kCurve.size() - 1;
  const double x = std::log(damage);
  // Past either end the last slope carries on.
  if (x <= spline.x[0]) {
    return std::exp(spline.y[0] + (x - spline.x[0]) * spline.slope[0]);
  }
  if (x >= spline.x[kLast]) {
    return std::exp(spline.y[kLast] +
                    (x - spline.x[kLast]) * spline.slope[kLast]);
  }
  std::size_t i = 0;
  while (x > spline.x[i + 1]) {
    ++i;
  }
  const double width = spline.x[i + 1] - spline.x[i];
  const double t = (x - spline.x[i]) / width;
  const double t2 = t * t;
  const double t3 = t2 * t;
  return std::exp((2 * t3 - 3 * t2 + 1) * spline.y[i] +
                  (t3 - 2 * t2 + t) * width * spline.slope[i] +
                  (3 * t2 - 2 * t3) * spline.y[i + 1] +
                  (t3 - t2) * width * spline.slope[i + 1]);
}

double ConvertedDamage(Job job, const OffenseStats& offense) {
  const JobFit& fit = FitFor(job);
  const double crit = std::min(1.0, kBaseCritRate + offense.crit_rate);
  double damage = (4.0 * offense.primary + offense.secondary) * offense.attack;
  damage *= 1.0 + offense.damage_pct + offense.boss_pct;
  damage *= 1.0 + crit * (kBaseCritDamage + offense.crit_dmg);
  damage *= std::max(0.0, 1.0 - kBossPdr * (1.0 - offense.ied));
  damage *= (1.0 + offense.final_dmg_pct) / (1.0 + fit.final_damage);
  return damage / kReferenceDamage * fit.scale;
}

double BookFinalDamage(Job job) {
  return FitFor(job).final_damage;
}

double HexaNodeProgress(double at_one, int level) {
  // The share of a node's climb from 1 that comes before its last level.
  constexpr double kBeforeLast = 0.9;
  if (level <= 0) {
    return 0.0;
  }
  if (level >= kHexaNodeMaxLevel) {
    return 1.0;
  }
  return at_one +
         (1.0 - at_one) * kBeforeLast * (level - 1) / (kHexaNodeMaxLevel - 1);
}

double HexaDamageShare(Job job, double damage,
                       const std::map<std::string, int>& node_levels) {
  double gained = 0.0;
  double worth = 0.0;
  for (const NodeWorth& node : kNodes) {
    if (node.job != job) {
      continue;
    }
    worth += node.share;
    std::map<std::string, int>::const_iterator held =
        node_levels.find(node.node);
    if (held != node_levels.end()) {
      gained += node.share * HexaNodeProgress(node.at_one, held->second);
    }
  }
  if (worth > 0.0) {
    gained /= worth;
  }
  const double strength =
      damage <= kWeakDamage
          ? 0.0
          : std::min(1.0, 1.0 - std::log(damage) / std::log(kWeakDamage));
  const double bare =
      FitFor(job).no_nodes * (kWeakShare + (1.0 - kWeakShare) * strength);
  return bare + (1.0 - bare) * gained;
}

int64_t HexaConverted(const CharacterInstance& character,
                      const std::map<std::string, Skill>& skills,
                      Activity preset, std::optional<StatPreset> gear) {
  const Job job = character.proto().job();
  const StatPreset worn =
      gear.value_or(character.SlotFor(PresetKind::kEquip, preset));
  const double damage = ConvertedDamage(
      job, CharacterOffense(character, skills, Activity::kBossing, worn));
  std::map<std::string, int> nodes;
  for (const std::pair<const std::string, Skill>& entry : skills) {
    if (entry.second.hexa_node() != HEXA_NODE_KIND_UNSPECIFIED) {
      nodes[entry.second.name()] = character.skill_level(entry.second);
    }
  }
  return std::llround(
      ConvertedScore(damage * HexaDamageShare(job, damage, nodes)));
}

}  // namespace ms
