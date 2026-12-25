#include "src/character/converted_stat.h"

#include <gtest/gtest.h>

#include <map>
#include <string>

#include "src/combat/damage.h"
#include "src/protos/character.pb.h"
#include "src/protos/skill.pb.h"

namespace ms {
namespace {

// A stat line read on MapleScouter, crit rate at 100%.
OffenseStats Sheet(Job job, int primary, int secondary, int attack,
                   double damage, double boss, double ied, double crit_dmg) {
  OffenseStats offense;
  offense.primary = primary;
  offense.secondary = secondary;
  offense.attack = attack;
  offense.damage_pct = damage;
  offense.boss_pct = boss;
  offense.ied = ied;
  offense.crit_rate = 0.95;
  offense.crit_dmg = crit_dmg;
  offense.final_dmg_pct = BookFinalDamage(job);
  return offense;
}

struct Reading {
  const char* name;
  Job job;
  OffenseStats offense;
  // With every node at 30, and with none.
  double maxed;
  double bare;
};

double Bare(const Reading& r) {
  const double damage = ConvertedDamage(r.job, r.offense);
  return ConvertedScore(damage * HexaDamageShare(r.job, damage, {}));
}

// Stat lines the fit was not made from. The Hero's score was predicted before
// it was read.
TEST(ConvertedStatTest, LandsNearReadingsItWasNotFittedTo) {
  const Reading readings[] = {
      {"Hero 270", JOB_HERO,
       Sheet(JOB_HERO, 71974, 9806, 7033, 0.65, 5.85, 0.9902, 1.0335), 59880,
       41212},
      {"Bishop 280", JOB_BISHOP,
       Sheet(JOB_BISHOP, 91646, 8245, 8514, 1.14, 5.65, 0.9868, 1.08), 70187,
       45558},
  };
  for (const Reading& r : readings) {
    const double score = ConvertedScore(ConvertedDamage(r.job, r.offense));
    EXPECT_NEAR(score / r.maxed, 1.0, 0.02) << r.name;
    EXPECT_NEAR(Bare(r) / r.bare, 1.0, 0.02) << r.name;
  }
}

// Half-built matrices, which only our own fights speak for.
TEST(ConvertedStatTest, PartialMatricesLandNearTheirReadings) {
  auto score = [](Job job, const OffenseStats& offense,
                  const std::map<std::string, int>& nodes) {
    const double damage = ConvertedDamage(job, offense);
    return ConvertedScore(damage * HexaDamageShare(job, damage, nodes));
  };
  auto bow_master = [](int origin, int ascent, int mastery, int boost,
                       int hecate, int common) {
    return std::map<std::string, int>{{"Ascendant Shadow", origin},
                                      {"Flashpoint", ascent},
                                      {"HEXA Hurricane", mastery},
                                      {"HEXA Arrow Stream", mastery},
                                      {"HEXA Quiver Cartridge", mastery},
                                      {"HEXA Speed Mirage", mastery},
                                      {"Inhuman Speed Boost", boost},
                                      {"Quiver Barrage Boost", boost},
                                      {"Silhouette Mirage Boost", boost},
                                      {"Storm of Arrows Boost", boost},
                                      {"Sol Hecate", hecate},
                                      {"HEXA Fury of the Wild", common}};
  };
  EXPECT_NEAR(score(JOB_BOW_MASTER,
                    Sheet(JOB_BOW_MASTER, 73483, 10033, 8112, 0.63, 5.69,
                          0.9901, 1.1035),
                    bow_master(3, 0, 21, 12, 11, 12)) /
                  55511,
              1.0, 0.03);
  EXPECT_NEAR(
      score(JOB_BOW_MASTER,
            Sheet(JOB_BOW_MASTER, 94742, 8420, 9420, 0.75, 5.59, 0.9901, 1.201),
            bow_master(9, 9, 29, 29, 28, 28)) /
          70968,
      1.0, 0.03);
  EXPECT_NEAR(
      score(JOB_NIGHT_LORD,
            Sheet(JOB_NIGHT_LORD, 44033, 5933, 4478, 0.41, 5.54, 0.9576, 0.97),
            {{"Life and Death", 1}}) /
          23177,
      1.0, 0.06);
}

TEST(ConvertedStatTest, TheScoreClimbsWithDamageAtBothEnds) {
  EXPECT_EQ(ConvertedScore(0.0), 0.0);
  double last = 0.0;
  for (double damage = 1e-6; damage < 100.0; damage *= 1.2) {
    const double score = ConvertedScore(damage);
    EXPECT_GT(score, last) << damage;
    last = score;
  }
}

TEST(ConvertedStatTest, ANodeClimbsFromItsFirstLevelToItsLast) {
  EXPECT_EQ(HexaNodeProgress(0.3, 0), 0.0);
  EXPECT_DOUBLE_EQ(HexaNodeProgress(0.3, 1), 0.3);
  EXPECT_EQ(HexaNodeProgress(0.3, 30), 1.0);
  for (int level = 1; level < 30; ++level) {
    EXPECT_LT(HexaNodeProgress(0.3, level), HexaNodeProgress(0.3, level + 1));
  }
}

// Boss defense the character can't get past leaves nothing to score.
TEST(ConvertedStatTest, NoIgnoredDefenseScoresZero) {
  OffenseStats offense =
      Sheet(JOB_HERO, 71974, 9806, 7033, 0.65, 5.85, 0.5, 1.0);
  EXPECT_EQ(ConvertedScore(ConvertedDamage(JOB_HERO, offense)), 0.0);
}

}  // namespace
}  // namespace ms
