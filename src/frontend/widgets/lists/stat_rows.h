/* The character's stats as rows of text, in display order.
 *
 * Two screens show the same numbers: the Character panel's Stats tab and the
 * All Stats screen behind it. Both use this code so they can't disagree about a
 * stat's name or format.
 */
#ifndef MS_SRC_FRONTEND_WIDGETS_STAT_ROWS_H_
#define MS_SRC_FRONTEND_WIDGETS_STAT_ROWS_H_

#include <map>
#include <optional>
#include <string>
#include <vector>

#include "src/account.h"
#include "src/character/character.h"
#include "src/character/character_stats.h"
#include "src/character/matrix/hyper_stats.h"
#include "src/protos/skill.pb.h"

namespace ms {

// One stat as shown: its name and its formatted value. The value is a string
// because these columns mix percentages, stage names and counts. A line with
// `rule` set is the break between two groups, kept in the list so both screens
// draw it in the same place.
struct StatLine {
  std::string label;
  std::string value;
  bool rule = false;
};

// The break between the combat stats and the rows that aren't about fighting.
inline StatLine StatRule() {
  StatLine line;
  line.rule = true;
  return line;
}

// The combat stats, most important first, as the All Stats screen lists them.
// Put a new stat where it belongs in that order rather than at the end, since
// both callers drop the tail. `preset` picks which Hyper Stat allocation is
// read, and `gear` overrides which preset the worn items come from.
std::vector<StatLine> ExtraStatLines(
    const CharacterInstance& character,
    const std::map<std::string, Skill>& skills,
    Activity preset = Activity::kFarming,
    std::optional<StatPreset> gear = std::nullopt);

// The same list as the Character panel shows it, which is shorter early on:
// empty until the first advancement and without the percent rows until the
// second. The All Stats screen always shows everything. The advancement can be
// any character's on `account`. `derived` is the character at `preset`, which
// the panel has already worked out.
std::vector<StatLine> PanelExtraStatLines(
    const CharacterInstance& character, const AccountInstance& account,
    const std::map<std::string, Skill>& skills, const DerivedStats& derived,
    Activity preset);

// The four AP stats, ordered to fill the All Stats screen's left column and
// then its right, so the rows read STR/INT and DEX/LUK. A stat that gear or a
// skill has added to reads "(base+bonus) total". HP and MP are drawn as gauges.
std::vector<StatLine> MainStatLines(
    const CharacterInstance& character,
    const std::map<std::string, Skill>& skills,
    Activity preset = Activity::kFarming,
    std::optional<StatPreset> gear = std::nullopt);

// The six stats the Stats tab and the All Stats screen open a Stat Inspect
// card on, in the order the cursor visits them.
enum class InspectStat { kStr, kDex, kInt, kLuk, kAttack, kMagicAttack };
inline constexpr int kNumInspectStats = 6;

// "STR" to "LUK", "Attack" or "Magic Attack".
std::string InspectStatName(InspectStat stat);

// One stat split the way %stat sees it: `base` is what a %stat line multiplies,
// `pct` the share it adds, and `final_stat` what is added after it, so
// `total` is base, plus the share, plus final_stat. Attack has no final source,
// so its final_stat is 0 and its total is the Attack row's.
struct StatBreakdown {
  int base = 0;
  double pct = 0.0;
  int final_stat = 0;
  int total = 0;
};
StatBreakdown StatBreakdownFor(const CharacterInstance& character,
                               const std::map<std::string, Skill>& skills,
                               InspectStat stat,
                               Activity preset = Activity::kFarming,
                               std::optional<StatPreset> gear = std::nullopt);

// "Combat Power" and the number, shortened to "CP" once the number passes six
// digits so the number isn't cut. "HEXA" when HEXA Converted is what `display`
// shows.
std::string CombatPowerText(int64_t power,
                            PowerDisplay display = POWER_DISPLAY_CUSTOM_CP);

// The number `reader`'s Power Display option stands for `character`. `reader`
// is the account looking, which need not own `character`. Only our own number
// follows `preset` and `gear`: GMS CP and HEXA Converted measure bossing, so
// they always read the whole Boss loadout.
int64_t ShownCombatPower(const AccountInstance& reader,
                         const CharacterInstance& character,
                         const std::map<std::string, Skill>& skills,
                         Activity preset = Activity::kFarming,
                         std::optional<StatPreset> gear = std::nullopt);

// `character`'s number wearing gear preset `gear`, for pricing a change to
// that gear. GMS CP reads everything else from the Boss loadout, and stands in
// for HEXA Converted, which never prices a change.
int64_t CombatPowerWearing(PowerDisplay display,
                           const CharacterInstance& character,
                           const std::map<std::string, Skill>& skills,
                           StatPreset gear);

}  // namespace ms

#endif  // MS_SRC_FRONTEND_WIDGETS_STAT_ROWS_H_
