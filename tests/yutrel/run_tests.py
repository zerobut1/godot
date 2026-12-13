"""Consolidated single-process test runner for all Yutrel Vulkan rendering suites.

Default mode (daily development unit tests):
  python tests/yutrel/run_tests.py
  Runs all rendering suites sequentially inside ONE single Godot runtime process
  with full Vulkan Validation Layer (VK_LAYER_KHRONOS_validation), sharing a single
  Vulkan device, validation setup, and in-process SPIR-V cache. Target: < 60s.

Full regression mode:
  python tests/yutrel/run_tests.py --full
  Runs 100% of runtime disk + hot-reload, runtime embedded + HDR SHA-256 comparison,
  editor disk (all 12 suites in 1 editor window), editor embedded (9 suites in 1 editor
  window + editor image comparison), and parallel slangc/spirv-val checks using at most
  4 parallel consolidated Godot processes (zero .slang file moving!).
"""

import argparse
from concurrent.futures import ThreadPoolExecutor
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import threading
import time

TESTS_DIR = Path(__file__).resolve().parent
ROOT = TESTS_DIR.parents[1]
SHADERS_DIR = ROOT / "servers/rendering/renderer_rd/shaders/yutrel"
WORK_ROOT = ROOT / "bin/yutrel-validation/_unified"
DEFAULT_EXE = ROOT / "bin/godot.windows.editor.dev.x86_64.yutrel.console.exe"

IBL_BAKE_MARKER = "Yutrel: baked IBL."
IBL_RELOAD_ORDER = [
    ("ibl_common.slang", ["ibl.slang", "skybox.slang", "ibl_equirect_to_cube.slang",
                          "ibl_prefilter_specular.slang", "ibl_convolve_sh.slang"], 1),
    ("ibl_equirect_to_cube.slang", ["ibl_equirect_to_cube.slang"], 1),
    ("ibl_downsample_cube.slang", ["ibl_downsample_cube.slang"], 1),
    ("ibl_prefilter_specular.slang", ["ibl_prefilter_specular.slang"], 1),
    ("ibl_convolve_sh.slang", ["ibl_convolve_sh.slang"], 1),
    ("ibl.slang", ["ibl.slang"], 0),
    ("skybox.slang", ["skybox.slang"], 0),
]

RT_REFL_STAGES = [
    f"rt_reflection_{s}.slang"
    for s in ("classify", "trace", "reproject", "prefilter", "temporal", "upsample")
]
RT_SHADOW_STAGES = (
    "rt_shadow_trace.slang", "rt_shadow_temporal.slang",
    "rt_shadow_denoise.slang", "rt_shadow_upsample.slang",
)
RTAO_STAGES = (
    "rtao_trace.slang", "rtao_temporal.slang",
    "rtao_denoise.slang", "rtao_upsample.slang",
)
VOLUMETRIC_CLOUD_STAGES = (
    "volumetric_cloud_noise_bake.slang", "volumetric_cloud_shadow.slang",
    "volumetric_cloud_shadow_apply.slang", "volumetric_cloud_render.slang",
    "volumetric_cloud_reproject.slang", "volumetric_cloud_composite.slang",
    "volumetric_cloud_to_cube.slang", "volumetric_cloud_cube_composite.slang",
)

