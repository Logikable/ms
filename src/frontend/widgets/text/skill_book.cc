#include "src/frontend/widgets/text/skill_book.h"

#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "src/character/skill_placement.h"
#include "src/frontend/widgets/text/colors.h"
#include "src/protos/character.pb.h"
#include "src/protos/skill.pb.h"

namespace ms {
namespace {

// Appends `skill` to `out`, after any skill it requires. Skills are keyed by
// display name, which is what a requirement names. The skill is marked before
// recursing so a cycle in the data can't loop forever.
void EmitAfterRequirement(const Skill& skill,
                          const std::map<std::string, const Skill*>& by_name,
                          std::set<std::string>& emitted,
                          std::vector<const Skill*>& out) {
  if (!emitted.insert(skill.name()).second) {
    return;
  }
  if (skill.has_required_skill()) {
    std::map<std::string, const Skill*>::const_iterator it =
        by_name.find(skill.required_skill().skill_name());
    // A requirement from another page can't be ordered here. The player finds
    // it in its own book.
    if (it != by_name.end()) {
      EmitAfterRequirement(*it->second, by_name, emitted, out);
    }
  }
  out.push_back(&skill);
}

// Which block of the V page a node kind goes in, from the most exclusive to the
// least. The ranks are written out so renumbering VNodeKind can't reorder the
// page.
int VNodeRank(VNodeKind kind) {
  switch (kind) {
    case V_NODE_KIND_JOB:
      return 0;
    case V_NODE_KIND_BOOST:
      return 1;
    case V_NODE_KIND_ARCHETYPE:
      return 2;
    default:
      return 3;
  }
}

// The VI page's four blocks: the 6th job's own attacks, Masteries,
// Enhancements, then the nodes every job or its line shares.
int HexaNodeRank(HexaNodeKind kind) {
  switch (kind) {
    case HEXA_NODE_KIND_ORIGIN:
    case HEXA_NODE_KIND_ASCENT:
      return 0;
    case HEXA_NODE_KIND_MASTERY:
      return 1;
    case HEXA_NODE_KIND_ENHANCEMENT:
      return 2;
    default:
      return 3;
  }
}

bool Names(const google::protobuf::RepeatedPtrField<std::string>& list,
           const std::string& name) {
  return std::find(list.begin(), list.end(), name) != list.end();
}

}  // namespace

SkillBooks::SkillBooks(const std::map<std::string, Skill>& catalog)
    : catalog_(catalog) {
}

const std::vector<const Skill*>& SkillBooks::Page(JobAdvancement advancement,
                                                  bool hyper) const {
  const auto [memo, fresh] = pages_.try_emplace({advancement, hyper});
  std::vector<const Skill*>& ordered = memo->second;
  if (!fresh || advancement == JOB_ADVANCEMENT_UNSPECIFIED) {
    return ordered;
  }
  std::vector<const Skill*> result;
  for (const std::pair<const std::string, Skill>& entry : catalog_) {
    // A form takes its parent's row instead of a row of its own. It shares that
    // skill's skill_order, so listing both would put two skills in one place.
    if (ListedIn(entry.second, advancement) && entry.second.hyper() == hyper &&
        entry.second.replaces_skill_name().empty()) {
      result.push_back(&entry.second);
    }
  }
  std::stable_sort(result.begin(), result.end(),
                   [advancement](const Skill* a, const Skill* b) {
                     return SkillOrderIn(*a, advancement) <
                            SkillOrderIn(*b, advancement);
                   });

  std::map<std::string, const Skill*> by_name;
  for (const Skill* skill : result) {
    by_name[skill->name()] = skill;
  }
  std::set<std::string> emitted;
  for (const Skill* skill : result) {
    EmitAfterRequirement(*skill, by_name, emitted, ordered);
  }
  return ordered;
}

std::vector<const Skill*> SkillBooks::PageWithForms(
    JobAdvancement advancement, bool hyper,
    const google::protobuf::RepeatedPtrField<std::string>& toggles_on) const {
  std::vector<const Skill*> page = Page(advancement, hyper);
  if (toggles_on.empty()) {
    return page;
  }
  for (const std::pair<const std::string, Skill>& entry : catalog_) {
    const Skill& form = entry.second;
    if (form.replaces_skill_name().empty() ||
        !Names(toggles_on, form.toggle_skill_name())) {
      continue;
    }
    for (const Skill*& skill : page) {
      if (skill->name() == form.replaces_skill_name()) {
        skill = &form;
      }
    }
  }
  return page;
}

std::vector<const Skill*> SkillBooks::VNodes(
    JobAdvancement advancement,
    const google::protobuf::RepeatedPtrField<std::string>& defeated) const {
  std::vector<const Skill*> nodes;
  for (const Skill* skill : Page(advancement)) {
    if (skill->v_node() != V_NODE_KIND_UNSPECIFIED) {
      nodes.push_back(skill);
    }
  }
  std::stable_sort(nodes.begin(), nodes.end(),
                   [](const Skill* a, const Skill* b) {
                     return VNodeRank(a->v_node()) < VNodeRank(b->v_node());
                   });
  for (const Skill* node : Page(JOB_ADVANCEMENT_COMMON)) {
    if (node->unlock_boss().empty() || Names(defeated, node->unlock_boss())) {
      nodes.push_back(node);
    }
  }
  return nodes;
}

std::vector<const Skill*> SkillBooks::HexaNodes(
    JobAdvancement advancement) const {
  std::vector<const Skill*> nodes;
  for (const Skill* skill : Page(advancement)) {
    if (skill->hexa_node() != HEXA_NODE_KIND_UNSPECIFIED) {
      nodes.push_back(skill);
    }
  }
  return nodes;
}

std::vector<int> VNodeSectionBreaks(const std::vector<const Skill*>& nodes) {
  std::vector<int> breaks;
  for (int i = 1; i < static_cast<int>(nodes.size()); ++i) {
    if (VNodeRank(nodes[i]->v_node()) != VNodeRank(nodes[i - 1]->v_node())) {
      breaks.push_back(i);
    }
  }
  return breaks;
}

std::vector<int> HexaNodeSectionBreaks(const std::vector<const Skill*>& nodes) {
  std::vector<int> breaks;
  for (int i = 1; i < static_cast<int>(nodes.size()); ++i) {
    if (HexaNodeRank(nodes[i]->hexa_node()) !=
        HexaNodeRank(nodes[i - 1]->hexa_node())) {
      breaks.push_back(i);
    }
  }
  return breaks;
}

std::vector<int> BeginnerSectionBreaks(
    const std::vector<const Skill*>& skills) {
  auto section = [](const Skill* skill) {
    if (skill->guild() != GUILD_SKILL_UNSPECIFIED) {
      return 2;
    }
    return skill->granted_by_equip() ? 1 : 0;
  };
  std::vector<int> breaks;
  for (int i = 1; i < static_cast<int>(skills.size()); ++i) {
    if (section(skills[i]) != section(skills[i - 1])) {
      breaks.push_back(i);
    }
  }
  return breaks;
}

KindTag TagFor(const Skill& skill) {
  // The attack tag is orange, not red. Red means refused (colors.h), and attack
  // skills are never a problem, so red on every one of them would waste the
  // warning.
  switch (skill.kind()) {
    case SKILL_KIND_ATTACK:
    case SKILL_KIND_ACTIVE:
      return {"A:  ", kGold};
    case SKILL_KIND_AUTO_ATTACK:
      // Purple, not another yellow: an auto-attack isn't a kind of active, and
      // two tags in the same hue read as one.
      return {"AA: ", kPurple};
    case SKILL_KIND_PASSIVE:
      return {"P:  ", kGreen};
    default:
      return {"    ", kGray};
  }
}

}  // namespace ms
