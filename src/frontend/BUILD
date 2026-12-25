load("@rules_cc//cc:defs.bzl", "cc_library", "cc_test")

package(default_visibility = ["//visibility:public"])

cc_library(
    name = "types",
    hdrs = ["types.h"],
    deps = [
        "//src/item:equip_instance",
    ],
)

cc_library(
    name = "item_ref",
    srcs = ["item_ref.cc"],
    hdrs = ["item_ref.h"],
    deps = [
        "//src/character",
        "//src/item",
        "//src/item:equip_instance",
        "//src/item:ring_box",
        "//src/item/upgrade:flame",
        "//src/item/upgrade:potential",
        "//src/item/upgrade:soul",
        "//src/protos:equip_proto_cc",
        "//src/protos:scroll_proto_cc",
    ],
)

cc_test(
    name = "item_ref_test",
    size = "small",
    srcs = ["item_ref_test.cc"],
    deps = [
        ":item_ref",
        "//src/frontend/testing:panel_test_base",
        "@googletest//:gtest_main",
    ],
)

cc_library(
    name = "keybinds",
    srcs = ["keybinds.cc"],
    hdrs = ["keybinds.h"],
    deps = [
        "//src/protos:keybinds_proto_cc",
        "@ftxui//:component",
    ],
)

cc_test(
    name = "keybinds_test",
    size = "small",
    srcs = ["keybinds_test.cc"],
    deps = [
        ":keybinds",
        "//src/frontend/widgets/text:text_field",
        "//src/protos:keybinds_proto_cc",
        "@ftxui//:component",
        "@googletest//:gtest_main",
    ],
)

cc_library(
    name = "panel_widths",
    hdrs = ["panel_widths.h"],
)

cc_library(
    name = "placement",
    srcs = ["placement.cc"],
    hdrs = ["placement.h"],
    deps = [
        "//src/frontend/widgets:chrome",
        "@ftxui//:dom",
    ],
)

cc_test(
    name = "placement_test",
    size = "small",
    srcs = ["placement_test.cc"],
    deps = [
        ":placement",
        "//src/frontend/testing:screen_text",
        "//src/frontend/widgets:chrome",
        "@ftxui//:dom",
        "@ftxui//:screen",
        "@googletest//:gtest_main",
    ],
)

cc_library(
    name = "main_layout",
    srcs = ["main_layout.cc"],
    hdrs = ["main_layout.h"],
    deps = [
        ":panel_widths",
        "@ftxui//:dom",
    ],
)

cc_test(
    name = "main_layout_test",
    size = "small",
    srcs = ["main_layout_test.cc"],
    deps = [
        ":main_layout",
        ":panel_widths",
        "@ftxui//:dom",
        "@ftxui//:screen",
        "@googletest//:gtest_main",
    ],
)

cc_library(
    name = "notification_box",
    srcs = ["notification_box.cc"],
    hdrs = ["notification_box.h"],
    deps = [
        "//src/frontend/widgets:chrome",
        "//src/frontend/widgets/text:colors",
        "@ftxui//:dom",
    ],
)

cc_test(
    name = "notification_box_test",
    size = "small",
    srcs = ["notification_box_test.cc"],
    deps = [
        ":notification_box",
        "//src/frontend/testing:screen_text",
        "@ftxui//:dom",
        "@ftxui//:screen",
        "@googletest//:gtest_main",
    ],
)

cc_library(
    name = "celebration",
    srcs = ["celebration.cc"],
    hdrs = ["celebration.h"],
    deps = [
        ":types",
        "//src/character:honor",
        "//src/character:progression",
        "//src/frontend/cards:advancement_card",
        "//src/frontend/cards:death_card",
        "//src/frontend/cards:level_up_card",
        "//src/protos:character_proto_cc",
        "@ftxui//:dom",
    ],
)

cc_test(
    name = "celebration_test",
    size = "small",
    srcs = ["celebration_test.cc"],
    deps = [
        ":celebration",
        ":types",
        "//src/character:honor",
        "//src/character:inner_ability",
        "//src/character:progression",
        "//src/frontend/testing:screen_text",
        "@ftxui//:dom",
        "@ftxui//:screen",
        "@googletest//:gtest_main",
    ],
)

cc_library(
    name = "progress_watcher",
    srcs = ["progress_watcher.cc"],
    hdrs = ["progress_watcher.h"],
    deps = [
        "//src/character",
        "//src/protos:character_proto_cc",
    ],
)

cc_test(
    name = "progress_watcher_test",
    size = "small",
    srcs = ["progress_watcher_test.cc"],
    deps = [
        ":progress_watcher",
        "//src/character",
        "//src/protos:character_proto_cc",
        "@googletest//:gtest_main",
    ],
)

cc_library(
    name = "tui",
    srcs = ["tui.cc"],
    hdrs = ["tui.h"],
    deps = [
        ":celebration",
        ":keybinds",
        ":main_layout",
        ":placement",
        ":progress_watcher",
        "//src:achievement",
        "//src:build_config",
        "//src:game_state",
        "//src:roster",
        "//src/audio:music_director",
        "//src/audio:music_player",
        "//src/character",
        "//src/character:consumables",
        "//src/character:exp_table",
        "//src/character:job_advancement",
        "//src/character:job_name",
        "//src/character:progression",
        "//src/character/account:familiar",
        "//src/combat",
        "//src/combat:fight",
        "//src/combat:offline",
        "//src/frontend/cards:offline_card",
        "//src/frontend/controller:panels",
        "//src/frontend/controller:tui_controller",
        "//src/frontend/panels:combat_panel",
        "//src/frontend/panels:hotkeys_panel",
        "//src/frontend/screens/boss:boss_clear_panel",
        "//src/frontend/screens/boss:boss_fight_panel",
        "//src/frontend/screens/hexa:hexa_stat_card",
        "//src/frontend/screens/inspect:skill_inspect_panel",
        "//src/frontend/widgets:chrome",
        "//src/frontend/widgets:exp_bar",
        "//src/frontend/widgets/lists:item_menu",
        "//src/frontend/widgets/prompts:amount_selector",
        "//src/frontend/widgets/prompts:confirm_prompt",
        "//src/frontend/widgets/prompts:continue_prompt",
        "//src/frontend/widgets/text:colors",
        "//src/frontend/widgets/text:format",
        "//src/frontend/widgets/text:game_names",
        "//src/frontend/widgets/text:keys",
        "//src/frontend/widgets/text:marquee",
        "//src/frontend/widgets/text:text_columns",
        "//src/item:equip_instance",
        "//src/item:ring_box",
        "//src/item/upgrade:flame",
        "//src/item/upgrade:soul",
        "//src/multiplayer:party_fight",
        "//src/multiplayer:protocol",
        "//src/multiplayer:session",
        "//src/protos:character_proto_cc",
        "//src/protos:equip_proto_cc",
        "//src/protos:reload_note_proto_cc",
        "//src/protos:skill_proto_cc",
        "//src/save",
        "//src/web:page",
        "@ftxui//:component",
        "@ftxui//:dom",
    ],
)

cc_test(
    name = "frame_rows_test",
    srcs = ["frame_rows_test.cc"],
    deps = [
        "@ftxui//:screen",
        "@googletest//:gtest_main",
    ],
)
