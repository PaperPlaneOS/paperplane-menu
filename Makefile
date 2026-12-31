# SPDX-License-Identifier: GPL-3.0-or-later
# PaperPlane menu.
# host: the menu with a fake display and scripted buttons, for the host tests. unit: the pure parts, tested on the host.
# device: run scripts/build_menu.sh, which calls `make device` inside the Alpine image.
#
# One pp-menu for every chip: the chip is found at run time (src/core/chip.h), and each chip's code (src/chip/<chip>/)
# is in every binary and runs on its chip only; what differs between devices is their facts file
# (src/core/device_facts.h). Every folder of src/ is on the include path (INC): a file includes another by its name.
# PLATFORM picks only the host build's chip ($PP_CHIP overrides it) and the output folders; the device binary is the
# same for both:
#   rk3326   the A10 Mini V4 and the R36S: out/device/ and out/host/. The default.
#   h700     the Anbernic H700 handhelds: out/device-h700/ and out/host-h700/ (the names the scripts
#            and tests read; the binaries take any size).
PLATFORM ?= rk3326
CHIP_SRC = src/core/chip.c src/chip/mainline/kernel_mainline.c src/chip/rk3326/chip_rk3326.c src/chip/rk3326/kernel_rk3326_mainline.c \
  src/chip/h700/chip_h700.c src/chip/h700/kernel_h700_mainline.c src/chip/h700/readahead.c src/chip/h700/sleep_h700.c \
  src/features/bt.c src/features/bt_screen.c src/chip/h700/hdmi_h700.c src/features/ports.c src/features/port_mounts.c
CHIP_HOOKS = src/core/chip_hooks.c
PLAT_SRC_DEVICE = $(CHIP_SRC) $(CHIP_HOOKS)
PLAT_SRC_HOST = $(CHIP_SRC) $(CHIP_HOOKS)
# The chip tables, for the unit tests and the checks that link only some of the code.
CHIP_TABLES = src/core/chip.c src/chip/rk3326/chip_rk3326.c src/chip/h700/chip_h700.c
# One CPU flag for the menu on both chips: the H700's Cortex-A53 (CPU part 0xd03 in /proc/cpuinfo);
# the RK3326's Cortex-A35 runs the same ARMv8.0-A code (with CRC, as both flags set). The media helper (below) stays
# one build per chip, with the chip's own flag (MEDIA_MCPU).
MCPU = -mcpu=cortex-a53
ifeq ($(PLATFORM),rk3326)
HOST_CHIP = -DPP_HOST_CHIP=pp_chip_rk3326
DEVOUT = out/device
HOSTOUT ?= out/host
MEDIA_MCPU = -mcpu=cortex-a35
else ifeq ($(PLATFORM),h700)
HOST_CHIP = -DPP_HOST_CHIP=pp_chip_h700
DEVOUT = out/device-$(PLATFORM)
HOSTOUT ?= out/host-$(PLATFORM)
MEDIA_MCPU = -mcpu=cortex-a53
else
$(error PLATFORM must be rk3326 (the A10 Mini V4 and the R36S) or h700)
endif
# testlog.c: the test boot's word, pp_testlog=1 (src/core/testlog.h), every platform; read after the first frame.
# device_facts.c: the device's facts file (src/core/device_facts.h), every platform; read after the first frame.
SRC_COMMON = src/core/main.c src/core/ui.c src/core/screen.c src/core/layout.c src/core/draw.c src/core/cjk.c src/core/cellfont.c src/core/blit.c src/core/blit_turn.c src/core/listing.c src/core/folders.c src/core/setnames.c src/core/worker.c src/core/systems.c src/core/emulators.c src/core/log.c \
  src/core/settings.c src/core/idle.c src/core/battery.c src/core/tz.c src/core/testlog.c src/core/device_facts.c src/core/lang.c
