// What it costs to star force a save's worn gear from one star count to the
// next: every worn item at --from stars taken to --to, rolled together many
// times, with the meso and the booms (spares a trace recovery eats) at the
// median and at --share. The total's tail comes from rolling every item in the
// same run, not from adding each item's own.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <random>
#include <string>
#include <vector>

#include "absl/flags/flag.h"
#include "absl/flags/parse.h"
#include "analysis/sim_world.h"
#include "src/game_state.h"
#include "src/item/equip_instance.h"
#include "src/item/upgrade/star_force_cost.h"
#include "src/save/save.h"

ABSL_FLAG(std::string, save, "", "The save to read. Use a copy.");
ABSL_FLAG(int, from, 18, "Take every worn item at this many stars...");
ABSL_FLAG(int, to, 19, "...to this many.");
ABSL_FLAG(bool, farm, false, "Read the farm preset instead of the boss one.");
ABSL_FLAG(int, runs, 200000, "Runs to roll.");
ABSL_FLAG(double, share, 0.9, "The quantile to report beside the median.");

namespace ms {
namespace {

struct Piece {
  std::string name;
  int level = 0;
};

struct Outcome {
  int64_t meso = 0;
  int booms = 0;
};

// One run of `piece` from `from` to `to`. A boom is recovered at once, as
// the game's trace recovery does, for no meso but a spare copy.
Outcome Roll(const Piece& piece, int from, int to, std::mt19937& rng) {
  std::uniform_int_distribution<int> dist(1, 10000);
  Outcome out;
  int stars = from;
  while (stars < to) {
    out.meso += StarForceCost(piece.level, stars);
    const StarForceRate rate = EquipInstance::RateAt(stars);
    const int roll = dist(rng);
    if (roll <= rate.success) {
      ++stars;
    } else if (rate.destroy > 0 && roll > 10000 - rate.destroy) {
      ++out.booms;
      stars = EquipInstance::RecoveryStars(stars);
    }
  }
  return out;
}

template <typename T>
T Quantile(std::vector<T> values, double share) {
  std::sort(values.begin(), values.end());
  const std::size_t at = std::min(
      values.size() - 1, static_cast<std::size_t>(share * values.size()));
  return values[at];
}

double Billions(int64_t meso) {
  return meso / 1e9;
}

int Run() {
  const Catalogs catalogs = LoadCatalogs();
  GameState state = NewState(catalogs, 1);
  const LoadResult load = LoadGameFromFile(state, absl::GetFlag(FLAGS_save));
  if (load.status != LoadStatus::kLoaded) {
    std::fprintf(stderr, "%s\n", load.message.c_str());
    return 1;
  }
  const int from = absl::GetFlag(FLAGS_from);
  const int to = absl::GetFlag(FLAGS_to);
  const StatPreset preset =
      absl::GetFlag(FLAGS_farm) ? StatPreset::kFirst : StatPreset::kSecond;
  std::vector<Piece> pieces;
  for (int i = EquipSlot_MIN; i <= EquipSlot_MAX; ++i) {
    if (!EquipSlot_IsValid(i)) {
      continue;
    }
    const EquipInstance* item =
        state.character.WornAt(preset, static_cast<EquipSlot>(i));
    if (item != nullptr && item->stars() == from) {
      pieces.push_back({item->name(), item->prototype().required_level()});
    }
  }
  if (pieces.empty()) {
    std::printf("Nothing worn at %d stars.\n", from);
    return 0;
  }
  const int runs = absl::GetFlag(FLAGS_runs);
  const double share = absl::GetFlag(FLAGS_share);
  std::mt19937 rng(1);
  std::vector<std::vector<int64_t>> meso(pieces.size());
  std::vector<std::vector<int>> booms(pieces.size());
  std::vector<int64_t> total_meso;
  std::vector<int> total_booms;
  for (int run = 0; run < runs; ++run) {
    Outcome total;
    for (std::size_t p = 0; p < pieces.size(); ++p) {
      const Outcome one = Roll(pieces[p], from, to, rng);
      meso[p].push_back(one.meso);
      booms[p].push_back(one.booms);
      total.meso += one.meso;
      total.booms += one.booms;
    }
    total_meso.push_back(total.meso);
    total_booms.push_back(total.booms);
  }
  std::printf(
      "%d -> %d stars, %d runs. Meso in billions; p%.0f beside p50.\n\n", from,
      to, runs, share * 100);
  const std::string tail = "p" + std::to_string(static_cast<int>(share * 100));
  std::printf("%-34s %4s %8s %8s %8s %6s %6s\n", "Item", "Lv", "Attempt", "p50",
              tail.c_str(), "Boom50", ("Boom" + tail.substr(1)).c_str());
  for (std::size_t p = 0; p < pieces.size(); ++p) {
    std::printf("%-34s %4d %8.2f %8.2f %8.2f %6d %6d\n", pieces[p].name.c_str(),
                pieces[p].level, Billions(StarForceCost(pieces[p].level, from)),
                Billions(Quantile(meso[p], 0.5)),
                Billions(Quantile(meso[p], share)), Quantile(booms[p], 0.5),
                Quantile(booms[p], share));
  }
  std::printf("%-34s %4s %8s %8.2f %8.2f %6d %6d\n", "All together", "", "",
              Billions(Quantile(total_meso, 0.5)),
              Billions(Quantile(total_meso, share)), Quantile(total_booms, 0.5),
              Quantile(total_booms, share));
  return 0;
}

}  // namespace
}  // namespace ms

int main(int argc, char** argv) {
  absl::ParseCommandLine(argc, argv);
  return ms::Run();
}
