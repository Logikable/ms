/* Values drops in meso, the currency everything else is priced in.
 *
 * Most late-game drops sell for nothing: tokens, soul shards, symbol
 * duplicates, boss gear. Their real worth is what the character would otherwise
 * spend for the same combat power, which is the gear shopper's best power per
 * meso, inverted.
 *
 * Every case has one shape: the value of what the drop leads to, minus what
 * finishing it still costs, divided by how many drops that takes.
 */
#ifndef MS_ANALYSIS_DROP_VALUE_H_
#define MS_ANALYSIS_DROP_VALUE_H_

#include <map>
#include <string>

#include "analysis/yardstick.h"
#include "src/character/character_stats.h"
#include "src/game_state.h"
#include "src/protos/boss.pb.h"
#include "src/protos/equip.pb.h"
#include "src/protos/item.pb.h"
#include "src/protos/mob.pb.h"

namespace ms {

// What drops are measured against for the character as they are now. Computed
// once and shared by every drop, since rebuilding it per drop would scan the
// gear each time.
struct DropBasis {
  DerivedStats derived;
  // Stats from everything worn plus everything granted, before percentages are
  // applied. This is what TotalEquipStats sums, not its result.
  EquipStats worn;
  // The fight a drop is judged against, and the character's current damage
  // there. See //analysis:yardstick.
  Yardstick yard;
  double power = 0.0;
  // Damage per meso from GearShopper's best offer. Zero values every drop that
  // doesn't sell as nothing, which is what a caller without a shopper gets.
  double power_per_meso = 0.0;
  // Value of one of each token, keyed by the catalog key the shelf uses.
  // Computed once because it scans every equip the shop stocks, and rates are
  // read far more often than gear changes.
  std::map<std::string, double> tokens;
  // How many of each token that best piece costs: the drops it takes before
  // more of them buy nothing (see ClearLootPerDropRate).
  std::map<std::string, int> token_counts;
  // Value of one of each box: the best piece it opens into for this character,
  // which is worth nothing once every piece is no better than the one worn.
  // Filled only for a basis judged by tier, the one boss loot is valued on.
  std::map<std::string, double> boxes;
  // Whether a gear drop is judged against the worn piece's own base stats
  // rather than its upgraded state: a boss drop is upgraded to where the old
  // piece stood, so a new tier at no stars is not worth zero.
  bool by_tier = false;
};

DropBasis DropBasisFor(const GameState& state, double power_per_meso,
                       HeldYardstick& held, bool by_tier = false);

// Value of one copy of `proto`. A piece the character wouldn't wear (blocked by
// job or level, or no better than what's in the slot) is worth nothing, since
// wearing it is the only use of a gear drop.
double EquipDropValue(const GameState& state, const DropBasis& basis,
                      const EquipPrototype& proto);

// Value of one copy of the item under `key`: its shop price if it has one,
// otherwise the value of what it leads to. A token is worth the best piece its
// shelf sells divided by that piece's token price.
double ItemDropValue(const DropBasis& basis, const std::string& key,
                     const ItemPrototype& proto);

// What one more 100% of Item Drop Rate adds to `clears` clears of `difficulty`
// for a character already at `drop_pct`. A stackable's whole rate scales; a
// gear drop's chance does, until it is certain (see BossDropRate). Loot that is
// wanted once saturates: a piece or box is needed once and a token as often as
// its piece's price, so the value is how much sooner the need is met, which
// fades as the clears' expected copies pass it. Loot that sells never
// saturates.
double ClearLootPerDropRate(const GameState& state, const DropBasis& basis,
                            const BossDifficulty& difficulty, double drop_pct,
                            double clears);

// Value of one copy of `drop`, whether item or equip, or zero if unknown.
double DropUnitValue(const GameState& state, const DropBasis& basis,
                     const MobDrop& drop);

// Value of everything one kill of `mob` drops, before drop rate. The mob's meso
// isn't included; that channel has its own cap and is counted separately (see
// //analysis:meso_rate).
double DropsPerKill(const GameState& state, const DropBasis& basis,
                    const Mob& mob);

}  // namespace ms

#endif  // MS_ANALYSIS_DROP_VALUE_H_
