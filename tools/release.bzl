"""Builds a server binary optimised and static, whatever flags were asked for.

A transition rather than a --config, so tools/deploy_server.sh ships the same
file whoever builds it.
"""

def _release_transition_impl(settings, _attr):
    features = list(settings["//command_line_option:features"])
    if "fully_static_link" not in features:
        features.append("fully_static_link")
    return {
        "//command_line_option:compilation_mode": "opt",
        "//command_line_option:features": features,
    }

_release_transition = transition(
    implementation = _release_transition_impl,
    inputs = [
        "//command_line_option:features",
    ],
    outputs = [
        "//command_line_option:compilation_mode",
        "//command_line_option:features",
    ],
)

def _release_binary_impl(ctx):
    # Only the executable: a cc_binary's default files include runfiles
    # symlinks and .params files.
    return [DefaultInfo(files = depset([ctx.executable.binary]))]

release_binary = rule(
    implementation = _release_binary_impl,
    doc = "The given cc_binary, built optimised and static.",
    attrs = {
        "binary": attr.label(
            mandatory = True,
            executable = True,
            cfg = _release_transition,
        ),
    },
)
