#include "analysis/power_ablation.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "absl/log/log.h"
#include "absl/strings/ascii.h"
#include "absl/strings/match.h"
#include "absl/strings/str_format.h"
#include "analysis/plan/legion_plan.h"
#include "analysis/sim_boss.h"
#include "src/character/account/guild.h"
#include "src/character/account/legion.h"
#include "src/character/account/link.h"
#include "src/character/account/noblesse_plan.h"
#include "src/character/character.h"
#include "src/character/character_stats.h"
#include "src/character/consumables.h"
#include "src/character/exp_table.h"
#include "src/character/job_branch.h"
#include "src/character/matrix/hexa_matrix.h"
#include "src/character/stat_preset.h"
#include "src/combat/constants.h"
#include "src/combat/damage.h"
#include "src/combat/encounter.h"
#include "src/combat/measure.h"
#include "src/game_state.h"
#include "src/item/equip_instance.h"
#include "src/map_force.h"
#include "src/protos/boss.pb.h"
#include "src/protos/character.pb.h"
#include "src/protos/equip.pb.h"
#include "src/protos/skill.pb.h"

namespace ms {
namespace {

constexpr std::array<Job, 10> kExplorerLines = {
    JOB_FIGHTER,           JOB_PAGE,
    JOB_SPEARMAN,          JOB_FIRE_POISON_WIZARD,
    JOB_ICE_LIGHTNING_WIZARD, JOB_CLERIC,
    JOB_HUNTER,            JOB_CROSSBOWMAN,
    JOB_ASSASSIN,          JOB_BANDIT,
};

struct TargetBoss {
  const char* key;
  const char* difficulty;
  const char* label;
};

constexpr TargetBoss kTargetBosses[] = {
    {"kalos", "Chaos", "Chaos Kalos"},
    {"seren", "Extreme", "Extreme Seren"},
    {"black_mage", "Extreme", "Extreme Black Mage"},
    {"kaling", "Hard", "Hard Kaling"},
    {"first_adversary", "Hard", "Hard First Adversary"},
};

constexpr double kMeasureHorizonSeconds = 1200.0;
constexpr double kPlanHorizonSeconds = 120.0;

void AddAllFlat(PowerBonus& b, int amount) {
  for (int i = 0; i < 4; ++i) {
    b.flat_stat[i] += amount;
  }
}

void AddAllFinal(PowerBonus& b, int amount) {
  for (int i = 0; i < 4; ++i) {
    b.final_stat[i] += amount;
  }
}

void AddIed(PowerBonus& b, double source) {
  b.ied = CombineIgnoredDefense(b.ied, source);
}

void AddFd(PowerBonus& b, double source) {
  b.final_dmg_pct = (1.0 + b.final_dmg_pct) * (1.0 + source) - 1.0;
}

void AddScaled(const PowerBonus& src, double f, PowerBonus& dst) {
  if (f <= 0.0 || src.empty()) {
    return;
  }
  for (int i = 0; i < 4; ++i) {
    dst.flat_stat[i] += static_cast<int>(std::lround(src.flat_stat[i] * f));
    dst.final_stat[i] += static_cast<int>(std::lround(src.final_stat[i] * f));
  }
  dst.attack += static_cast<int>(std::lround(src.attack * f));
  dst.all_stat_pct += src.all_stat_pct * f;
  dst.attack_pct += src.attack_pct * f;
  dst.damage_pct += src.damage_pct * f;
  dst.boss_pct += src.boss_pct * f;
  dst.normal_pct += src.normal_pct * f;
  dst.crit_rate += src.crit_rate * f;
  dst.crit_dmg += src.crit_dmg * f;
  if (src.ied > 0.0) {
    AddIed(dst, 1.0 - std::pow(1.0 - src.ied, f));
  }
  if (src.final_dmg_pct != 0.0) {
    AddFd(dst, std::pow(1.0 + src.final_dmg_pct, f) - 1.0);
  }
  dst.buff_duration_pct += src.buff_duration_pct * f;
}

int LegionStage(const PowerConfig& config, double day) {
  if (config.schedule == PowerSchedule::kImmediate) {
    return 4;
  }
  if (day < 30.0) {
    return 0;
  }
  if (day < 60.0) {
    return 1;
  }
  if (day < 120.0) {
    return 2;
  }
  if (day < 240.0) {
    return 3;
  }
  return 4;
}

const Skill* FindSkillByKey(const std::map<std::string, Skill>& skills,
                            const std::string& key) {
  std::map<std::string, Skill>::const_iterator it = skills.find(key);
  return it == skills.end() ? nullptr : &it->second;
}

int ActiveSkillLevel(const CharacterInstance& character,
                     const std::map<std::string, Skill>& skills,
                     const std::string& key, int bonus) {
  const Skill* skill = FindSkillByKey(skills, key);
  if (skill == nullptr ||
      !character.HoldsSkillFrom(*skill, Activity::kBossing) ||
      !SkillGearMet(character, *skill, Activity::kBossing)) {
    return 0;
  }
  return EffectiveSkillLevel(character, *skill, bonus, Activity::kBossing);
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

bool WearsImmortalLegacy(const CharacterInstance& character) {
  const StatPreset gear =
      character.SlotFor(PresetKind::kEquip, Activity::kBossing);
  const EquipInstance* medal = character.WornAt(gear, EQUIP_SLOT_MEDAL);
  return medal != nullptr && medal->prototype().name() == "Immortal Legacy";
}

void AddLegionEffects(bool is_max, int stage, PowerBonus& always) {
  if (stage <= 0) {
    return;
  }
  PowerBonus full;
  // Non-Explorer GMS v273 job effects (SS Lv200 for year1, SSS Lv250 for max).
  // Crit Dmg: Shade, Hayato, Mo Xuan.
  full.crit_dmg += is_max ? 0.18 : 0.15;
  // Boss Dmg: Demon Avenger, Kanna, Erel Light (GMS v269).
  full.boss_pct += is_max ? 0.18 : 0.15;
  // Abnormal status dmg: Sia Astelle (additive with dmg%+boss% in GMS).
  full.damage_pct += is_max ? 0.06 : 0.05;
  // IED: Blaster, Lynn (multiplicative per member).
  const double ied_each = is_max ? 0.06 : 0.05;
  AddIed(full, ied_each);
  AddIed(full, ied_each);
  // Wild Hunter: 20% chance of +16%/+20% dmg.
  full.damage_pct += is_max ? 0.04 : 0.032;
  // Mechanic: buff duration.
  full.buff_duration_pct += is_max ? 0.25 : 0.20;
  // Flat final stats from non-ms GMS classes + Xenon (STR/DEX/LUK). Each class
  // only reads its own primary + secondary + Xenon (<=12 blocks), fitting inside
  // the 15-18 slots left after the 10 Explorers + 12 special blocks above.
  const int stat_unit = is_max ? 100 : 80;
  const int xenon = is_max ? 50 : 40;
  full.final_stat[0] += 6 * stat_unit + xenon;
  full.final_stat[1] += 4 * stat_unit + xenon;
  full.final_stat[2] += 6 * stat_unit;
  full.final_stat[3] += 5 * stat_unit + xenon;
  const double scale = stage == 1 ? 0.30 : (stage == 2 ? 0.65 : 1.0);
  AddScaled(full, scale, always);
  // Special event Legion blocks (Abyssal Expedition / Ride or Die / Lab, max 2).
  if (stage >= 4) {
    always.attack += is_max ? 70 : 35;
  }
}

void AddLinkEffects(Job job, bool is_max, bool conservative, double scale,
                    PowerBonus& always) {
  if (scale <= 0.0) {
    return;
  }
  PowerBonus full;
  // 10 missing non-Explorer bossing links (on top of Explorer Mage Lv9 + Thief
  // Lv6 from BuildLinkTally = 12 transferable slots total; pinned GMS v273).
  // DS Fury Unleashed Lv3 (+20%), Mo Xuan Qi Cultivation Lv3 (+24%),
  // Lynn Spirit Guide Blessing Lv3 (+11% boss, +10% CR).
  full.boss_pct += 0.55;
  full.crit_rate += 0.10;
  // DA Wild Rage Lv3 (+15%), Ark Solus Lv3 (+16%),
  // Kanna Elementalism Lv3 (+20% for 12s/40 casts; 50% conservative, 75% y1,
  // 100% max).
  const double kanna = conservative ? 0.10 : (is_max ? 0.20 : 0.15);
  full.damage_pct += 0.15 + 0.16 + kanna;
  // Hayato Moonlit Blade Lv3 (+7% CD), Kinesis Judgment Lv3 (+6% CD),
  // SHINE Guiding Stars Lv6 (+6% CD, +19% buff dur).
  full.crit_dmg += 0.19;
  full.buff_duration_pct += 0.19;
  // Luminous Light Wash Lv3 (+20% IED).
  AddIed(full, 0.20);
  // Dual Blade brings Thief's Cunning Lv6 -> Lv9 (+9% * 10/20 avg = +4.5%).
  full.damage_pct += 0.045;
  // Explorer Mages and Thieves hold their own link free, opening slot 12 for
  // Kain Time to Prepare Lv3 (+12.5% avg) / Cadena Unfair Advantage Lv3 (+18%).
  const JobBranch branch = BranchOf(job);
  if (branch == JobBranch::kMagician || branch == JobBranch::kRogue) {
    full.damage_pct += is_max ? 0.18 : 0.125;
  }
  AddScaled(full, scale, always);
}

void AddConsumableEffects(const CharacterInstance& character,
                          const std::map<std::string, Skill>& skills,
                          bool is_max, bool conservative, PowerBonus& boss) {
  const int bonus_levels = BonusSkillLevels(character, skills);
  double se_cr = 0.0;
  double se_cd = 0.0;
  if (const int se = ActiveSkillLevel(character, skills, "sharp_eyes",
                                      bonus_levels);
      se > 0) {
    const SkillEffect eff = SkillEffectAt(*FindSkillByKey(skills, "sharp_eyes"),
                                          se);
    se_cr = std::max(se_cr, eff.crit_rate());
    se_cd = std::max(se_cd, eff.crit_dmg());
  } else if (ActiveSkillLevel(character, skills, "decent_sharp_eyes",
                              bonus_levels) > 0) {
    se_cr = std::max(se_cr, 0.10);
    se_cd = std::max(se_cd, 0.08);
  }
  int bless_att = 0;
  if (const int ab = ActiveSkillLevel(character, skills, "advanced_blessing",
                                      bonus_levels);
      ab > 0) {
    bless_att = WholeValue(
        SkillEffectAt(*FindSkillByKey(skills, "advanced_blessing"), ab)
            .attack());
  } else if (ActiveSkillLevel(character, skills, "decent_advanced_blessing",
                              bonus_levels) > 0) {
    bless_att = 20;
  } else if (const int bl =
                 ActiveSkillLevel(character, skills, "bless", bonus_levels);
             bl > 0) {
    bless_att =
        WholeValue(SkillEffectAt(*FindSkillByKey(skills, "bless"), bl).attack());
  }
  int med_att = 0;
  if (SwingsOnMagic(character.proto().job())) {
    if (const int med =
            ActiveSkillLevel(character, skills, "meditation", bonus_levels);
        med > 0) {
      med_att = WholeValue(
          SkillEffectAt(*FindSkillByKey(skills, "meditation"), med)
              .magic_attack());
    }
  }

  // Sayram's Elixir (+50 ATT, +10% ATT, +10% boss, +20% CR, +16% CD; 15m),
  // highest-of with Sharp Eyes / DSE / Bless / AB / DAB.
  boss.attack += std::max(0, 50 - bless_att);
  boss.attack_pct += 0.10;
  boss.boss_pct += 0.10;
  boss.crit_rate += std::max(0.0, 0.20 - se_cr);
  boss.crit_dmg += std::max(0.0, 0.16 - se_cd);

  // Collector's Elixir (+100 ATT, +30 all stat; 8m, cannot be used inside boss
  // maps -> 40% uptime over a 20m fight), highest-of with Meditation / DCO.
  boss.attack += static_cast<int>(std::lround(0.40 * std::max(0, 100 - med_att)));
  AddAllFinal(boss, 12);

  // Stackable flat ATT buffs (Greater Blessing of the Guild is NOT added: v269
  // folded it into Guild Expertise I, already in guild_expertise.textproto.
  // Legendary Hero is NOT added: it is an Alchemy potion and cannot pair with
  // Adv Boss Rush alongside Weapon Tempering):
  // Honorable Elixir (+60), Extreme Red/Blue (+30), MVP Superpower (+30),
  // Masarayu's Gift (+30), Legion's Might (+30), VIP Buff Stats (+15),
  // Bright Moonlight Potion (+20, max only; Extreme boss drop).
  boss.attack += (is_max ? 215 : 195) - (conservative ? 15 : 0);
  if (!conservative) {
    AddAllFinal(boss, 15);  // VIP Buff (Stats)
  }
  // Echo of Hero (+4% ATT/MATT).
  boss.attack_pct += 0.04;
  // 1 Alchemy slot: Adv Boss Rush (+20% boss), Home Caretaker (+15% boss),
  // VIP Buff (Stats) (+15% boss).
  boss.boss_pct += conservative ? 0.35 : 0.50;
  // Smithing: Weapon Tempering (+3% CD) / Advanced Weapon Tempering (+5% CD).
  boss.crit_dmg += is_max ? 0.05 : 0.03;
  // 1 Star Potion slot: Sparkling Blue Star (+20% IED) + VIP Buff (+15% IED).
  AddIed(boss, 0.20);
  if (!conservative) {
    AddIed(boss, 0.15);
  }
}

void AddArtifactEffects(bool is_max, double scale, PowerBonus& always) {
  PowerBonus full;
  AddAllFinal(full, is_max ? 150 : 105);
  full.attack += is_max ? 30 : 21;
  full.boss_pct += 0.15;
  full.damage_pct += 0.15;
  AddIed(full, 0.20);
  full.crit_dmg += 0.04;
  full.crit_rate += 0.20;
  full.buff_duration_pct += 0.20;
  AddScaled(full, scale, always);
}

void AddChampionEffects(bool is_max, bool conservative, PowerSchedule schedule,
                        double day, PowerBonus& always, PowerBonus& boss) {
  if (conservative) {
    const double unlock = schedule == PowerSchedule::kRealistic ? 180.0 : 120.0;
    if (day < unlock) {
      return;
    }
    // 1 SS (main HSeren solo only; no 2nd-char HBM/HSeren solo) + Renown Lv1.
    AddAllFinal(always, 20);
    always.attack += 10;
    always.boss_pct += 0.05;
    always.crit_dmg += 0.03;
    AddAllFinal(boss, 10);
    boss.attack += 5;
    boss.boss_pct += 0.02;
    boss.crit_dmg += 0.005;
    AddIed(boss, 0.02);
    return;
  }
  if (schedule == PowerSchedule::kRealistic && !is_max) {
    if (day < 120.0) {
      return;
    }
    if (day < 180.0) {
      // 1 SS (main) + Renown Lv1.
      AddAllFinal(always, 20);
      always.attack += 10;
      always.boss_pct += 0.05;
      always.crit_dmg += 0.03;
      AddAllFinal(boss, 10);
      boss.attack += 5;
      boss.boss_pct += 0.02;
      boss.crit_dmg += 0.005;
      AddIed(boss, 0.02);
      return;
    }
    if (day < 270.0) {
      // 1 SS (main) + 1 A (HVHilla mule) + Renown Lv2.
      AddAllFinal(always, 40);
      always.attack += 20;
      always.boss_pct += 0.05;
      always.crit_dmg += 0.03;
      AddAllFinal(boss, 20);
      boss.attack += 10;
      boss.boss_pct += 0.04;
      boss.crit_dmg += 0.010;
      AddIed(boss, 0.04);
      return;
    }
  }
  // Insignia (passive): y1 = 1 SS + 1 S + 1 B (3 slots); max = 5 SSS (5 slots).
  AddAllFinal(always, is_max ? 100 : 60);
  always.attack += is_max ? 50 : 20;
  always.boss_pct += is_max ? 0.25 : 0.10;
  always.crit_dmg += is_max ? 0.15 : 0.03;
  if (is_max) {
    for (int i = 0; i < 5; ++i) {
      AddIed(always, 0.05);
    }
  }
  // Champion's Renown (30m active boss buff): Lv3 (y1) / Lv5 (max).
  AddAllFinal(boss, is_max ? 50 : 30);
  boss.attack += is_max ? 25 : 15;
  boss.boss_pct += is_max ? 0.10 : 0.06;
  boss.crit_dmg += is_max ? 0.025 : 0.015;
  AddIed(boss, is_max ? 0.10 : 0.06);
}

void AddEventEffects(double scale, PowerBonus& always) {
  PowerBonus full;
  full.boss_pct += 0.30;
  AddIed(full, 0.30);
  full.normal_pct += 0.30;
  full.attack += 15;
  AddAllFinal(full, 30);
  full.crit_rate += 0.20;
  full.buff_duration_pct += 0.10;
  AddScaled(full, scale, always);
}

void AddMiscEffects(const CharacterInstance& character, bool is_max,
                    bool conservative, double scale, PowerBonus& always) {
  PowerBonus full;
  // Title: Root Abyss Master (year1) vs Eternal Flame (max).
  AddAllFlat(full, is_max ? 15 : 8);
  full.attack += is_max ? 15 : 3;
  full.boss_pct += is_max ? 0.10 : 0.05;
  AddIed(full, is_max ? 0.10 : 0.05);
  // Medal delta: Seven Day Monster Parker minus Master Adventurer.
  if (!WearsImmortalLegacy(character)) {
    AddAllFlat(full, 5);
    full.attack += 7;
    AddIed(full, 0.10);
  }
  // Pet 3-set: Wonder Black (+21) vs Petite Luna (+27); omitted when
  // conservative (ms already gives 3x10x+5 = +150 pet-scroll ATT).
  if (!conservative) {
    full.attack += is_max ? 27 : 21;
  }
  // Android: +5/+10 all stat & ATT.
  AddAllFlat(full, is_max ? 10 : 5);
  full.attack += is_max ? 10 : 5;
  // Will of the Alliance: +5 all stat & ATT.
  AddAllFlat(full, 5);
  full.attack += 5;
  // Missing Inner Ability line: % dmg vs abnormal status (+8% U / +10% L);
  // omitted when conservative so it cannot act as an extra 4th IA line.
  if (!conservative) {
    full.damage_pct += is_max ? 0.10 : 0.08;
  }
  AddScaled(full, scale, always);
}

std::unique_ptr<GameState> CloneState(const GameState& src) {
  TestOptions options;
  options.autoswap_presets = src.character.autoswap_presets();
  auto copy = std::make_unique<GameState>(
      src.equips, src.scrolls, src.items, src.mobs, src.maps, src.skills,
      GameMode::kPlay, options, /*seed=*/1, src.character.equip_sets(),
      src.bosses);
  copy->account = src.account;
  copy->current_map = src.current_map;
  copy->character.RestoreFrom(src.character.ToProto(), copy->equips,
                              copy->items);
  copy->character.set_account_max_level(src.character.account_max_level());
  copy->character.set_noblesse_sp_earned(src.character.noblesse_sp_earned());
  copy->character.set_link_tally(src.character.link_tally());
  copy->character.set_legion(src.character.legion());
  copy->character.set_legion_roster(src.character.legion_roster());
  copy->character.set_power_bonus(src.character.always_power_bonus(),
                                  src.character.boss_power_bonus(),
                                  src.character.consumables_power_bonus());
  return copy;
}

struct BossMeasure {
  double dpm = 0.0;
  double req_dpm = 0.0;
  double ascent_share = 0.0;
  double force_factor = 1.0;
};

BossMeasure MeasureTargetBoss(const GameState& state, const TargetBoss& target,
                              double horizon) {
  BossMeasure m;
  std::map<std::string, Boss>::const_iterator it = state.bosses.find(target.key);
  if (it == state.bosses.end()) {
    return m;
  }
  const int diff_idx = BossDifficultyIndex(it->second, target.difficulty);
  if (diff_idx < 0) {
    return m;
  }
  const BossDifficulty& diff = it->second.difficulties(diff_idx);
  const int64_t body = BossTotalHp(state.mobs, diff);
  m.req_dpm = diff.time_limit_seconds() > 0
                  ? static_cast<double>(body) /
                        (diff.time_limit_seconds() / 60.0)
                  : 0.0;
  const int phase = BossObjectivePhase(state.mobs, diff);
  m.force_factor =
      BossForceFor(diff, phase, state.character, state.skills).factors.damage_dealt;
  CombatParams params = ComputeBossParams(state, target.key, diff, phase);
  if (!params.active) {
    return m;
  }
  Sequence played = MeasureFight(params, horizon);
  if (played.seconds <= 0.0) {
    return m;
  }
  const double base_dps = played.damage / played.seconds;
  const double ascents = MeasureAscents(params, horizon, played.damage);
  const double eff_dps =
      WithAscents(base_dps, static_cast<double>(body), ascents,
                  diff.time_limit_seconds());
  m.dpm = eff_dps * 60.0;
  if (eff_dps > 0.0) {
    m.ascent_share = std::max(0.0, 1.0 - base_dps / eff_dps);
  }
  return m;
}

bool IsPetSlot(int slot) {
  return slot == EQUIP_SLOT_PET || slot == EQUIP_SLOT_PET_2 ||
         slot == EQUIP_SLOT_PET_3;
}

bool IsSymbolSlot(int slot) {
  return (slot >= EQUIP_SLOT_SYMBOL_VANISHING_JOURNEY &&
          slot <= EQUIP_SLOT_SYMBOL_ESFERA) ||
         (slot >= EQUIP_SLOT_SYMBOL_CERNIUM &&
          slot <= EQUIP_SLOT_SYMBOL_CARCION) ||
         slot == EQUIP_SLOT_SYMBOL_TALLAHART ||
         slot == EQUIP_SLOT_SYMBOL_GEARDOCK;
}

void MutateEquipped(GameState& state,
                    const std::function<void(Character&)>& fn) {
  Character proto = state.character.ToProto();
  fn(proto);
  state.character.RestoreFrom(proto, state.equips, state.items);
}

void ClearBpot(Character& c) {
  for (EquipPreset& preset : *c.mutable_equip_presets()->mutable_presets()) {
    for (auto& [slot, eq] : *preset.mutable_equipped()) {
      eq.clear_bonus_potential();
    }
  }
}

void ClearScrolls(Character& c, bool pets, bool gear) {
  for (EquipPreset& preset : *c.mutable_equip_presets()->mutable_presets()) {
    for (auto& [slot, eq] : *preset.mutable_equipped()) {
      if (eq.equip_name() == "Black Heart") {
        continue;
      }
      if ((pets && IsPetSlot(slot)) || (gear && !IsPetSlot(slot))) {
        eq.clear_scroll_stats();
      }
    }
  }
}

void ReallocateOnClone(GameState& clone, const TargetBoss& ref_boss,
                       bool realloc_legion, bool alloc_noblesse) {
  if (alloc_noblesse && clone.character.noblesse_sp() > 0) {
    SpendNoblesseSp(clone.character, clone.skills,
                    [&](CharacterInstance&) {
                      return MeasureTargetBoss(clone, ref_boss,
                                               kPlanHorizonSeconds)
                          .dpm;
                    });
  }
  if (realloc_legion && clone.character.legion_unlocked()) {
    const LegionWorth worth = MeasureLegionWorth(
        clone, StatPreset::kSecond, [&](GameState& s) {
          return MeasureTargetBoss(s, ref_boss, kPlanHorizonSeconds).dpm;
        });
    SpendLegionByWorth(clone.character, StatPreset::kSecond, worth);
  }
}

int SumHexaLevels(const CharacterInstance& character,
                  const std::map<std::string, Skill>& skills) {
  int total = 0;
  for (const auto& [key, skill] : skills) {
    if (skill.hexa_node() != HEXA_NODE_KIND_UNSPECIFIED) {
      total += character.skill_level(skill);
    }
  }
  return total;
}

double MeanBossStars(const CharacterInstance& character) {
  const StatPreset gear =
      character.SlotFor(PresetKind::kEquip, Activity::kBossing);
  int sum = 0;
  int count = 0;
  for (const auto& [slot, item] : character.equipped(gear)) {
    if (item->max_stars() > 0 && Supports(item->prototype(), UPGRADE_STAR_FORCE)) {
      sum += item->stars();
      ++count;
    }
  }
  return count > 0 ? static_cast<double>(sum) / count : 0.0;
}

}  // namespace

PowerTier ParsePowerTier(const std::string& name) {
  const std::string lower = absl::AsciiStrToLower(name);
  if (lower == "year1") {
    return PowerTier::kYear1;
  }
  if (lower == "max") {
    return PowerTier::kMax;
  }
  LOG(FATAL) << "Unknown --power_tier '" << name << "' (expected year1 or max)";
}

PowerSchedule ParsePowerSchedule(const std::string& name) {
  const std::string lower = absl::AsciiStrToLower(name);
  if (lower == "immediate") {
    return PowerSchedule::kImmediate;
  }
  if (lower == "realistic") {
    return PowerSchedule::kRealistic;
  }
  LOG(FATAL) << "Unknown --power_schedule '" << name
             << "' (expected immediate or realistic)";
}

PowerConfig AllMissingPower(PowerTier tier) {
  PowerConfig c;
  c.tier = tier;
  c.legion = true;
  c.links = true;
  c.artifact = true;
  c.champion = true;
  c.noblesse = true;
  c.event_buff = true;
  c.misc = true;
  return c;
}

PowerBonusPair ComputePowerBonus(const CharacterInstance& character,
                                 const std::map<std::string, Skill>& skills,
                                 const PowerConfig& config, double day) {
  PowerBonusPair out;
  if (!config.any() || day < config.start_day) {
    return out;
  }
  const int level = character.proto().level();
  const int account_level = character.account_max_level();
  const Job job = character.proto().job();
  const bool is_max = config.tier == PowerTier::kMax;
  const bool realistic = config.schedule == PowerSchedule::kRealistic;
  const bool cons = config.conservative;

  if (cons) {
    out.boss.exclude_vip = true;
  }
  if (config.legion && account_level >= kLegionLevel) {
    AddLegionEffects(is_max, LegionStage(config, day), out.always);
  }
  if (config.links && account_level >= kLinkSkillsLevel) {
    double scale = 1.0;
    if (realistic) {
      scale = day < 30.0 ? 0.0 : (day < 60.0 ? 0.45 : (day < 120.0 ? 0.75 : 1.0));
    }
    AddLinkEffects(job, is_max, cons, scale, out.always);
  }
  if (config.consumables && level >= kConsumableUnlockLevel) {
    AddConsumableEffects(character, skills, is_max, cons, out.consumables);
  }
  if (config.artifact && account_level >= kLegionLevel) {
    double scale = 1.0;
    if (realistic) {
      scale = day < 30.0
                  ? 0.0
                  : (day < 60.0 ? 0.25 : (day < 120.0 ? 0.55 : (day < 240.0 ? 0.80 : 1.0)));
    }
    AddArtifactEffects(is_max, scale, out.always);
  }
  if (config.champion && level >= kSixthJobLevel) {
    AddChampionEffects(is_max, cons, config.schedule, day, out.always, out.boss);
  }
  if (config.event_buff && account_level >= kLegionLevel) {
    const double scale =
        !realistic ? 1.0 : (day < 30.0 ? 0.0 : (day < 60.0 ? 0.50 : 1.0));
    AddEventEffects(scale, out.always);
  }
  if (config.misc && level >= 200) {
    const double scale =
        !realistic ? 1.0 : (day < 30.0 ? 0.0 : (day < 60.0 ? 0.50 : 1.0));
    AddMiscEffects(character, is_max, cons, scale, out.always);
  }
  if (config.v273_hexa && character.proto().job_stage() >= kSixthJobStage) {
    AddFd(out.always, is_max ? 0.12 : 0.08);
  }
  if (config.heroic_fd) {
    AddFd(out.always, HeroicFinalDamage(level));
    // Heroic passive (+5 ATT) + Guild Expertise Heroic (+68) vs ms (+45) = +23.
    out.always.attack += 28;
  }
  return out;
}

std::vector<LegionMember> BuildLegionRoster(
    const AltLevels& alts, Job main_job, int main_level,
    const PowerConfig& config, double day,
    const std::vector<LegionMember>* mules) {
  std::map<Job, int> by_line = alts;
  const Job own_line = LineOf(main_job);
  std::vector<LegionMember> roster;
  const bool is_max = config.tier == PowerTier::kMax;
  const int stage =
      (config.legion && day >= config.start_day && main_level >= kLegionLevel)
          ? LegionStage(config, day)
          : 0;
  if (stage > 0) {
    const int explorer_target =
        stage == 1 ? 140 : (stage == 4 && is_max ? 250 : 200);
    for (Job line : kExplorerLines) {
      if (line == own_line) {
        continue;
      }
      int& cur = by_line[line];
      cur = std::max(cur, explorer_target);
    }
    int extra_250 = 0;
    int extra_200 = 0;
    int extra_140 = 0;
    if (stage == 1) {
      extra_140 = 10;
    } else if (stage == 2) {
      extra_200 = 20;
    } else if (stage == 3) {
      extra_200 = 30;
    } else {
      extra_250 = is_max ? 32 : 3;
      extra_200 = 32 - extra_250;
    }
    for (int i = 0; i < extra_250; ++i) {
      roster.push_back({JOB_BEGINNER, 250});
    }
    for (int i = 0; i < extra_200; ++i) {
      roster.push_back({JOB_BEGINNER, 200});
    }
    for (int i = 0; i < extra_140; ++i) {
      roster.push_back({JOB_BEGINNER, 140});
    }
  }
  for (const auto& [line, level] : by_line) {
    if (line != own_line && level > 0) {
      roster.push_back({line, level});
    }
  }
  if (stage == 0 && mules != nullptr) {
    for (const LegionMember& mule : *mules) {
      roster.push_back(mule);
    }
  }
  return roster;
}

LinkTally BuildLinkTally(const AltLevels& alts, Job main_job, int main_level,
                         const PowerConfig& config, double day) {
  LinkTally tally = AltTally(alts);
  if (!config.links || day < config.start_day ||
      main_level < kLinkSkillsLevel) {
    return tally;
  }
  int rung_index = kLinkRungsPerLine - 1;
  if (config.schedule == PowerSchedule::kRealistic) {
    if (day < 30.0) {
      return tally;
    }
    if (day < 120.0) {
      rung_index = 1;  // Lv 120 (Lv 2 per Explorer line)
    }
  }
  const Job own_line = LineOf(main_job);
  for (Job line : kExplorerLines) {
    if (line != own_line) {
      tally.Record(line, kLinkRungLevels[rung_index]);
    }
  }
  return tally;
}

int NoblesseSpFloor(int main_level, const PowerConfig& config, double day) {
  if (!config.noblesse || day < config.start_day ||
      main_level < kGuildSkillsLevel) {
    return 0;
  }
  const int full = config.tier == PowerTier::kMax ? 60 : 55;
  if (config.schedule == PowerSchedule::kRealistic) {
    if (day < 30.0) {
      return 0;
    }
    if (day < 60.0) {
      return 30;
    }
    if (day < 120.0) {
      return 45;
    }
  }
  return full;
}

bool ApplyPowerConfig(GameState& state, const AltLevels& alts,
                      const PowerConfig& config, double day,
                      const std::vector<LegionMember>* mules) {
  CharacterInstance& ch = state.character;
  const int level = ch.account_max_level();
  const Job job = ch.proto().job();
  bool changed = false;
  if (config.legion && day >= config.start_day) {
    const std::size_t old_size = ch.legion_roster().size();
    const int old_lvl = ch.legion_summary().legion_level;
    std::vector<LegionMember> next =
        BuildLegionRoster(alts, job, level, config, day, mules);
    if (next.size() != old_size) {
      changed = true;
    }
    ch.set_legion_roster(std::move(next));
    if (ch.legion_summary().legion_level != old_lvl) {
      changed = true;
    }
  }
  if (config.links && day >= config.start_day) {
    ch.set_link_tally(BuildLinkTally(alts, job, level, config, day));
    ch.ReconcileLinkSkills(state.skills);
  }
  const int floor_sp = NoblesseSpFloor(level, config, day);
  if (floor_sp > ch.noblesse_sp_earned()) {
    ch.set_noblesse_sp_earned(floor_sp);
    changed = true;
  }
  const PowerBonusPair pair = ComputePowerBonus(ch, state.skills, config, day);
  if (!(pair.always == ch.always_power_bonus()) ||
      !(pair.boss == ch.boss_power_bonus()) ||
      !(pair.consumables == ch.consumables_power_bonus())) {
    ch.set_power_bonus(pair.always, pair.boss, pair.consumables);
    changed = true;
  }
  return changed;
}

std::string FormatPowerBonus(const PowerBonus& b) {
  return absl::StrFormat(
      "flat=[%d,%d,%d,%d] final=[%d,%d,%d,%d] att=%d stat%%=%.1f att%%=%.1f "
      "dmg%%=%.1f boss%%=%.1f cr%%=%.1f cd%%=%.2f ied%%=%.2f fd%%=%.2f "
      "bdur%%=%.1f",
      b.flat_stat[0], b.flat_stat[1], b.flat_stat[2], b.flat_stat[3],
      b.final_stat[0], b.final_stat[1], b.final_stat[2], b.final_stat[3],
      b.attack, b.all_stat_pct * 100.0, b.attack_pct * 100.0,
      b.damage_pct * 100.0, b.boss_pct * 100.0, b.crit_rate * 100.0,
      b.crit_dmg * 100.0, b.ied * 100.0, b.final_dmg_pct * 100.0,
      b.buff_duration_pct * 100.0);
}

std::string PowerDecompositionHeader() {
  return "branch\tseed\tday\tboss\tscenario\tdpm\treq_dpm\tgap_ratio\t"
         "mult_vs_base\tascent_share\tforce_factor\tnote\n";
}

void AppendPowerDecomposition(const GameState& state, const AltLevels& alts,
                              const std::string& branch, unsigned int seed,
                              int day, std::string* out,
                              const std::vector<LegionMember>* mules) {
  const CharacterInstance& ch = state.character;
  const DerivedStats d = DerivedStatsFor(ch, state.skills, {}, {},
                                         Activity::kBossing);
  const OffenseStats off = CharacterOffense(ch, state.skills,
                                            Activity::kBossing);
  const LegionSummary leg = ch.legion_summary();
  const int64_t cp = CharacterCombatPower(ch, state.skills, Activity::kBossing);
  const int64_t gms_cp =
      GmsCharacterCombatPower(ch, state.skills, Activity::kBossing);
  const int af = OwnedArcaneForce(ch, state.skills, Activity::kBossing);
  const int sac = ch.sacred_power(Activity::kBossing);
  const double att_pct = SwingsOnMagic(ch.proto().job()) ? d.magic_attack_pct
                                                         : d.attack_pct;
  const std::string sheet = absl::StrFormat(
      "lvl=%d pri=%d sec=%d att=%d att%%=%.1f dmg%%=%.1f boss%%=%.1f "
      "cr%%=%.1f cd%%=%.2f ied%%=%.3f fd%%=%.2f af=%d sac=%d "
      "leg_lvl=%d leg_rank=%d leg_pts=%d nob_sp=%d mean_stars=%.2f "
      "hexa_lvl=%d hexa_nodes=%d cp=%lld gms_cp=%lld",
      ch.proto().level(), off.primary, off.secondary, off.attack,
      att_pct * 100.0, off.damage_pct * 100.0, off.boss_pct * 100.0,
      (off.crit_rate + kBaseCritRate) * 100.0,
      (off.crit_dmg + kBaseCritDamage) * 100.0, off.ied * 100.0,
      off.final_dmg_pct * 100.0, af, sac, leg.legion_level, leg.rank,
      leg.points, ch.noblesse_sp_earned(), MeanBossStars(ch),
      SumHexaLevels(ch, state.skills), ch.hexa_stats().nodes_size(),
      static_cast<long long>(cp), static_cast<long long>(gms_cp));
  out->append(absl::StrFormat("%s\t%u\t%d\t-\tSHEET\t0\t0\t0\t1.0000\t0\t1\t%s\n",
                              branch, seed, day, sheet));

  std::array<BossMeasure, 5> base_m;
  for (int i = 0; i < 5; ++i) {
    base_m[i] = MeasureTargetBoss(state, kTargetBosses[i],
                                  kMeasureHorizonSeconds);
    const double gap = base_m[i].dpm > 0.0 ? base_m[i].req_dpm / base_m[i].dpm
                                           : 0.0;
    out->append(absl::StrFormat(
        "%s\t%u\t%d\t%s\tbaseline\t%.3e\t%.3e\t%.4f\t1.0000\t%.4f\t%.4f\t\n",
        branch, seed, day, kTargetBosses[i].label, base_m[i].dpm,
        base_m[i].req_dpm, gap, base_m[i].ascent_share, base_m[i].force_factor));
  }

  auto record = [&](const std::string& name, const GameState& variant,
                    bool invert_ratio, const std::string& note = "") {
    for (int i = 0; i < 5; ++i) {
      const BossMeasure m = MeasureTargetBoss(variant, kTargetBosses[i],
                                              kMeasureHorizonSeconds);
      const double gap = m.dpm > 0.0 ? m.req_dpm / m.dpm : 0.0;
      double mult = 0.0;
      if (base_m[i].dpm > 0.0 && m.dpm > 0.0) {
        mult = invert_ratio ? base_m[i].dpm / m.dpm : m.dpm / base_m[i].dpm;
      }
      out->append(absl::StrFormat(
          "%s\t%u\t%d\t%s\t%s\t%.3e\t%.3e\t%.4f\t%.4f\t%.4f\t%.4f\t%s\n",
          branch, seed, day, kTargetBosses[i].label, name, m.dpm, m.req_dpm,
          gap, mult, m.ascent_share, m.force_factor, note));
    }
  };

  auto clone = [&]() { return CloneState(state); };
  auto run_existing = [&](const std::string& name,
                          const std::function<void(GameState&)>& fn) {
    std::unique_ptr<GameState> s = clone();
    fn(*s);
    record(name, *s, /*invert_ratio=*/true);
  };
  run_existing("existing_main_potential", [](GameState& s) {
    MutateEquipped(s, [](Character& c) {
      for (EquipPreset& p : *c.mutable_equip_presets()->mutable_presets()) {
        for (auto& [slot, eq] : *p.mutable_equipped()) {
          eq.clear_main_potential();
        }
      }
    });
  });
  run_existing("existing_flames", [](GameState& s) {
    MutateEquipped(s, [](Character& c) {
      for (EquipPreset& p : *c.mutable_equip_presets()->mutable_presets()) {
        for (auto& [slot, eq] : *p.mutable_equipped()) {
          eq.clear_flame();
        }
      }
    });
  });
  run_existing("existing_bonus_potential",
               [](GameState& s) { MutateEquipped(s, ClearBpot); });
  run_existing("existing_gear_scrolls", [](GameState& s) {
    MutateEquipped(s, [](Character& c) { ClearScrolls(c, false, true); });
  });
  run_existing("existing_pet_scrolls", [](GameState& s) {
    MutateEquipped(s, [](Character& c) { ClearScrolls(c, true, false); });
  });
  run_existing("existing_bpot_plus_scrolls", [](GameState& s) {
    MutateEquipped(s, [](Character& c) {
      ClearBpot(c);
      ClearScrolls(c, true, true);
    });
  });
  run_existing("existing_other_consumables", [](GameState& s) {
    if (s.character.ConsumableInEffect(CONSUMABLE_TYPE_OTHER_CONSUMABLES)) {
      s.character.ToggleConsumable(CONSUMABLE_TYPE_OTHER_CONSUMABLES);
    }
  });
  run_existing("existing_vip_in_other_consumables", [](GameState& s) {
    PowerBonus boss = s.character.boss_power_bonus();
    boss.exclude_vip = true;
    s.character.set_power_bonus(s.character.always_power_bonus(), boss,
                                s.character.consumables_power_bonus());
  });
  run_existing("existing_familiars", [](GameState& s) {
    MutateEquipped(s, [](Character& c) {
      c.clear_familiars();
      c.clear_summoned_familiars();
    });
  });
  run_existing("existing_legion", [](GameState& s) {
    s.character.set_legion(Legion());
    s.character.set_legion_roster({});
  });
  run_existing("existing_alt_links", [](GameState& s) {
    s.character.set_link_tally(LinkTally());
    s.character.ReconcileLinkSkills(s.skills);
  });
  run_existing("existing_inner_ability", [](GameState& s) {
    MutateEquipped(s, [](Character& c) { c.clear_inner_ability(); });
  });
  run_existing("existing_noblesse", [](GameState& s) {
    RefundNoblesseSp(s.character, s.skills);
    s.character.set_noblesse_sp_earned(0);
  });
  run_existing("existing_hexa_stats", [](GameState& s) {
    MutateEquipped(s, [](Character& c) { c.clear_hexa_stats(); });
  });
  run_existing("existing_hyper_stats", [](GameState& s) {
    MutateEquipped(s, [](Character& c) { c.clear_hyper_stats(); });
  });
  run_existing("existing_totems", [](GameState& s) {
    MutateEquipped(s, [](Character& c) {
      for (EquipPreset& p : *c.mutable_equip_presets()->mutable_presets()) {
        for (int sl :
             {EQUIP_SLOT_TOTEM, EQUIP_SLOT_TOTEM_2, EQUIP_SLOT_TOTEM_3}) {
          p.mutable_equipped()->erase(sl);
        }
      }
    });
  });
  run_existing("existing_soul", [](GameState& s) {
    MutateEquipped(s, [](Character& c) {
      for (EquipPreset& p : *c.mutable_equip_presets()->mutable_presets()) {
        for (auto& [slot, eq] : *p.mutable_equipped()) {
          eq.clear_soul();
        }
      }
    });
  });
  run_existing("existing_exceptional", [](GameState& s) {
    MutateEquipped(s, [](Character& c) {
      for (EquipPreset& p : *c.mutable_equip_presets()->mutable_presets()) {
        for (auto& [slot, eq] : *p.mutable_equipped()) {
          eq.set_exceptional_stages(0);
        }
      }
    });
  });
  run_existing("existing_skill_rings", [](GameState& s) {
    MutateEquipped(s, [](Character& c) {
      for (EquipPreset& p : *c.mutable_equip_presets()->mutable_presets()) {
        p.mutable_equipped()->erase(EQUIP_SLOT_CONT_RING);
        std::vector<int> drop;
        for (const auto& [slot, eq] : p.equipped()) {
          if (absl::StartsWith(eq.equip_name(), "Ring of Restraint")) {
            drop.push_back(slot);
          }
        }
        for (int slot : drop) {
          p.mutable_equipped()->erase(slot);
        }
      }
    });
  });
  run_existing("existing_symbols_incl_force", [](GameState& s) {
    MutateEquipped(s, [](Character& c) {
      for (EquipPreset& p : *c.mutable_equip_presets()->mutable_presets()) {
        std::vector<int> drop;
        for (const auto& [slot, eq] : p.equipped()) {
          if (IsSymbolSlot(slot)) {
            drop.push_back(slot);
          }
        }
        for (int slot : drop) {
          p.mutable_equipped()->erase(slot);
        }
      }
    });
  });

  // Heroic parity swap: strip bpot + scrolls + pet scrolls, grant Heroic FD.
  {
    std::unique_ptr<GameState> s = clone();
    MutateEquipped(*s, [](Character& c) {
      ClearBpot(c);
      ClearScrolls(c, true, true);
    });
    PowerConfig cfg;
    cfg.heroic_fd = true;
    ApplyPowerConfig(*s, alts, cfg, 365.0, mules);
    record("swap_interactive_to_heroic_fd", *s, /*invert_ratio=*/false);
  }

  // Marginal additions of missing/partial systems.
  const TargetBoss& ref_boss = kTargetBosses[0];  // Chaos Kalos (380% PDR).
  auto run_add = [&](const std::string& name, const PowerConfig& cfg) {
    std::unique_ptr<GameState> s = clone();
    ApplyPowerConfig(*s, alts, cfg, 365.0, mules);
    ReallocateOnClone(*s, ref_boss, cfg.legion, cfg.noblesse);
    const LegionSummary nl = s->character.legion_summary();
    const PowerBonusPair bp = ComputePowerBonus(s->character, s->skills, cfg);
    const bool oc_on =
        s->character.ConsumableInEffect(CONSUMABLE_TYPE_OTHER_CONSUMABLES);
    const std::string note = absl::StrFormat(
        "leg=%d(%dp) nob=%d oc=%d always:{%s} boss:{%s} cons:{%s}",
        nl.legion_level, nl.points, s->character.noblesse_sp_earned(),
        oc_on ? 1 : 0, FormatPowerBonus(bp.always), FormatPowerBonus(bp.boss),
        FormatPowerBonus(bp.consumables));
    record(name, *s, /*invert_ratio=*/false, note);
  };

  for (const std::pair<const char*, PowerTier>& entry :
       {std::pair<const char*, PowerTier>{"y1", PowerTier::kYear1},
        {"max", PowerTier::kMax}}) {
    const char* tag = entry.first;
    const PowerTier tier = entry.second;
    auto single = [&](const char* label, auto setter) {
      PowerConfig cfg;
      cfg.tier = tier;
      setter(cfg);
      run_add(absl::StrFormat("add_%s_%s", label, tag), cfg);
    };
    single("legion", [](PowerConfig& c) { c.legion = true; });
    single("links", [](PowerConfig& c) { c.links = true; });
    single("consumables", [](PowerConfig& c) { c.consumables = true; });
    single("artifact", [](PowerConfig& c) { c.artifact = true; });
    single("champion", [](PowerConfig& c) { c.champion = true; });
    single("noblesse", [](PowerConfig& c) { c.noblesse = true; });
    single("event", [](PowerConfig& c) { c.event_buff = true; });
    single("misc", [](PowerConfig& c) { c.misc = true; });
    run_add(absl::StrFormat("add_all_%s", tag), AllMissingPower(tier));
    PowerConfig all7 = AllMissingPower(tier);
    all7.consumables = false;
    run_add(absl::StrFormat("add_all_7_%s", tag), all7);
    PowerConfig all7_no_event = all7;
    all7_no_event.event_buff = false;
    run_add(absl::StrFormat("add_all_7_no_event_%s", tag), all7_no_event);
    PowerConfig all7_cons = all7;
    all7_cons.conservative = true;
    run_add(absl::StrFormat("add_all_7_cons_%s", tag), all7_cons);
    PowerConfig all7_cons_no_event = all7_cons;
    all7_cons_no_event.event_buff = false;
    run_add(absl::StrFormat("add_all_7_cons_no_event_%s", tag),
            all7_cons_no_event);
    PowerConfig leg_links;
    leg_links.tier = tier;
    leg_links.legion = true;
    leg_links.links = true;
    run_add(absl::StrFormat("add_legion_links_%s", tag), leg_links);
    PowerConfig leg_links_art = leg_links;
    leg_links_art.artifact = true;
    run_add(absl::StrFormat("add_legion_links_artifact_%s", tag), leg_links_art);
    PowerConfig no_event = AllMissingPower(tier);
    no_event.event_buff = false;
    run_add(absl::StrFormat("add_all_no_event_%s", tag), no_event);
    single("v273_hexa", [](PowerConfig& c) { c.v273_hexa = true; });
    PowerConfig all_hexa = AllMissingPower(tier);
    all_hexa.v273_hexa = true;
    run_add(absl::StrFormat("add_all_plus_v273_%s", tag), all_hexa);
    PowerConfig all_heroic = AllMissingPower(tier);
    all_heroic.heroic_fd = true;
    run_add(absl::StrFormat("add_all_plus_heroic_fd_%s", tag), all_heroic);
    {
      std::unique_ptr<GameState> s = clone();
      MutateEquipped(*s, [](Character& c) {
        ClearBpot(c);
        ClearScrolls(c, true, true);
      });
      ApplyPowerConfig(*s, alts, all_heroic, 365.0, mules);
      ReallocateOnClone(*s, ref_boss, /*realloc_legion=*/true,
                        /*alloc_noblesse=*/true);
      record(absl::StrFormat("swap_heroic_plus_all_%s", tag), *s,
             /*invert_ratio=*/false);
    }
  }
  {
    PowerConfig cfg;
    cfg.heroic_fd = true;
    run_add("add_heroic_fd", cfg);
  }
}

}  // namespace ms
