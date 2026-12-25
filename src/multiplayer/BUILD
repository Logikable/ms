load("@rules_cc//cc:defs.bzl", "cc_library", "cc_test")

package(default_visibility = ["//visibility:public"])

# The stamp both ends must share: a hash of every source the server is built
# from, which tools/multiplayer_stamp.py computes and the deploys pass as
# --define=MULTIPLAYER_STAMP=<n>. .bazelrc makes it 0 everywhere else. It is
# compiled alone, so a new stamp rebuilds one file.
genrule(
    name = "version_cc",
    outs = ["version.cc"],
    cmd = "printf '%s\\n' " +
          "'#include \"src/multiplayer/protocol.h\"' " +
          "'namespace ms {' " +
          "'const int kMultiplayerVersion = $(MULTIPLAYER_STAMP);' " +
          "'}' > $@",
)

cc_library(
    name = "protocol",
    srcs = [":version_cc"],
    hdrs = ["protocol.h"],
    deps = [
        "//src:build_config",
        "//src/net:frame",
    ],
)

cc_test(
    name = "protocol_test",
    size = "small",
    srcs = ["protocol_test.cc"],
    deps = [
        ":protocol",
        "//src/protos:multiplayer_proto_cc",
        "@googletest//:gtest_main",
    ],
)

cc_library(
    name = "client",
    srcs = ["client.cc"],
    hdrs = ["client.h"],
    deps = [
        ":protocol",
        "//src:build_config",
        "//src/net:socket",
        "//src/protos:multiplayer_proto_cc",
        "@abseil-cpp//absl/log",
    ],
)

# The client against the real server: the one test that proves both ends of
# the protocol agree. It is the only thing under //src that depends on the
# server, and only because a test may.
cc_test(
    name = "client_test",
    size = "small",
    srcs = ["client_test.cc"],
    deps = [
        ":client",
        "//server:test_server",
        "//src/net:socket",
        "//src/protos:multiplayer_proto_cc",
        "@googletest//:gtest_main",
    ],
)

cc_library(
    name = "trade_exchange",
    srcs = ["trade_exchange.cc"],
    hdrs = ["trade_exchange.h"],
    deps = [
        "//src/character",
        "//src/item",
        "//src/item:equip_instance",
        "//src/item:inventory",
        "//src/protos:equip_proto_cc",
        "//src/protos:item_proto_cc",
        "//src/protos:multiplayer_proto_cc",
    ],
)

cc_test(
    name = "trade_exchange_test",
    size = "small",
    srcs = ["trade_exchange_test.cc"],
    deps = [
        ":trade_exchange",
        "//src/character",
        "//src/item",
        "//src/item:equip_instance",
        "//src/protos:multiplayer_proto_cc",
        "@googletest//:gtest_main",
    ],
)

cc_library(
    name = "party_fight",
    srcs = ["party_fight.cc"],
    hdrs = ["party_fight.h"],
    deps = [
        ":client",
        "//src/combat:damage_breakdown",
        "//src/combat:fight_authority",
        "//src/protos:multiplayer_proto_cc",
    ],
)

# The one test left at the default size: fourteen Await calls, each patient
# for four seconds, can outlast a small test's minute on a loaded machine.
cc_test(
    name = "party_fight_test",
    srcs = ["party_fight_test.cc"],
    deps = [
        ":client",
        ":party_fight",
        "//server:test_server",
        "//src/combat:fight_authority",
        "//src/combat/boss:boss_timing",
        "//src/protos:multiplayer_proto_cc",
        "@googletest//:gtest_main",
    ],
)

cc_library(
    name = "player_bytes",
    srcs = ["player_bytes.cc"],
    hdrs = ["player_bytes.h"],
    deps = [
        "//src/protos:multiplayer_proto_cc",
        "@protobuf",
    ],
)

cc_library(
    name = "session",
    srcs = ["session.cc"],
    hdrs = ["session.h"],
    deps = [
        ":client",
        ":player_bytes",
        "//src:achievement",
        "//src:game_state",
        "//src/character",
        "//src/character:boss_reset",
        "//src/character/account:link",
        "//src/protos:multiplayer_proto_cc",
    ],
)

cc_test(
    name = "session_test",
    size = "small",
    srcs = ["session_test.cc"],
    deps = [
        ":session",
        "//server:test_server",
        "//src:game_state",
        "//src/character:boss_reset",
        "//src/character:equip_presets",
        "//src/item:equip_instance",
        "//src/protos:achievement_proto_cc",
        "//src/protos:boss_proto_cc",
        "//src/protos:equip_proto_cc",
        "//src/protos:familiar_proto_cc",
        "//src/protos:multiplayer_proto_cc",
        "//src/testing:prototypes",
        "@googletest//:gtest_main",
        "@protobuf",
    ],
)
