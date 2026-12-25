/* Gears a character the way a player does, and measures the attacks that choice
 * depends on. A player tries the weapons their job can hold and keeps the one
 * that hits hardest, so this file has no list of jobs.
 */
#ifndef MS_ANALYSIS_SIM_GEAR_H_
#define MS_ANALYSIS_SIM_GEAR_H_

#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "src/character/character.h"
#include "src/character/stat_preset.h"
#include "src/game_state.h"
#include "src/item/equip_instance.h"
#include "src/protos/equip.pb.h"
#include "src/protos/map.pb.h"
#include "src/protos/scroll.pb.h"

namespace ms {

// The first of `proto`'s token prices the character can pay, or null when
// they can pay none of them.
const TokenPrice* PayablePrice(const GameState& state,
                               const EquipPrototype& proto);

// Non-trace copies of `name` in `inventory`.
int CountEquipsIn(const InventoryInstance& inventory, const std::string& name);

// Non-trace copies of `name` in the character's bag and the account bank.
int CountEquipsOwned(const GameState& state, const std::string& name);

// Non-shop copies of `proto` available without spending meso: bag, bank, boxes
// that hold `proto`, and copies payable with held tokens.
int AvailableCopies(const GameState& state, const EquipPrototype& proto);

// Field-wise sum and difference of EquipStats (SubtractEquipStats covers the
// flat fields added by stars, scrolls, and symbols).
EquipStats AddEquipStats(const EquipStats& a, const EquipStats& b);
EquipStats SubtractEquipStats(const EquipStats& a, const EquipStats& b);

// The gear boss fights wear and the gear farming wears: the autoswap slots,
// which the sims always run with. Boss fights read the second preset, whose own
// pieces override the first; farming reads the first. Only accessories ever
// differ, since only they roll %meso and %drop.
inline constexpr StatPreset kBossGear = StatPreset::kSecond;
inline constexpr StatPreset kFarmGear = StatPreset::kFirst;
// The gear boss loot rolls at. With no pieces of its own it is the farm gear.
inline constexpr StatPreset kDropGear = kDropPreset;

// Name of the character's weapon, or "-" if empty-handed.
std::string HeldWeaponName(const CharacterInstance& character);

// Equips the bag's copy of `name` if the character can wear it. Found by name
// rather than index because equipping reorders the bag: the displaced item goes
// back into it.
bool EquipByName(CharacterInstance& character, const std::string& name);

// Buys and wears the best gear the character can use: the weapon, its
// ammunition, the branch's off-hand, and the shop's accessories from both
// shelves. The weapon is re-measured each time, since the answer changes as the
// book fills. `budget` weighs price against the character's meso.
void Outfit(GameState& state, bool budget,
            EquipType settled = EQUIP_TYPE_UNSPECIFIED);

// The weapon type the character would settle on with their whole book bought,
// measured on a copy. Spending the book point by point can't settle it: every
// point goes to skills for the weapon in hand, so a Paladin who picks up a
// polearm never buys Blast.
EquipType SettledWeaponType(GameState& state, bool budget);

// Whether the character has reached the map that gives out `proto`. One symbol
// waits at each Arcane River area. True for anything that isn't a symbol.
bool ReachedSymbolArea(const CharacterInstance& character,
                       const EquipPrototype& proto);

// Unlocked Arcane Symbol slots above the highest Arcane Symbol the character
// already owns (worn or in bag), ordered highest slot first. ClaimableSymbols
// grants dailies up to HighestSymbolOwned, so owning the highest unlocked area
// unlocks every area at or below it.
std::vector<EquipSlot> MissingArcaneSymbolSlots(const GameState& state);

// Whether any mob spawned on `map_data` drops an equip belonging to one of
// `slots`.
bool MapDropsAnySymbolSlot(const GameState& state, const MapData& map_data,
                           const std::vector<EquipSlot>& slots);

// Feeds each worn Arcane Symbol the spare copies in the bag, and returns how
// many it absorbed. Runs at every look, since an unabsorbed spare holds a bag
// row for good.
int CollectSymbols(CharacterInstance& character);

// Wears the best item for every slot the shop doesn't stock, as a player who
// had cleared everything would. `skip` names catalog keys to leave off, for a
// sim asking whether a fight can be won without the gear only that fight drops.
void OutfitDrops(GameState& state, const std::set<std::string>& skip = {});

// Wears the best items from the bag in the slots the shop doesn't stock, all
// but Special Skill Rings (see WearSkillRings). A
// piece goes on when its slot is empty or it outranks what is there, so a
// second copy never replaces a first that has scrolls and stars.
//
// Once gear presets open, a better accessory goes on for boss fights only and
// the one it replaces stays on for farming: a piece a meso line can be cubed
// onto without costing a boss any damage.
void WearBestFromBag(CharacterInstance& character, bool empty_only = false);

// Whether farming could have its own piece in `slot` but still wears the one
// boss fights do.
bool SharesFarmPiece(const CharacterInstance& character, EquipSlot slot);

// Gives farming its own copy of the piece both presets wear in `slot`: a bag
// copy goes on for farming, and the worn piece becomes the Boss preset's own
// with its stars and scrolls. Returns the slot farming wears the copy in, which
// for a ring can differ from `slot`, or EQUIP_SLOT_UNSPECIFIED when the slot
// isn't shared or the bag holds no copy.
EquipSlot SplitFarmPiece(CharacterInstance& character, EquipSlot slot);

// Maxes out everything worn: the best-measuring scroll in every slot, and stars
// to the item's maximum. Nothing is rolled or paid for.
//
// `star_cap` stops every item below its own maximum, where a player would stop:
// past 15 stars an attempt can destroy the item.
void FullyUpgrade(GameState& state, int star_cap = kMaxStarForce);

// The scroll each slot of the boss gear should use: the one that measures best
// when applied to every slot, among those with at least `success_rate` success.
// Restores the character, so it wears and buys nothing.
std::map<EquipSlot, const Scroll*> ChooseScrolls(GameState& state,
                                                 int success_rate);

// Opens every box in the bag for what helps most, as a player would: from a
// token box, the piece not yet owned in the slot it raises most (a weapon only
// of the type in hand); from a pick box, the piece richest in the main stat;
// from a ring box, the ring held at the lower level, Continuous on a tie since
// it has a slot of its own. A box with nothing left to give stays shut. Returns
// how many were opened.
int OpenBoxes(GameState& state);

// Polishes Special Skill Rings with every grindstone held, one stone an
// attempt as the game allows. A worn ring goes first, then the bag's. Stops
// when meso runs short. Returns how many rings moved up a level.
int PolishRings(GameState& state);

// Spends Exceptional Hammers on the worn pieces that take them, boss gear
// first, one hammer an attempt: a second doubles both chance and price, so
// it saves nothing. Stops when meso runs short. Returns the stages won.
int UseExceptionalHammers(GameState& state);

// Wears the best Special Skill Rings held. The best Continuous Ring goes in its
// slot. The best Ring of Restraint goes on for boss fights in place of the ring
// it beats by most, judged by `power`, since Combat Power leaves out its buff;
// `memo` holds the rings last judged, so the same question isn't measured
// again.
void WearSkillRings(GameState& state,
                    const std::function<double(GameState&)>& power,
                    std::string* memo);

// Whether `scroll`, one a boss drops, goes on `proto` and raises the attack
// `job` hits with. One raising only the other attack does the job no good.
bool DroppedScrollFits(const Scroll& scroll, const EquipPrototype& proto,
                       Job job);

// Spends the scrolls bosses drop on open upgrade slots of what boss fights
// wear, the biggest first. Returns how many were used.
int UseDroppedScrolls(GameState& state);

}  // namespace ms

#endif  // MS_ANALYSIS_SIM_GEAR_H_
