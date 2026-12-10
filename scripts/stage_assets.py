#!/usr/bin/env python3
"""out/assets: the parts of the pinned libretro retroarch-assets that the shipping RetroArch uses,
for /frontend/paperplane/assets (RetroArch's assets_directory). RGUI needs none; the on-screen
widgets (notifications, volume, screenshots, RetroAchievements pop-ups) load Ozone's two fonts,
the XMB monochrome icons named in gfx_widgets.c and gfx/widgets/, and the fallback fonts for
some languages (RetroArch 1.22.2). Ozone and XMB themselves are not built.
With the licence texts and notes that come with them (THIRD_PARTY.md lists the licences). Not the
sounds: their licence (CC BY-NC 3.0) does not allow every use. The archive is read as data only.
Run with: python3 -I scripts/stage_assets.py
The folder gets its stamp (scripts/buildstamp.py): what it was staged from, checked before it is packed."""
import hashlib
import json
import os
import shutil
import sys
import tarfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import buildstamp  # noqa: E402  the folder's stamp

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "out", "assets")
# The icons the widgets load from xmb/monochrome/png (gfx_widgets.c, gfx/widgets/*.c).
WIDGET_ICONS = ("menu_pause", "menu_frameskip", "menu_rewind", "resume", "menu_hourglass", "menu_check", "menu_add",
                "menu_exit", "menu_info", "menu_achievements", "menu_volume_max", "menu_volume_med", "menu_volume_min",
                "menu_volume_mute", "retroarch")
KEEP_TREES = ()
KEEP_FILES = {
    **{f"xmb/monochrome/png/{n}.png": f"xmb/monochrome/png/{n}.png" for n in WIDGET_ICONS},
    "ozone/regular.ttf": "ozone/regular.ttf",
    "ozone/bold.ttf": "ozone/bold.ttf",
    "pkg/fallback-font.ttf": "pkg/fallback-font.ttf",
    "pkg/chinese-fallback-font.ttf": "pkg/chinese-fallback-font.ttf",
    "pkg/korean-fallback-font.ttf": "pkg/korean-fallback-font.ttf",
    # Licence texts and notes.
    "COPYING": "COPYING-CC-BY-4.0.txt",
    "pkg/fallback-font.txt": "pkg/fallback-font.txt",
    "pkg/chinese-fallback-font.txt": "pkg/chinese-fallback-font.txt",
    "pkg/korean-fallback-font.txt": "pkg/korean-fallback-font.txt",
    "fonts/DejaVuSans.LICENSE.txt": "pkg/DejaVuSans.LICENSE.txt",
    "fonts/mplus-1pLICENSE_E.txt": "xmb/monochrome/mplus-1pLICENSE_E.txt",
    "ozone/README.md": "ozone/README.txt",
    "xmb/monochrome/README.md": "xmb/monochrome/README.txt",
}


def main():
    pin = json.load(open(os.path.join(ROOT, "third_party", "pins.json")))["sources"]["retroarch_assets"]
    archive = os.path.join(ROOT, "out", "src", pin["archive"])
    digest = hashlib.sha256(open(archive, "rb").read()).hexdigest()
    if digest != pin["sha256"]:
        raise SystemExit(f"{archive}: hash {digest}, expected {pin['sha256']}")
    buildstamp.start("assets")
    if os.path.exists(OUT):
        shutil.rmtree(OUT)
    n = 0
    with tarfile.open(archive, "r:gz") as tar:
        for m in tar.getmembers():
            if not m.isfile():
                continue
            rel = m.name.split("/", 1)[1] if "/" in m.name else ""
            if rel in KEEP_FILES:
                dst = KEEP_FILES[rel]
            elif rel.startswith(KEEP_TREES) and rel.endswith(".png"):
                dst = rel
            else:
                continue
            if dst.startswith("/") or ".." in dst.split("/") or "\\" in dst:
                raise SystemExit(f"unexpected name in the archive: {m.name!r}")
            path = os.path.join(OUT, dst)
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with tar.extractfile(m) as src, open(path, "wb") as fh:
                shutil.copyfileobj(src, fh)
            n += 1
    missing = [k for k, v in KEEP_FILES.items() if not os.path.exists(os.path.join(OUT, v))]
    if missing:
        raise SystemExit(f"missing from the archive: {missing}")
    size = sum(os.path.getsize(os.path.join(d, f)) for d, _, fs in os.walk(OUT) for f in fs)
    buildstamp.done("assets")
    print(f"assets: {n} files, {size} bytes in {OUT}")


if __name__ == "__main__":
    main()
