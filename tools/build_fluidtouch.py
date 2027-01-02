"""Build the FluidTouch GRBL bench with its isolated Windows toolchain."""

import argparse
import os
import re
from pathlib import Path
import shutil
import subprocess


def fix_windows_ldgen(project):
    """Avoid cmd.exe's command limit in the pinned ESP-IDF builder."""
    builder = project / ".pio/platforms/espressif32/builder/frameworks/espidf.py"
    if not builder.is_file():
        return
    source = builder.read_text(encoding="utf-8")
    if "fluidtouch-ldgen-arguments.json" in source:
        return
    start = '    ld_script = env.Command(\n        str(Path("$BUILD_DIR") / "sections.ld"),'
    action = 'env.VerboseAction(cmd, "Generating project linker script $TARGET")'
    if source.count(start) != 1 or source.count(action) != 1:
        return
    workaround = '''    def generate_sections_from_file(target, source, env):
        arguments = [
            args["script"], "--input", source[0].get_abspath(),
            "--config", args["config"], "--fragments", *linker_script_fragments,
            "--output", target[0].get_abspath(), "--kconfig", args["kconfig"],
            "--env-file", env.subst(args["env_file"]),
            "--libraries-file", libraries_list, "--objdump", args["objdump"],
        ]
        manifest = Path(BUILD_DIR) / "fluidtouch-ldgen-arguments.json"
        manifest.write_text(json.dumps(arguments), encoding="utf-8")
        loader = (
            "import json, os, runpy, sys; "
            "sys.argv = json.load(open(sys.argv[1], encoding='utf-8')); "
            "sys.path.insert(0, os.path.dirname(sys.argv[0])); "
            "runpy.run_path(sys.argv[0], run_name='__main__')"
        )
        return subprocess.call([env.subst("$ESPIDF_PYTHONEXE"), "-c", loader, str(manifest)])

'''
    source = source.replace(start, workaround + start).replace(
        action,
        'env.VerboseAction(generate_sections_from_file if IS_WINDOWS else cmd, '
        '"Generating project linker script $TARGET")',
    )
    compile(source, str(builder), "exec")
    builder.write_text(source, encoding="utf-8")


def main():
    root = Path(__file__).resolve().parents[1]
    git = Path(shutil.which("git.exe") or root / ".pio/mingit/cmd/git.exe")
    if not git.is_file():
        raise SystemExit("Git is required. Install Git for Windows or extract MinGit to .pio/mingit.")
    subprocess.run([str(git), "--version"], check=True)

    core = root / ".pio/fluidtouch-core"
    python = core / "penv/Scripts/python.exe"
    if not python.is_file():
        raise SystemExit("The isolated toolchain needs pioarduino 6.2.0 in .pio/fluidtouch-core/penv.")
    project = root / "ports/fluidtouch"
    parser = argparse.ArgumentParser()
    parser.add_argument("--owner", action="store_true", help="Enable legacy network migration and authenticated updates")
    args = parser.parse_args()
    target = "crowpanel-grbl-bench"
    if args.owner:
        target = "crowcnc-owner"
        key_file = root / ".pio/crowpanel-ota-password.txt"
        if not key_file.is_file():
            raise SystemExit("Owner mode requires a local credential. See OWNER_BUILD.md.")
        key = key_file.read_text(encoding="ascii").strip()
        if not re.fullmatch(r"[a-zA-Z0-9_-]{24,128}", key):
            raise SystemExit("Invalid local credential format.")
        header = project / ".pio/lan_update_credentials.h"
        header.parent.mkdir(parents=True, exist_ok=True)
        header.write_text(f'#define CROWPANEL_OTA_PASSWORD "{key}"\n', encoding="ascii")
    fix_windows_ldgen(project)
    cache = root / ".pio/c"
    cache.mkdir(exist_ok=True)
    constraint = root / ".pio/fluidtouch-core-constraints.txt"
    constraint.write_text("pioarduino==6.2.0\n", encoding="ascii")
    env = {
        **os.environ,
        "PATH": str(git.parent) + os.pathsep + os.environ.get("PATH", ""),
        "PLATFORMIO_CORE_DIR": str(core),
        "PLATFORMIO_CACHE_DIR": str(cache),
        "PLATFORMIO_BUILD_DIR": str(project / ".pio/build-xip"),
        "UV_CONSTRAINT": str(constraint),
    }
    result = subprocess.call(
        [str(python), "-m", "platformio", "run", "--project-dir", str(project),
         "--environment", target, "--disable-auto-clean", "--jobs", "8"],
        env=env,
    )

    if result and (project / ".pio/platforms/espressif32/builder/frameworks/espidf.py").exists():
        fix_windows_ldgen(project)
        print("Retrying with the Windows linker workaround.")
        return subprocess.call([str(python), "-m", "platformio", "run", "--project-dir",
                                str(project), "-e", target,
                                "--disable-auto-clean", "-j", "8"], env=env)
    return result

if __name__ == "__main__":
    raise SystemExit(main())

