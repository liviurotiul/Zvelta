"""Draws the installer's icon and pictures from the pen strokes in common/gui/zvelta_mark.h.

    python packaging/windows/art.py <folder>      -> zvelta.ico, header.bmp, side.bmp

package.py calls this, so there are no picture files to keep up to date. Standard library only.
"""
import re
import struct
import sys
import zlib
from pathlib import Path

MARK = Path(__file__).resolve().parents[2] / "common/gui/zvelta_mark.h"
CASE, CASE_HI, CASE_LO = (0xD2, 0xC6, 0xA4), (0xEA, 0xE0, 0xC4), (0x8C, 0x80, 0x64)
BEZEL, GLASS, GRID, GLOW = (0x3C, 0x38, 0x34), (0x06, 0x12, 0x0A), (0x0C, 0x24, 0x14), (0x46, 0xF0, 0x6E)


def pen_dots(only=None):
    """The mark as overlapping dots (x, y, radius): y up, slanted, pressed harder on the way down."""
    text = MARK.read_text(encoding="utf-8")
    def value(name):
        return float(re.search(name + r"\s*=\s*([\d.]+)f", text).group(1))
    slant, thin, thick = value("kMarkSlant"), value("kMarkThin"), value("kMarkThick")
    dots = []
    strokes = re.findall(r"\{([\d.]+)f,\s*\d+,\s*\{([^}]*)\}\}", text)
    for weight, points in strokes[:only]:
        p = [float(v) for v in re.findall(r"-?[\d.]+", points)]
        for i in range(0, len(p) - 6, 6):
            (x0, y0, x1, y1, x2, y2, x3, y3), last = p[i:i + 8], None
            for k in range(61):
                t, u = k / 60, 1 - k / 60
                x = u**3 * x0 + 3 * u * u * t * x1 + 3 * u * t * t * x2 + t**3 * x3
                y = u**3 * y0 + 3 * u * u * t * y1 + 3 * u * t * t * y2 + t**3 * y3
                if last:
                    dx, dy = x - last[0], y - last[1]
                    down = max(0.0, -dy / ((dx * dx + dy * dy) ** 0.5 or 1))
                    dots.append((x + slant * y, y, (thin + (thick - thin) * down**1.2) * float(weight) / 2))
                last = (x, y)
    return dots


