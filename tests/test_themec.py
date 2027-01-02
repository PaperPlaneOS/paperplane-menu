#!/usr/bin/env python3
"""The theme converter, ppthemec (tools/themec): small source themes (tests/themec/sources/) built for a few screen
sizes, each pack's SHA-256 and the report pinned in tests/themec/golden.json, and what the packs hold checked against
the design (the smallest theme's derived colours, the values item, the items' order, refusals, the stamp, the errors
file, --picture). Run with: python3 -I tests/test_themec.py [--update] (--update rewrites the goldens: a deliberate
change only).

The test pictures are drawn here (PNG) into a temporary copy of each source, beside the committed JPEG; the font is
Pixel's VT323 (themes/pixel/fonts). Host only: the host converter (make themec)."""
import hashlib
import json
import math
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HERE = os.path.join(ROOT, "tests", "themec")
GOLDEN = os.path.join(HERE, "golden.json")
TOOL = os.path.join(ROOT, "out", "themec", "ppthemec")
FONT = os.path.join(ROOT, "themes", "pixel", "fonts", "VT323-Regular.ttf")
SIZES = ["640x480", "720x480"]
UPDATE = "--update" in sys.argv
if UPDATE:
    sys.argv.remove("--update")
ENV = dict(os.environ, ASAN_OPTIONS="detect_leaks=0")


def png(path, w, h, px):
    """An RGBA PNG of px(x, y) -> (r, g, b, a)."""
    rows = b"".join(b"\0" + b"".join(bytes(px(x, y)) for x in range(w)) for y in range(h))

    def chunk(t, b):
        return struct.pack(">I", len(b)) + t + b + struct.pack(">I", zlib.crc32(t + b) & 0xFFFFFFFF)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as fh:
        fh.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)) +
                 chunk(b"IDAT", zlib.compress(rows, 6)) + chunk(b"IEND", b""))


