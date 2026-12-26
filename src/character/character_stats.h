/* Combines AP stats, worn equipment, and learned passive skills into the
 * derived totals carried into play.
 */
#ifndef MS_SRC_CHARACTER_CHARACTER_STATS_H_
#define MS_SRC_CHARACTER_CHARACTER_STATS_H_

#include <array>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "absl/types/span.h"
#include "src/character/character.h"
#include "src/character/matrix/hyper_stats.h"
#include "src/combat/damage.h"
#include "src/item/upgrade/potential.h"
#include "src/protos/equip.pb.h"
#include "src/protos/skill.pb.h"
#include "src/skill_catalog.h"

namespace ms {

// One Final Attack (or thrown-meso) source carried by the character.
struct FinalAttackSource {
  double chance = 0.0;
  double damage_pct = 0.0;
  int lines = 1;
  // UNSPECIFIED means all swings.
  SkillTag required_tag = SKILL_TAG_UNSPECIFIED;
  // True if rolled per line instead of per enemy hit.
  bool per_line = false;
  double boss_pct = 0.0;
  double ied = 0.0;
  // Plain % damage bonus; skill-multiplier points go to damage_pct instead.
  double damage_bonus_pct = 0.0;
  // Triggering skill for boost lookup; empty if unowned.
  std::string skill_name;
  // Skill name credited in damage breakdowns.
  std::string credit;
  // Percentage points added per hit against non-bosses.
  double normal_skill_pct = 0.0;
  double crit_rate = 0.0;
  double final_dmg_pct = 0.0;
  // True if the owning skill also swings, so skill_pct boosts apply there
  // instead of counting twice here.
  bool owner_swings = false;
  // Enemies hit on a single roll, or 0 to follow the swing onto each enemy.
  int max_enemies = 0;
  bool follows_own_clock = false;
  // Extra strike every `extra_every`th landing; 0 for none.
  int extra_every = 0;
  double extra_pct = 0.0;
  int extra_lines = 1;
  int extra_max_enemies = 1;
  std::string extra_credit;
};

struct CharacterDot {
  Dot dot;
  int level = 1;
  std::string skill_name;
};

struct SwingProc {
  double chance = 0.0;
  // Share of the enemy's swing damage added on proc.
  double damage_pct = 0.0;
  double hp_recover_pct = 0.0;
};

// Cap of 0 means no freeze stacks.
struct FreezeStacks {
  double crit_dmg_per_stack = 0.0;
  double final_dmg_pct_per_stack = 0.0;
  double ied_pct_per_stack = 0.0;
  int cap = 0;
  int matt_per_stack = 0;
};

struct StunLift {
  SkillTag lifted_tag = SKILL_TAG_UNSPECIFIED;
  // A skill never benefits from its own stun.
  std::string from_skill;
};

struct MarkLift {
  SkillTag lifted_tag = SKILL_TAG_UNSPECIFIED;
};

struct EnemyCondition {
  double final_dmg_pct_when_afflicted = 0.0;
  double final_dmg_pct_per_dot = 0.0;
  int dot_count_cap = 0;
};

struct Scar {
  double chance = 0.0;
  double seconds = 0.0;
  double final_dmg_pct = 0.0;
  double enemy_attack_pct = 0.0;
};

struct RegenPulse {
  double pct = 0.0;
  int hp = 0;
  double interval_seconds = 0.0;
};

// pct == 0 means none.
struct EmergencyHeal {
  double pct = 0.0;
  double seconds = 0.0;
  double threshold = 0.0;
  double cooldown_seconds = 0.0;
};

struct DerivedStats {
  Activity activity = Activity::kFarming;
  // Stored so downstream calls use the same gear preset even when overridden.
  StatPreset gear = StatPreset::kFirst;
  int max_hp = 0;
  int max_mp = 0;
  // DEF from stats alone (1.5/STR, 0.4/DEX and LUK).
  int base_def = 0;
  int def = 0;
  // Multiplicative incoming damage reduction (includes Magic Guard).
  double damage_taken_pct = 0.0;
  // Multiplicative miss chance.
  double dodge_chance = 0.0;
  // Additive share removed from enemy attack, capped at 1.
  double enemy_attack_pct = 0.0;
  bool enemy_attack_reaches_boss = false;
  double damage_reflect_pct = 0.0;
  double crit_rate = 0.0;
  double crit_dmg = 0.0;
  // Folded into crit_dmg once crit_rate is final.
  double crit_dmg_per_crit_rate = 0.0;
  double hp_recover_pct = 0.0;
  // 0 means no passive revival.
  double revive_cooldown_seconds = 0.0;
  EmergencyHeal emergency_heal;
  double exp_pct = 0.0;
  std::vector<RegenPulse> regen_pulses;
  // Grants nothing in combat today; displayed on the stats page only.
  double status_resistance = 0.0;
  double elemental_resistance = 0.0;
  double damage_pct = 0.0;
  double final_dmg_pct = 0.0;
  double mirror_line_pct = 0.0;
  int bonus_attack_lines = 0;
  // Non-equipment %meso; read combined total through MesoBonus.
  double meso_pct = 0.0;
  // Equipment %meso, subject to kEquipMesoSoftCap.
  double equip_meso_pct = 0.0;
  double meso_final_mult = 1.0;
  double item_drop_pct = 0.0;
  double buff_duration_pct = 0.0;
  double boss_pct = 0.0;
  double normal_pct = 0.0;
  double ied = 0.0;
  double ier = 0.0;
  double mastery = 0.0;
  std::vector<FinalAttackSource> final_attacks;
  std::vector<CharacterDot> dots;
  std::vector<SwingProc> procs;
  FreezeStacks freeze;
  StunLift stun_lift;
  MarkLift mark_lift;
  Scar scar;
  EnemyCondition condition;
  int attack_speed_bonus = 0;
  int uncapped_attack_speed_bonus = 0;
  std::map<std::string, SkillBonus> skill_bonus;
  double attack_pct = 0.0;
  double magic_attack_pct = 0.0;
  double cooldown_reduction_seconds = 0.0;
  // Left at 1 by DerivedStatsFor; set by ComputeCombatParams for the map.
  double force_damage_factor = 1.0;
  double force_taken_factor = 1.0;
  EquipStats skill_stats;
  // Subset of skill_stats from potentials, for pricing replacements.
  EquipStats potential_stats;
  // STR/DEX/INT/LUK %stat breakdown: scaled base, % share, and granted amount.
  std::array<int, 4> stat_base{};
  std::array<double, 4> stat_share{};
  std::array<int, 4> stat_from_pct{};
  // stat_base excluding worn potentials' own flat lines.
  std::array<int, 4> stat_pile{};
};

inline constexpr double kEquipMesoSoftCap = 1.00;
inline constexpr double kMesoHardCap = 3.00;

double MesoBonus(const DerivedStats& derived);

// Farming-only skills are barred from bosses; Origin/Ascent from farming.
bool BarredFrom(const Skill& skill, Activity activity);

bool SkillGearMet(const CharacterInstance& character, const Skill& skill,
                  Activity activity = Activity::kFarming);

inline constexpr int kLevelsPastMasterLevel = 2;

// Granted levels from own book, or from `allies` if character has none.
int BonusSkillLevels(const CharacterInstance& character,
                     const SkillCatalog& skills,
                     absl::Span<const CharacterInstance> allies = {});
int BonusSkillLevels(const CharacterInstance& character,
                     const std::map<std::string, Skill>& skills,
                     absl::Span<const CharacterInstance> allies = {});

// `learned + bonus` capped at master level (+kLevelsPastMasterLevel if
// exceeds_master_level). Unlearned, granting, hyper, V/HEXA, and beginner
// skills get no bonus.
int LevelWithBonus(const Skill& skill, int learned, int bonus);

int EffectiveSkillLevel(const CharacterInstance& character, const Skill& skill,
                        int bonus, Activity activity = Activity::kFarming);

// Partition an attack's SkillEffect into character-wide vs swing-only levers.
SkillEffect WithoutSwingLevers(const SkillEffect& effect);
SkillEffect SwingLeversOf(const SkillEffect& effect);

// Skills inactivated by superseding skills or an off toggle form.
// Exclusive groups are handled per-lever in DerivedStatsFor, not here.
std::set<std::string> DormantSkillNames(
    const CharacterInstance& character, const SkillCatalog& skills, int bonus,
    Activity activity = Activity::kFarming);
std::set<std::string> DormantSkillNames(
    const CharacterInstance& character,
    const std::map<std::string, Skill>& skills, int bonus,
    Activity activity = Activity::kFarming);

std::vector<const Skill*> BuffSkillsFor(
    const CharacterInstance& character, const SkillCatalog& skills,
    Activity activity = Activity::kFarming);
std::vector<const Skill*> BuffSkillsFor(
    const CharacterInstance& character,
    const std::map<std::string, Skill>& skills,
    Activity activity = Activity::kFarming);

struct AllyGrant {
  const Skill* skill = nullptr;
  int level = 0;
  const CharacterInstance* caster = nullptr;
};

double BuffDurationPctFor(const CharacterInstance& character,
                          const SkillCatalog& skills);
double BuffDurationPctFor(const CharacterInstance& character,
                          const std::map<std::string, Skill>& skills);

std::vector<AllyGrant> AllyBuffsFor(const CharacterInstance& character,
                                    const SkillCatalog& skills,
                                    absl::Span<const CharacterInstance> allies);
std::vector<AllyGrant> AllyBuffsFor(const CharacterInstance& character,
                                    const std::map<std::string, Skill>& skills,
                                    absl::Span<const CharacterInstance> allies);

struct BuffUp {
  const Skill* skill = nullptr;
  // Null/0 for self buffs; non-null reads ally_base at caster_level.
  const CharacterInstance* caster = nullptr;
  int caster_level = 0;
  int caster_int = 0;
  int party_size = 0;
  bool opening = false;
};

// Symbols + Hyper Stat + held skills granting SkillEffect.arcane_force.
int OwnedArcaneForce(const CharacterInstance& character,
                     const SkillCatalog& skills,
                     Activity activity = Activity::kFarming);
int OwnedArcaneForce(const CharacterInstance& character,
                     const std::map<std::string, Skill>& skills,
                     Activity activity = Activity::kFarming);

int TotalIntFor(const CharacterInstance& character, const SkillCatalog& skills);
int TotalIntFor(const CharacterInstance& character,
                const std::map<std::string, Skill>& skills);

// Ally party grants skip skills the character already has (unless
// ally_effect_stacks) and skills superseded by any ally. `gear` overrides the
// gear preset chosen by `preset`.
DerivedStats DerivedStatsFor(const CharacterInstance& character,
                             const SkillCatalog& skills,
                             absl::Span<const BuffUp> buffs_up = {},
                             absl::Span<const CharacterInstance> allies = {},
                             Activity preset = Activity::kFarming,
                             std::optional<StatPreset> gear = std::nullopt);
DerivedStats DerivedStatsFor(const CharacterInstance& character,
                             const std::map<std::string, Skill>& skills,
                             absl::Span<const BuffUp> buffs_up = {},
                             absl::Span<const CharacterInstance> allies = {},
                             Activity preset = Activity::kFarming,
                             std::optional<StatPreset> gear = std::nullopt);

// Precomputes the buff-independent portion of DerivedStatsFor. `character`,
// `skills`, and `allies` must outlive it unchanged.
class DerivedBasis {
 public:
  DerivedBasis(const CharacterInstance& character, const SkillCatalog& skills,
               absl::Span<const CharacterInstance> allies = {},
               Activity preset = Activity::kFarming,
               std::optional<StatPreset> gear = std::nullopt);
  DerivedBasis(const CharacterInstance& character,
               const std::map<std::string, Skill>& skills,
               absl::Span<const CharacterInstance> allies = {},
               Activity preset = Activity::kFarming,
               std::optional<StatPreset> gear = std::nullopt);
  ~DerivedBasis();
  DerivedBasis(const DerivedBasis&) = delete;
  DerivedBasis& operator=(const DerivedBasis&) = delete;

