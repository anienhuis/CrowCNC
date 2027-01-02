"""Run isolated C++17 checks without a serial port, display or network."""
from pathlib import Path
import os
import subprocess
import sys

base = Path(__file__).resolve().parents[1]
project = base / "ports/fluidtouch"
out = base / ".pio/tests"
subprocess.run(["node", project / "sim/tools/test_rotary_preview.js"], check=True)
out.mkdir(parents=True, exist_ok=True)
compiler = sys.argv[1:] or ["g++"]
for suite in ("gcode_geometry", "grbl_homing", "grbl_job", "grbl_stream",
              "job_check", "panel_actions", "panel_name", "pendant", "grbl_terminal"):
    exe = out / (suite + (".exe" if os.name == "nt" else ""))
    sources = [project / f"sim/test/{suite}_test.cpp"]
    if suite == "gcode_geometry":
        sources.append(project / "src/network/gcode_bounds.cpp")
    print(f"Testing {suite}", flush=True)
    subprocess.run([*compiler, "-std=c++17", "-I", project / "include",
                    *sources, "-o", exe], check=True)
    subprocess.run([exe], check=True)
print("9 suites passed")
