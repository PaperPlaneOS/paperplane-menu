<!-- SPDX-License-Identifier: CC0-1.0 -->
# PaperPlane theme spec

Give this file to your AI assistant with your pictures and a description of the theme you want.

This file is for the assistant. It describes the PaperPlane menu's theme format (format 2) completely: the folder, the
syntax, every key, the systems, the limits, the rules the converter checks, two working examples and the common
mistakes. Each rule is stated once. Parts marked "generated" are printed by the theme converter itself and are exact.

## 1. Task

Make a PaperPlane theme folder from the user's pictures and description:

1. Ask for what is missing before writing anything: the theme's name, the author's name, the licence of the
   pictures, and which pictures are for which screen (section 6 lists what each screen can use). Never invent a file
   the user has not given; a key that names a missing file is warned about and ignored.
2. Choose the views (section 5, group Views): the systems page (`view.home`) and the game lists (`view.games`).
3. Write `theme.txt` (section 3) with only keys from section 5. Every key is optional: leave a key out to keep the
   menu's own value.
4. List the folder's files and where each of the user's pictures goes (section 2), with any picture to resize or
   rename.
5. Check the theme against sections 9 and 12 before handing it over, and tell the user how to test it (section 13).

The aim is a theme the converter builds at every handheld screen size (section 4) with no warning and no refusal.
The converter is strict: a key it does not know, a wrong value or a missing file gives a warning and is ignored, and a
broken readability or layout rule refuses the theme.

