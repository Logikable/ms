#ifndef MS_SRC_CHARACTER_EXP_TABLE_H_
#define MS_SRC_CHARACTER_EXP_TABLE_H_

#include <cstdint>

#include "src/protos/character.pb.h"

namespace ms {

constexpr int kMaxLevel = 350;

// Where effects that grow with the character's level stop, as in KMS 1.2.422:
// no Hyper Stat points or stat-per-9-levels potential past it, and
// account-level skills keep the max level they had when it was the cap.
constexpr int kLevelScalingCap = 300;

// Where the 6th advancement opens and the 5th job's band ends. Every job levels
// on past it to kMaxLevel, with or without a 6th job; the sims' standard climb
// stops here.
constexpr int kSixthJobLevel = 260;

// Where Burning stops: a character behind the rest of the account gains several
// levels at a time up to here, and one at a time above it.
constexpr int kBurningLevel = kSixthJobLevel;

// Whether `job` is offered the 6th job: the user's call, job by job, not
// whether its HEXA skills are all written.
bool SixthJobWritten(Job job);

// EXP required to advance from `level` to `level + 1`. Returns 0 for level < 1
// or level >= kMaxLevel.
int64_t ExpToNextLevel(int level);

}  // namespace ms

#endif  // MS_SRC_CHARACTER_EXP_TABLE_H_
