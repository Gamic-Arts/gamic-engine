#!/usr/bin/env python3
"""Regenerate placeholder textures in assets/textures (stdlib only, deterministic)."""
import math, os, struct, sys, zlib

def write_png(path, w, h, pixel):
    raw = bytearray()
    for y in range(h):
        raw.append(0)
        for x in range(w):
            raw.extend(pixel(x, y))
    def chunk(tag, data):
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)
    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(bytes(raw), 9)) + chunk(b"IEND", b"")
    with open(path, "wb") as f:
        f.write(png)

def player(x, y):  # 16x16 teal block with a border and two "eyes"
    if x in (0, 15) or y in (0, 15):
        return (20, 60, 70, 255)
    if y in (5, 6) and x in (4, 5, 10, 11):
        return (240, 250, 255, 255)
    return (60, 200, 210, 255)

def orb(x, y):  # 16x16 soft white disc (tinted by sprite color at draw time)
    d = math.hypot(x - 7.5, y - 7.5) / 7.5
    a = max(0.0, min(1.0, (1.0 - d) * 4.0))
    v = int(255 * (1.0 - 0.35 * d))
    return (v, v, v, int(a * 255))

out = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "assets", "textures")
os.makedirs(out, exist_ok=True)
write_png(os.path.join(out, "player.png"), 16, 16, player)
write_png(os.path.join(out, "orb.png"), 16, 16, orb)
print("wrote", out, file=sys.stderr)
