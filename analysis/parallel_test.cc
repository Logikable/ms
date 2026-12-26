#include "analysis/parallel.h"

#include <gtest/gtest.h>

#include <atomic>
#include <mutex>
#include <set>
#include <thread>
#include <vector>

#ifdef __linux__
#include <sched.h>
#endif

namespace ms {
namespace {

TEST(ParallelForTest, RunsEveryIndexOnce) {
  std::vector<int> runs(1000, 0);
  ParallelFor(static_cast<int>(runs.size()), [&](int i) { ++runs[i]; });
  for (int count : runs) {
    EXPECT_EQ(count, 1);
  }
}

// A sweep's branches each price their shelf through it, so a call from inside
// a body must finish every inner index before the outer one goes on.
TEST(ParallelForTest, ACallInsideABodyFinishesBeforeItReturns) {
  constexpr int kOuter = 24;
  constexpr int kInner = 50;
  std::vector<int> sums(kOuter, 0);
  ParallelFor(kOuter, [&](int i) {
    std::vector<int> inner(kInner, 0);
    ParallelFor(kInner, [&](int j) { inner[j] = j; });
    for (int value : inner) {
      sums[i] += value;
    }
  });
  for (int sum : sums) {
    EXPECT_EQ(sum, kInner * (kInner - 1) / 2);
  }
}

TEST(ParallelForTest, DefaultThreadsFollowsAffinity) {
  const int initial = DefaultParallelThreads();
  EXPECT_GE(initial, 1);
#ifdef __linux__
  cpu_set_t original;
  CPU_ZERO(&original);
  ASSERT_EQ(sched_getaffinity(0, sizeof(original), &original), 0);
  EXPECT_EQ(initial, CPU_COUNT(&original));

  std::vector<int> allowed_cpus;
  for (int cpu = 0; cpu < CPU_SETSIZE; ++cpu) {
    if (CPU_ISSET(cpu, &original)) {
      allowed_cpus.push_back(cpu);
    }
  }
  struct RestoreAffinity {
    const cpu_set_t& mask;
    ~RestoreAffinity() {
      sched_setaffinity(0, sizeof(mask), &mask);
    }
  } restore{original};

  for (int want : {1, 2}) {
    if (static_cast<int>(allowed_cpus.size()) < want) {
      continue;
    }
    cpu_set_t subset;
    CPU_ZERO(&subset);
    for (int i = 0; i < want; ++i) {
      CPU_SET(allowed_cpus[i], &subset);
    }
    ASSERT_EQ(sched_setaffinity(0, sizeof(subset), &subset), 0);
    EXPECT_EQ(DefaultParallelThreads(), want);
  }
#endif
}

TEST(ParallelForTest, UsesNoMoreThanDefaultThreads) {
  const int limit = DefaultParallelThreads();
  std::mutex mu;
  std::set<std::thread::id> seen;
  ParallelFor(limit * 8, [&](int) {
    std::lock_guard<std::mutex> lock(mu);
    seen.insert(std::this_thread::get_id());
  });
  EXPECT_LE(static_cast<int>(seen.size()), limit);
}

}  // namespace
}  // namespace ms
