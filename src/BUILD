load("@rules_cc//cc:defs.bzl", "cc_binary", "cc_library", "cc_test")
load("//tools:embed_data.bzl", "embedded_data")

package(default_visibility = ["//visibility:public"])

# The game's data files, compiled in. A shipped build has no data directory
# beside it: the executable is the whole game.
embedded_data(
    name = "embedded_data",
    groups = {
        "//data/bis:all": "EmbeddedBis",
        "//data/bosses:all": "EmbeddedBosses",
        "//data/equip:all": "EmbeddedEquips",
        "//data/items:all": "EmbeddedItems",
        "//data/maps:all": "EmbeddedMaps",
        "//data/mobs:all": "EmbeddedMobs",
        "//data/scrolls:all": "EmbeddedScrolls",
        "//data/sets:all": "EmbeddedSets",
        "//data/skills:all": "EmbeddedSkills",
    },
)

# The switch for a build with no music in it:
#
#   bazelisk build --define=audio=off //src:ms
#
# It carries no tracks and opens no audio device, which is also the only way
# to build without bgm/ present -- the tracks are gitignored, so a fresh clone
# has none.
config_setting(
    name = "audio_off",
    values = {"define": "audio=off"},
)

# The browser build (//web), which plays its music from files the page fetches
# rather than from the binary.
config_setting(
    name = "web",
    constraint_values = ["@platforms//os:emscripten"],
)

cc_library(
    name = "build_config",
    hdrs = ["build_config.h"],
    defines = select({
        ":web": ["MS_WEB"],
        "//conditions:default": [],
    }) + select({
        ":audio_off": ["MS_AUDIO_OFF"],
        "//conditions:default": [],
    }),
)

cc_library(
    name = "proto_loader",
    srcs = ["proto_loader.cc"],
    hdrs = ["proto_loader.h"],
    deps = [
        "//src/protos:bis_proto_cc",
        "//src/protos:boss_proto_cc",
        "//src/protos:equip_proto_cc",
        "//src/protos:equip_set_proto_cc",
        "//src/protos:item_proto_cc",
        "//src/protos:map_proto_cc",
        "//src/protos:mob_proto_cc",
        "//src/protos:scroll_proto_cc",
        "//src/protos:skill_proto_cc",
        "@abseil-cpp//absl/log",
        "@protobuf",
    ],
)

cc_library(
    name = "skill_catalog",
    srcs = ["skill_catalog.cc"],
    hdrs = ["skill_catalog.h"],
    deps = [
        "//src/character:job_branch",
        "//src/character:skill_placement",
        "//src/protos:character_proto_cc",
        "//src/protos:skill_proto_cc",
        "@protobuf",
    ],
)

cc_test(
    name = "skill_catalog_test",
    size = "small",
    srcs = ["skill_catalog_test.cc"],
    deps = [
        ":skill_catalog",
        "//src/character:skill_placement",
        "//src/protos:character_proto_cc",
        "//src/protos:skill_proto_cc",
        "@googletest//:gtest_main",
    ],
)

cc_library(
    name = "catalogs",
    srcs = ["catalogs.cc"],
    hdrs = ["catalogs.h"],
    deps = [
        ":skill_catalog",
        "//src/item",
        "//src/item/upgrade:soul",
        "//src/protos:bis_proto_cc",
        "//src/protos:boss_proto_cc",
        "//src/protos:equip_proto_cc",
        "//src/protos:equip_set_proto_cc",
        "//src/protos:item_proto_cc",
        "//src/protos:map_proto_cc",
        "//src/protos:mob_proto_cc",
        "//src/protos:scroll_proto_cc",
        "//src/protos:skill_proto_cc",
    ],
)

