# PaperPlane theme kit

Make a PaperPlane theme and preview it on a Mac or Linux computer: its main screens at every screen size, as the
device draws them.

## Start a theme

- `kit/starter/`: a small theme with every line of its `theme.txt` explained. Copy the folder, rename the copy and
  change it.
- `kit/examples/full/`: a fuller example: a background for every system, a font of its own, the Shelf.
- `kit/theme-keys.md`: every key of `theme.txt`, its values and its default.
- `kit/theme-spec.md`: the whole format in one file for an AI assistant. Give it to the assistant with your pictures
  and a description of the theme you want.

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

- `kit/`: the starter theme, the example, the key reference and the theme spec (CC0-1.0, except the example's font,
  OFL-1.1).
- `tools/theme_preview.py`: the preview tool (with `tests/tourlib.py` and `scripts/systems_list.py`).
- `src/`, `tools/themec/`, `third_party/`, `Makefile`: the source code of the PaperPlane menu and its theme converter.
- `data/`: the menu's fonts and the texts the converter checks layouts with.

## Licence

The preview and the menu's source: GPL-3.0-or-later (`LICENSE`). `kit/`: CC0-1.0, free to copy into a theme of any
licence; the example's font is under its own licence (`kit/examples/full/OFL-ChangaOne.txt`). Third-party code and
fonts: `THIRD_PARTY.md`, and each font's licence in `data/fonts/`.
