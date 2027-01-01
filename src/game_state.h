/* GameState holds runtime game state: static catalogs, RNG, active character,
 * account, and inactive roster slots. Non-copyable because CharacterInstance
 * holds a reference to rng.
 */
#ifndef MS_SRC_GAME_STATE_H_
#define MS_SRC_GAME_STATE_H_

#include <cstdint>
#include <ctime>
#include <functional>
#include <limits>
#include <map>
#include <optional>
#include <random>
#include <string>
#include <vector>

#include "src/account.h"
#include "src/catalogs.h"
#include "src/character/character.h"
#include "src/protos/achievement.pb.h"
#include "src/protos/bis.pb.h"
#include "src/protos/boss.pb.h"
#include "src/protos/boss_options.pb.h"
#include "src/protos/equip.pb.h"
#include "src/protos/equip_set.pb.h"
#include "src/protos/item.pb.h"
#include "src/protos/map.pb.h"
#include "src/protos/mob.pb.h"
#include "src/protos/save.pb.h"
#include "src/protos/scroll.pb.h"
#include "src/protos/skill.pb.h"

namespace ms {

// Starting and death-return town key in GameState::maps.
inline constexpr char kHomeMap[] = "maple_island";

// Defeated-boss key and unlock level for Liberation.
inline constexpr char kLiberationKey[] = "liberation";
inline constexpr int kLiberationLevel = 255;

enum class GameMode {
  kPlay,
  kTest,
  kMax,
  kBis,
};

struct GameState;

// DPS objective used by kBis to rank choices (higher is better).
using BisRate = std::function<double(GameState&)>;

// Uniform upgrade settings for seeded gear; all unset leaves drops unupgraded.
struct GearSetup {
  bool scrolled = false;
  // Capped per item's max_stars; requires `scrolled` on items with slots.
  int stars = 0;
  // Overrides `stars` for the weapon when > 0.
  int weapon_stars = 0;
  // Earliest OwnedFromLevel at which boss-dropped scrolls fill slots.
  int dropped_scrolls_from = 0;
  bool dropped_weapon_scrolls = true;
};

// How kTest handles the current job stage's skill book (earlier books are
// always maxed).
enum class TestSkills {
  kZero,
  kMax,
};

// Default workbench advancement when --job is omitted.
inline constexpr JobAdvancement kTestAdvancement =
    JOB_ADVANCEMENT_BOW_MASTER_VI;

// Startup seeding options; kPlay ignores everything except `autoswap_presets`.
struct TestOptions {
  JobAdvancement job = JOB_ADVANCEMENT_UNSPECIFIED;
  int level = 0;
  GearSetup equips;
  TestSkills skills = TestSkills::kZero;
  bool autoswap_presets = false;
  // When false, kMax builds lightweight alts (job/level only) for sims.
  bool playable_roster = true;
  // Unset falls back to BisSwingRate.
  BisRate bis_rate;
  // Precomputed builds (data/bis); uncovered job/level pairs are searched.
  std::vector<BisTable> bis_tables;
};

struct GameState {
  explicit GameState(Catalogs catalogs, GameMode mode = GameMode::kPlay,
                     TestOptions test = {},
                     std::optional<unsigned int> seed = std::nullopt);
  // Missing catalog entries are skipped so minimal test catalogs work.
  GameState(std::map<std::string, EquipPrototype> equips,
            std::map<std::string, Scroll> scrolls,
            std::map<std::string, ItemPrototype> items,
            std::map<std::string, Mob> mobs,
            std::map<std::string, MapData> maps,
            std::map<std::string, Skill> skills = {},
            GameMode mode = GameMode::kPlay, TestOptions test = {},
            std::optional<unsigned int> seed = std::nullopt,
            std::map<std::string, EquipSet> sets = {},
            std::map<std::string, Boss> bosses = {});
  GameState(const GameState&) = delete;
  GameState& operator=(const GameState&) = delete;

  Catalogs catalogs;

