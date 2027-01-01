#include "src/frontend/screens/inspect/skill_inspect_panel.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <vector>

#include "ftxui/dom/elements.hpp"
#include "src/character/matrix/v_matrix.h"
#include "src/character/skill_placement.h"
#include "src/frontend/testing/panel_test_base.h"
#include "src/frontend/widgets/text/colors.h"
#include "src/protos/equip.pb.h"
#include "src/protos/skill.pb.h"
#include "src/testing/data_files.h"
#include "src/testing/prototypes.h"

namespace ms {
namespace {

// The position of a card row reading `label` then `value`, whatever gap the
// card's columns put between them, or npos. Tests check what a row says; how
// wide the label column came out is up to the card.
size_t RowIn(const std::string& rendered, const std::string& label,
             const std::string& value) {
  for (size_t at = rendered.find(label); at != std::string::npos;
       at = rendered.find(label, at + 1)) {
    size_t after = at + label.size();
    size_t gap = rendered.find_first_not_of(' ', after);
    if (gap != std::string::npos && gap > after &&
        rendered.compare(gap, value.size(), value) == 0) {
      return at;
    }
  }
  return std::string::npos;
}

class SkillInspectPanelTest : public PanelTest {
 protected:
  std::string RenderAt(const Skill& skill, int level, int bonus = 0) {
    SkillInspectPanel panel;
    panel.SetSkill(&skill, level, bonus);
    return RenderElement(panel.Render());
  }