def pictures(d):
    """The test pictures, the same pixels every run."""
    png(os.path.join(d, "art", "tile.png"), 32, 32, lambda x, y: (0xF1, 0xE7, 0xD4, 255) if (x * 7 + y * 13) % 61 else (0xC9, 0xB8, 0x98, 255))
    png(os.path.join(d, "art", "dark-tile.png"), 24, 24, lambda x, y: (0x10, 0x18, 0x20, 255) if (x + 2 * y) % 5 else (0x30, 0x38, 0x40, 255))
    png(os.path.join(d, "art", "icon.png"), 64, 64,
        lambda x, y: (40 + x * 3, 90, 200 - y * 2, 255) if (x - 32) ** 2 + (y - 32) ** 2 < 900 else (0, 0, 0, 0))
    png(os.path.join(d, "art", "stripe.png"), 120, 400, lambda x, y: (x * 2, y * 255 // 400, 128, 255 if x > y // 8 else 0))
    png(os.path.join(d, "art", "logo.png"), 200, 80, lambda x, y: (255, 255, 255, 255 if 10 < y < 70 and (x // 20) % 2 else 0))
    for w, h in ((640, 480), (720, 480)):
        png(os.path.join(d, "art", f"screen-{w}x{h}.png"), w, h,
            lambda x, y: (0xF1, 0xE7, 0xD4, 255) if y < 300 or (x + y) % 61 else (0x8D, 0x7F, 0x66, 255))
    # The Shelf's frames (rounded corners, see-through), a label and slot strips.
    png(os.path.join(d, "art", "cart.png"), 200, 120, lambda x, y: (0, 0, 0, 0) if min(x, 199 - x) + min(y, 119 - y) < 6 else (150 + x // 4, 150, 170, 255))
    png(os.path.join(d, "art", "tall.png"), 100, 150, lambda x, y: (90, 90 + y // 3, 100, 255 if x > 2 and y > 2 else 128))
    png(os.path.join(d, "art", "small.png"), 40, 40, lambda x, y: (200, 60, 60, 255))
    png(os.path.join(d, "art", "grey.png"), 64, 64, lambda x, y: (255, 255, 255, 255) if y < 16 else (128, 128, 128, 255) if y < 48 else (0, 0, 0, 255))
    png(os.path.join(d, "art", "circle.png"), 64, 64, lambda x, y: (255, 255, 255, 255 if (x - 32) ** 2 + (y - 32) ** 2 <= 400 else 0))
    png(os.path.join(d, "art", "cart-over.png"), 200, 120, lambda x, y: (255, 255, 255, 96) if x + y < 60 else (0, 0, 0, 0))
    png(os.path.join(d, "art", "tall-over.png"), 100, 150, lambda x, y: (0, 0, 0, 160) if abs(x - 50) > 40 else (0, 0, 0, 0))
    png(os.path.join(d, "art", "label.png"), 64, 32, lambda x, y: (240, 230, 200, 255) if 4 <= y < 28 else (60, 40, 120, 255))
    png(os.path.join(d, "art", "slot.png"), 320, 20, lambda x, y: (30, 30, 30, 255) if not (120 <= x < 200 and y > 10) else (0, 0, 0, 0))
    png(os.path.join(d, "art", "slot-sys.png"), 160, 16, lambda x, y: (60, 30, 30, 255))
    png(os.path.join(d, "art", "slot-720.png"), 720, 30, lambda x, y: (40, 40, 40, 255) if y > 8 else (0, 0, 0, 0))
    # Per-system backgrounds (dark, so the text roles read on them); SNES's in capitals (found in any case).
    for name, (r, g, b) in (("gba", (40, 20, 60)), ("SNES.PNG", (20, 40, 30)), ("megadrive", (10, 10, 50)), ("nes-own", (50, 10, 10)),
                            ("gba-home", (30, 30, 30)), ("settings", (12, 30, 40)), ("720x480/GBA", (60, 30, 10)),
                            ("home/SNES", (30, 10, 40))):
        png(os.path.join(d, "art", "bg", name if name.endswith(".PNG") else name + ".png"), 64, 48,
            lambda x, y, c=(r, g, b): (c[0] + x // 8, c[1] + y // 8, c[2], 255))


def source(case, tmp):
    """A copy of the case's source with the pictures and the font beside it."""
    d = os.path.join(tmp, case)
    shutil.copytree(os.path.join(HERE, "sources", case), d)
    pictures(d)
    os.makedirs(os.path.join(d, "fonts"), exist_ok=True)
    shutil.copyfile(FONT, os.path.join(d, "fonts", "VT323-Regular.ttf"))
    return d


def convert(src, out, *extra, sizes=SIZES):
    cmd = [TOOL] + [a for s in sizes for a in ("--size", s)] + list(extra) + [src, out]
    r = subprocess.run(cmd, capture_output=True, text=True, env=ENV)
    return r.returncode, r.stdout, r.stderr


def read_pack(path):
    """{name: bytes}, in order, checked as src/features/themepack.c checks a pack."""
    with open(path, "rb") as fh:
        data = fh.read()
    assert data[:8] == b"PPPACK2\0", "magic"
    n, size = struct.unpack_from("<II", data, 8)
    assert 1 <= n <= 512 and size == len(data), "header"
    out, at = {}, 16 + 64 * n
    for i in range(n):
        e = data[16 + 64 * i:16 + 64 * (i + 1)]
        name = e[:56].rstrip(b"\0").decode("ascii")
        off, ln = struct.unpack_from("<II", e, 56)
        assert off == at and ln >= 1 and name not in out and re.fullmatch(r"[A-Za-z0-9_./-]{1,55}", name), f"item {i}"
        out[name] = data[off:off + ln]
        at += ln
    assert at == size
    return out


def thm_enum():
    """enum thm_v's names and values (src/features/themev2.h), for reading the values item."""
    with open(os.path.join(ROOT, "src", "features", "themev2.h")) as fh:
        text = fh.read()
    body = re.search(r"enum thm_v \{(.*?)\};", text, re.S).group(1)
    body = re.sub(r"/\*.*?\*/", "", body, flags=re.S)
    known, v = {"PP_ROLE_COUNT": 18, "TR_COUNT": 11, "THM_ITEM_N": 130}, -1
    for item in [i.strip() for i in body.split(",") if i.strip()]:
        if "=" in item:
            name, expr = (s.strip() for s in item.split("="))
            v = sum(known[t] if t in known else int(t) for t in (s.strip() for s in expr.split("+")))
        else:
            name, v = item, v + 1
        known[name] = v
    return known


ITEMS = ["home.name", "home.count", "home.info", "home.help", "home.clock", "home.status", "games.name", "games.place",
         "games.clock", "games.status"]
IV = ["placed", "visible", "x", "y", "y_large", "ox", "oy", "w", "align", "colour", "pad_x", "pad_y", "bar"]


def v_index(name):
    """A value's index in the values item (enum thm_v)."""
    return thm_enum()[name]


def item(v, name):
    """A text item's values (enum thm_iv) of values() by their short names."""
    at = thm_enum()["THM_ITEM"] + ITEMS.index(name) * len(IV)
    return {k: v["@"][at + i] for i, k in enumerate(IV)}


def values(item):
    """(values by enum name, with "@" every value by index; face names) of a PPTHM2 item."""
    assert item[:8] == b"PPTHM2\0\0"
    count, faces = struct.unpack_from("<II", item, 8)
    vals = struct.unpack_from(f"<{count}i", item, 20)
    names = [item[20 + 4 * count + 24 * i:20 + 4 * count + 24 * (i + 1)].rstrip(b"\0").decode() for i in range(faces)]
    enum = thm_enum()
    assert enum["THM_COUNT"] == count
    out = {k: vals[i] for k, i in enum.items() if k.startswith("THM_") and i < count}
    out["@"] = vals
    return out, names


ROLES = ["background", "panel", "text", "text_dim", "line", "border", "warning", "status", "charging", "battery_low",
         "bolt", "toggle", "title_text", "selected_text", "accent", "selected_row", "title_line", "hint_key"]


def roles_of(item):
    """The values item's roles (THM_ROLE + enum pp_role_id) as rrggbb."""
    return {r: "%06x" % struct.unpack_from("<i", item, 20 + 4 * i)[0] for i, r in enumerate(ROLES)}


def c_enum(header, name):
    """An enum's names and values from a header of src/features/ (each NAME, or NAME = a sum of products of numbers, its
    own names and the header's #defines)."""
    with open(os.path.join(ROOT, "src", "features", header)) as fh:
        text = fh.read()
    defines = {n: int(v) for n, v in re.findall(r"^#define (\w+) (\d+)$", text, re.M)}
    body = re.sub(r"/\*.*?\*/", "", re.search(r"enum " + name + r" \{(.*?)\};", text, re.S).group(1), flags=re.S)
    known, v = {}, -1
    for item in [i.strip() for i in body.split(",") if i.strip()]:
        if "=" in item:
            n, expr = (t.strip() for t in item.split("="))
            value = {**defines, **known}
            v = sum(math.prod(value[t] if t in value else int(t) for t in re.split(r"\s*\*\s*", term.strip())) for term in expr.split("+"))
        else:
            n, v = item, v + 1
        known[n] = v
    return known


def shelf(item):
    """(values by enum shf_v name, {key: entry}) of a PPSHLF1 item (src/features/shelfv.h's layout, its checksum
    checked). An entry: frame, label, slot (the keys) and every enum shf_e value by name; [size] values as pairs."""
    V, E = c_enum("shelfv.h", "shf_v"), c_enum("shelfv.h", "shf_e")
    assert item[:8] == b"PPSHLF1\0"
    count, n, check = struct.unpack_from("<III", item, 8)
    assert count == V["SHF_COUNT"] and 1 <= n <= 64
    h = 2166136261
    for b in item[20:]:
        h = ((h ^ b) * 16777619) & 0xFFFFFFFF
    assert h == check, "checksum"
    vals = struct.unpack_from(f"<{count}i", item, 20)
    v = {k: vals[i] for k, i in V.items() if i < count}
    ne, at, ents = E["SHF_E_COUNT"], 20 + 4 * count, {}
    pairs = ("SHF_E_WIN_W", "SHF_E_WIN_H", "SHF_E_FRAME_W", "SHF_E_FRAME_H", "SHF_E_COVER_X", "SHF_E_COVER_Y", "SHF_E_RADIUS",
             "SHF_E_LABEL_AREA_X", "SHF_E_LABEL_AREA_Y", "SHF_E_LABEL_AREA_W", "SHF_E_LABEL_AREA_H",
             "SHF_E_UPRIGHT_X", "SHF_E_UPRIGHT_Y", "SHF_E_UPRIGHT_W", "SHF_E_UPRIGHT_H")
    for _ in range(n):
        keys = [item[at + 16 * j:at + 16 * (j + 1)].rstrip(b"\0").decode() for j in range(4)]
        e = struct.unpack_from(f"<{ne}i", item, at + 64)
        ent = {"frame": keys[1], "label": keys[2], "slot": keys[3]}
        ent.update({k[6:]: (e[i], e[i + 1]) if k in pairs else e[i] for k, i in E.items() if i < ne and k not in ("SHF_E_COUNT", "SHF_E_COLOUR", "SHF_E_PROFILE_AT")})
        ent["COLOURS"] = e[E["SHF_E_COLOUR"]:][:e[E["SHF_E_COLOURS"]]]
        ent["PROFILE"] = e[E["SHF_E_PROFILE_AT"]:][:2 * e[E["SHF_E_PROFILE"]]]
        ents[keys[0]] = ent
        at += 64 + 4 * ne
    assert at == len(item)
    return v, ents


def bg_table(item):
    """A bg/systems item (src/features/themebg.h, PPBGS1, its checksum checked): {npics, change, entries: {key: {games,
    home}}} in its order."""
    assert item[:8] == b"PPBGS1\0\0"
    n, npics, change, check = struct.unpack_from("<IIII", item, 8)
    assert len(item) == 24 + 20 * n
    h = 2166136261
    for c in item[24:]:
        h = ((h ^ c) * 16777619) & 0xFFFFFFFF
    assert h == check
    entries = {}
    for i in range(n):
        e = item[24 + 20 * i:24 + 20 * (i + 1)]
        games, home = struct.unpack_from("<HH", e, 16)
        entries[e[:16].rstrip(b"\0").decode()] = {"games": games, "home": home}
    return {"npics": npics, "change": change, "entries": entries}


def img_size(b):
    """A PPIMGZ1 picture's width and height."""
    assert b[:8] == b"PPIMGZ1\0"
    return struct.unpack_from("<II", b, 8)


def pixels(b):
    """A PPIMGZ1 picture's pixels, premultiplied (a, r, g, b) tuples by row (its LZ4 block decoded)."""
    w, h = img_size(b)
    n = struct.unpack_from("<I", b, 16)[0]
    src, out, i = b[20:20 + n], bytearray(), 0
    while i < len(src):
        tok = src[i]
        i += 1
        lit = tok >> 4
        if lit == 15:
            while True:
                lit += src[i]
                i += 1
                if src[i - 1] != 255:
                    break
        out += src[i:i + lit]
        i += lit
        if i >= len(src):
            break
        off = src[i] | src[i + 1] << 8
        i += 2
        ml = tok & 15
        if ml == 15:
            while True:
                ml += src[i]
                i += 1
                if src[i - 1] != 255:
                    break
        for _ in range(ml + 4):
            out.append(out[-off])
    assert len(out) == 4 * w * h
    return [[tuple(out[4 * (y * w + x) + k] for k in (3, 2, 1, 0)) for x in range(w)] for y in range(h)]


def sha(b):
    return hashlib.sha256(b).hexdigest()


class Converter(unittest.TestCase):
    golden = {}

    @classmethod
    def setUpClass(cls):
        r = subprocess.run(["make", "-s", "-C", ROOT, "themec"], capture_output=True, text=True)
        if r.returncode:
            raise RuntimeError(f"make themec:\n{r.stdout}{r.stderr}")
        if os.path.exists(GOLDEN):
            with open(GOLDEN) as fh:
                cls.golden = json.load(fh)
        cls.tmp = tempfile.mkdtemp(prefix="pp-themec-")
        cls.seen = {}

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.tmp, ignore_errors=True)
        if UPDATE:
            merged = dict(cls.golden)
            merged.update(cls.seen)
            with open(GOLDEN, "w") as fh:
                json.dump(dict(sorted(merged.items())), fh, indent=1)
                fh.write("\n")

    def case(self, case, *extra, sizes=SIZES, key=None):
        """Builds a case; its exit code, report and packs' SHA-256 compared with the golden (or recorded)."""
        key = key or case
        out = os.path.join(self.tmp, key + "-out")
        code, report, err = convert(source(case, os.path.join(self.tmp, key + "-src")), out, *extra, sizes=sizes)
        packs = {}
        if os.path.isdir(out):
            for n in sorted(os.listdir(out)):
                if n.endswith(".pack"):
                    with open(os.path.join(out, n), "rb") as fh:
                        packs[n] = sha(fh.read())
        got = {"exit": code, "report": report.splitlines(), "packs": packs}
        if UPDATE:
            self.seen[key] = got
        else:
            self.assertIn(key, self.golden, "no golden: run python3 -I tests/test_themec.py --update")
            self.assertEqual(got, self.golden[key], err)
        return code, report, out

    def test_reference(self):
        """ppthemec --keys md|json, --systems json, --limits json: the key table as Markdown (a row for every key) and
        JSON, every system of the menu's list with its name and ES-DE theme name, the limits; anything else is a usage
        error."""
        def run(*args):
            r = subprocess.run([TOOL] + list(args), capture_output=True, text=True, env=ENV)
            return r.returncode, r.stdout
        code, out = run("--keys", "json")
        self.assertEqual(code, 0)
        keys = json.loads(out)["keys"]
        self.assertEqual(len({k["key"] for k in keys}), len(keys))
        for k in keys:
            self.assertIn(k["per"], ("theme", "size", "both"), k)
            self.assertTrue(k["meaning"] and k["views"], k)
        code, md = run("--keys", "md")
        self.assertEqual(code, 0)
        rows = [ln for ln in md.splitlines() if ln.startswith("| `")]
        self.assertEqual([ln.split("`")[1] for ln in rows], [k["key"] for k in keys])
        self.assertIn("| `chrome.border` | theme | whole number | 0..4 | 0 | all |", md)
        self.assertIn("| `<item>.pos` | size | other | x y, two lengths | the view's place |", md)
        self.assertIn("| `home.help.margin` | size | length | 52px, or a share of the screen's width | artwork 0.0125, row 0.01875 |", md)
        # The keys taken no longer and those of a later format: listed with what to write instead, warned about.
        status = {k["key"]: (k["status"], k.get("use")) for k in keys}
        self.assertEqual(status["home.clock.x"], ("renamed", "home.clock.pos"))
        self.assertEqual(status["shelf.position"], ("renamed", "games.place.visible"))
        self.assertEqual(status["<item>.z"], ("reserved", None))
        self.assertEqual(status["<item>.origin"], ("current", None))
        self.assertIn("## Renamed keys", md)
        self.assertEqual(json.loads(run("--keys", "json")[1])["placeholders"]["item"][:2], ["home.name", "home.count"])
        code, out = run("--systems", "json")
        self.assertEqual(code, 0)
        systems = json.loads(out)
        sys.path.insert(0, os.path.join(ROOT, "scripts"))
        import systems_list
        self.assertEqual([s["key"] for s in systems], systems_list.chip_systems("rk3326"))
        self.assertTrue(all(s["name"] and s["theme"] for s in systems), systems)
        self.assertEqual(len({s["theme"] for s in systems}), len(systems))
        self.assertEqual(systems[0], {"key": "GBA", "name": "Game Boy Advance", "theme": "gba"})
        code, out = run("--limits", "json")
        self.assertEqual(code, 0)
        limits = json.loads(out)
        self.assertEqual((limits["format"], limits["theme_txt_bytes"], limits["pack_items"]), (2, 65536, 512))
        for bad in (("--keys", "xml"), ("--systems", "md"), ("--limits",)):
            self.assertEqual(run(*bad)[0], 2, bad)

    def test_reference_has_no_missing_text(self):
        """No field of the reference prints a missing text as "(null)" (a NULL given to %s): every output parses, and
        a renamed key's values are empty."""
        outs = {}
        for args in (("--keys", "md"), ("--keys", "json"), ("--systems", "json"), ("--limits", "json")):
            r = subprocess.run([TOOL] + list(args), capture_output=True, text=True, env=ENV)
            self.assertEqual(r.returncode, 0, args)
            self.assertNotIn("(null)", r.stdout, args)
            outs[args] = r.stdout
        keys = json.loads(outs[("--keys", "json")])["keys"]
        json.loads(outs[("--systems", "json")])
        json.loads(outs[("--limits", "json")])
        renamed = [k for k in keys if k["status"] == "renamed"]
        self.assertTrue(renamed)
        self.assertEqual({k["values"] for k in renamed}, {""})

    def test_mint_derives_the_designs_colours(self):
        """DESIGN 3.8's smallest theme: everything else from Hangar or derived (4.3, 4.4)."""
        code, report, out = self.case("mint")
        self.assertEqual(code, 0, report)
        items = read_pack(os.path.join(out, "640x480.pack"))
        self.assertEqual(list(items), ["values", "meta"])
        r = roles_of(items["values"])
        # DESIGN 3.8's numbers.
        want = {"background": "0f1f1a", "text": "e6f2ee", "accent": "1f7a5c", "panel": "20302b", "text_dim": "909e99",
                "line": "505e5a", "border": "505e5a", "status": "c6d2ce", "selected_text": "ffffff", "hint_key": "62a28d",
                "warning": "f2c14e", "charging": "4cc36a", "battery_low": "e5534b", "bolt": "ffffff", "toggle": "4a5563",
                "title_text": "e6f2ee", "selected_row": "1f7a5c", "title_line": "1f7a5c"}
        self.assertEqual(r, want)
        v, faces = values(items["values"])
        self.assertEqual((v["THM_VIEW_HOME"], v["THM_VIEW_GAMES"], v["THM_FONT_BODY"], v["THM_BARS"], v["THM_TITLE_LINE"]),
                         (0, 0, 3, 0, 0))
        self.assertEqual(v["THM_TITLE_LOGO"], 0)  # on: the default
        self.assertEqual(faces, [""] * 8)
        self.assertIn(b"name=Mint\n", items["meta"])
        self.assertIn("warning: no theme.author", report)

    def test_strict_needs_author_and_licence(self):
        code, report, out = self.case("mint", "--strict", key="mint-strict")
        self.assertEqual(code, 1)
        self.assertIn("refused: theme.author and theme.licence are required", report)
        self.assertFalse(os.path.exists(os.path.join(out, "640x480.pack")))

    def test_every_key(self):
        """Every key of the converter's table (ppthemec --keys json) is in "every", "every-shelf" or "bg-system" (its own
        test: test_bg_system) and taken there: no warning but the fallbacks listed; the values as given."""
        r = subprocess.run([TOOL, "--keys", "json"], capture_output=True, text=True, env=ENV, check=True)
        table = json.loads(r.stdout)
        given = set()
        for case in ("every", "every-shelf", "bg-system"):
            with open(os.path.join(HERE, "sources", case, "theme.txt")) as fh:
                given |= {ln.split("=")[0].strip() for ln in fh if "=" in ln and not ln.lstrip().startswith("#")}
        names = {"SYS": r"[A-Z0-9]+|_default|_settings", "KEY": r"[A-Z0-9]+|_default|_folder", "SYSTEM": r"[A-Z0-9]+",
                 "ENTRY": r"[A-Z0-9]+|_settings", "face": r"[a-z0-9-]+",
                 "N": r"[1-9][0-9]{0,2}", "role": "|".join(table["placeholders"]["role"]),
                 "item": "|".join(re.escape(i) for i in table["placeholders"]["item"])}
        for row in [k for k in table["keys"] if k["status"] == "current"]:
            pattern = re.sub(r"<(\w+)>", lambda m: "(?:" + names[m.group(1)] + ")", re.escape(row["key"]))
            self.assertTrue([k for k in given if re.fullmatch(pattern, k)], row["key"] + " is in neither source")
        for role in table["placeholders"]["role"]:
            self.assertIn("colour." + role, given)
        code, report, _out = self.case("every-shelf")
        self.assertEqual(code, 0, report)
        self.assertEqual([ln for ln in report.splitlines() if ln.startswith("warning") and "Shelf: no frame for" not in ln], [])
        code, report, out = self.case("every", "--copy-texts", "--stamp")
        self.assertEqual(code, 0, report)
        self.assertEqual([ln for ln in report.splitlines() if ln.startswith("warning") and "no artwork for" not in ln], [])
        items = read_pack(os.path.join(out, "640x480.pack"))
        names = list(items)
        self.assertEqual(names[:4], ["values", "meta", "bg", "home/bg"])
        # Fonts at Normal text size, the entries' pictures, then the Large text size's fonts.
        self.assertEqual(names[4:9], ["font/title-29", "font/text-19", "font/text-24", "font/text-25", "font/title-38"])
        self.assertLess(names.index("home/art/GBA"), names.index("font/title-48"))
        self.assertIn("home/logo/GBA", names)
        self.assertNotIn("home/icon/GBA", names)  # icons belong to the row and grid views
        v, faces = values(items["values"])
        self.assertEqual(faces[:2], ["title", "text"])
        self.assertEqual((v["THM_VIEW_HOME"], v["THM_FONT_BODY"], v["THM_ROW"], v["THM_BORDER"], v["THM_SCROLL"]), (2, 2, 1, 1, 1))
        self.assertEqual(v["THM_TITLE_LOGO"], 3)  # title.logo = dark
        self.assertEqual((v["THM_TITLE_LINE_PX"], v["THM_BG"], v["THM_HOME_BG"], v["THM_MOVE_KIND"], v["THM_MOVE_MS"]), (3, 1, 1, 1, 300))
        self.assertEqual((v["THM_MOVE_EASE"], v["THM_MOVE_PILE"], v["THM_FADE_IN_MS"], v["THM_ICON_TINT"]), (1, 4, 100, 1))
        self.assertEqual((item(v, "home.help")["bar"], v["THM_HOME_NAME_SHADOW"], v["THM_HOME_STRIPES_VISIBLE"]), (900000, 550000, 4000000))
        self.assertEqual(v["THM_HOME_CART_LABEL"], 1)  # home.cart.label = game
        self.assertEqual(v["THM_USES"], 2)  # theme.uses = boxart
        self.assertEqual((v["THM_HOME_LOGO_Y"], v["THM_HOME_LOGO_H"], item(v, "home.status")["x"]), (216, 144, 621))
        # The info line: placed at 0.5 0.6875, a box 0.9 wide, its text centred in it.
        self.assertEqual(item(v, "home.info"), {"placed": 1, "visible": 1, "x": 320, "y": 330, "y_large": 330, "ox": 500000,
                                                "oy": 0, "w": 576, "align": 1, "colour": 0, "pad_x": 13, "pad_y": 6,
                                                "bar": 900000})
        self.assertEqual((v["THM_GAMES_STATUS_GAP"], v["THM_GAMES_STATUS_CLOCK"], v["THM_GAMES_STATUS_ICONS"]), (6, 1, 0))
        # List + preview's parts: placed as shares of the preview (millionths), the stars centred, the colours; the
        # synopsis hidden at 640x480 only.
        self.assertEqual([v[k] for k in ("THM_LP_ART_VISIBLE", "THM_LP_ART_PLACED", "THM_LP_ART_X", "THM_LP_ART_Y",
                                         "THM_LP_ART_W", "THM_LP_ART_H")], [1, 1, 0, 0, 500000, 1000000])
        self.assertEqual([v[k] for k in ("THM_LP_RATING_VISIBLE", "THM_LP_RATING_PLACED", "THM_LP_RATING_X", "THM_LP_RATING_Y",
                                         "THM_LP_RATING_W", "THM_LP_RATING_H", "THM_LP_RATING_ALIGN")],
                         [1, 1, 500000, 0, 500000, 100000, 1])
        self.assertEqual([v[k] for k in ("THM_LP_SYNOPSIS_VISIBLE", "THM_LP_SYNOPSIS_PLACED", "THM_LP_SYNOPSIS_Y",
                                         "THM_LP_SYNOPSIS_H")], [0, 1, 120000, 880000])
        self.assertEqual((v["THM_LP_RATING_COLOUR"], v["THM_LP_RATING_COLOUR_EMPTY"], v["THM_LP_SYNOPSIS_COLOUR"]),
                         (0x01000000 | ROLES.index("text"), 0x02000000 | 0x404040, 0x01000000 | ROLES.index("text_dim")))
        f = v["THM_FONT_FACE"]
        self.assertEqual(f, 1)  # the title bar: face 1
        self.assertEqual(struct.unpack_from("<II", items["bg"], 8), (640, 480))
        v720, _ = values(read_pack(os.path.join(out, "720x480.pack"))["values"])
        self.assertEqual(v720["THM_HOME_STRIPES_VISIBLE"], 4500000)  # [shape 3:2]
        self.assertEqual(v720["THM_LP_SYNOPSIS_VISIBLE"], 1)
        with open(os.path.join(out, "stamp")) as fh:
            stamp = fh.read().splitlines()
        # The converter's line first (its values' and Shelf values' counts, its checksum), then the files read.
        counts = (thm_enum()["THM_COUNT"], c_enum("shelfv.h", "shf_v")["SHF_COUNT"])
        self.assertRegex(stamp[0], r"^ppthemec %d\.%d \d+-\d+$" % counts)
        self.assertTrue(stamp[1].endswith(" theme.txt"))
        self.assertTrue(all(re.fullmatch(r"\d+ \d+ \S.*", ln) for ln in stamp[1:]))
        self.assertIn("art/photo.jpg", " ".join(stamp))
        self.assertTrue(os.path.isfile(os.path.join(out, "theme.txt")) and os.path.isfile(os.path.join(out, "LICENCE.txt")))

    def test_progress(self):
        """--progress-fd N: the share of the work done on that file descriptor, a percent a line, growing; each size's end
        said (50 after the first of two sizes, 100 last); the packs the same as without it. A theme without theme.uses:
        none (0)."""
        for case in ("every-shelf", "every", "bg-system", "row"):
            plain = os.path.join(self.tmp, "progress-plain-" + case)
            src = source(case, os.path.join(self.tmp, "progress-src-" + case))
            code, _report, _err = convert(src, plain)
            self.assertEqual(code, 0, case)
            rfd, wfd = os.pipe()
            out = os.path.join(self.tmp, "progress-out-" + case)
            cmd = [TOOL] + [a for s in SIZES for a in ("--size", s)] + ["--progress-fd", str(wfd), src, out]
            p = subprocess.Popen(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, env=ENV, pass_fds=(wfd,))
            os.close(wfd)
            with os.fdopen(rfd) as fh:
                lines = fh.read().splitlines()
            p.wait()
            self.assertEqual(p.returncode, 0, p.stderr.read())
            p.stderr.close()
            said = [int(ln) for ln in lines]
            self.assertEqual(said, sorted(set(said)), case)
            self.assertTrue(said[0] >= 1 and 50 in said and said[-1] == 100, (case, said))
            for size in SIZES:
                with open(os.path.join(plain, size + ".pack"), "rb") as a, open(os.path.join(out, size + ".pack"), "rb") as b:
                    self.assertEqual(a.read(), b.read(), (case, size))
            if case == "every-shelf":
                v, _faces = values(read_pack(os.path.join(out, SIZES[0] + ".pack"))["values"])
                self.assertEqual(v["THM_USES"], 0)
        r = subprocess.run([TOOL, "--size", SIZES[0], "--progress-fd", "x", plain, out], capture_output=True, env=ENV)
        self.assertEqual(r.returncode, 2)

    def test_preview_keys(self):
        """List + preview's parts: without keys the view's own boxes, every part shown, the view's colours and the
        smaller text; a box that is not four shares inside the preview is a warning and the view's own box; a synopsis
        or year colour that does not read on the background refuses the theme, as do filled stars under 3:1; a text size
        or year visibility not one of its words is a warning and the default."""
        src = os.path.join(HERE, "sources", "every", "theme.txt")
        with open(src) as fh:
            base = "".join(ln for ln in fh if not ln.startswith(("games.art.", "games.rating.", "games.synopsis.",
                                                                    "games.year.")))

        def build(extra):
            shutil.rmtree(os.path.join(self.tmp, "preview-keys"), ignore_errors=True)
            d = source("every", os.path.join(self.tmp, "preview-keys"))
            with open(os.path.join(d, "theme.txt"), "w") as fh:
                fh.write(base.replace("[shape 3:2]", extra + "\n[shape 3:2]", 1))
            out = os.path.join(self.tmp, "preview-keys-out")
            shutil.rmtree(out, ignore_errors=True)
            code, report, _err = convert(d, out, sizes=["640x480"])
            return code, report, out

        code, report, out = build("")
        self.assertEqual(code, 0, report)
        v, _ = values(read_pack(os.path.join(out, "640x480.pack"))["values"])
        self.assertEqual([v[k] for k in ("THM_LP_ART_VISIBLE", "THM_LP_ART_PLACED", "THM_LP_RATING_VISIBLE", "THM_LP_RATING_PLACED",
                                         "THM_LP_RATING_ALIGN", "THM_LP_RATING_COLOUR", "THM_LP_RATING_COLOUR_EMPTY",
                                         "THM_LP_SYNOPSIS_VISIBLE", "THM_LP_SYNOPSIS_PLACED", "THM_LP_SYNOPSIS_COLOUR",
                                         "THM_LP_SYNOPSIS_SIZE", "THM_LP_YEAR_VISIBLE", "THM_LP_YEAR_COLOUR")],
                         [1, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0])
        code, report, out = build("games.synopsis.text_size = body\ngames.year.visible = off\ngames.year.colour = text")
        self.assertEqual(code, 0, report)
        v, _ = values(read_pack(os.path.join(out, "640x480.pack"))["values"])
        self.assertEqual((v["THM_LP_SYNOPSIS_SIZE"], v["THM_LP_YEAR_VISIBLE"], v["THM_LP_YEAR_COLOUR"] & 0xFFFFFF), (1, 0, 2))
        for line in ("games.synopsis.text_size = tiny", "games.year.visible = maybe"):
            code, report, out = build(line)
            self.assertEqual(code, 0, report)
            self.assertIn("warning: theme.txt:", report)
            v, _ = values(read_pack(os.path.join(out, "640x480.pack"))["values"])
            self.assertEqual((v["THM_LP_SYNOPSIS_SIZE"], v["THM_LP_YEAR_VISIBLE"]), (0, 1), line)
        for line in ("games.art.box = 0.5 0 0.6 1", "games.art.box = 0 0 0.5", "games.rating.box = 0 0 0 0.1",
                     "games.synopsis.box = 0 0.5 1 0.6", "games.synopsis.box = -0.1 0 1 1"):
            code, report, out = build(line)
            self.assertEqual(code, 0, report)
            self.assertIn("warning: theme.txt:", report)
            self.assertIn(line + ": x y w h, four decimals 0..1 (x + w and y + h at most 1) (the default is used)", report)
            v, _ = values(read_pack(os.path.join(out, "640x480.pack"))["values"])
            self.assertEqual((v["THM_LP_ART_PLACED"], v["THM_LP_RATING_PLACED"], v["THM_LP_SYNOPSIS_PLACED"]), (0, 0, 0), line)
        code, report, _out = build("games.synopsis.colour = 202020")
        self.assertEqual(code, 1, report)
        self.assertIn("refused: readability: games.synopsis.colour 202020 on background", report)
        code, report, _out = build("games.year.colour = 202020")
        self.assertEqual(code, 1, report)
        self.assertIn("refused: readability: games.year.colour 202020 on background", report)
        code, report, _out = build("games.rating.colour = 202020")
        self.assertEqual(code, 1, report)
        self.assertIn("refused: readability: games.rating.colour 202020 on background", report)

    def test_row(self):
        """The row view: the tile, the home view's background per size, like = and pixel faces."""
        code, report, out = self.case("row", sizes=SIZES + ["720x720"])
        self.assertEqual(code, 0, report)
        items = read_pack(os.path.join(out, "720x480.pack"))
        v, faces = values(items["values"])
        self.assertEqual((v["THM_VIEW_HOME"], v["THM_BG"], v["THM_HOME_BG"]), (3, 2, 1))
        self.assertEqual((item(v, "home.name")["w"], v["THM_HOME_ROW_STEP"], item(v, "home.status")["x"]), (620, 177, 708))
        self.assertEqual(struct.unpack_from("<II", items["bg"], 8), (32, 32))  # the tile, unscaled
        self.assertEqual(struct.unpack_from("<II", items["home/icon-sel/GBA"], 8), (176, 176))
        self.assertEqual(faces[0], "text")
        f = items["font/text-25"]
        self.assertEqual(f[:8], b"PPFONT1\0")
        v1, _ = values(read_pack(os.path.join(out, "720x720.pack"))["values"])
        self.assertEqual(item(v1, "home.name")["y"], 216)  # [shape 1:1]: 0.3 of 720
        self.assertNotIn("home/bg", read_pack(os.path.join(out, "720x720.pack")))
        # Without --strict the fallbacks are listed: icon._default is every system's, so only the Settings entry.
        self.assertIn("warning: no icon for: _settings (the fallback is drawn)", report)

    def test_text_items(self):
        """Text items: the place moved to the Shelf's bottom right just above the footer at either text size (its y of
        the content between the bars at each text size), in a face, boxed, aligned and coloured; it leaves the lines
        under the carts; hidden at one size; the row home's name and count placed in pixels and shares; then moved
        into what they must not reach, each refusing the size with its reason."""
        code, report, out = self.case("text-items")
        self.assertEqual(code, 0, report)
        items = read_pack(os.path.join(out, "640x480.pack"))
        v, faces = values(items["values"])
        self.assertEqual(faces[0], "text")
        place = item(v, "games.place")
        self.assertEqual(place, {"placed": 1, "visible": 1, "x": 621, "y": 48 + 392, "y_large": 64 + 368, "ox": 1000000,
                                 "oy": 1000000, "w": 128, "align": 2, "colour": 0x01000000 | ROLES.index("text_dim"),
                                 "pad_x": 4, "pad_y": 2, "bar": 500000})
        tr = 1 + ITEMS.index("games.place")  # its text role
        self.assertEqual((v["@"][v_index("THM_FONT_FACE") + tr], v["@"][v_index("THM_FONT_PX") + tr],
                          v["@"][v_index("THM_FONT_PX_LARGE") + tr], v["@"][v_index("THM_FONT_CASE") + tr]), (1, 20, 26, 1))
        self.assertIn("font/text-20", items)
        self.assertIn("font/text-26", items)
        name = item(v, "games.name")
        self.assertEqual((name["placed"], name["visible"], name["colour"]), (0, 1, 0x02000000 | 0x9fb0c0))
        sv, _ents = shelf(items["shelf"])
        self.assertEqual((sv["SHF_NAME"], sv["SHF_POSITION"]), (1, 0))  # the place left the lines under the carts
        self.assertEqual({k: item(v, "home.name")[k] for k in ("placed", "x", "y", "w")}, {"placed": 1, "x": 52, "y": 170, "w": 512})
        self.assertEqual(item(v, "home.count")["y"], 216)  # 0.45 of 480
        help_ = item(v, "home.help")  # no pos: the row view's own place
        self.assertEqual((help_["x"], help_["y"], help_["oy"], help_["colour"]), (12, 472, 1000000, 0x01000000 | ROLES.index("warning")))
        v720, _ = values(read_pack(os.path.join(out, "720x480.pack"))["values"])
        self.assertEqual(item(v720, "games.place")["visible"], 0)  # [size 720x480]
        sv720, _ = shelf(read_pack(os.path.join(out, "720x480.pack"))["shelf"])
        self.assertEqual(sv720["SHF_POSITION"], 0)  # hidden, not under the carts either
        # Moved into what they must not reach: that size refused, the reason in the report.
        src = os.path.join(HERE, "sources", "text-items", "theme.txt")
        with open(src) as fh:
            base = fh.read().replace("[size 720x480]\ngames.place.visible = off\n", "")
        for lines, why in (
                ("games.place.pos = 1.2 0.5", "games.place is off the screen"),
                ("games.place.pos = 0.5 0.5\ngames.place.origin = 0.5 0.5", "games.place reaches the carts"),
                ("games.place.pos = 0.5 0\ngames.place.origin = 0.5 0\ngames.place.area = screen", "games.place reaches the title"),
                ("games.place.pos = 0.98 0.08\ngames.place.origin = 1 0\ngames.place.area = screen", "games.place is half on the title bar"),
                ("games.place.pos = 0.98 4px\ngames.place.origin = 1 0\ngames.place.area = screen", "games.place reaches the title bar's clock and status"),
                ("games.place.pos = 0.03 1\ngames.place.origin = 0 1\ngames.place.area = screen\nchrome.bars = none",
                 "games.place reaches the footer's hints"),
                ("games.place.pos = 0.97 0.93\ngames.place.origin = 1 0.5\ngames.place.area = screen", "games.place is half on the footer's bar"),
                ("games.name.pos = 0.03 0.98\ngames.name.origin = 0 1\ngames.name.area = content", "games.name reaches games.place"),
                ("games.place.pos = 0.97 365px\ngames.place.origin = 1 0\ngames.place.area = screen", "games.place reaches the name under the carts"),
                ("games.clock.pos = 0.5 0.75\ngames.clock.origin = 0.5 0\ngames.name.visible = off", "games.clock reaches the carts"),
                ("view.games = list-preview@1\ngames.place.visible = on", "games.place reaches the list"),
                ("games.place.pos = 0.03 66px\ngames.place.origin = 0 0\ngames.place.area = screen\nshelf.flip = on",
                 "games.place reaches Flip's carts"),
                ("view.home = list@1\nhome.clock.pos = 0.5 0.5", "home.clock reaches the systems")):
            shutil.rmtree(os.path.join(self.tmp, "text-items-moved"), ignore_errors=True)
            d = source("text-items", os.path.join(self.tmp, "text-items-moved"))
            with open(os.path.join(d, "theme.txt"), "w") as fh:
                fh.write(base.replace("games.place.pos = 0.97 0.98\n", "") if lines.startswith("games.place.pos") else base)
                fh.write("\n" + lines + "\n")
            code, report, _err = convert(d, os.path.join(self.tmp, "text-items-moved-out"), sizes=["640x480"])
            self.assertEqual(code, 1, (lines, report))
            self.assertRegex(report, r"size 640x480: refused: 640x480 at Text size (Normal|Large), language en: " + re.escape(why), lines)
        # A slot strip on the footer: the place beside its drawn part builds, over it is refused.
        for name, left, ok in (("slot-mid.png", 200, True), ("slot-wide.png", 20, False)):
            shutil.rmtree(os.path.join(self.tmp, "text-items-slot"), ignore_errors=True)
            d = source("text-items", os.path.join(self.tmp, "text-items-slot"))
            png(os.path.join(d, "art", name), 640, 40, lambda x, y, a=left: (40, 40, 40, 255) if a <= x < 640 - a else (0, 0, 0, 0))
            with open(os.path.join(d, "theme.txt"), "w") as fh:
                fh.write(base + f"shelf.slot.back = art/{name}\nshelf.slot.y = bottom\n")
            code, report, _err = convert(d, os.path.join(self.tmp, "text-items-slot-out"), sizes=["640x480"])
            self.assertEqual(code, 0 if ok else 1, (name, report))
            if not ok:
                self.assertIn("games.place reaches the slot", report)
        # The clock and status out of the title bar (hidden): the place in its right end, right of the title's room.
        shutil.rmtree(os.path.join(self.tmp, "text-items-moved"), ignore_errors=True)
        d = source("text-items", os.path.join(self.tmp, "text-items-moved"))
        with open(os.path.join(d, "theme.txt"), "w") as fh:
            fh.write(base.replace("games.place.pos = 0.97 0.98\n", "").replace("games.place.origin = 1 1\n", "").replace(
                "games.place.area = content\n", "") + "games.clock.visible = off\ngames.status.visible = off\n"
                     "games.place.pos = 0.98 4px\ngames.place.origin = 1 0\n")
        code, report, _err = convert(d, os.path.join(self.tmp, "text-items-moved-out"), sizes=["640x480"])
        self.assertEqual(code, 0, report)

    def test_bad_lines_are_warnings(self):
        code, report, out = self.case("bad")
        self.assertEqual(code, 0, report)
        for text in ("no \"=\"", "a section not understood", "no.such.key: unknown key", "colour.mauve: unknown key",
                     "view.home = carousel@2", "view.games = shelf@2", "font.body = comic", "chrome.border = 9",
                     "move.ms = fast", "picture ../outside.png not a path inside the theme's folder", "art/missing.png missing",
                     "icon.NOPE: no such system", "not-a-picture.png not a PNG or JPEG", "home.help.bar = 2",
                     "like = 999x999", "font.title_bar.size = big", "colour.background = 12345", "given again",
                     "home.help.face = nothere", "fonts/missing.ttf missing",
                     "home.clock.x: renamed: use home.clock.pos (ignored)",
                     "font.home_status.size: renamed: use home.status.font_size and home.clock.font_size (ignored)",
                     "shelf.position: renamed: use games.place.visible (ignored)", "games.place.z: not yet (ignored)",
                     "games.name.rotation: not yet (ignored)", "home.info.origin: needs home.info.pos (ignored)",
                     "games.place.font_size: needs a face (ignored)", "games.place.pos = 0.5: x y, two lengths",
                     "games.name.size = 9 9: w, or w 0: a length", "games.name.origin = 2 0: ox oy, two decimals 0..1",
                     "games.clock.colour = mauve: a colour role or rrggbb", "games.clock.visible = maybe: on or off"):
            self.assertIn(text, report)
        v, _ = values(read_pack(os.path.join(out, "640x480.pack"))["values"])
        self.assertEqual((v["THM_VIEW_HOME"], v["THM_VIEW_HOME_ASKED"], v["THM_VIEW_GAMES_ASKED"]), (0, 1, 1))

    def test_unreadable_is_refused(self):
        errors = os.path.join(self.tmp, "unreadable-errors.txt")
        code, report, out = self.case("unreadable", "--errors", errors)
        self.assertEqual(code, 1)
        self.assertIn("refused: readability: text 606060 on background 404040", report)
        with open(errors) as fh:
            self.assertEqual(fh.read(), "reason: contrast\n" + report)
        self.assertFalse(os.path.exists(os.path.join(out, "640x480.pack")))

    def test_errors_file_reason(self):
        """A refused theme's errors file starts with its reason, the first refusal's (the menu shows it): a newer
        format, a readability rule, no size laid out, a size limit, a file that cannot be read, or other; then the
        report."""
        def reason(src, *extra, sizes=SIZES):
            errors = os.path.join(self.tmp, "reason-errors.txt")
            code, report, _err = convert(src, os.path.join(self.tmp, "reason-out"), "--errors", errors, *extra, sizes=sizes)
            self.assertEqual(code, 1, report)
            with open(errors) as fh:
                text = fh.read()
            self.assertEqual(text, text.split("\n", 1)[0] + "\n" + report)
            return text.split("\n", 1)[0]
        def tmp(name):
            return os.path.join(self.tmp, "reason-src", name)
        self.assertEqual(reason(source("format3", tmp("format"))), "reason: format")
        self.assertEqual(reason(source("unreadable", tmp("contrast"))), "reason: contrast")
        strings = os.path.join(self.tmp, "reason-strings.txt")
        with open(strings, "w") as fh:
            fh.write("lang xx\ntitle " + "W" * 60 + "\nhint A Open\nghint A Play\ncount 9999 games\nclock 12:59 am\nosd Vol 100\njoin %s · %s\n")
        self.assertEqual(reason(source("row", tmp("layout")), "--strings", strings), "reason: layout")  # every size's layout refused
        self.assertEqual(reason(source("shelf-layout", tmp("shelf")), sizes=["640x480", "720x480"]), "reason: layout")
        big = source("mint", tmp("size"))
        with open(os.path.join(big, "theme.txt"), "a") as fh:
            fh.write("# padding\n" * 7000)
        self.assertEqual(reason(big), "reason: size")  # theme.txt over 64 KB
        gone = source("mint", tmp("read"))
        os.remove(os.path.join(gone, "theme.txt"))
        self.assertEqual(reason(gone), "reason: read")
        self.assertEqual(reason(source("mint", tmp("other")), "--strict"), "reason: other")  # our build's checks

    def test_errors_file_removed_when_built(self):
        errors = os.path.join(self.tmp, "mint-errors.txt")
        with open(errors, "w") as fh:
            fh.write("old\n")
        d = source("mint", os.path.join(self.tmp, "mint-errors-src"))
        code, _report, _err = convert(d, os.path.join(self.tmp, "mint-errors-out"), "--errors", errors)
        self.assertEqual(code, 0)
        self.assertFalse(os.path.exists(errors))

    def test_format_3_is_refused(self):
        code, report, _out = self.case("format3")
        self.assertEqual(code, 1)
        self.assertIn("format 3 needs a newer PaperPlane", report)

    def test_a_size_whose_layout_does_not_fit(self):
        code, report, out = self.case("layout")
        self.assertEqual(code, 0, report)
        self.assertIn("size 640x480: refused: layout at Text size Normal, language en: home.name reaches home.count", report)
        self.assertFalse(os.path.exists(os.path.join(out, "640x480.pack")))
        self.assertTrue(os.path.exists(os.path.join(out, "720x480.pack")))
        code, report, _out = self.case("layout", "--strict", key="layout-strict")
        self.assertEqual(code, 1)

    def test_strings_file(self):
        """--strings: every language's texts in the layout check."""
        strings = os.path.join(self.tmp, "strings.txt")
        with open(strings, "w") as fh:
            fh.write("lang xx\ntitle " + "W" * 60 + "\nhint A Open\nghint A Play\ncount 9999 games\nclock 12:59 am\nosd Vol 100\njoin %s · %s\n")
        code, report, _out = self.case("row", "--strings", strings, key="row-strings")
        self.assertEqual(code, 1)
        self.assertIn("language xx: a name does not fit home.name's size", report)

    def test_strings_hint_lines(self):
        """A hint line has to fit; one with Recent games' hint (rhint) may be too long: the menu leaves the hint out."""
        def built(name, hint, rhint):
            strings = os.path.join(self.tmp, name + ".txt")
            with open(strings, "w") as fh:
                fh.write(f"lang xx\ntitle GB\nhint {hint}\nrhint {rhint}\nghint A Play\ncount 9 games\nclock 12:59 am\nosd Vol 100\njoin %s · %s\n")
            return convert(source("row", os.path.join(self.tmp, name)), os.path.join(self.tmp, name + "-out"), "--strings", strings)[:2]
        line = "X Search    Start " + "W" * 60
        code, report = built("row-hint", "X Search    Start Settings", line)
        self.assertEqual(code, 0, report)
        code, report = built("row-hint-long", line, "Select Recent")
        self.assertEqual(code, 1)
        self.assertIn("language xx: the help does not fit the screen", report)

    def test_the_menus_backgrounds_pass_as_themes(self):
        """Each Background palette (theme.c) as a theme's colours: readable, but for the scroll bars' advisory."""
        with open(os.path.join(ROOT, "src", "features", "theme.c")) as fh:
            text = fh.read()
        rows = re.findall(r'\{ "(\w+)", N_\("\w+"\), BASE\(([^)]*)\) \}', text.replace("\n", " "))
        self.assertEqual(len(rows), 6)
        fields = ["background", "panel", "text", "text_dim", "line", "warning", "status", "charging", "battery_low", "bolt", "toggle"]
        for key, args in rows:
            vals = [a.strip().lower()[2:8] for a in args.split(",")]
            d = os.path.join(self.tmp, "palette-" + key)
            os.makedirs(d)
            with open(os.path.join(d, "theme.txt"), "w") as fh:
                fh.write("".join(f"colour.{f} = {v}\n" for f, v in zip(fields, vals)))
            code, report, _err = convert(d, d + "-out")
            self.assertEqual(code, 0, report)
            self.assertEqual([ln for ln in report.splitlines() if ln.startswith(("refused", "warning")) and "line" not in ln
                              and "theme.author" not in ln], [], key)

    def test_shelf(self):
        """The Shelf: the "shelf" item after the values and meta, every entry resolved (frames, natural covers, the
        border, shapes, fit and anchor, labels, slots), the pictures at their sizes; bad values warned; systems of the
        theme's natural fit are bare on purpose (no warning)."""
        code, report, out = self.case("shelf")
        self.assertEqual(code, 0, report)
        for text in ("shelf.launch.ms = 30: kept within 80..250 ms (80 is used)", "shelf.return.ms = 900: kept within 80..400 ms (400 is used)",
                     "shelf.open.ms = 900: kept within 150..400 ms (400 is used)",
                     "picture art/missing-slot.png missing", "frame.GB.fit = natural: only bare covers keep their own shape (fill is used)",
                     "frame.GBC.cover = 30 30 20 20: not a rectangle of at least 16 x 16 inside the 40x40",
                     "frame.N64.shape = 70:1: w:h, whole numbers 1..64", "frame.NES.cover without frame.NES.picture",
                     "frame._settings.picture: no such system", "frame.GB.overlay: 40x40, not the frame picture's 100x150 (ignored)",
                     "frame.SNES.overlay without a usable frame.SNES.picture (ignored)", "frame.N64.launch = spin: not one of its words", "Shelf: no frame or shape for: SNES (bare covers)"):
            self.assertIn(text, report)
        self.assertNotIn("frame.MD.fit = natural", report)  # a shape with natural: its default label's
        items = read_pack(os.path.join(out, "640x480.pack"))
        # Frames, overlays and labels at the selected size only (the menu makes the side copies).
        self.assertEqual(list(items), ["values", "meta", "shelf", "slot/back", "slot/front", "frame/GBA/sel", "overlay/GBA/sel", "label/GBA/sel",
                                       "slot/GBA/back", "frame/GB/sel", "frame/_folder/sel", "label/_folder/sel"])
        tv, _ = values(items["values"])
        self.assertEqual((tv["THM_VIEW_GAMES"], tv["THM_VIEW_GAMES_ASKED"]), (1, 0))
        self.assertIn(b"view.games=shelf used=shelf@1\n", items["meta"])
        v, e = shelf(items["shelf"])
        self.assertEqual({k: v[k] for k in v if k != "SHF_COUNT"},
                         {"SHF_FRAME_W": 160, "SHF_COVER_W": 192, "SHF_COVER_H": 144, "SHF_FIT": 2, "SHF_ANCHOR": 1, "SHF_MAX_ASPECT": 1500000,
                          "SHF_BORDER": 3, "SHF_SIDE_SCALE": 500000, "SHF_SIDE_OPACITY": 250000, "SHF_GAP": 10, "SHF_Y": -1, "SHF_LEDGE": 1,
                          "SHF_MARKER": 1, "SHF_NAME": 1, "SHF_POSITION": 0, "SHF_LABEL_NAME": 0, "SHF_LAUNCH": 1, "SHF_LAUNCH_DIR": 1,
                          "SHF_LAUNCH_DISTANCE": -1, "SHF_LAUNCH_MS": 80, "SHF_LAUNCH_EASE": 2, "SHF_RETURN": 1, "SHF_RETURN_MS": 400,
                          "SHF_SLOT_Y": -2, "SHF_SLOT": 3, "SHF_SLOT_H": 64, "SHF_SOURCE": 0, "SHF_NEAREST": 1,
                          "SHF_OPEN": 1, "SHF_OPEN_MS": 400, "SHF_FLIP": 0})
        # Every system, then _default and _folder.
        self.assertEqual(list(e)[-2:], ["_default", "_folder"])
        self.assertEqual(len(e), len(re.findall(r"X\(\w+\)", self.systems_rk3326())) + 2)

        def want(frame="", label="", slot="", flags=0, fit=0, anchor=1, shape=(0, 0), win=None, fsize=((0, 0), (0, 0)), cover=((0, 0), (0, 0)),
                 launch=1, ret=1):
            return {"frame": frame, "label": label, "slot": slot, "FLAGS": flags, "FIT": fit, "ANCHOR": anchor, "SHAPE_W": shape[0],
                    "SHAPE_H": shape[1], "WIN_W": win[0], "WIN_H": win[1], "FRAME_W": fsize[0], "FRAME_H": fsize[1], "COVER_X": cover[0],
                    "COVER_Y": cover[1], "LAUNCH": launch, "RETURN": ret, "SOURCE": 0, "MASK_HASH": 0, "RADIUS": (0, 0), "LABEL_TEXT": 0,
                    "LABEL_ALIGN": 0, "LABEL_AREA_X": (0, 0), "LABEL_AREA_Y": (0, 0), "LABEL_AREA_W": (0, 0), "LABEL_AREA_H": (0, 0),
                    "FLIP_DEPTH": 0, "FLIP_EDGE": 0, "FLIP_COLOUR": 0, "FLIP_MIRROR": 0, "FLIP_SHOWN": 100000, "FLIP_RECESS_Y0": 0,
                    "FLIP_RECESS_X1": 0, "FLIP_RECESS_Y1": 0, "FLIP_RECESS_DEPTH": 0, "COLOURS": (), "PROFILE": (),
                    "UPRIGHT_X": (0, 0), "UPRIGHT_Y": (0, 0), "UPRIGHT_W": (0, 0), "UPRIGHT_H": (0, 0)}
        # GBA: a 200x120 frame at 160 (side 80), its cover rectangle 20 20 160 80 scaled; its own fit and anchor, label, slot,
        # overlay (flags: slot back 1, overlay 8).
        self.assertEqual(e["GBA"], want("GBA", "GBA", "GBA", 9, 1, 0, win=((128, 64), (64, 32)), fsize=((160, 80), (96, 48)), cover=((16, 8), (16, 8))))
        # GB: natural asked for a framed system: fill.
        self.assertEqual(e["GB"], want("GB", fit=0, win=((128, 64), (144, 72)), fsize=((160, 80), (240, 120)), cover=((16, 8), (48, 24))))
        # GBC: its frame ignored (the rectangle is outside the picture): a natural cover, 1.5 x 144 wide, the side half.
        self.assertEqual(e["GBC"], want(fit=2, win=((216, 108), (144, 72))))
        self.assertEqual(e["N64"], e["GBC"])  # its shape refused
        self.assertEqual(e["SNES"], want(fit=0, win=((192, 96), (144, 72))))  # its own fill: the bare window
        # A shape with natural covers: the default label's shape, the window the natural box; PS's own launch (zoom) and
        # return (none) over the theme's insert and eject.
        self.assertEqual(e["PS"], want(fit=2, shape=(1, 1), win=((216, 108), (144, 72)), launch=2, ret=0))
        self.assertEqual(e["MD"], want(fit=2, shape=(7, 10), win=((216, 108), (144, 72))))
        self.assertEqual(e["_folder"], want("_folder", "_folder", win=((128, 64), (144, 72)), fsize=((160, 80), (240, 120)), cover=((16, 8), (48, 24))))
        self.assertEqual(e["_default"], e["GBC"])
        sizes = {n: img_size(b) for n, b in items.items() if b[:8] == b"PPIMGZ1\0"}
        self.assertEqual(sizes, {"slot/back": (640, 40), "slot/front": (640, 40), "frame/GBA/sel": (160, 96), "overlay/GBA/sel": (160, 96),
                                 "label/GBA/sel": (128, 64), "slot/GBA/back": (640, 64), "frame/GB/sel": (160, 240),
                                 "frame/_folder/sel": (160, 240), "label/_folder/sel": (128, 144)})
        # A size section's lengths: px and fractions of the height.
        v720, _e = shelf(read_pack(os.path.join(out, "720x480.pack"))["shelf"])
        self.assertEqual((v720["SHF_Y"], v720["SHF_SLOT_Y"], v720["SHF_LAUNCH_DISTANCE"], v720["SHF_FRAME_W"], v720["SHF_SLOT_H"]), (70, 240, 120, 180, 72))

    def systems_rk3326(self):
        with open(os.path.join(ROOT, "src", "core", "systems.h")) as fh:
            return re.search(r"#define PP_SYSTEMS_RK3326\(X\)(.*?)\n#define", fh.read(), re.S).group(1)

    def test_shelf_defaults(self):
        """view.games = shelf alone: every value its default (DESIGN 6.2), bare covers, no picture; --strict refuses the
        bare covers."""
        code, report, out = self.case("shelf-plain")
        self.assertEqual(code, 0, report)
        self.assertIn("warning: Shelf: no frame or shape for: GBA GBC GB", report)
        items = read_pack(os.path.join(out, "640x480.pack"))
        self.assertEqual(list(items), ["values", "meta", "shelf"])
        v, e = shelf(items["shelf"])
        self.assertEqual({k: v[k] for k in v if k != "SHF_COUNT"},
                         {"SHF_FRAME_W": 320, "SHF_COVER_W": 256, "SHF_COVER_H": 202, "SHF_FIT": 0, "SHF_ANCHOR": 0, "SHF_MAX_ASPECT": 1800000,
                          "SHF_BORDER": 0, "SHF_SIDE_SCALE": 700000, "SHF_SIDE_OPACITY": 600000, "SHF_GAP": 16, "SHF_Y": -1, "SHF_LEDGE": 0,
                          "SHF_MARKER": 0, "SHF_NAME": 1, "SHF_POSITION": 1, "SHF_LABEL_NAME": 1, "SHF_LAUNCH": 0, "SHF_LAUNCH_DIR": 0,
                          "SHF_LAUNCH_DISTANCE": -1, "SHF_LAUNCH_MS": 200, "SHF_LAUNCH_EASE": 1, "SHF_RETURN": 0, "SHF_RETURN_MS": 220,
                          "SHF_SLOT_Y": -1, "SHF_SLOT": 0, "SHF_SLOT_H": 0, "SHF_SOURCE": 0, "SHF_NEAREST": 0,
                          "SHF_OPEN": 0, "SHF_OPEN_MS": 250, "SHF_FLIP": 0})
        for k, ent in e.items():
            self.assertEqual((ent["frame"], ent["label"], ent["slot"], ent["FIT"], ent["WIN_W"], ent["WIN_H"]), ("", "", "", 0, (256, 179), (202, 141)), k)
        code, report, _out = self.case("shelf-plain", "--strict", key="shelf-plain-strict")
        self.assertEqual(code, 1)
        self.assertIn("refused: Shelf: no frame or shape for: GBA", report)

    def test_shelf_default_frame(self):
        """_default's frame, label, fit and anchor for the systems without a frame; a system's own shape wins; folders
        never take _default's frame."""
        code, report, out = self.case("shelf-default")
        self.assertEqual(code, 0, report)
        self.assertNotIn("Shelf: no frame", report)  # _default's frame is the frame of every system without one
        items = read_pack(os.path.join(out, "640x480.pack"))
        self.assertEqual([n for n in items if "/" in n], ["frame/GBA/sel", "frame/_default/sel", "overlay/_default/sel", "label/_default/sel"])
        _v, e = shelf(items["shelf"])
        self.assertEqual((e["GB"]["frame"], e["GB"]["label"], e["GB"]["FIT"], e["GB"]["ANCHOR"]), ("_default", "_default", 1, 1))
        # _default's launch for the systems drawing its frame; the theme's (fade) for the others.
        self.assertEqual((e["GB"]["LAUNCH"], e["_default"]["LAUNCH"], e["GBA"]["LAUNCH"], e["PS"]["LAUNCH"], e["GB"]["RETURN"]), (2, 2, 0, 0, 0))
        self.assertEqual((e["GB"]["WIN_W"], e["GB"]["WIN_H"], e["GB"]["FRAME_H"]), (e["_default"]["WIN_W"], e["_default"]["WIN_H"], e["_default"]["FRAME_H"]))
        self.assertEqual((e["GBA"]["frame"], e["GBA"]["label"], e["GBA"]["FIT"], e["GBA"]["ANCHOR"]), ("GBA", "", 0, 0))
        # _default's overlay goes with its frame.
        self.assertEqual((e["GB"]["FLAGS"], e["_default"]["FLAGS"], e["GBA"]["FLAGS"], e["PS"]["FLAGS"]), (8, 8, 0, 0))
        self.assertEqual((e["PS"]["frame"], e["PS"]["label"], e["PS"]["SHAPE_W"]), ("", "", 1))
        self.assertEqual((e["_folder"]["frame"], e["_folder"]["label"]), ("", ""))
        code, report, _out = self.case("shelf-default", "--strict", key="shelf-default-strict")
        self.assertEqual(code, 0, report)

    def test_shelf_layout(self):
        """A size whose Shelf does not fit is refused: a selected cart too wide for a side cart, the lines under the
        footer."""
        code, report, out = self.case("shelf-layout", sizes=SIZES + ["720x720"])
        self.assertEqual(code, 0, report)
        self.assertIn("size 640x480: refused: Shelf: the selected cart of GBA leaves no room for a side cart", report)
        self.assertIn("size 720x480: refused: Shelf at Text size Normal: the name and place reach the footer", report)
        self.assertEqual(sorted(n for n in os.listdir(out) if n.endswith(".pack")), ["720x720.pack"])

    def test_shelf_box(self):
        """shelf.frame.h: each frame fits the box frame.w x frame.h with its shape kept (a wide cart frame.w wide, a tall
        one frame.h high), the side size from its own; shelf.slot.y = bottom; a size section's own slot strip used at
        the screen's width."""
        code, report, out = self.case("shelf-box")
        self.assertEqual(code, 0, report)
        items = read_pack(os.path.join(out, "640x480.pack"))
        v, e = shelf(items["shelf"])
        self.assertEqual((v["SHF_FRAME_W"], v["SHF_SLOT_Y"], v["SHF_SLOT_H"]), (200, -2, 40))
        self.assertEqual((e["GBA"]["FRAME_W"], e["GBA"]["FRAME_H"]), ((200, 100), (120, 60)))
        self.assertEqual((e["GB"]["FRAME_W"], e["GB"]["FRAME_H"]), ((100, 50), (150, 75)))
        self.assertEqual(img_size(items["frame/GB/sel"]), (100, 150))
        items = read_pack(os.path.join(out, "720x480.pack"))
        v, _e = shelf(items["shelf"])
        self.assertEqual((img_size(items["slot/back"]), img_size(items["slot/front"]), v["SHF_SLOT_H"]), ((720, 30), (720, 45), 45))

    def test_shelf_slot_place(self):
        """The slot strip must sit between the bars and clear of the name and place at both text sizes: that size is
        refused otherwise."""
        code, report, out = self.case("shelf-slot", sizes=["640x480", "720x480", "720x540", "720x720"])
        self.assertEqual(code, 0, report)
        self.assertIn("size 640x480: refused: Shelf at Text size Normal: the slot reaches the title bar", report)
        self.assertIn("size 720x480: refused: Shelf at Text size Normal: the slot reaches the name and place", report)
        self.assertIn("size 720x540: refused: Shelf at Text size Normal: the slot reaches the footer", report)
        self.assertEqual(sorted(n for n in os.listdir(out) if n.endswith(".pack")), ["720x720.pack"])

    def test_shelf_source(self):
        """shelf.cover.source and frame.<KEY>.source: the theme's list, a system's own, _default's for the systems drawing
        its frame (a bad value warned and that fallback used), the theme's for shaped systems and folders."""
        code, report, out = self.case("shelf-source")
        self.assertEqual(code, 0, report)
        self.assertIn("frame.N64.source = cover: label, boxart and screenshot: one or more, in order of preference", report)
        items = read_pack(os.path.join(out, "640x480.pack"))
        v, e = shelf(items["shelf"])
        self.assertEqual(v["SHF_SOURCE"], 2)  # label, boxart
        self.assertEqual({k: e[k]["SOURCE"] for k in ("GBA", "GB", "N64", "PS", "ARCADE", "_default", "_folder")},
                         {"GBA": 0, "GB": 1, "N64": 1, "PS": 2, "ARCADE": 5, "_default": 1, "_folder": 2})
        self.assertEqual(values(items["values"])[0]["THM_USES"], 3)  # labels, and Arcade's source starts with screenshot

    def test_shelf_tint(self):
        """frame.<KEY>.tint: the overlay blend over the frame picture (mid grey takes the tint, white and black stay);
        the overlay and the label untinted; systems drawing _default's frame get _default's tint."""
        code, report, out = self.case("shelf-tint")
        self.assertEqual(code, 0, report)
        self.assertIn("frame.GB.tint = gold: a colour rrggbb (the frame is not tinted)", report)
        self.assertIn("frame.SNES.tint without a usable frame.SNES.picture (ignored)", report)
        items = read_pack(os.path.join(out, "640x480.pack"))

        def blend(c, t):
            return 2 * c * t // 255 if c < 128 else 255 - 2 * (255 - c) * (255 - t) // 255

        def rows(name):
            p = pixels(items[name])
            return p[0][32], p[32][32], p[63][32]  # white, mid grey, black
        grey = ((255, 255, 255, 255), (255, 128, 128, 128), (255, 0, 0, 0))
        for name, tint in (("frame/GBA/sel", (0xd4, 0xa0, 0x17)), ("frame/_default/sel", (0x80, 0x00, 0x80))):
            self.assertEqual(rows(name), tuple((255,) + tuple(blend(c[1 + k], tint[k]) for k in range(3)) for c in grey), name)
        self.assertEqual(rows("frame/GBA/sel")[1], (255, 213, 161, 24))
        self.assertEqual(rows("frame/GB/sel"), grey)  # a bad colour: untinted
        self.assertEqual(rows("overlay/GBA/sel"), grey)
        self.assertEqual(pixels(items["label/GBA/sel"])[24][24], grey[1])
        _v, e = shelf(items["shelf"])
        self.assertEqual((e["NES"]["frame"], e["SNES"]["frame"]), ("_default", "_default"))

    def test_shelf_mask(self):
        """frame.<KEY>.mask: white with the mask's alpha at the frame's sizes, SHF_MASK and the hash of its window part
        (FNV-1a of the selected size's alpha, row by row), labels cut by it; _default's with _default's frame."""
        code, report, out = self.case("shelf-mask")
        self.assertEqual(code, 0, report)
        self.assertIn("frame.N64.mask: 40x40, not the frame picture's 64x64 (ignored)", report)
        self.assertIn("frame.SNES.mask without a usable frame.SNES.picture (ignored)", report)
        items = read_pack(os.path.join(out, "640x480.pack"))
        self.assertEqual([n for n in items if n.startswith(("frame/GBA", "mask/GBA", "label/GBA"))],
                         ["frame/GBA/sel", "mask/GBA/sel", "label/GBA/sel"])
        self.assertNotIn("mask/N64/sel", items)
        m = pixels(items["mask/GBA/sel"])
        self.assertEqual((m[32][32], m[0][0]), ((255, 255, 255, 255), (0, 0, 0, 0)))
        self.assertEqual(img_size(items["mask/GBA/sel"]), img_size(items["frame/GBA/sel"]))
        _v, e = shelf(items["shelf"])
        h = 2166136261
        for y in range(48):
            for x in range(48):
                h = ((h ^ m[8 + y][8 + x][0]) * 16777619) & 0xFFFFFFFF
        self.assertEqual((e["GBA"]["FLAGS"], e["GBA"]["MASK_HASH"] & 0xFFFFFFFF), (16, h))
        self.assertEqual((e["GB"]["frame"], e["GB"]["FLAGS"], e["GB"]["MASK_HASH"]), ("_default", 16, e["GBA"]["MASK_HASH"]))
        self.assertEqual((e["N64"]["FLAGS"], e["N64"]["MASK_HASH"], e["_folder"]["FLAGS"]), (0, 0, 0))
        for name in ("label/GBA/sel", "label/_default/sel"):
            lab = pixels(items[name])
            self.assertEqual((lab[0][0], lab[24][24]), ((0, 0, 0, 0), (255, 128, 128, 128)), name)  # outside the circle, inside

    def test_shelf_flip(self):
        """shelf.flip and frame.<KEY>.flip.*: the theme offers Flip (default: also its own game list); each entry's
        thickness (millionths of the width), edge, sides' colour, mirrored strip and face share, its recess scaled with
        the selected frame (64 px picture, 128 px frame: twice); _default's with _default's frame, _folder only its own;
        bad values warned, the defaults used."""
        code, report, out = self.case("shelf-flip")
        self.assertEqual(code, 0, report)
        self.assertIn("frame.N64.flip.depth = 2: a share of the cart's width 0..1 (the default is used)", report)
        self.assertIn("frame.N64.flip.edge = wobbly: not one of its words (the default is used)", report)
        self.assertIn("frame.N64.flip.recess = 70 4 44 0.3: y0 x1 y1 inside the frame picture, then a share of the thickness 0..1",
                      report)
        self.assertIn("frame.SNES.flip.mirror = 0.6: a share of the cart's width 0..0.5 (the default is used)", report)
        items = read_pack(os.path.join(out, "640x480.pack"))
        v, e = shelf(items["shelf"])
        self.assertEqual(v["SHF_FLIP"], 1)

        def flip(k):
            x = e[k]
            return (x["FLIP_DEPTH"], x["FLIP_EDGE"], x["FLIP_COLOUR"], x["FLIP_MIRROR"], x["FLIP_SHOWN"], x["FLIP_RECESS_Y0"],
                    x["FLIP_RECESS_X1"], x["FLIP_RECESS_Y1"], x["FLIP_RECESS_DEPTH"])
        self.assertEqual(flip("GBA"), (100000, 2, 0, 140000, 100000, 80, 8, 88, 300000))
        self.assertEqual(flip("N64"), (0, 0, 0, 0, 100000, 0, 0, 0, 0))
        self.assertEqual(flip("SNES"), (0, 0, 0, 0, 100000, 0, 0, 0, 0))
        self.assertEqual(flip("GB"), (70000, 1, 0, 0, 100000, 0, 0, 0, 0))  # _default's frame: its values
        self.assertEqual(flip("_folder"), (300000, 0, 1, 0, 450000, 0, 0, 0, 0))
        # default: offered and the theme's own; another word warned, not offered
        for value, want, warning in (("default", 2, None), ("yes", 0, "shelf.flip = yes: not one of its words")):
            src = source("shelf-flip", os.path.join(self.tmp, "flip-" + value))
            path = os.path.join(src, "theme.txt")
            with open(path) as fh:
                text = fh.read().replace("shelf.flip = on\n", f"shelf.flip = {value}\n")
            with open(path, "w") as fh:
                fh.write(text)
            code, report, _err = convert(src, os.path.join(self.tmp, "flip-" + value + "-out"), sizes=["640x480"])
            self.assertEqual(code, 0, report)
            if warning:
                self.assertIn(warning, report)
            _v, _e = shelf(read_pack(os.path.join(self.tmp, "flip-" + value + "-out", "640x480.pack"))["shelf"])
            self.assertEqual(_v["SHF_FLIP"], want, value)
        # without shelf.flip: not offered
        code, report, out = self.case("shelf-mask", key="shelf-mask-no-flip")
        _v, _e = shelf(read_pack(os.path.join(out, "640x480.pack"))["shelf"])
        self.assertEqual(_v["SHF_FLIP"], 0)

    def test_shelf_cabinet(self):
        """frame.<KEY>.sides in each of its colours over the frame (a frame picture a colour, the first in the plain one's
        place), the upright picture cut to its own pixels at both sizes and its place, the profile; _default's with
        _default's frame; what is bad or alone warned by name and left out."""
        code, report, out = self.case("shelf-cabinet")
        self.assertEqual(code, 0, report)
        self.assertEqual([ln.split(": ", 2)[2] for ln in report.splitlines() if ln.startswith("warning: theme.txt")], [
            "frame.SNES.sides.colours without frame.SNES.sides (ignored)",
            "frame.SNES.upright without frame.SNES.upright.pos (ignored)",
            "frame.N64.sides: 40x40, not the frame picture's 64x64 (ignored)",
            "frame.N64.upright.pos = 30 20: the 40x40 picture there is not inside the frame picture's 64x64 (ignored)",
            "frame.MD.sides.colours = d4a017, gold: 1 to 8 colours rrggbb with commas between (the default is used)",
            "frame.SMS.sides without a usable frame.SMS.picture (ignored)",
            "frame.SMS.upright without a usable frame.SMS.picture (ignored)",
            "frame.SNES.flip.edge does nothing with frame.SNES.flip.profile",
            "frame.N64.flip.profile: a depth of 0.3 is more than frame.N64.flip.depth (ignored)",
            'frame.MD.flip.profile = 0 0.1, 0.6 0, 0.5 0, 1 0: 2 to 12 points "row depth" with commas between: rows from 0 '
            "down to 1, depths 0..1 (the default is used)",
            "frame.SMS.flip.profile without a usable frame.SMS.picture (ignored)"])
        items = read_pack(os.path.join(out, "640x480.pack"))
        self.assertEqual([n for n in items if n.startswith(("frame/", "upright/"))],
                         ["frame/" + n + "/sel" for n in ("GBA", "GBA.1", "GBA.2")] + ["upright/GBA/sel", "upright/GBA/side"] +
                         ["frame/" + n + "/sel" for n in ("SNES", "N64", "MD", "_default")])
        # Mid grey takes each colour, highlights and shadows stay.
        self.assertEqual([pixels(items[f"frame/{n}/sel"])[64][64] for n in ("GBA", "GBA.1", "GBA.2", "SNES", "_default")],
                         [(255, 213, 161, 24), (255, 129, 1, 129), (255, 31, 61, 111), (255, 128, 128, 128), (255, 129, 1, 129)])
        self.assertEqual(pixels(items["frame/GBA.1/sel"])[2][64], (255, 255, 255, 255))
        _v, e = shelf(items["shelf"])
        g = e["GBA"]
        self.assertEqual((g["FLAGS"], g["COLOURS"]), (32, (0xd4a017, 0x800080, 0x1e3c6e)))
        self.assertEqual(g["PROFILE"], (0, 190000, 250000, 190000, 300000, 280000, 900000, 0, 900000, 100000, 1000000, 100000))
        for z, size in enumerate(("sel", "side")):  # the 64 px picture at each frame size, its soft edge round it
            k = g["FRAME_W"][z] / 64
            self.assertEqual(img_size(items[f"upright/GBA/{size}"]), (g["UPRIGHT_W"][z], g["UPRIGHT_H"][z]))
            for at, n, x0, x1 in (("UPRIGHT_X", "UPRIGHT_W", 10, 50), ("UPRIGHT_Y", "UPRIGHT_H", 20, 60)):
                self.assertTrue(x0 * k - 2 < g[at][z] <= x0 * k and x1 * k <= g[at][z] + g[n][z] < x1 * k + 2, (size, at))
        for key, colours, profile, depth in (("GB", (0x800080,), (0, 0, 1000000, 400000), 400000),
                                             ("_default", (0x800080,), (0, 0, 1000000, 400000), 500000),
                                             ("N64", (), (), 200000), ("SNES", (), (0, 100000, 1000000, 0), 200000), ("MD", (), (), 200000)):
            self.assertEqual((e[key]["COLOURS"], e[key]["PROFILE"], e[key]["FLIP_DEPTH"], e[key]["FLAGS"]), (colours, profile, depth, 0), key)

    def test_decoded_limit(self):
        """A size's decoded pictures, the side copies counted: 48 MB up to 720x720, 64 MB on a larger screen; over it that
        size is refused and says both numbers."""
        frame = 400 * 400 * 4 * (1 + 0.5 * 0.5)  # a system's frame and its side copy
        systems = re.findall(r"X\((\w+)\)", self.systems_rk3326())
        for mb, built in ((44, (1, 1)), (56, (0, 1)), (70, (0, 0))):
            src = source("mint", os.path.join(self.tmp, f"limit-{mb}"))
            with open(os.path.join(src, "theme.txt"), "w") as fh:
                fh.write("format = 2\ntheme.author = PaperPlane tests\ntheme.licence = MIT\nview.games = shelf\nshelf.frame.w = 400px\n"
                         "shelf.side.scale = 0.5\ngames.name.visible = off\ngames.place.visible = off\nshelf.ledge = none\n")
                parts = [(s, p) for p in ("picture", "overlay", "mask") for s in systems][:int(mb * (1 << 20) / frame)]
                for s, p in parts:
                    fh.write(f"frame.{s}.{p} = art/grey.png\n" + (f"frame.{s}.cover = 8 8 48 48\n" if p == "picture" else ""))
            _code, report, _err = convert(src, src + "-out", sizes=["720x720", "1024x768"])
            for size, limit, ok in zip(("720x720", "1024x768"), (48, 64), built):
                line = next(ln for ln in report.splitlines() if ln.startswith(f"size {size}: "))
                self.assertRegex(line, r": built, " if ok else rf"refused: its pictures take \d+ MB decoded \({limit} MB allowed\)")

    def test_shelf_label_window(self):
        """frame.<KEY>.label.radius in the frame picture's pixels (scaled with the frame, at most half the cover
        rectangle), shelf.cover.radius for the rest (px at the selected size, the side's at the side scale), default
        labels rounded; the default label's text colour (a role or rrggbb), alignment and area (scaled as its picture);
        contain; a system of its own natural fit is bare (not _default's frame) and its label keeps its shape."""
        code, report, out = self.case("shelf-round")
        self.assertEqual(code, 0, report)
        for text in ("frame.GB.label.radius = 200: more than half the cover rectangle (40 is used)",
                     "frame.GB.label.area without a usable frame.GB.label (ignored)", "frame.GB.label.align = middle: not one of its words",
                     "frame.DC.label.text = orange: auto, a colour rrggbb or a colour role"):
            self.assertIn(text, report)
        self.assertNotIn("Shelf: no frame", report)  # DC bare by its own natural fit, the rest _default's frame
        items = read_pack(os.path.join(out, "640x480.pack"))
        _v, e = shelf(items["shelf"])

        def pick(k, *names):
            return tuple(e[k][n] for n in names)
        self.assertEqual(pick("GBA", "FIT", "RADIUS", "LABEL_TEXT", "LABEL_ALIGN", "LABEL_AREA_X", "LABEL_AREA_Y", "LABEL_AREA_W", "LABEL_AREA_H"),
                         (3, (8, 6), 0x2000000 | 4, 1, (0, 0), (5, 4), (80, 56), (30, 21)))
        self.assertEqual(pick("GB", "RADIUS", "LABEL_TEXT", "LABEL_ALIGN", "LABEL_AREA_W"), ((20, 14), 0x1000000 | 0x1e140c, 0, (0, 0)))
        self.assertEqual(pick("NES", "frame", "RADIUS", "LABEL_ALIGN"), ("_default", (10, 7), 1))  # _default's
        self.assertEqual(pick("DC", "frame", "label", "FIT", "RADIUS"), ("", "DC", 2, (6, 4)))
        self.assertEqual(pick("_folder", "RADIUS"), ((6, 4),))
        lab = pixels(items["label/GBA/sel"])
        self.assertEqual((img_size(items["label/GBA/sel"]), lab[0][0], lab[0][40], lab[20][40]),
                         ((80, 40), (0, 0, 0, 0), (255, 60, 40, 120), (255, 240, 230, 200)))  # a clear corner, then the picture
        self.assertEqual(img_size(items["label/DC/sel"]), (202, 202))
        self.assertNotIn("label/DC/side", items)

    def test_cart_discs_in_cases(self):
        """Cart's discs are bare (their own natural fit, not _default's frame); its commented "discs in cases" block,
        put in for the three disc systems with their natural lines taken out, builds them in their cases again."""
        cart = os.path.join(ROOT, "themes", "cart")
        with open(os.path.join(cart, "theme.txt")) as fh:
            text = fh.read()
        block = re.search(r"^# -- discs in cases\n(.*?)^# -- end of discs in cases$", text, re.S | re.M)
        self.assertIsNotNone(block)
        for variant in ("bare", "cases"):
            d = os.path.join(self.tmp, "cart-" + variant)
            shutil.rmtree(d, ignore_errors=True)
            shutil.copytree(cart, d)
            t = text
            if variant == "cases":
                t = re.sub(r"^frame\.(PS|DC|SEGACD)\.fit = natural\n", "", t, flags=re.M)
                t = t.replace(block.group(1), re.sub(r"^# ", "", block.group(1), flags=re.M))
            with open(os.path.join(d, "theme.txt"), "w") as fh:
                fh.write(t)
            out = os.path.join(self.tmp, "cart-" + variant + "-out")
            code, report, _err = convert(d, out, sizes=["720x480"])
            self.assertEqual(code, 0, report)
            self.assertNotIn("picture frames/", report)  # every frame picture found
            items = read_pack(os.path.join(out, "720x480.pack"))
            _v, e = shelf(items["shelf"])
            for k in ("PS", "DC", "SEGACD"):
                if variant == "bare":
                    self.assertEqual((e[k]["frame"], e[k]["FIT"]), ("", 2), k)
                else:
                    self.assertEqual((e[k]["frame"], e[k]["FIT"]), (k, 0), k)
                    self.assertIn(f"frame/{k}/sel", items)
            self.assertEqual((e["PSP"]["frame"], e["PSP"]["FLAGS"] & 16), ("PSP", 16))  # the UMD keeps its shell and mask

    def test_cart_arcade(self):
        """Cart's arcade cabinet: its covers come from screenshots, whole, it grows at a launch and comes back at rest, its
        sides have five colours, it has a shape of its own and its joystick apart; the theme's message names the
        screenshots."""
        out = os.path.join(self.tmp, "cart-arcade-out")
        code, report, _err = convert(os.path.join(ROOT, "themes", "cart"), out, sizes=["720x480"])
        self.assertEqual(code, 0, report)
        self.assertNotRegex(report, r"warning: .*(ARCADE|NEOGEO|A2600|LYNX)\.(?!png)")
        items = read_pack(os.path.join(out, "720x480.pack"))
        _v, e = shelf(items["shelf"])
        self.assertEqual({k: (e[k]["frame"], e[k]["SOURCE"], e[k]["FIT"]) for k in ("ARCADE", "NEOGEO", "A2600", "LYNX")},
                         {"ARCADE": ("ARCADE", 5, 3), "NEOGEO": ("NEOGEO", 2, 0), "A2600": ("A2600", 2, 0), "LYNX": ("LYNX", 2, 0)})
        a = e["ARCADE"]
        self.assertEqual((len(set(a["COLOURS"])), len(a["PROFILE"]), a["LAUNCH"], a["RETURN"], a["FLAGS"] & 32), (5, 16, 2, 0, 32))
        self.assertEqual([n for n in items if n.startswith(("frame/ARCADE", "upright/"))],
                         ["frame/ARCADE/sel"] + [f"frame/ARCADE.{i}/sel" for i in range(1, 5)] + ["upright/ARCADE/sel", "upright/ARCADE/side"])
        self.assertEqual([k for k in e if e[k]["COLOURS"] or e[k]["PROFILE"]], ["ARCADE"])
        self.assertEqual(values(items["values"])[0]["THM_USES"], 3)

    def test_cart_pictures(self):
        """Cart's systems with a picture of their own: each frame is built, and only a part that reaches over the cover
        is an overlay, which the menu keeps as a second picture of the frame's size."""
        out = os.path.join(self.tmp, "cart-pictures-out")
        code, report, _err = convert(os.path.join(ROOT, "themes", "cart"), out, sizes=["640x480"])
        self.assertEqual(code, 0, report)
        self.assertNotRegex(report, r"warning: .*(AMIGA|NDS)\.(?!png)")
        items = read_pack(os.path.join(out, "640x480.pack"))
        _v, e = shelf(items["shelf"])
        self.assertEqual([(k, e[k]["frame"], e[k]["FLAGS"] & 16) for k in ("AMIGA", "NDS")], [("AMIGA", "AMIGA", 0), ("NDS", "NDS", 16)])
        self.assertEqual([n for n in items if n.startswith("overlay/")], ["overlay/PSP/sel", "overlay/ARCADE/sel", "overlay/NEOGEO/sel"])

    def test_no_shelf_item_without_the_shelf(self):
        """Shelf keys in a list-preview theme: taken without a warning, but no "shelf" item and no Shelf pictures."""
        d = source("shelf", os.path.join(self.tmp, "shelf-unused-src"))
        with open(os.path.join(d, "theme.txt")) as fh:
            text = fh.read().replace("view.games = shelf\n", "view.games = list-preview\n")
        with open(os.path.join(d, "theme.txt"), "w") as fh:
            fh.write(text)
        code, report, _err = convert(d, os.path.join(self.tmp, "shelf-unused-out"))
        self.assertEqual(code, 0, report)
        self.assertEqual(list(read_pack(os.path.join(self.tmp, "shelf-unused-out", "640x480.pack"))), ["values", "meta"])
        self.assertNotIn("Shelf", report)
        self.assertNotIn("shelf.", report)

    def test_bg_system(self):
        """Per-system backgrounds: background.system with ${system.theme} (the file found in any case), a system's own
        picture before it (a missing one: the pattern again), two systems naming one file share a picture, a size
        section's own pattern with ${system} and ${size}; the home's pattern and own pictures (the Settings entry's too);
        names that are not entries warned; the systems without a picture listed (the size named when its list is
        another); the table right after the values, the pictures after the Normal text size's fonts; the stamp lists the
        files found and the ones missing; the decoded size counts TBG_HELD pictures and the fade's buffer."""
        code, report, out = self.case("bg-system", "--stamp")
        self.assertEqual(code, 0, report)
        for text in ("background.picture.XYZ: no such system (ignored)", "background.picture._settings: no such system (ignored)",
                     "home.background.picture._default: no such system (ignored)",
                     "background.picture.PS: picture art/bg/missing.png missing (not used)",
                     "warning: background.system: no picture for: GBC, SGB, N64, SMS, GG, SG1000, SEGACD, 32X, DC, PS, PSP, PCE, AMIGA, NDS, ARCADE, "
                     "NEOGEO, NGP, NGPC, WSC, WS, SUPA, A2600, LYNX, PKM, PICO8, PORTS (the theme's background is used)",
                     "warning: background.system at 720x480: no picture for: GBC, SGB, SNES, N64, MD,",
                     "warning: home.background.system: no picture for: GBC, GB, SGB, NES, N64, MD,"):
            self.assertIn(text, report)
        items = read_pack(os.path.join(out, "640x480.pack"))
        names = list(items)
        self.assertEqual(names[:3], ["values", "meta", "bg/systems"])
        t = bg_table(items["bg/systems"])
        pics = {n: names.index("bg/%d" % n) for n in range(1, t["npics"] + 1)}
        self.assertEqual(t["change"], 1)  # background.change = cut
        self.assertEqual(t["npics"], 7)  # gba, gba-home, nes-own, SNES.PNG, home/SNES, megadrive, settings
        e = t["entries"]
        self.assertEqual(list(e), ["GBA", "GB", "NES", "SNES", "MD", "_settings"])
        self.assertEqual(e["GBA"]["games"], e["GB"]["games"])  # one file, one picture
        self.assertNotEqual(e["GBA"]["home"], e["GBA"]["games"])
        self.assertEqual((e["GB"]["home"], e["NES"]["home"], e["MD"]["home"], e["_settings"]["games"]), (0, 0, 0, 0))
        self.assertTrue(e["SNES"]["home"] and e["SNES"]["games"] and e["_settings"]["home"])
        self.assertEqual(sorted(pics.values()), list(range(min(pics.values()), min(pics.values()) + len(pics))))  # together
        for n in pics:
            self.assertEqual(img_size(items["bg/%d" % n]), (640, 480))
        self.assertEqual(pixels(items["bg/%d" % e["NES"]["games"]])[0][0][0], 255)  # opaque
        self.assertIn("size 640x480: built, %d bytes, %d items, pictures %d KB decoded" % (
            os.path.getsize(os.path.join(out, "640x480.pack")), len(items), (6 * 640 * 480 + 24 * 24) * 4 // 1024), report)  # and the tile
        t720 = bg_table(read_pack(os.path.join(out, "720x480.pack"))["bg/systems"])
        self.assertEqual(list(t720["entries"]), ["GBA", "GB", "NES", "SNES", "_settings"])  # 720x480's own pattern: GBA only
        self.assertNotEqual(t720["entries"]["GBA"]["games"], t720["entries"]["GB"]["games"])
        with open(os.path.join(out, "stamp")) as fh:
            stamp = fh.read().splitlines()
        for line in ("art/bg/SNES.PNG", "- - art/bg/psx.png", "- - art/bg/missing.png", "- - art/bg/720x480/SNES.png", "art/bg/720x480/GBA.png"):
            self.assertTrue([s for s in stamp if s.endswith(line) and (line.startswith("- -") or not s.startswith("- -"))], line)
        self.assertFalse([s for s in stamp if s.endswith("art/bg/snes.png")])

    def test_bg_system_strict_and_readability(self):
        """--strict refuses systems a pattern found no picture for; a game list's picture is read whole with every text
        colour (a light picture under light text refuses the theme); the limits name the pack's 96 MB and the pictures
        held."""
        errors = os.path.join(self.tmp, "bg-strict-errors.txt")
        src = os.path.join(self.tmp, "bg-strict")
        os.makedirs(os.path.join(src, "art"))
        png(os.path.join(src, "art", "GBA.png"), 32, 24, lambda x, y: (20, 20, 30, 255))
        png(os.path.join(src, "art", "light.png"), 32, 24, lambda x, y: (235, 235, 235, 255))
        with open(os.path.join(src, "theme.txt"), "w") as fh:
            fh.write("format = 2\ntheme.author = PaperPlane tests\ntheme.licence = MIT\ncolour.background = 101418\n"
                     "colour.text = f0f2f4\nbackground.system = art/${system}.png\n")
        code, report, _err = convert(src, os.path.join(self.tmp, "bg-strict-out"), "--strict", "--errors", errors)
        self.assertEqual(code, 1, report)
        self.assertIn("refused: background.system: no picture for: GBC, GB, SGB,", report)
        with open(errors) as fh:
            self.assertEqual(fh.readline(), "reason: other\n")
        code, report, _err = convert(src, os.path.join(self.tmp, "bg-strict-out"))
        self.assertEqual(code, 0, report)  # without --strict, a warning
        with open(os.path.join(src, "theme.txt"), "a") as fh:
            fh.write("background.picture.NES = art/light.png\n")
        code, report, _err = convert(src, os.path.join(self.tmp, "bg-light-out"), "--errors", errors)
        self.assertEqual(code, 1, report)
        self.assertIn("refused: readability: text f0f2f4 on art/light.png at 640x480:", report)
        with open(errors) as fh:
            self.assertEqual(fh.readline(), "reason: contrast\n")
        limits = json.loads(subprocess.run([TOOL, "--limits", "json"], capture_output=True, text=True, env=ENV, check=True).stdout)
        self.assertEqual((limits["pack_bytes"], limits["background_pictures_held"], limits["background_pictures"]), (96 << 20, 5, 64))

    def test_picture(self):
        """--picture: a PNG fitted into a box as a PPIMGZ1 file (scripts/build_previews.py)."""
        d = os.path.join(self.tmp, "picture")
        pictures(d)
        out = os.path.join(d, "icon.ppz")
        r = subprocess.run([TOOL, "--picture", os.path.join(d, "art", "icon.png"), out, "40", "30", "200"], capture_output=True, env=ENV)
        self.assertEqual(r.returncode, 0, r.stderr)
        with open(out, "rb") as fh:
            b = fh.read()
        self.assertEqual(b[:8], b"PPIMGZ1\0")
        self.assertEqual(struct.unpack_from("<II", b, 8), (30, 30))
        got = sha(b)
        if UPDATE:
            self.seen["picture"] = got
        else:
            self.assertEqual(got, self.golden.get("picture"))


if __name__ == "__main__":
    unittest.main()
