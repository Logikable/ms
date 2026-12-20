#include "analysis/plan/gear_plan.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <memory>
#include <string>

#include "analysis/policy_config.h"
#include "analysis/sim_gear.h"
#include "analysis/star_force_curve.h"
#include "src/character/consumables.h"
#include "src/character/force/symbol.h"
#include "src/character/progression.h"
#include "src/character/skill_placement.h"
#include "src/game_state.h"
#include "src/item/bank.h"
#include "src/item/equip_instance.h"
#include "src/item/upgrade/potential.h"
#include "src/item/upgrade/soul.h"
#include "src/protos/boss.pb.h"
#include "src/protos/equip.pb.h"
#include "src/protos/item.pb.h"
#include "src/protos/map.pb.h"
#include "src/protos/mob.pb.h"
#include "src/protos/skill.pb.h"
#include "src/testing/prototypes.h"

namespace ms {
namespace {

EquipPrototype Sword() {
  EquipPrototype weapon;
  weapon.set_name("Sword");
  weapon.set_equip_slot(EQUIP_SLOT_PRIMARY_WEAPON);
  weapon.set_equip_type(EQUIP_TYPE_ONE_HANDED_SWORD);
  weapon.set_required_level(30);
  weapon.set_attack_speed(ATTACK_SPEED_AVERAGE);
  weapon.mutable_base_stats()->set_attack(100);
  return weapon;
}

Skill SlashBlast() {
  Skill slash;
  slash.set_name("Slash Blast");
  slash.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(slash, JOB_ADVANCEMENT_SWORDMAN);
  slash.set_max_level(20);
  slash.set_max_enemies(6);
  slash.mutable_base()->set_skill_pct(1.83);
  return slash;
}

ItemPrototype Shard() {
  ItemPrototype shard;
  shard.set_name("Lucid's Soul Shard");
  shard.set_short_name("Lucid");
  shard.set_kind(ITEM_KIND_SOUL_SHARD);
  shard.set_soul_tier(SOUL_TIER_SS);
  return shard;
}

class GearPlanTest : public ::testing::Test {
 protected:
  void Grow(int level, const EquipPrototype& weapon = Sword()) {
    state_ = std::make_unique<GameState>(
        std::map<std::string, EquipPrototype>{},
        std::map<std::string, Scroll>{}, std::map<std::string, ItemPrototype>{},
        std::map<std::string, Mob>{{"snail", SnailMob()}},
        std::map<std::string, MapData>{{"field", SnailMap()}},
        std::map<std::string, Skill>{{"slash_blast", SlashBlast()}});
    state_->current_map = "field";
    // Seeded, since the state seeds itself from random_device otherwise and a
    // test reading one run of rolls would pass only most of the time.
    state_->rng.seed(1);
    CharacterInstance& character = state_->character;
    while (character.proto().level() < level) {
      if (character.CanAdvanceJob() && character.proto().job_stage() < 1) {
        character.AdvanceJob(JOB_SWORDMAN);
      }
      character.LevelUp();
    }
    while (character.AllocateStat(STAT_FIELD_STR, 1)) {
    }
    character.LearnSkill(SlashBlast(), 1);
    character.PickUp(std::make_unique<EquipInstance>(weapon));
    character.Equip(0);
    character.AddItem(Shard(), 30 * kShardsPerSoul);
  }

  // A level 200 character with a level 1 symbol worn, against a daily boss
  // asking 100 Arcane Force. Returns the symbol.
  EquipPrototype GrowAgainstTheWall() {
    EquipPrototype weapon = Sword();
    weapon.set_required_level(200);
    Grow(200, weapon);
    Mob wall = SnailMob();
    wall.set_name("Wall");
    wall.set_level(200);
    wall.set_max_hp(1'000'000'000'000);
    wall.set_boss(true);
    state_->mobs["wall"] = wall;
    Boss boss;
    boss.set_name("Wall");
    BossDifficulty* normal = boss.add_difficulties();
    normal->set_name("Normal");
    normal->set_unlock_level(200);
    normal->set_time_limit_seconds(1800);
    normal->set_arcane_force(100);
    BossPhase* phase = normal->add_phases();
    Spawn* spawn = phase->add_spawns();
    spawn->set_mob("wall");
    spawn->add_spots()->set_x(2);
    ArenaSpot* stand = phase->add_player_spots();
    stand->set_x(2);
    stand->set_y(1);
    state_->bosses["wall"] = boss;

    const EquipPrototype symbol = VanishingJourneySymbol();
    Equip banked;
    banked.set_symbol_exp(1000);
    CharacterInstance& character = state_->character;
    character.PickUp(std::make_unique<EquipInstance>(symbol, banked));
    EXPECT_TRUE(character.Equip(character.inventory().size() - 1));
    EXPECT_EQ(character.base_arcane_force(), 30);
    return symbol;
  }

