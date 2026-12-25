load("@emsdk//emscripten_toolchain:wasm_rules.bzl", "wasm_cc_binary")
load("@rules_python//python:defs.bzl", "py_binary")

# The browser build: the game compiled to WebAssembly, and the page that runs
# it. tools/deploy_web.py adds the music and publishes it.
#
#   bazelisk build --config=web //web:site
wasm_cc_binary(
    name = "ms_wasm",
    cc_target = "//src:ms",
    threads = "emscripten",
)

py_binary(
    name = "bundle",
    srcs = ["bundle.py"],
)

genrule(
    name = "site",
    srcs = [
        ":ms_wasm",
        "index.html",
        "main.js",
        "music.js",
        "sw.js",
        "worker.js",
        "_headers",
        "apple-touch-icon.png",
        "favicon.png",
        "favicon.svg",
        "@xterm//:lib/xterm.js",
        "@xterm//:css/xterm.css",
        "@xterm_addon_webgl//:lib/addon-webgl.js",
    ],
    outs = ["site.tar"],
    cmd = "$(execpath :bundle) --out $@ --index $(execpath index.html)" +
          " --sw $(execpath sw.js) --headers $(execpath _headers)" +
          " --worker $(execpath worker.js)" +
          " $(execpaths :ms_wasm) $(execpath main.js) $(execpath music.js)" +
          " $(execpath @xterm//:lib/xterm.js) $(execpath @xterm//:css/xterm.css)" +
          " $(execpath @xterm_addon_webgl//:lib/addon-webgl.js)" +
          " $(execpath favicon.svg) $(execpath favicon.png)" +
          " $(execpath apple-touch-icon.png)",
    tools = [":bundle"],
)
