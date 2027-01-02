#include "src/character/set_pieces.h"

#include <array>
#include <cstddef>
#include <string>
#include <vector>

#include "src/character/job_branch.h"
#include "src/protos/character.pb.h"
#include "src/protos/equip.pb.h"

namespace ms {
namespace {

struct JobSetItems {
  Job job;
  const char* fafnir;
  const char* princess_no;
  const char* absolab;
  const char* arcane;
};

constexpr JobSetItems kJobItems[] = {
    {JOB_HERO, "fafnir_battle_cleaver", "princess_nos_medal",
     "absolab_broad_axe", "arcane_umbra_two_handed_axe"},
    {JOB_PALADIN, "fafnir_lightning_striker", "princess_nos_rosary",
     "absolab_broad_hammer", "arcane_umbra_two_handed_hammer"},
    {JOB_DARK_KNIGHT, "fafnir_brionak", "princess_nos_flower_chain",
     "absolab_piercing_spear", "arcane_umbra_spear"},
    {JOB_BOW_MASTER, "fafnir_wind_chaser", "princess_nos_feather",
     "absolab_sureshot_bow", "arcane_umbra_bow"},
    {JOB_MARKSMAN, "fafnir_windwing_shooter", "princess_nos_wreath",
     "absolab_crossbow", "arcane_umbra_crossbow"},
    {JOB_FIRE_POISON_ARCH_MAGE, "fafnir_mana_crown",
     "princess_nos_flaming_book", "absolab_spellsong_staff",
     "arcane_umbra_staff"},
    {JOB_ICE_LIGHTNING_ARCH_MAGE, "fafnir_mana_crown", "princess_nos_damp_book",
     "absolab_spellsong_staff", "arcane_umbra_staff"},
    {JOB_BISHOP, "fafnir_mana_crown", "princess_nos_golden_book",
     "absolab_spellsong_staff", "arcane_umbra_staff"},
    {JOB_NIGHT_LORD, "fafnir_risk_holder", "princess_nos_charm",
     "absolab_revenge_guard", "arcane_umbra_guards"},
    {JOB_SHADOWER, "fafnir_damascus", "princess_nos_purple_shadow",
     "absolab_blade_lord", "arcane_umbra_dagger"},
    {JOB_DEMON_SLAYER_IV, "fafnir_twin_cleaver", "princess_nos_accursed_shield",
     "absolab_axe", "arcane_umbra_axe"},
};

struct BranchSetItems {
  JobBranch branch;
  const char* slug;
  const char* absolab_branch;
  const char* absolab_hat;
  const char* mitras_rage;
  const char* cursed_spellbook;
  std::array<const char*, 3> root_abyss;
  std::array<const char*, 4> eternal;
};

constexpr BranchSetItems kBranchItems[] = {
    {JobBranch::kWarrior,
     "knight",
     "knight",
     "helm",
     "mitras_rage_warrior",
     "cursed_red_spellbook",
     {"royal_warrior_helm", "eagle_eye_warrior_armor", "trixter_warrior_pants"},
     {"eternal_knight_helm", "eternal_knight_armor", "eternal_knight_pants",
      "eternal_knight_shoulder"}},
    {JobBranch::kArcher,
     "archer",
     "archer",
     "hood",
     "mitras_rage_bowman",
     "cursed_green_spellbook",
     {"royal_ranger_beret", "eagle_eye_ranger_cowl", "trixter_ranger_pants"},
     {"eternal_archer_hat", "eternal_archer_hood", "eternal_archer_pants",
      "eternal_archer_shoulder"}},
    {JobBranch::kMagician,
     "mage",
     "mage",
     "crown",
     "mitras_rage_magician",
     "cursed_blue_spellbook",
     {"royal_dunwitch_hat", "eagle_eye_dunwitch_robe",
      "trixter_dunwitch_pants"},
     {"eternal_mage_hat", "eternal_mage_robe", "eternal_mage_pants",
      "eternal_mage_shoulder"}},
    {JobBranch::kRogue,
     "thief",
     "bandit",
     "cap",
     "mitras_rage_thief",
     "cursed_yellow_spellbook",
     {"royal_assassin_hood", "eagle_eye_assassin_shirt",
      "trixter_assassin_pants"},
     {"eternal_thief_bandana", "eternal_thief_shirt", "eternal_thief_pants",
      "eternal_thief_shoulder"}},
};

constexpr EquipSlot kArmourSlots[7] = {
    EQUIP_SLOT_HAT,    EQUIP_SLOT_TOP,  EQUIP_SLOT_BOTTOM,  EQUIP_SLOT_SHOES,
    EQUIP_SLOT_GLOVES, EQUIP_SLOT_CAPE, EQUIP_SLOT_SHOULDER};
constexpr const char* kAbsoLabParts[7] = {nullptr,  "armor", "pants",   "shoes",
                                          "gloves", "cape",  "shoulder"};
constexpr const char* kArcaneParts[7] = {"hat",    "suit", "pants",   "shoes",
                                         "gloves", "cape", "shoulder"};
constexpr EquipSlot kEternalCoreSlots[4] = {
    EQUIP_SLOT_HAT, EQUIP_SLOT_TOP, EQUIP_SLOT_BOTTOM, EQUIP_SLOT_SHOULDER};
constexpr EquipSlot kEternalLimbSlots[3] = {EQUIP_SLOT_SHOES, EQUIP_SLOT_GLOVES,
                                            EQUIP_SLOT_CAPE};
constexpr const char* kEternalLimbParts[3] = {"shoes", "gloves", "cape"};

const JobSetItems* JobItemsFor(Job job) {
  for (const JobSetItems& row : kJobItems) {
    if (row.job == job) {
      return &row;
    }
  }
  return nullptr;
}

const BranchSetItems* BranchItemsFor(Job job) {
  const JobBranch branch = BranchOf(job);
  for (const BranchSetItems& row : kBranchItems) {
    if (row.branch == branch) {
      return &row;
    }
  }
  return nullptr;
}

template <size_t N>
int SlotIndexIn(const EquipSlot (&slots)[N], EquipSlot slot) {
  for (size_t i = 0; i < N; ++i) {
    if (slots[i] == slot) {
      return static_cast<int>(i);
    }
  }
  return -1;
}

std::string AbsoLabPiece(const BranchSetItems& row, size_t index) {
  const char* part = index == 0 ? row.absolab_hat : kAbsoLabParts[index];
  return std::string("absolab_") + row.absolab_branch + "_" + part;
}

std::string ArcanePiece(const BranchSetItems& row, size_t index) {
  return std::string("arcane_umbra_") + row.slug + "_" + kArcaneParts[index];
}

std::string EternalLimbPiece(const BranchSetItems& row, size_t index) {
  return std::string("eternal_") + row.slug + "_" + kEternalLimbParts[index];
}

}  // namespace

std::vector<std::string> RootAbyssArmour(Job job) {
  const BranchSetItems* row = BranchItemsFor(job);
  return row == nullptr ? std::vector<std::string>{}
                        : std::vector<std::string>(row->root_abyss.begin(),
                                                   row->root_abyss.end());
}

std::string RootAbyssWeapon(Job job) {
  const JobSetItems* row = JobItemsFor(job);
  return row == nullptr ? "" : row->fafnir;
}

std::vector<std::string> PrincessNoSecondary(Job job) {
  const JobSetItems* row = JobItemsFor(job);
  return row == nullptr ? std::vector<std::string>{}
                        : std::vector<std::string>{row->princess_no};
}

std::string AbsoLabWeapon(Job job) {
  const JobSetItems* row = JobItemsFor(job);
  return row == nullptr ? "" : row->absolab;
}

std::vector<std::string> AbsoLabArmour(Job job) {
  const BranchSetItems* row = BranchItemsFor(job);
  if (row == nullptr) {
    return {};
  }
  std::vector<std::string> names;
  names.reserve(7);
  for (size_t i = 0; i < 7; ++i) {
    names.push_back(AbsoLabPiece(*row, i));
  }
  return names;
}

std::string ArcaneUmbraWeapon(Job job) {
  const JobSetItems* row = JobItemsFor(job);
  return row == nullptr ? "" : row->arcane;
}

std::vector<std::string> ArcaneUmbraArmour(Job job) {
  const BranchSetItems* row = BranchItemsFor(job);
  if (row == nullptr) {
    return {};
  }
  std::vector<std::string> names;
  names.reserve(7);
  for (size_t i = 0; i < 7; ++i) {
    names.push_back(ArcanePiece(*row, i));
  }
  return names;
}

std::vector<std::string> EternalArmour(Job job) {
  const BranchSetItems* row = BranchItemsFor(job);
  return row == nullptr ? std::vector<std::string>{}
                        : std::vector<std::string>(row->eternal.begin(),
                                                   row->eternal.end());
}

std::vector<std::string> EternalLimbArmour(Job job) {
  const BranchSetItems* row = BranchItemsFor(job);
  if (row == nullptr) {
    return {};
  }
  std::vector<std::string> names;
  names.reserve(3);
  for (size_t i = 0; i < 3; ++i) {
    names.push_back(EternalLimbPiece(*row, i));
  }
  return names;
}

std::string MitrasRage(Job job) {
  const BranchSetItems* row = BranchItemsFor(job);
  return row == nullptr ? "" : row->mitras_rage;
}

std::string CursedSpellbook(Job job) {
  const BranchSetItems* row = BranchItemsFor(job);
  return row == nullptr ? "" : row->cursed_spellbook;
}

std::string SetPieceFor(SetFamily family, EquipSlot slot, Job job) {
  if (family == SetFamily::kPrincessNo) {
    const JobSetItems* row = JobItemsFor(job);
    return slot == EQUIP_SLOT_SECONDARY && row != nullptr ? row->princess_no
                                                          : "";
  }
  const BranchSetItems* branch = BranchItemsFor(job);
  switch (family) {
    case SetFamily::kRootAbyss: {
      if (slot == EQUIP_SLOT_PRIMARY_WEAPON) {
        return RootAbyssWeapon(job);
      }
      const int idx = SlotIndexIn(kArmourSlots, slot);
      return branch != nullptr && idx >= 0 && idx < 3 ? branch->root_abyss[idx]
                                                      : "";
    }
    case SetFamily::kAbsoLab: {
      if (slot == EQUIP_SLOT_PRIMARY_WEAPON) {
        return AbsoLabWeapon(job);
      }
      const int idx = SlotIndexIn(kArmourSlots, slot);
      return branch != nullptr && idx >= 0 ? AbsoLabPiece(*branch, idx) : "";
    }
    case SetFamily::kArcaneUmbra: {
      if (slot == EQUIP_SLOT_PRIMARY_WEAPON) {
        return ArcaneUmbraWeapon(job);
      }
      const int idx = SlotIndexIn(kArmourSlots, slot);
      return branch != nullptr && idx >= 0 ? ArcanePiece(*branch, idx) : "";
    }
    case SetFamily::kMitrasRage:
      return slot == EQUIP_SLOT_EMBLEM && branch != nullptr
                 ? branch->mitras_rage
                 : "";
    case SetFamily::kCursedSpellbook:
      return slot == EQUIP_SLOT_POCKET && branch != nullptr
                 ? branch->cursed_spellbook
                 : "";
    case SetFamily::kEternal: {
      if (branch == nullptr) {
        return "";
      }
      if (const int idx = SlotIndexIn(kEternalCoreSlots, slot); idx >= 0) {
        return branch->eternal[idx];
      }
      if (const int idx = SlotIndexIn(kEternalLimbSlots, slot); idx >= 0) {
        return EternalLimbPiece(*branch, idx);
      }
      return "";
    }
    case SetFamily::kPrincessNo:
      break;
  }
  return "";
}

}  // namespace ms