# The media index, the clips, the button sounds (src/features/uisound.h) and the screensaver, linked last: the code the first frame
# runs keeps its place at the front of the binary, and none of this is read from the card before it is first used.
SRC_MEDIA = src/features/media_index.c src/features/gamepic.c src/features/port_art.c src/features/media.c src/features/covers.c src/features/uisound.c src/features/screensaver.c
# List + preview's right side (src/features/preview.h) and the games' ratings and synopses it shows
# (src/features/gameinfo.h), the names every game list shows (src/features/names.h): their info index
# (src/features/ppinfo.h) made from gamelist.xml (src/scrape/ss_gamelist.h).
SRC_PREVIEW = src/features/preview.c src/features/gameinfo.c src/features/names.c src/features/ppinfo.c src/scrape/ss_gamelist.c src/scrape/ss_util.c
# The systems grid, the icons, the colour roles and a theme's values, after that. List view
# and the first frame never run the grid or the icons.
SRC_GRID = src/features/grid.c src/features/icons.c src/core/nav.c src/features/theme.c src/features/themev2.c src/features/shelfv.c src/features/shelf.c src/features/flip.c src/features/bands.c src/features/shelf_zoom.c src/features/openzoom.c src/features/homelabel.c
# Button hints in two colours (src/core/hints.h): every footer after the first frame, whose footer is
# an empty bar. The chrome every screen shares after the first frame (src/core/chrome.h): bars, rows, background; the
# home title's logo (src/core/logo.h).
SRC_HINTS = src/core/hints.c src/core/chrome.c src/core/logo.c
# RetroArch's menu and settings (src/features/ra_config.h), after that.
SRC_RA = src/features/ra_config.c src/features/hotkeys.c
# PaperPlane's Wi-Fi (src/features/wifi.h): the summary and commands, the Wi-Fi screen, the on-screen
# keyboard, then the sleep hook (src/features/wifi_hook.h), last: never run before the first frame.
SRC_WIFI = src/features/wifi.c src/features/wifi_screen.c src/features/keyboard.c
# PaperPlane's file transfer (src/features/xfer_screen.h): its screen and the QR code of the address, after
# Wi-Fi: never run before the first frame.
SRC_XFER = src/features/xfer.c src/features/xfer_screen.c src/features/qrcodegen.c
# PaperPlane's updates (src/features/update_screen.h): Settings > Update, About's Version and the notice after an
# update: never run before the first frame.
SRC_UPDATE = src/features/update.c src/features/update_screen.c
# PaperPlane's network services (src/features/netapps.h): their switches, their freeze around each game, and their
# screens in Settings (src/features/netapps_screen.h); the scraper as the menu runs it (src/features/scraper.h) and its
# screen (src/features/scraper_screen.h), the RomM downloader likewise (src/features/romm.h, romm_screen.h); RetroAchievements (src/features/cheevos.h) and its screen
# (src/features/cheevos_screen.h); the two screens' sign-in form (src/features/signin_form.h): never run before the
# first frame.
SRC_NET = src/features/netapps.c src/features/netapps_screen.c src/features/helper.c src/features/scraper.c src/features/scraper_screen.c \
  src/features/romm.c src/features/romm_screen.c src/features/cheevos.c src/features/cheevos_screen.c src/features/signin_form.c
# The rotation of the menu's own logs on GAMES (src/features/log_prune.h), after that: the worker runs it
# once a boot, well after the first frame. The mask of network details in the kernel log it keeps after a game on a
# test boot (src/features/net_mask.h): the worker, after a game. Settings > Diagnostic logs (src/features/diag_logs.h):
# the worker, after the first frame, and only with the setting on.
SRC_LOGS = src/features/log_prune.c src/features/net_mask.c src/features/diag_logs.c src/features/kernel_file.c
# Settings > Tap to power (src/features/power_hold.h): the worker runs pphold when the setting changes.
SRC_POWER_HOLD = src/features/power_hold.c
# Files (src/features/files_screen.h, src/features/fileops.h), last: its thread starts the first time the screen
# opens, never at the menu's start.
SRC_FILES = src/features/fileops.c src/features/files_screen.c
# Resume into game (src/features/resume.h): the marker and the core's identity, read by the worker after the
# settings and written after a game that powers off: never before the first frame.
SRC_RESUME = src/features/resume.c
# A card with games in the second slot (src/features/gamescard.h): the worker looks for one after the settings are read.
SRC_GAMESCARD = src/features/gamescard.c src/features/names_rename.c
# The emulator a game starts in (src/features/emu_pick.h), at its launch.
# Saves and states by system (src/features/saves_layout.h): each launch's folders and the options line a system keeps:
# never before the first frame. The saves a state goes with (src/features/save_note.h), a PSP game's among them by its
# disc's id (src/features/psp_disc.h). Another system's save for a game without one (src/features/save_fetch.h), a zipped
# game's by the name in the zip (src/scrape/ss_ident.h).
SRC_SAVES = src/features/emu_pick.c src/features/saves_layout.c src/features/save_note.c src/features/psp_disc.c src/features/save_fetch.c src/scrape/ss_ident.c
# Recent games (src/features/switcher.h, recent.h): the screen and its list, after a game and on Fn/Menu: never
# before the first frame.
SRC_SWITCHER = src/features/recent.c src/features/switcher.c src/core/game_stop.c src/features/search.c src/features/search_screen.c
# Standalone PPSSPP (src/features/psp_sa.h): a PSP game's launch: never before the first frame.
SRC_PSP = src/features/psp_sa.c
# PICO-8's own program (src/features/pico8.h) and Settings > Install PICO-8: likewise.
SRC_PICO8 = src/features/pico8.c src/features/pico8_screen.c
# Themes with a pack (Art Book Next, Pixel, community themes), last of all: the pack's reader and loader, the home views
# drawn from it, its drawing and its LZ4 decoder; community themes' listing and builds (src/features/themes_dir.h). Only
# those themes run any of it, never before the first frame.
SRC_THEME = src/features/carousel.c src/features/themepack.c src/features/gfx.c src/features/gfx_rows.c src/features/lz4_dec.c \
  src/features/themes_dir.c src/features/themebg.c
