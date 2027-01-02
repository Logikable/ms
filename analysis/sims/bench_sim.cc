/* bench_sim: the controlled bench. Every branch is held at the same numbers, so
 * a gap between two can be attributed to a cause.
 *
 * The gear is written rather than earned, the charm flags (--bonus_stat,
 * --bonus_attack, --bonus_boss_pct, --bonus_ied) give every branch the same
 * amount of one lever, and --boss_pdr sets a property of the target. Sweep one
 * and see how the field responds. Nothing here is a forecast; what a branch
 * actually reaches is progression_sim's question.
 *
 * By default DPS is measured against a lone mob of the character's own level,
 * so no crowd or spawn cap hides a difference. --enemies and --boss ask the
 * other two questions.
 *
 *   bazelisk run //analysis/sims:bench_sim -- --level=140 --enemies=8
 *   bazelisk run //analysis/sims:bench_sim -- --level=230 --max --boss \
 *       --boss_pdr=300
 *   bazelisk run //analysis/sims:bench_sim -- --level=230 --max --boss \
 *       --bonus_ied=60
 */
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "absl/flags/flag.h"
#include "absl/flags/parse.h"
#include "absl/log/log.h"
#include "absl/strings/ascii.h"
#include "analysis/parallel.h"
#include "analysis/plan/ability_plan.h"
#include "analysis/plan/gear_plan.h"
#include "analysis/plan/skill_plan.h"
#include "analysis/sim_boss.h"
#include "analysis/sim_gear.h"
#include "analysis/sim_jobs.h"
#include "analysis/sim_world.h"
#include "src/character/character.h"
#include "src/character/character_stats.h"
#include "src/character/job_branch.h"
#include "src/character/matrix/hyper_plan.h"
#include "src/character/matrix/hyper_stats.h"
#include "src/character/matrix/v_matrix.h"
#include "src/character/progression.h"
#include "src/character/stat_preset.h"
#include "src/combat/damage.h"
#include "src/combat/encounter.h"
#include "src/combat/measure.h"
#include "src/embedded_data.h"
#include "src/game_state.h"
#include "src/item/equip_instance.h"
#include "src/item/projectile.h"
#include "src/item/upgrade/flame.h"
#include "src/proto_loader.h"
#include "src/protos/boss.pb.h"
#include "src/protos/character.pb.h"
#include "src/protos/equip.pb.h"
#include "src/protos/item.pb.h"
#include "src/protos/map.pb.h"
#include "src/protos/mob.pb.h"
#include "src/protos/scroll.pb.h"
#include "src/protos/skill.pb.h"

ABSL_FLAG(int, level, 60, "Character level, and the level of the mob fought.");
ABSL_FLAG(bool, detail, false,
          "Also print the stat line, the skill levels and the share of the "
          "damage each attack took.");
ABSL_FLAG(int, enemies, 1,
          "How many mobs stand together. 1 compares weapons, which is what "
          "the table is for; a larger crowd asks a different question -- what "
          "a wide skill is worth once there is something to be wide against.");
ABSL_FLAG(std::string, clear_mob, "",
          "A catalog mob (its key, e.g. ash_devouring_soul) to clear instead "
          "of measuring the never-dying dummy: --enemies of it at their real "
          "HP, average rolls, no respawn, timed to the last kill. DPS is then "
          "the crowd's HP over that time, so overkill is wasted. --seconds "
          "caps the clear.");
ABSL_FLAG(bool, boss, false,
          "Fight a boss instead of an ordinary monster: boss damage counts, "
          "a swing's bonus against normal monsters does not, and elemental "
          "damage is halved.");
ABSL_FLAG(int, bonus_stat, 0,
          "Hands every build this much of its own primary stat, and nothing "
          "else, so two jobs can be compared holding the same numbers. Rides "
          "a fabricated charm rather than AP, so no skill lifts it.");
ABSL_FLAG(int, bonus_attack, 0,
          "The same for attack, physical and magic alike -- a build reads "
          "whichever of the two its weapon uses.");
ABSL_FLAG(int, bonus_boss_pct, 0,
          "The same for boss damage, as a percent. Only counts with --boss.");
ABSL_FLAG(int, bonus_ied, 0,
          "The same for ignored defence, as a percent. It combines with what "
          "the build already holds the way every other source does, so it "
          "asks what a shared pool -- the one GMS hands out on potential "
          "lines nobody's class decides -- does to the field.");
ABSL_FLAG(bool, endgame_ied, false,
          "Adds the ignored defence a typical endgame GMS account holds from "
          "Legion, familiars, and HEXA stats, so 300% PDR measures the classes "
          "rather than whose book ignores the most. Combines with "
          "--bonus_ied.");
ABSL_FLAG(bool, upgraded, false,
          "Wear everything at its ceiling: every upgrade slot filled with the "
          "spell trace that swings hardest on it, and stars up to the item's "
          "own maximum. The default is gear straight off the shelf.");
ABSL_FLAG(bool, max, false,
          "Measure the ceiling character at the level instead of one grown "
          "down its path: --mode=max's gear, hyper stats, ability, buffs and "
          "V matrix. Below the 5th job it changes only the gear; at 200 it is "
          "the difference between a V node at 1 and one at 30, which is most "
          "of what a 5th job is. One row a branch, holding whatever the "
          "ceiling armed it with.");
ABSL_FLAG(bool, bis, false,
          "Measure --mode=bis's character instead: every item at its cap and "
          "every rolled line the best the pool has, each chosen by a measured "
          "fight against the toughest boss the level has opened. The ceiling "
          "of --max, and slow: a search per branch.");
ABSL_FLAG(double, seconds, 600.0,
          "How long the swings are played out for, in the game's own seconds "
          "-- the clock a cooldown is written in. The default is ten minutes, "
          "long enough that a two-minute cooldown lands five times and the "
          "figure is a sustained one. A window shorter than the longest "
          "cooldown is a burst instead, with everything up for the whole of "
          "it: 30 seconds and 240 are two different questions, and at level "
          "200 the four branches holding V job nodes swap order between "
          "them.");
ABSL_FLAG(int, boss_pdr, 0,
          "Percent of the mob's physical defence, which every Ignore DEF "
          "lever in the game is measured against. 0 is the shipped catalog, "
          "where all of them cancel nothing. Ignored once --fight names a real "
          "boss, which carries its own.");
ABSL_FLAG(bool, endowed, false,
          "Hand every branch the same purse, honor and V Points and let them "
          "spend it: the shopper buys the gear, the Hyper Stats, the Inner "
          "Ability and the V Matrix, each ranked against the fight the row is "
          "measured on. The third way to seed a row, beside a grown path and "
          "--max's fiat ceiling -- and the one that asks what a branch DOES "
          "with a budget rather than what it does holding one it was given. "
          "Everything that drops below AbsoLab is worn; AbsoLab itself is "
          "not, since Lotus and Damien are what pay for it.");
ABSL_FLAG(int64_t, meso, 30'000'000'000,
          "The purse --endowed hands every branch.");
ABSL_FLAG(int64_t, honor, 1'000'000,
          "The honor --endowed hands every branch, for the Inner Ability.");
