/* Decision-policy and baseline bug-fix toggles for progression_sim and its
 * planners.
 *
 * Baseline bug fixes (fix_*) default to true and can be turned off to reproduce
 * the raw pre-fix baseline. Further policy improvements (added later) default
 * to false.
 */
#ifndef MS_ANALYSIS_POLICY_CONFIG_H_
#define MS_ANALYSIS_POLICY_CONFIG_H_

namespace ms {

struct PolicyConfig {
  bool fix_bag_overflow = true;
  bool fix_accessory_overwrite = true;
  bool fix_frenzy_purchase = true;
  bool smart_equip = true;
  bool safe_stars = true;
  bool sacred_force = true;
  bool hexa_ia_legion = true;
  bool unblock_23star = true;
  bool familiar_guard = true;
  bool roi_budget = true;
  bool boss_tracking = true;
  bool endgame_tuning = true;
};

const PolicyConfig& Policy();
void SetPolicy(const PolicyConfig& config);

// Restores the previous PolicyConfig on scope exit, for unit tests.
class ScopedPolicy {
 public:
  explicit ScopedPolicy(const PolicyConfig& config) : previous_(Policy()) {
    SetPolicy(config);
  }
  ~ScopedPolicy() {
    SetPolicy(previous_);
  }

 private:
  PolicyConfig previous_;
};

}  // namespace ms

#endif  // MS_ANALYSIS_POLICY_CONFIG_H_