# Ordered to maximize SPIR-V cache reuse and keep pathtracer toggle clean.
SUITES = {
    "csm": {
        "has_editor": True, "has_embedded": True, "embedded_editor": False, "compare_editor_image": False,
        "reload_deps": {
            "shadow_caster.slang": ["shadow_caster.slang"],
            "shadow_mask.slang": ["shadow_mask.slang"],
            "directional_light.slang": ["directional_light.slang"],
        },
    },
    "ibl": {
        "has_editor": True, "has_embedded": True, "embedded_editor": True, "compare_editor_image": False,
        "pass_marker": "IBL PASS",
        "image_pattern": r"^IMAGE .+$",
        "expected_images": 3,
        "ibl_reload": True,
        "reload_deps": {name: deps for name, deps, _ in IBL_RELOAD_ORDER},
    },
    "sky_atmosphere": {
        "has_editor": False, "has_embedded": True, "embedded_editor": False, "compare_editor_image": False,
        "pass_marker": "SKY_ATMOSPHERE PASS",
        "image_pattern": r"^IMAGE .+$",
        "expected_images": 3,
        "reload_deps": {
            "sky_atmosphere_common.slang": [
                "sky_atmosphere_transmittance.slang",
                "sky_atmosphere_multiscatter.slang",
                "sky_atmosphere_skyview.slang",
                "sky_atmosphere_to_cube.slang",
                "sky_atmosphere_aerial_volume.slang",
                "sky_atmosphere_sky.slang",
                "sky_atmosphere_aerial_apply.slang",
            ],
            "sky_atmosphere_sky.slang": ["sky_atmosphere_sky.slang"],
            "sky_atmosphere_aerial_apply.slang": ["sky_atmosphere_aerial_apply.slang"],
        },
    },
    "volumetric_cloud": {
        "has_editor": False, "has_embedded": True, "embedded_editor": False, "compare_editor_image": False,
        "pass_marker": "VOLUMETRIC_CLOUD PASS",
        "image_pattern": r"^IMAGE (?:noon|sunset|overcast) [0-9a-f]{64}$",
        "expected_images": 3,
        "reload_deps": {
            "volumetric_cloud_common.slang": [
                "volumetric_cloud_render.slang", "volumetric_cloud_reproject.slang",
                "volumetric_cloud_shadow.slang", "volumetric_cloud_to_cube.slang",
            ],
            "volumetric_cloud_view.slang": ["volumetric_cloud_render.slang", "volumetric_cloud_reproject.slang"],
            "volumetric_cloud_shadow_common.slang": ["volumetric_cloud_shadow.slang", "volumetric_cloud_shadow_apply.slang"],
            **{name: [name] for name in VOLUMETRIC_CLOUD_STAGES},
        },
    },
    "custom_sky": {
        "has_editor": False, "has_embedded": True, "embedded_editor": False, "compare_editor_image": False,
        "pass_marker": "CUSTOM_SKY PASS",
        "image_pattern": r"^IMAGE .+$",
        "expected_images": 3,
        "reload_deps": {},
    },
    "fog": {
        "has_editor": False, "has_embedded": True, "embedded_editor": False, "compare_editor_image": False,
        "pass_marker": "FOG PASS",
        "image_pattern": r"^IMAGE .+$",
        "expected_images": 3,
        "reload_deps": {},
    },
    "transparent": {
        "has_editor": True, "has_embedded": True, "embedded_editor": False, "compare_editor_image": False,
        "reload_deps": {
            "csm.slang": ["shadow_mask.slang"],
        },
    },
    "local_lights": {
        "has_editor": True, "has_embedded": True, "embedded_editor": True, "compare_editor_image": True,
        "reload_deps": {
            "local_lights.slang": ["cluster_build.slang", "local_light.slang", "local_light_rt.slang"],
            "cluster_build.slang": ["cluster_build.slang"],
            "local_light.slang": ["local_light.slang", "local_light_rt.slang"],
            "local_light_rt.slang": ["local_light_rt.slang"],
        },
    },
    "rect_light": {
        "has_editor": True, "has_embedded": True, "embedded_editor": True, "compare_editor_image": True,
        "reload_deps": {
            "rect_light_common.slang": ["cluster_build.slang", "local_light.slang", "local_light_rt.slang"],
            "local_lights.slang": ["cluster_build.slang", "local_light.slang", "local_light_rt.slang"],
            "cluster_build.slang": ["cluster_build.slang"],
            "local_light.slang": ["local_light.slang", "local_light_rt.slang"],
            "local_light_rt.slang": ["local_light_rt.slang"],
        },
    },
    "rt_shadow": {
        "has_editor": True, "has_embedded": True, "embedded_editor": True, "compare_editor_image": True,
        "reload_deps": {
            "rt_geometry_prepare.slang": ["rt_geometry_prepare.slang"],
            "rt_shadow_common.slang": list(RT_SHADOW_STAGES),
            **{s: [s] for s in RT_SHADOW_STAGES},
            "rt_scene_core.slang": ["rt_shadow_trace.slang"],
            "rt_scene.slang": ["rt_shadow_trace.slang"],
        },
    },
    "rtao": {
        "has_editor": True, "has_embedded": True, "embedded_editor": True, "compare_editor_image": True,
        "reload_deps": {
            "rtao_common.slang": [*RTAO_STAGES, "rt_geometry_prepare.slang"],
            "rt_geometry_prepare.slang": ["rt_geometry_prepare.slang"],
            **{s: [s] for s in RTAO_STAGES},
        },
    },
    "rt_reflection": {
        "has_editor": True, "has_embedded": True, "embedded_editor": True, "compare_editor_image": True,
        "reload_deps": {
            "rt_reflection_common.slang": RT_REFL_STAGES,
            "rt_scene.slang": ["rt_reflection_trace.slang"],
            **{s: [s] for s in RT_REFL_STAGES},
        },
    },
    "ddgi": {
        "has_editor": True, "has_embedded": True, "embedded_editor": True, "compare_editor_image": False,
        "reload_deps": {
            "ddgi_common.slang": [
                "ddgi_probe_trace.slang", "ddgi_blend_irradiance.slang", "ddgi_blend_distance.slang",
                "ddgi_probe_relocation.slang", "ddgi_probe_classification.slang", "ibl.slang",
            ],
            "ddgi_probe_trace.slang": ["ddgi_probe_trace.slang"],
            "ddgi_blend_irradiance.slang": ["ddgi_blend_irradiance.slang"],
            "ddgi_probe_relocation.slang": ["ddgi_probe_relocation.slang"],
            "ddgi_probe_classification.slang": ["ddgi_probe_classification.slang"],
        },
    },
    "lumen": {
        "has_editor": True, "has_embedded": True, "embedded_editor": True, "compare_editor_image": False,
        "reload_deps": {
            "lumen/lumen_common.slang": [
                "lumen/lumen_composite.slang", "lumen/lumen_spg_place.slang",
                "lumen/lumen_rc_allocate_probes.slang", "lumen/lumen_srao_horizon_search.slang",
                "lumen/lumen_refl_classify_tiles.slang",
            ],
            "lumen/lumen_composite.slang": ["lumen/lumen_composite.slang"],
            "lumen/lumen_srao_horizon_search.slang": ["lumen/lumen_srao_horizon_search.slang"],
            "lumen/lumen_refl_classify_tiles.slang": ["lumen/lumen_refl_classify_tiles.slang"],
        },
    },
    "postprocess": {
        "has_editor": True, "has_embedded": True, "embedded_editor": True, "compare_editor_image": True,
        "reload_deps": {
            m: [m] for m in (
                "auto_exposure_histogram.slang", "bloom_prefilter.slang",
                "color_grading_lut.slang", "output.slang",
            )
        },
    },
    "cinematic_post": {
        "has_editor": False, "has_embedded": True, "embedded_editor": False, "compare_editor_image": False,
        "pass_marker": "CINEMATIC_POST PASS",
        "image_pattern": r"^CINEMATIC_POST IMAGE ([0-9a-f]{64})$",
        "expected_images": 1,
        "reload_deps": {
            "camera_post_common.slang": ["dof_coc.slang", "motion_blur_tile_max.slang", "motion_blur_gather.slang"],
            **{m: [m] for m in (
                "dof_coc.slang", "dof_setup.slang", "dof_dilate.slang", "dof_gather.slang", "dof_combine.slang",
                "motion_blur_tile_max.slang", "motion_blur_neighbor_max.slang", "motion_blur_gather.slang",
                "lens_flare_prefilter.slang", "lens_flare_generate.slang", "lens_flare_blur.slang", "output.slang",
            )},
        },
    },
    "upscaler": {
        "has_editor": True, "has_embedded": True, "embedded_editor": True, "compare_editor_image": False,
        "reload_deps": {
            m: [m] for m in ("depth_prepass.slang", "skybox.slang")
        },
    },
    "pathtracer": {
        "has_editor": True, "has_embedded": True, "embedded_editor": False, "compare_editor_image": False,
        "needs_pathtracer": True,
        "reload_deps": {
            "rt_scene.slang": ["path_tracer.slang"],
            "path_tracer.slang": ["path_tracer.slang"],
        },
    },
    "subsurface": {
        "has_editor": False, "has_embedded": False, "embedded_editor": False, "compare_editor_image": False,
        "reload_deps": {},
    },
    "eye": {
        "has_editor": False, "has_embedded": False, "embedded_editor": False, "compare_editor_image": False,
        "reload_deps": {},
    },
    "hair": {
        "has_editor": False, "has_embedded": False, "embedded_editor": False, "compare_editor_image": False,
        "reload_deps": {},
    },
    "cloth": {
        "has_editor": False, "has_embedded": False, "embedded_editor": False, "compare_editor_image": False,
        "reload_deps": {},
    },
    "custom_forward": {
        "has_editor": False, "has_embedded": False, "embedded_editor": False, "compare_editor_image": False,
        "reload_deps": {},
    },
    "decal": {
        "has_editor": False, "has_embedded": True, "embedded_editor": False, "compare_editor_image": False,
        "pass_marker": "DECAL PASS",
        "image_pattern": r"^IMAGE .+$",
        "expected_images": 3,
        "reload_deps": {},
    },
    "skinning": {
        "has_editor": False, "has_embedded": True, "embedded_editor": False, "compare_editor_image": False,
        "pass_marker": "SKINNING PASS",
        "image_pattern": r"^SKINNING IMAGE ([0-9a-f]{64})$",
        "expected_images": 1,
        "reload_deps": {},
    },
    "deferred_wpo": {
        "has_editor": False, "has_embedded": True, "embedded_editor": False, "compare_editor_image": False,
        "pass_marker": "DEFERRED_WPO PASS",
        "image_pattern": r"^DEFERRED_WPO IMAGE ([0-9a-f]{64})$",
        "expected_images": 1,
        "reload_deps": {},
    },
    "gpu_particles": {
        "has_editor": False, "has_embedded": True, "embedded_editor": False, "compare_editor_image": False,
        "pass_marker": "GPU_PARTICLES PASS",
        "image_pattern": r"^GPU_PARTICLES IMAGE ([0-9a-f]{64})$",
        "expected_images": 1,
        "reload_deps": {
            "particle_expand.slang": ["particle_expand.slang"],
        },
    },
    "luisa_compute": {
        "has_editor": False, "has_embedded": False, "embedded_editor": False, "compare_editor_image": False,
        "pass_marker": "LUISA_COMPUTE PASS",
        "reload_deps": {},
    },
    "core_48_interop": {
        "has_editor": False, "has_embedded": False, "embedded_editor": False, "compare_editor_image": False,
        "pass_marker": "CORE_48_INTEROP PASS",
        "reload_deps": {},
    },
}