What a theme can change: colours, the menu's font, fonts of its own for titles and moved text, background pictures
(one for every screen, and one for each system), the systems page's view and its pictures, the game lists' view
(names with each game's box art, rating and synopsis, or the Shelf: a row of covers in frames), where some texts are
drawn, and some motion.
What it cannot change: what is listed, what each button does, the Settings screens' layout, the list rows' layout,
sounds, and anything on a TV (a connected TV always shows the plain built-in look).

## 2. Folder layout

```
my-theme/                the folder's name is the theme's id: 1-32 of a-z 0-9 "-"
  theme.txt              the only file the converter must have
  LICENSE.txt            the licence's text (named by theme.licence_file; needed for theme.licence = custom)
  README.txt             optional: credits, notes
  art/                   pictures: PNG or JPEG (section 7)
  fonts/                 fonts: TTF or OTF (section 7)
```

- `theme.txt` is UTF-8 text with LF or CRLF line ends.
- Paths in `theme.txt` are relative to the folder, with `/` between folders: `art/bg/gba.png`. Letters, digits, `_`,
  `-`, `.`, spaces and non-ASCII letters only; no `\`, no leading or trailing `/`, no `.` or `..` parts, under 250
  bytes. No symbolic links.
- Write each file name exactly as it is on disk, the same upper and lower case. (`background.system` patterns are
  the exception: they find a file in any case.)
- The user installs the folder by copying it to `GAMES/PaperPlane/themes/` on the card. A folder named like a
  built-in theme (`hangar-list`, `hangar-grid`, `art-book-next`, `pixel`, `cart`) is not listed.

## 3. Syntax

- One `key = value` a line. Spaces round `=` and at the ends are ignored.
- A line whose first character (after spaces) is `#` is a comment. A comment must be on a line of its own: anything
  after a value is part of the value, so `background.dim = 0.3 # light` is a wrong value.
- Keys are case-sensitive: `colour.text`, never `Colour.Text`. System keys are upper case: `icon.GBA`.
- A key given twice in one section: the last one is used, with a warning.
- Sections:
  - `[theme]`, and every line before the first section: the theme's keys, and every size's default for per-size keys.
  - `[size WxH]` (`[size 720x480]`): keys for one screen size only.
  - `[shape W:H]` (`[shape 1:1]`): keys for every size that has no `[size]` section of its own and is nearest to
    this shape. With only one `[shape]` section, every such size uses it. Prefer `[size]` sections.
  - `like = WxH`, first in a `[size]` section: start from an earlier `[size WxH]` section's keys.
- Per theme or per size (column "per" in section 5): `theme` keys only in `[theme]` (in a size section they are
  ignored, with a warning); `size` keys in `[theme]` (every size's default) or in a `[size]`/`[shape]` section;
  `both` keys anywhere.
- Lengths: a decimal is a share of the screen, `0.5` half of it, of its width or of its height as the key says
  (section 5, column "values"); `52px` is 52 pixels of the size being built. Use shares in `[theme]` so one value
  suits every size; use `px` in `[size]` sections.
- Two lengths `x y` (a `pos`): x a share of the width or px, y a share of the height or px.
- Colours: six hex digits `rrggbb`, no `#`, any case: `1e1a16`.
- Opacities: decimals from 0 to 1. Times: whole milliseconds. On/off: `on` or `off`.
- Words: exactly one of the key's words (section 5): `centre`, never `center`.
- Views: `row@1` (the `@1` may be left out).

The smallest theme that builds with no warning:

```
format = 2
theme.name = Mint
theme.author = Your Name
theme.licence = CC0-1.0
colour.background = 0f1f1a
colour.text = e6f2ee
colour.accent = 1f7a5c
colour.line = 6f8a80
```

## 4. Screen sizes

The converter builds the theme for each screen size; on the handheld it builds only that handheld's size. A size
whose layout does not fit is refused there (section 13). Build and check every size marked "yes":

<!-- generated by scripts/gen_theme_docs.py (sizes): do not edit -->
| Size | Shape | Provide |
| --- | --- | --- |
| 640x480 | 4:3 | yes: a handheld screen |
| 720x480 | 3:2 | yes: a handheld screen |
| 720x540 | 4:3 | yes: a handheld screen |
| 720x720 | 1:1 | yes: a handheld screen |
| 854x480 | 16:9 | optional: no handheld uses it yet |
| 960x720 | 4:3 | optional: no handheld uses it yet |
| 1024x768 | 4:3 | optional: no handheld uses it yet |
<!-- end of generated (sizes) -->

- 640x480 is the most common size. 720x480 is wider (3:2); 720x720 is square.
- With shares (`0.5`) in `[theme]`, one value works at every size. Add a `[size WxH]` section only where one size needs
  something else: a picture made for that size, or a position in pixels.
- Background pictures are scaled to cover the screen and centred; what does not fit is cut off. A 4:3 picture loses
  its top and bottom on 720x480 and its sides on 720x720. To avoid that, give `[size 720x480]` and `[size 720x720]`
  their own `background.picture` (or `background.system`) made for that shape; a picture in a `[size]` section should
  be exactly that size, and is used as it is.
- Pictures should be at least as large as the largest screen they cover (960x720 for a 4:3 picture, so it also covers
  720x720 when cropped). Smaller ones are scaled up and look soft.

## 5. Every key

Each line: `key | per | type | values | default | views | meaning`. A `-` is empty. "views" are the screens the key
changes: the systems page's views `list@1`, `grid@1`, `artwork@1`, `row@1`; the game lists' views `list-preview@1`,
`shelf@1` and `flip` (the Shelf's Flip style); `all` is every screen. A key for another view than the theme's does
nothing. Placeholders in angle brackets stand for any of these:

<!-- generated by scripts/gen_theme_docs.py (placeholders): do not edit -->
- `<SYS>`: a system's key (section 6), _default (a system without its own) or _settings (the Settings entry)
- `<KEY>`: a system's key (section 6), _default (a system without its own) or _folder (folders)
- `<SYSTEM>`: a system's key (section 6)
- `<ENTRY>`: a system's key (section 6) or _settings (the Settings entry)
- `<role>`: background, panel, text, text_dim, line, border, warning, status, charging, battery_low, bolt, toggle, title_text, selected_text, accent, selected_row, title_line, hint_key
- `<item>`: home.name, home.count, home.info, home.help, home.clock, home.status, games.name, games.place, games.clock, games.status
- `<face>`: a face's name: 1-23 of a-z 0-9 "-", not body or cjk
- `<N>`: 1..999
<!-- end of generated (placeholders) -->

<!-- generated by scripts/gen_theme_docs.py (keys): do not edit -->
#### Theme information

```
format | theme | whole number | 1..1000000 | 2 | all | The format's major version. A format above the converter's is refused.
theme.name | theme | text | - | the folder's name | all | The name Settings > Theme shows (24 columns; not translated).
theme.version | theme | text | - | 1 | all | The author's version of the theme.
theme.author | theme | text | - | - | all | The author.
theme.licence | theme | text | - | unknown | all | An SPDX licence expression (MIT, CC-BY-4.0, CC-BY-NC-SA-4.0 AND OFL-1.1) or custom.
theme.licence_file | theme | path | - | - | all | The licence's text, copied into every build. Needed with theme.licence = custom.
theme.noncommercial | theme | on/off | on, off | on when theme.licence has -NC | all | The theme may not be used commercially.
theme.source | theme | text | - | - | all | Where the theme comes from (a URL).
theme.credits.<N> | theme | text | - | - | all | Credit lines, numbered from 1: fonts, art, the theme it is based on.
theme.description | theme | text | - | - | all | A description of the theme; not shown on the device.
theme.uses | theme | word | none, labels, boxart | none | all | The scraped artwork the theme works best with: labels or boxart. Choosing the theme in Settings says so, and that the Scraper downloads it; for labels it names the screenshots for Arcade too when frame.ARCADE.source starts with screenshot.
```

#### Views

```
view.home | theme | view | list@1, grid@1, artwork@1, row@1 | list@1 | all | The systems page: list@1, grid@1, artwork@1 or row@1.
view.games | theme | view | list-preview@1, shelf@1 | list-preview@1 | all | Every game list: list-preview@1 or shelf@1.
```

#### Colours

```
colour.<role> | theme | colour | rrggbb | Hangar's, or worked out from the colours given | all | A colour role. colour.hint_key may also be auto (from the accent).
```

#### Fonts

```
font.body | theme | word | classic, rounded, recursive, ubuntu, departure | ubuntu | all | The list, Settings and every body text: one of the menu's cell fonts.
face.<face>.file | theme | path | - | - | all | A TrueType or OpenType font, given the name the text roles use (face.title.file = fonts/title.ttf).
face.<face>.grid | theme | other | U/E: a pixel's font units of an E-unit em | - | all | A pixel font: drawn 1-bit at whole multiples of its pixel when the size is within a pixel of one.
face.<face>.gamma | theme | decimal | 0.1..3 | 1 | all | The face's coverage curve: below 1 bolder, above 1 lighter.
font.title_bar.face | theme | other | body or a face's name | body | all | The title bar's face (every screen).
font.title_bar.case | theme | word | as-is, upper | as-is | all | The title's letter case.
font.title_bar.size | size | length | 52px, or a share of the screen's height | none: the menu's font | all | The title's size at Text size Normal, 6..200 px; needed with a face.
font.title_bar.size_large | size | length | 52px, or a share of the screen's height | its size | all | The title's size at Text size Large, 6..200 px.
```

#### Chrome

```
chrome.bars | theme | word | filled, none | filled | all | The title bar and footer: filled (in panel) or none (on the background).
chrome.title_line | theme | word | solid, dotted, none | solid | all | The line along the title bar's bottom, in title_line.
chrome.title_line.px | size | whole number | 1..16 | the layout's | all | The title line's height in pixels.
title.logo | theme | word | on, off, light, dark | on | all | The logo before the home's PaperPlane title: on (its outline chosen for the bar), off, or light or dark (the logo for a light or a dark bar).
chrome.row | theme | word | bar, rounded, notched | bar | all | The selected row's shape in lists and Settings, in selected_row.
chrome.border | theme | whole number | 0..4 | 0 | all | A border round List + preview's box art, dialogs and Recent's pictures, in border, in pixels.
chrome.scroll | theme | word | bar, none | bar | all | Scroll bars.
```

#### Backgrounds

```
background.picture | both | path | - | - | all | A picture under every screen, scaled to cover it. In a size section: made for that size, used as it is.
background.tile | theme | path | - | - | all | Or a tile repeated from the top left, never scaled. With both, the picture wins.
background.dim | theme | opacity | 0..1 | 0 | all | Mixes the picture or tile towards the background colour by this much.
background.scale | theme | word | area, nearest | area | all | How the picture is scaled: area, or nearest for pixel art.
home.background.picture | size | path | - | - | artwork@1, row@1 | The home view's own background, in place of background.* on the systems page.
background.system | both | path | - | - | all | A picture for every system: a path with ${system} (GBA), ${system.theme} (gba, megadrive: --systems) or ${size} (720x540), the file's name matched in any case. On the system's game lists, and on the home while it is selected; systems without one use background.picture or .tile. In a size section: made for that size, used as it is.
background.picture.<SYSTEM> | both | path | - | - | all | One system's own picture, in place of background.system's.
home.background.system | size | path | - | - | artwork@1, row@1 | The home view's own picture for every system, as background.system; before the game lists' pictures there.
home.background.picture.<ENTRY> | size | path | - | - | artwork@1, row@1 | One home entry's own picture, in place of home.background.system's.
background.change | theme | word | fade, cut | artwork cut, row fade | artwork@1, row@1 | The home's per-system picture changing with a move: fade (a cross-fade with the move) or cut.
```

#### Moves

```
move.kind | theme | word | slide, cut | slide | artwork@1, row@1, shelf@1, flip | Home and Shelf moves: slide (with a cross-fade) or cut.
move.ms | theme | whole number | 0..600 | 220 | artwork@1, row@1, shelf@1, flip | A move's length in milliseconds.
move.ease | theme | word | cubic-out, linear | cubic-out | artwork@1, row@1, shelf@1, flip | A move's easing.
move.pile | theme | whole number | 1..16 | 3 | artwork@1, row@1, shelf@1, flip | The steps a held key may run ahead of the picture.
fade_in_ms | theme | whole number | 0..2000 | 150 | all | Pictures that arrive after the screen is up fade in this long, in milliseconds; 0 none.
```

#### Icons

```
icon.<SYS> | theme | path | - | the menu's own icon | row@1 | A system's icon; _settings the Settings entry, _default a system without one.
icon.tint | theme | word | role, none | role | grid@1, row@1 | The menu's own icons: in text (role) or in their own colours (none).
icon.scale | theme | word | area, nearest | area | row@1 | How icons are scaled: area, or nearest for pixel art.
```

#### Home views

```
home.art.<SYS> | theme | path | - | - | artwork@1 | A system's artwork, scaled to the screen's height; _settings the Settings entry, _default a system without one.
home.art.scale | theme | word | area, nearest | area | artwork@1 | How artwork is scaled: area, or nearest for pixel art.
home.art.opacity | theme | opacity | 0..1 | 1 | artwork@1 | The artwork's opacity.
home.art.fit | theme | word | height | height | artwork@1 | How artwork fits its stripe.
home.logo.<SYS> | theme | path | - | the system's name | artwork@1 | A system's logo, fitted into the logo box.
home.stripe.opacity | theme | opacity | 0..1 | 1 | artwork@1 | The selected stripe's opacity.
home.stripe.opacity_other | theme | opacity | 0..1 | 0.5 | artwork@1 | The other stripes' opacity.
home.stripes.visible | size | decimal | 0.25..64 | 4.15 at 4:3, in proportion to the screen's shape | artwork@1 | How many stripes cross the screen.
home.icon.opacity_other | theme | opacity | 0..1 | 1 | row@1 | The other icons' opacity.
home.name.shadow | theme | other | on, off or an opacity 0..1 | artwork 0.55, row 0 | artwork@1, row@1 | A soft shadow under the system's name; on is 0.55.
home.status.clock | theme | word | apart, joined | list apart, grid apart, artwork apart, row joined | list@1, grid@1, artwork@1, row@1 | The clock apart (home.clock) or drawn in the status, first.
home.status.icons | theme | word | after, before | list after, grid after, artwork after, row before | list@1, grid@1, artwork@1, row@1 | The battery's, Wi-Fi and Bluetooth icons after or before the status's text.
home.cart.label | theme | word | none, game | none | row@1 | With the Shelf: each cart shows the label of the game its list opens on (game).
home.logo.x | size | length | 52px, or a share of the screen's width | 0.5 | artwork@1 | The logo box's centre.
home.logo.y | size | length | 52px, or a share of the screen's height | 0.5 | artwork@1 | The logo box's centre.
home.logo.w | size | length | 52px, or a share of the screen's width | 0.6 | artwork@1 | The logo box's width.
home.logo.h | size | length | 52px, or a share of the screen's height | 0.35 | artwork@1 | The logo box's height.
home.status.gap | size | length | 52px, or a share of the screen's width | list 0.0094, grid 0.0094, artwork 0.0094, row 0.015625 | list@1, grid@1, artwork@1, row@1 | Between the status's parts: the clock when joined, the text, the icons.
home.help.margin | size | length | 52px, or a share of the screen's width | artwork 0.0125, row 0.01875 | artwork@1, row@1 | The least room between the help's bar and the screen's edges.
home.info.margin | size | length | 52px, or a share of the screen's width | 0.0125 | artwork@1 | The least room between the name and count's bar and the screen's edges.
home.row.x | size | length | 52px, or a share of the screen's width | 0.225 | row@1 | The selected icon's centre.
home.row.y | size | length | 52px, or a share of the screen's height | 0.733 | row@1 | The icons' centre line.
home.row.step | size | length | 52px, or a share of the screen's width | 0.277 | row@1 | From one icon to the next.
home.icon.size | size | length | 52px, or a share of the screen's height | 0.26 | row@1 | The other icons' size.
home.icon.size_selected | size | length | 52px, or a share of the screen's height | 0.37 | row@1 | The selected icon's size.
```

#### Text items

```
<item>.visible | size | on/off | on, off | on; games.name and games.place off with list-preview@1 | list@1, grid@1, artwork@1, row@1, list-preview@1, shelf@1, flip | Drawn or not. With list-preview@1, games.name and games.place are drawn only with a pos.
<item>.pos | size | other | x y, two lengths | the view's place | list@1, grid@1, artwork@1, row@1, list-preview@1, shelf@1, flip | Where the item's origin point goes: x a share of the width or px, y of the height or px (of the area).
<item>.origin | theme | other | ox oy, two decimals 0..1 | 0 0 | list@1, grid@1, artwork@1, row@1, list-preview@1, shelf@1, flip | Which point of the item's box pos is: 0 0 its top left, 1 1 its bottom right, 0.5 0.5 its centre. With pos.
<item>.size | size | other | w, or w 0: a length | 0 | list@1, grid@1, artwork@1, row@1, list-preview@1, shelf@1, flip | The box's width: 0 fits the text (cut at the screen's edge); wider, the text is cut or aligned in it. With pos.
<item>.align | theme | word | left, centre, right | left | list@1, grid@1, artwork@1, row@1, list-preview@1, shelf@1, flip | The text in a box wider than it. With pos.
<item>.area | theme | word | screen, content | screen | list@1, grid@1, artwork@1, row@1, list-preview@1, shelf@1, flip | What pos is of: the screen, or the content between the title bar and the footer at the Text size in force.
<item>.colour | theme | other | a colour role or rrggbb | the view's | list@1, grid@1, artwork@1, row@1, list-preview@1, shelf@1, flip | The text's colour (the help's words; its buttons stay hint_key).
<item>.face | theme | other | body or a face's name | body | list@1, grid@1, artwork@1, row@1, list-preview@1, shelf@1, flip | body: the menu's font at the Text size; else a face (face.<face>.file), with font_size.
<item>.font_size | size | length | 52px, or a share of the screen's height | none: the menu's font | list@1, grid@1, artwork@1, row@1, list-preview@1, shelf@1, flip | The face's size at Text size Normal, 6..200 px; needed with a face.
<item>.font_size_large | size | length | 52px, or a share of the screen's height | its font_size | list@1, grid@1, artwork@1, row@1, list-preview@1, shelf@1, flip | The face's size at Text size Large, 6..200 px.
<item>.case | theme | word | as-is, upper | as-is | list@1, grid@1, artwork@1, row@1, list-preview@1, shelf@1, flip | The text's letter case.
<item>.pad | size | other | x y, two lengths | 0 0 with pos, else the view's | list@1, grid@1, artwork@1, row@1, list-preview@1, shelf@1, flip | Room left and right, above and below the text in its box (its bar). With pos.
<item>.bar | theme | opacity | 0..1 | the view's: 0.93 on artwork@1, else 0 | list@1, grid@1, artwork@1, row@1, list-preview@1, shelf@1, flip | A bar in panel under the item's box, at this opacity.
games.status.gap | size | length | 52px, or a share of the screen's width | 0.0125 | list-preview@1, shelf@1, flip | With games.status.pos: between the status's parts.
games.status.clock | theme | word | apart, joined | apart | list-preview@1, shelf@1, flip | With games.status.pos: the clock apart (games.clock) or drawn in the status, first.
games.status.icons | theme | word | after, before | before | list-preview@1, shelf@1, flip | With games.status.pos: the icons after or before the status's text.
```

#### List + preview

```
games.art.visible | size | on/off | on, off | on | list-preview@1 | The box art and the game's clip drawn or not.
games.art.box | size | other | x y w h, four decimals 0..1 (x + w and y + h at most 1) | the preview's top half | list-preview@1 | Where the box art and the clip go, as shares of the preview (the room right of the list between the bars, at the Text size in force); centred in it, at most 300 x 416 px.
games.rating.visible | size | on/off | on, off | on | list-preview@1 | The rating's five stars drawn or not (a game without a rating has none).
games.rating.box | size | other | x y w h, four decimals 0..1 (x + w and y + h at most 1) | a row one line of the synopsis's text high under the art | list-preview@1 | Where the year and the stars go, as games.art.box: the year, a dot, then five stars nine tenths as high as the box (less where they would not fit its width).
games.rating.align | theme | word | left, centre, right | left | list-preview@1 | The year and the stars in their box.
games.rating.colour | theme | other | a colour role or rrggbb | gold: f5c518 on a dark background, b07800 on a light one (made darker or lighter until 3:1) | list-preview@1 | The filled stars' colour (half a star: its left half).
games.rating.colour_empty | theme | other | a colour role or rrggbb | line | list-preview@1 | The empty stars' colour.
games.synopsis.visible | size | on/off | on, off | on | list-preview@1 | The synopsis drawn or not (a game without one has none).
games.synopsis.box | size | other | x y w h, four decimals 0..1 (x + w and y + h at most 1) | the preview under the stars | list-preview@1 | Where the synopsis goes, as games.art.box: wrapped to its width; a longer one scrolls by itself.
games.synopsis.colour | theme | other | a colour role or rrggbb | text, a fifth of the way to background (less where under 4.5:1) | list-preview@1 | The synopsis's colour.
games.synopsis.text_size | theme | word | small, body | small | list-preview@1 | The synopsis's and the year's text: small, a step smaller than the list's (10 x 20 px beside 12 x 24), or body, the list's; both at the Text size in force, in the menu's font.
games.year.visible | size | on/off | on, off | on | list-preview@1 | The release year before the stars drawn or not (a game without one has none).
games.year.colour | theme | other | a colour role or rrggbb | the synopsis's | list-preview@1 | The year's colour, and the dot between it and the stars.
```

#### Shelf

```
shelf.frame.w | size | length | 52px, or a share of the screen's width; at least 16 px | 0.5 | shelf@1, flip | The selected frame's width (its height from the frame's shape).
shelf.frame.h | size | length | 52px, or a share of the screen's height; at least 16 px | none | shelf@1, flip | With it, each frame fits the box shelf.frame.w x shelf.frame.h, its shape kept.
shelf.cover.w | size | length | 52px, or a share of the screen's width; at least 1 px | 0.4 | shelf@1, flip | The selected bare cover's width.
shelf.cover.h | size | length | 52px, or a share of the screen's height; at least 1 px | 0.42 | shelf@1, flip | The selected bare cover's height.
shelf.cover.fit | theme | word | fill, fit, natural, contain | fill | shelf@1, flip | A cover in its window: fill (cropped), fit (whole, panel round it), contain (whole, as large as fits) or natural (bare covers keep their shape, as large as fits the box, standing on the floor).
shelf.cover.anchor | theme | word | centre, top | centre | shelf@1, flip | Where fill crops and contain places a cover.
shelf.cover.max_aspect | theme | decimal | 0.25..8 | 1.8 | shelf@1, flip | natural: the box's width / height (its height is shelf.cover.h); a wider cover is fitted to its width.
shelf.cover.border | theme | whole number | 0..4 | 0 | shelf@1, flip | A border round bare covers, in border, in pixels.
shelf.cover.radius | size | length | 52px, or a share of the screen's width | 0 | shelf@1, flip | Rounded corners of covers and default labels without frame.<KEY>.label.radius, in pixels at the selected size.
shelf.cover.source | theme | other | label, boxart and screenshot: one or more, in order of preference | boxart | shelf@1, flip | Which picture goes in the cover window, the first of these a game has: the label scan (labels/ in the system's folder), the box art, the screenshot (screenshots/ there).
shelf.side.scale | theme | decimal | 0.1..1 | 0.7 | shelf@1 | The side carts' size against the selected one.
shelf.side.opacity | theme | opacity | 0..1 | 0.6 | shelf@1 | The side carts' opacity.
shelf.gap | size | length | 52px, or a share of the screen's width | 0.025 | shelf@1 | Between carts.
shelf.y | size | length | 52px, or a share of the screen's height | the cart, ledge and lines centred between the bars | shelf@1 | The selected cart's top.
shelf.ledge | theme | word | line, none | line | shelf@1 | A 3-pixel line under the row, in line.
shelf.marker | theme | word | bar, none | bar | shelf@1 | A bar under the selected cart, in accent.
shelf.label.name | theme | on/off | on, off | on | shelf@1, flip | The game's name on a default label.
frame.scale | theme | word | area, nearest | area | shelf@1, flip | How frames, labels and slots are scaled: area, or nearest for pixel art.
shelf.launch | theme | word | fade, insert, zoom | fade | shelf@1, flip | Starting a game: fade, insert (the cart slides into the slot) or zoom (the cover fills the screen).
shelf.launch.dir | theme | word | down, up | down | shelf@1, flip | insert: the way the cart goes.
shelf.launch.distance | size | length | 52px, or a share of the screen's height | until the cover window is in the slot | shelf@1, flip | insert: how far the cart goes.
shelf.launch.ms | theme | milliseconds | 80..250 | 200 | shelf@1, flip | The launch motion's length in milliseconds.
shelf.launch.ease | theme | word | linear, in, out, in-out | in | shelf@1, flip | The launch motion's easing.
shelf.return | theme | word | none, eject | none | shelf@1, flip | Coming back from a game: none, or eject (the cart rises out of the slot).
shelf.return.ms | theme | milliseconds | 80..400 | 220 | shelf@1, flip | The return motion's length in milliseconds.
shelf.slot.back | both | path | - | - | shelf@1, flip | The slot strip drawn under the cart. In a size section: made for that screen's width.
shelf.slot.front | both | path | - | - | shelf@1, flip | The slot's lip, drawn over the cart.
shelf.slot.plugged | both | path | - | - | shelf@1, flip | Drawn while the cart is in, before the fade.
shelf.slot.y | size | other | a length, or bottom (on the footer) | under the lines | shelf@1, flip | The slot strip's top.
shelf.open | theme | word | none, zoom | none | row@1, shelf@1, flip | Opening a game list from the row home view: none, or zoom (the home's cart grows into the Shelf's).
shelf.open.ms | theme | milliseconds | 150..400 | 250 | row@1, shelf@1, flip | zoom: the opening's length in milliseconds.
```

#### Frames

```
frame.<KEY>.picture | theme | path | - | - | shelf@1, flip | The cart's picture, with frame.<KEY>.cover.
frame.<KEY>.cover | theme | other | x y w h, whole numbers | - | shelf@1, flip | The cover window in the picture's pixels, at least 16 x 16.
frame.<KEY>.label | theme | path | - | the window in panel | shelf@1, flip | The default label: a picture filling the window.
frame.<KEY>.fit | theme | word | fill, fit, natural, contain | _default's with _default's frame, else shelf.cover.fit | shelf@1, flip | The key's own shelf.cover.fit.
frame.<KEY>.anchor | theme | word | centre, top | _default's with _default's frame, else shelf.cover.anchor | shelf@1, flip | The key's own shelf.cover.anchor.
frame.<KEY>.shape | theme | other | w:h, whole numbers 1..64 | - | shelf@1, flip | A bare window's shape for a key without a frame picture; with natural, its default label's shape.
frame.<KEY>.slot.back | theme | path | - | shelf.slot.back | shelf@1, flip | The key's own slot strip under the cart.
frame.<KEY>.slot.front | theme | path | - | shelf.slot.front | shelf@1, flip | The key's own slot lip over the cart.
frame.<KEY>.launch | theme | word | fade, insert, zoom | _default's with _default's frame, else shelf.launch | shelf@1, flip | The key's own launch motion.
frame.<KEY>.return | theme | word | none, eject | _default's with _default's frame, else shelf.return | shelf@1, flip | The key's own return motion.
frame.<KEY>.overlay | theme | path | - | - | shelf@1, flip | A picture of the frame's size drawn over the cover, untinted.
frame.<KEY>.tint | theme | colour | rrggbb | - | shelf@1, flip | Tints the frame picture (mid grey takes the colour; highlights and shadows stay).
frame.<KEY>.mask | theme | path | - | - | shelf@1, flip | A picture of the frame's size whose alpha is where the cover shows.
frame.<KEY>.sides | theme | path | - | - | shelf@1, flip | A grey picture of the frame's size drawn over it in the game's colour, with frame.<KEY>.sides.colours.
frame.<KEY>.sides.colours | theme | other | 1 to 8 colours rrggbb with commas between | - | shelf@1, flip | The colours of frame.<KEY>.sides: each game's name picks one, always the same.
frame.<KEY>.upright | theme | path | - | - | shelf@1, flip | A small picture drawn last, such as a joystick, with frame.<KEY>.upright.pos; in Flip it stands on the profile and faces the viewer.
frame.<KEY>.upright.pos | theme | other | x y, whole numbers | - | shelf@1, flip | The upright picture's top left in the frame picture's pixels.
frame.<KEY>.source | theme | other | label, boxart and screenshot: one or more, in order of preference | _default's with _default's frame, else shelf.cover.source | shelf@1, flip | The key's own shelf.cover.source.
frame.<KEY>.label.radius | theme | whole number | 0..255 | _default's with _default's frame, else shelf.cover.radius | shelf@1, flip | The label window's corner radius in the frame picture's pixels; at most half the cover window.
frame.<KEY>.label.text | theme | other | auto, a colour rrggbb or a colour role (text, text_dim, background, panel, accent, selected_text) | auto | shelf@1, flip | The default label's text colour: auto (text or background, whichever reads better), rrggbb or a role.
frame.<KEY>.label.align | theme | word | centre, left | _default's with _default's frame, else centre | shelf@1, flip | The default label's text alignment.
frame.<KEY>.label.area | theme | other | x y w h in the label picture's pixels | the whole label | shelf@1, flip | Where the game's name goes on the default label picture.
```

#### Flip

```
shelf.flip | theme | word | off, on, default | off | shelf@1 | The theme offers Flip (Settings > Game list): on; default also makes Flip the game list until the person chooses.
frame.<KEY>.flip.depth | theme | decimal | 0..1 | _default's with _default's frame, else 0 | flip | The cart's thickness as a share of its width.
frame.<KEY>.flip.edge | theme | word | flat, round, band | _default's with _default's frame, else flat | flip | The side's shape.
frame.<KEY>.flip.colour | theme | word | edge, rows | _default's with _default's frame, else edge | flip | The side's colour: the face's edge, or row by row from it.
frame.<KEY>.flip.mirror | theme | decimal | 0..0.5 | _default's with _default's frame, else 0 | flip | In the left stack the face's left strip shows its right strip mirrored, this share of the width.
frame.<KEY>.flip.shown | theme | decimal | 0..1 | _default's with _default's frame, else 0.1 | flip | The share of a stacked cart's face shown past the cart in front.
frame.<KEY>.flip.recess | theme | other | y0 x1 y1 inside the frame picture, then a share of the thickness 0..1 | _default's with _default's frame, else none | flip | A slot at each lower corner of the side, in the frame picture's pixels, its depth a share of the thickness.
frame.<KEY>.flip.profile | theme | other | 2 to 12 points "row depth" with commas between: rows from 0 down to 1, depths 0..1 | _default's with _default's frame, else none | flip | The front's shape seen from the side, top to bottom: rows as shares of the frame's height, depths as shares of its width.
```

#### Reserved (do not use: warned about and ignored)

```
<item>.z
<item>.rotation
<item>.text
```

#### Old names (do not use: warned about and ignored; write the new key instead)

```
home.clock.x -> home.clock.pos
home.clock.y -> home.clock.pos
home.clock.pad_x -> home.clock.pad
home.clock.pad_y -> home.clock.pad
home.status.right -> home.status.pos with home.status.origin = 1 0.5
home.status.y -> home.status.pos with home.status.origin = 1 0.5
home.status.pad_x -> home.status.pad
home.status.pad_y -> home.status.pad
home.help.x -> home.help.pos
home.help.bottom -> home.help.pos with home.help.origin = 0 1
home.help.pad_x -> home.help.pad
home.help.pad_y -> home.help.pad
home.help.align -> home.help.origin (0.5 1: centred on pos)
home.name.x -> home.name.pos
home.name.y -> home.name.pos
home.name.w -> home.name.size
home.count.x -> home.count.pos
home.count.y -> home.count.pos
home.info.y -> home.info.pos with home.info.origin = 0.5 0
home.info.pad_x -> home.info.pad
home.info.pad_y -> home.info.pad
home.bar.opacity -> home.clock.bar, home.status.bar, home.help.bar, home.info.bar
font.home_name.face -> home.name.face
font.home_name.case -> home.name.case
font.home_name.size -> home.name.font_size
font.home_name.size_large -> home.name.font_size_large
font.home_count.face -> home.count.face
font.home_count.case -> home.count.case
font.home_count.size -> home.count.font_size
font.home_count.size_large -> home.count.font_size_large
font.home_info.face -> home.info.face
font.home_info.case -> home.info.case
font.home_info.size -> home.info.font_size
font.home_info.size_large -> home.info.font_size_large
font.home_help.face -> home.help.face
font.home_help.case -> home.help.case
font.home_help.size -> home.help.font_size
font.home_help.size_large -> home.help.font_size_large
font.home_status.face -> home.status.face and home.clock.face
font.home_status.case -> home.status.case and home.clock.case
font.home_status.size -> home.status.font_size and home.clock.font_size
font.home_status.size_large -> home.status.font_size_large and home.clock.font_size_large
shelf.name -> games.name.visible
shelf.position -> games.place.visible
```
<!-- end of generated (keys) -->

Notes on the keys:

- Colour roles not given are worked out from the ones given: give at least `background`, `text` and `accent`, and
  usually `panel` and `line`. `text_dim` is the secondary text (counts, the clock, values); `hint_key` the button names
  in hints; `selected_text` the text on the selected row.
- `font.body` is the menu's own font for lists and Settings. A face (`face.<face>.file`) is a font file of the theme's
  own, for the title bar and the text items; it always needs a size (`font.title_bar.size`, `<item>.font_size`).
- Text items (`<item>.*`) move and style ten texts. Without `<item>.pos` an item stays in its view's own place and
  only `visible`, `colour`, `face`, `font_size`, `font_size_large`, `case` and `bar` apply. Room for moved text:
  plenty on the `row@1` and `artwork@1` systems pages and on the Shelf; on `list@1`, `grid@1` and `list-preview@1` the
  lists fill the screen between the title bar and the footer, so a moved item fits only in the title bar's right end
  (with that screen's clock and status moved or hidden) or not at all. So text in a corner of a game list (such as
  "5/11" bottom right) needs `view.games = shelf@1`.
- `list-preview@1` draws the selected game's box art (or its clip) in the top half of the room right of the list,
  under it one row with its release year, a dot and its rating as five stars ("1995 · ★★★★★"), and its synopsis below
  them, straight on the background. `games.art.*`, `games.rating.*`, `games.year.*` and `games.synopsis.*` hide a
  part, colour it, or place it elsewhere in that room: a box `x y w h` in shares of the room (`games.art.box = 0 0 1
  0.6`), so it fits at every screen size and text size; the year goes in the stars' box. Without the theme's own
  colours the stars are gold and the year and synopsis a little dimmer than `text`, each readable on the background.
  The year and synopsis are a step smaller than the list's text unless `games.synopsis.text_size = body`. A game
  without box art, a year, a rating or a synopsis shows nothing in that part.
- `origin` says which point of the item's box `pos` places: `0 0` top left (the default), `1 0` top right, `0 1`
  bottom left, `1 1` bottom right, `0.5 0.5` centre. To put text in a bottom right corner: `pos = 0.97 0.98` with
  `origin = 1 1`.
- `area = content` makes `pos` a share of the room between the title bar and the footer (at the user's text size), so
  "just above the footer" stays right at Large text: `pos = 0.97 1` with `origin = 1 1`.

## 6. Systems

<!-- generated by scripts/gen_theme_docs.py (systems): do not edit -->
| Key | Name | ES-DE name (`${system.theme}`) |
| --- | --- | --- |
| `GBA` | Game Boy Advance | `gba` |
| `GBC` | Game Boy Color | `gbc` |
| `GB` | Game Boy | `gb` |
| `SGB` | Super Game Boy | `sgb` |
| `NES` | Nintendo (NES) | `nes` |
| `SNES` | Super Nintendo | `snes` |
| `N64` | Nintendo 64 | `n64` |
| `MD` | Mega Drive | `megadrive` |
| `SMS` | Master System | `mastersystem` |
| `GG` | Game Gear | `gamegear` |
| `SG1000` | SG-1000 | `sg-1000` |
| `SEGACD` | Mega-CD / Sega CD | `segacd` |
| `32X` | 32X | `sega32x` |
| `DC` | Dreamcast | `dreamcast` |
| `PS` | PS1 | `psx` |
| `PSP` | PSP | `psp` |
| `PCE` | PC Engine | `pcengine` |
| `ARCADE` | Arcade | `arcade` |
| `NEOGEO` | Neo Geo | `neogeo` |
| `NGP` | Neo Geo Pocket | `ngp` |
| `NGPC` | Neo Geo Color | `ngpc` |
| `WSC` | WSC | `wonderswancolor` |
| `WS` | WS | `wonderswan` |
| `SUPA` | Watara SV | `supervision` |
| `A2600` | Atari 2600 | `atari2600` |
| `LYNX` | Atari Lynx | `atarilynx` |
| `PKM` | Pokémon Mini | `pokemini` |
| `PICO8` | PICO-8 (fake-08) | `pico8` |
| `PORTS` | Ports | `ports` |
<!-- end of generated (systems) -->

Which pictures the screens look for, per system:

| Screen | Keys | Size and fit |
| --- | --- | --- |
| Systems page, `row@1` | `icon.<SYS>` | Fitted into a square of `home.icon.size` (the selected one `home.icon.size_selected`), shape kept |
| Systems page, `artwork@1` | `home.art.<SYS>`, `home.logo.<SYS>` | Artwork scaled to the screen's height; the logo fitted into the logo box |
| Systems page, `list@1`, `grid@1` | none | The menu's own icons |
| A system's game lists, and the systems page while it is selected (every home view: `row@1` cross-fades by default, the others cut) | `background.picture.<SYSTEM>`, else `background.system` | Scaled to cover the screen |
| The Shelf (`shelf@1`) | `frame.<KEY>.*` | The frame scaled to `shelf.frame.w` |

- `_settings` is the Settings entry on the systems page (`icon._settings`, `home.art._settings`).
- `_default` is every system's that has no key of its own (`icon._default`, `home.art._default`,
  `frame._default.*`). It does not cover `_settings`.
- `_folder` is a folder in a game list on the Shelf.
- `row@1` and `artwork@1` warn for every system without its picture when there is no `_default` one, and for
  `_settings` without its own. The Shelf warns for every system with no frame (its own or `_default`'s), no shape
  and no natural fit: its covers are drawn bare.
- A cover is the first picture of `shelf.cover.source` (or `frame.<KEY>.source`) the game has. An arcade game has no
  box: its box art is a flyer. A cabinet drawn as Arcade's frame shows the game on its screen with
  `frame.ARCADE.source = screenshot, boxart` and `frame.ARCADE.fit = contain` (upright games stand on black).
- Parts in a colour of each game's own (a cabinet's side panels): `frame.<KEY>.sides` is a grey picture of the
  frame's size, clear where the frame stays as it is, and `frame.<KEY>.sides.colours` lists one to eight colours. A
  game's name picks its colour, the same in every view; mid grey takes the colour, as with `frame.<KEY>.tint`. A
  system's icon on the systems page is best drawn in the first of them. Each colour holds a frame picture of its own
  in memory (section 8, the decoded limit).
- `frame.<KEY>.upright` is a small picture of something that stands on the frame (a joystick), drawn over everything,
  its top left at `frame.<KEY>.upright.pos` in the frame picture. Leave it out of the frame picture itself.
- In Flip a cart is its picture with straight sides as deep as `frame.<KEY>.flip.depth`. For another shape give
  `frame.<KEY>.flip.profile`, the front seen from the side as points `row depth`, top to bottom: the row a share of the
  picture's height, the depth a share of its width measured back from the foremost part. The picture is bent along
  these points, so facing front it looks as drawn; `flip.depth` is where the back is. Two points at one row are a
  step. A cabinet: `0 0.19, 0.23 0.19, 0.27 0.28, 0.74 0.25, 0.9 0, 1 0` with a depth of 0.6 (the marquee, its
  underside, the screen leaning back, the control panel coming forward, its front). The side panels are plain, in the
  game's colour (else the picture's edge colour), and the upright picture turns to face the viewer. Such a cart may be
  drawn up to 6 % smaller in Flip where one more then fits beside it.
- A Shelf of box art without frames: `shelf.cover.fit = natural`. Every cover keeps its shape inside the box
  `shelf.cover.max_aspect` x `shelf.cover.h` by `shelf.cover.h` (tall boxes as tall as it, wide ones as wide) and
  stands on the row's floor; `frame.<KEY>.shape` gives a system's default label (a game without a cover) its shape
  in that box.
- `background.system` names one picture per system with a pattern: `${system}` is the key (`GBA`),
  `${system.theme}` the ES-DE name (`gba`, `megadrive`), `${size}` the size (`720x540`). It needs a file for every
  system, or it warns. To give only some systems their own picture, use `background.picture.<SYSTEM>` lines instead.

## 7. Pictures and fonts

- Pictures: PNG (8-bit, with or without transparency) or JPEG (baseline, not progressive). At most 4096 x 4096 and
  16 MB a file. Never SVG, WebP or GIF: convert them to PNG first.
- Background pictures are made opaque: their transparent parts show `colour.background`.
- Icons, artwork, logos and frames keep their transparency.
- Pictures are scaled once per size by the converter: smoothly when made smaller or larger, or pixel by pixel for
  pixel art with `background.scale`, `icon.scale`, `home.art.scale` or `frame.scale` set to `nearest`.
- `background.dim` mixes background pictures towards `colour.background` (0 none, 1 all the colour), which is how a
  busy or bright picture is made readable (section 9).
- Fonts: TrueType or OpenType files (`.ttf`, `.otf`), at most 8 MB. A face draws the characters U+0020 to U+00FF
  (English and Western European languages). A pixel font is sharp at whole multiples of its pixel with
  `face.<face>.grid`.
- A font's licence must allow it to be shared: the SIL Open Font License (OFL-1.1) is usual; include its text.

## 8. Limits

<!-- generated by scripts/gen_theme_docs.py (limits): do not edit -->
| Limit | Value |
| --- | --- |
| The format this converter reads | 2 |
| The theme's id (its folder's name) | 1-32 of a-z 0-9 - |
| theme.name as Settings shows it | 24 characters |
| theme.txt | 64 KB |
| A line of theme.txt | 400 bytes |
| Sections, [theme] included | 64 |
| Files the handheld watches for changes (a change rebuilds the theme) | 256 |
| The theme's files together | 64 MB |
| A picture file | 16 MB |
| A picture's width and height | 4096 pixels |
| A font file | 8 MB |
| Faces (face.<face>.file) | 16 |
| Faces in use | 8 |
| The built theme for one screen size | 96 MB |
| Pictures and fonts in the built theme for one size | 512 |
| A size's pictures, decoded (per-system backgrounds count 6 screens at most) | 48 MB |
| The same on a screen of more pixels than 720x720 | 64 MB |
| Different per-system background pictures in one size | 64 |
| Per-system background pictures the menu holds at once | 5 |
<!-- end of generated (limits) -->

## 9. Readability

The converter refuses a theme whose text does not read well. Contrast is the WCAG ratio of the two colours' relative
luminance.

- Text colours (`text`, `text_dim`, `title_text`, `warning`, `hint_key`) need 4.5:1 on `background` and on `panel`,
  and `selected_text` on `selected_row`.
- Icon colours (`status`, `charging`, `battery_low`) need 3:1 on `background` and `panel`. `line` under 3:1 on
  `background` is a warning.
- A background picture (each per-system one too): for each of `text`, `text_dim`, `title_text`, `warning` and
  `hint_key`, at most 2 % of the picture's pixels may read under 4.5:1 with it. The picture is checked as each size
  uses it: scaled and cut to that screen, after `background.dim`, all of it (not only where text is).
- A moved text item's own colour must read on what is under it, its bar included.
- When a picture fails: raise `background.dim` (0.3 to 0.5 usually works), choose a lighter text on a dark picture
  (or the reverse), or set `colour.hint_key` and `colour.text_dim` to colours that read on the picture. The refusal
  names the colour, the picture and the share: `readability: hint_key 7c89ff on art/bg/snes.png at 720x540: 5.02 % of
  its pixels under 4.5:1 (2 % allowed)`.

## 10. Example: the starter theme

A small theme with every line explained: `row@1` systems page with the Game Boy Advance's own icon and a `_default`
one for the rest, `list-preview@1` game lists, one background for every screen and two systems' own, moved text. Its
folder holds `art/bg/plain.png`, `art/bg/gba.png`, `art/bg/snes.png`, `art/icons/gba.png`, `art/icons/default.png`,
`art/icons/settings.png` and `LICENSE.txt`.

<!-- generated by scripts/gen_theme_docs.py (starter): do not edit -->
```
# Starter: a small PaperPlane theme to copy and change. Every line is explained; the full list of keys is in
# theme-keys.md (in the theme kit) and on the website's Theme keys page.
#
# How this file works:
# - One "key = value" a line. A line starting with "#" is a comment. A comment must have a line of its own: text
#   after a value is part of the value.
# - Lines before any section, or under [theme], hold the theme's keys and every screen size's default.
#   [size WxH] and [shape W:H] sections below hold keys for one screen size or shape.
# - Lengths are a share of the screen (0.5 is half its width, or half its height) or pixels (52px).
# - Colours are six hex digits, rrggbb, without "#".
#
# To try it: copy this folder to GAMES/PaperPlane/themes/ on the card (the folder's name is the theme's id: a-z, 0-9
# and "-"), then choose it in Settings > Appearance > Theme. Preview it on a computer first with the theme kit's
# preview tool: python3 tools/theme_preview.py path/to/starter

[theme]
format = 2

# What Settings shows (at most 24 characters), who made it and under which licence. Change all three in your copy.
theme.name = Starter
theme.version = 1
theme.author = PaperPlane
# CC0-1.0: free to copy, change and share without asking. Use the licence of your own art (an SPDX name).
theme.licence = CC0-1.0
theme.licence_file = LICENSE.txt
theme.credits.1 = Pictures drawn by make_art.py (CC0-1.0)
# The scraped artwork the theme works best with, labels or boxart: choosing the theme in Settings then says so, and
# that the Scraper downloads it. Without it, nothing is said.
# theme.uses = boxart

# The views: the systems page as a row of icons under the selected system's name, and every game list as names on
# the left with the game's box art, rating and synopsis on the right.
view.home = row@1
view.games = list-preview@1
# For the Shelf (a row of covers) instead, write shelf@1 above. Give it a frame picture for every system with
# frame._default.picture and frame._default.cover (or one per system), or its covers are drawn bare, with a warning.

# Colours. The ones not given here are worked out from these (the converter's report lists the result).
colour.background = 141828
# Bars and dialogs.
colour.panel = 222842
colour.text = eef0f8
# The selected row, the line under the title bar, the grid's selection.
colour.accent = 5b6cff
# Button names in the hints ("A" in "A Play"). Worked out from accent when not given; set here so it reads well on
# every background picture below.
colour.hint_key = c8ceff
# Scroll bars and rules: at least 3:1 against the background.
colour.line = 6a7090

# The menu's font for lists and Settings: classic, rounded, recursive, ubuntu or departure.
font.body = ubuntu

# The title bar and footer drawn straight on the background (none) rather than on a bar (filled); the selected row
# with rounded ends.
chrome.bars = none
chrome.row = rounded

# The game list's right side: the box art (or the game's clip) in its top half, then the release year and the rating's
# five stars on one row, then the synopsis. Without colours of the theme's own the stars are gold and the year and
# synopsis a little dimmer than the text; both in a text a step smaller than the list's (games.synopsis.text_size =
# body for the list's own). Each part can be hidden (games.year.visible = off) or placed elsewhere on that side
# (games.art.box = x y w h, shares of it).
games.synopsis.text_size = small

# Backgrounds. One picture for every screen, and two systems with their own: the Game Boy Advance and the Super
# Nintendo show their picture on their game lists, and on the systems page while they are selected. Every other
# system keeps the plain one.
background.picture = art/bg/plain.png
background.picture.GBA = art/bg/gba.png
background.picture.SNES = art/bg/snes.png
# One line can name a picture for every system instead, by the system's key (${system}: GBA) or its ES-DE name
# (${system.theme}: gba). It needs a picture for every system, or the converter warns:
#   background.system = art/bg/${system.theme}.png
# Mix the pictures a fifth of the way towards the background colour, so text reads on them.
background.dim = 0.2

# The systems page's icons: the Game Boy Advance's own, one for every other system (_default) and one for the
# Settings entry (_settings). Add an icon.<SYS> line for each system that should have its own (system keys: GBA,
# SNES, PS ...). Any size works, square is best; PNG with transparency.
icon.GBA = art/icons/gba.png
icon._default = art/icons/default.png
icon._settings = art/icons/settings.png

# Moved text on the systems page. pos is where the text's box goes (x, y); origin is which point of the box that is
# (0 0 its top left, 1 1 its bottom right).
# The system's name near the top left, on a bar in the panel colour at 70 % opacity, with room round the text.
home.name.pos = 0.06 0.10
home.name.pad = 12px 6px
home.name.bar = 0.7
# The game count under it, in the dimmer text colour, its text in line with the name's.
home.count.pos = 0.06 0.20
home.count.pad = 12px 0px
home.count.colour = text_dim
# The button help in the bottom right corner.
home.help.pos = 0.97 0.98
home.help.origin = 1 1

# The square screen has more room above the row: the name and count a little lower there. A [size] section's keys
# apply to that size only; the [theme] values above stay for every other size.
[size 720x720]
home.name.pos = 0.06 0.16
home.count.pos = 0.06 0.24
```
<!-- end of generated (starter) -->

## 11. Example: a fuller theme

A face (`fonts/ChangaOne-Italic.ttf`), a background for every system found by its ES-DE name, an icon for every
system, the Shelf with one tinted cartridge frame for all systems, and moved text on the systems page and the Shelf.
Its folder holds `art/bg/<ES-DE name>.png` for all 25 systems, `art/bg/plain.png`,
`art/icons/<system key in lower case>.png`, `art/frames/cart.png`, the font, `OFL-ChangaOne.txt`, `LICENSE.txt` and
`README.txt`.

<!-- generated by scripts/gen_theme_docs.py (full): do not edit -->
```
# Example: a fuller PaperPlane theme. A row of system icons on the systems page, a background picture for every
# system, a font of its own for titles, moved text, and game lists on the Shelf in a cartridge frame. The starter
# theme explains the basics; theme-keys.md lists every key.

[theme]
format = 2
theme.name = Example
theme.version = 1
theme.author = PaperPlane
# Two licences: the theme's own files, and the font's.
theme.licence = CC0-1.0 AND OFL-1.1
theme.licence_file = README.txt
theme.credits.1 = Pictures drawn by make_art.py (CC0-1.0)
theme.credits.2 = Changa One by Eduardo Tunni (OFL-1.1, OFL-ChangaOne.txt)
# The Shelf shows the games' box art: choosing the theme in Settings would say it works best with it.
# theme.uses = boxart

view.home = row@1
view.games = shelf@1

# Warm dark colours; the others are worked out from these.
colour.background = 1e1a16
colour.panel = 2e2721
colour.text = f4ece0
colour.text_dim = c2b6a4
colour.accent = c4562a
colour.line = 8a7a66
colour.hint_key = f2b48a

font.body = rounded

# A face: a font file of the theme's own, named "title" here. The title bar and the system's name use it; a face
# always needs a size (a share of the screen's height, or px), at Text size Normal and at Large.
face.title.file = fonts/ChangaOne-Italic.ttf
font.title_bar.face = title
font.title_bar.size = 0.065
font.title_bar.size_large = 0.08

chrome.bars = filled
chrome.title_line = none
chrome.row = rounded

# A background for every system, found by its ES-DE name: art/bg/gba.png, art/bg/megadrive.png and so on. The
# system's game lists use it, and the systems page while it is selected (a cross-fade as the row moves). Every other
# screen uses the plain one.
background.picture = art/bg/plain.png
background.system = art/bg/${system.theme}.png
background.dim = 0.15
background.change = fade

# The systems page's icons, one a system; _settings is the Settings entry.
icon.GBA = art/icons/gba.png
icon.GBC = art/icons/gbc.png
icon.GB = art/icons/gb.png
icon.SGB = art/icons/sgb.png
icon.NES = art/icons/nes.png
icon.SNES = art/icons/snes.png
icon.N64 = art/icons/n64.png
icon.MD = art/icons/md.png
icon.SMS = art/icons/sms.png
icon.GG = art/icons/gg.png
icon.SG1000 = art/icons/sg1000.png
icon.SEGACD = art/icons/segacd.png
icon.32X = art/icons/32x.png
icon.DC = art/icons/dc.png
icon.PS = art/icons/ps.png
icon.PSP = art/icons/psp.png
icon.PCE = art/icons/pce.png
icon.ARCADE = art/icons/arcade.png
icon.NEOGEO = art/icons/neogeo.png
icon.NGP = art/icons/ngp.png
icon.NGPC = art/icons/ngpc.png
icon.WSC = art/icons/wsc.png
icon.WS = art/icons/ws.png
icon.SUPA = art/icons/supa.png
icon.A2600 = art/icons/a2600.png
icon.LYNX = art/icons/lynx.png
icon.PKM = art/icons/pkm.png
icon.PICO8 = art/icons/pico8.png
icon.PORTS = art/icons/ports.png
icon._settings = art/icons/_settings.png

# The systems page's text: the name large in the title face, in capitals, with the game count under it.
home.name.face = title
home.name.font_size = 0.09
home.name.font_size_large = 0.1
home.name.case = upper
home.name.pos = 0.06 0.12
home.name.size = 0.88
home.count.pos = 0.06 0.26
home.count.colour = text_dim

# The Shelf: covers on a row, the selected one in the middle, each in a cartridge. _default's frame is every
# system's that has none of its own (frame.GBA.picture and so on would give one its own); its cover window is a
# rectangle of the picture, in its pixels. The tint colours the frame's grey.
# The selected cart fits a box half the screen's height (its shape kept), its neighbours three quarters of its size.
shelf.frame.w = 0.5
shelf.frame.h = 0.5
shelf.side.scale = 0.75
shelf.side.opacity = 0.6
frame._default.picture = art/frames/cart.png
frame._default.cover = 28 56 184 208
frame._default.tint = 8a6f55

# Moved text on the Shelf: the game's place ("5/11") at the bottom right, just above the footer at either text size
# (area = content: pos is a share of the room between the title bar and the footer); the name stays under the carts,
# in capitals.
games.place.pos = 0.97 1
games.place.origin = 1 1
games.place.area = content
games.place.align = right
games.place.colour = text_dim
games.name.case = upper

# The square screen: the name and count lower, closer to the row.
[size 720x720]
home.name.pos = 0.06 0.2
home.count.pos = 0.06 0.32
```
<!-- end of generated (full) -->

## 12. Common mistakes

Each with what the converter says (`warning:` lines are ignored keys; `refused:` stops the theme):

| Mistake | Converter says | Right |
| --- | --- | --- |
| `#` in a colour | `colour.background = #141828: a colour rrggbb (the default is used)` | `colour.background = 141828` |
| A comment after a value | `background.dim = 0.3 # light: an opacity 0..1 (the default is used)` | The comment on its own line |
| A system key in lower case | `icon.gba: no such system (ignored)` | `icon.GBA` |
| A misspelt key | `colour.textt: unknown key (ignored)` | Only keys from section 5 |
| A per-theme key in a size section | `colour.panel: a per-theme key in a size or shape section (ignored)` | Move it to `[theme]` |
| `center` | `home.name.align = center: not one of its words (the default is used)` | `centre` |
| A face's size without a face | `home.name.font_size: needs a face (ignored)` | Add `home.name.face = <face>` and `face.<face>.file` |
| A face without a size | `font.title_bar.face without font.title_bar.size at 640x480 (the menu's font is used)` | Add `font.title_bar.size` |
| `origin`, `size`, `align` or `pad` without `pos` | `games.place.origin: needs games.place.pos (ignored)` | Add `<item>.pos` |
| One number for `pos` | `home.count.pos = 0.5: x y, two lengths (the default is used)` | `home.count.pos = 0.06 0.5` |
| A section header not understood | `a section not understood: [size 720*540] (its lines are ignored)` | `[size 720x540]` |
| No author or licence | `no theme.author` | `theme.author`, `theme.licence` |
| `line` too close to the background | `readability: line 555966 on background 141828 is 2.52:1 (3:1 advised for scroll bars)` | A lighter `colour.line` on a dark background |
| A system without its picture (`row@1`, `artwork@1`) | `no icon for: GBA GBC ... (the fallback is drawn)` | `icon._default` for the systems without their own, and `icon._settings` |
| The Shelf without frames | `Shelf: no frame or shape for: ... (bare covers)` | `frame._default.picture` and `.cover` (or `shelf.cover.fit = natural`, bare on purpose) |
| A `background.system` pattern with files missing | `background.system: no picture for: SG1000, SUPA (the theme's background is used)` | A file for every system, or `background.picture.<SYSTEM>` lines |
| Text on a busy picture | `refused: readability: text ... on art/bg/x.png ...: 6.1 % of its pixels under 4.5:1 (2 % allowed)` | Raise `background.dim` (section 9) |
| Moved text in a full screen | `refused: 720x480 at Text size Large, language en: games.place reaches the footer's hints` | Another place (section 5 notes), or `area = content` with `origin` |
| `[shape 4:3]` alone, meant for one size | every size uses it | `[size WxH]` |
| A key from another menu (ES-DE XML, other frontends) | `unknown key (ignored)` | Only keys from section 5 |

Also:

- Each picture's path must match the file's name exactly, folders included.
- A picture for one size goes in that `[size]` section; a `px` value means pixels of the size being built.
- The theme's name (`theme.name`) shows in Settings: at most 24 characters.
- Do not use art the user has no right to share: logos, box art, screenshots and photos usually belong to someone
  else (section 14).

## 13. Testing

On a computer, with the PaperPlane theme kit (Python 3 and a C compiler). If you cannot run it yourself, give the
user this command and ask for its report:

```
python3 tools/theme_preview.py path/to/my-theme
```

It converts the theme for each screen size as the handheld does, prints the report and writes
`out/preview/<id>/index.html`: the report, then pictures of the main screens per size and text size. `--all-sizes`
adds the optional sizes; `--watch` runs again whenever a file changes. Exit status: 0 every size built, 1 a size
refused, 2 an error.

The report and `errors.txt`: on the handheld, a theme that cannot be opened leaves `errors.txt` in its folder. Its
first line is `reason: <word>`, then the converter's report:

```
reason: contrast
ppthemec 1: my-theme
warning: theme.txt:12: colour.textt: unknown key (ignored)
refused: readability: text_dim 8a94a0 on the background picture at 720x540: 5.62 % of its pixels under 4.5:1 (2 % allowed)
result: refused
```

- `warning: theme.txt:<line>: <key>: ...`: the line was ignored, its default used. Fix every warning.
- `refused: ...`: why the theme, or one size of it, cannot be used.
- `result: built` or `result: refused`.

What the handheld's Settings > Appearance > Theme row says:

<!-- generated by scripts/gen_theme_docs.py (reasons): do not edit -->
| errors.txt `reason:` | The Theme row on the device | Meaning |
| --- | --- | --- |
| `other` | Can't open theme | Any other refusal. |
| `format` | Can't open theme (Update PaperPlane) | theme.txt asks for a newer format than this PaperPlane reads. |
| `contrast` | Can't open theme (Low contrast) | A colour does not read well enough on what it is drawn on (a readability rule). |
| `layout` | Can't open theme (Doesn't fit screen) | Text would not fit or would overlap at this screen size, at Normal or Large text. |
| `size` | Can't open theme (Too large) | A file, the theme or a built size is over its limit. |
| `read` | Can't open theme (Read error) | theme.txt could not be read. |
| (none: the converter crashed) | Can't open theme (Damaged file) | The converter stopped on a file it could not read safely (a damaged picture or font). |
<!-- end of generated (reasons) -->

