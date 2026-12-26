#include "analysis/plan/hyper_plan.h"

#include "src/character/character.h"
#include "src/character/matrix/hyper_plan.h"
#include "src/character/stat_preset.h"
#include "src/game_state.h"

namespace ms {

HyperWorth MeasureHyperWorth(GameState& state, StatPreset preset,
                             const MeasuredHyperRate& rate) {
  const CharacterInstance before = state.character.Snapshot();
  HyperWorth worth = MeasureHyperWorth(
      state.character, preset,
      [&state, &rate](CharacterInstance&) { return rate(state); });
  state.character.Restore(before);
  return worth;
}

int SpendHyperStats(GameState& state, StatPreset preset,
                    const HyperWorth& worth) {
  return SpendHyperStats(state.character, preset, worth);
}

}  // namespace ms
