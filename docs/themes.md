# Themes

A theme is a folder with a `theme.txt`, its pictures and its fonts. The theme converter, `ppthemec`
(`tools/themec/`), checks it and turns it into one pack per screen size, `<W>x<H>.pack`, which the menu reads. How the
menu draws themes is described in [architecture.md](architecture.md#themes-and-views).

## Theme kit

The theme kit in `kit/` is the reference for theme authors:

| Path | Contents |
| --- | --- |
| `kit/README.md` | How to start, preview and install a theme |
| `kit/starter/` | A small theme with every line of its `theme.txt` explained |
| `kit/examples/full/` | A fuller example: a background for every system, its own font, the Shelf |
| `kit/theme-keys.md` | Every key of `theme.txt`, its values and its default |
| `kit/theme-spec.md` | The whole format in one file, for use with an AI assistant |

`kit/theme-keys.md`, `kit/theme-spec.md` and `kit/starter/THEME-SPEC.md` are generated from the converter's own key
table, the spec from the template `kit/theme-spec.md.in`. After a change to the converter's keys, write them again
and check them:

```sh
python3 -I scripts/gen_theme_docs.py
python3 -I scripts/gen_theme_docs.py --check
```

`tests/test_theme_docs.py` runs the check and builds every example theme at every screen size.

## Theme preview

```sh
python3 tools/theme_preview.py kit/starter
python3 tools/theme_preview.py kit/examples/full --all-sizes --watch
```

`tools/theme_preview.py` builds the host menu and the converter, converts the theme for each screen size as the device
does, and draws its main screens on a stand-in card. The result is `out/preview/<theme id>/index.html`: the
converter's report, then one row per screen and one column per screen size and text size.

| Option | Effect |
| --- | --- |
| `--size WxH` | Only this screen size; repeatable. The default is the devices' sizes: 640x480, 720x480, 720x540 and 720x720 |
| `--all-sizes` | Adds 854x480, 960x720 and 1024x768 |
| `--text normal\|large\|both` | Text size; `both` by default |
| `--out DIR` | Writes the page and pictures to DIR |
| `--watch` | Runs again when a file of the theme changes; the open page reloads itself |

The exit status is 0 when every size was built, 1 when the converter refused a size and 2 on a usage or build error.
The preview needs a C compiler, make and Python 3, and runs on macOS and Linux. Box art in the previews needs FFmpeg's
libraries.

## Theme kit download

```sh
python3 -I scripts/make_theme_kit.py
```

This writes `out/kit/paperplane-theme-kit-<version>.zip`: `kit/`, the preview tool, and the sources it builds the host
menu and the converter from on its first run, with the menu's fonts and the converter's layout texts. The version is
the commit by default (`--version V` to set it, `--out DIR` to write elsewhere).

## Built-in themes

| Theme | Source | Home view | Game list view |
| --- | --- | --- | --- |
| Hangar - List | Code (`src/features/themev2.c`) | `list` | `list-preview` |
| Hangar - Grid | Code (`src/features/themev2.c`) | `grid` | `list-preview` |
| Art Book Next | `themes/art-book-next/` | `artwork` | `list-preview` |
| Pixel | `themes/pixel/` | `row` | `shelf` |
| Cart | `themes/cart/` | `row` | `shelf`, Flip by default |

Each folder's `README.txt` gives the theme's origin and licence. `scripts/build_theme.py` builds the themes with
folders into `out/theme/<id>/`, one pack for every screen size a platform's devices have:

```sh
python3 -I scripts/build_theme.py
python3 -I scripts/build_theme.py --theme cart
python3 -I scripts/build_theme.py --update
```

It first makes a source folder for each theme in `out/theme-src/<id>/`: Art Book Next's pictures and fonts come from
its upstream files in `themes/art-book-next/upstream`, with the SVG logos turned into PNG by `rsvg-convert`; Pixel's
pictures are made as `themes/pixel/art.json` describes; Cart's files are copied and its home screen's carts are drawn
from the frames. It then runs `ppthemec --strict` for each screen size. Every input and output must match the SHA-256
recorded in `themes/<id>.json`, and `scripts/make_frontend.py` packs only outputs that match. After a deliberate change
to a theme or to the converter, `--update` writes the new values.

`scripts/frontend.sh build full` runs `scripts/build_theme.py`; the fast tier's build-theme step
(`tests/run_build_theme.py`) runs it when its inputs have changed. The menu's own tables limit what a theme can do: a
change that needs a new key or view is a change to the converter (`tools/themec/`) and to the menu's theme code
(`src/features/themev2.h`, `src/features/shelfv.h`) together.

## Pictures for the Shelf

`shelf.cover.source` and `frame.<KEY>.source` say which of a game's pictures its cover is made from, the first it has:
`label` (`labels/`), `boxart` (`boxart/`), `screenshot` (`screenshots/`). For Arcade the Scraper saves a flyer, or the
title screen, as box art. `theme.uses` names the pictures a theme needs; choosing it in Settings then says so. Cart's
arcade cabinet shows screenshots, and is the example of a cart with sides in several colours, an upright picture and a
profile in Flip (`frame.ARCADE.*` in its `theme.txt`).

## Installing a theme

Community themes go in `GAMES/PaperPlane/themes/<id>/` on the card. The folder's name is the theme's id: a-z, 0-9 and
`-`, at most 32 characters. Settings > Appearance > Theme lists them. When a theme is chosen and its build is missing
or out of date, the device converts it for its own screen size with its own `ppthemec` into
`GAMES/PaperPlane/Cache/Themes/<id>/`. A refused theme gets an `errors.txt` in its folder saying why
(`src/features/themes_dir.h`).
