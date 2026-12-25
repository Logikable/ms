#include "src/character/character.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "absl/algorithm/container.h"
#include "absl/log/log.h"
#include "absl/strings/str_cat.h"
#include "absl/types/span.h"
#include "src/character/equip_presets.h"
#include "src/character/exp_table.h"
#include "src/character/job_branch.h"
#include "src/character/matrix/hyper_stats.h"
#include "src/character/matrix/v_matrix.h"
#include "src/item/equip_instance.h"
#include "src/item/inventory.h"
#include "src/item/item.h"
#include "src/protos/character.pb.h"
#include "src/protos/equip.pb.h"
#include "src/protos/item.pb.h"
#include "src/protos/skill.pb.h"

namespace ms {

namespace {

constexpr int kApPerLevel = 5;
constexpr int kApJobAdvancementBonus = 5;
constexpr int kSpPerLevel = 3;
// SP per level for levels 101-140, so the 4th job's book totals 200.
constexpr int kFourthJobSpPerLevel = 5;
// The last level that pays SP. The 4th job lasts until the 5th advancement, but
// its book is fully paid 60 levels earlier, so the levels after that pay Hyper
// SP, HP, MP and AP instead.
constexpr int kLastSpLevel = 140;

// Hyper SP is paid at 140 and every fifth level to 195: twelve points, one per
// Hyper Skill. So the page really asks what order to learn them in, since the
// unlock levels are bunched rather than one per point.
constexpr int kFirstHyperSpLevel = 140;
constexpr int kLastHyperSpLevel = 195;
constexpr int kHyperSpLevelStep = 5;

// A job's primary stat after advancing into it. It rises from kBaseStat, and
// the AP for the difference comes out of the pool. See ResetStatsForJob.
constexpr int kAdvancementPrimaryStat = 25;

// The four stats AP buys, which an advancement redistributes. HP and MP are in
// the same message but come from levelling.
constexpr StatField kApStatFields[] = {STAT_FIELD_STR, STAT_FIELD_DEX,
                                       STAT_FIELD_INT, STAT_FIELD_LUK};

// The stats to take AP back from, in order. The primary stat is last, because a
// character without it can't be played and the others are cheaper to lose.
std::vector<StatField> StripOrder(StatField primary) {
  std::vector<StatField> order;
  for (StatField field : kApStatFields) {
    if (field != primary) {
      order.push_back(field);
    }
  }
  if (primary != STAT_FIELD_UNSPECIFIED) {
    order.push_back(primary);
  }
  return order;
}

int ApStatValue(const AllocatedStats& stats, StatField field) {
  switch (field) {
    case STAT_FIELD_DEX:
      return stats.dex();
    case STAT_FIELD_INT:
      return stats.int_();
    case STAT_FIELD_LUK:
      return stats.luk();
    default:
      return stats.str();
  }
}

void SetApStat(AllocatedStats* stats, StatField field, int value) {
  switch (field) {
    case STAT_FIELD_DEX:
      stats->set_dex(value);
      break;
    case STAT_FIELD_INT:
      stats->set_int_(value);
      break;
    case STAT_FIELD_LUK:
      stats->set_luk(value);
      break;
    default:
      stats->set_str(value);
      break;
  }
}

// Character levels at which each job advancement (1st to 6th) unlocks. A
// level's SP goes to the highest stage whose threshold it has passed: levels
// 11-30 pay stage 1, 31-60 stage 2, and so on.
constexpr int kAdvancementLevels[] = {10, 30, 60, 100, 200, kSixthJobLevel};
static_assert(sizeof(kAdvancementLevels) / sizeof(kAdvancementLevels[0]) ==
                  kMaxJobStage,
              "kMaxJobStage must name the last stage there is a level for");

// The job stage a level-up's SP goes to: how many advancement thresholds the
// level has passed. 0 at level 10 and below, before 1st-job SP starts.
int SpStageForLevel(int level) {
  int stage = 0;
  for (int threshold : kAdvancementLevels) {
    if (level > threshold) {
      ++stage;
    }
  }
  return stage;
}

// Whether advancing into `stage` grants AP. The 3rd and 4th do. AdvanceJob and
// ExpectedTotalAp both call this rather than listing the stages, so a save is
// never "corrected" against a rule the game no longer uses.
bool AdvancementGrantsAp(int stage) {
  return stage == 3 || stage == 4;
}

// SP a level-up pays. Every book costs exactly what its levels pay: 60 for
// 11-30, 90 for 31-60, 120 for 61-100 and 200 for 101-140. The 4th job pays
// five a level, which is the only reason its book is bigger.
int SpForLevel(int level) {
  int stage = SpStageForLevel(level);
  if (stage < 1 || level > kLastSpLevel) {
    return 0;
  }
  return stage < 4 ? kSpPerLevel : kFourthJobSpPerLevel;
}

// Hyper SP a level-up pays: one on each rung of the ladder, nothing between.
int HyperSpForLevel(int level) {
  if (level < kFirstHyperSpLevel || level > kLastHyperSpLevel) {
    return 0;
  }
  return (level - kFirstHyperSpLevel) % kHyperSpLevelStep == 0 ? 1 : 0;
}

// What levels up to `level` paid into `stage`'s book and the Hyper pool. Only
// levels count, since advancing grants no SP. Each total is what a character
// should have between their pool and what they spent.
int ExpectedSpForStage(int level, int stage) {
  int total = 0;
  for (int l = 1; l <= level; ++l) {
    if (SpStageForLevel(l) == stage) {
      total += SpForLevel(l);
    }
  }
  return total;
}

int ExpectedHyperSp(int level) {
  int total = 0;
  for (int l = 1; l <= level; ++l) {
    total += HyperSpForLevel(l);
  }
  return total;
}

// Brings one pool to what the levels say it should be, and returns how far it
// moved. If short, the difference is added. If over, it comes out of the pool
// only, because choosing which Hyper Skill to unlearn is the player's call.
int CorrectPool(std::string_view what, int delta, int* pool) {
  if (delta == 0) {
    return 0;
  }
  // Logged even though it is fixed, for the same reason as in ReconcileAp: a
  // pool that doesn't balance is either a save from older rules or a bug in how
  // points are granted, and a bug would go unnoticed if this silently fixed it.
  LOG(WARNING) << what << " is off by " << delta << "; correcting";
  int was = *pool;
  *pool = std::max(0, *pool + delta);
  return *pool - was;
}

// HP and MP gained per level. GMS varies it per class with no published table,
// so these are round numbers chosen to give each branch its feel: warriors
// tough, mages frail with a large MP pool, and the rest in between.
struct LevelUpGain {
  int hp;
  int mp;
};

struct BranchTraits {
  JobBranch branch;
  StatField primary;
  StatField secondary;
  LevelUpGain level_gain;
};

constexpr BranchTraits kBranchTraits[] = {
    {JobBranch::kNone, STAT_FIELD_UNSPECIFIED, STAT_FIELD_UNSPECIFIED,
     {36, 24}},
    {JobBranch::kBeginner, STAT_FIELD_STR, STAT_FIELD_DEX, {36, 24}},
    {JobBranch::kWarrior, STAT_FIELD_STR, STAT_FIELD_DEX, {48, 12}},
    {JobBranch::kMagician, STAT_FIELD_INT, STAT_FIELD_LUK, {12, 48}},
    {JobBranch::kArcher, STAT_FIELD_DEX, STAT_FIELD_STR, {36, 24}},
    {JobBranch::kRogue, STAT_FIELD_LUK, STAT_FIELD_DEX, {36, 24}},
};

static_assert(kBranchTraits[static_cast<int>(JobBranch::kRogue)].branch ==
                  JobBranch::kRogue,
              "kBranchTraits must stay in JobBranch order");

const BranchTraits& TraitsFor(Job job) {
  return kBranchTraits[static_cast<int>(BranchOf(job))];
}

LevelUpGain LevelUpGainFor(Job job) {
  return TraitsFor(job).level_gain;
}

// Rebuilds one equip-tab entry from its saved state, or returns null if the
// catalogs no longer have it.
std::unique_ptr<EquipTabItem> RestoreEquipItem(
    const Equip& state,
    const std::map<std::string, const EquipPrototype*>& by_name) {
  std::map<std::string, const EquipPrototype*>::const_iterator proto =
      by_name.find(state.equip_name());
  if (proto == by_name.end()) {
    return nullptr;
  }
  return EquipItemFromState(*proto->second, state);
}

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
  return table;
}

constexpr std::array<std::array<JobAdvancement, kMaxJobStage + 1>,
                     Job_ARRAYSIZE>
BuildJobStageTable() {
  std::array<std::array<JobAdvancement, kMaxJobStage + 1>, Job_ARRAYSIZE>
      table{};
  for (const FirstJob& first : kFirstJobs) {
    table[first.job][1] = first.advancement;
  }
  for (const JobLine& line : kJobLines) {
    JobAdvancement adv1 = JOB_ADVANCEMENT_UNSPECIFIED;
    for (const FirstJob& first : kFirstJobs) {
      if (first.job == line.first) {
        adv1 = first.advancement;
      }
    }
    table[line.second] = {JOB_ADVANCEMENT_UNSPECIFIED, adv1, line.adv2};
    table[line.third] = {JOB_ADVANCEMENT_UNSPECIFIED, adv1, line.adv2,
                         line.adv3};
    table[line.fourth] = {JOB_ADVANCEMENT_UNSPECIFIED,
                          adv1,
                          line.adv2,
                          line.adv3,
                          line.adv4,
                          line.adv5,
                          line.adv6};
  }
  return table;
}

constexpr std::array<AdvancementEntry, JobAdvancement_ARRAYSIZE>
    kAdvancementTable = BuildAdvancementTable();
constexpr std::array<std::array<JobAdvancement, kMaxJobStage + 1>,
                     Job_ARRAYSIZE>
    kJobStageTable = BuildJobStageTable();

}  // namespace

