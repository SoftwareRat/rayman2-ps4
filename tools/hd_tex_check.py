#!/usr/bin/env python3
"""Check what larger textures and the HD texture pack need (docs/DEVIATIONS.md 116, 117): the picture sizes read
from a texture container, the bounds of the picture decode, the temporary memory's large requests and the change
between the two containers.

  python3 tools/hd_tex_check.py        macOS or Linux; needs cc with the address sanitizer

The container is made here; no game data is read. Exit code 0 when every check passes.
"""
import os
import struct
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EXE_DIR = os.path.join(ROOT, "Rayman2.exe")
SRC = os.path.join(ROOT, "tools", "hd_tex_check")
OUT = os.path.join(ROOT, "build", "hd_tex_check")
XOR = 0x5A
RLE_CODE = 1


def picture(width, height, planes):
    return struct.pack("<IIIBB", 888, width, height, len(planes), RLE_CODE) + b"".join(planes)


def plane(value, count):
    out = b""
    while count:
        run = min(count, 255)
        out += bytes((RLE_CODE, value, run))
        count -= run
    return out


def container(folder, files):
    """A .cnt: counts, flags, folder names, entries (names and data xor-coded), data."""
    def coded(name):
        return struct.pack("<I", len(name)) + bytes(c ^ XOR for c in name.encode())

    key = 0x11223344
    head = struct.pack("<II", 1, len(files)) + bytes((1, 1, XOR)) + coded(folder)
    head += bytes((sum(folder.encode()) & 0xFF,))
    size = len(head) + sum(4 + 4 + len(name) + 16 for name in files)
    entries = data = b""
    for name, body in files.items():
        whole = len(body) // 4 * 4
        words = struct.unpack("<%dI" % (whole // 4), body[:whole])
        entries += struct.pack("<i", 0) + coded(name)
        entries += struct.pack("<IIII", key, sum(words) & 0xFFFFFFFF, size + len(data), len(body))
        data += struct.pack("<%dI" % len(words), *(w ^ key for w in words)) + body[whole:]
    return head + entries + data


def main():
    os.makedirs(OUT, exist_ok=True)
    cnt = os.path.join(OUT, "check.cnt")
    pixels = 512 * 256
    with open(cnt, "wb") as f:
        f.write(container("dir", {
            "big.gf": picture(512, 256, [plane(v, pixels) for v in (10, 20, 30)]),
            "overrun.gf": picture(2, 2, [bytes((RLE_CODE, 7, 255))] * 3),
            "short.gf": b"\0" * 8,
        }))
    with open(os.path.join(OUT, "checkHD.cnt"), "wb") as f:
        f.write(container("dir", {"big.gf": picture(4, 4, [plane(1, 16)] * 3)}))
    for name, content in (("checkEmptyHD.cnt", b""), ("checkPageHD.cnt", b"<!DOCTYPE html><html></html>")):
        with open(os.path.join(OUT, name), "wb") as f:
            f.write(content)
    exe = os.path.join(OUT, "hd_tex_check")
    build = subprocess.run(
        [os.environ.get("CC", "cc"), "-g", "-O1", "-std=gnu17", "-fsanitize=address", "-fno-strict-aliasing", "-fwrapv",
         "-fcommon", "-fsigned-char", "-w", "-DLINUX", "-DWIDE_POINTERS",
         "-include", os.path.join(EXE_DIR, "include", "Linux_Precomp.h"),
         "-I" + os.path.join(EXE_DIR, "include"), "-I" + os.path.join(ROOT, "GliShared", "include"),
         "-o", exe, os.path.join(SRC, "check.c"), os.path.join(SRC, "engine.c"),
         os.path.join(EXE_DIR, "src", "FIL", "Specif", "PC_ConcatFile.c"),
         os.path.join(EXE_DIR, "src", "TMP", "TmpMem.c"),
         os.path.join(EXE_DIR, "src", "GLI", "Specif", "PC_TexPack.c"),
         os.path.join(EXE_DIR, "src", "LDR", "Specif", "U_files.c"),
         os.path.join(EXE_DIR, "src", "LDR", "Specif", "U_script.c")] + sys.argv[1:],
        capture_output=True, text=True)
    if build.returncode:
        sys.exit("build failed\n" + build.stderr[-6000:])
    sys.exit(subprocess.run([exe, cnt]).returncode)


if __name__ == "__main__":
    main()
