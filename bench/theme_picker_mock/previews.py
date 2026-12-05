#!/usr/bin/env python3
"""The first-boot theme picker's previews, for the mock-ups: the home screen in each built-in theme, drawn by the
menu's host build (tests/layout_tour.py's Card and run_scene) at each screen size, with made-up sample content
(every system with stand-in games, Game Boy Advance with 24; no box art). Writes OUT/<WxH>/<theme>.rgb (the panel's
view, 8-bit RGB, rows top to bottom) and a PNG of each.

  python3 -I bench/theme_picker_mock/previews.py OUT

Sizes: 720x480 (RG SP, RG34XX), 640x480 (RG40XXH; the R36S is the same size), 720x540 (A10 Mini V4) and 1280x720 at
text step 3 (the TV's: Art Book Next has no pack at that size and shows Hangar - List there)."""
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.join(ROOT, "tests"))
import layout_tour as lt  # noqa: E402

THEMES = {"art-book-next": "theme=art-book-next\n", "hangar-grid": "theme=hangar-grid\n",
          "hangar-list": "theme=hangar-list\n"}
# size: (platform build, text step or None for the device's base step)
SIZES = {"720x480": ("h700", None), "640x480": ("h700", None), "720x540": ("rk3326", None), "1280x720": ("h700", 3)}


def sample(c, theme, step):
    for s, ext in c.systems.items():
        c.games_in(s, "Game." + ext)
    c.games_in("GBA", *("Game%02d.gba" % i for i in range(2, 25)))
    c.settings(THEMES[theme])
    if step:
        path = os.path.join(c.tmp, "device-facts")
        lt.write(path, f"PP_TEXT_SIZE='{step}'\n")
        c.env["PP_DEVICE_FACTS"] = path
    wait = lt.THEME_OPEN if theme == "art-book-next" and not step else lt.OPEN
    return wait + "snap home\nquit\n"


def main():
    out = os.path.abspath(sys.argv[1])
    built = set()
    for size, (plat, step) in SIZES.items():
        w, h = (int(v) for v in size.split("x"))
        mk, _, _, rot = lt.PLATFORMS[plat]
        lt.PLATFORMS[plat] = (mk, w, h, rot)
        lt.FAKE_SIZE = size
        bindir = lt.bin_dir(plat)
        if plat not in built:
            lt.build(plat, bindir)
            built.add(plat)
        d = os.path.join(out, size)
        os.makedirs(d, exist_ok=True)
        for theme in THEMES:
            name = "preview-" + theme
            lt.SCENES[:] = [s for s in lt.SCENES if s[0] != name]
            lt.SCENES.append((name, lambda c, t=theme: sample(c, t, step), None, 60))
            _, got, _, err = lt.run_scene(plat, name, lambda c, t=theme: sample(c, t, step), bindir, d)
            if err:
                raise SystemExit(f"{size} {theme}: {err}")
            fb = got[f"{name}.home"]
            data = lt.to_panel(lt.load_fb(fb), rot)
            os.remove(fb)
            rgb = bytearray(w * h * 3)
            rgb[0::3], rgb[1::3], rgb[2::3] = data[2::4], data[1::4], data[0::4]
            with open(os.path.join(d, theme + ".rgb"), "wb") as fh:
                fh.write(rgb)
            lt.write_png(os.path.join(d, theme + ".png"), data, w, h)
            print(size, theme)


if __name__ == "__main__":
    main()