class Picture:
    def __init__(self, w, h, colour):
        self.w, self.h, self.px = w, h, [[colour] * w for _ in range(h)]

    def rect(self, x, y, w, h, colour):
        for row in self.px[max(y, 0):y + h]:
            row[max(x, 0):x + w] = [colour] * (min(x + w, self.w) - max(x, 0))

    def screen(self, x, y, w, h, edge):
        """A CRT: dark bezel, black-green glass with a dotted grid."""
        self.rect(x, y, w, h, BEZEL)
        self.rect(x + edge, y + edge, w - 2 * edge, h - 2 * edge, GLASS)
        for gy in range(y + edge + 6, y + h - edge, 8):
            for gx in range(x + edge + 1, x + w - edge, 2):
                self.px[gy][gx] = GRID

    def mark(self, x, y, w, h, dots, pen=1.0):
        """Fits the strokes into the box, in four steps of brightness."""
        x0, x1 = min(d[0] - d[2] for d in dots), max(d[0] + d[2] for d in dots)
        y0, y1 = min(d[1] - d[2] for d in dots), max(d[1] + d[2] for d in dots)
        unit = min(w / (x1 - x0), h / (y1 - y0))
        ox, oy = x + (w - (x1 - x0) * unit) / 2, y + (h - (y1 - y0) * unit) / 2
        hits = set()
        for dx, dy, r in dots:      # 4 x 4 samples per pixel
            cx, cy, r = (ox + (dx - x0) * unit) * 4, (oy + (y1 - dy) * unit) * 4, max(r * unit * pen, 0.55) * 4
            for sy in range(int(cy - r), int(cy + r) + 2):
                for sx in range(int(cx - r), int(cx + r) + 2):
                    if (sx + 0.5 - cx) ** 2 + (sy + 0.5 - cy) ** 2 <= r * r:
                        hits.add((sx, sy))
        cover = {}
        for sx, sy in hits:
            cover[sx // 4, sy // 4] = cover.get((sx // 4, sy // 4), 0) + 1
        for (px, py), n in cover.items():
            a = min(4, (n + 3) // 4) / 4
            if 0 <= px < self.w and 0 <= py < self.h:
                self.px[py][px] = tuple(round(b + (g - b) * a) for b, g in zip(self.px[py][px], GLOW))

    def scaled(self, k):
        big = Picture(self.w * k, self.h * k, CASE)
        big.px = [[c for c in row for _ in range(k)] for row in self.px for _ in range(k)]
        return big

    def bmp(self):
        pad = b"\0" * (-self.w * 3 % 4)
        data = b"".join(b"".join(bytes(c[::-1]) for c in row) + pad for row in reversed(self.px))
        return struct.pack("<2sIIIIiiHHIIiiII", b"BM", 54 + len(data), 0, 54, 40, self.w, self.h, 1, 24, 0, len(data), 2835, 2835, 0, 0) + data

    def png(self):
        def chunk(kind, data):
            return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
        raw = b"".join(b"\0" + b"".join(bytes(c) for c in row) for row in self.px)
        return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", self.w, self.h, 8, 2, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b"")

    def icon_image(self):
        """Uncompressed 32-bit icon image: every Windows version and tool can read it."""
        data = b"".join(b"".join(bytes(c[::-1]) + b"\xff" for c in row) for row in reversed(self.px))
        mask = b"\0" * ((self.w + 31) // 32 * 4 * self.h)
        return struct.pack("<IiiHHIIiiII", 40, self.w, self.h * 2, 1, 32, 0, len(data) + len(mask), 0, 0, 0, 0) + data + mask


def icon():
    """The z of the mark on a small screen."""
    z = pen_dots(only=2)
    images = []
    for size, native in ((16, 16), (24, 24), (32, 32), (48, 48), (256, 64)):
        edge = max(1, native // 16)
        p = Picture(native, native, CASE)
        p.rect(0, 0, native, edge, CASE_HI)
        p.rect(0, native - edge, native, edge, CASE_LO)
        p.screen(edge, edge, native - 2 * edge, native - 2 * edge, edge)
        m = 2 * edge + native // 16
        p.mark(m, m, native - 2 * m, native - 2 * m, z, pen=1.25)
        images.append((size, p.scaled(size // native)))
    head, body, offset = struct.pack("<HHH", 0, 1, len(images)), b"", 6 + 16 * len(images)
    for size, p in images:
        data = p.png() if size == 256 else p.icon_image()
        head += struct.pack("<BBBBHHII", size % 256, size % 256, 0, 0, 1, 32, len(data), offset + len(body))
        body += data
    return head + body


def header():
    """Top right corner of the pages, twice the normal 150 x 57 for sharp high-DPI screens."""
    p = Picture(150, 57, (255, 255, 255))
    p.rect(3, 4, 144, 49, CASE_LO)
    p.rect(3, 4, 143, 48, CASE)
    p.screen(6, 7, 137, 42, 2)
    p.mark(12, 11, 125, 34, pen_dots())
    return p.scaled(2)


def side():
    """Left side of the last page, 164 x 314."""
    p = Picture(164, 314, CASE)
    p.rect(0, 0, 164, 2, CASE_HI)
    p.rect(162, 0, 2, 314, CASE_LO)
    p.screen(10, 14, 142, 104, 4)
    p.mark(20, 40, 122, 50, pen_dots())
    for row in range(3):            # knobs, the way the plugins have them
        for col in range(2):
            cx, cy = 46 + col * 72, 158 + row * 56
            for y in range(-18, 19):
                for x in range(-18, 19):
                    d = x * x + y * y
                    if d <= 324:
                        p.px[cy + y][cx + x] = (0x18, 0x18, 0x1A) if d > 240 else (0x44, 0x44, 0x48) if x + y < -6 else (0x30, 0x30, 0x34)
            for k in range(5, 15):
                p.rect(cx + (k * (col * 2 - 1) * (row + 1)) // 4, cy - k, 2, 1, CASE_HI)
    return p.scaled(2)


def draw(folder):
    folder = Path(folder)
    (folder / "zvelta.ico").write_bytes(icon())
    (folder / "header.bmp").write_bytes(header().bmp())
    (folder / "side.bmp").write_bytes(side().bmp())
    return folder


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    draw(sys.argv[1])
