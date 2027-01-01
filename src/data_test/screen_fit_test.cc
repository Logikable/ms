// Draws every screen from the shipped catalogs at the smallest supported
// terminal. A centred screen taller than the terminal loses rows at both ends
// without error, and the data-driven screens grow when a textproto is added.
// Nor may any text be cut to its column: a new name longer than the longest
// fails here rather than shipping with its end missing.
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <map>
#include <random>
#include <set>
#include <string>
#include <vector>

#include "absl/strings/str_join.h"
#include "ftxui/component/event.hpp"
#include "ftxui/dom/elements.hpp"
#include "src/account.h"
#include "src/character/character.h"
#include "src/character/exp_table.h"
#include "src/combat/boss/boss_run.h"
#include "src/combat/damage_breakdown.h"
#include "src/frontend/keybinds.h"
#include "src/frontend/panel_widths.h"
#include "src/frontend/placement.h"
#include "src/frontend/screens/account/character_select_panel.h"
#include "src/frontend/screens/account/link_skill_panel.h"
#include "src/frontend/screens/account/new_character_panel.h"
#include "src/frontend/screens/boss/boss_analysis_panel.h"
#include "src/frontend/screens/boss/boss_fight_panel.h"
#include "src/frontend/screens/boss/boss_select_panel.h"
#include "src/frontend/screens/inspect/all_stats_panel.h"
#include "src/frontend/screens/inspect/buff_info_panel.h"
#include "src/frontend/screens/inspect/hyper_stat_inspect_panel.h"
#include "src/frontend/screens/inspect/inspect_panel.h"
#include "src/frontend/screens/inspect/job_inspect_panel.h"
#include "src/frontend/screens/inspect/mob_inspect_panel.h"
#include "src/frontend/screens/inspect/skill_inspect_panel.h"
#include "src/frontend/screens/map_select_panel.h"
#include "src/frontend/screens/settings/jukebox_panel.h"
#include "src/frontend/screens/settings/keybinds_panel.h"
#include "src/frontend/screens/settings/options_panel.h"
#include "src/frontend/screens/trade/bank_panel.h"
#include "src/frontend/screens/trade/box_panel.h"
#include "src/frontend/screens/trade/multi_sell_panel.h"
#include "src/frontend/screens/trade/shop_panel.h"
#include "src/frontend/screens/trade/trade_panel.h"
#include "src/frontend/screens/upgrade/scroll_panel.h"
#include "src/frontend/screens/upgrade/soul_panel.h"
#include "src/frontend/widgets/lists/inventory_list.h"
#include "src/frontend/widgets/text/format.h"
#include "src/game_state.h"
#include "src/item/currency.h"
#include "src/item/equip_instance.h"
#include "src/item/upgrade/soul.h"
#include "src/protos/character.pb.h"
#include "src/protos/equip.pb.h"
#include "src/protos/item.pb.h"
#include "src/protos/keybinds.pb.h"
#include "src/protos/save.pb.h"
#include "src/protos/skill.pb.h"
#include "src/roster.h"
#include "src/testing/data_files.h"

namespace ms {
namespace {

// The screen's size, borders included.
struct Size {
  int rows = 0;
  int columns = 0;
};

Size Measure(ftxui::Element element) {
  element->ComputeRequirement();
  return {element->requirement().min_y, element->requirement().min_x};
}

// The worst case, built once and never modified: an endgame account with full
// purses and a long roster. A kMax state is ten characters, too slow to build
// per test.
class ScreenFitTest : public testing::Test {
 protected:
  // A count wide enough to fill its column: ten million less one.
  static constexpr int64_t kLargeCount = 9999999;

