#include "analysis/power_ablation.h"

#include <random>
#include <string>

#include "analysis/sim_world.h"
#include "gtest/gtest.h"
#include "src/character/account/legion.h"
#include "src/character/character_stats.h"
#include "src/combat/damage.h"
#include "src/item/equip_instance.h"
#include "src/protos/character.pb.h"
#include "src/protos/equip.pb.h"

namespace ms {
namespace {

const Catalogs& SharedCatalogs() {
  static const Catalogs* const c = new Catalogs(LoadCatalogs());
  return *c;
}

TEST(PowerAblationTest, DefaultConfigIsNoOp) {
  GameState base =
      NewMaxState(SharedCatalogs(), JOB_ADVANCEMENT_BOW_MASTER, 260, 1);
  GameState with =
      NewMaxState(SharedCatalogs(), JOB_ADVANCEMENT_BOW_MASTER, 260, 1);
  PowerConfig cfg;
  EXPECT_FALSE(cfg.any());
  ApplyPowerConfig(with, {}, cfg);
  const DerivedStats a =
      DerivedStatsFor(base.character, base.skills, {}, {}, Activity::kBossing);
  const DerivedStats b =
      DerivedStatsFor(with.character, with.skills, {}, {}, Activity::kBossing);
  EXPECT_EQ(a.skill_stats.dex(), b.skill_stats.dex());
  EXPECT_EQ(a.skill_stats.attack(), b.skill_stats.attack());
  EXPECT_DOUBLE_EQ(a.boss_pct, b.boss_pct);
  EXPECT_DOUBLE_EQ(a.crit_dmg, b.crit_dmg);
  EXPECT_DOUBLE_EQ(a.ied, b.ied);
  EXPECT_DOUBLE_EQ(a.final_dmg_pct, b.final_dmg_pct);
}

TEST(PowerAblationTest, StackingRulesFlatVsFinalAndMultiplicative) {
  GameState state = NewState(SharedCatalogs(), 1);
  Character proto = state.character.ToProto();
  proto.set_job(JOB_HERO);
  proto.set_job_stage(4);
  proto.set_level(260);
  proto.mutable_allocated_stats()->set_str(1000);
  Equip hat;
  hat.set_equip_name("Eternal Knight Helm");
  PotentialLine* line = hat.mutable_main_potential()->add_lines();
  line->set_type(POTENTIAL_LINE_TYPE_STR_PCT);
  line->set_rank(POTENTIAL_RANK_LEGENDARY);
  hat.mutable_main_potential()->set_rank(POTENTIAL_RANK_LEGENDARY);
  proto.mutable_equip_presets()->clear_presets();
  (*proto.mutable_equip_presets()
        ->add_presets()
        ->mutable_equipped())[EQUIP_SLOT_HAT] = hat;
  state.character.RestoreFrom(proto, state.equips, state.items);

  const DerivedStats base = DerivedStatsFor(state.character, state.skills, {},
                                            {}, Activity::kBossing);

  PowerBonus bonus;
  bonus.flat_stat[0] = 100;
  bonus.final_stat[0] = 100;
  bonus.ied = 0.20;
  bonus.final_dmg_pct = 0.50;
  state.character.set_power_bonus(bonus, PowerBonus());

  const DerivedStats after = DerivedStatsFor(state.character, state.skills, {},
                                             {}, Activity::kBossing);
  // 100 flat * (1 + 0.13) = 113 on Lv250 Legendary, plus 100 final = 213.
  EXPECT_NEAR(after.skill_stats.str() - base.skill_stats.str(), 213, 1);
  EXPECT_NEAR(after.ied, CombineIgnoredDefense(base.ied, 0.20), 1e-12);
  EXPECT_NEAR(after.final_dmg_pct, (1.0 + base.final_dmg_pct) * 1.50 - 1.0,
              1e-12);
}

TEST(PowerAblationTest, ConsumablesBossOnlyAndNetSharpEyes) {
  GameState bm =
      NewMaxState(SharedCatalogs(), JOB_ADVANCEMENT_BOW_MASTER, 260, 1);
  GameState nl =
      NewMaxState(SharedCatalogs(), JOB_ADVANCEMENT_NIGHT_LORD, 260, 1);
  if (bm.character.ConsumableActive(CONSUMABLE_TYPE_OTHER_CONSUMABLES)) {
    bm.character.ToggleConsumable(CONSUMABLE_TYPE_OTHER_CONSUMABLES);
  }
  if (nl.character.ConsumableActive(CONSUMABLE_TYPE_OTHER_CONSUMABLES)) {
    nl.character.ToggleConsumable(CONSUMABLE_TYPE_OTHER_CONSUMABLES);
  }
  PowerConfig cfg;
  cfg.consumables = true;
  cfg.tier = PowerTier::kYear1;
  const PowerBonusPair bm_b = ComputePowerBonus(bm.character, bm.skills, cfg);
  const PowerBonusPair nl_b = ComputePowerBonus(nl.character, nl.skills, cfg);
  EXPECT_TRUE(bm_b.always.empty());
  EXPECT_TRUE(bm_b.boss.empty());
  EXPECT_GT(bm_b.consumables.attack, 220);
  EXPECT_LT(bm_b.consumables.attack, 290);
  // Bow Master already has real Sharp Eyes (~15-16.5% CD), so Sayram's adds
  // much less incremental CD than on Night Lord (DSE 8% CD).
  EXPECT_LT(bm_b.consumables.crit_dmg, nl_b.consumables.crit_dmg - 0.05);
  // I/L has Meditation, which reduces Collector's Elixir net ATT.
  GameState il = NewMaxState(SharedCatalogs(),
                             JOB_ADVANCEMENT_ICE_LIGHTNING_ARCH_MAGE, 260, 1);
  if (il.character.ConsumableActive(CONSUMABLE_TYPE_OTHER_CONSUMABLES)) {
    il.character.ToggleConsumable(CONSUMABLE_TYPE_OTHER_CONSUMABLES);
  }
  const PowerBonusPair il_b = ComputePowerBonus(il.character, il.skills, cfg);
  EXPECT_LT(il_b.consumables.attack, nl_b.consumables.attack);

  ApplyPowerConfig(nl, {}, cfg);
  const DerivedStats farm =
      DerivedStatsFor(nl.character, nl.skills, {}, {}, Activity::kFarming);
  nl.character.set_power_bonus(PowerBonus(), PowerBonus());
  const DerivedStats farm_base =
      DerivedStatsFor(nl.character, nl.skills, {}, {}, Activity::kFarming);
  EXPECT_EQ(farm.skill_stats.attack(), farm_base.skill_stats.attack());
  EXPECT_DOUBLE_EQ(farm.boss_pct, farm_base.boss_pct);
}

TEST(PowerAblationTest, LegionRosterDoesNotDuplicateExplorers) {
  AltLevels alts = {{JOB_FIGHTER, 120}, {JOB_CLERIC, 210}};
  PowerConfig y1;
  y1.legion = true;
  y1.tier = PowerTier::kYear1;
  std::vector<LegionMember> roster =
      BuildLegionRoster(alts, JOB_HUNTER, 280, y1);
  EXPECT_EQ(roster.size(), 41u);
  int fighters = 0;
  for (const LegionMember& m : roster) {
    if (m.job == JOB_FIGHTER) {
      ++fighters;
      EXPECT_EQ(m.level, 200);
    }
    if (m.job == JOB_CLERIC) {
      EXPECT_EQ(m.level, 210);
    }
  }
  EXPECT_EQ(fighters, 1);
  roster.push_back({JOB_BOW_MASTER, 280});
  const LegionSummary summary = SummarizeLegion(roster);
  EXPECT_GE(summary.legion_level, 8600);
  EXPECT_GE(summary.points, 150);
}

TEST(PowerAblationTest, NoblesseFloorAndHeroicFdExcludedFromAll) {
  const PowerConfig all = AllMissingPower(PowerTier::kYear1);
  EXPECT_TRUE(all.legion);
  EXPECT_TRUE(all.links);
  EXPECT_FALSE(all.consumables);
  EXPECT_TRUE(all.artifact);
  EXPECT_TRUE(all.champion);
  EXPECT_TRUE(all.noblesse);
  EXPECT_TRUE(all.event_buff);
  EXPECT_TRUE(all.misc);
  EXPECT_FALSE(all.heroic_fd);
  EXPECT_FALSE(all.v273_hexa);
  EXPECT_EQ(NoblesseSpFloor(100, all), 0);
  EXPECT_EQ(NoblesseSpFloor(260, all), 55);
  EXPECT_EQ(NoblesseSpFloor(260, AllMissingPower(PowerTier::kMax)), 60);
  // Champion's Renown lives on champion's boss bonus, not consumables.
  GameState bm =
      NewMaxState(SharedCatalogs(), JOB_ADVANCEMENT_BOW_MASTER, 260, 1);
  PowerConfig champ;
  champ.champion = true;
  champ.tier = PowerTier::kYear1;
  const PowerBonusPair cb = ComputePowerBonus(bm.character, bm.skills, champ);
  EXPECT_EQ(cb.always.attack, 20);
  EXPECT_EQ(cb.boss.attack, 15);
  EXPECT_DOUBLE_EQ(cb.boss.boss_pct, 0.06);
}

TEST(PowerAblationTest, ConsumablesSwitchDoesNotStackWithOtherConsumables) {
  GameState ref =
      NewMaxState(SharedCatalogs(), JOB_ADVANCEMENT_NIGHT_LORD, 260, 1);
  GameState nl =
      NewMaxState(SharedCatalogs(), JOB_ADVANCEMENT_NIGHT_LORD, 260, 1);
  ASSERT_TRUE(
      nl.character.ConsumableInEffect(CONSUMABLE_TYPE_OTHER_CONSUMABLES));
  // Start with Other Consumables off and apply --power_consumables once.
  nl.character.ToggleConsumable(CONSUMABLE_TYPE_OTHER_CONSUMABLES);
  const DerivedStats off_plain =
      DerivedStatsFor(nl.character, nl.skills, {}, {}, Activity::kBossing);
  PowerConfig cons;
  cons.consumables = true;
  cons.tier = PowerTier::kYear1;
  ApplyPowerConfig(nl, {}, cons);
  const DerivedStats off_with_flag =
      DerivedStatsFor(nl.character, nl.skills, {}, {}, Activity::kBossing);
  EXPECT_GT(off_with_flag.skill_stats.attack(), off_plain.skill_stats.attack());
  EXPECT_GT(off_with_flag.boss_pct, off_plain.boss_pct);
  // Toggling Other Consumables on without re-running ApplyPowerConfig must
  // suppress consumables_power_bonus_ so rented/offer toggles cannot stack.
  nl.character.ToggleConsumable(CONSUMABLE_TYPE_OTHER_CONSUMABLES);
  const DerivedStats on_with_flag =
      DerivedStatsFor(nl.character, nl.skills, {}, {}, Activity::kBossing);
  const DerivedStats on_plain =
      DerivedStatsFor(ref.character, ref.skills, {}, {}, Activity::kBossing);
  EXPECT_EQ(on_with_flag.skill_stats.attack(), on_plain.skill_stats.attack());
  EXPECT_DOUBLE_EQ(on_with_flag.boss_pct, on_plain.boss_pct);
  EXPECT_DOUBLE_EQ(on_with_flag.crit_dmg, on_plain.crit_dmg);
  EXPECT_DOUBLE_EQ(on_with_flag.ied, on_plain.ied);
  // Under --power_all (remaining 7 systems), only Champion's Renown (+15 ATT)
  // lands in boss bonus and consumables stays empty.
  const PowerBonusPair all_b = ComputePowerBonus(
      nl.character, nl.skills, AllMissingPower(PowerTier::kYear1));
  EXPECT_EQ(all_b.boss.attack, 15);
  EXPECT_TRUE(all_b.consumables.empty());
}

TEST(PowerAblationTest, StartDayAndRealisticScheduleRampCorrectly) {
  GameState bm =
      NewMaxState(SharedCatalogs(), JOB_ADVANCEMENT_BOW_MASTER, 260, 1);
  PowerConfig delayed = AllMissingPower(PowerTier::kYear1);
  delayed.start_day = 120.0;
  const PowerBonusPair before =
      ComputePowerBonus(bm.character, bm.skills, delayed, 119.0);
  const PowerBonusPair at =
      ComputePowerBonus(bm.character, bm.skills, delayed, 120.0);
  EXPECT_TRUE(before.always.empty());
  EXPECT_TRUE(before.boss.empty());
  EXPECT_EQ(NoblesseSpFloor(260, delayed, 119.0), 0);
  EXPECT_EQ(NoblesseSpFloor(260, delayed, 120.0), 55);
  EXPECT_GT(at.always.boss_pct, 1.0);
  EXPECT_TRUE(BuildLegionRoster({}, JOB_HUNTER, 260, delayed, 119.0).empty());
  EXPECT_EQ(BuildLegionRoster({}, JOB_HUNTER, 260, delayed, 120.0).size(), 41u);

  PowerConfig sched = AllMissingPower(PowerTier::kYear1);
  sched.schedule = PowerSchedule::kRealistic;
  const PowerBonusPair d20 =
      ComputePowerBonus(bm.character, bm.skills, sched, 20.0);
  const PowerBonusPair d45 =
      ComputePowerBonus(bm.character, bm.skills, sched, 45.0);
  const PowerBonusPair d90 =
      ComputePowerBonus(bm.character, bm.skills, sched, 90.0);
  const PowerBonusPair d150 =
      ComputePowerBonus(bm.character, bm.skills, sched, 150.0);
  const PowerBonusPair d300 =
      ComputePowerBonus(bm.character, bm.skills, sched, 300.0);
  EXPECT_TRUE(d20.always.empty());
  EXPECT_LT(d20.always.boss_pct, d45.always.boss_pct);
  EXPECT_LT(d45.always.boss_pct, d90.always.boss_pct);
  EXPECT_LT(d90.always.boss_pct, d150.always.boss_pct);
  EXPECT_LT(d150.always.boss_pct, d300.always.boss_pct);
  EXPECT_EQ(d90.boss.attack, 0);
  EXPECT_EQ(d150.boss.attack, 5);
  EXPECT_EQ(d300.boss.attack, 15);
  EXPECT_EQ(BuildLegionRoster({}, JOB_HUNTER, 260, sched, 20.0).size(), 0u);
  EXPECT_EQ(BuildLegionRoster({}, JOB_HUNTER, 260, sched, 45.0).size(), 19u);
  EXPECT_EQ(BuildLegionRoster({}, JOB_HUNTER, 260, sched, 90.0).size(), 29u);
  EXPECT_EQ(BuildLegionRoster({}, JOB_HUNTER, 260, sched, 150.0).size(), 39u);
  EXPECT_EQ(BuildLegionRoster({}, JOB_HUNTER, 260, sched, 300.0).size(), 41u);
}

TEST(PowerAblationTest, ConservativeDropsOverGrantsAndStripsVip) {
  GameState nl =
      NewMaxState(SharedCatalogs(), JOB_ADVANCEMENT_NIGHT_LORD, 260, 1);
  ASSERT_TRUE(
      nl.character.ConsumableInEffect(CONSUMABLE_TYPE_OTHER_CONSUMABLES));
  const DerivedStats with_vip =
      DerivedStatsFor(nl.character, nl.skills, {}, {}, Activity::kBossing);
  PowerConfig vip_only;
  vip_only.conservative = true;
  ApplyPowerConfig(nl, {}, vip_only, 300.0);
  const DerivedStats no_vip =
      DerivedStatsFor(nl.character, nl.skills, {}, {}, Activity::kBossing);
  EXPECT_NEAR(with_vip.boss_pct - no_vip.boss_pct, 0.15, 1e-9);
  EXPECT_LT(no_vip.ied, with_vip.ied);
  EXPECT_LT(no_vip.skill_stats.attack(), with_vip.skill_stats.attack());

  PowerConfig std_cfg = AllMissingPower(PowerTier::kYear1);
  PowerConfig cons_cfg = AllMissingPower(PowerTier::kYear1);
  cons_cfg.conservative = true;
  const PowerBonusPair sb =
      ComputePowerBonus(nl.character, nl.skills, std_cfg, 300.0);
  const PowerBonusPair cb =
      ComputePowerBonus(nl.character, nl.skills, cons_cfg, 300.0);
  // Champion dropped 10 ATT (always) + 10 ATT (boss), Misc dropped 21 pet ATT.
  EXPECT_EQ(sb.always.attack - cb.always.attack, 31);
  EXPECT_EQ(sb.boss.attack - cb.boss.attack, 10);
  // Links dropped 5% Kanna dmg + Misc dropped 8% IA abnormal dmg = 13%.
  EXPECT_NEAR(sb.always.damage_pct - cb.always.damage_pct, 0.13, 1e-9);
  // Champion conservative stays off before day 120.
  const PowerBonusPair cb_early =
      ComputePowerBonus(nl.character, nl.skills, cons_cfg, 60.0);
  EXPECT_EQ(cb_early.boss.attack, 0);
}

TEST(PowerAblationTest, LegionRosterPreservesMulesWhenOffAndCapsWhenOn) {
  const std::vector<LegionMember> mules = {
      {JOB_FIGHTER, 140}, {JOB_FIGHTER, 140}, {JOB_FIGHTER, 140}};
  PowerConfig off;
  EXPECT_EQ(BuildLegionRoster({}, JOB_HUNTER, 280, off, 365.0, &mules).size(),
            3u);
  PowerConfig delayed;
  delayed.legion = true;
  delayed.start_day = 120.0;
  EXPECT_EQ(
      BuildLegionRoster({}, JOB_HUNTER, 280, delayed, 100.0, &mules).size(),
      3u);
  EXPECT_EQ(
      BuildLegionRoster({}, JOB_HUNTER, 280, delayed, 120.0, &mules).size(),
      41u);
}

}  // namespace
}  // namespace ms
