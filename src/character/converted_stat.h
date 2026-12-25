/* HEXA Converted: the score GMS players compare characters by, across jobs.
 * It is the main stat a standard character of the job, every HEXA node maxed,
 * would need to deal this character's damage to a 380% PDR boss.
 *
 * Ours is fitted to scores read by hand off MapleScouter on 2026-12-24 (KMS,
 * v273), not copied from it, and lands within about 2% of them (6% on the one
 * with almost no nodes). Display only: nothing in the game or the sims decides
 * by it.
 */
#ifndef MS_SRC_CHARACTER_CONVERTED_STAT_H_
#define MS_SRC_CHARACTER_CONVERTED_STAT_H_

#include <cstdint>
#include <map>
#include <optional>
#include <string>

#include "src/character/character.h"
#include "src/character/character_stats.h"
#include "src/character/stat_preset.h"
#include "src/combat/damage.h"
#include "src/protos/character.pb.h"
#include "src/protos/skill.pb.h"

namespace ms {

// The score of `damage`, in units of what the reference Bow Master deals (see
// kCurve). Rises with damage, and is 0 at 0.
double ConvertedScore(double damage);

// What a stat line deals in those units with every HEXA node maxed. Crit rate
// counts up to 100%, and skill final damage against the job's full book.
double ConvertedDamage(Job job, const OffenseStats& offense);

// The skill final damage ConvertedDamage takes as `job`'s own: a full 4th job
// book, no Genesis weapon. Written out, so a test holds it to the books.
double BookFinalDamage(Job job);

// How much of a HEXA node's worth it gives at `level`, from 0 to 1. `at_one`
// is the share its first level gives. The last level is worth a step of its
// own, since most nodes gain an extra effect there.
double HexaNodeProgress(double at_one, int level);

// The share of its maxed damage `job` deals with its nodes at `node_levels`, by
// name. `damage` is its ConvertedDamage: a weaker character leans on nodes a
// little more.
double HexaDamageShare(Job job, double damage,
                       const std::map<std::string, int>& node_levels);

// The character's HEXA Converted score. Like GMS's Combat Power it is always
// read against a boss, so `preset` picks only the gear. Restraint and
// Continuous Rings, cooldown reduction and buff duration aren't counted.
int64_t HexaConverted(const CharacterInstance& character,
                      const std::map<std::string, Skill>& skills,
                      Activity preset = Activity::kFarming,
                      std::optional<StatPreset> gear = std::nullopt);

}  // namespace ms

#endif  // MS_SRC_CHARACTER_CONVERTED_STAT_H_
