/* Account roster operations: keeps the unpacked active character in sync with
 * inactive CharacterSave slots and the offline-progress slot.
 */
#ifndef MS_SRC_ROSTER_H_
#define MS_SRC_ROSTER_H_

#include <string>
#include <vector>

#include "src/game_state.h"
#include "src/protos/save.pb.h"

namespace ms {

struct RosterEntry {
  int slot = 0;
  std::string name;
  std::string job;
  int level = 0;
  bool played = false;
  bool offline = false;
};

// All account characters in slot order, with the active character serialized
// back into its slot.
std::vector<CharacterSave> AllCharacters(const GameState& state);

// Sorted most recently played first, then slot order.
std::vector<RosterEntry> Roster(const GameState& state);

// Unpacks `all[slot]` (or slot 0 if out of range) into play and stamps
// last_played_unix_seconds.
void PutIntoPlay(GameState& state, const std::vector<CharacterSave>& all,
                 int slot);

// Switches to `slot` after saving the active character to its slot; false if
// already active or out of range.
bool PlayCharacter(GameState& state, int slot);

// Adds a level-1 beginner of `origin` and puts them in play without moving
// offline_slot.
void CreateCharacter(GameState& state, JobOrigin origin = JobOrigin::kExplorer);

// Removes `slot`; refuses to delete the last character. Swaps another character
// in if deleting the played slot, and moves offline_slot to them if needed.
bool DeleteCharacter(GameState& state, int slot);

void SetOfflineCharacter(GameState& state, int slot);

}  // namespace ms

#endif  // MS_SRC_ROSTER_H_
