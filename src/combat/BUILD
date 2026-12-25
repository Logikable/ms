load("@rules_cc//cc:defs.bzl", "cc_library", "cc_test")

package(default_visibility = ["//visibility:public"])

cc_library(
    name = "constants",
    hdrs = ["constants.h"],
)

cc_library(
    name = "fight_view",
    hdrs = ["fight_view.h"],
)

cc_library(
    name = "damage_breakdown",
    srcs = ["damage_breakdown.cc"],
    hdrs = ["damage_breakdown.h"],
)

cc_test(
    name = "damage_breakdown_test",
    size = "small",
    srcs = ["damage_breakdown_test.cc"],
    deps = [
        ":damage_breakdown",
        "@googletest//:gtest_main",
    ],
)

cc_library(
    name = "damage_ledger",
    srcs = ["damage_ledger.cc"],
    hdrs = ["damage_ledger.h"],
    deps = [":damage"],
)

cc_library(
    name = "damage",
    srcs = ["damage.cc"],
    hdrs = ["damage.h"],
    deps = [
        ":constants",
        "//src/character:job_branch",
        "//src/protos:character_proto_cc",
        "//src/protos:equip_proto_cc",
        "//src/protos:mob_proto_cc",
        "//src/protos:skill_proto_cc",
        "@protobuf",
    ],
)

cc_test(
    name = "damage_test",
    size = "small",
    srcs = ["damage_test.cc"],
    deps = [
        ":damage",
        "//src/character",
        "//src/protos:character_proto_cc",
        "//src/protos:equip_proto_cc",
        "//src/protos:mob_proto_cc",
        "//src/protos:skill_proto_cc",
        "@googletest//:gtest_main",
    ],
)

cc_library(
    name = "loot",
    srcs = ["loot.cc"],
    hdrs = ["loot.h"],
    deps = ["//src/protos:mob_proto_cc"],
)

cc_library(
    name = "pity",
    srcs = ["pity.cc"],
    hdrs = ["pity.h"],
    deps = [
        "//src/protos:account_proto_cc",
        "//src/protos:mob_proto_cc",
        "@protobuf",
    ],
)

cc_test(
    name = "pity_test",
    srcs = ["pity_test.cc"],
    deps = [
        ":pity",
        "@googletest//:gtest_main",
    ],
)

cc_library(
    name = "drop",
    srcs = ["drop.cc"],
    hdrs = ["drop.h"],
    deps = [
        "//src:game_state",
        "//src/protos:equip_proto_cc",
        "//src/protos:item_proto_cc",
        "//src/protos:mob_proto_cc",
        "//src/protos:scroll_proto_cc",
    ],
)

cc_test(
    name = "drop_test",
    size = "small",
    srcs = ["drop_test.cc"],
    deps = [
        ":drop",
        "//src:game_state",
        "//src/protos:equip_proto_cc",
        "//src/protos:item_proto_cc",
        "//src/protos:map_proto_cc",
        "//src/protos:mob_proto_cc",
        "//src/protos:scroll_proto_cc",
        "@googletest//:gtest_main",
    ],
)

cc_test(
    name = "loot_test",
    size = "small",
    srcs = ["loot_test.cc"],
    deps = [
        ":loot",
        "//src/protos:mob_proto_cc",
        "@googletest//:gtest_main",
    ],
)

cc_library(
    name = "combat",
    srcs = ["combat.cc"],
    hdrs = ["combat.h"],
    deps = [
        ":drop",
        ":encounter",
        ":fight",
        ":loot",
        "//src:fidelity_config",
        "//src:game_state",
        "//src/character",
        "//src/character:consumables",
        "//src/character:honor",
        "//src/character/matrix:sol_erda",
        "//src/character/matrix:v_matrix",
        "//src/item:equip_instance",
        "//src/protos:equip_proto_cc",
        "//src/protos:item_proto_cc",
        "//src/protos:mob_proto_cc",
    ],
)

cc_test(
    name = "combat_test",
    size = "small",
    srcs = ["combat_test.cc"],
    deps = [
        ":combat",
        ":encounter",
        ":fight",
        ":loot",
        "//src:game_state",
        "//src/character:consumables",
        "//src/character:exp_table",
        "//src/character:honor",
        "//src/character/account:familiar",
        "//src/character/matrix:sol_erda",
        "//src/character/matrix:v_matrix",
        "//src/item",
        "//src/item:equip_instance",
        "//src/protos:equip_proto_cc",
        "//src/protos:item_proto_cc",
        "//src/protos:map_proto_cc",
        "//src/protos:mob_proto_cc",
        "//src/testing:prototypes",
        "@googletest//:gtest_main",
    ],
)

cc_library(
    name = "fight_authority",
    hdrs = ["fight_authority.h"],
    deps = [
        ":damage_breakdown",
        ":fight",
        "//src/protos:mob_proto_cc",
    ],
)

# A shared fight a test drives by hand, for both ends of one: the run that
# follows it and the panel that draws it.
cc_library(
    name = "test_authority",
    testonly = True,
    hdrs = ["test_authority.h"],
    deps = [":fight_authority"],
)

