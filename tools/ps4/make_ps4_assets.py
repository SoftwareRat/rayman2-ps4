#!/usr/bin/env python3
"""Generate PS4 package artwork: icon0.png (512x512 24-bit RGB) and pic1.png (1920x1080 24-bit RGB).

PS4 Home Screen requires 24-bit RGB PNG (color type 2, NO alpha channel) for both icon0.png and pic1.png.
Reuses the repository's Rayman 2 icon geometry and color palette with a rich starry Glade of Dreams backdrop.
Standard library only.
"""
import math
import os
import struct
import sys
import zlib

# Import the repository's icon geometry directly
REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
sys.path.insert(0, os.path.join(REPO_ROOT, "tools"))
import make_icon as icon_art


def write_png_rgb24(path, width, height, rows_bytes):
    def chunk(tag, data):
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)

    raw = b"".join(b"\x00" + row for row in rows_bytes)
    ihdr = struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)  # 8-bit RGB (24-bit, no alpha)
    data = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", zlib.compress(raw, 6)) + chunk(b"IEND", b"")
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(data)


def make_icon0(out_path):
    """512x512 24-bit RGB PS4 tile icon."""
    size = 512
    bg_top = (0x18, 0x0B, 0x36)
    bg_bot = (0x34, 0x11, 0x52)
    rows = []
    # 2x2 supersampling for crisp edges while generating quickly
    ss = 2
    inv_n = 1.0 / size
    for y in range(size):
        row = bytearray(size * 3)
        ty = y * inv_n
        br = bg_top[0] + (bg_bot[0] - bg_top[0]) * ty
        bg = bg_top[1] + (bg_bot[1] - bg_top[1]) * ty
        bb = bg_top[2] + (bg_bot[2] - bg_top[2]) * ty
        for x in range(size):
            ar = ag = ab = aa = 0.0
            for j in range(ss):
                v = ((y + (j + 0.5) / ss) * inv_n - 0.5) * 1.06
                for i in range(ss):
                    u = ((x + (i + 0.5) / ss) * inv_n - 0.5) * 1.06
                    rgb, a = icon_art.sample(u, v, size * ss)
                    ar += rgb[0] * a
                    ag += rgb[1] * a
                    ab += rgb[2] * a
                    aa += a
            a_avg = aa / (ss * ss)
            if aa > 0.0:
                fr, fg, fb = ar / aa, ag / aa, ab / aa
            else:
                fr = fg = fb = 0.0
            # Soft golden glow behind tile
            dist = math.hypot((x * inv_n) - 0.5, (y * inv_n) - 0.5)
            glow = max(0.0, 1.0 - dist * 1.6) ** 2 * 0.25
            r_bg = min(255.0, br + 255.0 * glow)
            g_bg = min(255.0, bg + 195.0 * glow)
            b_bg = min(255.0, bb + 40.0 * glow)
            r = int(fr * a_avg + r_bg * (1.0 - a_avg) + 0.5)
            g = int(fg * a_avg + g_bg * (1.0 - a_avg) + 0.5)
            b = int(fb * a_avg + b_bg * (1.0 - a_avg) + 0.5)
            idx = x * 3
            row[idx] = max(0, min(255, r))
            row[idx + 1] = max(0, min(255, g))
            row[idx + 2] = max(0, min(255, b))
        rows.append(bytes(row))
    write_png_rgb24(out_path, size, size, rows)


def make_pic1(out_path):
    """1920x1080 24-bit RGB PS4 splash/background image (rendered cleanly via 480x270 -> 4x upscale with smooth gradient)."""
    # Render emblem at 512x512 then composite smoothly onto a 1920x1080 atmospheric Glade gradient
    w, h = 1920, 1080
    emblem_size = 380
    emblem = []
    for y in range(emblem_size):
        v = (y + 0.5) / emblem_size - 0.5
        erow = []
        for x in range(emblem_size):
            u = (x + 0.5) / emblem_size - 0.5
            erow.append(icon_art.sample(u, v, emblem_size))
        emblem.append(erow)

    ex0 = (w - emblem_size) // 2
    ey0 = (h - emblem_size) // 2
    rows = []
    # Precompute lum orb positions (normalized x, y, radius, r, g, b)
    lums = [
        (0.22, 0.30, 0.14, 255, 210, 60),
        (0.78, 0.26, 0.12, 255, 195, 50),
        (0.16, 0.72, 0.10, 90, 180, 255),
        (0.84, 0.70, 0.15, 255, 160, 40),
        (0.50, 0.50, 0.30, 190, 95, 240),
    ]
    for y in range(h):
        ty = y / float(h - 1)
        row = bytearray(w * 3)
        base_r = 0x12 + (0x2A - 0x12) * ty
        base_g = 0x07 + (0x0D - 0x07) * ty
        base_b = 0x2C + (0x46 - 0x2C) * ty
        in_ey = ey0 <= y < ey0 + emblem_size
        ey_idx = y - ey0
        for x in range(w):
            tx = x / float(w - 1)
            r, g, b = base_r, base_g, base_b
            # Subtle vignette
            dx = (tx - 0.5) * 1.777
            dy = ty - 0.5
            vig = max(0.0, 1.0 - (dx * dx + dy * dy) * 0.45)
            r *= vig
            g *= vig
            b *= vig
            # Golden Lum ambient glows
            for lx, ly, lr, cr, cg, cb in lums:
                ddx = (tx - lx) * 1.777
                ddy = ty - ly
                d2 = ddx * ddx + ddy * ddy
                r2 = lr * lr
                if d2 < r2 * 4.0:
                    glow = math.exp(-d2 / (r2 * 0.65)) * 0.28
                    r += cr * glow
                    g += cg * glow
                    b += cb * glow
            if in_ey and ex0 <= x < ex0 + emblem_size:
                rgb, a = emblem[ey_idx][x - ex0]
                if a > 0.0:
                    r = rgb[0] * a + r * (1.0 - a)
                    g = rgb[1] * a + g * (1.0 - a)
                    b = rgb[2] * a + b * (1.0 - a)
            idx = x * 3
            row[idx] = max(0, min(255, int(r + 0.5)))
            row[idx + 1] = max(0, min(255, int(g + 0.5)))
            row[idx + 2] = max(0, min(255, int(b + 0.5)))
        rows.append(bytes(row))
    write_png_rgb24(out_path, w, h, rows)


if __name__ == "__main__":
    if len(sys.argv) not in (2, 3):
        sys.exit("Usage: make_ps4_assets.py <out_icon0.png> [out_pic1.png]")
    make_icon0(sys.argv[1])
    if len(sys.argv) == 3:
        make_pic1(sys.argv[2])