cc_test(
    name = "catalogs_test",
    size = "small",
    srcs = ["catalogs_test.cc"],
    deps = [
        ":catalogs",
        "//src/character:skill_placement",
        "//src/protos:boss_proto_cc",
        "//src/protos:character_proto_cc",
        "//src/protos:equip_proto_cc",
        "//src/protos:item_proto_cc",
        "//src/protos:skill_proto_cc",
        "@googletest//:gtest_main",
    ],
)

cc_library(
    name = "embedded_catalogs",
    srcs = ["embedded_catalogs.cc"],
    hdrs = ["embedded_catalogs.h"],
    deps = [
        ":catalogs",
        ":embedded_data",
        ":proto_loader",
        "//src/protos:bis_proto_cc",
        "//src/protos:boss_proto_cc",
        "//src/protos:equip_proto_cc",
        "//src/protos:equip_set_proto_cc",
        "//src/protos:item_proto_cc",
        "//src/protos:map_proto_cc",
        "//src/protos:mob_proto_cc",
        "//src/protos:scroll_proto_cc",
        "//src/protos:skill_proto_cc",
    ],
)

cc_library(
    name = "spawn",
    hdrs = ["spawn.h"],
    deps = ["//src/protos:mob_proto_cc"],
)

cc_library(
    name = "map_level",
    srcs = ["map_level.cc"],
    hdrs = ["map_level.h"],
    deps = [
        ":spawn",
        "//src/protos:map_proto_cc",
        "//src/protos:mob_proto_cc",
    ],
)

cc_test(
    name = "spawn_test",
    size = "small",
    srcs = ["spawn_test.cc"],
    deps = [
        ":spawn",
        "//src/protos:mob_proto_cc",
        "@googletest//:gtest_main",
    ],
)

cc_library(
    name = "map_force",
    srcs = ["map_force.cc"],
    hdrs = ["map_force.h"],
    deps = [
        ":skill_catalog",
        "//src/character",
        "//src/character:character_stats",
        "//src/character:stat_preset",
        "//src/character/force:arcane_force",
        "//src/character/force:sacred_power",
        "//src/protos:boss_proto_cc",
        "//src/protos:map_proto_cc",
        "//src/protos:skill_proto_cc",
    ],
)

cc_test(
    name = "map_force_test",
    size = "small",
    srcs = ["map_force_test.cc"],
    deps = [
        ":map_force",
        "//src/character",
        "//src/character:stat_preset",
        "//src/protos:boss_proto_cc",
        "//src/protos:character_proto_cc",
        "//src/protos:map_proto_cc",
        "@googletest//:gtest_main",
    ],
)

cc_test(
    name = "map_level_test",
    size = "small",
    srcs = ["map_level_test.cc"],
    deps = [
        ":map_level",
        "//src/protos:map_proto_cc",
        "//src/protos:mob_proto_cc",
        "@googletest//:gtest_main",
    ],
)

cc_library(
    name = "account",
    srcs = ["account.cc"],
    hdrs = ["account.h"],
    deps = [
        "//src/item:bank",
        "//src/protos:account_proto_cc",
        "//src/protos:achievement_proto_cc",
        "//src/protos:equip_proto_cc",
        "//src/protos:item_proto_cc",
        "//src/protos:keybinds_proto_cc",
    ],
)

cc_test(
    name = "account_test",
    size = "small",
    srcs = ["account_test.cc"],
    deps = [
        ":account",
        "//src/protos:account_proto_cc",
        "//src/protos:achievement_proto_cc",
        "@googletest//:gtest_main",
    ],
)

cc_library(
    name = "achievement",
    srcs = ["achievement.cc"],
    hdrs = ["achievement.h"],
    deps = [
        ":game_state",
        "//src/character/account:familiar",
        "//src/character/account:guild",
        "//src/character/account:legion",
        "//src/character/force:symbol",
        "//src/protos:achievement_proto_cc",
        "//src/protos:character_proto_cc",
        "//src/protos:equip_proto_cc",
        "//src/protos:save_proto_cc",
        "//src/protos:skill_proto_cc",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/types:span",
        "@protobuf",
    ],
)

