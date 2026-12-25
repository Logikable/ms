#include "analysis/progression/climb_checkpoint.h"

#include <algorithm>
#include <random>
#include <sstream>
#include <string>
#include <utility>

#include "analysis/checkpoint.h"
#include "analysis/plan/ability_plan.h"
#include "analysis/plan/hyper_plan.h"
#include "analysis/plan/skill_plan.h"
#include "analysis/progression/alts.h"
#include "analysis/progression/climb_record.h"
#include "analysis/progression/session.h"
#include "analysis/sim_checkpoint.pb.h"
#include "src/character/account/noblesse_plan.h"
#include "src/game_state.h"
#include "src/protos/character.pb.h"
#include "src/protos/equip.pb.h"
#include "src/protos/legion.pb.h"

namespace ms {
namespace {

// Saving and loading a climb. Each of these copies a struct field by field, so
// a field added above without a line here is lost on resume.
template <typename Field, typename T>
void SaveArray(const T* from, int count, Field* to) {
  for (int i = 0; i < count; ++i) {
    to->Add(from[i]);
  }
}

template <typename Field, typename T>
void LoadArray(const Field& from, int count, T* to) {
  for (int i = 0; i < count && i < from.size(); ++i) {
    to[i] = from.Get(i);
  }
}

void SaveWorth(const AbilityWorth& worth, CheckpointWorth* to) {
  for (int type = 0; type < AbilityLineType_ARRAYSIZE; ++type) {
    for (int rank = 0; rank < AbilityRank_ARRAYSIZE; ++rank) {
      to->add_rate(worth.rate[type][rank]);
    }
  }
}

void LoadWorth(const CheckpointWorth& from, AbilityWorth* worth) {
  int i = 0;
  for (int type = 0; type < AbilityLineType_ARRAYSIZE; ++type) {
    for (int rank = 0; rank < AbilityRank_ARRAYSIZE; ++rank, ++i) {
      if (i < from.rate_size()) {
        worth->rate[type][rank] = from.rate(i);
      }
    }
  }
}

void SaveHyperWorth(const HyperWorth& worth, CheckpointWorth* to) {
  for (const auto& field : worth.rate) {
    for (double rate : field) {
      to->add_rate(rate);
    }
  }
}

void LoadHyperWorth(const CheckpointWorth& from, HyperWorth* worth) {
  int i = 0;
  for (auto& field : worth->rate) {
    for (double& rate : field) {
      if (i < from.rate_size()) {
        rate = from.rate(i);
      }
      ++i;
    }
  }
}

void SaveAim(const std::pair<std::string, int>& aim, CheckpointAim* to) {
  to->set_boss(aim.first);
  to->set_difficulty(aim.second);
}

std::pair<std::string, int> LoadAim(const CheckpointAim& from) {
  return {from.boss(), from.difficulty()};
}

void SaveBossLogs(const Climb& climb, CheckpointClimb* to) {
  for (const std::pair<const std::string, BossLog>& entry : climb.bosses) {
    CheckpointBossLog* log = to->add_bosses();
    log->set_fight(entry.first);
    log->set_label(entry.second.label);
    log->set_boss(entry.second.boss);
    log->set_difficulty(entry.second.difficulty);
    log->set_unlock_level(entry.second.unlock_level);
    log->set_attempts(entry.second.attempts);
    log->set_clears(entry.second.clears);
    log->set_first_attempt_level(entry.second.first_attempt_level);
    log->set_first_clear_level(entry.second.first_clear_level);
    log->set_first_clear_seconds(entry.second.first_clear_seconds);
    log->set_best_done(entry.second.best_done);
    log->set_best_seconds(entry.second.best_seconds);
    log->set_best_power(entry.second.best_power);
  }
}

void LoadBossLogs(const CheckpointClimb& from, Climb* climb) {
  for (const CheckpointBossLog& saved : from.bosses()) {
    BossLog& log = climb->bosses[saved.fight()];
    log.label = saved.label();
    log.boss = saved.boss();
    log.difficulty = saved.difficulty();
    log.unlock_level = saved.unlock_level();
    log.attempts = saved.attempts();
    log.clears = saved.clears();
    log.first_attempt_level = saved.first_attempt_level();
    log.first_clear_level = saved.first_clear_level();
    log.first_clear_seconds = saved.first_clear_seconds();
    log.best_done = saved.best_done();
    log.best_seconds = saved.best_seconds();
    log.best_power = saved.best_power();
  }
}

void SaveStint(const Stint& stint, CheckpointStint* to) {
  to->set_level(stint.level);
  to->set_seconds(stint.seconds);
  to->set_map(stint.map);
  to->set_weapon(stint.weapon);
}

Stint LoadStint(const CheckpointStint& from) {
  return {from.level(), from.seconds(), from.map(), from.weapon()};
}

void SaveMilestone(const Milestone& milestone, CheckpointMilestone* to) {
  to->set_seconds(milestone.seconds);
  to->set_meso(milestone.meso);
  to->set_spent(milestone.spent);
  to->set_stars(milestone.stars);
  to->set_slots(milestone.slots);
  to->set_frozen(milestone.frozen);
  to->set_boss_set(milestone.boss_set);
  to->set_honor(milestone.honor);
  to->set_level_honor(milestone.level_honor);
  to->set_boss_honor(milestone.boss_honor);
}

Milestone LoadMilestone(const CheckpointMilestone& from) {
  return {from.seconds(),     from.meso(),      from.spent(),    from.stars(),
          from.slots(),       from.frozen(),    from.boss_set(), from.honor(),
          from.level_honor(), from.boss_honor()};
}

void SaveToken(const TokenProgress& token, CheckpointToken* to) {
  to->set_level(token.level);
  to->set_kills(token.kills);
  to->set_log_miss(token.log_miss);
}

TokenProgress LoadToken(const CheckpointToken& from) {
  return {from.level(), from.kills(), from.log_miss()};
}

void SaveClimb(const Climb& climb, CheckpointClimb* to) {
  for (const Milestone& milestone : climb.milestones) {
    SaveMilestone(milestone, to->add_milestones());
  }
  to->set_ability_honor_spent(climb.ability_honor_spent);
  *to->mutable_ability_farming() = climb.ability_farming;
  *to->mutable_ability_bossing() = climb.ability_bossing;
  SaveWorth(climb.farming_worth, to->mutable_farming_worth());
  SaveWorth(climb.bossing_worth, to->mutable_bossing_worth());
  to->set_ten_star_level(climb.ten_star_level);
  to->set_frozen_set_level(climb.frozen_set_level);
  SaveBossLogs(climb, to);
  SaveArray(climb.frozen_level, kNumFrozenPieces, to->mutable_frozen_level());
  for (const TokenProgress& token : climb.tokens) {
    SaveToken(token, to->add_tokens());
  }
  for (const Stint& stint : climb.stints) {
    SaveStint(stint, to->add_stints());
  }
  for (const CheckpointPotentials& potentials : climb.potentials_at) {
    *to->add_potentials() = potentials;
  }
}

void LoadClimb(const CheckpointClimb& from, Climb* climb) {
  for (int i = 0; i < kNumMilestones && i < from.milestones_size(); ++i) {
    climb->milestones[i] = LoadMilestone(from.milestones(i));
  }
  climb->ability_honor_spent = from.ability_honor_spent();
  climb->ability_farming = from.ability_farming();
  climb->ability_bossing = from.ability_bossing();
  LoadWorth(from.farming_worth(), &climb->farming_worth);
  LoadWorth(from.bossing_worth(), &climb->bossing_worth);
  climb->ten_star_level = from.ten_star_level();
  climb->frozen_set_level = from.frozen_set_level();
  LoadBossLogs(from, climb);
  LoadArray(from.frozen_level(), kNumFrozenPieces, climb->frozen_level);
  for (int i = 0; i < kNumFrozenTokens && i < from.tokens_size(); ++i) {
    climb->tokens[i] = LoadToken(from.tokens(i));
  }
  for (const CheckpointStint& stint : from.stints()) {
    climb->stints.push_back(LoadStint(stint));
  }
  climb->potentials_at.assign(from.potentials().begin(),
                              from.potentials().end());
}

// The two random streams, serialized the way their own library does it.
std::string SaveRng(const std::mt19937& rng) {
  std::ostringstream text;
  text << rng;
  return text.str();
}

void LoadRng(const std::string& saved, std::mt19937* rng) {
  std::istringstream text(saved);
  text >> *rng;
}

SimCheckpoint SaveRun(const Session& run, const ClimbCursor& cursor) {
  SimCheckpoint saved;
  saved.set_stamp(run.saves->stamp);
  saved.set_branch(run.key);
  saved.set_seed(run.seed);
  saved.set_level(cursor.level);
  *saved.mutable_character() = run.state.character.ToProto();
  saved.set_current_map(run.state.current_map);
  saved.set_taken(run.taken);
  saved.set_earned(run.purse.earned);
  saved.set_spent(run.purse.spent);
  saved.set_held(run.purse.held);
  saved.set_scout_weapon(run.scout.settled);
  saved.set_scout_level(run.scout.settled_at);
  saved.set_seconds(run.seconds);
  saved.set_next_daily(run.next_daily);
  saved.set_next_look(run.next_look);
  saved.set_looks_left(run.looks_left);
  for (const std::pair<const std::string, BossRetry>& entry : run.fights) {
    CheckpointFight* fight = saved.add_fights();
    fight->set_fight(entry.first);
    fight->set_lost(entry.second.lost);
    fight->set_cleared_today(entry.second.cleared_today);
    fight->set_near_miss(entry.second.near_miss);
    fight->set_recalled_today(entry.second.recalled_today);
    fight->set_retry_at(entry.second.retry_at);
    fight->set_power_at_last_try(entry.second.power_at_last_try);
  }
  saved.set_ability_measured(run.ability.measured);
  saved.set_ability_power(run.ability.power);
  SaveAim(run.ability.aim, saved.mutable_ability_aim());
  saved.set_hyper_measured(run.hyper.measured);
  saved.set_hyper_power(run.hyper.power);
  SaveAim(run.hyper.aim, saved.mutable_hyper_aim());
  SaveHyperWorth(run.hyper.farming, saved.mutable_hyper_farming());
  SaveHyperWorth(run.hyper.bossing, saved.mutable_hyper_bossing());
  CheckpointLegion& legion = *saved.mutable_legion();
  legion.set_measured(run.legion.measured);
  legion.set_power(run.legion.power);
  SaveAim(run.legion.aim, legion.mutable_aim());
  legion.set_points(run.legion_points);
  legion.set_rank(run.legion_rank);
  for (double rate : run.legion.farming.per_point) {
    legion.add_farming(rate);
  }
  for (double rate : run.legion.bossing.per_point) {
    legion.add_bossing(rate);
  }
  *legion.mutable_allocation() = run.state.character.legion();
  saved.set_matrix_planned(run.matrix.planned);
  saved.set_matrix_power(run.matrix.power);
  saved.set_matrix_defence(run.matrix.defence);
  saved.mutable_matrix_relative()->insert(run.matrix.memo.relative.begin(),
                                          run.matrix.memo.relative.end());
  saved.set_world_rng(SaveRng(run.state.rng));
  saved.set_run_rng(SaveRng(run.rng));
  SaveClimb(run.climb, saved.mutable_climb());
  for (const AltBought& alt : run.climb.alts) {
    CheckpointAlt* to = saved.add_alts();
    to->set_line(alt.line);
    to->set_level(alt.level);
    to->set_at(alt.at);
    to->set_seconds(alt.seconds);
  }
  saved.set_alt_debt(run.alt_debt);
  saved.set_next_alt_look(run.next_alt_look);
  saved.set_level_began(cursor.level_began);
  SaveStint(cursor.stint, saved.mutable_stint());
  for (double carried : cursor.carry) {
    saved.add_carry(carried);
  }
  return saved;
}

void LoadRun(const SimCheckpoint& saved, Session& run, ClimbCursor* cursor) {
  run.state.character.RestoreFrom(saved.character(), run.state.equips,
                                  run.state.items);
  run.state.current_map = saved.current_map();
  run.taken = saved.taken();
  run.purse.earned = saved.earned();
  run.purse.spent = saved.spent();
  run.purse.held = saved.held();
  run.scout.settled = static_cast<EquipType>(saved.scout_weapon());
  run.scout.settled_at = saved.scout_level();
  run.seconds = saved.seconds();
  run.next_daily = saved.next_daily();
  run.next_look = saved.next_look();
  run.looks_left = saved.looks_left();
  for (const CheckpointFight& saved_fight : saved.fights()) {
    BossRetry& fight = run.fights[saved_fight.fight()];
    fight.lost = saved_fight.lost();
    fight.cleared_today = saved_fight.cleared_today();
    fight.near_miss = saved_fight.near_miss();
    fight.recalled_today = saved_fight.recalled_today();
    fight.retry_at = saved_fight.retry_at();
    fight.power_at_last_try = saved_fight.power_at_last_try();
  }
  run.ability.measured = saved.ability_measured();
  run.ability.power = saved.ability_power();
  run.ability.aim = LoadAim(saved.ability_aim());
  run.hyper.measured = saved.hyper_measured();
  run.hyper.power = saved.hyper_power();
  run.hyper.aim = LoadAim(saved.hyper_aim());
  LoadHyperWorth(saved.hyper_farming(), &run.hyper.farming);
  LoadHyperWorth(saved.hyper_bossing(), &run.hyper.bossing);
  const CheckpointLegion& legion = saved.legion();
  run.legion.measured = legion.measured();
  run.legion.power = legion.power();
  run.legion.aim = LoadAim(legion.aim());
  run.legion_points = legion.points();
  run.legion_rank = legion.rank();
  for (int i = 0; i < LegionStat_ARRAYSIZE; ++i) {
    run.legion.farming.per_point[i] =
        i < legion.farming_size() ? legion.farming(i) : 0.0;
    run.legion.bossing.per_point[i] =
        i < legion.bossing_size() ? legion.bossing(i) : 0.0;
  }
  run.state.character.set_legion(legion.allocation());
  run.matrix = {saved.matrix_planned(), saved.matrix_defence(),
                saved.matrix_power()};
  run.matrix.memo.relative.insert(saved.matrix_relative().begin(),
                                  saved.matrix_relative().end());
  LoadRng(saved.world_rng(), &run.state.rng);
  LoadRng(saved.run_rng(), &run.rng);
  LoadClimb(saved.climb(), &run.climb);
  run.ability.farming = run.climb.farming_worth;
  run.ability.bossing = run.climb.bossing_worth;
  for (const CheckpointAlt& alt : saved.alts()) {
    const Job line = static_cast<Job>(alt.line());
    run.climb.alts.push_back({line, alt.level(), alt.at(), alt.seconds()});
    run.alts[line] = std::max(run.alts[line], alt.level());
  }
  run.alt_debt = saved.alt_debt();
  run.next_alt_look = saved.next_alt_look();
  // The tally lives on the account, not the character the checkpoint holds.
  WearAlts(run.state, run.alts);
  cursor->level = saved.level();
  cursor->level_began = saved.level_began();
  cursor->stint = LoadStint(saved.stint());
  cursor->carry.assign(saved.carry().begin(), saved.carry().end());
}

}  // namespace

void NoteCheckpoint(Session& run, const ClimbCursor& cursor) {
  if (run.saved || run.saves == nullptr || run.saves->level <= 0 ||
      cursor.level < run.saves->level) {
    return;
  }
  run.saved = true;
  WriteCheckpoint(run.saves->dir, run.key, SaveRun(run, cursor));
}

bool ResumeClimb(Session& run, ClimbCursor* cursor) {
  SimCheckpoint saved;
  if (run.saves == nullptr || run.saves->level <= 0 ||
      !ReadCheckpoint(run.saves->dir, run.key, run.saves->stamp, &saved)) {
    return false;
  }
  LoadRun(saved, run, cursor);
  run.saved = true;
  return true;
}

}  // namespace ms
