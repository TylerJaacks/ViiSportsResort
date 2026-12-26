#!/usr/bin/env python3
"""Generate flat RGBA PNG callout icons for ViiSports VR (zero external deps)."""

import math
import os
import shutil
import struct
import zlib


def clamp(v, lo, hi):
    return lo if v < lo else (hi if v > hi else v)


def smoothstep(edge0, edge1, x):
    t = clamp((x - edge0) / (edge1 - edge0), 0.0, 1.0)
    return t * t * (3.0 - 2.0 * t)


def sd_triangle(px, py, x0, y0, x1, y1, x2, y2):
    # Exact signed distance to a 2D triangle (negative inside).
    pts = [(x0, y0), (x1, y1), (x2, y2)]
    d2 = 1e18
    s = 1.0
    area = (x1 - x0) * (y2 - y0) - (y1 - y0) * (x2 - x0)
    orient = 1.0 if area >= 0.0 else -1.0
    for i in range(3):
        ax, ay = pts[i]
        bx, by = pts[(i + 1) % 3]
        ex, ey = bx - ax, by - ay
        wx, wy = px - ax, py - ay
        t = clamp((wx * ex + wy * ey) / (ex * ex + ey * ey), 0.0, 1.0)
        cx, cy = wx - ex * t, wy - ey * t
        d2 = min(d2, cx * cx + cy * cy)
        c = orient * (ex * wy - ey * wx)
        if c < 0.0:
            s = -1.0
    return -math.sqrt(d2) if s > 0.0 else math.sqrt(d2)


def sd_round_box(px, py, x0, y0, x1, y1, r_tl, r_tr, r_br, r_bl):
    # Signed distance to a filled box with one radius per corner (negative inside).
    dx, dy = px - (x0 + x1) * 0.5, py - (y0 + y1) * 0.5
    if dy < 0.0:
        r = r_tl if dx < 0.0 else r_tr
    else:
        r = r_bl if dx < 0.0 else r_br
    qx = abs(dx) - (x1 - x0) * 0.5 + r
    qy = abs(dy) - (y1 - y0) * 0.5 + r
    return math.hypot(max(qx, 0.0), max(qy, 0.0)) + min(max(qx, qy), 0.0) - r


def smooth_min(a, b, k):
    h = max(k - abs(a - b), 0.0) / k
    return min(a, b) - h * h * k * 0.25


def sd_bubble(px, py):
    # Solid circle that flows into a rounded pointer tail.
    circle = math.hypot(px - 128.0, py - 112.0) - 94.0
    tail = sd_triangle(px, py, 106.0, 190.0, 150.0, 190.0, 128.0, 232.0) - 5.0
    return smooth_min(circle, tail, 16.0)


def sd_trigger(px, py):
    # Solid trigger silhouette: nearly flat top, deep rounded bottom.
    return sd_round_box(px, py, 65.0, 65.0, 191.0, 162.0, 20.0, 20.0, 48.0, 48.0)


def sd_rt_text(px, py):
    # Heavy filled letters, drawn here so that no font file is needed.
    r_bowl = sd_round_box(px, py, 82.0, 82.0, 125.0, 119.0, 3.0, 18.0, 18.0, 0.0)
    r_hole = sd_round_box(px, py, 97.0, 94.0, 111.0, 107.0, 1.0, 6.5, 6.5, 1.0)
    r_stem = sd_round_box(px, py, 82.0, 82.0, 97.0, 137.0, 3.0, 0.0, 3.0, 3.0)
    r_leg = min(
        sd_triangle(px, py, 98.0, 112.0, 113.0, 112.0, 126.0, 135.0),
        sd_triangle(px, py, 98.0, 112.0, 126.0, 135.0, 111.0, 135.0),
    ) - 2.0
    t_bar = sd_round_box(px, py, 131.0, 82.0, 175.0, 95.5, 3.0, 3.0, 3.0, 3.0)
    t_stem = sd_round_box(px, py, 145.5, 82.0, 160.5, 137.0, 0.0, 0.0, 3.0, 3.0)
    return min(max(r_bowl, -r_hole), r_stem, r_leg, t_bar, t_stem)


def blend_over(dst, src):
    sr, sg, sb, sa = src
    dr, dg, db, da = dst
    out_a = sa + da * (1.0 - sa)
    if out_a <= 1e-6:
        return (0.0, 0.0, 0.0, 0.0)
    out_r = (sr * sa + dr * da * (1.0 - sa)) / out_a
    out_g = (sg * sa + dg * da * (1.0 - sa)) / out_a
    out_b = (sb * sa + db * da * (1.0 - sa)) / out_a
    return (out_r, out_g, out_b, out_a)


def render_callout(bubble_rgb, text_rgb, size=256):
    bubble = tuple(c / 255.0 for c in bubble_rgb)
    text = tuple(c / 255.0 for c in text_rgb)
    aa = 1.25
    buf = bytearray(size * size * 4)
    idx = 0
    for y in range(size):
        py = y + 0.5
        for x in range(size):
            px = x + 0.5
            # Soft shadow instead of an outline: separates the bubble from sky and grass.
            shadow = 0.35 * (1.0 - smoothstep(-6.0, 12.0, sd_bubble(px, py - 3.0)))
            col = (0.0, 0.0, 0.0, shadow)
            for dist, rgb in (
                (sd_bubble(px, py), bubble),
                (sd_trigger(px, py), (1.0, 1.0, 1.0)),
                (sd_rt_text(px, py), text),
            ):
                a = 1.0 - smoothstep(-aa, aa, dist)
                if a > 0.0:
                    col = blend_over(col, rgb + (a,))

            buf[idx + 0] = int(clamp(round(col[0] * 255.0), 0, 255))
            buf[idx + 1] = int(clamp(round(col[1] * 255.0), 0, 255))
            buf[idx + 2] = int(clamp(round(col[2] * 255.0), 0, 255))
            buf[idx + 3] = int(clamp(round(col[3] * 255.0), 0, 255))
            idx += 4
    return bytes(buf)


def write_png(path, width, height, rgba_bytes):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    raw = bytearray()
    stride = width * 4
    for y in range(height):
        raw.append(0)  # filter type 0
        raw.extend(rgba_bytes[y * stride:(y + 1) * stride])

    def chunk(tag, data):
        crc = zlib.crc32(tag + data) & 0xFFFFFFFF
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", crc)

    ihdr = struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)
    idat = zlib.compress(bytes(raw), 9)
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n")
        f.write(chunk(b"IHDR", ihdr))
        f.write(chunk(b"IDAT", idat))
        f.write(chunk(b"IEND", b""))


def main():
    assets = [
        ("fld_pickup_rt.png", (0, 150, 235), (6, 44, 92)),
        ("fld_pickup_rt_active.png", (28, 190, 78), (6, 66, 30)),
    ]
    src_dir = os.path.join("src", "runtime", "assets", "vr_callouts")
    out_dir = os.path.join("build", "out", "UserData", "vr_callouts")
    os.makedirs(src_dir, exist_ok=True)
    os.makedirs(out_dir, exist_ok=True)
    for name, bubble_rgb, text_rgb in assets:
        rgba = render_callout(bubble_rgb, text_rgb, 256)
        src_path = os.path.join(src_dir, name)
        out_path = os.path.join(out_dir, name)
        write_png(src_path, 256, 256, rgba)
        shutil.copy2(src_path, out_path)
        print(f"wrote {src_path} & {out_path} ({os.path.getsize(src_path)} bytes)")


if __name__ == "__main__":
    main()
