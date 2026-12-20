#include "analysis/policy_config.h"

namespace ms {
namespace {

PolicyConfig& CurrentPolicy() {
  static PolicyConfig config;
  return config;
}

}  // namespace

const PolicyConfig& Policy() {
  return CurrentPolicy();
}

void SetPolicy(const PolicyConfig& config) {
  CurrentPolicy() = config;
}

}  // namespace ms
