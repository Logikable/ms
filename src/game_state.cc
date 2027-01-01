#include "src/game_state.h"

#include <algorithm>
#include <cstdint>
#include <ctime>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include "src/character/account/guild.h"
#include "src/character/account/legion.h"
#include "src/character/account/link.h"
#include "src/character/character.h"
#include "src/character/honor.h"
#include "src/character/max_character.h"
#include "src/game_seeding.h"
#include "src/item/equip_instance.h"
#include "src/item/item.h"
#include "src/item/upgrade/soul.h"
#include "src/protos/character.pb.h"
#include "src/protos/equip.pb.h"
#include "src/protos/item.pb.h"

namespace ms {
namespace {

// Every other character on the account, which Burning compares the played one
// against.
std::vector<int> OtherCharacterLevels(const GameState& state) {
  std::vector<int> levels;
  levels.reserve(state.inactive_characters.size());
  for (const CharacterSave& save : state.inactive_characters) {
    levels.push_back(save.character().level());
  }
  return levels;
}

// The level the fight paying `token` opens at, or 0 when it opens below any
// gear the token buys.
int TokenLevel(const std::string& token) {
  if (token == "absolab_coin") {
    return kAbsoLabLevel;
  }
  if (token == "phantasma_coin" || token == "arachno_coin") {
    return kLucidAndWillLevel;
  }
  if (token == "kalos_residual_determination") {
    return kKalosLevel;
  }
  if (token == "echo_of_ancient_resolve") {
    return kFirstAdversaryLevel;
  }
  if (token == "ferocious_beast_entanglement_ring") {
    return kKalingLevel;
  }
  if (token == "enduring_vengeance") {
    return kBellonaLevel;
  }
  // Chaos Root Abyss pieces and Princess No's fragment; Frozen and Cygnus
  // tokens come from fights open below the gear they buy and gate nothing.
  if (token.rfind("piece_of_", 0) == 0 || token == "captivating_fragment") {
    return kRootAbyssLevel;
  }
  return 0;
}

}  // namespace

GameState::GameState(Catalogs catalogs_arg, GameMode mode, TestOptions test,
                     std::optional<unsigned int> seed)
    : catalogs(std::move(catalogs_arg)),
      rng(seed.has_value() ? *seed : std::random_device{}()),
      character(rng, MakeBaseBeginnerProto()),
      last_played_unix_seconds(static_cast<int64_t>(std::time(nullptr))),
      created_unix_seconds(static_cast<int64_t>(std::time(nullptr))) {
  account.SetCreatedUnixSeconds(created_unix_seconds);
  // Before seeding: max mode measures allocations against fights that read
  // autoswap and worn set bonuses.
  account.SetAutoswapPresets(test.autoswap_presets);
  character.UseEquipSets(catalogs.equip_sets_ptr());
  MirrorAccount();
  if (mode == GameMode::kTest) {
    SeedTest(*this, test);
  } else if (mode == GameMode::kMax) {
    SeedMax(*this, test);
  } else if (mode == GameMode::kBis) {
    SeedBis(*this, test);
  } else {
    SeedPlay(*this);
  }
  MirrorAccount();
}

GameState::GameState(std::map<std::string, EquipPrototype> equips_arg,
                     std::map<std::string, Scroll> scrolls_arg,
                     std::map<std::string, ItemPrototype> items_arg,
                     std::map<std::string, Mob> mobs_arg,
                     std::map<std::string, MapData> maps_arg,
                     std::map<std::string, Skill> skills_arg, GameMode mode,
                     TestOptions test, std::optional<unsigned int> seed,
                     std::map<std::string, EquipSet> sets,
                     std::map<std::string, Boss> bosses_arg)
    : GameState(Catalogs::Finalize(RawCatalogs{std::move(equips_arg),
                                               std::move(scrolls_arg),
                                               std::move(items_arg),
                                               std::move(mobs_arg),
                                               std::move(maps_arg),
                                               std::move(skills_arg),
                                               std::move(sets),
                                               std::move(bosses_arg),
                                               {}}),
                mode, std::move(test), seed) {
}

void GameState::UpdateEquips(std::map<std::string, EquipPrototype> equips) {
  catalogs = catalogs.WithEquips(std::move(equips));
}

void GameState::UpdateScrolls(std::map<std::string, Scroll> scrolls) {
  catalogs = catalogs.WithScrolls(std::move(scrolls));
}

void GameState::UpdateItems(std::map<std::string, ItemPrototype> items) {
  catalogs = catalogs.WithItems(std::move(items));
}

void GameState::UpdateMobs(std::map<std::string, Mob> mobs) {
  catalogs = catalogs.WithMobs(std::move(mobs));
}

void GameState::UpdateMaps(std::map<std::string, MapData> maps) {
  catalogs = catalogs.WithMaps(std::move(maps));
}

void GameState::UpdateSkills(std::map<std::string, Skill> skills) {
  catalogs = catalogs.WithSkills(std::move(skills));
}

void GameState::UpdateEquipSets(std::map<std::string, EquipSet> equip_sets) {
  catalogs = catalogs.WithEquipSets(std::move(equip_sets));
  character.UseEquipSets(catalogs.equip_sets_ptr());
}

void GameState::UpdateBosses(std::map<std::string, Boss> bosses) {
  catalogs = catalogs.WithBosses(std::move(bosses));
}

void SeedNewCharacter(GameState& state, JobOrigin origin) {
  ResetToBeginner(state, origin);
  SeedPlay(state);
}

BossOptions GameState::FightOptions() const {
  BossOptions options = boss_options;
  options.set_void_drops(account.void_boss_drops());
  return options;
}

void GameState::MirrorAccount() {
  MirrorAccountOnto(character, inactive_characters, /*theirs=*/-1);
}

void GameState::MirrorAccountOnto(CharacterInstance& into,
                                  const std::vector<CharacterSave>& roster,
                                  int theirs) const {
  into.set_autoswap_presets(account.autoswap_presets());
  into.set_account_max_level(account.max_level());
  into.set_noblesse_sp_earned(
      NoblesseSpEarned(account.solo_clears(), catalogs.bosses()));
  // Only the others: a character provides their own line's link skill
  // themselves, since their level can change mid-session while a slot's can't.
  LinkTally tally;
  std::vector<LegionMember> legion;
  for (int slot = 0; slot < static_cast<int>(roster.size()); ++slot) {
    if (slot == theirs) {
      continue;
    }
    const Character& other = roster[slot].character();
    tally.Record(other.job(), other.level());
    legion.push_back({other.job(), other.level()});
  }
  into.set_link_tally(std::move(tally));
  into.set_legion(account.legion());
  into.set_legion_roster(std::move(legion));
}

void AwardExp(GameState& state, int64_t amount) {
  int before = state.character.proto().level();
  state.character.AddExp(amount, OtherCharacterLevels(state));
  GrantLevelRewards(state, before, state.character.proto().level());
}

void GrantLevelRewards(GameState& state, int from_level, int to_level) {
  // Paid for every level in the range, whether or not Inner Ability is open
  // yet.
  state.character.AddHonor(HonorForLevels(from_level, to_level));
  if (from_level >= kArcaneRiverLevel || to_level < kArcaneRiverLevel) {
    return;
  }
  std::map<std::string, EquipPrototype>::const_iterator symbol =
      state.catalogs.equips().find(kStarterSymbol);
  if (symbol == state.catalogs.equips().end()) {
    return;
  }
  state.character.PickUp(std::make_unique<EquipInstance>(symbol->second));
}

int OwnedFromLevel(const EquipPrototype& proto) {
  // Any one token buys it, so the first of them to drop is what counts.
  if (!proto.token_prices().empty()) {
    int level = std::numeric_limits<int>::max();
    for (const TokenPrice& price : proto.token_prices()) {
      level = std::min(level, TokenLevel(price.token_item()));
    }
    return std::max(level, proto.required_level());
  }
  // Gear a fight drops directly instead of through a token, from a fight that
  // opens above the level it's worn at.
  if (proto.name() == "Guardian Angel Ring") {
    return kGuardianAngelSlimeLevel;
  }
  if (proto.name() == "Twilight Mark" || proto.name() == "Dreamy Belt" ||
      proto.name().find("Cursed ") == 0) {
    return kLucidAndWillLevel;
  }
  if (proto.name() == "Estella Earrings" || proto.name() == "Endless Terror" ||
      proto.name() == "Commanding Force Earring") {
    return kGloomAndDarknellLevel;
  }
  if (proto.name() == "Daybreak Pendant" ||
      proto.name() == "Source of Suffering") {
    return kVerusHillaLevel;
  }
  if (proto.set_family() == "Mitra's Rage") {
    return kSerenLevel;
  }
  auto clear_or_never = [](const std::string& boss, const std::string& diff) {
    const int cleared = MaxClearLevel(boss, diff);
    return cleared > 0 ? cleared : kNeverOwned;
  };
  // Boss drops whose fight opens at a lower level than max mode clears it.
  if (proto.name() == "Total Control") {
    return clear_or_never("lotus", "Extreme");
  }
  if (proto.name() == "Immortal Legacy") {
    return clear_or_never("first_adversary", "Hard");
  }
  if (proto.name() == "Sanguinary Spirit") {
    return clear_or_never("bellona", "Hard");
  }
  if (proto.name() == "Genesis Badge") {
    return clear_or_never("black_mage", "Hard");
  }
  if (IsGenesisWeapon(proto)) {
    return clear_or_never(kLiberationKey, "Genesis");
  }
  if (proto.name() == "Berserked" || proto.name() == "Magic Eyepatch" ||
      proto.name() == "Black Heart") {
    return kAbsoLabLevel;
  }
  if (BaseSlot(proto.equip_slot()) == EQUIP_SLOT_TOTEM) {
    return kTotemLevel;
  }
  return proto.required_level();
}

}  // namespace ms
