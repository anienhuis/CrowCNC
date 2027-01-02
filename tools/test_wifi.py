"""Exercise both boot modes with synthetic storage and no device access."""
from pathlib import Path
import os
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parents[1] / "ports/fluidtouch"
source = (root / "src/network/community_wifi.cpp").read_text(encoding="utf-8")
compiler = sys.argv[1:] or ["g++"]
with tempfile.TemporaryDirectory() as tmp:
    folder = Path(tmp)
    (folder / "wifi_under_test.inc").write_text(
        "\n".join(line for line in source.splitlines() if not line.startswith("#include")),
        encoding="utf-8",
    )
    for mode in ("standard", "owner"):
        print("Wi-Fi setup:", mode, flush=True)
        flags = ["-DCROWCNC_OWNER_BUILD"] if mode == "owner" else []
        program = folder / (mode + (".exe" if os.name == "nt" else ""))
        subprocess.run([*compiler, "-std=c++17", *flags, "-I", folder,
                        root / "sim/test/wifi_setup_test.cpp", "-o", program], check=True)
        subprocess.run([program], check=True)