JobAdvancement AdvancementForJobStage(Job job, int stage) {
  const int index = static_cast<int>(job);
  if (index < 0 || index >= Job_ARRAYSIZE || stage < 1 ||
      stage > kMaxJobStage) {
    return JOB_ADVANCEMENT_UNSPECIFIED;
  }
  return kJobStageTable[index][stage];
}

Job JobForAdvancement(JobAdvancement advancement) {
  const int index = static_cast<int>(advancement);
  if (index < 0 || index >= JobAdvancement_ARRAYSIZE) {
    return JOB_UNSPECIFIED;
  }
  return kAdvancementTable[index].job;
}

int NextAdvancementLevel(int stage) {
  if (stage < 0 || stage >= kMaxJobStage) {
    return 0;
  }
  return kAdvancementLevels[stage];
}

int ExpectedTotalAp(int level, int job_stage) {
  // The Beginner's free STR is given as a stat rather than as AP, so it counts
  // as already spent from level 1.
  int total = kApPerLevel * std::max(0, level - 1) + kBeginnerStr - kBaseStat;
  for (int stage = 1; stage <= job_stage; ++stage) {
    if (AdvancementGrantsAp(stage)) {
      total += kApJobAdvancementBonus;
    }
  }
  return total;
}

std::vector<std::string> StarterEquipsFor(Job job) {
  // Each 1st job gets a weapon (plus ammo for Archer/Rogue); each 2nd job gets
  // its secondary, since nothing else fills the new slot.
  switch (job) {
    case JOB_SWORDMAN:
      return {"long_sword"};
    case JOB_MAGICIAN:
      return {"wooden_staff"};
    case JOB_ARCHER:
      return {"war_bow", "bronze_arrow_for_bow"};
    case JOB_ROGUE:
      return {"subi_throwing_stars", "fruit_knife", "garnier"};
    case JOB_FIGHTER:
      return {"powers_medallion"};
    case JOB_PAGE:
      return {"holy_rosary"};
    case JOB_SPEARMAN:
      return {"stark_chain"};
    case JOB_HUNTER:
      return {"breezy_feather"};
    case JOB_CROSSBOWMAN:
      return {"one_shot"};
    case JOB_FIRE_POISON_WIZARD:
      return {"rusty_book_strophe"};
    case JOB_ICE_LIGHTNING_WIZARD:
      return {"metallic_blue_book_strophe"};
    case JOB_CLERIC:
      return {"white_gold_book_strophe"};
    case JOB_ASSASSIN:
      return {"all_souls_charm"};
    case JOB_BANDIT:
      return {"hidden_shadow"};
    default:
      return {};
  }
}

std::vector<EquipType> ExpectedWeapons(Job job) {
  switch (job) {
    case JOB_SWORDMAN:
      return {EQUIP_TYPE_ONE_HANDED_SWORD, EQUIP_TYPE_TWO_HANDED_SWORD};
    case JOB_MAGICIAN:
      return {EQUIP_TYPE_STAFF};
    case JOB_ARCHER:
      return {EQUIP_TYPE_BOW};
    case JOB_ROGUE:
      return {EQUIP_TYPE_DAGGER, EQUIP_TYPE_CLAW};
    default:
      break;
  }
  switch (LineOf(job)) {
    case JOB_FIGHTER:
      // Includes 1H axes (none in data yet) to match skill books.
      return {EQUIP_TYPE_ONE_HANDED_SWORD, EQUIP_TYPE_TWO_HANDED_SWORD,
              EQUIP_TYPE_ONE_HANDED_AXE, EQUIP_TYPE_TWO_HANDED_AXE};
    case JOB_PAGE:
      return {EQUIP_TYPE_ONE_HANDED_SWORD, EQUIP_TYPE_TWO_HANDED_SWORD,
              EQUIP_TYPE_ONE_HANDED_BLUNT, EQUIP_TYPE_TWO_HANDED_BLUNT};
    case JOB_SPEARMAN:
      return {EQUIP_TYPE_SPEAR, EQUIP_TYPE_POLEARM};
    case JOB_HUNTER:
      return {EQUIP_TYPE_BOW};
    case JOB_CROSSBOWMAN:
      return {EQUIP_TYPE_CROSSBOW};
    case JOB_FIRE_POISON_WIZARD:
    case JOB_ICE_LIGHTNING_WIZARD:
    case JOB_CLERIC:
      return {EQUIP_TYPE_STAFF};
    case JOB_ASSASSIN:
      return {EQUIP_TYPE_CLAW};
    case JOB_BANDIT:
      return {EQUIP_TYPE_DAGGER};
    default:
      return {};
  }
}

JobAdvancement AdvancementForSecondary(EquipType type) {
  switch (type) {
    case EQUIP_TYPE_MEDALLION:
      return JOB_ADVANCEMENT_FIGHTER;
    case EQUIP_TYPE_ROSARY:
      return JOB_ADVANCEMENT_PAGE;
    case EQUIP_TYPE_IRON_CHAIN:
      return JOB_ADVANCEMENT_SPEARMAN;
    case EQUIP_TYPE_MAGIC_BOOK_FIRE_POISON:
      return JOB_ADVANCEMENT_FIRE_POISON_WIZARD;
    case EQUIP_TYPE_MAGIC_BOOK_ICE_LIGHTNING:
      return JOB_ADVANCEMENT_ICE_LIGHTNING_WIZARD;
    case EQUIP_TYPE_MAGIC_BOOK_HOLY:
      return JOB_ADVANCEMENT_CLERIC;
    case EQUIP_TYPE_ARROW_FLETCHING:
      return JOB_ADVANCEMENT_HUNTER;
    case EQUIP_TYPE_BOW_THIMBLE:
      return JOB_ADVANCEMENT_CROSSBOWMAN;
    case EQUIP_TYPE_CHARM:
      return JOB_ADVANCEMENT_ASSASSIN;
    case EQUIP_TYPE_DAGGER_SCABBARD:
      return JOB_ADVANCEMENT_BANDIT;
    default:
      return JOB_ADVANCEMENT_UNSPECIFIED;
  }
}

