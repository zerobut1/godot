"""Verify Yutrel motion vectors, temporal upscaling and display-resolution overlays under Vulkan validation."""

import os
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory
from pathlib import Path

FIXTURE = Path(__file__).resolve().parent
SHADERS = ("common/depth_prepass.slang", "sky_clouds/skybox.slang")
RELOAD_DEPENDENCIES = {shader: [shader] for shader in SHADERS}

if __name__ == "__main__":
    sys.path.insert(0, str(FIXTURE.parent))
    from validation import slang_include_args, verify_fixture

    root = FIXTURE.parents[2]
    shaders = root / "servers/rendering/renderer_rd/shaders/yutrel"
    inc_args = slang_include_args(shaders)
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
            subprocess.run(["slangc", wrapper, "-I", wrap_dir, *inc_args, "-entry", f"{stage}_main",
                            "-target", "spirv", "-profile", "spirv_1_6", "-emit-spirv-directly",
                            "-o", Path(directory) / f"base_pass-{stage}.spv"], check=True)
            subprocess.run(["slangc", shaders / "sky_clouds/skybox.slang", *inc_args, "-entry", f"{stage}_main",
                            "-target", "spirv", "-profile", "spirv_1_6", "-emit-spirv-directly",
                            "-o", Path(directory) / f"skybox-{stage}.spv"], check=True)
        os.environ["YUTREL_VELOCITY_SPIRV_DIR"] = directory
        verify_fixture(FIXTURE, __doc__, RELOAD_DEPENDENCIES, embedded_editor=True)
