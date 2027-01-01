#include "src/character/job_branch.h"

#include <array>

#include "src/protos/character.pb.h"

namespace ms {
namespace {

struct JobEntry {
  JobBranch branch = JobBranch::kNone;
  JobOrigin origin = JobOrigin::kExplorer;
  Job first = JOB_UNSPECIFIED;
  Job line = JOB_UNSPECIFIED;
};

constexpr std::array<JobEntry, Job_ARRAYSIZE> BuildJobTable() {
  std::array<JobEntry, Job_ARRAYSIZE> table{};
  table[JOB_BEGINNER].branch = JobBranch::kBeginner;
  table[JOB_DEMON].branch = JobBranch::kBeginner;
  table[JOB_DEMON].origin = JobOrigin::kDemon;
  for (const FirstJob& first : kFirstJobs) {
    table[first.job] = {first.branch, first.origin, first.job, JOB_UNSPECIFIED};
    if (first.origin == JobOrigin::kDemon) {
      table[first.job].line = first.job;
    }
  }
  for (const JobLine& line : kJobLines) {
    for (Job job : {line.second, line.third, line.fourth}) {
      const JobEntry& first = table[line.first];
      table[job] = {line.branch, first.origin, line.first,
                    first.line != JOB_UNSPECIFIED ? first.line : line.second};
    }
  }
  // Written by the lines that stop early.
  table[JOB_UNSPECIFIED] = JobEntry{};
  return table;
}

constexpr std::array<JobEntry, Job_ARRAYSIZE> kJobTable = BuildJobTable();

struct AdvancementEntry {
  Job job = JOB_UNSPECIFIED;
  int stage = 0;
};

constexpr std::array<AdvancementEntry, JobAdvancement_ARRAYSIZE>
BuildAdvancementTable() {
  std::array<AdvancementEntry, JobAdvancement_ARRAYSIZE> table{};
  for (const FirstJob& first : kFirstJobs) {
    table[first.advancement] = {first.job, 1};
  }
  for (const JobLine& line : kJobLines) {
    table[line.adv2] = {line.second, 2};
    table[line.adv3] = {line.third, 3};
    table[line.adv4] = {line.fourth, 4};
    table[line.adv5] = {line.fourth, 5};
    table[line.adv6] = {line.fourth, 6};
  }
  table[JOB_ADVANCEMENT_UNSPECIFIED] = AdvancementEntry{};
  return table;
}

constexpr std::array<AdvancementEntry, JobAdvancement_ARRAYSIZE>
    kAdvancementTable = BuildAdvancementTable();

}  // namespace

JobBranch BranchOf(Job job) {
  const int index = static_cast<int>(job);
  if (index < 0 || index >= Job_ARRAYSIZE) {
    return JobBranch::kNone;
  }
  return kJobTable[index].branch;
}

JobOrigin OriginOf(Job job) {
  const int index = static_cast<int>(job);
  if (index < 0 || index >= Job_ARRAYSIZE) {
    return JobOrigin::kExplorer;
  }
  return kJobTable[index].origin;
}

Job FirstJobOf(Job job) {
  const int index = static_cast<int>(job);
  if (index < 0 || index >= Job_ARRAYSIZE) {
    return JOB_UNSPECIFIED;
  }
  return kJobTable[index].first;
}

Job BeginnerOf(JobOrigin origin) {
  return origin == JobOrigin::kDemon ? JOB_DEMON : JOB_BEGINNER;
}

bool IsBeginner(Job job) {
  return BranchOf(job) == JobBranch::kBeginner;
}

bool UsesFury(Job job) {
  return FirstJobOf(job) == JOB_DEMON_SLAYER;
}

Job LineOf(Job job) {
  const int index = static_cast<int>(job);
  if (index < 0 || index >= Job_ARRAYSIZE) {
    return JOB_UNSPECIFIED;
  }
  return kJobTable[index].line;
}

int StageForAdvancement(JobAdvancement advancement) {
  const int index = static_cast<int>(advancement);
  if (index < 0 || index >= JobAdvancement_ARRAYSIZE) {
    return 0;
  }
  return kAdvancementTable[index].stage;
}

Job JobForAdvancement(JobAdvancement advancement) {
  const int index = static_cast<int>(advancement);
  if (index < 0 || index >= JobAdvancement_ARRAYSIZE) {
    return JOB_UNSPECIFIED;
  }
  return kAdvancementTable[index].job;
}

}  // namespace ms
