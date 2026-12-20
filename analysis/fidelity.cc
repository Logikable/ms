#include "analysis/fidelity.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <string>

namespace ms {

int ApplyFidelityBossSolErda(std::map<std::string, Boss>& bosses) {
  int updated = 0;
  for (auto& [key, boss] : bosses) {
    const double divisor = (key == "black_mage") ? 30.0 : 7.0;
    for (int i = 0; i < boss.difficulties_size(); ++i) {
      BossDifficulty* diff = boss.mutable_difficulties(i);
      const int raw = diff->sol_erda_energy();
      if (raw <= 0) {
        continue;
      }
      const int scaled =
          static_cast<int>(std::max<long long>(1, std::llround(raw / divisor)));
      if (scaled != raw) {
        diff->set_sol_erda_energy(scaled);
        ++updated;
      }
    }
  }
  return updated;
}

int ApplyFidelityBossMinor(std::map<std::string, Mob>& mobs,
                           std::map<std::string, Boss>& bosses) {
  int updated = 0;
  for (const char* key : {"chaos_kalos_phase_1", "extreme_kalos_phase_1"}) {
    auto it = mobs.find(key);
    if (it != mobs.end() && it->second.pdr() != 380) {
      it->second.set_pdr(380);
      ++updated;
    }
  }
  struct HpEntry {
    const char* key;
    int64_t hp;
  };
  constexpr HpEntry kDamien[] = {
      {"damien_phase_1", 575'400'000'000LL},
      {"damien_phase_2", 246'600'000'000LL},
      {"hard_damien_phase_1", 17'262'000'000'000LL},
      {"hard_damien_phase_2", 7'398'000'000'000LL},
  };
  for (const HpEntry& e : kDamien) {
    auto it = mobs.find(e.key);
    if (it != mobs.end() && it->second.max_hp() != e.hp) {
      it->second.set_max_hp(e.hp);
      ++updated;
    }
  }
  auto kit = bosses.find("kaling");
  if (kit != bosses.end()) {
    for (int d = 0; d < kit->second.difficulties_size(); ++d) {
      BossDifficulty* diff = kit->second.mutable_difficulties(d);
      if (diff->name() != "Extreme") {
        continue;
      }
      for (int p = 0; p < diff->phases_size(); ++p) {
        BossPhase* phase = diff->mutable_phases(p);
        for (int s = 0; s < phase->spawns_size(); ++s) {
          Spawn* spawn = phase->mutable_spawns(s);
          if (spawn->mob() == "extreme_taowu" && spawn->has_shield() &&
              spawn->shield().percent() != 2.0) {
            spawn->mutable_shield()->set_percent(2.0);
            ++updated;
          }
        }
      }
    }
  }
  return updated;
}

int64_t DailyQuestExpForLevel(int level) {
  struct Daily {
    int min_level;
    int64_t exp;
  };
  // Exact GMS v273 maplestorywiki.net reward lines (rev 544189-556221).
  constexpr Daily kDailies[] = {
      // Arcane River
      {200, 732'132'258LL},    // Vanishing Journey
      {210, 2'141'658'246LL},  // Chu Chu Island
      {220, 3'189'098'250LL},  // Lachelein
      {225, 3'305'187'639LL},  // Arcana
      {230, 4'398'266'165LL},  // Morass
      {235, 4'530'843'954LL},  // Esfera
      // Tenebris
      {245, 8'397'548'775LL},   // Moonbridge
      {250, 9'057'690'000LL},   // Labyrinth of Suffering
      {255, 10'225'741'680LL},  // Limina
      // Grandis (Sacred / Grand Sacred)
      {260, 16'455'682'080LL},   // Cernium
      {265, 19'372'782'409LL},   // Hotel Arcus
      {270, 23'246'151'120LL},   // Odium
      {275, 32'127'015'480LL},   // Shangri-La
      {280, 38'593'455'264LL},   // Arteria
      {285, 45'635'222'880LL},   // Carcion
      {290, 89'730'912'960LL},   // Tallahart
      {295, 105'641'078'400LL},  // Geardock
  };
  int64_t total = 0;
  for (const Daily& d : kDailies) {
    if (level >= d.min_level) {
      total += d.exp;
    }
  }
  return total;
}

EternalGrant EternalSupplyTracker::AdvanceDay(const EternalProxyState& s) {
  auto cleared = [](double sec) { return sec > 0.0; };
  auto cleared_within = [](double sec, double cap) {
    return sec > 0.0 && sec <= cap;
  };
  // Malefic Star (H/T/B/S): Lv280+, 400 SAC. Normal 2.236 Qa (~N Kaling 2.254),
  // Hard 10.023 Qa (~H Bellona 13.716 / X Kalos 9.625-14.409).
  if (s.level >= 280 && s.sacred_power >= 400) {
    if (cleared(s.best_hard_bellona_sec) || cleared(s.best_extreme_kalos_sec)) {
      acc_htbs_ += 2.0 / 7.0;
      ++days_malefic;
    } else if (cleared(s.best_normal_kaling_sec)) {
      acc_htbs_ += 1.0 / 7.0;
      ++days_malefic;
    }
  }
  // Limbo (S/G/C): Lv285+, 500 SAC. Normal 4.359 Qa (~N Bellona 4.122 * 1.057),
  // Hard 8.392 Qa (~H Bellona 13.716).
  if (s.level >= 285 && s.sacred_power >= 500) {
    if (cleared(s.best_hard_bellona_sec)) {
      acc_sgc_ += 2.0 / 7.0;
      ++days_limbo;
    } else if (cleared_within(s.best_normal_bellona_sec, 1135.0) ||
               cleared(s.best_hard_kaling_sec)) {
      acc_sgc_ += 1.0 / 7.0;
      ++days_limbo;
    }
  }
  // Baldrix (S/G/C): Lv290+, 700 SAC. Normal 5.622 Qa (~N Bellona <= 880s or
  // H Kaling 6.873), Hard 12.630 Qa (~H Bellona 13.716).
  if (s.level >= 290 && s.sacred_power >= 700) {
    if (cleared(s.best_hard_bellona_sec)) {
      acc_sgc_ += 2.0 / 7.0;
      ++days_baldrix;
    } else if (cleared_within(s.best_normal_bellona_sec, 880.0) ||
               cleared(s.best_hard_kaling_sec)) {
      acc_sgc_ += 1.0 / 7.0;
      ++days_baldrix;
    }
  }
  // Jupiter (S/G/C): Lv295+, 810 SAC. Normal 6.981 Qa (~H Kaling / H FA),
  // Hard 32.000 Qa (~X Kaling 31.915).
  if (s.level >= 295 && s.sacred_power >= 810) {
    if (cleared(s.best_extreme_kaling_sec)) {
      acc_sgc_ += 2.0 / 7.0;
      ++days_jupiter;
    } else if (cleared(s.best_hard_kaling_sec) || cleared(s.best_hard_fa_sec)) {
      acc_sgc_ += 1.0 / 7.0;
      ++days_jupiter;
    }
  }
  EternalGrant out;
  constexpr double kEps = 1e-9;
  if (acc_htbs_ + kEps >= 1.0) {
    out.htbs = static_cast<int>(std::floor(acc_htbs_ + kEps));
    acc_htbs_ -= out.htbs;
    total_htbs += out.htbs;
  }
  if (acc_sgc_ + kEps >= 1.0) {
    out.sgc = static_cast<int>(std::floor(acc_sgc_ + kEps));
    acc_sgc_ -= out.sgc;
    total_sgc += out.sgc;
  }
  return out;
}

namespace {

bool InEquipSet(const EquipPrototype& proto, const EquipSet& set) {
  for (int i = 0; i < set.members_size(); ++i) {
    const auto& m = set.members(i);
    if (m.slot() != proto.equip_slot()) {
      continue;
    }
    if (!m.family().empty() &&
        proto.name().find(m.family()) != std::string::npos) {
      return true;
    }
    if (m.has_items()) {
      for (int j = 0; j < m.items().name_size(); ++j) {
        if (m.items().name(j) == proto.name()) {
          return true;
        }
      }
    }
  }
  return false;
}

}  // namespace

TraceCostSpec ClassifyTraceItem(const EquipPrototype& proto,
                                const std::map<std::string, EquipSet>& sets) {
  if (proto.equip_slot() == EQUIP_SLOT_BADGE ||
      proto.equip_slot() == EQUIP_SLOT_MEDAL) {
    return {};
  }
  for (const auto& [key, set] : sets) {
    if (!InEquipSet(proto, set)) {
      continue;
    }
    if (key.rfind("eternal_", 0) == 0) {
      return {TraceTier::kEternal, 2312, false, 0};
    }
    if (key == "brilliant_boss") {
      return {TraceTier::kBrilliant, 2500, false, 0};
    }
    if (key == "pitched_boss") {
      return {TraceTier::kPitched, 1680, true, 50};
    }
    if (key == "dawn_boss") {
      const int pts = proto.name() == "Guardian Angel Ring" ? 844 : 646;
      return {TraceTier::kDawn, pts, true, 25};
    }
    if (key.rfind("arcane_umbra_", 0) == 0) {
      return {TraceTier::kStandard, 960, true, 0};
    }
    if (key.rfind("absolab_", 0) == 0) {
      return {TraceTier::kStandard, 588, true, 0};
    }
    if (key.rfind("root_abyss_", 0) == 0) {
      return {TraceTier::kStandard, 495, true, 0};
    }
  }
  if (proto.name() == "Kanna's Treasure") {
    return {TraceTier::kStandard, 392, false, 0};
  }
  if (proto.name() == "Black Bean Mark") {
    return {TraceTier::kStandard, 400, true, 0};
  }
  if (proto.name() == "Dominator Pendant") {
    return {TraceTier::kStandard, 431, false, 0};
  }
  if (proto.name() == "Papulatus Mark") {
    return {TraceTier::kStandard, 462, true, 0};
  }
  return {};
}

void TraceRestorePool::AddDailyStarSpecks(int level) {
  if (level < 200) {
    return;
  }
  // 12 Mysterious Star Speck Boxes/day (GMS v269+); community-tracked averages
  // ~1.31 Star Specks and ~0.09 Shining Star Specks per box.
  star_specks += 12.0 * 1.31;
  shining_specks += 12.0 * 0.09;
}

void TraceRestorePool::AddDailyBossMissionPoints(double weekly_pts,
                                                 double monthly_bm_pts) {
  const double clamped_weekly = std::min(126.0, std::max(0.0, weekly_pts));
  const double clamped_bm = std::min(50.0, std::max(0.0, monthly_bm_pts));
  const double gain = clamped_weekly / 7.0 + clamped_bm / 30.0;
  trace_points_earned += gain;
  trace_points = std::min(5000.0, trace_points + gain);
}

int TraceRestorePool::AvailableRestores(
    const EquipPrototype& proto,
    const std::map<std::string, EquipSet>& sets) const {
  const TraceCostSpec spec = ClassifyTraceItem(proto, sets);
  if (spec.tier == TraceTier::kNone) {
    return 0;
  }
  int count = 0;
  if (spec.core_eligible) {
    int by_regular = static_cast<int>(std::floor(star_specks / 200.0));
    if (spec.shining_specks > 0) {
      int by_shining =
          static_cast<int>(std::floor(shining_specks / spec.shining_specks));
      count += std::min(by_regular, by_shining);
    } else {
      count += by_regular;
    }
  }
  if (spec.trace_points > 0) {
    count += static_cast<int>(std::floor(trace_points / spec.trace_points));
  }
  return count;
}

bool TraceRestorePool::ConsumeRestore(
    const EquipPrototype& proto, const std::map<std::string, EquipSet>& sets) {
  const TraceCostSpec spec = ClassifyTraceItem(proto, sets);
  if (spec.tier == TraceTier::kNone) {
    return false;
  }
  auto bump_tier = [&] {
    if (spec.tier == TraceTier::kEternal) {
      ++restored_eternal;
    }
    if (spec.tier == TraceTier::kPitched) {
      ++restored_pitched;
    }
    if (spec.tier == TraceTier::kStandard && spec.trace_points == 960) {
      ++restored_arcane;
    }
  };
  if (spec.core_eligible && star_specks >= 200.0 &&
      shining_specks >= static_cast<double>(spec.shining_specks)) {
    star_specks -= 200.0;
    shining_specks -= static_cast<double>(spec.shining_specks);
    ++restored_core;
    bump_tier();
    return true;
  }
  if (spec.trace_points > 0 &&
      trace_points >= static_cast<double>(spec.trace_points)) {
    trace_points -= static_cast<double>(spec.trace_points);
    ++restored_pts;
    bump_tier();
    return true;
  }
  return false;
}

std::pair<double, double> TraceRestorePool::BossMissionPointsFor(
    const std::string& label) {
  // Max mission points per boss from Star_Force_Enhancement.wiki rev 556180.
  if (label == "Extreme Lotus") {
    return {14.0, 0.0};
  }
  if (label == "Hard Lotus") {
    return {7.0, 0.0};
  }
  if (label == "Hard Damien") {
    return {7.0, 0.0};
  }
  if (label == "Hard Lucid") {
    return {12.0, 0.0};
  }
  if (label == "Normal Lucid") {
    return {10.0, 0.0};
  }
  if (label == "Hard Will") {
    return {13.0, 0.0};
  }
  if (label == "Normal Will") {
    return {11.0, 0.0};
  }
  if (label == "Hard Guard Captain Darknell" || label == "Hard Darknell") {
    return {14.0, 0.0};
  }
  if (label == "Normal Guard Captain Darknell" || label == "Normal Darknell") {
    return {11.0, 0.0};
  }
  if (label == "Chaos Gloom") {
    return {13.0, 0.0};
  }
  if (label == "Normal Gloom") {
    return {11.0, 0.0};
  }
  if (label == "Hard Verus Hilla") {
    return {19.0, 0.0};
  }
  if (label == "Normal Verus Hilla") {
    return {17.0, 0.0};
  }
  if (label == "Chaos Guardian Angel Slime") {
    return {14.0, 0.0};
  }
  if (label == "Normal Guardian Angel Slime") {
    return {11.0, 0.0};
  }
  if (label == "Extreme Chosen Seren") {
    return {31.0, 0.0};
  }
  if (label == "Hard Chosen Seren") {
    return {27.0, 0.0};
  }
  if (label == "Normal Chosen Seren") {
    return {25.0, 0.0};
  }
  if (label == "Extreme Black Mage") {
    return {0.0, 50.0};
  }
  if (label == "Hard Black Mage") {
    return {0.0, 42.0};
  }
  return {0.0, 0.0};
}

}  // namespace ms
