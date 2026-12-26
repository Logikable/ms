load("@rules_cc//cc:defs.bzl", "cc_library", "cc_test")
load("//tools:embed_audio.bzl", "embedded_audio")

package(default_visibility = ["//visibility:public"])

# The game's music, compiled in. See //bgm for why a fresh clone cannot
# build this and what to do about it.
embedded_audio(
    name = "tracks",
    audio_off = "//src:audio_off",
    empty_src = "tracks_off.cc",
    hdr = "tracks.h",
    tracks = "//bgm:all",
    web = "//src:web",
)

cc_library(
    name = "music_player",
    srcs = select({
        "//src:web": ["music_player_web.cc"],
        "//conditions:default": ["music_player.cc"],
    }),
    hdrs = ["music_player.h"],
    deps = [
        ":tracks",
        "//src:build_config",
    ] + select({
        "//src:web": [],
        "//conditions:default": ["@miniaudio"],
    }),
)

cc_library(
    name = "track_title",
    srcs = ["track_title.cc"],
    hdrs = ["track_title.h"],
    deps = [":tracks"],
)

cc_library(
    name = "music_director",
    srcs = ["music_director.cc"],
    hdrs = ["music_director.h"],
    deps = [
        ":jukebox",
        ":music_player",
        ":track_title",
        "//src/protos:account_proto_cc",
    ],
)

cc_library(
    name = "jukebox",
    srcs = ["jukebox.cc"],
    hdrs = ["jukebox.h"],
    deps = [":tracks"],
)

cc_test(
    name = "jukebox_test",
    size = "small",
    srcs = ["jukebox_test.cc"],
    deps = [
        ":jukebox",
        ":tracks",
        "@googletest//:gtest_main",
    ],
)

cc_test(
    name = "track_title_test",
    size = "small",
    srcs = ["track_title_test.cc"],
    deps = [
        ":track_title",
        ":tracks",
        "@googletest//:gtest_main",
    ],
)

cc_test(
    name = "music_director_test",
    size = "small",
    srcs = ["music_director_test.cc"],
    deps = [
        ":music_director",
        ":tracks",
        "//src:build_config",
        "@googletest//:gtest_main",
    ],
)

cc_test(
    name = "music_player_test",
    size = "small",
    srcs = ["music_player_test.cc"],
    deps = [
        ":music_player",
        ":tracks",
        "//src:account",
        "//src:build_config",
        "@googletest//:gtest_main",
    ],
)
