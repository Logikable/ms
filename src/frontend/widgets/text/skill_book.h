/* The skills each page of the Skills tab lists, in the order it lists them. */
#ifndef MS_SRC_FRONTEND_WIDGETS_TEXT_SKILL_BOOK_H_
#define MS_SRC_FRONTEND_WIDGETS_TEXT_SKILL_BOOK_H_

#include <map>
#include <string>
#include <utility>
#include <vector>

#include "ftxui/screen/color.hpp"
#include "src/protos/character.pb.h"
#include "src/protos/skill.pb.h"

namespace ms {

// The catalog sorted into books. A page is worked out the first time it is
// asked for and kept: the catalog is a thousand skills and a panel asks many
// times a frame. So the catalog must not change once a page has been read, and
// must outlive every pointer handed out.
class SkillBooks {
 public:
  explicit SkillBooks(const std::map<std::string, Skill>& catalog);

  // One page of an advancement's skills in GMS's skill_order, then reordered so
  // no skill comes before one it requires. `hyper` picks between the book and
  // the Hyper Skills for the same advancement; skill_order is unique across the
  // two. Vengeance forms are left out.
  const std::vector<const Skill*>& Page(JobAdvancement advancement,
                                        bool hyper = false) const;
  // The same with each Vengeance form whose toggle is in `toggles_on` on its
  // Benevolence skill's row.
  std::vector<const Skill*> PageWithForms(
      JobAdvancement advancement, bool hyper,
      const google::protobuf::RepeatedPtrField<std::string>& toggles_on) const;

  // Every V Matrix node a character at `advancement` holds, as one list in four
  // blocks: the job's own actives, the boosts for its book, its line's
  // archetype nodes, then the common nodes. A node a boss unlocks is left out
  // unless `defeated` names that boss.
  std::vector<const Skill*> VNodes(
      JobAdvancement advancement,
      const google::protobuf::RepeatedPtrField<std::string>& defeated = {})
      const;

  // The HEXA nodes `advancement` lists, in book order: Origin and Ascent, the
  // Masteries, the Enhancements, then the common nodes. A skill that only rides
  // on a node's level (hexa_core) is left to that node's Inspect card.
  std::vector<const Skill*> HexaNodes(JobAdvancement advancement) const;

 private:
  const std::map<std::string, Skill>& catalog_;
  mutable std::map<std::pair<JobAdvancement, bool>, std::vector<const Skill*>>
      pages_;
};

// The index of the first node of each block after the first, so the caller can
// draw a rule above each. A missing block adds no break. One for each list that
// has blocks: VNodes, HexaNodes, and the beginner's page (Blessing of the
// Fairy, the worn rings' skills, then the guild's).
std::vector<int> VNodeSectionBreaks(const std::vector<const Skill*>& nodes);
std::vector<int> HexaNodeSectionBreaks(const std::vector<const Skill*>& nodes);
std::vector<int> BeginnerSectionBreaks(const std::vector<const Skill*>& skills);

// The tag at the start of a skill row, saying how the skill is used. Every tag
// is four columns wide, so every name starts in the same place.
struct KindTag {
  const char* text;
  ftxui::Color color;
};
constexpr int kSkillTagWidth = 4;
KindTag TagFor(const Skill& skill);

}  // namespace ms

#endif  // MS_SRC_FRONTEND_WIDGETS_TEXT_SKILL_BOOK_H_