While the theme is being built for the screen, a box says "Preparing theme" with its progress (B hides it) and the row
says "Preparing...". A refused theme leaves the menu's own look on screen.

## 14. Licence and credits

- `theme.author`: the author's name. `theme.licence`: an SPDX licence expression for everything in the folder:
  `CC0-1.0`, `CC-BY-4.0`, `MIT`, `CC-BY-NC-SA-4.0 AND OFL-1.1`. `custom` needs `theme.licence_file`.
- `theme.licence_file`: the licence's text in the folder (`LICENSE.txt`); copied with the theme. Needed with
  `custom`; with an SPDX licence, add it when you have the licence's official text, else leave the key out and tell the
  user to add the text (never write a licence from memory).
- `theme.credits.1`, `theme.credits.2` ...: one line each for fonts, art and the theme it is based on.
- `theme.noncommercial = on` when the theme may not be used commercially; it is on by itself when the licence has
  `-NC`.
- `theme.source`: where the theme can be found (a URL).
- `theme.uses = labels` or `boxart` when the theme looks its best with that scraped artwork (the Shelf showing label
  scans, say): choosing the theme in Settings then says so, and that the Scraper downloads it. Leave it out otherwise.
  With `labels` and a `frame.ARCADE.source` that starts with `screenshot`, it names the screenshots for Arcade too.
- Use only pictures and fonts the user made or may share. Ask the user about the licence of each picture; do not
  guess. Console and game logos, box art, screenshots and photos of products usually belong to others.