# The panel's vertical blank (src/core/vsync.h), after that: its card is opened at the first wait, after the first key.
SRC_VSYNC = src/core/vsync.c
# Settings > Input test (src/features/input_test.h), last: only that screen runs it, never before the first frame.
SRC_ITEST = src/features/input_test.c
# The first start's theme picker (src/features/theme_picker.h), after that: only a start without a saved theme runs it.
SRC_PICKER = src/features/theme_picker.c
SRC_DEVICE = $(SRC_COMMON) src/platform/linux/display_fb.c src/platform/linux/input_evdev.c src/platform/linux/platform_linux.c $(SRC_MEDIA) $(SRC_PREVIEW) $(SRC_GRID) $(SRC_HINTS) $(SRC_RA) \
  $(SRC_WIFI) src/features/wifi_hook.c $(SRC_LOGS) $(SRC_POWER_HOLD) $(SRC_FILES) $(SRC_XFER) $(SRC_UPDATE) $(SRC_NET) $(PLAT_SRC_DEVICE) $(SRC_THEME) $(SRC_VSYNC) $(SRC_RESUME) $(SRC_GAMESCARD) $(SRC_SAVES) $(SRC_SWITCHER) $(SRC_PSP) $(SRC_PICO8) \
  $(SRC_ITEST) $(SRC_PICKER)
SRC_HOST = $(SRC_COMMON) src/platform/host/display_fake.c src/platform/host/input_fake.c src/platform/host/platform_host.c $(SRC_MEDIA) $(SRC_PREVIEW) $(SRC_GRID) $(SRC_HINTS) $(SRC_RA) \
  $(SRC_WIFI) $(SRC_LOGS) $(SRC_POWER_HOLD) $(SRC_FILES) $(SRC_XFER) $(SRC_UPDATE) $(SRC_NET) $(PLAT_SRC_HOST) $(SRC_THEME) $(SRC_VSYNC) $(SRC_RESUME) $(SRC_GAMESCARD) $(SRC_SAVES) $(SRC_SWITCHER) $(SRC_PSP) $(SRC_PICO8) \
  $(SRC_ITEST) $(SRC_PICKER)
# tests/unit/: one file a module (unit.h).
UNIT_TESTS = tests/unit/main.c tests/unit/helpers.c tests/unit/settings_test.c tests/unit/emulators_test.c tests/unit/resume_test.c tests/unit/idle_test.c tests/unit/battery_test.c tests/unit/media_index_test.c tests/unit/port_art_test.c tests/unit/theme_test.c tests/unit/hints_test.c \
  tests/unit/nav_test.c tests/unit/icons_test.c tests/unit/ra_config_test.c tests/unit/hotkeys_test.c tests/unit/bt_test.c tests/unit/wifi_test.c tests/unit/keyboard_test.c tests/unit/log_prune_test.c tests/unit/tz_test.c tests/unit/fileops_test.c \
  tests/unit/xfer_test.c tests/unit/testlog_test.c tests/unit/ports_test.c tests/unit/port_mounts_test.c tests/unit/gamescard_test.c tests/unit/device_facts_test.c tests/unit/input_test_test.c tests/unit/stick_test.c tests/unit/themev2_test.c tests/unit/shelfv_test.c tests/unit/shelf_zoom_test.c tests/unit/flip_test.c tests/unit/covers_test.c tests/unit/systems_test.c tests/unit/themepack_test.c \
  tests/unit/chip_test.c tests/unit/net_mask_test.c tests/unit/diag_logs_test.c tests/unit/recent_test.c tests/unit/saves_layout_test.c tests/unit/folders_test.c tests/unit/listing_test.c tests/unit/save_note_test.c tests/unit/netapps_test.c \
  tests/unit/update_test.c tests/unit/setnames_test.c tests/unit/lang_test.c tests/unit/cjk_test.c tests/unit/cellfont_test.c tests/unit/chrome_test.c tests/unit/logo_test.c tests/unit/themes_dir_test.c \
  tests/unit/themebg_test.c tests/unit/scrape_test.c tests/unit/raproxy_test.c tests/unit/cheevos_test.c tests/unit/romm_test.c tests/unit/ppinfo_test.c tests/unit/names_test.c tests/unit/preview_test.c tests/unit/turn_test.c tests/unit/search_test.c
