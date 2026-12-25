#include "src/character/job_branch.h"

#include <array>

#include "src/protos/character.pb.h"

namespace ms {
namespace {

struct JobEntry {
  JobBranch branch = JobBranch::kNone;
  Job line = JOB_UNSPECIFIED;
};

constexpr std::array<JobEntry, Job_ARRAYSIZE> BuildJobTable() {
  std::array<JobEntry, Job_ARRAYSIZE> table{};
  table[JOB_BEGINNER].branch = JobBranch::kBeginner;
  for (const FirstJob& first : kFirstJobs) {
    table[first.job].branch = first.branch;
  }
  for (const JobLine& line : kJobLines) {
    for (Job job : {line.second, line.third, line.fourth}) {
      table[job] = {line.branch, line.second};
    }
  }
  return table;
}

constexpr std::array<JobEntry, Job_ARRAYSIZE> kJobTable = BuildJobTable();

}  // namespace

JobBranch BranchOf(Job job) {
  const int index = static_cast<int>(job);
  if (index < 0 || index >= Job_ARRAYSIZE) {
    return JobBranch::kNone;
  }
  return kJobTable[index].branch;
}

Job LineOf(Job job) {
  const int index = static_cast<int>(job);
  if (index < 0 || index >= Job_ARRAYSIZE) {
    return JOB_UNSPECIFIED;
  }
  return kJobTable[index].line;
}

}  // namespace ms
