#!/usr/bin/env python3
"""Convert a WOFF (1.0) font to TTF/OTF (stdlib only), so the engine's FreeType can load it.

  tools/woff_to_ttf.py in.woff out.ttf

Fonts from npm (@fontsource/*) and web font kits ship as WOFF/WOFF2. WOFF2 needs Brotli: convert it
with another tool (e.g. `fonttools ttLib.woff2 decompress`) or use the package's .woff file instead.
"""
import struct
import sys
import zlib


def woff_to_sfnt(data: bytes) -> bytes:
    if data[:4] != b"wOFF":
        sys.exit("not a WOFF 1.0 file (WOFF2 starts with 'wOF2' and needs Brotli)")
    flavor, _length, num_tables = struct.unpack(">IIH", data[4:14])
    tables = []
    for i in range(num_tables):
        tag, off, comp_len, orig_len, checksum = struct.unpack(">4sIIII", data[44 + i * 20: 64 + i * 20])
        raw = data[off: off + comp_len]
        body = zlib.decompress(raw) if comp_len < orig_len else raw
        if len(body) != orig_len:
            sys.exit(f"table {tag!r}: decoded {len(body)} bytes, expected {orig_len}")
        tables.append((tag, checksum, body))
    tables.sort(key=lambda t: t[0])
    entry_selector = max(0, num_tables.bit_length() - 1)
    search_range = (1 << entry_selector) * 16
    out = bytearray(struct.pack(">IHHHH", flavor, num_tables, search_range, entry_selector, num_tables * 16 - search_range))
    offset = 12 + 16 * num_tables
    blobs = bytearray()
    for tag, checksum, body in tables:
        out += struct.pack(">4sIII", tag, checksum, offset + len(blobs), len(body))
        blobs += body + b"\0" * (-len(body) % 4)
    return bytes(out + blobs)


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    with open(sys.argv[1], "rb") as f:
        sfnt = woff_to_sfnt(f.read())
    with open(sys.argv[2], "wb") as f:
        f.write(sfnt)
    print(f"wrote {sys.argv[2]} ({len(sfnt)} bytes)")
