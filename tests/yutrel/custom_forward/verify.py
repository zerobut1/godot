"""Verify Custom Forward domain: prepass, stencil, overrides, multiply blend, vertex extrusion, next_pass, depth/aux read, RT/CSM shadows, transparent queue, and Lumen coexistence."""

import argparse
import sys
import tempfile
from pathlib import Path

FIXTURE = Path(__file__).resolve().parent
ROOT = FIXTURE.parents[2]
sys.path.insert(0, str(FIXTURE.parent))
from validation import prepare_project, run


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("exe", nargs="?", type=Path,
                        default=ROOT / "bin/godot.windows.editor.dev.x86_64.yutrel.console.exe")
    exe = parser.parse_args().exe.resolve()
    with tempfile.TemporaryDirectory(prefix="yutrel-custom-forward-") as tmp:
        work = Path(tmp)
        project, appdata = prepare_project(FIXTURE, work)
        try:
            run(exe, project, appdata, ROOT / "servers/rendering/renderer_rd/shaders/yutrel",
                "gpu", "custom_forward", {})
        finally:
            lines = (work / "gpu.log").read_text(encoding="utf-8", errors="replace").splitlines()
            for line in dict.fromkeys(lines):
                if line.startswith(("CUSTOM_FORWARD ", "ERROR:", "SCRIPT ERROR:")) or "VUID-" in line:
                    print(line)
