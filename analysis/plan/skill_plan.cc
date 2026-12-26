#include "analysis/plan/skill_plan.h"

#include <algorithm>
#include <cstddef>
#include <functional>
#include <limits>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "analysis/exact.h"
#include "analysis/parallel.h"
#include "src/character/character.h"
#include "src/character/matrix/hexa_matrix.h"
#include "src/character/matrix/hexa_stat.h"
#include "src/character/matrix/sol_erda.h"
#include "src/character/matrix/v_matrix.h"
#include "src/protos/character.pb.h"
#include "src/protos/skill.pb.h"

namespace ms {
namespace {

// How deep a requirement chain is followed before the plan gives up. No book
// goes four deep; the limit only stops a cycle in the data from hanging a sim.
constexpr int kMaxRequirementDepth = 4;

// Whether `skill` is bought with V Points rather than SP.
bool IsNode(const Skill& skill) {
  return skill.v_node() != V_NODE_KIND_UNSPECIFIED;
}

// Level increases worth pricing a node at: the ladder's own band edges, read
// from the step costs, plus the most the pool could pay for.
std::vector<int> NodeRungs(const CharacterInstance& character,
                           const Skill& skill) {
  std::vector<int> rungs;
  int level = character.skill_level(skill);
  for (int next = level + 1; next <= SkillMaxLevel(skill); ++next) {
    if (next == level + 1 || next == SkillMaxLevel(skill) ||
        VNodeStepCost(skill.v_node(), next) !=
            VNodeStepCost(skill.v_node(), next + 1)) {
      rungs.push_back(next - level);
    }
  }
  // Each rung plays a fight, so one already listed isn't priced twice.
  int affordable = character.LevelsAffordable(skill);
  if (affordable > 0 &&
      std::find(rungs.begin(), rungs.end(), affordable) == rungs.end()) {
    rungs.push_back(affordable);
  }
  return rungs;
}

// One skill's best purchase, as last priced. For an unpriced offer, `score` is
// its value before the last purchase: an upper bound now, since a further level
// never pays more than the previous one did.
struct Offer {
  const Skill* skill = nullptr;
  int levels = 0;
  double score = std::numeric_limits<double>::max();
  double rate = 0.0;  // the character's damage rate after the purchase
  bool measured = false;
  // The rate the character had when `score` was priced, which makes the score
  // a share a later call can rescale; see MatrixMemo. Zero when no rung was
  // affordable, since a score of nothing then says nothing about next time.
  double held = 0.0;
  bool afforded = false;  // whether any purchase priced was affordable
  bool save_for = false;  // best score came from an unaffordable near rung
};

// Unified evaluator bridging serial GameState callbacks and parallel
// snapshot-based callbacks with identical reduction order.
struct RateEval {
  GameState* state = nullptr;
  const SkillRate* serial = nullptr;
  const CharacterSkillRate* parallel = nullptr;

  double Eval(const CharacterInstance& trial) const {
    if (parallel != nullptr) {
      return (*parallel)(trial);
    }
    const CharacterInstance before = state->character.Snapshot();
    state->character.Restore(trial);
    const double result = (*serial)(*state);
    state->character.Restore(before);
    return result;
  }

