"""Verify DDGI probe lighting, editor views and hot reload under Vulkan validation."""

import sys
from pathlib import Path

FIXTURE = Path(__file__).resolve().parent
RELOAD_DEPENDENCIES = {
    "ddgi/ddgi_common.slang": [
        "ddgi/ddgi_probe_trace.slang", "ddgi/ddgi_blend_irradiance.slang", "ddgi/ddgi_blend_distance.slang",
        "ddgi/ddgi_probe_relocation.slang", "ddgi/ddgi_probe_classification.slang", "sky_clouds/ibl.slang",
    ],
    "ddgi/ddgi_probe_trace.slang": ["ddgi/ddgi_probe_trace.slang"],
    "ddgi/ddgi_blend_irradiance.slang": ["ddgi/ddgi_blend_irradiance.slang"],
    "ddgi/ddgi_probe_relocation.slang": ["ddgi/ddgi_probe_relocation.slang"],
    "ddgi/ddgi_probe_classification.slang": ["ddgi/ddgi_probe_classification.slang"],
}

if __name__ == "__main__":
    sys.path.insert(0, str(FIXTURE.parent))
    from validation import verify_fixture

    verify_fixture(FIXTURE, __doc__, RELOAD_DEPENDENCIES, embedded_editor=True)
