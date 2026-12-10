#!/usr/bin/env python3
"""生成 SimpleTodo 的 icon.ico（16/32/48，32 位 BGRA + 白色对勾），无第三方依赖。"""
import math
import os
import struct

SIZES = [16, 32, 48]
BG = (59, 130, 246)        # 蓝色底
FG = (255, 255, 255)       # 白色对勾
CHECK = [(5.8, 13.0), (10.2, 17.2), (18.4, 7.4)]  # 24 网格坐标
THICK = 2.7                 # 线宽（24 网格）


def dist_seg(px, py, ax, ay, bx, by):
    dx, dy = bx - ax, by - ay
    l2 = dx * dx + dy * dy
    if l2 == 0:
        return math.hypot(px - ax, py - ay)
    t = max(0.0, min(1.0, ((px - ax) * dx + (py - ay) * dy) / l2))
    return math.hypot(px - (ax + t * dx), py - (ay + t * dy))


def sd_round_rect(px, py, size, r):
    qx = abs(px - size / 2) - (size / 2 - r)
    qy = abs(py - size / 2) - (size / 2 - r)
    d = math.hypot(max(qx, 0), max(qy, 0)) + min(max(qx, qy), 0) - r
    return d


def clamp01(v):
    return max(0.0, min(1.0, v))


def render(size):
    scale = size / 24.0
    r = size * 0.24
    half = THICK * scale / 2.0
    pts = [(x * scale, y * scale) for (x, y) in CHECK]
    pixels = bytearray()
    for y in range(size):
        for x in range(size):
            cx, cy = x + 0.5, y + 0.5
            d_bg = sd_round_rect(cx, cy, size, r)
            a_bg = clamp01(0.5 - d_bg)
            d_check = min(
                dist_seg(cx, cy, *pts[0], *pts[1]),
                dist_seg(cx, cy, *pts[1], *pts[2]),
            )
            a_fg = clamp01(half + 0.5 - d_check) * a_bg
            # 合成：白勾叠加在蓝底上
            r8 = round(BG[0] * (1 - a_fg) + FG[0] * a_fg)
            g8 = round(BG[1] * (1 - a_fg) + FG[1] * a_fg)
            b8 = round(BG[2] * (1 - a_fg) + FG[2] * a_fg)
            a8 = round(a_bg * 255)
            pixels += bytes((b8, g8, r8, a8))  # BGRA
    return pixels


def bmp_for(size, xor):
    h = size
    row_and = ((size + 31) // 32) * 4
    header = struct.pack(
        "<IiiHHIIiiII",
        40, size, h * 2, 1, 32, 0, len(xor) + row_and * h, 0, 0, 0, 0,
    )
    and_mask = bytes(row_and * h)  # 全 0 = 按 alpha 处理
    return header + xor + and_mask  # xor 行序已是自底向上


def main():
    out = os.path.join(os.path.dirname(__file__), "..", "assets", "icon.ico")
    out = os.path.abspath(out)
    os.makedirs(os.path.dirname(out), exist_ok=True)

    images = []
    for size in SIZES:
        top_down = render(size)
        # BMP 行序为自底向上：翻转
        row = size * 4
        bottom_up = bytearray()
        for y in range(size - 1, -1, -1):
            bottom_up += top_down[y * row:(y + 1) * row]
        images.append((size, bytes(bottom_up)))

    offset = 6 + 16 * len(images)
    entries = b""
    blobs = b""
    for size, bmp in images:
        blob = bmp_for(size, bmp)
        entries += struct.pack(
            "<BBBBHHII", size & 0xFF, size & 0xFF, 0, 0, 1, 32, len(blob), offset
        )
        blobs += blob
        offset += len(blob)

    with open(out, "wb") as f:
        f.write(struct.pack("<HHH", 0, 1, len(images)) + entries + blobs)
    print("OK", out)


if __name__ == "__main__":
    main()
