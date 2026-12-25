#include "analysis/progression/retool.h"

#include <algorithm>
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "absl/strings/str_cat.h"
#include "analysis/drop_value.h"
#include "analysis/exact.h"
#include "analysis/plan/ability_plan.h"
#include "analysis/plan/familiar_plan.h"
#include "analysis/plan/gear_plan.h"
#include "analysis/plan/hyper_plan.h"
#include "analysis/plan/skill_plan.h"
#include "analysis/progression/climb_record.h"
#include "analysis/progression/farm.h"
#include "analysis/progression/gear_reached.h"
#include "analysis/progression/session.h"
#include "analysis/sim_boss.h"
#include "analysis/sim_gear.h"
#include "src/character/account/noblesse_plan.h"
#include "src/character/character.h"
#include "src/character/job_advancement.h"
#include "src/character/matrix/hyper_stats.h"
#include "src/game_state.h"
#include "src/item/item.h"
#include "src/protos/character.pb.h"
#include "src/protos/equip.pb.h"
#include "src/protos/skill.pb.h"

namespace ms {
namespace {

// Spends everything the last level gave.
void SpendPoints(CharacterInstance& character) {
  while (character.AllocateStat(PrimaryStatField(character.proto().job()))) {
  }
}

// Spends whatever the ranking left. A declined point is one with no measurable
// gain, such as a utility skill; spending it in catalog order beats leaving it.
// Noblesse SP is left to SpendNoblessePoints, which ranks every point.
void LearnTheRest(GameState& state) {
  for (const std::pair<const std::string, Skill>& entry : state.skills) {
    // HEXA nodes have their own spender, SpendSolErda.
    if (entry.second.guild() == GUILD_SKILL_NOBLESSE ||
        entry.second.hexa_node() != HEXA_NODE_KIND_UNSPECIFIED) {
      continue;
    }
    while (state.character.LearnSkill(entry.second)) {
    }
  }
}

}  // namespace

int64_t SellDrops(CharacterInstance& character) {
  int64_t earned = 0;
  int i = 0;
  while (i < static_cast<int>(character.stackables().size())) {
    const StackableItem& stack = character.stackables()[i];
    int count = stack.count();
    if (stack.prototype().sell_price() <= 0) {
      ++i;
      continue;
    }
    earned += character.SellStackable(i, count);
  }
  return earned;
}

namespace {

// Fragments gained before the HEXA Matrix is topped up again: about a day's
// farming, and more than most single levels cost, so a top-up usually buys.
// Three days' worth unless exact, since each top-up prices every node.
int64_t HexaTopUpFragments() {
  return Exact() ? 200 : 600;
}

}  // namespace

PlanKey PlanKeyFor(const GameState& state) {
  PlanKey key;
  const Character& proto = state.character.proto();
  key.worn = WornNames(state);
  for (const std::pair<const std::string, Skill>& entry : state.skills) {
    if (entry.second.v_node() != V_NODE_KIND_UNSPECIFIED) {
      continue;
    }
    int level = state.character.skill_level(entry.second);
    if (level > 0) {
      absl::StrAppend(&key.skills, entry.first, "=", level, "\n");
    }
  }
  key.map = state.current_map;
  AimedFight(state, &key.fight);
  key.points = proto.hyper_sp() + proto.v_points();
  for (const std::pair<const int32_t, int32_t>& pool : proto.sp_by_stage()) {
    key.points += pool.second;
  }
  return key;
}

namespace {

// Takes the path's next advancement when the level allows, and wears the
// starter gear it comes with.
void AdvanceIfReady(GameState& state, const std::vector<Job>& path, int* taken,
                    WeaponScout& scout) {
  if (!state.character.CanAdvanceJob() ||
      *taken >= static_cast<int>(path.size())) {
    return;
  }
  Job job = path[(*taken)++];
  PerformJobAdvancement(state, job);
  scout.settled = EQUIP_TYPE_UNSPECIFIED;
  for (const std::string& key : StarterEquipsFor(job)) {
    std::map<std::string, EquipPrototype>::const_iterator it =
        state.equips.find(key);
    if (it != state.equips.end()) {
      EquipByName(state.character, it->second.name());
    }
  }
}

}  // namespace

void ReplanBook(GameState& state, GearShopper& shopper, ToggleChoice& toggles,
                MatrixChoice& matrix) {
  DropBasis basis =
      DropBasisFor(state, shopper.power_per_meso(), shopper.yardstick());
  SpendBookWithToggles(
      state, [&basis](GameState& inner) { return BookRate(inner, basis); },
      &toggles);
  // Plan the matrix after the book, on the same rate. See MatrixChoice.
  double defence = AimedDefence(state);
  int64_t power = PowerNow(state);
  bool replan = !matrix.planned || defence != matrix.defence ||
                power >= matrix.power * kReplanGrowth;
  if (replan && state.character.v_matrix_unlocked()) {
    matrix = {true, defence, power};
  }
  SpendVMatrix(
      state, [&basis](GameState& inner) { return BookRate(inner, basis); },
      replan, &matrix.memo);
}

void SpendSolErda(GameState& state, GearShopper& shopper, MatrixChoice& matrix,
                  Ledger& ledger) {
  const int64_t fragments = state.character.sol_erda_fragments();
  if (state.character.proto().job_stage() < kSixthJobStage ||
      fragments < matrix.hexa_fragments + HexaTopUpFragments()) {
    return;
  }
  DropBasis basis =
      DropBasisFor(state, shopper.power_per_meso(), shopper.yardstick());
  const int64_t energy = state.character.sol_erda_energy();
  // HEXA Stats score off bossing alone (the user's call): a stat is chosen
  // once and kept, and bossing is what it's chosen for.
  const SkillRate bossing = [&basis](GameState& inner) {
    const double boss = BossRate(inner, basis);
    return boss > 0.0 ? boss : BookRate(inner, basis);
  };
  // Unlock Sol Janus: Dawn Lv1 first when affordable for fast mobbing.
  for (const std::pair<const std::string, Skill>& entry : state.skills) {
    if (entry.second.name() == "Sol Janus: Dawn") {
      if (state.character.skill_level(entry.second) == 0 &&
          state.character.LevelsAffordable(entry.second) >= 1) {
        state.character.LearnSkill(entry.second, 1);
      }
      break;
    }
  }
  SpendHexaMatrix(state, bossing, &matrix.hexa_memo, &bossing);
  matrix.hexa_fragments = state.character.sol_erda_fragments();
  ledger.hexa_energy_spent += energy - state.character.sol_erda_energy();
  ledger.hexa_fragments_spent += fragments - matrix.hexa_fragments;
}

void SpendOnFamiliars(GameState& state, GearShopper& shopper,
                      const FamiliarPrices& prices, Ledger& ledger) {
  FamiliarSpend spend = SpendFamiliars(
      state, [&shopper](GameState& inner) { return shopper.Power(inner); },
      prices);
  ledger.familiars.levels += spend.levels;
  ledger.familiars.cubes += spend.cubes;
  ledger.familiars.meso += spend.meso;
}

void Retool(GameState& state, const std::vector<Job>& path, int* taken,
            const std::vector<std::string>& maps, Purse& purse,
            GearShopper& shopper, WeaponScout& scout, PlanKey& planned,
            ToggleChoice& toggles, MatrixChoice& matrix, MapChoice& mapped,
            Ledger& ledger, std::string* ring_memo,
            const FamiliarPrices& familiar_prices) {
  AdvanceIfReady(state, path, taken, scout);
  SpendPoints(state.character);
  ledger.etc_sales += SellDrops(state.character);
  purse.Note(state.character);
  ledger.boxes_opened += OpenBoxes(state);
  PolishRings(state);
  UseExceptionalHammers(state);
  // Restore boomed pieces before WearBestFromBag or Outfit can equip a fresh
  // 0-star drop/box copy or spend a waiting trace's tokens on a new piece.
  GearSpend recovered = shopper.RecoverWaiting(state);
  // Wear dropped gear before buying, so the weapon measurement sees the rest of
  // the outfit. Spare symbols are absorbed at the same time to free bag rows.
  WearBestFromBag(state.character);
  CollectSymbols(state.character);
  int level = state.character.proto().level();
  if (scout.settled == EQUIP_TYPE_UNSPECIFIED ||
      level - scout.settled_at >= kScoutEveryLevels) {
    scout.settled = SettledWeaponType(state, /*budget=*/true);
    scout.settled_at = level;
  }
  // Measured around the shelf rather than inside it: Outfit buys the weapon,
  // off-hand and shop equipment, and the ledger wants all three under shop
  // spending.
  int64_t before_shelf = state.character.meso();
  Outfit(state, /*budget=*/true, scout.settled);
  ledger.gear_bought +=
      std::max<int64_t>(0, before_shelf - state.character.meso());
  WearSkillRings(
      state, [&shopper](GameState& inner) { return shopper.Power(inner); },
      ring_memo);
  // Plan the book after the weapon, since a point's value depends on the weapon
  // in hand. Only replan when the PlanKey changed.
  if (!(PlanKeyFor(state) == planned)) {
    int64_t points = state.character.v_points();
    ReplanBook(state, shopper, toggles, matrix);
    ledger.v_points_spent += points - state.character.v_points();
  }
  SpendSolErda(state, shopper, matrix, ledger);
  LearnTheRest(state);
  // Record the key after the free skills, since the key reads their levels.
  // Recorded before, every look would find a key the last look couldn't have
  // stored and replan regardless.
  planned = PlanKeyFor(state);
  // After the weapon, because scrolling last tier's weapon wastes meso: the
  // next weapon replaces it, slots and stars included. Dropped scrolls first,
  // so a trace doesn't take a slot one of them would fill for free.
  ledger.dropped_scrolls += UseDroppedScrolls(state);
  SpendOnFamiliars(state, shopper, familiar_prices, ledger);
  const GearSpend pass_spend = shopper.Spend(state);
  ledger.buffs.bought += pass_spend.consumable_unlocks;
  ++ledger.looks;
  if (pass_spend.meso() == 0 && recovered.meso() == 0 &&
      pass_spend.consumable_unlocks == 0) {
    ++ledger.zero_spend_looks;
  }
  purse.Note(state.character);
  std::string worn = WornNames(state);
  const int now_level = state.character.proto().level();
  if (mapped.level != now_level || mapped.worn != worn) {
    const bool full = mapped.level != now_level;
    mapped.level = now_level;
    mapped.worn = std::move(worn);
    PickMap(state, maps, shopper.power_per_meso(), shopper.yardstick(),
            &mapped.ranked, full);
  }
}

}  // namespace ms
