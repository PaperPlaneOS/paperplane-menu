# Changelog

What changed in the PaperPlane menu, newest first.

The menu is released with PaperPlane and takes its version: a release's heading is `## MAJOR.MINOR.PATCH (YYYY-MM-DD)`
and its tag `vMAJOR.MINOR.PATCH`, in this repository and PaperPlane's. Changes not yet in a release are under
Unreleased.

## Unreleased

### Added
- **Themes:** `shelf.flip = default` offers Flip and makes it the theme's own game list. The converter accepts placed
  text beside a slot strip narrower than the screen (only the strip's drawn columns count).
- **Focus mode:** Settings > General > Focus mode, Off or one system: the menu then starts on that system's game list,
  in the theme's game-list view, with no home screen. B at the list's top does nothing, Start opens Settings, Menu opens
  Recent games with that system's games only. Only its folder is read at the start. A change applies when Settings
  closes. The first start asks for it after the theme. Saved as `focus=off|<folder>`.
- **Kernel log per boot:** on a test boot or with Diagnostic logs on, `PaperPlane/logs/kernel-<n>.txt` gets the
  kernel's lines since the last checkpoint, masked: with the log's first flush, after each game, just before a sleep,
  after the wake and at the menu's exit (it replaces `kernel-after-game.txt`), at most 2 MiB a boot. A port's run is
  kept as `ports/<name>-<n>-<game>.txt` (the newest 10), the sleep lines carry the battery's charge and voltage, and
  the test boot's log lines that cost no read of their own (read-ahead pauses, vsync, shader cache, random pool,
  button sounds' device) are written too. MAC addresses in BlueZ's object paths are masked. With Diagnostic logs on, a
  long boot's log keeps its later lines: once the 256 KiB buffer is three quarters full the menu writes it to the card
  and drops what is written (it stopped after 256 KiB before).

### Changed
- **Cart:** game lists open in Flip until the person chooses. Settings > Game list's values are Shelf and Flip (were
  Theme and Flip), saved as `game_list=shelf|flip` only once chosen; choosing a theme goes back to the theme's own. A
  smaller slot strip, as wide as the widest cart, with the game's place ("5/11") at the bottom right beside it.
- **Scraper:** while a run goes on the device no longer sleeps on its own, so Wi-Fi stays connected and the run
  finishes; the screen still goes off, and a Power tap or the lid still sleeps (the run waits, as before). Not while
  the run waits for the battery or for ScreenScraper's daily limit, nor after 15 minutes of waiting in a row for the
  network or the site. Once it stops keeping the device awake, the sleep comes Sleep delay later. Each change is a
  `scraper awake=` line in the menu's log.
- **Diagnostic logs:** until the person chooses, the setting follows the update channel: On with Beta, Off with Stable,
  and a change of channel applies at once. Settings shows what is in force; a choice is saved as `diag_logs=on|off`
  and wins over the channel. An older `diagnostic_logs` line is not read (every save wrote it, so it was no choice).
- **Log number:** the menu's `boot-<n>.txt` and PaperPlane's records of the same boot (`system-<n>.txt`, all in
  GAMES's `PaperPlane/logs`) share one number, kept on tmpfs for the boot: whichever needs it first takes it from
  `boot_count.txt`, and a menu started again in the same boot goes on with its file.
- **Games' picture:** every RetroArch system draws through the sharp-bilinear-simple shader (libretro's glsl-shaders):
  pixels stay sharp and even at any scale, the TV's too; at an exact integer scale the picture is as before. RetroArch
  finds it as each core's own shader preset on the root, so a preset saved on GAMES still wins, and Video Shaders off
  in RetroArch's menu, saved, turns it off. Ports and standalone PPSSPP are as before.
- **RetroArch's menu:** A confirms and B goes back, as in the menu (RetroArch's default was the other way round).
  Games' buttons and the hotkeys are as before.
- **Standalone PPSSPP** is packed in `/frontend/paperplane/ppsspp-standalone` (it was `ppsspp/`).
- **Version:** each program reports its commit's 12-digit hash (and -dirty), never a tag name, so tagging a release
  changes no built byte.
- **Licence:** the menu and its media helper are now GPL-3.0-or-later (they were GPL-2.0-only).

### Added
- **Background:** Settings > Appearance > Background sets the menu's colours: Charcoal (as before), Black or Slate,
  or the light White, Beige or Sand, with dark text and light bars everywhere the menu draws (Art Book Next's
  carousel keeps its own colours). The Starting and Resuming screens stay black.
