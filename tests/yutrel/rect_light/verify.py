"""Verify rectangular lights, native atlas sampling and direct and indirect lighting under Vulkan validation."""

import sys
from pathlib import Path

FIXTURE = Path(__file__).resolve().parent
PASSES = ["lighting/cluster_build.slang", "lighting/local_light.slang", "lighting/local_light_rt.slang"]
RELOAD_DEPENDENCIES = {
    "lighting/rect_light_common.slang": PASSES,
    "lighting/local_lights.slang": PASSES,
    "lighting/cluster_build.slang": ["lighting/cluster_build.slang"],
    "lighting/local_light.slang": ["lighting/local_light.slang", "lighting/local_light_rt.slang"],
    "lighting/local_light_rt.slang": ["lighting/local_light_rt.slang"],
}

if __name__ == "__main__":
    sys.path.insert(0, str(FIXTURE.parent))
    from validation import verify_fixture

    verify_fixture(FIXTURE, __doc__, RELOAD_DEPENDENCIES, embedded_editor=True,
                   compare_editor_image=True)