RUNTIME_SHIM = """extends Node

signal _suite_finished(code: int)
var _suite_done := false
var root: Window:
\tget:
\t\treturn get_tree().root

func create_timer(time_sec: float, process_always: bool = true, process_in_physics: bool = false, ignore_time_scale: bool = false) -> SceneTreeTimer:
\treturn get_tree().create_timer(time_sec, process_always, process_in_physics, ignore_time_scale)

func quit(code: int = 0) -> void:
\tif not _suite_done:
\t\t_suite_done = true
\t\t_suite_finished.emit(code)
"""

EDITOR_SHIM = """@tool
extends Node

signal _suite_finished(code: int)
var _suite_done := false

func _yutrel_finish(code: int = 0) -> void:
\tif not _suite_done:
\t\t_suite_done = true
\t\t_suite_finished.emit(code)
"""

UNIFIED_RUNTIME_RUNNER_GD = """extends SceneTree

func _initialize() -> void:
\t_run_all.call_deferred()

func _cleanup_root(keep: Array) -> void:
\tfor ch in root.get_children():
\t\tif ch not in keep:
\t\t\troot.remove_child(ch)
\t\t\tch.free()

func _run_all() -> void:
\tvar raw := OS.get_environment("YUTREL_TEST_SUITES")
\tvar suite_names := raw.split(",", false)
\tvar total_failures := 0
\tvar keep := root.get_children()
\troot.disable_3d = true

\tfor s in suite_names:
\t\tvar suite_name: String = s.strip_edges()
\t\tif suite_name.is_empty():
\t\t\tcontinue
\t\tvar t0 := Time.get_ticks_msec()
\t\tprint("YUTREL_SUITE_BEGIN ", suite_name)
\t\tProjectSettings.set_setting("rendering/yutrel/path_tracer/enabled", suite_name == "pathtracer")
\t\tvar script_path := "res://suites/%s/test_%s_adapted.gd" % [suite_name, suite_name]
\t\tvar script: Script = load(script_path)
\t\tif script == null:
\t\t\tpush_error("Failed to load suite script: " + script_path)
\t\t\tprint("YUTREL_SUITE_END %s code=1 ms=0" % suite_name)
\t\t\ttotal_failures += 1
\t\t\tcontinue
\t\tvar host: Node = script.new()
\t\troot.add_child(host)
\t\thost._yutrel_suite_start()
\t\tvar code: int = 0
\t\tif not host._suite_done:
\t\t\tcode = await host._suite_finished
\t\t# Let host finish emitting _suite_finished so it is unlocked before freeing.
\t\tawait process_frame
\t\tProjectSettings.set_setting("rendering/yutrel/path_tracer/enabled", false)
\t\t_cleanup_root(keep)
\t\troot.disable_3d = true
\t\tawait process_frame
\t\tawait RenderingServer.frame_post_draw
\t\tvar elapsed := Time.get_ticks_msec() - t0
\t\tprint("YUTREL_SUITE_END %s code=%d ms=%d" % [suite_name, code, elapsed])
\t\tif code != 0:
\t\t\ttotal_failures += 1

\tprint("YUTREL_UNIFIED_RUNTIME_DONE failures=%d" % total_failures)
\tquit(total_failures)
"""

UNIFIED_EDITOR_PLUGIN_CFG = """[plugin]
name="Yutrel Unified Editor Test Runner"
description="Runs all Yutrel editor verification suites inside a single Godot Editor launch."
author="Yutrel"
version="1.0"
script="plugin.gd"
"""