cc_library(
    name = "offline",
    srcs = ["offline.cc"],
    hdrs = ["offline.h"],
    deps = [
        ":combat",
        ":encounter",
        ":fight",
        "//src:game_state",
        "//src/character",
        "//src/character:consumables",
        "//src/protos:map_proto_cc",
    ],
)

cc_test(
    name = "offline_test",
    size = "small",
    srcs = ["offline_test.cc"],
    deps = [
        ":combat",
        ":encounter",
        ":offline",
        "//src:game_state",
        "//src/character:consumables",
        "//src/item:equip_instance",
        "//src/protos:equip_proto_cc",
        "//src/protos:item_proto_cc",
        "//src/protos:map_proto_cc",
        "//src/protos:mob_proto_cc",
        "//src/testing:prototypes",
        "@googletest//:gtest_main",
    ],
)

cc_library(
    name = "encounter",
    srcs = ["encounter.cc"],
    hdrs = ["encounter.h"],
    deps = [
        ":constants",
        ":damage",
        "//src:build_config",
        "//src:game_state",
        "//src:map_force",
        "//src:spawn",
        "//src/character",
        "//src/character:character_stats",
        "//src/character:consumables",
        "//src/character:progression",
        "//src/character:stat_preset",
        "//src/character/force:arcane_force",
        "//src/character/matrix:hyper_stats",
        "//src/item:equip_instance",
        "//src/protos:boss_proto_cc",
        "//src/protos:character_proto_cc",
        "//src/protos:equip_proto_cc",
        "//src/protos:map_proto_cc",
        "//src/protos:mob_proto_cc",
        "//src/protos:skill_proto_cc",
        "@protobuf",
    ],
)

cc_test(
    name = "encounter_test",
    size = "small",
    srcs = ["encounter_test.cc"],
    data = ["//data/skills:all"],
    deps = [
        ":constants",
        ":encounter",
        "//src:build_config",
        "//src:game_state",
        "//src/character:character_stats",
        "//src/character:consumables",
        "//src/character:progression",
        "//src/character/force:symbol",
        "//src/character/matrix:hexa_matrix",
        "//src/character/matrix:hyper_stats",
        "//src/character/matrix:sol_erda",
        "//src/item:equip_instance",
        "//src/protos:boss_proto_cc",
        "//src/protos:equip_proto_cc",
        "//src/protos:map_proto_cc",
        "//src/protos:mob_proto_cc",
        "//src/protos:skill_proto_cc",
        "//src/testing:data_files",
        "@googletest//:gtest_main",
    ],
)

cc_library(
    name = "fight",
    srcs = [
        "fight.cc",
        "fight_buffs.cc",
        "fight_choice.cc",
        "fight_states.cc",
    ],
    hdrs = ["fight.h"],
    deps = [
        ":constants",
        ":damage_ledger",
        ":encounter",
        ":fight_view",
        ":guard_times",
        "//src/protos:mob_proto_cc",
    ],
)

cc_library(
    name = "guard_times",
    srcs = ["guard_times.cc"],
    hdrs = ["guard_times.h"],
)

cc_library(
    name = "clear_time",
    srcs = ["clear_time.cc"],
    hdrs = ["clear_time.h"],
    deps = [
        ":encounter",
        ":fight",
    ],
)

cc_test(
    name = "clear_time_test",
    size = "small",
    srcs = ["clear_time_test.cc"],
    deps = [
        ":clear_time",
        ":encounter",
        "//src/protos:mob_proto_cc",
        "@googletest//:gtest_main",
    ],
)

cc_library(
    name = "bis_rate",
    srcs = ["bis_rate.cc"],
    hdrs = ["bis_rate.h"],
    deps = [
        ":encounter",
        ":measure",
        "//src:game_state",
        "//src/character:max_character",
        "//src/protos:boss_proto_cc",
        "//src/protos:mob_proto_cc",
    ],
)

cc_library(
    name = "measure",
    srcs = ["measure.cc"],
    hdrs = ["measure.h"],
    deps = [
        ":constants",
        ":encounter",
        ":fight",
        "@abseil-cpp//absl/algorithm:container",
    ],
)

cc_test(
    name = "measure_test",
    size = "small",
    srcs = ["measure_test.cc"],
    deps = [
        ":encounter",
        ":measure",
        "//src/protos:mob_proto_cc",
        "@googletest//:gtest_main",
    ],
)

cc_test(
    name = "fight_rules_test",
    size = "small",
    srcs = ["fight_rules_test.cc"],
    deps = [
        ":encounter",
        ":fight",
        "//src/protos:mob_proto_cc",
        "@googletest//:gtest_main",
    ],
)

cc_test(
    name = "fight_test",
    size = "small",
    srcs = ["fight_test.cc"],
    deps = [
        ":damage_ledger",
        ":encounter",
        ":fight",
        "//src/protos:mob_proto_cc",
        "@googletest//:gtest_main",
    ],
)
