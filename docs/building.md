# Building

## Requirements

On Linux, Windows and macOS, PaperPlane's `tools/dev` runs everything in a container, and the computer needs only git
and Docker (Windows: WSL2). PaperPlane's
[development.md](https://github.com/PaperPlaneOS/paperplane/blob/main/docs/development.md) goes from
nothing to an image, the emulator and the tests. In PaperPlane's checkout, with this one beside it:

```sh
tools/dev build rg35xx-sp                    # an image with this checkout's menu
tools/dev test fast --repo menu              # this repository's tests
tools/dev push pp-menu --to 127.0.0.1:2222   # the menu alone, onto the running emulator or a device
tools/dev run sh -c 'cd ../paperplane-menu && make host'   # any command here
```

Without `tools/dev`, the commands in these documents run directly on a Mac, which then needs:

- Apple silicon. The theme preview also runs directly on Linux ([themes.md](themes.md)).
- Docker.
- Python 3.12 or later.
- git.
- The Xcode command line tools (`xcode-select --install`).
- Homebrew packages: `brew install e2fsprogs mtools lz4 ffmpeg freetype librsvg`. The first three are PaperPlane's.
  FFmpeg builds the host media helper and makes the test media, FreeType builds the menu's glyph files, and librsvg
  provides `rsvg-convert` for the built-in themes.
- PaperPlane's checkout beside this one, at `../paperplane`, or its path in `PAPERPLANE_BASE`. The device build uses
  its build SDKs, its packages (RetroArch and the cores), its device data and its download cache.

```sh
git clone https://github.com/PaperPlaneOS/paperplane.git
git clone https://github.com/PaperPlaneOS/paperplane-menu.git
cd paperplane-menu
```

Images are built from PaperPlane: `tools/make_image.sh --device <name> paperplane` in PaperPlane's checkout runs this
repository's `scripts/frontend.sh` and sets everything it needs. See PaperPlane's
[building.md](https://github.com/PaperPlaneOS/paperplane/blob/main/docs/building.md) and
[frontends.md](https://github.com/PaperPlaneOS/paperplane/blob/main/docs/frontends.md).

## Host build

The host build compiles the menu for the computer it runs on, with the system compiler and the address and
undefined-behaviour sanitizers. It replaces the display with memory written to files on request and the buttons with
a script (`src/platform/host/`). The tests and the tools in
[Running the menu on the computer](#running-the-menu-on-the-computer) use it.

| Command | Result |
| --- | --- |
| `make host` | `out/host/pp-menu-host`, the menu |
| `make media-host` | `out/host/pp-media-host`, the media helper, linked against Homebrew's FFmpeg (`FF_HOST`); it has no sound output |
| `make scrape-host` | `out/host/pp-scrape-host`, the scraper, with a stand-in key for the tests |
| `make raproxy-host` | `out/host/pp-raproxy-host`, RetroAchievements' helper, for the tests |
| `make unit` | Builds and runs `out/host/pp-unit`, the C unit tests |
| `make lang` | `out/lang/<code>.mo`, the catalogues, from `lang/<code>.po` |
| `make themec` | `out/themec/ppthemec`, the theme converter |

`PLATFORM` selects the chip the host build acts as: `rk3326` (the default) builds into `out/host/`, `h700` into
`out/host-h700/`, for example `make PLATFORM=h700 host media-host`. `make unit` runs with `rk3326` only.

## Device build

```sh
sh scripts/frontend.sh build full
sh scripts/frontend.sh build quick
PLATFORM=h700 sh scripts/frontend.sh build quick
PLATFORM=h700 DEVICE=rg34xx sh scripts/frontend.sh build none
```

`scripts/frontend.sh build` builds the menu and packs the frontend folder that PaperPlane's image builder reads. The
last line of its output is `FRONTEND_DIR=<folder>`.

| Mode | What it builds |
| --- | --- |
| `full` | Everything from pinned source: the sources, the menu, the media helper, RetroArch and the cores, RetroArch's defaults file, assets, fonts, the built-in themes and the theme picker's previews |
| `quick` | The menu, fonts, RetroArch and the cores from PaperPlane's build cache (built there when missing), RetroArch's defaults file and the previews |
| `none` | Only outputs whose build stamps are stale, then packs what is in `out/` |

`quick` expects the pinned sources in `out/src/`, from an earlier `full` build or from `sh scripts/fetch_sources.sh`.
That script copies the archives listed in `third_party/pins.json` from PaperPlane's download cache (`PP_DL`, default
`~/.cache/paperplane`) and downloads those missing from it, unless `PP_OFFLINE=1` is set.

The programs are built in containers made from PaperPlane's SDK images (`scripts/sdk_env.sh`), for `linux/arm64`,
without network access. `pp-menu` is one static musl binary for every chip; the chip is detected at run time. The media
helper `pp-media` is built once per chip.

| Setting | Values |
| --- | --- |
| `PLATFORM` | `rk3326` (the default): the A10 Mini V4 and the R36S, into `out/frontend-rk3326/`. `h700`: the Anbernic H700 handhelds, into `out/frontend-h700/` |
| `DEVICE` | With `PLATFORM=h700` only: one model's folder, `out/frontend-h700-<device>/`, with that model's GAMES README and RetroArch button values. The models are listed in `frontend/chips/h700.json` |
| `PP_NONCOMMERCIAL=0` | Leaves out the Art Book Next and Pixel themes and the Snes9x, PicoDrive, FinalBurn Neo, ParaLLEl N64 and PUAE 2021 cores |
| `PP_ART_BOOK_NEXT=0` | Leaves out the Art Book Next theme |
| `PP_PIXEL=0` | Leaves out the Pixel theme |

By default all parts are packed, with `NONCOMMERCIAL.txt` beside the menu naming the ones with non-commercial terms.

The scraper needs a ScreenScraper developer key when the menu is built, in the file named by `PP_SS_ENV` (default
`~/.config/paperplane/screenscraper.env`); `scripts/ss_key.py` describes its format. A build without it omits the
Scraper.

Two more commands check results:

| Command | Checks |
| --- | --- |
| `sh scripts/frontend.sh verify FOLDER` | That a packed folder is current: packed from what the tree gives now, its programs built from this commit |
| `sh scripts/frontend.sh check IMAGE ROOTFS` | A built image and the image builder's staged root (`tests/check_frontend.py`) |

## Build stamps

Each program and generated file the frontend packs has a stamp beside it, `<path>.stamp`, recording the SHA-256 of
everything its build read: source files, the SDK image, settings, pinned archives and the version it embeds
(`scripts/buildstamp.py`). Every `scripts/frontend.sh build` mode first builds again any output whose stamp no longer
matches the tree. The packer, `scripts/make_frontend.py`, refuses a stale output and any program built from another
commit.

Each program embeds the commit it was built from (`git describe --always --dirty --exclude='*' --abbrev=12`, never a
tag name), shown in Settings > General > About as Menu.

## Outputs

| Path | Contents |
| --- | --- |
| `out/host/`, `out/host-h700/` | Host programs |
| `out/device/`, `out/device-h700/` | Device programs: `pp-menu`, `pp-media`, `ppthemec`, `pp-scrape`, `pp-raproxy` |
| `out/frontend-rk3326/`, `out/frontend-h700/`, `out/frontend-h700-<device>/` | Frontend folders for PaperPlane's image builder |
| `out/retroarch/`, `out/cores/`, `out/h700-retroarch/`, `out/h700-cores/` | RetroArch and the cores, staged from PaperPlane |
| `out/theme/<id>/` | Built-in themes |
| `out/fonts/` | Glyph files |
| `out/lang/` | Catalogues for the host tests |
| `out/src/` | Pinned source archives |
| `out/suites/<tier>/` | Test logs ([testing.md](testing.md)) |
| `out/layout/` | Layout tour builds and frames |
| `out/preview/<id>/` | Theme previews |

## Mesa and library settings

RetroArch's defaults file and several tests run RetroArch against PaperPlane's Mesa and library builds. Five settings
name them. They have no default; a script that needs one stops and names it. Give absolute paths.

| Setting | Contents | Path in PaperPlane's checkout | Built by |
| --- | --- | --- | --- |
| `MESA_TARBALL` | Mesa install tarball | `work/mesa-build/h700/mesa-install.tar.gz` | `tools/build_mesa.sh` |
| `MESA_INSTALL` | Mesa install tree | `work/mesa-build/h700/install` | `tools/build_mesa.sh` |
| `GL_BUILD_DIR` | glvnd build files | `work/gl-build-debs` | `tools/fetch_debian_set.sh` |
| `GLVND_DIR` | glvnd run-time files | `work/h700-glvnd` | `tools/fetch_debian_set.sh` |
| `GAMES_LIBS` | The games library set's `root/` | `work/h700-libs/root` | `tools/fetch_debian_set.sh` |

`scripts/frontend.sh build` needs `MESA_TARBALL`, `GLVND_DIR` and `GL_BUILD_DIR`; the package checks need
`GAMES_LIBS`, `MESA_INSTALL` and `GLVND_DIR`; the full test tier needs all five. PaperPlane's
`tools/prepare_tests.py` builds all of them ([testing.md](testing.md#preparing-the-full-tier)). With PaperPlane's
checkout beside this one:

```sh
pp=$(cd ../paperplane && pwd)
export MESA_TARBALL=$pp/work/mesa-build/h700/mesa-install.tar.gz MESA_INSTALL=$pp/work/mesa-build/h700/install
export GL_BUILD_DIR=$pp/work/gl-build-debs GLVND_DIR=$pp/work/h700-glvnd GAMES_LIBS=$pp/work/h700-libs/root
```

## Running the menu on the computer

The host build has no window. It draws into memory and follows a script of button presses and waits
(`src/platform/host/input_fake.c` lists the commands). Two tools drive it through prepared scenes on a stand-in card
and write each frame as a PNG with an `index.html` to view them:

```sh
python3 -I tests/layout_tour.py --tour h700 --png
python3 -I tests/layout_tour.py --tour rk3326 --only systems,settings-rows --png
python3 tools/theme_preview.py kit/starter
```

`tests/layout_tour.py --tour PLATFORM` runs every scene, or those named with `--only`, and writes to
`out/layout/tour/<platform>/` (`--out DIR` to change it); with `--png` the pictures and `index.html` are in its `png/`
folder. The platforms are `rk3326` (720x540, mounted as on the A10 Mini V4), `h700` (720x480) and `r36s` (640x480).
`--size WxH`, `--text large`, `--lang es|pt|zh` and `--font` change the screen size, text size, language and font;
`--sheet` adds one picture of every frame. The tour builds the host programs itself. It reads the built-in themes and
fonts (`python3 -I tests/run_build_theme.py`, which needs the sources from `sh scripts/fetch_sources.sh`), the
catalogues (`make lang`) and the test media (`sh tests/make_test_media.sh`).

`tools/theme_preview.py` draws a theme's main screens at each screen size ([themes.md](themes.md)).

## Testing on a device

With `pp_dev=1` on the kernel command line, the menu's start script runs `GAMES/PaperPlane/dev/pp-menu` instead of
the menu on the root, and takes `retroarch`, `retroarch.cfg`, `retroarch-protected.cfg` and `retroarch-defaults.cfg`
from the same folder when they are present
(`frontend/shared/overlay/frontend/paperplane/start.sh`). After three crashes in a row PaperPlane shows its text menu;
removing the word returns to the menu on the root.