UNIFIED_EDITOR_RUNNER_GD = """@tool
extends EditorPlugin

var _cam_saved := false
var _cam_cull_mask: int = 0
var _cam_transform := Transform3D.IDENTITY
var _cam_projection: int = Camera3D.PROJECTION_PERSPECTIVE
var _cam_fov: float = 70.0
var _cam_size: float = 1.0
var _cam_near: float = 0.05
var _cam_far: float = 4000.0

func _enter_tree() -> void:
\t_run_all.call_deferred()

func _find_yutrel_menu(node: Node) -> MenuButton:
\tif node is MenuButton and node.text == "Yutrel":
\t\treturn node
\tfor child in node.get_children(true):
\t\tvar menu := _find_yutrel_menu(child)
\t\tif menu:
\t\t\treturn menu
\treturn null

func _capture_editor_camera() -> void:
\tvar view := EditorInterface.get_editor_viewport_3d(0)
\tif view:
\t\tvar cam := view.get_camera_3d()
\t\tif cam:
\t\t\t_cam_saved = true
\t\t\t_cam_cull_mask = cam.cull_mask
\t\t\t_cam_transform = cam.global_transform
\t\t\t_cam_projection = cam.projection
\t\t\t_cam_fov = cam.fov
\t\t\t_cam_size = cam.size
\t\t\t_cam_near = cam.near
\t\t\t_cam_far = cam.far

func _reset_editor_view() -> void:
\tEditorInterface.get_selection().clear()
\tvar view := EditorInterface.get_editor_viewport_3d(0)
\tif view:
\t\tif _cam_saved:
\t\t\tvar cam := view.get_camera_3d()
\t\t\tif cam:
\t\t\t\tcam.cull_mask = _cam_cull_mask
\t\t\t\tcam.global_transform = _cam_transform
\t\t\t\tif _cam_projection == Camera3D.PROJECTION_ORTHOGONAL:
\t\t\t\t\tcam.set_orthogonal(_cam_size, _cam_near, _cam_far)
\t\t\t\telse:
\t\t\t\t\tcam.set_perspective(_cam_fov, _cam_near, _cam_far)
\t\tvar menu := _find_yutrel_menu(view.get_parent().get_parent())
\t\tif menu:
\t\t\tvar popup := menu.get_popup()
\t\t\tif popup.get_item_index(0) >= 0:
\t\t\t\tpopup.id_pressed.emit(0)

func _run_all() -> void:
\t# Single 35-frame warmup for the entire editor session (replaces 12x35 warmups).
\tfor _i in 35:
\t\tawait get_tree().process_frame
\tEditorInterface.set_main_screen_editor("3D")
\tawait get_tree().process_frame
\t_capture_editor_camera()
\tvar raw := OS.get_environment("YUTREL_EDITOR_SUITES")
\tvar suite_names := raw.split(",", false)
\tvar total_failures := 0

\tfor s in suite_names:
\t\tvar suite_name: String = s.strip_edges()
\t\tif suite_name.is_empty():
\t\t\tcontinue
\t\tvar t0 := Time.get_ticks_msec()
\t\t_reset_editor_view()
\t\tawait get_tree().process_frame
\t\tprint("YUTREL_SUITE_BEGIN ", suite_name)
\t\tvar script_path := "res://suites/%s/editor_test_adapted.gd" % suite_name
\t\tvar script: Script = load(script_path)
\t\tif script == null:
\t\t\tpush_error("Failed to load editor test script: " + script_path)
\t\t\tprint("YUTREL_SUITE_END %s code=1 ms=0" % suite_name)
\t\t\ttotal_failures += 1
\t\t\tcontinue
\t\tvar host: Node = script.new()
\t\tadd_child(host)
\t\thost._yutrel_suite_start()
\t\tvar code: int = 0
\t\tif not host._suite_done:
\t\t\tcode = await host._suite_finished
\t\tawait get_tree().process_frame
\t\tremove_child(host)
\t\thost.free()
\t\t_reset_editor_view()
\t\tfor _f in 2:
\t\t\tawait get_tree().process_frame
\t\tvar elapsed := Time.get_ticks_msec() - t0
\t\tprint("YUTREL_SUITE_END %s code=%d ms=%d" % [suite_name, code, elapsed])
\t\tif code != 0:
\t\t\ttotal_failures += 1

\tprint("YUTREL_UNIFIED_EDITOR_DONE failures=%d" % total_failures)
\tget_tree().quit(total_failures)
"""


def rewrite_res_paths(text: str, suite_name: str) -> str:
    return text.replace('"res://', f'"res://suites/{suite_name}/')


def adapt_runtime_script(text: str, suite_name: str) -> str:
    text = rewrite_res_paths(text, suite_name)
    text = re.sub(r"^extends SceneTree\b", RUNTIME_SHIM.rstrip(), text, count=1, flags=re.M)
    text = re.sub(r"^func _initialize\(\)\s*->\s*void:", "func _yutrel_suite_start() -> void:", text, count=1, flags=re.M)
    text = re.sub(r"\bawait\s+process_frame\b", "await get_tree().process_frame", text)
    return text


def adapt_editor_plugin(text: str, suite_name: str) -> str:
    text = rewrite_res_paths(text, suite_name)
    text = re.sub(r"^@tool\s*\nextends EditorPlugin\b", EDITOR_SHIM.rstrip(), text, count=1, flags=re.M)
    text = re.sub(r"^func _enter_tree\(\)\s*->\s*void:", "func _yutrel_suite_start() -> void:", text, count=1, flags=re.M)
    # Unified editor host already waited 35 frames once at startup; reduce per-suite warmup to 2 frames.
    text = re.sub(r"^(\t+)for i in 35:", r"\1for i in 2:", text, flags=re.M)

    lines = text.splitlines()
    out = []
    for idx, line in enumerate(lines):
        m = re.match(r"^(\s*)get_tree\(\)\.quit\((.*)\)\s*$", line)
        if m:
            indent, arg = m.group(1), m.group(2)
            out.append(f"{indent}_yutrel_finish({arg})")
            # Ensure early quits stop executing the rest of run() without duplicate returns.
            next_line = ""
            for j in range(idx + 1, len(lines)):
                if lines[j].strip():
                    next_line = lines[j]
                    break
            if not next_line.startswith(indent + "return"):
                out.append(f"{indent}return")
        else:
            out.append(line)
    return "\n".join(out) + "\n"


