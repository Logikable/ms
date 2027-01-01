load("@rules_shell//shell:sh_test.bzl", "sh_test")
load("//analysis:sim.bzl", "sim_binary")

package(default_visibility = ["//analysis:__subpackages__"])

sim_binary(
    name = "ability_sim",
    srcs = ["ability_sim.cc"],
    deps = [
        "//src/character:inner_ability",
        "//src/protos:character_proto_cc",
        "@abseil-cpp//absl/flags:flag",
        "@abseil-cpp//absl/flags:parse",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/strings",
    ],
)

sim_binary(
    name = "frame_sim",
    srcs = ["frame_sim.cc"],
    deps = [
        "//analysis:sim_world",
        "//src:game_state",
        "//src/character:character_stats",
        "//src/character:job_name",
        "//src/character:stat_preset",
        "//src/combat:encounter",
        "//src/combat:fight",
        "//src/frontend/panels:character_panel",
        "//src/frontend/panels:combat_panel",
        "//src/frontend/panels:equipped_panel",
        "//src/frontend/panels:inventory_panel",
        "//src/frontend/widgets/text:marquee",
        "@abseil-cpp//absl/flags:flag",
        "@abseil-cpp//absl/flags:parse",
        "@ftxui//:dom",
        "@ftxui//:screen",
    ],
)

sim_binary(
    name = "cube_sim",
    srcs = ["cube_sim.cc"],
    deps = [
        "//src/item/upgrade:potential",
        "//src/protos:equip_proto_cc",
        "@abseil-cpp//absl/flags:flag",
        "@abseil-cpp//absl/flags:parse",
    ],
)

sim_binary(
    name = "finisher_sim",
    srcs = ["finisher_sim.cc"],
    deps = [
        "//analysis:parallel",
        "//analysis:sim_boss",
        "//analysis:sim_jobs",
        "//analysis:sim_world",
        "//src:game_state",
        "//src/character",
        "//src/character:job_name",
        "//src/protos:boss_proto_cc",
        "@abseil-cpp//absl/flags:flag",
        "@abseil-cpp//absl/flags:parse",
    ],
)

sim_binary(
    name = "breakdown_sim",
    srcs = ["breakdown_sim.cc"],
    deps = [
        "//analysis:sim_boss",
        "//analysis:sim_jobs",
        "//analysis:sim_world",
        "//src:game_state",
        "//src/character",
        "//src/character/matrix:hexa_matrix",
        "//src/combat:damage_breakdown",
        "//src/combat/boss:boss_run",
        "//src/protos:boss_proto_cc",
        "@abseil-cpp//absl/flags:flag",
        "@abseil-cpp//absl/flags:parse",
        "@abseil-cpp//absl/log",
    ],
)

sim_binary(
    name = "bis_sim",
    srcs = ["bis_sim.cc"],
    deps = [
        "//analysis:parallel",
        "//analysis:sim_jobs",
        "//analysis:sim_world",
        "//src:game_state",
        "//src/character",
        "//src/character:max_character",
        "//src/character:stat_preset",
        "//src/combat:bis_rate",
        "//src/item:equip_instance",
        "//src/item/upgrade:potential",
        "//src/protos:bis_proto_cc",
        "//src/protos:character_proto_cc",
        "//src/protos:equip_proto_cc",
        "//src/protos:familiar_proto_cc",
        "@abseil-cpp//absl/flags:flag",
        "@abseil-cpp//absl/flags:parse",
        "@abseil-cpp//absl/log:check",
        "@abseil-cpp//absl/strings",
        "@protobuf",
    ],
)

sim_binary(
    name = "bench_sim",
    srcs = ["bench_sim.cc"],
    deps = [
        "//analysis:parallel",
        "//analysis:sim_boss",
        "//analysis:sim_gear",
        "//analysis:sim_jobs",
        "//analysis:sim_world",
        "//analysis/plan:ability_plan",
        "//analysis/plan:gear_plan",
        "//analysis/plan:skill_plan",
        "//src:embedded_data",
        "//src:game_state",
        "//src:proto_loader",
        "//src/character",
        "//src/character:character_stats",
        "//src/character:job_branch",
        "//src/character:progression",
        "//src/character:stat_preset",
        "//src/character/matrix:hyper_plan",
        "//src/character/matrix:hyper_stats",
        "//src/character/matrix:v_matrix",
        "//src/combat:damage",
        "//src/combat:encounter",
        "//src/combat:measure",
        "//src/item:equip_instance",
        "//src/item:projectile",
        "//src/item/upgrade:flame",
        "//src/protos:boss_proto_cc",
        "//src/protos:character_proto_cc",
        "//src/protos:equip_proto_cc",
        "//src/protos:item_proto_cc",
        "//src/protos:map_proto_cc",
        "//src/protos:mob_proto_cc",
        "//src/protos:scroll_proto_cc",
        "//src/protos:skill_proto_cc",
        "@abseil-cpp//absl/flags:flag",
        "@abseil-cpp//absl/flags:parse",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/strings",
    ],
)

sim_binary(
    name = "progression_sim",
    srcs = ["progression_sim.cc"],
    deps = [
        "//analysis:checkpoint",
        "//analysis:exact",
        "//analysis:parallel",
        "//analysis:run_stats",
        "//analysis:sim_jobs",
        "//analysis:sim_world",
        "//analysis/plan:alt_plan",
        "//analysis/progression:climb",
        "//analysis/progression:climb_record",
        "//analysis/progression:flags",
        "//analysis/progression:report_bosses",
        "//analysis/progression:report_climb",
        "//analysis/progression:report_drops",
        "//analysis/progression:report_format",
        "//analysis/progression:report_gear",
        "//analysis/progression:report_sheet",
        "//src:game_state",
        "//src/character:exp_table",
        "//src/character:job_branch",
        "//src/protos:character_proto_cc",
        "@abseil-cpp//absl/flags:flag",
        "@abseil-cpp//absl/flags:parse",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/strings",
        "@abseil-cpp//absl/strings:string_view",
    ],
)

