"""Verify Yutrel specular reflections on Vulkan with disk and embedded shaders."""

import os
import subprocess
import sys
import tempfile
from pathlib import Path

FIXTURE = Path(__file__).resolve().parent
STAGES = [f"reflections_ao/rt_reflection_{stage}.slang" for stage in ("classify", "trace", "reproject", "prefilter", "temporal", "upsample")]
RELOAD_DEPENDENCIES = {
    "reflections_ao/rt_reflection_common.slang": STAGES,
    "common/rt_scene.slang": ["reflections_ao/rt_reflection_trace.slang"],
    **{stage: [stage] for stage in STAGES},
}

if __name__ == "__main__":
    sys.path.insert(0, str(FIXTURE.parent))
    from validation import slang_include_args, verify_fixture

    shaders = FIXTURE.parents[2] / "servers/rendering/renderer_rd/shaders/yutrel"
    inc_args = slang_include_args(shaders)
    with tempfile.TemporaryDirectory() as work:
        for source, binary in ((STAGES[-1], "upsample.spv"), ("post/dlss_rr_guides.slang", "guides.spv")):
            subprocess.run(["slangc", shaders / source, *inc_args, "-entry", "compute_main",
                            "-target", "spirv", "-profile", "spirv_1_6", "-emit-spirv-directly", "-o", Path(work) / binary], check=True)
        os.environ["YUTREL_REFLECTION_REGION_SPIRV"] = str(Path(work) / "upsample.spv")
        verify_fixture(FIXTURE, __doc__, RELOAD_DEPENDENCIES, embedded_editor=True, compare_editor_image=True)