def stage_unified_project(project_dir: Path, suites: list[str], *, enable_editor_plugin: bool) -> None:
    if project_dir.exists():
        shutil.rmtree(project_dir)
    project_dir.mkdir(parents=True, exist_ok=True)
    cert = project_dir / "ca-bundle.crt"
    shutil.copyfile(ROOT / "thirdparty/certs/ca-bundle.crt", cert)

    for suite in suites:
        src_dir = TESTS_DIR / suite
        dst_dir = project_dir / "suites" / suite
        dst_dir.mkdir(parents=True, exist_ok=True)
        for item in src_dir.iterdir():
            if item.name in (".godot", "__pycache__", "verify.py", "project.godot", "addons"):
                continue
            dst_item = dst_dir / item.name
            if item.is_file():
                if item.suffix in (".gd", ".tscn", ".tres"):
                    content = item.read_text(encoding="utf-8")
                    if item.name == f"test_{suite}.gd":
                        (dst_dir / f"test_{suite}_adapted.gd").write_text(
                            adapt_runtime_script(content, suite), encoding="utf-8"
                        )
                    else:
                        dst_item.write_text(rewrite_res_paths(content, suite), encoding="utf-8")
                else:
                    shutil.copyfile(item, dst_item)
        if SUITES[suite]["has_editor"]:
            plugin_src = src_dir / "addons" / f"{suite}_test" / "plugin.gd"
            if plugin_src.exists():
                (dst_dir / "editor_test_adapted.gd").write_text(
                    adapt_editor_plugin(plugin_src.read_text(encoding="utf-8"), suite),
                    encoding="utf-8",
                )

    (project_dir / "unified_runtime_runner.gd").write_text(UNIFIED_RUNTIME_RUNNER_GD, encoding="utf-8")

    plugin_section = ""
    main_scene = ""
    if enable_editor_plugin:
        addon_dir = project_dir / "addons" / "yutrel_unified_editor"
        addon_dir.mkdir(parents=True, exist_ok=True)
        (addon_dir / "plugin.cfg").write_text(UNIFIED_EDITOR_PLUGIN_CFG, encoding="utf-8")
        (addon_dir / "plugin.gd").write_text(UNIFIED_EDITOR_RUNNER_GD, encoding="utf-8")
        plugin_section = (
            '\n[editor_plugins]\n'
            'enabled=PackedStringArray("res://addons/yutrel_unified_editor/plugin.cfg")\n'
        )
        first_editor = next((s for s in suites if SUITES[s]["has_editor"]), "csm")
        main_scene = f'run/main_scene="res://suites/{first_editor}/editor_scene.tscn"\n'

    (project_dir / "project.godot").write_text(
        'config_version=5\n\n'
        '[application]\n'
        'config/name="Yutrel Unified Verification"\n'
        f'{main_scene}\n'
        '[debug]\n'
        'settings/stdout/print_gpu_profile=true\n\n'
        '[display]\n'
        'window/size/viewport_width=640\n'
        'window/size/viewport_height=360\n'
        'window/vsync/vsync_mode=0\n'
        f'{plugin_section}\n'
        '[rendering]\n'
        'renderer/rendering_method="yutrel"\n\n'
        '[network]\n'
        'tls/certificate_bundle_override="res://ca-bundle.crt"\n',
        encoding="utf-8",
    )


def prepare_helper_spirvs(spirv_dir: Path, suites: list[str]) -> dict[str, str]:
    spirv_dir.mkdir(parents=True, exist_ok=True)
    newest_shader_ns = max(
        max((p.stat().st_mtime_ns for p in SHADERS_DIR.glob("*.slang")), default=0),
        Path(__file__).stat().st_mtime_ns,
    )
    jobs = []
    env_extra: dict[str, str] = {}
    if "rt_reflection" in suites:
        for shader, binary in (("rt_reflection_upsample", "upsample.spv"), ("dlss_rr_guides", "guides.spv")):
            out = spirv_dir / binary
            if not out.exists() or out.stat().st_mtime_ns < newest_shader_ns:
                jobs.append(["slangc", str(SHADERS_DIR / f"{shader}.slang"), "-I", str(SHADERS_DIR),
                             "-entry", "compute_main", "-target", "spirv", "-profile", "spirv_1_6",
                             "-emit-spirv-directly", "-o", str(out)])
        env_extra["YUTREL_REFLECTION_REGION_SPIRV"] = str(spirv_dir / "upsample.spv")
    if "upscaler" in suites:
        vel_dir = spirv_dir / "velocity"
        vel_dir.mkdir(parents=True, exist_ok=True)
        std_wrap_dir = vel_dir / "_std_wrap"
        std_wrap_dir.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(SHADERS_DIR / "materials" / "standard_pbr.slang", std_wrap_dir / "yutrel_user_material.slang")
        std_wrapper = std_wrap_dir / "base_pass_wrapper.slang"
        std_wrapper.write_text(
            "import common;\n"
            "import yutrel_user_material;\n"
            "import custom_material_pass;\n"
            "import surface;\n"
            "import gbuffer;\n"
            "[[vk::binding(0, 1)]] StructuredBuffer<MaterialParams> g_material_params;\n"
            "[[vk::binding(3, 0)]] SamplerState yutrel_material_sampler;\n"
            "[[vk::binding(4, 0)]] StructuredBuffer<GpuVertexPosition> mega_positions;\n"
            "[[vk::binding(5, 0)]] StructuredBuffer<GpuVertexAttributes> mega_attributes;\n"
            "[[vk::constant_id(0)]] const bool scissor = false;\n"
            "[shader(\"vertex\")] VertexOutput vertex_main(uint vertex_id : SV_VulkanVertexID, uint draw_id : SV_StartInstanceLocation) {\n"
            "    InstanceData instance = instances[draw_id];\n"
            "    GpuVertexPosition pos = mega_positions[vertex_id];\n"
            "    GpuVertexAttributes attr = mega_attributes[vertex_id];\n"
            "    VertexOutput output = transform_pulled_geometry(pos, attr, instance);\n"
            "    output.position = clip_position_from_local(pos.position, instance, frame);\n"
            "    output.curr_clip = mul_4x4(frame.unjittered_view_projection, float4(output.world_pos, 1));\n"
            "    output.prev_clip = mul_4x4(frame.prev_unjittered_view_projection, float4(mul_3x4(instance.prev_model, float4(pos.position, 1.0)), 1));\n"
            "    return output;\n"
            "}\n"
            "SurfaceData camera_surface(VertexOutput v, bool front) {\n"
            "    RasterMaterialData mat = materials[v.material_id];\n"
            "    float3 view_dir = frame.camera_forward.w != 0 ? frame.camera_forward.xyz : frame.camera_position.xyz - v.world_pos;\n"
            "    return evaluate_custom_surface(v, front, mat, normalize_or(view_dir, float3(0, 0, 1)),\n"
            "            frame.frame_index, yutrel_material_sampler, g_material_params[mat.param_index], false, frame.camera_position.w != 0.0);\n"
            "}\n"
            "[shader(\"fragment\")] GBufferTargets fragment_main(VertexOutput v, bool front : SV_IsFrontFace) {\n"
            "    SurfaceData s = camera_surface(v, front);\n"
            "    if (scissor && s.alpha < materials[v.material_id].alpha_scissor_threshold) discard;\n"
            "    return encode_gbuffer(s, motion_vector_3d(v.curr_clip, v.prev_clip));\n"
            "}\n",
            encoding="utf-8",
        )
        for stage in ("vertex", "fragment"):
            out = vel_dir / f"base_pass-{stage}.spv"
            if not out.exists() or out.stat().st_mtime_ns < newest_shader_ns:
                jobs.append(["slangc", str(std_wrapper), "-I", str(std_wrap_dir), "-I", str(SHADERS_DIR),
                             "-entry", f"{stage}_main", "-target", "spirv", "-profile", "spirv_1_6",
                             "-emit-spirv-directly", "-o", str(out)])
            out_sky = vel_dir / f"skybox-{stage}.spv"
            if not out_sky.exists() or out_sky.stat().st_mtime_ns < newest_shader_ns:
                jobs.append(["slangc", str(SHADERS_DIR / "skybox.slang"), "-I", str(SHADERS_DIR),
                             "-entry", f"{stage}_main", "-target", "spirv", "-profile", "spirv_1_6",
                             "-emit-spirv-directly", "-o", str(out_sky)])
        env_extra["YUTREL_VELOCITY_SPIRV_DIR"] = str(vel_dir)
    if jobs:
        with ThreadPoolExecutor(max_workers=len(jobs)) as pool:
            list(pool.map(lambda cmd: subprocess.run(cmd, check=True), jobs))
    return env_extra


