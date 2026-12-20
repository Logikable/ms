#include "analysis/fidelity.h"

#include <algorithm>
#include <map>
#include <string>

#include "gtest/gtest.h"
#include "src/fidelity_config.h"
#include "src/item/upgrade/potential.h"
#include "src/protos/mob.pb.h"

namespace ms {
namespace {

TEST(FidelityTest, ApplyFidelityBossSolErdaDividesBy7Or30) {
  std::map<std::string, Boss> bosses;
  bosses["black_mage"].add_difficulties()->set_sol_erda_energy(300);
  bosses["black_mage"].add_difficulties()->set_sol_erda_energy(600);
  bosses["kalos"].add_difficulties()->set_sol_erda_energy(400);
  bosses["kaling"].add_difficulties()->set_sol_erda_energy(500);
  bosses["lotus"].add_difficulties()->set_sol_erda_energy(0);
  bosses["lotus"].add_difficulties()->set_sol_erda_energy(50);

  EXPECT_EQ(ApplyFidelityBossSolErda(bosses), 5);
  EXPECT_EQ(bosses["black_mage"].difficulties(0).sol_erda_energy(), 10);
  EXPECT_EQ(bosses["black_mage"].difficulties(1).sol_erda_energy(), 20);
  EXPECT_EQ(bosses["kalos"].difficulties(0).sol_erda_energy(), 57);
  EXPECT_EQ(bosses["kaling"].difficulties(0).sol_erda_energy(), 71);
  EXPECT_EQ(bosses["lotus"].difficulties(0).sol_erda_energy(), 0);
  EXPECT_EQ(bosses["lotus"].difficulties(1).sol_erda_energy(), 7);
}

TEST(FidelityTest, ApplyFidelityBossMinorFixesPdrShieldAndDamien) {
  std::map<std::string, Mob> mobs;
  mobs["chaos_kalos_phase_1"].set_pdr(330);
  mobs["extreme_kalos_phase_1"].set_pdr(330);
  mobs["damien_phase_1"].set_max_hp(569'520'000'000LL);
  mobs["hard_damien_phase_2"].set_max_hp(7'322'400'000'000LL);
  std::map<std::string, Boss> bosses;
  BossDifficulty* ext = bosses["kaling"].add_difficulties();
  ext->set_name("Extreme");
  Spawn* taowu = ext->add_phases()->add_spawns();
  taowu->set_mob("extreme_taowu");
  taowu->mutable_shield()->set_percent(1.0);

  EXPECT_EQ(ApplyFidelityBossMinor(mobs, bosses), 5);
  EXPECT_EQ(mobs["chaos_kalos_phase_1"].pdr(), 380);
  EXPECT_EQ(mobs["extreme_kalos_phase_1"].pdr(), 380);
  EXPECT_EQ(mobs["damien_phase_1"].max_hp(), 575'400'000'000LL);
  EXPECT_EQ(mobs["hard_damien_phase_2"].max_hp(), 7'398'000'000'000LL);
  EXPECT_DOUBLE_EQ(taowu->shield().percent(), 2.0);
  EXPECT_EQ(ApplyFidelityBossMinor(mobs, bosses), 0);
}

TEST(FidelityTest, EmblemNoBossRemovesBossLinesFromEmblemOnly) {
  auto has = [](const std::vector<PotentialLineType>& v, PotentialLineType t) {
    return std::find(v.begin(), v.end(), t) != v.end();
  };
  EXPECT_EQ(PotentialGroupOf(EQUIP_SLOT_EMBLEM), PotentialGroup::kWeaponry);
  FidelityConfig cfg;
  cfg.emblem_no_boss = true;
  ScopedFidelityConfig guard(cfg);
  EXPECT_EQ(PotentialGroupOf(EQUIP_SLOT_EMBLEM), PotentialGroup::kEmblem);
  EXPECT_EQ(PotentialGroupOf(EQUIP_SLOT_PRIMARY_WEAPON),
            PotentialGroup::kWeaponry);
  auto emb_main = PotentialPool(PotentialTrack::kMain, PotentialGroup::kEmblem,
                                POTENTIAL_RANK_LEGENDARY);
  EXPECT_FALSE(has(emb_main, POTENTIAL_LINE_TYPE_BOSS_DAMAGE_35));
  EXPECT_FALSE(has(emb_main, POTENTIAL_LINE_TYPE_BOSS_DAMAGE_40));
  EXPECT_TRUE(has(emb_main, POTENTIAL_LINE_TYPE_ATTACK_PCT));
  EXPECT_TRUE(has(emb_main, POTENTIAL_LINE_TYPE_IGNORE_DEFENSE_40));
  auto emb_bonus =
      PotentialPool(PotentialTrack::kBonus, PotentialGroup::kEmblem,
                    POTENTIAL_RANK_LEGENDARY);
  EXPECT_FALSE(has(emb_bonus, POTENTIAL_LINE_TYPE_BONUS_BOSS_DAMAGE));
  EXPECT_TRUE(has(emb_bonus, POTENTIAL_LINE_TYPE_ATTACK_PCT));
  auto wpn_main =
      PotentialPool(PotentialTrack::kMain, PotentialGroup::kWeaponry,
                    POTENTIAL_RANK_LEGENDARY);
  EXPECT_TRUE(has(wpn_main, POTENTIAL_LINE_TYPE_BOSS_DAMAGE_40));
}

TEST(FidelityTest, DailyQuestExpAndLevelMultiplier) {
  EXPECT_EQ(DailyQuestExpForLevel(199), 0);
  EXPECT_EQ(DailyQuestExpForLevel(200), 732'132'258LL);
  EXPECT_EQ(DailyQuestExpForLevel(260) - DailyQuestExpForLevel(259),
            16'455'682'080LL);
  EXPECT_EQ(DailyQuestExpForLevel(295) - DailyQuestExpForLevel(294),
            105'641'078'400LL);
  EXPECT_DOUBLE_EQ(ExpLevelMultiplier(0), 1.20);
  EXPECT_DOUBLE_EQ(ExpLevelMultiplier(1), 1.20);
  EXPECT_DOUBLE_EQ(ExpLevelMultiplier(-1), 1.20);
  EXPECT_DOUBLE_EQ(ExpLevelMultiplier(4), 1.10);
  EXPECT_DOUBLE_EQ(ExpLevelMultiplier(-9), 1.05);
  EXPECT_DOUBLE_EQ(ExpLevelMultiplier(10), 1.00);
  EXPECT_NEAR(ExpLevelMultiplier(-20), 0.90, 1e-9);
  EXPECT_NEAR(ExpLevelMultiplier(-45), 0.10, 1e-9);
  EXPECT_NEAR(ExpLevelMultiplier(20), 0.95, 1e-9);
  EXPECT_NEAR(ExpLevelMultiplier(45), 0.70, 1e-9);
}

TEST(FidelityTest, EternalSupplyTrackerAccruesWeeklyFixedRates) {
  EternalSupplyTracker tracker;
  EternalProxyState s;
  s.level = 279;
  s.sacred_power = 500;
  s.best_normal_kaling_sec = 900.0;
  for (int d = 0; d < 7; ++d) {
    auto g = tracker.AdvanceDay(s);
    EXPECT_EQ(g.htbs, 0);
    EXPECT_EQ(g.sgc, 0);
  }
  // Lv 285, 500 SAC, N Kaling + N Bellona (1000s): Malefic (1/wk) + Limbo
  // (1/wk).
  s.level = 285;
  s.best_normal_bellona_sec = 1000.0;
  for (int d = 0; d < 7; ++d) {
    tracker.AdvanceDay(s);
  }
  EXPECT_EQ(tracker.total_htbs, 1);
  EXPECT_EQ(tracker.total_sgc, 1);
  EXPECT_EQ(tracker.days_malefic, 7);
  EXPECT_EQ(tracker.days_limbo, 7);
  EXPECT_EQ(tracker.days_baldrix, 0);

  // Full endgame (Lv 295, 810 SAC, H Bellona + X Kaling): 2/wk HTBS, 6/wk SGC.
  s.level = 295;
  s.sacred_power = 810;
  s.best_hard_bellona_sec = 1000.0;
  s.best_extreme_kaling_sec = 1100.0;
  for (int d = 0; d < 7; ++d) {
    tracker.AdvanceDay(s);
  }
  EXPECT_EQ(tracker.total_htbs, 3);
  EXPECT_EQ(tracker.total_sgc, 7);
}

TEST(FidelityTest, TraceRestorePoolCoreAndPoints) {
  std::map<std::string, EquipSet> sets;
  {
    auto* m = sets["eternal_bowman"].add_members();
    m->set_slot(EQUIP_SLOT_HAT);
    m->mutable_items()->add_name("Eternal Archer Hat");
  }
  {
    auto* m = sets["pitched_boss"].add_members();
    m->set_slot(EQUIP_SLOT_FACE_ACCESSORY);
    m->mutable_items()->add_name("Berserked");
  }
  {
    auto* m = sets["pitched_boss"].add_members();
    m->set_slot(EQUIP_SLOT_BADGE);
    m->mutable_items()->add_name("Genesis Badge");
  }
  EquipPrototype hat;
  hat.set_name("Eternal Archer Hat");
  hat.set_equip_slot(EQUIP_SLOT_HAT);
  EquipPrototype berserked;
  berserked.set_name("Berserked");
  berserked.set_equip_slot(EQUIP_SLOT_FACE_ACCESSORY);
  EquipPrototype badge;
  badge.set_name("Genesis Badge");
  badge.set_equip_slot(EQUIP_SLOT_BADGE);

  EXPECT_EQ(ClassifyTraceItem(badge, sets).tier, TraceTier::kNone);
  EXPECT_EQ(ClassifyTraceItem(hat, sets).trace_points, 2312);
  EXPECT_FALSE(ClassifyTraceItem(hat, sets).core_eligible);
  EXPECT_EQ(ClassifyTraceItem(berserked, sets).trace_points, 1680);
  EXPECT_TRUE(ClassifyTraceItem(berserked, sets).core_eligible);
  EXPECT_EQ(ClassifyTraceItem(berserked, sets).shining_specks, 50);

  TraceRestorePool pool;
  for (int d = 0; d < 140; ++d) {
    pool.AddDailyStarSpecks(260);
    pool.AddDailyBossMissionPoints(200.0, 50.0);  // weekly clamped to 126.
  }
  // 140 * (126/7 + 50/30) = 140 * 19.6667 = 2753.33 -> covers 1 Eternal (2312).
  EXPECT_EQ(pool.AvailableRestores(hat, sets), 1);
  // Berserked uses Star Core first (140*1.08=151.2 shining -> 3 cores).
  EXPECT_TRUE(pool.ConsumeRestore(berserked, sets));
  EXPECT_EQ(pool.restored_core, 1);
  EXPECT_EQ(pool.restored_pts, 0);
  // Eternal uses trace points (not core-eligible).
  EXPECT_TRUE(pool.ConsumeRestore(hat, sets));
  EXPECT_EQ(pool.restored_pts, 1);
  EXPECT_EQ(pool.restored_eternal, 1);
  EXPECT_EQ(pool.AvailableRestores(hat, sets), 0);
}

}  // namespace
}  // namespace ms
