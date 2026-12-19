#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""PaperPlane theme preview: a theme folder's main screens at each screen size, as the device draws them.

  python3 tools/theme_preview.py THEME_DIR [--size WxH ...] [--all-sizes] [--text normal|large|both] [--out DIR]
                                 [--watch]

It builds the menu's host build and the theme converter once (a C compiler and make; the Xcode Command Line Tools on
macOS, build-essential on Linux), converts the theme for each size as the device does (ppthemec, one size a run), then
runs the menu on a stand-in card (every system with made-up games and drawn box art) through a few scenes and writes
each frame as a PNG, with index.html: the converter's report on top (warnings first, then each size: built, or refused
with the hint the device shows), then a contact sheet, a row per scene and a column per size and text size. A refused
size shows the Settings screen with that hint. --watch looks at the folder's files once a second and runs again on a
change; an open index.html reloads itself.

Sizes: 640x480, 720x480, 720x540 and 720x720 (the devices'), Normal and Large text; --all-sizes adds 854x480, 960x720
and 1024x768; --size picks sizes (any WxH). Output: --out, default out/preview/<theme id>/. Exit status: 0 every size
built, 1 a size refused, 2 a usage or build error.

In the repository the host build is the layout tour's (tests/layout_tour.py, out/layout/h700/, with the sanitizers);
in the theme kit (scripts/make_theme_kit.py; its paperplane-theme-kit.json beside tools/) it is out/bin/, without
them, and the kit's data/ holds the cell fonts and the converter's strings. Python 3 standard library only; macOS and
Linux. The machinery is tests/tourlib.py's."""
import argparse
import concurrent.futures
import html
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tests"))
sys.dont_write_bytecode = True
import tourlib as tl  # noqa: E402  the card, the menu's runs and the frames

KIT_FILE = os.path.join(ROOT, "paperplane-theme-kit.json")  # written by scripts/make_theme_kit.py
KIT = os.path.isfile(KIT_FILE)
PLAT = "h700"  # the host build the sizes run on, as the layout tour's --check sizes
DEVICE_SIZES = ["640x480", "720x480", "720x540", "720x720"]
MORE_SIZES = ["854x480", "960x720", "1024x768"]
TEXTS = {"normal": "Normal", "large": "Large"}
STAMP_TIME = tl.FILE_TIME  # every file of the card's copy of the theme, so the converter's stamp matches it
# Made-up game names for the stand-in card, shared out over the systems.
GAMES = ["Star Courier", "Moss Kingdom", "Pocket Racers", "Lantern Keep", "Copper Comet", "Tidal Runner",
         "Paper Knights", "Orbit Garden", "Fox and Kettle", "Neon Harbour", "Quiet Forest", "Robo Picnic",
         "Sky Ferry", "Thunder Pond", "Velvet Dungeon", "Whistle Town", "Amber Drift", "Brass Owl", "Cinder Hill",
         "Dune Lights", "Echo Lane", "Frost Market", "Glass Canyon", "Harbor Hop"]
FOLDER = "Collection"  # a folder in the first system's list, with two games
COVER_SHAPES = [(240, 240), (260, 240), (200, 280), (320, 230), (240, 250), (280, 280)]


def say(*parts):
    print(*parts, flush=True)


# ---- building ----

def run(argv, **kw):
    try:
        return subprocess.run(argv, capture_output=True, text=True, **kw)
    except FileNotFoundError:
        raise SystemExit(f"{argv[0]} not found: install a C compiler and make (macOS: xcode-select --install; "
                         "Debian or Ubuntu: apt install build-essential)")


def kit_version():
    with open(KIT_FILE) as fh:
        return json.load(fh).get("version", "kit")


def ffmpeg_prefixes():
    """Where ffmpeg's libraries may be, for the media helper (box art): $FFMPEG_PREFIX, pkg-config's, Homebrew's, /usr."""
    out = [os.environ["FFMPEG_PREFIX"]] if os.environ.get("FFMPEG_PREFIX") else []
    r = subprocess.run(["pkg-config", "--variable=prefix", "libavformat"], capture_output=True, text=True) \
        if shutil.which("pkg-config") else None
    if r and r.returncode == 0 and r.stdout.strip():
        out.append(r.stdout.strip())
    return out + ["/opt/homebrew/opt/ffmpeg", "/usr/local/opt/ffmpeg", "/usr"]


def build():
    """The host menu, the media helper and the converter, made if missing or older than their sources. Returns the
    folder of the menu's binaries."""
    if not KIT:
        bindir = os.path.join(ROOT, "out", "layout", PLAT)
        tl.build(PLAT, bindir)  # the layout tour's build: make host media-host
        r = run(["make", "-s", "-C", ROOT, "themec"])
        if r.returncode:
            raise SystemExit(f"make themec failed:\n{r.stdout}{r.stderr}")
        return bindir
    bindir = os.path.join(ROOT, "out", "bin")
    common = ["make", "-s", "-C", ROOT, f"PLATFORM={PLAT}", f"HOSTOUT={bindir}", "SAN=", f"PP_VERSION={kit_version()}"]
    if not os.path.exists(os.path.join(bindir, "pp-menu-host")):
        say("Building the preview (first run)...")
    for target in ("host", "themec"):
        r = run(common + [target])
        if r.returncode:
            raise SystemExit(f"make {target} failed:\n{r.stdout}{r.stderr}")
    helper = os.path.join(bindir, "pp-media-host")
    if not os.path.exists(helper):
        for prefix in ffmpeg_prefixes():
            if run(common + ["media-host", f"FF_HOST={prefix}"]).returncode == 0:
                break
        else:
            say("Note: box art is not shown: ffmpeg's libraries were not found (macOS: brew install ffmpeg; Debian or "
                "Ubuntu: apt install libavformat-dev libswscale-dev libswresample-dev)")
    return bindir


def strings_file(out):
    """The converter's strings in every language (the device's themes/strings.txt): the kit's copy, or made from the
    catalogues in the repository."""
    if KIT:
        return os.path.join(ROOT, "data", "strings.txt")
    sys.path.insert(0, os.path.join(ROOT, "scripts"))
    import build_theme
    sys.path.pop(0)
    path = os.path.join(out, "strings.txt")
    text = build_theme.strings_text()
    if not os.path.exists(path) or open(path, encoding="utf-8").read() != text:
        tl.write(path, text)
    return path


# ---- the theme ----

def read_c(rel):
    with open(os.path.join(ROOT, rel), encoding="utf-8") as fh:
        return fh.read()


def refused_hints():
    """{reason word: the Theme row's hint}, from src/core/ui.c (TDIR_WHY_<WORD>)."""
    return {k.lower(): v for k, v in re.findall(r'\[TDIR_WHY_(\w+)\] = N_\("([^"]*)"\)', read_c("src/core/ui.c"))}


def builtin_ids():
    text = read_c("src/core/settings.h") + read_c("src/core/settings.c")
    ids = set(re.findall(r'#define PP_THEME_HANGAR_\w+ "([a-z0-9-]+)"', text))
    block = text[text.index("g_builtin[] = {"):]
    return ids | set(re.findall(r'\{ "([a-z0-9-]+)", ', block[:block.index("};")]))


def theme_id(src):
    """The folder's name as the device takes it; a stand-in id, with a warning, for a name the device skips."""
    name = os.path.basename(os.path.normpath(src))
    if re.fullmatch(r"[a-z0-9-]{1,32}", name) and name not in builtin_ids():
        return name, None
    return "preview-theme", (f"the folder's name {name!r} is not a theme id the device lists (a-z, 0-9 and -, at most "
                             "32 characters, not a built-in theme's)")


def theme_words(src, converter):
    """view.home, view.games and shelf.flip as the theme sets them (theme.txt outside size and shape sections), with
    the converter's defaults; and the theme's per-system game-list pictures named one by one."""
    defaults = {}
    r = subprocess.run([converter, "--keys", "json"], capture_output=True, text=True, env=tl.base_env())
    if r.returncode == 0:
        defaults = {k["key"]: k["default"] for k in json.loads(r.stdout)["keys"] if "default" in k}
    words = {k: str(defaults.get(k, d)) for k, d in (("view.home", "list@1"), ("view.games", "list-preview@1"),
                                                      ("shelf.flip", "off"))}
    own, pattern, section = set(), False, None
    try:
        with open(os.path.join(src, "theme.txt"), encoding="utf-8", errors="replace") as fh:
            lines = fh.read().splitlines()
    except OSError:
        lines = []
    for line in lines:
        line = line.strip()
        if line.startswith("["):
            section = line
            continue
        if "=" not in line or line.startswith("#"):
            continue
        key, value = (p.strip() for p in line.split("=", 1))
        if key.startswith("background.picture."):
            own.add(key.rsplit(".", 1)[1])
        pattern |= key == "background.system"
        if key in words and section in (None, "[theme]"):
            words[key] = value.split("#")[0].strip()
    return {"home": words["view.home"].split("@")[0], "games": words["view.games"].split("@")[0],
            "flip": words["shelf.flip"] in ("on", "default"), "own": own, "pattern": pattern}


def stage(src, out, tid):
    """A copy of the theme folder (source/<id>/ in the output folder) with every file dated STAMP_TIME, as the card's
    copy will be."""
    dst = os.path.join(out, "source", tid)
    shutil.rmtree(os.path.dirname(dst), ignore_errors=True)
    shutil.copytree(src, dst, ignore=shutil.ignore_patterns(".*", "errors.txt"))
    for d, _, files in os.walk(dst):
        for n in files:
            os.utime(os.path.join(d, n), (STAMP_TIME, STAMP_TIME))
    return dst


def convert(src, out, size, strings):
    """One size, as the menu runs the converter on the device. Returns {size, ok, lines, reason, status}."""
    build_dir = os.path.join(out, "build", size)
    errors = os.path.join(out, "build", size + ".errors.txt")
    shutil.rmtree(build_dir, ignore_errors=True)
    if os.path.exists(errors):
        os.remove(errors)
    os.makedirs(os.path.dirname(build_dir), exist_ok=True)
    argv = [tl.THEMEC, "--size", size, "--stamp", "--copy-texts", "--strings", strings, "--errors", errors, src, build_dir]
    r = subprocess.run(argv, capture_output=True, text=True, env=tl.base_env())
    lines = r.stdout.splitlines()
    status = next((ln.split(": ", 1)[1] for ln in lines if ln.startswith(f"size {size}: ")), None)
    reason = None
    if r.returncode == 1 and os.path.exists(errors):
        with open(errors, encoding="utf-8", errors="replace") as fh:
            first = fh.readline().strip()
        reason = first[len("reason: "):] if first.startswith("reason: ") else "other"
    elif r.returncode < 0:
        reason = "damaged"
    elif r.returncode != 0:
        reason = "other"
        lines += r.stderr.splitlines()
    return {"size": size, "ok": r.returncode == 0, "lines": lines, "reason": reason,
            "status": status or ("built" if r.returncode == 0 else "refused")}


def report(tid, name_warning, results, hints):
    """The report's lines: the warnings first (each once; one that only some sizes gave names them), then each
    size."""
    warnings, where = [name_warning] if name_warning else [], {}
    for res in results:
        for ln in res["lines"]:
            if ln.startswith("warning: "):
                if ln[9:] not in where:
                    warnings.append(ln[9:])
                where.setdefault(ln[9:], []).append(res["size"])
    if len(results) > 1:
        warnings = [w + (f" [{', '.join(where[w])}]" if w in where and len(where[w]) < len(results) else "")
                    for w in warnings]
    out = [f"Theme: {tid}"]
    out += ["Warnings:"] + [f"  {w}" for w in warnings] if warnings else ["Warnings: none"]
    out.append("Sizes:")
    for res in results:
        if res["ok"]:
            out.append(f"  {res['size']:<9} {res['status']}")
            continue
        out.append(f"  {res['size']:<9} refused: {hints.get(res['reason'], hints.get('other', ''))}")
        why = [ln[len("refused: "):] for ln in res["lines"] if ln.startswith("refused: ") and ln != "refused: no size could be built"]
        status = res["status"][len("refused: "):] if res["status"].startswith("refused: ") else None
        for ln in ([status] if status else []) + why:
            out.append(f"  {'':<9} {ln}")
    return out


# ---- the stand-in card and the scenes ----

class PreviewCard(tl.Card):
    def ra_cfg(self):
        return os.path.join(self.tmp, "no-retroarch.cfg")  # no RetroArch: Settings > Hotkeys is not shown


def fill_card(c, theme, helper):
    """Every system with made-up games and drawn box art (one game of each without), label scans for the first
    system's first two games, and a folder in the first system; the theme in its folder, and the converter's build of
    it where theme["build"] names one."""
    systems = list(c.systems)
    for i, system in enumerate(systems):
        ext = c.systems[system]
        names = [GAMES[(i * 3 + k) % len(GAMES)] for k in range(6 if i == 0 else 3)]
        c.games_in(system, *[n + "." + ext for n in names])
        for k, n in enumerate(names[:-1]):
            w, h = COVER_SHAPES[(i + k) % len(COVER_SHAPES)]
            tl.write(os.path.join(c.games, "Roms", system, "boxart", n + ".png"), tl.cover_png(w, h, i * 7 + k))
        if i == 0:
            for k in (0, 1):
                tl.write(os.path.join(c.games, "Roms", system, "labels", names[k] + ".png"), tl.label_png(600, 310, k + 3))
            c.games_in(system, *[f"{FOLDER}/{GAMES[-1 - k]}.{ext}" for k in (0, 1)])
    shutil.copytree(theme["source"], os.path.join(c.games, "PaperPlane", "themes", theme["id"]))
    if theme.get("build"):
        shutil.copytree(theme["build"], os.path.join(c.games, "PaperPlane", "Cache", "Themes", theme["id"]))
    c.env.update(PP_THEMEC=tl.THEMEC, PP_THEME_STRINGS=theme["strings"])
    if not helper:  # no box art: the Shelf's carts show their default labels at once rather than wait for covers
        c.env["PP_MEDIA_HELPER"] = os.path.join(c.tmp, "no-media-helper")
        c.env["PP_COVERS_HOLD"] = "1"


def scenes(theme, systems, helper):
    """[(row, scene name, snap, fn)] for a size the theme built at, in the contact sheet's order."""
    home = theme["home"]
    nxt, settings = {"list": ("DOWN", "UP"), "grid": ("RIGHT", "UP")}.get(home, ("RIGHT", "LEFT"))
    back = {"UP": "DOWN", "LEFT": "RIGHT"}[settings]
    first = systems[0]
    middle = len(systems) // 2
    shelf = theme["games"] == "shelf"
    tid = theme["id"]

    def card(c, extra=""):
        fill_card(c, theme, helper)
        c.settings(f"theme={tid}\n" + extra)

    def open_list():
        return "press A\nwait\nwaitshelf\nwaittheme\n"

    def first_game():
        # From the folder (first in the list) to the first game: the Shelf's covers beside the folder, List + preview's
        # box art in.
        return "press RIGHT\nwaitshelf\n" if shelf else "press DOWN\n" + ("waitart\n" if helper else "")

    def home_fn(c):
        card(c)
        return (tl.THEME_OPEN + "snap first\n" + f"press {settings}\nwaittheme\nsnap settings\npress {back}\nwaittheme\n" +
                f"press {nxt}\nwaittheme\n" * middle + "snap middle\nquit\n")

    def move_fn(c):
        card(c)
        c.env["PP_ABN_FREEZE"] = "0.5"  # src/core/ui.c ab_t: the move held half way (eased)
        return tl.THEME_OPEN + f"press {nxt}\nsnap half\nquit\n"

    def games_fn(c):
        card(c, "game_list=shelf\n")
        return tl.THEME_OPEN + open_list() + first_game() + "snap list\nquit\n"

    def flip_fn(c):
        card(c, "game_list=flip\n")
        return tl.THEME_OPEN + open_list() + first_game() + "snap list\nquit\n"

    def plain_fn(c):
        card(c)
        return tl.THEME_OPEN + f"press {nxt}\nwaittheme\n" * systems.index(theme["plain"]) + open_list() + first_game() + \
            "snap list\nquit\n"

    def appearance_fn(c):
        card(c)
        return tl.THEME_OPEN + "press START\n" + c.to_row("theme") + "waittheme\nsnap theme-row\nquit\n"

    out = [("Home", "home", "first", home_fn), (f"Home, {systems[middle]}", "home", "middle", home_fn)]
    if home in ("row", "artwork"):
        out.append(("Home, moving", "move", "half", move_fn))
    out.append(("Home, Settings selected", "home", "settings", home_fn))
    out.append((f"Game list, {first}", "games", "list", games_fn))
    if shelf and theme["flip"]:
        out.append((f"Flip, {first}", "flip", "list", flip_fn))
    if theme.get("plain"):
        out.append((f"Game list, {theme['plain']} (no picture of its own)", "plain", "list", plain_fn))
    out.append(("Settings > Appearance", "appearance", "theme-row", appearance_fn))
    return out


def refused_scene(theme, helper):
    """The Theme row on Hangar - List after the theme is chosen and refused: the hint the device shows."""
    def fn(c):
        fill_card(c, theme, helper)
        c.settings("theme=hangar-list\n")
        return (tl.OPEN + c.settings_row("theme") + f"press LEFT\nwaitlog theme_hint_host hint=refused id={theme['id']}\n"
                "snap hint\nquit\n")
    return ("Refused", "refused", "hint", fn)


def plain_system(theme, results, systems):
    """A system whose game lists have no picture of their own, other than the first: from the converter's warnings when
    the theme has background.system (one every size's warning names, else one the first names), else the first system
    it names no background.picture.<SYSTEM> for; None when the theme has no per-system game-list pictures."""
    if theme["pattern"]:
        lists = []
        for res in results:
            for ln in res["lines"]:
                m = re.match(r"warning: background\.system: no picture for: (.*) \(", ln)
                if m:
                    lists.append({s.strip() for s in m.group(1).split(",")})
        if not lists:
            return None
        common = set.intersection(*lists)
        return next((s for s in systems[1:] if s in common), None) or next((s for s in systems[1:] if s in lists[0]), None)
    if theme["own"]:
        return next((s for s in systems[1:] if s not in theme["own"]), None)
    return None


# ---- one run ----

def column_name(size, text):
    return f"{size}-{text}"


def run_once(args, bindir, helper, out, strings):
    """Converts the theme for every size, runs the scenes and writes the contact sheet. Returns the exit status."""
    src = os.path.abspath(args.theme)
    tid, name_warning = theme_id(src)
    hints = refused_hints()
    staged = stage(src, out, tid)
    with concurrent.futures.ThreadPoolExecutor(max_workers=min(len(args.sizes), args.jobs)) as ex:
        results = list(ex.map(lambda z: convert(staged, out, z, strings), args.sizes))
    theme = dict(theme_words(staged, tl.THEMEC), id=tid, source=staged, strings=strings)
    lines = report(tid, name_warning, results, hints)
    for ln in lines:
        say(ln)
    systems = list(tl.SYSTEMS_H700)
    theme["plain"] = plain_system(theme, results, systems)
    rows, cells, errors = [], {}, []
    frames_dir = tempfile.mkdtemp(prefix="pp-preview-frames-")
    shots = os.path.join(out, "shots.new")
    shutil.rmtree(shots, ignore_errors=True)
    os.makedirs(shots)
    try:
        for res in results:
            for text in args.texts:
                tl.set_size(PLAT, res["size"], text)
                col = column_name(res["size"], text)
                if res["ok"]:
                    todo = scenes(dict(theme, build=os.path.join(out, "build", res["size"])), systems, helper)
                else:
                    todo = [refused_scene(theme, helper)]
                for row, *_ in todo:
                    if row not in rows:
                        rows.append(row)
                byscene = {}
                for row, name, snap, fn in todo:
                    byscene.setdefault(name, (fn, []))[1].append((row, snap))
                with concurrent.futures.ThreadPoolExecutor(max_workers=args.jobs) as ex:
                    futs = [ex.submit(tl.run_scene, PLAT, name, fn, bindir, frames_dir, card=PreviewCard, timeout=90)
                            for name, (fn, _) in byscene.items()]
                    for f in concurrent.futures.as_completed(futs):
                        name, got, _, err = f.result()
                        if err:
                            errors.append(f"{col} {name}: {err}")
                        for row, snap in byscene[name][1]:
                            fb = got.get(f"{name}.{snap}")
                            if fb:
                                png = f"{name}.{snap}.{col}.png"
                                w, h = (int(v) for v in res["size"].split("x"))
                                tl.write_png(os.path.join(shots, png), tl.load_fb(fb), w, h)
                                cells[(row, col)] = png
    finally:
        shutil.rmtree(frames_dir, ignore_errors=True)
    for e in errors:
        say("Error:", e)
    old = os.path.join(out, "shots.old")
    shutil.rmtree(old, ignore_errors=True)
    if os.path.isdir(os.path.join(out, "shots")):
        os.rename(os.path.join(out, "shots"), old)
    os.rename(shots, os.path.join(out, "shots"))
    shutil.rmtree(old, ignore_errors=True)
    columns = [(res["size"], text, res["ok"]) for res in results for text in args.texts]
    write_sheet(out, tid, lines + [f"Error: {e}" for e in errors], rows, columns, cells)
    tl.write(os.path.join(out, "report.txt"), "\n".join(lines) + "\n")
    say(f"Contact sheet: {os.path.join(out, 'index.html')}")
    if errors:
        return 2
    return 0 if all(res["ok"] for res in results) else 1


# ---- the contact sheet ----

SHEET_STYLE = """body{background:#202124;color:#e8eaed;font:14px/1.4 -apple-system,system-ui,sans-serif;margin:24px}
h1{font-size:20px;margin:0 0 12px}pre{background:#2b2c30;padding:12px 16px;border-radius:6px;overflow-x:auto;
font:13px/1.45 ui-monospace,Menlo,monospace}table{border-collapse:collapse;margin-top:16px}
th{font-weight:600;text-align:left;padding:6px 8px;white-space:nowrap;vertical-align:top}
td{padding:6px 8px;vertical-align:top}td img{display:block;width:240px;height:auto;image-rendering:auto}
.refused{color:#f28b82}.none{color:#80868b}"""
# Reloads the page when version.js names another run (a script, not a request: works from a file:// page).
SHEET_RELOAD = """<script>var ppPreviewRun=%d;function ppPreviewGen(n){if(n!==ppPreviewRun)location.reload()}
setInterval(function(){var s=document.createElement('script');s.src='version.js?'+Date.now();
s.onload=s.onerror=function(){s.remove()};document.head.appendChild(s)},1000)</script>"""


def write_sheet(out, tid, lines, rows, columns, cells):
    run_id = int(time.time() * 1000) % 2_000_000_000
    head = "".join(f"<th>{html.escape(size)}<br>{TEXTS[text]}" +
                   ("" if ok else ' <span class="refused">refused</span>') + "</th>" for size, text, ok in columns)
    body = []
    for row in rows:
        tds = []
        for size, text, _ in columns:
            png = cells.get((row, column_name(size, text)))
            tds.append(f'<td><a href="shots/{png}?{run_id}"><img src="shots/{png}?{run_id}" alt=""></a></td>' if png
                       else '<td class="none">-</td>')
        body.append(f"<tr><th>{html.escape(row)}</th>{''.join(tds)}</tr>")
    report_html = "\n".join(f'<span class="refused">{html.escape(ln)}</span>' if " refused: " in ln or ln.startswith("Error")
                            else html.escape(ln) for ln in lines)
    page = (f"<!doctype html><meta charset=utf-8><title>Theme preview: {html.escape(tid)}</title>"
            f"<style>{SHEET_STYLE}</style>{SHEET_RELOAD % run_id}\n<h1>Theme preview: {html.escape(tid)}</h1>\n"
            f"<pre>{report_html}</pre>\n<table><tr><th></th>{head}</tr>\n" + "\n".join(body) + "\n</table>\n")
    tl.write(os.path.join(out, "index.html"), page)
    tl.write(os.path.join(out, "version.js"), f"ppPreviewGen({run_id})\n")


# ---- watching ----

def snapshot(src):
    """Every file of the folder (not hidden ones, not errors.txt) with its size and time."""
    out = {}
    for d, dirs, files in os.walk(src):
        dirs[:] = sorted(n for n in dirs if not n.startswith("."))
        for n in files:
            if n.startswith(".") or n == "errors.txt":
                continue
            p = os.path.join(d, n)
            try:
                st = os.stat(p)
            except OSError:
                continue
            out[os.path.relpath(p, src)] = (st.st_size, st.st_mtime_ns)
    return out


def main():
    ap = argparse.ArgumentParser(description="PaperPlane theme preview: a theme folder's main screens at each screen size.")
    ap.add_argument("theme", metavar="THEME_DIR", help="the theme's folder (its theme.txt, art/, fonts/)")
    ap.add_argument("--size", action="append", metavar="WxH", help="a screen size (repeatable; default the devices' four)")
    ap.add_argument("--all-sizes", action="store_true", help="also 854x480, 960x720 and 1024x768")
    ap.add_argument("--text", choices=("normal", "large", "both"), default="both", help="Settings > Text size (default both)")
    ap.add_argument("--out", help="the output folder (default out/preview/<theme id>/)")
    ap.add_argument("--watch", action="store_true", help="run again when a file of the theme changes (once a second)")
    ap.add_argument("--jobs", type=int, default=max(2, min(8, os.cpu_count() or 2)), help=argparse.SUPPRESS)
    args = ap.parse_args()
    if not os.path.isfile(os.path.join(args.theme, "theme.txt")):
        ap.error(f"no theme.txt in {args.theme}")
    sizes = list(args.size or DEVICE_SIZES) + (MORE_SIZES if args.all_sizes else [])
    args.sizes = []
    for z in sizes:
        m = re.fullmatch(r"(\d+)x(\d+)", z.lower())
        if not m or not (160 <= int(m.group(1)) <= 4096 and 120 <= int(m.group(2)) <= 4096):
            ap.error(f"--size: WxH, as 640x480 (not {z!r})")
        z = f"{int(m.group(1))}x{int(m.group(2))}"
        if z not in args.sizes:
            args.sizes.append(z)
    args.texts = ["normal", "large"] if args.text == "both" else [args.text]
    tid, _ = theme_id(os.path.abspath(args.theme))
    out = os.path.abspath(args.out or os.path.join(ROOT, "out", "preview", tid))
    os.makedirs(out, exist_ok=True)
    if KIT:  # the kit's data; no built-in themes' packs
        tl.FONT_DIR = os.path.join(ROOT, "data", "fonts")
        tl.THEMES_DIR = os.path.join(out, "no-built-in-themes")
        tl.CJK_FONT = os.path.join(out, "no-cjk-font")
    bindir = build()
    helper = os.path.exists(os.path.join(bindir, "pp-media-host"))
    strings = strings_file(out)
    seen = snapshot(args.theme)  # before the run: a change made while it runs, or right after, starts the next
    rc = run_once(args, bindir, helper, out, strings)
    if not args.watch:
        return rc
    say("Watching for changes (Ctrl-C to stop)...")
    try:
        while True:
            time.sleep(1)  # the watch's period: the folder is looked at once a second
            now = snapshot(args.theme)
            if now == seen:
                continue
            changed = sorted(k for k in set(now) | set(seen) if now.get(k) != seen.get(k))
            say(f"Changed: {', '.join(changed[:5])}{' ...' if len(changed) > 5 else ''}")
            seen = now
            if not os.path.isfile(os.path.join(args.theme, "theme.txt")):
                say("No theme.txt: waiting")
                continue
            run_once(args, bindir, helper, out, strings)
    except KeyboardInterrupt:
        return rc


if __name__ == "__main__":
    sys.exit(main())
