#include "src/character/character_stats.h"

#include <gtest/gtest.h>

#include <map>
#include <memory>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include "src/character/account/familiar.h"
#include "src/character/account/guild.h"
#include "src/character/account/legion.h"
#include "src/character/consumables.h"
#include "src/character/force/symbol.h"
#include "src/character/inner_ability.h"
#include "src/character/matrix/v_matrix.h"
#include "src/character/skill_placement.h"
#include "src/item/equip_instance.h"
#include "src/protos/character.pb.h"
#include "src/protos/equip.pb.h"
#include "src/protos/familiar.pb.h"
#include "src/protos/legion.pb.h"
#include "src/protos/skill.pb.h"
#include "src/skill_catalog.h"
#include "src/testing/data_files.h"
#include "src/testing/prototypes.h"

namespace ms {
namespace {

// Gives `proto` a Meso line in every Inner Ability preset, so the ability
// open from level 50 moves no stat a test reads. Left empty, it would get the
// default All Stats lines.
void NeutralAbility(Character& proto) {
  for (int i = 0; i < kNumStatPresets; ++i) {
    PresetOf(*proto.mutable_inner_ability(), StatPresetAt(i))
        .add_lines()
        ->set_type(ABILITY_LINE_TYPE_MESO);
  }
}

// A level-`level` character with `hp` HP from AP and enough 1st-job SP to max
// anything the tests learn, with a neutral Inner Ability.
CharacterInstance MakeCharacter(std::mt19937& rng, int level, int hp,
                                int mp = 0) {
  Character proto;
  proto.set_level(level);
  proto.set_job(JOB_SWORDMAN);
  proto.set_job_stage(1);
  proto.mutable_allocated_stats()->set_hp(hp);
  proto.mutable_allocated_stats()->set_mp(mp);
  (*proto.mutable_sp_by_stage())[1] = 100;
  NeutralAbility(proto);
  return CharacterInstance(rng, std::move(proto));
}

// Equips an armor item with `max_hp` and `def`. It uses the weapon slot, which
// none of these tests needs for anything else.
void EquipArmor(CharacterInstance& character, int max_hp, int def,
                int max_mp = 0) {
  EquipPrototype armor;
  armor.set_name("Armor");
  armor.set_equip_slot(EQUIP_SLOT_PRIMARY_WEAPON);
  armor.mutable_base_stats()->set_max_hp(max_hp);
  armor.mutable_base_stats()->set_max_mp(max_mp);
  armor.mutable_base_stats()->set_def(def);
  character.PickUp(std::make_unique<EquipInstance>(armor));
  character.Equip(0);
}

// Puts a weapon of `type` in the character's hand, for skills that check the
// weapon.
void EquipWeapon(CharacterInstance& character, EquipType type) {
  EquipPrototype weapon;
  weapon.set_name("Weapon");
  weapon.set_equip_slot(EQUIP_SLOT_PRIMARY_WEAPON);
  weapon.set_equip_type(type);
  character.PickUp(std::make_unique<EquipInstance>(weapon));
  character.Equip(character.inventory().size() - 1);
}

// A weapon with attack, so combat power has something to change.
void EquipAttackWeapon(CharacterInstance& character) {
  EquipPrototype weapon;
  weapon.set_name("Bow");
  weapon.set_equip_slot(EQUIP_SLOT_PRIMARY_WEAPON);
  weapon.mutable_base_stats()->set_attack(80);
  character.PickUp(std::make_unique<EquipInstance>(weapon));
  character.Equip(character.inventory().size() - 1);
}

// A character with the four primary stats set directly. These tests care about
// the stats, not how much AP it took.
CharacterInstance MakeStatCharacter(std::mt19937& rng, int str, int dex,
                                    int int_, int luk) {
  Character proto;
  proto.set_level(1);
  proto.set_job(JOB_SWORDMAN);
  proto.set_job_stage(1);
  AllocatedStats* stats = proto.mutable_allocated_stats();
  stats->set_str(str);
  stats->set_dex(dex);
  stats->set_int_(int_);
  stats->set_luk(luk);
  (*proto.mutable_sp_by_stage())[1] = 100;
  return CharacterInstance(rng, std::move(proto));
}

// A ring with STR, for checking whether worn stats count.
void EquipStrRing(CharacterInstance& character, int str) {
  EquipPrototype ring;
  ring.set_name("Ring");
  ring.set_equip_slot(EQUIP_SLOT_PRIMARY_WEAPON);
  ring.mutable_base_stats()->set_str(str);
  character.PickUp(std::make_unique<EquipInstance>(ring));
  character.Equip(0);
}

// MP Boost as the wiki states it: Max MP +x%, MP +(20+5x) per character level.
Skill MpBoost() {
  Skill skill;
  skill.set_name("MP Boost");
  skill.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(skill, JOB_ADVANCEMENT_SWORDMAN);
  skill.set_max_level(20);
  skill.mutable_base()->set_max_mp_pct(0.01);
  skill.mutable_base()->set_max_mp_per_level(25);
  skill.mutable_per_level()->set_max_mp_pct(0.01);
  skill.mutable_per_level()->set_max_mp_per_level(5);
  return skill;
}

// Shaped like Nimble Body (+1 LUK per level) but put in the warrior's book.
// These tests are about how a lever combines, not whose book it is in, and this
// character can't learn another job's skill.
Skill NimbleBody() {
  Skill skill;
  skill.set_name("Nimble Body");
  skill.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(skill, JOB_ADVANCEMENT_SWORDMAN);
  skill.set_max_level(20);
  skill.mutable_base()->set_luk(1);
  skill.mutable_per_level()->set_luk(1);
  return skill;
}

// Physical Training as the wiki states it: +6 STR and +6 DEX per level.
Skill PhysicalTraining() {
  Skill skill;
  skill.set_name("Physical Training");
  skill.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(skill, JOB_ADVANCEMENT_SWORDMAN);
  skill.set_max_level(5);
  skill.mutable_base()->set_str(6);
  skill.mutable_base()->set_dex(6);
  skill.mutable_per_level()->set_str(6);
  skill.mutable_per_level()->set_dex(6);
  return skill;
}

// Weapon Mastery as the wiki states it: mastery 10 + 4*L percent.
Skill WeaponMastery() {
  Skill skill;
  skill.set_name("Weapon Mastery");
  skill.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(skill, JOB_ADVANCEMENT_SWORDMAN);
  skill.set_max_level(10);
  skill.mutable_base()->set_mastery(0.14);
  skill.mutable_per_level()->set_mastery(0.04);
  return skill;
}

// Final Attack as the wiki states it for a Spearman: a 2*L% chance of an extra
// hit of 2 lines at (60+L)%.
Skill FinalAttack() {
  Skill skill;
  skill.set_name("Final Attack");
  skill.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(skill, JOB_ADVANCEMENT_SWORDMAN);
  skill.set_max_level(20);
  skill.mutable_base()->set_final_attack_chance(0.02);
  skill.mutable_base()->set_final_attack_pct(1.22);
  skill.mutable_per_level()->set_final_attack_chance(0.02);
  skill.mutable_per_level()->set_final_attack_pct(0.02);
  return skill;
}

// Shaped like Archery Mastery: +1 attack speed stage, flat at every level. Put
// in the warrior's book for the same reason as Nimble Body.
Skill ArcheryMastery() {
  Skill skill;
  skill.set_name("Archery Mastery");
  skill.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(skill, JOB_ADVANCEMENT_SWORDMAN);
  skill.set_max_level(15);
  skill.mutable_base()->set_attack_speed(1);
  return skill;
}

// Warrior Mastery, trimmed to the one lever we model: +(5 + L) HP per level.
Skill WarriorMastery() {
  Skill skill;
  skill.set_name("Warrior Mastery");
  skill.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(skill, JOB_ADVANCEMENT_SWORDMAN);
  skill.set_max_level(15);
  skill.mutable_base()->set_max_hp_per_level(6);
  skill.mutable_per_level()->set_max_hp_per_level(1);
  return skill;
}

// Advanced Blessing, trimmed to HP and MP: a flat grant, the same at character
// level 1 as at 140.
Skill AdvancedBlessing() {
  Skill skill;
  skill.set_name("Advanced Blessing");
  skill.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(skill, JOB_ADVANCEMENT_SWORDMAN);
  skill.set_max_level(10);
  skill.mutable_base()->set_max_hp(525);
  skill.mutable_base()->set_max_mp(525);
  skill.mutable_per_level()->set_max_hp(25);
  skill.mutable_per_level()->set_max_mp(25);
  return skill;
}

class DerivedStatsTest : public testing::Test {
 protected:
  std::mt19937 rng_{0};
};

TEST_F(DerivedStatsTest, SumsAllocatedAndEquippedWithoutSkills) {
  CharacterInstance c = MakeCharacter(rng_, 15, 50, /*mp=*/20);
  EquipArmor(c, 100, 30, /*max_mp=*/40);

  DerivedStats stats = DerivedStatsFor(c, {});
  EXPECT_EQ(stats.max_hp, 150);
  EXPECT_EQ(stats.max_mp, 60);
  EXPECT_EQ(stats.def, 30);
  EXPECT_DOUBLE_EQ(stats.damage_taken_pct, 0.0);
}

// A maxed Sacred Symbol adds EXP everywhere, and damage against its own boss
// only. One level short gives neither.
TEST_F(DerivedStatsTest, AMaxedSacredSymbolPaysItsBonuses) {
  CharacterInstance c = MakeCharacter(rng_, 15, 50, /*mp=*/20);
  EquipPrototype cernium;
  cernium.set_name("Cernium");
  cernium.set_equip_slot(EQUIP_SLOT_SYMBOL_CERNIUM);
  cernium.mutable_sacred_symbol()->set_boss("seren");
  Equip short_of_it;
  short_of_it.set_symbol_level(kMaxSacredSymbolLevel - 1);
  c.PickUp(std::make_unique<EquipInstance>(cernium, short_of_it));
  ASSERT_TRUE(c.Equip(0));
  const double base_exp = DerivedStatsFor(c, {}).exp_pct;
  EXPECT_DOUBLE_EQ(SymbolBossDamagePct(c, "seren", StatPreset::kFirst), 0.0);

  ASSERT_TRUE(c.Unequip(EQUIP_SLOT_SYMBOL_CERNIUM));
  Equip maxed;
  maxed.set_symbol_level(kMaxSacredSymbolLevel);
  c.PickUp(std::make_unique<EquipInstance>(cernium, maxed));
  ASSERT_TRUE(c.Equip(c.inventory().size() - 1));
  EXPECT_DOUBLE_EQ(DerivedStatsFor(c, {}).exp_pct, base_exp + kSacredMaxExpPct);
  EXPECT_DOUBLE_EQ(SymbolBossDamagePct(c, "seren", StatPreset::kFirst),
                   kSacredMaxBossDamagePct);
  EXPECT_DOUBLE_EQ(SymbolBossDamagePct(c, "lotus", StatPreset::kFirst), 0.0);
}

// A Grand Sacred Symbol pays its rates at every level, and nothing more for
// reaching the top.
TEST_F(DerivedStatsTest, AGrandSacredSymbolPaysItsRatesAtEveryLevel) {
  CharacterInstance c = MakeCharacter(rng_, 15, 50, /*mp=*/20);
  const DerivedStats bare = DerivedStatsFor(c, {});
  EquipPrototype tallahart;
  tallahart.set_name("Tallahart");
  tallahart.set_equip_slot(EQUIP_SLOT_SYMBOL_TALLAHART);
  tallahart.mutable_sacred_symbol()->set_grand(true);
  Equip third;
  third.set_symbol_level(3);
  c.PickUp(std::make_unique<EquipInstance>(tallahart, third));
  ASSERT_TRUE(c.Equip(0));
  DerivedStats worn = DerivedStatsFor(c, {});
  EXPECT_DOUBLE_EQ(worn.exp_pct, bare.exp_pct + 0.18);
  EXPECT_DOUBLE_EQ(worn.meso_pct, bare.meso_pct + 0.07);
  EXPECT_DOUBLE_EQ(worn.item_drop_pct, bare.item_drop_pct + 0.07);

  ASSERT_TRUE(c.Unequip(EQUIP_SLOT_SYMBOL_TALLAHART));
  Equip maxed;
  maxed.set_symbol_level(kMaxSacredSymbolLevel);
  c.PickUp(std::make_unique<EquipInstance>(tallahart, maxed));
  ASSERT_TRUE(c.Equip(c.inventory().size() - 1));
  EXPECT_DOUBLE_EQ(DerivedStatsFor(c, {}).exp_pct, bare.exp_pct + 0.50);
}

// A HEXA Stat node's main stat lands on the job's primary stat as a final
// stat, and its percentages join the rest. Below 260, or before the 6th job, it
// is closed.
TEST_F(DerivedStatsTest, HexaStatsCountFromTheirLevel) {
  Character proto = MakeCharacter(rng_, 300, 50).ToProto();
  proto.set_job_stage(kSixthJobStage);
  HexaStatNode& node = *proto.mutable_hexa_stats()->add_nodes();
  node.set_primary(HEXA_STAT_MAIN_STAT);
  node.set_primary_level(10);
  node.set_first(HEXA_STAT_BOSS_DAMAGE);
  node.set_first_level(10);
  node.set_second(HEXA_STAT_ATTACK);
  Character bare_sixth = MakeCharacter(rng_, 300, 50).ToProto();
  bare_sixth.set_job_stage(kSixthJobStage);
  CharacterInstance bare(rng_, bare_sixth);
  CharacterInstance hexa(rng_, proto);
  Character fifth = proto;
  fifth.set_job_stage(kFifthJobStage);
  EXPECT_EQ(DerivedStatsFor(CharacterInstance(rng_, fifth), {}).boss_pct,
            DerivedStatsFor(bare, {}).boss_pct);
  const DerivedStats without = DerivedStatsFor(bare, {});
  const DerivedStats with = DerivedStatsFor(hexa, {});
  EXPECT_EQ(with.skill_stats.str() - without.skill_stats.str(), 2000);
  EXPECT_NEAR(with.boss_pct - without.boss_pct, 0.10, 1e-12);
  proto.set_level(259);
  Character bare_proto = proto;
  bare_proto.clear_hexa_stats();
  EXPECT_EQ(
      DerivedStatsFor(CharacterInstance(rng_, proto), {}).skill_stats.str(),
      DerivedStatsFor(CharacterInstance(rng_, bare_proto), {})
          .skill_stats.str());
}

// Gear presets follow autoswap when on, and SlotInUse when off.
TEST_F(DerivedStatsTest, GearPresetFollowsAutoswap) {
  CharacterInstance c = MakeCharacter(rng_, 15, 50, /*mp=*/20);
  EquipArmor(c, 100, 30);
  EquipPrototype boss_armor;
  boss_armor.set_name("Boss Armor");
  boss_armor.set_equip_slot(EQUIP_SLOT_PRIMARY_WEAPON);
  boss_armor.mutable_base_stats()->set_max_hp(900);
  c.PickUp(std::make_unique<EquipInstance>(boss_armor));
  ASSERT_TRUE(c.Equip(c.inventory().size() - 1, StatPreset::kSecond));

  EXPECT_EQ(DerivedStatsFor(c, {}, {}, {}, Activity::kBossing).max_hp, 150);
  c.SetSlotInUse(PresetKind::kEquip, StatPreset::kSecond);
  EXPECT_EQ(DerivedStatsFor(c, {}, {}, {}, Activity::kFarming).max_hp, 950);

  c.set_autoswap_presets(true);
  EXPECT_EQ(DerivedStatsFor(c, {}, {}, {}, Activity::kFarming).max_hp, 150);
  EXPECT_EQ(DerivedStatsFor(c, {}, {}, {}, Activity::kBossing).max_hp, 950);
}

// Shaped like the two Special Skill Rings: the item names its skill's level.
EquipPrototype SkillRing(const std::string& skill, int level, EquipSlot slot) {
  EquipPrototype ring;
  ring.set_name(skill + " Lv. " + std::to_string(level));
  ring.set_equip_slot(slot);
  ring.mutable_equipment_skill()->set_skill(skill);
  ring.mutable_equipment_skill()->set_level(level);
  return ring;
}

SkillCatalog RingSkills() {
  Skill continuous;
  continuous.set_name("Continuous Ring");
  continuous.set_kind(SKILL_KIND_PASSIVE);
  continuous.set_granted_by_equip(true);
  continuous.set_max_level(6);
  continuous.mutable_base()->set_boss_pct(0.09);
  continuous.mutable_per_level()->set_boss_pct(0.09);
  Skill restraint;
  restraint.set_name("Ring of Restraint");
  restraint.set_kind(SKILL_KIND_ACTIVE);
  restraint.set_granted_by_equip(true);
  restraint.set_max_level(6);
  restraint.set_cooldown_seconds(120.0);
  Buff& buff = *restraint.mutable_buff();
  buff.set_duration_seconds(9.0);
  buff.mutable_base()->set_attack_pct(0.17);
  buff.mutable_per_level()->set_attack_pct(0.17);
  BuffStep& step = *buff.add_step();
  step.set_from_level(5);
  step.mutable_base()->set_attack_pct(-0.17);
  return SkillCatalog::Build(
      {{"continuous_ring", continuous}, {"ring_of_restraint", restraint}});
}

// An equipment skill is the worn item's, at its level, and the gear preset in
// use picks the item: farming wears level 1 of each ring, bossing level 5.
TEST_F(DerivedStatsTest, AnEquipmentSkillFollowsTheGearPreset) {
  CharacterInstance c = MakeCharacter(rng_, 15, 50, /*mp=*/20);
  c.set_autoswap_presets(true);
  const SkillCatalog skills = RingSkills();
  for (int level : {1, 5}) {
    StatPreset gear = level == 1 ? StatPreset::kFirst : StatPreset::kSecond;
    c.PickUp(std::make_unique<EquipInstance>(
        SkillRing("Continuous Ring", level, EQUIP_SLOT_CONT_RING)));
    ASSERT_TRUE(c.Equip(c.inventory().size() - 1, gear));
    c.PickUp(std::make_unique<EquipInstance>(
        SkillRing("Ring of Restraint", level, EQUIP_SLOT_RING)));
    ASSERT_TRUE(c.Equip(c.inventory().size() - 1, gear));
  }
  const Skill& restraint = skills.all().at("ring_of_restraint");
  EXPECT_EQ(c.skill_level(restraint, Activity::kFarming), 1);
  EXPECT_EQ(c.skill_level(restraint, Activity::kBossing), 5);
  EXPECT_EQ(BuffSkillsFor(c, skills, Activity::kBossing),
            (std::vector<const Skill*>{&restraint}))
      << "a passive is never cast";

  EXPECT_DOUBLE_EQ(DerivedStatsFor(c, skills).boss_pct, 0.09);
  EXPECT_DOUBLE_EQ(
      DerivedStatsFor(c, skills, {}, {}, Activity::kBossing).boss_pct, 0.45);
  // Weighing the boss gear while farming still reads the boss gear's ring.
  EXPECT_DOUBLE_EQ(DerivedStatsFor(c, skills, {}, {}, Activity::kFarming,
                                   StatPreset::kSecond)
                       .boss_pct,
                   0.45);

  // The buff is read at the gear's level, step included: 17 x 5 - 17.
  const BuffUp up{&restraint};
  EXPECT_NEAR(
      DerivedStatsFor(c, skills, {&up, 1}, {}, Activity::kBossing).attack_pct,
      0.68, 1e-9);
  EXPECT_NEAR(DerivedStatsFor(c, skills, {&up, 1}).attack_pct, 0.17, 1e-9);

  // Nothing worn, nothing granted.
  ASSERT_TRUE(c.Unequip(EQUIP_SLOT_CONT_RING));
  EXPECT_DOUBLE_EQ(DerivedStatsFor(c, skills).boss_pct, 0.0);
  EXPECT_EQ(c.skill_level(skills.all().at("continuous_ring")), 0);
}

// A V Matrix node grants what it states like any other passive. It belongs to
// no advancement, so nothing may require one for it.
TEST_F(DerivedStatsTest, ACommonNodeGrantsWhatItStates) {
  CharacterInstance c = MakeCharacter(rng_, 15, 50, /*mp=*/20);
  Skill rope;
  rope.set_name("Rope Lift");
  rope.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(rope, JOB_ADVANCEMENT_COMMON);
  rope.set_v_node(V_NODE_KIND_COMMON);
  rope.set_max_level(MaxVNodeLevel(V_NODE_KIND_COMMON));
  rope.mutable_base()->set_str(1);
  rope.mutable_per_level()->set_str(1);
  const SkillCatalog catalog = SkillCatalog::Build({{"rope_lift", rope}});

  EXPECT_EQ(TotalEquipStats(c, DerivedStatsFor(c, catalog)).str(), 0)
      << "unlearned it pays nothing";

  c.AdvanceJob(c.proto().job());  // whatever stage the fixture left them at
  while (c.proto().job_stage() < kFifthJobStage) {
    c.AdvanceJob(c.proto().job());
  }
  c.AddVPoints(VNodeCost(V_NODE_KIND_COMMON, 0, rope.max_level()));
  ASSERT_TRUE(c.LearnSkill(rope, rope.max_level()));
  EXPECT_EQ(TotalEquipStats(c, DerivedStatsFor(c, catalog)).str(), 30)
      << "a point a level, to 30";
}

// A node whose ladder rises every fifth level rather than every level, like
// GMS's Decent nodes. The fraction is floored when read, so the character sees
// whole points at the levels GMS raises it.
TEST_F(DerivedStatsTest, AFractionalLadderStepsEveryFifthLevel) {
  Skill door;
  door.set_name("Decent Mystic Door");
  door.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(door, JOB_ADVANCEMENT_COMMON);
  door.set_v_node(V_NODE_KIND_COMMON);
  door.set_max_level(MaxVNodeLevel(V_NODE_KIND_COMMON));
  door.mutable_base()->set_str(1);
  door.mutable_per_level()->set_str(0.2);
  const SkillCatalog catalog = SkillCatalog::Build({{"decent_mystic_door", door}});

  CharacterInstance c = MakeCharacter(rng_, 15, 50, /*mp=*/20);
  while (c.proto().job_stage() < kFifthJobStage) {
    c.AdvanceJob(c.proto().job());
  }
  c.AddVPoints(VNodeCost(V_NODE_KIND_COMMON, 0, door.max_level()));

  const int kExpected[] = {1, 1, 2, 2, 6};
  const int kLevels[] = {1, 5, 6, 10, 30};
  for (int i = 0; i < 5; ++i) {
    ASSERT_TRUE(c.LearnSkill(door, kLevels[i] - c.skill_level(door)));
    EXPECT_EQ(TotalEquipStats(c, DerivedStatsFor(c, catalog)).str(),
              kExpected[i])
        << "level " << kLevels[i];
  }
}

// --- set bonuses ---

// A four-piece set with tiers at three and four pieces. Its levers include flat
// stats, attack, and a percentage of the HP pool.
std::map<std::string, EquipSet> FrozenSet() {
  const EquipSlot kSlots[] = {EQUIP_SLOT_TOP, EQUIP_SLOT_BOTTOM, EQUIP_SLOT_HAT,
                              EQUIP_SLOT_CAPE};
  const char* kPieces[] = {"Top", "Bottom", "Hat", "Cape"};
  EquipSet set;
  set.set_name(EQUIP_SET_NAME_FROZEN);
  for (int i = 0; i < 4; ++i) {
    EquipSetMember* member = set.add_members();
    member->set_slot(kSlots[i]);
    member->mutable_items()->add_name(std::string("Frozen ") + kPieces[i]);
  }
  EquipSetTier* three = set.add_tiers();
  three->set_pieces(3);
  three->mutable_effect()->set_str(7);
  three->mutable_effect()->set_attack(5);
  EquipSetTier* four = set.add_tiers();
  four->set_pieces(4);
  four->mutable_effect()->set_attack(9);
  four->mutable_effect()->set_max_hp_pct(0.20);
  // The fifth slot names a family rather than an item, since a weapon belongs
  // to one class and the set can't say which.
  EquipSetMember* weapon = set.add_members();
  weapon->set_slot(EQUIP_SLOT_PRIMARY_WEAPON);
  weapon->set_family("Frozen Weapon");
  EquipSetTier* five = set.add_tiers();
  five->set_pieces(5);
  five->mutable_effect()->set_attack(11);
  return {{"frozen", set}};
}

// Wears the `index`-th piece of the set, in that piece's slot.
void WearFrozenPiece(CharacterInstance& character, int index) {
  const EquipSlot kSlots[] = {EQUIP_SLOT_TOP, EQUIP_SLOT_BOTTOM, EQUIP_SLOT_HAT,
                              EQUIP_SLOT_CAPE};
  const char* kNames[] = {"Frozen Top", "Frozen Bottom", "Frozen Hat",
                          "Frozen Cape"};
  EquipPrototype piece;
  piece.set_name(kNames[index]);
  piece.set_equip_slot(kSlots[index]);
  character.PickUp(std::make_unique<EquipInstance>(piece));
  character.Equip(character.inventory().size() - 1);
}

// Wears the first `count` pieces of the set, each in its own slot.
void WearFrozen(CharacterInstance& character, int count) {
  for (int i = 0; i < count; ++i) {
    WearFrozenPiece(character, i);
  }
}

TEST_F(DerivedStatsTest, SetBonusesAddUpAndDropOnUnequip) {
  CharacterInstance c = MakeCharacter(rng_, 15, 1000);
  c.UseEquipSets(FrozenSet());

  // Below the first tier, even with unrelated gear worn, nothing pays.
  WearFrozen(c, 2);
  EquipArmor(c, 100, 30);
  DerivedStats two = DerivedStatsFor(c, {});
  EXPECT_EQ(two.skill_stats.str(), 0);
  EXPECT_EQ(two.skill_stats.attack(), 0);
  EXPECT_EQ(two.max_hp, 1100);
  ASSERT_TRUE(c.Unequip(EQUIP_SLOT_PRIMARY_WEAPON));

  WearFrozenPiece(c, 2);
  DerivedStats three = DerivedStatsFor(c, {});
  EXPECT_EQ(three.skill_stats.str(), 7);
  EXPECT_EQ(three.skill_stats.attack(), 5);
  EXPECT_EQ(three.max_hp, 1000);

  WearFrozenPiece(c, 3);
  DerivedStats four = DerivedStatsFor(c, {});
  EXPECT_EQ(four.skill_stats.str(), 7);
  EXPECT_EQ(four.skill_stats.attack(), 14);
  EXPECT_EQ(four.max_hp, 1200);

  c.Unequip(EQUIP_SLOT_CAPE);
  EXPECT_EQ(DerivedStatsFor(c, {}).skill_stats.attack(), 5);
  c.Unequip(EQUIP_SLOT_HAT);
  EXPECT_EQ(DerivedStatsFor(c, {}).skill_stats.attack(), 0);
}

// A Lucky Item fills one more piece of a set three are worn of, and never
// counts for a set below that.
TEST_F(DerivedStatsTest, ALuckyItemFillsAGapInAThreePieceSet) {
  CharacterInstance c = MakeCharacter(rng_, 15, 1000);
  c.UseEquipSets(FrozenSet());
  EquipPrototype genesis;
  genesis.set_name("Genesis Staff");
  genesis.set_equip_slot(EQUIP_SLOT_PRIMARY_WEAPON);
  genesis.set_lucky_item(true);
  c.PickUp(std::make_unique<EquipInstance>(genesis));
  ASSERT_TRUE(c.Equip(c.inventory().size() - 1));
  const EquipSet frozen = FrozenSet().at("frozen");

  WearFrozen(c, 2);
  EXPECT_EQ(c.PiecesWornOf(frozen), 2);
  WearFrozenPiece(c, 2);
  EXPECT_EQ(c.PiecesWornOf(frozen), 4);
  EXPECT_EQ(DerivedStatsFor(c, {}).skill_stats.attack(), 14);
  WearFrozenPiece(c, 3);
  EXPECT_EQ(c.PiecesWornOf(frozen), 5);
}

// A Lucky Item that is itself a piece of the set counts once.
TEST_F(DerivedStatsTest, ALuckyItemInItsOwnSetCountsOnce) {
  CharacterInstance c = MakeCharacter(rng_, 15, 1000);
  c.UseEquipSets(FrozenSet());
  EquipPrototype weapon;
  weapon.set_name("Frozen Staff");
  weapon.set_equip_slot(EQUIP_SLOT_PRIMARY_WEAPON);
  weapon.set_set_family("Frozen Weapon");
  weapon.set_lucky_item(true);
  c.PickUp(std::make_unique<EquipInstance>(weapon));
  ASSERT_TRUE(c.Equip(c.inventory().size() - 1));
  WearFrozen(c, 3);
  EXPECT_EQ(c.PiecesWornOf(FrozenSet().at("frozen")), 4);
}

// A weapon's skills are granted while it is worn, beside a ring's.
TEST_F(DerivedStatsTest, AWeaponGrantsItsSkillsWhileWorn) {
  CharacterInstance c = MakeCharacter(rng_, 15, 1000);
  Skill ruin;
  ruin.set_name("Tanadian Ruin");
  ruin.set_kind(SKILL_KIND_PASSIVE);
  ruin.set_granted_by_equip(true);
  ruin.set_max_level(1);
  ruin.mutable_base()->set_final_dmg_pct(0.10);
  const SkillCatalog skills = SkillCatalog::Build({{"tanadian_ruin", ruin}});
  EXPECT_DOUBLE_EQ(DerivedStatsFor(c, skills).final_dmg_pct, 0.0);
  EquipPrototype genesis;
  genesis.set_name("Genesis Staff");
  genesis.set_equip_slot(EQUIP_SLOT_PRIMARY_WEAPON);
  EquipmentSkill* granted = genesis.add_weapon_skills();
  granted->set_skill("Tanadian Ruin");
  granted->set_level(1);
  c.PickUp(std::make_unique<EquipInstance>(genesis));
  ASSERT_TRUE(c.Equip(c.inventory().size() - 1));
  EXPECT_NEAR(DerivedStatsFor(c, skills).final_dmg_pct, 0.10, 1e-9);
}

// Any item of the family fills the slot the set names that family for. An item
// with no family fills nothing, which keeps an ordinary weapon out of a set.
TEST_F(DerivedStatsTest, AFamilyPieceFillsTheSlotTheSetNamesIt) {
  CharacterInstance c = MakeCharacter(rng_, 15, 1000);
  c.UseEquipSets(FrozenSet());
  WearFrozen(c, 4);
  ASSERT_EQ(DerivedStatsFor(c, {}).skill_stats.attack(), 14);

  EquipPrototype plain;
  plain.set_name("Zedbug");
  plain.set_equip_slot(EQUIP_SLOT_PRIMARY_WEAPON);
  c.PickUp(std::make_unique<EquipInstance>(plain));
  c.Equip(c.inventory().size() - 1);
  EXPECT_EQ(DerivedStatsFor(c, {}).skill_stats.attack(), 14)
      << "a weapon of no family is not a piece of the set";

  EquipPrototype frozen;
  frozen.set_name("Frozen Polearm");
  frozen.set_equip_slot(EQUIP_SLOT_PRIMARY_WEAPON);
  frozen.set_set_family("Frozen Weapon");
  c.PickUp(std::make_unique<EquipInstance>(frozen));
  c.Equip(c.inventory().size() - 1);
  EXPECT_EQ(DerivedStatsFor(c, {}).skill_stats.attack(), 25) << "5, 9 and 11";
}

// A slot with an alternate from a boss drop lists both, and either fills it. It
// never counts twice, since both use the same slot.
TEST_F(DerivedStatsTest, AnAlternateFillsTheSlotItShares) {
  std::map<std::string, EquipSet> sets = FrozenSet();
  sets.at("frozen").mutable_members(2)->mutable_items()->add_name(
      "Frozen Tiara");
  CharacterInstance c = MakeCharacter(rng_, 15, 1000);
  c.UseEquipSets(sets);
  WearFrozen(c, 2);

  EquipPrototype tiara;
  tiara.set_name("Frozen Tiara");
  tiara.set_equip_slot(EQUIP_SLOT_HAT);
  c.PickUp(std::make_unique<EquipInstance>(tiara));
  c.Equip(c.inventory().size() - 1);
  EXPECT_EQ(DerivedStatsFor(c, {}).skill_stats.attack(), 5)
      << "the alternate fills the hat slot the set names by two items";

  c.Unequip(EQUIP_SLOT_HAT);
  EXPECT_EQ(DerivedStatsFor(c, {}).skill_stats.attack(), 0);
}

TEST_F(DerivedStatsTest, PercentMpAppliesAfterEveryFlatSource) {
  CharacterInstance c = MakeCharacter(rng_, 15, 100, /*mp=*/50);
  Skill boost = MpBoost();
  const SkillCatalog skills = SkillCatalog::Build({{"mp_boost", boost}});
  ASSERT_TRUE(c.LearnSkill(boost, 20));

  // Flat first: 50 allocated + (25 + 5*19) * 15 levels = 1850, then +20%.
  DerivedStats stats = DerivedStatsFor(c, skills);
  EXPECT_EQ(stats.max_mp, 2220);
  EXPECT_EQ(stats.max_hp, 100);
}

TEST_F(DerivedStatsTest, AWornPercentageLiftsBothPools) {
  CharacterInstance c = MakeCharacter(rng_, 15, 100);
  EquipPrototype pendant;
  pendant.set_name("Dominator Pendant");
  pendant.set_equip_slot(EQUIP_SLOT_PRIMARY_WEAPON);
  pendant.mutable_base_stats()->set_max_hp(200);
  pendant.mutable_base_stats()->set_max_mp(100);
  pendant.mutable_base_stats()->set_max_hp_pct(10);
  pendant.mutable_base_stats()->set_max_mp_pct(10);
  c.PickUp(std::make_unique<EquipInstance>(pendant));
  c.Equip(0);

  std::map<std::string, Skill> skills;
  DerivedStats stats = DerivedStatsFor(c, skills);
  // The percentage also applies to the pendant's flat HP, not just the base
  // pool.
  EXPECT_EQ(stats.max_hp, 330);
  EXPECT_EQ(stats.max_mp, 110);
}

// Both shares apply to the same total instead of compounding: 20% on 100 is
// 120, not 121.
TEST_F(DerivedStatsTest, AWornPercentageSumsWithAPassivesRatherThanStacking) {
  CharacterInstance c = MakeCharacter(rng_, 15, 100);
  Skill iron_body = IronBody();
  const SkillCatalog skills = SkillCatalog::Build({{"iron_body", iron_body}});
  ASSERT_TRUE(c.LearnSkill(iron_body, 10));
  EquipPrototype pendant;
  pendant.set_name("Dominator Pendant");
  pendant.set_equip_slot(EQUIP_SLOT_PRIMARY_WEAPON);
  pendant.mutable_base_stats()->set_max_hp_pct(10);
  c.PickUp(std::make_unique<EquipInstance>(pendant));
  c.Equip(0);

  EXPECT_EQ(DerivedStatsFor(c, skills).max_hp, 120);
}

// Freezing Crush, the base of the mechanism: a cap, and what one stack is
// worth.
Skill FreezingCrush() {
  Skill skill;
  skill.set_name("Freezing Crush");
  skill.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(skill, JOB_ADVANCEMENT_SWORDMAN);
  skill.set_max_level(1);
  skill.set_freeze_stack_cap(5);
  skill.mutable_base()->set_crit_dmg_per_freeze_stack(0.01);
  return skill;
}

// Glacial Fury: a buff that raises another skill's cap and pays per stack.
Skill GlacialFury() {
  Skill skill;
  skill.set_name("Glacial Fury");
  skill.set_kind(SKILL_KIND_ACTIVE);
  PlaceIn(skill, JOB_ADVANCEMENT_SWORDMAN);
  skill.set_max_level(1);
  skill.mutable_buff()->set_duration_seconds(20.0);
  skill.mutable_buff()->mutable_base()->set_freeze_stack_cap_bonus(8);
  skill.mutable_buff()->mutable_base()->set_magic_attack_per_freeze_stack(5);
  return skill;
}

TEST_F(DerivedStatsTest, GlacialFuryDeepensThePileWhileItStands) {
  CharacterInstance c = MakeCharacter(rng_, 15, 0);
  Skill crush = FreezingCrush();
  Skill fury = GlacialFury();
  const SkillCatalog skills = SkillCatalog::Build({{"freezing_crush", crush},
                                         {"glacial_fury", fury}});
  ASSERT_TRUE(c.LearnSkill(crush, 1));
  ASSERT_TRUE(c.LearnSkill(fury, 1));

  DerivedStats down = DerivedStatsFor(c, skills);
  EXPECT_EQ(down.freeze.cap, 5);
  EXPECT_EQ(down.freeze.matt_per_stack, 0);

  const BuffUp up[] = {{&fury}};
  DerivedStats standing = DerivedStatsFor(c, skills, absl::MakeConstSpan(up));
  EXPECT_EQ(standing.freeze.cap, 13);
  EXPECT_EQ(standing.freeze.matt_per_stack, 5);
}

// A basis made once reads the same character under each buff combination as
// DerivedStatsFor does, buff or none.
TEST_F(DerivedStatsTest, TheBasisGivesWhatDerivedStatsForGives) {
  CharacterInstance c = MakeCharacter(rng_, 15, 0);
  Skill crush = FreezingCrush();
  Skill fury = GlacialFury();
  const SkillCatalog skills = SkillCatalog::Build({{"freezing_crush", crush},
                                         {"glacial_fury", fury}});
  ASSERT_TRUE(c.LearnSkill(crush, 1));
  ASSERT_TRUE(c.LearnSkill(fury, 1));

  DerivedBasis basis(c, skills);
  const BuffUp up[] = {{&fury}};
  for (absl::Span<const BuffUp> buffs :
       {absl::Span<const BuffUp>(), absl::MakeConstSpan(up)}) {
    DerivedStats direct = DerivedStatsFor(c, skills, buffs);
    DerivedStats split = basis.With(buffs);
    EXPECT_EQ(split.freeze.cap, direct.freeze.cap);
    EXPECT_EQ(split.freeze.matt_per_stack, direct.freeze.matt_per_stack);
    EXPECT_EQ(split.max_hp, direct.max_hp);
    EXPECT_EQ(split.skill_stats.SerializeAsString(),
              direct.skill_stats.SerializeAsString());
  }
  EXPECT_EQ(basis.With(up).freeze.cap, 13);
}

// The buff raises a cap but doesn't create one. A character who never learned
// Freezing Crush has no stacks for it to raise or pay for.
TEST_F(DerivedStatsTest, TheCapBonusGrantsNothingWithoutACap) {
  CharacterInstance c = MakeCharacter(rng_, 15, 0);
  Skill fury = GlacialFury();
  const SkillCatalog skills = SkillCatalog::Build({{"glacial_fury", fury}});
  ASSERT_TRUE(c.LearnSkill(fury, 1));

  const BuffUp up[] = {{&fury}};
  DerivedStats stats = DerivedStatsFor(c, skills, absl::MakeConstSpan(up));
  EXPECT_EQ(stats.freeze.cap, 0);
  EXPECT_EQ(stats.freeze.matt_per_stack, 0);
}

// Magic Guard as the data states it: 22% of a hit to MP, plus 7% per level.
Skill MagicGuard() {
  Skill skill;
  skill.set_name("Magic Guard");
  skill.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(skill, JOB_ADVANCEMENT_SWORDMAN);
  skill.set_max_level(10);
  skill.mutable_base()->set_damage_to_mp_pct(0.22);
  skill.mutable_per_level()->set_damage_to_mp_pct(0.07);
  return skill;
}

TEST_F(DerivedStatsTest, TwoReductionsMultiplyRatherThanSum) {
  CharacterInstance c = MakeCharacter(rng_, 15, 100);
  Skill magic_guard = MagicGuard();
  Skill iron_body = IronBody();
  const SkillCatalog skills = SkillCatalog::Build({{"magic_guard", magic_guard},
                                         {"iron_body", iron_body}});
  ASSERT_TRUE(c.LearnSkill(magic_guard, 10));
  EXPECT_NEAR(DerivedStatsFor(c, skills).damage_taken_pct, 0.85, 1e-9);

  ASSERT_TRUE(c.LearnSkill(iron_body, 20));
  EXPECT_NEAR(DerivedStatsFor(c, skills).damage_taken_pct, 1.0 - 0.15 * 0.90,
              1e-9);
}

// Shaped like Evasion Boost: 12% dodge at level 1, plus 2 points per level.
Skill EvasionBoost() {
  Skill skill;
  skill.set_name("Evasion Boost");
  skill.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(skill, JOB_ADVANCEMENT_SWORDMAN);
  skill.set_max_level(10);
  skill.mutable_base()->set_dodge_chance(0.12);
  skill.mutable_per_level()->set_dodge_chance(0.02);
  return skill;
}

TEST_F(DerivedStatsTest, DodgeClimbsWithItsLevelAndLeavesReductionAlone) {
  CharacterInstance c = MakeCharacter(rng_, 15, 100);
  Skill boost = EvasionBoost();
  const SkillCatalog skills = SkillCatalog::Build({{"evasion_boost", boost}});
  ASSERT_TRUE(c.LearnSkill(boost, 10));

  // Dodging isn't reduction: it cancels whole hits rather than part of each,
  // and the fight receives them in separate fields.
  DerivedStats stats = DerivedStatsFor(c, skills);
  EXPECT_NEAR(stats.dodge_chance, 0.30, 1e-9);
  EXPECT_DOUBLE_EQ(stats.damage_taken_pct, 0.0);
}

TEST_F(DerivedStatsTest, TwoDodgesLeaveTheProductStanding) {
  CharacterInstance c = MakeCharacter(rng_, 15, 100);
  Skill first = EvasionBoost();
  Skill second = EvasionBoost();
  second.set_name("Nimble Feet");
  const SkillCatalog skills = SkillCatalog::Build({{"evasion_boost", first},
                                         {"nimble_feet", second}});
  ASSERT_TRUE(c.LearnSkill(first, 10));
  ASSERT_TRUE(c.LearnSkill(second, 10));

  // 30% and 30% summed would be 60%; what gets through is 0.7 * 0.7.
  DerivedStats stats = DerivedStatsFor(c, skills);
  EXPECT_NEAR(stats.dodge_chance, 1.0 - 0.70 * 0.70, 1e-9);
}

// Shaped like Frailty Curse: 11% off the monster's attack at level 1, plus a
// point per level.
Skill Barrier() {
  Skill skill;
  skill.set_name("Frailty Curse");
  skill.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(skill, JOB_ADVANCEMENT_SWORDMAN);
  skill.set_max_level(20);
  skill.mutable_base()->set_enemy_attack_pct(0.11);
  skill.mutable_per_level()->set_enemy_attack_pct(0.01);
  return skill;
}

TEST_F(DerivedStatsTest, EnemyAttackReductionSumsAndBossFlagOpensIt) {
  CharacterInstance c = MakeCharacter(rng_, 15, 100);
  Skill curse = Barrier();
  Skill enhance = Barrier();
  enhance.set_name("Frailty Curse - Enhance");
  enhance.set_max_level(1);
  enhance.mutable_base()->set_enemy_attack_pct(0.10);
  enhance.clear_per_level();
  Skill rush = Barrier();
  rush.set_name("Frailty Curse - Boss Rush");
  rush.set_max_level(1);
  rush.clear_base();
  rush.clear_per_level();
  rush.mutable_base()->set_enemy_attack_reaches_boss(true);
  const SkillCatalog skills = SkillCatalog::Build({{"frailty_curse", curse},
                                         {"frailty_curse_enhance", enhance},
                                         {"frailty_curse_boss_rush", rush}});
  ASSERT_TRUE(c.LearnSkill(curse, 20));
  ASSERT_TRUE(c.LearnSkill(enhance, 1));

  DerivedStats before = DerivedStatsFor(c, skills);
  EXPECT_NEAR(before.enemy_attack_pct, 0.40, 1e-9);
  EXPECT_FALSE(before.enemy_attack_reaches_boss);

  ASSERT_TRUE(c.LearnSkill(rush, 1));
  DerivedStats after = DerivedStatsFor(c, skills);
  EXPECT_NEAR(after.enemy_attack_pct, 0.40, 1e-9);
  EXPECT_TRUE(after.enemy_attack_reaches_boss);
}

TEST_F(DerivedStatsTest, PercentHpAppliesAfterEveryFlatSource) {
  CharacterInstance c = MakeCharacter(rng_, 15, 50);
  EquipArmor(c, 100, 0);
  Skill iron_body = IronBody();
  Skill mastery = WarriorMastery();
  Skill blessing = AdvancedBlessing();
  const SkillCatalog skills = SkillCatalog::Build({{"iron_body", iron_body},
                                         {"warrior_mastery", mastery},
                                         {"advanced_blessing", blessing}});
  ASSERT_TRUE(c.LearnSkill(iron_body, 10));
  ASSERT_TRUE(c.LearnSkill(mastery, 1));
  ASSERT_TRUE(c.LearnSkill(blessing, 10));

  // Flat first: 50 allocated + 100 equipped + 6 * 15 per-level + a flat 750,
  // then Iron Body's +10% on the total. Applying the percentage to any one
  // source would come out short.
  DerivedStats stats = DerivedStatsFor(c, skills);
  EXPECT_EQ(stats.max_hp, 1089);
  // The MP half of the same grant, with no percentage on it.
  EXPECT_EQ(stats.max_mp, 750);
}

TEST_F(DerivedStatsTest, PercentHpSurvivesItsOwnAccumulation) {
  CharacterInstance c = MakeCharacter(rng_, 15, 50);
  Skill iron_body = IronBody();
  const SkillCatalog skills = SkillCatalog::Build({{"iron_body", iron_body}});
  ASSERT_TRUE(c.LearnSkill(iron_body, 16));

  // 16 levels of +1% sum to slightly under 0.16 in floating point. Flooring
  // that directly would give 57 for what is really 50 * 1.16.
  DerivedStats stats = DerivedStatsFor(c, skills);
  EXPECT_EQ(stats.max_hp, 58);
}

// A skill's stages go to one of two fields, never both. The capped field holds
// the weapon and book stages, and only the other one can pass the cap.
TEST_F(DerivedStatsTest, StagesThatPassTheCapAreCountedApart) {
  CharacterInstance c = MakeCharacter(rng_, 15, 50);
  Skill mastery = ArcheryMastery();
  Skill infusion = ArcheryMastery();
  infusion.set_name("Decent Speed Infusion");
  infusion.mutable_base()->clear_attack_speed();
  infusion.mutable_base()->set_uncapped_attack_speed(1);
  const SkillCatalog skills = SkillCatalog::Build({{"archery_mastery", mastery},
                                         {"infusion", infusion}});
  ASSERT_TRUE(c.LearnSkill(mastery, 15));
  ASSERT_TRUE(c.LearnSkill(infusion, 1));

  DerivedStats stats = DerivedStatsFor(c, skills);
  EXPECT_EQ(stats.attack_speed_bonus, 1);
  EXPECT_EQ(stats.uncapped_attack_speed_bonus, 1);
  // A character already at the cap keeps the second stage and not the first.
  EXPECT_EQ(AttackSpeedStage(kAttackSpeedSoftCap, stats.attack_speed_bonus,
                             stats.uncapped_attack_speed_bonus),
            kAttackSpeedSoftCap + 1);
}

// STR from a skill gives as much base DEF as STR from AP. That is why base DEF
// is computed from total stats rather than the allocation.
TEST_F(DerivedStatsTest, SkillGrantedStrBuysBaseDefLikeAnyOtherStr) {
  CharacterInstance c = MakeCharacter(rng_, 40, 50);
  Skill training = PhysicalTraining();
  const SkillCatalog skills = SkillCatalog::Build({{"physical_training", training}});
  int bare = DerivedStatsFor(c, skills).def;
  ASSERT_TRUE(c.LearnSkill(training, 5));

  // 30 STR at 1.5 DEF each and 30 DEX at 0.4.
  EXPECT_EQ(DerivedStatsFor(c, skills).def, bare + 45 + 12);
}

TEST_F(DerivedStatsTest, MasteriesTakeTheBestRatherThanTheSum) {
  CharacterInstance c = MakeCharacter(rng_, 40, 50);
  Skill mastery = WeaponMastery();
  Skill other = WeaponMastery();
  other.set_name("Other Mastery");
  const SkillCatalog skills = SkillCatalog::Build({{"weapon_mastery", mastery},
                                         {"other_mastery", other}});
  ASSERT_TRUE(c.LearnSkill(mastery, 10));
  EXPECT_DOUBLE_EQ(DerivedStatsFor(c, skills).mastery, 0.50);

  ASSERT_TRUE(c.LearnSkill(other, 4));
  EXPECT_DOUBLE_EQ(DerivedStatsFor(c, skills).mastery, 0.50);
}

// The chance and the damage stay separate throughout, because the fight rolls
// one and pays the other.
TEST_F(DerivedStatsTest, FinalAttackKeepsItsChanceAndItsDamageApart) {
  CharacterInstance c = MakeCharacter(rng_, 40, 50);
  Skill final_attack = FinalAttack();
  std::map<std::string, Skill> skills = {{"final_attack", final_attack}};
  ASSERT_TRUE(c.LearnSkill(final_attack, 20));

  // A 40% chance of an extra hit worth 160%. It names no tag, so every swing
  // triggers it, which suits a Final Attack gated on the weapon in hand.
  DerivedStats stats = DerivedStatsFor(c, SkillCatalog::Build(skills));
  ASSERT_EQ(stats.final_attacks.size(), 1u);
  EXPECT_NEAR(stats.final_attacks[0].chance, 0.40, 1e-9);
  EXPECT_NEAR(stats.final_attacks[0].damage_pct, 1.60, 1e-9);
  EXPECT_EQ(stats.final_attacks[0].required_tag, SKILL_TAG_UNSPECIFIED);
  // A source that doesn't state its hit count lands one hit.
  EXPECT_EQ(stats.final_attacks[0].lines, 1);

  // Three hits at 160% each, where the line above is one at 160%. The damage
  // stays per hit; only the count changed.
  final_attack.mutable_base()->set_final_attack_lines(3);
  skills["final_attack"] = final_attack;
  stats = DerivedStatsFor(c, SkillCatalog::Build(skills));
  ASSERT_EQ(stats.final_attacks.size(), 1u);
  EXPECT_NEAR(stats.final_attacks[0].damage_pct, 1.60, 1e-9);
  EXPECT_EQ(stats.final_attacks[0].lines, 3);
}

// A boost aimed at a passive has no swing to apply to, but a passive with a
// Final Attack has its extra hit to boost. The Hero's two hypers do exactly
// this.
TEST_F(DerivedStatsTest, ABoostReachesTheFinalAttackOfThePassiveItNames) {
  CharacterInstance c = MakeCharacter(rng_, 140, 50);
  Skill final_attack = FinalAttack();
  Skill hyper;
  hyper.set_name("Advanced Final Attack - Opportunity");
  hyper.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(hyper, JOB_ADVANCEMENT_SWORDMAN);
  hyper.set_max_level(1);
  SkillBoost* boost = hyper.add_boost();
  boost->set_skill_name("Final Attack");
  boost->mutable_effect()->set_final_attack_chance(0.15);
  boost->mutable_effect()->set_damage_pct(0.10);
  const SkillCatalog skills = SkillCatalog::Build({{"final_attack", final_attack},
                                         {"hyper", hyper}});
  ASSERT_TRUE(c.LearnSkill(final_attack, 20));
  ASSERT_TRUE(c.LearnSkill(hyper, 1));

  // The chance goes from 40% to 55%, and only the extra hits get the 10%
  // damage. The multiplier doesn't change, because the boost's damage is
  // separate from the skill's own.
  DerivedStats stats = DerivedStatsFor(c, skills);
  ASSERT_EQ(stats.final_attacks.size(), 1u);
  EXPECT_NEAR(stats.final_attacks[0].chance, 0.55, 1e-9);
  EXPECT_NEAR(stats.final_attacks[0].damage_bonus_pct, 0.10, 1e-9);
  EXPECT_NEAR(stats.final_attacks[0].damage_pct, 1.60, 1e-9);
  EXPECT_NEAR(stats.damage_pct, 0.0, 1e-9);
}

// A buff's boost reaches the named skill only in stats built with that buff
// active. Storm of Arrows doubles Magic Arrow's chance only during the storm,
// and the doubling may pass 100%.
TEST_F(DerivedStatsTest, ABuffsBoostReachesTheNamedSkillOnlyWhileItStands) {
  CharacterInstance c = MakeCharacter(rng_, 140, 50);
  Skill final_attack = FinalAttack();
  Skill storm;
  storm.set_name("Storm of Arrows");
  storm.set_kind(SKILL_KIND_ACTIVE);
  PlaceIn(storm, JOB_ADVANCEMENT_SWORDMAN);
  storm.set_max_level(1);
  storm.mutable_buff()->set_duration_seconds(70.0);
  SkillBoost* boost = storm.mutable_buff()->add_boost();
  boost->set_skill_name("Final Attack");
  boost->set_final_attack_chance_mult(2.0);
  const SkillCatalog skills = SkillCatalog::Build({{"final_attack", final_attack},
                                         {"storm", storm}});
  ASSERT_TRUE(c.LearnSkill(final_attack, 20));
  ASSERT_TRUE(c.LearnSkill(storm, 1));

  DerivedStats down = DerivedStatsFor(c, skills);
  ASSERT_EQ(down.final_attacks.size(), 1u);
  EXPECT_NEAR(down.final_attacks[0].chance, 0.40, 1e-9);

  const BuffUp up[] = {{&skills.all().at("storm")}};
  DerivedStats standing = DerivedStatsFor(c, skills, up);
  ASSERT_EQ(standing.final_attacks.size(), 1u);
  EXPECT_NEAR(standing.final_attacks[0].chance, 0.80, 1e-9);
}

// Throwing Star Barrage's Enhancement: the spread is the barrage's damage, so
// final damage aimed at the barrage reaches the hits it gives Quad Star.
TEST_F(DerivedStatsTest, AGivenHitTakesTheGiversFinalDamage) {
  CharacterInstance c = MakeCharacter(rng_, 140, 50);
  Skill barrage;
  barrage.set_name("Throwing Star Barrage");
  barrage.set_kind(SKILL_KIND_ACTIVE);
  PlaceIn(barrage, JOB_ADVANCEMENT_SWORDMAN);
  barrage.set_max_level(1);
  barrage.mutable_buff()->set_duration_seconds(20.0);
  SkillBoost* spread = barrage.mutable_buff()->add_boost();
  spread->set_skill_name("Quad Star");
  SwingHit* hit = spread->add_extra_hit();
  hit->set_lines(4);
  hit->mutable_base()->set_skill_pct(3.79);
  Skill core;
  core.set_name("Throwing Star Barrage Boost");
  core.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(core, JOB_ADVANCEMENT_SWORDMAN);
  core.set_max_level(1);
  SkillBoost* boost = core.add_boost();
  boost->set_skill_name("Throwing Star Barrage");
  boost->mutable_effect()->set_final_dmg_pct(0.60);
  const SkillCatalog skills = SkillCatalog::Build({{"barrage", barrage}, {"core", core}});
  ASSERT_TRUE(c.LearnSkill(barrage, 1));

  const BuffUp up[] = {{&skills.all().at("barrage")}};
  DerivedStats bare = DerivedStatsFor(c, skills, up);
  ASSERT_EQ(bare.skill_bonus.at("Quad Star").extra_hit.size(), 1u);
  EXPECT_DOUBLE_EQ(
      bare.skill_bonus.at("Quad Star").extra_hit[0].base().final_dmg_pct(),
      0.0);

  ASSERT_TRUE(c.LearnSkill(core, 1));
  DerivedStats cored = DerivedStatsFor(c, skills, up);
  EXPECT_NEAR(
      cored.skill_bonus.at("Quad Star").extra_hit[0].base().final_dmg_pct(),
      0.60, 1e-9);
  // Quad Star's own swing isn't the barrage's.
  EXPECT_DOUBLE_EQ(cored.skill_bonus.at("Quad Star").final_dmg_pct, 0.0);
}

// Benediction's Enhancement: the buff's own final damage grows, additively, and
// only while the buff stands. See SkillBoost::buff_effect.
TEST_F(DerivedStatsTest, ABoostCanLiftABuffsOwnEffect) {
  CharacterInstance c = MakeCharacter(rng_, 140, 50);
  Skill zone;
  zone.set_name("Benediction");
  zone.set_kind(SKILL_KIND_ACTIVE);
  PlaceIn(zone, JOB_ADVANCEMENT_SWORDMAN);
  zone.set_max_level(1);
  zone.mutable_buff()->set_duration_seconds(30.0);
  zone.mutable_buff()->mutable_base()->set_final_dmg_pct(0.33);
  Skill core;
  core.set_name("Benediction Boost");
  core.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(core, JOB_ADVANCEMENT_SWORDMAN);
  core.set_max_level(30);
  SkillBoost* boost = core.add_boost();
  boost->set_skill_name("Benediction");
  boost->mutable_buff_effect()->set_final_dmg_pct(0.025);
  boost->mutable_buff_effect_per_level()->set_final_dmg_pct(0.005);
  const SkillCatalog skills = SkillCatalog::Build({{"zone", zone}, {"core", core}});
  ASSERT_TRUE(c.LearnSkill(zone, 1));
  ASSERT_TRUE(c.LearnSkill(core, 30));

  EXPECT_DOUBLE_EQ(DerivedStatsFor(c, skills).final_dmg_pct, 0.0);
  const BuffUp up[] = {{&skills.all().at("zone")}};
  EXPECT_NEAR(DerivedStatsFor(c, skills, up).final_dmg_pct, 0.50, 1e-9);
}

// The other damage a boost can give a Final Attack: points on the hit's own
// multiplier, like GMS's "Night Lord's Mark Damage: +100% points".
TEST_F(DerivedStatsTest, ABoostCanLiftAFinalAttacksOwnMultiplier) {
  CharacterInstance c = MakeCharacter(rng_, 140, 50);
  Skill final_attack = FinalAttack();
  Skill hyper;
  hyper.set_name("Death Star");
  hyper.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(hyper, JOB_ADVANCEMENT_SWORDMAN);
  hyper.set_max_level(1);
  SkillBoost* boost = hyper.add_boost();
  boost->set_skill_name("Final Attack");
  boost->mutable_effect()->set_skill_pct(1.00);
  std::map<std::string, Skill> skills = {{"final_attack", final_attack},
                                         {"hyper", hyper}};
  ASSERT_TRUE(c.LearnSkill(final_attack, 20));
  ASSERT_TRUE(c.LearnSkill(hyper, 1));

  // 160% becomes 260%, and every hit gets the full amount.
  DerivedStats stats = DerivedStatsFor(c, SkillCatalog::Build(skills));
  ASSERT_EQ(stats.final_attacks.size(), 1u);
  EXPECT_NEAR(stats.final_attacks[0].damage_pct, 2.60, 1e-9);
  EXPECT_NEAR(stats.final_attacks[0].damage_bonus_pct, 0.0, 1e-9);

  // Shaped like Blizzard: a swing with its own Final Attack. The same points
  // already apply to the swing, so the Final Attack must not get them again.
  Skill swung = final_attack;
  swung.set_kind(SKILL_KIND_ATTACK);
  swung.mutable_base()->set_skill_pct(2.00);
  skills["final_attack"] = swung;
  EXPECT_NEAR(DerivedStatsFor(c, SkillCatalog::Build(skills)).final_attacks[0].damage_pct, 1.60,
              1e-9);
}

// A boost can also be negative. Hurricane - Split Attack adds a second arrow
// but cuts each one's damage by a quarter, and combining two final damage
// sources must keep the negative instead of clamping it.
TEST_F(DerivedStatsTest, ABoostCanTakeALeverAway) {
  CharacterInstance c = MakeCharacter(rng_, 140, 50);
  Skill hyper;
  hyper.set_name("Hurricane - Split Attack");
  hyper.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(hyper, JOB_ADVANCEMENT_SWORDMAN);
  hyper.set_max_level(1);
  SkillBoost* boost = hyper.add_boost();
  boost->set_skill_name("Hurricane");
  boost->set_lines(1);
  boost->mutable_effect()->set_final_dmg_pct(-0.25);
  const SkillCatalog skills = SkillCatalog::Build({{"hyper", hyper}});
  ASSERT_TRUE(c.LearnSkill(hyper, 1));

  DerivedStats stats = DerivedStatsFor(c, skills);
  std::map<std::string, SkillBonus>::const_iterator bonus =
      stats.skill_bonus.find("Hurricane");
  ASSERT_NE(bonus, stats.skill_bonus.end());
  EXPECT_NEAR(bonus->second.final_dmg_pct, -0.25, 1e-9);
}

// The levers a boost gives the skill it names reach a HEXA skill that
// supersedes it and inherits its boosts, and only such a one.
TEST_F(DerivedStatsTest, ABoostReachesTheHeirOfTheSkillItNames) {
  CharacterInstance c = MakeCharacter(rng_, 140, 50);
  Skill hyper;
  hyper.set_name("Hurricane - Reinforce");
  hyper.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(hyper, JOB_ADVANCEMENT_SWORDMAN);
  hyper.set_max_level(1);
  SkillBoost* boost = hyper.add_boost();
  boost->set_skill_name("Hurricane");
  boost->mutable_effect()->set_damage_pct(0.20);
  Skill heir;
  heir.set_name("HEXA Hurricane");
  heir.set_kind(SKILL_KIND_ATTACK);
  heir.set_supersedes_skill_name("Hurricane");
  ASSERT_TRUE(c.LearnSkill(hyper, 1));

  for (bool inherits : {true, false}) {
    SCOPED_TRACE(inherits);
    heir.set_inherits_boosts(inherits);
    DerivedStats stats = DerivedStatsFor(c, SkillCatalog::Build({{"hyper", hyper}, {"heir", heir}}));
    std::map<std::string, SkillBonus>::const_iterator bonus =
        stats.skill_bonus.find("HEXA Hurricane");
    if (inherits) {
      ASSERT_NE(bonus, stats.skill_bonus.end());
      EXPECT_NEAR(bonus->second.damage_pct, 0.20, 1e-9);
    } else {
      EXPECT_EQ(bonus, stats.skill_bonus.end());
    }
    EXPECT_NEAR(stats.skill_bonus.at("Hurricane").damage_pct, 0.20, 1e-9);
  }
}

// A boost marked skips_heirs stops at the skill it names, as Death Star's mark
// points do: GMS lists only Night Lord's Mark.
TEST_F(DerivedStatsTest, ABoostThatSkipsHeirsStopsAtTheSkillItNames) {
  CharacterInstance c = MakeCharacter(rng_, 140, 50);
  Skill hyper;
  hyper.set_name("Death Star");
  hyper.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(hyper, JOB_ADVANCEMENT_SWORDMAN);
  hyper.set_max_level(1);
  SkillBoost* boost = hyper.add_boost();
  boost->set_skill_name("Night Lord's Mark");
  boost->mutable_effect()->set_damage_pct(0.20);
  boost->set_skips_heirs(true);
  Skill heir;
  heir.set_name("HEXA Assassin's Mark");
  heir.set_kind(SKILL_KIND_PASSIVE);
  heir.set_supersedes_skill_name("Night Lord's Mark");
  heir.set_inherits_boosts(true);
  ASSERT_TRUE(c.LearnSkill(hyper, 1));

  DerivedStats stats = DerivedStatsFor(c, SkillCatalog::Build({{"hyper", hyper}, {"heir", heir}}));
  EXPECT_EQ(stats.skill_bonus.find("HEXA Assassin's Mark"),
            stats.skill_bonus.end());
  EXPECT_NEAR(stats.skill_bonus.at("Night Lord's Mark").damage_pct, 0.20, 1e-9);
}

// A boost naming a skill the character doesn't have does nothing, and a Final
// Attack no boost names keeps its original values.
TEST_F(DerivedStatsTest, AFinalAttackKeepsItsOwnChanceWhenNobodyNamesIt) {
  CharacterInstance c = MakeCharacter(rng_, 140, 50);
  Skill final_attack = FinalAttack();
  Skill hyper;
  hyper.set_name("Aimed Elsewhere");
  hyper.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(hyper, JOB_ADVANCEMENT_SWORDMAN);
  hyper.set_max_level(1);
  SkillBoost* boost = hyper.add_boost();
  boost->set_skill_name("Some Other Skill");
  boost->mutable_effect()->set_final_attack_chance(0.15);
  const SkillCatalog skills = SkillCatalog::Build({{"final_attack", final_attack},
                                         {"hyper", hyper}});
  ASSERT_TRUE(c.LearnSkill(final_attack, 20));
  ASSERT_TRUE(c.LearnSkill(hyper, 1));

  DerivedStats stats = DerivedStatsFor(c, skills);
  ASSERT_EQ(stats.final_attacks.size(), 1u);
  EXPECT_NEAR(stats.final_attacks[0].chance, 0.40, 1e-9);
}

// A burn on a passive applies to every swing the character makes. A burn on an
// attack stays with that attack, where the swing is priced.
TEST_F(DerivedStatsTest, OnlyAPassivesBurnFollowsTheCharacter) {
  CharacterInstance c = MakeCharacter(rng_, 40, 50);
  Skill venom;
  venom.set_name("Venom");
  venom.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(venom, JOB_ADVANCEMENT_SWORDMAN);
  venom.set_max_level(10);
  venom.mutable_dot()->set_interval_seconds(1.0);
  venom.mutable_dot()->set_duration_seconds(6.0);
  Skill raid = venom;
  raid.set_name("Sudden Raid");
  raid.set_kind(SKILL_KIND_ATTACK);
  raid.set_base_delay_ms(900);
  const SkillCatalog skills = SkillCatalog::Build({{"venom", venom},
                                         {"sudden_raid", raid}});
  ASSERT_TRUE(c.LearnSkill(venom, 7));
  ASSERT_TRUE(c.LearnSkill(raid, 3));

  DerivedStats stats = DerivedStatsFor(c, skills);
  ASSERT_EQ(stats.dots.size(), 1u);
  EXPECT_EQ(stats.dots[0].level, 7);
  EXPECT_DOUBLE_EQ(stats.dots[0].dot.duration_seconds(), 6.0);
}

// Every Final Attack keeps its own entry, including the Hunter's matching pair.
// They are two independent rolls, and one merged entry would need a chance and
// damage that neither source has.
TEST_F(DerivedStatsTest, EveryFinalAttackKeepsItsOwnEntry) {
  CharacterInstance c = MakeCharacter(rng_, 40, 50);
  Skill first = FinalAttack();
  Skill second = FinalAttack();
  second.set_name("Quiver Cartridge");
  Skill ignite = FinalAttack();
  ignite.set_name("Ignite");
  ignite.set_follows_skill_tag(SKILL_TAG_FIRE);
  const SkillCatalog skills = SkillCatalog::Build({
      {"first", first}, {"second", second}, {"ignite", ignite}});
  ASSERT_TRUE(c.LearnSkill(first, 20));
  ASSERT_TRUE(c.LearnSkill(second, 20));
  ASSERT_TRUE(c.LearnSkill(ignite, 20));

  DerivedStats stats = DerivedStatsFor(c, skills);
  ASSERT_EQ(stats.final_attacks.size(), 3u);
  for (int i = 0; i < 3; ++i) {
    EXPECT_NEAR(stats.final_attacks[i].chance, 0.40, 1e-9);
    EXPECT_NEAR(stats.final_attacks[i].damage_pct, 1.60, 1e-9);
  }
  EXPECT_EQ(stats.final_attacks[0].required_tag, SKILL_TAG_UNSPECIFIED);
  EXPECT_EQ(stats.final_attacks[1].required_tag, SKILL_TAG_FIRE);
  EXPECT_EQ(stats.final_attacks[2].required_tag, SKILL_TAG_UNSPECIFIED);
}

// Shaped like Advanced Final Attack: it states all of the Final Attack it
// replaces rather than a difference, so both must never count.
Skill AdvancedFinalAttack() {
  Skill skill;
  skill.set_name("Advanced Final Attack");
  skill.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(skill, JOB_ADVANCEMENT_SWORDMAN);
  skill.set_max_level(30);
  skill.set_supersedes_skill_name("Final Attack");
  skill.mutable_base()->set_final_attack_chance(0.60);
  skill.mutable_base()->set_final_attack_pct(5.10);
  return skill;
}

TEST_F(DerivedStatsTest, AnAdvancedSkillStopsTheOneItSupersedes) {
  CharacterInstance c = MakeCharacter(rng_, 100, 50);
  Skill final_attack = FinalAttack();
  Skill advanced = AdvancedFinalAttack();
  const SkillCatalog skills = SkillCatalog::Build({{"final_attack", final_attack},
                                         {"advanced", advanced}});
  ASSERT_TRUE(c.LearnSkill(final_attack, 20));
  ASSERT_TRUE(c.LearnSkill(advanced, 1));

  // 60% of 5.10 and nothing else: the Fighter's own Final Attack is gone rather
  // than rolled a second time.
  DerivedStats stats = DerivedStatsFor(c, skills);
  ASSERT_EQ(stats.final_attacks.size(), 1u);
  EXPECT_NEAR(stats.final_attacks[0].chance, 0.60, 1e-9);
  EXPECT_NEAR(stats.final_attacks[0].damage_pct, 5.10, 1e-9);
}

// Three cases where a supersede doesn't apply, all from one rule: a skill that
// grants nothing replaces nothing. The superseding skill is unlearned, in
// another branch's book, or missing its gear, and the skill it names keeps
// working.
TEST_F(DerivedStatsTest, ASkillGrantingNothingSupersedesNothing) {
  Skill final_attack = FinalAttack();
  Skill advanced = AdvancedFinalAttack();
  advanced.add_required_equip_type(EQUIP_TYPE_TWO_HANDED_SWORD);

  for (int which = 0; which < 3; ++which) {
    CharacterInstance c = MakeCharacter(rng_, 100, 50);
    EquipWeapon(c,
                which == 2 ? EQUIP_TYPE_POLEARM : EQUIP_TYPE_TWO_HANDED_SWORD);
    ASSERT_TRUE(c.LearnSkill(final_attack, 20));
    if (which != 0) {
      ASSERT_TRUE(c.LearnSkill(advanced, 1));
    }
    // Learned in this character's own book, then put in the catalog as another
    // branch's. That is the only way to have a level in a book you don't hold,
    // and it is what a shared display name really does.
    Skill theirs = advanced;
    if (which == 1) {
      theirs.clear_placement();
      PlaceIn(theirs, JOB_ADVANCEMENT_FIGHTER);
    }
    const SkillCatalog skills = SkillCatalog::Build({{"final_attack", final_attack},
                                           {"advanced", theirs}});

    // Summed rather than read from one source, so a failing case reports
    // instead of aborting the next two. It also distinguishes 3.70 (both
    // counted) and 3.06 (the wrong one counted) from the correct 0.64.
    double total = 0.0;
    for (const FinalAttackSource& source :
         DerivedStatsFor(c, skills).final_attacks) {
      total += source.chance * source.damage_pct;
    }
    EXPECT_NEAR(total, 0.64, 1e-9) << "case " << which;
  }
}

// --- Exclusive groups ---

// The Sharp Eyes pair, the case groups exist for: a Decent version that beats
// three points in the real skill and loses to a maxed one, plus a stat it
// grants that no other member of the group gives.
Skill SharpEyes() {
  Skill skill;
  skill.set_name("Sharp Eyes");
  skill.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(skill, JOB_ADVANCEMENT_SWORDMAN);
  skill.set_max_level(20);
  skill.set_exclusive_group("Sharp Eyes");
  skill.mutable_base()->set_crit_rate(0.01);
  skill.mutable_per_level()->set_crit_rate(0.01);
  *skill.mutable_ally_base() = skill.base();
  *skill.mutable_ally_per_level() = skill.per_level();
  return skill;
}

Skill DecentSharpEyes() {
  Skill skill;
  skill.set_name("Decent Sharp Eyes");
  skill.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(skill, JOB_ADVANCEMENT_SWORDMAN);
  skill.set_max_level(30);
  skill.set_exclusive_group("Sharp Eyes");
  skill.mutable_base()->set_crit_rate(0.10);
  skill.mutable_base()->set_luk(6);
  return skill;
}

TEST_F(DerivedStatsTest, ExclusiveGroupPaysBestAndTiesOnce) {
  Skill sharp = SharpEyes();
  Skill decent = DecentSharpEyes();
  Skill loose = DecentSharpEyes();
  loose.set_name("Critical Shot");
  loose.clear_exclusive_group();
  loose.mutable_base()->set_crit_rate(0.05);
  loose.mutable_base()->clear_luk();
  std::map<std::string, Skill> skills = {
      {"sharp_eyes", sharp}, {"decent", decent}, {"loose", loose}};
  CharacterInstance c = MakeCharacter(rng_, 100, 0);
  ASSERT_TRUE(c.LearnSkill(decent, 1));
  ASSERT_TRUE(c.LearnSkill(sharp, 3));

  DerivedStats stats = DerivedStatsFor(c, SkillCatalog::Build(skills));
  EXPECT_NEAR(stats.crit_rate, 0.10, 1e-9);
  EXPECT_EQ(stats.skill_stats.luk(), 6);

  ASSERT_TRUE(c.LearnSkill(sharp, 17));
  stats = DerivedStatsFor(c, SkillCatalog::Build(skills));
  EXPECT_NEAR(stats.crit_rate, 0.20, 1e-9);
  EXPECT_EQ(stats.skill_stats.luk(), 6);

  // Tied group members count once; ungrouped skills still sum.
  skills["decent"].mutable_base()->set_crit_rate(0.20);
  ASSERT_TRUE(c.LearnSkill(loose, 1));
  EXPECT_NEAR(DerivedStatsFor(c, SkillCatalog::Build(skills)).crit_rate, 0.25, 1e-9);
}

TEST_F(DerivedStatsTest, SkillStatsJoinWornStatsInTheTotal) {
  CharacterInstance c = MakeCharacter(rng_, 15, 50);
  EquipArmor(c, /*max_hp=*/0, /*def=*/7);
  Skill nimble = NimbleBody();
  Skill iron_body = IronBody();
  const SkillCatalog skills = SkillCatalog::Build({{"nimble_body", nimble},
                                         {"iron_body", iron_body}});
  ASSERT_TRUE(c.LearnSkill(nimble, 5));
  ASSERT_TRUE(c.LearnSkill(iron_body, 1));

  // The total is what the rest of the game reads: the skill's LUK and the
  // armor's DEF end up in the same stat line, no longer distinguishable.
  DerivedStats stats = DerivedStatsFor(c, skills);
  EquipStats total = TotalEquipStats(c, stats);
  EXPECT_EQ(total.luk(), 5);
  // 7 worn and 10 from Iron Body. This is DEF as a stat line holds it, which
  // isn't the character's DEF: stats.def adds the primary-stat base on top,
  // here the 2 from the skill's 5 LUK.
  EXPECT_EQ(total.def(), 17);
  EXPECT_EQ(stats.def, 19);
}

// --- base DEF and %DEF ---

TEST_F(DerivedStatsTest, BaseDefFromStatsGearAndPassives) {
  // 1.5*13 + 0.4*(4+4) = 22.7 floored; INT gives none.
  EXPECT_EQ(DerivedStatsFor(MakeStatCharacter(rng_, 13, 4, 4, 4), {}).def, 22);
  EXPECT_EQ(DerivedStatsFor(MakeStatCharacter(rng_, 0, 0, 500, 0), {}).def, 0);
  EXPECT_EQ(DerivedStatsFor(MakeStatCharacter(rng_, 100, 0, 0, 0), {}).def,
            150);
  EXPECT_EQ(DerivedStatsFor(MakeStatCharacter(rng_, 0, 100, 0, 0), {}).def, 40);
  EXPECT_EQ(DerivedStatsFor(MakeStatCharacter(rng_, 0, 0, 0, 100), {}).def, 40);

  // Gear stats buy DEF identically to allocated stats; worn DEF adds on top.
  CharacterInstance worn = MakeStatCharacter(rng_, 0, 0, 0, 0);
  EquipStrRing(worn, /*str=*/100);
  EXPECT_EQ(DerivedStatsFor(worn, {}).def, 150);
  CharacterInstance armored = MakeStatCharacter(rng_, 100, 0, 0, 0);
  EquipArmor(armored, /*max_hp=*/0, /*def=*/30);
  EXPECT_EQ(DerivedStatsFor(armored, {}).def, 180);

  // Passive stats contribute identically (20 LUK -> 8 DEF).
  CharacterInstance passive = MakeCharacter(rng_, 15, 50);
  Skill nimble = NimbleBody();
  const SkillCatalog skills = SkillCatalog::Build({{"nimble_body", nimble}});
  ASSERT_TRUE(passive.LearnSkill(nimble, 20));
  EXPECT_EQ(DerivedStatsFor(passive, skills).def, 8);
}

TEST_F(DerivedStatsTest, DefPercentMultipliesAndLeavesBaseAlone) {
  // Positive %DEF scales stats + worn + flat grant, leaving base_def alone.
  CharacterInstance c = MakeStatCharacter(rng_, 100, 0, 0, 0);
  EquipArmor(c, /*max_hp=*/0, /*def=*/30);
  Skill mastery = IronBody();
  mastery.mutable_base()->set_def_pct(0.5);
  mastery.mutable_per_level()->set_def_pct(0.0);
  const SkillCatalog skills = SkillCatalog::Build({{"iron_body", mastery}});
  ASSERT_TRUE(c.LearnSkill(mastery, 1));
  DerivedStats boosted = DerivedStatsFor(c, skills);
  EXPECT_EQ(boosted.base_def, 150);
  EXPECT_EQ(boosted.def, 285);

  // Negative %DEF lowers total DEF; two %DEF sources multiply (1.30 * 0.75).
  CharacterInstance mult = MakeStatCharacter(rng_, 100, 0, 0, 0);
  Skill reckless = IronBody();
  reckless.set_name("Reckless Hunt");
  reckless.mutable_base()->clear_def();
  reckless.mutable_per_level()->clear_def();
  reckless.set_max_level(10);
  reckless.mutable_base()->set_def_pct(-0.07);
  reckless.mutable_per_level()->set_def_pct(-0.02);
  Skill phoenix = reckless;
  phoenix.set_name("Phoenix");
  phoenix.set_max_level(1);
  phoenix.mutable_base()->set_def_pct(0.30);
  phoenix.mutable_per_level()->clear_def_pct();
  const SkillCatalog mult_skills =
      SkillCatalog::Build({{"phoenix", phoenix}, {"reckless", reckless}});
  ASSERT_TRUE(mult.LearnSkill(reckless, 10));
  DerivedStats cut = DerivedStatsFor(mult, mult_skills);
  EXPECT_EQ(cut.base_def, 150);
  EXPECT_EQ(cut.def, 112);

  ASSERT_TRUE(mult.LearnSkill(phoenix, 1));
  EXPECT_EQ(DerivedStatsFor(mult, mult_skills).def, 146);
}

// Combat Orders as the White Knight's book states it: one level for most of the
// ladder and two at the top. The per-level form can only express that step by
// carrying a fraction.
Skill CombatOrders() {
  Skill skill;
  skill.set_name("Combat Orders");
  skill.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(skill, JOB_ADVANCEMENT_SWORDMAN);
  skill.set_max_level(10);
  skill.mutable_base()->set_skill_level_bonus(1.0);
  skill.mutable_per_level()->set_skill_level_bonus(0.11111111111);
  return skill;
}

TEST_F(DerivedStatsTest, BonusLevelsClimbInWholeStepsAndStopAtTwo) {
  CharacterInstance c = MakeCharacter(rng_, 100, 0);
  Skill orders = CombatOrders();
  const SkillCatalog skills = SkillCatalog::Build({{"combat_orders", orders}});

  EXPECT_EQ(BonusSkillLevels(c, skills), 0);
  ASSERT_TRUE(c.LearnSkill(orders, 1));
  EXPECT_EQ(BonusSkillLevels(c, skills), 1);
  ASSERT_TRUE(c.LearnSkill(orders, 8));
  EXPECT_EQ(BonusSkillLevels(c, skills), 1);
  ASSERT_TRUE(c.LearnSkill(orders, 1));
  EXPECT_EQ(BonusSkillLevels(c, skills), 2);
}

TEST_F(DerivedStatsTest, BonusSkillLevelsApplyCapAndGroupRules) {
  CharacterInstance c = MakeCharacter(rng_, 100, 0);
  Skill iron_body = IronBody();
  Skill orders = CombatOrders();
  orders.set_exclusive_group("Combat Orders");
  Skill decent = CombatOrders();
  decent.set_name("Decent Combat Orders");
  decent.set_exclusive_group("Combat Orders");
  decent.set_max_level(30);
  decent.clear_per_level();
  std::map<std::string, Skill> skills = {
      {"iron_body", iron_body}, {"combat_orders", orders}, {"decent", decent}};

  ASSERT_TRUE(c.LearnSkill(decent, 30));
  EXPECT_EQ(BonusSkillLevels(c, SkillCatalog::Build(skills)), 1);
  // Unlearned skill stays unlearned.
  EXPECT_EQ(EffectiveSkillLevel(c, iron_body, 1), 0);
  EXPECT_EQ(DerivedStatsFor(c, SkillCatalog::Build(skills)).def, 0);

  // Exclusive group pays best (2), not sum (3); granting skill skips itself.
  ASSERT_TRUE(c.LearnSkill(orders, 10));
  int bonus = BonusSkillLevels(c, SkillCatalog::Build(skills));
  ASSERT_EQ(bonus, 2);
  EXPECT_EQ(EffectiveSkillLevel(c, orders, bonus), 10);

  // Raises learned passive, stops at master level unless marked.
  ASSERT_TRUE(c.LearnSkill(iron_body, 18));
  EXPECT_EQ(DerivedStatsFor(c, SkillCatalog::Build(skills)).def, 200);
  ASSERT_TRUE(c.LearnSkill(iron_body, 2));
  EXPECT_EQ(EffectiveSkillLevel(c, iron_body, bonus), 20);

  skills["iron_body"].set_exceeds_master_level(true);
  EXPECT_EQ(EffectiveSkillLevel(c, skills["iron_body"], bonus), 22);
  EXPECT_EQ(EffectiveSkillLevel(c, skills["iron_body"], 5), 22);
  EXPECT_EQ(DerivedStatsFor(c, SkillCatalog::Build(skills)).def, 220);
}

TEST_F(DerivedStatsTest, LevelWithBonusRules) {
  Skill iron_body = IronBody();
  Skill marked = IronBody();
  marked.set_exceeds_master_level(true);
  Skill hyper = IronBody();
  hyper.set_hyper(true);
  Skill node = IronBody();
  node.set_v_node(V_NODE_KIND_COMMON);
  Skill fairy = IronBody();
  fairy.set_account_levels_per_level(10);
  Skill beginner = IronBody();
  beginner.clear_placement();
  PlaceIn(beginner, JOB_ADVANCEMENT_BEGINNER);
  Skill link = IronBody();
  link.set_link_line(JOB_ROGUE);
  Skill hexa = IronBody();
  hexa.set_hexa_node(HEXA_NODE_KIND_ORIGIN);
  Skill rider = IronBody();
  rider.set_hexa_core("HEXA Quiver Cartridge");

  EXPECT_EQ(LevelWithBonus(iron_body, 5, 2), 7);
  EXPECT_EQ(LevelWithBonus(iron_body, 0, 2), 0);
  EXPECT_EQ(LevelWithBonus(iron_body, 19, 2), 20);
  EXPECT_EQ(LevelWithBonus(marked, 19, 2), 21);
  EXPECT_EQ(LevelWithBonus(CombatOrders(), 5, 2), 5);
  EXPECT_EQ(LevelWithBonus(hyper, 5, 2), 5);
  EXPECT_EQ(LevelWithBonus(node, 5, 2), 5);
  EXPECT_EQ(LevelWithBonus(hexa, 5, 2), 5);
  EXPECT_EQ(LevelWithBonus(rider, 5, 2), 5);
  EXPECT_EQ(LevelWithBonus(fairy, 5, 2), 5);
  EXPECT_EQ(LevelWithBonus(beginner, 5, 2), 5);
  EXPECT_EQ(LevelWithBonus(link, 5, 2), 5);
}

// The account's progress is what counts: every character gets Blessing of the
// Fairy, whatever book they hold and without spending anything.
TEST_F(DerivedStatsTest, ASkillNobodyBuysStillPays) {
  Skill fairy;
  fairy.set_name("Blessing of the Fairy");
  fairy.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(fairy, JOB_ADVANCEMENT_BEGINNER);
  fairy.set_account_levels_per_level(10);
  fairy.mutable_base()->set_attack(1);
  fairy.mutable_per_level()->set_attack(1);
  const SkillCatalog skills = SkillCatalog::Build({{"blessing_of_the_fairy", fairy}});

  CharacterInstance c = MakeCharacter(rng_, 137, 0);
  EXPECT_EQ(DerivedStatsFor(c, skills).skill_stats.attack(), 13);

  CharacterInstance fresh = MakeCharacter(rng_, 1, 0);
  EXPECT_EQ(DerivedStatsFor(fresh, skills).skill_stats.attack(), 0)
      << "nothing until the account reaches ten";
}

// A guild passive is held whole once the account reaches its level, whichever
// character got there, and grants nothing a level short.
TEST_F(DerivedStatsTest, GuildPassivesArriveWithTheAccount) {
  Skill expertise;
  expertise.set_name("Guild Expertise");
  expertise.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(expertise, JOB_ADVANCEMENT_BEGINNER);
  expertise.set_guild(GUILD_SKILL_PASSIVE);
  expertise.set_max_level(1);
  expertise.mutable_base()->set_attack(45);
  Skill power = expertise;
  power.set_name("Special Power");
  power.clear_base();
  power.mutable_base()->set_arcane_force(30);
  const SkillCatalog skills = SkillCatalog::Build({{"guild_expertise", expertise},
                                         {"special_power", power}});

  CharacterInstance alt = MakeCharacter(rng_, kGuildSkillsLevel - 10, 0);
  alt.set_account_max_level(kGuildSkillsLevel - 1);
  EXPECT_EQ(DerivedStatsFor(alt, skills).skill_stats.attack(), 0);
  EXPECT_EQ(OwnedArcaneForce(alt, skills), 0);

  alt.set_account_max_level(kGuildSkillsLevel);
  EXPECT_EQ(alt.skill_level(expertise), 1);
  EXPECT_EQ(DerivedStatsFor(alt, skills).skill_stats.attack(), 45);
  EXPECT_EQ(OwnedArcaneForce(alt, skills), 30);

  CharacterInstance main = MakeCharacter(rng_, kGuildSkillsLevel, 0);
  EXPECT_EQ(OwnedArcaneForce(main, skills), 30) << "their own level counts";
}

// A level-200 character with 1000 STR from AP, so a 1% share is 10 points.
CharacterInstance StrongCharacter(std::mt19937& rng) {
  Character proto;
  proto.set_level(200);
  proto.set_job(JOB_SWORDMAN);
  proto.set_job_stage(1);
  proto.mutable_allocated_stats()->set_str(1000);
  NeutralAbility(proto);
  return CharacterInstance(rng, std::move(proto));
}

// A familiar of `level` with `types` for lines, each at its rank.
Familiar FamiliarWith(const std::string& name, int level,
                      const std::vector<FamiliarLineType>& types) {
  Familiar familiar;
  familiar.set_name(name);
  familiar.set_level(level);
  for (FamiliarLineType type : types) {
    FamiliarLine* line = familiar.add_lines();
    line->set_type(type);
    line->set_rank(FamiliarRank(level));
  }
  return familiar;
}

// A summoned familiar's %STR scales the same pile a potential's does, and it
// gives nothing once switched out.
TEST_F(DerivedStatsTest, ASummonedFamiliarsLinesCount) {
  CharacterInstance c = StrongCharacter(rng_);
  FamiliarBook book;
  *book.add_familiars() = FamiliarWith(
      "Snail", 4,
      {FAMILIAR_LINE_TYPE_STR_PCT, FAMILIAR_LINE_TYPE_IGNORE_DEFENSE_40});
  c.set_familiars(book);
  const DerivedStats summoned = DerivedStatsFor(c, {});
  ASSERT_TRUE(c.SwitchFamiliar(StatPreset::kFirst, 0, "Slime"));
  const DerivedStats out = DerivedStatsFor(c, {});
  EXPECT_EQ(summoned.skill_stats.str() - out.skill_stats.str(), 60);
  EXPECT_NEAR(summoned.ied, CombineIgnoredDefense(out.ied, 0.40), 1e-9);
}

// Each activity reads its own preset's familiars, and the boss drop line pays
// only at a boss, read from the Drop preset as the roll's gear is.
TEST_F(DerivedStatsTest, FamiliarsFollowTheActivitysPreset) {
  CharacterInstance c = MakeCharacter(rng_, 200, 0);
  c.set_autoswap_presets(true);
  FamiliarBook book;
  *book.add_familiars() = FamiliarWith(
      "Slime", 4,
      {FAMILIAR_LINE_TYPE_BOSS_DAMAGE_40, FAMILIAR_LINE_TYPE_BOSS_DROP_RATE});
  c.set_familiars(book);
  const DerivedStats farm_before =
      DerivedStatsFor(c, {}, {}, {}, Activity::kFarming);
  const DerivedStats boss_before =
      DerivedStatsFor(c, {}, {}, {}, Activity::kBossing);
  ASSERT_TRUE(
      c.SwitchFamiliar(AutoswapSlotFor(Activity::kBossing), 0, "Slime"));
  const DerivedStats farm = DerivedStatsFor(c, {}, {}, {}, Activity::kFarming);
  const DerivedStats boss = DerivedStatsFor(c, {}, {}, {}, Activity::kBossing);
  EXPECT_DOUBLE_EQ(farm.boss_pct, farm_before.boss_pct);
  EXPECT_DOUBLE_EQ(boss.boss_pct, boss_before.boss_pct + 0.40);
  EXPECT_DOUBLE_EQ(boss.item_drop_pct, boss_before.item_drop_pct)
      << "the Boss preset's drop line isn't the roll's";

  ASSERT_TRUE(c.SwitchFamiliar(kDropPreset, 0, "Slime"));
  EXPECT_DOUBLE_EQ(
      DerivedStatsFor(c, {}, {}, {}, Activity::kBossing).item_drop_pct,
      boss_before.item_drop_pct + kFamiliarBossDropPct);
  ASSERT_TRUE(
      c.SwitchFamiliar(AutoswapSlotFor(Activity::kFarming), 0, "Slime"));
  EXPECT_DOUBLE_EQ(
      DerivedStatsFor(c, {}, {}, {}, Activity::kFarming).item_drop_pct,
      farm_before.item_drop_pct)
      << "the drop line is for boss drops alone";
}

// Familiar Bond adds one stat per level, its level set by the account's
// familiar levels added up.
TEST_F(DerivedStatsTest, FamiliarBondClimbsWithTheFamiliars) {
  std::map<std::string, Skill> skills = {
      {"familiar_bond",
       TestData<Skill>("skills/beginner").at("familiar_bond")}};
  const Skill& bond = skills.at("familiar_bond");
  CharacterInstance c = StrongCharacter(rng_);
  EXPECT_EQ(c.skill_level(bond), 0);
  const DerivedStats none = DerivedStatsFor(c, SkillCatalog::Build(skills));

  FamiliarBook book;
  *book.add_familiars() = FamiliarWith("Snail", 2, {});
  c.set_familiars(book);
  EXPECT_EQ(c.skill_level(bond), 1);
  const DerivedStats one = DerivedStatsFor(c, SkillCatalog::Build(skills));
  EXPECT_EQ(one.skill_stats.str() - none.skill_stats.str(), 4);

  *book.add_familiars() = FamiliarWith("Slime", 1, {});
  c.set_familiars(book);
  EXPECT_EQ(c.skill_level(bond), 2);
  const DerivedStats two = DerivedStatsFor(c, SkillCatalog::Build(skills));
  EXPECT_NEAR(two.attack_pct - one.attack_pct, 0.03, 1e-9);

  *book.add_familiars() = FamiliarWith("Yeti", 4, {});
  *book.add_familiars() = FamiliarWith("Rash", 1, {});
  c.set_familiars(book);
  EXPECT_EQ(c.skill_level(bond), 3);
  const DerivedStats three = DerivedStatsFor(c, SkillCatalog::Build(skills));
  EXPECT_EQ(three.skill_stats.str() - two.skill_stats.str(), 10)
      << "1% of the 1004 STR pile";

  book.clear_familiars();
  for (const FamiliarSpecies& species : FamiliarRoster()) {
    *book.add_familiars() = FamiliarWith(species.name, kFamiliarMaxLevel, {});
  }
  c.set_familiars(book);
  EXPECT_EQ(c.skill_level(bond), 6);
  const DerivedStats six = DerivedStatsFor(c, SkillCatalog::Build(skills));
  EXPECT_NEAR(six.ied, CombineIgnoredDefense(none.ied, 0.15), 1e-9);
  EXPECT_NEAR(six.crit_rate - none.crit_rate, 0.03, 1e-9);
  EXPECT_NEAR(six.damage_pct - none.damage_pct, 0.03, 1e-9);
  EXPECT_FALSE(c.LearnSkill(bond, 1)) << "nothing buys it";
}

// Another branch's Combat Orders isn't this character's, so it grants nothing.
// The same rule keeps a Page's Weapon Mastery off a Fighter.
TEST_F(DerivedStatsTest, BonusLevelsComeOnlyFromTheCharactersOwnBook) {
  CharacterInstance c = MakeCharacter(rng_, 100, 0);
  Skill iron_body = IronBody();
  Skill orders = CombatOrders();
  std::map<std::string, Skill> skills = {{"iron_body", iron_body},
                                         {"combat_orders", orders}};
  ASSERT_TRUE(c.LearnSkill(iron_body, 18));
  ASSERT_TRUE(c.LearnSkill(orders, 10));
  // Learned, then moved into a book this Swordman doesn't hold. The level
  // stays, since it is keyed by display name, but stops counting.
  skills["combat_orders"].mutable_placement(0)->set_job_advancement(
      JOB_ADVANCEMENT_MAGICIAN);

  EXPECT_EQ(BonusSkillLevels(c, SkillCatalog::Build(skills)), 0);
  EXPECT_EQ(DerivedStatsFor(c, SkillCatalog::Build(skills)).def, 180);
}

// GMS puts permanent grants on active skills and marks them "[Passive Effects:
// ...]". Phoenix is a summon that also raises DEF permanently. So a skill's
// kind decides what it does in a fight, not whether its levers are read.
TEST_F(DerivedStatsTest, AnAttackSkillsPermanentGrantsStillLand) {
  CharacterInstance c = MakeCharacter(rng_, 15, 50);
  Skill phoenix;
  phoenix.set_name("Phoenix");
  phoenix.set_kind(SKILL_KIND_AUTO_ATTACK);
  PlaceIn(phoenix, JOB_ADVANCEMENT_SWORDMAN);
  phoenix.set_max_level(10);
  phoenix.mutable_base()->set_skill_pct(2.28);  // what it hits for
  phoenix.mutable_base()->set_def(30);          // and what it grants for good
  phoenix.mutable_base()->set_max_hp_pct(0.10);
  const SkillCatalog skills = SkillCatalog::Build({{"phoenix", phoenix}});
  ASSERT_TRUE(c.LearnSkill(phoenix, 1));

  DerivedStats stats = DerivedStatsFor(c, skills);
  EXPECT_EQ(stats.max_hp, 55);
  EXPECT_EQ(stats.def, 30);
  // Its damage belongs to the fight and stays out of the stat line.
  EXPECT_DOUBLE_EQ(stats.damage_pct, 0.0);
}

// Fighter, Page and Spearman share skill names, and learned levels are keyed by
// display name, so the catalog has several entries matching one learned level.
// Only the character's own book may count, or the other branch's copy doubles
// it.
TEST_F(DerivedStatsTest, AnotherBranchsCopyOfASharedNameIsIgnored) {
  Character proto;
  proto.set_level(60);
  proto.set_job(JOB_SPEARMAN);
  proto.set_job_stage(2);
  (*proto.mutable_skill_levels())["Physical Training"] = 5;
  NeutralAbility(proto);
  CharacterInstance c(rng_, std::move(proto));

  Skill mine = PhysicalTraining();
  PlaceIn(mine, JOB_ADVANCEMENT_SPEARMAN);
  Skill theirs = mine;
  theirs.clear_placement();
  PlaceIn(theirs, JOB_ADVANCEMENT_FIGHTER);
  const SkillCatalog skills = SkillCatalog::Build({{"spearman_physical_training", mine},
                                         {"fighter_physical_training", theirs}});

  // 30 STR, not 60: the Fighter's entry is another job's book.
  EXPECT_EQ(DerivedStatsFor(c, skills).skill_stats.str(), 30);
}

// Combo orbs use the max ring count across skills, price every per-orb lever
// across the book, and multiply the whole ring by combo_orb_gain_pct.
TEST_F(DerivedStatsTest, ComboOrbsPriceMaxRingAndGain) {
  CharacterInstance c = MakeCharacter(rng_, 200, 0);
  Skill combo;
  combo.set_name("Combo Attack");
  combo.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(combo, JOB_ADVANCEMENT_SWORDMAN);
  combo.set_max_level(1);
  combo.set_combo_orbs(5);
  combo.mutable_base()->set_attack_per_combo_orb(2);

  Skill synergy;
  synergy.set_name("Combo Synergy");
  synergy.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(synergy, JOB_ADVANCEMENT_SWORDMAN);
  synergy.set_max_level(20);
  synergy.mutable_base()->set_final_dmg_pct_per_combo_orb(0.005);
  synergy.mutable_per_level()->set_final_dmg_pct_per_combo_orb(0.005);

  Skill advanced;
  advanced.set_name("Advanced Combo");
  advanced.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(advanced, JOB_ADVANCEMENT_SWORDMAN);
  advanced.set_max_level(20);
  advanced.set_combo_orbs(5);
  advanced.set_combo_orbs_per_level(0.26316);

  Skill rush;
  rush.set_name("Boss Rush");
  rush.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(rush, JOB_ADVANCEMENT_SWORDMAN);
  rush.set_max_level(1);
  rush.mutable_base()->set_boss_pct_per_combo_orb(0.02);
  rush.mutable_base()->set_def_per_combo_orb(100);

  Skill instinct;
  instinct.set_name("Instinctual Combo");
  instinct.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(instinct, JOB_ADVANCEMENT_SWORDMAN);
  instinct.set_max_level(1);
  instinct.mutable_base()->set_combo_orb_gain_pct(0.13);

  const SkillCatalog skills = SkillCatalog::Build({{"combo_attack", combo},
                                         {"combo_synergy", synergy},
                                         {"advanced_combo", advanced},
                                         {"boss_rush", rush},
                                         {"instinctual_combo", instinct}});
  ASSERT_TRUE(c.LearnSkill(combo, 1));
  ASSERT_TRUE(c.LearnSkill(synergy, 20));
  ASSERT_TRUE(c.LearnSkill(rush, 1));
  DerivedStats five = DerivedStatsFor(c, skills);
  EXPECT_EQ(five.skill_stats.attack(), 10);
  EXPECT_NEAR(five.final_dmg_pct, 0.50, 1e-9);
  EXPECT_NEAR(five.boss_pct, 0.10, 1e-9);
  EXPECT_EQ(five.skill_stats.def(), 500);

  // Advanced Combo widens the ring to 10 (max, not sum 5+10).
  ASSERT_TRUE(c.LearnSkill(advanced, 20));
  DerivedStats ten = DerivedStatsFor(c, skills);
  EXPECT_EQ(ten.skill_stats.attack(), 20);
  EXPECT_NEAR(ten.final_dmg_pct, 1.0, 1e-9);
  EXPECT_NEAR(ten.boss_pct, 0.20, 1e-9);
  EXPECT_EQ(ten.skill_stats.def(), 1000);

  ASSERT_TRUE(c.LearnSkill(instinct, 1));
  DerivedStats gained = DerivedStatsFor(c, skills);
  EXPECT_EQ(gained.skill_stats.attack(), 22);
  EXPECT_NEAR(gained.final_dmg_pct, 1.13, 1e-9);
  EXPECT_NEAR(gained.boss_pct, 0.226, 1e-9);
  EXPECT_EQ(gained.skill_stats.def(), 1130);
}

// Shaped like Sword Illusion: six orbs' worth of final damage added to the
// ring. They count only for that lever, and a gain raises them like the rest of
// the ring.
TEST_F(DerivedStatsTest, LitOrbsPayFinalDamageAndNothingElse) {
  CharacterInstance c = MakeCharacter(rng_, 200, 0);
  Skill combo;
  combo.set_name("Advanced Combo");
  combo.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(combo, JOB_ADVANCEMENT_SWORDMAN);
  combo.set_max_level(1);
  combo.set_combo_orbs(10);
  combo.mutable_base()->set_attack_per_combo_orb(2);
  combo.mutable_base()->set_final_dmg_pct_per_combo_orb(0.10);
  combo.mutable_base()->set_boss_pct_per_combo_orb(0.02);
  std::map<std::string, Skill> skills = {{"advanced_combo", combo}};
  ASSERT_TRUE(c.LearnSkill(combo, 1));

  Skill illusion;
  illusion.set_name("Sword Illusion");
  illusion.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(illusion, JOB_ADVANCEMENT_SWORDMAN);
  illusion.set_max_level(1);
  illusion.mutable_base()->set_final_dmg_combo_orbs(6);
  skills.insert({"sword_illusion", illusion});
  ASSERT_TRUE(c.LearnSkill(illusion, 1));

  // Sixteen orbs of final damage, and ten orbs of everything else.
  DerivedStats lit = DerivedStatsFor(c, SkillCatalog::Build(skills));
  EXPECT_NEAR(lit.final_dmg_pct, 1.60, 1e-9);
  EXPECT_EQ(lit.skill_stats.attack(), 20);
  EXPECT_NEAR(lit.boss_pct, 0.20, 1e-9);

  // A gain raises the six along with the ten: 18.08 orbs rather than 16.
  Skill instinct;
  instinct.set_name("Instinctual Combo");
  instinct.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(instinct, JOB_ADVANCEMENT_SWORDMAN);
  instinct.set_max_level(1);
  instinct.mutable_base()->set_combo_orb_gain_pct(0.13);
  skills.insert({"instinctual_combo", instinct});
  ASSERT_TRUE(c.LearnSkill(instinct, 1));
  EXPECT_NEAR(DerivedStatsFor(c, SkillCatalog::Build(skills)).final_dmg_pct, 1.808, 1e-9);
}

// The two damage levers only differ once there is a second source: % damage
// adds, final damage multiplies. Two skills of 10% each give 20% and 21%.
TEST_F(DerivedStatsTest, DamagePercentSumsAndFinalDamageMultiplies) {
  CharacterInstance c = MakeCharacter(rng_, 60, 0);
  std::map<std::string, Skill> skills;
  for (const std::string& name : {"first", "second"}) {
    Skill skill;
    skill.set_name(name);
    skill.set_kind(SKILL_KIND_PASSIVE);
    PlaceIn(skill, JOB_ADVANCEMENT_SWORDMAN);
    skill.set_max_level(1);
    skill.mutable_base()->set_damage_pct(0.10);
    skill.mutable_base()->set_final_dmg_pct(0.10);
    ASSERT_TRUE(c.LearnSkill(skill, 1));
    skills[name] = skill;
  }

  DerivedStats stats = DerivedStatsFor(c, skills);
  EXPECT_DOUBLE_EQ(stats.damage_pct, 0.20);
  // Not DOUBLE_EQ: 1.1 * 1.1 - 1 lands a few ulps off 0.21.
  EXPECT_NEAR(stats.final_dmg_pct, 0.21, 1e-9);
}

// Both levers must reach the damage formula, and only PassiveOffenseFor carries
// them there.
TEST_F(DerivedStatsTest, TheDamageLeversReachTheOffenseStats) {
  DerivedStats stats;
  stats.damage_pct = 0.15;
  stats.final_dmg_pct = 0.25;
  stats.crit_dmg = 0.05;
  stats.ied = 0.25;
  stats.skill_bonus["Slash"].skill_pct = 0.3;
  stats.skill_bonus["Stab"].skill_pct = 0.4;
  Skill slash;
  slash.set_name("Slash");
  for (const PassiveOffense& passives :
       {PassiveOffenseFor(stats), PassiveOffenseFor(stats, &slash),
        PassiveOffenseFor(stats, nullptr)}) {
    EXPECT_DOUBLE_EQ(passives.damage_pct, 0.15);
    EXPECT_DOUBLE_EQ(passives.final_dmg_pct, 0.25);
    EXPECT_DOUBLE_EQ(passives.crit_dmg, 0.05);
    EXPECT_DOUBLE_EQ(passives.ied, 0.25);
  }
  EXPECT_EQ(PassiveOffenseFor(stats).skill_bonus.size(), 2u);
  // One attack's stats read only its own bonus, so only that one is carried.
  const PassiveOffense slashing = PassiveOffenseFor(stats, &slash);
  ASSERT_EQ(slashing.skill_bonus.size(), 1u);
  EXPECT_DOUBLE_EQ(slashing.skill_bonus.at("Slash").skill_pct, 0.3);
  EXPECT_TRUE(PassiveOffenseFor(stats, nullptr).skill_bonus.empty());
}

// Shaped like Marksmanship: 6% of the monster's DEF ignored at level 1, plus a
// point per level.
Skill Marksmanship() {
  Skill skill;
  skill.set_name("Marksmanship");
  skill.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(skill, JOB_ADVANCEMENT_SWORDMAN);
  skill.set_max_level(20);
  skill.mutable_base()->set_ied_pct(0.06);
  skill.mutable_per_level()->set_ied_pct(0.01);
  return skill;
}

// Marksmanship's other half: attack raised by a percentage rather than a flat
// amount, from 6% plus a point per level.
Skill AttackPercent() {
  Skill skill;
  skill.set_name("Marksmanship");
  skill.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(skill, JOB_ADVANCEMENT_SWORDMAN);
  skill.set_max_level(20);
  skill.mutable_base()->set_attack_pct(0.06);
  skill.mutable_per_level()->set_attack_pct(0.01);
  return skill;
}

TEST_F(DerivedStatsTest, AttackPercentScalesWornAndGrantedAlike) {
  CharacterInstance c = MakeCharacter(rng_, 15, 100);
  Skill marks = AttackPercent();
  Skill grant;
  grant.set_name("Soul Arrow");
  grant.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(grant, JOB_ADVANCEMENT_SWORDMAN);
  grant.set_max_level(1);
  grant.mutable_base()->set_attack(20);
  const SkillCatalog skills = SkillCatalog::Build({{"marksmanship", marks},
                                         {"soul_arrow", grant}});
  ASSERT_TRUE(c.LearnSkill(marks, 20));
  ASSERT_TRUE(c.LearnSkill(grant, 1));

  EquipPrototype bow;
  bow.set_name("Bow");
  bow.set_equip_slot(EQUIP_SLOT_PRIMARY_WEAPON);
  bow.mutable_base_stats()->set_attack(80);
  c.PickUp(std::make_unique<EquipInstance>(bow));
  c.Equip(0);

  // 80 worn and 20 granted make 100, and the 25% applies to both together
  // rather than either alone.
  DerivedStats stats = DerivedStatsFor(c, skills);
  EXPECT_NEAR(stats.attack_pct, 0.25, 1e-9);
  EXPECT_EQ(TotalEquipStats(c, stats).attack(), 125);
}

// Speed Mirage's passive half: a skill that makes one other skill hit harder,
// named rather than tagged.
Skill SpeedMirage() {
  Skill skill;
  skill.set_name("Speed Mirage");
  skill.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(skill, JOB_ADVANCEMENT_SWORDMAN);
  skill.set_max_level(20);
  SkillBoost* boost = skill.add_boost();
  boost->set_skill_name("Wind Arrow");
  boost->mutable_effect()->set_skill_pct(0.51);
  boost->mutable_effect_per_level()->set_skill_pct(0.01);
  return skill;
}

TEST_F(DerivedStatsTest, ABoostReachesOnlyTheSkillItNames) {
  CharacterInstance c = MakeCharacter(rng_, 15, 100);
  Skill mirage = SpeedMirage();
  const SkillCatalog skills = SkillCatalog::Build({{"speed_mirage", mirage}});
  ASSERT_TRUE(c.LearnSkill(mirage, 20));

  DerivedStats stats = DerivedStatsFor(c, skills);
  ASSERT_EQ(stats.skill_bonus.size(), 1u);
  EXPECT_NEAR(stats.skill_bonus.at("Wind Arrow").skill_pct, 0.70, 1e-9);
  EXPECT_EQ(stats.skill_bonus.count("Piercing Arrow"), 0u);
  // It isn't plain damage: everything else the character swings is unchanged.
  EXPECT_DOUBLE_EQ(stats.damage_pct, 0.0);
}

// The other damage a boost can grant: a share of the character's own % damage,
// which only the named skill gets. See SkillBoost::effect.
TEST_F(DerivedStatsTest, ABoostsPlainDamageStaysWithItsSkill) {
  CharacterInstance c = MakeCharacter(rng_, 15, 100);
  Skill reinforce = SpeedMirage();
  reinforce.set_name("Wind Arrow - Reinforce");
  reinforce.set_max_level(1);
  SkillBoost* boost = reinforce.mutable_boost(0);
  boost->clear_effect_per_level();
  boost->mutable_effect()->clear_skill_pct();
  boost->mutable_effect()->set_damage_pct(1.50);
  const SkillCatalog skills = SkillCatalog::Build({{"reinforce", reinforce}});
  ASSERT_TRUE(c.LearnSkill(reinforce, 1));

  DerivedStats stats = DerivedStatsFor(c, skills);
  EXPECT_NEAR(stats.skill_bonus.at("Wind Arrow").damage_pct, 1.50, 1e-9);
  EXPECT_DOUBLE_EQ(stats.skill_bonus.at("Wind Arrow").skill_pct, 0.0);
  EXPECT_DOUBLE_EQ(stats.damage_pct, 0.0);
}

// A boost node states its damage from level 1 and its extras at 20 and 40, so a
// bonus below its level isn't read at all. See SkillBoost::min_level.
TEST_F(DerivedStatsTest, AGatedBoostPaysNothingBelowItsLevel) {
  CharacterInstance c = MakeCharacter(rng_, 15, 100);
  Skill node = SpeedMirage();
  SkillBoost* gated = node.add_boost();
  gated->set_skill_name("Wind Arrow");
  gated->set_min_level(20);
  gated->mutable_effect()->set_ied_pct(0.20);
  const SkillCatalog skills = SkillCatalog::Build({{"speed_mirage", node}});
  ASSERT_TRUE(c.LearnSkill(node, 19));
  EXPECT_DOUBLE_EQ(DerivedStatsFor(c, skills).skill_bonus.at("Wind Arrow").ied,
                   0.0);

  ASSERT_TRUE(c.LearnSkill(node, 1));
  EXPECT_NEAR(DerivedStatsFor(c, skills).skill_bonus.at("Wind Arrow").ied, 0.20,
              1e-9);
}

// A HEXA Enhancement's jumps add to its ladder: 10+x, plus 5 at 10, 5 at 20 and
// 10 at 30, is 60% at 30, where boosts gated by min_level would compound.
TEST_F(DerivedStatsTest, ABoostsStepsAddToItsLadder) {
  CharacterInstance c = MakeCharacter(rng_, 15, 100);
  Skill core = SpeedMirage();
  core.set_max_level(30);
  SkillBoost* boost = core.mutable_boost(0);
  boost->clear_effect();
  boost->clear_effect_per_level();
  boost->mutable_effect()->set_final_dmg_pct(0.11);
  boost->mutable_effect_per_level()->set_final_dmg_pct(0.01);
  for (const auto& [from, jump] : std::vector<std::pair<int, double>>{
           {10, 0.05}, {20, 0.05}, {30, 0.10}}) {
    BoostStep* step = boost->add_step();
    step->set_from_level(from);
    step->mutable_effect()->set_final_dmg_pct(jump);
  }
  const SkillCatalog skills = SkillCatalog::Build({{"core", core}});
  int learned = 0;
  for (const auto& [level, want] :
       std::vector<std::pair<int, double>>{{1, 0.11},
                                           {9, 0.19},
                                           {10, 0.25},
                                           {20, 0.40},
                                           {29, 0.49},
                                           {30, 0.60}}) {
    ASSERT_TRUE(c.LearnSkill(core, level - learned));
    learned = level;
    EXPECT_NEAR(
        DerivedStatsFor(c, skills).skill_bonus.at("Wind Arrow").final_dmg_pct,
        want, 1e-9)
        << "at level " << level;
  }
}

// A boost aimed at the passive that owns a Final Attack has no swing to apply
// to, so all its levers go on the extra hit, not only the damage.
TEST_F(DerivedStatsTest, ABoostReachesTheFinalAttackItNames) {
  CharacterInstance c = MakeCharacter(rng_, 15, 100);
  Skill strike;
  strike.set_name("Final Attack");
  strike.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(strike, JOB_ADVANCEMENT_SWORDMAN);
  strike.set_max_level(20);
  strike.mutable_base()->set_final_attack_chance(0.40);
  strike.mutable_base()->set_final_attack_pct(1.60);
  Skill node = SpeedMirage();
  SkillBoost* boost = node.mutable_boost(0);
  boost->set_skill_name("Final Attack");
  boost->clear_effect_per_level();
  boost->mutable_effect()->clear_skill_pct();
  boost->mutable_effect()->set_crit_rate(0.05);
  boost->mutable_effect()->set_ied_pct(0.20);
  boost->mutable_effect()->set_final_dmg_pct(1.20);
  const SkillCatalog skills = SkillCatalog::Build({{"final_attack", strike},
                                         {"speed_mirage", node}});
  ASSERT_TRUE(c.LearnSkill(strike, 20));
  ASSERT_TRUE(c.LearnSkill(node, 20));

  DerivedStats stats = DerivedStatsFor(c, skills);
  ASSERT_EQ(stats.final_attacks.size(), 1u);
  const FinalAttackSource& source = stats.final_attacks.front();
  EXPECT_NEAR(source.crit_rate, 0.05, 1e-9);
  EXPECT_NEAR(source.ied, 0.20, 1e-9);
  EXPECT_NEAR(source.final_dmg_pct, 1.20, 1e-9);
  // None of it applies to the character's ordinary swings.
  EXPECT_DOUBLE_EQ(stats.crit_rate, 0.0);
}

TEST_F(DerivedStatsTest, TwoBoostsOnOneSkillSum) {
  CharacterInstance c = MakeCharacter(rng_, 15, 100);
  Skill first = SpeedMirage();
  Skill second = SpeedMirage();
  second.set_name("Silhouette Mirage");
  // The lever aimed at the mark the skill leaves adds up the same way, and
  // rises with the granting skill's level like the one above.
  for (Skill* skill : {&first, &second}) {
    skill->mutable_boost(0)->set_dot_skill_pct(0.11);
    skill->mutable_boost(0)->set_dot_skill_pct_per_level(0.01);
    skill->mutable_boost(0)->set_dot_duration_seconds(2.0);
    skill->mutable_boost(0)->mutable_effect()->set_normal_pct(0.10);
  }
  const SkillCatalog skills = SkillCatalog::Build({{"speed_mirage", first},
                                         {"silhouette", second}});
  ASSERT_TRUE(c.LearnSkill(first, 20));
  ASSERT_TRUE(c.LearnSkill(second, 20));

  DerivedStats derived = DerivedStatsFor(c, skills);
  const SkillBonus& bonus = derived.skill_bonus.at("Wind Arrow");
  EXPECT_NEAR(bonus.skill_pct, 1.40, 1e-9);
  EXPECT_NEAR(bonus.normal_pct, 0.20, 1e-9);
  EXPECT_NEAR(bonus.dot_skill_pct, 0.60, 1e-9);
  EXPECT_NEAR(bonus.dot_duration_seconds, 4.0, 1e-9);
}

// Final damage aimed at one skill from two sources multiplies, as all final
// damage does: a V Boost and a HEXA Enhancement on one attack.
TEST_F(DerivedStatsTest, TwoFinalDamageBoostsOnOneSkillMultiply) {
  CharacterInstance c = MakeCharacter(rng_, 15, 100);
  Skill first = SpeedMirage();
  Skill second = SpeedMirage();
  second.set_name("Silhouette Mirage");
  for (Skill* skill : {&first, &second}) {
    skill->mutable_boost(0)->clear_effect_per_level();
    skill->mutable_boost(0)->mutable_effect()->set_final_dmg_pct(0.50);
  }
  const SkillCatalog skills = SkillCatalog::Build({{"speed_mirage", first},
                                         {"silhouette", second}});
  ASSERT_TRUE(c.LearnSkill(first, 1));
  ASSERT_TRUE(c.LearnSkill(second, 1));

  DerivedStats derived = DerivedStatsFor(c, skills);
  EXPECT_NEAR(derived.skill_bonus.at("Wind Arrow").final_dmg_pct, 1.25, 1e-9);
}

TEST_F(DerivedStatsTest, TwoSourcesOfIgnoredDefenceCombineInReverse) {
  CharacterInstance c = MakeCharacter(rng_, 15, 100);
  Skill first = Marksmanship();
  Skill second = Marksmanship();
  second.set_name("Sharp Eyes");
  second.mutable_base()->set_ied_pct(0.40);
  second.clear_per_level();
  const SkillCatalog skills = SkillCatalog::Build({{"marksmanship", first},
                                         {"sharp_eyes", second}});
  ASSERT_TRUE(c.LearnSkill(first, 20));
  ASSERT_TRUE(c.LearnSkill(second, 1));

  // 25% and 40% summed would be 65%; what remains of the DEF is 0.75 * 0.60.
  EXPECT_NEAR(DerivedStatsFor(c, skills).ied, 1.0 - 0.75 * 0.60, 1e-9);
}

// The elemental version does add up, and that is the whole difference: GMS
// applies each source to the resistance directly rather than to what the
// previous source left.
TEST_F(DerivedStatsTest, TwoSourcesOfIgnoredElementalResistanceSum) {
  CharacterInstance c = MakeCharacter(rng_, 15, 100);
  Skill decrease = Marksmanship();
  decrease.set_name("Elemental Decrease");
  decrease.clear_per_level();
  decrease.mutable_base()->clear_ied_pct();
  decrease.mutable_base()->set_ier_pct(0.10);
  Skill indignant = decrease;
  indignant.set_name("Righteously Indignant");
  const SkillCatalog skills = SkillCatalog::Build({{"elemental_decrease", decrease},
                                         {"righteously_indignant", indignant}});
  ASSERT_TRUE(c.LearnSkill(decrease, 1));
  ASSERT_TRUE(c.LearnSkill(indignant, 1));

  EXPECT_NEAR(DerivedStatsFor(c, skills).ier, 0.20, 1e-9);
}

// An attack's own ignored defence, boss damage and final damage never reach the
// stat line; OffenseStatsFor reads them from the skill being swung. Gungnir's
// Descent ignores 30% on its own hit and nothing on the spear thrust after it.
TEST_F(DerivedStatsTest, AnAttacksOwnSwingLeversStayOffTheStatLine) {
  CharacterInstance c = MakeCharacter(rng_, 15, 100);
  Skill gungnir = Marksmanship();
  gungnir.set_name("Gungnir's Descent");
  gungnir.set_kind(SKILL_KIND_ATTACK);
  gungnir.mutable_base()->set_boss_pct(0.30);
  gungnir.mutable_base()->set_normal_pct(0.20);
  gungnir.mutable_base()->set_final_dmg_pct(0.20);
  const SkillCatalog skills = SkillCatalog::Build({{"gungnirs_descent", gungnir}});
  ASSERT_TRUE(c.LearnSkill(gungnir, 20));

  DerivedStats stats = DerivedStatsFor(c, skills);
  EXPECT_DOUBLE_EQ(stats.ied, 0.0);
  EXPECT_DOUBLE_EQ(stats.boss_pct, 0.0);
  EXPECT_DOUBLE_EQ(stats.normal_pct, 0.0);
  EXPECT_DOUBLE_EQ(stats.final_dmg_pct, 0.0);

  // A skill on its own clock keeps them the same way: Radiant Evil ignores
  // defence on the eye's attacks, but the Dark Knight's own swing doesn't.
  Skill clock = gungnir;
  clock.set_kind(SKILL_KIND_AUTO_ATTACK);
  clock.set_cast_interval_seconds(20.0);
  DerivedStats ticking = DerivedStatsFor(c, SkillCatalog::Build({{"gungnirs_descent", clock}}));
  EXPECT_DOUBLE_EQ(ticking.ied, 0.0);
  EXPECT_DOUBLE_EQ(ticking.boss_pct, 0.0);
  EXPECT_DOUBLE_EQ(ticking.normal_pct, 0.0);
  EXPECT_DOUBLE_EQ(ticking.final_dmg_pct, 0.0);

  // The same levers on a passive are added as usual.
  Skill passive = gungnir;
  passive.set_kind(SKILL_KIND_PASSIVE);
  DerivedStats folded = DerivedStatsFor(c, SkillCatalog::Build({{"gungnirs_descent", passive}}));
  EXPECT_NEAR(folded.ied, 0.25, 1e-9);
  EXPECT_NEAR(folded.boss_pct, 0.30, 1e-9);
  EXPECT_NEAR(folded.normal_pct, 0.20, 1e-9);
  EXPECT_NEAR(folded.final_dmg_pct, 0.20, 1e-9);
}

// Vicious Shot uses the character's final crit rate, including the base 5% and
// with nothing capped. The rate past 100% is what the skill exists to use.
TEST_F(DerivedStatsTest, CriticalDamagePerCriticalRateSpendsTheUncappedRate) {
  CharacterInstance c = MakeCharacter(rng_, 15, 100);
  Skill shot = Marksmanship();
  shot.set_name("Vicious Shot");
  shot.mutable_base()->clear_ied_pct();
  shot.mutable_per_level()->clear_ied_pct();
  shot.mutable_base()->set_crit_rate(0.60);
  shot.mutable_base()->set_crit_dmg_per_crit_rate(0.50);
  ASSERT_TRUE(c.LearnSkill(shot, 20));

  DerivedStats stats = DerivedStatsFor(c, SkillCatalog::Build({{"vicious_shot", shot}}));
  EXPECT_NEAR(stats.crit_rate, 0.60, 1e-9);
  EXPECT_NEAR(stats.crit_dmg, 0.50 * 0.65, 1e-9);

  // Past 100% it keeps counting, which is the point of the skill.
  CharacterInstance rich = MakeCharacter(rng_, 15, 100);
  Skill over = shot;
  over.mutable_base()->set_crit_rate(1.20);
  ASSERT_TRUE(rich.LearnSkill(over, 20));
  DerivedStats spent = DerivedStatsFor(rich, SkillCatalog::Build({{"vicious_shot", over}}));
  EXPECT_NEAR(spent.crit_dmg, 0.50 * 1.25, 1e-9);
}

// The part an attack states separately stays with the character, whatever the
// lever. Cruel Stab's final damage applies to the Shadower's Assassinate, but
// the 50% Assassinate states for itself doesn't apply to the Shadower.
TEST_F(DerivedStatsTest, AnAttacksKeptHalfReachesTheStatLine) {
  CharacterInstance c = MakeCharacter(rng_, 15, 100);
  Skill stab = Marksmanship();
  stab.set_name("Cruel Stab");
  stab.set_kind(SKILL_KIND_ATTACK);
  stab.mutable_base()->set_final_dmg_pct(0.50);
  stab.mutable_passive()->set_final_dmg_pct(0.05);
  stab.mutable_passive_per_level()->set_final_dmg_pct(0.01);
  const SkillCatalog skills = SkillCatalog::Build({{"cruel_stab", stab}});
  ASSERT_TRUE(c.LearnSkill(stab, 20));

  DerivedStats stats = DerivedStatsFor(c, skills);
  EXPECT_NEAR(stats.final_dmg_pct, 0.24, 1e-9);
}

// A step's kept share arrives at its level and not before, and only on the
// character: the swing's own normal_pct isn't the one being read.
TEST_F(DerivedStatsTest, AStepsKeptShareArrivesAtItsLevel) {
  CharacterInstance c = MakeCharacter(rng_, 15, 100);
  Skill dawn = Marksmanship();
  dawn.set_name("Sol Janus: Dawn");
  dawn.set_kind(SKILL_KIND_AUTO_ATTACK);
  dawn.set_max_level(30);
  SkillStep* step = dawn.add_step();
  step->set_from_level(30);
  step->mutable_passive()->set_normal_pct(0.30);
  const SkillCatalog skills = SkillCatalog::Build({{"sol_janus_dawn", dawn}});
  ASSERT_TRUE(c.LearnSkill(dawn, 29));
  EXPECT_NEAR(DerivedStatsFor(c, skills).normal_pct, 0.0, 1e-9);

  ASSERT_TRUE(c.LearnSkill(dawn, 1));
  EXPECT_NEAR(DerivedStatsFor(c, skills).normal_pct, 0.30, 1e-9);
}

// The two halves together are the whole effect: each lever is in exactly one,
// and neither adds a lever. The skill page lists them separately, so a lever
// missing from both would be neither shown nor applied.
TEST_F(DerivedStatsTest, TheSwingLeversAndTheRestPartitionAnEffect) {
  SkillEffect effect;
  effect.set_ied_pct(0.40);
  effect.set_ier_pct(0.15);
  effect.set_boss_pct(0.30);
  effect.set_crit_rate(0.20);
  effect.set_final_dmg_pct(0.10);
  effect.set_hp_recover_pct(0.08);
  effect.set_attack(20);
  effect.set_damage_pct(0.05);

  SkillEffect swing = SwingLeversOf(effect);
  EXPECT_DOUBLE_EQ(swing.ied_pct(), 0.40);
  EXPECT_DOUBLE_EQ(swing.ier_pct(), 0.15);
  EXPECT_DOUBLE_EQ(swing.boss_pct(), 0.30);
  EXPECT_DOUBLE_EQ(swing.crit_rate(), 0.20);
  EXPECT_DOUBLE_EQ(swing.final_dmg_pct(), 0.10);
  EXPECT_DOUBLE_EQ(swing.hp_recover_pct(), 0.08);
  EXPECT_EQ(swing.attack(), 0);
  EXPECT_DOUBLE_EQ(swing.damage_pct(), 0.05);

  SkillEffect kept = WithoutSwingLevers(effect);
  EXPECT_DOUBLE_EQ(kept.ied_pct(), 0.0);
  EXPECT_DOUBLE_EQ(kept.ier_pct(), 0.0);
  EXPECT_DOUBLE_EQ(kept.boss_pct(), 0.0);
  EXPECT_DOUBLE_EQ(kept.crit_rate(), 0.0);
  EXPECT_DOUBLE_EQ(kept.final_dmg_pct(), 0.0);
  EXPECT_DOUBLE_EQ(kept.hp_recover_pct(), 0.0);
  EXPECT_EQ(kept.attack(), 20);
  EXPECT_DOUBLE_EQ(kept.damage_pct(), 0.0);
}

// Pick Pocket drops the meso and Meso Explosion throws it, so neither is worth
// anything without the other. Meso Mastery's points apply to each line of the
// throw, whatever order the catalog adds the three in.
TEST_F(DerivedStatsTest, MesoExplosionPairsWithPickPocket) {
  CharacterInstance c = MakeCharacter(rng_, 15, 100);
  Skill pocket;
  pocket.set_name("Pick Pocket");
  pocket.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(pocket, JOB_ADVANCEMENT_SWORDMAN);
  pocket.set_max_level(10);
  pocket.mutable_base()->set_meso_drop_chance(0.12);
  pocket.mutable_per_level()->set_meso_drop_chance(0.02);

  Skill explosion;
  explosion.set_name("Meso Explosion");
  explosion.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(explosion, JOB_ADVANCEMENT_SWORDMAN);
  explosion.set_max_level(20);
  explosion.set_lines(2);
  explosion.mutable_base()->set_meso_hit_pct(0.43);
  explosion.mutable_per_level()->set_meso_hit_pct(0.03);
  explosion.mutable_base()->set_normal_skill_pct(0.012);
  explosion.mutable_per_level()->set_normal_skill_pct(0.002);

  Skill mastery;
  mastery.set_name("Meso Mastery");
  mastery.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(mastery, JOB_ADVANCEMENT_SWORDMAN);
  mastery.set_max_level(10);
  SkillBoost* mastery_boost = mastery.add_boost();
  mastery_boost->set_skill_name("Meso Explosion");
  mastery_boost->mutable_effect()->set_skill_pct(0.02);
  mastery_boost->mutable_effect_per_level()->set_skill_pct(0.02);
  mastery.mutable_base()->set_meso_pct(0.02);
  mastery.mutable_per_level()->set_meso_pct(0.02);

  // The explosion alone is worth nothing: there is no meso to throw.
  const SkillCatalog lonely = SkillCatalog::Build({{"explosion", explosion}});
  ASSERT_TRUE(c.LearnSkill(explosion, 20));
  EXPECT_TRUE(DerivedStatsFor(c, lonely).final_attacks.empty());

  std::map<std::string, Skill> skills = {
      {"pocket", pocket}, {"explosion", explosion}, {"mastery", mastery}};
  ASSERT_TRUE(c.LearnSkill(pocket, 10));
  ASSERT_TRUE(c.LearnSkill(mastery, 10));
  DerivedStats derived = DerivedStatsFor(c, SkillCatalog::Build(skills));

  ASSERT_EQ(derived.final_attacks.size(), 1u);
  // A 30% chance per line to drop a meso, and each throw is two lines of 100%
  // plus Meso Mastery's 20 points.
  EXPECT_NEAR(derived.final_attacks[0].chance, 0.30, 1e-9);
  EXPECT_NEAR(derived.final_attacks[0].damage_pct, 2 * 1.20, 1e-9);
  EXPECT_TRUE(derived.final_attacks[0].per_line);
  EXPECT_NEAR(derived.meso_pct, 0.20, 1e-9);
  // Nothing has given the mesos boss damage, so they hit a boss like the
  // character does.
  EXPECT_NEAR(derived.final_attacks[0].boss_pct, 0.0, 1e-9);
  // GMS's points against non-boss monsters follow the line count the same way
  // as the damage: 5 per line, so 10 per meso.
  EXPECT_NEAR(derived.final_attacks[0].normal_skill_pct, 2 * 0.05, 1e-9);
  // They don't apply to the character, who hits normal monsters no harder for
  // having the pair.
  EXPECT_NEAR(derived.damage_pct, 0.0, 1e-9);

  // Blood Money gives them boss damage. It applies to the throw and not the
  // Shadower, so the stat line is unchanged.
  Skill money;
  money.set_name("Blood Money");
  money.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(money, JOB_ADVANCEMENT_SWORDMAN);
  money.set_max_level(20);
  SkillBoost* money_boost = money.add_boost();
  money_boost->set_skill_name("Meso Explosion");
  money_boost->mutable_effect()->set_boss_pct(0.11);
  money_boost->mutable_effect_per_level()->set_boss_pct(0.01);
  skills["money"] = money;
  ASSERT_TRUE(c.LearnSkill(money, 20));
  DerivedStats branded = DerivedStatsFor(c, SkillCatalog::Build(skills));

  ASSERT_EQ(branded.final_attacks.size(), 1u);
  EXPECT_NEAR(branded.final_attacks[0].boss_pct, 0.30, 1e-9);
  EXPECT_NEAR(branded.boss_pct, 0.0, 1e-9);

  // A boost node also aims crit rate and final damage at it, and the mesos are
  // the only place either can go, since Meso Explosion isn't a swing.
  Skill node;
  node.set_name("Meso Explosion Boost");
  node.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(node, JOB_ADVANCEMENT_SWORDMAN);
  node.set_max_level(3);
  SkillBoost* node_boost = node.add_boost();
  node_boost->set_skill_name("Meso Explosion");
  node_boost->mutable_effect()->set_final_dmg_pct(0.60);
  node_boost->mutable_effect_per_level()->set_final_dmg_pct(0.60);
  SkillBoost* node_crit = node.add_boost();
  node_crit->set_skill_name("Meso Explosion");
  node_crit->set_min_level(2);
  node_crit->mutable_effect()->set_crit_rate(0.05);
  skills["node"] = node;
  ASSERT_TRUE(c.LearnSkill(node, 3));
  DerivedStats boosted = DerivedStatsFor(c, SkillCatalog::Build(skills));

  ASSERT_EQ(boosted.final_attacks.size(), 1u);
  EXPECT_NEAR(boosted.final_attacks[0].final_dmg_pct, 1.80, 1e-9);
  EXPECT_NEAR(boosted.final_attacks[0].crit_rate, 0.05, 1e-9);
  // Neither reaches the character: the node names one skill, and that skill
  // throws mesos rather than swinging.
  EXPECT_NEAR(boosted.final_dmg_pct, branded.final_dmg_pct, 1e-9);
  EXPECT_NEAR(boosted.crit_rate, branded.crit_rate, 1e-9);
}

// Holy Fountain states a pulse and an interval, and both change with level.
// They reach the fight separately, so it can heal on each tick.
TEST_F(DerivedStatsTest, AFountainKeepsItsPulseAndItsInterval) {
  CharacterInstance c = MakeCharacter(rng_, 15, 100);
  Skill fountain;
  fountain.set_name("Holy Fountain");
  fountain.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(fountain, JOB_ADVANCEMENT_SWORDMAN);
  fountain.set_max_level(10);
  fountain.mutable_base()->set_regen_pct(0.13);
  fountain.mutable_per_level()->set_regen_pct(0.03);
  fountain.mutable_base()->set_regen_interval_seconds(7.5);
  fountain.mutable_per_level()->set_regen_interval_seconds(-0.5);
  const SkillCatalog skills = SkillCatalog::Build({{"holy_fountain", fountain}});

  ASSERT_TRUE(c.LearnSkill(fountain, 1));
  std::vector<RegenPulse> pulses = DerivedStatsFor(c, skills).regen_pulses;
  ASSERT_EQ(pulses.size(), 1);
  EXPECT_NEAR(pulses[0].pct, 0.13, 1e-9);
  EXPECT_NEAR(pulses[0].interval_seconds, 7.5, 1e-9);

  ASSERT_TRUE(c.LearnSkill(fountain, 9));  // up to its master level
  pulses = DerivedStatsFor(c, skills).regen_pulses;
  ASSERT_EQ(pulses.size(), 1);
  EXPECT_NEAR(pulses[0].pct, 0.40, 1e-9);
  EXPECT_NEAR(pulses[0].interval_seconds, 3.0, 1e-9);
}

// Shaped like Holy Water: the same pulse again for every whole step of INT, so
// 2500 INT doubles it and 5000 triples it. It uses total INT, so INT from
// skills counts along with AP.
TEST_F(DerivedStatsTest, AFountainCanPourHarderForACleverCharacter) {
  Skill water;
  water.set_name("Holy Water");
  water.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(water, JOB_ADVANCEMENT_SWORDMAN);
  water.set_max_level(10);
  water.mutable_base()->set_regen_pct(0.005);
  water.mutable_per_level()->set_regen_pct(0.005);
  water.mutable_base()->set_regen_interval_seconds(10.0);
  water.mutable_base()->set_regen_int_step(2500);
  Skill wisdom;
  wisdom.set_name("High Wisdom");
  wisdom.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(wisdom, JOB_ADVANCEMENT_SWORDMAN);
  wisdom.set_max_level(10);
  wisdom.mutable_base()->set_int_(1000);
  const SkillCatalog skills = SkillCatalog::Build({{"holy_water", water},
                                         {"high_wisdom", wisdom}});

  CharacterInstance dim = MakeStatCharacter(rng_, 0, 0, 2499, 0);
  ASSERT_TRUE(dim.LearnSkill(water, 10));
  std::vector<RegenPulse> pulses = DerivedStatsFor(dim, skills).regen_pulses;
  ASSERT_EQ(pulses.size(), 1);
  EXPECT_NEAR(pulses[0].pct, 0.05, 1e-9);

  // The pulse grows but the interval doesn't, so a high-INT character heals in
  // bigger pulses, not more frequent ones.
  CharacterInstance clever = MakeStatCharacter(rng_, 0, 0, 5000, 0);
  ASSERT_TRUE(clever.LearnSkill(water, 10));
  pulses = DerivedStatsFor(clever, skills).regen_pulses;
  ASSERT_EQ(pulses.size(), 1);
  EXPECT_NEAR(pulses[0].pct, 3.0 * 0.05, 1e-9);
  EXPECT_NEAR(pulses[0].interval_seconds, 10.0, 1e-9);

  // The last 1000 INT comes from a skill rather than AP and gives the same
  // helping. Reading only the allocation would stop at two.
  CharacterInstance granted = MakeStatCharacter(rng_, 0, 0, 4000, 0);
  ASSERT_TRUE(granted.LearnSkill(water, 10));
  ASSERT_TRUE(granted.LearnSkill(wisdom, 1));
  pulses = DerivedStatsFor(granted, skills).regen_pulses;
  ASSERT_EQ(pulses.size(), 1);
  EXPECT_NEAR(pulses[0].pct, 3.0 * 0.05, 1e-9);
}

// A Bishop has three, each on its own clock. They stay separate rather than
// being summed, since no single interval could describe them.
TEST_F(DerivedStatsTest, TwoFountainsKeepTheirOwnClocks) {
  CharacterInstance c = MakeCharacter(rng_, 15, 100);
  Skill fountain;
  fountain.set_name("Holy Fountain");
  fountain.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(fountain, JOB_ADVANCEMENT_SWORDMAN);
  fountain.set_max_level(10);
  fountain.mutable_base()->set_regen_pct(0.13);
  fountain.mutable_base()->set_regen_interval_seconds(7.5);
  Skill infinity;
  infinity.set_name("Infinity");
  infinity.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(infinity, JOB_ADVANCEMENT_SWORDMAN);
  infinity.set_max_level(10);
  infinity.mutable_base()->set_regen_pct(0.10);
  infinity.mutable_base()->set_regen_interval_seconds(5.0);
  const SkillCatalog skills = SkillCatalog::Build({{"holy_fountain", fountain},
                                         {"infinity", infinity}});

  ASSERT_TRUE(c.LearnSkill(fountain, 1));
  ASSERT_TRUE(c.LearnSkill(infinity, 1));
  std::vector<RegenPulse> pulses = DerivedStatsFor(c, skills).regen_pulses;
  ASSERT_EQ(pulses.size(), 2);
  EXPECT_NEAR(pulses[0].interval_seconds, 7.5, 1e-9);
  EXPECT_NEAR(pulses[1].interval_seconds, 5.0, 1e-9);
}

// Weapon Mastery gives mastery with both a spear and a polearm, but only the
// spear gets faster swings. The skill works with either; only the bonus stops.
TEST_F(DerivedStatsTest, AWeaponBonusLandsOnlyForItsOwnWeapons) {
  CharacterInstance c = MakeCharacter(rng_, 60, 0);
  Skill mastery;
  mastery.set_name("Weapon Mastery");
  mastery.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(mastery, JOB_ADVANCEMENT_SWORDMAN);
  mastery.set_max_level(10);
  mastery.mutable_base()->set_mastery(0.5);
  mastery.add_required_equip_type(EQUIP_TYPE_SPEAR);
  mastery.add_required_equip_type(EQUIP_TYPE_POLEARM);
  WeaponBonus* bonus = mastery.add_weapon_bonus();
  bonus->add_required_equip_type(EQUIP_TYPE_SPEAR);
  bonus->mutable_effect()->set_attack_speed(1);
  bonus->mutable_effect()->set_damage_pct(0.05);
  const SkillCatalog skills = SkillCatalog::Build({{"weapon_mastery", mastery}});
  ASSERT_TRUE(c.LearnSkill(mastery, 1));

  EquipWeapon(c, EQUIP_TYPE_POLEARM);
  DerivedStats polearm = DerivedStatsFor(c, skills);
  EXPECT_DOUBLE_EQ(polearm.mastery, 0.5);
  EXPECT_EQ(polearm.attack_speed_bonus, 0);
  EXPECT_DOUBLE_EQ(polearm.damage_pct, 0.0);

  c.Unequip(EQUIP_SLOT_PRIMARY_WEAPON);
  EquipWeapon(c, EQUIP_TYPE_SPEAR);
  DerivedStats spear = DerivedStatsFor(c, skills);
  EXPECT_DOUBLE_EQ(spear.mastery, 0.5);
  EXPECT_EQ(spear.attack_speed_bonus, 1);
  EXPECT_DOUBLE_EQ(spear.damage_pct, 0.05);
}

// A weapon bonus is flat: it is the same at level 1 as at max, so levelling the
// skill must not multiply it.
TEST_F(DerivedStatsTest, AWeaponBonusDoesNotGrowWithTheSkill) {
  CharacterInstance c = MakeCharacter(rng_, 60, 0);
  Skill mastery;
  mastery.set_name("Weapon Mastery");
  mastery.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(mastery, JOB_ADVANCEMENT_SWORDMAN);
  mastery.set_max_level(10);
  mastery.mutable_per_level()->set_str(1);
  WeaponBonus* bonus = mastery.add_weapon_bonus();
  bonus->add_required_equip_type(EQUIP_TYPE_SPEAR);
  bonus->mutable_effect()->set_damage_pct(0.05);
  const SkillCatalog skills = SkillCatalog::Build({{"weapon_mastery", mastery}});
  ASSERT_TRUE(c.LearnSkill(mastery, 10));
  EquipWeapon(c, EQUIP_TYPE_SPEAR);

  DerivedStats stats = DerivedStatsFor(c, skills);
  ASSERT_EQ(stats.skill_stats.str(), 9);  // the skill really is at level 10
  EXPECT_DOUBLE_EQ(stats.damage_pct, 0.05);
}

// Final Attack needs a sword or an axe. A learned skill whose weapon isn't in
// hand grants nothing, and grants everything again once it is.
TEST_F(DerivedStatsTest, APassiveLapsesWithoutTheWeaponItNames) {
  CharacterInstance c = MakeCharacter(rng_, 60, 0);
  Skill training = PhysicalTraining();
  training.add_required_equip_type(EQUIP_TYPE_TWO_HANDED_AXE);
  const SkillCatalog skills = SkillCatalog::Build({{"physical_training", training}});
  ASSERT_TRUE(c.LearnSkill(training, 5));
  EquipWeapon(c, EQUIP_TYPE_ONE_HANDED_SWORD);

  EXPECT_EQ(DerivedStatsFor(c, skills).skill_stats.str(), 0);

  c.Unequip(EQUIP_SLOT_PRIMARY_WEAPON);
  EquipWeapon(c, EQUIP_TYPE_TWO_HANDED_AXE);
  EXPECT_EQ(DerivedStatsFor(c, skills).skill_stats.str(), 30);
}

// The real Shield Mastery on a real Bandit holding a real scabbard. The
// synthetic test below checks the rule; this checks that the rule reaches the
// skill written for it, using real data on both sides.
TEST_F(DerivedStatsTest, ABanditsShieldMasteryWaitsForTheScabbard) {
  std::map<std::string, Skill> skills = LoadTestData<Skill>("skills");
  std::map<std::string, EquipPrototype> equips =
      LoadTestData<EquipPrototype>("equip");
  const Skill& mastery = skills.at("bandit_shield_mastery");

  Character proto;
  proto.set_level(60);
  proto.set_job(JOB_BANDIT);
  proto.set_job_stage(2);
  (*proto.mutable_sp_by_stage())[2] = 100;
  CharacterInstance c(rng_, std::move(proto));
  ASSERT_TRUE(c.LearnSkill(mastery, mastery.max_level()));

  // Learned but holding no scabbard: the skill grants none of its three levers.
  // The attack that is there comes from Blessing of the Fairy, which every
  // character has: six points at level 60.
  const int kFairyAttack = 6;
  DerivedStats bare = DerivedStatsFor(c, SkillCatalog::Build(skills));
  EXPECT_EQ(bare.skill_stats.attack(), kFairyAttack);
  EXPECT_DOUBLE_EQ(bare.damage_taken_pct, 0.0);
  EXPECT_EQ(bare.def, bare.base_def);

  c.PickUp(std::make_unique<EquipInstance>(equips.at("hidden_shadow")));
  ASSERT_TRUE(c.Equip(c.inventory().size() - 1));
  ASSERT_TRUE(c.has_secondary());

  // GMS's own numbers at level 10: +20 attack and 60% of damage blocked.
  DerivedStats armed = DerivedStatsFor(c, SkillCatalog::Build(skills));
  EXPECT_EQ(armed.skill_stats.attack(), kFairyAttack + 20);
  EXPECT_DOUBLE_EQ(armed.damage_taken_pct, 0.6);

  // DEF is 2.1 times the same character's DEF without the lever. That is the
  // only way to check it on a character wearing real gear.
  std::map<std::string, Skill> without = skills;
  without.at("bandit_shield_mastery").mutable_base()->clear_def_pct();
  without.at("bandit_shield_mastery").mutable_per_level()->clear_def_pct();
  EXPECT_EQ(armed.def, static_cast<int>(DerivedStatsFor(c, SkillCatalog::Build(without)).def * 2.1));
}

// Shield Mastery needs a secondary rather than a weapon type. The synthetic
// passive tests the rule alone, apart from whatever the real skill grants.
TEST_F(DerivedStatsTest, APassiveLapsesWithoutTheSecondaryItNames) {
  CharacterInstance c = MakeCharacter(rng_, 60, 0);
  Skill training = PhysicalTraining();
  training.set_requires_secondary(true);
  const SkillCatalog skills = SkillCatalog::Build({{"physical_training", training}});
  ASSERT_TRUE(c.LearnSkill(training, 5));
  EquipWeapon(c, EQUIP_TYPE_DAGGER);

  ASSERT_FALSE(c.has_secondary());
  EXPECT_EQ(DerivedStatsFor(c, skills).skill_stats.str(), 0);

  EquipPrototype scabbard;
  scabbard.set_name("Dagger Scabbard");
  scabbard.set_equip_slot(EQUIP_SLOT_SECONDARY);
  c.PickUp(std::make_unique<EquipInstance>(scabbard));
  ASSERT_TRUE(c.Equip(c.inventory().size() - 1));
  ASSERT_TRUE(c.has_secondary());
  EXPECT_EQ(DerivedStatsFor(c, skills).skill_stats.str(), 30);
}

// --- Maple Warrior ---

// Shaped like Maple Warrior: a share of AP-bought stats given back as flat
// stats. 1% at level 1 up to 15% at 30, which is GMS's ceil(L/2)%.
Skill MapleWarrior() {
  Skill skill;
  skill.set_name("Maple Warrior");
  skill.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(skill, JOB_ADVANCEMENT_SWORDMAN);
  skill.set_max_level(30);
  skill.mutable_base()->set_ap_stat_pct(0.01);
  skill.mutable_per_level()->set_ap_stat_pct(0.00483);
  return skill;
}

// A character who spent AP, and a ring granting the same stat, so the test can
// tell what the share applies to.
CharacterInstance MapleWarriorCharacter(std::mt19937& rng) {
  Character proto;
  proto.set_level(140);
  proto.set_job(JOB_SWORDMAN);
  proto.set_job_stage(1);
  proto.mutable_allocated_stats()->set_str(1000);
  proto.mutable_allocated_stats()->set_dex(100);
  (*proto.mutable_sp_by_stage())[1] = 100;
  NeutralAbility(proto);
  return CharacterInstance(rng, std::move(proto));
}

TEST_F(DerivedStatsTest, MapleWarriorGrantsAShareOfWhatApBought) {
  CharacterInstance c = MapleWarriorCharacter(rng_);
  Skill mw = MapleWarrior();
  const SkillCatalog skills = SkillCatalog::Build({{"maple_warrior", mw}});
  ASSERT_TRUE(c.LearnSkill(mw, 30));

  // The ring's 500 STR wasn't bought with AP, so 15% is 150 and not 225. What
  // the skill grants counts like the ring's grant.
  EquipPrototype ring;
  ring.set_name("Ring");
  ring.set_equip_slot(EQUIP_SLOT_PRIMARY_WEAPON);
  ring.mutable_base_stats()->set_str(500);
  c.PickUp(std::make_unique<EquipInstance>(ring));
  c.Equip(0);

  DerivedStats stats = DerivedStatsFor(c, skills);
  EXPECT_EQ(stats.skill_stats.str(), 150);
  EXPECT_EQ(stats.skill_stats.dex(), 15);
  EXPECT_EQ(TotalEquipStats(c, stats).str(), 650);
  // 1.5 DEF per STR and 0.4 per DEX, over all of the character's stats.
  EXPECT_EQ(stats.base_def, static_cast<int>(1.5 * 1650 + 0.4 * 115));
}

// Maple World Goddess's Blessing, whose only effect multiplies the skill above.
// GMS's "increases stat bonuses as Maple Warrior by 400%" means adding 3.00 to
// the existing 100%.
Skill GoddessBlessing() {
  Skill skill;
  skill.set_name("Maple World Goddess's Blessing");
  skill.set_kind(SKILL_KIND_ACTIVE);
  PlaceIn(skill, JOB_ADVANCEMENT_SWORDMAN);
  skill.set_max_level(30);
  skill.mutable_buff()->mutable_base()->set_ap_stat_bonus_pct(0.10);
  skill.mutable_buff()->mutable_per_level()->set_ap_stat_bonus_pct(0.10);
  return skill;
}

TEST_F(DerivedStatsTest, GoddessBlessingMultipliesMapleWarriorsShare) {
  CharacterInstance c = MapleWarriorCharacter(rng_);
  Skill mw = MapleWarrior();
  Skill blessing = GoddessBlessing();
  const SkillCatalog skills = SkillCatalog::Build({{"maple_warrior", mw},
                                         {"blessing", blessing}});
  ASSERT_TRUE(c.LearnSkill(mw, 30));
  ASSERT_TRUE(c.LearnSkill(blessing, 30));

  // Without it: 15% of the 1000 STR bought with AP.
  EXPECT_EQ(DerivedStatsFor(c, skills).skill_stats.str(), 150);

  // With it up, the share is four times as big (60%), and still rounded per
  // stat, so 100 DEX gives 60.
  const BuffUp up[] = {{&blessing}};
  DerivedStats buffed = DerivedStatsFor(c, skills, up);
  EXPECT_EQ(buffed.skill_stats.str(), 600);
  EXPECT_EQ(buffed.skill_stats.dex(), 60);
}

// The multiplier has nothing of its own to grant. A character without Maple
// Warrior gets four times nothing, which gives GMS's "can only be used when you
// have Maple Warrior" for free.
TEST_F(DerivedStatsTest, GoddessBlessingGrantsNothingWithoutMapleWarrior) {
  CharacterInstance c = MapleWarriorCharacter(rng_);
  Skill blessing = GoddessBlessing();
  const SkillCatalog skills = SkillCatalog::Build({{"blessing", blessing}});
  ASSERT_TRUE(c.LearnSkill(blessing, 30));

  const BuffUp up[] = {{&blessing}};
  EXPECT_EQ(DerivedStatsFor(c, skills, up).skill_stats.str(), 0);
}

// --- Hyper Stats ---

// A level-200 character with the whole Hyper Stat pool to spend.
CharacterInstance HyperStatCharacter(std::mt19937& rng) {
  Character proto;
  proto.set_level(200);
  proto.set_job(JOB_SWORDMAN);
  proto.set_job_stage(1);
  proto.mutable_allocated_stats()->set_str(1000);
  proto.mutable_allocated_stats()->set_hp(10000);
  (*proto.mutable_sp_by_stage())[1] = 100;
  return CharacterInstance(rng, std::move(proto));
}

TEST_F(DerivedStatsTest, HyperStatsReachEveryLeverTheyName) {
  CharacterInstance c = HyperStatCharacter(rng_);
  const StatPreset farming = StatPreset::kFirst;
  ASSERT_TRUE(c.AllocateHyperStat(HYPER_STAT_FIELD_STR, farming, 10));
  ASSERT_TRUE(c.AllocateHyperStat(HYPER_STAT_FIELD_MAX_HP, farming, 5));
  ASSERT_TRUE(c.AllocateHyperStat(HYPER_STAT_FIELD_CRIT_RATE, farming, 5));
  ASSERT_TRUE(c.AllocateHyperStat(HYPER_STAT_FIELD_ATTACK, farming, 3));

  DerivedStats stats = DerivedStatsFor(c, {});
  // 300 from the Hyper Stat and 30 from the Inner Ability lines every character
  // has from level 160.
  EXPECT_EQ(stats.skill_stats.str(), 330);
  EXPECT_EQ(stats.skill_stats.attack(), 9);
  EXPECT_EQ(stats.skill_stats.magic_attack(), 9)
      << "one stat pays both attacks";
  EXPECT_DOUBLE_EQ(stats.crit_rate, 0.05);
  EXPECT_EQ(stats.max_hp, 11000) << "+10% over a 10,000 pool";
}

TEST_F(DerivedStatsTest, HyperDamageLeversSplitBossFromNormal) {
  CharacterInstance c = HyperStatCharacter(rng_);
  const StatPreset farming = StatPreset::kFirst;
  ASSERT_TRUE(c.AllocateHyperStat(HYPER_STAT_FIELD_DAMAGE, farming, 5));
  ASSERT_TRUE(c.AllocateHyperStat(HYPER_STAT_FIELD_BOSS_DAMAGE, farming, 5));
  ASSERT_TRUE(c.AllocateHyperStat(HYPER_STAT_FIELD_NORMAL_DAMAGE, farming, 5));
  ASSERT_TRUE(c.AllocateHyperStat(HYPER_STAT_FIELD_IED, farming, 5));
  ASSERT_TRUE(c.AllocateHyperStat(HYPER_STAT_FIELD_EXP, farming, 5));

  DerivedStats stats = DerivedStatsFor(c, {});
  EXPECT_DOUBLE_EQ(stats.damage_pct, 0.15);
  EXPECT_DOUBLE_EQ(stats.boss_pct, 0.15);
  EXPECT_DOUBLE_EQ(stats.normal_pct, 0.15);
  EXPECT_DOUBLE_EQ(stats.ied, 0.15);
  EXPECT_DOUBLE_EQ(stats.exp_pct, 0.025);
}

// Hyper Stats and Inner Ability stats are final stats untouched by Maple
// Warrior.
TEST_F(DerivedStatsTest, MapleWarriorLeavesFinalStatsAlone) {
  CharacterInstance c = HyperStatCharacter(rng_);
  Skill mw = MapleWarrior();
  const SkillCatalog skills = SkillCatalog::Build({{"maple_warrior", mw}});
  ASSERT_TRUE(c.LearnSkill(mw, 30));
  ASSERT_TRUE(
      c.AllocateHyperStat(HYPER_STAT_FIELD_STR, StatPreset::kFirst, 10));
  EXPECT_EQ(DerivedStatsFor(c, skills).skill_stats.str(), 150 + 300 + 30);
}

// --- Inner Ability ---

// A character with `lines` in the given preset, at a level where they apply.
CharacterInstance AbilityCharacter(std::mt19937& rng, AbilityRank rank,
                                   const std::vector<AbilityLine>& lines,
                                   StatPreset preset = StatPreset::kFirst,
                                   int level = 160) {
  Character proto;
  proto.set_level(level);
  proto.set_job(JOB_SWORDMAN);
  proto.set_job_stage(1);
  proto.mutable_allocated_stats()->set_str(1000);
  proto.mutable_allocated_stats()->set_hp(10000);
  (*proto.mutable_sp_by_stage())[1] = 100;
  AbilityPreset& held = PresetOf(*proto.mutable_inner_ability(), preset);
  held.set_rank(rank);
  for (const AbilityLine& line : lines) {
    *held.add_lines() = line;
  }
  return CharacterInstance(rng, std::move(proto));
}

AbilityLine Line(AbilityLineType type, AbilityRank rank) {
  AbilityLine line;
  line.set_type(type);
  line.set_rank(rank);
  return line;
}

// Every character's starting lines give +10 all stats each, and nothing applies
// below the unlock level.
TEST_F(DerivedStatsTest, TheDefaultLinesPayFromTheUnlockLevel) {
  CharacterInstance below =
      AbilityCharacter(rng_, ABILITY_RANK_RARE, {}, StatPreset::kFirst,
                       kInnerAbilityUnlockLevel - 1);
  EXPECT_EQ(DerivedStatsFor(below, {}).skill_stats.str(), 0);

  CharacterInstance c =
      AbilityCharacter(rng_, ABILITY_RANK_RARE, {}, StatPreset::kFirst,
                       kInnerAbilityUnlockLevel);
  DerivedStats stats = DerivedStatsFor(c, {});
  EXPECT_EQ(stats.skill_stats.str(), 30) << "three Rare All Stats lines";
  EXPECT_EQ(stats.skill_stats.dex(), 30);
  EXPECT_EQ(stats.skill_stats.int_(), 30);
  EXPECT_EQ(stats.skill_stats.luk(), 30);
}

// A case that falls through the ability-line switch gives nothing silently, and
// the line still looks right on the panel. The static_assert can't catch that.
TEST_F(DerivedStatsTest, EveryAbilityLineTypePaysSomething) {
  auto fingerprint = [this](AbilityLineType type) {
    std::vector<AbilityLine> lines;
    if (type != ABILITY_LINE_TYPE_UNSPECIFIED) {
      lines.push_back(Line(type, ABILITY_RANK_LEGENDARY));
    }
    CharacterInstance c = AbilityCharacter(rng_, ABILITY_RANK_LEGENDARY, lines);
    DerivedStats d = DerivedStatsFor(c, {});
    return std::vector<double>{
        static_cast<double>(d.skill_stats.str()),
        static_cast<double>(d.skill_stats.dex()),
        static_cast<double>(d.skill_stats.int_()),
        static_cast<double>(d.skill_stats.luk()),
        static_cast<double>(d.skill_stats.attack()),
        static_cast<double>(d.skill_stats.magic_attack()),
        static_cast<double>(d.max_hp),
        static_cast<double>(d.attack_speed_bonus),
        d.crit_rate,
        d.boss_pct,
        d.normal_pct,
        d.meso_pct,
        d.item_drop_pct,
        d.buff_duration_pct,
    };
  };

  const std::vector<double> bare = fingerprint(ABILITY_LINE_TYPE_UNSPECIFIED);
  for (int i = AbilityLineType_MIN; i <= AbilityLineType_MAX; ++i) {
    if (!AbilityLineType_IsValid(i) || i == ABILITY_LINE_TYPE_UNSPECIFIED) {
      continue;
    }
    EXPECT_NE(fingerprint(static_cast<AbilityLineType>(i)), bare)
        << AbilityLineType_Name(i) << " pays nothing";
  }
}

TEST_F(DerivedStatsTest, AbilityLinesReachEveryLeverTheyName) {
  CharacterInstance c = AbilityCharacter(
      rng_, ABILITY_RANK_LEGENDARY,
      {Line(ABILITY_LINE_TYPE_STR, ABILITY_RANK_LEGENDARY),
       Line(ABILITY_LINE_TYPE_ATTACK, ABILITY_RANK_LEGENDARY),
       Line(ABILITY_LINE_TYPE_CRIT_RATE, ABILITY_RANK_UNIQUE)});

  DerivedStats stats = DerivedStatsFor(c, {});
  EXPECT_EQ(stats.skill_stats.str(), 40);
  EXPECT_EQ(stats.skill_stats.attack(), 30);
  EXPECT_EQ(stats.skill_stats.magic_attack(), 0)
      << "the two attacks are separate lines here";
  EXPECT_DOUBLE_EQ(stats.crit_rate, 0.20);

  // All Stats pays all four stats alongside single-stat lines.
  CharacterInstance all = AbilityCharacter(
      rng_, ABILITY_RANK_LEGENDARY,
      {Line(ABILITY_LINE_TYPE_ALL_STATS, ABILITY_RANK_LEGENDARY),
       Line(ABILITY_LINE_TYPE_STR, ABILITY_RANK_UNIQUE),
       Line(ABILITY_LINE_TYPE_MESO, ABILITY_RANK_EPIC)});
  DerivedStats all_stats = DerivedStatsFor(all, {});
  EXPECT_EQ(all_stats.skill_stats.str(), 70);
  EXPECT_EQ(all_stats.skill_stats.luk(), 40);
}

TEST_F(DerivedStatsTest, AbilityPercentLinesLandWhereTheyBelong) {
  CharacterInstance c = AbilityCharacter(
      rng_, ABILITY_RANK_LEGENDARY,
      {Line(ABILITY_LINE_TYPE_BOSS_DAMAGE, ABILITY_RANK_LEGENDARY),
       Line(ABILITY_LINE_TYPE_MESO, ABILITY_RANK_LEGENDARY),
       Line(ABILITY_LINE_TYPE_ITEM_DROP, ABILITY_RANK_UNIQUE)});

  DerivedStats stats = DerivedStatsFor(c, {});
  EXPECT_DOUBLE_EQ(stats.boss_pct, 0.20);
  EXPECT_DOUBLE_EQ(stats.meso_pct, 0.20);
  EXPECT_DOUBLE_EQ(stats.item_drop_pct, 0.15);
}

TEST_F(DerivedStatsTest, AbilityHpAndSpeedLinesLandWhereTheyBelong) {
  CharacterInstance c = AbilityCharacter(
      rng_, ABILITY_RANK_LEGENDARY,
      {Line(ABILITY_LINE_TYPE_MAX_HP, ABILITY_RANK_LEGENDARY),
       Line(ABILITY_LINE_TYPE_MAX_HP_PCT, ABILITY_RANK_LEGENDARY),
       Line(ABILITY_LINE_TYPE_ATTACK_SPEED, ABILITY_RANK_LEGENDARY)});

  DerivedStats stats = DerivedStatsFor(c, {});
  EXPECT_EQ(stats.max_hp, static_cast<int>((10000 + 600) * 1.20));
  EXPECT_EQ(stats.attack_speed_bonus, 1);
}

TEST_F(DerivedStatsTest, AbilityBuffDurationAndNormalDamageLand) {
  CharacterInstance c = AbilityCharacter(
      rng_, ABILITY_RANK_LEGENDARY,
      {Line(ABILITY_LINE_TYPE_BUFF_DURATION, ABILITY_RANK_LEGENDARY),
       Line(ABILITY_LINE_TYPE_NORMAL_DAMAGE, ABILITY_RANK_LEGENDARY),
       Line(ABILITY_LINE_TYPE_MAGIC_ATTACK, ABILITY_RANK_UNIQUE)});

  DerivedStats stats = DerivedStatsFor(c, {});
  EXPECT_DOUBLE_EQ(stats.buff_duration_pct, 0.50);
  EXPECT_DOUBLE_EQ(stats.normal_pct, 0.10);
  EXPECT_EQ(stats.skill_stats.magic_attack(), 21);
  EXPECT_EQ(stats.skill_stats.attack(), 0);
}

// The preset read is the one the caller asks for, the same as the Hyper Stat
// allocation.
TEST_F(DerivedStatsTest, TheBossingAbilityIsReadOnlyWhenAskedFor) {
  CharacterInstance c = AbilityCharacter(
      rng_, ABILITY_RANK_LEGENDARY,
      {Line(ABILITY_LINE_TYPE_BOSS_DAMAGE, ABILITY_RANK_LEGENDARY),
       Line(ABILITY_LINE_TYPE_MESO, ABILITY_RANK_EPIC),
       Line(ABILITY_LINE_TYPE_ITEM_DROP, ABILITY_RANK_EPIC)},
      StatPreset::kSecond);
  c.set_autoswap_presets(true);

  EXPECT_DOUBLE_EQ(DerivedStatsFor(c, {}).boss_pct, 0.0);
  EXPECT_DOUBLE_EQ(DerivedStatsFor(c, {}, {}, {}, Activity::kBossing).boss_pct,
                   0.20);

  // With autoswap off, the preset in use applies to both.
  c.set_autoswap_presets(false);
  c.SetSlotInUse(PresetKind::kInnerAbility, StatPreset::kSecond);
  EXPECT_DOUBLE_EQ(DerivedStatsFor(c, {}).boss_pct, 0.20);
}

// With autoswap off, SlotInUse applies to both activities; with autoswap on,
// activities pick kFirst/kSecond.
TEST_F(DerivedStatsTest, HyperStatPresetFollowsAutoswap) {
  CharacterInstance c = HyperStatCharacter(rng_);
  ASSERT_TRUE(c.AllocateHyperStat(HYPER_STAT_FIELD_BOSS_DAMAGE,
                                  StatPreset::kSecond, 10));
  ASSERT_TRUE(c.AllocateHyperStat(HYPER_STAT_FIELD_BOSS_DAMAGE,
                                  StatPreset::kThird, 10));
  EXPECT_DOUBLE_EQ(DerivedStatsFor(c, {}).boss_pct, 0.0);

  c.SetSlotInUse(PresetKind::kHyperStats, StatPreset::kThird);
  EXPECT_EQ(c.SlotInUse(PresetKind::kHyperStats), StatPreset::kThird);
  EXPECT_EQ(c.SlotInUse(PresetKind::kInnerAbility), StatPreset::kFirst);
  EXPECT_DOUBLE_EQ(DerivedStatsFor(c, {}).boss_pct, 0.35);
  EXPECT_DOUBLE_EQ(DerivedStatsFor(c, {}, {}, {}, Activity::kBossing).boss_pct,
                   0.35);

  c.set_autoswap_presets(true);
  EXPECT_DOUBLE_EQ(DerivedStatsFor(c, {}).boss_pct, 0.0);
  EXPECT_DOUBLE_EQ(DerivedStatsFor(c, {}, {}, {}, Activity::kBossing).boss_pct,
                   0.35);
}

// Arcane Force from the Hyper Stat adds to what the symbols give.
TEST_F(DerivedStatsTest, HyperArcaneForceAddsToTheSymbols) {
  CharacterInstance c = HyperStatCharacter(rng_);
  c.set_autoswap_presets(true);
  EXPECT_EQ(c.base_arcane_force(), 0);
  ASSERT_TRUE(c.AllocateHyperStat(HYPER_STAT_FIELD_ARCANE_FORCE,
                                  StatPreset::kFirst, 10));
  EXPECT_EQ(c.base_arcane_force(), 50);
  EXPECT_EQ(c.base_arcane_force(Activity::kBossing), 0);
}

// --- Final Pact ---

// Shaped like Final Pact: the cooldown between revivals gets shorter with
// level, from 1103 seconds down to 900 at 30.
Skill FinalPact() {
  Skill skill;
  skill.set_name("Final Pact");
  skill.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(skill, JOB_ADVANCEMENT_SWORDMAN);
  skill.set_max_level(30);
  skill.mutable_base()->set_revive_cooldown_seconds(1103);
  skill.mutable_per_level()->set_revive_cooldown_seconds(-7);
  return skill;
}

// Two revival skills take the shorter cooldown, and reductions come off it.
TEST_F(DerivedStatsTest, TwoPactsLeaveTheShorterWaitStanding) {
  CharacterInstance c = MakeCharacter(rng_, 100, 100);
  Skill pact = FinalPact();
  Skill lesser = FinalPact();
  lesser.set_name("Lesser Pact");
  lesser.mutable_base()->set_revive_cooldown_seconds(300);
  lesser.clear_per_level();
  const SkillCatalog skills = SkillCatalog::Build({{"final_pact", pact},
                                         {"lesser_pact", lesser}});
  EXPECT_DOUBLE_EQ(DerivedStatsFor(c, skills).revive_cooldown_seconds, 0.0);
  ASSERT_TRUE(c.LearnSkill(pact, 30));
  EXPECT_DOUBLE_EQ(DerivedStatsFor(c, skills).revive_cooldown_seconds, 900.0);
  ASSERT_TRUE(c.LearnSkill(lesser, 1));
  EXPECT_DOUBLE_EQ(DerivedStatsFor(c, skills).revive_cooldown_seconds, 300.0);
}

// Cooldown reductions add up, unlike the cooldowns themselves, and come off
// whichever cooldown is used. A character with only the reduction has no
// revival, so the cooldown stays at zero.
TEST_F(DerivedStatsTest, TheReviveCutComesOffTheShortestPact) {
  CharacterInstance c = MakeCharacter(rng_, 100, 100);
  Skill pact = FinalPact();
  Skill hyper = FinalPact();
  hyper.set_name("Final Pact - Reduce Cooldown");
  hyper.set_max_level(1);
  hyper.clear_base();
  hyper.clear_per_level();
  hyper.mutable_base()->set_revive_cooldown_cut_seconds(150);
  const SkillCatalog skills = SkillCatalog::Build({{"final_pact", pact},
                                         {"reduce", hyper}});
  ASSERT_TRUE(c.LearnSkill(hyper, 1));
  EXPECT_DOUBLE_EQ(DerivedStatsFor(c, skills).revive_cooldown_seconds, 0.0);

  ASSERT_TRUE(c.LearnSkill(pact, 30));
  EXPECT_DOUBLE_EQ(DerivedStatsFor(c, skills).revive_cooldown_seconds, 750.0);
}

// --- timed buffs ---

// Shaped like Dark Resonance: permanent ignored defence, plus more of it while
// the buff is up.
Skill DarkResonance() {
  Skill skill;
  skill.set_name("Dark Resonance");
  skill.set_kind(SKILL_KIND_ACTIVE);
  PlaceIn(skill, JOB_ADVANCEMENT_SWORDMAN);
  skill.set_max_level(30);
  skill.set_cooldown_seconds(70.0);
  skill.mutable_base()->set_ied_pct(0.01);
  skill.mutable_per_level()->set_ied_pct(0.01);
  Buff* buff = skill.mutable_buff();
  buff->set_duration_seconds(15.0);
  buff->set_duration_seconds_per_level(0.5);
  buff->set_cooldown_reduction_seconds(0.35);
  buff->mutable_base()->set_ied_pct(0.10);
  buff->mutable_per_level()->set_final_dmg_pct(0.002);
  return skill;
}

// This is why a buff can't be a multiplier on a finished damage number: what it
// grants combines with what the character has the same way two skills do, and
// two sources of ignored defence combine multiplicatively rather than adding.
TEST_F(DerivedStatsTest, ABuffCombinesWithThePermanentHalf) {
  CharacterInstance c = MakeCharacter(rng_, 100, 100);
  Skill resonance = DarkResonance();
  const SkillCatalog skills = SkillCatalog::Build({{"dark_resonance", resonance}});
  ASSERT_TRUE(c.LearnSkill(resonance, 30));

  EXPECT_NEAR(DerivedStatsFor(c, skills).ied, 0.30, 1e-9);
  const BuffUp up[] = {{&skills.all().at("dark_resonance")}};
  DerivedStats buffed = DerivedStatsFor(c, skills, absl::MakeConstSpan(up));
  // 30% and 10%, which together leave 63% of the monster's DEF.
  EXPECT_NEAR(buffed.ied, 0.37, 1e-9);
  EXPECT_NEAR(buffed.final_dmg_pct, 0.058, 1e-9);
}

TEST_F(DerivedStatsTest, BuffSkillsForReturnsLearnedBookAndNodeBuffs) {
  CharacterInstance c = MakeCharacter(rng_, 100, 100);
  Skill resonance = DarkResonance();
  Skill plain = PhysicalTraining();
  Skill node = DarkResonance();
  node.set_name("Decent Advanced Blessing");
  PlaceIn(node, JOB_ADVANCEMENT_COMMON);
  node.set_v_node(V_NODE_KIND_COMMON);
  node.set_max_level(MaxVNodeLevel(V_NODE_KIND_COMMON));
  const SkillCatalog skills = SkillCatalog::Build({{"dark_resonance", resonance},
                                         {"physical_training", plain},
                                         {"decent_advanced_blessing", node}});
  ASSERT_TRUE(c.LearnSkill(plain, 5));
  EXPECT_TRUE(BuffSkillsFor(c, skills).empty());

  ASSERT_TRUE(c.LearnSkill(resonance, 1));
  std::vector<const Skill*> buffs = BuffSkillsFor(c, skills);
  ASSERT_EQ(buffs.size(), 1u);
  EXPECT_EQ(buffs[0]->name(), "Dark Resonance");

  while (c.proto().job_stage() < kFifthJobStage) {
    c.AdvanceJob(c.proto().job());
  }
  c.AddVPoints(VNodeCost(V_NODE_KIND_COMMON, 0, 1));
  ASSERT_TRUE(c.LearnSkill(node, 1));
  EXPECT_EQ(BuffSkillsFor(c, skills).size(), 2u);
}

// Drop rate comes in two units (whole percents on equipment, a fraction on a
// passive) and must come out as one number.
TEST_F(DerivedStatsTest, DropRateSumsWornAndGranted) {
  std::mt19937 rng(1);
  CharacterInstance c = MakeCharacter(rng, 10, 0);
  EXPECT_NEAR(DerivedStatsFor(c, {}).item_drop_pct, 0.0, 1e-9);

  EquipPrototype charm;
  charm.set_name("Lucky Charm");
  charm.set_equip_slot(EQUIP_SLOT_PRIMARY_WEAPON);
  charm.mutable_base_stats()->set_item_drop_rate(20);
  c.PickUp(std::make_unique<EquipInstance>(charm));
  ASSERT_TRUE(c.Equip(c.inventory().size() - 1));
  EXPECT_NEAR(DerivedStatsFor(c, {}).item_drop_pct, 0.20, 1e-9);

  Skill greed;
  greed.set_name("Greed");
  greed.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(greed, JOB_ADVANCEMENT_SWORDMAN);
  greed.set_max_level(10);
  greed.mutable_base()->set_item_drop_pct(0.01);
  greed.mutable_per_level()->set_item_drop_pct(0.01);
  const SkillCatalog skills = SkillCatalog::Build({{"greed", greed}});
  ASSERT_TRUE(c.LearnSkill(greed, 10));
  EXPECT_NEAR(DerivedStatsFor(c, skills).item_drop_pct, 0.30, 1e-9);
}

// Meso comes in the same two units, but the worn part has its own cap and the
// granted part doesn't.
TEST_F(DerivedStatsTest, MesoCapsWhatIsWornAndThenTheWholeSum) {
  std::mt19937 rng(1);
  CharacterInstance c = MakeCharacter(rng, 10, 0);
  EXPECT_NEAR(MesoBonus(DerivedStatsFor(c, {})), 0.0, 1e-9);

  EquipPrototype coin;
  coin.set_name("Coin Charm");
  coin.set_equip_slot(EQUIP_SLOT_PRIMARY_WEAPON);
  coin.mutable_base_stats()->set_meso_rate(150);
  c.PickUp(std::make_unique<EquipInstance>(coin));
  ASSERT_TRUE(c.Equip(c.inventory().size() - 1));
  DerivedStats worn = DerivedStatsFor(c, {});
  EXPECT_NEAR(worn.equip_meso_pct, 1.50, 1e-9);
  EXPECT_NEAR(MesoBonus(worn), kEquipMesoSoftCap, 1e-9);

  // A skill's share is added past the worn cap, not under it.
  Skill greed;
  greed.set_name("Greed");
  greed.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(greed, JOB_ADVANCEMENT_SWORDMAN);
  greed.set_max_level(10);
  greed.mutable_base()->set_meso_pct(0.05);
  greed.mutable_per_level()->set_meso_pct(0.05);
  const SkillCatalog skills = SkillCatalog::Build({{"greed", greed}});
  ASSERT_TRUE(c.LearnSkill(greed, 10));
  EXPECT_NEAR(MesoBonus(DerivedStatsFor(c, skills)), 1.50, 1e-9);

  // The hard cap applies to whatever the two total.
  DerivedStats piled = DerivedStatsFor(c, skills);
  piled.meso_pct = 10.0;
  EXPECT_NEAR(MesoBonus(piled), kMesoHardCap, 1e-9);
}

// The Wealth Acquisition Potion does three things, and the share it adds goes
// past the equipment cap rather than under it.
TEST_F(DerivedStatsTest, TheWealthPotionAddsAShareADropRateAndAMultiplier) {
  std::mt19937 rng(1);
  CharacterInstance c = MakeCharacter(rng, kConsumableUnlockLevel, 0);
  EquipPrototype coin;
  coin.set_name("Coin Charm");
  coin.set_equip_slot(EQUIP_SLOT_PRIMARY_WEAPON);
  coin.mutable_base_stats()->set_meso_rate(100);
  c.PickUp(std::make_unique<EquipInstance>(coin));
  ASSERT_TRUE(c.Equip(c.inventory().size() - 1));

  DerivedStats before = DerivedStatsFor(c, {});
  EXPECT_NEAR(MesoBonus(before), 1.00, 1e-9);
  EXPECT_NEAR(before.meso_final_mult, 1.0, 1e-9);
  EXPECT_NEAR(before.item_drop_pct, 0.0, 1e-9);

  ASSERT_TRUE(c.ToggleConsumable(CONSUMABLE_TYPE_WEALTH_ACQUISITION_POTION));
  DerivedStats after = DerivedStatsFor(c, {});
  // Past the cap, not under it: a character already at +100% from gear earns
  // 2.2 x 1.2 == 2.64 times what a character with nothing does.
  EXPECT_NEAR(MesoBonus(after), 1.20, 1e-9);
  EXPECT_NEAR(after.meso_final_mult, 1.20, 1e-9);
  EXPECT_NEAR(after.item_drop_pct, 0.20, 1e-9);

  // It does nothing in a boss fight: the buff is for farming, and a fight and
  // the Boss stats tab read the bossing preset.
  DerivedStats bossing = DerivedStatsFor(c, {}, {}, {}, Activity::kBossing);
  EXPECT_NEAR(MesoBonus(bossing), 1.00, 1e-9);
  EXPECT_NEAR(bossing.meso_final_mult, 1.0, 1e-9);
  EXPECT_NEAR(bossing.item_drop_pct, 0.0, 1e-9);
}

// The Extreme Green Potion is the reverse: an attack speed stage in a boss
// fight, and nothing on a map.
TEST_F(DerivedStatsTest, TheGreenPotionIsAStageInABossFightAlone) {
  std::mt19937 rng(1);
  CharacterInstance c = MakeCharacter(rng, 190, 0);
  ASSERT_TRUE(c.ToggleConsumable(CONSUMABLE_TYPE_EXTREME_GREEN_POTION));

  EXPECT_EQ(DerivedStatsFor(c, {}).uncapped_attack_speed_bonus, 0);
  EXPECT_EQ(DerivedStatsFor(c, {}, {}, {}, Activity::kBossing)
                .uncapped_attack_speed_bonus,
            kGreenPotionAttackSpeed);
}

TEST_F(DerivedStatsTest,
       OtherConsumablesAppliesBossOnlyFinalStatsAndDoubleIed) {
  std::mt19937 rng(1);
  Character proto;
  proto.set_job(JOB_HERO);
  proto.set_job_stage(4);
  proto.set_level(230);
  proto.mutable_allocated_stats()->set_str(100);
  // A +100% stat passive proves the +27 grant is added as final stat (not
  // multiplied by %stat to +54).
  Skill pct;
  pct.set_name("Double Stat");
  pct.set_kind(SKILL_KIND_PASSIVE);
  pct.set_max_level(1);
  PlaceIn(pct, JOB_ADVANCEMENT_BEGINNER);
  pct.set_guild(GUILD_SKILL_PASSIVE);
  pct.mutable_base()->set_stat_pct(1.0);
  const SkillCatalog skills = SkillCatalog::Build({{"double_stat", pct}});
  CharacterInstance c(rng, std::move(proto));
  c.set_account_max_level(230);
  const DerivedStats farm_before = DerivedStatsFor(c, skills);
  const DerivedStats boss_before =
      DerivedStatsFor(c, skills, {}, {}, Activity::kBossing);
  ASSERT_GE(boss_before.skill_stats.str(), 100);
  ASSERT_TRUE(c.ToggleConsumable(CONSUMABLE_TYPE_OTHER_CONSUMABLES));

  const DerivedStats farm_after = DerivedStatsFor(c, skills);
  EXPECT_EQ(farm_after.skill_stats.str(), farm_before.skill_stats.str());
  EXPECT_EQ(farm_after.skill_stats.attack(), farm_before.skill_stats.attack());
  EXPECT_DOUBLE_EQ(farm_after.boss_pct, farm_before.boss_pct);

  const DerivedStats boss_after =
      DerivedStatsFor(c, skills, {}, {}, Activity::kBossing);
  EXPECT_EQ(boss_after.skill_stats.str() - boss_before.skill_stats.str(),
            kOtherConsumablesFinalStat);
  EXPECT_EQ(boss_after.skill_stats.dex() - boss_before.skill_stats.dex(),
            kOtherConsumablesFinalStat);
  EXPECT_EQ(boss_after.skill_stats.int_() - boss_before.skill_stats.int_(),
            kOtherConsumablesFinalStat);
  EXPECT_EQ(boss_after.skill_stats.luk() - boss_before.skill_stats.luk(),
            kOtherConsumablesFinalStat);
  EXPECT_EQ(boss_after.skill_stats.attack() - boss_before.skill_stats.attack(),
            kOtherConsumablesAttack);
  EXPECT_EQ(boss_after.skill_stats.magic_attack() -
                boss_before.skill_stats.magic_attack(),
            kOtherConsumablesAttack);
  EXPECT_NEAR(boss_after.attack_pct - boss_before.attack_pct,
              kOtherConsumablesAttackPct, 1e-12);
  EXPECT_NEAR(boss_after.magic_attack_pct - boss_before.magic_attack_pct,
              kOtherConsumablesAttackPct, 1e-12);
  EXPECT_NEAR(boss_after.boss_pct - boss_before.boss_pct,
              kOtherConsumablesBossPct, 1e-12);
  EXPECT_NEAR(boss_after.crit_dmg - boss_before.crit_dmg,
              kOtherConsumablesCritDmg, 1e-12);
  const double expected_ied = CombineIgnoredDefense(
      CombineIgnoredDefense(boss_before.ied, kOtherConsumablesIedA),
      kOtherConsumablesIedB);
  EXPECT_NEAR(boss_after.ied, expected_ied, 1e-12);
}

// --- the party ---

// Shaped like Bless: the caster and the party get the same thing, which is the
// common case.
Skill Bless() {
  Skill skill;
  skill.set_name("Bless");
  skill.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(skill, JOB_ADVANCEMENT_SWORDMAN);
  skill.set_max_level(10);
  skill.mutable_base()->set_attack(6);
  skill.mutable_per_level()->set_attack(1);
  *skill.mutable_ally_base() = skill.base();
  *skill.mutable_ally_per_level() = skill.per_level();
  return skill;
}

// A party of one caster, built for the span DerivedStatsFor takes.
std::vector<CharacterInstance> PartyOf(CharacterInstance ally) {
  std::vector<CharacterInstance> party;
  party.push_back(std::move(ally));
  return party;
}

TEST_F(DerivedStatsTest, AllyGrantReachesOnlyWhoeverLacksTheSkill) {
  Skill bless = Bless();
  const SkillCatalog skills = SkillCatalog::Build({{"bless", bless}});
  CharacterInstance caster = MakeCharacter(rng_, 100, 0);
  ASSERT_TRUE(caster.LearnSkill(bless, 10));
  CharacterInstance plain = MakeCharacter(rng_, 100, 0);

  std::vector<CharacterInstance> party = PartyOf(std::move(caster));
  EXPECT_EQ(DerivedStatsFor(plain, skills).skill_stats.attack(), 0);
  EXPECT_EQ(DerivedStatsFor(plain, skills, {}, party).skill_stats.attack(), 15);

  // A second caster keeps their own rather than getting both: a buff doesn't
  // stack with itself.
  CharacterInstance other = MakeCharacter(rng_, 100, 0);
  ASSERT_TRUE(other.LearnSkill(bless, 10));
  EXPECT_EQ(DerivedStatsFor(other, skills, {}, party).skill_stats.attack(), 15);
}

// Shaped like Smokescreen: the party part is inside the buff, so it reaches an
// ally as a timed buff, through AllyBuffsFor, and gives nothing permanent.
Skill Smokescreen() {
  Skill skill;
  skill.set_name("Smokescreen");
  skill.set_kind(SKILL_KIND_ACTIVE);
  PlaceIn(skill, JOB_ADVANCEMENT_SWORDMAN);
  skill.set_max_level(10);
  skill.set_cooldown_seconds(120.0);
  Buff& buff = *skill.mutable_buff();
  buff.set_duration_seconds(30.0);
  buff.mutable_base()->set_damage_taken_pct(0.01);
  buff.mutable_per_level()->set_damage_taken_pct(0.01);
  buff.mutable_ally_base()->set_damage_taken_pct(0.01);
  buff.mutable_ally_per_level()->set_damage_taken_pct(0.01);
  return skill;
}

TEST_F(DerivedStatsTest, ABuffsPartyHalfIsAWindowRatherThanAPassive) {
  Skill smoke = Smokescreen();
  const SkillCatalog skills = SkillCatalog::Build({{"smokescreen", smoke}});
  CharacterInstance caster = MakeCharacter(rng_, 100, 0);
  ASSERT_TRUE(caster.LearnSkill(smoke, 10));
  CharacterInstance plain = MakeCharacter(rng_, 100, 0);
  std::vector<CharacterInstance> party = PartyOf(std::move(caster));

  // Nothing permanent either way: the caster's own part is also a buff.
  EXPECT_DOUBLE_EQ(DerivedStatsFor(plain, skills, {}, party).damage_taken_pct,
                   0.0);
  std::vector<AllyGrant> buffs = AllyBuffsFor(plain, skills, party);
  ASSERT_EQ(buffs.size(), 1u);
  EXPECT_EQ(buffs[0].skill->name(), "Smokescreen");
  EXPECT_EQ(buffs[0].level, 10);
}

// An ally's buff is added the same way as the character's own, so it can grant
// anything a buff grants, not only damage reduction.
TEST_F(DerivedStatsTest, APartyBuffGrantsWhateverABuffGrants) {
  Skill blessing = Smokescreen();
  blessing.set_name("Benediction");
  blessing.set_max_level(30);
  blessing.mutable_buff()->Clear();
  blessing.mutable_buff()->set_duration_seconds(30.0);
  blessing.mutable_buff()->mutable_base()->set_final_dmg_pct(0.33);
  blessing.mutable_buff()->mutable_ally_base()->set_final_dmg_pct(0.05);
  blessing.mutable_buff()->mutable_ally_per_level()->set_final_dmg_pct(0.01);
  const SkillCatalog skills = SkillCatalog::Build({{"benediction", blessing}});
  CharacterInstance caster = MakeCharacter(rng_, 200, 0);
  ASSERT_TRUE(caster.LearnSkill(blessing, 6));
  CharacterInstance plain = MakeCharacter(rng_, 200, 0);
  std::vector<CharacterInstance> party = PartyOf(std::move(caster));

  std::vector<AllyGrant> raised = AllyBuffsFor(plain, skills, party);
  ASSERT_EQ(raised.size(), 1u);
  // While down, it gives nothing: it is a timed buff, not a permanent grant.
  EXPECT_DOUBLE_EQ(DerivedStatsFor(plain, skills, {}, party).final_dmg_pct,
                   0.0);
  // While up, the caster's level decides it: level six is 5% plus five.
  const BuffUp up[] = {{raised[0].skill, raised[0].caster, raised[0].level}};
  EXPECT_NEAR(DerivedStatsFor(plain, skills, up, party).final_dmg_pct, 0.10,
              1e-9);
}

// Shaped like Benediction: the party's share grows with the caster's INT, and
// is capped at the caster's own share divided by the party size, rounded.
TEST_F(DerivedStatsTest, APartyBuffGrowsOnTheCastersIntAndSplitsBetweenThem) {
  Skill blessing = Smokescreen();
  blessing.set_name("Benediction");
  blessing.set_max_level(30);
  Buff* buff = blessing.mutable_buff();
  buff->Clear();
  buff->set_duration_seconds(30.0);
  buff->mutable_base()->set_final_dmg_pct(0.33);
  buff->mutable_ally_base()->set_final_dmg_pct(0.06);
  AllyIntLever* lever = buff->add_ally_int_lever();
  lever->set_int_step(3000);
  lever->mutable_effect()->set_final_dmg_pct(0.01);
  lever->set_cap_is_party_share(true);
  const SkillCatalog skills = SkillCatalog::Build({{"benediction", blessing}});

  CharacterInstance caster = MakeCharacter(rng_, 200, 0);
  ASSERT_TRUE(caster.LearnSkill(blessing, 30));
  CharacterInstance plain = MakeCharacter(rng_, 200, 0);
  std::vector<CharacterInstance> party = PartyOf(std::move(caster));

  // 24,000 INT is eight steps over the 6% base, which a party of two gets in
  // full. The cap there is half the caster's own 33%, rounded up to 17%.
  const BuffUp pair[] = {{&skills.all().at("benediction"), &party[0], 30, 24000, 2}};
  EXPECT_NEAR(DerivedStatsFor(plain, skills, pair, party).final_dmg_pct, 0.14,
              1e-9);

  // With three in range, the same INT is capped at a third: 33/3 = 11%.
  const BuffUp trio[] = {{&skills.all().at("benediction"), &party[0], 30, 24000, 3}};
  EXPECT_NEAR(DerivedStatsFor(plain, skills, trio, party).final_dmg_pct, 0.11,
              1e-9);

  // The steps count whole thousands: 26,999 is still short of the ninth step.
  const BuffUp under[] = {{&skills.all().at("benediction"), &party[0], 30, 26999, 2}};
  EXPECT_NEAR(DerivedStatsFor(plain, skills, under, party).final_dmg_pct, 0.14,
              1e-9);

  // A Bishop with no INT still gives the base their level sets.
  const BuffUp poor[] = {{&skills.all().at("benediction"), &party[0], 30, 0, 2}};
  EXPECT_NEAR(DerivedStatsFor(plain, skills, poor, party).final_dmg_pct, 0.06,
              1e-9);

  // That INT is the allocation, gear and skills summed.
  EXPECT_EQ(
      TotalIntFor(party[0], skills),
      party[0].proto().allocated_stats().int_() +
          TotalEquipStats(party[0], DerivedStatsFor(party[0], skills)).int_());
}

// A lever with its own cap stops there, whatever the party size: the recovery
// and attack speed depend only on the caster's INT.
TEST_F(DerivedStatsTest, ACappedIntLeverStopsAtItsOwnCeiling) {
  Skill blessing = Smokescreen();
  blessing.set_name("Benediction");
  blessing.set_max_level(30);
  Buff* buff = blessing.mutable_buff();
  buff->Clear();
  buff->set_duration_seconds(30.0);
  buff->mutable_ally_base()->set_crit_rate(0.01);
  AllyIntLever* lever = buff->add_ally_int_lever();
  lever->set_int_step(2000);
  lever->mutable_effect()->set_crit_rate(0.01);
  lever->mutable_cap()->set_crit_rate(0.10);
  const SkillCatalog skills = SkillCatalog::Build({{"benediction", blessing}});

  CharacterInstance caster = MakeCharacter(rng_, 200, 0);
  ASSERT_TRUE(caster.LearnSkill(blessing, 30));
  CharacterInstance plain = MakeCharacter(rng_, 200, 0);
  std::vector<CharacterInstance> party = PartyOf(std::move(caster));

  // Four whole steps over the 1% base, and still well under the cap.
  const BuffUp mid[] = {{&skills.all().at("benediction"), &party[0], 30, 8999, 2}};
  EXPECT_NEAR(DerivedStatsFor(plain, skills, mid, party).crit_rate, 0.05, 1e-9);
  // Past the cap, it stays at the cap however much INT there is.
  const BuffUp rich[] = {{&skills.all().at("benediction"), &party[0], 30, 900000, 2}};
  EXPECT_NEAR(DerivedStatsFor(plain, skills, rich, party).crit_rate, 0.10,
              1e-9);
}

// The two rules that filter a permanent grant filter a buff the same way: a
// Shadower gets nothing from the Shadower beside them, and nobody gets anything
// from an ally who never learned it.
TEST_F(DerivedStatsTest, APartyBuffReachesOnlyWhoeverLacksTheSkill) {
  Skill smoke = Smokescreen();
  const SkillCatalog skills = SkillCatalog::Build({{"smokescreen", smoke}});
  CharacterInstance plain = MakeCharacter(rng_, 100, 0);
  CharacterInstance holder = MakeCharacter(rng_, 100, 0);
  ASSERT_TRUE(holder.LearnSkill(smoke, 10));
  CharacterInstance caster = MakeCharacter(rng_, 100, 0);
  ASSERT_TRUE(caster.LearnSkill(smoke, 10));
  std::vector<CharacterInstance> party = PartyOf(std::move(caster));

  EXPECT_TRUE(AllyBuffsFor(plain, skills, {}).empty());
  // An ally who never learned it gives nothing to anyone.
  EXPECT_TRUE(AllyBuffsFor(plain, skills, PartyOf(MakeCharacter(rng_, 100, 0)))
                  .empty());
  EXPECT_TRUE(AllyBuffsFor(holder, skills, party).empty());
  EXPECT_EQ(AllyBuffsFor(plain, skills, party).size(), 1u);
}

// Shaped like Angel Ray: an attack's own recovery goes with the swing, but the
// share it gives the party is a passive and must survive that removal.
TEST_F(DerivedStatsTest, AnAttacksAllyHalfPaysAsAPassive) {
  Skill ray = Bless();
  ray.set_name("Angel Ray");
  ray.set_kind(SKILL_KIND_ATTACK);
  ray.mutable_base()->set_hp_recover_pct(0.08);
  ray.mutable_ally_base()->set_hp_recover_pct(0.08);
  ray.clear_per_level();
  ray.clear_ally_per_level();
  const SkillCatalog skills = SkillCatalog::Build({{"ray", ray}});
  CharacterInstance caster = MakeCharacter(rng_, 100, 0);
  ASSERT_TRUE(caster.LearnSkill(ray, 10));
  CharacterInstance plain = MakeCharacter(rng_, 100, 0);

  EXPECT_DOUBLE_EQ(DerivedStatsFor(caster, skills).hp_recover_pct, 0.0);
  std::vector<CharacterInstance> party = PartyOf(std::move(caster));
  EXPECT_DOUBLE_EQ(DerivedStatsFor(plain, skills, {}, party).hp_recover_pct,
                   0.08);
}

// Shaped like Hex of the Evil Eye: the party gets half of what the caster does.
TEST_F(DerivedStatsTest, AllyHalfNeedNotMatchTheCastersOwn) {
  Skill hex = Bless();
  hex.set_name("Hex of the Evil Eye");
  hex.mutable_ally_base()->set_attack(3);
  hex.mutable_ally_per_level()->set_attack(0);
  const SkillCatalog skills = SkillCatalog::Build({{"hex", hex}});
  CharacterInstance caster = MakeCharacter(rng_, 100, 0);
  ASSERT_TRUE(caster.LearnSkill(hex, 10));
  CharacterInstance plain = MakeCharacter(rng_, 100, 0);

  EXPECT_EQ(DerivedStatsFor(caster, skills).skill_stats.attack(), 15);
  std::vector<CharacterInstance> party = PartyOf(std::move(caster));
  EXPECT_EQ(DerivedStatsFor(plain, skills, {}, party).skill_stats.attack(), 3);
}

// Shaped like Puncture: an ally gets a lever based on the enemy's condition,
// which is combined separately from flat levers and must still reach them.
TEST_F(DerivedStatsTest, AllyHalfCarriesTheEnemysCondition) {
  Skill puncture = Bless();
  puncture.set_name("Puncture");
  puncture.set_kind(SKILL_KIND_ATTACK);
  puncture.mutable_base()->set_final_dmg_pct_when_afflicted(0.25);
  puncture.mutable_ally_base()->set_final_dmg_pct_when_afflicted(0.10);
  puncture.clear_per_level();
  puncture.clear_ally_per_level();
  const SkillCatalog skills = SkillCatalog::Build({{"puncture", puncture}});
  CharacterInstance caster = MakeCharacter(rng_, 100, 0);
  ASSERT_TRUE(caster.LearnSkill(puncture, 10));
  CharacterInstance plain = MakeCharacter(rng_, 100, 0);

  EXPECT_DOUBLE_EQ(
      DerivedStatsFor(caster, skills).condition.final_dmg_pct_when_afflicted,
      0.25);
  std::vector<CharacterInstance> party = PartyOf(std::move(caster));
  EXPECT_DOUBLE_EQ(DerivedStatsFor(plain, skills, {}, party)
                       .condition.final_dmg_pct_when_afflicted,
                   0.10);
}

// Shaped like Parashock Guard: the caster is paid for shielding someone, so
// alone they get nothing.
TEST_F(DerivedStatsTest, RequiresPartyGrantsNothingAlone) {
  Skill guard = Bless();
  guard.set_name("Parashock Guard");
  guard.set_requires_party(true);
  const SkillCatalog skills = SkillCatalog::Build({{"guard", guard}});
  CharacterInstance caster = MakeCharacter(rng_, 100, 0);
  ASSERT_TRUE(caster.LearnSkill(guard, 10));

  EXPECT_EQ(DerivedStatsFor(caster, skills).skill_stats.attack(), 0);
  std::vector<CharacterInstance> party = PartyOf(MakeCharacter(rng_, 100, 0));
  EXPECT_EQ(DerivedStatsFor(caster, skills, {}, party).skill_stats.attack(),
            15);
}

// Divine Echo's other half: the blessing's share is paid only while the echo is
// on someone, so alone the buff gives only its two unconditional shares, and
// those multiply rather than add.
TEST_F(DerivedStatsTest, ABuffsPartyShareWaitsForCompany) {
  Skill echo = Bless();
  echo.set_name("Divine Echo");
  echo.mutable_buff()->set_duration_seconds(30.0);
  echo.mutable_buff()->mutable_base()->set_final_dmg_pct(1.45);
  echo.mutable_buff()->mutable_with_party_base()->set_final_dmg_pct(0.15);
  const SkillCatalog skills = SkillCatalog::Build({{"echo", echo}});
  CharacterInstance caster = MakeCharacter(rng_, 100, 0);
  ASSERT_TRUE(caster.LearnSkill(echo, 10));
  const BuffUp up[] = {{&echo}};

  EXPECT_DOUBLE_EQ(
      DerivedStatsFor(caster, skills, absl::MakeConstSpan(up)).final_dmg_pct,
      1.45);
  std::vector<CharacterInstance> party = PartyOf(MakeCharacter(rng_, 100, 0));
  EXPECT_DOUBLE_EQ(
      DerivedStatsFor(caster, skills, absl::MakeConstSpan(up), party)
          .final_dmg_pct,
      2.45 * 1.15 - 1.0);
}

// Shaped like Divine Echo: the grant goes to one other member, and every client
// picks the same one from the roster's names. The caster is excluded, or a
// Paladin whose name sorted first would echo nobody.
TEST_F(DerivedStatsTest, AGrantReachingOneMemberLandsOnOneName) {
  Skill echo = Bless();
  echo.set_name("Divine Echo");
  echo.set_ally_grant_reaches_one(true);
  const SkillCatalog skills = SkillCatalog::Build({{"echo", echo}});
  auto member = [&](const char* name, bool casts) {
    CharacterInstance member = MakeCharacter(rng_, 100, 0);
    member.SetUsername(name);
    if (casts) {
      member.LearnSkill(echo, 10);
    }
    return member;
  };
  auto party = [&](CharacterInstance caster, CharacterInstance other) {
    std::vector<CharacterInstance> seated;
    seated.push_back(std::move(caster));
    seated.push_back(std::move(other));
    return seated;
  };

  std::vector<CharacterInstance> beside_anna =
      party(member("Paladin", true), member("Zoe", false));
  std::vector<CharacterInstance> beside_zoe =
      party(member("Paladin", true), member("Anna", false));
  EXPECT_EQ(DerivedStatsFor(member("Anna", false), skills, {}, beside_anna)
                .skill_stats.attack(),
            15);
  EXPECT_EQ(DerivedStatsFor(member("Zoe", false), skills, {}, beside_zoe)
                .skill_stats.attack(),
            0);

  std::vector<CharacterInstance> beside_bob =
      party(member("Aaron", true), member("Zoe", false));
  EXPECT_EQ(DerivedStatsFor(member("Bob", false), skills, {}, beside_bob)
                .skill_stats.attack(),
            15);
}

// A skill one ally supersedes is lost for the whole party: a Bishop's Advanced
// Blessing turns off the Cleric's Bless beside it.
TEST_F(DerivedStatsTest, AnAllysSupersessionReachesTheWholeParty) {
  Skill bless = Bless();
  Skill advanced = Bless();
  advanced.set_name("Advanced Blessing");
  advanced.set_supersedes_skill_name("Bless");
  advanced.mutable_base()->set_attack(21);
  advanced.mutable_ally_base()->set_attack(21);
  const SkillCatalog skills = SkillCatalog::Build({{"bless", bless},
                                         {"advanced", advanced}});
  CharacterInstance cleric = MakeCharacter(rng_, 100, 0);
  ASSERT_TRUE(cleric.LearnSkill(bless, 10));
  CharacterInstance bishop = MakeCharacter(rng_, 100, 0);
  ASSERT_TRUE(bishop.LearnSkill(advanced, 10));

  std::vector<CharacterInstance> party;
  party.push_back(std::move(cleric));
  party.push_back(std::move(bishop));
  CharacterInstance plain = MakeCharacter(rng_, 100, 0);
  EXPECT_EQ(DerivedStatsFor(plain, skills, {}, party).skill_stats.attack(), 30)
      << "the Bishop's alone, the Cleric's put out";
}

// Groups are settled across the party too: an archer's Sharp Eyes and the
// Decent one the character bought are two sources of one lever, wherever they
// come from.
TEST_F(DerivedStatsTest, AnAllysGrantJoinsTheGroupRatherThanAddingToIt) {
  Skill sharp = SharpEyes();
  Skill decent = DecentSharpEyes();
  const SkillCatalog skills = SkillCatalog::Build({{"sharp_eyes", sharp},
                                         {"decent", decent}});
  CharacterInstance archer = MakeCharacter(rng_, 100, 0);
  ASSERT_TRUE(archer.LearnSkill(sharp, 20));
  std::vector<CharacterInstance> party = PartyOf(std::move(archer));

  CharacterInstance c = MakeCharacter(rng_, 100, 0);
  ASSERT_TRUE(c.LearnSkill(decent, 1));
  DerivedStats stats = DerivedStatsFor(c, skills, {}, party);
  EXPECT_NEAR(stats.crit_rate, 0.20, 1e-9) << "the archer's alone";
  EXPECT_EQ(stats.skill_stats.luk(), 6) << "the Decent's own half stands";
}

// --- Toggle skills ---

// The toggle, and the form it switches to in place of Bless. Both are put in
// the Swordman's book so one character can have both.
Skill Toggle() {
  Skill skill;
  skill.set_name("Righteously Indignant");
  skill.set_kind(SKILL_KIND_ACTIVE);
  PlaceIn(skill, JOB_ADVANCEMENT_SWORDMAN);
  skill.set_max_level(1);
  skill.set_toggle(true);
  skill.mutable_base()->set_magic_attack(50);
  return skill;
}

Skill VengeanceForm() {
  Skill skill = Bless();
  skill.set_name("Angelic Wrath");
  skill.set_replaces_skill_name("Bless");
  skill.set_toggle_skill_name("Righteously Indignant");
  skill.mutable_base()->set_attack(100);
  skill.clear_per_level();
  skill.clear_ally_base();
  skill.clear_ally_per_level();
  return skill;
}

class ToggleTest : public DerivedStatsTest {};

TEST_F(ToggleTest, TheSwitchDecidesWhichFormPays) {
  const SkillCatalog skills = SkillCatalog::Build({
      {"bless", Bless()}, {"toggle", Toggle()}, {"form", VengeanceForm()}});
  CharacterInstance c = MakeCharacter(rng_, 100, 0);
  ASSERT_TRUE(c.LearnSkill(Bless(), 10));
  // Without the toggle learned, the form sleeps and Bless stands.
  EXPECT_EQ(DerivedStatsFor(c, skills).skill_stats.attack(), 15);

  ASSERT_TRUE(c.LearnSkill(Toggle()));
  EXPECT_EQ(DerivedStatsFor(c, skills).skill_stats.attack(), 15);
  ASSERT_TRUE(c.ToggleSkill(Toggle()));
  EXPECT_EQ(DerivedStatsFor(c, skills).skill_stats.attack(), 100);
}

// The toggle's own grant doesn't depend on it being on: GMS marks such a grant
// "[Passive Effects]", which is permanent once learned.
TEST_F(ToggleTest, WhatTheSwitchItselfGrantsIsPermanent) {
  const SkillCatalog skills = SkillCatalog::Build({{"toggle", Toggle()}});
  CharacterInstance c = MakeCharacter(rng_, 100, 0);
  ASSERT_TRUE(c.LearnSkill(Toggle()));
  EXPECT_EQ(DerivedStatsFor(c, skills).skill_stats.magic_attack(), 50);
  ASSERT_TRUE(c.ToggleSkill(Toggle()));
  EXPECT_EQ(DerivedStatsFor(c, skills).skill_stats.magic_attack(), 50);
}

// Stacking grants pay once per ally (even when the receiver also has it) and
// are not thinned by supersession across allies.
TEST_F(DerivedStatsTest, AStackingGrantIsNotThinnedBySupersession) {
  Skill ensemble;
  ensemble.set_name("Blessed Ensemble");
  ensemble.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(ensemble, JOB_ADVANCEMENT_SWORDMAN);
  ensemble.set_max_level(10);
  ensemble.set_ally_effect_stacks(true);
  ensemble.mutable_ally_base()->set_exp_pct(0.20);
  Skill harmony = ensemble;
  harmony.set_name("Blessed Harmony");
  harmony.set_supersedes_skill_name("Blessed Ensemble");
  const SkillCatalog skills = SkillCatalog::Build({{"ensemble", ensemble},
                                         {"harmony", harmony}});

  CharacterInstance bishop = MakeCharacter(rng_, 100, 0);
  ASSERT_TRUE(bishop.LearnSkill(ensemble, 1));
  ASSERT_TRUE(bishop.LearnSkill(harmony, 1));
  CharacterInstance cleric = MakeCharacter(rng_, 100, 0);
  ASSERT_TRUE(cleric.LearnSkill(ensemble, 1));
  std::vector<CharacterInstance> party;
  party.push_back(std::move(bishop));
  party.push_back(std::move(cleric));

  CharacterInstance third = MakeCharacter(rng_, 100, 0);
  ASSERT_TRUE(third.LearnSkill(ensemble, 1));
  EXPECT_NEAR(DerivedStatsFor(third, skills, {}, party).exp_pct, 0.40, 1e-9);
}

// Two allies with the same buff count as one buff, at the better level.
TEST_F(DerivedStatsTest, TheBetterOfTwoAlliesGrantsStands) {
  Skill bless = Bless();
  const SkillCatalog skills = SkillCatalog::Build({{"bless", bless}});
  std::vector<CharacterInstance> party;
  for (int level : {4, 10}) {
    CharacterInstance cleric = MakeCharacter(rng_, 100, 0);
    ASSERT_TRUE(cleric.LearnSkill(bless, level));
    party.push_back(std::move(cleric));
  }
  CharacterInstance plain = MakeCharacter(rng_, 100, 0);
  EXPECT_EQ(DerivedStatsFor(plain, skills, {}, party).skill_stats.attack(), 15);
}

// Combat Orders reaches the party the same way, and the ally's own level in it
// sets how many levels they give.
TEST_F(DerivedStatsTest, AnAllysCombatOrdersRaisesTheSkillsItReaches) {
  Skill iron_body = IronBody();
  Skill orders = CombatOrders();
  *orders.mutable_ally_base() = orders.base();
  *orders.mutable_ally_per_level() = orders.per_level();
  const SkillCatalog skills = SkillCatalog::Build({{"iron_body", iron_body},
                                         {"combat_orders", orders}});
  CharacterInstance knight = MakeCharacter(rng_, 100, 0);
  ASSERT_TRUE(knight.LearnSkill(orders, 10));
  std::vector<CharacterInstance> party = PartyOf(std::move(knight));

  CharacterInstance plain = MakeCharacter(rng_, 100, 0);
  ASSERT_TRUE(plain.LearnSkill(iron_body, 18));
  EXPECT_EQ(BonusSkillLevels(plain, skills, party), 2);
  EXPECT_EQ(DerivedStatsFor(plain, skills, {}, party).def, 200);

  // A White Knight keeps their own rather than adding the party's.
  CharacterInstance other = MakeCharacter(rng_, 100, 0);
  ASSERT_TRUE(other.LearnSkill(orders, 1));
  EXPECT_EQ(BonusSkillLevels(other, skills, party), 1);
}

// --- potential ---

// Equips a ring with `lines`, all at `rank`, on an item of `item_level`.
void EquipPotentialRing(CharacterInstance& character, int item_level,
                        PotentialRank rank,
                        const std::vector<PotentialLineType>& lines) {
  EquipPrototype ring;
  ring.set_name("Potted Ring");
  // It gets its own slot, so a test can wear a plain stat item alongside it.
  ring.set_equip_slot(EQUIP_SLOT_HAT);
  ring.set_required_level(item_level);
  Equip state;
  Potential* potential = state.mutable_main_potential();
  potential->set_rank(rank);
  for (PotentialLineType type : lines) {
    PotentialLine* line = potential->add_lines();
    line->set_type(type);
    line->set_rank(rank);
  }
  character.PickUp(std::make_unique<EquipInstance>(ring, state));
  character.Equip(character.inventory().size() - 1);
}

TEST(PotentialStatsTest, FlatAndPercentLinesScaleApAndGear) {
  std::mt19937 rng(1);
  CharacterInstance flat_c = MakeStatCharacter(rng, 100, 0, 0, 0);
  EquipPotentialRing(flat_c, 100, POTENTIAL_RANK_RARE,
                     {POTENTIAL_LINE_TYPE_STR, POTENTIAL_LINE_TYPE_ALL_STATS});
  DerivedStats flat = DerivedStatsFor(flat_c, {});
  EXPECT_EQ(flat.skill_stats.str(), 17);
  EXPECT_EQ(flat.skill_stats.dex(), 5);

  CharacterInstance pct_c = MakeStatCharacter(rng, 1000, 0, 0, 0);
  EquipStrRing(pct_c, 100);
  EquipPotentialRing(pct_c, 100, POTENTIAL_RANK_LEGENDARY,
                     {POTENTIAL_LINE_TYPE_STR_PCT});
  EXPECT_EQ(DerivedStatsFor(pct_c, {}).skill_stats.str(), 132);
}

// GMS counts the grant as an added stat, so a %STR line multiplies it.
TEST_F(DerivedStatsTest, PercentStatMultipliesMapleWarriorsGrant) {
  CharacterInstance c = MapleWarriorCharacter(rng_);
  Skill mw = MapleWarrior();
  const SkillCatalog skills = SkillCatalog::Build({{"maple_warrior", mw}});
  ASSERT_TRUE(c.LearnSkill(mw, 30));
  EquipPotentialRing(c, 100, POTENTIAL_RANK_LEGENDARY,
                     {POTENTIAL_LINE_TYPE_STR_PCT});
  DerivedStats stats = DerivedStatsFor(c, skills);
  // 150 from Maple Warrior, then 12% of the 1000 AP and those 150.
  EXPECT_EQ(stats.skill_stats.str(), 150 + 138);
}

// The rule [[final-stats]] relies on: a symbol's stat is final, so a %stat line
// may not multiply it, even though the symbol is worn like other gear.
TEST(PotentialStatsTest, PercentStatSkipsWhatASymbolGrants) {
  std::mt19937 rng(1);
  CharacterInstance c = MakeStatCharacter(rng, 1000, 0, 0, 0);
  EquipPrototype symbol;
  symbol.set_name("Symbol");
  symbol.set_equip_slot(EQUIP_SLOT_SYMBOL_VANISHING_JOURNEY);
  symbol.mutable_arcane_symbol()->set_area_level(200);
  c.PickUp(std::make_unique<EquipInstance>(symbol));
  c.Equip(c.inventory().size() - 1);
  ASSERT_GT(c.symbol_stats().str(), 0);
  EquipPotentialRing(c, 100, POTENTIAL_RANK_LEGENDARY,
                     {POTENTIAL_LINE_TYPE_STR_PCT});
  DerivedStats stats = DerivedStatsFor(c, {});
  EXPECT_EQ(stats.skill_stats.str(), 120);
}

TEST(PotentialStatsTest, AllStatsPercentPaysEveryStat) {
  std::mt19937 rng(1);
  CharacterInstance c = MakeStatCharacter(rng, 1000, 1000, 1000, 1000);
  EquipPotentialRing(c, 100, POTENTIAL_RANK_LEGENDARY,
                     {POTENTIAL_LINE_TYPE_ALL_STATS_PCT});
  DerivedStats stats = DerivedStatsFor(c, {});
  // All Stats % gives one rank lower: 9% at Legendary on a level 100 item.
  EXPECT_EQ(stats.skill_stats.str(), 90);
  EXPECT_EQ(stats.skill_stats.dex(), 90);
  EXPECT_EQ(stats.skill_stats.int_(), 90);
  EXPECT_EQ(stats.skill_stats.luk(), 90);
}

// The two attacks are separate here and nowhere else: a %ATT line on a staff is
// worth nothing, but a skill granting attack_pct still gives both.
TEST(PotentialStatsTest, AttackAndMagicAttackPercentAreSeparate) {
  std::mt19937 rng(1);
  CharacterInstance c = MakeStatCharacter(rng, 0, 0, 0, 0);
  EquipPotentialRing(c, 100, POTENTIAL_RANK_LEGENDARY,
                     {POTENTIAL_LINE_TYPE_ATTACK_PCT});
  DerivedStats stats = DerivedStatsFor(c, {});
  EXPECT_DOUBLE_EQ(stats.attack_pct, 0.12);
  EXPECT_DOUBLE_EQ(stats.magic_attack_pct, 0.0);
}

TEST(PotentialStatsTest, TheDamageLeversLandWhereTheirOwnSourcesDo) {
  std::mt19937 rng(1);
  CharacterInstance c = MakeStatCharacter(rng, 0, 0, 0, 0);
  EquipPotentialRing(
      c, 150, POTENTIAL_RANK_LEGENDARY,
      {POTENTIAL_LINE_TYPE_DAMAGE_PCT, POTENTIAL_LINE_TYPE_BOSS_DAMAGE_40,
       POTENTIAL_LINE_TYPE_CRIT_DAMAGE_PCT,
       POTENTIAL_LINE_TYPE_IGNORE_DEFENSE_35,
       POTENTIAL_LINE_TYPE_IGNORE_DEFENSE_40});
  DerivedStats stats = DerivedStatsFor(c, {});
  EXPECT_DOUBLE_EQ(stats.damage_pct, 0.12);
  EXPECT_DOUBLE_EQ(stats.boss_pct, 0.40);
  EXPECT_DOUBLE_EQ(stats.crit_dmg, 0.08);
  EXPECT_NEAR(stats.ied, 1.0 - 0.65 * 0.60, 1e-9);
}

TEST(PotentialStatsTest, MesoTakesTheWornCapAndDropDoesNot) {
  std::mt19937 rng(1);
  CharacterInstance c = MakeStatCharacter(rng, 0, 0, 0, 0);
  EquipPotentialRing(
      c, 150, POTENTIAL_RANK_LEGENDARY,
      {POTENTIAL_LINE_TYPE_MESO_RATE, POTENTIAL_LINE_TYPE_ITEM_DROP_RATE});
  DerivedStats stats = DerivedStatsFor(c, {});
  EXPECT_DOUBLE_EQ(stats.equip_meso_pct, 0.20);
  EXPECT_DOUBLE_EQ(stats.meso_pct, 0.0);
  EXPECT_DOUBLE_EQ(stats.item_drop_pct, 0.20);
}

// The total a %stat line multiplies is recovered from the finished stats, so
// pricing a potential the character isn't wearing matches the fold. The worn
// potential's share is subtracted first, not multiplied again.
TEST(PotentialStatsTest, StatGrantPricesAPotentialTheCharacterIsNotWearing) {
  std::mt19937 rng(1);
  CharacterInstance c = MakeStatCharacter(rng, 1000, 0, 0, 0);
  EquipPotentialRing(c, 150, POTENTIAL_RANK_UNIQUE,
                     {POTENTIAL_LINE_TYPE_STR_PCT});
  DerivedStats stats = DerivedStatsFor(c, {});
  // 9% of the 1000 AP, and nothing else is worn.
  EXPECT_EQ(stats.potential_stats.str(), 90);
  EXPECT_EQ(PotentialStatGrant(c, stats, c.potential_totals()).str(), 90);

  // A Legendary line on the same item gives 12% of the same 1000, not of 1090.
  PotentialTotals better;
  better.str_pct = 0.12;
  EXPECT_EQ(PotentialStatGrant(c, stats, better).str(), 120);

  // An empty potential removes the whole worn share.
  EXPECT_EQ(PotentialStatGrant(c, stats, PotentialTotals()).str(), 0);

  // Gear not yet worn, such as a flame being priced, joins what it multiplies.
  EquipStats flame;
  flame.set_str(100);
  EXPECT_EQ(PotentialStatGrant(c, stats, better, flame).str(), 132);

  // Final stats (e.g. Hyper Stats) are skipped when pricing a potential.
  CharacterInstance hyper = HyperStatCharacter(rng);
  ASSERT_TRUE(
      hyper.AllocateHyperStat(HYPER_STAT_FIELD_STR, StatPreset::kFirst, 10));
  EquipPotentialRing(hyper, 150, POTENTIAL_RANK_UNIQUE,
                     {POTENTIAL_LINE_TYPE_STR_PCT});
  DerivedStats hstats = DerivedStatsFor(hyper, {});
  ASSERT_GT(hstats.potential_stats.str(), 0);
  EXPECT_EQ(PotentialStatGrant(hyper, hstats, hyper.potential_totals()).str(),
            hstats.potential_stats.str());
}

// A per-9-levels line pays its points once per nine of the wearer's levels,
// so it grows with the character and not the item.
TEST(PotentialStatsTest, PerLevelLinesCountTheWearersLevel) {
  std::mt19937 rng(1);
  CharacterInstance at_200 = MakeCharacter(rng, 200, 0);
  EquipPotentialRing(at_200, 150, POTENTIAL_RANK_LEGENDARY,
                     {POTENTIAL_LINE_TYPE_STR_PER_9_LEVELS,
                      POTENTIAL_LINE_TYPE_STR_PER_9_LEVELS});
  EXPECT_EQ(DerivedStatsFor(at_200, {}).potential_stats.str(), 22 * 2 * 2);

  CharacterInstance at_8 = MakeCharacter(rng, 8, 0);
  EquipPotentialRing(at_8, 150, POTENTIAL_RANK_LEGENDARY,
                     {POTENTIAL_LINE_TYPE_STR_PER_9_LEVELS});
  EXPECT_EQ(DerivedStatsFor(at_8, {}).potential_stats.str(), 0);
}

TEST(PotentialStatsTest, ACooldownLineReachesTheCharacter) {
  std::mt19937 rng(1);
  CharacterInstance c = MakeStatCharacter(rng, 0, 0, 0, 0);
  EquipPotentialRing(
      c, 150, POTENTIAL_RANK_LEGENDARY,
      {POTENTIAL_LINE_TYPE_COOLDOWN_1, POTENTIAL_LINE_TYPE_COOLDOWN_2});
  DerivedStats stats = DerivedStatsFor(c, {});
  EXPECT_DOUBLE_EQ(stats.cooldown_reduction_seconds, 3.0);
}

// Boss damage is worth nothing while farming and normal damage nothing while
// bossing, so each raises its own mode's combat power and not the other's.
// Level 200 with a weapon, so there is something to change.
TEST(CharacterCombatPowerTest, CountsTheModesMonsterOnly) {
  std::mt19937 rng(1);
  Character bare;
  bare.set_level(200);
  bare.set_job(JOB_SWORDMAN);
  bare.set_job_stage(1);
  bare.mutable_allocated_stats()->set_str(400);

  Character spent = bare;
  (*PresetOf(*spent.mutable_hyper_stats(), StatPreset::kFirst)
        .mutable_levels())[HYPER_STAT_FIELD_NORMAL_DAMAGE] = 10;
  (*PresetOf(*spent.mutable_hyper_stats(), StatPreset::kSecond)
        .mutable_levels())[HYPER_STAT_FIELD_BOSS_DAMAGE] = 10;

  CharacterInstance nothing(rng, std::move(bare));
  nothing.set_autoswap_presets(true);
  EquipAttackWeapon(nothing);
  CharacterInstance c(rng, std::move(spent));
  c.set_autoswap_presets(true);
  EquipAttackWeapon(c);

  int64_t baseline = CharacterCombatPower(nothing, {});
  // The same levels on each side, so the two modes come out equal, and both
  // above a character who has spent nothing.
  EXPECT_GT(CharacterCombatPower(c, {}, Activity::kFarming), baseline);
  EXPECT_EQ(CharacterCombatPower(c, {}, Activity::kFarming),
            CharacterCombatPower(c, {}, Activity::kBossing));

  // And boss damage gives nothing under the farming allocation.
  Character misplaced;
  misplaced.set_level(200);
  misplaced.set_job(JOB_SWORDMAN);
  misplaced.set_job_stage(1);
  misplaced.mutable_allocated_stats()->set_str(400);
  (*PresetOf(*misplaced.mutable_hyper_stats(), StatPreset::kFirst)
        .mutable_levels())[HYPER_STAT_FIELD_BOSS_DAMAGE] = 10;
  CharacterInstance boss_only(rng, std::move(misplaced));
  boss_only.set_autoswap_presets(true);
  EquipAttackWeapon(boss_only);
  EXPECT_EQ(CharacterCombatPower(boss_only, {}, Activity::kFarming), baseline);
}

// A caller may choose the gear preset, which is needed to price a piece against
// a preset no activity uses. Everything follows that choice (stats, potentials
// and the weapon in hand) rather than some of it reading the activity's preset.
TEST(CharacterCombatPowerTest, ReadsTheGearPresetTheCallerNames) {
  std::mt19937 rng(1);
  Character proto;
  proto.set_level(200);
  proto.set_job(JOB_SWORDMAN);
  proto.set_job_stage(1);
  proto.mutable_allocated_stats()->set_str(400);
  CharacterInstance c(rng, std::move(proto));
  c.set_autoswap_presets(true);
  EquipAttackWeapon(c);

  EquipPrototype hat;
  hat.set_name("Drop Hat");
  hat.set_equip_slot(EQUIP_SLOT_HAT);
  hat.mutable_base_stats()->set_str(500);
  c.PickUp(std::make_unique<EquipInstance>(hat));
  ASSERT_TRUE(c.Equip(c.inventory().size() - 1, kDropPreset));

  const int64_t farming = CharacterCombatPower(c, {}, Activity::kFarming);
  EXPECT_EQ(CharacterCombatPower(c, {}, Activity::kFarming, StatPreset::kFirst),
            farming)
      << "naming the preset the activity already names changes nothing";
  EXPECT_GT(CharacterCombatPower(c, {}, Activity::kFarming, kDropPreset),
            farming)
      << "the drop preset wears a hat no activity would have reached";
}

// GMS's Combat Power counts Blessing of the Fairy and no other skill.
TEST(GmsCharacterOffenseTest, CountsOnlyBlessingOfTheFairy) {
  std::mt19937 rng(1);
  Character proto;
  proto.set_level(200);
  proto.set_job(JOB_SWORDMAN);
  proto.set_job_stage(1);
  proto.mutable_allocated_stats()->set_str(400);
  (*proto.mutable_skill_levels())["Physical Training"] = 5;
  CharacterInstance c(rng, std::move(proto));
  EquipAttackWeapon(c);

  Skill fairy;
  fairy.set_name("Blessing of the Fairy");
  fairy.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(fairy, JOB_ADVANCEMENT_BEGINNER);
  fairy.set_account_levels_per_level(10);
  fairy.mutable_base()->set_attack(1);
  fairy.mutable_per_level()->set_attack(1);
  const SkillCatalog skills = SkillCatalog::Build({
      {"blessing_of_the_fairy", fairy},
      {"physical_training", PhysicalTraining()}});

  const OffenseStats ours = CharacterOffense(c, skills);
  const OffenseStats gms = GmsCharacterOffense(c, skills);
  EXPECT_EQ(ours.primary - gms.primary, 30) << "Physical Training's STR";
  EXPECT_EQ(gms.attack, 100) << "the weapon's 80 and the blessing's 20";
  EXPECT_EQ(gms.attack, ours.attack);
}

// GMS's Combat Power counts no familiar, summoned or not.
TEST(GmsCharacterOffenseTest, CountsNoFamiliar) {
  std::mt19937 rng(1);
  Character proto;
  proto.set_level(200);
  proto.set_job(JOB_SWORDMAN);
  proto.set_job_stage(1);
  proto.mutable_allocated_stats()->set_str(400);
  CharacterInstance c(rng, std::move(proto));
  EquipAttackWeapon(c);
  const OffenseStats without = GmsCharacterOffense(c, {});

  FamiliarBook book;
  *book.add_familiars() = FamiliarWith(
      "Snail", 4, {FAMILIAR_LINE_TYPE_STR_PCT, FAMILIAR_LINE_TYPE_ATTACK_PCT});
  c.set_familiars(book);
  ASSERT_GT(CharacterOffense(c, {}).primary, without.primary);
  const OffenseStats with = GmsCharacterOffense(c, {});
  EXPECT_EQ(with.primary, without.primary);
  EXPECT_EQ(with.attack, without.attack);
}

// GMS's Combat Power counts no consumable buff, whether rented or owned, while
// CharacterCombatPower keeps counting it for the character's own bossing sheet.
TEST(GmsCharacterOffenseTest, CountsNoConsumableRentedOrOwned) {
  std::mt19937 rng(1);
  Character proto;
  proto.set_level(240);
  proto.set_job(JOB_SWORDMAN);
  proto.set_job_stage(1);
  proto.mutable_allocated_stats()->set_str(500);
  proto.set_meso(100'000'000'000);
  CharacterInstance c(rng, std::move(proto));
  c.set_account_max_level(240);
  EquipAttackWeapon(c);
  const OffenseStats boss_before =
      GmsCharacterOffense(c, {}, Activity::kBossing);
  const int64_t gms_boss_before =
      GmsCharacterCombatPower(c, {}, Activity::kBossing);
  const int64_t gms_farm_before =
      GmsCharacterCombatPower(c, {}, Activity::kFarming);
  const int64_t own_boss_before =
      CharacterCombatPower(c, {}, Activity::kBossing);

  for (ConsumableType type :
       {CONSUMABLE_TYPE_WEALTH_ACQUISITION_POTION,
        CONSUMABLE_TYPE_EXTREME_GREEN_POTION, CONSUMABLE_TYPE_WILD_TOTEM,
        CONSUMABLE_TYPE_OTHER_CONSUMABLES, CONSUMABLE_TYPE_FRENZY_TOTEM}) {
    ASSERT_TRUE(c.ToggleConsumable(type));
  }
  ASSERT_GT(CharacterCombatPower(c, {}, Activity::kBossing), own_boss_before);
  const OffenseStats boss_rented =
      GmsCharacterOffense(c, {}, Activity::kBossing);
  EXPECT_EQ(boss_rented.primary, boss_before.primary);
  EXPECT_EQ(boss_rented.attack, boss_before.attack);
  EXPECT_DOUBLE_EQ(boss_rented.boss_pct, boss_before.boss_pct);
  EXPECT_DOUBLE_EQ(boss_rented.crit_dmg, boss_before.crit_dmg);
  EXPECT_EQ(GmsCharacterCombatPower(c, {}, Activity::kBossing),
            gms_boss_before);
  EXPECT_EQ(GmsCharacterCombatPower(c, {}, Activity::kFarming),
            gms_farm_before);

  ASSERT_TRUE(c.BuyConsumable(CONSUMABLE_TYPE_OTHER_CONSUMABLES));
  ASSERT_TRUE(c.BuyConsumable(CONSUMABLE_TYPE_EXTREME_GREEN_POTION));
  EXPECT_EQ(GmsCharacterCombatPower(c, {}, Activity::kBossing),
            gms_boss_before);
}

// Every weapon is priced as the bow of its level: base, stars and flame scale
// by the bow's base over the weapon's, and a magician's Magic ATT does too.
TEST(GmsCharacterOffenseTest, PricesTheWeaponAsItsBow) {
  std::mt19937 rng(1);
  auto wearing = [&rng](Job job, const EquipPrototype& weapon) {
    Character proto;
    proto.set_level(200);
    proto.set_job(job);
    proto.set_job_stage(1);
    CharacterInstance c(rng, std::move(proto));
    c.PickUp(std::make_unique<EquipInstance>(weapon));
    c.Equip(c.inventory().size() - 1);
    return c;
  };
  EquipPrototype spear;
  spear.set_name("Spear");
  spear.set_equip_type(EQUIP_TYPE_SPEAR);
  spear.set_equip_slot(EQUIP_SLOT_PRIMARY_WEAPON);
  spear.mutable_base_stats()->set_attack(171);
  spear.set_bow_attack(160);
  EXPECT_EQ(GmsCharacterOffense(wearing(JOB_SWORDMAN, spear), {}).attack, 160);
  EXPECT_EQ(CharacterOffense(wearing(JOB_SWORDMAN, spear), {}).attack, 171);

  EquipPrototype staff;
  staff.set_name("Staff");
  staff.set_equip_type(EQUIP_TYPE_STAFF);
  staff.set_equip_slot(EQUIP_SLOT_PRIMARY_WEAPON);
  staff.mutable_base_stats()->set_magic_attack(151);
  staff.set_bow_attack(192);
  EXPECT_EQ(GmsCharacterOffense(wearing(JOB_MAGICIAN, staff), {}).attack, 192);

  spear.clear_bow_attack();
  EXPECT_EQ(GmsCharacterOffense(wearing(JOB_SWORDMAN, spear), {}).attack, 171)
      << "a weapon with no bow keeps its own attack";
}

// A job whose weapon mastery names several weapons is scaled by the constant of
// the one it wears over the best of them.
TEST(GmsCharacterOffenseTest, ScalesByTheBestWeaponTheMasteryNames) {
  std::mt19937 rng(1);
  Skill mastery = WeaponMastery();
  mastery.clear_placement();
  PlaceIn(mastery, JOB_ADVANCEMENT_FIGHTER);
  mastery.add_required_equip_type(EQUIP_TYPE_ONE_HANDED_SWORD);
  mastery.add_required_equip_type(EQUIP_TYPE_TWO_HANDED_SWORD);
  const SkillCatalog skills = SkillCatalog::Build({{"weapon_mastery", mastery}});
  auto wearing = [&](EquipType type) {
    Character proto;
    proto.set_level(200);
    proto.set_job(JOB_FIGHTER);
    proto.set_job_stage(2);
    CharacterInstance c(rng, std::move(proto));
    EquipPrototype weapon;
    weapon.set_name("Sword");
    weapon.set_equip_type(type);
    weapon.set_equip_slot(EQUIP_SLOT_PRIMARY_WEAPON);
    c.PickUp(std::make_unique<EquipInstance>(weapon));
    c.Equip(c.inventory().size() - 1);
    return GmsCharacterOffense(c, skills).weapon_constant;
  };
  EXPECT_DOUBLE_EQ(wearing(EQUIP_TYPE_ONE_HANDED_SWORD), 1.34 / 1.44);
  EXPECT_DOUBLE_EQ(wearing(EQUIP_TYPE_TWO_HANDED_SWORD), 1.0);
}

// --- Legion ---

// Puts `heroes` level-250 Heroes on the account beside `c` and opens the
// Legion, so `c` has 5 points per Hero to spend.
void JoinLegion(CharacterInstance& c, int heroes) {
  c.set_account_max_level(kLegionLevel);
  c.set_legion_roster(
      std::vector<LegionMember>(heroes, LegionMember{JOB_HERO, 250}));
}

// Spends `points` on `stat` in `slot` and hands the allocation to `c`.
void SpendLegion(CharacterInstance& c, StatPreset slot, LegionStat stat,
                 int points) {
  Legion legion = c.legion();
  ASSERT_EQ(SpendLegionPoints(legion, slot, stat, points, c.legion_summary()),
            points);
  c.set_legion(legion);
}

// Points buy stats scaled by %stat; job effects are final; locked below
// kLegionLevel.
TEST(LegionStatsTest, PointsAreLiftedByPercentStatAndJobEffectsAreNot) {
  std::mt19937 rng(1);
  CharacterInstance c = MakeStatCharacter(rng, 1000, 0, 0, 0);
  JoinLegion(c, 3);
  SpendLegion(c, StatPreset::kFirst, LEGION_STAT_STR, 15);
  c.set_account_max_level(kLegionLevel - 1);
  EXPECT_EQ(DerivedStatsFor(c, {}).skill_stats.str(), 0);

  c.set_account_max_level(kLegionLevel);
  EquipPotentialRing(c, 100, POTENTIAL_RANK_LEGENDARY,
                     {POTENTIAL_LINE_TYPE_STR_PCT});
  DerivedStats stats = DerivedStatsFor(c, {});
  // 75 from points; 12% of 1075; three SSS Heroes' 300 untouched.
  EXPECT_EQ(stats.skill_stats.str(), 75 + 129 + 300);
}

// Each stat lands where its lever is read, at GMS's per-square value.
TEST(LegionStatsTest, EveryStatLandsOnItsLever) {
  std::mt19937 rng(1);
  CharacterInstance c = MakeCharacter(rng, 200, 0);
  JoinLegion(c, 50);
  const DerivedStats before = DerivedStatsFor(c, {});
  for (int i = LegionStat_MIN + 1; i <= LegionStat_MAX; ++i) {
    SpendLegion(c, StatPreset::kFirst, static_cast<LegionStat>(i), 10);
  }
  const DerivedStats after = DerivedStatsFor(c, {});
  EXPECT_EQ(after.skill_stats.str() - before.skill_stats.str(), 50);
  EXPECT_EQ(after.skill_stats.dex() - before.skill_stats.dex(), 50);
  EXPECT_EQ(after.skill_stats.int_() - before.skill_stats.int_(), 50);
  EXPECT_EQ(after.skill_stats.luk() - before.skill_stats.luk(), 50);
  EXPECT_EQ(after.max_hp - before.max_hp, 2500);
  EXPECT_EQ(after.max_mp - before.max_mp, 2500);
  EXPECT_EQ(after.skill_stats.attack() - before.skill_stats.attack(), 10);
  EXPECT_EQ(
      after.skill_stats.magic_attack() - before.skill_stats.magic_attack(), 10);
  EXPECT_DOUBLE_EQ(after.status_resistance - before.status_resistance, 10.0);
  EXPECT_NEAR(after.exp_pct - before.exp_pct, 0.025, 1e-9);
  EXPECT_NEAR(after.crit_rate - before.crit_rate, 0.10, 1e-9);
  EXPECT_NEAR(after.boss_pct - before.boss_pct, 0.10, 1e-9);
  EXPECT_NEAR(after.normal_pct - before.normal_pct, 0.10, 1e-9);
  EXPECT_NEAR(after.buff_duration_pct - before.buff_duration_pct, 0.10, 1e-9);
  EXPECT_NEAR(after.ied, CombineIgnoredDefense(before.ied, 0.10), 1e-9);
  EXPECT_NEAR(after.crit_dmg - before.crit_dmg, 0.05, 1e-9);
}

// Boss and Farm swap with the activity; with the autoswap off, the selected
// preset answers for both.
TEST(LegionStatsTest, ThePresetFollowsTheAutoswap) {
  std::mt19937 rng(1);
  CharacterInstance c = MakeCharacter(rng, 200, 0);
  JoinLegion(c, 50);
  SpendLegion(c, AutoswapSlotFor(Activity::kBossing), LEGION_STAT_BOSS_DAMAGE,
              40);
  SpendLegion(c, StatPreset::kThird, LEGION_STAT_NORMAL_DAMAGE, 40);
  const double farm_boss =
      DerivedStatsFor(c, {}, {}, {}, Activity::kFarming).boss_pct;

  c.set_autoswap_presets(true);
  EXPECT_NEAR(
      DerivedStatsFor(c, {}, {}, {}, Activity::kBossing).boss_pct - farm_boss,
      0.40, 1e-9);
  EXPECT_DOUBLE_EQ(DerivedStatsFor(c, {}, {}, {}, Activity::kFarming).boss_pct,
                   farm_boss);

  c.set_autoswap_presets(false);
  Legion legion = c.legion();
  legion.set_slot_in_use(IndexOf(StatPreset::kThird));
  c.set_legion(legion);
  const DerivedStats third = DerivedStatsFor(c, {}, {}, {}, Activity::kBossing);
  EXPECT_DOUBLE_EQ(third.boss_pct, farm_boss);
  EXPECT_NEAR(third.normal_pct -
                  DerivedStatsFor(c, {}, {}, {}, Activity::kFarming).normal_pct,
              0.0, 1e-9);
  EXPECT_GT(third.normal_pct, 0.39);
}

// The character in play counts at their own level, which moves mid-session.
TEST(LegionStatsTest, ThePlayedCharacterCountsAtTheirOwnLevel) {
  std::mt19937 rng(1);
  Character proto;
  proto.set_level(250);
  proto.set_job(JOB_BOW_MASTER);
  CharacterInstance c(rng, std::move(proto));
  JoinLegion(c, 1);
  const LegionSummary summary = c.legion_summary();
  EXPECT_EQ(summary.legion_level, 500);
  EXPECT_EQ(summary.points, 10);
  EXPECT_EQ(summary.job_effects.dex, 100);
  EXPECT_EQ(summary.job_effects.str, 100);
}

TEST(OffenseBasisTest, MatchesCharacterOffenseAcrossMutations) {
  std::mt19937 rng(7);
  Character proto;
  proto.set_level(260);
  proto.set_job(JOB_HERO);
  proto.set_job_stage(6);
  proto.mutable_allocated_stats()->set_str(1000);
  proto.mutable_allocated_stats()->set_dex(200);
  (*proto.mutable_sp_by_stage())[4] = 100;
  CharacterInstance c(rng, std::move(proto));
  c.set_autoswap_presets(true);
  JoinLegion(c, 42);

  EquipPrototype weapon;
  weapon.set_name("Sword");
  weapon.set_equip_slot(EQUIP_SLOT_PRIMARY_WEAPON);
  weapon.set_equip_type(EQUIP_TYPE_TWO_HANDED_SWORD);
  weapon.set_required_level(200);
  weapon.mutable_base_stats()->set_attack(300);
  weapon.mutable_base_stats()->set_boss_damage(30);
  weapon.mutable_base_stats()->set_ignore_enemy_defense(20);
  Equip weapon_state;
  Potential* main_pot = weapon_state.mutable_main_potential();
  main_pot->set_rank(POTENTIAL_RANK_LEGENDARY);
  for (PotentialLineType t : {POTENTIAL_LINE_TYPE_BOSS_DAMAGE_40,
                              POTENTIAL_LINE_TYPE_ATTACK_PCT,
                              POTENTIAL_LINE_TYPE_STR_PCT}) {
    PotentialLine* line = main_pot->add_lines();
    line->set_type(t);
    line->set_rank(POTENTIAL_RANK_LEGENDARY);
  }
  c.PickUp(std::make_unique<EquipInstance>(weapon, weapon_state));
  ASSERT_TRUE(c.Equip(0));

  FamiliarBook book;
  Familiar* fam = book.add_familiars();
  fam->set_name("Snail");
  fam->set_level(4);
  for (FamiliarLineType t : {FAMILIAR_LINE_TYPE_BOSS_DAMAGE_40,
                             FAMILIAR_LINE_TYPE_IGNORE_DEFENSE_40}) {
    FamiliarLine* line = fam->add_lines();
    line->set_type(t);
    line->set_rank(POTENTIAL_RANK_LEGENDARY);
  }
  c.set_familiars(book);

  Skill passive;
  passive.set_name("Passive Mastery");
  passive.set_kind(SKILL_KIND_PASSIVE);
  PlaceIn(passive, JOB_ADVANCEMENT_HERO);
  passive.set_max_level(30);
  passive.mutable_base()->set_mastery(0.70);
  passive.mutable_base()->set_final_dmg_pct(0.25);
  passive.mutable_base()->set_ap_stat_pct(0.15);
  passive.mutable_base()->set_crit_dmg_per_crit_rate(0.10);
  passive.set_combo_orbs(5);
  passive.mutable_base()->set_attack_per_combo_orb(2);
  const SkillCatalog skills = SkillCatalog::Build({{"passive", passive}});
  ASSERT_TRUE(c.LearnSkill(passive, 10));

  auto expect_same = [&](const OffenseBasis& basis) {
    const OffenseStats fast = basis.Offense();
    const DerivedStats derived =
        DerivedStatsFor(c, skills, {}, {}, Activity::kBossing);
    const OffenseStats ref = OffenseStatsFor(
        c.proto().job(), c.proto().level(), c.proto().allocated_stats(),
        TotalEquipStats(c, derived), c.weapon_type(derived.gear), nullptr, 0,
        PassiveOffenseFor(derived, nullptr));
    EXPECT_EQ(fast.primary, ref.primary);
    EXPECT_EQ(fast.secondary, ref.secondary);
    EXPECT_EQ(fast.attack, ref.attack);
    EXPECT_DOUBLE_EQ(fast.mastery, ref.mastery);
    EXPECT_DOUBLE_EQ(fast.damage_pct, ref.damage_pct);
    EXPECT_DOUBLE_EQ(fast.boss_pct, ref.boss_pct);
    EXPECT_DOUBLE_EQ(fast.normal_pct, ref.normal_pct);
    EXPECT_DOUBLE_EQ(fast.crit_rate, ref.crit_rate);
    EXPECT_DOUBLE_EQ(fast.crit_dmg, ref.crit_dmg);
    EXPECT_DOUBLE_EQ(fast.final_dmg_pct, ref.final_dmg_pct);
    EXPECT_DOUBLE_EQ(fast.ied, ref.ied);
    EXPECT_DOUBLE_EQ(fast.ier, ref.ier);
    EXPECT_DOUBLE_EQ(fast.weapon_constant, ref.weapon_constant);
  };

  OffenseBasis basis(c, skills, Activity::kBossing);
  expect_same(basis);

  const StatPreset boss_slot = AutoswapSlotFor(Activity::kBossing);
  SpendLegion(c, boss_slot, LEGION_STAT_STR, 15);
  SpendLegion(c, boss_slot, LEGION_STAT_IED, 20);
  SpendLegion(c, boss_slot, LEGION_STAT_CRIT_DAMAGE, 20);
  expect_same(basis);

  ASSERT_TRUE(c.AllocateHyperStat(HYPER_STAT_FIELD_BOSS_DAMAGE, boss_slot, 5));
  ASSERT_TRUE(c.AllocateHyperStat(HYPER_STAT_FIELD_IED, boss_slot, 5));
  expect_same(basis);

  AbilityPreset ab;
  ab.set_rank(ABILITY_RANK_LEGENDARY);
  AbilityLine* l0 = ab.add_lines();
  l0->set_type(ABILITY_LINE_TYPE_BOSS_DAMAGE);
  l0->set_rank(ABILITY_RANK_LEGENDARY);
  AbilityLine* l1 = ab.add_lines();
  l1->set_type(ABILITY_LINE_TYPE_CRIT_RATE);
  l1->set_rank(ABILITY_RANK_EPIC);
  AbilityLine* l2 = ab.add_lines();
  l2->set_type(ABILITY_LINE_TYPE_ATTACK);
  l2->set_rank(ABILITY_RANK_EPIC);
  c.SetAbility(ab, boss_slot);
  expect_same(basis);

  Soul soul;
  soul.set_boss("Wall");
  soul.set_tier(SOUL_TIER_SS);
  soul.set_line(SOUL_LINE_BOSS_DAMAGE);
  ASSERT_TRUE(c.TakeSoul(EQUIP_SLOT_PRIMARY_WEAPON, soul));
  expect_same(basis);
}

TEST(SkillCatalogStatsTest, RealDataCatalogMatchesAcrossJobsAndAllies) {
  const std::map<std::string, Skill>& raw_skills = TestData<Skill>("skills");
  const SkillCatalog catalog = SkillCatalog::Build(raw_skills);

  std::mt19937 rng(17);
  auto make_job = [&](Job job, int stage, int level, EquipType weapon_type) {
    Character proto;
    proto.set_name(Job_Name(job));
    proto.set_level(level);
    proto.set_job(job);
    proto.set_job_stage(stage);
    proto.mutable_allocated_stats()->set_str(1000);
    proto.mutable_allocated_stats()->set_dex(1000);
    proto.mutable_allocated_stats()->set_int_(1000);
    proto.mutable_allocated_stats()->set_luk(1000);
    for (const std::pair<const std::string, Skill>& entry : raw_skills) {
      const Skill& s = entry.second;
      if (s.replaces_skill_name().empty() && s.hexa_core().empty() &&
          !s.name().empty()) {
        (*proto.mutable_skill_levels())[s.name()] = SkillMaxLevel(s);
      }
    }
    CharacterInstance c(rng, std::move(proto));
    c.set_account_max_level(280);
    EquipPrototype weapon;
    weapon.set_name("Test Weapon");
    weapon.set_equip_slot(EQUIP_SLOT_PRIMARY_WEAPON);
    weapon.set_equip_type(weapon_type);
    weapon.mutable_base_stats()->set_attack(300);
    weapon.mutable_base_stats()->set_magic_attack(300);
    c.PickUp(std::make_unique<EquipInstance>(weapon));
    c.Equip(0);
    return c;
  };

  CharacterInstance bishop = make_job(JOB_BISHOP, 6, 280, EQUIP_TYPE_STAFF);
  std::vector<CharacterInstance> allies;
  allies.push_back(std::move(bishop));

  const std::pair<Job, EquipType> cases[] = {
      {JOB_BEGINNER, EQUIP_TYPE_ONE_HANDED_SWORD},
      {JOB_HERO, EQUIP_TYPE_TWO_HANDED_SWORD},
      {JOB_BOW_MASTER, EQUIP_TYPE_BOW},
      {JOB_NIGHT_LORD, EQUIP_TYPE_CLAW},
      {JOB_SHADOWER, EQUIP_TYPE_DAGGER},
  };
  for (const auto& [job, weapon] : cases) {
    CharacterInstance c =
        make_job(job, job == JOB_BEGINNER ? 0 : 6, 280, weapon);
    const std::vector<const Skill*> buffs =
        BuffSkillsFor(c, catalog, Activity::kBossing);
    std::vector<BuffUp> up;
    for (const Skill* s : buffs) {
      up.push_back(BuffUp{s});
    }
    const DerivedStats direct =
        DerivedStatsFor(c, catalog, up, allies, Activity::kBossing);
    const DerivedBasis basis(c, catalog, allies, Activity::kBossing);
    const DerivedStats via_basis = basis.With(up);
    EXPECT_EQ(direct.max_hp, via_basis.max_hp);
    EXPECT_DOUBLE_EQ(direct.damage_pct, via_basis.damage_pct);
    EXPECT_DOUBLE_EQ(direct.final_dmg_pct, via_basis.final_dmg_pct);
    EXPECT_DOUBLE_EQ(direct.ied, via_basis.ied);
    EXPECT_EQ(direct.skill_bonus.size(), via_basis.skill_bonus.size());

    const OffenseBasis ob(c, catalog, Activity::kBossing);
    const OffenseStats fast = ob.Offense();
    const OffenseStats direct_off =
        CharacterOffense(c, catalog, Activity::kBossing);
    EXPECT_EQ(fast.primary, direct_off.primary);
    EXPECT_EQ(fast.attack, direct_off.attack);
    EXPECT_DOUBLE_EQ(fast.final_dmg_pct, direct_off.final_dmg_pct);
    EXPECT_DOUBLE_EQ(fast.ied, direct_off.ied);
    EXPECT_GT(GmsCharacterCombatPower(c, catalog, Activity::kBossing), 0);
    EXPECT_GE(OwnedArcaneForce(c, catalog, Activity::kBossing), 0);
  }
}

}  // namespace
}  // namespace ms