StatField PrimaryStatField(Job job) {
  return TraitsFor(job).primary;
}

StatField SecondaryStatField(Job job) {
  return TraitsFor(job).secondary;
}

std::vector<Job> JobChoicesForStage(Job job, int stage) {
  if (stage == 1) {
    std::vector<Job> choices;
    for (const FirstJob& first : kFirstJobs) {
      choices.push_back(first.job);
    }
    return choices;
  }
  if (stage == 2) {
    std::vector<Job> choices;
    for (const JobLine& line : kJobLines) {
      if (line.first == job) {
        choices.push_back(line.second);
      }
    }
    return choices;
  }
  for (const JobLine& line : kJobLines) {
    if (stage == 3 && line.second == job) {
      return {line.third};
    }
    if (stage == 4 && line.third == job) {
      return {line.fourth};
    }
    if (stage == 5 && line.fourth == job) {
      return {job};
    }
    if (stage == 6 && line.fourth == job && SixthJobWritten(job)) {
      return {job};
    }
  }
  return {};
}

int SkillMaxLevel(const Skill& skill) {
  if (skill.account_levels_per_level() > 0) {
    return kMaxLevel / skill.account_levels_per_level();
  }
  return skill.max_level();
}

int BuffWindowsFor(const Buff& buff) {
  if (buff.has_opening()) {
    return 2;
  }
  return std::max(1, buff.stages()) * std::max(1, buff.stacks());
}

int StageForAdvancement(JobAdvancement advancement) {
  const int index = static_cast<int>(advancement);
  if (index < 0 || index >= JobAdvancement_ARRAYSIZE) {
    return 0;
  }
  return kAdvancementTable[index].stage;
}

// One Burning tier: how many characters must be above this one, and how many
// levels each level-up grants once they are. The ceiling is the level of the
// last character the tier counts, which is the lowest of them.
struct BurnTier {
  int above = 0;
  int levels = 0;
};
constexpr BurnTier kBurnTiers[] = {{1, 2}, {3, 3}, {10, 5}};

LevelGains GainsForLevels(int from_level, int to_level) {
  LevelGains gains;
  // Goes through the levels reached, which is what LevelUp grants against. Keep
  // the two consistent: a test checks real gains against this.
  for (int level = from_level + 1; level <= to_level; ++level) {
    gains.ap += kApPerLevel;
    gains.sp += SpForLevel(level);
    gains.hyper_sp += HyperSpForLevel(level);
  }
  return gains;
}

CharacterInstance::CharacterInstance(std::mt19937& rng, Character character)
    : rng_(rng), character_(std::move(character)) {
  EnsureUsername();
  EnsureInnerAbility();
}

void CharacterInstance::EnsureUsername() {
  if (character_.name().empty()) {
    character_.set_name(kDefaultUsername);
  }
}

void CharacterInstance::EnsureInnerAbility() {
  InnerAbility& ability = *character_.mutable_inner_ability();
  MigrateHyperStats(*character_.mutable_hyper_stats());
  for (int i = 0; i < kNumStatPresets; ++i) {
    AbilityPreset& lines = PresetOf(ability, StatPresetAt(i));
    if (lines.lines_size() == 0) {
      lines = DefaultAbilityPreset();
    } else if (lines.rank() == ABILITY_RANK_UNSPECIFIED) {
      // A preset with no rank has no reset price, so it could never be
      // rerolled.
      lines.set_rank(kDefaultAbilityRank);
    }
  }
}

void CharacterInstance::LevelUp() {
  character_.set_level(character_.level() + 1);
  character_.set_ap(character_.ap() + kApPerLevel);
  // HP and MP are granted at the current job, so levels gained as a Beginner
  // keep the Beginner rate. Advancing later doesn't change them.
  LevelUpGain gain = LevelUpGainFor(character_.job());
  AllocatedStats* stats = character_.mutable_allocated_stats();
  stats->set_hp(stats->hp() + gain.hp);
  stats->set_mp(stats->mp() + gain.mp);
  // The new level decides how much SP it pays and which stage's book gets it
  // (none below 11).
  int stage = SpStageForLevel(character_.level());
  if (stage >= 1) {
    (*character_.mutable_sp_by_stage())[stage] +=
        SpForLevel(character_.level());
  }
  // Hyper SP has its own pool and its own ladder, since Hyper Skills belong to
  // no stage.
  character_.set_hyper_sp(character_.hyper_sp() +
                          HyperSpForLevel(character_.level()));
}

int64_t CharacterInstance::BossClearedAt(const std::string& boss,
                                         const std::string& difficulty) const {
  for (const BossClear& clear : character_.boss_clears()) {
    if (clear.boss() == boss && clear.difficulty() == difficulty) {
      return clear.cleared_unix_seconds();
    }
  }
  return 0;
}

void CharacterInstance::RecordBossClear(const std::string& boss,
                                        const std::string& difficulty,
                                        int64_t now) {
  for (BossClear& clear : *character_.mutable_boss_clears()) {
    if (clear.boss() == boss && clear.difficulty() == difficulty) {
      clear.set_cleared_unix_seconds(now);
      return;
    }
  }
  BossClear* added = character_.add_boss_clears();
  added->set_boss(boss);
  added->set_difficulty(difficulty);
  added->set_cleared_unix_seconds(now);
}

bool CharacterInstance::HasDefeated(const std::string& boss) const {
  return absl::c_linear_search(character_.bosses_defeated(), boss);
}

bool CharacterInstance::RecordDefeat(const std::string& boss) {
  if (HasDefeated(boss)) {
    return false;
  }
  character_.add_bosses_defeated(boss);
  return true;
}

bool CharacterInstance::ScrollPinned(const std::string& key) const {
  return absl::c_linear_search(character_.pinned_scrolls(), key);
}

void CharacterInstance::ToggleScrollPin(const std::string& key) {
  auto* pinned = character_.mutable_pinned_scrolls();
  auto it = absl::c_find(*pinned, key);
  if (it == pinned->end()) {
    pinned->Add(std::string(key));
    return;
  }
  pinned->erase(it);
}

void CharacterInstance::AddExp(int64_t amount,
                               const std::vector<int>& other_levels) {
  // At the cap, EXP is thrown away rather than stored.
  const int cap = kMaxLevel;
  if (character_.level() >= cap) {
    return;
  }
  character_.set_exp(character_.exp() + amount);
  while (character_.level() < cap) {
    int64_t threshold = ExpToNextLevel(character_.level());
    if (character_.exp() < threshold) {
      break;
    }
    // One threshold gives however many levels Burning grants. The leftover EXP
    // carries over to the new level.
    character_.set_exp(character_.exp() - threshold);
    int arrived =
        std::min(LevelAfterBurning(character_.level(), other_levels), cap);
    while (character_.level() < arrived) {
      LevelUp();
    }
  }
  if (character_.level() >= cap) {
    character_.set_exp(0);
  }
}

int LevelAfterBurning(int level, const std::vector<int>& other_levels) {
  std::vector<int> above = other_levels;
  std::sort(above.begin(), above.end(), std::greater<int>());
  int arrived = level + 1;
  for (const BurnTier& tier : kBurnTiers) {
    if (static_cast<int>(above.size()) < tier.above) {
      break;
    }
    // Every tier the account qualifies for is tried and the best result wins: a
    // slower tier that goes further beats a faster one that stops at its
    // ceiling.
    int ceiling = std::min(above[tier.above - 1], kBurningLevel);
    arrived = std::max(arrived, std::min(level + tier.levels, ceiling));
  }
  return arrived;
}