SRC_UNIT = $(UNIT_TESTS) src/core/settings.c src/features/gamepic.c src/core/lang.c src/core/tz.c src/core/idle.c src/core/battery.c src/core/log.c src/features/log_prune.c src/core/listing.c src/core/folders.c src/core/setnames.c src/features/media_index.c src/features/port_art.c \
  src/core/nav.c src/features/theme.c src/features/icons.c src/core/screen.c src/core/layout.c src/core/draw.c src/core/cjk.c src/core/cellfont.c src/core/systems.c src/core/emulators.c src/features/ra_config.c src/features/hotkeys.c src/features/wifi.c src/features/keyboard.c src/features/fileops.c src/core/hints.c \
  src/features/xfer.c src/features/qrcodegen.c src/core/testlog.c src/core/device_facts.c src/features/themev2.c src/features/shelfv.c src/features/covers.c src/features/shelf.c src/features/flip.c src/features/bands.c src/features/shelf_zoom.c src/features/homelabel.c src/features/gfx.c src/features/gfx_rows.c src/core/blit.c src/features/lz4_dec.c src/features/themepack.c src/features/resume.c src/features/bt.c \
  src/features/port_mounts.c src/features/gamescard.c src/features/names_rename.c src/features/net_mask.c src/features/diag_logs.c src/features/recent.c src/features/emu_pick.c src/features/saves_layout.c src/features/save_note.c src/features/psp_disc.c src/features/save_fetch.c src/features/netapps.c \
  src/features/update.c src/core/chrome.c src/core/logo.c src/features/themes_dir.c src/features/themebg.c \
  src/scrape/ss_json.c src/scrape/ss_ident.c src/scrape/ss_gamelist.c src/scrape/ss_game.c src/scrape/ss_sched.c src/scrape/ss_util.c src/raproxy/rap_text.c \
  src/features/helper.c src/features/scraper.c src/features/romm.c src/romm/rm_text.c src/romm/rm_mdns.c src/features/cheevos.c src/features/ppinfo.c src/features/names.c src/features/preview.c src/core/blit_turn.c src/features/search.c