cc_test(
    name = "achievement_test",
    size = "small",
    srcs = ["achievement_test.cc"],
    deps = [
        ":achievement",
        ":game_state",
        "//src/character/account:familiar",
        "//src/protos:achievement_proto_cc",
        "//src/protos:boss_proto_cc",
        "//src/protos:character_proto_cc",
        "//src/protos:equip_proto_cc",
        "//src/protos:save_proto_cc",
        "//src/protos:skill_proto_cc",
        "@googletest//:gtest_main",
    ],
)

cc_library(
    name = "roster",
    srcs = ["roster.cc"],
    hdrs = ["roster.h"],
    deps = [
        ":game_state",
        "//src/character:job_name",
        "//src/protos:save_proto_cc",
    ],
)

cc_test(
    name = "roster_test",
    size = "small",
    srcs = ["roster_test.cc"],
    deps = [
        ":game_state",
        ":roster",
        "//src/character",
        "//src/protos:character_proto_cc",
        "//src/protos:save_proto_cc",
        "@googletest//:gtest_main",
    ],
)

cc_library(
    name = "game_state",
    srcs = [
        "bis_search.cc",
        "game_seeding.cc",
        "game_seeding.h",
        "game_state.cc",
    ],
    hdrs = [
        "bis_search.h",
        "game_state.h",
    ],
    deps = [
        ":account",
        "//src/character",
        "//src/character:character_stats",
        "//src/character:consumables",
        "//src/character:exp_table",
        "//src/character:honor",
        "//src/character:inner_ability",
        "//src/character:job_branch",
        "//src/character:job_name",
        "//src/character:max_character",
        "//src/character:progression",
        "//src/character:set_pieces",
        "//src/character:stat_preset",
        "//src/character/account:familiar",
        "//src/character/account:guild",
        "//src/character/account:legion",
        "//src/character/account:link",
        "//src/character/force:sacred_power",
        "//src/character/force:symbol",
        "//src/character/matrix:hexa_matrix",
        "//src/character/matrix:hexa_stat",
        "//src/item",
        "//src/item:equip_instance",
        "//src/item:equip_stats",
        "//src/item:inventory",
        "//src/item:shop",
        "//src/item/upgrade:flame",
        "//src/item/upgrade:potential",
        "//src/item/upgrade:soul",
        "//src/protos:achievement_proto_cc",
        "//src/protos:bis_proto_cc",
        "//src/protos:boss_options_proto_cc",
        "//src/protos:boss_proto_cc",
        "//src/protos:character_proto_cc",
        "//src/protos:equip_proto_cc",
        "//src/protos:item_proto_cc",
        "//src/protos:map_proto_cc",
        "//src/protos:mob_proto_cc",
        "//src/protos:save_proto_cc",
        "//src/protos:scroll_proto_cc",
        "//src/protos:skill_proto_cc",
    ],
)

