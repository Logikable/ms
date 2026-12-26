#include "src/frontend/controller/panels.h"

namespace ms {

Panels::Panels(GameState& state, BattleAnalysis& analysis, KeyMap& keys,
               MusicDirector& music, int& focus)
    : character(state.character, state.account, focus,
                state.catalogs.skill_catalog()),
      equipped(state.character, state.account, focus),
      inventory(state.character, state.account, focus),
      menu(state, analysis, focus),
      analysis(state, analysis),
      map_select(state),
      player_inspect(state),
      mob_inspect(state),
      job_inspect(state.catalogs.skills()),
      all_stats(state.character, &state.account, state.account,
                state.catalogs.skill_catalog()),
      scroll(state.character, state.catalogs.scrolls()),
      trace_recover(state.character),
      shop(state.character, state.catalogs.equips(), state.catalogs.items()),
      multi_sell(state.character, state.account),
      box(state.character, state.catalogs.equips(), state.catalogs.items()),
      bank(state.character, state.account, state.catalogs.items()),
      trade(state.character, state.account),
      boss_select(state),
      character_select(state),
      legion(state),
      link_skill(state.character, state.catalogs.skill_catalog()),
      keybinds(keys),
      options(state.account),
      jukebox(state, music, state.account) {
  // An item card reads its wearer, not just the item: a set piece is shown with
  // its set, and which tiers are active depends on what is worn.
  inspect.UseCharacter(state.character);
  preview_inspect.UseCharacter(state.character);
  player_item.UseCharacter(player_inspect.character());
  inspect.UseSkills(state.catalogs.skills());
  preview_inspect.UseSkills(state.catalogs.skills());
  player_item.UseSkills(state.catalogs.skills());
  equipped.UseItems(&state.catalogs.items());
  inventory.UseItems(&state.catalogs.items());
}

}  // namespace ms
