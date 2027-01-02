# Architecture

The menu is PaperPlane's frontend. PaperPlane's start-up runs the menu's start script,
`frontend/shared/overlay/frontend/paperplane/start.sh`, which runs `pp-menu`. Exit status 0 is a normal exit and 78
means the menu cannot run on this device; PaperPlane handles both. Any other exit is a crash: PaperPlane restarts the
menu and, after three crashes in a row, shows its text menu. How images, slots and frontends fit together is described
in PaperPlane's [architecture.md](https://github.com/PaperPlaneOS/paperplane/blob/main/docs/architecture.md) and
[frontends.md](https://github.com/PaperPlaneOS/paperplane/blob/main/docs/frontends.md).

## Source layout

| Folder | Contents |
| --- | --- |
| `src/core/` | Start-up, the main loop and game launch (`main.c`), the screens (`ui.c`), drawing, layout, settings, the worker thread, the systems table, languages |
| `src/features/` | One module per feature: themes and their views, box art and clips, Wi-Fi, Files, File transfer, Update, the Scraper screen, Recent games, Resume game, and others |
| `src/platform/linux/` | The device side: display through fb0 or KMS, evdev input, hardware control |
| `src/platform/host/` | The host side: fake display, scripted input, stand-ins for the hardware |
| `src/chip/` | Each chip's table and driver code (`rk3326/`, `h700/`) and the code both share on PaperPlane's mainline kernel (`mainline/`) |
| `src/helper/` | `pp-media`, the media helper |
| `src/scrape/` | `pp-scrape`, the scraper, and the `gamelist.xml` code the menu shares with it |
| `src/raproxy/` | `pp-raproxy`, RetroAchievements' login, local server and offline unlocks |
| `src/romm/` | `pp-romm`, the RomM downloader |
| `tools/themec/` | `ppthemec`, the theme converter |

Every folder of `src/` is on the include path, and a file includes another by its name.

## Start-up

`main()` in `src/core/main.c` finds the chip, opens the display and draws the first frame before anything is read from
the card. Only then does it read the test words and the device's facts file, start the worker thread, open the input
devices, start the status thread and enter the main loop. Nothing new goes in front of the first frame. The Makefile
lists the sources in groups so that the code the first frame runs stays at the front of the binary.

## Threads

- The main thread handles input, drawing and the display. Scrolling touches only memory.
- The worker thread (`src/core/worker.c`) does every read from the card: it mounts GAMES, reads the settings, finds
  the systems that have games and reads every system's folder into memory, so that opening one is immediate. A folder
  not yet read shows "Reading..." while the buttons stay live. Results are published through atomic state in
  `struct pp_startup` and `struct pp_dir` (`src/core/worker.h`).
  A game is shown, and sorted, by its name in its folder's `gamelist.xml`, or without one by its file's name, or an
  arcade set's (`src/features/names.h`). The names come from the folder's info index (`GAMES/PaperPlane/Cache/Info`),
  which the worker makes again when the `gamelist.xml` has changed. Pictures, clips, saves and Files go by the file's
  name.
- A card with games in the second slot is the games card (`src/features/gamescard.c`). The worker mounts it and binds
  its `Roms`, `Saves`, `States` and `Screenshots`, and its BIOS folder when that holds a BIOS file, over GAMES's own, so every
  path stays the same. Its games are then the only ones shown. Without a second card the worker looks once and waits
  for nothing. See "The games card" below.
- The status thread (`src/core/battery.c`) reads the battery and the Wi-Fi status.
- Further threads load theme packs, make covers and run file operations, each started the first time it is needed.

## Main loop

The loop in `main()` waits in `poll()` on the worker's wake-up pipe, a signal pipe, the input devices, the media
helper's pipe, the kernel's messages about the second card slot and, where present, HDMI events and the Bluetooth
service. Its timeout is the next due timer: an
animation frame, the idle timers or the clock. A button press goes to `pp_ui_key()` in `src/core/ui.c`, which updates
the screen state and returns an action (`enum pp_action` in `src/core/ui.h`: launch a game, power off, a changed
setting, and others) for `main.c` to carry out. Screens draw into `pp_frame` (`src/core/draw.h`) with software
rendering, and the loop copies the changed rows to the display, after the panel's vertical blank where the display
reports one (`src/core/vsync.h`).

## The games card

A games card may be FAT32, exFAT or ext4; its format is read from the boot sector or ext4 superblock. A card is
first mounted read-only (ext4 with `norecovery`, so the journal is not replayed before it is known to be ours).
What is on a card decides whether it is used (`content_of()`), from the names in its top folder and in `Roms`:

| On the card | Used | Its games | System folders |
| --- | --- | --- | --- |
| `Roms` with a system's folder, by any name `src/core/folders.c` knows | yes | `Roms` | left as they are |
| No `Roms`, but three systems' folders or more at the top, as ArkOS has them | yes | the top folder, without its ports | left as they are |
| An empty `Roms` and nothing that is not ours | yes | `Roms` | made |
| Nothing | the user is asked | `Roms` | made after Yes |
| Anything else | no | `Roms` | made when it is turned on |

The card's `Bios` is used when it holds a BIOS file, else its `Roms/bios` (ROCKNIX) or `MUOS/bios` (muOS); with none of
them GAMES's own stays.

Media another system scraped is read where it is and never written. `pp_media_places` (`src/core/listing.c`) lists the
places beside the games; `pp_media_tree_places` lists ES-DE's tree, `ES-DE/downloaded_media` or `downloaded_media` at the
top of the games' card, used after them. ES-DE's `gamelists/<system>/gamelist.xml` fills in the texts the folder's own
`gamelist.xml` lacks. The worker looks for the tree once per card.

Settings > General > 2nd SD card turns a card on and off (`pp_gc_use()`). That choice and the question's
answer are kept in `PaperPlane/games-card.txt` on GAMES, by the volume's serial number and size (ext4: the first 32
bits of its UUID). Before the first
folder is made on a card a mark goes into the same line, and it stays until all of them are there: the next start makes
the rest. A volume with boot files is never offered, and of several partitions only the largest is.

