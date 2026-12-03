#!/usr/bin/env python3
"""Fake display dumps to PNG. A dump is scanout memory, XRGB8888, W x H.

`panel` mode shows what the physical panel shows. On the V4, memory row 0 is at the bottom of
the panel, and memory column 0 at its right (see src/core/blit.c).

The frame size (the fake display's default, src/platform/host/display_fake.c) and the panel's mounting for each
platform (Makefile PLATFORM; the size in a name is the panel's) are here, the one place the tests take them from:
PP_PLATFORM in the environment picks one, the V4's by default (Makefile PLATFORM=rk3326, the A10 Mini V4's
panel)."""
import os
import struct
import sys
import zlib

PLATFORMS = {
    "rk3326": (720, 540, True),         # the V4's panel, rotated 180 degrees (src/core/blit.c)
    "h700-720x480": (720, 480, False),  # rotation 0 (src/chip/h700/kernel_h700_mainline.h)
}
W, H, ROT180 = PLATFORMS[os.environ.get("PP_PLATFORM", "rk3326")]


def load(path):
    with open(path, "rb") as fh:
        data = fh.read()
    assert len(data) == W * H * 4, path
    return data


def to_panel(data):
    if not ROT180:
        return data
    return b"".join(data[(H - 1 - y) * W * 4 + (W - 1 - x) * 4:(H - 1 - y) * W * 4 + (W - 1 - x) * 4 + 4]
                    for y in range(H) for x in range(W))


def write_png(path, data):
    rows = bytearray()
    for y in range(H):
        rows.append(0)
        row = data[y * W * 4:(y + 1) * W * 4]
        rgb = bytearray(W * 3)
        rgb[0::3] = row[2::4]
        rgb[1::3] = row[1::4]
        rgb[2::3] = row[0::4]
        rows += rgb

    def chunk(tag, body):
        return struct.pack(">I", len(body)) + tag + body + struct.pack(">I", zlib.crc32(tag + body))
    with open(path, "wb") as fh:
        fh.write(b"\x89PNG\r\n\x1a\n")
        fh.write(chunk(b"IHDR", struct.pack(">IIBBBBB", W, H, 8, 2, 0, 0, 0)))
        fh.write(chunk(b"IDAT", zlib.compress(bytes(rows), 6)))
        fh.write(chunk(b"IEND", b""))


if __name__ == "__main__":
    for fb in sys.argv[1:]:
        write_png(fb[:-3] + ".png", to_panel(load(fb)))
