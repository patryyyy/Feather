"""Generate Feather's multi-size Windows icon without third-party packages.

The icon is a warm coral rounded square with a white feather, drawn with 4x
supersampling so it still looks clean at 16x16 on Windows XP.
"""
from __future__ import annotations

import math
import struct
import sys
from pathlib import Path

SIZES = [16, 24, 32, 48, 64]
SS = 4
CORAL = (198, 95, 67)
CORAL_DARK = (170, 74, 50)
WHITE = (252, 250, 245)


def rounded_rect_sdf(x: float, y: float, w: float, h: float, r: float) -> float:
    cx, cy = w / 2, h / 2
    qx = abs(x - cx) - (w / 2 - r)
    qy = abs(y - cy) - (h / 2 - r)
    dx = max(qx, 0.0)
    dy = max(qy, 0.0)
    return math.hypot(dx, dy) + min(max(qx, qy), 0.0) - r


def spine_points(size: float):
    # Quadratic Bezier from lower-left to upper-right, with a gentle bow.
    p0 = (size * 0.22, size * 0.78)
    p1 = (size * 0.50, size * 0.46)
    p2 = (size * 0.79, size * 0.21)
    points = []
    for i in range(49):
        t = i / 48
        x = (1 - t) ** 2 * p0[0] + 2 * (1 - t) * t * p1[0] + t * t * p2[0]
        y = (1 - t) ** 2 * p0[1] + 2 * (1 - t) * t * p1[1] + t * t * p2[1]
        points.append((x, y))
    return points


def leaf_polygon(size: float):
    points = spine_points(size)
    left, right = [], []
    n = len(points)
    for i, (x, y) in enumerate(points):
        t = i / (n - 1)
        if i == 0:
            dx, dy = points[1][0] - x, points[1][1] - y
        elif i == n - 1:
            dx, dy = x - points[i - 1][0], y - points[i - 1][1]
        else:
            dx, dy = points[i + 1][0] - points[i - 1][0], points[i + 1][1] - points[i - 1][1]
        length = math.hypot(dx, dy) or 1.0
        nx, ny = -dy / length, dx / length
        width = math.sin(math.pi * t) ** 0.75 * size * 0.13
        left.append((x + nx * width, y + ny * width))
        right.append((x - nx * width, y - ny * width))
    return left + list(reversed(right))


def inside_polygon(x: float, y: float, polygon) -> bool:
    inside = False
    j = len(polygon) - 1
    for i in range(len(polygon)):
        xi, yi = polygon[i]
        xj, yj = polygon[j]
        if ((yi > y) != (yj > y)) and (x < (xj - xi) * (y - yi) / (yj - yi + 1e-9) + xi):
            inside = not inside
        j = i
    return inside


def render(size: int):
    hi = size * SS
    polygon = leaf_polygon(hi)
    # Stem: a short line below the feather's lower tip.
    p0 = spine_points(hi)[0]
    stem = (p0[0] - hi * 0.055, p0[1] + hi * 0.055)
    stem_w = hi * 0.035

    pixels = []
    for y in range(hi):
        row = []
        for x in range(hi):
            # Supersample centers.
            px, py = x + 0.5, y + 0.5
            sdf = rounded_rect_sdf(px, py, hi, hi, hi * 0.20)
            if sdf > 0:
                row.append((0, 0, 0, 0))
                continue
            shade = 1.0 - 0.18 * (py / hi)
            color = tuple(int(c * shade) for c in CORAL)
            # A subtle darker inner edge.
            if sdf > -hi * 0.035:
                color = tuple(int(c * 0.93) for c in CORAL_DARK)
            if inside_polygon(px, py, polygon):
                color = WHITE
            elif math.hypot(px - stem[0], py - stem[1]) < stem_w:
                color = WHITE
            row.append((*color, 255))
        pixels.append(row)

    # Downsample.
    out = []
    for y in range(size):
        row = []
        for x in range(size):
            r = g = b = a = 0
            for sy in range(SS):
                for sx in range(SS):
                    pr, pg, pb, pa = pixels[y * SS + sy][x * SS + sx]
                    r += pr * pa
                    g += pg * pa
                    b += pb * pa
                    a += pa
            if a:
                row.append((r // a, g // a, b // a, a // (SS * SS)))
            else:
                row.append((0, 0, 0, 0))
        out.append(row)
    return out


def bmp_bytes(pixels):
    size = len(pixels)
    header = struct.pack("<IiiHHIIiiII", 40, size, size * 2, 1, 32, 0, size * size * 4, 0, 0, 0, 0)
    data = bytearray()
    for y in range(size - 1, -1, -1):
        for x in range(size):
            r, g, b, a = pixels[y][x]
            # BMP stores premultiplied? ICO uses straight alpha.
            data += bytes((b, g, r, a))
    mask_row = ((size + 31) // 32) * 4
    mask = bytearray(mask_row * size)
    for y in range(size):
        for x in range(size):
            if pixels[y][x][3] < 128:
                mask[(size - 1 - y) * mask_row + (x // 8)] |= 1 << (7 - (x % 8))
    return header + bytes(data) + bytes(mask)


def main():
    images = [(size, bmp_bytes(render(size))) for size in SIZES]
    header = struct.pack("<HHH", 0, 1, len(images))
    offset = 6 + 16 * len(images)
    entries = bytearray()
    for size, data in images:
        entries += struct.pack("<BBBBHHII", size, size, 0, 0, 1, 32, len(data), offset)
        offset += len(data)
    payload = bytearray(header) + entries
    for _, data in images:
        payload += data
    target = Path(__file__).resolve().parent.parent / "src" / "ui" / "feather.ico"
    target.parent.mkdir(parents=True, exist_ok=True)
    target.write_bytes(payload)
    print(f"wrote {target} ({len(payload)} bytes)")


if __name__ == "__main__":
    sys.exit(main())