  static void SetUpTestSuite() {
    shared_ = new GameState(
        LoadTestData<EquipPrototype>("equip"), LoadTestData<Scroll>("scrolls"),
        LoadTestData<ItemPrototype>("items"), LoadTestData<Mob>("mobs"),
        LoadTestData<MapData>("maps"), LoadTestData<Skill>("skills"),
        GameMode::kMax, TestOptions{},
        /*seed=*/1, LoadTestData<EquipSet>("sets"),
        LoadTestData<Boss>("bosses"));
    // The most either purse can hold, which widens the bank's and the shop's
    // bars.
    shared_->character.AddMeso(kFullPurse);
    shared_->account.mutable_bank().AddMeso(kFullPurse);
    // More characters than the select list has room for, so the test measures
    // the window's fixed height. Copies of the endgame sheets: a new character
    // would put a level 1 Beginner into play.
    std::vector<CharacterSave> ceilings = shared_->inactive_characters;
    while (shared_->inactive_characters.size() < kCrowdedRoster) {
      for (const CharacterSave& save : ceilings) {
        shared_->inactive_characters.push_back(save);
      }
    }
  }

  static void TearDownTestSuite() {
    delete shared_;
    shared_ = nullptr;
  }

  void TearDown() override {
    std::set<std::string> cut(cuts_.cuts().begin(), cuts_.cuts().end());
    EXPECT_TRUE(cut.empty())
        << "cut to fit a column: " << absl::StrJoin(cut, " | ");
  }

  void ExpectFits(ftxui::Element element, const std::string& what) {
    Size size = Measure(std::move(element));
    EXPECT_LE(size.rows, kMinTerminalRows)
        << what << " is " << size.rows << " rows tall";
    EXPECT_LE(size.columns, kMinTerminalColumns)
        << what << " is " << size.columns << " columns wide";
  }

  GameState& state_ = *shared_;
  PadRightCuts cuts_;

 private:
  static constexpr int64_t kFullPurse = 100000000000;
  static constexpr size_t kCrowdedRoster = 24;