void CharacterInstance::AdvanceJob(Job next_job) {
  int stage = character_.job_stage() + 1;
  character_.set_job_stage(stage);
  character_.set_job(next_job);
  if (AdvancementGrantsAp(stage)) {
    character_.set_ap(character_.ap() + kApJobAdvancementBonus);
  }
  // A worn symbol grants the wearer's primary stat, and the job just
  // changed which stat that is.
  RecomputeEquipStats();
}

void CharacterInstance::ResetStatsForJob(Job job) {
  // Everything above base was bought with AP, including the Beginner's free 13
  // STR. It is refunded rather than wasted, so the character ends up exactly
  // where a new character of this job would. Worked out from the current stats.
  AllocatedStats* stats = character_.mutable_allocated_stats();
  int pool = character_.ap();
  for (StatField field : kApStatFields) {
    pool += ApStatValue(*stats, field) - kBaseStat;
    SetApStat(stats, field, kBaseStat);
  }
  StatField primary = PrimaryStatField(job);
  if (primary != STAT_FIELD_UNSPECIFIED) {
    SetApStat(stats, primary, kAdvancementPrimaryStat);
    pool -= kAdvancementPrimaryStat - kBaseStat;
  }
  character_.set_ap(std::max(0, pool));
}

int CharacterInstance::ReconcileAp() {
  AllocatedStats* stats = character_.mutable_allocated_stats();
  int held = character_.ap();
  for (StatField field : kApStatFields) {
    held += ApStatValue(*stats, field) - kBaseStat;
  }
  int delta =
      ExpectedTotalAp(character_.level(), character_.job_stage()) - held;
  if (delta == 0) {
    return 0;
  }
  // Logged even though it is fixed: a character whose AP doesn't balance is
  // either a save from older rules or a bug in how AP is granted, and a bug
  // would go unnoticed if this silently fixed it.
  LOG(WARNING) << "Character AP is off by " << delta << " at level "
               << character_.level() << ", job stage " << character_.job_stage()
               << "; correcting";
  if (delta > 0) {
    character_.set_ap(character_.ap() + delta);
    return delta;
  }
  // AP to take back. The pool goes first, so a character who had nothing
  // unspent keeps every stat they bought.
  int owed = -delta;
  int from_pool = std::min(owed, character_.ap());
  character_.set_ap(character_.ap() - from_pool);
  owed -= from_pool;
  for (StatField field : StripOrder(PrimaryStatField(character_.job()))) {
    if (owed == 0) {
      break;
    }
    int spent = std::max(0, ApStatValue(*stats, field) - kBaseStat);
    int take = std::min(owed, spent);
    SetApStat(stats, field, ApStatValue(*stats, field) - take);
    owed -= take;
  }
  // Anything still owed can't be taken: every stat is at its base and the pool
  // is empty. That is a new character's state and the closest this can get.
  return delta;
}

namespace {

// Every skill of `book` that could still take a point: below its max, with its
// requirement met and its level reached. It is called once per point, so a
// skill unlocked by the last point is included.
std::vector<const Skill*> TakersIn(const CharacterInstance& character,
                                   const std::map<std::string, Skill>& skills,
                                   JobAdvancement book, bool hyper) {
  std::vector<const Skill*> takers;
  for (const std::pair<const std::string, Skill>& entry : skills) {
    const Skill& skill = entry.second;
    // A derived skill never takes points, since nothing buys its levels. See
    // Skill.account_levels_per_level.
    if (!ListedIn(skill, book) || skill.hyper() != hyper ||
        skill.account_levels_per_level() > 0 || skill.familiar_levels() ||
        skill.line_held() ||
        character.skill_level(skill) >= SkillMaxLevel(skill) ||
        character.proto().level() < skill.required_level() ||
        !character.MeetsSkillRequirement(skill)) {
      continue;
    }
    takers.push_back(&skill);
  }
  return takers;
}

}  // namespace

int CharacterInstance::ReconcileSkills(
    const std::map<std::string, Skill>& skills) {
  int moved = 0;
  // Goes through the catalog rather than the learned levels, because a display
  // name repeats across branches and the book the character holds says which
  // one they learned.
  for (const std::pair<const std::string, Skill>& entry : skills) {
    const Skill& taught = entry.second;
    JobAdvancement book = BookHeldFor(taught);
    if (book == JOB_ADVANCEMENT_UNSPECIFIED) {
      continue;
    }
    int spare = skill_level(taught) - SkillMaxLevel(taught);
    if (spare <= 0) {
      continue;
    }
    // Logged even though it is fixed, for the same reason as in ReconcileAp: a
    // book that no longer fits is either a save from older data or a bug in how
    // points are granted, and a bug would go unnoticed if this silently fixed
    // it.
    LOG(WARNING) << taught.name() << " is taught to " << skill_level(taught)
                 << " of a maximum " << SkillMaxLevel(taught)
                 << "; cutting it back and re-spending " << spare;
    (*character_.mutable_skill_levels())[taught.name()] = SkillMaxLevel(taught);
    moved += spare;
    for (; spare > 0; --spare) {
      std::vector<const Skill*> takers =
          TakersIn(*this, skills, book, taught.hyper());
      if (takers.empty()) {
        // There's nowhere in the book to put it. Since a book costs exactly
        // what its levels pay, this shouldn't happen; the point goes back to
        // the pool that paid for it rather than being lost.
        if (taught.v_node() != V_NODE_KIND_UNSPECIFIED) {
          character_.set_v_points(
              character_.v_points() +
              VNodeStepCost(taught.v_node(), taught.max_level() + 1));
        } else if (taught.hyper()) {
          character_.set_hyper_sp(character_.hyper_sp() + 1);
        } else {
          (*character_.mutable_sp_by_stage())[StageForAdvancement(book)] += 1;
        }
        continue;
      }
      std::uniform_int_distribution<std::size_t> pick(0, takers.size() - 1);
      (*character_.mutable_skill_levels())[takers[pick(rng_)]->name()] += 1;
    }
  }
  return moved;
}

bool CharacterInstance::UnlearnSkill(const Skill& skill, int amount) {
  int learned = skill_level(skill);
  if (skill.guild() != GUILD_SKILL_NOBLESSE || amount <= 0 ||
      amount > learned) {
    return false;
  }
  if (learned == amount) {
    character_.mutable_skill_levels()->erase(skill.name());
  } else {
    (*character_.mutable_skill_levels())[skill.name()] -= amount;
  }
  character_.set_noblesse_sp_spent(character_.noblesse_sp_spent() - amount);
  return true;
}

int CharacterInstance::ReconcileSp(const std::map<std::string, Skill>& skills) {
  // What the character has spent from each pool. It goes through the catalog,
  // since a display name repeats across branches and the book held says which
  // one was learned. A Vengeance form is skipped, since its level is stored on
  // another row.
  std::map<int, int> spent;
  int hyper_spent = 0;
  int noblesse_spent = 0;
  for (const std::pair<const std::string, Skill>& entry : skills) {
    const Skill& skill = entry.second;
    JobAdvancement book = BookHeldFor(skill);
    if (!skill.replaces_skill_name().empty() ||
        book == JOB_ADVANCEMENT_UNSPECIFIED) {
      continue;
    }
    if (skill.guild() == GUILD_SKILL_NOBLESSE) {
      noblesse_spent += skill_level(skill);
    } else if (skill.hyper()) {
      hyper_spent += skill_level(skill);
    } else {
      spent[StageForAdvancement(book)] += skill_level(skill);
    }
  }
  int level = character_.level();
  int moved = 0;
  // Only stages a level-up can pay into. Books after the last one (the 5th
  // job's) have no SP income, so there is nothing to correct.
  for (int stage = 1; stage <= SpStageForLevel(kLastSpLevel); ++stage) {
    int pool = sp(stage);
    int delta = ExpectedSpForStage(level, stage) - pool - spent[stage];
    if (delta == 0) {
      continue;
    }
    moved += CorrectPool(absl::StrCat("Stage ", stage, " SP"), delta, &pool);
    (*character_.mutable_sp_by_stage())[stage] = pool;
  }
  int hyper = character_.hyper_sp();
  int delta = ExpectedHyperSp(level) - hyper - hyper_spent;
  moved += CorrectPool("Hyper SP", delta, &hyper);
  character_.set_hyper_sp(hyper);
  // The pool is the account's, so only the record of what was taken from it
  // can be wrong.
  moved += std::abs(noblesse_spent - character_.noblesse_sp_spent());
  character_.set_noblesse_sp_spent(noblesse_spent);
  return moved;
}

