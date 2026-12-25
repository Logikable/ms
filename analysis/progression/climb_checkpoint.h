// Saves a climb partway and resumes it. A field added to Climb or Session needs
// its line on both sides here.
#ifndef MS_ANALYSIS_PROGRESSION_CLIMB_CHECKPOINT_H_
#define MS_ANALYSIS_PROGRESSION_CLIMB_CHECKPOINT_H_

#include "analysis/progression/session.h"

namespace ms {

// Saves the climb the first time it reaches the checkpoint level.
void NoteCheckpoint(Session& run, const ClimbCursor& cursor);

// Loads a saved climb, if this build wrote one for this branch and seed. A
// resumed run has nothing left to save.
bool ResumeClimb(Session& run, ClimbCursor* cursor);

}  // namespace ms

#endif  // MS_ANALYSIS_PROGRESSION_CLIMB_CHECKPOINT_H_