  // A rendered panel split into rows, so a test can check what is above what,
  // not only what is on screen.
  static std::vector<std::string> Lines(const std::string& rendered) {
    std::vector<std::string> lines;
    size_t start = 0;
    while (start <= rendered.size()) {
      size_t end = rendered.find('\n', start);
      if (end == std::string::npos) {
        end = rendered.size();
      }
      lines.push_back(rendered.substr(start, end - start));
      start = end + 1;
    }
    return lines;
  }
};

// Lucky Seven: three strikes of 72% + 2% per level, five enemies, claw only.
Skill MakeLuckySeven() {
  Skill skill;
  skill.set_name("Lucky Seven");
  skill.set_kind(SKILL_KIND_ATTACK);
  PlaceIn(skill, JOB_ADVANCEMENT_ROGUE);
  skill.set_max_level(20);
  skill.set_description("Throw 7 lucky throwing stars.");
  skill.set_lines(3);
  skill.set_max_enemies(5);
  skill.add_required_equip_type(EQUIP_TYPE_CLAW);
  skill.mutable_base()->set_skill_pct(0.72);
  skill.mutable_per_level()->set_skill_pct(0.02);
  return skill;
}

// An ordinary attack's delay depends on the weapon's speed stage, so one number
// would be wrong for half the weapons; the page leaves it off.
TEST_F(SkillInspectPanelTest, KeepsWhatTheWeaponMovesOffThePage) {
  Skill skill = MakeLuckySeven();
  skill.set_base_delay_ms(660);
  skill.set_hits_per_attack_count(7);
  AutoMode* mode = skill.add_auto_mode();
  mode->set_label("Turret");
  mode->set_cast_interval_seconds(0.21);
  mode->set_max_enemies(4);
  std::string rendered = RenderAt(skill, 1);
  EXPECT_EQ(rendered.find("0.66"), std::string::npos);
  EXPECT_EQ(rendered.find("Counts As"), std::string::npos);
  // The turret's own rate is shown, since nothing the player holds changes it.
  EXPECT_NE(RowIn(rendered, "Turret", "4 enemies every 0.21s"),
            std::string::npos);
}

// The press's own delay would read as the pace of a hold that pulses faster.
TEST_F(SkillInspectPanelTest, AFuryHoldStatesItsPulseAndNotItsPress) {
  Skill skill = MakeLuckySeven();
  skill.set_base_delay_ms(1110);
  skill.set_fixed_delay(true);
  skill.mutable_channel()->set_pulse_interval_ms(360);
  skill.mutable_fury()->set_cost(2);
  std::string rendered = RenderAt(skill, 1);
  EXPECT_EQ(rendered.find("1.11"), std::string::npos);
  EXPECT_NE(rendered.find("0.36"), std::string::npos);
}

// A non-damage grant to another skill uses the damage boost's sentence, one row
// per named skill. Several get a heading instead of repeating "Boosts".
TEST_F(SkillInspectPanelTest, StatesTheStrikesAndReachItHandsAnotherSkill) {
  Skill vessel = IronBody();
  vessel.set_max_level(10);
  SkillBoost* charge = vessel.add_boost();
  charge->set_skill_name("Divine Charge");
  charge->set_lines(1);
  charge->set_max_enemies(1);
  charge->set_max_enemies_per_level(0.2);
  SkillBoost* blast = vessel.add_boost();
  blast->set_skill_name("Blast");
  blast->set_lines(1);

  std::string rendered = RenderAt(vessel, 10);
  EXPECT_NE(rendered.find("Boosts"), std::string::npos);
  EXPECT_NE(RowIn(rendered, "Divine Charge", "+1 Strike, +2 Enemies"),
            std::string::npos);
  EXPECT_NE(RowIn(rendered, "Blast", "+1 Strike"), std::string::npos);
  // One named skill needs no heading and says so on its own row.
  Skill alone = vessel;
  alone.mutable_boost()->DeleteSubrange(1, 1);
  EXPECT_NE(RowIn(RenderAt(alone, 10), "Boosts Divine Charge",
                  "+1 Strike, +2 Enemies"),
            std::string::npos);
  // Except for a boost node, whose card is only boosts and needs the columns
  // the word would take.
  Skill single_node = alone;
  single_node.set_v_node(V_NODE_KIND_BOOST);
  std::string node_alone = RenderAt(single_node, 10);
  EXPECT_EQ(node_alone.find("Boosts Divine Charge"), std::string::npos);
  EXPECT_NE(RowIn(node_alone, "Divine Charge", "+1 Strike, +2 Enemies"),
            std::string::npos);
  // The reach increases with level; the strike doesn't.
  EXPECT_NE(RenderAt(vessel, 1).find("+1 Strike, +1 Enemy"), std::string::npos);
  // A skill granting neither writes no row.
  EXPECT_EQ(RenderAt(IronBody(), 1).find("Boosts Divine Charge"),
            std::string::npos);
  // A grant for the empowered form only gets the form's own row: the Paladin's
  // Blast node improves Blast and Divine Brand separately.
  Skill node = IronBody();
  node.set_max_level(60);
  SkillBoost* swing = node.add_boost();
  swing->set_skill_name("Blast");
  swing->set_max_enemies(1);
  SkillBoost* brand = node.add_boost();
  brand->set_skill_name("Blast");
  brand->set_reach(BOOST_REACH_EMPOWERED);
  brand->mutable_effect()->set_crit_rate(0.05);
  std::string split = RenderAt(node, 60);
  EXPECT_NE(RowIn(split, "Blast", "+1 Enemy"), std::string::npos);
  EXPECT_NE(RowIn(split, "Empowered Blast", "+5% Critical Rate"),
            std::string::npos);
}

// The scroll bar's column is part of the card, so a section rule crosses it.
// Stopping at the text's edge would leave a notch a column short of the border.
TEST_F(SkillInspectPanelTest, ASectionRuleReachesTheBorder) {
  Skill skill = IronBody();
  SkillInspectPanel panel;
  panel.SetSkill(&skill, 5, 0);
  ftxui::Element card = panel.Render();
  // Drawn at the card's own width rather than the test screen's, since a window
  // stretched to fill the screen stretches its rules too, hiding the gap this
  // test looks for.
  ftxui::Screen screen = ftxui::Screen::Create(ftxui::Dimension::Fit(card));
  ftxui::Render(screen, card);
  // Read from the pixel grid rather than ToString, which includes the card's
  // colour escapes and makes every line a different length in bytes.
  int rules = 0;
  for (int y = 0; y < screen.dimy(); ++y) {
    if (screen.PixelAt(0, y).character != "\u251c") {
      continue;
    }
    ++rules;
    EXPECT_EQ(screen.PixelAt(screen.dimx() - 2, y).character, "\u2500")
        << "row " << y << " stops short of the border";
    EXPECT_EQ(screen.PixelAt(screen.dimx() - 1, y).character, "\u2524");
  }
  EXPECT_GT(rules, 0) << "the card rules off its sections";
}

// The width the card lays out in, borders included.
int CardColumns(const Skill& skill, int level) {
  SkillInspectPanel panel;
  panel.SetSkill(&skill, level, 0);
  ftxui::Element card = panel.Render();
  card->ComputeRequirement();
  return card->requirement().min_x;
}

// The card is as wide as the skill needs and no wider. A skill with little to
// say still gets the width GMS's sentences need, and a value too long for that
// widens the card instead of wrapping inside it.
TEST_F(SkillInspectPanelTest, TheCardIsAsWideAsTheSkillNeeds) {
  Skill skill = IronBody();
  int floor = CardColumns(skill, 5);
  EXPECT_EQ(floor, 61) << "the floor a description reads at, plus the border "
                          "and the scroll bar's column";

  skill.add_required_equip_type(EQUIP_TYPE_ONE_HANDED_SWORD);
  skill.add_required_equip_type(EQUIP_TYPE_TWO_HANDED_AXE);
  skill.add_required_equip_type(EQUIP_TYPE_SPEAR);
  EXPECT_GT(CardColumns(skill, 5), floor);
  EXPECT_NE(RowIn(RenderAt(skill, 5), "Required Weapon",
                  "One-Handed Sword / Two-Handed Axe / Spear"),
            std::string::npos);
}

// Two long weapon names widen the card where it has room, and otherwise wrap
// between entries, since a requirement cut mid-weapon names the wrong one.
TEST_F(SkillInspectPanelTest, ALongWeaponListIsSeatedOrWrappedWhole) {
  Skill skill = IronBody();
  skill.add_required_equip_type(EQUIP_TYPE_ONE_HANDED_SWORD);
  skill.add_required_equip_type(EQUIP_TYPE_TWO_HANDED_AXE);
  EXPECT_NE(RowIn(RenderAt(skill, 5), "Required Weapon",
                  "One-Handed Sword / Two-Handed Axe"),
            std::string::npos);

  SkillInspectPanel panel;
  panel.SetSkill(&skill, 5, 0);
  panel.SetWidthBounds(0, 41);
  std::string narrow = RenderElement(panel.Render());
  EXPECT_NE(narrow.find("One-Handed Sword"), std::string::npos);
  EXPECT_NE(narrow.find("Two-Handed Axe"), std::string::npos);
  for (const std::string& line : Lines(narrow)) {
    EXPECT_EQ(line.find("One-Handed Sword / Two-Handed Axe"),
              std::string::npos);
  }
}

// It is separated from the description by a rule, since what the skill does and
// what the player must do first are two different things.
TEST_F(SkillInspectPanelTest, RulesTheRequirementOffFromTheDescription) {
  Skill skill = IronBody();
  skill.set_name("Hyper Body");
  skill.mutable_required_skill()->set_skill_name("Iron Wall");
  skill.mutable_required_skill()->set_level(3);

  std::vector<std::string> lines = Lines(RenderAt(skill, 1));
  int row = -1;
  for (int i = 0; i < static_cast<int>(lines.size()); ++i) {
    if (lines[i].find("Required Skill") != std::string::npos) {
      row = i;
    }
  }
  ASSERT_GT(row, 0) << "the requirement is not on screen at all";
  // A rule is drawn as a run of box-drawing horizontal lines, and the
  // description above it isn't.
  EXPECT_NE(lines[row - 1].find("──"), std::string::npos)
      << "no rule above: [" << lines[row - 1] << "]";
  EXPECT_NE(lines[row - 2].find("Boosts DEF"), std::string::npos)
      << "the description does not close where it should";
}

// A weapon in hand and a skill already learned are the same kind of
// requirement, so they look alike: one after the other, with matching labels
// and values in one column.
TEST_F(SkillInspectPanelTest, TheTwoRequirementsReadAlike) {
  Skill skill = IronBody();
  skill.add_required_equip_type(EQUIP_TYPE_SPEAR);
  skill.mutable_required_skill()->set_skill_name("Iron Wall");
  skill.mutable_required_skill()->set_level(3);

  std::vector<std::string> lines = Lines(RenderAt(skill, 1));
  int weapon = -1;
  int prereq = -1;
  for (int i = 0; i < static_cast<int>(lines.size()); ++i) {
    if (lines[i].find("Required Weapon") != std::string::npos) {
      weapon = i;
    }
    if (lines[i].find("Required Skill") != std::string::npos) {
      prereq = i;
    }
  }
  ASSERT_GE(weapon, 0);
  ASSERT_GE(prereq, 0);
  EXPECT_EQ(prereq, weapon + 1) << "the two requirements are not together";
  // Both rows have the same border prefix, so an equal byte offset is an equal
  // column.
  EXPECT_EQ(lines[weapon].find("Spear"), lines[prereq].find("Iron Wall"))
      << "the values do not share a column:\n[" << lines[weapon] << "]\n["
      << lines[prereq] << "]";
}

// The screen is sized from the whole book so it stays still as the cursor
// moves.
TEST_F(SkillInspectPanelTest, TheLargestCardSizesThemAll) {
  Skill iron_body = IronBody();
  Skill lucky_seven = MakeLuckySeven();
  PreviewCardSize size = LargestPreviewCard({&iron_body, &lucky_seven}, 0);
  PreviewCardSize reversed = LargestPreviewCard({&lucky_seven, &iron_body}, 0);
  EXPECT_EQ(reversed.rows, size.rows);
  EXPECT_EQ(reversed.columns, size.columns);

  SkillInspectPanel panel;
  panel.SetWidthBounds(size.columns, size.columns);
  int tallest = 0;
  for (const Skill* skill : {&iron_body, &lucky_seven}) {
    panel.SetSkill(skill, 0, 0, SkillInspectPanel::kPreview);
    ftxui::Element card = panel.Render();
    card->ComputeRequirement();
    EXPECT_EQ(card->requirement().min_x, size.columns);
    EXPECT_LE(card->requirement().min_y, size.rows);
    tallest = std::max(tallest, card->requirement().min_y);
  }
  EXPECT_EQ(tallest, size.rows);

  EXPECT_EQ(LargestPreviewCard({}, 0).rows, 0);
  EXPECT_EQ(LargestPreviewCard({}, 0).columns, 0);
}

// A timed buff is half of what the skill does, and the half a player has to
// plan around, so the page shows it first, puts headings on both halves, and
// keeps the cooldown on one row with what a landed hit reduces it by.
TEST_F(SkillInspectPanelTest, StatesBothHalvesOfATimedBuff) {
  Skill resonance = IronBody();
  resonance.clear_base();
  resonance.clear_per_level();
  resonance.set_kind(SKILL_KIND_ACTIVE);
  resonance.set_cooldown_seconds(70.0);
  resonance.mutable_base()->set_ied_pct(0.01);
  resonance.mutable_per_level()->set_ied_pct(0.01);
  Buff* buff = resonance.mutable_buff();
  buff->set_duration_seconds(15.0);
  buff->set_duration_seconds_per_level(0.5);
  buff->set_cooldown_reduction_seconds(0.35);
  buff->mutable_base()->set_heal_pct(0.13);
  buff->mutable_per_level()->set_heal_pct(0.03);
  buff->mutable_base()->set_final_dmg_pct(0.02);

  std::string rendered = RenderAt(resonance, 11);
  EXPECT_NE(RowIn(rendered, "Cooldown", "70s, -0.35s per hit"),
            std::string::npos);
  EXPECT_NE(RowIn(rendered, "Heal on Cast", "+43% HP"), std::string::npos);
  EXPECT_NE(RowIn(rendered, "Final Damage", "+2%"), std::string::npos);
  EXPECT_NE(RowIn(rendered, "Ignore DEF", "+11%"), std::string::npos);
  // The heading says "while up" once, so no row repeats it.
  EXPECT_EQ(rendered.find("while up"), std::string::npos);
  EXPECT_EQ(rendered.find("Buff Duration"), std::string::npos);

  // What ends is shown first, and what is permanent under its own heading.
  std::vector<std::string> lines = Lines(rendered);
  int active = -1;
  int passive = -1;
  int keeps = -1;
  for (int i = 0; i < static_cast<int>(lines.size()); ++i) {
    if (lines[i].find("Active for 20s") != std::string::npos) {
      active = i;
    }
    // Unambiguous here because this skill's window title is "Active".
    if (lines[i].find("Passive") != std::string::npos) {
      passive = i;
    }
    if (lines[i].find("Ignore DEF") != std::string::npos) {
      keeps = i;
    }
  }
  EXPECT_GT(active, 0);
  EXPECT_GT(passive, active);
  EXPECT_GT(keeps, passive);
}

// A wound deals damage only while it lasts, so it is shown under the heading
// that says how long that is, not above it where a permanent aura would go.
TEST_F(SkillInspectPanelTest, AWoundReadsUnderTheWindowItBleedsIn) {
  Skill puncture = IronBody();
  puncture.set_kind(SKILL_KIND_ATTACK);
  puncture.set_max_enemies(8);
  Buff* wound = puncture.mutable_buff();
  wound->set_duration_seconds(45.0);
  wound->set_duration_seconds_per_level(0.5);
  wound->mutable_base()->set_damage_pct(0.11);
  BuffPulse* pulse = wound->mutable_pulse();
  pulse->set_label("Wound");
  pulse->set_cast_interval_seconds(2.0);
  pulse->set_lines(1);
  pulse->mutable_base()->set_skill_pct(0.33);
  pulse->mutable_per_level()->set_skill_pct(0.05);

  std::string rendered = RenderAt(puncture, 11);
  // Its damage and interval share a row, and its reach is the attack's own.
  EXPECT_NE(RowIn(rendered, "Wound", "83% every 2s"), std::string::npos)
      << rendered;
  std::vector<std::string> lines = Lines(rendered);
  int active = -1;
  int wounded = -1;
  for (int i = 0; i < static_cast<int>(lines.size()); ++i) {
    if (lines[i].find("Active for 50s") != std::string::npos) {
      active = i;
    }
    if (lines[i].find("Wound") != std::string::npos) {
      wounded = i;
    }
  }
  EXPECT_GT(active, 0);
  EXPECT_GT(wounded, active);
}

// HEXA Arcane Overdrive's card: the buff's own 7% under its heading, and the
// opening's 21% under one of its own that says it replaces them.
TEST_F(SkillInspectPanelTest, AnOpeningHeadsWhatItGrantsInstead) {
  Skill overdrive = IronBody();
  overdrive.set_kind(SKILL_KIND_ACTIVE);
  Buff* buff = overdrive.mutable_buff();
  buff->set_duration_seconds(70.0);
  buff->mutable_base()->set_final_dmg_pct(0.07);
  buff->mutable_opening()->set_seconds(15.0);
  buff->mutable_opening()->mutable_base()->set_final_dmg_pct(0.20);
  BuffStep* step = buff->mutable_opening()->add_step();
  step->set_from_level(10);
  step->mutable_base()->set_final_dmg_pct(0.01);

  std::string rendered = RenderAt(overdrive, 10);
  std::vector<std::string> lines = Lines(rendered);
  size_t heading = 0;
  size_t own = 0;
  size_t opening = 0;
  // The first of each, since the next level's block repeats the buff's rows.
  for (size_t i = lines.size(); i-- > 0;) {
    if (lines[i].find("Instead, for the First 15s") != std::string::npos) {
      heading = i;
    }
    if (RowIn(lines[i], "Final Damage", "+7%") != std::string::npos) {
      own = i;
    }
    if (RowIn(lines[i], "Final Damage", "+21%") != std::string::npos) {
      opening = i;
    }
  }
  ASSERT_GT(heading, 0u) << rendered;
  EXPECT_LT(own, heading) << rendered;
  EXPECT_GT(opening, heading) << rendered;
  SkillInspectPanel panel;
  panel.SetSkill(&overdrive, 10, 0);
  EXPECT_EQ(LabelColor(panel.Render(), "Instead, for the First 15s"), kGold);
}

// An attack's ignored defence applies only during that attack, while the ATT it
// grants is permanent. Without headings the two rows would look alike. The same
// fields on a passive are permanent, so nothing heads them.
TEST_F(SkillInspectPanelTest, HeadsWhatRidesTheSwingApartFromWhatIsKept) {
  Skill mist = MakeLuckySeven();
  mist.mutable_base()->set_ied_pct(0.40);
  mist.mutable_base()->set_attack(20);

  std::vector<std::string> lines = Lines(RenderAt(mist, 1));
  int swing = -1;
  int ied = -1;
  int passive = -1;
  int att = -1;
  // The first of each: the card has a second level block repeating the same
  // things, and this test is about the order within one block.
  for (int i = 0; i < static_cast<int>(lines.size()); ++i) {
    if (swing < 0 && lines[i].find("This Attack Only") != std::string::npos) {
      swing = i;
    }
    if (ied < 0 && lines[i].find("Ignore DEF") != std::string::npos) {
      ied = i;
    }
    if (passive < 0 && lines[i].find("Passive") != std::string::npos) {
      passive = i;
    }
    if (att < 0 && lines[i].find("ATT ") != std::string::npos) {
      att = i;
    }
  }
  EXPECT_GT(swing, 0);
  EXPECT_GT(ied, swing);
  EXPECT_GT(passive, ied);
  EXPECT_GT(att, passive);

  SkillInspectPanel panel;
  panel.SetSkill(&mist, 1, 0);
  EXPECT_EQ(LabelColor(panel.Render(), "This Attack Only"), kGold);

  Skill aim = IronBody();
  aim.mutable_base()->set_ied_pct(0.02);
  std::string rendered = RenderAt(aim, 1);
  EXPECT_NE(RowIn(rendered, "Ignore DEF", "+2%"), std::string::npos);
  EXPECT_EQ(rendered.find("This Attack Only"), std::string::npos) << rendered;
}

// What a skill gives the party is its own section: those aren't the reader's
// numbers, and a page that mixed them into the passive half would suggest the
// reader gets both.
TEST_F(SkillInspectPanelTest, WhatThePartyGetsIsHeadedApart) {
  Skill bless = IronBody();
  bless.set_name("Bless");
  bless.mutable_ally_base()->set_attack(6);
  bless.mutable_ally_per_level()->set_attack(1);

  std::vector<std::string> lines = Lines(RenderAt(bless, 10));
  int party = -1;
  int attack = -1;
  for (int i = 0; i < static_cast<int>(lines.size()); ++i) {
    if (lines[i].find("Your Party") != std::string::npos) {
      party = i;
    }
    if (lines[i].find("ATT") != std::string::npos) {
      attack = i;
    }
  }
  EXPECT_GT(party, 0);
  EXPECT_GT(attack, party) << "the party's attack sits under its heading";
  // A skill with nothing to give the party gets no heading at all.
  EXPECT_EQ(RenderAt(IronBody(), 10).find("Your Party"), std::string::npos);
}

// Holy Magic Shell covers the caster and the party as one shield, so both
// halves of the card show what it blocks, and the boss row is named for what it
// covers, since a player wants to know which hits the shield can't absorb.
TEST_F(SkillInspectPanelTest, AShellStatesWhatItBlocksForBothHalves) {
  Skill shell = IronBody();
  shell.set_name("Holy Magic Shell");
  shell.clear_base();
  shell.clear_per_level();
  shell.set_kind(SKILL_KIND_ACTIVE);
  Buff* buff = shell.mutable_buff();
  buff->set_duration_seconds(10.25);
  buff->set_duration_seconds_per_level(0.25);
  buff->mutable_base()->set_heal_pct(0.31);
  buff->mutable_per_level()->set_heal_pct(0.01);
  buff->mutable_ally_base()->set_heal_pct(0.31);
  buff->mutable_ally_per_level()->set_heal_pct(0.01);
  buff->mutable_shield()->set_party(true);
  buff->mutable_shield()->set_hits(5.5);
  buff->mutable_shield()->set_hits_per_level(0.5);
  buff->mutable_shield()->set_boss_damage_taken_pct(0.10);

  std::string rendered = RenderAt(shell, 20);
  EXPECT_NE(RowIn(rendered, "Blocks", "15 attacks"), std::string::npos);
  EXPECT_NE(RowIn(rendered, "Damage Taken (Boss)", "-10%"), std::string::npos);
  EXPECT_NE(RowIn(rendered, "Heal on Cast", "+50% HP"), std::string::npos);

  // Both halves show it, and the party's is under the buff's own heading.
  std::vector<std::string> lines = Lines(rendered);
  int party = -1;
  std::vector<int> blocks;
  for (int i = 0; i < static_cast<int>(lines.size()); ++i) {
    if (party < 0 && lines[i].find("Your Party") != std::string::npos) {
      party = i;
    }
    if (lines[i].find("Blocks") != std::string::npos) {
      blocks.push_back(i);
    }
  }
  ASSERT_GT(party, 0);
  ASSERT_GE(blocks.size(), 2u);
  EXPECT_LT(blocks.front(), party);
  EXPECT_GT(blocks.back(), party);
}

// Smokescreen's party half ends with the buff, so it is shown under the buff's
// own heading rather than at the bottom of the card, where it would look
// permanent.
TEST_F(SkillInspectPanelTest, ABuffsPartyHalfSitsUnderTheBuff) {
  Skill smoke = IronBody();
  smoke.set_name("Smokescreen");
  Buff* buff = smoke.mutable_buff();
  buff->set_duration_seconds(30.0);
  buff->mutable_base()->set_crit_dmg(0.02);
  buff->mutable_ally_base()->set_damage_taken_pct(0.01);
  buff->mutable_ally_per_level()->set_damage_taken_pct(0.01);

  // The first of each: the card shows every visible level, so the rows below
  // all repeat further down.
  std::vector<std::string> lines = Lines(RenderAt(smoke, 10));
  int active = -1;
  int party = -1;
  int taken = -1;
  for (int i = static_cast<int>(lines.size()) - 1; i >= 0; --i) {
    if (lines[i].find("Active for") != std::string::npos) {
      active = i;
    }
    if (lines[i].find("Your Party") != std::string::npos) {
      party = i;
    }
    if (lines[i].find("Damage Taken") != std::string::npos) {
      taken = i;
    }
  }
  EXPECT_GT(active, 0);
  EXPECT_GT(party, active) << "the party's share belongs to the buff";
  EXPECT_GT(taken, party) << "and sits under its own heading";
}

// --- Scrolling a card too tall for the terminal ---

// A rendered row as plain text. The colour escapes, the window border and the
// scroll bar glyph are all escapes or multibyte, so stripping to ASCII leaves
// only the row's words, which is what a check of which row is on screen needs.
std::string RowText(const std::string& line) {
  std::string out;
  for (size_t i = 0; i < line.size(); ++i) {
    if (line[i] == '\x1B') {
      while (i < line.size() && line[i] != 'm') {
        ++i;
      }
      continue;
    }
    unsigned char c = static_cast<unsigned char>(line[i]);
    if (c >= 0x20 && c < 0x7F) {
      out += line[i];
    }
  }
  while (!out.empty() && out.back() == ' ') {
    out.pop_back();
  }
  return out;
}

// The rows a card takes with no budget, borders included. Every scroll test
// measures the card rather than assuming a height, since the card grows
// whenever a skill gains a field, and a hardcoded number would fail quietly.
int CardRows(SkillInspectPanel& panel) {
  ftxui::Element card = panel.Render();
  card->ComputeRequirement();
  return card->requirement().min_y;
}

// The bar is drawn with ftxui's half-height glyphs; any of the three means a
// thumb is on screen.
bool HasScrollBar(const std::string& rendered) {
  return rendered.find("\u2503") != std::string::npos ||
         rendered.find("\u2579") != std::string::npos ||
         rendered.find("\u257B") != std::string::npos;
}

// A card too tall for its budget is cut and shows a scroll bar, instead of
// drawing rows off the bottom of the terminal.
TEST_F(SkillInspectPanelTest, ACardTooTallForItsBudgetIsCutAndSaysSo) {
  Skill skill = IronBody();
  SkillInspectPanel panel;
  panel.SetSkill(&skill, 5, 0);
  int tall = CardRows(panel);
  ASSERT_GT(tall, 8) << "the card has to have something to lose";

  std::vector<std::string> full = Lines(RenderElement(panel.Render()));
  panel.SetMaxRows(tall - 3);
  std::string cut = RenderElement(panel.Render());
  std::vector<std::string> lines = Lines(cut);

  EXPECT_TRUE(HasScrollBar(cut));
  EXPECT_EQ(RowText(lines[1]), RowText(full[1])) << "cut at the foot";
  // Three rows shorter, so the last row it still shows is three from the end.
  EXPECT_EQ(RowText(lines[tall - 5]), RowText(full[tall - 5]));
  EXPECT_EQ(cut.find(RowText(full[tall - 2])), std::string::npos)
      << "and the last row of the card is off the bottom of it";
}

// The row where the level blocks start, which is where the scrolling part of
// the card begins; everything above it stays on screen.
int FirstLevelRow(const std::vector<std::string>& lines) {
  for (int i = 0; i < static_cast<int>(lines.size()); ++i) {
    if (RowText(lines[i]).rfind(" Level ", 0) == 0) {
      return i;
    }
  }
  return -1;
}

// Down scrolls the level blocks, and the name, description and every-level
// facts above them stay still. There is no cursor, so the page itself moves.
TEST_F(SkillInspectPanelTest, ScrollingWalksTheLevelsUnderTheHead) {
  Skill skill = IronBody();
  SkillInspectPanel panel;
  panel.SetSkill(&skill, 5, 0);
  int tall = CardRows(panel);
  std::vector<std::string> full = Lines(RenderElement(panel.Render()));
  int body = FirstLevelRow(full);
  ASSERT_GT(body, 1);
  panel.SetMaxRows(tall - 3);

  panel.ScrollBy(1);
  std::vector<std::string> lines = Lines(RenderElement(panel.Render()));
  EXPECT_EQ(RowText(lines[1]), RowText(full[1])) << "the head holds";
  EXPECT_EQ(RowText(lines[body - 1]), RowText(full[body - 1]));
  EXPECT_EQ(RowText(lines[body]), RowText(full[body + 1])) << "one row down";

  panel.ScrollBy(2);
  lines = Lines(RenderElement(panel.Render()));
  EXPECT_EQ(RowText(lines[body]), RowText(full[body + 3]));
}

// The rule between the two level blocks scrolls with them, so the bar crosses
// it instead of being cut in two; the rules in the top part reach the border.
TEST_F(SkillInspectPanelTest, TheBarCrossesTheRuleBetweenTheLevels) {
  Skill skill = IronBody();
  SkillInspectPanel panel;
  panel.SetSkill(&skill, 5, 0);
  int tall = CardRows(panel);
  panel.SetMaxRows(tall - 1);
  ftxui::Element card = panel.Render();
  ftxui::Screen screen = ftxui::Screen::Create(ftxui::Dimension::Fit(card));
  ftxui::Render(screen, card);
  int right = screen.dimx() - 1;
  std::vector<int> rules;
  for (int y = 1; y + 1 < screen.dimy(); ++y) {
    if (screen.PixelAt(0, y).character == "\u251c") {
      rules.push_back(y);
    }
  }
  ASSERT_GE(rules.size(), 2u) << "a head rule and the one between the levels";
  EXPECT_EQ(screen.PixelAt(right, rules.front()).character, "\u2524")
      << "a head rule reaches the border";
  EXPECT_EQ(screen.PixelAt(right, rules.back()).character, "\u2502")
      << "the bar's column stands between the last rule and the border";
  EXPECT_NE(screen.PixelAt(right - 1, rules.back()).character, "\u2500")
      << "and the rule gives way to the bar";
}

// Nothing off screen, so no thumb, but the bar's column is kept, so a card
// doesn't widen by a column the moment it outgrows the terminal.
TEST_F(SkillInspectPanelTest, ACardThatFitsHasNoThumbAndTheSameWidth) {
  Skill skill = IronBody();
  SkillInspectPanel panel;
  panel.SetSkill(&skill, 5, 0);
  int tall = CardRows(panel);

  ftxui::Element roomy = panel.Render();
  EXPECT_FALSE(HasScrollBar(RenderElement(panel.Render())));
  panel.SetMaxRows(tall);
  EXPECT_FALSE(HasScrollBar(RenderElement(panel.Render())))
      << "a budget it exactly fits is still no reason for a thumb";

  panel.SetMaxRows(tall - 3);
  ftxui::Element cut = panel.Render();
  EXPECT_EQ(ftxui::Dimension::Fit(roomy).dimx, ftxui::Dimension::Fit(cut).dimx);
}

// A card opens at the top, however far down the last one was scrolled.
TEST_F(SkillInspectPanelTest, ResetScrollReturnsToTheHeadOfTheCard) {
  Skill skill = IronBody();
  SkillInspectPanel panel;
  panel.SetSkill(&skill, 5, 0);
  int tall = CardRows(panel);
  std::vector<std::string> full = Lines(RenderElement(panel.Render()));
  panel.SetMaxRows(tall - 3);

  int body = FirstLevelRow(full);
  ASSERT_GT(body, 1);

  panel.ScrollBy(2);
  ASSERT_NE(RowText(Lines(RenderElement(panel.Render()))[body]),
            RowText(full[body]));
  panel.ResetScroll();
  EXPECT_EQ(RowText(Lines(RenderElement(panel.Render()))[body]),
            RowText(full[body]));
}

// A card that measures its own width has to request its right margin. On this
// card the bar's column is that margin, which is why the chrome is three
// columns rather than two.
TEST_F(SkillInspectPanelTest, EveryRowKeepsAColumnClearOfTheRightBorder) {
  Skill skill = IronBody();
  SkillInspectPanel panel;
  panel.SetSkill(&skill, 20, 0);
  std::vector<std::string> touching =
      RowsTouchingTheRightBorder(panel.Render());
  EXPECT_TRUE(touching.empty()) << (touching.empty() ? "" : touching[0]);
}

}  // namespace
}  // namespace ms
