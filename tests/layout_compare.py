#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""What a change does to the screens, by area: every scene of the layout tour (tests/layout_tour.py) drawn twice on this
computer and compared in three areas, the title bar, the body and the footer.

  python3 -I tests/layout_compare.py --old DIR all          # this tree against DIR, a checkout of the revision before
                                                            # the change with its own out/ prepared (make lang,
                                                            # scripts/build_theme.py, ...); each draws its own scenes
  python3 -I tests/layout_compare.py --old DIR sizes --part 2/6
  python3 -I tests/layout_compare.py --old DIR all --write  # and the changed frames' new references
  python3 -I tests/layout_compare.py --controls all         # this tree, Show menu controls On against Off

WHAT: rk3326, h700, r36s, all (the three), sizes, fonts or cross (layout_tour.py's combinations).

--old: a frame may differ only as tests/layout_ref/changes.txt says, one line a kind of change:
    <frame pattern>  <areas: title,body,foot, or new, or gone>
A pixel anywhere else fails, with pictures of both in out/layout/compare/pictures/. --write then replaces the
references of the frames that changed, and only theirs: a frame drawn the same keeps its line.
--controls: with Off, a screen with a footer (a theme's home and lists) is the same but for the footer's hints. One
without (Settings, Hangar) is the same screen as with On on a panel higher by the footer, which is drawn too, its footer
left out; a message lies over its last rows as in the footer. Recent games, the game search, Input test, Update and Files
are the same whole. Nothing stored: it holds at every size, text size and font.

Rows are compared by checksum and no frame is kept. Run with python3 -I."""
import argparse
import fnmatch
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
CHANGES = os.path.join(HERE, "layout_ref", "changes.txt")
PICTURES = os.path.join(ROOT, "out", "layout", "compare", "pictures")
AREAS = ("title", "body", "foot")
# --controls: the frames of Recent games (a "-" first: not these, the screens around it), of the game search, of Input
# test, whose hint is its only way out, of Update and Files (but the frames that list settings.txt, a line longer), and of
# the screensaver: the same whole with Off.
SAME_WHOLE = ("switcher*", "*.recent", "input-test.*", "screensaver.clip", "-*closed", "-switcher.f-with-volume", "-switcher-off.*",
              "-switcher-game-list.list", "-switcher-game-list.back", "-switcher-themes.*-back", "-input-test.row", "-input-test.b-held", "-input-test.after",
              "files-*", "*-files.*", "*-screens.files", "update*", "*-net.update", "-files-*.row", "-files-*.settings", "-files-*.systems",
              "-files-browse.paperplane", "-files-info.paperplane-file", "-update*.row", "-update.back", "-update-notice*",
              "search*", "-search-button.*")
# One line of the body may differ: the setting's own row, settings.txt's size in Files, a theme's hints over its picture,
# the screen's size in About.
ONE_LINE = ("accents.*", "*.about*", "*.appearance*", "cart-flip.settings", "settings-lists.*-taken", "settings-locked.audio-*",
            "settings-locked.video-*", "settings-themes*", "settings-values.*", "settings-wifi.*", "theme-*", "*-settings.*",
            "files-browse.paperplane", "files-info.paperplane-file", "artbook*", "bg-system-art*", "kit-starter.*", "first-boot.home",
            "switcher-themes.artbook-back", "games-card-question-artbook.*")
# Screens a theme draws, whose hint line may start above the menu's footer: the rows just above it may differ too.
THEME_HINTS = ("bg-system-*", "cart*", "pixel*", "kit-*")
# Not judged: the scene that changes the setting itself, whose references say what each screen is.
OWN = ("settings-no-controls.*",)
# Without a footer, with pictures made for the panel's own size (a theme's background, the theme picker's): not as on a
# higher panel. Their title bar is the same as with On.
OWN_SIZE = ("artbook-*", "cart-*", "pixel-*", "theme-*", "focus-mode-themed.*", "first-boot*.*", "settings-themes.*",
            "settings-values.theme-*")
# At Large its box is as high as the room, and Pixel's border round it, 2 lines, lies over the title bar's last ones.
OVER_TITLE = ("pixel-files.actions",)


def draw(argv):
    """The worker: one tree's scenes at one combination, {frame: {sha, rows, title, foot}} as JSON."""
    tree, plat, size, text, font, controls, only, jobs, out = json.loads(argv)
    sys.path.insert(0, os.path.join(tree, "tests"))
    import layout_tour as lt
    tl = lt.tl
    if size:
        lt.set_size(plat, size, text)
    tl.FONT = font
    tl.MENU_CONTROLS = controls
    _, w, _, rot = lt.PLATFORMS[plat]
    run, digests = lt.run_scene, {}

    def run_scene(p, name, fn, bindir, outdir):
        logs = {}
        name, got, secs, err = run(p, name, fn, bindir, outdir, logs)
        areas = {m[1]: (int(m[2]), int(m[3])) for m in re.finditer(r"snap_host name=(\S+) title=(\d+) foot=(\d+)", logs.get(name, ""))}
        for frame, path in got.items():
            data = lt.load_fb(path)
            px = lt.to_panel(data, rot)
            title, foot = areas.get(frame.split(".", 1)[1], (0, 0))
            digests[frame] = {"sha": tl.sha(path), "title": title, "foot": foot,
                              "rows": [zlib.crc32(px[y:y + w * 4]) for y in range(0, len(px), w * 4)]}
            os.unlink(path)
        return name, got, secs, err
    lt.run_scene = run_scene
    bindir = lt.bin_dir(plat)
    tl.build(plat, bindir)  # the references' own build: another's pixels may differ
    tmp = tempfile.mkdtemp(prefix="pp-compare-")
    try:
        _, _, errors = lt.tour(plat, tmp, bindir, jobs, only)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    with open(out, "w") as fh:
        json.dump({"frames": digests, "errors": sorted(errors)}, fh)


def digest(tree, c, controls, only, jobs):
    fd, out = tempfile.mkstemp(suffix=".json")
    os.close(fd)
    try:
        arg = json.dumps([tree, c["plat"], c["size"], c["text"], c["font"], controls, only or c["scenes"], jobs, out])
        if subprocess.run([sys.executable, "-I", os.path.abspath(__file__), "--draw", arg]).returncode:
            raise SystemExit(f"{tree}: the scenes were not drawn")
        with open(out) as fh:
            return json.load(fh)
    finally:
        os.unlink(out)


def matches(frame, patterns):
    return (any(fnmatch.fnmatch(frame, p) for p in patterns if p[0] != "-") and
            not any(fnmatch.fnmatch(frame, p[1:]) for p in patterns if p[0] == "-"))


def one_line(old, new):
    """The body differs in no more than one line, the box a theme draws behind it included: rows less than two footers apart."""
    ys = [y for y, (a, b) in enumerate(zip(old["rows"], new["rows"])) if a != b and new["title"] <= y < new["foot"]]
    return not ys or ys[-1] - ys[0] < 2 * (len(old["rows"]) - old["foot"])


def by_the_footer(old, new):
    """The body differs in no row further above the footer than the footer is high."""
    ys = [y for y, (a, b) in enumerate(zip(old["rows"], new["rows"])) if a != b and new["title"] <= y < new["foot"]]
    return not ys or ys[0] >= 2 * new["foot"] - len(new["rows"])


def areas_differ(old, new):
    """The areas in which two frames differ, by the new one's layout."""
    return {"title" if y < new["title"] else "foot" if y >= new["foot"] else "body"
            for y, (a, b) in enumerate(zip(old["rows"], new["rows"])) if a != b}


def read_changes():
    out = []
    with open(CHANGES) as fh:
        for line in fh:
            if line.strip() and not line.startswith("#"):
                pattern, areas = line.split()
                out.append((pattern, set(areas.split(","))))
    return out


def judge_change(old, new, changes, used):
    """({frame: areas} that differ, [(frame, areas)] not allowed)."""
    differ, bad = {}, []
    for f in sorted(set(old) | set(new)):
        areas = {"new"} if f not in old else {"gone"} if f not in new else areas_differ(old[f], new[f])
        if not areas:
            continue
        differ[f] = areas
        allowed = set()
        for i, (pattern, may) in enumerate(changes):
            if fnmatch.fnmatch(f, pattern):
                allowed |= may
                used.add(i)
        if areas - allowed:
            bad.append((f, areas - allowed))
    return differ, bad


def footless(on, off):
    """{frame: its footer's height with On} of the frames that have none with Off."""
    return {f: len(on[f]["rows"]) - on[f]["foot"] for f in set(on) & set(off)
            if off[f]["foot"] == len(off[f]["rows"]) > on[f]["foot"] and not matches(f, SAME_WHOLE + OWN)}


def judge_controls(on, off, higher):
    """higher: footless()'s frames with On, on a panel higher by their footer."""
    bad = [(f, {"gone" if f in on else "new"}) for f in sorted(set(on) ^ set(off))]
    none = footless(on, off)
    for f in sorted(set(on) & set(off)):
        a, b = on[f], off[f]
        if matches(f, OWN):
            continue
        if f in none and matches(f, OWN_SIZE):
            areas, allowed = areas_differ(a, dict(b, foot=a["foot"])), {"body", "foot"}
            if matches(f, OVER_TITLE) and a["rows"][:a["title"] - 2] == b["rows"][:a["title"] - 2]:
                allowed.add("title")
            if "foot" not in areas and not f.endswith("-ask"):  # its hints are still there; a question has none
                bad.append((f, {"foot"}))
        elif f in none:
            message = none[f] if a["rows"][a["foot"]:] == b["rows"][a["foot"]:] else 0  # over the last rows
            a = higher.get(f, a)
            b = dict(b, foot=len(b["rows"]) - message)
            areas = areas_differ(a, b)
            allowed = {"foot"} if message else set()
            if matches(f, ONE_LINE) and one_line(a, b):
                allowed.add("body")
        else:
            areas = areas_differ(a, b)
            allowed = set() if matches(f, SAME_WHOLE) else {"foot"}
            if allowed and ((matches(f, ONE_LINE) and one_line(a, b)) or (matches(f, THEME_HINTS) and by_the_footer(a, b))):
                allowed.add("body")
        if areas - allowed:
            bad.append((f, areas - allowed))
    return bad


def write_references(c, old, new, differ):
    """The manifest's lines of the frames that differ. Returns those whose old line this computer does not draw either."""
    import layout_tour as lt
    path, prefix = os.path.join(HERE, "layout_ref", c["manifest"] + ".sha256"), c["prefix"]
    with open(path) as fh:
        head = fh.readline()
    want = lt.read_font_manifest(path)
    elsewhere = []
    for f in differ:
        name = prefix + f
        if f in old and want.get(name) != old[f]["sha"]:
            elsewhere.append(name)
        if f in new:
            want[name] = new[f]["sha"]
        else:
            want.pop(name, None)
    if differ:
        with open(path, "w") as fh:
            fh.write(head + "".join(f"{want[n]}  {n}\n" for n in sorted(want)))
    return elsewhere


def pictures(trees, c, frames, jobs):
    """Both trees' pictures of the frames, <frame>.old.png and .new.png (or .on and .off)."""
    scenes = ",".join(sorted({f.split(".", 1)[0] for f in frames})[:20])
    where = os.path.join(PICTURES, "-".join(str(v) for v in (c["plat"], c["size"], c["text"], c["font"]) if v))
    shutil.rmtree(where, ignore_errors=True)
    for tag, tree in trees:
        argv = [sys.executable, "-I", os.path.join(tree, "tests", "layout_tour.py"), "--tour", c["plat"], "--only", scenes, "--png",
                "--jobs", str(jobs), "--out", os.path.join(where, tag)]
        argv += ["--size", c["size"], "--text", c["text"]] if c["size"] else []
        argv += ["--font", c["font"]] if c["font"] else []
        subprocess.run(argv, stdout=subprocess.DEVNULL)
    print(f"  pictures in {where}")


def combos(what, args):
    import layout_tour as lt

    def one(plat, size=None, text="normal", font=None, manifest=None, prefix="", scenes=None):
        return dict(plat=plat, size=size, text=text, font=font, manifest=manifest or plat, prefix=prefix, scenes=scenes)
    if what in ("all", *lt.PLATFORMS):
        every = [one(p) for p in lt.PLATFORMS if what in ("all", p)]
    elif what == "sizes":
        every = [one("h700", z, t, manifest=f"h700-{z}-{t}") for z, t in lt.SIZE_COMBOS]
    else:
        every = [one("h700", z, t, f, f"h700-font-{f}", f"{z}-{t}/", None if (z, t) == lt.FONT_ALL_AT else lt.FONT_SCENES)
                 for f, z, t in lt.font_combos(lt.CELL_FONTS, what == "cross")]
    every = [c for c in every if args.size in (None, c["size"]) and args.text in (None, c["text"]) and args.font in (None, c["font"])]
    if args.part:
        k, n = (int(v) for v in args.part.split("/"))
        every = every[k - 1::n]
    return every


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("what", nargs="?", choices=("all", "rk3326", "h700", "r36s", "sizes", "fonts", "cross"))
    g = ap.add_mutually_exclusive_group(required=True)
    g.add_argument("--old", metavar="DIR", help="the tree before the change, prepared")
    g.add_argument("--controls", action="store_true", help="this tree, Show menu controls On against Off")
    g.add_argument("--draw", help=argparse.SUPPRESS)
    ap.add_argument("--write", action="store_true", help="--old: the changed frames' references, when every change is allowed")
    ap.add_argument("--list", action="store_true", help="--old: every frame that differs, with its areas")
    ap.add_argument("--only", type=lambda s: s.split(","), help="scenes, comma-separated")
    ap.add_argument("--part", metavar="K/N")
    ap.add_argument("--size")
    ap.add_argument("--text", choices=("normal", "large"))
    ap.add_argument("--font")
    ap.add_argument("--jobs", type=int, default=max(4, min(16, os.cpu_count() or 4)))
    args = ap.parse_args()
    if args.draw:
        draw(args.draw)
        return 0
    if not args.what:
        ap.error("what to compare: all, sizes, fonts, cross or a platform")
    sys.path.insert(0, HERE)
    import layout_tour as lt
    changes, used, rc = (read_changes() if args.old else []), set(), 0
    for c in combos(args.what, args):
        name = " ".join(str(v) for v in (c["plat"], c["size"], c["size"] and c["text"], c["font"]) if v)
        first = digest(os.path.abspath(args.old), c, True, args.only, args.jobs) if args.old else digest(ROOT, c, True, args.only, args.jobs)
        second = digest(ROOT, c, not args.controls, args.only, args.jobs)
        a, b = first["frames"], second["frames"]
        errors = first["errors"] + second["errors"]
        if args.controls:
            none, higher = footless(a, b), {}
            w, h = (int(v) for v in c["size"].split("x")) if c["size"] else lt.PLATFORMS[c["plat"]][1:3]
            for foot in sorted(set(none.values())):  # Settings may be drawn a text step smaller: a lower footer
                frames = {f for f, n in none.items() if n == foot}
                third = digest(ROOT, dict(c, size=f"{w}x{h + foot}"), True, sorted({f.split(".", 1)[0] for f in frames}), args.jobs)
                higher.update((f, v) for f, v in third["frames"].items() if f in frames)
                errors += third["errors"]
        if args.old:
            differ, bad = judge_change(a, b, changes, used)
            print(f"{name}: {len(b)} frames, {len(set(a) & set(b)) - sum(f in a and f in b for f in differ)} the same, "
                  f"{len(differ) - len(bad)} changed as declared, {len(bad)} not declared", flush=True)
            if args.list:
                for f, areas in differ.items():
                    print(f"    {f} {','.join(sorted(areas))}")
        else:
            bad = judge_controls(a, b, higher)
            hidden = sum(bool(areas_differ(a[f], b[f])) for f in set(a) & set(b))
            print(f"{name}: {len(b)} frames, {hidden} without their hints, {len(none)} of them without a footer, {len(bad)} wrong",
                  flush=True)
        for f, areas in bad:
            print(f"  {'wrong' if args.controls else 'not declared'}: {f} ({', '.join(sorted(areas))})")
        for e in errors:
            print("  ERROR", e)
        if bad and args.old:
            pictures((("old", os.path.abspath(args.old)), ("new", ROOT)), c, [f for f, _ in bad], args.jobs)
        if bad or errors:
            rc = 1
        elif args.old and args.write:
            elsewhere = write_references(c, a, b, differ)
            print(f"  {len(differ)} references written" + (f"; this computer did not draw the old ones of {', '.join(elsewhere)}"
                                                           if elsewhere else ""))
    if args.old and args.what == "all" and not args.only:
        for i, (pattern, _) in enumerate(changes):
            if i not in used:
                print(f"changes.txt: {pattern} changed nothing")
    return rc


if __name__ == "__main__":
    sys.exit(main())
