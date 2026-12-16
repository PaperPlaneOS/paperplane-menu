# PaperPlane theme kit

Preview a PaperPlane theme on a Mac or Linux computer: its main screens at every screen size, as the device draws
them.

## Requirements

- Python 3.
- A C compiler and make. macOS: `xcode-select --install`. Debian or Ubuntu: `sudo apt install build-essential`.
- Optional, for box art in the previews: ffmpeg's libraries. macOS: `brew install ffmpeg`. Debian or Ubuntu:
  `sudo apt install libavformat-dev libswscale-dev libswresample-dev`.

## Preview a theme

```
python3 tools/theme_preview.py path/to/my-theme
```

The first run builds the preview from source. Open `out/preview/my-theme/index.html` in a browser: the converter's
report on top (warnings first, then each screen size: built, or refused with the reason the device shows), then the
screens, one row per screen and one column per screen size and text size.

| Option | Meaning |
| --- | --- |
| `--watch` | Run again whenever a file of the theme changes. The open page reloads itself. |
| `--size WxH` | Only this screen size (repeatable). Default: 640x480, 720x480, 720x540 and 720x720. |
| `--all-sizes` | Also 854x480, 960x720 and 1024x768. |
| `--text normal\|large\|both` | Text size. Default: both. |
| `--out DIR` | Write the page and pictures to DIR. |

## Install a theme on the device

Copy the theme's folder to `GAMES/PaperPlane/themes/` on the card. The folder's name is the theme's id: a-z, 0-9 and
`-`, at most 32 characters. Choose it in Settings > Appearance > Theme.

## Contents

- `tools/theme_preview.py`: the preview tool (with `tests/tourlib.py` and `scripts/systems_list.py`).
- `src/`, `tools/themec/`, `third_party/`, `Makefile`: the source code of the PaperPlane menu and its theme converter.
- `data/`: the menu's fonts and the texts the converter checks layouts with.

## Licence

GPL-3.0-or-later (`LICENSE`). Third-party code and fonts: `THIRD_PARTY.md`, and each font's licence in `data/fonts/`.
