#!/usr/bin/env python3
"""Check GAM/GAM_skinscreen.c (the character select screen: keys, lists, confirm, cancel, the page
as fallback), GAM/GAM_characters.c (which skins are whose) and the keys and gamepad buttons they are
steered with (IPT/Specif/sdl_ipt.c) without the game: builds tools/skin_screen_check/check.c and
keys.c with the address and undefined-behaviour sanitizers and runs them.

  python3 tools/skin_screen_check.py      macOS or Linux; needs cc (clang or gcc) and SDL3 with pkg-config

Exit code 0 when every check holds.
"""
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EXE_DIR = os.path.join(ROOT, "Rayman2.exe")
OUT = os.path.join(ROOT, "build", "skin_screen_check")


def run(name, sources, sdl):
    exe = os.path.join(OUT, name)
    built = subprocess.run(["cc", "-g", "-O1", "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
                            "-I" + os.path.join(EXE_DIR, "include"), "-include", os.path.join(EXE_DIR, "include", "Linux_Precomp.h"),
                            "-fcommon", "-DLINUX", "-DWIDE_POINTERS", "-DRAYMAN2_WIDE_LEVELS", "-o", exe,
                            os.path.join(ROOT, "tools", "skin_screen_check", name + ".c")]
                           + [os.path.join(EXE_DIR, "src", "GAM", source) for source in sources] + ["-lm"] + sdl,
                           capture_output=True, text=True, errors="replace")
    if built.returncode:
        print(built.stderr.strip()[-3000:])
        sys.exit("build failed")
    return subprocess.run([exe]).returncode


def main():
    os.makedirs(OUT, exist_ok=True)
    sdl = subprocess.run(["pkg-config", "--cflags", "--libs", "sdl3"], capture_output=True, text=True, check=True).stdout.split()
    failed = [run("check", ["GAM_characters.c", "GAM_skinscreen.c"], sdl), run("keys", [], sdl)]
    sys.exit(any(failed))


if __name__ == "__main__":
    main()
