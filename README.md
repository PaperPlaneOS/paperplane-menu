<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset=".github/readme/logo-dark.svg">
    <img src=".github/readme/logo-light.svg" alt="PaperPlane menu" height="64">
  </picture>
</p>

<p align="center">
  <a href="#features">Features</a> &nbsp;·&nbsp;
  <a href="#box-art-and-video-previews">Box art and video</a> &nbsp;·&nbsp;
  <a href="#build">Build</a> &nbsp;·&nbsp;
  <a href="#test">Test</a>
</p>

The game menu of PaperPlane, a fast-booting custom firmware for small Linux handhelds. It is a static C program that
lists systems and games and launches them in RetroArch, and PSP games in standalone PPSSPP. One `pp-menu` binary runs
on every PaperPlane device: it detects the chip at start-up, and Settings shows only what the device has. PaperPlane
(`../paperplane`) builds the images. What's new in each release is in
[PaperPlane's changelog](https://github.com/PaperPlaneOS/paperplane/blob/main/CHANGELOG.md).

## Screenshots

<table>
  <tr>
    <td><img src=".github/readme/screenshots/hangar-grid.png" alt="Hangar - Grid theme"></td>
    <td><img src=".github/readme/screenshots/art-book-next.png" alt="Art Book Next theme"></td>
  </tr>
  <tr>
    <td><img src=".github/readme/screenshots/cart.png" alt="Cart theme"></td>
    <td><img src=".github/readme/screenshots/pixel.png" alt="Pixel theme"></td>
  </tr>
</table>

## Features

| Feature | Where |
| --- | --- |
| Systems and games lists, list or grid, accent colours, dark or light backgrounds | Main screen, Settings |
| Themes: Hangar - List, Hangar - Grid, Art Book Next, Pixel, Cart | The first start, then Settings > Appearance > Theme |
| Box art and video previews | Files beside the games on `GAMES` |
| Screensaver: the games' clips full screen after a delay with no key; A plays the game shown | Settings > General |
| Resume into game; RetroArch's menu with F+X | In a game |
| Hotkeys: the game search's button; save and load state, fast forward, state slot, FPS, Switch game, D-pad as stick | Settings > Hotkeys |
| Recent games: the last 20 games, resumed where they were left | Fn/Menu on the main screen or a game list; Fn/Menu+Select in a game |
| Game search: finds games in every system as you type | X on the main screen or a game list; its button in Settings > Hotkeys |
| A choice of emulators for Game Boy Advance, Super Nintendo, Nintendo 64, PSP, Amiga and Nintendo DS | Settings > General > Emulators |
| File manager, Wi-Fi, SSH, file transfer, input test | Settings |
| Screen off, sleep and power off delays, the Power button | Settings > General > Power management |
| Clock, time zone, language | Settings > General > Time & language |
| Bluetooth controllers and HDMI output | Allwinner H700 devices |
| Ports (PortMaster) | Every device |
| PICO-8 (Native version instead of Fake-08) | Settings > Apps > Install PICO-8 |

## Technical overview

- **Program:** C, one static binary linked against musl, about 600 KB.
- **Drawing:** software rendering with NEON to the framebuffer or KMS; no GPU needed.
- **Media:** box art and video previews are decoded by `pp-media`, a separate helper built on FFmpeg 8.0's
  decoders, so the menu stays small.
- **Response:** under 30 ms from a key press to the screen, and back in the menu about 25 ms after a game exits
  (A10 Mini V4).

## Box art and video previews

Files go beside the games on `GAMES`, named after the game's file without its extension:

| What | Where | Example for `Roms/gba/Advance Wars (USA).gba` |
| --- | --- | --- |
| Box art | `boxart/<game>.png` or `.jpg` | `Roms/gba/boxart/Advance Wars (USA).png` |
| 3D box | `box3d/<game>.png` or `.jpg` | `Roms/gba/box3d/Advance Wars (USA).png` |
| Screenshot | `screenshots/<game>.png` or `.jpg` | `Roms/gba/screenshots/Advance Wars (USA).png` |
| Title screen | `titles/<game>.png` or `.jpg` | `Roms/gba/titles/Advance Wars (USA).png` |
| Logo | `logos/<game>.png` or `.jpg` | `Roms/gba/logos/Advance Wars (USA).png` |
| Preview clip | `video/<game>.mp4` | `Roms/gba/video/Advance Wars (USA).mp4` |

Where these have no file, other systems' media is used and never changed: `.media/`, `.videos/`, `images/`, `videos/`,
`Imgs/`, then `ES-DE/downloaded_media/` or `downloaded_media/` at the top of the card. Pictures: PNG or JPEG, best under
about 1000 pixels a side. Clips: MP4 with H.264 video (Main or Baseline profile) and AAC audio; 320 x 240 at up to 30 fps
is recommended. With Wi-Fi, Settings > Apps > Scraper downloads all of these; there, 3D box, Screenshot, Title screen,
Logo and Video are Off until turned on.

With Wi-Fi, Settings > Apps > RomM downloads games with their box art, and BIOS files, from your own
[RomM](https://romm.app) server (4.8 or later). Sign in with the server's address and a pairing code from RomM's page.
On the home network an address without `https://` works, as does a `.local` name.

Settings > Appearance has four settings for a game list with a preview:

| Setting | Choices | Default |
| --- | --- | --- |
| Game picture | Which picture the preview shows, see below | Box art |
| Show preview video | On or Off: plays the game's clip | On |
| Play preview audio | On or Off: the clip's sound | On |
| Preview video delay | 0.5, 0.8, 1, 2, 3, 5 or 10 s: how long a game stays selected before its clip starts | 0.8 s |

"Game picture" is one of the pictures above, or several of them put together:

| Game picture | Shows |
| --- | --- |
| Box art, 3D box, Screenshot, Title screen, Logo | That picture |
| Mix, screenshot | The screenshot, with the 3D box at its lower left and the logo above |
| Mix, title screen | The title screen, with a smaller 3D box at its lower left |
| Screenshot and logo | The screenshot, with the logo above |

Nothing stands in for a picture that is missing: a game without the chosen one shows none, and a mix leaves its place
empty and shows the others. A theme that shows the games on a Shelf (Cart, Pixel) chooses its own
pictures and plays no clips: "Game picture" and "Preview video delay" are then not in Settings, and keep their values.

The screensaver plays the same clips, from each system's own folder, full screen (Settings: "Screensaver delay", 2 m by
default, and "Screensaver sound", Off by default).

Settings are saved in `GAMES/PaperPlane/settings.txt`, RetroArch's in `GAMES/PaperPlane/retroarch.cfg`, and a log
of each boot in `GAMES/PaperPlane/logs/` (the newest 100 are kept).

## Layout

| Path | Contents |
| --- | --- |
| `src/` | The menu and `pp-media`, the box art and clip decoder |
| `art/icons/` | Source of the system icons |
| `themes/` | Theme data |
| `kit/` | The theme kit's files (`scripts/make_theme_kit.py` packs the kit download) |
| `frontend/` | Files installed with the menu: start script, RetroArch configuration templates |
| `third_party/` | Pinned upstream sources (`pins.json`) |
| `scripts/` | Build scripts |
| `tests/` | Host tests |

## Build

The developer documentation is in [`docs/`](docs/README.md), and how to contribute in
[`CONTRIBUTING.md`](CONTRIBUTING.md).

Requirements: as in PaperPlane's `README.md`, with PaperPlane's checkout beside this one (`../paperplane`, or set
`PAPERPLANE_BASE`). Images are built from PaperPlane: `tools/make_image.sh --device <name> paperplane` runs this
repository's `scripts/frontend.sh` and sets everything it needs. Output goes to `out/`. Each program and generated
file the frontend packs has a stamp beside it in `out/` saying what it was built from (`scripts/buildstamp.py`):
`scripts/frontend.sh` builds a stale one again before packing, and the packer refuses programs built from another
commit.

Run directly, `scripts/frontend.sh build` and the RetroArch tests need PaperPlane's Mesa and glvnd builds, given by
settings with no default: `MESA_TARBALL` (Mesa install tarball), `GLVND_DIR` (glvnd run-time files) and
`GL_BUILD_DIR` (glvnd build files); some package tests also need `GAMES_LIBS` (the games library set's `root/`) and
`MESA_INSTALL` (Mesa install tree). A script that needs one stops and names it.

## Theme preview

```sh
python3 tools/theme_preview.py path/to/theme [--size WxH ...] [--all-sizes] [--text normal|large|both] [--watch]
```

Converts a theme folder for each screen size and draws its main screens with the host build: a report and a contact
sheet in `out/preview/<theme id>/index.html`. `python3 -I scripts/make_theme_kit.py` makes the theme kit download
(`out/kit/paperplane-theme-kit-<version>.zip`): the tool with the sources it builds from on its first run, and
`kit/`: a starter theme, a fuller example, the key reference (`kit/theme-keys.md`) and the theme spec for AI
assistants (`kit/theme-spec.md`), the last two made by `python3 -I scripts/gen_theme_docs.py` from the converter's
key table.

## Test

```sh
sh tests/run_suites.sh --tier fast
sh tests/run_suites.sh --tier full
```

The full tier needs the five settings above. Run it on its own, not beside a build or another test run.

## Licence

The menu is licensed under GPL-3.0-or-later; see `LICENSE`. Third-party components, including RetroArch and the cores,
are listed in `THIRD_PARTY.md`. PaperPlane's kernel patches, device trees and U-Boot changes stay under GPL-2.0, and its
patches to other projects follow those projects' licences (PaperPlane's README). The Snes9x, PicoDrive, FinalBurn
Neo, ParaLLEl N64 and PUAE 2021 cores and the Art Book Next theme are for non-commercial use only;
`PP_NONCOMMERCIAL=0 sh scripts/frontend.sh build quick` builds without them.
