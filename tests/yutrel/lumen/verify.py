"""Verify Lumen HWRT lighting, editor views and shader hot reload under Vulkan validation."""

import sys
from pathlib import Path

FIXTURE = Path(__file__).resolve().parent
RELOAD_DEPENDENCIES = {
    "lumen/lumen_common.slang": [
        "lumen/lumen_composite.slang",
        "lumen/lumen_spg_place.slang",
        "lumen/lumen_rc_allocate_probes.slang",
        "lumen/lumen_srao_horizon_search.slang",
        "lumen/lumen_refl_classify_tiles.slang",
    ],
    "lumen/lumen_composite.slang": ["lumen/lumen_composite.slang"],
    "lumen/lumen_srao_horizon_search.slang": ["lumen/lumen_srao_horizon_search.slang"],
    "lumen/lumen_refl_classify_tiles.slang": ["lumen/lumen_refl_classify_tiles.slang"],
}

if __name__ == "__main__":
    sys.path.insert(0, str(FIXTURE.parent))
    from validation import verify_fixture

    verify_fixture(FIXTURE, __doc__, RELOAD_DEPENDENCIES, embedded_editor=True)
