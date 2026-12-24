#!/usr/bin/env python3
"""Generate the 144x144 RGBA Diskdrome app icon (no external deps)."""
import math, struct, sys, zlib

W = H = 144


def write_png(path, px):
    raw = bytearray()
    for y in range(H):
        raw.append(0)
        raw.extend(px[y * W * 4:(y + 1) * W * 4])

    def chunk(tag, data):
        c = struct.pack(">I", len(data)) + tag + data
        return c + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)

    png = b"\x89PNG\r\n\x1a\n"
    png += chunk(b"IHDR", struct.pack(">IIBBBBB", W, H, 8, 6, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(bytes(raw), 9))
    png += chunk(b"IEND", b"")
    with open(path, "wb") as f:
        f.write(png)


class Canvas:
    def __init__(self):
        self.px = bytearray(W * H * 4)

    def blend(self, x, y, r, g, b, a=1.0):
        if x < 0 or y < 0 or x >= W or y >= H or a <= 0:
            return
        i = (y * W + x) * 4
        sa = max(0.0, min(1.0, a))
        da = self.px[i + 3] / 255.0
        oa = sa + da * (1 - sa)
        if oa <= 0:
            return
        for k, c in enumerate((r, g, b)):
            dc = self.px[i + k] / 255.0
            self.px[i + k] = int(round((c * sa + dc * da * (1 - sa)) / oa * 255))
        self.px[i + 3] = int(round(oa * 255))

    def disc(self, cx, cy, rad, c1, c2, alpha=1.0):
        for y in range(H):
            for x in range(W):
                d = math.hypot(x + 0.5 - cx, y + 0.5 - cy)
                cov = rad - d + 0.5
                if cov <= 0:
                    continue
                t = max(0.0, min(1.0, ((x - cx) / rad + (y - cy) / rad + 2.0) / 4.0))
                col = [c1[k] + (c2[k] - c1[k]) * t for k in range(3)]
                self.blend(x, y, col[0], col[1], col[2], min(1.0, cov) * alpha)

    def rect(self, x0, y0, x1, y1, c, alpha=1.0, radius=0.0):
        for y in range(max(0, int(y0)), min(H, int(y1))):
            for x in range(max(0, int(x0)), min(W, int(x1))):
                fx, fy = x + 0.5, y + 0.5
                if radius > 0:
                    dx = max(x0 + radius - fx, 0, fx - (x1 - radius))
                    dy = max(y0 + radius - fy, 0, fy - (y1 - radius))
                    cov = radius - math.hypot(dx, dy) + 0.5
                    if cov <= 0:
                        continue
                    a = min(1.0, cov) * alpha
                else:
                    a = alpha
                self.blend(x, y, c[0], c[1], c[2], a)

    def tri(self, ax, ay, bx, by, cx, cy, c, alpha=1.0):
        for y in range(H):
            for x in range(W):
                fx, fy = x + 0.5, y + 0.5

                def sign(px, py, qx, qy, rx, ry):
                    return (px - rx) * (qy - ry) - (qx - rx) * (py - ry)

                d1 = sign(fx, fy, ax, ay, bx, by)
                d2 = sign(fx, fy, bx, by, cx, cy)
                d3 = sign(fx, fy, cx, cy, ax, ay)
                if (d1 >= 0 and d2 >= 0 and d3 >= 0) or (d1 <= 0 and d2 <= 0 and d3 <= 0):
                    self.blend(x, y, c[0], c[1], c[2], alpha)


def make_diskdrome(path):
    cv = Canvas()
    cv.disc(72, 72, 70, (0.10, 0.14, 0.30), (0.20, 0.34, 0.75))
    # downward arrow (download)
    cv.rect(64, 32, 80, 76, (1.0, 1.0, 1.0), radius=4.0)
    cv.tri(46, 70, 98, 70, 72, 100, (1.0, 1.0, 1.0))
    cv.rect(42, 105, 102, 113, (1.0, 1.0, 1.0), radius=4.0)
    write_png(path, cv.px)


def make_diskqualizer(path):
    cv = Canvas()
    cv.disc(72, 72, 70, (0.06, 0.12, 0.10), (0.10, 0.36, 0.26))
    heights = [34, 62, 44, 78, 52, 36]
    xs = [30, 44, 58, 72, 86, 100]
    for x, h in zip(xs, heights):
        y0 = 72 - h / 2
        y1 = 72 + h / 2
        cv.rect(x - 5, y0, x + 5, y1, (0.30, 0.92, 0.62), radius=5.0)
        cv.rect(x - 2, y0 + 4, x + 2, y1 - 4, (0.85, 1.0, 0.92), alpha=0.55, radius=2.0)
    write_png(path, cv.px)


if __name__ == "__main__":
    make_diskdrome("assets/diskdrome/icon.png")
    print("icons written")
