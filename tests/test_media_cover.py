#!/usr/bin/env python3
"""The media helper's covers for the cover cache (src/helper/pp_media.c, the "C" request of media_proto.h, the .ppc
file of ppc.h): sizes and anchors for fill, fit and natural, opaque pixels, the header's stamp, "no picture" files,
failures that leave no file, the .tmp and rename, folders made, covers cut by a frame's mask (PPMASK1); and the
protocol over --serve, with a clip that pauses the covers until it stops.

The test pictures are drawn here (PNG); JPEG and the clip come from out/testmedia (tests/make_test_media.sh), and the
tests that need them are skipped without it. The .ppc body is decoded here (LZ4 block format). Host only: the host
helper (make media-host), or PP_MEDIA_BIN. Run with: python3 -I tests/test_media_cover.py"""
import os
import select
import shutil
import struct
import subprocess
import tempfile
import time
import unittest
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HELPER = os.environ.get("PP_MEDIA_BIN", os.path.join(ROOT, "out", "host", "pp-media-host"))
MEDIA = os.environ.get("PP_TEST_MEDIA", os.path.join(ROOT, "out", "testmedia"))
ENV = dict(os.environ, ASAN_OPTIONS="detect_leaks=0")
MEDIA_SHM_BYTES = 3 * 1280 * 768 * 4  # media_proto.h MEDIA_SHM_BYTES
PPC_NONE = 1

RED, GREEN, BLUE, WHITE = (255, 0, 0, 255), (0, 255, 0, 255), (0, 0, 255, 255), (255, 255, 255, 255)


def png(path, w, h, px, depth=8):
    """An RGBA PNG of px(x, y) -> (r, g, b, a); depth=1: a 1-bit grey PNG of px(x, y) -> 0 or 1."""
    if depth == 1:
        def row(y):
            bits = [px(x, y) for x in range(w)] + [0] * (-w % 8)
            return bytes(sum(b << (7 - i) for i, b in enumerate(bits[k:k + 8])) for k in range(0, len(bits), 8))
        rows = b"".join(b"\0" + row(y) for y in range(h))
        ihdr = struct.pack(">IIBBBBB", w, h, 1, 0, 0, 0, 0)
    else:
        rows = b"".join(b"\0" + b"".join(bytes(px(x, y)) for x in range(w)) for y in range(h))
        ihdr = struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)

    def chunk(t, b):
        return struct.pack(">I", len(b)) + t + b + struct.pack(">I", zlib.crc32(t + b) & 0xFFFFFFFF)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as fh:
        fh.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))


def ppmask(path, w, h, alpha, size=None):
    """A PPMASK1 file (ppc.h) of alpha(x, y) -> 0..255; size: the header's (w, h) when it should differ."""
    hw, hh = size or (w, h)
    with open(path, "wb") as fh:
        fh.write(b"PPMASK1\0" + struct.pack("<II", hw, hh) + bytes(alpha(x, y) for y in range(h) for x in range(w)))


def circle(w, h):
    """A round window: 255 inside the circle within w x h, 0 outside."""
    r = min(w, h) / 2
    return lambda x, y: 255 if (x + 0.5 - w / 2) ** 2 + (y + 0.5 - h / 2) ** 2 <= r * r else 0


def lz4_block(src, size):
    """An LZ4 block decoded (the format third_party/lz4 writes)."""
    out = bytearray()
    i = 0
    while i < len(src):
        tok = src[i]
        i += 1
        lit = tok >> 4
        if lit == 15:
            while True:
                b = src[i]
                i += 1
                lit += b
                if b != 255:
                    break
        out += src[i:i + lit]
        i += lit
        if i >= len(src):
            break
        off = src[i] | src[i + 1] << 8
        i += 2
        n = tok & 15
        if n == 15:
            while True:
                b = src[i]
                i += 1
                n += b
                if b != 255:
                    break
        n += 4
        start = len(out) - off
        if off <= 0 or start < 0:
            raise ValueError("bad offset")
        while n > 0:
            piece = out[start:start + min(n, off)]
            out += piece
            n -= len(piece)
    if len(out) != size:
        raise ValueError(f"decoded {len(out)} bytes, expected {size}")
    return bytes(out)


