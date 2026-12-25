// The daily bosses: which fights are worth a try, and the tries.
#ifndef MS_ANALYSIS_PROGRESSION_BOSSING_H_
#define MS_ANALYSIS_PROGRESSION_BOSSING_H_

#include "analysis/progression/session.h"

namespace ms {

// Attempts every open fight worth trying, wears what dropped, and returns
// whether any was fought. A loss costs only playtime: the daily limit is used
// by a clear, not an attempt.
bool TakeOnBosses(Session& run, int level, bool levelled);

}  // namespace ms

#endif  // MS_ANALYSIS_PROGRESSION_BOSSING_H_
