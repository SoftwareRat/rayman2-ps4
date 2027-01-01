#!/usr/bin/env python3
"""Check tex_relief.c (the heights made from textures) on made-up textures.

  python3 tools/relief_check.py [CMAKE_BUILD_DIR]      default build/parallax: its compile flags are used

Needs no game data. Exit code 0 when every check passes."""
import json
import os
import shlex
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
RELIEF_C = os.path.join(ROOT, "GliShared", "src", "texture", "tex_relief.c")
CHECK_C = os.path.join(ROOT, "tools", "relief_check", "check.c")


def main():
    build = os.path.abspath(sys.argv[1]) if len(sys.argv) > 1 else os.path.join(ROOT, "build", "parallax")
    lines = subprocess.run(["ninja", "-C", build, "-t", "compdb"], capture_output=True, text=True, check=True).stdout
    entry = next(e for e in json.loads(lines[lines.index("["):]) if e["file"].endswith("tex_relief.c") and " -c " in e["command"])
    words = shlex.split(entry["command"])
    flags = [w for i, w in enumerate(words) if w.startswith(("-I", "-D", "-std", "-arch", "-isystem", "-include")) or words[i - 1] in ("-arch", "-include", "-isystem")]
    out = os.path.join(ROOT, "build", "relief_check")
    os.makedirs(out, exist_ok=True)
    exe = os.path.join(out, "relief_check")
    libs = subprocess.run(["pkg-config", "--libs", "sdl3"], capture_output=True, text=True).stdout.split() or ["-L/opt/homebrew/lib", "-lSDL3"]
    subprocess.run([words[0], *flags, "-g", "-fsanitize=address,undefined", CHECK_C, RELIEF_C, "-o", exe, *libs], check=True, cwd=entry["directory"])
    failed = 0
    for value, args in ((None, ["setting"]), ("0", ["forced"]), ("1", [])):
        env = {k: v for k, v in os.environ.items() if k != "R2_PARALLAX"}
        if value:
            env["R2_PARALLAX"] = value
        failed |= subprocess.run([exe, *args], env=env).returncode
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
