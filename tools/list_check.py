#!/usr/bin/env python3
"""Check the sorted list of see-through triangles of the original renderer (GliShared/src/clip) without the game:
long rows with the same states, their order, and a full list.
Builds tools/list_check/check.c with the address and undefined-behaviour sanitizers and runs it.

  python3 tools/list_check.py             macOS or Linux; needs cc (clang or gcc) and SDL3 with pkg-config

Exit code 0 when every check holds.
"""
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EXE_DIR = os.path.join(ROOT, "Rayman2.exe")
SHARED = os.path.join(ROOT, "GliShared")
OUT = os.path.join(ROOT, "build", "list_check")


def main():
    os.makedirs(OUT, exist_ok=True)
    exe = os.path.join(OUT, "list_check")
    sdl = subprocess.run(["pkg-config", "--cflags", "--libs", "sdl3"], capture_output=True, text=True, check=True).stdout.split()
    sources = [os.path.join(ROOT, "tools", "list_check", "check.c"), os.path.join(SHARED, "src", "core", "GliDX6vf_State.c")]
    sources += [os.path.join(SHARED, "src", "clip", name) for name in ("clip_staging.c", "GLI_DRV_xClearViewingList.c", "GLI_DRV_xSendListToViewport.c")]
    built = subprocess.run(["cc", "-g", "-O1", "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-fcommon", "-DLINUX", "-DWIDE_POINTERS",
                            "-I" + os.path.join(EXE_DIR, "include"), "-I" + os.path.join(SHARED, "include"),
                            "-include", os.path.join(EXE_DIR, "include", "Linux_Precomp.h"), "-o", exe] + sources + ["-lm"] + sdl,
                           capture_output=True, text=True, errors="replace")
    if built.returncode:
        print(built.stderr.strip()[-3000:])
        sys.exit("build failed")
    sys.exit(subprocess.run([exe]).returncode)


if __name__ == "__main__":
    main()
