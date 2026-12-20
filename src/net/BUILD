load("@rules_cc//cc:defs.bzl", "cc_library", "cc_test")

package(default_visibility = ["//visibility:public"])

cc_library(
    name = "frame",
    srcs = ["frame.cc"],
    hdrs = ["frame.h"],
)

cc_test(
    name = "frame_test",
    size = "small",
    srcs = ["frame_test.cc"],
    deps = [
        ":frame",
        "@googletest//:gtest_main",
    ],
)

cc_library(
    name = "socket",
    srcs = ["socket.cc"],
    hdrs = ["socket.h"],
    linkopts = select({
        "@platforms//os:windows": ["-lws2_32"],
        "//conditions:default": [],
    }),
    deps = ["@abseil-cpp//absl/log"],
)

cc_test(
    name = "socket_test",
    size = "small",
    srcs = ["socket_test.cc"],
    deps = [
        ":socket",
        "@googletest//:gtest_main",
    ],
)

cc_library(
    name = "websocket",
    srcs = ["websocket.cc"],
    hdrs = ["websocket.h"],
    deps = [
        ":frame",
        "@abseil-cpp//absl/strings",
    ],
)

cc_test(
    name = "websocket_test",
    size = "small",
    srcs = ["websocket_test.cc"],
    deps = [
        ":websocket",
        "@googletest//:gtest_main",
    ],
)

cc_library(
    name = "proxy_line",
    srcs = ["proxy_line.cc"],
    hdrs = ["proxy_line.h"],
    deps = ["@abseil-cpp//absl/strings"],
)

cc_test(
    name = "proxy_line_test",
    size = "small",
    srcs = ["proxy_line_test.cc"],
    deps = [
        ":proxy_line",
        "@googletest//:gtest_main",
    ],
)