sim_binary(
    name = "reference_page",
    srcs = ["reference_page.cc"],
    data = ["reference_page.html"],
    deps = [
        "//analysis:reference_data",
        "//src:embedded_data",
        "//src:proto_loader",
        "//src/protos:equip_proto_cc",
        "@abseil-cpp//absl/flags:flag",
        "@abseil-cpp//absl/flags:parse",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/log:check",
    ],
)

sim_binary(
    name = "stats_report",
    srcs = ["stats_report.cc"],
    deps = [
        "//analysis:run_stats",
        "//analysis:sim_format",
        "@abseil-cpp//absl/flags:flag",
        "@abseil-cpp//absl/flags:parse",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/strings",
    ],
)

sim_binary(
    name = "save_boss_sim",
    srcs = ["save_boss_sim.cc"],
    deps = [
        "//analysis:parallel",
        "//analysis:sim_boss",
        "//analysis:sim_world",
        "//analysis:star_force_curve",
        "//analysis:yardstick",
        "//analysis/plan:cube_plan",
        "//analysis/plan:flame_plan",
        "//analysis/plan:gear_plan",
        "//analysis/plan:skill_plan",
        "//src:game_state",
        "//src/character:character_stats",
        "//src/character/account:familiar",
        "//src/character/account:guild",
        "//src/character/account:noblesse_plan",
        "//src/character/matrix:hexa_matrix",
        "//src/combat:damage",
        "//src/frontend/widgets/text:format",
        "//src/frontend/widgets/text:game_names",
        "//src/item:equip_instance",
        "//src/item:equip_stats",
        "//src/item/upgrade:flame",
        "//src/item/upgrade:potential",
        "//src/item/upgrade:star_force_cost",
        "//src/protos:account_proto_cc",
        "//src/protos:boss_proto_cc",
        "//src/protos:equip_proto_cc",
        "//src/protos:familiar_proto_cc",
        "//src/protos:skill_proto_cc",
        "//src/save",
        "@abseil-cpp//absl/flags:flag",
        "@abseil-cpp//absl/flags:parse",
        "@abseil-cpp//absl/strings",
        "@abseil-cpp//absl/strings:str_format",
    ],
)

sim_binary(
    name = "save_farm_sim",
    srcs = ["save_farm_sim.cc"],
    deps = [
        "//analysis:sim_world",
        "//src:game_state",
        "//src/combat",
        "//src/combat:encounter",
        "//src/combat:fight",
        "//src/protos:character_proto_cc",
        "//src/save",
        "@abseil-cpp//absl/flags:flag",
        "@abseil-cpp//absl/flags:parse",
        "@abseil-cpp//absl/strings",
        "@abseil-cpp//absl/strings:str_format",
    ],
)

sim_binary(
    name = "save_swap_sim",
    srcs = ["save_swap_sim.cc"],
    deps = [
        "//analysis:sim_boss",
        "//analysis:sim_world",
        "//src:game_state",
        "//src/character",
        "//src/character:stat_preset",
        "//src/combat:encounter",
        "//src/combat:measure",
        "//src/item:equip_instance",
        "//src/protos:boss_proto_cc",
        "//src/protos:equip_proto_cc",
        "//src/save",
        "@abseil-cpp//absl/flags:flag",
        "@abseil-cpp//absl/flags:parse",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/strings",
    ],
)

sim_binary(
    name = "star_force_sim",
    srcs = ["star_force_sim.cc"],
    deps = [
        "//analysis:sim_world",
        "//src:game_state",
        "//src/item:equip_instance",
        "//src/item/upgrade:star_force_cost",
        "//src/save",
        "@abseil-cpp//absl/flags:flag",
        "@abseil-cpp//absl/flags:parse",
    ],
)

# Two minutes of climbing, so out of the suite. Run it by hand after a change to
# //analysis/progression or a planner.
sh_test(
    name = "progression_sim_repro_test",
    size = "large",
    srcs = ["progression_sim_repro_test.sh"],
    args = ["$(location :progression_sim)"],
    data = [":progression_sim"],
    tags = ["manual"],
)

sim_binary(
    name = "sheet_sim",
    srcs = ["sheet_sim.cc"],
    deps = [
        "//analysis:sim_jobs",
        "//analysis:sim_world",
        "//src:game_state",
        "//src/character",
        "//src/character:character_stats",
        "//src/character:converted_stat",
        "//src/combat:damage",
        "@abseil-cpp//absl/flags:flag",
        "@abseil-cpp//absl/flags:parse",
    ],
)

sim_binary(
    name = "hexa_share_sim",
    srcs = ["hexa_share_sim.cc"],
    deps = [
        "//analysis:parallel",
        "//analysis:sim_jobs",
        "//analysis:sim_world",
        "//src:game_state",
        "//src/character",
        "//src/character:converted_stat",
        "//src/character:exp_table",
        "//src/character/matrix:hexa_matrix",
        "//src/combat:damage_breakdown",
        "//src/combat/boss:boss_run",
        "//src/protos:boss_proto_cc",
        "//src/protos:skill_proto_cc",
        "@abseil-cpp//absl/flags:flag",
        "@abseil-cpp//absl/flags:parse",
    ],
)