bool CharacterInstance::CanAdvanceJob() const {
  // The next stage and the level it unlocks at. An advancement with no choices
  // defined isn't offered, so this never claims a 2nd job exists before its
  // jobs do.
  int stage = character_.job_stage();
  if (stage >= kMaxJobStage) {
    return false;
  }
  return character_.level() >= kAdvancementLevels[stage] &&
         !JobChoicesForStage(character_.job(), stage + 1).empty();
}

bool CharacterInstance::AllocateStat(StatField field, int amount) {
  if (field == STAT_FIELD_UNSPECIFIED) {
    return false;
  }
  if (amount > character_.ap()) {
    return false;
  }
  AllocatedStats* stats = character_.mutable_allocated_stats();
  switch (field) {
    case STAT_FIELD_STR:
      stats->set_str(stats->str() + amount);
      break;
    case STAT_FIELD_DEX:
      stats->set_dex(stats->dex() + amount);
      break;
    case STAT_FIELD_INT:
      stats->set_int_(stats->int_() + amount);
      break;
    case STAT_FIELD_LUK:
      stats->set_luk(stats->luk() + amount);
      break;
    case STAT_FIELD_HP:
      // TODO: Demon Avenger gains 15 HP per AP instead of 1.
      stats->set_hp(stats->hp() + amount);
      break;
    case STAT_FIELD_MP:
      stats->set_mp(stats->mp() + amount);
      break;
    default:
      return false;
  }
  character_.set_ap(character_.ap() - amount);
  return true;
}

StatPreset CharacterInstance::SlotInUse(PresetKind kind) const {
  switch (kind) {
    case PresetKind::kHyperStats:
      return StatPresetAt(character_.hyper_stats().active());
    case PresetKind::kInnerAbility:
      return StatPresetAt(character_.inner_ability().active());
    case PresetKind::kEquip:
      return StatPresetAt(character_.equip_presets().active());
    case PresetKind::kLinkSkills:
      return StatPresetAt(character_.link_skills().active());
    case PresetKind::kFamiliars:
      return StatPresetAt(character_.summoned_familiars().active());
    case PresetKind::kLegion:
      return StatPresetAt(legion_.slot_in_use());
  }
  return StatPreset::kFirst;
}

void CharacterInstance::SetSlotInUse(PresetKind kind, StatPreset slot) {
  switch (kind) {
    case PresetKind::kHyperStats:
      character_.mutable_hyper_stats()->set_active(IndexOf(slot));
      return;
    case PresetKind::kInnerAbility:
      character_.mutable_inner_ability()->set_active(IndexOf(slot));
      return;
    case PresetKind::kEquip:
      character_.mutable_equip_presets()->set_active(IndexOf(slot));
      return;
    case PresetKind::kLinkSkills:
      character_.mutable_link_skills()->set_active(IndexOf(slot));
      return;
    case PresetKind::kFamiliars:
      character_.mutable_summoned_familiars()->set_active(IndexOf(slot));
      return;
    case PresetKind::kLegion:
      legion_.set_slot_in_use(IndexOf(slot));
      return;
  }
}

void CharacterInstance::SwapPresets(PresetKind kind, StatPreset a,
                                    StatPreset b) {
  if (a == b) {
    return;
  }
  if (kind == PresetKind::kEquip) {
    // Gear presets are not swapped. The first holds every slot and the others
    // only hold what differs from it, so swapping two would leave the character
    // wearing only one preset's overrides. Nothing offers this.
    return;
  }
  if (kind == PresetKind::kLegion) {
    // Moves the in-use mark itself.
    SwapLegionPresets(legion_, a, b);
    return;
  }
  if (kind == PresetKind::kHyperStats) {
    HyperStats& stats = *character_.mutable_hyper_stats();
    MigrateHyperStats(stats);
    stats.mutable_presets()->SwapElements(IndexOf(a), IndexOf(b));
  } else if (kind == PresetKind::kLinkSkills) {
    LinkSkills& link = *character_.mutable_link_skills();
    PresetOf(link, StatPresetAt(kNumStatPresets - 1));  // creates every preset
    link.mutable_presets()->SwapElements(IndexOf(a), IndexOf(b));
  } else if (kind == PresetKind::kFamiliars) {
    SummonedFamiliars& summoned = *character_.mutable_summoned_familiars();
    PresetOf(summoned, StatPresetAt(kNumStatPresets - 1));
    summoned.mutable_presets()->SwapElements(IndexOf(a), IndexOf(b));
  } else {
    InnerAbility& ability = *character_.mutable_inner_ability();
    MigrateInnerAbility(ability);
    ability.mutable_presets()->SwapElements(IndexOf(a), IndexOf(b));
  }
  const StatPreset in_use = SlotInUse(kind);
  if (in_use == a) {
    SetSlotInUse(kind, b);
  } else if (in_use == b) {
    SetSlotInUse(kind, a);
  }
}

LegionSummary CharacterInstance::legion_summary() const {
  std::vector<LegionMember> members = legion_roster_;
  members.push_back({character_.job(), character_.level()});
  return SummarizeLegion(std::move(members));
}

StatPreset CharacterInstance::SlotFor(PresetKind kind,
                                      Activity activity) const {
  return autoswap_presets_ ? AutoswapSlotFor(activity) : SlotInUse(kind);
}

int CharacterInstance::base_arcane_force(Activity activity) const {
  return arcane_force_[IndexOf(SlotFor(PresetKind::kEquip, activity))] +
         static_cast<int>(
             hyper_stat_bonus(HYPER_STAT_FIELD_ARCANE_FORCE,
                              SlotFor(PresetKind::kHyperStats, activity)));
}

int CharacterInstance::sacred_power(Activity activity) const {
  return sacred_power_[IndexOf(SlotFor(PresetKind::kEquip, activity))];
}

int CharacterInstance::hyper_stat_points() const {
  return TotalHyperStatPoints(character_.level());
}

int CharacterInstance::hyper_stat_points_left(StatPreset preset) const {
  return hyper_stat_points() -
         HyperStatPointsSpent(PresetOf(character_.hyper_stats(), preset));
}

int CharacterInstance::hyper_stat_level(HyperStatField field,
                                        StatPreset preset) const {
  return HyperStatLevel(PresetOf(character_.hyper_stats(), preset), field);
}

double CharacterInstance::hyper_stat_bonus(HyperStatField field,
                                           StatPreset preset) const {
  return HyperStatBonus(field, hyper_stat_level(field, preset));
}

int CharacterInstance::max_hyper_stat_level() const {
  return MaxHyperStatLevel(character_.job_stage());
}

int64_t CharacterInstance::ability_reset_cost(StatPreset preset) const {
  const AbilityPreset& lines = ability(preset);
  return AbilityResetCost(lines.rank(), LockedAbilityLines(lines));
}