A card can be put in and taken out at any time. A kernel message only makes the main loop look at the slot
(`gc_tick()` in `src/core/main.c`); `pp_gc_next()` says what to do, and the worker does it. The rule behind all of it:
a save never goes to another card than its game's.

- For a change in the menu, everything that writes to the games' folders is stopped first: Files, File transfer, the
  scraper, Syncthing. No game starts until the change is done.
- Under the card's folders, GAMES's own are covered by an empty read-only one, so a late write fails instead of going
  to the other card.
- In a game nothing changes. When the card is pulled the game's writes fail; the same card put back is mounted again
  over the same folders, any other waits for the game's end.
- Before a sleep in the menu the card is unmounted, and mounted again after the wake's first picture. Lists are read
  again only when the card's free space has changed.

What the menu keeps on GAMES about games names their card: Recent games, the place kept by Resume game and a scraper's
job.

## Screens

`src/core/ui.c` holds the first start (the language list, "Choose a theme" and the Single system mode question), the
home screen, the game lists, Settings with its tabs General, Appearance, Network, Hotkeys and Apps and General's
submenus (Power management, Time & language), and the dialogs. Larger screens are modules in `src/features/`: Files
(`files_screen.c`), Wi-Fi (`wifi_screen.c`), Bluetooth (`bt_screen.c`), File transfer (`xfer_screen.c`), Update
(`update_screen.c`), Scraper (`scraper_screen.c`), RomM (`romm_screen.c`), RetroAchievements (`cheevos_screen.c`; all
three sign in with `signin_form.c`), Tailscale and Syncthing (`netapps_screen.c`), Input test (`input_test.c`), Recent
games (`switcher.c`), the game search (`search_screen.c`) and the screensaver (`screensaver.c`). The search finds in the
lists the worker keeps in memory (`find_sync()` in `ui.c`) and reads nothing from the card but the folders in a system's
folder, which it has the worker list as if they were opened.

