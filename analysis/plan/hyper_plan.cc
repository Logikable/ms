#include "analysis/plan/hyper_plan.h"

#include "src/character/character.h"
#include "src/character/matrix/hyper_plan.h"
#include "src/character/stat_preset.h"
#include "src/game_state.h"
#include "src/protos/character.pb.h"

namespace ms {

HyperWorth MeasureHyperWorth(GameState& state, StatPreset preset,
                             const MeasuredHyperRate& rate) {
  // Use ToProto, not proto(). The live containers hold the character's items,
  // and the backing message has none of them.
  Character before = state.character.ToProto();
  HyperWorth worth = MeasureHyperWorth(
      state.character, preset,
      [&state, &rate](CharacterInstance&) { return rate(state); });
  state.character.RestoreFromIndexed(before, state.catalogs.equips_by_name(), state.catalogs.items_by_name());
  return worth;
}

int SpendHyperStats(GameState& state, StatPreset preset,
                    const HyperWorth& worth) {
  return SpendHyperStats(state.character, preset, worth);
}

}  // namespace ms