bool CharacterInstance::LockAbilityLine(int index, bool locked,
                                        StatPreset preset) {
  return SetAbilityLineLocked(
      PresetOf(*character_.mutable_inner_ability(), preset), index, locked);
}

bool CharacterInstance::ResetAbility(StatPreset preset) {
  const int64_t cost = ability_reset_cost(preset);
  if (!inner_ability_unlocked() || cost <= 0 || character_.honor() < cost) {
    return false;
  }
  character_.set_honor(character_.honor() - cost);
  RerollAbility(PresetOf(*character_.mutable_inner_ability(), preset), rng_);
  return true;
}

void CharacterInstance::SetAbility(const AbilityPreset& lines,
                                   StatPreset preset) {
  PresetOf(*character_.mutable_inner_ability(), preset) = lines;
}

bool CharacterInstance::AllocateHyperStat(HyperStatField field,
                                          StatPreset preset, int amount) {
  if (amount <= 0 || !HyperStatUnlocked(field, character_.level())) {
    return false;
  }
  int level = hyper_stat_level(field, preset);
  if (level + amount > max_hyper_stat_level()) {
    return false;
  }
  // Each level in the range is priced separately, since each costs more than
  // the last.
  int price = HyperStatTotalCost(level + amount) - HyperStatTotalCost(level);
  if (price > hyper_stat_points_left(preset)) {
    return false;
  }
  SetHyperStatLevel(PresetOf(*character_.mutable_hyper_stats(), preset), field,
                    level + amount);
  return true;
}

bool CharacterInstance::RefundHyperStat(HyperStatField field, StatPreset preset,
                                        int amount) {
  int level = hyper_stat_level(field, preset);
  if (amount <= 0 || amount > level) {
    return false;
  }
  // The points refund themselves: points left are the pool minus what the
  // allocation holds, so lowering the level is the whole refund.
  SetHyperStatLevel(PresetOf(*character_.mutable_hyper_stats(), preset), field,
                    level - amount);
  return true;
}

void CharacterInstance::ResetHyperStats(StatPreset preset) {
  PresetOf(*character_.mutable_hyper_stats(), preset).clear_levels();
}

void CharacterInstance::ResetVMatrix(
    const std::map<std::string, Skill>& skills) {
  google::protobuf::Map<std::string, int32_t>& levels =
      *character_.mutable_skill_levels();
  for (const std::pair<const std::string, Skill>& entry : skills) {
    const Skill& skill = entry.second;
    if (skill.v_node() == V_NODE_KIND_UNSPECIFIED) {
      continue;
    }
    int level = skill_level(skill);
    if (level <= 0) {
      continue;
    }
    // Priced from level 0, which is what reaching that level cost. The ladder
    // is the same whatever order the points were spent in.
    character_.set_v_points(character_.v_points() +
                            VNodeCost(skill.v_node(), 0, level));
    levels.erase(skill.name());
  }
}

int CharacterInstance::ReconcileHyperPreset(StatPreset preset) {
  HyperStatPreset& allocation =
      PresetOf(*character_.mutable_hyper_stats(), preset);
  int moved = 0;
  // The stats to check, in enum order, so two saves in the same state are
  // corrected the same way.
  std::vector<int> fields;
  for (const std::pair<const int, int>& entry : allocation.levels()) {
    fields.push_back(entry.first);
  }
  std::sort(fields.begin(), fields.end());
  for (int key : fields) {
    HyperStatField field = static_cast<HyperStatField>(key);
    int level = allocation.levels().at(key);
    int allowed = std::min(std::max(0, level), max_hyper_stat_level());
    // A stat the data no longer has, or one this character's level has locked,
    // keeps nothing.
    if (!HyperStatField_IsValid(key) ||
        !HyperStatUnlocked(field, character_.level())) {
      allowed = 0;
    }
    if (allowed == level) {
      continue;
    }
    moved += HyperStatTotalCost(level) - HyperStatTotalCost(allowed);
    SetHyperStatLevel(allocation, field, allowed);
  }
  // What remains may still cost more than the pool, for example in a save from
  // before a level cap was lowered. The highest level is removed first, since
  // it is the most expensive, so the fewest levels are lost.
  while (HyperStatPointsSpent(allocation) > hyper_stat_points()) {
    int dearest = 0;
    int at = 0;
    // The lowest field among equals, since a proto map iterates in any order.
    for (const std::pair<const int, int>& entry : allocation.levels()) {
      if (entry.second > at || (entry.second == at && entry.first < dearest)) {
        dearest = entry.first;
        at = entry.second;
      }
    }
    if (at <= 0) {
      break;
    }
    moved += HyperStatLevelCost(at);
    SetHyperStatLevel(allocation, static_cast<HyperStatField>(dearest), at - 1);
  }
  return moved;
}

int CharacterInstance::ReconcileHyperStats() {
  int moved = 0;
  for (int i = 0; i < kNumStatPresets; ++i) {
    moved += ReconcileHyperPreset(StatPresetAt(i));
  }
  if (moved > 0) {
    LOG(WARNING) << "Character Hyper Stats were over by " << moved
                 << " points at level " << character_.level() << "; correcting";
  }
  return moved;
}

bool CharacterInstance::HasAdvancement(JobAdvancement advancement) const {
  if (advancement == JOB_ADVANCEMENT_BEGINNER) {
    // Everyone's first book, and it is never lost: a Night Lord still has
    // Blessing of the Fairy.
    return true;
  }
  if (advancement == JOB_ADVANCEMENT_UNSPECIFIED) {
    return false;
  }
  int stage = StageForAdvancement(advancement);
  if (stage <= 0 || stage > character_.job_stage()) {
    return false;
  }
  // The character has reached this stage; what's left is whether it is their
  // own branch.
  return AdvancementForJobStage(character_.job(), stage) == advancement;
}

bool CharacterInstance::MeetsSkillRequirement(const Skill& skill) const {
  if (!skill.has_required_skill()) {
    return true;
  }
  const SkillRequirement& required = skill.required_skill();
  // Learned levels are keyed by display name, which is what the requirement
  // names, so no catalog lookup is needed.
  google::protobuf::Map<std::string, int32_t>::const_iterator it =
      character_.skill_levels().find(required.skill_name());
  int level = it == character_.skill_levels().end() ? 0 : it->second;
  return level >= required.level();
}

bool CharacterInstance::SkillToggledOn(const std::string& name) const {
  return absl::c_linear_search(character_.active_skill(), name);
}

bool CharacterInstance::ToggleSkill(const Skill& skill) {
  if (!skill.toggle() || skill_level(skill) <= 0) {
    return false;
  }
  auto& active = *character_.mutable_active_skill();
  auto it = absl::c_find(active, skill.name());
  if (it != active.end()) {
    active.erase(it);
    return false;
  }
  active.Add(std::string(skill.name()));
  return true;
}