- **Font:** Settings > Appearance > Font: Ubuntu (Ubuntu Mono, the default), Classic (the menu's font so far, built
  in), Rounded (Rounded M+ 1m), Recursive (Recursive Mono Casual) or Departure (Departure Mono, sharp pixels), all with
  the same fixed-width columns. It applies at once. A font other than Classic reads its own file beside the menu
  (`/frontend/paperplane/fonts/`) at start; Classic opens none, and a missing or unreadable file draws in Classic. Chinese text keeps its own glyphs. Art Book Next keeps
  its own fonts.
- **简体中文 (Simplified Chinese):** the menu in Chinese, from its list at the first start or Settings > General >
  Language. Chinese text draws from a glyph file beside the menu (`/frontend/paperplane/fonts/cjk-sc.bin`, Noto Sans
  SC), opened on the first Chinese character drawn. Chinese game, file and Wi-Fi names now show in every language
  (they were "?" before). English opens neither file. The 12-hour clock reads 下午12:59.
- **Languages:** English, Español (Latin America) and Português (Brasil). The first start lists the languages before
  the theme picker, each in its own name; Settings > General > Language changes it at once. English reads nothing
  extra at start; another language reads one small catalogue (`/frontend/paperplane/lang/<code>.mo`) before the first
  screen with text. Game, file, folder and system names and button names stay as they are.
- **Update channel:** Settings > General > Update channel, Stable (the default) or Beta, on devices with Wi-Fi: which
  updates the check over the network offers. On Beta the Update screen's title reads "Update · Beta". A device never
  installs an older version, so back on Stable it keeps its version until Stable has a newer one.
- **Update:** Settings > Update installs a new PaperPlane from an update file in `GAMES/Update`, with its progress,
  then restarts; the next start says whether it was installed. About shows PaperPlane's version. With Wi-Fi, Check
  for updates (X) looks for a newer PaperPlane online, and Download (A) brings it to `GAMES/Update` with its
  progress, ready to install; B stops a download, and the next Download carries on from where it stopped.
- **Tailscale and Syncthing:** Settings > Network > Tailscale signs in with a QR code and shows the handheld's name
  and address on the tailnet (with SSH on, the SSH login at that address). Settings > Network > Syncthing has Sync now, Folders (Saves, States and Screenshots,
  every folder Syncthing has, and the folders other devices offer), Devices (pair, forget, this device's ID) and the
  web page's address. Both are off until switched on, and paused during games.
- **PSP emulator:** Settings > PSP emulator runs PSP games in Standalone (PPSSPP's own program, the default; its
  menu: Menu+X) or RetroArch. Standalone games save and resume like RetroArch games, appear in Recent games, follow
  the Hotkeys tab, and move between the device and the TV mid-game.
- **Settings in tabs:** General, Appearance, Network, Hotkeys and Apps; L1 and R1 switch tabs.
- **Hotkeys:** Settings > Hotkeys sets RetroArch's hotkeys: the hotkey button (Menu, or F), fast forward (hold and
  toggle), save and load state, state slot, FPS, screenshot, RetroArch's menu and quit. A button already in use asks
  to swap. The values are RetroArch's own saved settings, so a change saved in RetroArch's menu shows there too. New
  defaults, with Menu or F held: L2 save state, R2 load state, R1 fast forward. RetroArch's on-screen notifications
  are on, as upstream has them, without the animation at a game's start.
- **One menu for every device.** One `pp-menu` binary runs on the A10 Mini V4, the R36S V30, the RG SP, the
  RG34XX and the RG40XXH. The chip is found from the device tree before the first frame, and the device's facts file
  says what the device has (lid, jack, Wi-Fi, HDMI, Bluetooth); Settings shows only those.
- **Bluetooth controllers** on the H700 devices: Settings > Bluetooth (on and off, scan, pair, forget). A controller
  drives the menu as soon as it connects and shares player 1 with the built-in gamepad in games; Home opens
  RetroArch's menu, Home+Start returns to the menu.
- **HDMI** on the H700 devices: the menu, games and sound move to the TV when it is connected, and back to the
  device when it is unplugged. The game saves for the move as the game switcher's exit save does.
- **RG40XXH sticks:** the left stick moves the menu, Input test shows both sticks, L3 and R3, and games get both
  sticks as analog input.
- **Ports** (PortMaster) on every device.
- **Resume into game:** quitting a game saves its state, and the next launch restores it, with the last frame on
  screen until the game is back. The power-off's save is the game switcher's exit save.
