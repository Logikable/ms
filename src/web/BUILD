load("@rules_cc//cc:defs.bzl", "cc_library")

package(default_visibility = ["//visibility:public"])

# What the browser build asks of its page. The desktop build links the
# no-op half, so callers need no build switch of their own.
cc_library(
    name = "page",
    srcs = select({
        "//src:web": ["page_web.cc"],
        "//conditions:default": ["page_native.cc"],
    }),
    hdrs = ["page.h"],
    deps = select({
        "//src:web": ["@ftxui//:screen"],
        "//conditions:default": [],
    }),
)
