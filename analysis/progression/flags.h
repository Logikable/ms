// The progression_sim flags its libraries read.
#ifndef MS_ANALYSIS_PROGRESSION_FLAGS_H_
#define MS_ANALYSIS_PROGRESSION_FLAGS_H_

#include <string>
#include <vector>

#include "absl/flags/declare.h"

ABSL_DECLARE_FLAG(bool, detail);
ABSL_DECLARE_FLAG(bool, endgame);
ABSL_DECLARE_FLAG(double, total_days);
ABSL_DECLARE_FLAG(bool, drop_use);
ABSL_DECLARE_FLAG(int, checkpoint_at);
ABSL_DECLARE_FLAG(std::vector<std::string>, potential_levels);
ABSL_DECLARE_FLAG(std::string, stats_out);

#endif  // MS_ANALYSIS_PROGRESSION_FLAGS_H_
