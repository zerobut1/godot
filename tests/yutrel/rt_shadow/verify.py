"""Verify directional RT shadows, denoising, editor output and shader reload under Vulkan validation."""

import sys
from pathlib import Path

FIXTURE = Path(__file__).resolve().parent
SHADERS = ("shadows/rt_shadow_trace.slang", "shadows/rt_shadow_temporal.slang", "shadows/rt_shadow_denoise.slang", "shadows/rt_shadow_upsample.slang")
RELOAD_DEPENDENCIES = {
    "common/rt_geometry_prepare.slang": ["common/rt_geometry_prepare.slang"],
    "shadows/rt_shadow_common.slang": SHADERS,
    **{shader: [shader] for shader in SHADERS},
    "common/rt_scene_core.slang": ["shadows/rt_shadow_trace.slang"],
    "common/rt_scene.slang": ["shadows/rt_shadow_trace.slang"],
}

if __name__ == "__main__":
    sys.path.insert(0, str(FIXTURE.parent))
    from validation import verify_fixture

    verify_fixture(FIXTURE, __doc__, RELOAD_DEPENDENCIES, embedded_editor=True,
                   compare_editor_image=True)
