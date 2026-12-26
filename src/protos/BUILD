load("@protobuf//bazel:cc_proto_library.bzl", "cc_proto_library")
load("@protobuf//bazel:proto_library.bzl", "proto_library")

package(default_visibility = ["//visibility:public"])

proto_library(
    name = "equip_proto",
    srcs = ["equip.proto"],
)

cc_proto_library(
    name = "equip_proto_cc",
    deps = [":equip_proto"],
)

proto_library(
    name = "scroll_proto",
    srcs = ["scroll.proto"],
    deps = [":equip_proto"],
)

cc_proto_library(
    name = "scroll_proto_cc",
    deps = [":scroll_proto"],
)

proto_library(
    name = "bis_proto",
    srcs = ["bis.proto"],
    deps = [
        ":character_proto",
        ":equip_proto",
        ":familiar_proto",
    ],
)

cc_proto_library(
    name = "bis_proto_cc",
    deps = [":bis_proto"],
)

proto_library(
    name = "familiar_proto",
    srcs = ["familiar.proto"],
    deps = [":equip_proto"],
)

cc_proto_library(
    name = "familiar_proto_cc",
    deps = [":familiar_proto"],
)

proto_library(
    name = "character_proto",
    srcs = ["character.proto"],
    deps = [
        ":equip_proto",
        ":familiar_proto",
        ":item_proto",
    ],
)

cc_proto_library(
    name = "character_proto_cc",
    deps = [":character_proto"],
)

proto_library(
    name = "keybinds_proto",
    srcs = ["keybinds.proto"],
)

cc_proto_library(
    name = "keybinds_proto_cc",
    deps = [":keybinds_proto"],
)

proto_library(
    name = "legion_proto",
    srcs = ["legion.proto"],
)

cc_proto_library(
    name = "legion_proto_cc",
    deps = [":legion_proto"],
)

proto_library(
    name = "achievement_proto",
    srcs = ["achievement.proto"],
)

cc_proto_library(
    name = "achievement_proto_cc",
    deps = [":achievement_proto"],
)

proto_library(
    name = "account_proto",
    srcs = ["account.proto"],
    deps = [
        ":achievement_proto",
        ":equip_proto",
        ":familiar_proto",
        ":item_proto",
        ":keybinds_proto",
        ":legion_proto",
    ],
)

cc_proto_library(
    name = "account_proto_cc",
    deps = [":account_proto"],
)

proto_library(
    name = "boss_proto",
    srcs = ["boss.proto"],
    deps = [":mob_proto"],
)

cc_proto_library(
    name = "boss_proto_cc",
    deps = [":boss_proto"],
)

proto_library(
    name = "map_proto",
    srcs = ["map.proto"],
    deps = [":mob_proto"],
)

cc_proto_library(
    name = "map_proto_cc",
    deps = [":map_proto"],
)

proto_library(
    name = "mob_proto",
    srcs = ["mob.proto"],
)

cc_proto_library(
    name = "mob_proto_cc",
    deps = [":mob_proto"],
)

proto_library(
    name = "item_proto",
    srcs = ["item.proto"],
    deps = [":equip_proto"],
)

cc_proto_library(
    name = "item_proto_cc",
    deps = [":item_proto"],
)

proto_library(
    name = "skill_proto",
    srcs = ["skill.proto"],
    deps = [
        ":character_proto",
        ":equip_proto",
    ],
)

cc_proto_library(
    name = "skill_proto_cc",
    deps = [":skill_proto"],
)

proto_library(
    name = "equip_set_proto",
    srcs = ["equip_set.proto"],
    deps = [
        ":equip_proto",
        ":skill_proto",
    ],
)

cc_proto_library(
    name = "equip_set_proto_cc",
    deps = [":equip_set_proto"],
)

proto_library(
    name = "save_proto",
    srcs = ["save.proto"],
    deps = [
        ":account_proto",
        ":character_proto",
        ":keybinds_proto",
    ],
)

cc_proto_library(
    name = "save_proto_cc",
    deps = [":save_proto"],
)

proto_library(
    name = "reload_note_proto",
    srcs = ["reload_note.proto"],
)

cc_proto_library(
    name = "reload_note_proto_cc",
    deps = [":reload_note_proto"],
)

proto_library(
    name = "boss_options_proto",
    srcs = ["boss_options.proto"],
)

cc_proto_library(
    name = "boss_options_proto_cc",
    deps = [":boss_options_proto"],
)

proto_library(
    name = "multiplayer_proto",
    srcs = ["multiplayer.proto"],
    exports = [":boss_options_proto"],
    deps = [
        ":achievement_proto",
        ":boss_options_proto",
        ":character_proto",
        ":equip_proto",
        ":familiar_proto",
    ],
)

cc_proto_library(
    name = "multiplayer_proto_cc",
    deps = [":multiplayer_proto"],
)
