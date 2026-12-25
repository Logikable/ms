#include "src/frontend/controller/panels.h"

namespace ms {

Panels::Panels(GameState& state, BattleAnalysis& analysis, KeyMap& keys,
               MusicDirector& music, int& focus)
    : character(state.character, state.account, focus, state.skills),
      equipped(state.character, state.account, focus),
      inventory(state.character, state.account, focus),
      menu(state, analysis, focus),
      analysis(state, analysis),
      map_select(state),
      player_inspect(state),
      mob_inspect(state),
      job_inspect(state.skills),
      all_stats(state.character, &state.account, state.account, state.skills),
      scroll(state.character, state.scrolls),
      trace_recover(state.character),
      shop(state.character, state.equips, state.items),
      multi_sell(state.character, state.account),
      box(state.character, state.equips, state.items),
      bank(state.character, state.account, state.items),
      trade(state.character, state.account),
      boss_select(state),
      character_select(state),
      legion(state),
      link_skill(state.character, state.skills),
      keybinds(keys),
      options(state.account),
      jukebox(state, music, state.account) {
  // An item card reads its wearer, not just the item: a set piece is shown with
  // its set, and which tiers are active depends on what is worn.
  inspect.UseCharacter(state.character);
  preview_inspect.UseCharacter(state.character);
  player_item.UseCharacter(player_inspect.character());
  inspect.UseSkills(state.skills);
  preview_inspect.UseSkills(state.skills);
  player_item.UseSkills(state.skills);
  equipped.UseItems(&state.items);
  inventory.UseItems(&state.items);
}

}  // namespace ms
