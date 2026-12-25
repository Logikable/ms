#include "analysis/progression/flags.h"

#include <string>
#include <vector>

#include "absl/flags/flag.h"

ABSL_FLAG(bool, detail, false,
          "Also print the map and the weapon each level was spent on.");
ABSL_FLAG(bool, endgame, true,
          "Print what the days after the cap add up to: the best money map "
          "farmed and the dailies run, with the purse still spending.");
ABSL_FLAG(double, total_days, 120.0,
          "Stop every branch this many days after it started -- the climb and "
          "the days after the cap are one budget, which is what makes a fight "
          "nobody beats a wall rather than a run that stopped short.");
ABSL_FLAG(bool, drop_use, false,
          "Print, for every boss drop, what dropped and what was used while it "
          "still mattered, over every run, against its drop rate.");
ABSL_FLAG(int, checkpoint_at, 0,
          "Write each branch's climb down the moment it reaches this level, "
          "and start the next run there instead of climbing to it again. 0 "
          "climbs the whole ladder every time. A file is stamped with the "
          "binary that wrote it and thrown away by any other, so a checkpoint "
          "cannot outlive the change it was cut through -- which also means "
          "the first run after a build climbs the whole way.");
ABSL_FLAG(std::vector<std::string>, potential_levels,
          std::vector<std::string>({"140", "170", "200", "230", "260"}),
          "Levels at which to record every worn piece's main and bonus "
          "potential, for the table the report ends on. The end of the run is "
          "always recorded too.");
ABSL_FLAG(
    std::string, stats_out, "",
    "Write every run's stats to this file, one per line, for "
    "//analysis/sims:stats_report. Can't be combined with --checkpoint_at: a "
    "resumed climb has lost its tallies.");