  void EvalBatch(const std::vector<CharacterInstance>& trials,
                 std::vector<double>* out) const {
    out->assign(trials.size(), 0.0);
    if (trials.empty()) {
      return;
    }
    if (parallel != nullptr) {
      if (trials.size() == 1) {
        (*out)[0] = (*parallel)(trials[0]);
        return;
      }
      ParallelFor(static_cast<int>(trials.size()),
                  [&](int k) { (*out)[k] = (*parallel)(trials[k]); });
      return;
    }
    const CharacterInstance before = state->character.Snapshot();
    for (std::size_t k = 0; k < trials.size(); ++k) {
      state->character.Restore(trials[k]);
      (*out)[k] = (*serial)(*state);
    }
    state->character.Restore(before);
  }
};

// One candidate purchase rung ready to evaluate on an isolated snapshot.
struct Candidate {
  int offer_idx = 0;
  double cost = 1.0;
  int levels = 0;
  bool marks_afforded = false;
  bool save_for = false;
  bool is_whole = false;
  int whole_part_idx = -1;
};

// Appends every candidate purchase `offer` could make against `base`.
using CollectOffer = std::function<void(
    const CharacterInstance& base, int offer_idx, const Offer& offer,
    std::vector<CharacterInstance>* trials, std::vector<Candidate>* cands)>;

// Makes the purchase an offer describes, once the search has chosen it.
using TakeOffer = std::function<void(CharacterInstance&, const Offer&)>;

void ApplyBatch(const std::vector<int>& offer_indices,
                const std::vector<Candidate>& cands,
                const std::vector<double>& rates, int rate_offset, double held,
                std::vector<Offer>& offers) {
  for (int idx : offer_indices) {
    Offer& offer = offers[idx];
    offer.measured = true;
    offer.score = 0.0;
    offer.levels = 0;
    offer.afforded = false;
    offer.save_for = false;
  }
  for (std::size_t k = 0; k < cands.size(); ++k) {
    const Candidate& c = cands[k];
    Offer& offer = offers[c.offer_idx];
    if (c.marks_afforded) {
      offer.afforded = true;
    }
    const double measured = rates[rate_offset + k];
    const double score = (measured - held) / c.cost;
    if (c.save_for) {
      if (score > offer.score) {
        offer.score = score;
        offer.levels = 0;
        offer.afforded = true;
        offer.save_for = true;
      }
    } else if (c.is_whole) {
      if (score > offer.score) {
        offer.score = score;
        offer.rate = rates[rate_offset + c.whole_part_idx];
        offer.levels = c.levels;
        offer.save_for = false;
      }
    } else if (score > offer.score) {
      offer.score = score;
      offer.rate = measured;
      offer.levels = c.levels;
      offer.save_for = false;
    }
  }
  for (int idx : offer_indices) {
    Offer& offer = offers[idx];
    offer.held = offer.afforded ? held : 0.0;
  }
}

// The greedy loop both pools share: buy the best value per point until nothing
// left pays.
//
// It's lazy, which is the only reason either allocation is affordable: pricing
// an offer plays a fight. A stale score is kept as an upper bound and only the
// leader is re-priced. Unmeasured offers at DBL_MAX are all guaranteed to be
// priced before any purchase, so they are evaluated together in one batch.
bool SpendGreedily(CharacterInstance& character, const RateEval& eval,
                   std::vector<Offer>& offers, const CollectOffer& collect,
                   const TakeOffer& take, MatrixMemo* memo = nullptr,
                   bool reprice_zeros = true, double score_floor = 0.0) {
  std::vector<int> cold;
  if (eval.parallel != nullptr) {
    for (int i = 0; i < static_cast<int>(offers.size()); ++i) {
      if (offers[i].score == std::numeric_limits<double>::max() &&
          (memo == nullptr || memo->relative.find(offers[i].skill->name()) ==
                                  memo->relative.end())) {
        cold.push_back(i);
      }
    }
  }
  double held = 0.0;
  if (!cold.empty()) {
    std::vector<CharacterInstance> trials;
    trials.push_back(character.Snapshot());
    std::vector<Candidate> cands;
    for (int idx : cold) {
      collect(character, idx, offers[idx], &trials, &cands);
    }
    std::vector<double> rates;
    eval.EvalBatch(trials, &rates);
    held = rates[0];
    if (memo != nullptr) {
      for (Offer& offer : offers) {
        std::map<std::string, double>::const_iterator last =
            memo->relative.find(offer.skill->name());
        if (last != memo->relative.end()) {
          offer.score = last->second * held;
        }
      }
    }
    ApplyBatch(cold, cands, rates, /*rate_offset=*/1, held, offers);
  } else {
    held = eval.Eval(character);
    if (memo != nullptr) {
      for (Offer& offer : offers) {
        std::map<std::string, double>::const_iterator last =
            memo->relative.find(offer.skill->name());
        if (last != memo->relative.end()) {
          offer.score = last->second * held;
        }
      }
    }
  }
  bool stopped_to_save = false;
  while (true) {
    std::vector<Offer>::iterator best = std::max_element(
        offers.begin(), offers.end(),
        [](const Offer& a, const Offer& b) { return a.score < b.score; });
    if (best == offers.end() ||
        (best->measured && best->score <= score_floor)) {
      break;
    }
    // The leader hasn't been priced since the last purchase, so its score is
    // only the bound. Price it (or the whole unmeasured DBL_MAX batch) now.
    if (!best->measured) {
      std::vector<int> batch;
      if (eval.parallel != nullptr &&
          best->score == std::numeric_limits<double>::max()) {
        for (int i = 0; i < static_cast<int>(offers.size()); ++i) {
          if (!offers[i].measured &&
              offers[i].score == std::numeric_limits<double>::max()) {
            batch.push_back(i);
          }
        }
      } else {
        batch.push_back(static_cast<int>(best - offers.begin()));
      }
      std::vector<CharacterInstance> trials;
      std::vector<Candidate> cands;
      for (int idx : batch) {
        collect(character, idx, offers[idx], &trials, &cands);
      }
      std::vector<double> rates;
      eval.EvalBatch(trials, &rates);
      ApplyBatch(batch, cands, rates, /*rate_offset=*/0, held, offers);
      continue;
    }
    if (best->save_for) {
      stopped_to_save = true;
      break;
    }
    take(character, *best);
    held = best->rate;
    for (Offer& offer : offers) {
      offer.measured = false;
      offer.save_for = false;
    }
  }
  if (memo == nullptr) {
    return stopped_to_save;
  }
  for (const Offer& offer : offers) {
    // A bound of nothing would keep the node unpriced for good, so a node
    // that measured nothing (an Ascent before any boss to aim at) is priced
    // again next time instead, unless the caller would rather not pay for it.
    if (offer.held > 0.0 && (offer.score > 0.0 || !reprice_zeros)) {
      memo->relative[offer.skill->name()] = offer.score / offer.held;
    } else {
      memo->relative.erase(offer.skill->name());
    }
  }
  return stopped_to_save;
}

// Collects every level increase a node could make, per V Point.
void CollectNode(const CharacterInstance& base, int offer_idx,
                 const Offer& offer, std::vector<CharacterInstance>* trials,
                 std::vector<Candidate>* cands) {
  for (int levels : NodeRungs(base, *offer.skill)) {
    int cost = base.VNodeCostFor(*offer.skill, levels);
    if (cost <= 0) {
      continue;
    }
    CharacterInstance trial = base.Snapshot();
    if (!trial.LearnSkill(*offer.skill, levels)) {
      continue;
    }
    trials->push_back(std::move(trial));
    cands->push_back({offer_idx, static_cast<double>(cost), levels,
                      /*marks_afforded=*/true});
  }
}

int BuyDeep(CharacterInstance& character, const Skill& skill,
            const std::map<std::string, const Skill*>& named, int levels,
            int depth);

int BuySkill(CharacterInstance& character, const Skill& skill,
             const std::map<std::string, const Skill*>& named, int levels) {
  return BuyDeep(character, skill, named, levels, 0);
}

// Collects a book skill's two tries: one level and max level. A skill meant to
// replace the current attack is worth nothing at level 1 and everything at max,
// so a chooser only offered level 1 would never buy it.
void CollectSkill(const CharacterInstance& base,
                  const std::map<std::string, const Skill*>& named,
                  int offer_idx, const Offer& offer,
                  std::vector<CharacterInstance>* trials,
                  std::vector<Candidate>* cands) {
  for (int levels : {1, offer.skill->max_level()}) {
    CharacterInstance trial = base.Snapshot();
    int points = BuySkill(trial, *offer.skill, named, levels);
    if (points > 0) {
      trials->push_back(std::move(trial));
      cands->push_back({offer_idx, static_cast<double>(points), levels});
    }
    if (offer.skill->max_level() <= 1) {
      break;  // both tries would be the same
    }
  }
}

int BuyDeep(CharacterInstance& character, const Skill& skill,
            const std::map<std::string, const Skill*>& named, int levels,
            int depth) {
  int spent = 0;
  if (depth < kMaxRequirementDepth && skill.has_required_skill() &&
      !character.MeetsSkillRequirement(skill)) {
    std::map<std::string, const Skill*>::const_iterator req =
        named.find(skill.required_skill().skill_name());
    // A HEXA node is SpendHexaMatrix's to buy, with Sol Erda, never as a
    // book skill's prerequisite.
    if (req == named.end() ||
        req->second->hexa_node() != HEXA_NODE_KIND_UNSPECIFIED) {
      return 0;
    }
    while (!character.MeetsSkillRequirement(skill)) {
      int step = BuyDeep(character, *req->second, named, 1, depth + 1);
      if (step == 0) {
        return spent;
      }
      spent += step;
    }
  }
  for (int i = 0; i < levels && character.LearnSkill(skill); ++i) {
    ++spent;
  }
  return spent;
}

// The toggle skills this character has, by name. If this roster hasn't changed,
// the last decision still stands.
std::string ToggleRoster(const GameState& state) {
  std::string roster;
  for (const std::pair<const std::string, Skill>& entry : state.catalogs.skills()) {
    if (entry.second.toggle() && state.character.HasBookFor(entry.second)) {
      roster += entry.first;
      roster += '\n';
    }
  }
  return roster;
}

// What a whole matrix costs, which sets how many Fragments a Sol Erda is
// worth to the spender.
constexpr double kMatrixFragments = 48011.0;
constexpr double kMatrixSolErda = 1672.0;

double HexaCost(const HexaPrice& price,
                const CharacterInstance* character = nullptr) {
  if (character != nullptr &&
      character->sol_erda_energy() >= price.energy * 2 &&
      character->sol_erda_energy() >= 3 * kEnergyPerSolErda) {
    return static_cast<double>(price.fragments);
  }
  return static_cast<double>(price.fragments) +
         static_cast<double>(price.energy) / kEnergyPerSolErda *
             (kMatrixFragments / kMatrixSolErda);
}

// One level, the levels up to the next multiple of 10, and the most the purse
// pays for. PriceHexaNode looks to the whole node as well.
std::vector<int> HexaRungs(const CharacterInstance& character,
                           const Skill& skill) {
  const int level = character.skill_level(skill);
  const int room = MaxHexaNodeLevel(skill.hexa_node()) - level;
  std::vector<int> rungs;
  if (room <= 0) {
    return rungs;
  }
  rungs.push_back(1);
  const int to_band = std::min(room, 10 - level % 10);
  if (to_band > 1) {
    rungs.push_back(to_band);
  }
  const int affordable = character.LevelsAffordable(skill);
  if (affordable > 1 &&
      std::find(rungs.begin(), rungs.end(), affordable) == rungs.end()) {
    rungs.push_back(affordable);
  }
  return rungs;
}

void CollectHexaNode(const CharacterInstance& base, int offer_idx,
                     const Offer& offer, std::vector<CharacterInstance>* trials,
                     std::vector<Candidate>* cands) {
  const int affordable = base.LevelsAffordable(*offer.skill);
  int part_idx = -1;
  for (int levels : HexaRungs(base, *offer.skill)) {
    // An Origin's first level is free; a free level still has to pay.
    const HexaPrice price = base.HexaNodePriceFor(*offer.skill, levels);
    const double cost = std::max(1.0, HexaCost(price, &base));
    CharacterInstance trial = base.Snapshot();
    if (!trial.LearnSkill(*offer.skill, levels)) {
      continue;
    }
    if (levels == affordable) {
      part_idx = static_cast<int>(cands->size());
    }
    trials->push_back(std::move(trial));
    cands->push_back({offer_idx, cost, levels, /*marks_afforded=*/true});
  }
  // Check whether saving <=600 fragments for the next single level of this node
  // beats every affordable node.
  const int room = MaxHexaNodeLevel(offer.skill->hexa_node()) -
                   base.skill_level(*offer.skill);
  if (room > 0 && affordable == 0 && base.MeetsSkillRequirement(*offer.skill)) {
    const HexaPrice next_price = base.HexaNodePriceFor(*offer.skill, 1);
    if (next_price.fragments <= base.sol_erda_fragments() + 600 &&
        next_price.energy <= base.sol_erda_energy() + 10 * kEnergyPerSolErda) {
      const double cost = std::max(1.0, HexaCost(next_price, &base));
      CharacterInstance trial = base.Snapshot();
      trial.AddSolErdaEnergy(next_price.energy);
      trial.AddSolErdaFragments(next_price.fragments);
      if (trial.LearnSkill(*offer.skill, 1)) {
        trials->push_back(std::move(trial));
        cands->push_back({offer_idx, cost, /*levels=*/0,
                          /*marks_afforded=*/false, /*save_for=*/true});
      }
    }
  }
  // The whole node too, paid for or not: an Ascent loses its cast's swings
  // until its upper levels, so no near rung ever starts it. If the whole node
  // pays best, the purse buys what it can toward it.
  if (room <= affordable || part_idx < 0) {
    return;
  }
  const HexaPrice whole = base.HexaNodePriceFor(*offer.skill, room);
  CharacterInstance trial = base.Snapshot();
  trial.AddSolErdaEnergy(whole.energy);
  trial.AddSolErdaFragments(whole.fragments);
  if (trial.LearnSkill(*offer.skill, room)) {
    trials->push_back(std::move(trial));
    cands->push_back({offer_idx, std::max(1.0, HexaCost(whole, &base)),
                      affordable, /*marks_afforded=*/false, /*save_for=*/false,
                      /*is_whole=*/true, part_idx});
  }
}

constexpr HexaStat kHexaStatChoices[] = {
    HEXA_STAT_CRIT_DAMAGE, HEXA_STAT_BOSS_DAMAGE, HEXA_STAT_IGNORE_DEFENSE,
    HEXA_STAT_DAMAGE,      HEXA_STAT_ATTACK,      HEXA_STAT_MAIN_STAT};

// `held` plus a node of `primary`, `first` and `second` at `primary_level`,
// if the rules allow one: no primary twice, no additional stat thrice.
bool WithHexaStatNode(const HexaStats& held, HexaStat primary, HexaStat first,
                      HexaStat second, int primary_level, HexaStats* out) {
  *out = held;
  HexaStatNode& node = *out->add_nodes();
  node.set_primary(primary);
  node.set_first(first);
  node.set_second(second);
  node.set_primary_level(primary_level);
  return HexaStatsAllowed(*out);
}

// Opens the next HEXA Stat node: the primary that measures best at level 10
// among those still allowed, then the two best additional stats the rules
// allow, in that order.
bool OpenBestHexaStatNode(CharacterInstance& character, const RateEval& eval) {
  const HexaStats held = character.hexa_stats();
  std::vector<CharacterInstance> trials;
  std::vector<HexaStat> stats;
  for (HexaStat stat : kHexaStatChoices) {
    // Any two others that make the node whole; at no level they add nothing.
    bool measured = false;
    for (HexaStat first : kHexaStatChoices) {
      for (HexaStat second : kHexaStatChoices) {
        HexaStats trial_stats;
        if (measured || first >= second ||
            !WithHexaStatNode(held, stat, first, second, kHexaStatMaxLevel,
                              &trial_stats)) {
          continue;
        }
        CharacterInstance trial = character.Snapshot();
        if (!trial.SetHexaStats(trial_stats)) {
          continue;
        }
        trials.push_back(std::move(trial));
        stats.push_back(stat);
        measured = true;
      }
    }
  }
  std::vector<double> rates;
  eval.EvalBatch(trials, &rates);
  std::vector<std::pair<double, HexaStat>> ranked;
  ranked.reserve(stats.size());
  for (std::size_t i = 0; i < stats.size(); ++i) {
    ranked.push_back({rates[i], stats[i]});
  }
  std::sort(ranked.rbegin(), ranked.rend());
  // The primary is the best measured; the additional stats the best of the
  // rest by the same measure, a stat used as a primary before included.
  std::vector<HexaStat> order;
  for (const std::pair<double, HexaStat>& entry : ranked) {
    order.push_back(entry.second);
  }
  for (HexaStat stat : kHexaStatChoices) {
    if (std::find(order.begin(), order.end(), stat) == order.end()) {
      order.push_back(stat);
    }
  }
  for (const std::pair<double, HexaStat>& primary : ranked) {
    for (std::size_t a = 0; a < order.size(); ++a) {
      for (std::size_t b = a + 1; b < order.size(); ++b) {
        HexaStats trial;
        if (WithHexaStatNode(held, primary.second, order[a], order[b], 0,
                             &trial)) {
          return character.OpenHexaStatNode(primary.second, order[a], order[b]);
        }
      }
    }
  }
  return false;
}

// `node` of `held` set to `primary`, `first` and `second`, keeping its slot
// levels, if the rules allow it.
bool WithHexaStatArrangement(const HexaStats& held, int node, HexaStat primary,
                             HexaStat first, HexaStat second, HexaStats* out) {
  *out = held;
  HexaStatNode& slots = *out->mutable_nodes(node);
  slots.set_primary(primary);
  slots.set_first(first);
  slots.set_second(second);
  return HexaStatsAllowed(*out);
}

bool MakeHexaStatSlotTrial(const HexaStats& held, int node, HexaStatSlot slot,
                           HexaStat stat, HexaStats* out) {
  const HexaStatNode& levels = held.nodes(node);
  for (HexaStat a : kHexaStatChoices) {
    for (HexaStat b : kHexaStatChoices) {
      HexaStat primary = slot == HexaStatSlot::kPrimary ? stat : a;
      HexaStat first = slot == HexaStatSlot::kFirst
                           ? stat
                           : (slot == HexaStatSlot::kPrimary ? a : b);
      HexaStat second = slot == HexaStatSlot::kSecond ? stat : b;
      if (!WithHexaStatArrangement(held, node, primary, first, second, out)) {
        continue;
      }
      HexaStatNode& bared = *out->mutable_nodes(node);
      bared.set_primary_level(
          slot == HexaStatSlot::kPrimary ? levels.primary_level() : 0);
      bared.set_first_level(slot == HexaStatSlot::kFirst ? levels.first_level()
                                                         : 0);
      bared.set_second_level(
          slot == HexaStatSlot::kSecond ? levels.second_level() : 0);
      return true;
    }
  }
  return false;
}

// Reselects `node` onto the arrangement that measures best, its slot levels
// kept: each stat priced alone in each slot, the best sum the rules allow
// measured whole, and taken only if it beats what the node holds. Free here,
// so worth it whenever the rolls landed levels on a weak stat.
void ReselectBestHexaStatNode(CharacterInstance& character,
                              const RateEval& eval, int node) {
  const HexaStats held = character.hexa_stats();
  const HexaStatNode& current = held.nodes(node);
  HexaStats bare = held;
  bare.mutable_nodes(node)->set_primary_level(0);
  bare.mutable_nodes(node)->set_first_level(0);
  bare.mutable_nodes(node)->set_second_level(0);
  std::vector<CharacterInstance> trials;
  {
    CharacterInstance bare_char = character.Snapshot();
    bare_char.SetHexaStats(bare);
    trials.push_back(std::move(bare_char));
  }
  std::vector<std::pair<HexaStatSlot, HexaStat>> keys;
  std::map<std::pair<HexaStatSlot, HexaStat>, double> gain;
  for (HexaStatSlot slot :
       {HexaStatSlot::kPrimary, HexaStatSlot::kFirst, HexaStatSlot::kSecond}) {
    for (HexaStat stat : kHexaStatChoices) {
      HexaStats trial_stats;
      if (!MakeHexaStatSlotTrial(held, node, slot, stat, &trial_stats)) {
        gain[{slot, stat}] = -1.0;
        continue;
      }
      CharacterInstance trial = character.Snapshot();
      trial.SetHexaStats(trial_stats);
      trials.push_back(std::move(trial));
      keys.push_back({slot, stat});
    }
  }
  std::vector<double> rates;
  eval.EvalBatch(trials, &rates);
  const double bare_rate = rates[0];
  for (std::size_t i = 0; i < keys.size(); ++i) {
    gain[keys[i]] = rates[i + 1] - bare_rate;
  }
  double best = -1.0;
  HexaStat pick[3] = {current.primary(), current.first(), current.second()};
  for (HexaStat primary : kHexaStatChoices) {
    for (HexaStat first : kHexaStatChoices) {
      for (HexaStat second : kHexaStatChoices) {
        HexaStats trial;
        if (!WithHexaStatArrangement(held, node, primary, first, second,
                                     &trial)) {
          continue;
        }
        const double sum = gain[{HexaStatSlot::kPrimary, primary}] +
                           gain[{HexaStatSlot::kFirst, first}] +
                           gain[{HexaStatSlot::kSecond, second}];
        if (sum > best) {
          best = sum;
          pick[0] = primary;
          pick[1] = first;
          pick[2] = second;
        }
      }
    }
  }
  if (pick[0] == current.primary() && pick[1] == current.first() &&
      pick[2] == current.second()) {
    return;
  }
  CharacterInstance chosen = character.Snapshot();
  chosen.ReselectHexaStatNode(node, pick[0], pick[1], pick[2]);
  std::vector<CharacterInstance> check;
  check.push_back(character.Snapshot());
  check.push_back(std::move(chosen));
  std::vector<double> check_rates;
  eval.EvalBatch(check, &check_rates);
  if (check_rates[1] > check_rates[0]) {
    character.ReselectHexaStatNode(node, pick[0], pick[1], pick[2]);
  }
}

void SpendHexaStats(CharacterInstance& character, const RateEval& eval) {
  bool rolled = false;
  while (true) {
    const HexaStats& stats = character.hexa_stats();
    const int last = stats.nodes_size() - 1;
    if (last >= 0 &&
        HexaStatNodeLevels(stats.nodes(last)) < kHexaStatNodeLevels) {
      const int64_t price = HexaStatEnhancePrice(stats.nodes(last));
      if (price <= character.sol_erda_fragments() &&
          character.EnhanceHexaStatNode(last)) {
        rolled = true;
        continue;
      }
    }
    // Only the node being rolled is rearranged: a full one was rearranged
    // when its last level landed.
    if (rolled) {
      ReselectBestHexaStatNode(character, eval, last);
      rolled = false;
    }
    if (last >= 0 &&
        HexaStatNodeLevels(stats.nodes(last)) < kHexaStatNodeLevels) {
      return;
    }
    if (!HexaStatNextNodeOpens(stats, character.proto().level(),
                               character.proto().job_stage())) {
      return;
    }
    const HexaStatPrice open = HexaStatOpenPrice(stats.nodes_size());
    if (open.energy > character.sol_erda_energy() ||
        open.fragments > character.sol_erda_fragments() ||
        !OpenBestHexaStatNode(character, eval)) {
      return;
    }
  }
}

std::map<std::string, const Skill*> SkillsByName(const GameState& state) {
  std::map<std::string, const Skill*> named;
  for (const std::pair<const std::string, Skill>& entry : state.catalogs.skills()) {
    named[entry.second.name()] = &entry.second;
  }
  return named;
}

bool HasSpentVPoints(const GameState& state) {
  for (const std::pair<const std::string, Skill>& entry :
       state.catalogs.skills()) {
    const int level = state.character.skill_level(entry.second);
    if (IsNode(entry.second) && level > 0 &&
        VNodeCost(entry.second.v_node(), 0, level) > 0) {
      return true;
    }
  }
  return false;
}

void SpendBookImpl(const std::map<std::string, Skill>& skills,
                   CharacterInstance& character, const RateEval& eval) {
  std::map<std::string, const Skill*> named;
  for (const std::pair<const std::string, Skill>& entry : skills) {
    named[entry.second.name()] = &entry.second;
  }
  std::vector<Offer> offers;
  for (const std::pair<const std::string, Skill>& entry : skills) {
    // The V and HEXA Matrices and Noblesse have their own pools and their
    // own allocators.
    if (!IsNode(entry.second) && entry.second.guild() != GUILD_SKILL_NOBLESSE &&
        entry.second.hexa_node() == HEXA_NODE_KIND_UNSPECIFIED) {
      offers.push_back({&entry.second});
    }
  }
  SpendGreedily(
      character, eval, offers,
      [&named](const CharacterInstance& base, int idx, const Offer& offer,
               std::vector<CharacterInstance>* trials,
               std::vector<Candidate>* cands) {
        CollectSkill(base, named, idx, offer, trials, cands);
      },
      [&named](CharacterInstance& inner, const Offer& offer) {
        BuySkill(inner, *offer.skill, named, offer.levels);
      });
}

void SpendBookWithTogglesImpl(GameState& state, const RateEval& eval,
                              ToggleChoice* choice) {
  std::string roster = ToggleRoster(state);
  if (choice != nullptr && choice->roster == roster) {
    // The toggles settled on last time are still on, so this is the same
    // allocation, run once instead of twice.
    SpendBookImpl(state.catalogs.skills(), state.character, eval);
    return;
  }
  if (choice != nullptr) {
    choice->roster = roster;
  }
  std::map<std::string, const Skill*> named = SkillsByName(state);
  CharacterInstance on_char = state.character.Snapshot();
  bool thrown = false;
  for (const std::pair<const std::string, Skill>& entry : state.catalogs.skills()) {
    if (!entry.second.toggle() ||
        BuySkill(on_char, entry.second, named, 1) <= 0) {
      continue;
    }
    thrown = on_char.ToggleSkill(entry.second) || thrown;
  }
  if (!thrown) {
    SpendBookImpl(state.catalogs.skills(), state.character, eval);
    return;
  }
  if (eval.parallel != nullptr) {
    CharacterInstance off_char = state.character.Snapshot();
    double rates[2] = {0.0, 0.0};
    ParallelFor(2, [&](int side) {
      CharacterInstance& target = side == 0 ? off_char : on_char;
      SpendBookImpl(state.catalogs.skills(), target, eval);
      rates[side] = eval.Eval(target);
    });
    state.character.Restore(rates[1] > rates[0] ? on_char : off_char);
    return;
  }
  SpendBookImpl(state.catalogs.skills(), state.character, eval);
  const double off_rate = eval.Eval(state.character);
  const CharacterInstance off_book = state.character.Snapshot();
  state.character.Restore(on_char);
  SpendBookImpl(state.catalogs.skills(), state.character, eval);
  if (eval.Eval(state.character) <= off_rate) {
    state.character.Restore(off_book);
  }
}

void SpendVMatrixImpl(GameState& state, const RateEval& eval, bool replan,
                      MatrixMemo* memo) {
  if (!state.character.v_matrix_unlocked()) {
    return;
  }
  if (replan) {
    // Only reset when at least one V node holds spent VP, preserving free Lv1
    // job nodes when refund is zero (matching the prior RefundMatrix check).
    if (HasSpentVPoints(state)) {
      state.character.ResetVMatrix(state.catalogs.skills());
    }
    if (memo != nullptr) {
      memo->relative.clear();
    }
  } else if (state.character.proto().v_points() <= 0) {
    return;
  }
  std::vector<Offer> offers;
  for (const std::pair<const std::string, Skill>& entry : state.catalogs.skills()) {
    if (IsNode(entry.second)) {
      offers.push_back({&entry.second});
    }
  }
  SpendGreedily(
      state.character, eval, offers, CollectNode,
      [](CharacterInstance& inner, const Offer& offer) {
        inner.LearnSkill(*offer.skill, offer.levels);
      },
      // A V node that measures nothing (movement, utility) stays at nothing:
      // re-pricing them all at every spend costs a fight each.
      memo, /*reprice_zeros=*/Exact());
}

// Expected gain per fragment of finishing the current open HEXA Stat node or
// opening and finishing the next allowed one, so HEXA Stats compete on ROI
// against HEXA Skill upgrades instead of draining early fragments blindly.
double EstimateHexaStatRoi(const CharacterInstance& character,
                           const RateEval& eval) {
  const HexaStats held = character.hexa_stats();
  const int last = held.nodes_size() - 1;
  const double base = eval.Eval(character);
  if (last >= 0 && HexaStatNodeLevels(held.nodes(last)) < kHexaStatNodeLevels) {
    const int cur = HexaStatNodeLevels(held.nodes(last));
    const int remaining = kHexaStatNodeLevels - cur;
    HexaStats trial_stats = held;
    HexaStatNode& node = *trial_stats.mutable_nodes(last);
    int p = node.primary_level();
    int f = node.first_level();
    int s = node.second_level();
    // Spread remaining levels near the GMS expected finish (~5-6 primary, 7/7
    // additional).
    int left = remaining;
    while (left > 0) {
      if (p < 6 && p < kHexaStatMaxLevel) {
        ++p;
      } else if (f <= s && f < kHexaStatMaxLevel) {
        ++f;
      } else if (s < kHexaStatMaxLevel) {
        ++s;
      } else {
        ++p;
      }
      --left;
    }
    node.set_primary_level(p);
    node.set_first_level(f);
    node.set_second_level(s);
    CharacterInstance trial = character.Snapshot();
    if (!trial.SetHexaStats(trial_stats)) {
      return 0.0;
    }
    const double gain = std::max(0.0, eval.Eval(trial) - base);
    const double est_frags = std::max(10.0, remaining * 14.0);
    return gain / est_frags;
  }
  if (!HexaStatNextNodeOpens(held, character.proto().level(),
                             character.proto().job_stage())) {
    return 0.0;
  }
  const HexaStatPrice open = HexaStatOpenPrice(held.nodes_size());
  double best_gain = 0.0;
  for (HexaStat primary : kHexaStatChoices) {
    for (HexaStat first : kHexaStatChoices) {
      for (HexaStat second : kHexaStatChoices) {
        if (first >= second) {
          continue;
        }
        HexaStats trial_stats;
        if (!WithHexaStatNode(held, primary, first, second, 6, &trial_stats)) {
          continue;
        }
        trial_stats.mutable_nodes(held.nodes_size())->set_first_level(7);
        trial_stats.mutable_nodes(held.nodes_size())->set_second_level(7);
        CharacterInstance trial = character.Snapshot();
        if (!trial.SetHexaStats(trial_stats)) {
          continue;
        }
        best_gain = std::max(best_gain, eval.Eval(trial) - base);
        break;  // one pair per primary suffices to bound ROI
      }
      if (best_gain > 0.0) {
        break;
      }
    }
  }
  const HexaPrice total{open.energy, open.fragments + 250};
  const double cost = std::max(1.0, HexaCost(total, &character));
  return best_gain / cost;
}

void SpendHexaMatrixImpl(GameState& state, const RateEval& eval,
                         const RateEval& stat_eval, MatrixMemo* memo,
                         std::vector<HexaPurchase>* bought) {
  if (state.character.sol_erda_fragments() <= 0) {
    return;
  }
  std::vector<Offer> offers;
  for (const std::pair<const std::string, Skill>& entry : state.catalogs.skills()) {
    // Unreachable nodes too: a purchase can meet another's requirement. One
    // still closed fails to learn and is priced without a fight.
    if (entry.second.hexa_node() != HEXA_NODE_KIND_UNSPECIFIED) {
      offers.push_back({&entry.second});
    }
  }
  const TakeOffer take = [bought](CharacterInstance& inner,
                                  const Offer& offer) {
    inner.LearnSkill(*offer.skill, offer.levels);
    if (bought != nullptr) {
      bought->push_back({offer.skill, offer.levels, offer.rate});
    }
  };
  const double stat_roi = EstimateHexaStatRoi(state.character, stat_eval);
  const bool saving_skill =
      SpendGreedily(state.character, eval, offers, CollectHexaNode, take, memo,
                    /*reprice_zeros=*/true,
                    /*score_floor=*/stat_roi);
  if (!saving_skill) {
    SpendHexaStats(state.character, stat_eval);
    // Spend any leftover fragments on skills if HEXA Stats maxed or couldn't
    // open yet.
    if (stat_roi > 0.0 && state.character.sol_erda_fragments() > 0) {
      for (Offer& offer : offers) {
        offer.measured = false;
        offer.save_for = false;
      }
      SpendGreedily(state.character, eval, offers, CollectHexaNode, take, memo,
                    /*reprice_zeros=*/true, /*score_floor=*/0.0);
    }
  }
}

}  // namespace

void SpendBook(GameState& state, const SkillRate& rate) {
  SpendBookImpl(state.catalogs.skills(), state.character,
                RateEval{&state, &rate, nullptr});
}

void SpendBook(GameState& state, const CharacterSkillRate& rate) {
  SpendBookImpl(state.catalogs.skills(), state.character,
                RateEval{&state, nullptr, &rate});
}

void SpendBookWithToggles(GameState& state, const SkillRate& rate,
                          ToggleChoice* choice) {
  SpendBookWithTogglesImpl(state, RateEval{&state, &rate, nullptr}, choice);
}

void SpendBookWithToggles(GameState& state, const CharacterSkillRate& rate,
                          ToggleChoice* choice) {
  SpendBookWithTogglesImpl(state, RateEval{&state, nullptr, &rate}, choice);
}

void SpendVMatrix(GameState& state, const SkillRate& rate, bool replan,
                  MatrixMemo* memo) {
  SpendVMatrixImpl(state, RateEval{&state, &rate, nullptr}, replan, memo);
}

void SpendVMatrix(GameState& state, const CharacterSkillRate& rate, bool replan,
                  MatrixMemo* memo) {
  SpendVMatrixImpl(state, RateEval{&state, nullptr, &rate}, replan, memo);
}

void SpendHexaMatrix(GameState& state, const SkillRate& rate, MatrixMemo* memo,
                     const SkillRate* stat_rate,
                     std::vector<HexaPurchase>* bought) {
  const RateEval eval{&state, &rate, nullptr};
  const RateEval stat_eval{&state, stat_rate != nullptr ? stat_rate : &rate,
                           nullptr};
  SpendHexaMatrixImpl(state, eval, stat_eval, memo, bought);
}

void SpendHexaMatrix(GameState& state, const CharacterSkillRate& rate,
                     MatrixMemo* memo, const CharacterSkillRate* stat_rate,
                     std::vector<HexaPurchase>* bought) {
  const RateEval eval{&state, nullptr, &rate};
  const RateEval stat_eval{&state, nullptr,
                           stat_rate != nullptr ? stat_rate : &rate};
  SpendHexaMatrixImpl(state, eval, stat_eval, memo, bought);
}

}  // namespace ms
