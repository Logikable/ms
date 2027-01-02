#include "src/skill_catalog.h"

#include <algorithm>
#include <array>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "google/protobuf/descriptor.h"
#include "src/character/job_branch.h"
#include "src/character/skill_placement.h"
#include "src/protos/character.pb.h"
#include "src/protos/skill.pb.h"

namespace ms {

struct SkillCatalog::Data {
  std::map<std::string, Skill> skills;
  std::deque<Skill> resolved_overrides;
  BoostHeirs boost_heirs;
  std::map<std::string, const Skill*, std::less<>> by_name;
  std::array<std::vector<JobSkill>, Job_ARRAYSIZE> for_job;
  std::array<std::vector<JobSkill>, Job_ARRAYSIZE> account_for_job;
  std::array<std::vector<const Skill*>, Job_ARRAYSIZE> supersedes_for_job;
  std::vector<const Skill*> replaces_skills;
  std::array<std::vector<const Skill*>, Job_ARRAYSIZE> buffs_for_job;
  std::array<std::vector<const Skill*>, Job_ARRAYSIZE> boost_for_job;
  std::array<std::vector<const Skill*>, Job_ARRAYSIZE> ally_grants_for_job;
  std::vector<const Skill*> bonus_level_skills;
  std::vector<const Skill*> ally_bonus_level_skills;
  std::vector<const Skill*> arcane_force_skills;
  std::array<std::vector<const Skill*>, Job_ARRAYSIZE> mastery_for_job;
};

namespace {

constexpr int kStages = 6;

// Matches CharacterInstance::HasAdvancement's job->advancement lineage.
constexpr std::array<std::array<JobAdvancement, kStages>, Job_ARRAYSIZE>
BuildLineageTable() {
  std::array<std::array<JobAdvancement, kStages>, Job_ARRAYSIZE> table{};
  for (const FirstJob& first : kFirstJobs) {
    table[first.job][0] = first.advancement;
  }
  for (const JobLine& line : kJobLines) {
    JobAdvancement adv1 = JOB_ADVANCEMENT_UNSPECIFIED;
    for (const FirstJob& first : kFirstJobs) {
      if (first.job == line.first) {
        adv1 = first.advancement;
      }
    }
    table[line.second] = {adv1, line.adv2};
    table[line.third] = {adv1, line.adv2, line.adv3};
    table[line.fourth] = {adv1,      line.adv2, line.adv3,
                          line.adv4, line.adv5, line.adv6};
  }
  // Written by the lines that stop early.
  table[JOB_UNSPECIFIED] = {};
  return table;
}

constexpr std::array<std::array<JobAdvancement, kStages>, Job_ARRAYSIZE>
    kLineage = BuildLineageTable();

int JobIndex(Job job) {
  const int idx = static_cast<int>(job);
  return (idx >= 0 && idx < Job_ARRAYSIZE) ? idx : 0;
}

bool JobCanHoldBook(Job job, const Skill& skill) {
  const std::array<JobAdvancement, kStages>& lineage = kLineage[JobIndex(job)];
  for (const SkillPlacement& placement : skill.placement()) {
    const JobAdvancement adv = placement.job_advancement();
    if (adv == JOB_ADVANCEMENT_BEGINNER) {
      return true;
    }
    if (adv == JOB_ADVANCEMENT_UNSPECIFIED) {
      continue;
    }
    for (JobAdvancement held : lineage) {
      if (held == adv) {
        return true;
      }
    }
  }
  return false;
}

bool JobHasLineOverride(Job job, const Skill& skill) {
  const Job line = LineOf(job);
  if (line == JOB_UNSPECIFIED) {
    return false;
  }
  for (const LineOverride& ov : skill.line_overrides()) {
    if (ov.line() == line) {
      return true;
    }
  }
  return false;
}

bool JobCanReachSkill(Job job, const Skill& skill) {
  if (skill.v_node() != V_NODE_KIND_UNSPECIFIED) {
    return ListedIn(skill, JOB_ADVANCEMENT_COMMON) ||
           JobCanHoldBook(job, skill);
  }
  if (skill.hexa_node() != HEXA_NODE_KIND_UNSPECIFIED ||
      !skill.hexa_core().empty()) {
    return JobCanHoldBook(job, skill);
  }
  if (skill.link_line() != JOB_UNSPECIFIED || skill.granted_by_equip()) {
    return true;
  }
  if (skill.line_held()) {
    return JobHasLineOverride(job, skill);
  }
  return JobCanHoldBook(job, skill);
}

double LongestBuffDurationLocal(const Buff& buff) {
  double longest = buff.duration_seconds();
  for (const Stance& stance : buff.stance()) {
    longest = std::max(longest, stance.duration_seconds());
  }
  return longest;
}

bool GrantsBuffToAlliesLocal(const Skill& skill) {
  return LongestBuffDurationLocal(skill.buff()) > 0.0 &&
         (skill.buff().has_ally_base() || skill.buff().has_ally_per_level());
}

bool GrantsToAlliesLocal(const Skill& skill) {
  return skill.has_ally_base() || skill.has_ally_per_level() ||
         GrantsBuffToAlliesLocal(skill);
}

// Same merge rule as damage.cc's ForJob: repeated fields present on the
// override replace rather than append.
Skill MergeLineOverride(const Skill& skill, const Skill& patch) {
  Skill merged = skill;
  merged.clear_line_overrides();
  std::vector<const google::protobuf::FieldDescriptor*> set;
  patch.GetReflection()->ListFields(patch, &set);
  for (const google::protobuf::FieldDescriptor* field : set) {
    if (field->is_repeated()) {
      merged.GetReflection()->ClearField(&merged, field);
    }
  }
  merged.MergeFrom(patch);
  return merged;
}

}  // namespace

SkillCatalog::SkillCatalog()
    : data_([]() {
        static const Data kEmpty;
        return std::shared_ptr<const Data>(&kEmpty, [](const Data*) {});
      }()) {
}

SkillCatalog::SkillCatalog(std::shared_ptr<const Data> data)
    : data_(std::move(data)) {
}

SkillCatalog SkillCatalog::Build(std::map<std::string, Skill> skills) {
  auto data = std::make_shared<Data>();
  data->skills = std::move(skills);
  // One forward pass over std::map preserves exact catalog key order in every
  // bucket.
  for (const std::pair<const std::string, Skill>& entry : data->skills) {
    const Skill& skill = entry.second;
    data->by_name.emplace(skill.name(), &skill);
    if (skill.inherits_boosts() && !skill.supersedes_skill_name().empty()) {
      data->boost_heirs[skill.supersedes_skill_name()].push_back(skill.name());
    }
    // A pulse goes by its skill's name, a loaded attack by its own.
    const std::string& pulse_of = skill.buff().pulse().inherits_boosts_of();
    if (!pulse_of.empty()) {
      data->boost_heirs[pulse_of].push_back(skill.name());
    }
    const Magazine& magazine = skill.buff().magazine();
    if (!magazine.inherits_boosts_of().empty()) {
      data->boost_heirs[magazine.inherits_boosts_of()].push_back(
          magazine.label());
    }
    if (!skill.replaces_skill_name().empty()) {
      data->replaces_skills.push_back(&skill);
    }
    if (skill.base().skill_level_bonus() > 0.0) {
      data->bonus_level_skills.push_back(&skill);
    }
    const bool grants_to_allies = GrantsToAlliesLocal(skill);
    if (grants_to_allies &&
        (skill.ally_base().skill_level_bonus() > 0.0 ||
         skill.ally_per_level().skill_level_bonus() > 0.0)) {
      data->ally_bonus_level_skills.push_back(&skill);
    }
    if (skill.base().arcane_force() != 0.0 ||
        skill.per_level().arcane_force() != 0.0) {
      data->arcane_force_skills.push_back(&skill);
    }

    // Pre-resolve any line_overrides once per line (shared across 2nd/3rd/4th
    // jobs in that line).
    std::array<const Skill*, Job_ARRAYSIZE> override_by_line{};
    for (const LineOverride& ov : skill.line_overrides()) {
      const int line_idx = JobIndex(ov.line());
      if (ov.line() != JOB_UNSPECIFIED &&
          override_by_line[line_idx] == nullptr) {
        data->resolved_overrides.push_back(
            MergeLineOverride(skill, ov.skill()));
        override_by_line[line_idx] = &data->resolved_overrides.back();
      }
    }

    const bool has_supersedes = !skill.supersedes_skill_name().empty();
    const bool grants_buff = LongestBuffDurationLocal(skill.buff()) > 0.0;
    const bool has_boost = skill.boost_size() > 0;
    const bool is_account = skill.account_levels_per_level() > 0;
    const bool is_mastery = skill.base().mastery() > 0.0;
    // LearnBook reads empowered_form and buff.magazine without HoldsSkillFrom,
    // so keep those rare skills visible to every job.
    const bool always_in_learned = skill.empowered_form_size() > 0 ||
                                   skill.buff().magazine().charges() > 0;

    for (int j = 0; j < Job_ARRAYSIZE; ++j) {
      const Job job = static_cast<Job>(j);
      if (is_mastery && JobCanHoldBook(job, skill)) {
        data->mastery_for_job[j].push_back(&skill);
      }
      const bool reachable = JobCanReachSkill(job, skill);
      if (!reachable && !always_in_learned) {
        continue;
      }
      const Job line = LineOf(job);
      const Skill* resolved = (line != JOB_UNSPECIFIED &&
                               override_by_line[JobIndex(line)] != nullptr)
                                  ? override_by_line[JobIndex(line)]
                                  : &skill;
      data->for_job[j].push_back(JobSkill{&skill, resolved});
      if (is_account) {
        data->account_for_job[j].push_back(JobSkill{&skill, resolved});
      }
      if (!reachable) {
        continue;
      }
      if (has_supersedes) {
        data->supersedes_for_job[j].push_back(&skill);
      }
      if (grants_buff) {
        data->buffs_for_job[j].push_back(&skill);
      }
      if (has_boost) {
        data->boost_for_job[j].push_back(&skill);
      }
      if (grants_to_allies) {
        data->ally_grants_for_job[j].push_back(&skill);
      }
    }
  }
  return SkillCatalog(std::move(data));
}

const std::map<std::string, Skill>& SkillCatalog::all() const {
  return data_->skills;
}

const BoostHeirs& SkillCatalog::boost_heirs() const {
  return data_->boost_heirs;
}

const Skill* SkillCatalog::FindByName(std::string_view name) const {
  auto it = data_->by_name.find(name);
  return it == data_->by_name.end() ? nullptr : it->second;
}

const std::vector<SkillCatalog::JobSkill>& SkillCatalog::for_job(
    Job job) const {
  return data_->for_job[JobIndex(job)];
}

const std::vector<SkillCatalog::JobSkill>& SkillCatalog::account_for_job(
    Job job) const {
  return data_->account_for_job[JobIndex(job)];
}

const std::vector<const Skill*>& SkillCatalog::supersedes_for_job(
    Job job) const {
  return data_->supersedes_for_job[JobIndex(job)];
}

const std::vector<const Skill*>& SkillCatalog::replaces_skills() const {
  return data_->replaces_skills;
}

const std::vector<const Skill*>& SkillCatalog::buffs_for_job(Job job) const {
  return data_->buffs_for_job[JobIndex(job)];
}

const std::vector<const Skill*>& SkillCatalog::boost_for_job(Job job) const {
  return data_->boost_for_job[JobIndex(job)];
}

const std::vector<const Skill*>& SkillCatalog::ally_grants_for_job(
    Job job) const {
  return data_->ally_grants_for_job[JobIndex(job)];
}

const std::vector<const Skill*>& SkillCatalog::bonus_level_skills() const {
  return data_->bonus_level_skills;
}

const std::vector<const Skill*>& SkillCatalog::ally_bonus_level_skills() const {
  return data_->ally_bonus_level_skills;
}

const std::vector<const Skill*>& SkillCatalog::arcane_force_skills() const {
  return data_->arcane_force_skills;
}

const std::vector<const Skill*>& SkillCatalog::mastery_for_job(Job job) const {
  return data_->mastery_for_job[JobIndex(job)];
}

}  // namespace ms