  DerivedStats With(absl::Span<const BuffUp> buffs_up) const;

 private:
  struct Held;
  std::unique_ptr<Held> held_;
};

// Precomputes the unbuffed skill-book, set-bonus, familiar, and Legion-roster
// portions of CharacterOffense. `character` and `skills` must outlive it with
// those inputs unchanged; live worn gear totals, Legion points, Hyper Stats,
// HEXA Stats, Inner Ability, and consumables are re-read on each Offense()
// call.
class OffenseBasis {
 public:
  OffenseBasis(const CharacterInstance& character, const SkillCatalog& skills,
               Activity preset = Activity::kFarming,
               std::optional<StatPreset> gear = std::nullopt);
  OffenseBasis(const CharacterInstance& character,
               const std::map<std::string, Skill>& skills,
               Activity preset = Activity::kFarming,
               std::optional<StatPreset> gear = std::nullopt);
  ~OffenseBasis();
  OffenseBasis(const OffenseBasis&) = delete;
  OffenseBasis& operator=(const OffenseBasis&) = delete;

  OffenseStats Offense() const;

 private:
  struct Held;
  std::unique_ptr<Held> held_;
};

// Boss damage from maxed Sacred Symbols naming `boss` (data file stem).
double SymbolBossDamagePct(const CharacterInstance& character,
                           const std::string& boss, StatPreset gear);

PassiveOffense PassiveOffenseFor(const DerivedStats& derived);
// Carries only `attack`'s skill_bonus entry (or none if null).
PassiveOffense PassiveOffenseFor(const DerivedStats& derived,
                                 const Skill* attack);

// Worn gear stats plus passive grants, with %ATT/%MATT applied.
EquipStats TotalEquipStats(const CharacterInstance& character,
                           const DerivedStats& derived);

// Flat stats `totals` would grant (including %stat), with optional `worn_extra`
// added to the scaled pile.
EquipStats PotentialStatGrant(const CharacterInstance& character,
                              const DerivedStats& derived,
                              const PotentialTotals& totals,
                              const EquipStats& worn_extra = EquipStats());

OffenseStats CharacterOffense(const CharacterInstance& character,
                              const SkillCatalog& skills,
                              Activity preset = Activity::kFarming,
                              std::optional<StatPreset> gear = std::nullopt);
OffenseStats CharacterOffense(const CharacterInstance& character,
                              const std::map<std::string, Skill>& skills,
                              Activity preset = Activity::kFarming,
                              std::optional<StatPreset> gear = std::nullopt);

int64_t CharacterCombatPower(const CharacterInstance& character,
                             const SkillCatalog& skills,
                             Activity preset = Activity::kFarming,
                             std::optional<StatPreset> gear = std::nullopt);
int64_t CharacterCombatPower(const CharacterInstance& character,
                             const std::map<std::string, Skill>& skills,
                             Activity preset = Activity::kFarming,
                             std::optional<StatPreset> gear = std::nullopt);

// GMS Combat Power terms: Blessing of the Fairy only, no familiars/consumables,
// weapon normalized to the bow of its level.
OffenseStats GmsCharacterOffense(const CharacterInstance& character,
                                 const SkillCatalog& skills,
                                 Activity preset = Activity::kFarming,
                                 std::optional<StatPreset> gear = std::nullopt);
OffenseStats GmsCharacterOffense(const CharacterInstance& character,
                                 const std::map<std::string, Skill>& skills,
                                 Activity preset = Activity::kFarming,
                                 std::optional<StatPreset> gear = std::nullopt);

// `preset` picks only the gear; boss damage always counts.
int64_t GmsCharacterCombatPower(const CharacterInstance& character,
                                const SkillCatalog& skills,
                                Activity preset = Activity::kFarming,
                                std::optional<StatPreset> gear = std::nullopt);
int64_t GmsCharacterCombatPower(const CharacterInstance& character,
                                const std::map<std::string, Skill>& skills,
                                Activity preset = Activity::kFarming,
                                std::optional<StatPreset> gear = std::nullopt);

}  // namespace ms

#endif  // MS_SRC_CHARACTER_CHARACTER_STATS_H_