ABSL_FLAG(int64_t, v_points, 1'500,
          "The V Points --endowed hands every branch. A whole explorer matrix "
          "is 4,505, so this is a choice rather than a buy-out -- which is "
          "the point of handing it over.");
ABSL_FLAG(std::string, ability_rank, "legendary",
          "The Inner Ability rank --endowed rolls towards.");
ABSL_FLAG(std::string, fight, "",
          "Measure against a boss out of the catalog -- 'lotus', 'damien' -- "
          "rather than the invented dummy, and report whether the fight was "
          "actually won. Implies --boss.");
ABSL_FLAG(std::string, difficulty, "Normal",
          "Which of --fight's difficulties to meet.");
ABSL_FLAG(double, plan_seconds, 180.0,
          "How long one spending decision is played out for. Longer than the "
          "book's own ranking wants: a V node on a two-minute cooldown reads "
          "as free damage inside any window it never comes back in. Widened "
          "on its own to twice the slowest cooldown the character holds.");
ABSL_FLAG(std::string, branch, "",
          "Measure this branch alone, as --job spells it (\"bishop\"). Every "
          "branch by default.");
ABSL_FLAG(int, seeds, 8,
          "How many seeds --endowed plays each row with. Nearly the whole "
          "purse goes on cubes, so one seed's row is mostly its luck: the mean "
          "is printed, with the spread and how many cleared. The other modes "
          "read no dice and play once.");
ABSL_FLAG(int, rounds, 2,
          "How many times --endowed goes round the spending. One pass cannot "
          "settle it: a V node changes what a Hyper Stat point is worth and a "
          "weapon changes what every cube is.");