class Cover:
    """A .ppc read back: the header, and the picture as w, h and 0xAARRGGBB words."""

    def __init__(self, path):
        with open(path, "rb") as fh:
            b = fh.read()
        self.size = len(b)
        if b[:8] != b"PPCOVR1\0":
            raise ValueError("not a .ppc")
        self.src_size, self.src_mtime, self.flags, zero = struct.unpack("<QQII", b[8:32])
        if zero:
            raise ValueError("reserved word not zero")
        self.w = self.h = 0
        self.px = []
        if self.flags & PPC_NONE:
            if len(b) != 32:
                raise ValueError("bytes after a 'no picture' header")
            return
        if b[32:40] != b"PPIMGZ1\0":
            raise ValueError("no PPIMGZ1")
        self.w, self.h, packed = struct.unpack("<III", b[40:52])
        if 52 + packed != len(b):
            raise ValueError("PPIMGZ1 length differs from the file's")
        raw = lz4_block(b[52:], self.w * self.h * 4)
        self.px = list(struct.unpack(f"<{self.w * self.h}I", raw))

    def at(self, x, y):
        p = self.px[y * self.w + x]
        return (p >> 16 & 255, p >> 8 & 255, p & 255, p >> 24)


def near(a, b, tol=12):
    return all(abs(x - y) <= tol for x, y in zip(a, b))


def setUpModule():
    if "PP_MEDIA_BIN" not in os.environ:
        r = subprocess.run(["make", "-s", "-C", ROOT, "media-host"], capture_output=True, text=True)
        if r.returncode:
            raise RuntimeError("make media-host failed:\n" + r.stdout + r.stderr)