  // A level 200 sword with 7 slots, which takes no stars, and a 100% trace
  // for it, which is returned.
  Scroll GrowScrollableSword() {
    EquipPrototype weapon = Sword();
    weapon.add_equip_job_categories(EQUIP_JOB_CATEGORY_WARRIOR);
    weapon.set_required_level(200);
    weapon.set_upgrade_slots(7);
    weapon.add_unsupported_upgrades(UPGRADE_STAR_FORCE);
    Grow(200, weapon);
    // Trying on a scroll rebuilds the character from the catalog.
    state_->equips["sword"] = weapon;
    ItemPrototype trace;
    trace.set_name("Spell Trace");
    trace.set_shop_price(100);
    state_->items["spell_trace"] = trace;
    Scroll traced;
    traced.set_name("Trace");
    traced.set_tier(TierForLevel(200));
    traced.set_target(SCROLL_TARGET_WEAPON);
    traced.set_scroll_type(SCROLL_TYPE_ATT);
    traced.set_success_rate(100);
    traced.set_trace_cost(10);
    traced.mutable_stats()->set_attack(3);
    traced.add_applicable_job_categories(EQUIP_JOB_CATEGORY_WARRIOR);
    state_->scrolls["trace"] = traced;
    state_->character.AddMeso(1'000'000'000);
    return traced;
  }

  const Soul& WornSoul() const {
    return state_->character.WornAt(kBossGear, EQUIP_SLOT_PRIMARY_WEAPON)
        ->equip_state()
        .soul();
  }

  int64_t Shards() const {
    return state_->character.currencies().Count(Shard().name());
  }

  std::unique_ptr<GameState> state_;
};

// Thirty souls in hand all but surely land the best line, and the shopper
// stops there; a second pass with nothing changed spends nothing.
TEST_F(GearPlanTest, ShardsAreRolledUntilTheBestLineLands) {
  Grow(UnlockLevel(Feature::kSoul));
  GearShopper shopper{GearPlan()};
  shopper.Spend(*state_);
  const int souls = shopper.life().souls;
  ASSERT_GE(souls, 1);
  EXPECT_EQ(Shards(), (30 - souls) * kShardsPerSoul);
  const SoulLine kept = WornSoul().line();

  CharacterInstance& character = state_->character;
  Soul trial = WornSoul();
  SoulLine best = SOUL_LINE_UNSPECIFIED;
  double best_power = 0.0;
  for (int line = SOUL_LINE_ATTACK; line <= SOUL_LINE_BOSS_DAMAGE; ++line) {
    trial.set_line(static_cast<SoulLine>(line));
    character.TakeSoul(EQUIP_SLOT_PRIMARY_WEAPON, trial, kBossGear);
    const double power = shopper.Power(*state_);
    if (power > best_power) {
      best = trial.line();
      best_power = power;
    }
  }
  trial.set_line(kept);
  character.TakeSoul(EQUIP_SLOT_PRIMARY_WEAPON, trial, kBossGear);
  EXPECT_EQ(kept, best) << SoulLine_Name(kept);

  shopper.Spend(*state_);
  EXPECT_EQ(shopper.life().souls, souls);
}

TEST_F(GearPlanTest, NoSoulIsRolledBeforeTheEntryUnlocks) {
  Grow(UnlockLevel(Feature::kSoul) - 1);
  GearShopper shopper{GearPlan()};
  shopper.Spend(*state_);
  EXPECT_EQ(shopper.life().souls, 0);
  EXPECT_EQ(WornSoul().line(), SOUL_LINE_UNSPECIFIED);
  EXPECT_EQ(Shards(), 30 * kShardsPerSoul);
}

// A fight asking 100 Arcane Force of a level 1 symbol (30) is fought at 60%
// damage, and two levels reach 50%, 70%. The weapon's stars pay more than a
// symbol level's stat alone, so only the bracket can put the purse there first.
TEST_F(GearPlanTest, SymbolLevelsAreBoughtToTheFightsForceBracket) {
  const EquipPrototype symbol = GrowAgainstTheWall();
  CharacterInstance& character = state_->character;
  const int64_t run =
      SymbolLevelUpCost(symbol, 1) + SymbolLevelUpCost(symbol, 2);
  character.AddMeso(run - character.meso());

  GearShopper shopper{GearPlan()};
  shopper.Spend(*state_);
  EXPECT_EQ(character.base_arcane_force(), 50);
  EXPECT_EQ(shopper.life().symbols, run);
}

// The shelf's rate is what a Familiar Cube is priced at, read after the
// income is set and before the next pass.
TEST_F(GearPlanTest, SettingTheIncomeKeepsTheShelfsRate) {
  GrowAgainstTheWall();
  state_->character.AddMeso(1'000'000'000);
  GearShopper shopper{GearPlan()};
  shopper.Spend(*state_);
  const double rate = shopper.power_per_meso();
  ASSERT_GT(rate, 0.0);
  shopper.SetIncome(CubeIncome());
  EXPECT_EQ(shopper.power_per_meso(), rate);
}

// A wear-it-now cube left half-run can leave the piece worse, so the purse
// must hold its whole run; a choosing cube needs only the next cube.
TEST_F(GearPlanTest, AReplacingRunMustBeCoveredWhole) {
  // Stars this cheap would price every cube off the shelf.
  EquipPrototype weapon = Sword();
  weapon.add_unsupported_upgrades(UPGRADE_STAR_FORCE);
  weapon.add_unsupported_upgrades(UPGRADE_SCROLL);
  Grow(kBlackCubeUnlockLevel, weapon);
  CharacterInstance& character = state_->character;
  Potential bare;
  bare.set_rank(POTENTIAL_RANK_EPIC);
  ASSERT_TRUE(character.TakePotential(EQUIP_SLOT_PRIMARY_WEAPON,
                                      PotentialTrack::kMain, bare, kBossGear));
  character.AddMeso(1'000'000'000'000);
  GearShopper shopper{GearPlan()};
  int replacing = 0;
  int choosing = 0;
  for (const GearShopper::Candidate& offer : shopper.Shelf(*state_)) {
    if (!offer.cube) {
      continue;
    }
    if (CubeOf(offer.cube_type).choose) {
      EXPECT_EQ(offer.outlay, CubeOf(offer.cube_type).cost);
      ++choosing;
    } else {
      EXPECT_EQ(offer.outlay, 0) << "the run's cost is what must be held";
      ++replacing;
    }
  }
  EXPECT_GT(replacing, 0) << "no replacing cube on the shelf to test";
  EXPECT_GT(choosing, 0) << "no choosing cube on the shelf to test";
}

// A weapon a dropped scroll fits is traced as usual, unless the plan holds its
// slots for that scroll; then the shelf offers it neither trace nor star.
TEST_F(GearPlanTest, AHeldSlotWaitsForTheDroppedScroll) {
  const Scroll traced = GrowScrollableSword();
  Scroll magical = traced;
  magical.set_name("Magical");
  magical.set_paid_with("Magical");
  magical.mutable_stats()->set_attack(10);
  state_->scrolls["magical"] = magical;
  auto offers_for_weapon = [this](const GearPlan& plan) {
    GearShopper shopper{plan};
    shopper.Shelf(
        *state_);  // the first shelf sets the rate slots are judged at
    int offers = 0;
    for (const GearShopper::Candidate& offer : shopper.Shelf(*state_)) {
      offers += offer.scroll != nullptr ? 1 : 0;
    }
    return offers;
  };

  EXPECT_GT(offers_for_weapon(GearPlan()), 0);
  GearPlan held;
  held.holds = [](const std::string& paid_with) {
    return paid_with == "Magical";
  };
  EXPECT_EQ(offers_for_weapon(held), 0);
}

// With Clean Slates giving back each failure, a 15% slot always lands, and
// with nothing else to spend on the shopper grinds every slot at 15%. Without
// slates, or on a piece a later tier replaces, it keeps the 100% trace.
TEST_F(GearPlanTest, CleanSlatesGrindEverySlotAtFifteen) {
  const Scroll traced = GrowScrollableSword();
  Scroll fifteen = traced;
  fifteen.set_name("15% Trace");
  fifteen.set_success_rate(15);
  fifteen.set_trace_cost(20);
  fifteen.mutable_stats()->set_attack(9);
  state_->scrolls["fifteen"] = fifteen;
  Scroll slate;
  slate.set_name("Clean Slate");
  slate.set_scroll_category(SCROLL_CATEGORY_CLEAN_SLATE);
  slate.set_tier(traced.tier());
  slate.set_success_rate(100);
  slate.set_trace_cost(50);
  state_->scrolls["slate"] = slate;
  const Character before = state_->character.ToProto();
  auto scrolled_attack = [this, &before](const GearPlan& plan) {
    state_->character.RestoreFrom(before, state_->equips, state_->items);
    GearShopper shopper{plan};
    shopper.Spend(*state_);
    const Equip& sword =
        state_->character.WornAt(kBossGear, EQUIP_SLOT_PRIMARY_WEAPON)
            ->equip_state();
    EXPECT_EQ(sword.remaining_upgrade_slots(), 0);
    return sword.scroll_stats().attack();
  };
  const int slots = 7 + 2;  // the Golden Hammer's two built in

  EXPECT_EQ(scrolled_attack(GearPlan()), 9 * slots);
  GearPlan plain;
  plain.clean_slates = false;
  EXPECT_EQ(scrolled_attack(plain), 3 * slots);

  // A sword at a later tier would replace this one, and the grind with it.
  EquipPrototype later = state_->equips.at("sword");
  later.set_name("Later Sword");
  later.set_required_level(250);
  state_->equips["later_sword"] = later;
  EXPECT_EQ(scrolled_attack(GearPlan()), 3 * slots);
}

// A replacing run the purse can no longer cover again takes the first roll
// ahead of where it began, rather than rolling until it is left on the last.
TEST_F(GearPlanTest, AReplacingRunShortOfMesoSettlesForAnyGain) {
  Grow(70);
  CharacterInstance& character = state_->character;
  Potential bare;
  bare.set_rank(POTENTIAL_RANK_EPIC);
  ASSERT_TRUE(character.TakePotential(EQUIP_SLOT_PRIMARY_WEAPON,
                                      PotentialTrack::kMain, bare, kBossGear));
  const Cube& red = CubeOf(CubeType::kRed);
  character.AddMeso(200 * red.cost - character.meso());
  GearShopper::Candidate offer;
  offer.slot = EQUIP_SLOT_PRIMARY_WEAPON;
  offer.cube = true;
  offer.cube_type = CubeType::kRed;
  offer.cube_program.reserve.fill(1e18);  // a goal no roll reaches
  offer.cube_program.cost = 1000 * red.cost;
  GearShopper shopper{GearPlan()};
  const double before = shopper.Power(*state_);
  GearSpend spend;
  ASSERT_TRUE(shopper.Buy(*state_, offer, spend));
  EXPECT_GT(character.meso(), 0) << "the run rolled until the purse ran dry";
  // At least level: the run settles on lines its own valuation scores above
  // the start, and a %stat line on a stat this warrior barely has (DEX) rounds
  // to nothing in the fight.
  EXPECT_GE(shopper.Power(*state_), before);
}

// A piece bought with tokens has no shop copy to recover a boom with. Without
// the tokens for a spare, the run risks one boom, as a player stars a piece
// with no spare, but never on the weapon, whose loss stops every fight that
// would earn the copy. With the tokens in hand it goes further.
TEST_F(GearPlanTest, TokensForASpareLengthenTheRunPastFifteen) {
  PolicyConfig legacy;
  legacy.safe_stars = false;
  ScopedPolicy scoped(legacy);
  auto furthest_without_and_with_tokens = [this](EquipSlot slot) {
    EquipPrototype piece = Sword();
    piece.set_name("Token Piece");
    piece.set_equip_slot(slot);
    piece.set_required_level(160);
    piece.add_unsupported_upgrades(UPGRADE_SCROLL);
    piece.add_unsupported_upgrades(UPGRADE_CUBE);
    TokenPrice* price = piece.add_token_prices();
    price->set_token_item("coin");
    price->set_count(5);
    Grow(200);
    CharacterInstance& character = state_->character;
    ItemPrototype coin;
    coin.set_name("Coin");
    coin.set_kind(ITEM_KIND_TOKEN);
    state_->items["coin"] = coin;
    Equip fifteen;
    fifteen.set_stars(15);
    character.PickUp(std::make_unique<EquipInstance>(piece, fifteen));
    EXPECT_TRUE(character.Equip(character.inventory().size() - 1));
    // Nothing in the bag for a spare: the sword Grow wore goes too.
    for (int i = character.inventory().size() - 1; i >= 0; --i) {
      if (character.inventory().equip_instance(i) != nullptr) {
        character.SellEquip(i);
      }
    }
    character.AddMeso(1'000'000'000'000);
    auto furthest = [this, slot]() {
      GearShopper shopper{GearPlan()};
      int to = 0;
      for (const GearShopper::Candidate& offer : shopper.Shelf(*state_)) {
        if (offer.star && offer.slot == slot) {
          to = std::max(to, offer.star_to);
        }
      }
      return to;
    };
    const int bare = furthest();
    character.AddItem(coin, 5);
    return std::make_pair(bare, furthest());
  };

  const auto [earring, earring_tokens] =
      furthest_without_and_with_tokens(EQUIP_SLOT_EARRINGS);
  EXPECT_GT(earring, 15) << "one boom is risked without a spare";
  EXPECT_LE(StarForceRunTo(160, 15, earring).booms, 1.0)
      << "no more than one boom is expected on the way";
  EXPECT_GE(earring_tokens, earring);

  const auto [weapon, weapon_tokens] =
      furthest_without_and_with_tokens(EQUIP_SLOT_PRIMARY_WEAPON);
  EXPECT_EQ(StarForceRunTo(160, 15, weapon).booms, 0.0)
      << "the weapon risks no boom it can't recover from";
  EXPECT_GT(weapon_tokens, weapon);
}

// A boom with no copy leaves the trace in the bag and the slot empty, and the
// next spend restores the piece once the tokens for a copy arrive. Not on the
// weapon: its run stops short of an attempt that could destroy it.
TEST_F(GearPlanTest, AnUncoveredBoomWaitsForTheTokens) {
  PolicyConfig legacy;
  legacy.safe_stars = false;
  ScopedPolicy scoped(legacy);
  auto star_from_twenty = [this](EquipSlot slot) {
    EquipPrototype piece = Sword();
    piece.set_name("Token Piece");
    piece.set_equip_slot(slot);
    piece.set_required_level(160);
    piece.add_unsupported_upgrades(UPGRADE_SCROLL);
    piece.add_unsupported_upgrades(UPGRADE_CUBE);
    TokenPrice* price = piece.add_token_prices();
    price->set_token_item("coin");
    price->set_count(5);
    Grow(200);
    CharacterInstance& character = state_->character;
    ItemPrototype coin;
    coin.set_name("Coin");
    coin.set_kind(ITEM_KIND_TOKEN);
    coin.set_currency_mark("C");
    state_->items["coin"] = coin;
    Equip twenty;
    twenty.set_stars(20);
    character.PickUp(std::make_unique<EquipInstance>(piece, twenty));
    EXPECT_TRUE(character.Equip(character.inventory().size() - 1));
    for (int i = character.inventory().size() - 1; i >= 0; --i) {
      if (character.inventory().equip_instance(i) != nullptr) {
        character.SellEquip(i);
      }
    }
    character.AddMeso(1'000'000'000'000'000);
    auto shopper = std::make_unique<GearShopper>(GearPlan());
    GearShopper::Candidate offer;
    offer.slot = slot;
    offer.gear = kBossGear;
    offer.star = true;
    offer.star_to = 30;
    GearSpend spend;
    EXPECT_TRUE(shopper->Buy(*state_, offer, spend));
    return shopper;
  };
  // Grow wore it on the first preset, which the boss preset inherits.
  auto worn = [this](EquipSlot slot) -> const EquipInstance* {
    const std::map<EquipSlot, EquipInstance>& own =
        state_->character.own_gear(kFarmGear);
    auto it = own.find(slot);
    return it == own.end() ? nullptr : &it->second;
  };

  star_from_twenty(EQUIP_SLOT_PRIMARY_WEAPON);
  ASSERT_NE(worn(EQUIP_SLOT_PRIMARY_WEAPON), nullptr)
      << "the weapon was risked with no copy to rebuild it";
  EXPECT_EQ(worn(EQUIP_SLOT_PRIMARY_WEAPON)->stars(), 20);

  std::unique_ptr<GearShopper> shopper = star_from_twenty(EQUIP_SLOT_EARRINGS);
  CharacterInstance& character = state_->character;
  ASSERT_EQ(worn(EQUIP_SLOT_EARRINGS), nullptr)
      << "ten stars from 20 with no copy should have boomed";
  int traces = 0;
  for (int i = 0; i < character.inventory().size(); ++i) {
    traces += character.inventory().equip_instance(i) == nullptr;
  }
  EXPECT_EQ(traces, 1) << "the trace waits in the bag";

  character.AddItem(state_->items.at("coin"), 5);
  character.SpendMeso(character.meso());  // or it stars the restored piece
  shopper->Spend(*state_);
  const EquipInstance* restored = worn(EQUIP_SLOT_EARRINGS);
  ASSERT_NE(restored, nullptr);
  EXPECT_EQ(restored->prototype().name(), "Token Piece");
  EXPECT_GE(restored->stars(), EquipInstance::RecoveryStars(20));
}

// A drop-only piece keeps every spare a boom could use, in the bank rather
// than the bag, and the banked copies still open the run past 15.
TEST_F(GearPlanTest, SparesOfADropOnlyPieceWaitInTheBank) {
  EquipPrototype weapon = Sword();
  weapon.set_required_level(160);
  weapon.clear_shop_price();
  weapon.add_unsupported_upgrades(UPGRADE_SCROLL);
  weapon.add_unsupported_upgrades(UPGRADE_CUBE);
  Grow(200, weapon);
  CharacterInstance& character = state_->character;
  Equip fifteen;
  fifteen.set_stars(15);
  character.PickUp(std::make_unique<EquipInstance>(weapon, fifteen));
  ASSERT_TRUE(character.Equip(character.inventory().size() - 1));
  for (int i = character.inventory().size() - 1; i >= 0; --i) {
    if (character.inventory().equip_instance(i) != nullptr) {
      character.SellEquip(i);
    }
  }
  for (int i = 0; i < 3; ++i) {
    character.PickUp(std::make_unique<EquipInstance>(weapon));
  }
  character.SpendMeso(character.meso());
  GearShopper{GearPlan()}.Spend(*state_);
  EXPECT_EQ(character.inventory().size(), 0);
  int banked = 0;
  for (int page = 0; page < kBankPages; ++page) {
    banked += state_->account.bank().page(page).size();
  }
  EXPECT_EQ(banked, 3);

  character.AddMeso(1'000'000'000'000);
  int to = 0;
  GearShopper shopper{GearPlan()};
  for (const GearShopper::Candidate& offer : shopper.Shelf(*state_)) {
    if (offer.star && offer.slot == EQUIP_SLOT_PRIMARY_WEAPON) {
      to = std::max(to, offer.star_to);
    }
  }
  EXPECT_GT(to, 15);
}

TEST_F(GearPlanTest, FreeStarReplacementRestoresWithoutConsumingSpare) {
  EquipPrototype weapon = Sword();
  weapon.set_required_level(200);
  weapon.clear_shop_price();
  weapon.add_unsupported_upgrades(UPGRADE_SCROLL);
  weapon.add_unsupported_upgrades(UPGRADE_CUBE);
  weapon.add_unsupported_upgrades(UPGRADE_FLAME);
  Grow(200, weapon);
  CharacterInstance& character = state_->character;
  Equip twenty;
  twenty.set_stars(20);
  character.PickUp(std::make_unique<EquipInstance>(weapon, twenty));
  ASSERT_TRUE(character.Equip(character.inventory().size() - 1));
  for (int i = character.inventory().size() - 1; i >= 0; --i) {
    if (character.inventory().equip_instance(i) != nullptr) {
      character.SellEquip(i);
    }
  }
  character.PickUp(std::make_unique<EquipInstance>(weapon));
  ASSERT_EQ(character.inventory().size(), 1);
  character.AddMeso(100'000'000'000'000LL);
  GearPlan plan;
  plan.free_star_replacement = true;
  plan.cubes = false;
  plan.flames = false;
  GearShopper shopper(plan);
  GearShopper::Candidate offer;
  offer.slot = EQUIP_SLOT_PRIMARY_WEAPON;
  offer.gear = kBossGear;
  offer.star = true;
  offer.star_to = 26;
  GearSpend spend;
  EXPECT_TRUE(shopper.Buy(*state_, offer, spend));
  EXPECT_GT(spend.free_replacements, 0);
  EXPECT_TRUE(spend.held_spares_used.empty());
  EXPECT_EQ(shopper.waiting_count(), 0);
  EXPECT_EQ(character.inventory().size(), 1) << "spare must remain unconsumed";
  const EquipInstance* worn =
      character.WornAt(kBossGear, EQUIP_SLOT_PRIMARY_WEAPON);
  ASSERT_NE(worn, nullptr);
  EXPECT_EQ(worn->stars(), 26);
}

TEST_F(GearPlanTest, UnlimitedMesoAndDiagnosticsTrackConstraints) {
  EquipPrototype weapon = Sword();
  weapon.set_required_level(160);
  weapon.set_shop_price(1000);
  weapon.add_unsupported_upgrades(UPGRADE_SCROLL);
  weapon.add_unsupported_upgrades(UPGRADE_CUBE);
  weapon.add_unsupported_upgrades(UPGRADE_FLAME);
  Grow(200, weapon);
  CharacterInstance& character = state_->character;
  character.SpendMeso(character.meso());
  GearPlan base_plan;
  base_plan.star_ceiling = 10;
  base_plan.cubes = false;
  base_plan.flames = false;
  GearShopper broke(base_plan);
  broke.Spend(*state_);
  EXPECT_TRUE(broke.last_shelf().has_unaffordable_offer);
  EXPECT_EQ(broke.last_shelf().star_slots_blocked_by_meso, 1);

  GearPlan rich_plan = base_plan;
  rich_plan.unlimited_meso = true;
  rich_plan.max_rolls_per_offer = 200;
  GearShopper rich(rich_plan);
  const GearSpend spend = rich.Spend(*state_);
  EXPECT_GT(spend.unlimited_meso_refilled, 0);
  EXPECT_EQ(spend.meso_refused_offers, 0);
  EXPECT_EQ(character.WornAt(kBossGear, EQUIP_SLOT_PRIMARY_WEAPON)->stars(),
            10);
  EXPECT_FALSE(rich.last_shelf().has_unaffordable_offer);
}

TEST_F(GearPlanTest, LastShelfReportsWeaponBlockedWithoutSpare) {
  EquipPrototype weapon = Sword();
  weapon.set_required_level(160);
  weapon.clear_shop_price();
  weapon.add_unsupported_upgrades(UPGRADE_SCROLL);
  weapon.add_unsupported_upgrades(UPGRADE_CUBE);
  weapon.add_unsupported_upgrades(UPGRADE_FLAME);
  Grow(200, weapon);
  CharacterInstance& character = state_->character;
  Equip fifteen;
  fifteen.set_stars(15);
  character.PickUp(std::make_unique<EquipInstance>(weapon, fifteen));
  ASSERT_TRUE(character.Equip(character.inventory().size() - 1));
  for (int i = character.inventory().size() - 1; i >= 0; --i) {
    if (character.inventory().equip_instance(i) != nullptr) {
      character.SellEquip(i);
    }
  }
  character.AddMeso(1'000'000'000'000LL);
  GearPlan plan;
  plan.star_ceiling = 20;
  plan.cubes = false;
  plan.flames = false;
  GearShopper shopper(plan);
  shopper.Spend(*state_);
  EXPECT_EQ(shopper.last_shelf().star_slots_blocked_no_spare, 1);

  EquipPrototype ring;
  ring.set_name("Shop Ring");
  ring.set_equip_slot(EQUIP_SLOT_RING);
  ring.set_required_level(160);
  ring.set_shop_price(1000);
  ring.add_unsupported_upgrades(UPGRADE_SCROLL);
  ring.add_unsupported_upgrades(UPGRADE_CUBE);
  ring.add_unsupported_upgrades(UPGRADE_FLAME);
  ring.mutable_base_stats()->set_str(10);
  character.PickUp(std::make_unique<EquipInstance>(ring));
  ASSERT_TRUE(character.Equip(character.inventory().size() - 1));
  character.SpendMeso(character.meso());
  shopper.Shelf(*state_);  // sets power_per_meso > 0 from Shop Ring
  shopper.Spend(*state_);
  EXPECT_EQ(shopper.last_shelf().star_slots_penalized_no_spare, 1);
}

TEST_F(GearPlanTest, FixBagOverflowSellsMaxedSymbolsAndObsoleteGear) {
  Grow(260);
  CharacterInstance& character = state_->character;
  EquipPrototype symbol;
  symbol.set_name("Sacred Symbol: Carcion");
  symbol.set_equip_slot(EQUIP_SLOT_SYMBOL_CARCION);
  symbol.mutable_sacred_symbol()->set_meso_cost_base(22.2);
  Equip maxed;
  maxed.set_symbol_level(kMaxSacredSymbolLevel);
  character.PickUp(std::make_unique<EquipInstance>(symbol, maxed));
  ASSERT_TRUE(character.Equip(character.inventory().size() - 1));
  for (int i = 0; i < 5; ++i) {
    character.PickUp(std::make_unique<EquipInstance>(symbol));
  }
  // An obsolete lower-level hat while wearing a Lv200 hat.
  EquipPrototype high_hat = Sword();
  high_hat.set_name("High Hat");
  high_hat.set_equip_slot(EQUIP_SLOT_HAT);
  high_hat.set_required_level(200);
  character.PickUp(std::make_unique<EquipInstance>(high_hat));
  ASSERT_TRUE(character.Equip(character.inventory().size() - 1));
  EquipPrototype old_hat = high_hat;
  old_hat.set_name("Old Hat");
  old_hat.set_required_level(140);
  character.PickUp(std::make_unique<EquipInstance>(old_hat));

  character.SpendMeso(character.meso());
  GearShopper{GearPlan()}.Spend(*state_);
  EXPECT_EQ(character.inventory().size(), 0);
}

TEST_F(GearPlanTest, FixBagOverflowRecoversBoomEvenWhenBagIsFull) {
  EquipPrototype earring = Sword();
  earring.set_name("Shop Earring");
  earring.set_equip_slot(EQUIP_SLOT_EARRINGS);
  earring.set_required_level(160);
  earring.set_shop_price(100);
  earring.add_unsupported_upgrades(UPGRADE_SCROLL);
  earring.add_unsupported_upgrades(UPGRADE_CUBE);
  Grow(200);
  CharacterInstance& character = state_->character;
  Equip twenty;
  twenty.set_stars(20);
  character.PickUp(std::make_unique<EquipInstance>(earring, twenty));
  ASSERT_TRUE(character.Equip(character.inventory().size() - 1));
  // Fill bag to 128/128 with maxed Carcion symbols (so bag is completely full).
  EquipPrototype symbol;
  symbol.set_name("Sacred Symbol: Carcion");
  symbol.set_equip_slot(EQUIP_SLOT_SYMBOL_CARCION);
  symbol.mutable_sacred_symbol()->set_meso_cost_base(22.2);
  Equip maxed;
  maxed.set_symbol_level(kMaxSacredSymbolLevel);
  character.PickUp(std::make_unique<EquipInstance>(symbol, maxed));
  ASSERT_TRUE(character.Equip(character.inventory().size() - 1));
  while (!character.inventory().full()) {
    character.PickUp(std::make_unique<EquipInstance>(symbol));
  }
  ASSERT_TRUE(character.inventory().full());
  // Star force until it hits 22* or booms and recovers; piece must stay worn!
  character.AddMeso(1'000'000'000'000LL);
  GearPlan plan;
  plan.cubes = false;
  plan.flames = false;
  plan.star_ceiling = 22;
  GearShopper{plan}.Spend(*state_);
  EXPECT_NE(character.WornAt(kBossGear, EQUIP_SLOT_EARRINGS), nullptr);
  EXPECT_FALSE(character.inventory().full());
}

TEST_F(GearPlanTest, FixBagOverflowCapsSparesPerItemAndSkipsFarmOnlySpares) {
  Grow(200);
  CharacterInstance& character = state_->character;
  EquipPrototype boss_face = Sword();
  boss_face.set_name("Berserked");
  boss_face.set_equip_slot(EQUIP_SLOT_FACE_ACCESSORY);
  boss_face.set_required_level(160);
  boss_face.clear_shop_price();
  EquipPrototype farm_face = boss_face;
  farm_face.set_name("Twilight Mark");
  farm_face.set_required_level(140);

  // Wear Twilight Mark on farm gear and Berserked on boss gear.
  character.PickUp(std::make_unique<EquipInstance>(farm_face));
  ASSERT_TRUE(character.Equip(character.inventory().size() - 1, kFarmGear));
  character.PickUp(std::make_unique<EquipInstance>(boss_face));
  ASSERT_TRUE(character.Equip(character.inventory().size() - 1, kBossGear));

  for (int i = 0; i < 15; ++i) {
    character.PickUp(std::make_unique<EquipInstance>(farm_face));
    character.PickUp(std::make_unique<EquipInstance>(boss_face));
  }
  character.SpendMeso(character.meso());
  GearShopper{GearPlan()}.Spend(*state_);
  int berserked_held = 0;
  int twilight_held = 0;
  for (int page = 0; page < kBankPages; ++page) {
    const InventoryInstance& p = state_->account.bank().page(page);
    for (int i = 0; i < p.size(); ++i) {
      if (p[i].prototype().name() == "Berserked") {
        ++berserked_held;
      } else if (p[i].prototype().name() == "Twilight Mark") {
        ++twilight_held;
      }
    }
  }
  EXPECT_EQ(twilight_held, 0);
  EXPECT_EQ(berserked_held, 8);
  EXPECT_EQ(character.inventory().size(), 0);
}

TEST_F(GearPlanTest, MesoReserveBlocksGearSpendBelowTarget) {
  Grow(200);
  state_->character.AddMeso(10'000'000'000LL - state_->character.meso());
  GearShopper shopper{GearPlan()};
  shopper.SetMesoReserve(50'000'000'000LL);
  GearSpend spend = shopper.Spend(*state_);
  EXPECT_EQ(spend.meso(), 0);
  EXPECT_EQ(state_->character.meso(), 10'000'000'000LL);
}

TEST_F(GearPlanTest, FixBagOverflowSellsSparesOfFullExpUnleveledSymbol) {
  Grow(290);
  CharacterInstance& character = state_->character;
  EquipPrototype tallahart;
  tallahart.set_name("Grand Sacred Symbol: Tallahart");
  tallahart.set_equip_slot(EQUIP_SLOT_SYMBOL_TALLAHART);
  tallahart.mutable_sacred_symbol()->set_meso_cost_base(39.8);
  tallahart.mutable_sacred_symbol()->set_grand(true);
  // Lv1 symbol whose EXP already fills SymbolExpRoom up to max level:
  // CombineSymbols refuses to absorb any more copies even though level < 11.
  Equip full_exp;
  full_exp.set_symbol_level(1);
  full_exp.set_symbol_exp(SymbolExpRoom(tallahart, 1));
  character.PickUp(std::make_unique<EquipInstance>(tallahart, full_exp));
  ASSERT_TRUE(character.Equip(character.inventory().size() - 1));
  for (int i = 0; i < 5; ++i) {
    character.PickUp(std::make_unique<EquipInstance>(tallahart));
  }
  character.SpendMeso(character.meso());
  GearShopper{GearPlan()}.Spend(*state_);
  EXPECT_EQ(character.inventory().size(), 0);
}

TEST_F(GearPlanTest, Level230WithUnder10BStillBuysHigherRoiGearNotFrozen) {
  GrowScrollableSword();
  // Raise to Lv230 (Other Consumables unlock) with a boss target and <10B meso.
  CharacterInstance& character = state_->character;
  while (character.proto().level() < 230) {
    character.LevelUp();
  }
  while (character.AllocateStat(STAT_FIELD_STR, 1)) {
  }
  Mob target = SnailMob();
  target.set_name("Boss");
  target.set_level(230);
  target.set_max_hp(1'000'000'000'000LL);
  target.set_boss(true);
  target.set_pdr(50);
  state_->mobs["boss"] = target;
  Boss boss;
  boss.set_name("Boss");
  BossDifficulty* normal = boss.add_difficulties();
  normal->set_name("Normal");
  normal->set_unlock_level(230);
  normal->set_time_limit_seconds(1800);
  BossPhase* phase = normal->add_phases();
  Spawn* spawn = phase->add_spawns();
  spawn->set_mob("boss");
  spawn->add_spots()->set_x(2);
  ArenaSpot* stand = phase->add_player_spots();
  stand->set_x(2);
  stand->set_y(1);
  state_->bosses["boss"] = boss;

  // Give 1B (<10B permanent price of Other Consumables): cheap scrolls have far
  // higher damage per meso and must not be frozen behind Other Consumables.
  character.SpendMeso(character.meso());
  character.AddMeso(1'000'000'000LL);
  GearPlan plan;
  plan.cubes = false;
  plan.flames = false;
  plan.buy_consumables = true;
  GearShopper shopper{plan};
  shopper.Shelf(*state_);  // prime slot_rate_ for clean_slates scroll offers
  GearSpend spend = shopper.Spend(*state_);
  EXPECT_GT(spend.slots_filled, 0);
  EXPECT_GT(spend.scrolls, 0);
  EXPECT_EQ(spend.consumable_unlocks, 0);
  EXPECT_FALSE(character.ConsumableOwned(CONSUMABLE_TYPE_OTHER_CONSUMABLES));
}

TEST_F(GearPlanTest, OtherConsumablesCompetesOnShelfAndBuysWhenAffordable) {
  EquipPrototype weapon = Sword();
  weapon.set_required_level(200);
  weapon.add_unsupported_upgrades(UPGRADE_SCROLL);
  weapon.add_unsupported_upgrades(UPGRADE_CUBE);
  weapon.add_unsupported_upgrades(UPGRADE_FLAME);
  Grow(230, weapon);
  CharacterInstance& character = state_->character;
  Mob target = SnailMob();
  target.set_name("Boss");
  target.set_level(230);
  target.set_max_hp(1'000'000'000'000LL);
  target.set_boss(true);
  target.set_pdr(50);
  state_->mobs["boss"] = target;
  Boss boss;
  boss.set_name("Boss");
  BossDifficulty* normal = boss.add_difficulties();
  normal->set_name("Normal");
  normal->set_unlock_level(230);
  normal->set_time_limit_seconds(1800);
  BossPhase* phase = normal->add_phases();
  Spawn* spawn = phase->add_spawns();
  spawn->set_mob("boss");
  spawn->add_spots()->set_x(2);
  ArenaSpot* stand = phase->add_player_spots();
  stand->set_x(2);
  stand->set_y(1);
  state_->bosses["boss"] = boss;

  // Give a 22* weapon so 23* star attempts are lower ROI than 10B Other
  // Consumables. At 5B meso the shopper must hold back lower-ROI stars to save
  // for Other Consumables; once at 10B it buys and activates it immediately.
  Equip starred;
  starred.set_stars(22);
  character.PickUp(std::make_unique<EquipInstance>(weapon, starred));
  ASSERT_TRUE(character.Equip(character.inventory().size() - 1));
  const int64_t price =
      ConsumableInfoFor(CONSUMABLE_TYPE_OTHER_CONSUMABLES)->permanent_price;
  character.SpendMeso(character.meso());
  character.AddMeso(price / 2);

  GearPlan plan;
  plan.cubes = false;
  plan.flames = false;
  plan.buy_consumables = true;
  GearShopper shopper(plan);
  GearSpend saved_pass = shopper.Spend(*state_);
  EXPECT_EQ(saved_pass.stars, 0);
  EXPECT_EQ(saved_pass.consumable_unlocks, 0);
  EXPECT_EQ(character.meso(), price / 2);
  EXPECT_FALSE(character.ConsumableOwned(CONSUMABLE_TYPE_OTHER_CONSUMABLES));

  character.AddMeso(price - character.meso());
  GearSpend bought_pass = shopper.Spend(*state_);
  EXPECT_EQ(bought_pass.consumable_unlocks, price);
  EXPECT_EQ(bought_pass.meso(), 0);
  EXPECT_TRUE(character.ConsumableOwned(CONSUMABLE_TYPE_OTHER_CONSUMABLES));
  EXPECT_TRUE(character.ConsumableActive(CONSUMABLE_TYPE_OTHER_CONSUMABLES));
}

TEST_F(GearPlanTest, RecoverWaitingClaimsTokensBeforeOutfitCraftsFreshPiece) {
  PolicyConfig legacy;
  legacy.safe_stars = false;
  ScopedPolicy scoped(legacy);
  EquipPrototype eternal_hat = Sword();
  eternal_hat.set_name("Eternal Hat");
  eternal_hat.set_equip_slot(EQUIP_SLOT_HAT);
  eternal_hat.set_required_level(250);
  eternal_hat.clear_shop_price();
  eternal_hat.add_unsupported_upgrades(UPGRADE_SCROLL);
  eternal_hat.add_unsupported_upgrades(UPGRADE_CUBE);
  TokenPrice* price = eternal_hat.add_token_prices();
  price->set_token_item("kalos_token");
  price->set_count(10);

  Grow(260);
  CharacterInstance& character = state_->character;
  ItemPrototype token;
  token.set_name("Kalos Token");
  token.set_kind(ITEM_KIND_TOKEN);
  token.set_currency_mark("K");
  state_->items["kalos_token"] = token;
  state_->equips["eternal_hat"] = eternal_hat;

  // Equip a 20* Eternal Hat with a Legendary potential and boom it with no
  // spares so the trace waits in the bag and shopper.waiting() tracks it.
  Equip twenty;
  twenty.set_stars(20);
  twenty.mutable_main_potential()->set_rank(POTENTIAL_RANK_LEGENDARY);
  character.PickUp(std::make_unique<EquipInstance>(eternal_hat, twenty));
  ASSERT_TRUE(character.Equip(character.inventory().size() - 1));
  for (int i = character.inventory().size() - 1; i >= 0; --i) {
    if (character.inventory().equip_instance(i) != nullptr) {
      character.SellEquip(i);
    }
  }
  character.AddMeso(1'000'000'000'000'000LL);
  GearShopper shopper{GearPlan()};
  GearShopper::Candidate offer;
  offer.slot = EQUIP_SLOT_HAT;
  offer.gear = kBossGear;
  offer.star = true;
  offer.star_to = 30;
  GearSpend boom_spend;
  ASSERT_TRUE(shopper.Buy(*state_, offer, boom_spend));
  ASSERT_EQ(character.WornAt(kFarmGear, EQUIP_SLOT_HAT), nullptr);
  ASSERT_EQ(shopper.waiting().size(), 1);

  // When 10 tokens arrive, RecoverWaiting before Outfit must spend them on
  // restoring the starred/Legendary trace rather than letting Outfit craft a
  // fresh 0* piece.
  character.AddItem(state_->items.at("kalos_token"), 10);
  GearSpend recovered = shopper.RecoverWaiting(*state_);
  EXPECT_EQ(recovered.booms, 1);
  EXPECT_EQ(shopper.life().booms, 1);
  EXPECT_TRUE(shopper.waiting().empty());
  EXPECT_EQ(character.CountItem(state_->items.at("kalos_token")), 0);

  Outfit(*state_, /*budget=*/true, EQUIP_TYPE_ONE_HANDED_SWORD);
  const EquipInstance* worn = character.WornAt(kFarmGear, EQUIP_SLOT_HAT);
  ASSERT_NE(worn, nullptr);
  EXPECT_EQ(worn->prototype().name(), "Eternal Hat");
  EXPECT_GE(worn->stars(), EquipInstance::RecoveryStars(20));
  EXPECT_EQ(worn->equip_state().main_potential().rank(),
            POTENTIAL_RANK_LEGENDARY);
  int traces = 0;
  for (int i = 0; i < character.inventory().size(); ++i) {
    traces += character.inventory().equip_instance(i) == nullptr;
  }
  EXPECT_EQ(traces, 0);

  // Subsequent tokens must not cause Outfit to craft a duplicate hat.
  character.AddItem(state_->items.at("kalos_token"), 10);
  Outfit(*state_, /*budget=*/true, EQUIP_TYPE_ONE_HANDED_SWORD);
  EXPECT_EQ(character.CountItem(state_->items.at("kalos_token")), 10);
}

TEST_F(GearPlanTest, RecoverWaitingPrunesStaleEntries) {
  PolicyConfig legacy;
  legacy.safe_stars = false;
  ScopedPolicy scoped(legacy);
  auto boom_into_waiting = [this](const EquipPrototype& proto, int stars) {
    CharacterInstance& character = state_->character;
    Equip eq;
    eq.set_stars(stars);
    character.PickUp(std::make_unique<EquipInstance>(proto, eq));
    EXPECT_TRUE(character.Equip(character.inventory().size() - 1));
    for (int i = character.inventory().size() - 1; i >= 0; --i) {
      if (character.inventory().equip_instance(i) != nullptr) {
        character.SellEquip(i);
      }
    }
    character.AddMeso(1'000'000'000'000'000LL);
    auto shopper = std::make_unique<GearShopper>(GearPlan());
    GearShopper::Candidate offer;
    offer.slot = proto.equip_slot();
    offer.gear = kBossGear;
    offer.star = true;
    offer.star_to = 30;
    GearSpend spend;
    EXPECT_TRUE(shopper->Buy(*state_, offer, spend));
    EXPECT_EQ(shopper->waiting().size(), 1);
    return shopper;
  };

  EquipPrototype arcane_hat = Sword();
  arcane_hat.set_name("Arcane Hat");
  arcane_hat.set_equip_slot(EQUIP_SLOT_HAT);
  arcane_hat.set_required_level(200);
  arcane_hat.clear_shop_price();
  arcane_hat.add_unsupported_upgrades(UPGRADE_SCROLL);
  arcane_hat.add_unsupported_upgrades(UPGRADE_CUBE);

  EquipPrototype eternal_hat = arcane_hat;
  eternal_hat.set_name("Eternal Hat");
  eternal_hat.set_required_level(250);
  TokenPrice* price = eternal_hat.add_token_prices();
  price->set_token_item("kalos_token");
  price->set_count(10);

  // Case 1: trace removed from bag -> waiting_ entry is pruned.
  Grow(260);
  ItemPrototype token;
  token.set_name("Kalos Token");
  token.set_kind(ITEM_KIND_TOKEN);
  token.set_currency_mark("K");
  state_->items["kalos_token"] = token;
  {
    std::unique_ptr<GearShopper> shopper = boom_into_waiting(eternal_hat, 20);
    for (int i = state_->character.inventory().size() - 1; i >= 0; --i) {
      if (state_->character.inventory().equip_instance(i) == nullptr) {
        state_->character.SellEquip(i);
      }
    }
    shopper->RecoverWaiting(*state_);
    EXPECT_TRUE(shopper->waiting().empty());
  }

  // Case 2: strictly higher-level gear already worn -> stale lower-tier entry
  // is pruned instead of overwriting the higher-level piece.
  Grow(260);
  state_->items["kalos_token"] = token;
  {
    std::unique_ptr<GearShopper> shopper = boom_into_waiting(arcane_hat, 20);
    state_->character.PickUp(std::make_unique<EquipInstance>(eternal_hat));
    ASSERT_TRUE(
        state_->character.Equip(state_->character.inventory().size() - 1));
    state_->character.PickUp(std::make_unique<EquipInstance>(arcane_hat));
    shopper->RecoverWaiting(*state_);
    EXPECT_TRUE(shopper->waiting().empty());
    ASSERT_NE(state_->character.WornAt(kFarmGear, EQUIP_SLOT_HAT), nullptr);
    EXPECT_EQ(
        state_->character.WornAt(kFarmGear, EQUIP_SLOT_HAT)->prototype().name(),
        "Eternal Hat");
  }

  // Case 3: same-name replacement already worn at >= trace recovery stars ->
  // stale entry is pruned without spending tokens or downgrading stars.
  Grow(260);
  state_->items["kalos_token"] = token;
  {
    std::unique_ptr<GearShopper> shopper = boom_into_waiting(eternal_hat, 20);
    int trace_recovery = 0;
    for (int i = 0; i < state_->character.inventory().size(); ++i) {
      if (state_->character.inventory().equip_instance(i) == nullptr) {
        trace_recovery = std::max(
            trace_recovery, EquipInstance::RecoveryStars(
                                state_->character.inventory()[i].stars()));
      }
    }
    const int replacement_stars = trace_recovery + 1;
    Equip replacement;
    replacement.set_stars(replacement_stars);
    state_->character.PickUp(
        std::make_unique<EquipInstance>(eternal_hat, replacement));
    ASSERT_TRUE(
        state_->character.Equip(state_->character.inventory().size() - 1));
    state_->character.AddItem(state_->items.at("kalos_token"), 10);
    shopper->RecoverWaiting(*state_);
    EXPECT_TRUE(shopper->waiting().empty());
    EXPECT_EQ(state_->character.CountItem(state_->items.at("kalos_token")), 10);
    EXPECT_EQ(state_->character.WornAt(kFarmGear, EQUIP_SLOT_HAT)->stars(),
              replacement_stars);
  }
}

TEST_F(GearPlanTest, RecoverWaitingKeepsSplitBossTraceWhenFarmWearsSameItem) {
  PolicyConfig legacy;
  legacy.safe_stars = false;
  ScopedPolicy scoped(legacy);
  EquipPrototype face = Sword();
  face.set_name("Berserked");
  face.set_equip_slot(EQUIP_SLOT_FACE_ACCESSORY);
  face.set_required_level(160);
  face.clear_shop_price();
  face.add_unsupported_upgrades(UPGRADE_SCROLL);
  face.add_unsupported_upgrades(UPGRADE_CUBE);

  Grow(260);
  CharacterInstance& character = state_->character;
  // Farm preset wears a 19* copy; boss preset wears its own 20* copy.
  Equip farm_eq;
  farm_eq.set_stars(19);
  character.PickUp(std::make_unique<EquipInstance>(face, farm_eq));
  ASSERT_TRUE(character.Equip(character.inventory().size() - 1, kFarmGear));
  Equip boss_eq;
  boss_eq.set_stars(20);
  boss_eq.mutable_main_potential()->set_rank(POTENTIAL_RANK_LEGENDARY);
  character.PickUp(std::make_unique<EquipInstance>(face, boss_eq));
  ASSERT_TRUE(character.Equip(character.inventory().size() - 1, kBossGear));
  for (int i = character.inventory().size() - 1; i >= 0; --i) {
    if (character.inventory().equip_instance(i) != nullptr) {
      character.SellEquip(i);
    }
  }

  // Boom the boss preset's own copy with no spares. kBossGear now inherits
  // kFarmGear's 19* copy, so RecoverWaiting must NOT treat the kBossGear
  // entry as stale.
  character.AddMeso(1'000'000'000'000'000LL);
  GearShopper shopper{GearPlan()};
  GearShopper::Candidate offer;
  offer.slot = EQUIP_SLOT_FACE_ACCESSORY;
  offer.gear = kBossGear;
  offer.star = true;
  offer.star_to = 30;
  GearSpend spend;
  ASSERT_TRUE(shopper.Buy(*state_, offer, spend));
  ASSERT_TRUE(character.InheritsSlot(kBossGear, EQUIP_SLOT_FACE_ACCESSORY));
  ASSERT_EQ(shopper.waiting().size(), 1);

  // Calling RecoverWaiting with no spare yet must keep the kBossGear entry.
  shopper.RecoverWaiting(*state_);
  EXPECT_EQ(shopper.waiting().size(), 1);

  // Once a spare drops, RecoverWaiting restores kBossGear's own Legendary copy.
  character.PickUp(std::make_unique<EquipInstance>(face));
  shopper.RecoverWaiting(*state_);
  EXPECT_TRUE(shopper.waiting().empty());
  EXPECT_FALSE(character.InheritsSlot(kBossGear, EQUIP_SLOT_FACE_ACCESSORY));
  const EquipInstance* boss_worn =
      character.WornAt(kBossGear, EQUIP_SLOT_FACE_ACCESSORY);
  ASSERT_NE(boss_worn, nullptr);
  EXPECT_EQ(boss_worn->equip_state().main_potential().rank(),
            POTENTIAL_RANK_LEGENDARY);
}

TEST_F(GearPlanTest, PolicySafeStarsCountsBoxAndPickBoxSparesAndRecoversBoom) {
  EquipPrototype helm = Sword();
  helm.set_name("Eternal Archer Hat");
  helm.set_equip_slot(EQUIP_SLOT_HAT);
  helm.set_required_level(250);
  helm.clear_shop_price();
  helm.add_unsupported_upgrades(UPGRADE_SCROLL);
  helm.add_unsupported_upgrades(UPGRADE_CUBE);
  TokenPrice* price = helm.add_token_prices();
  price->set_token_item("kalos_token");
  price->set_count(10);
  Grow(250);
  state_->equips["eternal_hat"] = helm;

  ItemPrototype pick_box;
  pick_box.set_name("Divine Eternal Armor Box");
  pick_box.mutable_pick_box()->add_equips("Eternal Archer Hat");
  pick_box.mutable_pick_box()->add_equips("Eternal Archer Hood");
  state_->items["divine_eternal_armor_box"] = pick_box;

  ItemPrototype token_box;
  token_box.set_name("Armor Box");
  token_box.mutable_box()->add_token_items("kalos_token");
  token_box.mutable_box()->add_slots(EQUIP_SLOT_HAT);
  state_->items["armor_box"] = token_box;

  CharacterInstance& character = state_->character;
  Equip twenty;
  twenty.set_stars(20);
  character.PickUp(std::make_unique<EquipInstance>(helm, twenty));
  ASSERT_TRUE(character.Equip(character.inventory().size() - 1));
  for (int i = character.inventory().size() - 1; i >= 0; --i) {
    if (character.inventory().equip_instance(i) != nullptr) {
      character.SellEquip(i);
    }
  }
  character.AddMeso(1'000'000'000'000LL);
  GearShopper shopper{GearPlan()};
  auto max_star_to = [&]() {
    int best = 0;
    for (const GearShopper::Candidate& offer : shopper.Shelf(*state_)) {
      if (offer.star && offer.slot == EQUIP_SLOT_HAT) {
        best = std::max(best, offer.star_to);
      }
    }
    return best;
  };
  // With 0 spares, uncovered booms above 15* are refused.
  EXPECT_EQ(max_star_to(), 0);

  // Adding a pick_box (Divine Eternal Armor Box) unlocks starring up to 22*.
  character.AddItem(pick_box, 1);
  const int with_pick_box = max_star_to();
  EXPECT_GT(with_pick_box, 20);
  EXPECT_LE(with_pick_box, 22);

  // Removing pick_box and adding a regular token box also unlocks starring.
  ASSERT_TRUE(character.SpendItem(pick_box.name(), 1));
  character.AddItem(token_box, 1);
  EXPECT_GT(max_star_to(), 20);

  // Boom recovery opens a pick_box on demand when no spare sits in bag/bank.
  ASSERT_TRUE(character.SpendItem(token_box.name(), 1));
  character.AddItem(pick_box, 10);
  GearShopper::Candidate push;
  push.slot = EQUIP_SLOT_HAT;
  push.gear = kBossGear;
  push.star = true;
  push.star_to = 22;
  GearSpend spend;
  EXPECT_TRUE(shopper.Buy(*state_, push, spend));
  ASSERT_NE(character.WornAt(kBossGear, EQUIP_SLOT_HAT), nullptr);
  EXPECT_EQ(character.WornAt(kBossGear, EQUIP_SLOT_HAT)->stars(), 22);
}

TEST_F(GearPlanTest,
       PolicySacredForceOffersSacredSymbolsForBossAndGrandIncome) {
  Grow(260);
  CharacterInstance& character = state_->character;
  Boss seren;
  seren.set_name("Seren");
  BossDifficulty* diff = seren.add_difficulties();
  diff->set_name("Extreme");
  diff->set_sacred_power(50);
  BossPhase* phase = diff->add_phases();
  Spawn* spawn = phase->add_spawns();
  spawn->set_mob("seren_mob");
  spawn->set_count(1);
  Mob seren_mob;
  seren_mob.set_name("Seren");
  seren_mob.set_level(260);
  seren_mob.set_max_hp(1'000'000'000LL);
  state_->mobs["seren_mob"] = seren_mob;
  state_->bosses["seren"] = seren;

  EquipPrototype cernium;
  cernium.set_name("Sacred Symbol: Cernium");
  cernium.set_equip_slot(EQUIP_SLOT_SYMBOL_CERNIUM);
  cernium.mutable_sacred_symbol()->set_meso_cost_base(13.2);
  cernium.mutable_sacred_symbol()->set_boss("seren");
  Equip cernium_state;
  cernium_state.set_symbol_level(10);
  cernium_state.set_symbol_exp(SymbolExpToNextLevel(cernium, 10));
  character.PickUp(std::make_unique<EquipInstance>(cernium, cernium_state));
  ASSERT_TRUE(character.Equip(character.inventory().size() - 1));

  EquipPrototype tallahart;
  tallahart.set_name("Grand Sacred Symbol: Tallahart");
  tallahart.set_equip_slot(EQUIP_SLOT_SYMBOL_TALLAHART);
  tallahart.mutable_sacred_symbol()->set_meso_cost_base(39.8);
  tallahart.mutable_sacred_symbol()->set_grand(true);
  Equip tallahart_state;
  tallahart_state.set_symbol_level(1);
  tallahart_state.set_symbol_exp(SymbolExpToNextLevel(tallahart, 1));
  character.PickUp(std::make_unique<EquipInstance>(tallahart, tallahart_state));
  ASSERT_TRUE(character.Equip(character.inventory().size() - 1));

  CubeIncome income;
  income.seconds_left = 100.0 * 86400.0;
  income.rate = [](double meso_bonus, double drop_pct) {
    return 100'000.0 * (1.0 + meso_bonus + 0.5 * drop_pct);
  };

  auto check_shelf = [&](bool enabled) {
    PolicyConfig cfg;
    cfg.sacred_force = enabled;
    ScopedPolicy scoped(cfg);
    GearShopper shopper{GearPlan()};
    shopper.yardstick().Aim({"seren", 0});
    shopper.SetIncome(income);
    bool has_force_run = false;
    double grand_gain = 0.0;
    double cernium_gain = 0.0;
    for (const GearShopper::Candidate& offer : shopper.Shelf(*state_)) {
      if (!offer.symbol_run.empty()) {
        has_force_run = true;
      } else if (offer.symbol && offer.slot == EQUIP_SLOT_SYMBOL_TALLAHART) {
        grand_gain = offer.gain;
      } else if (offer.symbol && offer.slot == EQUIP_SLOT_SYMBOL_CERNIUM) {
        cernium_gain = offer.gain;
      }
    }
    return std::tuple{has_force_run, grand_gain, cernium_gain};
  };

  const auto [base_run, base_grand, base_cernium] = check_shelf(false);
  const auto [fix_run, fix_grand, fix_cernium] = check_shelf(true);
  EXPECT_FALSE(base_run);
  EXPECT_EQ(base_grand, 0.0);
  EXPECT_TRUE(fix_run);
  EXPECT_GT(fix_grand, 0.0);
  EXPECT_GT(fix_cernium, base_cernium * 1.5);
}

TEST_F(GearPlanTest, PolicyUnblock23StarAvoidsDeadlockOnUnstarrable21Star) {
  Grow(260);
  CharacterInstance& character = state_->character;
  EquipPrototype hat = Sword();
  hat.set_name("Test Eternal Hat");
  hat.set_equip_slot(EQUIP_SLOT_HAT);
  hat.set_required_level(250);
  hat.clear_shop_price();
  hat.add_unsupported_upgrades(UPGRADE_SCROLL);
  hat.add_unsupported_upgrades(UPGRADE_CUBE);

  EquipPrototype belt = Sword();
  belt.set_name("Test Pitched Belt");
  belt.set_equip_slot(EQUIP_SLOT_BELT);
  belt.set_required_level(200);
  belt.clear_shop_price();
  belt.add_unsupported_upgrades(UPGRADE_SCROLL);
  belt.add_unsupported_upgrades(UPGRADE_CUBE);

  Equip hat_state;
  hat_state.set_stars(21);
  character.PickUp(std::make_unique<EquipInstance>(hat, hat_state));
  ASSERT_TRUE(character.Equip(character.inventory().size() - 1));

  Equip belt_state;
  belt_state.set_stars(22);
  character.PickUp(std::make_unique<EquipInstance>(belt, belt_state));
  ASSERT_TRUE(character.Equip(character.inventory().size() - 1));

  // Give belt 10 spares so 22->23* is covered, and hat only 1 spare
  // (below StarForceRunTo(250, 21, 22).booms, so 21->22* cannot start yet).
  for (int i = 0; i < 10; ++i) {
    character.PickUp(std::make_unique<EquipInstance>(belt, Equip()));
  }
  character.PickUp(std::make_unique<EquipInstance>(hat, Equip()));
  character.AddMeso(1'000'000'000'000LL);

  auto has_23_belt = [&](bool unblock) {
    PolicyConfig cfg;
    cfg.safe_stars = true;
    cfg.unblock_23star = unblock;
    ScopedPolicy scoped(cfg);
    GearShopper shopper{GearPlan()};
    for (const GearShopper::Candidate& offer : shopper.Shelf(*state_)) {
      if (offer.star && offer.slot == EQUIP_SLOT_BELT && offer.star_to >= 23) {
        return true;
      }
    }
    return false;
  };
  EXPECT_FALSE(has_23_belt(false));
  EXPECT_TRUE(has_23_belt(true));

  // Once the 21* hat has enough spares to attempt 21->22*, 23* on the belt
  // waits until the hat finishes 22*.
  for (int i = 0; i < 4; ++i) {
    character.PickUp(std::make_unique<EquipInstance>(hat, Equip()));
  }
  EXPECT_FALSE(has_23_belt(true));
}

TEST_F(GearPlanTest, PolicyRoiBudgetCapsFarmStarsAt10AndKeepsShelfRateNonZero) {
  EquipPrototype fixed_weapon = Sword();
  fixed_weapon.add_unsupported_upgrades(UPGRADE_SCROLL);
  fixed_weapon.add_unsupported_upgrades(UPGRADE_STAR_FORCE);
  fixed_weapon.add_unsupported_upgrades(UPGRADE_CUBE);
  fixed_weapon.add_unsupported_upgrades(UPGRADE_FLAME);
  Grow(260, fixed_weapon);
  CharacterInstance& character = state_->character;
  EquipPrototype ring = Sword();
  ring.set_name("Test Boss Ring");
  ring.set_equip_slot(EQUIP_SLOT_RING);
  ring.set_required_level(160);
  ring.set_shop_price(100'000'000LL);
  ring.add_unsupported_upgrades(UPGRADE_SCROLL);
  ring.add_unsupported_upgrades(UPGRADE_FLAME);

  Equip boss_state;
  boss_state.set_stars(22);
  character.PickUp(std::make_unique<EquipInstance>(ring, boss_state));
  ASSERT_TRUE(character.Equip(character.inventory().size() - 1, kBossGear));

  Equip farm_state;
  farm_state.set_stars(10);
  character.PickUp(std::make_unique<EquipInstance>(ring, farm_state));
  ASSERT_TRUE(character.Equip(character.inventory().size() - 1, kFarmGear));

  // Add enough spares so 22->23* is offered, with cash too small to afford 23*.
  for (int i = 0; i < 10; ++i) {
    character.PickUp(std::make_unique<EquipInstance>(ring, Equip()));
  }
  character.AddMeso(1'000'000'000LL);

  CubeIncome income;
  income.seconds_left = 100.0 * 86400.0;
  income.rate = [](double meso_bonus, double drop_pct) {
    return 100'000.0 * (1.0 + meso_bonus + 0.5 * drop_pct);
  };

  auto check = [&](bool enabled) {
    PolicyConfig cfg;
    cfg.roi_budget = enabled;
    ScopedPolicy scoped(cfg);
    GearShopper shopper{GearPlan()};
    shopper.SetIncome(income);
    bool farm_star_offered = false;
    bool boss_cube_offered = false;
    for (const GearShopper::Candidate& offer : shopper.Shelf(*state_)) {
      if (offer.star && offer.gear == kFarmGear) {
        farm_star_offered = true;
      }
      if (offer.cube && offer.gear == kBossGear) {
        boss_cube_offered = true;
      }
    }
    return std::tuple{farm_star_offered, boss_cube_offered,
                      shopper.power_per_meso()};
  };

  const auto [off_farm_star, off_boss_cube, off_ppm] = check(false);
  const auto [on_farm_star, on_boss_cube, on_ppm] = check(true);
  EXPECT_TRUE(off_farm_star);
  EXPECT_FALSE(on_farm_star);
  EXPECT_TRUE(on_boss_cube);
  EXPECT_GT(on_ppm, 0.0);
}

}  // namespace
}  // namespace ms
