load("@rules_cc//cc:defs.bzl", "cc_binary", "cc_library", "cc_test")
load("//tools:release.bzl", "release_binary")

# The multiplayer server. Like the sims, it lives outside //src because it is
# not part of the game a player runs.

package(default_visibility = ["//visibility:public"])

cc_library(
    name = "ids",
    srcs = ["ids.cc"],
    hdrs = ["ids.h"],
)

cc_library(
    name = "log_file",
    srcs = ["log_file.cc"],
    hdrs = ["log_file.h"],
    deps = [
        "@abseil-cpp//absl/log:log_entry",
        "@abseil-cpp//absl/log:log_sink",
    ],
)

cc_test(
    name = "log_file_test",
    size = "small",
    srcs = ["log_file_test.cc"],
    deps = [
        ":log_file",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/log:log_sink_registry",
        "@googletest//:gtest_main",
    ],
)

cc_library(
    name = "lobby",
    srcs = ["lobby.cc"],
    hdrs = ["lobby.h"],
    deps = [
        ":ids",
        "//src/multiplayer:protocol",
        "//src/protos:boss_proto_cc",
        "//src/protos:multiplayer_proto_cc",
        "@abseil-cpp//absl/strings",
        "@protobuf",
    ],
)

cc_library(
    name = "trade",
    srcs = ["trade.cc"],
    hdrs = ["trade.h"],
    deps = [
        ":ids",
        "//src/protos:multiplayer_proto_cc",
    ],
)

cc_test(
    name = "trade_test",
    size = "small",
    srcs = ["trade_test.cc"],
    deps = [
        ":trade",
        "//src/protos:multiplayer_proto_cc",
        "@googletest//:gtest_main",
    ],
)

cc_library(
    name = "fight",
    srcs = ["fight.cc"],
    hdrs = ["fight.h"],
    deps = [
        "//src:spawn",
        "//src/combat:loot",
        "//src/combat/boss:arena_spots",
        "//src/combat/boss:boss_timing",
        "//src/combat/boss:phase_rules",
        "//src/combat/boss:placement",
        "//src/protos:boss_proto_cc",
        "//src/protos:mob_proto_cc",
        "//src/protos:multiplayer_proto_cc",
    ],
)

cc_test(
    name = "fight_test",
    size = "small",
    srcs = ["fight_test.cc"],
    deps = [
        ":fight",
        "//src/combat/boss:boss_timing",
        "//src/protos:boss_proto_cc",
        "//src/protos:mob_proto_cc",
        "//src/protos:multiplayer_proto_cc",
        "@googletest//:gtest_main",
    ],
)

cc_test(
    name = "lobby_test",
    size = "small",
    srcs = ["lobby_test.cc"],
    deps = [
        ":lobby",
        "//src/protos:boss_proto_cc",
        "//src/protos:multiplayer_proto_cc",
        "@googletest//:gtest_main",
    ],
)

cc_library(
    name = "server",
    srcs = ["server.cc"],
    hdrs = ["server.h"],
    deps = [
        ":fight",
        ":ids",
        ":lobby",
        ":trade",
        "//src/character",
        "//src/character:job_name",
        "//src/combat/boss:boss_timing",
        "//src/multiplayer:protocol",
        "//src/net:proxy_line",
        "//src/net:socket",
        "//src/net:websocket",
        "//src/protos:boss_proto_cc",
        "//src/protos:mob_proto_cc",
        "//src/protos:multiplayer_proto_cc",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/strings",
    ],
)

cc_binary(
    name = "ms_server",
    srcs = ["main.cc"],
    deps = [
        ":log_file",
        ":server",
        "//src:embedded_data",
        "//src:proto_loader",
        "//src/character",
        "//src/multiplayer:protocol",
        "//src/net:socket",
        "//src/protos:boss_proto_cc",
        "//src/protos:mob_proto_cc",
        "@abseil-cpp//absl/flags:flag",
        "@abseil-cpp//absl/flags:parse",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/log:globals",
        "@abseil-cpp//absl/log:initialize",
        "@abseil-cpp//absl/log:log_sink_registry",
    ],
)

# Runs the server on a loopback port, for client and server tests.
cc_library(
    name = "test_server",
    testonly = True,
    hdrs = ["test_server.h"],
    deps = [
        ":server",
        "//src/multiplayer:protocol",
        "//src/net:socket",
        "//src/protos:boss_proto_cc",
        "//src/protos:mob_proto_cc",
    ],
)

# A headless client for driving a running server by hand. It lives here
# because it is a server tool, not something a player runs.
cc_binary(
    name = "probe",
    srcs = ["probe.cc"],
    deps = [
        "//src/multiplayer:client",
        "//src/multiplayer:protocol",
        "//src/protos:multiplayer_proto_cc",
        "@abseil-cpp//absl/flags:flag",
        "@abseil-cpp//absl/flags:parse",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/log:initialize",
    ],
)

platform(
    name = "linux_x86_64",
    constraint_values = [
        "@platforms//cpu:x86_64",
        "@platforms//os:linux",
    ],
)

# The binary tools/deploy_server.sh ships. It is statically linked so the
# box's glibc does not have to match the build machine's.
release_binary(
    name = "ms_server_static",
    binary = ":ms_server",
    platform = ":linux_x86_64",
)

release_binary(
    name = "probe_static",
    binary = ":probe",
    platform = ":linux_x86_64",
)

cc_test(
    name = "server_test",
    size = "small",
    srcs = ["server_test.cc"],
    deps = [
        ":server",
        ":test_server",
        "//src:embedded_data",
        "//src:proto_loader",
        "//src/character",
        "//src/multiplayer:protocol",
        "//src/net:socket",
        "//src/protos:boss_proto_cc",
        "//src/protos:character_proto_cc",
        "//src/protos:mob_proto_cc",
        "//src/protos:multiplayer_proto_cc",
        "@abseil-cpp//absl/log:log_entry",
        "@abseil-cpp//absl/log:log_sink",
        "@abseil-cpp//absl/log:log_sink_registry",
        "@googletest//:gtest_main",
    ],
)