- **Game switcher:** Fn/Menu on a home screen or a game list opens Recent games, the last 20 games played with the
  frame each exited on: A resumes, Y restarts, X removes, Left/Right slide between them. A zooms the picture to where
  the game appears while it loads; Y fades to black. Every game's exit saves its state (Settings > Game
  switcher, on by default, shows or hides Recent games). The home screen's footer shows its button (Menu, or F) while
  it is on.
- **Games go on where they were left:** A on a game in its list resumes the state it saved at its last exit, as A in
  Recent games does; with none, the game starts as usual (standalone PPSSPP: its newest save state, Auto load
  savestate at Newest save). Y on the list starts it from its beginning, as Y in Recent games does.
- **Starting a game:** the screen fades to black while the game starts, with no wait added, and the game fades in
  from black over its first quarter second. "Starting" and the game's name, on black, fade in only when the game
  takes more than a second; for Nintendo 64, Dreamcast and PSP games at once, as the screen fades. The same for
  ports, standalone PSP games, RetroArch's own menu, and Y in Recent games (the fade-in in RetroArch only).
- **Input test:** Settings > Input test shows every button and stick the device has, lit while held.
- **Themes:** Settings > Theme: Hangar - List (the default), Hangar - Grid, or Art Book Next, a carousel of the
  systems' artwork.
- **Community themes:** a theme folder copied to `GAMES/PaperPlane/themes/` is listed in Settings > Appearance >
  Theme. The menu converts it for the screen when it is chosen ("Preparing theme", with its progress; B hides it and
  the Theme row says "Preparing..."), and again after it changes on the card; a theme that cannot be used says why on
  the Theme row ("Can't open theme (Low contrast)") and in `errors.txt` in its folder. A theme can give each system
  its own background, move, restyle or hide the systems page's and game lists' texts, and name the scraped artwork it
  works best with (`theme.uses`: labels or box art), which choosing it in Settings says, pointing to the Scraper (Cart:
  labels). The theme kit (`scripts/make_theme_kit.py`) previews a theme's screens at every screen size on a
  Mac or Linux computer, and holds a starter theme, a fuller example, the key reference and a theme spec to give an
  AI assistant (`kit/`).
- **Files:** Settings > Files, a file manager for `GAMES`: copy, move, rename, delete and new folder, several items at
  once, with progress and cancel.
- **Wi-Fi:** a status icon and Settings > Wi-Fi (networks in range, connect with an on-screen keyboard, forget).
- **File transfer:** `GAMES` over Wi-Fi in any browser or over WebDAV, with a QR code that logs the browser in.
- **SSH:** Settings > SSH (after Wi-Fi), off by default.
- **Clock:** Settings > Time zone (68 zones with their daylight-time rules) and Set time automatically over Wi-Fi.
- **RetroArch's menu and settings:** F+X opens RGUI in a game; Settings > Open RetroArch and Reset RetroArch. Saved
  settings live on `GAMES`; the settings games need on the device are applied after them.
- **Box art and video previews** beside the games, with optional preview sound.
- **Screensaver:** after Settings > General > Screensaver delay (Off, 1, 2, 5 or 10 m; 2 m by default) with no key on
  the home screen, a game list, Recent games or Settings, the games' clips play full screen one after another, with
  the game's name and system over the bottom. A plays the game shown, as A in its list does; any other key goes
  back. Screensaver sound: Off (the default), 1, 2 or 3 (as loud as the previews). Screen off delay counts from the
  screensaver's start. Without clips on the card it never starts.
- **System icons** (original artwork), a grid view and accent colours.
- **Sleep:** screen off, sleep and power off after idle timers (Settings > General: Screen off delay, Sleep delay,
  Power off delay); a Power tap or a lid close always sleeps. Sleep delay (Immediately, 1, 5 or 15 m) times only the
  sleep after the timer's screen off; with Screen off delay at Never it shows a dimmed Never and cannot be changed,
  its own value coming back with a time on Screen off delay. On a device that does not sleep on the charger (A10 Mini
  V4, R36S) a tap there only turns the screen off, and pulling the charger then sleeps at once.
- **Battery** level and charging in the status bar.
- **Logs:** one log per boot on `GAMES/PaperPlane/logs/`, the newest 100 kept. On test boots the kernel's log after
  each game is kept too, without network names or addresses.
- **Saves by system:** saves and states in a folder per system (`Saves/GBA/`, `States/GBA/`), screenshots in
  `Screenshots/`.
