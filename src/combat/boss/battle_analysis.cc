#include "src/combat/boss/battle_analysis.h"

#include <cmath>
#include <cstdint>

#include "src/protos/reload_note.pb.h"

namespace ms {
namespace {

constexpr double kSecondsPerHour = 3600.0;

}  // namespace

void BattleAnalysis::Reset() {
  resuming_ = false;
  totals_ = Totals();
  at_respawn_ = Totals();
}

void BattleAnalysis::Start() {
  if (state_ == AnalysisState::kWaitingToStop) {
    state_ = AnalysisState::kRunning;  // cancel the pending stop
    return;
  }
  if (state_ == AnalysisState::kRunning) {
    return;
  }
  state_ = AnalysisState::kWaitingToStart;
  Reset();
}

void BattleAnalysis::Stop() {
  if (state_ == AnalysisState::kWaitingToStart) {
    state_ = AnalysisState::kStopped;
    return;
  }
  if (state_ == AnalysisState::kRunning) {
    state_ = AnalysisState::kWaitingToStop;
  }
}

void BattleAnalysis::Advance(const AnalysisSample& sample) {
  switch (state_) {
    case AnalysisState::kStopped:
      return;
    case AnalysisState::kWaitingToStart:
      if (!sample.respawned) {
        return;
      }
      // The starting respawn is a boundary, not a cycle.
      state_ = AnalysisState::kRunning;
      break;
    case AnalysisState::kRunning:
    case AnalysisState::kWaitingToStop:
      if (resuming_) {
        if (!sample.respawned) {
          return;
        }
        // A boundary, like the starting respawn. The last cycle was already
        // complete, so a pending stop has nothing to wait for.
        resuming_ = false;
        if (state_ == AnalysisState::kWaitingToStop) {
          state_ = AnalysisState::kStopped;
          return;
        }
      } else if (sample.respawned) {
        ++totals_.cycles;
        at_respawn_ = totals_;
      }
      break;
  }
  totals_.seconds += sample.seconds;
  totals_.damage += sample.damage;
  totals_.kills += sample.kills;
  totals_.meso += sample.meso;
  totals_.exp += sample.exp;
  // The tick that ends measuring still counts: the respawn happens at the start
  // of the tick, and the rest of it was earned inside the measurement.
  if (state_ == AnalysisState::kWaitingToStop && sample.respawned) {
    state_ = AnalysisState::kStopped;
  }
}

AnalysisProgress BattleAnalysis::Progress() const {
  AnalysisProgress progress;
  progress.set_waiting(state_ == AnalysisState::kWaitingToStart);
  progress.set_running(state_ == AnalysisState::kRunning);
  // A stopped measurement's totals are its result. A pending stop becomes one
  // here, at the last whole cycle.
  const Totals& totals =
      state_ == AnalysisState::kStopped ? totals_ : at_respawn_;
  progress.set_seconds(totals.seconds);
  progress.set_cycles(totals.cycles);
  progress.set_damage(totals.damage);
  progress.set_kills(totals.kills);
  progress.set_meso(totals.meso);
  progress.set_exp(totals.exp);
  return progress;
}

void BattleAnalysis::Resume(const AnalysisProgress& progress) {
  Reset();
  state_ = progress.waiting()   ? AnalysisState::kWaitingToStart
           : progress.running() ? AnalysisState::kRunning
                                : AnalysisState::kStopped;
  resuming_ = progress.running();
  totals_.seconds = progress.seconds();
  totals_.cycles = progress.cycles();
  totals_.damage = progress.damage();
  totals_.kills = progress.kills();
  totals_.meso = progress.meso();
  totals_.exp = progress.exp();
  at_respawn_ = totals_;
}

int64_t BattleAnalysis::damage() const {
  return static_cast<int64_t>(std::llround(totals_.damage));
}

int64_t BattleAnalysis::PerHour(double total) const {
  if (totals_.seconds <= 0.0) {
    return 0;
  }
  return static_cast<int64_t>(
      std::llround(total * kSecondsPerHour / totals_.seconds));
}

int64_t BattleAnalysis::damage_per_second() const {
  if (totals_.seconds <= 0.0) {
    return 0;
  }
  return static_cast<int64_t>(std::llround(totals_.damage / totals_.seconds));
}

int64_t BattleAnalysis::kills_per_hour() const {
  return PerHour(static_cast<double>(totals_.kills));
}

int64_t BattleAnalysis::meso_per_hour() const {
  return PerHour(static_cast<double>(totals_.meso));
}

int64_t BattleAnalysis::exp_per_hour() const {
  return PerHour(static_cast<double>(totals_.exp));
}

}  // namespace ms