def validate_all_spirv_and_embedded_header(work_dir: Path) -> float:
    t0 = time.monotonic()
    header = SHADERS_DIR / "yutrel_embedded_shaders.gen.h"
    text = header.read_text(encoding="utf-8")
    sources = dict(re.findall(r"source_(\d+)\[\] = \{([^}]*)\}", text))
    checked = 0
    for filename, index in re.findall(r'\{ "([^"]+)", source_(\d+),', text):
        data = bytes.fromhex(" ".join(re.findall(r"0x([\da-f]{2})", sources[index])))
        if data[-1:] != b"\0" or data[:-1] != (SHADERS_DIR / filename).read_bytes():
            raise RuntimeError(f"Embedded shader {filename} differs from disk source")
        checked += 1

    out_dir = work_dir / "spirv-val"
    out_dir.mkdir(parents=True, exist_ok=True)
    slang_files = sorted(SHADERS_DIR.glob("*.slang"))

    def _check(src: Path) -> int:
        stages = re.findall(r'^\[shader\("(\w+)"\)\]', src.read_text(encoding="utf-8"), re.M)
        if not stages:
            return 0
        spv = out_dir / f"{src.stem}.spv"
        subprocess.run(["slangc", str(src), "-I", str(SHADERS_DIR),
                        "-target", "spirv", "-profile", "spirv_1_6",
                        "-emit-spirv-directly", "-o", str(spv)], check=True)
        subprocess.run(["spirv-val", "--target-env", "vulkan1.4", str(spv)], check=True)
        return len(stages)

    with ThreadPoolExecutor(max_workers=min(12, max(1, len(slang_files)))) as pool:
        stage_count = sum(pool.map(_check, slang_files))
    if stage_count < 17:
        raise RuntimeError(f"Expected >= 17 shader stages, got {stage_count}")
    dt = time.monotonic() - t0
    print(f"[spirv-val] verified {checked} embedded files + {stage_count} SPIR-V stages in {dt:.2f}s", flush=True)
    return dt


def _wait_in_log(process, log: Path, predicate, desc: str, offset: int = 0, timeout: float = 90.0) -> str:
    deadline = time.monotonic() + timeout
    chunk = ""
    while time.monotonic() < deadline:
        if log.exists():
            chunk = log.read_bytes()[offset:].decode("utf-8", errors="replace")
            if predicate(chunk):
                return chunk
        if process.poll() is not None:
            break
        time.sleep(0.02)
    raise RuntimeError(f"Timed out waiting for {desc} in {log}\n{chunk[-3000:]}")


def _drive_hot_reloads(process, log: Path, suites: list[str], markers: dict[str, Path], originals: dict[Path, tuple[int, int]]) -> None:
    search_offset = 0
    for suite in suites:
        deps = SUITES[suite]["reload_deps"]
        if not deps:
            continue
        prefix = suite.upper()
        ready_token = f"{prefix} READY FOR RELOAD"
        _wait_in_log(process, log, lambda txt: ready_token in txt, ready_token, offset=search_offset)
        # Advance search_offset right to the ready token so checks apply to this suite.
        full_bytes = log.read_bytes()
        idx = full_bytes.find(ready_token.encode("utf-8"), search_offset)
        search_offset = idx + len(ready_token)

        if SUITES[suite].get("ibl_reload"):
            for filename, modules, expected_bakes in IBL_RELOAD_ORDER:
                path = SHADERS_DIR / filename
                st = path.stat()
                if path not in originals:
                    originals[path] = (st.st_atime_ns, st.st_mtime_ns)
                off = log.stat().st_size
                os.utime(path, ns=(st.st_atime_ns, max(st.st_mtime_ns, time.time_ns()) + 3_000_000_000))
                if expected_bakes:
                    _wait_in_log(process, log, lambda txt: IBL_BAKE_MARKER in txt, f"IBL bake after {filename}", offset=off)
                _wait_in_log(
                    process, log,
                    lambda txt, mods=modules: all(f"hot-reloaded {m}." in txt for m in mods),
                    f"hot-reload of {filename}", offset=off,
                )
                time.sleep(0.12)
                bakes = log.read_bytes()[off:].decode("utf-8", errors="replace").count(IBL_BAKE_MARKER)
                if bakes != expected_bakes:
                    raise RuntimeError(f"ibl reload {filename}: expected {expected_bakes} bakes, got {bakes}")
        else:
            for module, dependents in deps.items():
                path = SHADERS_DIR / module
                st = path.stat()
                if path not in originals:
                    originals[path] = (st.st_atime_ns, st.st_mtime_ns)
                off = log.stat().st_size
                os.utime(path, ns=(st.st_atime_ns, max(st.st_mtime_ns, time.time_ns()) + 3_000_000_000))
                _wait_in_log(
                    process, log,
                    lambda txt, mods=dependents: all(f"hot-reloaded {m}." in txt for m in mods),
                    f"{suite} hot-reload of {module} -> {dependents}", offset=off,
                )
        markers[suite].touch()
        search_offset = log.stat().st_size


def split_suite_logs(full_text: str) -> dict[str, str]:
    sections: dict[str, str] = {}
    matches = list(re.finditer(r"^YUTREL_SUITE_BEGIN (\w+)\s*$", full_text, re.M))
    for i, m in enumerate(matches):
        name = m.group(1)
        start = m.end()
        end_m = re.search(rf"^YUTREL_SUITE_END {name} code=(\d+) ms=(\d+)\s*$", full_text[start:], re.M)
        end = start + end_m.start() if end_m else (matches[i + 1].start() if i + 1 < len(matches) else len(full_text))
        sections[name] = full_text[start:end]
    return sections