HDR = $(wildcard src/*/*.h src/*/*/*.h src/*/*.inc src/*/*.pin)
# src/'s folders on the include path (above).
INC = -Isrc/core -Isrc/features -Isrc/platform/linux -Isrc/platform/host -Isrc/chip/mainline -Isrc/chip/rk3326 \
  -Isrc/chip/h700 -Isrc/scrape -Isrc/raproxy -Isrc/romm

WARN = -Wall -Wextra -Wno-unused-parameter
# The commit the menu is built from, shown in Settings and logged: its hash (12 digits) and -dirty, never a tag
# name, so tagging a release changes no built byte. scripts/build_menu.sh passes it, since the build container has no
# git.
PP_VERSION ?= $(shell git describe --always --dirty --exclude='*' --abbrev=12 2>/dev/null || echo unknown)
VER = -DPP_VERSION='"$(PP_VERSION)"'
# Every file the theme converter is built from (its rule is below). Defined here, before the first rule that
# lists them: make expands a rule's prerequisites as it reads the rule, so the host and unit builds see them.
THEMEC_SRC = tools/themec/main.c tools/themec/themec.c tools/themec/img.c tools/themec/font.c tools/themec/vendor.c \
  third_party/lz4/lz4.c third_party/lz4/lz4hc.c src/features/theme.c src/features/themev2.c src/features/shelfv.c src/core/systems.c \
  src/features/themebg.c
THEMEC_HDR = $(wildcard tools/themec/*.h third_party/stb/*.h third_party/lz4/*.h) src/features/theme.h \
  src/features/themev2.h src/features/shelfv.h src/features/themebg.h src/features/themepack.h src/features/ppc.h src/core/systems.h \
  src/core/pp.h src/core/chip.h src/core/lang.h src/core/listing.h src/core/version.h src/chip/mainline/kernel_mainline.h
# The theme converter's identity: a checksum of every file it is built from (THEMEC_SRC and THEMEC_HDR, above). The
# converter writes it in a community theme's stamp, and the menu, built from the same tree, takes a stamp naming
# another as stale (src/features/themes_dir.h), so a changed converter builds community themes again.
THEMEC_ID = $(shell cat $(sort $(THEMEC_SRC) $(THEMEC_HDR)) | cksum | tr ' ' '-')
THEMEC_ID_DEF = -DPP_THEMEC_ID='"$(THEMEC_ID)"'

SAN ?= -fsanitize=address,undefined

$(HOSTOUT)/pp-menu-host: $(SRC_HOST) $(HDR) $(THEMEC_SRC) $(THEMEC_HDR)
	mkdir -p $(HOSTOUT)
	$(CC) -std=gnu11 -O1 -g $(WARN) $(SAN) $(VER) $(THEMEC_ID_DEF) $(HOST_CHIP) $(INC) -DPP_HOST -DPP_FO_TEST_HOOKS -pthread -o $@ $(SRC_HOST) -lm

host: $(HOSTOUT)/pp-menu-host

# The catalogues (src/core/lang.h) for the host tests: out/lang/<code>.mo from lang/<code>.po, each checked against
# lang/menu.pot (scripts/lang_mo.py). The image's are packed by scripts/make_frontend.py.
LANG_PO = $(filter-out lang/menu.pot,$(wildcard lang/*.po))
out/lang/%.mo: lang/%.po lang/menu.pot scripts/lang_mo.py
	mkdir -p out/lang
	python3 -I scripts/lang_mo.py $< $@

lang: $(patsubst lang/%.po,out/lang/%.mo,$(LANG_PO))

# With the RK3326 as the chip (chip.c's default): its battery files, device tree and built-in facts are what the tests
# check.
$(HOSTOUT)/pp-unit: $(SRC_UNIT) $(HDR) tests/unit/unit.h $(THEMEC_SRC) $(THEMEC_HDR)
	mkdir -p $(HOSTOUT)
	$(CC) -std=gnu11 -O1 -g $(WARN) $(SAN) $(THEMEC_ID_DEF) $(INC) -DPP_FO_TEST_HOOKS -pthread -o $@ $(SRC_UNIT) $(CHIP_TABLES) -lm

unit: $(HOSTOUT)/pp-unit
	@[ "$(PLATFORM)" = rk3326 ] || { echo "make unit: rk3326 only (its battery and device tree tests are the RK3326's)"; exit 1; }
	$(HOSTOUT)/pp-unit

# Static with musl: no loader, no libraries to read from the card. -Wl,-z,norelro and
# no PIE keep the kernel's work at exec down to mapping one file.
device:
	mkdir -p $(DEVOUT)
	$(CC) -std=gnu11 -Os $(MCPU) $(WARN) $(VER) $(THEMEC_ID_DEF) $(INC) -static -no-pie -fno-pie -ffunction-sections -fdata-sections \
	  -Wl,--gc-sections -Wl,-z,norelro -Wl,--build-id=none -s -pthread -o $(DEVOUT)/pp-menu $(SRC_DEVICE) -lm

.PHONY: lang host device shim unit

# arm64 Linux only (tests/run_tests_linux.sh): the carousel's NEON row loops against the C ones, and its
# whole-frame copy against blit.c's.
gfx-check:
	mkdir -p out/gfx-check
	$(CC) -std=gnu11 -O1 $(WARN) $(INC) -o out/gfx-check/gfx-check bench/gfx_check.c src/features/gfx_rows.c src/core/blit.c src/core/blit_turn.c src/core/screen.c src/core/layout.c src/core/draw.c src/core/cjk.c src/core/cellfont.c src/core/hints.c src/core/lang.c src/core/log.c \
	  $(CHIP_TABLES)
	out/gfx-check/gfx-check

# The games card on real file systems (tests/gamescard_check.c): Linux only, in a privileged container.
gamescard-check:
	mkdir -p out/gamescard-check
	$(CC) -std=gnu11 -O1 $(WARN) $(INC) -DPP_FO_TEST_HOOKS -o out/gamescard-check/gamescard-check tests/gamescard_check.c \
	  src/features/gamescard.c src/features/port_mounts.c src/features/resume.c src/features/saves_layout.c src/features/save_note.c src/features/psp_disc.c src/core/log.c src/core/listing.c src/core/folders.c src/core/setnames.c src/features/names_rename.c src/features/recent.c src/core/systems.c src/core/emulators.c $(CHIP_TABLES)
	out/gamescard-check/gamescard-check

# The real device sources on any arm64 Linux, through tests/device_shim.c (Linux 7.2's answers; modprobe is /bin/true).
# Test only.
shim:
	@[ "$(PLATFORM)" = rk3326 ] || { echo "make shim: rk3326 only so far (tests/device_shim.c answers as its kernel)"; exit 1; }
	mkdir -p out/shim
	$(CC) -std=gnu11 -O1 -g $(WARN) $(VER) $(THEMEC_ID_DEF) $(INC) -DPP_MODPROBE='"/bin/true"' -static -pthread -Wl,--wrap=open \
	  -Wl,--wrap=ioctl -Wl,--wrap=mount \
	  -o out/shim/pp-menu-shim $(SRC_DEVICE) tests/device_shim.c

# PLATFORM=h700's device code (key table, lid switch, headphone jack and the speaker, backlight
# class, the five mixer writes and the test mode's lines and tone, fb0 for the first frame, the KMS
# card by its driver's name with two DRM devices, the hand-over's ioctls, the GPU module's load and
# wait with a stand-in modprobe, js0's map, the read-ahead with short waits and a slow stand-in
# card) against a stand-in kernel, tests/h700_mainline_check.c. Linux only, test only:
# tests/run_tests_linux.sh runs it.
H700M_DEF = -DPP_MODPROBE='"/tmp/pp-h700m-modprobe"' \
  -DPP_RA_CHUNK=16384 -DPP_RA_TEST_DELAY_US=1000
h700-mainline-check:
	mkdir -p out/h700-check
	$(CC) -std=gnu11 -O1 -g $(WARN) $(H700M_DEF) $(INC) -static -pthread -Wl,--wrap=open -Wl,--wrap=ioctl -Wl,--wrap=opendir \
	  -Wl,--wrap=inotify_add_watch \
	  -o out/h700-check/h700-mainline-check tests/h700_mainline_check.c src/platform/linux/input_evdev.c src/chip/mainline/kernel_mainline.c src/chip/h700/kernel_h700_mainline.c \
	  src/platform/linux/display_fb.c src/core/screen.c src/core/layout.c src/core/hints.c src/core/lang.c src/core/draw.c src/core/cjk.c src/core/cellfont.c src/core/blit.c src/core/blit_turn.c src/chip/h700/readahead.c src/core/testlog.c src/core/device_facts.c \
  src/chip/h700/hdmi_h700.c src/core/game_stop.c $(CHIP_TABLES) $(CHIP_HOOKS)
	out/h700-check/h700-mainline-check

.PHONY: h700-mainline-check

# The media helper, pp-media. Device: run scripts/build_media.sh, which builds
# ffmpeg and tinyalsa into out/ and calls `make media` inside PaperPlane's musl SDK, set media.
# media-host: for host tests only, against an installed ffmpeg (FF_HOST, Homebrew's on a Mac).
# That ffmpeg is never shipped; this build has no PCM, so sound is reported unavailable. With the
# sanitizers ($(SAN)), as pp-menu-host: a use of freed memory fails the tests at once, where the
# device's musl build only hangs now and then (the sound thread's struct after a failed open).
# One source and one sound path for every platform (the PCM opened on the sound thread, fades,
# silence fill, a stop that never waits; the "P" warm-up only where the menu sends it, the device
# fact PP_CAP_SPEAKER_WARMUP: not the V4). Its test-boot lines are logged only with pp_testlog=1
# (src/helper/pp_media.c says which). PLATFORM=h700: for the Cortex-A53, against ffmpeg and
# tinyalsa built for it from the same pinned archives (scripts/build_media.sh: out/ffmpeg-a53,
# out/tinyalsa-a53), into out/device-h700/pp-media. The cover cache's files are LZ4 HC compressed with the vendored
# LZ4 (third_party/lz4, as the theme converter).
MEDIA_SRC = src/helper/pp_media.c third_party/lz4/lz4.c third_party/lz4/lz4hc.c
MEDIA_HDR = src/features/media_proto.h src/features/ppc.h src/core/version.h third_party/lz4/lz4.h third_party/lz4/lz4hc.h
ifeq ($(PLATFORM),h700)
MEDIA_OUT = $(DEVOUT)
FF ?= out/ffmpeg-a53
TA ?= out/tinyalsa-a53
else
MEDIA_OUT = out/device
FF ?= out/ffmpeg
TA ?= out/tinyalsa
endif
FF_HOST ?= /opt/homebrew/opt/ffmpeg
FF_LIBS = -lavformat -lavcodec -lswscale -lswresample -lavutil

media:
	mkdir -p $(MEDIA_OUT)
	$(CC) -std=gnu11 -O2 $(MEDIA_MCPU) $(WARN) $(VER) -DPP_MEDIA_TINYALSA -Ithird_party/lz4 -I$(FF)/include -I$(TA)/include \
	  -static -no-pie -fno-pie -ffunction-sections -fdata-sections -Wl,--gc-sections -Wl,-z,norelro \
	  -Wl,--build-id=none -s -pthread -o $(MEDIA_OUT)/pp-media $(MEDIA_SRC) -L$(FF)/lib -L$(TA)/lib $(FF_LIBS) -ltinyalsa -lz -lm

$(HOSTOUT)/pp-media-host: $(MEDIA_SRC) $(MEDIA_HDR)
	mkdir -p $(HOSTOUT)
	$(CC) -std=gnu11 -O1 -g $(WARN) $(SAN) $(VER) -Ithird_party/lz4 -I$(FF_HOST)/include -pthread -o $@ $(MEDIA_SRC) \
	  -L$(FF_HOST)/lib $(FF_LIBS)

media-host: $(HOSTOUT)/pp-media-host

.PHONY: media media-host

# The theme converter, ppthemec (tools/themec/themec.h): host (our build's scripts/build_theme.py and the converter's
# tests: tests/run_themec.sh), with the sanitizers as the host build; device (static musl aarch64, beside pp-menu as
# bin/ppthemec on the image: community themes), built with the menu by scripts/build_menu.sh. Pure C: the shared theme
# code (src/features/theme.c, themev2.c, src/core/systems.c) and the vendored stb_image, stb_truetype and LZ4
# (third_party/, pinned in third_party/pins.json), nothing else. -ffp-contract=off: the glyphs' floating-point sums
# give the same coverage on every machine.
THEMEC_INC = -Itools/themec -Ithird_party/stb -Ithird_party/lz4 -Isrc/core -Isrc/features -Isrc/chip/mainline
THEMEC_FLAGS = -std=c11 $(WARN) -ffp-contract=off $(VER) $(THEMEC_ID_DEF) $(THEMEC_INC)

out/themec/ppthemec: $(THEMEC_SRC) $(THEMEC_HDR)
	mkdir -p out/themec
	$(CC) -O1 -g $(THEMEC_FLAGS) $(SAN) -o $@ $(THEMEC_SRC) -lm

themec: out/themec/ppthemec

# Every file the compiler reads for the converter, as it lists them (tests/run_build_theme.py hashes them).
themec-deps:
	@$(CC) -MM $(THEMEC_FLAGS) $(THEMEC_SRC)

themec-device:
	mkdir -p $(DEVOUT)
	$(CC) -Os $(MCPU) $(THEMEC_FLAGS) -static -no-pie -fno-pie -ffunction-sections -fdata-sections \
	  -Wl,--gc-sections -Wl,-z,norelro -Wl,--build-id=none -s -o $(DEVOUT)/ppthemec $(THEMEC_SRC) -lm

.PHONY: themec themec-deps themec-device

# The scraper, pp-scrape (src/scrape/pp_scrape.c): ScreenScraper's games, media and texts for Settings > Apps >
# Scraper. Pure C with the menu's listing and systems table; the image's curl does the HTTPS (src/scrape/ss_http.h).
# Its developer key comes from a header scripts/ss_key.py writes (out/gen/ss_key.h, from the key file outside every
# repository; without one the header says there is none and the menu shows no Scraper row). Device: static musl
# aarch64, beside pp-menu as bin/pp-scrape, built with the menu by scripts/build_menu.sh. scrape-host: the tests'
# build, with the sanitizers, a fixed stand-in key (tests/scrape/fake-key.env) and PP_SCRAPE_TEST (its server, CA,
# curl and waits from the environment: never in a device build).
SCRAPE_SRC = src/scrape/pp_scrape.c src/scrape/ss_json.c src/scrape/ss_ident.c src/scrape/ss_gamelist.c src/scrape/ss_game.c \
  src/scrape/ss_http.c src/scrape/ss_sched.c src/scrape/ss_util.c src/core/listing.c src/core/folders.c src/core/setnames.c src/core/systems.c src/core/emulators.c src/features/ppinfo.c
SCRAPE_HDR = $(wildcard src/scrape/*.h) src/core/listing.h src/core/folders.h src/features/names_rename.h src/core/setnames.h src/core/systems.h src/core/emulators.h src/core/pp.h src/core/version.h src/features/ppinfo.h
SCRAPE_INC = -Isrc/scrape -Isrc/core -Isrc/chip/mainline -Isrc/features

out/gen-test/ss_key.h: tests/scrape/fake-key.env scripts/ss_key.py
	mkdir -p out/gen-test
	install -m 600 tests/scrape/fake-key.env out/gen-test/fake-key.env
	PP_SS_ENV=out/gen-test/fake-key.env python3 -I scripts/ss_key.py header $@

$(HOSTOUT)/pp-scrape-host: $(SCRAPE_SRC) $(SCRAPE_HDR) out/gen-test/ss_key.h
	mkdir -p $(HOSTOUT)
	$(CC) -std=gnu11 -O1 -g $(WARN) $(SAN) $(VER) -DPP_SCRAPE_TEST $(SCRAPE_INC) -Iout/gen-test -pthread -o $@ $(SCRAPE_SRC)

scrape-host: $(HOSTOUT)/pp-scrape-host

# The same without a key (tests/test_scrape.py: --has-key says no, a run stops at once).
out/gen-nokey/ss_key.h: scripts/ss_key.py
	mkdir -p out/gen-nokey
	PP_SS_ENV=out/gen-nokey/none.env python3 -I scripts/ss_key.py header $@

$(HOSTOUT)/pp-scrape-nokey: $(SCRAPE_SRC) $(SCRAPE_HDR) out/gen-nokey/ss_key.h
	mkdir -p $(HOSTOUT)
	$(CC) -std=gnu11 -O1 -g $(WARN) $(SAN) $(VER) -DPP_SCRAPE_TEST $(SCRAPE_INC) -Iout/gen-nokey -pthread -o $@ $(SCRAPE_SRC)

# out/gen/ss_key.h: scripts/build_menu.sh writes it on the host before the build (the container has no network and
# no home folder).
scrape-device:
	mkdir -p $(DEVOUT)
	$(CC) -std=gnu11 -Os $(MCPU) $(WARN) $(VER) $(SCRAPE_INC) -Iout/gen -static -no-pie -fno-pie -ffunction-sections -fdata-sections \
	  -Wl,--gc-sections -Wl,-z,norelro -Wl,--build-id=none -s -pthread -o $(DEVOUT)/pp-scrape $(SCRAPE_SRC)

.PHONY: scrape-host scrape-device

# RetroAchievements' helper, pp-raproxy (src/raproxy/pp_raproxy.c): the login, the server the emulators talk to and the
# offline unlocks, for Settings > Apps > RetroAchievements. The scraper's curl, JSON and file helpers. Device: static musl
# aarch64, beside pp-menu as bin/pp-raproxy (scripts/build_menu.sh). raproxy-host: the tests' build, with the sanitizers
# and PP_RAPROXY_TEST (its server, CA, curl, clock and waits from the environment: never in a device build).
RAPROXY_SRC = src/raproxy/pp_raproxy.c src/raproxy/rap_text.c src/raproxy/rap_store.c src/scrape/ss_http.c src/scrape/ss_json.c \
  src/scrape/ss_util.c
RAPROXY_HDR = $(wildcard src/raproxy/*.h src/scrape/*.h) src/core/version.h
RAPROXY_INC = -Isrc/raproxy -Isrc/scrape -Isrc/core

$(HOSTOUT)/pp-raproxy-host: $(RAPROXY_SRC) $(RAPROXY_HDR)
	mkdir -p $(HOSTOUT)
	$(CC) -std=gnu11 -O1 -g $(WARN) $(SAN) $(VER) -DPP_RAPROXY_TEST -D_GNU_SOURCE $(RAPROXY_INC) -pthread -o $@ $(RAPROXY_SRC)

raproxy-host: $(HOSTOUT)/pp-raproxy-host

raproxy-device:
	mkdir -p $(DEVOUT)
	$(CC) -std=gnu11 -Os $(MCPU) $(WARN) $(VER) -D_GNU_SOURCE $(RAPROXY_INC) -static -no-pie -fno-pie -ffunction-sections -fdata-sections \
	  -Wl,--gc-sections -Wl,-z,norelro -Wl,--build-id=none -s -pthread -o $(DEVOUT)/pp-raproxy $(RAPROXY_SRC)

.PHONY: raproxy-host raproxy-device

# The RomM downloader, pp-romm (src/romm/pp_romm.c), for Settings > Apps > RomM: the menu's systems and folders, the
# scraper's curl, JSON and file helpers. Device: static musl aarch64, beside pp-menu as bin/pp-romm
# (scripts/build_menu.sh). romm-host: the tests' build, with the sanitizers and PP_ROMM_TEST (its CA, curl, waits and
# name lookup from the environment: never in a device build).
ROMM_SRC = src/romm/pp_romm.c src/romm/rm_text.c src/romm/rm_mdns.c src/scrape/ss_http.c src/scrape/ss_json.c src/scrape/ss_ident.c \
  src/scrape/ss_util.c src/scrape/ss_gamelist.c src/core/listing.c src/core/folders.c src/core/setnames.c src/core/systems.c src/core/emulators.c src/features/ppinfo.c
ROMM_HDR = $(wildcard src/romm/*.h) $(SCRAPE_HDR)
ROMM_INC = -Isrc/romm $(SCRAPE_INC)

$(HOSTOUT)/pp-romm-host: $(ROMM_SRC) $(ROMM_HDR)
	mkdir -p $(HOSTOUT)
	$(CC) -std=gnu11 -O1 -g $(WARN) $(SAN) $(VER) -DPP_ROMM_TEST $(ROMM_INC) -pthread -o $@ $(ROMM_SRC)

romm-host: $(HOSTOUT)/pp-romm-host

romm-device:
	mkdir -p $(DEVOUT)
	$(CC) -std=gnu11 -Os $(MCPU) $(WARN) $(VER) $(ROMM_INC) -static -no-pie -fno-pie -ffunction-sections -fdata-sections \
	  -Wl,--gc-sections -Wl,-z,norelro -Wl,--build-id=none -s -pthread -o $(DEVOUT)/pp-romm $(ROMM_SRC)

.PHONY: romm-host romm-device
