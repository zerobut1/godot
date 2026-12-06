"""Verify Yutrel motion vectors, temporal upscaling and display-resolution overlays under Vulkan validation."""

import os
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory
from pathlib import Path

FIXTURE = Path(__file__).resolve().parent
SHADERS = ("depth_prepass.slang", "skybox.slang")
RELOAD_DEPENDENCIES = {shader: [shader] for shader in SHADERS}

if __name__ == "__main__":
    sys.path.insert(0, str(FIXTURE.parent))
    from validation import verify_fixture

    root = FIXTURE.parents[2]
    shaders = root / "servers/rendering/renderer_rd/shaders/yutrel"
    work = root / "bin/yutrel-validation/upscaler"
    work.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(dir=work) as directory:
        wrap_dir = Path(directory) / "_std_wrap"
        wrap_dir.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(shaders / "materials" / "standard_pbr.slang", wrap_dir / "yutrel_user_material.slang")
        wrapper = wrap_dir / "base_pass_wrapper.slang"
        wrapper.write_text(
            "import common;\nimport yutrel_user_material;\nimport custom_material_pass;\nimport surface;\nimport gbuffer;\n"
            "[[vk::binding(0, 1)]] StructuredBuffer<MaterialParams> g_material_params;\n"
            "[[vk::binding(3, 0)]] SamplerState yutrel_material_sampler;\n"
            "[[vk::constant_id(0)]] const bool scissor = false;\n"
            "struct CustomDraw { uint draw_id; };\n[[vk::push_constant]] ConstantBuffer<CustomDraw> draw;\n"
            "[shader(\"vertex\")] VertexOutput vertex_main(VertexInput input) { return transform_vertex(input, draw.draw_id); }\n"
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
            subprocess.run(["slangc", wrapper, "-I", wrap_dir, "-I", shaders, "-entry", f"{stage}_main",
                            "-target", "spirv", "-profile", "spirv_1_6", "-emit-spirv-directly",
                            "-o", Path(directory) / f"base_pass-{stage}.spv"], check=True)
            subprocess.run(["slangc", shaders / "skybox.slang", "-I", shaders, "-entry", f"{stage}_main",
                            "-target", "spirv", "-profile", "spirv_1_6", "-emit-spirv-directly",
                            "-o", Path(directory) / f"skybox-{stage}.spv"], check=True)
        os.environ["YUTREL_VELOCITY_SPIRV_DIR"] = directory
        verify_fixture(FIXTURE, __doc__, RELOAD_DEPENDENCIES, embedded_editor=True)