def run_consolidated_godot(
    exe: Path,
    work_dir: Path,
    label: str,
    suites: list[str],
    *,
    editor: bool = False,
    embedded: bool = False,
    hot_reload: bool = False,
    validation: bool = True,
    env_extra: dict[str, str] | None = None,
) -> dict:
    t0 = time.monotonic()
    run_dir = work_dir / label
    project_dir = run_dir / "project"
    appdata = run_dir / "appdata"
    stage_unified_project(project_dir, suites, enable_editor_plugin=editor)

    if editor:
        settings = appdata / "Godot/editor_settings-4.8.tres"
        settings.parent.mkdir(parents=True, exist_ok=True)
        cert_path = json.dumps((project_dir / "ca-bundle.crt").as_posix())
        port_base = 26200 if embedded else 26100
        settings.write_text(
            '[gd_resource type="EditorSettings" format=3]\n\n[resource]\n'
            'interface/editor/localization/editor_language = "en"\n'
            'network/connection/check_for_updates = 0\n'
            f'network/language_server/remote_port = {port_base + 5}\n'
            f'network/debug_adapter/remote_port = {port_base + 6}\n'
            f'network/debug/remote_port = {port_base + 7}\n'
            f'network/tls/editor_tls_certificates = {cert_path}\n',
            encoding="utf-8",
        )
    else:
        appdata.mkdir(parents=True, exist_ok=True)

    env = dict(os.environ, APPDATA=str(appdata), LOCALAPPDATA=str(appdata), VK_LOADER_DEBUG="layer")
    env.setdefault("YUTREL_HIDDEN_WINDOW", "1")
    if "VULKAN_SDK" in env:
        env["VK_LAYER_PATH"] = str(Path(env["VULKAN_SDK"]) / "Bin")
    for k in list(env.keys()):
        if k.startswith("YUTREL_") and (k.endswith("_RELOAD_MARKER") or k in (
            "YUTREL_FORCE_EMBEDDED_SHADERS", "YUTREL_DISABLE_HOT_RELOAD",
            "YUTREL_HOT_RELOAD_POLL_MS", "YUTREL_TEST_SUITES", "YUTREL_EDITOR_SUITES",
        )):
            env.pop(k, None)
    if env_extra:
        env.update(env_extra)
    if embedded:
        env["YUTREL_FORCE_EMBEDDED_SHADERS"] = "1"
    markers: dict[str, Path] = {}
    if hot_reload:
        env["YUTREL_HOT_RELOAD_POLL_MS"] = "15"
        for s in suites:
            if SUITES[s]["reload_deps"]:
                m = run_dir / f"reload-done-{s}"
                m.unlink(missing_ok=True)
                markers[s] = m
                env[f"YUTREL_{s.upper()}_RELOAD_MARKER"] = str(m)
    else:
        env["YUTREL_DISABLE_HOT_RELOAD"] = "1"

    if editor:
        env["YUTREL_EDITOR_SUITES"] = ",".join(suites)
    else:
        env["YUTREL_TEST_SUITES"] = ",".join(suites)

    args = [str(exe), "--path", str(project_dir), "--rendering-method", "yutrel", "--rendering-driver", "vulkan",
            "--verbose", "--single-window"]
    if validation:
        args.append("--gpu-validation")
    if not editor:
        args.extend(["--fixed-fps", "60", "--script", "res://unified_runtime_runner.gd"])
    else:
        first_editor = next((s for s in suites if SUITES[s]["has_editor"]), "csm")
        args.extend(["--editor", f"res://suites/{first_editor}/editor_scene.tscn"])

    log = run_dir / f"{label}.log"
    originals: dict[Path, tuple[int, int]] = {}
    reload_error: list[BaseException] = []

    with log.open("wb") as stream:
        process = subprocess.Popen(
            args, stdout=stream, stderr=subprocess.STDOUT, env=env,
            creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0),
        )
        try:
            if hot_reload:
                def _watch():
                    try:
                        _drive_hot_reloads(process, log, suites, markers, originals)
                    except BaseException as exc:
                        reload_error.append(exc)
                        process.kill()

                t = threading.Thread(target=_watch, daemon=True)
                t.start()
                status = process.wait(timeout=240)
                t.join(timeout=5)
                if reload_error:
                    raise reload_error[0]
            else:
                status = process.wait(timeout=240)
        finally:
            if process.poll() is None:
                process.kill()
                process.wait(timeout=10)
            for path, stamps in originals.items():
                os.utime(path, ns=stamps)

    text = log.read_text(encoding="utf-8", errors="replace")
    errors = re.findall(r"^.*(?:ERROR:|Validation Error|VUID-|leaked|still in use at exit).*$", text, re.M | re.I)
    if validation and 'Insert instance layer "VK_LAYER_KHRONOS_validation"' not in text:
        raise RuntimeError(f"[{label}] Vulkan validation layer did not attach! See {log}")
    if status != 0 or errors:
        raise RuntimeError(f"[{label}] failed (exit={status}): {errors[:12]}. See {log}")

    sections = split_suite_logs(text)
    images: dict[str, list[str]] = {}
    timings_ms: dict[str, int] = {}

    for s in suites:
        m_end = re.search(rf"^YUTREL_SUITE_END {s} code=(\d+) ms=(\d+)\s*$", text, re.M)
        if not m_end or int(m_end.group(1)) != 0:
            raise RuntimeError(f"[{label}] suite '{s}' failed or did not finish. See {log}")
        timings_ms[s] = int(m_end.group(2))
        sec = sections.get(s, "")
        prefix = s.upper()
        pass_token = f"{prefix} EDITOR PASS" if editor else SUITES[s].get("pass_marker", f"{prefix} RUNTIME PASS")
        if pass_token not in sec:
            raise RuntimeError(f"[{label}] suite '{s}' missing '{pass_token}'. See {log}")

        # Per-suite extra behavioral invariants
        if not editor and s == "ibl":
            active = sec.split("LIVE SKY CHANGES BEGIN", 1)[1].split("LIVE SKY CHANGES END", 1)[0]
            if IBL_BAKE_MARKER in active:
                raise RuntimeError(f"[{label}] ibl: changing sky rotation/intensity triggered a bake. See {log}")
        if not editor and s == "volumetric_cloud":
            stationary = sec.split("CLOUD STATIC IBL BEGIN", 1)[1].split("CLOUD STATIC IBL END", 1)[0]
            if IBL_BAKE_MARKER in stationary:
                raise RuntimeError(f"[{label}] volumetric_cloud: stationary clouds triggered an IBL rebake. See {log}")
        if s == "postprocess":
            warnings = re.findall(r"^.*(?:Validation Warning|WARNING:|Vulkan[^\n]*WARNING).*$", sec, re.M | re.I)
            if warnings:
                raise RuntimeError(f"[{label}] postprocess: unexpected warnings {warnings[:5]}. See {log}")
        if not editor and s == "postprocess":
            batch = sec.split("POSTPROCESS CACHE BEGIN", 1)[1].split("POSTPROCESS CACHE END", 1)[0]
            if batch.count("Yutrel: baked color grading LUT.") != 1:
                raise RuntimeError(f"[{label}] postprocess: expected 1 LUT bake across display/grading edits. See {log}")
            if hot_reload:
                reloads = sec.split("POSTPROCESS READY FOR RELOAD", 1)[1].split("POSTPROCESS CACHE BEGIN", 1)[0]
                if reloads.count("Yutrel: baked color grading LUT.") != 2:
                    raise RuntimeError(f"[{label}] postprocess: expected 2 LUT bakes across LUT+output reloads. See {log}")

        img_pat = SUITES[s].get("image_pattern", rf"^{prefix} IMAGE ([0-9a-f]{{64}})$")
        images[s] = re.findall(img_pat, sec, re.M)

    if embedded:
        all_expected_modules = set()
        for s in suites:
            for mods in SUITES[s]["reload_deps"].values():
                all_expected_modules.update(mods)
        if not editor:
            for mod in sorted(all_expected_modules):
                if f"loaded {mod} from embedded sources." not in text:
                    raise RuntimeError(f"[{label}] shader {mod} did not load from embedded sources. See {log}")

    elapsed = time.monotonic() - t0
    print(f"[{label}] PASSED {len(suites)} suites in {elapsed:.2f}s ({log})", flush=True)
    return {"elapsed": elapsed, "images": images, "timings_ms": timings_ms, "log": log}


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("exe", nargs="?", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--full", action="store_true",
                        help="Run full regression (runtime disk+hotreload, runtime embedded, editor disk, editor embedded, spirv-val)")
    parser.add_argument("--suites", type=str, default="",
                        help="Comma-separated subset of suites (default: all)")
    parser.add_argument("--no-validation", action="store_true",
                        help="Skip --gpu-validation for ultra-fast local smoke runs")
    args = parser.parse_args()

    exe = args.exe.resolve()
    if not exe.exists():
        raise FileNotFoundError(f"Godot executable not found: {exe}")

    if args.suites:
        selected = [s.strip() for s in args.suites.split(",") if s.strip()]
        unknown = [s for s in selected if s not in SUITES]
        if unknown:
            raise SystemExit(f"Unknown suites: {unknown}. Available: {', '.join(SUITES)}")
    else:
        selected = list(SUITES.keys())

    t_total = time.monotonic()
    WORK_ROOT.mkdir(parents=True, exist_ok=True)
    env_extra = prepare_helper_spirvs(WORK_ROOT / "helper_spirv", selected)
    validation = not args.no_validation

    if not args.full:
        res = run_consolidated_godot(
            exe, WORK_ROOT, "unit-runtime", selected,
            editor=False, embedded=False, hot_reload=False,
            validation=validation, env_extra=env_extra,
        )
        total = time.monotonic() - t_total
        print("\n=== YUTREL UNIT TEST TIMINGS (SINGLE GODOT PROCESS) ===")
        for s in selected:
            print(f"  {s:16s} {res['timings_ms'][s]:5d} ms")
        print(f"TOTAL: {len(selected)}/{len(selected)} suites PASSED in {total:.2f}s (1 Godot process, validation={'ON' if validation else 'OFF'})")
        return

    # Full consolidated regression: max 4 parallel Godot processes + parallel spirv-val!
    embedded_runtime_suites = [s for s in selected if SUITES[s]["has_embedded"]]
    editor_disk_suites = [s for s in selected if SUITES[s]["has_editor"]]
    editor_embedded_suites = [s for s in selected if SUITES[s]["embedded_editor"]]

    futures = {}
    with ThreadPoolExecutor(max_workers=5) as pool:
        if "ibl" in selected:
            futures["spirv-val"] = pool.submit(validate_all_spirv_and_embedded_header, WORK_ROOT)
        futures["runtime-disk"] = pool.submit(
            run_consolidated_godot, exe, WORK_ROOT, "runtime-disk", selected,
            editor=False, embedded=False, hot_reload=True, validation=validation, env_extra=env_extra,
        )
        if embedded_runtime_suites:
            futures["runtime-embedded"] = pool.submit(
                run_consolidated_godot, exe, WORK_ROOT, "runtime-embedded", embedded_runtime_suites,
                editor=False, embedded=True, hot_reload=False, validation=validation, env_extra=env_extra,
            )
        if editor_disk_suites:
            futures["editor-disk"] = pool.submit(
                run_consolidated_godot, exe, WORK_ROOT, "editor-disk", editor_disk_suites,
                editor=True, embedded=False, hot_reload=False, validation=validation, env_extra=env_extra,
            )
        if editor_embedded_suites:
            futures["editor-embedded"] = pool.submit(
                run_consolidated_godot, exe, WORK_ROOT, "editor-embedded", editor_embedded_suites,
                editor=True, embedded=True, hot_reload=False, validation=validation, env_extra=env_extra,
            )
        results = {k: fut.result() for k, fut in futures.items()}

    # Verify exact SHA-256 HDR & editor image parity between disk and embedded runs.
    if "runtime-embedded" in results:
        disk_imgs = results["runtime-disk"]["images"]
        emb_imgs = results["runtime-embedded"]["images"]
        for s in embedded_runtime_suites:
            expected_n = SUITES[s].get("expected_images", 1)
            if len(disk_imgs[s]) != expected_n or disk_imgs[s] != emb_imgs[s]:
                raise RuntimeError(f"Runtime disk vs embedded HDR image mismatch for '{s}': disk={disk_imgs[s]} emb={emb_imgs[s]}")

    if "editor-embedded" in results:
        ed_disk_imgs = results["editor-disk"]["images"]
        ed_emb_imgs = results["editor-embedded"]["images"]
        for s in editor_embedded_suites:
            if SUITES[s]["compare_editor_image"]:
                if len(ed_disk_imgs[s]) != 1 or ed_disk_imgs[s] != ed_emb_imgs[s]:
                    raise RuntimeError(f"Editor disk vs embedded image mismatch for '{s}': disk={ed_disk_imgs[s]} emb={ed_emb_imgs[s]}")

    total = time.monotonic() - t_total
    print("\n=== YUTREL FULL REGRESSION SUMMARY ===")
    for k in ("runtime-disk", "runtime-embedded", "editor-disk", "editor-embedded"):
        if k in results:
            r = results[k]
            print(f"  {k:18s}: {len(r['timings_ms']):2d} suites in {r['elapsed']:.2f}s")
    print(f"TOTAL WALL TIME: {total:.2f}s (4 consolidated parallel processes, 0 shader moves, all disk==embedded hashes match!)")


if __name__ == "__main__":
    main()