  // Per-map copy-on-write catalog updaters (used by tests and one-off sims).
  void UpdateEquips(std::map<std::string, EquipPrototype> equips);
  void UpdateScrolls(std::map<std::string, Scroll> scrolls);
  void UpdateItems(std::map<std::string, ItemPrototype> items);
  void UpdateMobs(std::map<std::string, Mob> mobs);
  void UpdateMaps(std::map<std::string, MapData> maps);
  void UpdateSkills(std::map<std::string, Skill> skills);
  void UpdateEquipSets(std::map<std::string, EquipSet> equip_sets);
  void UpdateBosses(std::map<std::string, Boss> bosses);

  template <typename Fn>
  void MutateEquips(Fn&& fn) {
    std::map<std::string, EquipPrototype> copy = catalogs.equips();
    fn(copy);
    UpdateEquips(std::move(copy));
  }
  template <typename Fn>
  void MutateScrolls(Fn&& fn) {
    std::map<std::string, Scroll> copy = catalogs.scrolls();
    fn(copy);
    UpdateScrolls(std::move(copy));
  }
  template <typename Fn>
  void MutateItems(Fn&& fn) {
    std::map<std::string, ItemPrototype> copy = catalogs.items();
    fn(copy);
    UpdateItems(std::move(copy));
  }
  template <typename Fn>
  void MutateMobs(Fn&& fn) {
    std::map<std::string, Mob> copy = catalogs.mobs();
    fn(copy);
    UpdateMobs(std::move(copy));
  }
  template <typename Fn>
  void MutateMaps(Fn&& fn) {
    std::map<std::string, MapData> copy = catalogs.maps();
    fn(copy);
    UpdateMaps(std::move(copy));
  }
  template <typename Fn>
  void MutateSkills(Fn&& fn) {
    std::map<std::string, Skill> copy = catalogs.skills();
    fn(copy);
    UpdateSkills(std::move(copy));
  }
  template <typename Fn>
  void MutateEquipSets(Fn&& fn) {
    std::map<std::string, EquipSet> copy = catalogs.equip_sets();
    fn(copy);
    UpdateEquipSets(std::move(copy));
  }
  template <typename Fn>
  void MutateBosses(Fn&& fn) {
    std::map<std::string, Boss> copy = catalogs.bosses();
    fn(copy);
    UpdateBosses(std::move(copy));
  }

  std::mt19937 rng;

  // Copies account-derived state (autoswap, max level, Noblesse, links, Legion)
  // onto `character` for stat reads.
  void MirrorAccount();

  // Mirrors account state onto an off-play character; `theirs` is its index in
  // `roster`, or -1 if absent.
  void MirrorAccountOnto(CharacterInstance& into,
                         const std::vector<CharacterSave>& roster,
                         int theirs) const;

  CharacterInstance character;
  AccountInstance account;

  int played_slot = 0;
  std::vector<CharacterSave> inactive_characters;

  // Slot that opens on launch and earns offline progress.
  int offline_slot = 0;

  int exp_multiplier = 1;
  // Key into `maps`; empty means none.
  std::string current_map;

  // Session-only boss options (unsaved `practice`); read via FightOptions().
  BossOptions boss_options;
  // `boss_options` merged with account.void_boss_drops().
  BossOptions FightOptions() const;

  // Unix timestamps in seconds; last_seen == 0 means never saved.
  int64_t last_played_unix_seconds;
  int64_t created_unix_seconds;
  int64_t last_seen_unix_seconds = 0;
  double playtime_seconds = 0.0;

  // Cached from the last CheckAchievements; not saved.
  std::map<Achievement, int64_t> achievement_progress;

  // Active party members during a party boss fight; empty outside fights.
  std::vector<CharacterInstance> party;
};

// Resets `state.character` to a level-1 beginner of `origin` on Maple Island;
// overwrites the active character in place.
void SeedNewCharacter(GameState& state,
                      JobOrigin origin = JobOrigin::kExplorer);

// Grants combat EXP, Burning levels, and level rewards.
void AwardExp(GameState& state, int64_t amount);

// Grants honor and catalog level rewards (e.g. symbols) across the level range.
void GrantLevelRewards(GameState& state, int from_level, int to_level);

// Earliest level `proto` can be owned (boss/token gear waits for the boss that
// pays for it); kNeverOwned if no source exists.
constexpr int kNeverOwned = std::numeric_limits<int>::max();
int OwnedFromLevel(const EquipPrototype& proto);

}  // namespace ms

#endif  // MS_SRC_GAME_STATE_H_
