#include "src/character/job_advancement.h"

#include <map>
#include <memory>
#include <string>
#include <vector>

#include "src/game_state.h"
#include "src/item/equip_instance.h"
#include "src/protos/character.pb.h"
#include "src/protos/equip.pb.h"

namespace ms {

void PerformJobAdvancement(GameState& state, Job job) {
  state.character.AdvanceJob(job);
  // Only the first advancement resets the stats, since it is the only one that
  // changes what the character is for. A 2nd job keeps raising the same stat,
  // so a reset there would hand the player AP to put straight back where it
  // was.
  if (state.character.proto().job_stage() == 1) {
    state.character.ResetStatsForJob(job);
  }
  for (const std::string& name : StarterEquipsFor(job)) {
    std::map<std::string, EquipPrototype>::const_iterator it =
        state.catalogs.equips().find(name);
    if (it == state.catalogs.equips().end()) {
      continue;  // job_advancement_test pins the catalog against this list
    }
    state.character.PickUp(std::make_unique<EquipInstance>(it->second));
  }
}

}  // namespace ms