namespace ms {
namespace {

// Fixes the random stream for every run of this sim. Rewards are rolled, so an
// unseeded run would print a slightly different table each time and hide real
// changes in the noise.
constexpr unsigned int kSimSeed = 20260813;

// Map and mob for the comparison, made up rather than taken from the catalog. A
// real map has mobs only at its own levels, and its crowd would let a wide
// skill skew a comparison meant for one weapon against one mob.
constexpr char kDummyMap[] = "__dps_dummy";
constexpr char kDummyMob[] = "__dps_dummy_mob";
constexpr char kDummyBoss[] = "__dps_dummy_boss";

// One row of the table: a branch and its weapon. The weapon's ammunition is
// bought with it, since an empty projectile slot looks like a broken build;
// most of an Assassin's damage is in the ammunition.
struct Build {
  Job job = JOB_UNSPECIFIED;
  EquipType weapon = EQUIP_TYPE_UNSPECIFIED;
};

// Name of the row's primary stat, so the detail line labels the stat it
// actually holds rather than assuming a warrior's.
const char* PrimaryStatName(Job job) {
  switch (PrimaryStatField(job)) {
    case STAT_FIELD_DEX:
      return "DEX";
    case STAT_FIELD_INT:
      return "INT";
    case STAT_FIELD_LUK:
      return "LUK";
    default:
      return "STR";
  }
}

// The charm the bonus flags use, carrying only the stat and the attack. It
// takes the worn medal's place, carrying the medal's own stats.
constexpr char kCharm[] = "__sim_charm";

EquipPrototype Charm(Job job, int stat, int attack, int boss_pct, int ied_pct) {
  EquipPrototype proto;
  proto.set_name("Sim Charm");
  proto.set_equip_slot(EQUIP_SLOT_MEDAL);
  proto.add_equip_job_categories(EQUIP_JOB_CATEGORY_UNIVERSAL);
  proto.add_unsupported_upgrades(UPGRADE_SCROLL);
  proto.add_unsupported_upgrades(UPGRADE_STAR_FORCE);
  EquipStats* stats = proto.mutable_base_stats();
  stats->set_attack(attack);
  stats->set_magic_attack(attack);
  stats->set_boss_damage(boss_pct);
  stats->set_ignore_enemy_defense(ied_pct);
  switch (PrimaryStatField(job)) {
    case STAT_FIELD_DEX:
      stats->set_dex(stat);
      break;
    case STAT_FIELD_INT:
      stats->set_int_(stat);
      break;
    case STAT_FIELD_LUK:
      stats->set_luk(stat);
      break;
    default:
      stats->set_str(stat);
      break;
  }
  return proto;
}

// Ignored defence an endgame GMS account has from systems not built here: 8-11k
// Legion, maxed HEXA, level 290+. Drop a row when its system ships. Values are
// maplestorywiki.net's maxima except where noted.
struct IedSource {
  const char* system;
  int pct;
};
constexpr IedSource kEndgameIed[] = {
    {"Legion grid, 40 squares", 40},
    {"Legion Artifact crystal", 20},
    {"Legion member Blaster, SSS", 6},
    {"Legion member Lynn, SSS", 6},
    // 5% per SSS Champion, stacking; two assumed.
    {"Legion Champion insignia", 10},
    {"Familiar badges, capped", 15},
    // One line; legendary lines roll 30-50%.
    {"Familiar potential", 40},
    // As an additional stat at level 10; half the primary's 20%.
    {"HEXA stat", 10},
};

// The charm's ignored defence: --bonus_ied and, with --endgame_ied, every row
// above, each ignoring a share of what the others left.
int CharmIed() {
  double left = 1.0 - absl::GetFlag(FLAGS_bonus_ied) / 100.0;
  if (absl::GetFlag(FLAGS_endgame_ied)) {
    for (const IedSource& source : kEndgameIed) {
      left *= 1.0 - source.pct / 100.0;
    }
  }
  return static_cast<int>(std::lround(100.0 * (1.0 - left)));
}

// The catalogs plus this sim's dummy, at the character's own level. Its HP is
// the measurement's, since the dummy must look unkillable to a held attack.
Catalogs LoadCatalogsWithDummy(int level) {
  Catalogs c = LoadCatalogs();
  Mob dummy;
  dummy.set_name("Dummy");
  dummy.set_level(level);
  dummy.set_max_hp(kMeasuredMobHp);
  dummy.set_boss(absl::GetFlag(FLAGS_boss));
  dummy.set_pdr(absl::GetFlag(FLAGS_boss_pdr));
  std::map<std::string, Mob> mobs = c.mobs();
  mobs[kDummyMob] = dummy;

  MapData map;
  map.set_name("Dummy");
  Spawn* spawn = map.add_spawns();
  const std::string clear = absl::GetFlag(FLAGS_clear_mob);
  if (!clear.empty() && mobs.count(clear) == 0) {
    std::fprintf(stderr, "no mob %s\n", clear.c_str());
    std::exit(1);
  }
  spawn->set_mob(clear.empty() ? kDummyMob : clear);
  spawn->set_count(1);
  std::map<std::string, MapData> maps = c.maps();
  maps[kDummyMap] = map;
  return c.WithMobs(std::move(mobs)).WithMaps(std::move(maps));
}

// Whether the row is measured against a boss: the made-up one --boss creates,
// or the catalog boss --fight names.
bool Bossing() {
  return absl::GetFlag(FLAGS_boss) || !absl::GetFlag(FLAGS_fight).empty();
}

// The fight --boss asks about: one phase with only the dummy. Passed to
// ComputeBossParams rather than built here, so it runs at 1x, halves reach,
// targets the healthiest part first and uses the bossing preset, as a real boss
// fight does.
BossDifficulty DummyFight() {
  BossDifficulty difficulty;
  difficulty.set_name("Dummy");
  Spawn* spawn = difficulty.add_phases()->add_spawns();
  spawn->set_mob(kDummyMob);
  spawn->set_count(1);
  return difficulty;
}

// What every row is measured against and every planning decision is ranked on.
// The made-up dummy and a catalog boss are the same thing here (a difficulty
// and a phase), so nothing downstream has to know which it got.
struct Fight {
  std::string boss;  // catalog key, or the dummy's name
  int difficulty = 0;
  BossDifficulty data;
  // Whether the fight can be won. The dummy never dies, so only a catalog boss
  // is played to the end.
  bool real = false;
};

Fight ChosenFight(const Catalogs& catalogs) {
  Fight fight;
  const std::string& named = absl::GetFlag(FLAGS_fight);
  if (named.empty()) {
    fight.boss = kDummyBoss;
    fight.data = DummyFight();
    return fight;
  }
  std::map<std::string, Boss>::const_iterator it =
      catalogs.bosses().find(named);
  if (it == catalogs.bosses().end()) {
    LOG(FATAL) << "Unknown --fight '" << named << "'";
  }
  int index = BossDifficultyIndex(it->second, absl::GetFlag(FLAGS_difficulty));
  if (index < 0) {
    LOG(FATAL) << "Boss '" << named << "' has no difficulty '"
               << absl::GetFlag(FLAGS_difficulty) << "'";
  }
  fight.boss = named;
  fight.difficulty = index;
  fight.data = it->second.difficulties(index);
  fight.real = true;
  return fight;
}

// The fight's combat params. One builder serves both the measurement and every
// spending decision, so points are ranked against the same fight the row
// reports.
CombatParams ParamsFor(const GameState& state,
                       const CharacterInstance& character, const Fight& fight) {
  if (!Bossing()) {
    return ComputeCombatParams(state, character, state.current_map);
  }
  return ComputeBossParams(
      state, character, fight.boss, fight.data,
      BossObjectivePhase(state.catalogs.mobs(), fight.data));
}

// How long one spending decision is played out: twice the slowest cooldown, if
// that's longer than the flag. A node on a two-minute cooldown looks like free
// damage in a window too short for it to come back.
double PlanWindow(const GameState& state, const CharacterInstance& character) {
  double cycle = 0.0;
  for (const std::pair<const std::string, Skill>& entry :
       state.catalogs.skills()) {
    if (character.HoldsSkillFrom(entry.second)) {
      cycle = std::max(cycle, entry.second.cooldown_seconds());
    }
  }
  return std::max(absl::GetFlag(FLAGS_plan_seconds), 2.0 * cycle);
}

// Damage per second the character deals to the fight, at 1x. Every --endowed
// decision (gear, Hyper Stats, Inner Ability and matrix) is ranked on this one
// rate, so all the resources go toward one answer.
double PlanRate(const GameState& state, const CharacterInstance& character,
                const Fight& fight) {
  CombatParams params = ParamsFor(state, character, fight);
  if (!params.active) {
    return 0.0;
  }
  // A boss fight runs at 1x; a map is stretched, and MeasureFight counts in the
  // stretched clock either way. See GameSpeedFactor.
  double speed = Bossing() ? 1.0 : GameSpeedFactor(character.proto().level());
  Sequence played = MeasureFight(params, PlanWindow(state, character) * speed,
                                 absl::GetFlag(FLAGS_enemies));
  return played.seconds > 0.0 ? played.damage * speed / played.seconds : 0.0;
}

// The tokens AbsoLab's shelf and every shelf above it are priced in, and the
// one thing the endowed character isn't given: Lotus, Damien, Lucid, Will,
// Kalos, the First Adversary, Kaling and Bellona drop them, so a character just
// entering those fights has none.
constexpr std::array<std::string_view, 7> kBossCoins = {
    "absolab_coin",
    "phantasma_coin",
    "arachno_coin",
    "kalos_residual_determination",
    "echo_of_ancient_resolve",
    "ferocious_beast_entanglement_ring",
    "enduring_vengeance"};

bool IsBossCoin(std::string_view token) {
  return std::find(kBossCoins.begin(), kBossCoins.end(), token) !=
         kBossCoins.end();
}

// Whether any of `proto`'s prices is in a boss coin.
bool BoughtWithBossCoins(const EquipPrototype& proto) {
  for (const TokenPrice& price : proto.token_prices()) {
    if (IsBossCoin(price.token_item())) {
      return true;
    }
  }
  return false;
}

// The best weapon of `type` a character at `level` can wear. By type rather
// than catalog key, so the table below survives a new tier. `below_absolab`
// stops at the tier below the one Lotus and Damien pay for.
std::string BestOfType(const Catalogs& catalogs, EquipType type, int level,
                       bool below_absolab) {
  std::string best;
  int best_level = -1;
  for (const std::pair<const std::string, EquipPrototype>& entry :
       catalogs.equips()) {
    const EquipPrototype& proto = entry.second;
    if (proto.equip_type() != type || proto.required_level() > level ||
        proto.required_level() <= best_level ||
        (below_absolab && BoughtWithBossCoins(proto))) {
      continue;
    }
    best_level = proto.required_level();
    best = entry.first;
  }
  return best;
}

// Puts `key` on the character in the slot its prototype names, replacing what
// was there. Returns false if the catalog has no such item.
bool Wear(GameState& state, const std::string& key) {
  std::map<std::string, EquipPrototype>::const_iterator it =
      state.catalogs.equips().find(key);
  if (it == state.catalogs.equips().end()) {
    return false;
  }
  state.character.Unequip(it->second.equip_slot());
  state.character.PickUp(std::make_unique<EquipInstance>(it->second));
  // The item just picked up is the last in the bag.
  return state.character.Equip(state.character.inventory().size() - 1);
}

// Result of one build.
// A buff that costs Fury: its share of the run up, and the longest it was ready
// without going up.
struct FuryBuff {
  std::string name;
  double uptime = 0.0;
  double longest_wait = 0.0;
};

struct Result {
  int64_t combat_power = 0;
  std::vector<FuryBuff> fury_buffs;
  double dps = 0.0;
  std::string swing;  // the attack the fight chose against a lone mob
  double swing_seconds = 0.0;
  // Everything behind the two headline numbers, for --detail. The weapon is
  // read from the character, since --endowed buys its weapon.
  std::string weapon;
  int primary = 0;
  int attack = 0;
  double mastery = 0.0;
  double crit_rate = 0.0;
  double crit_dmg = 0.0;
  double damage_pct = 0.0;
  double final_dmg_pct = 0.0;
  double boss_pct = 0.0;
  double ied = 0.0;
  double weapon_constant = 0.0;
  double skill_pct = 0.0;
  int lines = 0;
  // Value of one shadow copy of a line, or 0 without Shadow Partner. The attack
  // line next to it counts the copies, so it has to say they're there.
  double mirror_pct = 0.0;
  double swing_damage = 0.0;
  double final_attack_damage = 0.0;
  int unspent_sp = 0;
  // Result of playing the fight out, for a --fight in the catalog. The rate
  // above is the damage dealt; this says whether the fight ends before the
  // character gives up.
  bool cleared = false;
  double clear_seconds = 0.0;
  double left = 0.0;
  // Across the row's seeds: the slowest and fastest rate, and how many of the
  // runs cleared. The rest of the row is the first seed's.
  double dps_low = 0.0;
  double dps_high = 0.0;
  int clears = 0;
  int runs = 1;
  // What --endowed did with its resources, for the detail line. A bench that
  // hands out meso must show what it turned into, or a low row can't be told
  // apart from a shopper that never spent.
  GearSpend spend;
  int64_t meso_left = 0;
  int64_t v_points_left = 0;
  std::vector<std::pair<std::string, int>> skills;
  // The matrix: each node, its level and its cost. Kept apart from the book
  // because the two are bought from different pools.
  struct NodeHeld {
    std::string name;
    int level = 0;
    int points = 0;
  };
  std::vector<NodeHeld> nodes;
  // Share of the run's damage from each source, largest first: a row per attack
  // and a row per source on its own clock. Used to decide whether a skill is
  // earning its points.
  std::vector<std::pair<std::string, double>> shares;
};

// The character's whole book, and the figures of the attack they settled on.
// Filled here rather than from the AttackOption, because the page prints the
// skill's own data, not the damage it produced.
void RecordBook(const GameState& state, const DerivedStats& derived,
                const AttackOption& swing, Result* result) {
  for (const std::pair<const int32_t, int32_t>& entry :
       state.character.proto().sp_by_stage()) {
    result->unspent_sp += entry.second;
  }
  // At the levels the fight reads, Combat Orders' included.
  int bonus = BonusSkillLevels(state.character, state.catalogs.skill_catalog());
  for (const std::pair<const std::string, Skill>& entry :
       state.catalogs.skills()) {
    int learned = EffectiveSkillLevel(state.character, entry.second, bonus,
                                      derived.activity);
    if (learned <= 0) {
      continue;
    }
    // Nodes come from the matrix rather than a book, so the two lists are
    // gathered separately and kept apart, because a node's cost is what the V
    // pool's allocation is judged by.
    if (entry.second.v_node() != V_NODE_KIND_UNSPECIFIED) {
      if (state.character.HoldsSkillFrom(entry.second)) {
        result->nodes.push_back({entry.second.name(), learned,
                                 VNodeCost(entry.second.v_node(), 0, learned)});
      }
      continue;
    }
    if (!state.character.HasBookFor(entry.second)) {
      continue;
    }
    result->skills.push_back({entry.second.name(), learned});
    if (entry.second.name() != swing.name) {
      continue;
    }
    result->skill_pct = entry.second.base().skill_pct() +
                        entry.second.per_level().skill_pct() * (learned - 1);
    // An attack strengthened by another skill is worth more per line than its
    // own data says, and the printed line must agree with the damage next to
    // it.
    std::map<std::string, SkillBonus>::const_iterator boost =
        derived.skill_bonus.find(swing.name);
    if (boost != derived.skill_bonus.end()) {
      result->skill_pct += boost->second.skill_pct;
    }
    // The built attack's count has the book's granted lines in it.
    result->lines = swing.lines;
    // Bolt Surplus's extra hit is in the damage next to this count, so it must
    // be in the count too, on the same terms the damage chain grants it.
    if (result->lines > 1) {
      result->lines += derived.bonus_attack_lines;
    }
  }
}

// Where the run's damage went, as shares: a row per attack, and a row per
// source on its own clock. A summon doesn't compete with anything for time, so
// its share is simply what it added.
void RecordShares(const CombatParams& params, const Sequence& played,
                  Result* result) {
  double total = played.damage;
  if (total <= 0.0) {
    return;
  }
  for (int i = 0; i < static_cast<int>(played.by_attack.size()); ++i) {
    if (played.by_attack[i].damage <= 0.0) {
      continue;
    }
    // Damage triggered by the attack is named separately and removed from it. A
    // Meso Explosion or a poison lands under the attack's own figure, and
    // someone tuning the attack means the hit itself, not what it set off.
    const AttackTally& tally = played.by_attack[i];
    double rode = tally.final_attack_damage + tally.burn_damage;
    result->shares.push_back(
        {params.attacks[i].name, (tally.damage - rode) / total});
    if (tally.final_attack_damage > 0.0) {
      result->shares.push_back({params.attacks[i].name + " (final attack)",
                                tally.final_attack_damage / total});
    }
    if (tally.burn_damage > 0.0) {
      result->shares.push_back(
          {params.attacks[i].name + " (burn)", tally.burn_damage / total});
    }
  }
  // Split by source rather than lumped into one row. On a branch whose summons
  // outdo its attacks, "(own clock) 61%" names no skill to tune.
  for (const std::pair<std::string, double>& source :
       played.own_clock_by_source) {
    if (source.second <= 0.0) {
      continue;
    }
    result->shares.push_back({source.first, source.second / total});
  }
  std::sort(result->shares.begin(), result->shares.end(),
            [](const std::pair<std::string, double>& a,
               const std::pair<std::string, double>& b) {
              return a.second > b.second;
            });
}

// The max character at `level`, geared and skilled by --mode=max. The branch is
// named by its own advancement, so the level decides how far it goes: a Hero at
// 200 is seeded as a 5th job Hero with the matrix maxed.
// Whether the row is a character seeded whole, --max's or --bis's.
bool Seeded() {
  return absl::GetFlag(FLAGS_max) || absl::GetFlag(FLAGS_bis);
}

GameState MaxState(const Catalogs& catalogs, int level, Job branch) {
  const JobAdvancement advancement =
      AdvancementForJobStage(branch, StageOf(branch));
  return absl::GetFlag(FLAGS_bis)
             ? NewBisState(catalogs, advancement, level, kSimSeed)
             : NewMaxState(catalogs, advancement, level, kSimSeed);
}

// How many of each other token the bag gets. More than any shelf asks, so what
// the character ends up with depends on tier, not count.
constexpr int kTokensGiven = 999;

// Every token shelf below AbsoLab's, paid for. Only tokens some shelf is priced
// in: a bag tab holds 128 rows, and one of everything would leave no room.
void GiveTokens(GameState& state) {
  std::set<std::string> shelves;
  for (const std::pair<const std::string, EquipPrototype>& entry :
       state.catalogs.equips()) {
    for (const TokenPrice& price : entry.second.token_prices()) {
      if (!IsBossCoin(price.token_item())) {
        shelves.insert(price.token_item());
      }
    }
  }
  for (const std::string& key : shelves) {
    std::map<std::string, ItemPrototype>::const_iterator it =
        state.catalogs.items().find(key);
    if (it != state.catalogs.items().end()) {
      state.character.AddItem(it->second, kTokensGiven);
    }
  }
}

// The rank --endowed rerolls the Inner Ability toward.
AbilityRank AbilityRankWanted() {
  const std::string& named = absl::GetFlag(FLAGS_ability_rank);
  AbilityRank rank = ABILITY_RANK_UNSPECIFIED;
  if (!AbilityRank_Parse("ABILITY_RANK_" + absl::AsciiStrToUpper(named),
                         &rank) ||
      rank == ABILITY_RANK_UNSPECIFIED) {
    LOG(FATAL) << "Unknown --ability_rank '" << named << "'";
  }
  return rank;
}

// Spends the endowed character's resources: the matrix first, since Hyper Stats
// and cubes are bought around the nodes, then the two allocations, then the
// shelf. Repeated --rounds times, because each changes the value of the others.
GearSpend SpendEverything(GameState& state, const Fight& fight) {
  const GameState& world = state;
  const SkillRate rate = [&world, &fight](const CharacterInstance& inner) {
    return PlanRate(world, inner, fight);
  };
  GearShopper shopper{GearPlan()};
  // Aim at the lowest-HP unlocked boss so a freshly endowed character with zero
  // gear IED is not priced against a 300% PDR defence wall where scrolls,
  // stars, and flames all read zero gain.
  const std::vector<std::pair<std::string, int>> open =
      UnlockedBosses(state, state.character.proto().level());
  if (!open.empty()) {
    auto boss_hp = [&state](const std::pair<std::string, int>& f) {
      return BossTotalHp(
          state.catalogs.mobs(),
          state.catalogs.bosses().at(f.first).difficulties(f.second));
    };
    std::pair<std::string, int> easiest = open.front();
    int64_t easiest_hp = boss_hp(easiest);
    for (const std::pair<std::string, int>& cand : open) {
      const int64_t hp = boss_hp(cand);
      if (hp < easiest_hp) {
        easiest_hp = hp;
        easiest = cand;
      }
    }
    shopper.yardstick().Aim(easiest);
  }
  for (int round = 0; round < absl::GetFlag(FLAGS_rounds); ++round) {
    // The shelf first, since everything after is ranked on damage dealt, and a
    // character still under the fight's defence wall deals nothing whatever
    // they buy. Gear is what gets them over, so the rest plans against it.
    shopper.Spend(state);
    WearBestFromBag(state.character);
    SpendVMatrix(state, rate);
    if (state.character.proto().level() >= kHyperStatUnlockLevel) {
      SpendHyperStats(
          state.character, StatPreset::kSecond,
          MeasureHyperWorth(state.character, StatPreset::kSecond, rate));
    }
    if (state.character.inner_ability_unlocked()) {
      SpendHonorOnAbility(
          state, AbilityRankWanted(), StatPreset::kSecond,
          MeasureAbilityWorth(state.character, StatPreset::kSecond, rate));
    }
  }
  return shopper.life();
}

// The endowed character: every branch gets the same meso, honor and V Points,
// wears everything below AbsoLab, and spends it all however it likes. A branch
// that can't turn meso into damage scores lower here than under --max.
GearSpend Endow(GameState& state, const Catalogs& catalogs, int level,
                const Build& build, const Fight& fight) {
  state.current_map = kDummyMap;
  GrowTo(state, level, PathTo(build.job));
  // After the climb, so nothing is spent on the way up. The pools are what the
  // bench hands out, and spending at each level would give different amounts to
  // branches that got there sooner.
  state.character.AddMeso(absl::GetFlag(FLAGS_meso));
  state.character.AddHonor(absl::GetFlag(FLAGS_honor));
  state.character.AddVPoints(absl::GetFlag(FLAGS_v_points));
  GiveTokens(state);
  // The weapon is given, not bought: the tier above the shop's is a drop no
  // shelf sells. It goes first because it needs bag space, and so Outfit
  // measures the shelf against the weapon in hand.
  Wear(state, BestOfType(catalogs, build.weapon, level,
                         /*below_absolab=*/true));
  EquipType ammo = AmmoFor(build.weapon);
  if (ammo != EQUIP_TYPE_UNSPECIFIED) {
    Wear(state, BestOfType(catalogs, ammo, level, /*below_absolab=*/true));
  }
  // Drops before the shelf, so the shop fills only what's still empty rather
  // than buying over what dropped.
  OutfitDrops(state);
  Outfit(state, /*budget=*/true, build.weapon);
  WearBestFromBag(state.character);
  CollectSymbols(state.character);
  return SpendEverything(state, fight);
}

// Prepares the character a row measures: the max character seeded whole, an
// endowed character's resources spent, or a fresh character grown and armed.
// False if the build asks for a weapon this character never ends up holding.
bool Outfit(const Catalogs& catalogs, int level, const Build& build,
            const Fight& fight, GameState& state, Result& result) {
  bool max = Seeded();
  bool endowed = absl::GetFlag(FLAGS_endowed);
  if (endowed) {
    result.spend = Endow(state, catalogs, level, build, fight);
    result.meso_left = state.character.meso();
    result.v_points_left = state.character.v_points();
  } else if (max) {
    // The max character is already armed; this build's row is whichever of the
    // branch's weapons it chose.
    if (state.character.weapon_type() != build.weapon) {
      return false;
    }
  } else {
    GrowTo(state, level, PathTo(build.job));
    if (!Wear(state, BestOfType(catalogs, build.weapon, level,
                                /*below_absolab=*/false))) {
      return false;
    }
    EquipType ammo = AmmoFor(build.weapon);
    if (ammo != EQUIP_TYPE_UNSPECIFIED &&
        !Wear(state, BestOfType(catalogs, ammo, level,
                                /*below_absolab=*/false))) {
      return false;
    }
    // Nobody's off-hand is worn here but a Demon Slayer's, which is most of
    // their gauge.
    if (UsesFury(build.job)) {
      Wear(state, BestOfType(catalogs, EQUIP_TYPE_DEMON_AEGIS, level,
                             /*below_absolab=*/false));
    }
  }
  state.current_map = kDummyMap;
  if (!max && !endowed && absl::GetFlag(FLAGS_upgraded)) {
    FullyUpgrade(state);
  }
  int bonus_stat = absl::GetFlag(FLAGS_bonus_stat);
  int bonus_attack = absl::GetFlag(FLAGS_bonus_attack);
  int bonus_boss = absl::GetFlag(FLAGS_bonus_boss_pct);
  int bonus_ied = CharmIed();
  if (bonus_stat > 0 || bonus_attack > 0 || bonus_boss > 0 || bonus_ied > 0) {
    EquipPrototype charm =
        Charm(build.job, bonus_stat, bonus_attack, bonus_boss, bonus_ied);
    // Every slot is filled now, so the charm becomes the worn medal with the
    // bonus on top. It sat in Carcion's symbol slot until that symbol shipped,
    // and swapping the symbol out halved a Dark Knight's Bellona damage.
    const EquipInstance* medal =
        state.character.WornAt(StatPreset::kFirst, EQUIP_SLOT_MEDAL);
    Equip kept;
    if (medal != nullptr) {
      EquipStats bonus = charm.base_stats();
      kept = medal->equip_state();
      charm = medal->prototype();
      EquipStats* stats = charm.mutable_base_stats();
      const EquipStats& base = medal->prototype().base_stats();
      stats->set_attack(base.attack() + bonus.attack());
      stats->set_magic_attack(base.magic_attack() + bonus.magic_attack());
      stats->set_boss_damage(base.boss_damage() + bonus.boss_damage());
      stats->set_ignore_enemy_defense(base.ignore_enemy_defense() +
                                      bonus.ignore_enemy_defense());
      stats->set_str(base.str() + bonus.str());
      stats->set_dex(base.dex() + bonus.dex());
      stats->set_int_(base.int_() + bonus.int_());
      stats->set_luk(base.luk() + bonus.luk());
    }
    state.MutateEquips([&](auto& equips) { equips[kCharm] = charm; });
    state.character.Unequip(EQUIP_SLOT_MEDAL);
    state.character.PickUp(std::make_unique<EquipInstance>(charm, kept));
    state.character.Equip(state.character.inventory().size() - 1);
  }
  return true;
}

// The stat line a row prints: everything the damage chain read, so a suspicious
// figure can be traced to its cause.
void RecordStatLine(const OffenseStats& bare, const AttackOption& best,
                    Result& result) {
  result.swing = best.name;
  result.primary = bare.primary;
  result.attack = bare.attack;
  result.mastery = bare.mastery;
  result.crit_rate = bare.crit_rate;
  result.crit_dmg = bare.crit_dmg;
  result.damage_pct = bare.damage_pct;
  result.final_dmg_pct = bare.final_dmg_pct;
  result.boss_pct = bare.boss_pct;
  result.ied = bare.ied;
  result.weapon_constant = bare.weapon_constant;
  result.swing_damage = best.damage_per_hit[0];
  result.final_attack_damage =
      best.final_attack_damage.empty() ? 0.0 : best.final_attack_damage[0];
}

Result Measure(const Catalogs& catalogs, int level, const Build& build,
               const Fight& fight, unsigned int seed) {
  Result result;
  // The max character is seeded whole; the other two start from a fresh
  // character. A GameState can't be assigned, so which one is decided here.
  GameState state = Seeded() ? MaxState(catalogs, level, build.job)
                             : NewState(catalogs, seed);
  if (!Outfit(catalogs, level, build, fight, state, result)) {
    return result;
  }

  // A boss fight uses the bossing preset, and the Extreme Green Potion's attack
  // speed applies only under it.
  bool boss = Bossing();
  Activity activity = boss ? Activity::kBossing : Activity::kFarming;

  const Character& proto = state.character.proto();
  DerivedStats derived = DerivedStatsFor(
      state.character, state.catalogs.skill_catalog(), {}, {}, activity);
  OffenseStats bare = OffenseStatsFor(
      proto.job(), proto.level(), proto.allocated_stats(),
      TotalEquipStats(state.character, derived), state.character.weapon_type(),
      /*attack_skill=*/nullptr, /*attack_level=*/0, PassiveOffenseFor(derived));
  // Bosses are what the ladder is built against, here and in every other sim:
  // normal-monster %damage buys nothing a player of this game lacks.
  result.combat_power = CombatPower(bare, /*vs_boss=*/true);

  CombatParams params = ParamsFor(state, state.character, fight);
  int enemies = absl::GetFlag(FLAGS_enemies);
  // Remove the map's pacing stretch so two levels compare at 1x.
  // ComputeBossParams already pins a boss fight there.
  double speed = boss ? 1.0 : GameSpeedFactor(level);
  // --seconds is in game seconds but MeasureFight counts stretched seconds, so
  // it is stretched to match. See GameSpeedFactor.
  Sequence played =
      MeasureFight(params, absl::GetFlag(FLAGS_seconds) * speed, enemies);
  if (played.main_attack < 0 || played.seconds <= 0.0) {
    return result;
  }
  const AttackOption* best = &params.attacks[played.main_attack];
  RecordStatLine(bare, *best, result);
  result.weapon = HeldWeaponName(state.character);
  RecordBook(state, derived, *best, &result);
  result.mirror_pct = derived.mirror_line_pct;
  result.swing_seconds = best->swing_seconds / speed;
  // Total damage over the run's length: attacks, summons and the burns they
  // left. Scaled back to 1x so two levels compare directly.
  result.dps = played.damage * speed / played.seconds;
  if (!absl::GetFlag(FLAGS_clear_mob).empty()) {
    double cleared =
        MeasureClear(params, enemies, absl::GetFlag(FLAGS_seconds) * speed);
    result.dps = enemies * static_cast<double>(params.types[0].mob->max_hp()) *
                 speed / cleared;
    result.clear_seconds = cleared / speed;
  }
  result.dps_low = result.dps;
  result.dps_high = result.dps;
  RecordShares(params, played, &result);
  for (std::size_t i = 0; i < params.buffs.size(); ++i) {
    if (params.buffs[i].fury_cost > 0.0) {
      result.fury_buffs.push_back({params.buffs[i].name, played.buff_uptime[i],
                                   played.buff_longest_wait[i] / speed});
    }
  }
  // Last of all: a clear pays the character, and every figure above describes
  // the character entering the fight.
  if (fight.real) {
    BossOutcome outcome = FightBoss(state, fight.boss, fight.difficulty);
    result.cleared = outcome.won;
    result.clears = outcome.won ? 1 : 0;
    result.clear_seconds = outcome.seconds;
    result.left = outcome.left_at_clock;
  }
  return result;
}

// The stat line behind one row, under --detail. Everything the damage chain
// read, so a suspicious figure can be traced to its cause.
void PrintDetail(const Build& build, const Result& result) {
  // The shadow's lines are already in the damage, so they are counted too. Its
  // percentage is what one shadow line deals: a 70% shadow behind a 210% line
  // deals 147%.
  char shadow_buf[48] = "";
  if (result.mirror_pct > 0.0) {
    std::snprintf(shadow_buf, sizeof(shadow_buf), " + %d shadow @ %.0f%%",
                  result.lines, 100.0 * result.mirror_pct * result.skill_pct);
  }
  std::printf(
      "            %s %d  ATT %d  wc %.2f  mastery %.0f%%  crit %.0f%%/%.0f%%  "
      "dmg %.0f%%  FD %.0f%%  boss %.0f%%  IED %.0f%%\n"
      "            swing %.0f (%d lines @ %.0f%%%s)  final attack %.0f  "
      "unspent SP %d\n            ",
      PrimaryStatName(build.job), result.primary, result.attack,
      result.weapon_constant, 100.0 * result.mastery, 100.0 * result.crit_rate,
      100.0 * result.crit_dmg, 100.0 * result.damage_pct,
      100.0 * result.final_dmg_pct, 100.0 * result.boss_pct, 100.0 * result.ied,
      result.swing_damage, result.lines, 100.0 * result.skill_pct, shadow_buf,
      result.final_attack_damage, result.unspent_sp);
  for (const std::pair<std::string, int>& skill : result.skills) {
    std::printf("%s %d  ", skill.first.c_str(), skill.second);
  }
  if (!result.nodes.empty()) {
    std::vector<Result::NodeHeld> nodes = result.nodes;
    std::sort(nodes.begin(), nodes.end(),
              [](const Result::NodeHeld& a, const Result::NodeHeld& b) {
                return a.points > b.points;
              });
    int spent = 0;
    std::printf("\n            matrix: ");
    for (const Result::NodeHeld& node : nodes) {
      std::printf("%s %d (%dvp)  ", node.name.c_str(), node.level, node.points);
      spent += node.points;
    }
    std::printf("= %d VP", spent);
  }
  std::printf("\n            ");
  for (const std::pair<std::string, double>& share : result.shares) {
    std::printf("%s %.1f%%  ", share.first.c_str(), 100.0 * share.second);
  }
  if (!result.fury_buffs.empty()) {
    std::printf("\n            fury buffs: ");
    for (const FuryBuff& buff : result.fury_buffs) {
      std::printf("%s up %.0f%%, waited %.1fs  ", buff.name.c_str(),
                  100.0 * buff.uptime, buff.longest_wait);
    }
  }
  if (absl::GetFlag(FLAGS_endowed)) {
    const GearSpend& spend = result.spend;
    std::printf(
        "\n            spent %.2fB: scrolls %.2fB (%d slots)  stars %.2fB "
        "(%d)  cubes %.2fB (%d kept of %d)  flames "
        "%.2fB (%d Burning, %d of %d Black kept)  symbols %.2fB (%d)\n"
        "            %.2fB meso and %lld V Points left over",
        spend.meso() / 1e9, spend.scrolls / 1e9, spend.slots_filled,
        spend.stars / 1e9, spend.stars_gained, spend.cubes / 1e9,
        spend.cubes_kept, spend.cubes_bought, spend.flames / 1e9,
        spend.bought_by_flame[static_cast<int>(FlameType::kBurning)],
        spend.kept_by_flame[static_cast<int>(FlameType::kBlack)],
        spend.bought_by_flame[static_cast<int>(FlameType::kBlack)],
        spend.symbols / 1e9, spend.symbol_levels, result.meso_left / 1e9,
        static_cast<long long>(result.v_points_left));
  }
  std::printf("\n\n");
}

// Each branch against every weapon type it has mastery for. Two rows when a
// branch masters two, so the comparison that decides its weapon stays on the
// table.
const Build kBuilds[] = {
    // The 1st jobs, which only --branch asks for.
    {JOB_SWORDMAN, EQUIP_TYPE_TWO_HANDED_SWORD},
    {JOB_ARCHER, EQUIP_TYPE_BOW},
    {JOB_MAGICIAN, EQUIP_TYPE_STAFF},
    {JOB_ROGUE, EQUIP_TYPE_CLAW},
    {JOB_ROGUE, EQUIP_TYPE_DAGGER},
    {JOB_DEMON_SLAYER, EQUIP_TYPE_ONE_HANDED_AXE},
    {JOB_FIGHTER, EQUIP_TYPE_TWO_HANDED_SWORD},
    {JOB_FIGHTER, EQUIP_TYPE_TWO_HANDED_AXE},
    {JOB_PAGE, EQUIP_TYPE_TWO_HANDED_SWORD},
    {JOB_PAGE, EQUIP_TYPE_TWO_HANDED_BLUNT},
    {JOB_SPEARMAN, EQUIP_TYPE_SPEAR},
    {JOB_SPEARMAN, EQUIP_TYPE_POLEARM},
    {JOB_HUNTER, EQUIP_TYPE_BOW},
    {JOB_CROSSBOWMAN, EQUIP_TYPE_CROSSBOW},
    {JOB_ICE_LIGHTNING_WIZARD, EQUIP_TYPE_STAFF},
    {JOB_FIRE_POISON_WIZARD, EQUIP_TYPE_STAFF},
    {JOB_CLERIC, EQUIP_TYPE_STAFF},
    {JOB_ASSASSIN, EQUIP_TYPE_CLAW},
    {JOB_BANDIT, EQUIP_TYPE_DAGGER},
    {JOB_DEMON_SLAYER_II, EQUIP_TYPE_ONE_HANDED_AXE},
    {JOB_BERSERKER, EQUIP_TYPE_SPEAR},
    {JOB_BERSERKER, EQUIP_TYPE_POLEARM},
    {JOB_CRUSADER, EQUIP_TYPE_TWO_HANDED_SWORD},
    {JOB_CRUSADER, EQUIP_TYPE_TWO_HANDED_AXE},
    {JOB_WHITE_KNIGHT, EQUIP_TYPE_TWO_HANDED_SWORD},
    {JOB_WHITE_KNIGHT, EQUIP_TYPE_TWO_HANDED_BLUNT},
    {JOB_RANGER, EQUIP_TYPE_BOW},
    {JOB_SNIPER, EQUIP_TYPE_CROSSBOW},
    {JOB_ICE_LIGHTNING_MAGE, EQUIP_TYPE_STAFF},
    {JOB_FIRE_POISON_MAGE, EQUIP_TYPE_STAFF},
    {JOB_PRIEST, EQUIP_TYPE_STAFF},
    {JOB_HERMIT, EQUIP_TYPE_CLAW},
    {JOB_CHIEF_BANDIT, EQUIP_TYPE_DAGGER},
    {JOB_DEMON_SLAYER_III, EQUIP_TYPE_ONE_HANDED_AXE},
    {JOB_DARK_KNIGHT, EQUIP_TYPE_SPEAR},
    {JOB_DARK_KNIGHT, EQUIP_TYPE_POLEARM},
    {JOB_PALADIN, EQUIP_TYPE_TWO_HANDED_SWORD},
    {JOB_PALADIN, EQUIP_TYPE_ONE_HANDED_SWORD},
    {JOB_PALADIN, EQUIP_TYPE_TWO_HANDED_BLUNT},
    {JOB_HERO, EQUIP_TYPE_TWO_HANDED_SWORD},
    {JOB_HERO, EQUIP_TYPE_ONE_HANDED_SWORD},
    {JOB_HERO, EQUIP_TYPE_TWO_HANDED_AXE},
    {JOB_BOW_MASTER, EQUIP_TYPE_BOW},
    {JOB_MARKSMAN, EQUIP_TYPE_CROSSBOW},
    {JOB_ICE_LIGHTNING_ARCH_MAGE, EQUIP_TYPE_STAFF},
    {JOB_FIRE_POISON_ARCH_MAGE, EQUIP_TYPE_STAFF},
    {JOB_BISHOP, EQUIP_TYPE_STAFF},
    {JOB_NIGHT_LORD, EQUIP_TYPE_CLAW},
    {JOB_SHADOWER, EQUIP_TYPE_DAGGER},
    {JOB_DEMON_SLAYER_IV, EQUIP_TYPE_ONE_HANDED_AXE},
};

// What the table was measured against. A table read a week later is worthless
// if it doesn't say what the character was fighting.
std::string CrowdLine(const Fight& fight) {
  if (fight.real) {
    return fight.data.name() + " " + absl::GetFlag(FLAGS_fight);
  }
  char crowd[64];
  if (absl::GetFlag(FLAGS_boss)) {
    std::snprintf(crowd, sizeof(crowd), "a boss holding %d%% PDR",
                  absl::GetFlag(FLAGS_boss_pdr));
  } else {
    int enemies = absl::GetFlag(FLAGS_enemies);
    std::snprintf(crowd, sizeof(crowd), "%d mob%s of the same level", enemies,
                  enemies == 1 ? "" : "s");
  }
  return crowd;
}

// How the row was seeded, which is most of what the table means.
std::string SeedLine() {
  if (absl::GetFlag(FLAGS_endowed)) {
    char line[192];
    std::snprintf(
        line, sizeof(line),
        "the endowed character: %.1fB meso, %lld honor and %lld V Points, "
        "spent by the shopper",
        absl::GetFlag(FLAGS_meso) / 1e9,
        static_cast<long long>(absl::GetFlag(FLAGS_honor)),
        static_cast<long long>(absl::GetFlag(FLAGS_v_points)));
    return line;
  }
  if (absl::GetFlag(FLAGS_bis)) {
    return "the best-in-slot character: every upgrade at its cap, every line "
           "measured";
  }
  if (absl::GetFlag(FLAGS_max)) {
    return "the ceiling character: max gear, hyper stats, ability and V matrix";
  }
  return "all AP in the job's primary stat, every skill maxed";
}

// Result of one attempt at a real fight: the clear time, or how much of the
// boss the character's pace would have left at the time limit.
std::string ClearCell(const Result& result) {
  char cell[32];
  if (result.runs > 1) {
    std::snprintf(cell, sizeof(cell), "%d/%d won", result.clears, result.runs);
    return cell;
  }
  if (result.cleared) {
    std::snprintf(cell, sizeof(cell), "%.0fs", result.clear_seconds);
  } else {
    std::snprintf(cell, sizeof(cell), "%.0f%% left", 100.0 * result.left);
  }
  return cell;
}

// Seeds each row is played with: --seeds for --endowed, whose shopper rolls
// cubes, and one otherwise.
int SeedsPerRow() {
  return absl::GetFlag(FLAGS_endowed) ? std::max(1, absl::GetFlag(FLAGS_seeds))
                                      : 1;
}

// One row's seeds as one result: the first seed's character and detail, with
// the rate and CP averaged over every seed.
Result Fold(const std::vector<Result>& runs) {
  Result row = runs.front();
  row.runs = static_cast<int>(runs.size());
  double dps = 0.0;
  double power = 0.0;
  row.clears = 0;
  for (const Result& run : runs) {
    dps += run.dps;
    power += run.combat_power;
    row.dps_low = std::min(row.dps_low, run.dps);
    row.dps_high = std::max(row.dps_high, run.dps);
    row.clears += run.clears;
  }
  row.dps = dps / row.runs;
  row.combat_power = static_cast<int64_t>(power / row.runs);
  return row;
}

// The spread of a row's seeds around its mean, as percentages.
std::string SpreadCell(const Result& row) {
  char cell[24];
  if (row.dps <= 0.0) {
    return "-";
  }
  std::snprintf(cell, sizeof(cell), "%+.0f%%/%+.0f%%",
                100.0 * (row.dps_low / row.dps - 1.0),
                100.0 * (row.dps_high / row.dps - 1.0));
  return cell;
}

// Every row's seeds, measured across the cores and folded in table order.
std::vector<Result> MeasureRows(const Catalogs& catalogs, int level,
                                const std::vector<Build>& builds,
                                const Fight& fight) {
  int seeds = SeedsPerRow();
  std::vector<Result> runs(builds.size() * seeds);
  ParallelFor(static_cast<int>(runs.size()), [&](int i) {
    runs[i] = Measure(catalogs, level, builds[i / seeds], fight,
                      kSimSeed + static_cast<unsigned int>(i % seeds));
  });
  std::vector<Result> rows;
  for (int row = 0; row < static_cast<int>(builds.size()); ++row) {
    rows.push_back(Fold(std::vector<Result>(runs.begin() + row * seeds,
                                            runs.begin() + (row + 1) * seeds)));
  }
  return rows;
}

void Run(int level) {
  Catalogs catalogs = LoadCatalogsWithDummy(level);
  Fight fight = ChosenFight(catalogs);

  // A real fight is reported in the unit boss decisions use; the dummy stays in
  // the per-second unit the weapon table has always used.
  bool per_minute = fight.real;
  int seeds = SeedsPerRow();
  std::printf("Level %d, %s. %s is against %s over %.0fs, at 1x speed.\n",
              level, SeedLine().c_str(), per_minute ? "DPM" : "DPS",
              CrowdLine(fight).c_str(), absl::GetFlag(FLAGS_seconds));
  if (absl::GetFlag(FLAGS_endgame_ied)) {
    std::printf(
        "Every row holds %d%% ignored defence for the endgame systems not "
        "built here.\n",
        CharmIed());
  }
  if (seeds > 1) {
    std::printf(
        "The mean of %d seeds, with the slowest and fastest against it. The "
        "detail is the first seed's.\n",
        seeds);
  }
  std::printf("\n%-13s  %-22s  %7s  %12s%s  %-18s  %5s%s\n", "job", "weapon",
              "CP", per_minute ? "DPM" : "DPS",
              seeds > 1 ? "  spread     " : "", "swing", "sec",
              fight.real ? "  fight" : "");
  std::printf(
      "%s\n",
      std::string((fight.real ? 98 : 85) + (seeds > 1 ? 13 : 0), '-').c_str());
  const std::string& only = absl::GetFlag(FLAGS_branch);
  std::vector<Build> builds;
  for (const Build& build : kBuilds) {
    if (only.empty() ? StageOf(build.job) > 1
                     : build.job == ParseBranch(only)) {
      builds.push_back(build);
    }
  }
  std::vector<Result> rows = MeasureRows(catalogs, level, builds, fight);
  for (int row = 0; row < static_cast<int>(builds.size()); ++row) {
    const Build& build = builds[row];
    const Result& result = rows[row];
    // A max character that doesn't match the row measured nothing: the branch
    // holds its other weapon, and that row prints instead.
    if (Seeded() && result.combat_power == 0) {
      continue;
    }
    std::string key =
        BestOfType(catalogs, build.weapon, level, /*below_absolab=*/false);
    std::string weapon = result.weapon;
    if (weapon.empty() || weapon == "-") {
      weapon = catalogs.equips().count(key) > 0
                   ? catalogs.equips().at(key).name()
                   : "(none this level can wear)";
    }
    // A charm big enough to equalise two jobs pushes the character's CP past an
    // int's range. The figure is the game's own, so it's dropped here rather
    // than widened there.
    std::string power =
        result.combat_power > 0 ? std::to_string(result.combat_power) : "-";
    std::string spread = seeds > 1 ? "  " + SpreadCell(result) : "";
    spread.resize(seeds > 1 ? 13 : 0, ' ');
    std::printf("%-13s  %-22s  %7s  %12.1f%s  %-18s  %5.2f%s%s\n",
                BranchName(build.job).c_str(), weapon.c_str(), power.c_str(),
                result.dps * (per_minute ? 60.0 : 1.0), spread.c_str(),
                result.swing.c_str(), result.swing_seconds,
                fight.real ? "  " : "",
                fight.real ? ClearCell(result).c_str() : "");
    if (absl::GetFlag(FLAGS_detail)) {
      PrintDetail(build, result);
    }
    std::fflush(stdout);
  }
}

}  // namespace
}  // namespace ms

int main(int argc, char** argv) {
  absl::ParseCommandLine(argc, argv);
  ms::Run(absl::GetFlag(FLAGS_level));
  return 0;
}