cc_binary(
    name = "ms",
    srcs = ["main.cc"],
    linkopts = select({
        ":web": [
            # main() runs on a worker, so the game's loop can block while the
            # page's own thread stays free to draw and take keys.
            "-sPROXY_TO_PTHREAD",
            "-sALLOW_MEMORY_GROWTH",
            # So the page hears when the game stops, and can say why.
            "-sEXIT_RUNTIME",
            # Chrome keeps a shared heap resident whole, used or not: 256MB
            # cost 140MB a tab. A Lv261 save grows it to 55MB.
            "-sINITIAL_MEMORY=32MB",
            "-sSTACK_SIZE=8MB",
            "-sDEFAULT_PTHREAD_STACK_SIZE=4MB",
            "-sEXPORTED_RUNTIME_METHODS=FS,IDBFS,UTF8ToString,addRunDependency,removeRunDependency",
            "-sEXPORTED_FUNCTIONS=_main,_ftxui_on_resize,_ftxui_on_input",
            "-sMODULARIZE",
            "-sEXPORT_NAME=createGame",
            "-sENVIRONMENT=web,worker",
            "-lidbfs.js",
        ],
        "//conditions:default": [],
    }),
    deps = [
        ":build_config",
        ":embedded_data",
        ":game_state",
        ":proto_loader",
        "//src/character:exp_table",
        "//src/combat:bis_rate",
        "//src/combat:offline",
        "//src/frontend:tui",
        "//src/item",
        "//src/item:equip_instance",
        "//src/multiplayer:protocol",
        "//src/protos:boss_proto_cc",
        "//src/protos:character_proto_cc",
        "//src/protos:equip_proto_cc",
        "//src/protos:equip_set_proto_cc",
        "//src/protos:map_proto_cc",
        "//src/protos:mob_proto_cc",
        "//src/protos:reload_note_proto_cc",
        "//src/protos:scroll_proto_cc",
        "//src/protos:skill_proto_cc",
        "//src/save",
        "//src/web:page",
        "@abseil-cpp//absl/flags:flag",
        "@abseil-cpp//absl/flags:parse",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/strings",
    ],
)

# The version for the game to show. tools/bump_version.sh raises it.
genrule(
    name = "version_h",
    srcs = ["version.txt"],
    outs = ["version.h"],
    cmd = "echo \"inline constexpr char kGameVersion[] = \\\"$$(cat $<)\\\";\" > $@",
)

cc_library(
    name = "version",
    hdrs = [":version_h"],
)

cc_test(
    name = "proto_loader_test",
    size = "small",
    srcs = ["proto_loader_test.cc"],
    deps = [
        ":proto_loader",
        "//src/protos:equip_proto_cc",
        "//src/protos:item_proto_cc",
        "//src/protos:map_proto_cc",
        "//src/protos:mob_proto_cc",
        "@googletest//:gtest_main",
    ],
)

cc_test(
    name = "game_state_test",
    size = "small",
    srcs = ["game_state_test.cc"],
    deps = [
        ":game_state",
        "//src/character",
        "//src/character:consumables",
        "//src/character:exp_table",
        "//src/character:honor",
        "//src/character:max_character",
        "//src/character:progression",
        "//src/character:stat_preset",
        "//src/character/account:legion",
        "//src/character/force:sacred_power",
        "//src/character/force:symbol",
        "//src/character/matrix:hexa_matrix",
        "//src/character/matrix:hexa_stat",
        "//src/character/matrix:hyper_stats",
        "//src/character/matrix:v_matrix",
        "//src/item",
        "//src/item:equip_instance",
        "//src/item/upgrade:flame",
        "//src/item/upgrade:potential",
        "//src/item/upgrade:soul",
        "//src/protos:boss_proto_cc",
        "//src/protos:character_proto_cc",
        "//src/protos:equip_proto_cc",
        "//src/protos:item_proto_cc",
        "//src/protos:legion_proto_cc",
        "//src/protos:map_proto_cc",
        "//src/protos:mob_proto_cc",
        "//src/protos:save_proto_cc",
        "//src/protos:scroll_proto_cc",
        "@googletest//:gtest_main",
    ],
)

cc_library(
    name = "sacred_dailies",
    srcs = ["sacred_dailies.cc"],
    hdrs = ["sacred_dailies.h"],
    deps = [
        ":game_state",
        "//src/character:consumables",
        "//src/character:progression",
        "//src/character/force:sacred_power",
        "//src/character/force:symbol",
        "//src/combat:clear_time",
        "//src/combat:constants",
        "//src/combat:encounter",
        "//src/protos:equip_proto_cc",
        "//src/save",
    ],
)

cc_test(
    name = "sacred_dailies_test",
    size = "small",
    srcs = ["sacred_dailies_test.cc"],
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
        ":game_state",
        ":roster",
        ":sacred_dailies",
        "//src/save",
        "//src/testing:data_files",
        "@googletest//:gtest_main",
    ],
)
