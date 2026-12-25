/* Link skills: each job line past level 70 contributes up to 3 rungs, summed
 * across lines in the same branch. LinkTally stores inactive characters; the
 * active character's current level is folded in on read.
 */
#ifndef MS_SRC_CHARACTER_LINK_H_
#define MS_SRC_CHARACTER_LINK_H_

#include <map>

#include "src/character/stat_preset.h"
#include "src/protos/character.pb.h"

namespace ms {

inline constexpr int kLinkRungLevels[] = {70, 120, 210};
inline constexpr int kLinkRungsPerLine = 3;
// Equipped slots beyond the character's own free branch link skill.
inline constexpr int kMaxEquippedLinkSkills = 12;
// Account level that triggers the Link Skills discovery trail.
inline constexpr int kLinkSkillsLevel = kLinkRungLevels[0];

int LinkRungsFor(int level);

const LinkPreset& PresetOf(const LinkSkills& link, StatPreset slot);
LinkPreset& PresetOf(LinkSkills& link, StatPreset slot);

// Best level reached per job line (keyed by 2nd job; lines without 2nd job are
// ignored).
class LinkTally {
 public:
  void Record(Job job, int level);
  // Summed rungs for branch `line` (Skill.link_line, the branch's 1st job).
  int LevelFor(Job line) const;
  // Same, folding in one extra character without mutating the tally.
  int LevelFor(Job line, Job also, int also_level) const;

  const std::map<Job, int>& best_by_line() const {
    return best_;
  }

  bool empty() const {
    return best_.empty();
  }

 private:
  std::map<Job, int> best_;
};

}  // namespace ms

#endif  // MS_SRC_CHARACTER_LINK_H_