The layout (`src/core/layout.h`) is computed once from the screen size and the text size step when the display opens
or either changes; screens read its regions and lay out nothing per frame. On the host, `pp_ui_layout_check()` checks
the layout's rules and every screen at each supported screen size and text size.

## Themes and views

A theme chooses one view for the home screen and one for the game lists and styles them: colours, fonts, pictures,
positions and motion. It does not change layout rules or behaviour. Colours are roles (`src/features/theme.h`), which
Background and Accent colour in Settings > Appearance can replace.

| Screen | View | Source |
| --- | --- | --- |
| Home | `list` | `src/core/ui.c` |
| Home | `grid` | `src/features/grid.c` |
| Home | `artwork`, `row` | `src/features/carousel.c` |
| Game list | `list-preview` | `src/core/ui.c`, `src/features/preview.c` |
| Game list | `shelf` | `src/features/shelf.c`, `src/features/flip.c` |

The Shelf has two styles, Shelf and Flip; a theme that offers Flip lets Settings > Appearance > Game list choose
between them. In `list-preview`, Settings > Appearance > Game picture chooses what the preview shows
(`src/features/gamepic.c`). Hangar - List and Hangar - Grid are built into the code (`thm_hangar()` in `src/features/themev2.c`).
Every other theme is a pack per screen size, `<W>x<H>.pack` (`src/features/themepack.h`), made by the theme converter
and read on a thread of its own; its values are described in `src/features/themev2.h` and `src/features/shelfv.h`.
[themes.md](themes.md) lists the built-in themes and their views.

## Settings

Settings are stored in `GAMES/PaperPlane/settings.txt` as `key=value` lines. The worker reads the file after mounting
GAMES and parses it with `pp_settings_parse()` (`src/core/settings.c`): a bad or unknown line, or a value out of range,
leaves that setting as it was, and unknown keys are dropped on the next write. Until the settings arrive the menu
draws with the defaults. A change in Settings updates `struct pp_settings` (`src/core/settings.h`), `main.c` applies
it, and the worker writes the whole file to a temporary name, syncs it and renames it over the old one.

Some switches belong to PaperPlane, such as Wi-Fi, SSH and Set time automatically, and PaperPlane saves them.
RetroArch reads the root's `retroarch.cfg`, then, in order, the settings saved from its own menu, the protected
settings, the menu's file for the launch and the user's `GAMES/PaperPlane/retroarch-append.cfg`
(`src/features/ra_config.h`).

## Input

`src/platform/linux/input_evdev.c` opens every input device that has a button the menu knows and maps key codes to
buttons (`enum pp_btn` in `src/core/pp.h`) through the chip's key table. Device numbers are never assumed. On devices
with Bluetooth, `/dev/input` is watched so that controllers can come and go. A left stick moves the selection as the
D-pad does (`src/core/stick.h`). Settings > Apps > Input test shows every button and stick. During a game the menu
leaves the joypad to the game; Settings > Hotkeys sets RetroArch's hotkeys and the menu's own, Switch game and D-pad as
stick (`src/features/hotkeys.c`).

## Chips and devices

One `pp-menu` runs on every chip. Before the first frame, `pp_chip_find()` (`src/core/chip.c`) reads the device tree's
root `compatible` and selects the chip's table (`src/chip/<chip>/chip_<chip>.c`); an unknown chip keeps the RK3326's
values. Each chip's driver code is linked into every binary and runs only on its chip, reached through
`src/core/chip_hooks.c`.

