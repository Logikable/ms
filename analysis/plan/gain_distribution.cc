#include "analysis/plan/gain_distribution.h"

#include <algorithm>
#include <cstddef>
#include <numeric>
#include <utility>
#include <vector>

namespace ms {

void GainDistribution::Add(double gain, double weight) {
  if (weight > 0.0) {
    gains_.push_back(gain);
    weights_.push_back(weight);
  }
}

void GainDistribution::Finish() {
  std::vector<std::size_t> order(gains_.size());
  std::iota(order.begin(), order.end(), 0);
  std::sort(order.begin(), order.end(), [this](std::size_t a, std::size_t b) {
    return gains_[a] < gains_[b];
  });
  std::vector<double> gains;
  std::vector<double> weights;
  double total = 0.0;
  for (std::size_t i : order) {
    total += weights_[i];
    if (!gains.empty() && gains.back() == gains_[i]) {
      weights.back() += weights_[i];
    } else {
      gains.push_back(gains_[i]);
      weights.push_back(weights_[i]);
    }
  }
  gains_ = std::move(gains);
  weights_ = std::move(weights);
  weight_before_.assign(gains_.size() + 1, 0.0);
  mass_before_.assign(gains_.size() + 1, 0.0);
  for (std::size_t i = 0; i < gains_.size(); ++i) {
    weights_[i] /= total;
    weight_before_[i + 1] = weight_before_[i] + weights_[i];
    mass_before_[i + 1] = mass_before_[i] + weights_[i] * gains_[i];
  }
}

void GainDistribution::Scale(double share) {
  for (double& gain : gains_) {
    gain *= share;
  }
  for (double& mass : mass_before_) {
    mass *= share;
  }
}

int GainDistribution::FirstAtOrAbove(double reserve) const {
  return static_cast<int>(
      std::lower_bound(gains_.begin(), gains_.end(), reserve) - gains_.begin());
}

double GainDistribution::MeanMax(double floor) const {
  const int at = FirstAtOrAbove(floor);
  return floor * weight_before_[at] + (mass_before_.back() - mass_before_[at]);
}

double GainDistribution::Below(double reserve) const {
  return weight_before_[FirstAtOrAbove(reserve)];
}

double GainDistribution::Stopped(double reserve) const {
  return mass_before_.back() - mass_before_[FirstAtOrAbove(reserve)];
}

namespace {

template <typename Excess>
double BisectReserve(double lo, double hi, Excess excess) {
  for (int step = 0; step < 100 && lo < hi; ++step) {
    const double mid = lo + (hi - lo) / 2;
    if (mid <= lo || mid >= hi) {
      break;
    }
    (excess(mid) > 0.0 ? lo : hi) = mid;
  }
  return hi;
}

}  // namespace

double GainDistribution::Reserve(double toll) const {
  const double hi = BisectReserve(low() - toll - 1.0, high(), [&](double r) {
    return MeanMax(r) - toll - r;
  });
  return std::min(hi, high());
}

double GainDistribution::Reserve(double toll, double rank_up,
                                 double carried) const {
  const double low_gain = empty() ? carried : low();
  const double high_gain = empty() ? carried : high();
  const double hi = BisectReserve(
      std::min(low_gain, carried) - toll - 1.0, std::max(high_gain, carried),
      [&](double r) {
        const double stay = empty() ? 0.0 : MeanMax(r);
        return (1.0 - rank_up) * stay + rank_up * carried - toll - r;
      });
  // With no rank above, the rule must stop on some roll it can draw.
  return rank_up == 0.0 ? std::min(hi, high_gain) : hi;
}

}  // namespace ms