  static GameState* shared_;
};

GameState* ScreenFitTest::shared_ = nullptr;

TEST_F(ScreenFitTest, MapSelect) {
  MapSelectPanel panel(state_);
  panel.Reset();
  // Every band. The list pads them all to the tallest, so the screen is one
  // size, but visiting each one proves the tallest was measured.
  for (int i = 0; i < 12; ++i) {
    ExpectFits(panel.Render(), "the map list");
    panel.ChangePage(1);
  }
}

TEST_F(ScreenFitTest, MobInspect) {
  MobInspectPanel panel(state_);
  for (const std::pair<const std::string, MapData>& entry :
       state_.catalogs.maps()) {
    panel.SetMap(entry.first);
    ExpectFits(panel.Render(), "the mobs of " + entry.first);
  }
}

TEST_F(ScreenFitTest, BossSelect) {
  BossSelectPanel panel(state_);
  panel.Reset();
  for (int i = 0; i < 4; ++i) {
    ExpectFits(panel.Render(), "the boss list");
    panel.SwitchPanel(1);
  }
}

TEST_F(ScreenFitTest, CharacterSelect) {
  CharacterSelectPanel panel(state_);
  ExpectFits(panel.Render(), "the character select");
  panel.OpenMenu();
  ExpectFits(panel.Render(), "the character menu");
}

TEST_F(ScreenFitTest, NewCharacter) {
  NewCharacterPanel panel;
  ExpectFits(panel.Render(), "the Explorer's jobs");
  panel.MoveCursor(1);
  ExpectFits(panel.Render(), "the Demon's jobs");
}

TEST_F(ScreenFitTest, Shop) {
  ShopPanel panel(state_.character, state_.catalogs.equips(),
                  state_.catalogs.items());
  // Every shelf. The token shelves show a balance panel next to the window, and
  // the catalog decides how many currencies it holds.
  for (int tab = 0; tab < kNumShopTabs; ++tab) {
    for (int pay = 0; pay < kNumShopPayTabs; ++pay) {
      panel.Reset();
      panel.OnEvent(ftxui::Event::ArrowUp);  // the list -> the pay bar
      panel.OnEvent(ftxui::Event::ArrowUp);  // -> the tab bar
      for (int step = 0; step < tab; ++step) {
        panel.OnEvent(ftxui::Event::ArrowRight);
      }
      panel.OnEvent(ftxui::Event::ArrowDown);
      for (int step = 0; step < pay; ++step) {
        panel.OnEvent(ftxui::Event::ArrowRight);
      }
      ExpectFits(panel.Render(), "the shop");
    }
  }
}

TEST_F(ScreenFitTest, MultiSell) {
  MultiSellPanel panel(state_.character, state_.account);
  panel.Reset(/*tab=*/0, /*item=*/0);
  ExpectFits(panel.Render(), "the multi-sell list");
}

TEST_F(ScreenFitTest, Trade) {
  TradePanel panel(state_.character, state_.account);
  TradeState trade;
  trade.set_id("t1");
  trade.set_partner_name("Adventurer");
  trade.set_partner_joined(true);
  // The largest offer either side can make, which is what widens the row.
  trade.mutable_mine()->set_meso(100000000000);
  trade.mutable_mine()->set_spell_traces(1000000);
  *trade.mutable_theirs() = trade.mine();
  panel.SetTrade(trade);
  ExpectFits(panel.Render(), "the trade screen");
}

// Two windows stacked, both at a fixed height: the tightest screen in the game,
// where one more row in either half would push it off.
TEST_F(ScreenFitTest, Bank) {
  BankPanel panel(state_.character, state_.account, state_.catalogs.items());
  panel.Reset();
  ExpectFits(panel.Render(), "the bank screen, both purses full");
}

// The three windows each have a fixed height (twelve slots, whatever the preset
// holds), so this guards the constants more than the catalog: the top two leave
// the bottom one exactly eight rows.
TEST_F(ScreenFitTest, LinkSkills) {
  LinkSkillPanel panel(state_.character, state_.catalogs.skill_catalog());
  panel.Reset();
  for (int i = 0; i < 3; ++i) {
    ExpectFits(panel.Render(), "the link skills screen");
    panel.NextZone(1);
  }
}

TEST_F(ScreenFitTest, AllStats) {
  AllStatsPanel panel(state_.character, &state_.account, state_.account,
                      state_.catalogs.skill_catalog());
  ExpectFits(panel.Render(), "the all-stats sheet");
}

TEST_F(ScreenFitTest, Keybinds) {
  Keybinds binds;
  KeyMap keys(&binds);
  KeybindsPanel panel(keys);
  ExpectFits(panel.Render(), "the keybinds table");
}

TEST_F(ScreenFitTest, Options) {
  OptionsPanel panel(state_.account);
  panel.Reset();
  ExpectFits(panel.Render(), "the options list");
}

// The song list is as long as the build's music, and the mode box hangs off the
// top window, so both the closed screen and the open box are measured.
TEST_F(ScreenFitTest, Jukebox) {
  MusicPlayer player(MusicPlayer::Backend::kNull);
  std::mt19937 rng(1);
  MusicDirector director(player, rng);
  JukeboxPanel panel(state_, director, state_.account);
  panel.Reset();
  ExpectFits(panel.Render(), "the jukebox");
  panel.SwitchHalf();
  panel.MoveColumn(-1);
  ASSERT_EQ(panel.selected_button(), JukeboxButton::kMode);
  panel.Activate();
  ExpectFits(panel.Render(), "the jukebox with its mode box open");
}

TEST_F(ScreenFitTest, BuffInfo) {
  BuffInfoPanel panel;
  for (int i = 1; i <= ConsumableType_MAX; ++i) {
    ConsumableType type = static_cast<ConsumableType>(i);
    if (!ConsumableType_IsValid(i)) {
      continue;
    }
    panel.SetBuff(type, /*owned=*/false);
    ExpectFits(panel.Render(), ConsumableType_Name(type) + "'s card");
  }
}

TEST_F(ScreenFitTest, HyperStatInspect) {
  HyperStatInspectPanel panel;
  for (int i = 1; i <= HyperStatField_MAX; ++i) {
    if (!HyperStatField_IsValid(i)) {
      continue;
    }
    HyperStatField field = static_cast<HyperStatField>(i);
    panel.SetStat(field, /*level=*/5, /*max_level=*/15);
    ExpectFits(panel.Render(), HyperStatField_Name(field) + "'s card");
  }
}

// Every skill in the game, at its lowest and highest level. The skill card is
// the tallest thing the Skills tab and the job book show.
TEST_F(ScreenFitTest, SkillInspect) {
  SkillInspectPanel panel;
  panel.SetMaxRows(kMinTerminalRows);
  panel.SetWidthBounds(0, kMinTerminalColumns);
  for (const std::pair<const std::string, Skill>& entry :
       state_.catalogs.skills()) {
    const Skill& skill = entry.second;
    panel.SetSkill(&skill, /*level=*/1, /*bonus=*/0);
    ExpectFits(panel.Render(), entry.first + "'s card at level 1");
    panel.SetSkill(&skill, skill.max_level(), /*bonus=*/0);
    ExpectFits(panel.Render(), entry.first + "'s card at master level");
  }
}

// Every job's book beside its tallest card. The screen is sized for that,
// however short the card under the cursor is.
TEST_F(ScreenFitTest, JobInspect) {
  JobInspectPanel book(state_.catalogs.skills());
  SkillInspectPanel card;
  card.SetMaxRows(kMinTerminalRows);
  int books = 0;
  for (int i = 1; i <= Job_MAX; ++i) {
    if (!Job_IsValid(i)) {
      continue;
    }
    Job job = static_cast<Job>(i);
    for (int stage = 1; stage <= 5; ++stage) {
      book.SetJob(job, stage);
      std::vector<const Skill*> skills = book.Skills();
      if (skills.empty()) {
        continue;
      }
      ++books;
      PreviewCardSize size = LargestPreviewCard(
          skills, kMinTerminalColumns - kJobInspectBookWidth);
      card.SetSkill(skills.front(), 0, 0, SkillInspectPanel::kPreview);
      card.SetWidthBounds(size.columns, size.columns);
      ExpectFits(JobInspectScreen(book.Render(), card.Render(),
                                  std::min(size.rows, kMinTerminalRows)),
                 Job_Name(job) + " stage " + std::to_string(stage));
    }
  }
  // Guards the loop itself: if SetJob got a stage nothing matches, every book
  // would be empty and the test would check nothing.
  EXPECT_GT(books, 0);
}

// Every equip compared with itself, so the screen shows the comparison card and
// the set card as well as the item's own.
TEST_F(ScreenFitTest, Inspect) {
  InspectPanel panel;
  panel.UseCharacter(state_.character);
  panel.SetMaxRows(kMinTerminalRows);
  panel.SetMaxColumns(kMinTerminalColumns);
  for (const std::pair<const std::string, EquipPrototype>& entry :
       state_.catalogs.equips()) {
    EquipInstance item(entry.second);
    panel.SetItem(&item);
    panel.SetComparison(&item);
    ExpectFits(panel.Render(), entry.first + "'s card");
  }
}

// Every item's card is one width as the game draws it: bare, as the max
// character wears it, and with every boss's soul in every line.
TEST_F(ScreenFitTest, EveryItemCardIsOneWidth) {
  InspectPanel panel;
  panel.SetMaxRows(kMinTerminalRows);
  auto expect_width = [&panel](const EquipInstance& item,
                               const std::string& what) {
    panel.SetItem(&item);
    EXPECT_EQ(Measure(panel.RenderItemOnly()).columns, kEquipCardWidth) << what;
  };
  for (const std::pair<const std::string, EquipPrototype>& weapon :
       state_.catalogs.equips()) {
    expect_width(EquipInstance(weapon.second), weapon.first);
    if (!TakesSoul(weapon.second)) {
      continue;
    }
    for (const std::pair<const std::string, ItemPrototype>& shard :
         state_.catalogs.items()) {
      if (shard.second.soul_tier() == SOUL_TIER_UNSPECIFIED) {
        continue;
      }
      for (int line = SOUL_LINE_ATTACK; line <= SOUL_LINE_BOSS_DAMAGE; ++line) {
        Equip state;
        Soul& soul = *state.mutable_soul();
        soul.set_boss(shard.second.short_name());
        soul.set_tier(shard.second.soul_tier());
        soul.set_line(static_cast<SoulLine>(line));
        expect_width(EquipInstance(weapon.second, state),
                     weapon.first + " with " + shard.first + " " +
                         SoulLine_Name(soul.line()));
      }
    }
  }
  for (const auto& [slot, worn] : state_.character.equipped()) {
    expect_width(*worn, "worn " + worn->prototype().name());
  }
}

// The soul question is one width for every boss's prompt and every soul it
// could override, on an ATT weapon and a MATT one.
TEST_F(ScreenFitTest, SoulQuestionIsOneWidth) {
  EquipPrototype sword;
  sword.set_equip_slot(EQUIP_SLOT_PRIMARY_WEAPON);
  sword.mutable_base_stats()->set_attack(100);
  EquipPrototype staff = sword;
  staff.mutable_base_stats()->set_magic_attack(200);
  CurrencyPurse purse;
  for (const std::pair<const std::string, ItemPrototype>& entry :
       state_.catalogs.items()) {
    if (entry.second.kind() == ITEM_KIND_SOUL_SHARD) {
      purse.Add(entry.second, kShardsPerSoul);
    }
  }
  const int expected = kSoulDialogWidth + 2;
  for (const CurrencyAmount& asked : purse.entries()) {
    for (const EquipPrototype& weapon : {sword, staff}) {
      for (const CurrencyAmount& held : purse.entries()) {
        for (int line = SOUL_LINE_UNSPECIFIED; line <= SOUL_LINE_BOSS_DAMAGE;
             ++line) {
          Equip state;
          if (line != SOUL_LINE_UNSPECIFIED) {
            state.mutable_soul()->set_boss(held.prototype().short_name());
            state.mutable_soul()->set_tier(held.prototype().soul_tier());
            state.mutable_soul()->set_line(static_cast<SoulLine>(line));
          }
          EquipInstance item(weapon, state);
          SoulPanel panel;
          panel.SetItem(&item, purse);
          while (panel.selected_shard()->name() != asked.name()) {
            panel.MoveCursor(1);
          }
          panel.OnEvent(ftxui::Event::Return);
          ASSERT_EQ(Measure(panel.RenderConfirm()).columns, expected)
              << asked.name() << " over " << held.name() << " "
              << SoulLine_Name(static_cast<SoulLine>(line));
        }
      }
    }
  }
}

// Every equip's scroll list, which is as long as the catalog makes it.
TEST_F(ScreenFitTest, Scroll) {
  ScrollPanel panel(state_.character, state_.catalogs.scrolls());
  for (const std::pair<const std::string, EquipPrototype>& entry :
       state_.catalogs.equips()) {
    if (!panel.SetFilterForPrototype(entry.second)) {
      continue;
    }
    ExpectFits(panel.Render(/*focused=*/true),
               "the scrolls for " + entry.first);
  }
}

// Every token beside every shard, which is the Token tab's longest row in both
// halves.
TEST_F(ScreenFitTest, TokenTab) {
  std::vector<CurrencyAmount> tokens;
  std::vector<CurrencyAmount> shards;
  for (const std::pair<const std::string, ItemPrototype>& entry :
       state_.catalogs.items()) {
    if (entry.second.kind() == ITEM_KIND_TOKEN) {
      tokens.emplace_back(entry.second, kLargeCount);
    } else if (entry.second.kind() == ITEM_KIND_SOUL_SHARD) {
      shards.emplace_back(entry.second, kLargeCount);
    }
  }
  ASSERT_FALSE(tokens.empty());
  ASSERT_FALSE(shards.empty());
  // Inside the unexpanded Inventory panel's border, where the tab is drawn, so
  // the shards' counts aren't cut off its right edge.
  const int kRoom = kRightColumnMin - 2;
  EXPECT_LE(Measure(CurrencyHeader()).columns, kRoom)
      << "the Token tab's header";
  for (const CurrencyAmount& token : tokens) {
    for (const CurrencyAmount& shard : shards) {
      EXPECT_LE(Measure(RenderCurrencyRow(&token, &shard)).columns, kRoom)
          << token.name() << " beside " << shard.name();
    }
  }
}

// Every box opened by every job, since each lists only its own class's pieces.
TEST_F(ScreenFitTest, EveryBox) {
  std::mt19937 rng(1);
  int boxes = 0;
  for (int i = 1; i <= Job_MAX; ++i) {
    if (!Job_IsValid(i)) {
      continue;
    }
    Character sheet;
    sheet.set_job(static_cast<Job>(i));
    sheet.set_level(kSixthJobLevel);
    CharacterInstance character(rng, sheet);
    BoxPanel panel(character, state_.catalogs.equips(),
                   state_.catalogs.items());
    for (const std::pair<const std::string, ItemPrototype>& entry :
         state_.catalogs.items()) {
      const ItemPrototype& box = entry.second;
      if (!box.has_box() && !box.has_ring_box() && !box.has_pick_box()) {
        continue;
      }
      ++boxes;
      panel.Reset(box);
      ExpectFits(panel.Render(), entry.first + " for " + Job_Name(sheet.job()));
    }
  }
  EXPECT_GT(boxes, 0);
}

// Every phase's arena on the fight screen, the player and the monsters on
// each row side by side. A phase is reached by dropping the ones before it.
TEST_F(ScreenFitTest, BossFight) {
  GameState state({}, {}, {}, state_.catalogs.mobs(), {});
  for (const std::pair<const std::string, Boss>& entry :
       state_.catalogs.bosses()) {
    for (int d = 0; d < entry.second.difficulties_size(); ++d) {
      const BossDifficulty& difficulty = entry.second.difficulties(d);
      for (int phase = 0; phase < difficulty.phases_size(); ++phase) {
        Boss boss = entry.second;
        boss.mutable_difficulties(d)->mutable_phases()->DeleteSubrange(0,
                                                                       phase);
        BossRun run(entry.first, boss, d);
        run.Advance(state, kBossCountdownSeconds + 1.0);
        ExpectFits(BossFightPanel(run, /*focused=*/true),
                   difficulty.name() + " " + entry.first + " P" +
                       std::to_string(phase + 1));
      }
    }
  }
}

// A table naming everything that can deal damage: every attack, and the label
// of every Final Attack and magazine, which get rows of their own.
TEST_F(ScreenFitTest, BossAnalysis) {
  std::set<std::string> names;
  for (const std::pair<const std::string, Skill>& entry :
       state_.catalogs.skills()) {
    const Skill& skill = entry.second;
    if (skill.kind() == SKILL_KIND_ATTACK ||
        skill.kind() == SKILL_KIND_AUTO_ATTACK) {
      names.insert(skill.name());
    }
    if (!skill.final_attack_label().empty()) {
      names.insert(skill.final_attack_label());
    }
    if (!skill.buff().magazine().label().empty()) {
      names.insert(skill.buff().magazine().label());
    }
  }
  ASSERT_FALSE(names.empty());
  // The widest each column is sized for (boss_analysis_panel.cc), with the
  // whole fight's damage under 9,999 trillion.
  PlayerBreakdown player;
  for (const std::string& name : names) {
    player.rows.push_back(
        {name, 9.99e15 / static_cast<double>(names.size()), 99999, 99999});
  }
  BossAnalysisPanel panel;
  panel.Open({player}, /*seconds=*/3599.0);
  // The table shows a screenful at a time, so step through every row.
  for (size_t i = 0; i < player.rows.size(); ++i) {
    ExpectFits(panel.Render(), "the damage table");
    panel.OnEvent(ftxui::Event::ArrowDown);
  }
}

// The Soul list with ten of every shard, on an ATT weapon.
TEST_F(ScreenFitTest, SoulList) {
  EquipPrototype sword;
  sword.set_equip_slot(EQUIP_SLOT_PRIMARY_WEAPON);
  sword.mutable_base_stats()->set_attack(100);
  CurrencyPurse purse;
  for (const std::pair<const std::string, ItemPrototype>& entry :
       state_.catalogs.items()) {
    if (entry.second.kind() == ITEM_KIND_SOUL_SHARD) {
      purse.Add(entry.second, kShardsPerSoul);
    }
  }
  EquipInstance item(sword);
  SoulPanel panel;
  panel.SetItem(&item, purse);
  for (size_t i = 0; i < purse.entries().size(); ++i) {
    ExpectFits(panel.Render(/*focused=*/true), "the soul list");
    panel.MoveCursor(1);
  }
}

}  // namespace
}  // namespace ms