class Base(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.mkdtemp(prefix="pp-cover-")
        self.addCleanup(shutil.rmtree, self.dir, True)

    def path(self, *parts):
        return os.path.join(self.dir, *parts)

    def cover(self, src, w, h, fit, anchor, dst, env=None, mask=None, alpha=False, radius=0):
        """--cover's result as a dict (result, ms, bytes, w, h, ...) and its exit status."""
        opts = (["--alpha"] if alpha else []) + (["--radius", str(radius)] if radius else [])
        r = subprocess.run([HELPER, "--cover"] + opts + [src, str(w), str(h), fit, anchor, dst] + ([mask] if mask else []),
                           capture_output=True, text=True,
                           timeout=60, env=dict(ENV, **(env or {})))
        lines = r.stdout.splitlines()  # log lines ("l ...") first, the result last
        words = lines[-1].split() if lines else []
        self.assertTrue(words, f"no output: {r.stderr}")
        out = {"result": words[0], "rc": r.returncode, "log": lines[:-1]}
        out.update(w.split("=", 1) for w in words[1:])
        for k in ("ms", "bytes", "w", "h", "us"):
            out[k] = int(out[k])
        return out

    def quarters(self, name, w, h):
        """A picture in three bands from top to bottom: red quarter, green half, blue quarter."""
        p = self.path(name)
        png(p, w, h, lambda x, y: RED if y < h // 4 else BLUE if y >= h - h // 4 else GREEN)
        return p

    def columns(self, name, w, h):
        """A picture in three bands from left to right: blue quarter, green half, red quarter."""
        p = self.path(name)
        png(p, w, h, lambda x, y: BLUE if x < w // 4 else RED if x >= w - w // 4 else GREEN)
        return p

    def assertNoFiles(self, dst):
        self.assertFalse(os.path.exists(dst), dst)
        self.assertFalse(os.path.exists(dst + ".tmp"), dst + ".tmp")


class TestCoverFile(Base):
    def test_fill_rows_cut_at_the_anchor(self):
        src = self.quarters("tall.png", 300, 400)
        for anchor, top_colour in (("centre", GREEN), ("top", RED)):
            dst = self.path("out", anchor, "c.ppc")
            r = self.cover(src, 200, 100, "fill", anchor, dst)
            self.assertEqual((r["result"], r["rc"], r["w"], r["h"]), ("ok", 0, 200, 100), r)
            c = Cover(dst)
            self.assertEqual((c.w, c.h), (200, 100))
            self.assertEqual(r["bytes"], c.size)
            # The 150 source rows kept: centre, 125-274 (green only); top, 0-149 (red to 100, then green).
            self.assertTrue(near(c.at(100, 5), top_colour), (anchor, c.at(100, 5)))
            self.assertTrue(near(c.at(100, 95), GREEN), (anchor, c.at(100, 95)))
            self.assertTrue(near(c.at(0, 50), GREEN) if anchor == "centre" else near(c.at(0, 30), RED))

    def test_fill_columns_cut_centred_whatever_the_anchor(self):
        src = self.columns("wide.png", 400, 100)
        for anchor in ("centre", "top"):
            dst = self.path(anchor + ".ppc")
            r = self.cover(src, 100, 100, "fill", anchor, dst)
            self.assertEqual((r["result"], r["w"], r["h"]), ("ok", 100, 100), r)
            c = Cover(dst)
            # Columns 150-249 kept: green across.
            for x in (0, 50, 99):
                self.assertTrue(near(c.at(x, 50), GREEN), (anchor, x, c.at(x, 50)))

    def test_fill_one_bit_png(self):
        # 1-bit pixels cannot be cut by moving plane pointers: scaled whole, then the window copied.
        src = self.path("mono.png")
        png(src, 64, 16, lambda x, y: 1 if x < 32 else 0, depth=1)
        dst = self.path("mono.ppc")
        r = self.cover(src, 16, 16, "fill", "centre", dst)
        self.assertEqual((r["result"], r["w"], r["h"]), ("ok", 16, 16), r)
        c = Cover(dst)
        # Columns 24-39 kept: white, then black from the middle.
        self.assertTrue(near(c.at(1, 8), WHITE, 40), c.at(1, 8))
        self.assertTrue(near(c.at(14, 8), (0, 0, 0, 255), 40), c.at(14, 8))

    def test_fit_stored_at_the_fitted_size(self):
        src = self.quarters("tall.png", 300, 400)
        for (w, h), want in (((200, 200), (150, 200)), ((50, 500), (50, 67)), ((600, 800), (600, 800))):
            dst = self.path(f"fit-{w}x{h}.ppc")
            r = self.cover(src, w, h, "fit", "centre", dst)
            self.assertEqual((r["result"], (r["w"], r["h"])), ("ok", want), r)
            c = Cover(dst)
            self.assertEqual((c.w, c.h), want)
            self.assertTrue(near(c.at(c.w // 2, 2), RED) and near(c.at(c.w // 2, c.h - 3), BLUE))

    def test_natural_own_width_at_the_height(self):
        src = self.quarters("tall.png", 300, 400)
        dst = self.path("nat.ppc")
        r = self.cover(src, 400, 200, "natural", "centre", dst)
        self.assertEqual((r["result"], r["w"], r["h"]), ("ok", 150, 200), r)

    def test_natural_wider_than_allowed_letterboxed_in_black(self):
        src = self.columns("wide.png", 800, 200)
        dst = self.path("nat.ppc")
        r = self.cover(src, 180, 100, "natural", "centre", dst)
        self.assertEqual((r["result"], r["w"], r["h"]), ("ok", 180, 100), r)
        c = Cover(dst)
        # 180 x 45 of picture at rows 27-71, black above and below.
        self.assertEqual(c.at(90, 0), (0, 0, 0, 255))
        self.assertEqual(c.at(90, 99), (0, 0, 0, 255))
        self.assertTrue(near(c.at(90, 50), GREEN), c.at(90, 50))
        self.assertTrue(near(c.at(5, 50), BLUE) and near(c.at(175, 50), RED))

    def test_opaque_premultiplied_over_black(self):
        src = self.path("alpha.png")
        png(src, 40, 40, lambda x, y: (255, 255, 255, 128) if x < 20 else (0, 255, 0, 0))
        dst = self.path("alpha.ppc")
        r = self.cover(src, 40, 40, "fill", "centre", dst)
        self.assertEqual(r["result"], "ok", r)
        c = Cover(dst)
        self.assertTrue(all(p >> 24 == 255 for p in c.px))
        self.assertTrue(near(c.at(5, 20), (128, 128, 128, 255), 2), c.at(5, 20))
        self.assertEqual(c.at(35, 20), (0, 0, 0, 255))

    def test_stamp_is_the_source_size_and_time(self):
        src = self.quarters("tall.png", 30, 40)
        os.utime(src, (1700000000, 1712345678))
        dst = self.path("s.ppc")
        self.assertEqual(self.cover(src, 20, 20, "fill", "top", dst)["result"], "ok")
        c = Cover(dst)
        self.assertEqual((c.src_size, c.src_mtime, c.flags), (os.path.getsize(src), 1712345678, 0))

    @unittest.skipUnless(os.path.exists(os.path.join(MEDIA, "art-480x640.jpg")), "no test media (tests/make_test_media.sh)")
    def test_jpeg(self):
        for name in ("art-480x640.jpg", "art-noisy-500x700.jpg"):
            src = os.path.join(MEDIA, name)
            dst = self.path(name + ".ppc")
            r = self.cover(src, 259, 146, "fill", "centre", dst)
            self.assertEqual((r["result"], r["w"], r["h"]), ("ok", 259, 146), (name, r))
            c = Cover(dst)
            self.assertTrue(all(p >> 24 == 255 for p in c.px))
            self.assertEqual(c.src_size, os.path.getsize(src))

    def test_undecodable_source_gets_a_no_picture_file(self):
        bad = {"text.png": b"not a picture\n", "empty.png": b"", "cut.png": None}
        tall = self.quarters("tall.png", 30, 40)
        with open(tall, "rb") as fh:
            bad["cut.png"] = fh.read()[:60]  # the signature and the header, no pixels
        for name, body in bad.items():
            src = self.path(name)
            with open(src, "wb") as fh:
                fh.write(body)
            os.utime(src, (1700000000, 1700000123))
            dst = self.path("none", name + ".ppc")
            r = self.cover(src, 100, 100, "fill", "centre", dst)
            self.assertEqual((r["result"], r["rc"], r["bytes"]), ("none", 0, 32), (name, r))
            c = Cover(dst)
            self.assertEqual((c.flags, c.src_size, c.src_mtime), (PPC_NONE, len(body), 1700000123), name)
            self.assertFalse(os.path.exists(dst + ".tmp"))

    def test_missing_source_fails_with_no_file(self):
        dst = self.path("x", "missing.ppc")
        r = self.cover(self.path("nothing.png"), 100, 100, "fill", "centre", dst)
        self.assertEqual((r["result"], r["rc"], r["bytes"]), ("fail", 1, 0), r)
        self.assertNoFiles(dst)

    def test_folders_made_and_no_tmp_left(self):
        src = self.quarters("tall.png", 30, 40)
        dst = self.path("Cache", "Covers", "259x146-fill-centre", "GBA", "Hacks", "Foo.ppc")
        self.assertEqual(self.cover(src, 26, 14, "fill", "centre", dst)["result"], "ok")
        self.assertTrue(os.path.isfile(dst))
        self.assertEqual(os.listdir(os.path.dirname(dst)), ["Foo.ppc"])
        # A second write replaces the first through the same rename.
        self.assertEqual(self.cover(src, 26, 14, "fit", "centre", dst)["result"], "ok")
        self.assertEqual(Cover(dst).w, 11)
        self.assertEqual(os.listdir(os.path.dirname(dst)), ["Foo.ppc"])

    def test_write_error_leaves_no_file(self):
        src = self.quarters("tall.png", 30, 40)
        # The rename fails: a folder stands where the file goes.
        dst = self.path("taken.ppc")
        os.makedirs(dst)
        r = self.cover(src, 20, 20, "fill", "centre", dst)
        self.assertEqual((r["result"], r["bytes"]), ("fail", 0), r)
        self.assertTrue(os.path.isdir(dst))
        self.assertFalse(os.path.exists(dst + ".tmp"))
        # A folder that cannot be made: a file stands where it goes.
        with open(self.path("file"), "w") as fh:
            fh.write("x")
        dst = self.path("file", "sub", "c.ppc")
        self.assertEqual(self.cover(src, 20, 20, "fill", "centre", dst)["result"], "fail")
        self.assertTrue(os.path.isfile(self.path("file")))

    def test_no_room_fails(self):
        src = self.quarters("tall.png", 30, 40)
        dst = self.path("room", "c.ppc")
        r = self.cover(src, 20, 20, "fill", "centre", dst, env={"PP_MEDIA_COVER_MIN_FREE_MB": str(1 << 40)})
        self.assertEqual((r["result"], r.get("why")), ("fail", "no_room"), r)
        self.assertTrue(r["log"] and r["log"][0].startswith("l cover_no_room free_mb="), r)
        self.assertNoFiles(dst)

    def test_over_the_size_limit_not_written(self):
        # Noise scaled up stays incompressible enough to pass 1 MB at 2048 x 2048 (16 MB raw).
        src = self.path("noise.png")
        noise = os.urandom(64 * 64 * 3)
        png(src, 64, 64, lambda x, y: tuple(noise[3 * (y * 64 + x):3 * (y * 64 + x) + 3]) + (255,))
        dst = self.path("big.ppc")
        r = self.cover(src, 2048, 2048, "fill", "centre", dst)
        self.assertEqual((r["result"], r["bytes"]), ("fail", 0), r)
        self.assertTrue(r.get("why", "").startswith("too_big"), r)
        self.assertNoFiles(dst)

    def test_bad_arguments(self):
        src = self.quarters("tall.png", 30, 40)
        for args in (["0", "10", "fill", "centre"], ["10", "4097", "fill", "centre"], ["10", "10", "stretch", "centre"],
                     ["10", "10", "fill", "left"]):
            r = subprocess.run([HELPER, "--cover", src] + args + [self.path("x.ppc")], capture_output=True, text=True,
                               env=ENV, timeout=30)
            self.assertEqual(r.returncode, 2, args)
            self.assertIn("usage", r.stderr)
        self.assertFalse(os.path.exists(self.path("x.ppc")))


class TestCoverAlphaAndShape(Base):
    """contain (whole, never cropped), the picture's transparency kept (--alpha, "C ... 1 <radius>"), rounded corners."""

    def disc(self, name, n):
        """A round disc with a hole, clear round it (as a disc scan from ScreenScraper): white ring, clear corners."""
        p = self.path(name)
        r, hole = n / 2, n / 8

        def px(x, y):
            d = ((x + 0.5 - r) ** 2 + (y + 0.5 - r) ** 2) ** 0.5
            return WHITE if hole < d <= r else (0, 0, 0, 0)
        png(p, n, n, px)
        return p

    def test_contain_whole_at_the_fitted_size(self):
        src = self.columns("wide.png", 400, 100)
        dst = self.path("c.ppc")
        r = self.cover(src, 120, 60, "contain", "top", dst)
        self.assertEqual((r["result"], r["w"], r["h"]), ("ok", 120, 30), r)
        c = Cover(dst)
        # Nothing cut: blue at the left edge, red at the right.
        self.assertTrue(near(c.at(1, 15), BLUE) and near(c.at(118, 15), RED) and near(c.at(60, 15), GREEN))

    def test_contain_scales_up_to_the_largest_size_that_fits(self):
        # Smaller than the window: as large as fits it, the shape kept; the width or the height reaches the window's.
        src = self.columns("small.png", 60, 15)
        for (w, h), want in (((240, 120), (240, 60)), ((100, 200), (100, 25)), ((300, 45), (180, 45))):
            dst = self.path(f"up-{w}x{h}.ppc")
            r = self.cover(src, w, h, "contain", "centre", dst)
            self.assertEqual((r["result"], (r["w"], r["h"])), ("ok", want), r)
            c = Cover(dst)
            cw, ch = want
            self.assertTrue(near(c.at(1, ch // 2), BLUE) and near(c.at(cw - 2, ch // 2), RED), (w, h))

    def test_contain_with_a_mask_placed_by_the_anchor(self):
        src = self.columns("wide.png", 400, 100)
        mask = self.path("all.mask")
        ppmask(mask, 100, 100, lambda x, y: 255)
        for anchor, row in (("top", 10), ("centre", 50)):
            dst = self.path(anchor + ".ppc")
            r = self.cover(src, 100, 100, "contain", anchor, dst, mask=mask)
            self.assertEqual((r["result"], r["w"], r["h"]), ("ok", 100, 100), r)
            c = Cover(dst)
            self.assertTrue(near(c.at(50, row), GREEN), (anchor, c.at(50, row)))
            self.assertEqual(c.at(50, 95), (0, 0, 0, 0), anchor)  # below the 25 rows of picture: clear

    def test_alpha_kept_premultiplied(self):
        src = self.disc("disc.png", 64)
        dst = self.path("d.ppc")
        r = self.cover(src, 32, 32, "natural", "centre", dst, alpha=True)
        self.assertEqual((r["result"], r["w"], r["h"]), ("ok", 32, 32), r)
        c = Cover(dst)
        self.assertEqual(c.at(0, 0), (0, 0, 0, 0))          # a clear corner
        self.assertEqual(c.at(16, 16), (0, 0, 0, 0))        # the hole
        self.assertEqual(c.at(16, 4), (255, 255, 255, 255))  # the ring
        edge = [p for p in c.px if 0 < p >> 24 < 255]
        self.assertTrue(edge)
        for p in edge:  # premultiplied: no channel above alpha
            self.assertTrue(all((p >> s & 255) <= p >> 24 for s in (0, 8, 16)), hex(p))
        # Without --alpha, the same disc over black.
        dst = self.path("o.ppc")
        self.assertEqual(self.cover(src, 32, 32, "natural", "centre", dst)["result"], "ok")
        self.assertEqual(Cover(dst).at(0, 0), (0, 0, 0, 255))

    def test_natural_letterbox_clear_with_alpha(self):
        src = self.columns("wide.png", 800, 200)
        dst = self.path("nat.ppc")
        r = self.cover(src, 180, 100, "natural", "centre", dst, alpha=True)
        self.assertEqual((r["result"], r["w"], r["h"]), ("ok", 180, 100), r)
        c = Cover(dst)
        self.assertEqual((c.at(90, 0), c.at(90, 99)), ((0, 0, 0, 0), (0, 0, 0, 0)))
        self.assertTrue(near(c.at(90, 50), GREEN))

    def test_rounded_corners(self):
        src = self.path("green.png")
        png(src, 80, 40, lambda x, y: GREEN)
        dst = self.path("r.ppc")
        r = self.cover(src, 80, 40, "fill", "centre", dst, radius=8)
        self.assertEqual((r["result"], r["w"], r["h"]), ("ok", 80, 40), r)
        c = Cover(dst)
        for x, y in ((0, 0), (79, 0), (0, 39), (79, 39), (1, 1)):
            self.assertEqual(c.at(x, y), (0, 0, 0, 0), (x, y))
        for x, y in ((8, 0), (0, 8), (40, 20), (71, 39), (3, 3)):
            self.assertEqual(c.at(x, y), (0, 255, 0, 255), (x, y))
        a = c.at(2, 2)[3]
        self.assertTrue(0 < a < 255, c.at(2, 2))  # the edge anti-aliased
        self.assertEqual(c.at(2, 2), c.at(77, 37))  # the four corners alike
        # On a contained picture, its own corners (not the window's).
        src = self.columns("wide.png", 400, 100)
        dst = self.path("rc.ppc")
        r = self.cover(src, 120, 60, "contain", "centre", dst, radius=6)
        self.assertEqual((r["w"], r["h"]), (120, 30), r)
        c = Cover(dst)
        self.assertEqual((c.at(0, 0)[3], c.at(119, 29)[3], c.at(60, 15)[3]), (0, 0, 255))

    def test_bad_radius_or_alpha_refused(self):
        src = self.quarters("tall.png", 30, 40)
        r = subprocess.run([HELPER, "--cover", "--radius", "256", src, "20", "20", "fill", "centre", self.path("x.ppc")],
                           capture_output=True, text=True, env=ENV, timeout=30)
        self.assertEqual(r.returncode, 2)
        self.assertFalse(os.path.exists(self.path("x.ppc")))


class TestCoverMask(Base):
    def test_fill_round_mask(self):
        src = self.path("green.png")
        png(src, 80, 80, lambda x, y: GREEN)
        mask = self.path("round.mask")
        ppmask(mask, 40, 40, lambda x, y: 128 if (x, y) == (20, 0) else circle(40, 40)(x, y))
        dst = self.path("m.ppc")
        r = self.cover(src, 40, 40, "fill", "centre", dst, mask=mask)
        self.assertEqual((r["result"], r["w"], r["h"]), ("ok", 40, 40), r)
        c = Cover(dst)
        for x, y in ((0, 0), (39, 0), (0, 39), (39, 39)):
            self.assertEqual(c.at(x, y), (0, 0, 0, 0), (x, y))
        self.assertEqual(c.at(20, 20), (0, 255, 0, 255))
        self.assertEqual(c.at(20, 0), (0, 128, 0, 128))  # premultiplied: every channel times 128/255

    def test_fit_centred_on_clear_then_masked(self):
        src = self.quarters("tall.png", 300, 400)
        mask = self.path("full.mask")
        ppmask(mask, 200, 200, lambda x, y: 0 if y >= 190 else 255)
        dst = self.path("f.ppc")
        r = self.cover(src, 200, 200, "fit", "centre", dst, mask=mask)
        self.assertEqual((r["result"], r["w"], r["h"]), ("ok", 200, 200), r)
        c = Cover(dst)
        # The 150 x 200 picture at x 25-174; clear on both sides; the mask's last rows clear.
        self.assertEqual(c.at(10, 100), (0, 0, 0, 0))
        self.assertEqual(c.at(190, 100), (0, 0, 0, 0))
        self.assertEqual(c.at(100, 100)[3], 255)
        self.assertTrue(near(c.at(100, 100), GREEN))
        self.assertTrue(near(c.at(30, 5), RED))
        self.assertEqual(c.at(100, 195), (0, 0, 0, 0))

    def test_bad_masks_fail_with_no_file(self):
        src = self.quarters("tall.png", 30, 40)
        wrong_size = self.path("wrong.mask")
        ppmask(wrong_size, 20, 20, lambda x, y: 255, size=(20, 21))
        small = self.path("small.mask")
        ppmask(small, 10, 10, lambda x, y: 255)
        magic = self.path("magic.mask")
        with open(magic, "wb") as fh:
            fh.write(b"PPMASK0\0" + struct.pack("<II", 20, 20) + bytes(400))
        for mask in (wrong_size, small, magic, self.path("missing.mask")):
            dst = self.path("x", os.path.basename(mask) + ".ppc")
            r = self.cover(src, 20, 20, "fill", "centre", dst, mask=mask)
            self.assertEqual((r["result"], r["bytes"]), ("fail", 0), (mask, r))
            self.assertTrue(r.get("why", "").startswith("mask_"), r)
            self.assertNoFiles(dst)

    def test_natural_takes_no_mask(self):
        src = self.quarters("tall.png", 30, 40)
        mask = self.path("m.mask")
        ppmask(mask, 20, 20, lambda x, y: 255)
        r = subprocess.run([HELPER, "--cover", src, "20", "20", "natural", "centre", self.path("n.ppc"), mask],
                           capture_output=True, text=True, env=ENV, timeout=30)
        self.assertEqual(r.returncode, 2)
        self.assertFalse(os.path.exists(self.path("n.ppc")))


class Serve:
    """pp-media --serve with its shared file, lines in and out."""

    def __init__(self, tmp):
        self.shm = os.path.join(tmp, "pp-media.shm")
        with open(self.shm, "wb") as fh:
            fh.truncate(MEDIA_SHM_BYTES)
        self.p = subprocess.Popen([HELPER, "--serve", self.shm], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                  stderr=subprocess.STDOUT, env=ENV)
        self.buf = b""
        self.lines = []

    def send(self, line):
        self.p.stdin.write(line.encode() + b"\n")
        self.p.stdin.flush()

    def until(self, pred, timeout):
        """The first line pred accepts, or None after timeout seconds. Every line read is kept in self.lines."""
        end = time.monotonic() + timeout
        while True:
            while b"\n" in self.buf:
                line, self.buf = self.buf.split(b"\n", 1)
                line = line.decode(errors="replace")
                self.lines.append(line)
                if pred(line):
                    return line
            left = end - time.monotonic()
            if left <= 0:
                return None
            r, _, _ = select.select([self.p.stdout], [], [], left)
            if r:
                chunk = os.read(self.p.stdout.fileno(), 65536)
                if not chunk:
                    return None
                self.buf += chunk

    def answer(self, cid, timeout):
        """Job cid's answer line, already read or the next to come (the helper answers jobs as they end, not in the
        order they were sent), or None after timeout seconds."""
        seen = [l for l in self.lines if l.startswith(f"c {cid} ")]
        return seen[0] if seen else self.until(lambda line: line.startswith(f"c {cid} "), timeout)

    def close(self):
        try:
            self.send("Q")
        except (BrokenPipeError, ValueError):
            pass
        try:
            self.p.wait(timeout=10)
        except subprocess.TimeoutExpired:
            self.p.kill()
            self.p.wait()
        self.p.stdin.close()
        self.p.stdout.close()


def reply(cid):
    return lambda line: line.startswith(f"c {cid} ")


class TestCoverServe(Base):
    def setUp(self):
        super().setUp()
        self.s = Serve(self.dir)
        self.addCleanup(self.s.close)
        self.assertIsNotNone(self.s.until(lambda l: l.startswith("R "), 10), self.s.lines)

    def test_replies_and_files(self):
        src = self.quarters("tall.png", 300, 400)
        cases = [(1, f"C 1 259 146 fill centre\t{src}\t{self.path('a', 'GBA', 'one.ppc')}", "ok"),
                 (2, f"C 2 223 199 fit top\t{src}\t{self.path('a', 'GBA', 'two.ppc')}", "ok"),
                 (3, f"C 3 360 202 natural centre\t{self.path('none.png')}\t{self.path('a', 'three.ppc')}", "fail")]
        for _, line, _ in cases:
            self.s.send(line)
        for cid, _, want in cases:  # in whatever order the helper answers
            line = self.s.answer(cid, 30)
            self.assertIsNotNone(line, self.s.lines)
            words = line.split()
            self.assertEqual(words[2], want, line)
            self.assertEqual(len(words), 5, line)
            if want == "ok":
                self.assertEqual(int(words[4]), os.path.getsize(self.path("a", "GBA", ("one", "two")[cid - 1] + ".ppc")))
            else:
                self.assertEqual(words[4], "0")
        self.assertEqual((Cover(self.path("a", "GBA", "one.ppc")).w, Cover(self.path("a", "GBA", "two.ppc")).w), (259, 149))
        self.assertTrue(any(l.startswith("l cover_fail id=3 ") for l in self.s.lines), self.s.lines)

    def test_alpha_and_radius_words(self):
        src = self.path("half.png")
        png(src, 40, 40, lambda x, y: (255, 255, 255, 128))
        self.s.send(f"C 40 40 40 fill centre 1 8\t{src}\t{self.path('ar.ppc')}")
        self.s.send(f"C 41 40 40 fill centre 2 0\t{src}\t{self.path('bad.ppc')}")  # alpha is 0 or 1
        self.s.send(f"C 42 40 40 fill centre 1\t{src}\t{self.path('bad.ppc')}")    # both words or neither
        for k in (40, 41, 42):  # in whatever order the helper answers
            self.assertIsNotNone(self.s.answer(k, 30), self.s.lines)
        got = {l.split()[1]: l.split()[2] for l in self.s.lines if l.startswith("c ")}
        self.assertEqual(got, {"40": "ok", "41": "fail", "42": "fail"}, self.s.lines)
        c = Cover(self.path("ar.ppc"))
        self.assertEqual((c.at(0, 0), c.at(20, 20)), ((0, 0, 0, 0), (128, 128, 128, 128)))
        self.assertFalse(os.path.exists(self.path("bad.ppc")))

    def test_bad_lines(self):
        src = self.quarters("tall.png", 30, 40)
        dst = self.path("bad.ppc")
        self.s.send(f"C 10 0 146 fill centre\t{src}\t{dst}")       # width out of range
        self.s.send(f"C 11 100 100 squash centre\t{src}\t{dst}")   # unknown fit
        self.s.send(f"C 12 100 100 fill middle\t{src}\t{dst}")     # unknown anchor
        self.s.send(f"C 13 100 100 fill centre\t{src}")            # no destination
        self.s.send(f"C 14 100\t{src}\t{dst}")                     # words missing
        self.s.send(f"C 16 20 20 natural centre\t{src}\t{dst}\t{dst}")  # a mask on a natural cover
        self.s.send(f"C x 100 100 fill centre\t{src}\t{dst}")      # no id: ignored
        self.s.send(f"C 15 20 20 fill centre\t{src}\t{dst}")       # good
        for cid in (10, 11, 12, 13, 14, 16):  # in whatever order the helper answers
            line = self.s.answer(cid, 10)
            self.assertEqual(line, f"c {cid} fail 0 0")
        line = self.s.answer(15, 30)
        self.assertTrue(line and line.split()[2] == "ok", self.s.lines)
        self.assertFalse(any(l.startswith("c x") for l in self.s.lines))

    def test_mask(self):
        src = self.path("green.png")
        png(src, 40, 40, lambda x, y: GREEN)
        mask = self.path("round.mask")
        ppmask(mask, 32, 32, circle(32, 32))
        self.s.send(f"C 30 32 32 fill top\t{src}\t{self.path('m.ppc')}\t{mask}")
        line = self.s.until(reply(30), 30)
        self.assertTrue(line and line.split()[2] == "ok", self.s.lines)
        c = Cover(self.path("m.ppc"))
        self.assertEqual((c.at(0, 0), c.at(16, 16)), ((0, 0, 0, 0), (0, 255, 0, 255)))

    @unittest.skipUnless(os.path.exists(os.path.join(MEDIA, "clip-320x240.mp4")), "no test media (tests/make_test_media.sh)")
    def test_clip_pauses_covers(self):
        src = self.quarters("tall.png", 300, 400)
        self.s.send(f"V 7 160 120 0 0 100\t{os.path.join(MEDIA, 'clip-320x240.mp4')}")
        self.assertIsNotNone(self.s.until(lambda l: l.startswith("i 7 "), 15), self.s.lines)
        self.s.send(f"C 20 259 146 fill centre\t{src}\t{self.path('p.ppc')}")
        # No cover while the clip is open (its frames wait for slots the test never gives back: it stays open).
        self.assertIsNone(self.s.until(reply(20), 1.5), self.s.lines)
        self.assertFalse(os.path.exists(self.path("p.ppc")))
        self.s.send("S 7")
        line = self.s.until(reply(20), 30)
        self.assertTrue(line and line.split()[2] == "ok", self.s.lines)
        # A clip that ends by itself resumes them too: a missing clip fails to open at once.
        self.s.send(f"V 8 160 120 0 0 100\t{self.path('no-clip.mp4')}")
        self.assertIsNotNone(self.s.until(lambda l: l.startswith("e 8 "), 10), self.s.lines)
        self.s.send(f"C 21 259 146 fill centre\t{src}\t{self.path('q.ppc')}")
        line = self.s.until(reply(21), 30)
        self.assertTrue(line and line.split()[2] == "ok", self.s.lines)


if __name__ == "__main__":
    unittest.main()
