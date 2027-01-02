# Third-party components

The PaperPlane menu and its media helper are licensed under GPL-3.0-or-later; see `LICENSE`. Third-party components
keep their own licences. `third_party/pins.json` pins the menu's own sources; PaperPlane's package recipes pin
RetroArch and the cores.

The Snes9x, PicoDrive and ParaLLEl N64 cores and the Art Book Next theme are for non-commercial use only. They are
listed in `NONCOMMERCIAL.txt`; `PP_NONCOMMERCIAL=0` builds without them. Pixel theme's console icons: from Pixel
Perfect, permission requested (`PP_PIXEL=0` or `PP_NONCOMMERCIAL=0` builds without it).

## Menu and media helper

| Component | Licence | Source |
| --- | --- | --- |
| musl | MIT | https://musl.libc.org |
| QR Code generator | MIT | https://github.com/nayuki/QR-Code-generator |
| stb_image 2.34 and stb_truetype 1.28, in the theme converter `bin/ppthemec`; stb_image's inflate in the menu, `bin/pp-menu` (`third_party/stb/`) | MIT or public domain (`third_party/stb/LICENSE`) | https://github.com/nothings/stb |
| LZ4 1.10.0 compressor (`lz4.c`, `lz4hc.c`), in the theme converter and the media helper's cover cache (`third_party/lz4/`) | BSD-2-Clause (`third_party/lz4/LICENSE`) | https://github.com/lz4/lz4 |
| RAOfflineProxy 3.3.0-alpha1 at d37fb03b30e7711f636d6a06a994423884ab8430, ported to C as `bin/pp-raproxy` (`src/raproxy/`) | GPL-3.0 | https://github.com/misantronic/RAOfflineProxy |
| Spleen font | BSD-2-Clause | https://github.com/fcambus/spleen |
| Noto Sans SC 2.004 Regular, as 1-bit glyphs (`fonts/cjk-sc.bin` beside the menu, a separate file; and the four glyphs of 简体中文 in the menu) | OFL-1.1 (`fonts/OFL-NotoSansSC.txt`) | https://github.com/notofonts/noto-cjk |
| Rounded M+ 1m Medium (Rounded M+ 20150529, a modification of M+ OUTLINE FONTS), as anti-aliased glyphs (`fonts/rounded.bin` beside the menu, a separate file: Settings > Appearance > Font, Rounded) | M+ FONT LICENSE (`fonts/LICENSE-RoundedMplus.txt`) | http://jikasei.me/font/rounded-mplus/ |
| Recursive Mono Casual Medium 1.085, as anti-aliased glyphs (`fonts/recursive.bin` beside the menu, a separate file: Font, Recursive) | OFL-1.1 (`fonts/OFL-Recursive.txt`) | https://github.com/arrowtype/recursive |
| Ubuntu Mono Bold 0.83, as anti-aliased glyphs, named Ubuntu Mono derivative PaperPlane (`fonts/ubuntu-mono-derivative-paperplane.bin` beside the menu, a separate file: Font, Ubuntu) | Ubuntu Font Licence 1.0 (`fonts/LICENCE-UbuntuFont.txt`, with its copyright notice) | https://design.ubuntu.com/font |
| Departure Mono 1.500, as 1-bit glyphs at whole multiples of its pixel grid (`fonts/departure.bin` beside the menu, a separate file: Font, Departure) | OFL-1.1 (`fonts/OFL-DepartureMono.txt`) | https://github.com/rektdeckard/departure-mono |
| The 3500 common characters of the Table of General Standard Chinese Characters (`fonts/cjk-tgh-3500.txt`, from the Unihan database's kTGH) | Unicode License v3 | https://www.unicode.org/Public/17.0.0/ucd/ |
| LZ4 block decoder | BSD-2-Clause | https://github.com/lcdyk0517/Clone-u-boot |
| FFmpeg 8.0, decoders only | LGPL-2.1-or-later | https://ffmpeg.org |
| zlib | Zlib | https://zlib.net |
| tinyalsa | BSD-3-Clause | https://github.com/tinyalsa/tinyalsa |
| PortMaster `libgl` configuration | MIT | https://github.com/PortsMaster/PortMaster-GUI |

The cell fonts' glyph files are each a separate file under its font's own licence, not part of the menu's program.
Ubuntu Mono's file is a modified version under the Ubuntu Font Licence (a change of format counts), not substantially
changed, so it keeps the original's name with "derivative PaperPlane" added (clause 2(c)); it is distributed only under
that licence, with the licence and the copyright notice beside it (clauses 1 and 4). Ubuntu is a trademark of Canonical
Ltd.; the licence grants no trademark rights. Settings names the font "Ubuntu" to say which font it is.

## RomM

The RomM downloader (`bin/pp-romm`, Settings > Apps > RomM) contains no third-party code; it runs the image's curl and talks
to the user's own RomM server (https://github.com/rommapp/romm). How it uses RomM's API and RomM's platform names follow
Grout's (MIT, Copyright (c) 2025 Brandon T. Kowalski and the Grout contributors, https://github.com/rommapp/grout).

## ScreenScraper

The scraper (`bin/pp-scrape`, Settings > Apps > Scraper) contains no third-party code; it runs the image's curl. What it
downloads comes from ScreenScraper (https://www.screenscraper.fr) on each user's own account and stays on that user's
card: game texts and media under CC BY-NC-SA 4.0 (credits to the ScreenScraper community and its sources), with box
art and other pictures whose copyright stays with their owners. None of it is part of PaperPlane, its images or its
repositories. The Scraper screen names the source ("Data: ScreenScraper.fr"). Its API is for free software; a seller of
preloaded devices needs ScreenScraper's own permission.

## RetroAchievements

`bin/pp-raproxy` (Settings > Apps > RetroAchievements) is PaperPlane's port, in C, of RAOfflineProxy by misantronic
(https://github.com/misantronic/RAOfflineProxy, GPL-3.0), from its Linux version at the commit above. It keeps how a
game is answered offline, what is stored, and how unlocks earned offline are signed and sent. Changed:

- C instead of Python, with the image's curl, and plain files instead of SQLite.
- Left out: its menus, the ROM scan, the updater and the usage reports.
- Badges of a set are fetched over one connection; an unlock the server could not take is queued; an unlock the
  account already has counts as sent; the token is not kept with the queue.
- Added: the login, and passing requests on unaltered for standalone PPSSPP, which has no HTTPS.

Achievement sets and badges come from RetroAchievements (https://retroachievements.org) on each user's own account and
stay on that user's card. None of them is part of PaperPlane, its images or its repositories.

## RetroArch

| Component | Licence | Source |
| --- | --- | --- |
| RetroArch 1.22 | GPL-3.0-or-later | https://github.com/libretro/RetroArch |
| Code built into RetroArch: libretro-common, BearSSL, rcheevos, glslang, SPIRV-Cross, stb, dr_libs, ibxm, libFLAC, LZMA SDK, Zstandard, libchdr, zlib | MIT, BSD-3-Clause, Apache-2.0, Zlib, public domain and others listed in each component | https://github.com/libretro/RetroArch |
| RetroArch assets: icons and fonts | CC-BY-4.0; fonts OFL-1.1, Apache-2.0, Bitstream-Vera and M+ licences | https://github.com/libretro/retroarch-assets |
| Joypad profiles | MIT | https://github.com/libretro/retroarch-joypad-autoconfig |
| sharp-bilinear-simple, the games' shader (`shaders/interpolation/` in the frontend folder, from `frontend/shared/shaders/`), glsl-shaders at 69d34290, unchanged | Public domain (the shader's header) | https://github.com/libretro/glsl-shaders |

## libretro cores

| Core | Licence | Source |
| --- | --- | --- |
| gpSP | GPL-2.0-or-later | https://github.com/libretro/gpsp |
| Gambatte | GPL-2.0-only | https://github.com/libretro/gambatte-libretro |
| FCEUmm | GPL-2.0-or-later | https://github.com/libretro/libretro-fceumm |
| Snes9x | Snes9x licence, non-commercial | https://github.com/libretro/snes9x |
| PCSX ReARMed | GPL-2.0 | https://github.com/libretro/pcsx_rearmed |
| PicoDrive | PicoDrive licence, non-commercial | https://github.com/irixxxx/picodrive |
| mGBA | MPL-2.0 | https://github.com/libretro/mgba |
| arqGBA, with its Arqulators submodule | GPL-2.0-or-later; parts MPL-2.0 (mGBA), MIT, zlib | https://github.com/Arqulation/arqGBA |
| Supafaust (Beetle Supafaust) | GPL-2.0-or-later | https://github.com/libretro/supafaust |
| arqSNES, with its Arqulators submodule | GPL-2.0-or-later; parts ISC (ares), MIT, zlib | https://github.com/Arqulation/arqSNES |
| Beetle PCE Fast | GPL-2.0-or-later | https://github.com/libretro/beetle-pce-fast-libretro |
| RACE | GPL-2.0-or-later | https://github.com/libretro/race |
| fake-08 | MIT | https://github.com/jtothebell/fake-08 |
| PokeMini | GPL-3.0-or-later | https://github.com/libretro/PokeMini |
| Beetle WonderSwan | GPL-2.0-or-later | https://github.com/libretro/beetle-wswan-libretro |
| Potator | Unlicense | https://github.com/libretro/potator |
| FinalBurn Neo | FinalBurn Neo licence, non-commercial, no donations asked for a project that uses it; parts under the MAME licence | https://github.com/libretro/FBNeo |
| FinalBurn Neo's files (`system/fbneo`): its sets' names, made from its own list, and `hiscore.dat`, which goes to GAMES | As FinalBurn Neo, whose source has both | https://github.com/libretro/FBNeo |
| Stella | GPL-2.0-or-later | https://github.com/stella-emu/stella |
| Handy | Zlib; its Blip_Buffer LGPL-2.1-or-later | https://github.com/libretro/libretro-handy |
| ParaLLEl N64 | GPL-2.0; Angrylion RDP: No licence stated | https://github.com/libretro/parallel-n64 |
| Mupen64Plus-Next | GPL-2.0-or-later; GLideN64 GPL-2.0; parts LGPL-3.0 (gles2n64) | https://github.com/libretro/mupen64plus-libretro-nx |
| PUAE 2021 | GPL-2.0 | https://github.com/libretro/libretro-uae |
| Files inside PUAE 2021, for .lha games: WHDLoad; Amiga Workbench programs and libraries; the AROS ROM | WHDLoad's licence, non-commercial; the Workbench files: No licence stated, copyright Commodore-Amiga and Amiga International; AROS Public License | https://github.com/libretro/libretro-uae, https://whdload.de |
| arqM68K, with its Arqulators submodule | GPL-2.0-or-later | https://github.com/Arqulation/arqM68K |
| DSperate, with its libretro core dsperate-lr | GPL-3.0-or-later; FreeBIOS BSD-2-Clause, FAAD2 GPL-2.0-or-later, and others listed in its source | https://github.com/thwonp/dsperate-lr |
| arqNDS, with its Arqulators submodule | GPL-2.0-or-later | https://github.com/Arqulation/arqNDS |
| Flycast VL | GPL-2.0 | https://github.com/libretro/flycast |
| PPSSPP (master at ad7d2994573f) | GPL-2.0-or-later; with its libkirk (GPL-3.0-or-later), xBRZ (GPL) and aemu_postoffice (GPL-3.0-or-later) the core as built is GPL-3.0-or-later; PSPSDK parts BSD-3-Clause | https://github.com/hrydgard/ppsspp |
| Code built into PPSSPP: its copy of FFmpeg 3.0.2's parts (`ext/ffmpeg`: decoders, demuxers and frame-dump encoders, without FFmpeg's GPL parts) | LGPL-2.1-or-later | https://github.com/hrydgard/ppsspp |
| Code built into PPSSPP: glslang, SPIRV-Cross, libchdr, Zstandard, zlib, LZMA SDK, libpng, libzip, Snappy, Lua, rcheevos, armips, cpu_features, RapidJSON, libretro-common, Basis Universal, libkirk, xBRZ, aemu_postoffice and others in its `ext/` | MIT, BSD-2-Clause, BSD-3-Clause, Apache-2.0, Zlib, libpng, GPL-3.0-or-later (libkirk, aemu_postoffice), GPL (xBRZ) and others listed in each component | https://github.com/hrydgard/ppsspp |
| PPSSPP's system files (`system/PPSSPP`): game fixes, dialog languages and font, VFPU tables, game list | GPL-2.0-or-later | https://github.com/hrydgard/ppsspp |
| PPSSPP's PSP fonts (`system/PPSSPP/flash0/font`) | No licence stated: in PPSSPP's repository, made by its contributors with pgftool from fonts it does not name | https://github.com/hrydgard/ppsspp |
| Standalone PPSSPP (`ppsspp/PPSSPPSDL`: master at ad7d2994573f with PaperPlane's patches, PaperPlane's `packages/ppsspp-standalone`) | GPL-2.0-or-later; with its libkirk (GPL-3.0-or-later), xBRZ (GPL) and aemu_postoffice (GPL-3.0-or-later) the program as built is GPL-3.0-or-later | https://github.com/hrydgard/ppsspp |
| Code built into standalone PPSSPP: its copy of FFmpeg 3.0.2's parts (`ext/ffmpeg`, without FFmpeg's GPL parts) | LGPL-2.1-or-later | https://github.com/hrydgard/ppsspp |
| Code built into standalone PPSSPP: the core's `ext/` components above (without libretro-common) and nanosvg | As for the core; nanosvg Zlib | https://github.com/hrydgard/ppsspp, https://github.com/hrydgard/nanosvg |
| SDL 3.4.22, linked into standalone PPSSPP (with PaperPlane's patches) | Zlib | https://github.com/libsdl-org/SDL |
| Standalone PPSSPP's files (`ppsspp/assets`): UI atlases and pictures, shaders, sounds, themes | GPL-2.0-or-later | https://github.com/hrydgard/ppsspp |
| Fonts in standalone PPSSPP's files: Roboto, Inconsolata | Apache-2.0 (Roboto), OFL-1.1 (Inconsolata) | https://github.com/hrydgard/ppsspp |

## Art Book Next theme

| Component | Licence | Source |
| --- | --- | --- |
| Art Book Next for ES-DE, by Anthony Caccese (adapted) | CC-BY-NC-SA-2.0 | https://github.com/anthonycaccese/art-book-next-es-de |
| Mulish and Changa One fonts; Noto Sans SC Medium (the Chinese characters of the menu's own texts) | OFL-1.1 | https://github.com/googlefonts/mulish, https://github.com/google/fonts, https://github.com/notofonts/noto-cjk |

Included with the permission of its author. Credits for the theme's artwork and fonts are listed in
`themes/art-book-next/README.txt`.

The first start's theme picker shows the menu's own drawing of this theme's home screen (`theme-previews/`, made by
`scripts/build_previews.py`); it holds the theme's artwork and is left out with it.

## Pixel theme

| Component | Licence | Source |
| --- | --- | --- |
| Pixel Perfect, an EmulationStation theme by Jessika Rocha: its system icons (`themes/pixel/icons-src/`) | Unresolved: its `theme.xml` says CC-BY-NC-SA-4.0, its `LICENSE.md` and `README.md` MIT; some icons from Starvingartist's (Stanley Sy) Antiseptic Videogame Icons Pack, "Free for personal desktop use only" | https://github.com/jessikarochas/es-theme-pixel-perfect (commit 9f61a1482c2d435880e0c487b1dcd4a86fe21880) |
| The background: the dinosaurs, the speech bubble and the speckled page (`themes/pixel/art-src/`) | GPL-3.0-or-later | PaperPlane |
| Jersey 10 and VT323 fonts; Noto Sans SC Medium (the Chinese characters of the menu's own texts) | OFL-1.1 | https://github.com/google/fonts, https://github.com/notofonts/noto-cjk |

Pixel theme's console icons: from Pixel Perfect by Jessika Rocha (https://github.com/jessikarochas/es-theme-pixel-perfect);
some come from the Antiseptic Videogame Icons Pack by Stanley Sy (https://www.deviantart.com/starvingartist). Permission
requested from both authors. `themes/pixel/art.json` names each file the theme is made from
(`themes/pixel/icons-src/SOURCE.txt`). The SG-1000 icon and the icon of a system
without one are the menu's own (GPL-3.0-or-later). Credits are in `themes/pixel/README.txt`. The theme picker's
preview of it (`theme-previews/`) holds the same pictures and is left out with it.

## Cart theme

| Component | Licence | Source |
| --- | --- | --- |
| Changa One font; Noto Sans SC Medium (the Chinese characters of the menu's own texts) | OFL-1.1 | https://github.com/google/fonts, https://github.com/notofonts/noto-cjk |

The theme's artwork (`themes/cart/frames/`, `slot/`, `art/`) is PaperPlane's own, under the menu's licence
(GPL-3.0-or-later): generated with an AI image model (OpenAI's, through the Codex CLI) from prompts and photos of real
cartridges, cases and cabinets used for their shapes only, then finished by script; it holds no logos, trademarks or
label art.
Credits are in `themes/cart/README.txt`; `themes/cart/fonts/SOURCE.txt` names the font file.

## Build tools

Not installed on the device: Homebrew's FFmpeg, for test media, and LZ4, for the theme's pictures.

## Theme kit

| Component | Licence | Source |
| --- | --- | --- |
| The starter theme and the example theme (`kit/starter/`, `kit/examples/full/`: theme.txt, the pictures their scripts draw), the key reference and the theme spec | CC0-1.0 | This repository |
| Changa One font (`kit/examples/full/fonts/`) | OFL-1.1 | https://github.com/google/fonts |

The example's font is the Cart theme's file, unchanged (`themes/cart/fonts/SOURCE.txt`); its licence is
`kit/examples/full/OFL-ChangaOne.txt`.