What differs between devices of one chip is the device's facts file, `/etc/paperplane-device`, written by PaperPlane's
image builder from the device's `device.json` and read after the first frame (`src/core/device_facts.h`). Its
`PP_CAP_*` facts turn on features such as the lid, Wi-Fi, Bluetooth, HDMI output and analog sticks; Settings shows only
what the device has. Until the file is read, each chip's built-in values apply (`src/core/device_facts_default.h`,
generated from PaperPlane's device data by `scripts/gen_device_facts.py`). The panel size comes from the kernel command
line (`pp_screen=WxH`, with `pp_rotate`). Adding a device is described in PaperPlane's
[porting.md](https://github.com/PaperPlaneOS/paperplane/blob/main/docs/porting.md).

## Helper processes

| Program | Role |
| --- | --- |
| `pp-media` | Decodes a game's pictures and preview clips, puts together the mixes of Game picture, plays the clips' sound and makes the covers for the cover cache (`src/helper/pp_media.c`). A separate process, so that a damaged file can end only the helper. Started when a picture or clip is first needed, stopped before a game and before sleep. Protocol: `src/features/media_proto.h`; menu side: `src/features/media.c` |
| `pp-scrape` | The ScreenScraper scraper (`src/scrape/pp_scrape.c`). Started only from the Scraper screen, in its own process group at the lowest priority, and stopped for each game and each sleep (`src/features/scraper.h`). It writes pictures and clips beside the games and merges texts into each system's `gamelist.xml` |
| `pp-raproxy` | RetroAchievements (`src/raproxy/pp_raproxy.c`, a C port of RAOfflineProxy): checks the login, answers the emulators on 127.0.0.1 during a game, keeps unlocks earned offline and sends them later. Never started at boot unless unlocks are waiting, and then only after the first frame, once Wi-Fi is connected (`src/features/cheevos.h`) |
| `pp-romm` | Games, box art and BIOS files from the user's RomM server (`src/romm/pp_romm.c`). Started only from the RomM screen and held like the scraper (`src/features/romm.h`). The queue is a folder, `PaperPlane/romm/queue`, a file a download; a cut transfer goes on where it was. Plain HTTP is used only on the home network, where it also looks up `.local` names |
| `ppthemec` | Converts community themes on the device |

PaperPlane's services for Wi-Fi, updates and Bluetooth are separate programs in PaperPlane; the menu uses them through
their commands and files (`src/features/wifi.h`, `src/features/update.h`, `src/features/bt.h`).

### RetroAchievements

The account (`PaperPlane/accounts/retroachievements.txt` on GAMES: the username, RetroAchievements' token and the
switches; the password is never saved) is read at each launch. With nobody logged in, a launch does nothing more.
RetroArch gets it in the launch's runtime settings, standalone PPSSPP in its own `ppsspp.ini` and token file;
signing out clears both there, but never a login made inside PPSSPP.
Challenge indicators are off by default in both (`retroarch.cfg.in`; the `ppsspp.ini` that `run-ppsspp.sh` writes first).

| Mode | RetroArch | Standalone PPSSPP |
| --- | --- | --- |
| Offline achievements (the default) | through `pp-raproxy` | through `pp-raproxy` |
| Hardcore mode | straight to the server | through `pp-raproxy`, which passes everything on unaltered (PPSSPP has no HTTPS) |
| Neither | straight to the server | as in Hardcore mode |

The menu opens the listening socket itself and hands it to `pp-raproxy`, so the emulator never waits for the program to
start. Sets, badges and waiting unlocks are kept in `PaperPlane/achievements/` on GAMES; waiting ones are sent when
Wi-Fi is back, in a game or in the menu. In Hardcore mode every game starts fresh: no saved state is loaded.
An unlock the server refuses five times is no longer sent and stays there as `refused-<number>.txt`.

## Systems

`src/core/systems.h` lists the systems in their order on screen, and `src/core/systems.c` has a row for each: its key,
its folder, title, core, file extensions, the core options it needs and its flags. The home screen, the folders on
GAMES, the cores in an image and the tests follow that list. At most 32 systems (`PP_MAX_SYSTEMS`).

The key (`PS`) is the system's name in themes, settings and logs. The folder (`psx`) has ES-DE's name and is the same
in `Roms/`, `Saves/` and `States/`. Under `Roms/` the names of ES-DE's regional systems, knulli, muOS, NextUI and MinUI
are read as well (`src/core/folders.c`); all of a system's folders are one list.

The cores read their BIOS files from `Bios/` itself; Flycast VL also from `Bios/dc/`, where it keeps its own files. The
Amiga cores read `Bios/amiga/`, or `Bios/` while that folder has no files.

PaperPlane 0.1.0 named the folders after the keys and read `Bios/<key>/` too. Those folders are renamed, and the BIOS
files moved to `Bios/`, once after the update and only while Syncthing is off (`src/features/names_rename.h`); any left
are used where they are. NextUI and MinUI have folders of these names in `Saves/` too (`Saves/PS`): their `.sav` files
and the clocks that go with them never move and never count as ours. Any other save there does, also one that a device
with 0.1.0 sends through Syncthing later: a game with a save under both names gets the newer one.

A folder with a libretro core's name in a system's folder is left out of the lists while it holds no game
(`pp_core_folder()` in `src/core/listing.c`): ArkOS4Clone keeps saves in such folders.

Some systems have more than one emulator (`g_rows` in `src/core/emulators.c`): Settings > General > Emulators lists
them, the first is the default. A game starts in the one chosen there (`src/features/emu_pick.h`), or in the first that
takes its type of file; a state resumes in the one that wrote it.

A core's options are in `PaperPlane/core-options.cfg` with all the others, unless its system's row or its emulator's has
some: then in a file of its own, `core-options-<key>.cfg` or `core-options-<key>-<emulator>.cfg`, written with those the
first time and RetroArch's from then on (`core_options_file()` in `src/core/main.c`). A line that must stay is put back at
every launch (`pp_system_kept_option()`).

In-game saves are in `Saves/<system>/`, one for all of a system's cores. States are in `States/<system>/<core>/`, by the
core's own name, as no core loads another's. Up to 0.2.0 they were in `States/<system>/` itself, with one core for each
system: `names_rename.c` moves those into that core's folder (`g_cores` names it, whatever the default is now), under the
same conditions as the folders above. One that is there later, sent by a device with an older version, is found and
moved too. A state that does not load stays beside the others as `<game>.state.auto.bak`.

To add a system:

1. Its core: a package in PaperPlane (`packages/libretro-*`), with its lock and licence texts, and its line in
   `scripts/stage_packages.py` (`CORES`, `CORE_LIBRARY_NAME`) and in `g_cores` (`src/core/emulators.c`). A core for
   non-commercial use only is also named in `NONCOMMERCIAL_CORES` (`scripts/make_frontend.py`).
2. Its place in the list and its row, and the other names its folder may have (`src/core/folders.c`).
3. Its icon: a shape in `art/icons/icons.py`, which writes `src/features/icons_data.h`.
4. Its ScreenScraper number in `src/scrape/ss_ident.c`; without one the Scraper leaves the system out.
5. Its ES-DE name in `tools/themec/keys.h`, then `python3 -I scripts/gen_theme_docs.py`. The built-in themes and
   `kit/examples/full` get its pictures or fall back to their `_default` ones.
6. Its lines and its BIOS files in `frontend/templates/games-readme.txt.in`, and `THIRD_PARTY.md`.
7. The tests that name every system: `tests/tourlib.py`, `tests/test_menu.py`, `tests/make_test_roms.py`,
   `tests/smoke_cores.sh`; then the layout references ([testing.md](testing.md#layout-references)).

An `.m3u` stands for its game: the disks it names, and a folder that holds nothing else, are left out of the lists, the
counts and what is made from them (`src/core/listing.c`). Files shows them, and one that Recent games knows still starts.

An arcade game's file is named after its set (`sf2.zip`), and its core finds it by that name only. Arcade and Neo Geo
show the game's name instead, from the list that comes with the core (`src/core/setnames.h`, `PP_EXT_SETS` in their
extensions), unless it has a scraped one: the lists are sorted by it, a zip whose name the core does not know is left
out, and pictures, saves and states keep the file's name. The core's `hiscore.dat` is copied into `Bios/fbneo/` at the first launch.

## Launching a game

A on a game returns `ACT_LAUNCH` with a `struct pp_launch_req` (the file, its system and its title); Y returns
`ACT_LAUNCH_FRESH`, which starts the game without loading its saved state. `run_game()` in `src/core/main.c` finds the
core (named by the system's row or by `src/core/emulators.c`), writes the launch's RetroArch settings (the system
folder, the save and state folders, rotation, the sound output), stops the media helper, fades out and starts RetroArch
with the core and the game. PSP games run in standalone PPSSPP (`src/features/psp_sa.c`) unless Settings > General > Emulators
says otherwise; Ports run their own scripts (`src/features/ports.c`).

The menu keeps running during the game with its lists in memory and gives up only the display. Its loop in
`run_game()` handles the Power button, the lid, sleep, the volume buttons and HDMI, and pauses the scraper and the
network services. When the game exits the menu takes the display back and redraws the screen it left. On the way out
it records the game for Recent games (`src/features/recent.c`, `switcher.c`).

Switch game (Settings > Hotkeys, Fn/Menu+Select unless changed) in a game opens Recent games over it (`quick_*` in `src/core/main.c`). The game is stopped (SIGSTOP,
`src/core/game_stop.c`) and the menu's buffer is put on an overlay plane above the game's (`pp_display_cover()` in
`src/platform/linux/display_fb.c`), so the game's display is never changed. The plane goes on and off in the vertical blank: the H700's display engine applies a change at
once, and one in the middle of a frame shows as a flash. Back removes the plane and continues the
game. A on another game lets the paused one save and quit under the menu's picture, then starts the other. A device
with no free overlay plane does not open it. Ports and RetroArch's own menu are left out.

D-pad as stick (F/Menu+A unless changed) makes the D-pad the left stick in Nintendo 64, Dreamcast, PSP, PS1 and
Ports (`dpad_*` in `src/core/main.c`, `PP_SYS_F_STICK` in `src/core/systems.h`). The kernel does it, so RetroArch,
PPSSPP and ports all see a stick; the menu writes `/sys/module/pp_dpad/parameters/stick`. While the hotkey button is
held the D-pad is a D-pad. It is off again when the game ends, and off while Recent games is over the game. Nintendo 64
starts with it on where the device has no stick.

Holding Power in a game saves a resume
state and powers off; with Resume game on, the next start goes straight back into the game (`src/features/resume.h`).

A state holds the game's save memory too, so resuming it after a newer in-game save has come from another device or a
computer would end with the older save written over the newer one. Each exit therefore notes the game's saves (size,
time and a hash of the content) with the state, in Recent games' list and in the resume marker
(`src/features/save_note.h`). A launch from a state checks them first: when a save has changed since, the game starts
from its start with the newer save. The unused state stays on the card until the game's next exit writes a new one.

A game may have been played on another system before. When it has neither a save nor a state here, `run_game()` first
looks for its save where ArkOS, ROCKNIX, muOS, NextUI and MinUI keep theirs, on the same card, and copies it into `Saves/`
under our name (`src/features/save_fetch.h`; `switcher_pick()` for a start from Recent games). This happens before anything
of the start is drawn. If the copy can't be written the game does not start and the menu says why: the empty save it
would make would keep the real one out from then on.

- `g_rules` in `save_fetch.c` says for each system which cores' files ours reads, how they are recognised and what is
  changed in the copy. A system without a rule gets nothing.
- The places and names are fixed, never a search through folders. The game's own folder is read once; NextUI's folders and
  muOS's are only looked into when they are there.
- Nothing is looked for when the game has a save or starts from a state. The log has one `save_look` line for each look,
  with its time.
- The original is only read. States are never copied.
