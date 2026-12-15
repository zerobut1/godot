"""Verify ray-traced AO, denoising, editor output and shader reload under Vulkan validation."""

import sys
from pathlib import Path

FIXTURE = Path(__file__).resolve().parent
SHADERS = ("reflections_ao/rtao_trace.slang", "reflections_ao/rtao_temporal.slang", "reflections_ao/rtao_denoise.slang", "reflections_ao/rtao_upsample.slang")
RELOAD_DEPENDENCIES = {
    "reflections_ao/rtao_common.slang": [*SHADERS, "common/rt_geometry_prepare.slang"],
    "common/rt_geometry_prepare.slang": ["common/rt_geometry_prepare.slang"],
    **{shader: [shader] for shader in SHADERS},
}

if __name__ == "__main__":
    sys.path.insert(0, str(FIXTURE.parent))
    from validation import verify_fixture

    verify_fixture(FIXTURE, __doc__, RELOAD_DEPENDENCIES, embedded_editor=True,
                   compare_editor_image=True)
