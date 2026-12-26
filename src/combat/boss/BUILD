load("@rules_cc//cc:defs.bzl", "cc_library", "cc_test")

package(default_visibility = ["//visibility:public"])

cc_library(
    name = "battle_analysis",
    srcs = ["battle_analysis.cc"],
    hdrs = ["battle_analysis.h"],
    deps = ["//src/protos:reload_note_proto_cc"],
)

cc_test(
    name = "battle_analysis_test",
    size = "small",
    srcs = ["battle_analysis_test.cc"],
    deps = [
        ":battle_analysis",
        "//src/protos:reload_note_proto_cc",
        "@googletest//:gtest_main",
    ],
)

cc_library(
    name = "boss_timing",
    hdrs = ["boss_timing.h"],
    deps = ["//src/combat:constants"],
)

cc_library(
    name = "arena_spots",
    srcs = ["arena_spots.cc"],
    hdrs = ["arena_spots.h"],
    deps = [
        "//src/protos:boss_proto_cc",
        "//src/protos:mob_proto_cc",
    ],
)

cc_test(
    name = "arena_spots_test",
    size = "small",
    srcs = ["arena_spots_test.cc"],
    deps = [
        ":arena_spots",
        "//src/protos:boss_proto_cc",
        "//src/protos:mob_proto_cc",
        "@googletest//:gtest_main",
    ],
)

cc_library(
    name = "boss_arena",
    srcs = ["boss_arena.cc"],
    hdrs = ["boss_arena.h"],
    deps = [
        ":arena_spots",
        ":phase_rules",
        "//src/combat:damage_ledger",
        "//src/combat:encounter",
        "//src/combat:fight_authority",
        "//src/combat:fight_view",
        "//src/protos:boss_proto_cc",
    ],
)

cc_library(
    name = "boss_run",
    srcs = ["boss_run.cc"],
    hdrs = ["boss_run.h"],
    deps = [
        ":arena_spots",
        ":boss_arena",
        ":boss_timing",
        ":liberation",
        ":phase_rules",
        ":placement",
        "//src:game_state",
        "//src:spawn",
        "//src/character:honor",
        "//src/character/account:guild",
        "//src/combat",
        "//src/combat:constants",
        "//src/combat:damage_breakdown",
        "//src/combat:drop",
        "//src/combat:encounter",
        "//src/combat:fight",
        "//src/combat:fight_authority",
        "//src/combat:loot",
        "//src/combat:pity",
        "//src/protos:boss_options_proto_cc",
        "//src/protos:boss_proto_cc",
        "//src/protos:equip_proto_cc",
        "//src/protos:item_proto_cc",
        "//src/protos:mob_proto_cc",
    ],
)

cc_test(
    name = "boss_run_test",
    size = "small",
    srcs = ["boss_run_test.cc"],
    deps = [
        ":boss_arena",
        ":boss_run",
        "//src:game_state",
        "//src/character:honor",
        "//src/character:skill_placement",
        "//src/character/matrix:hexa_matrix",
        "//src/character/matrix:hyper_stats",
        "//src/combat:test_authority",
        "//src/item:equip_instance",
        "//src/protos:boss_proto_cc",
        "//src/protos:equip_proto_cc",
        "//src/protos:item_proto_cc",
        "//src/protos:mob_proto_cc",
        "//src/protos:skill_proto_cc",
        "//src/testing:prototypes",
        "@googletest//:gtest_main",
    ],
)

cc_library(
    name = "phase_rules",
    srcs = ["phase_rules.cc"],
    hdrs = ["phase_rules.h"],
    deps = [
        "//src/combat:guard_times",
        "//src/protos:boss_proto_cc",
        "//src/protos:mob_proto_cc",
    ],
)

cc_test(
    name = "phase_rules_test",
    size = "small",
    srcs = ["phase_rules_test.cc"],
    deps = [
        ":phase_rules",
        "//src/protos:boss_proto_cc",
        "//src/protos:mob_proto_cc",
        "@googletest//:gtest_main",
    ],
)

cc_library(
    name = "placement",
    srcs = ["placement.cc"],
    hdrs = ["placement.h"],
    deps = ["//src/protos:boss_proto_cc"],
)

cc_test(
    name = "placement_test",
    size = "small",
    srcs = ["placement_test.cc"],
    deps = [
        ":placement",
        "//src/protos:boss_proto_cc",
        "//src/protos:mob_proto_cc",
        "@googletest//:gtest_main",
    ],
)

cc_library(
    name = "liberation",
    srcs = ["liberation.cc"],
    hdrs = ["liberation.h"],
    deps = [
        "//src:game_state",
        "//src/character",
        "//src/character:stat_preset",
        "//src/character/force:symbol",
        "//src/combat:encounter",
        "//src/item",
        "//src/item:equip_instance",
        "//src/protos:equip_proto_cc",
    ],
)

cc_test(
    name = "liberation_test",
    size = "small",
    srcs = ["liberation_test.cc"],
    data = [
        "//data/bosses:all",
        "//data/equip:all",
        "//data/items:all",
        "//data/maps:all",
        "//data/mobs:all",
        "//data/scrolls:all",
        "//data/sets:all",
        "//data/skills:all",
    ],
    deps = [
        ":boss_run",
        ":liberation",
        "//src:game_state",
        "//src/character",
        "//src/combat:encounter",
        "//src/protos:boss_proto_cc",
        "//src/protos:equip_proto_cc",
        "//src/testing:data_files",
        "@googletest//:gtest_main",
    ],
)