bool CharacterInstance::LearnSkill(const Skill& skill, int amount) {
  if (amount <= 0) {
    return false;
  }
  // A Vengeance form is bought by buying the skill it replaces. Its own name
  // holds no level, so a point spent here would be lost.
  if (!skill.replaces_skill_name().empty()) {
    return false;
  }
  // A V Matrix node is bought with V Points and follows its kind's ladder, so
  // the SP rules below don't apply.
  if (skill.v_node() != V_NODE_KIND_UNSPECIFIED) {
    return LearnVNode(skill, amount);
  }
  if (skill.hexa_node() != HEXA_NODE_KIND_UNSPECIFIED) {
    return LearnHexaNode(skill, amount);
  }
  // Levelled with its core; see Skill.hexa_core.
  if (!skill.hexa_core().empty()) {
    return false;
  }
  // The familiar skill's level is the account's familiars'; nothing buys it.
  if (skill.familiar_levels() || skill.line_held() || !HasBookFor(skill)) {
    return false;
  }
  if (!MeetsSkillRequirement(skill)) {
    return false;
  }
  if (character_.level() < skill.required_level()) {
    return false;
  }
  if (skill_level(skill) + amount > SkillMaxLevel(skill)) {
    return false;
  }
  // A Hyper Skill is bought from the character's Hyper pool. The checks above
  // apply to it too: it names the advancement whose book it is in, so a Paladin
  // can't buy a Dark Knight's.
  if (amount > SpFor(skill)) {
    return false;
  }
  if (skill.hyper()) {
    character_.set_hyper_sp(character_.hyper_sp() - amount);
    (*character_.mutable_skill_levels())[skill.name()] += amount;
    return true;
  }
  if (skill.guild() == GUILD_SKILL_NOBLESSE) {
    character_.set_noblesse_sp_spent(character_.noblesse_sp_spent() + amount);
    (*character_.mutable_skill_levels())[skill.name()] += amount;
    return true;
  }
  int stage = StageForAdvancement(BookOf(skill));
  (*character_.mutable_skill_levels())[skill.name()] += amount;
  (*character_.mutable_sp_by_stage())[stage] -= amount;
  return true;
}

JobAdvancement CharacterInstance::BookHeldFor(const Skill& skill) const {
  for (const SkillPlacement& placement : skill.placement()) {
    if (HasAdvancement(placement.job_advancement())) {
      return placement.job_advancement();
    }
  }
  return JOB_ADVANCEMENT_UNSPECIFIED;
}

bool CharacterInstance::HoldsSkillFrom(const Skill& skill,
                                       Activity activity) const {
  if (skill.v_node() != V_NODE_KIND_UNSPECIFIED) {
    return ReachesVNode(skill);
  }
  if (skill.hexa_node() != HEXA_NODE_KIND_UNSPECIFIED ||
      !skill.hexa_core().empty()) {
    return ReachesHexaNode(skill);
  }
  if (skill.link_line() != JOB_UNSPECIFIED) {
    return HoldsLinkSkill(skill, activity);
  }
  if (skill.granted_by_equip() || skill.line_held()) {
    return skill_level(skill, activity) > 0;
  }
  return HasBookFor(skill);
}

int CharacterInstance::LineSkillLevel(const Skill& skill) const {
  const Job line = LineOf(character_.job());
  for (const LineOverride& held : skill.line_overrides()) {
    if (line != JOB_UNSPECIFIED && held.line() == line) {
      return 1;
    }
  }
  return 0;
}

int CharacterInstance::EquipmentSkillLevel(const Skill& skill,
                                           StatPreset gear) const {
  int level = 0;
  for (const std::pair<const EquipSlot, const EquipInstance*>& worn :
       equipped(gear)) {
    const EquipPrototype& proto = worn.second->prototype();
    if (proto.equipment_skill().skill() == skill.name()) {
      level = std::max(level, proto.equipment_skill().level());
    }
    for (const EquipmentSkill& granted : proto.weapon_skills()) {
      if (granted.skill() == skill.name()) {
        level = std::max(level, granted.level());
      }
    }
  }
  return level;
}

const google::protobuf::RepeatedPtrField<std::string>&
CharacterInstance::link_skills(StatPreset slot) const {
  return PresetOf(character_.link_skills(), slot).skills();
}

bool CharacterInstance::HoldsLinkSkill(const Skill& skill,
                                       Activity activity) const {
  if (skill.link_line() == JOB_UNSPECIFIED) {
    return false;
  }
  // The character's own line's link skill is always active and doesn't use one
  // of the twelve slots. That is GMS's rule, and why no preset lists it.
  if (BranchOf(skill.link_line()) == BranchOf(character_.job())) {
    return true;
  }
  return absl::c_linear_search(
      link_skills(SlotFor(PresetKind::kLinkSkills, activity)), skill.name());
}

int CharacterInstance::LinkSkillLevel(const Skill& skill,
                                      Activity activity) const {
  return HoldsLinkSkill(skill, activity) ? LinkSkillLevelOffered(skill) : 0;
}

int CharacterInstance::LinkSkillLevelOffered(const Skill& skill) const {
  if (skill.link_line() == JOB_UNSPECIFIED) {
    return 0;
  }
  int level = link_tally_.LevelFor(skill.link_line(), character_.job(),
                                   character_.level());
  if (BranchOf(skill.link_line()) == BranchOf(character_.job())) {
    level = std::max(level, 1);
  }
  return std::min(SkillMaxLevel(skill), level);
}

bool CharacterInstance::EquipLinkSkill(const std::string& name,
                                       StatPreset slot) {
  LinkPreset& preset = PresetOf(*character_.mutable_link_skills(), slot);
  if (preset.skills_size() >= kMaxEquippedLinkSkills ||
      absl::c_linear_search(preset.skills(), name)) {
    return false;
  }
  preset.add_skills(name);
  return true;
}

bool CharacterInstance::UnequipLinkSkill(const std::string& name,
                                         StatPreset slot) {
  LinkPreset& preset = PresetOf(*character_.mutable_link_skills(), slot);
  auto it = absl::c_find(preset.skills(), name);
  if (it == preset.skills().end()) {
    return false;
  }
  preset.mutable_skills()->erase(it);
  return true;
}

const google::protobuf::RepeatedPtrField<std::string>&
CharacterInstance::summoned_familiars(StatPreset slot) const {
  return PresetOf(character_.summoned_familiars(), slot).names();
}

bool CharacterInstance::SwitchFamiliar(StatPreset slot, int row,
                                       const std::string& name) {
  FamiliarPreset& preset =
      PresetOf(*character_.mutable_summoned_familiars(), slot);
  if (row < 0 || row >= preset.names_size() || !IsFamiliar(name) ||
      preset.names(row) == name) {
    return false;
  }
  for (std::string& other : *preset.mutable_names()) {
    if (other == name) {
      other = preset.names(row);
    }
  }
  preset.set_names(row, name);
  return true;
}

bool CharacterInstance::RenameFamiliar(const std::string& name,
                                       const std::string& nickname) {
  return ms::RenameFamiliar(*character_.mutable_familiars(), name, nickname);
}

int64_t CharacterInstance::AddFamiliarExp(int64_t kills) {
  if (kills <= 0) {
    return 0;
  }
  FamiliarBook& book = *character_.mutable_familiars();
  const int64_t before = book.exp();
  book.set_exp(std::min(before + kills, kFamiliarExpCap));
  return book.exp() - before;
}

bool CharacterInstance::LevelUpFamiliar(const std::string& name) {
  return ms::LevelUpFamiliar(*character_.mutable_familiars(), name, rng_);
}

bool CharacterInstance::CubeFamiliar(const std::string& name) {
  if (FamiliarLevel(familiars(), name) < 1 || !SpendMeso(kFamiliarCubeMeso)) {
    return false;
  }
  return ms::CubeFamiliar(*character_.mutable_familiars(), name, rng_);
}

FamiliarTotals CharacterInstance::familiar_totals(Activity activity) const {
  return SummonedFamiliarTotals(
      familiars(),
      summoned_familiars(SlotFor(PresetKind::kFamiliars, activity)));
}

bool CharacterInstance::familiars_boost_boss_drops() const {
  return SummonedFamiliarTotals(familiars(), summoned_familiars(kDropPreset))
      .boss_drop;
}

