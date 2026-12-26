"""
make_icon - draws ecwmidicfg-gui.ico: piano keys under a sound wave on a blue
rounded square. Standard library only.

    python make_icon.py [OUTPUT.ico]

Each size is drawn on its own (fewer keys and thicker lines when small) with
4x4 supersampling. Sizes up to 48 px are stored as 32-bit bitmaps, which every
Windows version reads; 256 px is stored as PNG (Windows Vista and later).
"""
import math
import struct
import sys
import zlib

SIZES = [16, 20, 24, 32, 40, 48, 64, 256]
SS = 4  # supersampling per axis

BG_TOP = (37, 99, 235)      # blue
BG_BOTTOM = (30, 58, 138)   # dark blue
WHITE = (248, 250, 252)
BLACK = (17, 24, 39)
GAP = (30, 41, 59)
WAVE = (245, 158, 11)       # orange


def rounded_rect_inside(x, y, x0, y0, x1, y1, r):
    if x < x0 or x > x1 or y < y0 or y > y1:
        return False
    cx = min(max(x, x0 + r), x1 - r)
    cy = min(max(y, y0 + r), y1 - r)
    return (x - cx) ** 2 + (y - cy) ** 2 <= r * r


def draw(size):
    s = float(size)
    margin = s / 32 if size >= 32 else 0.5
    radius = s * 0.2
    whites = 3 if size < 32 else 4
    kx0, kx1 = s * 0.16, s * 0.84
    ky0, ky1 = s * 0.50, s * 0.86
    key_w = (kx1 - kx0) / whites
    gap = max(s * 0.025, 0.9)               # line between white keys
    black_w = key_w * 0.58
    black_h = (ky1 - ky0) * 0.6
    # black keys between C-D and D-E (and none between E-F)
    blacks = [1, 2] if whites == 4 else [1, 2]
    wave_y, wave_a = s * 0.30, s * 0.10
    wave_t = max(s * 0.075, 1.3) / 2         # half thickness
    wx0, wx1 = s * 0.14, s * 0.86
    cycles = 1.5

    pixels = []
    for py in range(size):
        row = []
        for px in range(size):
            acc = [0.0, 0.0, 0.0, 0.0]       # premultiplied RGBA
            for sy in range(SS):
                for sx in range(SS):
                    x = px + (sx + 0.5) / SS
                    y = py + (sy + 0.5) / SS
                    if not rounded_rect_inside(x, y, margin, margin, s - margin, s - margin, radius):
                        continue
                    t = y / s
                    col = tuple(BG_TOP[i] + (BG_BOTTOM[i] - BG_TOP[i]) * t for i in range(3))
                    # keys
                    if kx0 <= x <= kx1 and ky0 <= y <= ky1 and rounded_rect_inside(
                            x, y, kx0, ky0 - s, kx1, ky1, max(s * 0.04, 0.8)):
                        k = (x - kx0) / key_w
                        col = WHITE
                        if abs(k - round(k)) * key_w < gap / 2 and 0 < round(k) < whites:
                            col = GAP
                        if y <= ky0 + black_h:
                            for b in blacks:
                                bx = kx0 + b * key_w
                                if abs(x - bx) <= black_w / 2:
                                    col = BLACK
                    # wave (distance to the sine, measured across the curve)
                    if wx0 <= x <= wx1:
                        ph = (x - wx0) / (wx1 - wx0) * cycles * 2 * math.pi
                        fy = wave_y - wave_a * math.sin(ph)
                        slope = wave_a * math.cos(ph) * cycles * 2 * math.pi / (wx1 - wx0)
                        if abs(y - fy) / math.sqrt(1 + slope * slope) <= wave_t:
                            col = WAVE
                    for i in range(3):
                        acc[i] += col[i]
                    acc[3] += 1
            n = SS * SS
            a = acc[3] / n
            if a > 0:
                rgb = tuple(int(round(acc[i] / acc[3])) for i in range(3))
            else:
                rgb = (0, 0, 0)
            row.append((rgb[0], rgb[1], rgb[2], int(round(a * 255))))
        pixels.append(row)
    return pixels


def png(pixels):
    size = len(pixels)
    raw = b"".join(b"\0" + bytes(c for p in row for c in p) for row in pixels)

    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data) & 0xFFFFFFFF)
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", size, size, 8, 6, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


def bmp(pixels):
    size = len(pixels)
    header = struct.pack("<IiiHHIIiiII", 40, size, size * 2, 1, 32, 0, 0, 0, 0, 0, 0)
    xor = b"".join(bytes((p[2], p[1], p[0], p[3])) for row in reversed(pixels) for p in row)
    mask_row = ((size + 31) // 32) * 4
    andmask = b"".join(
        bytes(sum((1 << (7 - b)) for b in range(8) if x * 8 + b < size and row[x * 8 + b][3] == 0)
              for x in range(mask_row)) for row in reversed(pixels))
    return header + xor + andmask


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else "ecwmidicfg-gui.ico"
    images = []
    for size in SIZES:
        px = draw(size)
        images.append((size, png(px) if size >= 256 else bmp(px)))
    data = struct.pack("<HHH", 0, 1, len(images))
    offset = 6 + 16 * len(images)
    body = b""
    for size, img in images:
        dim = 0 if size >= 256 else size
        data += struct.pack("<BBBBHHII", dim, dim, 0, 0, 1, 32, len(img), offset + len(body))
        body += img
    with open(out, "wb") as f:
        f.write(data + body)
    print("wrote", out, len(data + body), "bytes")


if __name__ == "__main__":
    main()