int CharacterInstance::ReconcileLinkSkills(
    const std::map<std::string, Skill>& skills) {
  // Whether a name could be equipped by this character: a link skill still in
  // the catalog, from another line. The catalog is keyed by file name and a
  // preset by display name, so this scans the entries instead of looking one
  // up.
  auto equippable = [this, &skills](const std::string& name) {
    for (const std::pair<const std::string, Skill>& entry : skills) {
      const Skill& skill = entry.second;
      if (skill.name() == name && skill.link_line() != JOB_UNSPECIFIED &&
          BranchOf(skill.link_line()) != BranchOf(character_.job())) {
        return true;
      }
    }
    return false;
  };
  int moved = 0;
  for (int i = 0; i < kNumStatPresets; ++i) {
    const StatPreset slot = StatPresetAt(i);
    LinkPreset& preset = PresetOf(*character_.mutable_link_skills(), slot);
    for (int at = preset.skills_size() - 1; at >= 0; --at) {
      if (!equippable(preset.skills(at))) {
        preset.mutable_skills()->DeleteSubrange(at, 1);
        ++moved;
      }
    }
    for (const std::pair<const std::string, Skill>& entry : skills) {
      const Skill& skill = entry.second;
      if (skill.link_line() == JOB_UNSPECIFIED ||
          BranchOf(skill.link_line()) == BranchOf(character_.job())) {
        continue;
      }
      moved += EquipLinkSkill(skill.name(), slot) ? 1 : 0;
    }
  }
  return moved;
}

bool CharacterInstance::ReachesVNode(const Skill& skill) const {
  if (!v_matrix_unlocked()) {
    return false;
  }
  if (!skill.unlock_boss().empty() && !HasDefeated(skill.unlock_boss())) {
    return false;
  }
  // A common node belongs to no job, so every matrix can hold it. Any other
  // node names the 5th advancement whose job may buy it.
  return ListedIn(skill, JOB_ADVANCEMENT_COMMON) || HasBookFor(skill);
}

bool CharacterInstance::ReachesHexaNode(const Skill& skill) const {
  return character_.job_stage() >= kSixthJobStage && HasBookFor(skill) &&
         MeetsSkillRequirement(skill);
}

HexaPrice CharacterInstance::HexaNodePriceFor(const Skill& skill,
                                              int amount) const {
  if (amount <= 0) {
    return {};
  }
  const int level = skill_level(skill);
  return HexaNodePrice(skill.hexa_node(), level, level + amount);
}

bool CharacterInstance::LearnHexaNode(const Skill& skill, int amount) {
  const int to = skill_level(skill) + amount;
  if (!ReachesHexaNode(skill) || to > SkillMaxLevel(skill) ||
      to > MaxHexaNodeLevel(skill.hexa_node())) {
    return false;
  }
  const HexaPrice price = HexaNodePriceFor(skill, amount);
  if (!SpendSolErda(price.energy, price.fragments)) {
    return false;
  }
  (*character_.mutable_skill_levels())[skill.name()] += amount;
  return true;
}

int CharacterInstance::VNodeCostFor(const Skill& skill, int amount) const {
  if (skill.v_node() == V_NODE_KIND_UNSPECIFIED || amount <= 0) {
    return 0;
  }
  int level = skill_level(skill);
  return VNodeCost(skill.v_node(), level, level + amount);
}

int CharacterInstance::LevelsAffordable(const Skill& skill) const {
  int room = SkillMaxLevel(skill) - skill_level(skill);
  if (room <= 0) {
    return 0;
  }
  if (skill.hexa_node() != HEXA_NODE_KIND_UNSPECIFIED) {
    int levels = 0;
    while (levels < room) {
      const HexaPrice price = HexaNodePriceFor(skill, levels + 1);
      if (price.energy > sol_erda_energy() ||
          price.fragments > sol_erda_fragments()) {
        break;
      }
      ++levels;
    }
    return levels;
  }
  if (!skill.hexa_core().empty()) {
    return 0;
  }
  if (skill.v_node() == V_NODE_KIND_UNSPECIFIED) {
    return std::min(SpFor(skill), room);
  }
  // Steps up the ladder rather than dividing, because a node's levels don't all
  // cost the same, so how many the pool buys depends on the node's current
  // level.
  int levels = 0;
  while (levels < room && VNodeCostFor(skill, levels + 1) <= v_points()) {
    ++levels;
  }
  return levels;
}

bool CharacterInstance::LearnVNode(const Skill& skill, int amount) {
  if (!ReachesVNode(skill)) {
    return false;
  }
  if (skill_level(skill) + amount > SkillMaxLevel(skill)) {
    return false;
  }
  int cost = VNodeCostFor(skill, amount);
  if (cost > character_.v_points()) {
    return false;
  }
  character_.set_v_points(character_.v_points() - cost);
  (*character_.mutable_skill_levels())[skill.name()] += amount;
  return true;
}

Character CharacterInstance::ToProto() const {
  Character saved = character_;
  // Rebuilt from scratch rather than kept in sync as items move. These fields
  // are only written here, so there is one place for them to be wrong rather
  // than many.
  saved.clear_inventory();
  saved.clear_legacy_equipped();
  saved.mutable_equip_presets()->clear_presets();
  saved.clear_stacks();
  *saved.mutable_currencies() = currencies_.ToProto();
  for (int i = 0; i < inventory_.size(); ++i) {
    *saved.mutable_inventory()->add_equip_tab() = inventory_[i].SavedState();
  }
  for (const std::map<EquipSlot, EquipInstance>& gear : worn_) {
    EquipPreset& preset = *saved.mutable_equip_presets()->add_presets();
    for (const std::pair<const EquipSlot, EquipInstance>& worn : gear) {
      (*preset.mutable_equipped())[static_cast<int>(worn.first)] =
          worn.second.equip_state();
    }
  }
  etc_items_.AppendTo(saved.mutable_stacks());
  return saved;
}

void CharacterInstance::SetUsername(const std::string& name) {
  if (name.empty()) {
    return;
  }
  character_.set_name(name);
}

void CharacterInstance::RestoreFrom(
    const Character& saved, const std::map<std::string, EquipPrototype>& equips,
    const std::map<std::string, ItemPrototype>& items) {
  character_ = saved;
  // Handles a save from before characters had names or Inner Ability existed.
  // Assigning over character_ loses what the constructor set up, so both
  // loading paths have to call these again.
  EnsureUsername();
  EnsureInnerAbility();
  // From here the live containers own the items. Leaving copies in the proto
  // would let the two drift apart and ToProto might use the stale one.
  character_.clear_inventory();
  character_.clear_legacy_equipped();
  character_.clear_stacks();
  character_.clear_currencies();

  std::map<std::string, const EquipPrototype*> equips_by_name =
      IndexByDisplayName(equips);
  std::map<std::string, const ItemPrototype*> items_by_name =
      IndexByDisplayName(items);

  inventory_ = InventoryInstance();
  for (const ms::Equip& state : saved.inventory().equip_tab()) {
    std::unique_ptr<EquipTabItem> item =
        RestoreEquipItem(state, equips_by_name);
    if (item != nullptr) {
      inventory_.add(std::move(item));
    }
  }

  Character migrated = saved;
  MigrateEquipPresets(migrated);
  for (int i = 0; i < kNumStatPresets; ++i) {
    std::map<EquipSlot, EquipInstance>& gear = worn_[i];
    gear.clear();
    const EquipPreset& preset =
        PresetOf(migrated.equip_presets(), StatPresetAt(i));
    for (const std::pair<const int, ms::Equip>& worn : preset.equipped()) {
      std::map<std::string, const EquipPrototype*>::const_iterator proto =
          equips_by_name.find(worn.second.equip_name());
      if (proto == equips_by_name.end()) {
        continue;
      }
      gear.emplace(static_cast<EquipSlot>(worn.first),
                   EquipInstance(*proto->second, worn.second));
    }
  }
  character_.mutable_equip_presets()->clear_presets();

  currencies_.RestoreFrom(saved.currencies(), items_by_name);

  etc_items_.RestoreFrom(saved.stacks(), items_by_name);

  RecomputeEquipStats();
}

}  // namespace ms
