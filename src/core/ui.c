/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: screens. */
#include <stdint.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "carousel.h"
#include "covers.h"
#include "cellfont.h"
#include "chrome.h"
#include "logo.h"
#include "device_facts.h"
#include "draw.h"
#include "files_screen.h"
#include "gameinfo.h"
#include "gfx.h"
#include "grid.h"
#include "hints.h"
#include "input_test.h"
#include "keyboard.h"
#include "lang.h"
#include "tz.h"
#include "layout.h"
#include "media.h"
#include "media_proto.h"
#include "nav.h"
#include "openzoom.h"
#include "preview.h"
#include "testlog.h"
#include "theme.h"
#include "theme_picker.h"
#include "themes_dir.h"
#include "ui.h"
#include "ui_colours.h"
#include "wifi.h"
#include "wifi_screen.h"
#include "xfer_screen.h"
#include "scraper.h"
#include "scraper_screen.h"
#include "romm.h"
#include "romm_screen.h"
#include "cheevos.h"
#include "cheevos_screen.h"
#include "update_screen.h"
#include "bt.h"
#include "bt_screen.h"
#include "pico8.h"
#include "pico8_screen.h"
#include "ports.h"
#include "power_hold.h"
#include "psp_sa.h"
#include "emulators.h"
#include "screensaver.h"
#include "shelf.h"
#include "shelfv.h"
#include "flip.h"
#include "readahead.h"
#include "sleep_h700.h" /* Power off delay's row: rtc1 (kernel_h700_mainline.h) */
#include "switcher.h"
#include "hotkeys.h"
#include "netapps.h"
#include "netapps_screen.h"
#include "gamescard.h"
#include "search_screen.h"


/* The shared parts (title bar, footer, list, preview, messages, dialogs) come from the layout,
 * made once when the display opened (layout.h: 720x540 and 720x480 as before). Short names for
 * what this file reads most. */
#define LAY      pp_layout
#define TITLE_H  (LAY.title.h)
#define FOOT_H   (LAY.foot.h)
#define ROW_H    (LAY.row_h)
#define LIST_Y   (LAY.list.y)
#define LIST_H   (LAY.list.h)
#define ROWS     (LAY.rows)
#define TEXT_X   (LAY.margin)
#define BODY_CW  (LAY.cw) /* pp_font_body's width: 12, 16 or 24 (steps 1, 2, 3) */
#define LIST_COLS (LAY.list_cols)
#define FOOT_COLS (LAY.foot_cols)
#define HINT_COLS 3 /* Settings' hint line: the info icon (the font's height, two columns) and a column's gap */
#define STACK_MAX 32
#define LOW_PERCENT 15

/* The preview, right of the list, in a folder with media folders or a system with a gamelist (layout.h preview,
 * preview.h). Elsewhere the list keeps the full width. */
#define SPLIT_W  (LAY.split_w)  /* the list's width beside it */

/* Settings page: label column, then the value (layout.h pp_layout.set), and a hint line for the
 * selected row above the footer. Shorter rows than a list's. */
#define SET_ROW_H (LAY.set.row_h)
#define SET_VALUE_X (LAY.set.value_x)
#define SET_VALUE_COLS (LAY.set.value_cols)
#define SET_LIST_Y (ui.set_tab < TAB_COUNT ? LAY.set.list_y : LAY.list.y) /* the rows, under the tab bar; a submenu has none */
/* After the settings, two rows that do something rather than hold a value: RetroArch's own
 * menu, and putting its settings back. As many rows show as fit, and the page scrolls to the
 * rest. On an image with Wi-Fi (wifi.h) a "Wi-Fi" row comes first, and opens the Wi-Fi screen;
 * without, the page is exactly as before. "About" is the last row. */
#define ROW_RA_MENU  SET_COUNT
#define ROW_RA_RESET (SET_COUNT + 1)
#define ROW_WIFI     (SET_COUNT + 2)
/* "Set time automatically", after "Time zone", on an image whose base sets the time over Wi-Fi
 * (wifi.h pp_time_auto_available). Saved by PaperPlane, not in settings.txt. */
#define ROW_TIME_AUTO (SET_COUNT + 3)
/* "Files" (files_screen.h), after the settings and before the RetroArch rows: the rows that open
 * something together at the end, and the RetroArch rows still the last two. */
#define ROW_FILES    (SET_COUNT + 4)
/* "File transfer" (xfer_screen.h), after Files, on an image whose base has the server
 * (pp_xfer_available). */
#define ROW_XFER     (SET_COUNT + 5)
/* "About": the last row, opening a page of the device's name, the
 * display, the battery, the memory and the menu's version (they were under the rows before). */
#define ROW_ABOUT    (SET_COUNT + 6)
/* "SSH" (wifi.h pp_ssh_available), right after "Wi-Fi", on an image whose base has the server: the
 * switch, saved by PaperPlane on GAMES, not in settings.txt. The server runs while it and Wi-Fi are on. */
#define ROW_SSH      (SET_COUNT + 7)
/* "Input test" (input_test.h): after "Reset RetroArch" and before "About", on every device. */
#define ROW_INPUT_TEST (SET_COUNT + 8)
/* "Bluetooth" (bt.h), right after "SSH", on an image with PaperPlane's Bluetooth: Off, Turning on..., On, the
 * connected controller's name, Restart needed. A opens the Bluetooth screen. */
#define ROW_BT       (SET_COUNT + 9)
/* Its hint: the login (PaperPlane's default), with the address once Wi-Fi
 * has one. */
#define SSH_HINT     N_("Username root, password paperplane")
/* "Resume game"'s hint: the shorter wording, one text everywhere. The longer one, "On reboot resume directly
 * into the game running on shutdown." (61 columns), fits no hint line the layout rules check below 854 wide;
 * this one fits every size and text size they check (46 columns at most fit at 640x480). */
#define RESUME_HINT  N_("Resume the game running at shutdown")
/* The timer rows' hints: when each one counts from (Screen off delay from the screensaver's start while it has a
 * delay), or what a dimmed one needs (settings.h pp_setting_locked); the screensaver sound's, what it is. */
#define HINT_FROM_KEY         N_("After the last button press")
#define HINT_FROM_SCREEN_OFF  N_("After the screen turns off")
#define HINT_NEEDS_SCREEN_OFF N_("Needs a Screen off delay")
#define HINT_FROM_SLEEP       N_("After the device goes to sleep")
#define HINT_FROM_SAVER       N_("After the screensaver starts")
#define HINT_SAVER_SOUND      N_("Volume of the screensaver's videos")
#define HINT_NEEDS_SAVER      N_("Needs a Screensaver delay")
#define HINT_NEEDS_VIDEO      N_("Needs Show preview video")
/* What a row does, where its name alone may not say. */
#define HINT_RECENT           N_("Enables the recent games menu")
#define HINT_ONE_SYSTEM       N_("Only shows this system's games")
#define HINT_VIDEO            N_("Plays preview video when selecting games")
#define HINT_CARD             N_("Enables 2nd SD slot for games")
#define HINT_TAP_TO_POWER     N_("Turns on with a short press")
/* "Install PortMaster" (ports.h), after File transfer, on an image with Ports and Wi-Fi (it
 * downloads; without Wi-Fi PortMaster is copied from a computer) while Roms/ports/PortMaster.sh is missing
 * (looked at when Settings opens). */
#define ROW_PORTMASTER (SET_COUNT + 10)
/* Settings > Hotkeys' rows (hotkeys.h): one a hotkey, PP_HK_* in order, then "Reset to defaults". */
#define ROW_HK(hk)   (SET_COUNT + 11 + (hk))
#define ROW_HK_RESET ROW_HK(PP_HK_COUNT)
/* "Tailscale" and "Syncthing" (netapps_screen.h), after "SSH", on an image with PaperPlane's service: Off, On, Sign in
 * (Tailscale) or Syncing... (Syncthing). A opens the service's screen. */
#define ROW_TAILSCALE (ROW_HK_RESET + 1)
#define ROW_SYNCTHING (ROW_HK_RESET + 2)
/* "Update" (update_screen.h), before "About", on an image with PaperPlane's ppupdate: A opens the Update screen. */
#define ROW_UPDATE    (ROW_HK_RESET + 3)
/* "Scraper" (scraper_screen.h), after "File transfer", on an image with the scraper and its key (scraper.h
 * pp_scr_available, looked at when Settings first opens): A opens the Scraper screen. */
#define ROW_SCRAPER   (ROW_HK_RESET + 4)
/* "RetroAchievements" (cheevos_screen.h), after "Scraper", on an image with pp-raproxy and Wi-Fi (cheevos.h
 * pp_chv_available): A opens the RetroAchievements screen. */
#define ROW_CHEEVOS   (ROW_HK_RESET + 5)
/* "RomM" (romm_screen.h), after "Scraper", on an image with pp-romm and Wi-Fi: A opens the RomM screen. */
#define ROW_ROMM      (ROW_HK_RESET + 8)
/* "2nd SD card" (gamescard.h pp_gc_use), after the settings of games, while a card is in the second slot that can
 * hold them: kept for each card, not in settings.txt. */
#define ROW_CARD      (ROW_HK_RESET + 6)
#define TXT_CARD      N_("2nd SD card")
/* "Install PICO-8" (pico8_screen.h), after "Install PortMaster", on an image with Python and the installer while PICO-8
 * is not in Roms/pico8 (pico8.h pp_pico8_offered, looked at when Settings opens). */
#define ROW_PICO8     (ROW_HK_RESET + 7)
#define HINT_PICO8    N_("Needs your own copy of PICO-8")
/* "Power management", "Time & language" and "Emulators": A opens the submenu, a page of rows of its own (enum set_tab
 * PAGE_*). */
#define ROW_PAGE(page) (ROW_HK_RESET + 9 + (page) - TAB_COUNT)
#define SET_VISIBLE  (LAY.set.rows) /* 13 at 540 high, 11 at 480: under the tab bar, the hint line above the footer */

/* What the menu says on the systems page with no card or no games, and the hint for PaperPlane's
 * text menu (F+Start). */
#define TXT_CANNOT_READ "Failed to read the GAMES partition."
#define TXT_NO_GAMES_2 N_("Copy them to the folders in Roms on GAMES.")
#define TXT_NO_GAMES_3 N_("README.txt on GAMES lists the folders.")
#define TXT_NO_GAMES_CARD N_("Copy them to Roms folders on the 2nd SD card.")
#define TXT_CARD_ASK N_("Use 2nd SD card for games?")
/* The first start's language list and theme picker: their title and footer. */
#define PICK_TITLE N_("Choose a theme")
#define PICK_HINTS N_("A Select")
/* The same opened from Settings, and a setting's choices; and the footer of a row A opens them from. */
#define CHOICE_HINTS N_("A Select    B Back")
#define CHOICE_ROW_HINTS N_("A Open    Left/Right Change    B Back")
/* The home footers: the systems page's, with the search's button (find_hints) or without; and with no systems (no
 * games, no card) the text menu's hint too on a device whose F+Start opens it (its fact PP_CAP_TEXT_MENU,
 * device_facts.h; never on the first frame, whose footer is empty). Each ends with Recent games' button (home_hints). */
#define HOME_FIND_HINTS N_("%s Search    Start Settings")
#define START_HINTS N_("Start Settings")
#define START_TEXT_MENU_HINTS N_("Start Settings    F+Start Text menu")
/* Recent games' hint: the name printed on its button (chip.h f_name: "Menu", "F") and RECENT_HINT. */
#define RECENT_HINT N_("Recent")
static int no_states(const struct pp_system *sys) { return (sys->flags & PP_SYS_F_PORTS) || pp_pico8_native(sys); }
static const char *home_hints(const char *hints);
static const char *find_hints(const char *with, const char *without);
static const char *start_hints(void) { return home_hints(pp_cap.text_menu ? START_TEXT_MENU_HINTS : START_HINTS); }
/* The game list's footer; without Y (no_states), Ports' and native PICO-8's (pico8.h): no state to start without. */
#define LIST_HINTS N_("A Play    Y Restart    L/R Page    L2/R2 Letter")
#define PORTS_LIST_HINTS N_("A Play    L/R Page    L2/R2 Letter")
/* The same with the search's button, which takes the page's place in a game list's. */
#define LIST_FIND_HINTS N_("A Play    Y Restart    %s Search    L2/R2 Letter")
#define PORTS_LIST_FIND_HINTS N_("A Play    %s Search    L/R Page    L2/R2 Letter")
#define HINT_SEARCH N_("In the main menu and in game lists")

/* OV_HK_*: Settings > Hotkeys' capture ("Press a button"), its "<button> in use" and "Reset hotkeys?". */
/* OV_THEME_PREP, OV_THEME_USES: the boxes of a theme chosen in Settings (theme_boxes_poll). */
enum overlay { OV_NONE, OV_POWER, OV_POWERING, OV_RA_RESET, OV_HK_CAPTURE, OV_HK_CONFLICT, OV_HK_RESET, OV_THEME_PREP,
               OV_THEME_USES, OV_SW_LOSE, OV_CARD };

/* A dialog's title (the title font) of cols columns in width px: at steps 2 and 3, where it does not
 * fit, the step below's title font (layout.h pp_layout_line_font, provisional). */
static const struct pp_font *smaller_title(void) { return LAY.step > PP_STEP_1 ? &pp_fonts[LAY.step - 1][1] : &pp_font_title; }
static const struct pp_font *title_font(int cols, int width)
{
	if (LAY.step == PP_STEP_1 || cols * pp_font_title.w <= width) return &pp_font_title;
	return cols * smaller_title()->w <= width ? smaller_title() : &pp_font_title;
}
static int title_fits(const char *what, int width)
{
	int cols = (int)pp_text_cols(what);
	pp_layout_room(what, width / pp_font_title.w);
	if (cols * pp_font_title.w <= width) return 1;
	if (title_font(cols, width) == &pp_font_title) return 0;
	pp_layout_note("title in the smaller font: ", what);
	return 1;
}

/* The title bar's right side: the percentage, a gap, the battery and a gap before the clock, the
 * icons as many times their size as the bar is 48 px (layout.h status_scale). */
#define BATT_W  (29 * LAY.status_scale)
#define BATT_GAP (6 * LAY.status_scale)
#define CLOCK_GAP (14 * LAY.status_scale)

/* The Settings page's tabs, then General's submenus, pages of rows without the tab bar (their rows: g_tab_rows). A
 * submenu's name is its row's label in General and its title. */
enum set_tab { TAB_GENERAL, TAB_APPEARANCE, TAB_NETWORK, TAB_HOTKEYS, TAB_APPS, TAB_COUNT,
               PAGE_POWER = TAB_COUNT, PAGE_TIME, PAGE_EMULATORS, PAGE_COUNT };
static const char *const g_tab_names[PAGE_COUNT] = { N_("General"), N_("Appearance"), N_("Network"), N_("Hotkeys"), N_("Apps"),
                                                     N_("Power management"), N_("Time & language"), N_("Emulators") };

/* The clock's columns at its widest: 12:59 in the language's 12-hour forms (main.c update_clock), never fewer than
 * "12:59 pm". */
static int clock_cols(void)
{
	char t[32];
	int cols = 8;
	for (int pm = 0; pm < 2; pm++) {
		snprintf(t, sizeof t, pm ? T("%d:%02d pm") : T("%d:%02d am"), 12, 59);
		if ((int)pp_text_cols(t) > cols) cols = (int)pp_text_cols(t);
	}
	return cols;
}

/* A title's room in the title bar beside the most the right side shows: "100%", the battery, "12:59 pm" and the
 * Wi-Fi icon's room, and Bluetooth's on a chip with it (chip.h; draw_title, pp_ui_draw). */
/* The home's logo and its gap before the title, in cells of the logo. */
#define LOGO_GAP 5
static int logo_room(void)
{
	return (PP_LOGO_W + LOGO_GAP) * pp_logo_scale(pp_font_title.h, LAY.title.h - pp_chrome_title_line_h(LAY.accent_h));
}

static int title_room(void)
{
	return LAY.w - 2 * TEXT_X - 8 - (4 + clock_cols() + (pp_chip->bluetooth ? 4 : 2)) * BODY_CW
	       - (BATT_GAP + BATT_W + CLOCK_GAP);
}

/* The Update screen's title (update_screen.h pp_usc_title): "Update · Beta" on the Beta channel where that fits the
 * title bar (title_fits), else "Update". */
static const char *update_title(void)
{
	const char *t = pp_usc_title();
	return title_fits(t, title_room()) ? t : T("Update");
}

/* About's label column: the style's, or wider where a label of the language needs it (the longest and a column). */
#define ABOUT_ROWS 6
static const char *const g_about_labels[ABOUT_ROWS] = { N_("Device"), N_("Version"), N_("Display"), N_("Battery"),
                                                        N_("Memory"), N_("Menu") };
static int about_label_cols(void)
{
	int cols = LAY.set.about_label_cols;
	for (int i = 0; i < ABOUT_ROWS; i++) {
		int n = (int)pp_text_cols(pp_tr(g_about_labels[i])) + 1;
		if (n > cols) cols = n;
	}
	return cols;
}

/* A message line in the middle of the screen or the footer: whole in room px, in the smaller font where needed. */
static int line_fits(const char *what, int width) { return pp_layout_line_fits(what, (int)pp_text_cols(what), width); }

/* The texts this file puts in the layout's regions fit them, at the screen's size, in the language in force. */
static int layout_check(char *why, size_t whylen)
{
	/* Every line of this file's hints on one footer line (hints.h pp_hints_fit; at steps 2 and 3,
	 * where not, in the smaller font: layout.h pp_layout_hints_fit). */
	static const char *const hints[] = { LIST_HINTS, PORTS_LIST_HINTS, N_("A Open    B Back"), N_("A Reset    B Back"), N_("Left/Right Change    B Back"), N_("B Back"),
	                                     N_("A Change    X Clear    B Back"), N_("A Change    B Back"),
	                                     N_("Hold B  Back"), N_("A Install    B Back"), PICK_HINTS, CHOICE_HINTS,
	                                     CHOICE_ROW_HINTS };
	for (size_t i = 0; i < sizeof hints / sizeof hints[0]; i++)
		PP_LAYOUT_RULE(pp_layout_hints_fit(pp_tr(hints[i])), "the hints do not fit the footer");
	/* The home footers with Recent games' hint, as home_hints makes them. */
	static const char *const home[] = { START_HINTS, START_TEXT_MENU_HINTS };
	for (size_t i = 0; i < sizeof home / sizeof home[0]; i++) {
		char line[160];
		snprintf(line, sizeof line, "%s    %s %s", pp_tr(home[i]), pp_chip->f_name, pp_tr(RECENT_HINT));
		PP_LAYOUT_RULE(pp_layout_hints_fit(line), "the hints do not fit the footer");
	}
	/* The same lines with the search's button (find_hints): its longer name; and X, as it is unless changed, with Recent
	 * games' hint (home_hints leaves that out where the longer one does not fit with it). */
	static const char *const find[] = { LIST_FIND_HINTS, PORTS_LIST_FIND_HINTS, HOME_FIND_HINTS };
	char line[160];
	for (size_t i = 0; i < sizeof find / sizeof find[0]; i++) {
		snprintf(line, sizeof line, pp_tr(find[i]), "Select");
		PP_LAYOUT_RULE(pp_layout_hints_fit(line), "the hints do not fit the footer");
	}
	const size_t n = (size_t)snprintf(line, sizeof line, pp_tr(HOME_FIND_HINTS), "X");
	if (n < sizeof line) snprintf(line + n, sizeof line - n, "    %s %s", pp_chip->f_name, pp_tr(RECENT_HINT));
	PP_LAYOUT_RULE(pp_layout_hints_fit(line), "the hints do not fit the footer");
	/* The messages in the middle of the screen (the card's errors stay English: they show before the settings). */
	static const char *const msgs[] = { N_("Reading the card..."), N_("No games yet."), TXT_NO_GAMES_2, TXT_NO_GAMES_3, TXT_NO_GAMES_CARD,
	                                    N_("This folder is empty"), N_("Failed to open folder"), N_("Reading... %u"),
	                                    N_("Restarting..."), N_("Powering off..."), N_("Starting"), N_("Resuming"),
	                                    N_("Installing PortMaster..."), N_("Installing PICO-8...") };
	PP_LAYOUT_RULE(line_fits(TXT_CANNOT_READ, LAY.w - 2 * TEXT_X) && line_fits("Check the card on a computer.", LAY.w - 2 * TEXT_X),
	               "a message does not fit");
	for (size_t i = 0; i < sizeof msgs / sizeof msgs[0]; i++) {
		char line[160];
		snprintf(line, sizeof line, pp_tr(msgs[i]), 4294967295u); /* the longest count */
		PP_LAYOUT_RULE(line_fits(line, LAY.w - 2 * TEXT_X), "a message does not fit");
	}
	/* Every system's name and every screen's title in the title bar (title_room). The Update screen's title on the
	 * Beta channel is not among them: where it does not fit, the screen shows "Update" (update_title, update_check). */
	const int room = title_room();
	for (int i = 0; i <= pp_system_count; i++) {
		const char *t = i < pp_system_count ? pp_systems[i].title : "PaperPlane";
		PP_LAYOUT_RULE(title_fits(t, i < pp_system_count ? room : room - logo_room()), "a title does not fit the title bar");
	}
	static const char *const titles[] = { N_("Settings"), "Wi-Fi", N_("Files"), N_("File transfer"), N_("Update"), N_("About"),
	                                      N_("Input test"), SW_TITLE, "Tailscale", "Syncthing", N_("Folders"), N_("Devices"),
	                                      N_("Device ID"), N_("Web page"), PICK_TITLE, N_("Language"),
	                                      "ScreenScraper", g_tab_names[PAGE_POWER], g_tab_names[PAGE_TIME], g_tab_names[PAGE_EMULATORS],
	                                      N_("Search") };
	for (size_t i = 0; i < sizeof titles / sizeof titles[0]; i++)
		PP_LAYOUT_RULE(title_fits(pp_tr(titles[i]), room), "a title does not fit the title bar");
	if (pp_chip->bluetooth) {
		PP_LAYOUT_RULE(title_fits("Bluetooth", room), "a title does not fit the title bar");
		/* A controller's toast in the footer, with the longest name it shows (main.c BT_TOAST_NAME). */
		char toast[96];
		snprintf(toast, sizeof toast, T("%s disconnected"), "WWWWWWWWWWWWWWWWWWWWWWWWWWWWW...");
		PP_LAYOUT_RULE(line_fits(toast, LAY.foot.w - 2 * TEXT_X), "a controller's toast does not fit the footer");
		static const char *const card[] = { N_("2nd SD card removed"), N_("Failed to read 2nd SD card"), N_("2nd SD card is read-only"),
		                                    N_("Restart to use 2nd SD card") };
		for (size_t i = 0; i < sizeof card / sizeof card[0]; i++)
			PP_LAYOUT_RULE(line_fits(pp_tr(card[i]), LAY.foot.w - 2 * TEXT_X), "a word about the second card does not fit the footer");
		snprintf(toast, sizeof toast, T("%s connected"), "WWWWWWWWWWWWWWWWWWWWWWWWWWWWW...");
		PP_LAYOUT_RULE(line_fits(toast, LAY.foot.w - 2 * TEXT_X), "a controller's toast does not fit the footer");
	}
	/* The power dialog's title and hints, the question dialog's (Reset RetroArch settings?). */
	PP_LAYOUT_RULE(title_fits(T("Power off?"), LAY.power.w - 32) &&
	               pp_layout_cols_fit(T("A Yes     X Restart     B No"), (LAY.power.w - 32) / BODY_CW),
	               "the power dialog's text does not fit");
	PP_LAYOUT_RULE(title_fits(T("Reset RetroArch settings?"), LAY.dialog.w - 32) &&
	               line_fits(T("Saved settings, overrides and remaps go."), LAY.dialog.w - 32) &&
	               pp_layout_cols_fit(T("A Yes     B No"), (LAY.dialog.w - 32) / BODY_CW),
	               "the question dialog's text does not fit");
	PP_LAYOUT_RULE(title_fits(pp_tr(TXT_CARD_ASK), LAY.dialog.w - 32), "the question dialog's text does not fit");
	return 0;
}

/* The Theme row's hint when the converter refused a theme, by its reason (themes_dir.h enum pp_tdir_reason). One that
 * does not fit the hint line (at Large text on the narrower screens) gives way to the plain hint, which always fits
 * (settings_check), so these never change the step Settings is drawn at. */
static const char *const REFUSED_HINTS[TDIR_WHY_COUNT] = {
	[TDIR_WHY_OTHER] = N_("Can't open theme"),
	[TDIR_WHY_FORMAT] = N_("Can't open theme (Update PaperPlane)"),
	[TDIR_WHY_CONTRAST] = N_("Can't open theme (Low contrast)"),
	[TDIR_WHY_LAYOUT] = N_("Can't open theme (Doesn't fit screen)"),
	[TDIR_WHY_SIZE] = N_("Can't open theme (Too large)"),
	[TDIR_WHY_READ] = N_("Can't open theme (Read error)"),
	[TDIR_WHY_DAMAGED] = N_("Can't open theme (Damaged file)"),
};

/* The message of a theme chosen in Settings that declares the scraped artwork it works best with (theme.uses,
 * themev2.h THM_USES_*): two texts, the first on two lines where it has a line break. */
static const char *const USES_LINES[THM_USES_COUNT][2] = {
	[THM_USES_LABELS] = { N_("This theme works best with labels."), N_("Use the Scraper to download them.") },
	[THM_USES_BOXART] = { N_("This theme works best with box art."), N_("Use the Scraper to download it.") },
	[THM_USES_LABELS_ARCADE] = { N_("This theme works best with labels,\nand screenshots for Arcade."), N_("Use the Scraper to download them.") },
};
#define USES_LINES_MAX 3
static int uses_lines(int kind, char line[USES_LINES_MAX][128])
{
	int n = 0;
	for (int i = 0; i < 2; i++) {
		const char *p = pp_tr(USES_LINES[kind][i]);
		for (size_t len; n < USES_LINES_MAX; p += len + 1) {
			len = strcspn(p, "\n");
			snprintf(line[n++], sizeof line[0], "%.*s", (int)len, p);
			if (!p[len]) break;
		}
	}
	return n;
}
/* The lines and the hint a row apart, the hint on the dialog's hints row. */
static int uses_pitch(int n) { return n < 3 ? LAY.dialog_row_y[2] - LAY.dialog_row_y[1] : (LAY.dialog_row_y[2] - LAY.dialog_row_y[0]) / n; }

/* Settings: every label left of the value column; the values that are always the same, whole; the
 * hints whole on their line. */
static int settings_check(char *why, size_t whylen)
{
	static const char *const rows[] = { "Wi-Fi", "SSH", N_("Set time automatically"), N_("Files"), N_("File transfer"),
	                                    N_("Open RetroArch"), N_("Reset RetroArch"), N_("Input test"), N_("About"),
	                                    N_("Install PortMaster"), N_("Install PICO-8"), N_("Reset to defaults"), "Tailscale", "Syncthing", N_("Update"),
	                                    "RetroAchievements", TXT_CARD };
	int label_cols = (SET_VALUE_X - TEXT_X) / BODY_CW;
	for (int i = 0; i < SET_COUNT; i++)
		PP_LAYOUT_RULE(pp_layout_cols_fit(pp_setting_label((enum pp_setting_id)i), label_cols), "Settings: a label reaches the values");
	for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++)
		PP_LAYOUT_RULE(pp_layout_cols_fit(pp_tr(rows[i]), label_cols), "Settings: a label reaches the values");
	for (int i = TAB_COUNT; i < PAGE_COUNT; i++) /* no value beside it: as wide as the row */
		PP_LAYOUT_RULE(pp_layout_cols_fit(pp_tr(g_tab_names[i]), (LAY.w - 2 * TEXT_X) / BODY_CW), "Settings: a submenu's name does not fit");
	for (int i = 0; i < PP_HK_COUNT; i++)
		PP_LAYOUT_RULE(pp_layout_cols_fit(pp_hk_label((enum pp_hk)i), label_cols), "Settings: a label reaches the values");
	/* Hotkeys' values (the longest names), the hint line's combination, the dialogs and the footer's messages. */
	static const char *const hk_values[] = { "Not set", "Select", "Other" };
	for (size_t i = 0; i < sizeof hk_values / sizeof hk_values[0]; i++) {
		char v[64];
		snprintf(v, sizeof v, "  %s", pp_tr(hk_values[i]));
		PP_LAYOUT_RULE(pp_layout_cols_fit(v, SET_VALUE_COLS), "Settings: a hotkey's value does not fit");
	}
	PP_LAYOUT_RULE(pp_layout_cols_fit("Select + Select", FOOT_COLS - HINT_COLS), "Settings: a hint does not fit its line");
	char in_use[96], used_by[128];
	snprintf(in_use, sizeof in_use, T("%s in use"), "Select");
	snprintf(used_by, sizeof used_by, T("Used by %s"), pp_hk_label(PP_HK_FF_TOGGLE));
	const char *hk_titles[] = { pp_hk_label(PP_HK_FF_TOGGLE), in_use, T("Reset hotkeys?") };
	const char *hk_lines[] = { T("Press a button"), used_by, T("All hotkeys go back to their defaults.") };
	const char *hk_hints[] = { T("B Cancel"), T("A Swap    B Cancel"), T("A Yes     B No") };
	PP_LAYOUT_RULE(title_fits(T("Quit this game?"), LAY.dialog.w - 32) && line_fits(T("Unsaved progress will be lost."), LAY.dialog.w - 32),
	               "Recent games: its question does not fit");
	for (size_t i = 0; i < 3; i++)
		PP_LAYOUT_RULE(title_fits(hk_titles[i], LAY.dialog.w - 32) && line_fits(hk_lines[i], LAY.dialog.w - 32) &&
		               pp_layout_cols_fit(hk_hints[i], (LAY.dialog.w - 32) / BODY_CW), "Settings: a Hotkeys dialog's text does not fit");
	/* A chosen theme's boxes on the question dialog's rows (draw_theme_prep, draw_theme_uses): the title and the
	 * percentage; each message's lines and its hint. */
	PP_LAYOUT_RULE(title_fits(T("Preparing theme"), LAY.dialog.w - 32) && pp_layout_cols_fit("100%", (LAY.dialog.w - 32) / BODY_CW) &&
	               LAY.files.bar_h <= LAY.lh, "Settings: the Preparing theme box's text does not fit");
	for (int u = THM_USES_NONE + 1; u < THM_USES_COUNT; u++) {
		char lines[USES_LINES_MAX][128];
		const int n = uses_lines(u, lines);
		PP_LAYOUT_RULE(uses_pitch(n) >= LAY.lh, "Settings: a theme's message does not fit");
		for (int i = 0; i < n; i++) PP_LAYOUT_RULE(line_fits(lines[i], LAY.dialog.w - 32), "Settings: a theme's message does not fit");
	}
	PP_LAYOUT_RULE(pp_layout_cols_fit(T("A OK"), (LAY.dialog.w - 32) / BODY_CW) && 2 * LAY.dialog_row_y[1] >= LAY.dialog_row_y[2],
	               "Settings: a theme's message does not fit");
	char hotkey_msg[96];
	snprintf(hotkey_msg, sizeof hotkey_msg, T("%s is the hotkey button"), "Menu");
	const char *hk_msgs[] = { hotkey_msg, T("Set in retroarch-append.cfg"), T("Card not ready") };
	for (size_t i = 0; i < sizeof hk_msgs / sizeof hk_msgs[0]; i++)
		PP_LAYOUT_RULE(line_fits(hk_msgs[i], LAY.foot.w - 2 * TEXT_X), "Settings: a message does not fit the footer");
	/* The tab bar: L1, R1 and at least the widest name between them (the names shift, layout.h). */
	for (int i = 0; i < TAB_COUNT; i++)
		PP_LAYOUT_RULE((2 * 3 + (int)pp_text_cols(pp_tr(g_tab_names[i])) + 2) * BODY_CW <= LAY.w - 2 * TEXT_X,
		               "Settings: the tab bar has no room");
	if (pp_chip->bluetooth) {
		PP_LAYOUT_RULE(pp_layout_cols_fit("Bluetooth", label_cols), "Settings: a label reaches the values");
		static const char *const bt_values[] = { N_("Restart needed"), N_("Turning on...") };
		for (size_t i = 0; i < sizeof bt_values / sizeof bt_values[0]; i++) {
			char v[64];
			snprintf(v, sizeof v, "  %s", pp_tr(bt_values[i]));
			PP_LAYOUT_RULE(pp_layout_cols_fit(v, SET_VALUE_COLS), "Settings: Bluetooth's value does not fit");
		}
	}
	/* Every value a setting can show, selected ("< ... >"). */
	struct pp_settings probe;
	pp_settings_defaults(&probe);
	for (int id = 0; id < SET_COUNT; id++) {
		if (id == SET_TIME_ZONE) continue; /* below: its labels */
		struct pp_settings t = probe;
		const int round = id == SET_THEME || id == SET_BACKGROUND || id == SET_ACCENT || id == SET_CLOCK || id == SET_LANGUAGE ||
		                  id == SET_POWER_BUTTON || id == SET_TEXT_SIZE || id == SET_FONT ||
		                  id == SET_GAME_LIST || id == SET_UPDATE_CHANNEL || id == SET_FOCUS || id == SET_SEARCH_BUTTON ||
		                  id >= SET_EMULATOR;
		if (!round)
			for (int k = 0; k < 64 && pp_setting_step(&t, (enum pp_setting_id)id, -1); k++) {} /* from the lowest */
		if (id == SET_GAME_LIST) t.game_list = PP_GAME_LIST_SHELF; /* chosen, so that a round comes back */
		struct pp_settings first = t;
		for (int k = 0; k < 64; k++) {
			/* Whole, or where English's is cut too (Hangar - List at 640 wide, Large), no longer than English's. */
			char value[96], v[104], en[96];
			const struct pp_mo *mo = pp_lang_catalogue();
			const int lang = pp_lang_current();
			pp_lang_set_catalogue(NULL, PP_LANG_EN);
			pp_setting_value(&t, (enum pp_setting_id)id, en, sizeof en);
			pp_lang_set_catalogue(mo, lang);
			pp_setting_value(&t, (enum pp_setting_id)id, value, sizeof value);
			snprintf(v, sizeof v, "< %s >", value);
			const int en_cols = 4 + (int)pp_text_cols(en);
			PP_LAYOUT_RULE(pp_layout_cols_fit(v, SET_VALUE_COLS > en_cols ? SET_VALUE_COLS : en_cols), "Settings: a value does not fit");
			if (!pp_setting_step(&t, (enum pp_setting_id)id, 1)) break;
			if (round && !memcmp(&t, &first, sizeof t)) break; /* round once */
		}
	}
	/* Each time zone's label at most 18 columns, as tz.c's English ones: with "UTC+5:30 " it fits the value at 720
	 * wide (cut with "..." where narrower, as in English). */
	for (int z = 0; z < pp_zone_count; z++)
		PP_LAYOUT_RULE(pp_layout_cols_fit(pp_tr(pp_zones[z].label), 18), "Settings: a time zone's label is longer than 18 columns");
	static const char *const values[] = { N_("Syncing..."), N_("Sign in") };
	for (size_t i = 0; i < sizeof values / sizeof values[0]; i++) {
		char v[64];
		snprintf(v, sizeof v, "  %s", pp_tr(values[i]));
		PP_LAYOUT_RULE(pp_layout_cols_fit(v, SET_VALUE_COLS), "Settings: a value does not fit");
	}
	char root_hint[96];
	snprintf(root_hint, sizeof root_hint, T("root@%s, password paperplane"), "100.100.100.100");
	static const char *const hints[] = { N_("Manage files on the card"), N_("Copy files over Wi-Fi"), N_("Saved settings in use"),
	                                     N_("Defaults in use"), SSH_HINT, RESUME_HINT, N_("Download over Wi-Fi"), HINT_FROM_KEY,
	                                     HINT_FROM_SCREEN_OFF, HINT_NEEDS_SCREEN_OFF, HINT_FROM_SLEEP, HINT_FROM_SAVER,
	                                     HINT_SAVER_SOUND, HINT_NEEDS_SAVER, N_("Preparing..."), N_("Can't open theme") };
	PP_LAYOUT_RULE(LAY.lh <= (HINT_COLS - 1) * BODY_CW, "Settings: the info icon reaches its hint");
	for (size_t i = 0; i < sizeof hints / sizeof hints[0]; i++)
		PP_LAYOUT_RULE(pp_layout_cols_fit(pp_tr(hints[i]), FOOT_COLS - HINT_COLS), "Settings: a hint does not fit its line");
	/* These in the smaller font where they need it (draw_settings), rather than all of Settings a step smaller. */
	static const char *const what[] = { HINT_RECENT, HINT_ONE_SYSTEM, HINT_VIDEO, HINT_NEEDS_VIDEO, HINT_CARD, HINT_TAP_TO_POWER,
	                                    HINT_PICO8, HINT_SEARCH };
	for (size_t i = 0; i < sizeof what / sizeof what[0]; i++)
		PP_LAYOUT_RULE(line_fits(pp_tr(what[i]), (FOOT_COLS - HINT_COLS) * BODY_CW), "Settings: a hint does not fit its line");
	/* the address alone where the full hint does not fit (Large text) */
	PP_LAYOUT_RULE(pp_layout_cols_fit("root@255.255.255.255", FOOT_COLS - HINT_COLS), "Settings: a hint does not fit its line");
	return 0;
}

/* About: its labels left of the values; values of 20 columns or more ("212 MB used of 984 MB"
 * whole); every row with the three long values on two lines each, above the footer. Version only on an image with
 * PaperPlane's release file. */
static int about_check(char *why, size_t whylen)
{
	const int label_cols = about_label_cols();
	for (int i = 0; i < ABOUT_ROWS; i++)
		PP_LAYOUT_RULE((int)pp_text_cols(pp_tr(g_about_labels[i])) < label_cols, "About: a label reaches its value");
	const int cols = FOOT_COLS - label_cols;
	char mem[96];
	snprintf(mem, sizeof mem, T("%lld MB used of %lld MB"), 99999LL, 99999LL);
	PP_LAYOUT_RULE(cols >= 20 && pp_layout_cols_fit(mem, cols) && pp_layout_cols_fit(T("Unknown"), cols), "About: no room for the values");
	PP_LAYOUT_RULE(LAY.list.y + (ABOUT_ROWS + 3) * LAY.lh + (ABOUT_ROWS - 1) * LAY.set.about_gap <= LAY.bottom,
	               "About: its rows do not fit above the footer");
	return pp_layout_hints_fit(T("B Back")) ? 0 : -1;
}

/* The built-in themes' home views (carousel.h cr_layout_check) at this size, Normal (large 0) or Large: each one's
 * pack, values and fonts from its folder (settings.h pp_theme_dir: PP_THEMES_DIR, scripts/build_theme.py's out/theme
 * on the host). */
static int g_check_large;
static int carousel_check(char *why, size_t whylen)
{
	/* The TV's size (hdmi.h): themes have no pack of it, and the TV shows Hangar (pp_ui_resized). */
	if (pp_screen.w == 1280 && pp_screen.h == 720) return 0;
	const char *titles[PP_MAX_SYSTEMS + 1];
	int n = 0;
	for (int i = 0; i < pp_system_count && n < PP_MAX_SYSTEMS; i++) titles[n++] = pp_systems[i].title;
	titles[n++] = T("Settings");
	/* The home's hint lines, and the same with Recent games' hint (cr_chrome.short_hints). */
	enum { LINES = 3 };
	char with_x[80], with_select[80], recent[LINES][160];
	snprintf(with_x, sizeof with_x, pp_tr(HOME_FIND_HINTS), "X");
	snprintf(with_select, sizeof with_select, pp_tr(HOME_FIND_HINTS), "Select");
	const char *const hints[LINES] = { with_x, with_select, pp_tr(START_HINTS) }, *rhints[LINES];
	for (int i = 0; i < LINES; i++) {
		snprintf(recent[i], sizeof recent[i], "%s    %s %s", hints[i], pp_chip->f_name, pp_tr(RECENT_HINT));
		rhints[i] = recent[i];
	}
	for (int i = 0; i < pp_theme_count(); i++)
		if (!pp_theme_is_hangar(pp_theme_at(i)) &&
		    cr_layout_check(pp_theme_dir(pp_theme_at(i)), pp_screen.w, pp_screen.h, g_check_large, titles, n, hints, LINES,
		                    rhints, LINES, why, whylen))
			return -1;
	return 0;
}

static int picker_check(char *why, size_t whylen); /* the first start's theme picker */
static int focuspick_check(char *why, size_t whylen); /* and its Single system mode question */
static unsigned g_check_smaller; /* pp_ui_layout_check: Settings drawn a step smaller, not checked in this layout */
static int description_check(char *why, size_t whylen) { return pp_layout_check(&pp_layout, g_check_smaller, why, whylen); }

/* Settings at pp_layout: its regions and its texts. */
static int settings_fits(char *why, size_t whylen)
{
	return pp_layout_check_screens(&pp_layout, PP_SCREEN_SETTINGS, why, whylen) || settings_check(why, whylen) ? -1 : 0;
}
/* Files and File transfer: their regions and texts; they fit at every step. */
static int files_check(char *why, size_t whylen)
{
	if (pp_layout_check_screens(&pp_layout, PP_SCREEN_FILES, why, whylen)) return -1;
	return pp_fsc_hints_check(why, whylen) || pp_fsc_layout_check(why, whylen) ? -1 : 0;
}
static int xfer_check(char *why, size_t whylen)
{
	return pp_layout_check_screens(&pp_layout, PP_SCREEN_XFER, why, whylen) || pp_xsc_layout_check(why, whylen) ? -1 : 0;
}
/* Update: its lines at File transfer's message line (layout.h xfer.msg_y). Its title on the Beta channel is no rule:
 * where "Update · Beta" does not fit the title bar the screen shows "Update" (update_title), and a note says so. */
static int update_check(char *why, size_t whylen)
{
	if (!title_fits(pp_usc_beta_title(), title_room())) pp_layout_note("Update title without Beta: ", pp_usc_beta_title());
	return pp_layout_check_screens(&pp_layout, PP_SCREEN_XFER, why, whylen) || pp_usc_layout_check(why, whylen) ? -1 : 0;
}

/* A setting's choices, full screen: every one of them whole. */
static int choices_check(char *why, size_t whylen)
{
	struct pp_settings probe;
	pp_settings_defaults(&probe);
	for (int id = 0; id < SET_COUNT; id++) {
		const int n = id == SET_THEME ? 0 : pp_setting_choices(&probe, (enum pp_setting_id)id); /* a community theme's name is its author's */
		const char *title = pp_setting_label((enum pp_setting_id)id); /* draw_title_bar: in the body font below at the least */
		PP_LAYOUT_RULE(!n || title_fits(title, title_room()) || (int)pp_text_cols(title) * pp_layout_smaller()->w <= title_room(),
		               "A setting's choices: the title does not fit");
		for (int i = 0; i < n; i++) {
			char v[96];
			pp_setting_choose(&probe, (enum pp_setting_id)id, i);
			pp_setting_value(&probe, (enum pp_setting_id)id, v, sizeof v);
			PP_LAYOUT_RULE(pp_layout_cols_fit(v, LIST_COLS), "A setting's choices: one is wider than the list");
		}
	}
	return 0;
}

/* Host tests: the layout at the devices' two sizes (the V4's 720x540, the RG SP's 720x480) and at
 * other sizes, whatever the platform, at each step a device of that size would use: its base step
 * (Settings > Text size's Normal: step 1, or step 2 at 960 wide and more, as the host's references
 * take it) and one more (Large), and step 1 everywhere. The layout's own rules and every screen laid
 * out from it must hold; at Large, Settings may be drawn a step smaller where it does not fit (the
 * line says so), and must hold there. At the other steps (step 3 below 960 wide) every system's name
 * whole in the grid, nothing more. */
static int layout_check_language(const char *lang)
{
	/* 1280x720: the TV's (hdmi.h), at step 3 there (main.c text_size), the "Large" step of its size here. */
	static const struct pp_screen sizes[] = { { 720, 540 }, { 720, 480 }, { 640, 480 }, { 720, 720 },
	                                          { 854, 480 }, { 960, 720 }, { 1024, 768 }, { 1280, 720 } };
	static int (*const checks[])(char *, size_t) = {
		description_check, layout_check, choices_check, pp_grid_layout_check, pp_kb_layout_check, pp_wsc_layout_check, files_check, xfer_check,
		update_check, about_check, carousel_check, pp_itest_layout_check, pp_sw_layout_check, pp_fnd_layout_check,
		pp_bsc_layout_check, picker_check, focuspick_check, pp_nsc_layout_check, pp_ssc_layout_check, pp_rsc_layout_check,
		pp_csc_layout_check, pp_p8s_layout_check,
	};
	struct pp_screen keep = pp_screen;
	struct pp_layout keep_layout = pp_layout;
	int failed = 0;
	for (int step = PP_STEP_1; step < PP_STEPS; step++) {
		for (size_t i = 0; i < sizeof sizes / sizeof sizes[0]; i++) {
			const int base = pp_ui_host_base_step(sizes[i].w, sizes[i].h);
			int bad = 0;
			for (int foot = 1; foot >= 0; foot--) { /* with a footer, and without (footer_on_show) */
				const char *none = foot ? "" : " without a footer";
				char why[120] = "";
				pp_screen = sizes[i];
				pp_layout.w = sizes[i].w;
				pp_layout.h = sizes[i].h;
				pp_layout_use(step, foot);
				if (step > base + 1) { /* no device of this size uses it: only every system's name whole in the grid */
					if (pp_grid_layout_check(why, sizeof why)) {
						printf("layout_check %s%dx%d step %d FAILED%s %s\n", lang, sizes[i].w, sizes[i].h, step + 1, none, why);
						failed = 1;
					}
					continue;
				}
				g_check_large = step == base + 1; /* Art Book Next's text size: Normal at PaperPlane step, Large one more */
				/* Settings a step smaller: only at Large (PaperPlane step and one more). */
				if (foot) g_check_smaller = step == base + 1 && settings_fits(why, sizeof why) ? PP_SCREEN_SETTINGS : 0;
				pp_layout_noting = foot;
				for (size_t k = 0; k < sizeof checks / sizeof checks[0]; k++) {
					if (checks[k](why, sizeof why) == 0) continue;
					printf("layout_check %s%dx%d step %d FAILED%s %s\n", lang, sizes[i].w, sizes[i].h, step + 1, none, why);
					bad = 1;
				}
				if (!g_check_smaller && settings_fits(why, sizeof why)) {
					printf("layout_check %s%dx%d step %d FAILED%s %s\n", lang, sizes[i].w, sizes[i].h, step + 1, none, why);
					bad = 1;
				}
				pp_layout_noting = 0;
				if (g_check_smaller) { /* Settings at the step below */
					pp_layout_use(step - 1, foot);
					if (settings_fits(why, sizeof why)) {
						printf("layout_check %s%dx%d step %d FAILED%s Settings at step %d: %s\n", lang, sizes[i].w, sizes[i].h, step + 1,
						       none, step, why);
						bad = 1;
					}
				}
			}
			if (step > base + 1) continue;
			if (!bad)
				printf("layout_check %s%dx%d step %d%s ok%s\n", lang, sizes[i].w, sizes[i].h, step + 1,
				       step == base ? " (Normal)" : step == base + 1 ? " (Large)" : "",
				       g_check_smaller ? " (Settings at the step below)" : "");
			failed |= bad;
		}
	}
	g_check_smaller = 0;
	pp_screen = keep;
	pp_fonts_use(keep_layout.step);
	pp_layout = keep_layout;
	return failed ? -1 : 0;
}

/* Every language's texts: English first (its lines as before), then each other language's ("layout_check es ..."),
 * its catalogue from PP_LANG_DIR (make lang). English again after. */
int pp_ui_layout_check(void)
{
	setvbuf(stdout, NULL, _IOLBF, 0); /* whole lines: the log goes to the same place */
	int failed = layout_check_language("") != 0;
	for (int l = PP_LANG_EN + 1; l < PP_LANG_COUNT; l++) {
		char prefix[8];
		snprintf(prefix, sizeof prefix, "%s ", pp_langs[l].code);
		if (pp_lang_use(l)) {
			printf("layout_check %sFAILED no catalogue in %s\n", prefix, pp_env("PP_LANG_DIR", PP_LANG_DIR));
			failed = 1;
			continue;
		}
		failed |= layout_check_language(prefix) != 0;
	}
	pp_lang_use(PP_LANG_EN);
	return failed ? -1 : 0;
}

/* The host's base step for a screen size (the references and screenshots): step 2 from 960 wide,
 * else step 1. The devices' come from their facts (device_facts.h). */
int pp_ui_host_base_step(int w, int h)
{
	(void)h;
	return w >= 960 ? PP_STEP_2 : PP_STEP_1;
}

/* The step in force (the device's base step, one more for Settings > Text size's Large), and whether
 * Settings is drawn a step smaller at this screen's size (it does not fit). Step 1 until
 * pp_ui_text_step, so the first frame and everything before it as before. */
static int g_step = PP_STEP_1;
static int g_settings_smaller;

static struct {
	struct pp_dir *stack[STACK_MAX];
	int depth;         /* 0: the system list */
	int sys_sel, sys_top;
	enum overlay overlay;
	struct pp_battery bat;
	char clock[16 + 8 + 32]; /* the clock's text (16), and room for the padding and the scraper's count pp_ui_draw adds */
	char osd[32 + 8 + 32];   /* the same for a message */
	char banner[160];
	char launching[256];
	char busy[64]; /* pp_ui_busy: a screen of one line while the menu waits (Install PortMaster) */
	int resuming; /* the resume boot's own screen (pp_ui_resuming): no title bar */
	char resume_system[64]; /* the system's full name under the game's */
	const struct pp_resume_screen *resume_pic; /* its background, or NULL (pp_ui_resume_picture) */
	int resume_quiet; /* the picture alone (pp_ui_resume_quiet) */
	int resume_box;   /* and the Resuming box over it (pp_ui_resume_box) */
	int launch_dark;  /* the Starting screen black or fading in (pp_ui_launch_dark) */
	int sw_lose;      /* Recent games in a game: leaving it loses progress (pp_ui_switcher_game) */
	enum pp_action sw_ask; /* and what OV_SW_LOSE asks about */
	struct pp_dir *known;
	int repeating;
	int settings_open;
	int set_tab;                 /* the tab or submenu on show (enum set_tab) */
	int card_row, card_to;       /* ROW_CARD is there; and pp_ui_card_switch */
	int tab_sel[PAGE_COUNT], tab_top[PAGE_COUNT]; /* each one's selected row and first row shown, while Settings stays open */
	/* Settings > Hotkeys: the files' values (hotkeys.h), read when Settings opens and each time the tab is entered;
	 * hk_ok 0 when the root's retroarch.cfg could not be read (no Hotkeys tab). hk_row: the hotkey being changed,
	 * hk_btn the button pressed for it and hk_other the hotkey that has that button (OV_HK_CONFLICT). */
	struct pp_hk_set hk;
	struct pp_hk_pad hk_pad;
	int hk_ok, hk_row, hk_btn, hk_other;
	int about_open;    /* Settings > About */
	char memory_info[64]; /* About's Memory, read when the page opens */
	char release_version[32]; /* About's Version (update_screen.h), read when the page opens; empty: no such row */
	struct pp_settings *set; /* bound by main before the first key */
	char display_info[96];
	char version_info[96];
	int theme_known; /* the saved settings are in: the title bar's line shows */
	uint64_t first_ms; /* when the first frame was drawn: the start's black screen lasts START_BLACK_MS at most */
	struct pp_wifi_summary wifi; /* the status thread's copy */
	int time_auto; /* -1 until Settings first opens and reads it */
	int ssh; /* the same, for "SSH" */
	int restarting; /* OV_POWERING says "Restarting..." */
	int toast; /* the banner is a controller's toast (pp_ui_toast) */
	const struct pp_system *focus; /* Single system mode in force (focus_apply): its game list is the bottom of the stack */
} ui = { .time_auto = -1, .ssh = -1, .card_to = -1, .display_info = "", .version_info = "" }; /* display_info: the size, at the first frame */

/* hints with Recent games' hint after them while F/Menu opens it (Settings' "Recent games" on, the saved settings in:
 * pp_ui_f_released); else hints. */
static const char *recent_hints(const char *hints)
{
	static char line[160];
	if (!ui.theme_known || !ui.set || !ui.set->game_switcher) return hints;
	snprintf(line, sizeof line, "%s    %s %s", hints, pp_chip->f_name, pp_tr(RECENT_HINT));
	return line;
}

/* A home footer's hints (English) in the language in force, with Recent games' hint where the line has room for it. */
static const char *home_hints(const char *hints)
{
	const char *line = recent_hints(pp_tr(hints));
	return pp_layout_hints_fit(line) ? line : pp_tr(hints);
}

/* The search's button (Settings > Hotkeys > Search games) as its name in hints; NULL when it is off, or the saved
 * settings are not in yet. */
static const char *find_button(void)
{
	if (!ui.theme_known || !ui.set || ui.set->search_button == SEARCH_OFF) return NULL;
	return ui.set->search_button == SEARCH_SELECT ? "Select" : "X";
}

/* A footer's hints in the language in force: with the search's button in them, or without while it has none. */
static const char *find_hints(const char *with, const char *without)
{
	static char line[160];
	const char *b = find_button();
	if (!b) return pp_tr(without);
	snprintf(line, sizeof line, pp_tr(with), b);
	return line;
}
static const char *list_hints(const struct pp_system *sys)
{
	return no_states(sys) ? find_hints(PORTS_LIST_FIND_HINTS, PORTS_LIST_HINTS) : find_hints(LIST_FIND_HINTS, LIST_HINTS);
}

/* The Settings page's tabs and their rows, in the order shown, each row only on a device that has it (row_shown); a
 * tab with none is not shown. L1 and R1 go from tab to tab. General: the settings of the device and of games, the
 * submenus "Time & language" and "Power management" (the timers in the order they come, then the Power button's
 * settings) after Brightness, the screensaver's sound after its delay, "Update channel" right above Update and About
 * last. Appearance: the systems page's look ("Game list" right after "Theme", only for a theme with Flip), the preview
 * video and the menu's hints. Network: Wi-Fi, Bluetooth, SSH, Tailscale, Syncthing. Hotkeys: the search's button
 * (search_screen.h), then RetroArch's hotkeys (hotkeys.h). Apps: the rows that open something. row_kind(i) is what row i
 * of the tab on show is: a pp_setting_id or a ROW_* above. */
#define ROW_END (-1)
#define ROWS_MAX 24 /* the longest tab's rows and its ROW_END: General */
static const int g_tab_rows[PAGE_COUNT][ROWS_MAX] = {
	{ SET_VOLUME, SET_BRIGHTNESS, ROW_PAGE(PAGE_TIME), ROW_PAGE(PAGE_POWER), SET_BUTTON_SOUNDS, SET_SCREENSAVER, SET_SCREENSAVER_SOUND,
	  SET_RESUME_GAME, SET_GAME_SWITCHER, SET_FOCUS, ROW_PAGE(PAGE_EMULATORS), ROW_CARD, SET_DIAG_LOGS, SET_UPDATE_CHANNEL, ROW_UPDATE, ROW_ABOUT,
	  ROW_END },
	{ SET_THEME, SET_GAME_LIST, SET_BACKGROUND, SET_ACCENT, SET_FONT, SET_TEXT_SIZE, SET_GAME_PICTURE, SET_GAME_VIDEO, SET_GAME_VIDEO_AUDIO,
	  SET_VIDEO_DELAY, SET_MENU_CONTROLS,
	  ROW_END },
	{ ROW_WIFI, ROW_BT, ROW_SSH, ROW_TAILSCALE, ROW_SYNCTHING, ROW_END },
	{ SET_SEARCH_BUTTON, ROW_HK(PP_HK_HOTKEY), ROW_HK(PP_HK_FF_HOLD), ROW_HK(PP_HK_FF_TOGGLE), ROW_HK(PP_HK_SAVE), ROW_HK(PP_HK_LOAD),
	  ROW_HK(PP_HK_SLOT_MINUS), ROW_HK(PP_HK_SLOT_PLUS), ROW_HK(PP_HK_FPS), ROW_HK(PP_HK_SCREENSHOT), ROW_HK(PP_HK_MENU),
	  ROW_HK(PP_HK_QUIT), ROW_HK(PP_HK_SWITCH), ROW_HK(PP_HK_DPAD), ROW_HK_RESET, ROW_END },
	{ ROW_FILES, ROW_XFER, ROW_SCRAPER, ROW_ROMM, ROW_CHEEVOS, ROW_PORTMASTER, ROW_PICO8, ROW_RA_MENU, ROW_RA_RESET, ROW_INPUT_TEST, ROW_END },
	{ SET_SCREEN_OFF, SET_SLEEP_AFTER, SET_SLEEP_POWEROFF, SET_POWER_BUTTON, SET_TAP_TO_POWER, ROW_END },
	{ SET_CLOCK, SET_TIME_ZONE, ROW_TIME_AUTO, SET_LANGUAGE, ROW_END },
	{ SET_EMULATOR, SET_EMULATOR + 1, SET_EMULATOR + 2, SET_EMULATOR + 3, SET_EMULATOR + 4, SET_EMULATOR + 5, ROW_END },
};
_Static_assert(PP_HK_COUNT + 3 <= ROWS_MAX, "the Hotkeys tab's rows and its ROW_END fit");
_Static_assert(PP_EMU_SYSTEMS == 6, "a row for each system on the Emulators page");
#define SET_SEL (ui.tab_sel[ui.set_tab])
#define SET_TOP (ui.tab_top[ui.set_tab])

/* Whether the device has the row. Wi-Fi, SSH, the time and file transfer: on an image whose base has them (wifi.h,
 * xfer_screen.h). Bluetooth: PaperPlane's (bt.h). Power off delay: with rtc1's wake alarm on the
 * H700 (PP_WAKE_ALARM_RTC1, sleep_h700.h), always on the RK3326 (rtc0's). Tap to power: where the device's power chip
 * has the setting (power_hold.h). Resume game and the RetroArch rows: with games; Emulators: a system with a choice, on this image; Show preview video and its audio: with box art and
 * clips; Game picture and Preview video delay: unless the theme's game lists are the Shelf; Files: where the file rules hold. Install PortMaster: with
 * Ports (ports.h) and Wi-Fi (it downloads; without Wi-Fi PortMaster is copied from a computer) while
 * Roms/ports/PortMaster.sh is missing (looked at when Settings opens). Install PICO-8: likewise, without Wi-Fi (pico8.h).
 * The rest: everywhere. */
static int flip_offered(void);
static const struct shf_values *theme_shelf(void);
static int tab_shown(int tab);
static int row_shown(int kind)
{
	switch (kind) {
	case ROW_WIFI: return pp_wifi_available();
	case ROW_SSH: return pp_ssh_available();
	case ROW_TAILSCALE: return pp_netapp_available(PP_NET_TAILSCALE);
	case ROW_SYNCTHING: return pp_netapp_available(PP_NET_SYNCTHING);
	case ROW_TIME_AUTO: return pp_time_auto_available();
	case ROW_XFER: return pp_xfer_available();
	case ROW_SCRAPER: return pp_scr_available();
	case ROW_ROMM: return pp_romm_available();
	case ROW_CHEEVOS: return pp_chv_available();
	case ROW_UPDATE: return pp_update_available();
	case SET_UPDATE_CHANNEL: /* with Update and its check over the network (Wi-Fi and curl: update_screen.h) */
		return pp_update_available() && pp_update_online_available();
	case ROW_BT:
		return pp_bt_available();
	case SET_SLEEP_POWEROFF: /* the chip's alarm (chip.h): rtc1's when it has one, rtc0's on the RK3326 */
		if (pp_chip->wake_alarm_rtc1) return pp_autopoweroff_available();
		return !pp_on_h700();
	case SET_RESUME_GAME: case SET_GAME_SWITCHER: case ROW_RA_MENU: case ROW_RA_RESET:
		return 1;
	case ROW_PAGE(PAGE_EMULATORS): return tab_shown(PAGE_EMULATORS);
	case SET_TAP_TO_POWER:
		return pp_power_hold_available();
	case SET_GAME_VIDEO: case SET_GAME_VIDEO_AUDIO:
		return 1;
	case SET_GAME_PICTURE: case SET_VIDEO_DELAY: /* the preview's: not with a theme whose game lists are the Shelf */
		return !theme_shelf();
	case SET_SEARCH_BUTTON: /* on the Hotkeys tab, which only shows with RetroArch's */
		return ui.hk_ok;
	case SET_GAME_LIST: /* a theme with Flip, its pack read (flip.h) */
		return flip_offered();
	case ROW_FILES:
		return 1;
	case ROW_CARD:
		return ui.card_row;
	case ROW_PORTMASTER:
		return pp_wifi_available() && pp_portmaster_missing() == 1;
	case ROW_PICO8:
		return pp_pico8_offered();
	default:
		if (kind >= ROW_HK(0) && kind <= ROW_HK_RESET) return ui.hk_ok; /* RetroArch's root settings read */
		if (kind >= SET_EMULATOR && kind < SET_COUNT) return pp_emu_offers(pp_emu_system(kind - SET_EMULATOR)) > 1;
		return 1;
	}
}

/* The submenu (PAGE_*) the row opens, or 0. */
static int row_page(int kind) { return kind >= ROW_PAGE(TAB_COUNT) && kind < ROW_PAGE(PAGE_COUNT) ? kind - ROW_PAGE(0) : 0; }

/* A tab's rows shown, in order, into out (ROWS_MAX long); returns how many. */
static int tab_rows(int tab, int *out)
{
	int n = 0;
	for (int i = 0; i < ROWS_MAX && g_tab_rows[tab][i] != ROW_END; i++)
		if (row_shown(g_tab_rows[tab][i])) out[n++] = g_tab_rows[tab][i];
	return n;
}
static int settings_rows(int *out) { return tab_rows(ui.set_tab, out); }

/* A card put in or taken out while Settings is open: its row comes or goes, the selected one stays selected. */
static void card_row_sync(void)
{
	const int shown = pp_gc_offered();
	int r[ROWS_MAX], n;
	if (shown == ui.card_row) return;
	n = tab_rows(TAB_GENERAL, r);
	const int was = ui.tab_sel[TAB_GENERAL] < n ? r[ui.tab_sel[TAB_GENERAL]] : ROW_END;
	ui.card_row = shown;
	n = tab_rows(TAB_GENERAL, r);
	for (int i = 0; i < n; i++)
		if (r[i] == was) {
			ui.tab_top[TAB_GENERAL] += i - ui.tab_sel[TAB_GENERAL];
			ui.tab_sel[TAB_GENERAL] = i;
		}
	if (ui.tab_top[TAB_GENERAL] < 0) ui.tab_top[TAB_GENERAL] = 0;
}
static int set_rows(void)
{
	int r[ROWS_MAX];
	return settings_rows(r);
}
static int row_kind(int i)
{
	int r[ROWS_MAX];
	return i >= 0 && i < settings_rows(r) ? r[i] : -1;
}

#ifdef PP_HOST
/* Host tests: the rows as the page shows them, in order, when Settings opens (tests read the order per platform).
 * Hyphenated names, so that no log event's name (input_test, ...) shows in the line. */
static void log_settings_rows(void)
{
	static const struct { int kind; const char *name; } names[] = {
		{ ROW_WIFI, "wifi" }, { ROW_SSH, "ssh" }, { ROW_BT, "bt" }, { ROW_TAILSCALE, "tailscale" }, { ROW_SYNCTHING, "syncthing" },
		{ SET_LANGUAGE, "language" }, { SET_VOLUME, "volume" },
		{ SET_BUTTON_SOUNDS, "button-sounds" }, { SET_SCREENSAVER_SOUND, "screensaver-sound" }, { SET_SCREENSAVER, "screensaver" },
		{ SET_BRIGHTNESS, "brightness" }, { SET_SCREEN_OFF, "screen-off" }, { SET_SLEEP_AFTER, "sleep-after" },
		{ SET_SLEEP_POWEROFF, "auto-off" }, { SET_POWER_BUTTON, "power-button" }, { SET_TAP_TO_POWER, "tap-to-power" },
		{ SET_RESUME_GAME, "resume-game" },
		{ SET_GAME_SWITCHER, "game-switcher" }, { SET_FOCUS, "focus" }, { ROW_PAGE(PAGE_EMULATORS), "emulators" },
		{ SET_EMULATOR, "emulator-gba" }, { SET_EMULATOR + 1, "emulator-snes" }, { SET_EMULATOR + 2, "emulator-n64" },
		{ SET_EMULATOR + 3, "emulator-psp" }, { SET_EMULATOR + 4, "emulator-amiga" }, { SET_EMULATOR + 5, "emulator-nds" },
		{ SET_SEARCH_BUTTON, "search-button" },
		{ SET_CLOCK, "clock" }, { SET_TIME_ZONE, "time-zone" }, { ROW_TIME_AUTO, "time-auto" }, { SET_DIAG_LOGS, "diag-logs" },
		{ SET_GAME_VIDEO, "game-video" }, { SET_GAME_VIDEO_AUDIO, "game-video-audio" }, { SET_VIDEO_DELAY, "video-delay" },
		{ SET_GAME_PICTURE, "game-picture" }, { SET_MENU_CONTROLS, "menu-controls" }, { SET_THEME, "theme" },
		{ SET_GAME_LIST, "game-list" },
		{ SET_BACKGROUND, "background" }, { SET_ACCENT, "accent" }, { SET_FONT, "font" }, { SET_TEXT_SIZE, "text-size" },
		{ ROW_FILES, "files" }, { ROW_XFER, "xfer" }, { ROW_SCRAPER, "scraper" }, { ROW_ROMM, "romm" }, { ROW_CHEEVOS, "retroachievements" },
		{ ROW_PORTMASTER, "portmaster" }, { ROW_PICO8, "pico8" }, { ROW_RA_MENU, "ra-menu" }, { ROW_RA_RESET, "ra-reset" },
		{ ROW_INPUT_TEST, "input-test" }, { SET_UPDATE_CHANNEL, "update-channel" }, { ROW_UPDATE, "update" },
		{ ROW_ABOUT, "about" }, { ROW_CARD, "sd-card-2" }, { ROW_PAGE(PAGE_POWER), "power" }, { ROW_PAGE(PAGE_TIME), "time" },
		{ ROW_HK(PP_HK_HOTKEY), "hk-hotkey" }, { ROW_HK(PP_HK_FF_HOLD), "hk-ff-hold" }, { ROW_HK(PP_HK_FF_TOGGLE), "hk-ff-toggle" },
		{ ROW_HK(PP_HK_SAVE), "hk-save" }, { ROW_HK(PP_HK_LOAD), "hk-load" }, { ROW_HK(PP_HK_SLOT_MINUS), "hk-slot-minus" },
		{ ROW_HK(PP_HK_SLOT_PLUS), "hk-slot-plus" }, { ROW_HK(PP_HK_FPS), "hk-fps" }, { ROW_HK(PP_HK_SCREENSHOT), "hk-screenshot" },
		{ ROW_HK(PP_HK_MENU), "hk-menu" }, { ROW_HK(PP_HK_QUIT), "hk-quit" }, { ROW_HK(PP_HK_SWITCH), "hk-switch" },
		{ ROW_HK(PP_HK_DPAD), "hk-dpad-stick" },
		{ ROW_HK_RESET, "hk-reset" },
	};
	static const char *const tabs[PAGE_COUNT] = { "tab-general", "tab-appearance", "tab-network", "tab-hotkeys", "tab-apps",
	                                              "page-power", "page-time", "page-emulators" };
	char text[1024];
	size_t len = 0;
	text[0] = 0;
	/* Every tab shown, its name first ("tab-general"), then its rows; the submenus after the tabs. */
	for (int t = 0; t < PAGE_COUNT; t++) {
		int r[ROWS_MAX], n = tab_rows(t, r);
		if (!n) continue;
		len += (size_t)snprintf(text + len, sizeof text - len, "%s%s", len ? "," : "", tabs[t]);
		for (int i = 0; i < n; i++)
			for (size_t j = 0; j < sizeof names / sizeof names[0]; j++)
				if (names[j].kind == r[i] && len < sizeof text)
					len += (size_t)snprintf(text + len, sizeof text - len, ",%s", names[j].name);
	}
	pp_log("host settings_rows %s", text);
}
#endif

/* Settings > Hotkeys: the values from RetroArch's files, and whether the device has a button (input.h). With standalone
 * PPSSPP on the image, its controls.ini then takes RetroArch's values (hotkeys.h: a change made in PPSSPP came back
 * after its game; anything else that differs is RetroArch's to say). */
static int hk_has(int b) { return pp_input_has((enum pp_btn)b); }
static void hk_load(void)
{
	ui.hk_ok = pp_hk_load(&ui.hk, &ui.hk_pad, hk_has) == 0;
	if (ui.hk_ok && pp_psp_sa_available()) pp_hk_sync(0, 1, hk_has, pp_psp_sa_right_stick());
}

/* The tabs shown (a row or more), the next one from tab in dir (wrapping round unless wrap is 0: then tab itself at
 * the ends). */
static int tab_shown(int tab)
{
	int r[ROWS_MAX];
	return tab_rows(tab, r) > 0;
}
static int tab_step(int tab, int dir, int wrap)
{
	for (int i = 1; i < TAB_COUNT; i++) {
		int t = tab + dir * i;
		if (t < 0 || t >= TAB_COUNT) {
			if (!wrap) return tab;
			t = (t + TAB_COUNT) % TAB_COUNT;
		}
		if (tab_shown(t)) return t;
	}
	return tab;
}
#ifdef PP_HOST
static void log_tab(void) { pp_log("host settings_tab %s", g_tab_names[ui.set_tab]); }
#endif

static void read_memory(char *out, size_t len);

static int emulator_there(const struct pp_emulator *e)
{
	char path[700];
	return pp_emu_program(NULL, e, path, sizeof path) == 0;
}

static void open_settings(void)
{
	card_row_sync();
	pp_emu_look(emulator_there);
	ui.settings_open = 1;
	ui.about_open = 0;
	ui.set_tab = TAB_GENERAL; /* opens on General's first row; each tab's row kept while Settings stays open */
	memset(ui.tab_sel, 0, sizeof ui.tab_sel);
	memset(ui.tab_top, 0, sizeof ui.tab_top);
	hk_load(); /* three small files: whether the Hotkeys tab shows */
	/* Once a boot, after the first frame: a small file on GAMES. Toggles keep it up to date. */
	if (ui.time_auto < 0 && pp_time_auto_available()) ui.time_auto = pp_time_auto_read();
	if (ui.ssh < 0 && pp_ssh_available()) ui.ssh = pp_ssh_read();
	pp_portmaster_check(); /* one stat on GAMES: the Install PortMaster row */
	pp_pico8_check();      /* two more: the Install PICO-8 row */
	pp_scr_check(); /* once a boot: the Scraper row (its program asked whether it has a key) */
	pp_tdir_list(); /* the community themes on the card: Theme's values (themes_dir.h) */
	pp_bt_row_poll(pp_now_ms(), 1); /* the row's value now (tmpfs), then every PP_BT_ROW_POLL_MS while it shows */
	/* The network services' rows: their switches (two small files on GAMES) and run files, then every
	 * NSC_ROW_POLL_MS while Network shows. */
	if (pp_netapp_available(PP_NET_TAILSCALE) || pp_netapp_available(PP_NET_SYNCTHING)) pp_nsc_row_poll(pp_now_ms(), 1);
#ifdef PP_HOST
	log_settings_rows();
#endif
}

static int settings_choosing(void);
/* Settings itself on show (not a screen it opened): the one screen that may be drawn a step smaller. */
static int settings_on_show(void)
{
	if (pp_bsc_active() || pp_nsc_active() || pp_ssc_active() || pp_rsc_active() || pp_csc_active() || pp_p8s_active() || settings_choosing()) return 0;
	return ui.settings_open && !ui.about_open && !pp_wsc_active() && !pp_fsc_active() && !pp_xsc_active() && !pp_usc_active() &&
	       !pp_itest_active();
}

/* What Bluetooth looks like now: the Bluetooth screen's newer reading while it is open. */
static const struct pp_bt_summary *bt_now(void)
{
	static struct pp_bt_summary s;
	if (!pp_bsc_summary(&s)) pp_bt_row_summary(&s);
	return &s;
}

int pp_ui_bt_row_shown(void) { return pp_bt_available() && settings_on_show(); }

int pp_ui_net_rows_shown(void)
{
	return (pp_netapp_available(PP_NET_TAILSCALE) || pp_netapp_available(PP_NET_SYNCTHING)) && settings_on_show() &&
	       ui.set_tab == TAB_NETWORK;
}

static const char *pack_dir(void);
/* Recent games or the search is on show: a screen of its own over the home screen or a list, which stay as they are. */
static int over_menu(void) { return pp_sw_active() || pp_fnd_active(); }

/* The screens that keep their button hints with Show menu controls Off: Recent games, the search, and those whose keys
 * nothing else on them says: Input test (how to leave it), Update and Files. */
static int hints_kept(void) { return over_menu() || pp_itest_active() || pp_usc_active() || pp_fsc_active(); }

/* Whether the screen on show has a footer. Without the menu controls, Settings, most screens it opens and Hangar's home
 * and lists have none (hints_kept: those that do). */
static int footer_on_show(void)
{
	if (!ui.set || ui.set->menu_controls || hints_kept() || ui.launching[0]) return 1;
	return !ui.settings_open && !pp_ui_picker_on() && pack_dir() != NULL;
}

/* The layout for the screen on show: the step in force, or the step below for Settings where it does
 * not fit, with a footer or without. Before every key and every frame; lays out only when that changes. */
static void screen_layout(void)
{
	int want = g_settings_smaller && settings_on_show() ? g_step - 1 : g_step, foot = footer_on_show();
	if (pp_layout.step != want || (LAY.bottom == LAY.foot.y) != foot) pp_layout_use(want, foot);
}

int pp_ui_text_step(int step)
{
	if (step < PP_STEP_1 || step >= PP_STEPS) step = PP_STEP_1;
	if (step == g_step) return 0;
	g_step = step;
	g_settings_smaller = 0;
	pp_layout_use(step, 1);
	if (step > PP_STEP_1) {
		char why[120];
		g_settings_smaller = settings_fits(why, sizeof why) != 0;
	}
	screen_layout();
	pp_log_event("text_size", "step=%d settings_smaller=%d", step + 1, g_settings_smaller);
	return 1;
}

void pp_ui_language_changed(void)
{
	int step = g_step;
	g_step = -1; /* lays out again: whether Settings fits at this step depends on the language's texts */
	pp_ui_text_step(step);
}

static int g_on_tv; /* pp_ui_resized: the TV is the output */
void pp_ui_resized(int step, int tv)
{
	if (pp_sw_active()) { /* its pictures were scaled for the other screen */
		pp_sw_close();
		pp_log_event("switcher_close", "why=resized");
	}
	g_on_tv = tv;
	g_step = -1; /* pp_ui_text_step lays out again even at the same step */
	pp_ui_text_step(step);
}

/* What Wi-Fi looks like now: the Wi-Fi screen's newer reading while it is open. */
static const struct pp_wifi_summary *wifi_now(void)
{
	static struct pp_wifi_summary s;
	if (pp_wsc_summary(&s)) return &s;
	return &ui.wifi;
}

static struct pp_dir *find_or_new(const char *path, const struct pp_system *sys)
{
	for (struct pp_dir *d = ui.known; d; d = d->next_known) {
		if (!strcmp(d->path, path)) return d;
	}
	struct pp_dir *d = pp_dir_new(path, sys);
	if (d) { d->next_known = ui.known; ui.known = d; }
	return d;
}

/* The systems are known, and so are the saved settings: the systems page is never drawn with the
 * default view or accent first. The worker reads the settings before it looks for systems, so this
 * costs nothing; only a card that cannot be mounted has none. */
int pp_ui_systems_known(void)
{
	return atomic_load(&pp_startup.systems_ready) &&
	       (ui.theme_known || atomic_load(&pp_startup.card) == CARD_MOUNT_FAILED);
}

/* The system list ends with a Settings row, once the systems are known. */
static int sys_rows(void)
{
	return pp_ui_systems_known() ? pp_startup.n_systems + 1 : 0;
}

static int view_count(void)
{
	if (ui.depth == 0) return sys_rows();
	struct pp_dir *d = ui.stack[ui.depth - 1];
	return atomic_load(&d->state) == DIR_READY ? (int)d->list.count : 0;
}

static void clamp(int *sel, int *top, int count)
{
	if (count <= 0) { *sel = *top = 0; return; }
	if (*sel < 0) *sel = 0;
	if (*sel >= count) *sel = count - 1;
	if (*sel < *top) *top = *sel;
	if (*sel >= *top + ROWS) *top = *sel - ROWS + 1;
	if (*top > count - ROWS) *top = count - ROWS;
	if (*top < 0) *top = 0;
}

static void view_cursor(int **sel, int **top)
{
	if (ui.depth == 0) { *sel = &ui.sys_sel; *top = &ui.sys_top; }
	else {
		struct pp_dir *d = ui.stack[ui.depth - 1];
		*sel = &d->sel;
		*top = &d->top;
	}
}

static const char *view_name(int i, size_t *shown, int *is_dir)
{
	if (ui.depth == 0) {
		const char *t = i < pp_startup.n_systems ? pp_system_title(pp_startup.systems[i]->sys) : T("Settings");
		*shown = strlen(t);
		*is_dir = 0;
		return t;
	}
	struct pp_dir *d = ui.stack[ui.depth - 1];
	const struct pp_item *it = &d->list.items[i];
	*shown = it->shown;
	*is_dir = (int)it->is_dir;
	return d->list.pool + it->name;
}

static int home_view(void);
static int home_labels_settled(void);
static int shelf_on(void);
static int shelf_key(enum pp_btn b);
/* Whether the systems page is a grid (Hangar - Grid, or a theme whose home view is the grid). */
static int grid_view(void) { return ui.depth == 0 && ui.set && home_view() == HV_GRID; }
/* Button names in hints: the hint_key role, once the saved choice is known (as the title bar's line); a card that
 * can't be mounted has no settings, so the default's. */
static pp_px hint_button(void)
{
	return ui.theme_known || atomic_load(&pp_startup.card) == CARD_MOUNT_FAILED ? ROLE.hint_key : ROLE.text_dim;
}

static void move_sel(int delta, int wrap)
{
	int *sel, *top, n = view_count();
	if (n <= 0) return;
	view_cursor(&sel, &top);
	int v = *sel + delta;
	if (wrap) {
		if (*sel == 0 && delta == -1) v = n - 1;
		else if (*sel == n - 1 && delta == 1) v = 0;
	}
	*sel = v;
	clamp(sel, top, n);
}

static unsigned char upper(unsigned char c) { return c >= 'a' && c <= 'z' ? (unsigned char)(c - 32) : c; }

/* Next or previous first letter. */
static void jump_letter(int dir)
{
	int *sel, *top, n = view_count();
	size_t shown;
	int is_dir;
	if (n <= 0) return;
	view_cursor(&sel, &top);
	unsigned char cur = upper((unsigned char)view_name(*sel, &shown, &is_dir)[0]);
	int i = *sel;
	for (i += dir; i >= 0 && i < n; i += dir) {
		if (upper((unsigned char)view_name(i, &shown, &is_dir)[0]) != cur) break;
	}
	if (i < 0) i = 0;
	if (i >= n) i = n - 1;
	if (dir < 0 && i > 0) { /* to the first of that letter */
		unsigned char want = upper((unsigned char)view_name(i, &shown, &is_dir)[0]);
		while (i > 0 && upper((unsigned char)view_name(i - 1, &shown, &is_dir)[0]) == want) i--;
	}
	*sel = i;
	clamp(sel, top, n);
}

/* Test boots: a list opened (open_dir) and when, until its first frame with its items is drawn (list_open). */
static struct { const struct pp_dir *d; uint64_t t0; } g_open;

static void open_dir(struct pp_dir *d)
{
	if (!d || ui.depth >= STACK_MAX) return;
	if (pp_testlog) {
		g_open.d = d;
		g_open.t0 = pp_now_ms();
	}
	ui.stack[ui.depth++] = d;
	if (!strcmp(d->sys->key, "PICO8")) pp_pico8_check(); /* two access on the card: whether its games run in PICO-8 */
	if (atomic_load(&d->state) != DIR_READY) pp_worker_request(d);
}

static int lists_are_shelf(void);
/* Left (dir -1) or Right (1) in a game list: the list of the system before or after it on the home screen, round at the
 * ends but not while the button is held. 0 when the key keeps its other use: in a theme whose lists are the Shelf, where
 * it goes along the games, in Single system mode, and with one system. */
static int other_system(int dir)
{
	const int n = pp_startup.n_systems;
	int i = 0;
	if (ui.depth == 0 || ui.focus || n < 2 || lists_are_shelf()) return 0;
	while (i < n && pp_startup.systems[i]->sys != ui.stack[0]->sys) i++;
	if (i == n) return 0;
	i += dir;
	if (i < 0 || i >= n) {
		if (ui.repeating) return 1;
		i = i < 0 ? n - 1 : 0;
	}
	ui.sys_sel = i; /* B goes back to it */
	ui.depth = 0;
	open_dir(pp_startup.systems[i]);
	return 1;
}

/* Single system mode: the focused system's list is the bottom of the stack once pushed (focus_sync). */
static int focus_floor(void) { return ui.focus ? 1 : 0; }
static void focus_apply(void);
static void focus_sync(void);

/* ---- The first start's theme picker (theme_picker.h) ---- */

/* On: the picker is the screen, before the home screen. n themes, id[] in the order shown (Cart, Art Book Next and
 * Pixel when their folders are there, Hangar - Grid, Hangar - List); sel the one selected. aw x ah: the screen the previews
 * were made for (the panel's), their shape on any screen. settings: opened from Settings' Theme row instead, over
 * Settings, with the community themes after the built-in ones, TPK_MAX to a page. */
static struct { int on, settings, sel, n, builtin, aw, ah, ready; const char *id[TPK_MAX]; } g_pick; /* ready: a theme's first screen in */

/* Where the picker's parts go at pp_layout, for previews of shape aw:ah: the themes in a grid between the margins, a
 * margin apart, in the number of columns (2 to TPK_MAX) that gives the largest previews; each cell a box as wide
 * as its column (the selected row's fill when selected) with the preview in its middle and the theme's name under it, its
 * padding half a column. The previews as wide as the columns allow, lower where the room between the bars is not tall
 * enough for the rows. n themes fill the cells in reading order, each row centred across, the rows they fill centred
 * between the bars; the boxes are always the size TPK_MAX gives them above a footer, also where there is none: the
 * pictures are made at it. */
struct pick_geo { int cols, box_w, box_h, gap, pad, pw, ph, name_h; };
static struct pick_geo pick_grid(int cols, int aw, int ah)
{
	struct pick_geo g;
	const int W = pp_screen.w, top = TITLE_H, bottom = LAY.foot.y, M = TEXT_X, rows = (TPK_MAX + cols - 1) / cols;
	g.cols = cols;
	g.gap = M;
	g.pad = BODY_CW / 2;
	g.name_h = pp_font_body.h;
	g.box_w = (W - 2 * M - (cols - 1) * g.gap) / cols;
	g.pw = g.box_w - 2 * g.pad;
	g.ph = aw > 0 && ah > 0 ? g.pw * ah / aw : g.pw * 3 / 4;
	const int room = (bottom - top - 2 * M - (rows - 1) * g.gap) / rows;
	if (3 * g.pad + g.ph + g.name_h > room) {
		g.ph = room - 3 * g.pad - g.name_h;
		g.pw = aw > 0 && ah > 0 ? g.ph * aw / ah : g.ph * 4 / 3;
	}
	g.box_h = 3 * g.pad + g.ph + g.name_h;
	return g;
}

static struct pick_geo pick_geometry(int aw, int ah)
{
	struct pick_geo best = pick_grid(TPK_MAX, aw, ah);
	for (int cols = TPK_MAX - 1; cols >= 2; cols--) {
		const struct pick_geo g = pick_grid(cols, aw, ah);
		if (g.pw > best.pw) best = g;
	}
	return best;
}

/* Theme i's box's top left among n. */
static void pick_box(const struct pick_geo *g, int n, int i, int *x, int *y)
{
	const int rows = (n + g->cols - 1) / g->cols, row = i / g->cols, col = i % g->cols;
	const int in_row = row < rows - 1 ? g->cols : n - row * g->cols;
	const int top = TITLE_H, bottom = LAY.bottom;
	*x = (pp_screen.w - in_row * g->box_w - (in_row - 1) * g->gap) / 2 + col * (g->box_w + g->gap);
	*y = top + (bottom - top - rows * g->box_h - (rows - 1) * g->gap) / 2 + row * (g->box_h + g->gap);
}

int pp_ui_picker_size_query(const char *size)
{
	int w, h;
	if (pp_panel_parse(size, &w, &h)) return 2;
	struct pp_screen keep = pp_screen;
	struct pp_layout keep_layout = pp_layout;
	const int step = pp_ui_host_base_step(w, h);
	pp_screen.w = w;
	pp_screen.h = h;
	pp_fonts_use(step);
	pp_layout_make(pp_layout_style_for(step), w, h, &pp_layout);
	struct pick_geo g = pick_geometry(w, h);
	printf("picker_preview %dx%d %dx%d\n", w, h, g.pw, g.ph);
	pp_screen = keep;
	pp_fonts_use(keep_layout.step);
	pp_layout = keep_layout;
	return 0;
}

/* Host tests: the picker at this size and step, for previews of the screen's shape and, on the TV's size, of the
 * devices' (3:2, 4:3): inside the room between the bars, the boxes apart, every theme's name whole in the body font
 * or the one a step smaller. */
static int picker_check(char *why, size_t whylen)
{
	static const int shapes[][2] = { { 0, 0 }, { 3, 2 }, { 4, 3 } };
	const int tv = pp_screen.w == 1280 && pp_screen.h == 720;
	for (int k = 0; k < (tv ? 3 : 1); k++) {
		int aw = k ? shapes[k][0] : pp_screen.w, ah = k ? shapes[k][1] : pp_screen.h;
		struct pick_geo g = pick_geometry(aw, ah);
		int x0, y0, x1, y1;
		pick_box(&g, TPK_MAX, 0, &x0, &y0);
		pick_box(&g, TPK_MAX, TPK_MAX - 1, &x1, &y1);
		PP_LAYOUT_RULE(x0 >= 0 && y0 >= TITLE_H && x1 + g.box_w <= pp_screen.w && y1 + g.box_h <= LAY.bottom,
		               "theme picker: boxes outside the room");
		/* Each preview wider than the screen shared among one more theme than the picker holds. */
		PP_LAYOUT_RULE(g.pw >= pp_screen.w / (TPK_MAX + 1) && g.ph > 0, "theme picker: previews too small");
		for (int v = 0; v < pp_theme_count(); v++) {
			const char *name = pp_theme_name(pp_theme_at(v));
			int cols = (int)pp_text_cols(name), room = g.box_w - 2 * g.pad;
			const struct pp_font *f = pp_layout_line_font(cols, room);
			if (cols * f->w > room) {
				snprintf(why, whylen, "theme picker: \"%s\" does not fit its box", name);
				return -1;
			}
			if (f != &pp_font_body) pp_layout_note("smaller font: theme picker ", name);
		}
	}
	return 0;
}

/* A list of names filling the room between the bars: the languages and the consoles of the first start, a setting's
 * choices. */
struct name_list { int on, sel, top; };
static struct name_list g_lpick, g_fpick; /* the first start's language list, its Single system mode question */
static struct name_list g_choice;         /* Settings: the choices of g_choice_id, opened by A on its row */
static enum pp_setting_id g_choice_id;
int pp_ui_picker_on(void) { return (g_pick.on && !g_pick.settings) || g_lpick.on || g_fpick.on; }
static void focuspick_open(void);
static void list_scroll_bar(int x, int w, int top, int n, int rows);
static enum pp_action theme_take(const char *id, enum pp_setting_id *changed);
/* A list or the themes open over Settings. */
static int settings_choosing(void) { return g_choice.on || (g_pick.on && g_pick.settings); }

/* The selection in view, in rows of the n names. */
static void name_list_clamp(struct name_list *l, int n, int rows)
{
	if (l->sel < l->top) l->top = l->sel;
	if (l->sel >= l->top + rows) l->top = l->sel - rows + 1;
	if (l->top > n - rows) l->top = n - rows;
	if (l->top < 0) l->top = 0;
}

/* Up and Down move (round the ends on a press), Left, Right, L1 and R1 a page. */
static void name_list_key(struct name_list *l, enum pp_btn b, int n, int rows)
{
	int s = l->sel;
	switch (b) {
	case B_UP: case B_DOWN:
		s += b == B_UP ? -1 : 1;
		if (s < 0 || s >= n) {
			if (ui.repeating) return;
			s = (s + n) % n;
		}
		break;
	case B_LEFT: case B_L1: s -= rows; break;
	case B_RIGHT: case B_R1: s += rows; break;
	default: return;
	}
	l->sel = s < 0 ? 0 : s >= n ? n - 1 : s;
	name_list_clamp(l, n, rows);
}

static void name_list_draw(struct name_list *l, int n, int rows, const char *(*name)(int))
{
	name_list_clamp(l, n, rows);
	for (int row = 0; row < rows && l->top + row < n; row++) {
		const int i = l->top + row, y = LIST_Y + row * ROW_H;
		pp_px col = ROLE.text;
		if (i == l->sel) {
			pp_chrome_row(LAY.list.x, y, LAY.list.w - LAY.scroll_room, ROW_H);
			col = ROLE.selected_text;
		}
		const char *t = name(i);
		pp_text_fit(&pp_font_body, LAY.list.x + TEXT_X, y + LAY.row_text_y, LIST_COLS, t, strlen(t), col);
	}
	list_scroll_bar(LAY.list.x, LAY.list.w, l->top, n, rows);
}

/* The i-th theme shown: the built-in ones, then, in Settings, the community themes (themes_dir.h). */
static const char *pick_id(int i) { return i < g_pick.builtin ? g_pick.id[i] : pp_tdir_at(i - g_pick.builtin); }

/* settings: opened by A on Settings' Theme row, on the theme in force. 1 when it is up, 0 without its previews. */
static int picker_open(int settings)
{
	char why[120];
	int n = 0;
	static const char *const builtin[] = { "cart", "art-book-next", "pixel" }; /* built-in themes only, never a community one */
	for (size_t i = 0; i < sizeof builtin / sizeof builtin[0]; i++)
		if (!pp_theme_absent(builtin[i])) g_pick.id[n++] = builtin[i];
	g_pick.id[n++] = PP_THEME_HANGAR_GRID;
	g_pick.id[n++] = PP_THEME_HANGAR_LIST;
	/* The panel's previews: the TV shows them larger (tpk_fitted). */
	struct pp_screen size = g_on_tv && pp_panel.w > 0 ? pp_panel : pp_screen;
	uint64_t t0 = pp_now_ms();
	if (tpk_load(pp_env("PP_THEME_PREVIEWS", PP_PREVIEW_DIR), size.w, size.h, g_pick.id, n, why, sizeof why)) {
		pp_log_event("theme_picker", "shown=0 why=\"%s\"", why);
		return 0;
	}
	g_pick.on = 1;
	g_pick.settings = settings;
	g_pick.builtin = n;
	g_pick.n = n + (settings ? pp_tdir_count() : 0);
	g_pick.sel = n - 2; /* Hangar - Grid */
	for (int i = 0; settings && i < g_pick.n; i++)
		if (!strcmp(pick_id(i), pp_theme_shown(ui.set))) g_pick.sel = i;
	g_pick.aw = size.w;
	g_pick.ah = size.h;
	int pictures = 0;
	for (int i = 0; i < n; i++) pictures += tpk_picture(i) != NULL;
	pp_log_event("theme_picker", "shown=1 themes=%d pictures=%d selected=%s load_ms=%llu", n, pictures,
	             pick_id(g_pick.sel), (unsigned long long)(pp_now_ms() - t0));
	return 1;
}

/* Left and Right move through the themes in reading order, round the ends on a press (a held key stops at them); Up
 * and Down move a row where there are two, stopping at the top and bottom (from a column the row below lacks: to its
 * last theme); L1 and R1 go a page; A takes the theme; in Settings, B leaves it as it was. Nothing else does anything
 * here (Power, the volume and Fn/Menu's own keys are taken before). */
static enum pp_action picker_key(enum pp_btn b, enum pp_setting_id *changed)
{
	const int page = g_pick.sel - g_pick.sel % TPK_MAX; /* the first theme of the page */
	if (b == B_UP || b == B_DOWN) {
		const int cols = pick_geometry(g_pick.aw, g_pick.ah).cols;
		const int n = g_pick.n - page < TPK_MAX ? g_pick.n - page : TPK_MAX, at = g_pick.sel - page;
		int s = at + (b == B_UP ? -cols : cols);
		if (s < 0 || (s >= n && at / cols == (n - 1) / cols)) return ACT_NONE;
		if (s >= n) s = n - 1;
		g_pick.sel = page + s;
		g_pick.ready = 0;
		return ACT_NONE;
	}
	if ((b == B_L1 && page > 0) || (b == B_R1 && page + TPK_MAX < g_pick.n)) g_pick.sel = page + (b == B_L1 ? -TPK_MAX : TPK_MAX);
	if (g_pick.settings && (b == B_A || b == B_B || b == B_START)) {
		g_pick.on = 0;
		tpk_free();
		return b == B_A ? theme_take(pick_id(g_pick.sel), changed) : ACT_NONE;
	}
	if (b == B_LEFT || b == B_RIGHT) {
		int s = g_pick.sel + (b == B_LEFT ? -1 : 1);
		if (s < 0 || s >= g_pick.n) {
			if (ui.repeating) return ACT_NONE;
			s = (s + g_pick.n) % g_pick.n;
		}
		g_pick.sel = s;
		g_pick.ready = 0; /* the newly selected theme's screen is not in until its pre-load says so (picker_preload) */
		return ACT_NONE;
	}
	if (b != B_A) return ACT_NONE;
	pp_settings_set_theme(ui.set, g_pick.id[g_pick.sel]); /* Background, Accent colour and Font at Theme */
	g_pick.on = 0;
	tpk_free();
	pp_log_event("theme_picked", "theme=%s", ui.set->theme);
	focuspick_open();
	*changed = SET_THEME; /* in force now; saved with Single system mode (main.c) */
	return ACT_SETTING;
}

static int artbook_items(struct cr_item *it, char counts[][24]);

/* While a theme with a pack is selected: its values, fonts and the first screen's pictures read now, so that its
 * screen is up at once after A (another theme's are let go: carousel.h cr_open). Not on the TV, where it has no pack
 * (pp_ui_resized). */
static void picker_preload(void)
{
	g_pick.ready = 0;
	if (g_on_tv || pp_theme_is_hangar(g_pick.id[g_pick.sel])) return;
	cr_open(pp_theme_dir(g_pick.id[g_pick.sel]), pp_worker_wake_ui, 1);
	if (!pp_ui_systems_known() || pp_startup.n_systems <= 0) return;
	struct cr_item it[PP_MAX_SYSTEMS + 1];
	char counts[PP_MAX_SYSTEMS][24];
	int n = artbook_items(it, counts), all;
	cr_text_size(ui.set && ui.set->text_size == 1);
	g_pick.ready = cr_ready(it, n, 0, &all);
}

static void draw_title(const char *text);
static void draw_footer(const char *hints);

static void draw_picker(void)
{
	draw_title(pp_tr(PICK_TITLE));
	struct pick_geo g = pick_geometry(g_pick.aw, g_pick.ah);
	const int page = g_pick.sel - g_pick.sel % TPK_MAX, shown = g_pick.n - page < TPK_MAX ? g_pick.n - page : TPK_MAX;
	for (int i = page; i < page + shown; i++) {
		int x, y;
		pick_box(&g, shown, i - page, &x, &y);
		const int sel = i == g_pick.sel;
		if (sel) pp_fill(x, y, g.box_w, g.box_h, ROLE.selected_row);
		const struct pp_img *p = tpk_fitted(i, g.pw, g.ph);
		int pw = p ? p->w : g.pw, ph = p ? p->h : g.ph;
		int px = x + (g.box_w - pw) / 2, py = y + g.pad + (g.ph - ph) / 2;
		if (!sel) pp_fill(px - 1, py - 1, pw + 2, ph + 2, ROLE.line); /* an edge, so that a dark preview stands off */
		if (p) pp_img_over(p, px, py, 256);
		else pp_fill(px, py, pw, ph, ROLE.panel);
		const char *name = pp_theme_name(pick_id(i));
		int cols = (int)pp_text_cols(name), room = g.box_w - 2 * g.pad;
		const struct pp_font *f = pp_layout_line_font(cols, room);
		if (cols > room / f->w) cols = room / f->w; /* a community theme's, as long as its author wrote it */
		pp_text_fit(f, x + (g.box_w - cols * f->w) / 2, y + 2 * g.pad + g.ph + (g.name_h - f->h) / 2, cols, name, strlen(name),
		            sel ? ROLE.selected_text : ROLE.text);
	}
	list_scroll_bar(0, pp_screen.w, page / TPK_MAX * ROWS, (g_pick.n + TPK_MAX - 1) / TPK_MAX * ROWS, ROWS); /* the pages */
	draw_footer(g_pick.settings ? pp_tr(CHOICE_HINTS) : pp_tr(PICK_HINTS));
	if (!g_pick.settings) picker_preload(); /* Settings: the theme in force stays the one read */
}

/* ---- The first start's language list ---- */

/* On a start whose settings have neither a language nor a theme line (the first start), on an image with another
 * language than English, the language list comes first: each language the image has, in its own name, Up and Down
 * move (round the ends on a press), A takes it, and the theme picker opens in that language. The highlighted language is in force at once (lang.h: its catalogue read the first time),
 * so the title and footer read in it. Nothing is saved here: the theme picker's choice saves both (main.c
 * settings_changed). */
#define LANG_TITLE N_("Language")

static int g_lpick_lang[PP_LANG_COUNT], g_lpick_n; /* the languages listed, in pp_langs' order */

/* 1 when the list is up; 0 on an image with English only (nothing shows: the theme picker comes next). */
static int langpick_open(void)
{
	g_lpick_n = 0;
	for (int l = 0; l < PP_LANG_COUNT; l++)
		if (pp_lang_available(l)) g_lpick_lang[g_lpick_n++] = l;
	if (g_lpick_n < 2) {
		pp_log_event("language_list", "shown=0");
		return 0;
	}
	g_lpick.on = 1;
	g_lpick.sel = 0; /* English */
	pp_log_event("language_list", "shown=1 languages=%d", g_lpick_n);
	return 1;
}

static enum pp_action langpick_key(enum pp_btn b, enum pp_setting_id *changed)
{
	if (b == B_UP || b == B_DOWN) {
		int s = g_lpick.sel + (b == B_UP ? -1 : 1);
		if (s < 0 || s >= g_lpick_n) {
			if (ui.repeating) return ACT_NONE;
			s = (s + g_lpick_n) % g_lpick_n;
		}
		g_lpick.sel = s;
		pp_lang_use(g_lpick_lang[s]);
		return ACT_NONE;
	}
	if (b != B_A) return ACT_NONE;
	ui.set->language = g_lpick_lang[g_lpick.sel];
	g_lpick.on = 0;
	pp_log_event("language_picked", "lang=%s", pp_langs[ui.set->language].code);
	picker_open(0);
	*changed = SET_LANGUAGE; /* in force now; saved with the theme (main.c) */
	return ACT_SETTING;
}

static const char *langpick_name(int i) { return pp_langs[g_lpick_lang[i]].name; }

static void draw_langpick(void)
{
	draw_title(pp_tr(LANG_TITLE));
	name_list_draw(&g_lpick, g_lpick_n, ROWS, langpick_name);
	draw_footer(pp_tr(PICK_HINTS));
}

/* ---- The first start's Single system mode question ---- */

/* After the theme picker, in the theme just taken: Off, then every system of the chip's list (a new card has no games
 * yet). Up and Down move (round the ends on a press), Left, Right, L1 and R1 a page; A takes it and saves the settings
 * with the theme (main.c settings_changed). */
/* The question's hint, two sentences in one line or two above the footer; where they need more, the first alone. */
#define FOCUS_HINT_1 N_("Start straight in one system's game list.")
#define FOCUS_HINT_2 N_("Change it any time in Settings.")

/* s in at most two lines of cols columns (pp_text_break): how many, 0 when it needs more. */
static int two_lines(const char *s, int cols, const char *line[2], size_t len[2])
{
	size_t n = strlen(s), next;
	line[0] = s;
	len[0] = n;
	if (pp_utf8_cols(s, n) <= (size_t)cols) return 1;
	len[0] = pp_text_break(s, n, (size_t)cols, &next);
	if (!len[0] || pp_utf8_cols(s + next, n - next) > (size_t)cols) return 0;
	line[1] = s + next;
	len[1] = n - next;
	return 2;
}

/* The hint's lines at cols; *dropped 1 where the second sentence did not fit. */
static int focus_hint(int cols, const char *line[2], size_t len[2], int *dropped)
{
	static char both[512];
	const char *a = pp_tr(FOCUS_HINT_1);
	size_t an = strlen(a), last = an;
	while (last > 0 && ((unsigned char)a[last - 1] & 0xC0) == 0x80) last--;
	if (last > 0) last--;
	/* no space after a sentence ending in a wide mark (Chinese's 。) */
	const int wide = an && pp_utf8_cols(a + last, an - last) == 2;
	snprintf(both, sizeof both, "%s%s%s", a, wide ? "" : " ", pp_tr(FOCUS_HINT_2));
	*dropped = 0;
	int n = two_lines(both, cols, line, len);
	if (n) return n;
	*dropped = 1;
	return two_lines(a, cols, line, len);
}

static int focus_hint_cols(void) { return (LAY.list.w - 2 * TEXT_X) / BODY_CW; }

/* The list's rows above the hint: one more row left out as a gap where the list keeps five or more. */
static int focuspick_rows(void)
{
	const char *line[2];
	size_t len[2];
	int dropped, n = focus_hint(focus_hint_cols(), line, len, &dropped);
	return ROWS - n - (ROWS - n - 1 >= 5);
}

/* Host tests: the hint in two lines at most, and a list of three rows or more above it. */
static int focuspick_check(char *why, size_t whylen)
{
	const char *line[2];
	size_t len[2];
	int dropped;
	PP_LAYOUT_RULE(focus_hint(focus_hint_cols(), line, len, &dropped) > 0, "Single system mode: its hint does not fit two lines");
	if (dropped) pp_layout_note("Single system mode hint, first sentence only: ", pp_tr(FOCUS_HINT_1));
	PP_LAYOUT_RULE(focuspick_rows() >= 3, "Single system mode: no room for its list");
	return 0;
}

static void focuspick_open(void)
{
	g_fpick.on = 1;
	g_fpick.sel = g_fpick.top = 0;
	pp_log_event("focus_question", "systems=%d", pp_system_count);
}

static enum pp_action focuspick_key(enum pp_btn b, enum pp_setting_id *changed)
{
	if (b != B_A) {
		name_list_key(&g_fpick, b, pp_system_count + 1, focuspick_rows());
		return ACT_NONE;
	}
	pp_setting_choose(ui.set, SET_FOCUS, g_fpick.sel);
	g_fpick.on = 0;
	pp_log_event("focus_picked", "system=%s", g_fpick.sel ? ui.set->focus : "off");
	focus_apply();
	*changed = SET_FOCUS;
	return ACT_SETTING;
}

static const char *focuspick_name(int i) { return i ? pp_system_title(&pp_systems[i - 1]) : T("Off"); }

static void draw_focuspick(void)
{
	draw_title(pp_setting_label(SET_FOCUS));
	name_list_draw(&g_fpick, pp_system_count + 1, focuspick_rows(), focuspick_name);
	const char *line[2];
	size_t len[2];
	int dropped, lines = focus_hint(focus_hint_cols(), line, len, &dropped);
	for (int i = 0; i < lines; i++)
		pp_text_fit(&pp_font_body, LAY.list.x + TEXT_X, LIST_Y + (ROWS - lines + i) * ROW_H + LAY.row_text_y,
		            focus_hint_cols(), line[i], len[i], ROLE.text_dim);
	draw_footer(pp_tr(PICK_HINTS));
}

/* ---- A setting's choices ---- */

/* A on this Settings row opens its choices. */
static int row_choices(int kind)
{
	return kind >= 0 && kind < SET_COUNT && !pp_setting_locked(ui.set, (enum pp_setting_id)kind) &&
	       pp_setting_choices(ui.set, (enum pp_setting_id)kind) > 0;
}

/* A on a Settings row with named choices (settings.h pp_setting_choices): all of them, on the one in force. A takes
 * one, B leaves it as it was. */
static void choice_open(enum pp_setting_id id)
{
	g_choice = (struct name_list){ .on = 1, .sel = pp_setting_choice(ui.set, id) };
	g_choice_id = id;
	pp_log_event("setting_choices", "setting=%d choices=%d", id, pp_setting_choices(ui.set, id));
}

static enum pp_action choice_key(enum pp_btn b, enum pp_setting_id *changed)
{
	if (b != B_A && b != B_B && b != B_START) {
		name_list_key(&g_choice, b, pp_setting_choices(ui.set, g_choice_id), ROWS);
		return ACT_NONE;
	}
	g_choice.on = 0;
	if (b != B_A) return ACT_NONE;
	if (g_choice_id == SET_THEME) return theme_take(pp_theme_at(g_choice.sel), changed);
	char was[96], now[96];
	struct pp_settings t = *ui.set;
	pp_setting_value(&t, g_choice_id, was, sizeof was);
	pp_setting_choose(&t, g_choice_id, g_choice.sel);
	pp_setting_value(&t, g_choice_id, now, sizeof now);
	if (!strcmp(was, now)) return ACT_NONE;
	*ui.set = t;
	*changed = g_choice_id;
	return ACT_SETTING;
}

static const char *choice_name(int i)
{
	static char name[96];
	struct pp_settings t = *ui.set;
	pp_setting_choose(&t, g_choice_id, i);
	pp_setting_value(&t, g_choice_id, name, sizeof name);
	return name;
}

static void draw_choice(void)
{
	draw_title(pp_setting_label(g_choice_id));
	name_list_draw(&g_choice, pp_setting_choices(ui.set, g_choice_id), ROWS, choice_name);
	draw_footer(pp_tr(CHOICE_HINTS));
}

/* ---- The theme in force, and the systems page drawn from its pack (carousel.h) ---- */

/* A community theme just chosen in Settings (themes_dir.h), while its build is checked and, where missing or older than
 * its source, made: the theme drawn before it, which the screens keep until the chosen theme's build is in (it then
 * takes over, as a theme change does) or refused (then Hangar - List's look while it stays chosen). "" otherwise. */
static char g_keep[PP_THEME_ID_MAX + 4];
/* The chosen community theme's build compared with its source: once, the first time the menu is idle after the start
 * (pp_ui_themes_idle), and again once idle after a job a game's launch ended (pp_ui_themes_stop). */
static int g_tdir_idle_done;
/* The boxes of a theme chosen in Settings (theme_chosen, theme_boxes_poll): "Preparing theme" while the converter
 * builds it, until B (g_prep_want; g_prep_drawn the percent drawn); then, once its values are read, its artwork message
 * (g_uses_want: its id, "" none; g_uses_kind the THM_USES_* shown). */
static int g_prep_want, g_prep_drawn;
static char g_uses_want[PP_THEME_ID_MAX + 1];
static int g_uses_kind;

/* The theme the screens are drawn in: the saved one (Hangar - List when it is absent, settings.h pp_theme_shown; a
 * community theme refused this run too; the theme kept while a chosen community theme is prepared: g_keep); on the
 * TV Hangar's, List where chosen, else Grid: themes have no pack at the TV's size (pp_ui_resized), so every screen
 * there is Hangar's, with Background, Accent colour and Font where they are not Theme (pp_ui_body_font). */
static const char *theme_id(void)
{
	if (!ui.set) return PP_THEME_HANGAR_LIST;
	const char *id = pp_theme_shown(ui.set);
	if (!pp_theme_is_builtin(id)) {
		if (g_keep[0]) id = pp_theme_absent(g_keep) ? PP_THEME_HANGAR_LIST : g_keep;
		else if (pp_tdir_refused(id)) id = PP_THEME_HANGAR_LIST;
	}
	if (g_on_tv) return strcmp(id, PP_THEME_HANGAR_LIST) ? PP_THEME_HANGAR_GRID : PP_THEME_HANGAR_LIST;
	return id;
}

/* The title bar's text in a theme's font and case (chrome_sync): font NULL while it is not in (or the theme has none),
 * upper the theme's capitals; cased, the title in them. */
static struct { const struct pp_aafont *font; int upper; char cased[320]; } g_title;

/* The folder of the theme in force when it has a pack (a theme other than Hangar), else NULL. */
static const char *pack_dir(void)
{
	const char *id = theme_id();
	return pp_theme_is_hangar(id) ? NULL : pp_theme_dir(id);
}

/* The pack's state for a folder (NULL: none): CR_CLOSED when another folder (or none) is open. */
static int pack_state_of(const char *dir)
{
	if (!dir || strcmp(cr_dir(), dir)) return CR_CLOSED;
	return cr_state();
}
static int pack_state(void) { return pack_state_of(pack_dir()); }

int pp_ui_body_font(void)
{
	if (!ui.set) return PP_FONT_UBUNTU;
	if (g_on_tv && ui.set->font == PP_SET_THEME) return PP_FONT_UBUNTU; /* Hangar's own font */
	if (g_keep[0] && ui.set->font == PP_SET_THEME) /* the theme kept meanwhile: its body font */
		return pack_dir() && pack_state() == CR_READY ? cr_values()->v[THM_FONT_BODY] : PP_FONT_UBUNTU;
	return pp_settings_body_font(ui.set);
}

/* The home view in force (themev2.h enum thm_home_view): Hangar's list or grid; a theme's from its pack's values once
 * read (a refused pack: the list, Hangar - List's look); HV_COUNT while they are not read yet. */
static int home_view(void)
{
	const char *id = theme_id();
	if (pp_theme_is_hangar(id)) return strcmp(id, PP_THEME_HANGAR_GRID) ? HV_LIST : HV_GRID;
	switch (pack_state()) {
	case CR_READY: return cr_values()->v[THM_VIEW_HOME];
	case CR_REFUSED: return HV_LIST;
	default: return HV_COUNT;
	}
}

/* The home view is the pack's own drawing (artwork or row), or may be (its values not read yet). */
static int carousel_home(void)
{
	const int v = home_view();
	return v == HV_ARTWORK || v == HV_ROW || v == HV_COUNT;
}

/* The pack of the theme in force, read only when that theme is chosen (another one open is let go: cr_open).
 * instant: opened with the settings at boot, so the first screen's pictures show without a fade. */
static void theme_open(int instant)
{
	const char *dir = pack_dir();
	if (dir) cr_open(dir, pp_worker_wake_ui, instant);
}

/* The start: the first frame is black, and so is every frame until the settings are in, for
 * START_BLACK_MS at most; then each theme's own start: Hangar its "Reading the card..." until the systems are
 * known, Art Book Next its background and bars (art_waiting). A card that cannot be mounted, a dialog or
 * Settings end it at once. */
#define START_BLACK_MS 300
static int start_black(void)
{
	return !ui.theme_known && atomic_load(&pp_startup.card) != CARD_MOUNT_FAILED && ui.depth == 0 && !ui.settings_open &&
	       ui.overlay == OV_NONE && !ui.launching[0] && pp_now_ms() < ui.first_ms + START_BLACK_MS;
}

/* A theme with a pack chosen, its home view the pack's own (or its values not read yet), the systems not known yet:
 * its background with the clock and status bars, in place of Hangar's "Reading the card...". */
static int art_waiting(void)
{
	if (!ui.theme_known || !pack_dir() || ui.focus || pp_ui_picker_on()) return 0;
	if (ui.depth != 0 || ui.settings_open || ui.launching[0] || ui.overlay == OV_POWERING || over_menu()) return 0;
	if (atomic_load(&pp_startup.card) == CARD_MOUNT_FAILED || pp_ui_systems_known()) return 0;
	return carousel_home();
}

/* The carousel screen is up: a theme whose home view is the pack's own (artwork or row; or its values not read yet),
 * the systems page shown, its systems known and some to show. Reading the card, no games and a card that cannot be
 * read keep the Hangar screens' messages, so the first frame and everything before the systems are known are as with
 * any theme. A refused pack: Hangar - List's screen for the rest of the run. */
static int art_view(void)
{
	if (!pack_dir() || ui.focus || pp_ui_picker_on()) return 0;
	if (ui.depth != 0 || ui.settings_open || ui.launching[0] || ui.overlay == OV_POWERING || over_menu()) return 0;
	if (atomic_load(&pp_startup.card) == CARD_MOUNT_FAILED) return 0;
	if (!pp_ui_systems_known() || pp_startup.n_systems <= 0) return 0;
	theme_open(0);
	return carousel_home();
}

/* A move of the carousel: started at t0 from `from`, start steps right of rest (carousel.h cr_move). */
static struct { int active, from; float start; uint64_t t0; int moves; } g_abm;
static uint64_t g_ab_shown_ms; /* when the screen was first drawn, for the test log's lines */
static int g_ab_logged_theme, g_ab_logged_screen, g_ab_logged_all;

/* How far the move is, 0..1. Host tests: PP_ABN_FREEZE holds every move at that point (screenshots). */
static float ab_t(void)
{
#ifdef PP_HOST
	const char *freeze = getenv("PP_ABN_FREEZE");
	if (freeze) return (float)atof(freeze);
#endif
	int ms = cr_move_ms();
	return ms > 0 ? (float)(pp_now_ms() - g_abm.t0) / (float)ms : 1.0f;
}

/* Left/Right (L1/R1 the same): one system, round the ends, held or not (a carousel has no end). A key
 * during a move goes on from where the carousel is, so a held key slides on without a jump, at most the
 * theme's pile of steps behind. */
static void artbook_move(int dir)
{
	int n = view_count();
	if (n < 2) return;
	float left = 0, pile = (float)cr_move_pile();
	if (g_abm.active) {
		float t = ab_t();
		if (t < 1) left = g_abm.start * (1 - cr_ease(t));
	}
	g_abm.from = ui.sys_sel;
	ui.sys_sel = ((ui.sys_sel + dir) % n + n) % n;
	g_abm.start = left + (float)dir;
	if (g_abm.start > pile) g_abm.start = pile;
	if (g_abm.start < -pile) g_abm.start = -pile;
	g_abm.t0 = pp_now_ms();
	g_abm.active = cr_move_ms() > 0;
	g_abm.moves++;
}

int pp_ui_animating(void)
{
	if (pp_sw_exit_running() || pp_sw_box_running()) return 1;
	if (pp_sw_active()) { /* Recent games: its slide */
		g_abm.active = 0;
		return pp_sw_animating();
	}
	if (shelf_on() && oz_open_animating() >= 0) return oz_open_animating();
	if (oz_close_animating() >= 0) return oz_close_animating();
	if (shelf_on()) return shelf_animating();
	if (!art_view()) { /* another screen: a move left behind stops (a system opened, Settings, a game) */
		g_abm.active = 0;
		return 0;
	}
	return g_abm.active || cr_fading();
}
int pp_ui_anim_moves(void) { int n = g_abm.moves; g_abm.moves = 0; return n; }

static int chrome_items_wanted(void);
static const uint32_t *screen_system_background(int *waiting);
int pp_ui_theme_settled(void)
{
	if (g_pick.on && !g_pick.settings) /* the first start's picker: a theme's first screen in while it is selected (picker_preload) */
		return g_on_tv || pp_theme_is_hangar(g_pick.id[g_pick.sel]) ||
		       pack_state_of(pp_theme_dir(g_pick.id[g_pick.sel])) == CR_REFUSED || g_pick.ready;
	if (ui.set && pp_tdir_preparing(ui.set->theme)) return 0; /* a community theme's build checked or made */
	if (g_uses_want[0]) return 0; /* a theme chosen in Settings: whether it shows its artwork message (theme_boxes_poll) */
	/* A theme with a pack just chosen in Settings: its pack opens at the next frame (roles_in_force); opened here so
	 * that its values are waited for, whether or not a frame came between the key and this wait. */
	if (ui.theme_known && ui.set && !ui.launching[0] && pack_dir() && pack_state() == CR_CLOSED) {
		theme_open(0);
		return 0;
	}
	if (pack_state() == CR_LOADING) return 0;
	if (pack_state() == CR_READY && ui.theme_known && chrome_items_wanted()) { /* the chrome's picture and title font in */
		cr_chrome_request();
		if (!cr_chrome_ready()) return 0;
	}
	if (pack_state() == CR_READY && ui.theme_known && ui.set && !ui.launching[0]) { /* per-system backgrounds in and drawn */
		int waiting;
		screen_system_background(&waiting);
		if (waiting || !cr_bg_settled(art_view())) return 0;
	}
	if (!art_view()) return 1;
	for (int i = 0; i < pp_startup.n_systems; i++) { /* every count is known: a draw asks for it once the folder is read */
		struct pp_dir *d = pp_startup.systems[i];
		if (atomic_load(&d->state) == DIR_READY && atomic_load(&d->games) == GAMES_UNKNOWN) return 0;
	}
	return g_ab_logged_all && cr_shown() && !pp_ui_animating() && home_labels_settled(); /* up, so a fade-in has begun */
}

/* Settings > Hotkeys: the changed hotkeys (bit hk) to RetroArch's saved settings, and those in ppsspp to standalone
 * PPSSPP's controls when the image has it; on a failure the files' values again and "Card not ready". */
static void hk_store_to(unsigned changed, unsigned ppsspp)
{
	if (!changed && !ppsspp) return;
	if (!changed || pp_hk_store(&ui.hk, &ui.hk_pad, changed) == 0) {
		if (changed) atomic_store(&pp_startup.ra_saved, 1); /* the next launch reads the saved file (ra_config.h) */
		if (!pp_psp_sa_available() || pp_hk_ppsspp_store(&ui.hk, ppsspp, pp_psp_sa_right_stick()) == 0) return;
	}
	pp_ui_banner(T("Card not ready"));
	hk_load();
}
static void hk_store(unsigned changed) { hk_store_to(changed, changed); }

/* The games' folders can be opened: not while the games card changes. */
static int games_ready(void)
{
	return atomic_load(&pp_startup.systems_ready) && atomic_load(&pp_startup.games_ready) &&
	       atomic_load(&pp_startup.card) == CARD_READY;
}

/* Whether hk can be changed here: not when retroarch-append.cfg sets it (it wins), nor without the card. */
static int hk_changeable(int hk)
{
	if (ui.hk.locked & 1u << hk) {
		pp_ui_banner(T("Set in retroarch-append.cfg"));
		return 0;
	}
	if (atomic_load(&pp_startup.card) != CARD_READY) {
		pp_ui_banner(T("Card not ready"));
		return 0;
	}
	return 1;
}

/* A key on a Hotkeys row: A changes it (OV_HK_CAPTURE), X clears an action's, A on Reset to defaults asks. */
static void hk_key(int kind, enum pp_btn b)
{
	if (kind == ROW_HK_RESET) {
		if (b == B_A) ui.overlay = OV_HK_RESET;
		return;
	}
	int hk = kind - ROW_HK(0);
	if (b == B_A && hk_changeable(hk)) {
		ui.hk_row = hk;
		ui.overlay = OV_HK_CAPTURE;
	} else if (b == B_X && hk != PP_HK_HOTKEY && ui.hk.value[hk] != PP_HK_NOT_SET && hk_changeable(hk)) {
		ui.hk.value[hk] = PP_HK_NOT_SET;
		hk_store(1u << hk);
	}
}

/* OV_HK_CAPTURE: B cancels; a button of the device's gamepad (one RetroArch has a number for) is the hotkey's. The
 * hotkey button can't be an action's too; a button another hotkey has asks (OV_HK_CONFLICT). Power and the volume
 * keys are not RetroArch's: Power closes it and acts as anywhere, the volume keys never get here (main.c). */
static int hk_capture_key(enum pp_btn b)
{
	if (b == B_POWER) {
		ui.overlay = OV_NONE;
		return 0;
	}
	if (b == B_B) {
		ui.overlay = OV_NONE;
		return 1;
	}
	if ((int)b <= BTN_NONE_ || (int)b >= PP_BTN_ALL || ui.hk_pad.num[b] < 0) return 1;
	int hk = ui.hk_row;
	ui.overlay = OV_NONE;
	if (hk != PP_HK_HOTKEY && (int)b == ui.hk.value[PP_HK_HOTKEY]) {
		char text[96];
		snprintf(text, sizeof text, T("%s is the hotkey button"), pp_hk_value_name(b));
		pp_ui_banner(text);
		return 1;
	}
	if (ui.hk.value[hk] == (int)b) return 1;
	int other = pp_hk_user(&ui.hk, b, hk);
	if (other >= 0) {
		if (!hk_changeable(other)) return 1;
		ui.hk_btn = b;
		ui.hk_other = other;
		ui.overlay = OV_HK_CONFLICT;
		return 1;
	}
	ui.hk.value[hk] = b;
	hk_store(1u << hk);
	return 1;
}

/* OV_HK_CONFLICT: A swaps (the other hotkey takes this one's old button, or none), B leaves both. OV_HK_RESET: A puts
 * every hotkey that can change back to the root's, and the search's button to its default. 1 when that one changed. */
static int hk_dialog_key(enum pp_btn b)
{
	if (b != B_A) {
		if (b == B_B) ui.overlay = OV_NONE;
		return 0;
	}
	if (ui.overlay == OV_HK_CONFLICT) {
		int old = ui.hk.value[ui.hk_row];
		ui.hk.value[ui.hk_other] = old >= 0 ? old : PP_HK_NOT_SET;
		ui.hk.value[ui.hk_row] = ui.hk_btn;
		ui.overlay = OV_NONE;
		hk_store(1u << ui.hk_row | 1u << ui.hk_other);
		return 0;
	}
	/* PPSSPP's file gets every action that can change, whatever it held. */
	unsigned changed = 0, all = 0;
	for (int k = 0; k < PP_HK_COUNT; k++) {
		if (ui.hk.locked & 1u << k) continue;
		all |= 1u << k;
		if (ui.hk.value[k] != ui.hk.dflt[k]) {
			ui.hk.value[k] = ui.hk.dflt[k];
			changed |= 1u << k;
		}
	}
	ui.overlay = OV_NONE;
	if (atomic_load(&pp_startup.card) != CARD_READY) pp_ui_banner(T("Card not ready"));
	else hk_store_to(changed, all & ~(1u << PP_HK_HOTKEY));
	const int search = ui.set->search_button != SEARCH_X;
	ui.set->search_button = SEARCH_X;
	return search;
}

/* A theme chosen in Settings (the theme drawn before it: before). A community theme's build is checked and, where
 * needed, made for this screen (themes_dir.h), the theme drawn before it kept meanwhile (g_keep); on the TV, which
 * draws Hangar, that waits for the panel and the menu's next idle time. Any other theme: a community theme's job under
 * way is not wanted any more. */
static void theme_chosen(const char *before)
{
	const char *id = ui.set->theme;
	g_keep[0] = 0;
	g_prep_want = 0;
	snprintf(g_uses_want, sizeof g_uses_want, "%s", pp_theme_is_hangar(id) || pp_theme_absent(id) || g_on_tv ? "" : id);
	if (pp_theme_is_builtin(id) || pp_theme_absent(id)) {
		pp_tdir_stop();
		return;
	}
	g_tdir_idle_done = !g_on_tv;
	if (g_on_tv) return;
	if (strcmp(before, id)) snprintf(g_keep, sizeof g_keep, "%s", before);
	g_prep_want = 1;
	pp_tdir_prepare(id, pp_screen.w, pp_screen.h, pp_worker_wake_ui);
}

/* A chosen theme's boxes, in Settings: B hides "Preparing theme" (the build goes on, the Theme row's hint says so);
 * A or B closes the artwork message; Left and Right close either and go on to the Theme row, so its values can be gone
 * through as before. Other keys do nothing. 1: the key goes on. */
static int theme_box_key(enum pp_btn b)
{
	const int row = (b == B_LEFT || b == B_RIGHT) && ui.settings_open && row_kind(SET_SEL) == SET_THEME;
	if (ui.overlay == OV_THEME_PREP && b == B_B) g_prep_want = 0;
	else if (!row && (ui.overlay != OV_THEME_USES || (b != B_A && b != B_B))) return 0;
	ui.overlay = OV_NONE;
#ifdef PP_HOST
	pp_log_event("theme_box_host", "box=none key=%s", b == B_A ? "a" : b == B_B ? "b" : b == B_LEFT ? "left" : "right");
#endif
	return row;
}

static enum pp_action theme_take(const char *id, enum pp_setting_id *changed)
{
	char before[sizeof g_keep];
	if (!strcmp(id, pp_theme_shown(ui.set))) return ACT_NONE;
	snprintf(before, sizeof before, "%s", theme_id());
	pp_settings_set_theme(ui.set, id);
	theme_chosen(before);
	*changed = SET_THEME;
	return ACT_SETTING;
}

static enum pp_action settings_key(enum pp_btn b, enum pp_setting_id *changed)
{
	int dir = 0, rows = set_rows();
	if (g_choice.on) return choice_key(b, changed);
	if (pp_wsc_active()) { /* the Wi-Fi screen has every key but Power and F+Start */
		pp_wsc_key(b, ui.repeating, pp_now_ms());
		return ACT_NONE;
	}
	if (pp_bsc_active()) { /* the Bluetooth screen, the same */
		if (pp_bsc_key(b, ui.repeating, pp_now_ms())) pp_bt_row_poll(pp_now_ms(), 1); /* back on the row: its value now */
		return ACT_NONE;
	}
	if (pp_fsc_active()) { /* Files, the same */
		pp_fsc_key(b, ui.repeating, pp_now_ms());
		return ACT_NONE;
	}
	if (pp_xsc_active()) { /* File transfer, the same; A there may hand over to the Wi-Fi screen */
		if (pp_xsc_key(b, ui.repeating, pp_now_ms()) == XSC_OPEN_WIFI) pp_wsc_open(pp_now_ms());
		return ACT_NONE;
	}
	if (pp_nsc_active()) { /* Tailscale and Syncthing, the same; back on the row: its value now */
		int r = pp_nsc_key(b, ui.repeating, pp_now_ms());
		if (r == NSC_OPEN_WIFI) pp_wsc_open(pp_now_ms());
		if (r != NSC_KEEP) pp_nsc_row_poll(pp_now_ms(), 1);
		return ACT_NONE;
	}
	if (pp_ssc_active()) { /* the Scraper screen, the same; Start or Sign in without Wi-Fi hands over to the Wi-Fi screen */
		if (pp_ssc_key(b, ui.repeating, pp_now_ms()) == SSC_OPEN_WIFI) pp_wsc_open(pp_now_ms());
		return ACT_NONE;
	}
	if (pp_rsc_active()) { /* the RomM screen, the same */
		if (pp_rsc_key(b, ui.repeating, pp_now_ms()) == RSC_OPEN_WIFI) pp_wsc_open(pp_now_ms());
		return ACT_NONE;
	}
	if (pp_csc_active()) { /* the RetroAchievements screen, the same; its fields without Wi-Fi hand over to the Wi-Fi screen */
		if (pp_csc_key(b, ui.repeating, pp_now_ms()) == CSC_OPEN_WIFI) pp_wsc_open(pp_now_ms());
		return ACT_NONE;
	}
	if (pp_p8s_active()) return pp_p8s_key(b, ui.repeating) == P8S_INSTALL ? ACT_P8_INSTALL : ACT_NONE;
	if (pp_usc_active()) { /* Update: every key but Power and F+Start; none while it installs */
		pp_usc_key(b, &ui.bat, pp_now_ms());
		return ACT_NONE;
	}
	if (ui.about_open) { /* About: B back to Settings, on its row */
		if (b == B_B) ui.about_open = 0;
		return ACT_NONE;
	}
	if (pp_itest_active()) return ACT_NONE; /* Input test: main.c gives it its keys (input_test.h) */
	switch (b) {
	case B_UP: SET_SEL = SET_SEL == 0 ? (ui.repeating ? 0 : rows - 1) : SET_SEL - 1; break;
	case B_DOWN: SET_SEL = SET_SEL == rows - 1 ? (ui.repeating ? rows - 1 : 0) : SET_SEL + 1; break;
	case B_L1: case B_R1: { /* the next tab, round from the last to the first (not while held); none from a submenu */
		if (ui.set_tab >= TAB_COUNT) return ACT_NONE;
		int t = tab_step(ui.set_tab, b == B_L1 ? -1 : 1, !ui.repeating);
		if (t != ui.set_tab) {
			ui.set_tab = t;
			if (t == TAB_HOTKEYS) hk_load(); /* changed in RetroArch's menu since: shown now */
			if (!tab_shown(ui.set_tab)) ui.set_tab = TAB_GENERAL; /* its root file gone (never on an image) */
#ifdef PP_HOST
			log_tab();
#endif
		}
		return ACT_NONE;
	}
	case B_LEFT: dir = -1; break;
	case B_RIGHT: case B_A: dir = 1; break;
	case B_B: case B_START:
		if (ui.set_tab >= TAB_COUNT) { /* a submenu: back to General, on its row */
			ui.set_tab = TAB_GENERAL;
			return ACT_NONE;
		}
		ui.settings_open = 0;
		focus_apply(); /* a change of Single system mode applies on closing */
		break;
	default: break;
	}
	if (SET_SEL < SET_TOP) SET_TOP = SET_SEL;
	if (SET_SEL >= SET_TOP + SET_VISIBLE) SET_TOP = SET_SEL - SET_VISIBLE + 1;
	int kind = row_kind(SET_SEL);
	if (kind >= ROW_HK(0) && kind <= ROW_HK_RESET) {
		hk_key(kind, b);
		return ACT_NONE;
	}
	if (row_page(kind)) { /* a submenu: on its first row */
		if (b == B_A) {
			ui.set_tab = row_page(kind);
			SET_SEL = SET_TOP = 0;
		}
		return ACT_NONE;
	}
	if (kind == ROW_WIFI) {
		if (b == B_A) pp_wsc_open(pp_now_ms());
		return ACT_NONE;
	}
	if (kind == ROW_BT) {
		if (b == B_A) pp_bsc_open(pp_now_ms());
		return ACT_NONE;
	}
	if (kind == ROW_TAILSCALE || kind == ROW_SYNCTHING) {
		if (b == B_A) pp_nsc_open(kind == ROW_TAILSCALE ? PP_NET_TAILSCALE : PP_NET_SYNCTHING, pp_now_ms());
		return ACT_NONE;
	}
	if (kind == ROW_FILES) {
		if (b != B_A) return ACT_NONE;
		if (!games_ready())
			pp_ui_banner(T("Card not ready"));
		else
			pp_fsc_open(pp_now_ms(), ui.set);
		return ACT_NONE;
	}
	if (kind == ROW_XFER) {
		if (b != B_A) return ACT_NONE;
		if (!games_ready())
			pp_ui_banner(T("Card not ready"));
		else
			pp_xsc_open(pp_now_ms());
		return ACT_NONE;
	}
	if (kind == ROW_INPUT_TEST) {
		if (b == B_A) pp_itest_open(pp_now_ms());
		return ACT_NONE;
	}
	if (kind == ROW_SCRAPER) {
		if (b != B_A) return ACT_NONE;
		if (!games_ready())
			pp_ui_banner(T("Card not ready"));
		else
			pp_ssc_open(pp_now_ms());
		return ACT_NONE;
	}
	if (kind == ROW_ROMM) {
		if (b != B_A) return ACT_NONE;
		if (!games_ready())
			pp_ui_banner(T("Card not ready"));
		else
			pp_rsc_open(pp_now_ms());
		return ACT_NONE;
	}
	if (kind == ROW_CHEEVOS) {
		if (b != B_A) return ACT_NONE;
		if (!atomic_load(&pp_startup.systems_ready) || atomic_load(&pp_startup.card) != CARD_READY)
			pp_ui_banner(T("Card not ready"));
		else
			pp_csc_open(pp_now_ms());
		return ACT_NONE;
	}
	if (kind == ROW_PORTMASTER) {
		if (b != B_A) return ACT_NONE;
		if (ui.wifi.valid && !ui.wifi.connected) {
			pp_ui_banner(pp_portmaster_install_text(2));
			return ACT_NONE;
		}
		return ACT_PM_INSTALL;
	}
	if (kind == ROW_PICO8) {
		if (b != B_A) return ACT_NONE;
		if (!games_ready())
			pp_ui_banner(T("Card not ready"));
		else
			pp_p8s_open();
		return ACT_NONE;
	}
	if (kind == ROW_UPDATE) {
		if (b == B_A) pp_usc_open(pp_now_ms(), ui.set && ui.set->update_channel == PP_UPDATE_BETA);
		return ACT_NONE;
	}
	if (kind == ROW_ABOUT) {
		if (b == B_A) {
			read_memory(ui.memory_info, sizeof ui.memory_info);
			pp_update_release_version(ui.release_version, sizeof ui.release_version); /* none: no Version row */
			ui.about_open = 1;
		}
		return ACT_NONE;
	}
	if (kind == ROW_TIME_AUTO) {
		if (dir && ui.time_auto >= 0 && pp_time_auto_set(!ui.time_auto) == 0) ui.time_auto = !ui.time_auto;
		return ACT_NONE;
	}
	if (kind == ROW_SSH) {
		if (dir && ui.ssh >= 0 && pp_ssh_set(!ui.ssh) == 0) ui.ssh = !ui.ssh;
		return ACT_NONE;
	}
	if (kind == ROW_CARD) return !dir || ui.repeating || ui.card_to >= 0 ? ACT_NONE : pp_gc_in_use() ? ACT_CARD_OFF : ACT_CARD_ON;
	if (kind >= SET_COUNT) { /* the RetroArch rows: A only */
		if (b != B_A) return ACT_NONE;
		if (kind == ROW_RA_MENU) return ACT_RA_MENU;
		ui.overlay = OV_RA_RESET;
		return ACT_NONE;
	}
	if (b == B_A && row_choices(kind)) {
		if (kind != SET_THEME || !picker_open(1)) choice_open((enum pp_setting_id)kind); /* no previews for this screen: the names alone */
		return ACT_NONE;
	}
	if (dir && kind == SET_THEME) {
		const int n = pp_theme_count();
		return theme_take(pp_theme_at((pp_setting_choice(ui.set, SET_THEME) + dir + n) % n), changed);
	}
	if (dir && pp_setting_step(ui.set, (enum pp_setting_id)kind, dir)) {
		*changed = (enum pp_setting_id)kind;
		return ACT_SETTING;
	}
	return ACT_NONE;
}

/* Item i of list d into *out, for a launch. 0, or -1 when its path does not fit. */
static int item_req(const struct pp_dir *d, int i, struct pp_launch_req *out)
{
	const struct pp_item *it = &d->list.items[i];
	const int n = snprintf(out->rom, sizeof out->rom, "%s/%s", pp_dir_of(d, (size_t)i), d->list.pool + it->off);
	if (n <= 0 || (size_t)n >= sizeof out->rom) return -1;
	out->sys = d->sys;
	snprintf(out->title, sizeof out->title, "%.*s", (int)it->shown, d->list.pool + it->name);
	return 0;
}

/* The lists the search finds in, before each of its keys and frames: every system's, and the folders in them read so
 * far. Those not read yet are asked for, as when they are opened, FIND_FOLDERS of them at most. */
#define FIND_FOLDERS 256
static void find_sync(void)
{
	static struct pp_dir *dirs[PP_MAX_SYSTEMS + FIND_FOLDERS];
	int n = 0;
	if (!pp_fnd_active() || !atomic_load(&pp_startup.systems_queued)) return;
	for (int i = 0; i < pp_startup.n_systems; i++) dirs[n++] = pp_startup.systems[i];
	const int systems = n;
	for (struct pp_dir *d = ui.known; d && n < systems + FIND_FOLDERS; d = d->next_known)
		for (int i = 0; i < systems; i++)
			if (dirs[i]->sys == d->sys) { dirs[n++] = d; break; }
	if (!pp_fnd_sync(dirs, n)) return;
	/* A list that was dropped, or pushed out of the worker's queue by the folders, is asked for again; the systems last, so
	 * that they are read first. */
	for (int k = n; k-- > 0;)
		if (atomic_load(&dirs[k]->state) == DIR_NEW) pp_worker_request(dirs[k]);
	for (int k = 0, room = systems + FIND_FOLDERS - n; k < n && room > 0; k++) {
		const struct pp_dir *d = dirs[k];
		if (atomic_load(&d->state) != DIR_READY) continue;
		for (size_t i = 0; i < d->list.count && (d->list.items[i].is_dir || d->list.items[i].first) && room > 0; i++) {
			if (!d->list.items[i].is_dir) continue; /* PICO-8's Splore, before the folders (listing.h) */
			char path[4096];
			const int len = snprintf(path, sizeof path, "%s/%s", pp_dir_of(d, i), d->list.pool + d->list.items[i].off);
			struct pp_dir *in = len > 0 && (size_t)len < sizeof path ? find_or_new(path, d->sys) : NULL;
			if (!in || atomic_load(&in->state) != DIR_NEW) continue;
			pp_worker_request(in);
			room--;
		}
	}
}

/* The search's button on a home screen or a game list with games to find: 1 with the search open. */
static int find_open(enum pp_btn b)
{
	if (!find_button() || b != (ui.set->search_button == SEARCH_SELECT ? B_SELECT : B_X)) return 0;
	if (!pp_ui_systems_known() || pp_startup.n_systems <= 0 || !games_ready()) return 0;
	pp_fnd_open(ui.depth ? ui.stack[0]->sys : NULL);
	find_sync();
	pp_log_event("search_open", "from=%s", ui.depth ? ui.stack[0]->sys->key : "home");
	return 1;
}

static enum pp_action find_key(enum pp_btn b, struct pp_launch_req *out)
{
	struct pp_dir *d;
	int i;
	const enum pp_fnd_act a = pp_fnd_key(b, ui.repeating);
	if (a == FND_CLOSE) pp_fnd_close();
	if ((a != FND_PLAY && a != FND_FRESH) || pp_fnd_at(pp_fnd_sel(), &d, &i) || item_req(d, i, out)) return ACT_NONE;
	return a == FND_PLAY ? ACT_LAUNCH : ACT_LAUNCH_FRESH;
}

/* The game selected on Recent games into *out. 0, or -1 when there is none. */
static int switcher_req(struct pp_launch_req *out)
{
	static struct pp_recent_entry e;
	const struct pp_system *sys;
	if (pp_sw_selected(&e, &sys, out->title, sizeof out->title, NULL) != 0) return -1;
	snprintf(out->rom, sizeof out->rom, "%s", e.rom);
	out->sys = sys;
	return 0;
}

/* A key on Recent games over a paused game: nothing of the menu under it is reached, and closing it is main.c's. */
static enum pp_action game_view_key(enum pp_btn b, struct pp_launch_req *out)
{
	ui.banner[0] = 0;
	if (ui.overlay == OV_SW_LOSE) {
		if (b != B_A && b != B_B) return ACT_NONE;
		ui.overlay = OV_NONE;
		return b == B_A && switcher_req(out) == 0 ? ui.sw_ask : ACT_NONE;
	}
	const int on_game = pp_sw_on_game();
	const enum pp_sw_act a = pp_sw_key(b);
	if (a == SW_CLOSE || (a == SW_RESUME && on_game)) return ACT_SW_BACK;
	if (a != SW_RESUME && a != SW_RESTART) return ACT_NONE;
	const enum pp_action act = a == SW_RESUME ? ACT_SW_RESUME : ACT_SW_RESTART;
	if (ui.sw_lose) {
		ui.sw_ask = act;
		ui.overlay = OV_SW_LOSE;
		return ACT_NONE;
	}
	return switcher_req(out) == 0 ? act : ACT_NONE;
}

enum pp_action pp_ui_key(enum pp_btn b, int f_held, struct pp_launch_req *out, enum pp_setting_id *changed)
{
	screen_layout();
	focus_sync();
	card_row_sync();
	find_sync();
	if (b != B_VOLUP && b != B_VOLDOWN) oz_end("key"); /* a Shelf's opening zoom or its exit: the screen it goes to at once, then the key acts */
	if (pp_sw_in_game()) return game_view_key(b, out);
	if (ui.overlay == OV_POWERING || pp_usc_busy()) return ACT_NONE; /* an update installing: nothing but its screen */
	if (pp_gc_checking() && pp_ui_systems_known() && b != B_POWER && b != B_VOLUP && b != B_VOLDOWN && ui.overlay != OV_POWER)
		return ACT_NONE;
	if (ui.banner[0] && b != B_VOLUP && b != B_VOLDOWN) {
		ui.banner[0] = 0; /* any key clears it, and still acts */
	}
	if (ui.overlay == OV_POWER) {
		if (b == B_A || b == B_POWER) return ACT_POWEROFF;
		if (b == B_X) return ACT_REBOOT; /* PaperPlane's reboot request (main.c restart), every device */
		if (b == B_B) ui.overlay = OV_NONE;
		return ACT_NONE;
	}
	if (ui.overlay == OV_RA_RESET) {
		if (b == B_A) { ui.overlay = OV_NONE; return ACT_RA_RESET; }
		if (b == B_B) ui.overlay = OV_NONE;
		return ACT_NONE;
	}
	if (ui.overlay == OV_CARD && b != B_POWER) {
		if (b != B_A && b != B_B) return ACT_NONE;
		ui.overlay = OV_NONE;
		return b == B_A ? ACT_CARD_ON : ACT_CARD_OFF;
	}
	if (ui.overlay == OV_HK_CAPTURE && hk_capture_key(b)) return ACT_NONE;
	if (ui.overlay == OV_HK_CONFLICT || ui.overlay == OV_HK_RESET) {
		if (!hk_dialog_key(b)) return ACT_NONE;
		*changed = SET_SEARCH_BUTTON;
		return ACT_SETTING;
	}
	if ((ui.overlay == OV_THEME_PREP || ui.overlay == OV_THEME_USES) && !theme_box_key(b)) return ACT_NONE;
	if (pp_cap.text_menu && f_held && b == B_START) return ACT_TEXT_MENU; /* the device's fact (device_facts.h) */
	if (b == B_POWER) {
		if (ui.set->power_button == PWR_OFF_NOW) return ACT_POWEROFF;
		ui.overlay = OV_POWER;
		return ACT_NONE;
	}
	if (g_lpick.on) return langpick_key(b, changed);
	if (g_pick.on) return picker_key(b, changed);
	if (g_fpick.on) return focuspick_key(b, changed);
	if (pp_sw_active()) {
		enum pp_sw_act a = pp_sw_key(b);
		if (a == SW_CLOSE) {
			pp_sw_close();
			pp_log_event("switcher_close", "why=b");
		} else if (a == SW_RESUME || a == SW_RESTART) {
			if (switcher_req(out) == 0) return a == SW_RESUME ? ACT_SW_RESUME : ACT_SW_RESTART;
		}
		return ACT_NONE;
	}
	if (pp_fnd_active()) return find_key(b, out);
	if (ui.settings_open) return settings_key(b, changed);
	if (b == B_START) {
		open_settings();
		return ACT_NONE;
	}
	if (find_open(b)) return ACT_NONE;
	if (art_view()) { /* Art Book Next: a row of systems */
		int dir = b == B_LEFT || b == B_L1 ? -1 : b == B_RIGHT || b == B_R1 ? 1 : 0;
		if (dir) {
			artbook_move(dir);
			return ACT_NONE;
		}
		if (b == B_UP || b == B_DOWN || b == B_L2 || b == B_R2) return ACT_NONE;
	}
	shelf_return_end(); /* any key ends the return motion */
	if (shelf_on() && shelf_key(b)) return ACT_NONE;
	if (grid_view()) {
		int nav = -1, n = view_count();
		switch (b) {
		case B_UP: nav = NAV_UP; break;
		case B_DOWN: nav = NAV_DOWN; break;
		case B_LEFT: nav = NAV_LEFT; break;
		case B_RIGHT: nav = NAV_RIGHT; break;
		case B_L1: nav = NAV_PAGE_UP; break;
		case B_R1: nav = NAV_PAGE_DOWN; break;
		default: break;
		}
		if (nav >= 0) {
			if (n > 0) ui.sys_sel = pp_grid_step(ui.sys_sel, n, GRID_COLS, GRID_ROWS, (enum pp_nav)nav, !ui.repeating);
			return ACT_NONE;
		}
	}

	switch (b) {
	case B_UP: move_sel(-1, !ui.repeating); break;
	case B_DOWN: move_sel(1, !ui.repeating); break;
	case B_LEFT: if (!other_system(-1)) move_sel(-ROWS, 0); break;
	case B_RIGHT: if (!other_system(1)) move_sel(ROWS, 0); break;
	case B_L1: move_sel(-ROWS, 0); break;
	case B_R1: move_sel(ROWS, 0); break;
	case B_L2: jump_letter(-1); break;
	case B_R2: jump_letter(1); break;
	case B_B:
		if (ui.depth <= focus_floor()) break; /* the focused system's list: nothing above it */
		/* A system's Shelf back to the home's row: the exit (the Shelf as it is, first). */
		if (ui.depth == 1 && shelf_on() && ui.overlay == OV_NONE && !ui.launching[0] && home_view() == HV_ROW) oz_close_begin(ui.stack[0]);
		if (ui.depth > 0) ui.depth--;
		break;
	case B_A:
	case B_Y: {
		/* Y: only on a game in a list (a folder, the systems page, the Ports and native PICO-8 lists: nothing). */
		if (view_count() <= 0 || (b == B_Y && (ui.depth == 0 || no_states(ui.stack[ui.depth - 1]->sys))))
			break;
		int *sel, *top;
		view_cursor(&sel, &top);
		if (ui.depth == 0) {
			if (*sel >= pp_startup.n_systems) open_settings();
			else {
				if (b == B_A) oz_open_begin(pp_startup.systems[*sel]); /* the home as it is, before the folder opens */
				open_dir(pp_startup.systems[*sel]);
			}
			break;
		}
		struct pp_dir *d = ui.stack[ui.depth - 1];
		if (item_req(d, *sel, out)) break;
		if (!d->list.items[*sel].is_dir) return b == B_A ? ACT_LAUNCH : ACT_LAUNCH_FRESH;
		if (b == B_A) open_dir(find_or_new(out->rom, d->sys));
		break;
	}
	default:
		break;
	}
	return ACT_NONE;
}

int pp_ui_settings_known(void) { return ui.theme_known; }

int pp_ui_f_released(void)
{
	screen_layout();
	focus_sync();
	oz_end("key"); /* a Shelf's opening zoom or its exit: ended first, as by any key */
	if (pp_sw_active()) {
		pp_sw_close();
		pp_log_event("switcher_close", "why=f");
		return 1;
	}
	/* A home screen (the systems page in any theme) or a system's game list, nothing over it, the saved settings in.
	 * The screen under it stays as it is: closing shows it again, and a game started from it comes back to it. */
	if (!ui.theme_known || !ui.set || !ui.set->game_switcher || pp_ui_picker_on()) return 0;
	if (!atomic_load(&pp_startup.games_ready)) return 0;
	if (ui.settings_open || ui.overlay != OV_NONE || ui.launching[0] || ui.busy[0]) return 0;
	ui.banner[0] = 0;
	pp_sw_open(pp_games_root(), pp_worker_wake_ui, ui.focus ? 1u << (ui.focus - pp_systems) : PP_SW_ALL);
	return pp_sw_active();
}

/* ---- drawing ---- */

/* A lightning bolt, 6 x 9, drawn inside the battery while charging. */
static const char *const g_bolt[] = {
	"    ##", "   ## ", "  ##  ", " ##   ", "######", "   ## ", "  ##  ", " ##   ", "##    ",
};

/* The battery's inside, where it shows the bar it is on: the title bar's (chrome.h; the background under it where the
 * theme has no bars), or in the pack's home views (ab_icons) the panel role they set. */
static int g_icons_on_home;
static void bar_inside(int x, int y, int w, int h)
{
	if (g_icons_on_home) pp_fill(x, y, w, h, ROLE.panel);
	else pp_chrome_bar_inside(x, y, w, h);
}

/* 26 x 14 body and a 3 x 6 tip, at x, y. Returns the width used. */
static int draw_battery_icon(int x, int y)
{
	const struct pp_battery *b = &ui.bat;
	int plugged = pp_battery_plugged(b);
	pp_px frame = plugged ? ROLE.charging : b->percent <= LOW_PERCENT ? ROLE.battery_low : ROLE.status;
	pp_fill(x, y, 26, 14, frame);
	bar_inside(x + 2, y + 2, 22, 10);
	pp_fill(x + 26, y + 4, 3, 6, frame);
	int fill = b->percent * 20 / 100;
	if (b->percent > 0 && fill < 1) fill = 1;
	pp_fill(x + 3, y + 3, fill, 8, frame);
	if (b->status == BAT_CHARGING) {
		for (int r = 0; r < 9; r++) {
			for (int c = 0; c < 6; c++) {
				if (g_bolt[r][c] != '#') continue;
				int px = x + 10 + c;
				/* The bar's colour on the filled part, the bolt colour on the empty part: it shows on both. */
				if (px < x + 3 + fill) bar_inside(px, y + 2 + r, 1, 1);
				else pp_fill(px, y + 2 + r, 1, 1, ROLE.bolt);
			}
		}
	}
	return 29;
}

/* The same, each pixel s x s (the layout's status_scale, more than 1: step 3's title bar). Returns
 * the width used. */
static int draw_battery_scaled(int x, int y, int s)
{
	const struct pp_battery *b = &ui.bat;
#define BFILL(dx, dy, w, h, c) pp_fill(x + (dx) * s, y + (dy) * s, (w) * s, (h) * s, c)
	int plugged = pp_battery_plugged(b);
	pp_px frame = plugged ? ROLE.charging : b->percent <= LOW_PERCENT ? ROLE.battery_low : ROLE.status;
	BFILL(0, 0, 26, 14, frame);
	bar_inside(x + 2 * s, y + 2 * s, 22 * s, 10 * s);
	BFILL(26, 4, 3, 6, frame);
	int fill = b->percent * 20 / 100;
	if (b->percent > 0 && fill < 1) fill = 1;
	BFILL(3, 3, fill, 8, frame);
	if (b->status == BAT_CHARGING) {
		for (int r = 0; r < 9; r++) {
			for (int c = 0; c < 6; c++) {
				if (g_bolt[r][c] != '#') continue;
				int px = 10 + c;
				/* The bar's colour on the filled part, the bolt colour on the empty part: it shows on both. */
				if (px < 3 + fill) bar_inside(x + px * s, y + (2 + r) * s, s, s);
				else BFILL(px, 2 + r, 1, 1, ROLE.bolt);
			}
		}
	}
#undef BFILL
	return 29 * s;
}

/* The Wi-Fi fan, 17 x 14, original drawing: dim while on, solid when connected (wifi.h). */
static const char *const g_fan[] = {
	"    #########    ",
	"  ####     ####  ",
	" ##           ## ",
	"##             ##",
	"     #######     ",
	"   ####   ####   ",
	"  ##         ##  ",
	"                 ",
	"      #####      ",
	"     ##   ##     ",
	"                 ",
	"       ###       ",
	"       ###       ",
	"       ###       ",
};

static void draw_wifi_icon(enum pp_wifi_icon icon, int x, int y)
{
	pp_px c = icon == ICON_CONNECTED ? ROLE.status : ROLE.line;
	const int s = LAY.status_scale;
	for (int r = 0; r < (int)(sizeof g_fan / sizeof g_fan[0]); r++) {
		for (int i = 0; g_fan[r][i]; i++) {
			if (g_fan[r][i] == '#') pp_fill(x + i * s, y + r * s, s, s, c);
		}
	}
}

/* The Bluetooth rune, 9 x 14 (the fan's height and stroke), original drawing (no third-party art): the status bar's
 * icon (bt.h pp_bt_icon_for) in the Wi-Fi fan's dim colour while on, in the charging battery's green (ROLE.charging,
 * also the screens' "Connected") while a controller is connected. To the left of the Wi-Fi fan where both show. */
#define BT_ICON_W 9
static const char *const g_rune[] = {
	"   ###   ",
	"   ####  ",
	"#  ## ## ",
	"## ##  ##",
	" #### ## ",
	"  #####  ",
	"   ##    ",
	"   ##    ",
	"  #####  ",
	" #### ## ",
	"## ##  ##",
	"#  ## ## ",
	"   ####  ",
	"   ###   ",
};

static void draw_bt_icon(enum pp_bt_icon icon, int x, int y)
{
	pp_px c = icon == BT_ICON_CONNECTED ? ROLE.charging : ROLE.line;
	const int s = LAY.status_scale;
	for (int r = 0; r < (int)(sizeof g_rune / sizeof g_rune[0]); r++) {
		for (int i = 0; g_rune[r][i]; i++) {
			if (g_rune[r][i] == '#') pp_fill(x + i * s, y + r * s, s, s, c);
		}
	}
}

/* The scraper's icon, 13 x 14 (the fan's height), original drawing: an arrow down into a tray, in the status colour
 * while a run goes on outside its screen (scraper.h pp_scr_status). Left of the other icons. */
#define SCR_ICON_W 13
static const char *const g_scr_icon[] = {
	"     ###     ",
	"     ###     ",
	"     ###     ",
	"     ###     ",
	"  #########  ",
	"   #######   ",
	"    #####    ",
	"     ###     ",
	"      #      ",
	"             ",
	"##         ##",
	"##         ##",
	"#############",
	"#############",
};

static void draw_scr_icon(int x, int y)
{
	const int s = LAY.status_scale;
	for (int r = 0; r < (int)(sizeof g_scr_icon / sizeof g_scr_icon[0]); r++)
		for (int i = 0; g_scr_icon[r][i]; i++)
			if (g_scr_icon[r][i] == '#') pp_fill(x + i * s, y + r * s, s, s, ROLE.status);
}

/* The scraper's count for the status area ("14/150"), or RomM's downloads', into out: 1 while a run goes on and its
 * screen is not open. */
static int scr_shown(char *out, size_t cap)
{
	out[0] = 0;
	if (!pp_ssc_active() && pp_scr_status(pp_now_ms(), out, cap)) return 1;
	return !pp_rsc_active() && pp_romm_status(pp_now_ms(), out, cap);
}

/* What the status bar shows for Bluetooth: the Settings row's copy, or the Bluetooth screen's newer reading. */
static enum pp_bt_icon bt_icon(void) { return pp_bt_icon_for(bt_now()); }

/* The status bar's icons: Wi-Fi (when there is one), a gap, the battery; the title bar's own, at its scale. ink (the
 * row view's, carousel.h): the icons in its colours, the battery's inside left as the background (low and charging
 * keep their colours). */
static void ab_icons(int x, int y, const struct cr_ink *ink)
{
	const int s = LAY.status_scale;
	const struct pp_roles keep = pp_role;
	if (ink) {
		pp_role.status = ink->fg;
		pp_role.line = ink->dim;
		pp_role.panel = ink->paper;
		pp_role.bolt = ink->fg;
	}
	g_icons_on_home = 1;
	char sc[24];
	if (scr_shown(sc, sizeof sc)) { /* the scraper first, the same gap */
		draw_scr_icon(x, y);
		x += (SCR_ICON_W + 6) * s;
	}
	if (bt_icon() != BT_ICON_NONE) { /* Bluetooth first, the same gap */
		draw_bt_icon(bt_icon(), x, y);
		x += (BT_ICON_W + 6) * s;
	}
	if (pp_wifi_icon_for(wifi_now()) != ICON_NONE) {
		draw_wifi_icon(pp_wifi_icon_for(wifi_now()), x, y);
		x += 23 * s;
	}
	if (ui.bat.valid) {
		if (s > 1) draw_battery_scaled(x, y, s);
		else draw_battery_icon(x, y);
	}
	g_icons_on_home = 0;
	pp_role = keep;
}

/* What a footer shows: with Show menu controls Off, the line up to its first button (nothing, where the line starts with
 * one), but whole on the screens that keep theirs (hints_kept). */
static const char *footer_hints(const char *hints)
{
	static char shown[96];
	size_t n = 0;
	if (!ui.set || ui.set->menu_controls || hints_kept()) return hints;
	for (const char *p = hints; *p && !pp_hints_word_is_button(p, strcspn(p, " "), 1); p += strspn(p, " ")) {
		const char *gap = strstr(p, "  ");
		p = gap ? gap : p + strlen(p);
		n = (size_t)(p - hints);
	}
	snprintf(shown, sizeof shown, "%.*s", (int)n, hints);
	return shown;
}

/* The clock and status bars (and the help, when hints) as the carousel draws them. status: 24 bytes. */
static struct cr_chrome ab_chrome(char *status, const char *hints)
{
	const int s = LAY.status_scale;
	/* The status bar: a test boot's mark, the scraper's count, the battery's percentage, then the icons. */
	char sc[24];
	int scr = scr_shown(sc, sizeof sc);
	snprintf(status, 24, "%s%s", pp_testlog ? "TEST" : "", pp_testlog && (ui.bat.valid || sc[0]) ? "  " : "");
	if (sc[0]) snprintf(status + strlen(status), 24 - strlen(status), "%s%s", sc, ui.bat.valid ? "  " : "");
	if (ui.bat.valid) snprintf(status + strlen(status), 24 - strlen(status), "%d%%", ui.bat.percent);
	int icons_w = ui.bat.valid ? 29 * s : 0;
	if (scr) icons_w += (SCR_ICON_W + 6) * s;
	if (pp_wifi_icon_for(wifi_now()) != ICON_NONE) icons_w += 23 * s;
	if (bt_icon() != BT_ICON_NONE) icons_w += (BT_ICON_W + 6) * s;
	struct cr_chrome ch = {
		.hints = ui.banner[0] ? ui.banner : footer_hints(hints), .message = ui.banner[0] != 0,
		.clock = ui.osd[0] ? ui.osd : ui.clock, .clock_message = ui.osd[0] != 0,
		.status = status, .icons_w = icons_w, .icons_h = 14 * s, .icons = icons_w ? ab_icons : NULL,
	};
	return ch;
}

static void draw_center(const char *line1, const char *line2, const char *line3);

/* Art Book Next while the systems are read: the theme's background, the clock and the status (art_waiting). */
static void draw_artbook_waiting(void)
{
	char status[24];
	struct cr_chrome ch = ab_chrome(status, "");
	cr_text_size(ui.set && ui.set->text_size == 1);
	cr_draw(NULL, 0, 0, NULL, &ch);
	if (pp_gc_checking()) draw_center(T("Checking card..."), NULL, NULL);
}

/* Art Book Next at boot (worker.h pp_worker_art_in): the worker's background lists wait until the first screen
 * has its visible pictures in, or until nothing here waits for them (another view, no games, a refused file). */
static void art_hold_check(void)
{
	static int released;
	if (released || !ui.theme_known) return;
	int waiting = pack_dir() && pack_state() != CR_REFUSED && !cr_shown() && (art_waiting() || art_view());
	if (waiting) return;
	released = 1;
	pp_worker_art_in();
}

/* The carousel's entries: each system with a game, its count once known (the worker counts a listed folder's), then
 * Settings. Returns how many. */
static int artbook_items(struct cr_item *it, char counts[][24])
{
	int n = 0;
	for (int i = 0; i < pp_startup.n_systems && n < PP_MAX_SYSTEMS; i++, n++) {
		struct pp_dir *d = pp_startup.systems[i];
		it[n].title = pp_system_title(d->sys);
		it[n].key = d->sys->key;
		it[n].count = NULL;
		/* "1 game", "42 games": the games the list shows here and in the folders under it, not the
		 * folders. A folder in it: counted by the worker, shown when known. */
		int games = atomic_load(&d->games);
		if (atomic_load(&d->state) == DIR_READY && games == GAMES_UNKNOWN && !d->games_asked) pp_worker_count_games(d);
		if (atomic_load(&d->state) == DIR_READY && games >= 0) {
			snprintf(counts[n], sizeof counts[n], TN("%d game", "%d games", (unsigned long)games), games);
			it[n].count = counts[n];
		}
	}
	it[n].title = T("Settings");
	it[n].key = NULL; /* the theme's Settings entry */
	it[n].count = NULL;
	n++;
	return n;
}

static void home_labels(int n_items, int sel);
static int g_hl_draws; /* test boots: the home's draws since its first screen was up (home_labels_on's line) */
static void home_label_again(const struct pp_dir *d);

static void draw_artbook(void)
{
	if (!g_ab_shown_ms) g_ab_shown_ms = pp_now_ms();
	cr_text_size(ui.set && ui.set->text_size == 1);
	struct cr_item it[PP_MAX_SYSTEMS + 1];
	char counts[PP_MAX_SYSTEMS][24];
	int n = artbook_items(it, counts);
	if (ui.sys_sel >= n) ui.sys_sel = n - 1;
	if (ui.sys_sel < 0) ui.sys_sel = 0;
	/* Before the first screen is up the worker holds its lists (art_hold_check): the selected system's is
	 * asked for, so its count is there with it. */
	if (!cr_shown() && ui.sys_sel < pp_startup.n_systems) {
		struct pp_dir *d = pp_startup.systems[ui.sys_sel];
		int st = atomic_load(&d->state);
		if (st == DIR_NEW || st == DIR_QUEUED) pp_worker_request(d);
	}
	char status[24];
	const char *hints = find_hints(HOME_FIND_HINTS, START_HINTS);
	struct cr_chrome ch = ab_chrome(status, recent_hints(hints));
	ch.short_hints = hints;
	if (g_abm.active && ab_t() >= 1
#ifdef PP_HOST
	    && !getenv("PP_ABN_FREEZE")
#endif
	)
		g_abm.active = 0;
	struct cr_move mv = { g_abm.from, g_abm.start, ab_t() };
	const int was_shown = cr_shown();
	if (!oz_capturing()) home_labels(n, ui.sys_sel);
	cr_draw(it, n, ui.sys_sel, g_abm.active ? &mv : NULL, &ch);
	/* The carts' labels are asked for only once the first screen is up (home_labels_on): this draw may be the one that
	 * put it up and the last for a while (everything else already in), so they are asked for now, not at the next
	 * draw; the reads' ends draw the screen again. */
	if (!was_shown && cr_shown() && !oz_capturing()) home_labels(n, ui.sys_sel);
	if (cr_shown()) g_hl_draws++;
	if (oz_capturing()) { /* the opening zoom's or the exit's capture of the home: its selected icon */
		int cx = 0, cy = 0;
		const struct pp_img *icon = cr_selected_icon(it, n, ui.sys_sel, g_abm.active ? &mv : NULL, &cx, &cy);
		oz_captured(icon, cx, cy);
	}
	/* Test boots: the pack's values read, when this screen first had all it shows, and when every entry's
	 * pictures were in. */
	if (cr_state() == CR_READY && !g_ab_logged_theme) {
		g_ab_logged_theme = 1;
		if (pp_testlog) pp_log_event("theme_pack", "ok=1 open_read_us=%llu", (unsigned long long)cr_theme_us());
	}
	int all, screen = cr_ready(it, n, ui.sys_sel, &all);
	if (screen && !g_ab_logged_screen && cr_state() == CR_READY) {
		g_ab_logged_screen = 1;
		if (pp_testlog) pp_log_event("artbook_screen", "after_ms=%llu", (unsigned long long)(pp_now_ms() - g_ab_shown_ms));
	}
	if (all && !g_ab_logged_all && cr_state() == CR_READY) {
		g_ab_logged_all = 1;
		struct cr_stats st;
		cr_stats(&st);
		if (pp_testlog || st.missing)
			pp_log_event("artbook_load", "after_ms=%llu load_ms=%.1f items=%d bytes=%zu held=%zu entries=%d missing=%d",
			             (unsigned long long)(pp_now_ms() - g_ab_shown_ms), st.load_us / 1000.0, st.items, st.item_bytes,
			             st.held_bytes, n, st.missing);
	}
}

/* A refused pack: said once on a test boot; Hangar - List's look from then on (home_view, roles_in_force). */
static void theme_refused_log(void)
{
	static int said;
	if (said || cr_state() != CR_REFUSED) return;
	said = 1;
	if (pp_testlog) pp_log_event("theme_pack", "ok=0 why=\"%s\" open_read_us=%llu", cr_why(), (unsigned long long)cr_theme_us());
}

/* A test boot's mark in the title bar (pp_ui_draw): TEST in the body font, MARK_GAP px into a
 * room of MARK_PAD's columns before the clock: 16 px to the clock or the message, the rest before
 * it (8 px at step 1, 16 at step 2, 32 at step 3; the title already ends 8 px or more before the room). */
/* The title bar's percent and battery are drawn (0: the theme placed or hid its status on this screen), and what
 * draw_moved draws: the screen (items_screen; -1 none, or nothing placed on it) and the clock as it was before the
 * title bar's padding. */
static int g_title_status = 1, g_moved = -1, g_moved_clock_message;
static int g_title_left = INT_MAX; /* the leftmost item the theme placed in the title bar: the title ends before it */
static char g_moved_clock[64];

/* The scraper's count in the title bar: shown while the title keeps SCR_TITLE_MIN columns beside it and the status's
 * other columns (the percentage, the battery and the gaps: SCR_RIGHT_COLS at most). */
#define SCR_TITLE_MIN 12
#define SCR_RIGHT_COLS 10
#define MARK_TEXT "TEST"
#define MARK_PAD  "      "
#define MARK_GAP  ((int)(sizeof MARK_PAD - sizeof MARK_TEXT) * BODY_CW - 16)

static void draw_title_bar(const char *text, int logo)
{
	const struct pp_rect *t = &LAY.title;
	pp_chrome_bar(t->x, t->y, t->w, t->h);
	int rx = t->x + t->w - TEXT_X, ty = t->y + LAY.status_text_y;
	/* From the right: percent, battery (unless the theme moved or hid them: g_title_status), then the clock or a
	 * message. */
	if (ui.bat.valid && g_title_status) {
		char pct[8];
		snprintf(pct, sizeof pct, "%d%%", ui.bat.percent);
		rx -= (int)strlen(pct) * BODY_CW;
		pp_text(&pp_font_body, rx, ty, pct, ROLE.text_dim);
		rx -= BATT_GAP + BATT_W;
		if (LAY.status_scale > 1) draw_battery_scaled(rx, t->y + LAY.status_icon_y, LAY.status_scale);
		else draw_battery_icon(rx, t->y + LAY.status_icon_y);
		rx -= CLOCK_GAP;
	}
	const char *right = ui.osd[0] ? ui.osd : ui.clock;
	if (right[0]) {
		rx -= (int)pp_text_cols(right) * BODY_CW;
		pp_text(&pp_font_body, rx, ty, right, ui.osd[0] ? ROLE.warning : ROLE.text_dim);
	}
	if (rx > g_title_left) rx = g_title_left; /* the converter leaves the title at least layout_check's title_room */
	const int room = t->h - pp_chrome_title_line_h(LAY.accent_h);
	const char *shown = text;
	const struct pp_aafont *af = NULL;
	if (g_title.font || g_title.upper) { /* a theme's title: in its case, in its font where that has every character */
		shown = cr_case(TR_TITLE_BAR, text, g_title.cased, sizeof g_title.cased);
		if (g_title.font && pp_aa_covers(g_title.font, shown)) af = g_title.font;
	}
	int lx = t->x + TEXT_X;
	const int lv = pp_chrome_logo();
	if (logo && lv != THM_LOGO_OFF) {
		const int s = pp_logo_scale(af ? af->ascent + af->descent : pp_font_title.h, room), ly = t->y + (room - PP_LOGO_H * s) / 2;
		enum pp_logo_variant v = lv == THM_LOGO_LIGHT ? PP_LOGO_ON_LIGHT : PP_LOGO_ON_DARK;
		if (lv == THM_LOGO_ON) v = pp_logo_variant_for(pp_chrome_bar_colour(lx, ly, PP_LOGO_W * s, PP_LOGO_H * s));
		pp_logo_draw(lx, ly, s, v);
		lx += (PP_LOGO_W + LOGO_GAP) * s;
	}
	if (af) { /* centred in the bar above its title line, cut with "..." */
		const int hh = af->ascent + af->descent;
		pp_aa_text_fit(af, lx, t->y + (room - hh) / 2, rx - lx - 8, shown, ROLE.title_text, 256, 0);
		return;
	}
	text = shown;
	int max = (rx - lx - 8) / pp_font_title.w, title_y = t->y + LAY.title_text_y;
	const struct pp_font *tf = &pp_font_title;
	if (LAY.step != PP_STEP_1) {
		/* At steps 2 and 3, a title longer than its room in the step below's title font where it fits
		 * that, centred in the bar (layout.h pp_layout_line_font: provisional). */
		int cols = (int)pp_utf8_cols(text, strlen(text)), nmax = (rx - lx - 8) / smaller_title()->w;
		if (cols > max && (cols <= nmax || g_choice.on)) {
			tf = cols <= nmax ? smaller_title() : pp_layout_smaller(); /* a setting's name whole, over its choices */
			title_y += (pp_font_title.h - tf->h) / 2;
			max = (rx - lx - 8) / tf->w;
		}
	}
	pp_text_fit(tf, lx, title_y, max, text, strlen(text), ROLE.title_text);
}

static void draw_title(const char *text) { draw_title_bar(text, 0); }

/* The home's title: PaperPlane after the logo. */
static void draw_home_title(void) { draw_title_bar("PaperPlane", 1); }

static void draw_center(const char *line1, const char *line2, const char *line3)
{
	int y = LAY.msg_y;
	const char *lines[3] = { line1, line2, line3 };
	for (int i = 0; i < 3; i++) {
		if (!lines[i]) continue;
		int cols = (int)pp_utf8_cols(lines[i], strlen(lines[i]));
		/* At steps 2 and 3, a message longer than the line in the smaller font (layout.h); a name (the
		 * game starting) is cut as before. */
		const struct pp_font *f = &pp_font_body;
		int max = FOOT_COLS;
		if (LAY.step != PP_STEP_1 && lines[i] != ui.launching) {
			f = pp_layout_line_font(cols, LAY.w - 2 * TEXT_X);
			max = (LAY.w - 2 * TEXT_X) / f->w;
		}
		if (cols > max) cols = max;
		int x = (pp_screen.w - cols * f->w) / 2;
		pp_text_fit(f, x, y, max, lines[i], strlen(lines[i]), i == 0 ? ROLE.text : ROLE.text_dim);
		y += LAY.msg_line_h;
	}
}

static void draw_no_games(void)
{
	if (pp_gc_in_use()) draw_center(T("No games yet."), pp_tr(TXT_NO_GAMES_CARD), NULL);
	else draw_center(T("No games yet."), pp_tr(TXT_NO_GAMES_2), pp_tr(TXT_NO_GAMES_3));
}

/* The resume boot's screen: all black, no title bar; centred on the screen, "Resuming"
 * (body font, grey), the game's name (title font, white; too long: the step below's title font where that fits, as
 * the title bar does, else cut with "..."), the system's full name (body font, grey). Under them the game's last
 * frame (RetroArch's, at power-off) at the size the game was shown at (resume.h pp_resume_screen_fit), centred, black
 * around, darkened to RESUME_TINT / 256 of its brightness so that the grey text reads over a white part. Scaled
 * nearest-neighbour, each screen pixel the picture's pixel under its centre: sharp, never blurred. */
#define RESUME_TINT 77 /* 0.30 */
static void draw_resume_picture(const struct pp_resume_screen *p, unsigned tint)
{
	if (!p || !p->px || p->w <= 0 || p->h <= 0) return;
	int W = pp_screen.w, H = pp_screen.h, ow, oh;
	pp_resume_screen_fit(p, W, H, &ow, &oh);
	pp_sw_frame_draw(p, (W - ow) / 2, (H - oh) / 2, ow, oh, tint); /* where switcher.c's zoom ends */
}

/* Centred on the screen: word (body font, grey), name (title font, white; too long: the step below's title font where
 * that fits, as the title bar does, else cut with "..."), and sys (body font, grey) when not NULL. */
static void draw_word_and_name(const char *word, const char *name, const char *sys)
{
	int room = pp_screen.w - 2 * TEXT_X, body_max = room / pp_font_body.w;
	int cols = (int)pp_utf8_cols(name, strlen(name));
	const struct pp_font *tf = &pp_font_title;
	int max = room / tf->w;
	if (cols > max && LAY.step != PP_STEP_1 && cols <= room / smaller_title()->w) {
		tf = smaller_title();
		max = room / tf->w;
	}
	int gap = LAY.msg_line_h - pp_font_body.h;
	if (gap < 0) gap = 0;
	int block = pp_font_body.h + gap + pp_font_title.h + (sys ? gap + pp_font_body.h : 0);
	int y = (pp_screen.h - block) / 2;
	pp_text(&pp_font_body, (pp_screen.w - (int)pp_text_cols(word) * pp_font_body.w) / 2, y, word, ROLE.text_dim);
	y += pp_font_body.h + gap;
	int shown = cols < max ? cols : max;
	pp_text_fit(tf, (pp_screen.w - shown * tf->w) / 2, y + (pp_font_title.h - tf->h) / 2, max, name, strlen(name), ROLE.text);
	if (!sys) return;
	y += pp_font_title.h + gap;
	cols = (int)pp_utf8_cols(sys, strlen(sys));
	shown = cols < body_max ? cols : body_max;
	pp_text_fit(&pp_font_body, (pp_screen.w - shown * pp_font_body.w) / 2, y, body_max, sys, strlen(sys), ROLE.text_dim);
}

/* Resuming from Recent games (pp_ui_resume_quiet): the frame alone, at full brightness; once the load is slow, the
 * Resuming box over it (pp_ui_resume_box, switcher.h). */
static void draw_resuming(void)
{
	pp_fill(0, 0, pp_screen.w, pp_screen.h, 0x000000);
	if (ui.resume_quiet) {
		draw_resume_picture(ui.resume_pic, 256);
		if (ui.resume_box) pp_sw_box_draw();
		return;
	}
	draw_resume_picture(ui.resume_pic, RESUME_TINT);
	draw_word_and_name(T("Resuming"), ui.launching, ui.resume_system);
}

/* A launch's Starting screen (pp_ui_launching): all black, no title bar, no theme; centred, "Starting" (body font,
 * grey) and the game's name (title font, white), as the resume boot's screen without its picture and system. */
static void draw_starting(void)
{
	pp_fill(0, 0, pp_screen.w, pp_screen.h, 0x000000);
	draw_word_and_name(T("Starting"), ui.launching, NULL);
}

static void draw_foot_bar(void)
{
	if (LAY.bottom == LAY.foot.y) pp_chrome_bar(LAY.foot.x, LAY.foot.y, LAY.foot.w, LAY.foot.h);
}

/* Button hints, or a message (never a name, one line): on a screen without a footer the message alone, over the body. */
static void draw_footer(const char *hints)
{
	hints = footer_hints(hints);
	const struct pp_rect *f = &LAY.foot;
	int x = f->x + TEXT_X, y = f->y;
	draw_foot_bar();
	if (LAY.bottom > y) {
		if (!ui.banner[0] && !hints[0]) return;
		pp_chrome_bar_inside(f->x, f->y, f->w, f->h);
		pp_marquee_hide(); /* they may be under it */
		pv_syn_hide();
	}
	/* A line longer than the footer: at steps 2 and 3, in the smaller font where it fits that (layout.h). */
	const struct pp_font *nf = pp_layout_smaller();
	const int normal_cols = (f->w - 2 * TEXT_X) / nf->w, normal_y = (f->h - nf->h) / 2;
	if (ui.banner[0]) {
		const struct pp_font *bf = pp_layout_line_font((int)pp_utf8_cols(ui.banner, strlen(ui.banner)), f->w - 2 * TEXT_X);
		pp_px banner_col = ui.toast ? ROLE.text : ROLE.warning; /* a controller's toast is news, not a warning */
		pp_text_fit(bf, x, y + (bf == &pp_font_body ? LAY.foot_text_y : normal_y), bf == &pp_font_body ? FOOT_COLS : normal_cols,
		            ui.banner, strlen(ui.banner), banner_col);
		return;
	}
	/* One line: where the hints are longer, the gaps between pairs narrower (hints.h). */
	char line[160];
	if (!pp_hints_fit(hints, FOOT_COLS, line, sizeof line) && LAY.step != PP_STEP_1) {
		if (pp_hints_fit(hints, normal_cols, line, sizeof line)) {
			pp_hints_draw(nf, x, y + normal_y, normal_cols, line, hint_button(), ROLE.text_dim);
			return;
		}
		pp_hints_fit(hints, FOOT_COLS, line, sizeof line);
	}
	pp_hints_draw(&pp_font_body, x, y + LAY.foot_text_y, FOOT_COLS, line, hint_button(), ROLE.text_dim);
}

/* One of the system's folders has a gamelist.xml, or another system's one (listing.h), its games' ratings and synopses
 * (gameinfo.h): known from their listing. */
static int sys_has_gamelist(const struct pp_dir *d)
{
	for (int i = 0; i < pp_startup.n_systems; i++) {
		const struct pp_dir *s = pp_startup.systems[i];
		if (s->sys == d->sys) return atomic_load(&s->state) == DIR_READY && s->list.gamelist;
	}
	return 0;
}

/* Whether this folder gets the preview: it has picture folders, clip folders with clips switched on, or its system
 * a gamelist. Known from the listings alone, so the layout never changes under the cursor. */
static int split_view(void)
{
	if (ui.depth == 0 || ui.settings_open) return 0;
	struct pp_dir *d = ui.stack[ui.depth - 1];
	if (atomic_load(&d->state) != DIR_READY || d->list.count == 0) return 0;
	unsigned m = d->list.media_dirs;
	return (m & gp_dirs(ui.set ? ui.set->game_picture : GP_BOXART)) || ((m & pp_media_kind_dirs(PM_VIDEO)) && ui.set && ui.set->game_video) || sys_has_gamelist(d);
}

/* ---- the Shelf (shelf.h): a theme's game-list view ---- */

static const char *shelf_name(void *u, int i, size_t *shown, int *is_dir)
{
	(void)u;
	return view_name(i, shown, is_dir);
}

/* The chrome's background is a picture (chrome_sync): the name's marquee would repaint it, so it is cut instead. */
static int g_bg_picture;

/* A game list in the Shelf: a folder of a system with something in it, the theme's game-list view the Shelf (its pack
 * read, its "shelf" item accepted), nothing over the list but a dialog. */
static int shelf_on(void)
{
	if (ui.depth == 0 || ui.settings_open || over_menu() || pp_ui_picker_on() || ui.launching[0]) return 0;
	if (!ui.theme_known || !pack_dir() || pack_state() != CR_READY || !cr_shelf(NULL)) return 0;
	struct pp_dir *d = ui.stack[ui.depth - 1];
	return atomic_load(&d->state) == DIR_READY && d->list.count > 0;
}

/* The theme's game lists are the Shelf, or may be (its values not read yet). */
static int lists_are_shelf(void)
{
	if (!pack_dir() || pack_state() == CR_REFUSED) return 0;
	return pack_state() != CR_READY || cr_shelf(NULL);
}

/* The active theme's Shelf values, its pack read; NULL for a theme with another view (never on a TV, where the menu is
 * Hangar). */
static const struct shf_values *theme_shelf(void)
{
	return !g_on_tv && ui.theme_known && pack_dir() && pack_state() == CR_READY ? cr_shelf(NULL) : NULL;
}

/* The active theme offers Flip (its Shelf values say so): Settings shows "Game list". */
static int flip_offered(void)
{
	const struct shf_values *sv = theme_shelf();
	return sv && sv->v[SHF_FLIP];
}

static void shelf_view_of(struct shelf_view *v)
{
	struct pp_dir *d = ui.stack[ui.depth - 1];
	const struct pp_thm *t = cr_values();
	memset(v, 0, sizeof *v);
	v->sv = cr_shelf(NULL);
	v->sys = d->sys->key;
	v->n = (int)d->list.count;
	v->sel = d->sel < 0 ? 0 : d->sel >= v->n ? v->n - 1 : d->sel;
	v->name = shelf_name;
	v->top = LAY.title.y + LAY.title.h;
	v->bottom = LAY.foot.y;
	v->plain_bg = !g_bg_picture;
	v->fade_in_ms = t->v[THM_FADE_IN_MS];
	v->move_ms = cr_move_ms();
	v->move_pile = cr_move_pile();
	v->move_linear = t->v[THM_MOVE_EASE] == THM_EASE_LINEAR;
	v->flip = ui.set && flip_offered() && pp_settings_flip(ui.set, v->sv->v[SHF_FLIP] == SHF_FLIP_DEFAULT);
	v->page = ROWS;
}

/* The cover cache's plan for the folder on show: made again when the folder, its media index or the theme's window
 * changes. Folders are items without covers. */
static struct { const struct pp_dir *d; int media, n; struct pp_cover_spec spec; } g_plan;

/* The covers' spec of a system's Shelf entry. */
static struct pp_cover_spec shelf_spec(const struct shf_values *sv, const struct shf_entry *e)
{
	const int masked = (e->e[SHF_E_FLAGS] & SHF_MASK) != 0;
	struct pp_cover_spec spec = { e->e[SHF_E_FIT], e->e[SHF_E_ANCHOR], e->e[SHF_E_WIN_W], e->e[SHF_E_WIN_H],
	                              e->e[SHF_E_WIN_W + 1], e->e[SHF_E_WIN_H + 1], sv->v[SHF_MAX_ASPECT],
	                              masked ? (uint32_t)e->e[SHF_E_MASK_HASH] : 0, e->e[SHF_E_SOURCE], e->e[SHF_E_RADIUS],
	                              shf_cover_alpha(e) };
	return spec;
}

/* Item i's path below its system's folder, with that folder's name into folder where asked. In a folder that is not
 * ours the cover cache has it under the folder's name (covers 1), apart from a game of the same name in another. */
static void item_rel(const struct pp_dir *d, int i, int covers, char *rel, size_t len, char *folder)
{
	const char *below = "", *name = pp_roms_split(pp_games_root(), pp_dir_of(d, (size_t)i), &(size_t){ 0 }, &below);
	char own[PP_FOLDER_NAME] = "";
	if (name) snprintf(own, sizeof own, "%.*s", (int)strcspn(name, "/"), name);
	if (folder) memcpy(folder, own, sizeof own);
	const char *id = covers && own[0] ? pp_folder_id(d->sys, own) : d->sys->key;
	const int other = strcmp(id, d->sys->key) != 0;
	snprintf(rel, len, "%s%s%s%s%s", other ? id : "", other ? "/" : "", below, *below ? "/" : "", d->list.pool + d->list.items[i].off);
}

/* Item i's cover picture by the source (the first of the source's pictures the game has; "" none) and whether it is
 * a label scan. media: the folder's media index is in. */
static void shelf_item_pic(const struct pp_dir *d, int source, int i, int media, char *pic, size_t len, int *is_label)
{
	pic[0] = 0;
	*is_label = 0;
	if (!media || (size_t)i >= d->media.count || d->list.items[i].is_dir) return;
	uint32_t rel = 0;
	for (int k = 0, kind; !rel && (kind = shf_source_pic(source, k)); k++) {
		rel = kind == SHF_PIC_LABEL ? d->media.label[i] : kind == SHF_PIC_SHOT ? d->media.shot[i] : d->media.art[i];
		*is_label = rel && kind == SHF_PIC_LABEL;
	}
	if (rel) pp_media_index_path(&d->media, rel, pic, len);
}

/* ---- The home row's carts with their games' labels (themev2.h home.cart.label = game; covers.h pp_covers_home_ask) ----
 * On the row home view of a pack theme whose game lists are the Shelf: each system's cart shows the label of the game
 * its list opens on (the remembered place, else the first item), made as the Shelf draws that cart and scaled to the
 * home's icon sizes on the cover cache's thread. The cover is asked for as the Shelf asks for its own: read when its
 * .ppc is there and current, else made by the media helper first (the cache's queue and limits), then read; no cover
 * (no picture, a folder, a picture that cannot be made): the plain icon. From the home's first screen on, never before
 * it: the carts on screen, the selected one first; a cart leaving the screen drops its ask. Asked again when the list's
 * place, its media index or the theme changes, and for a cart without a label after a visit to that system's list (its
 * covers may have been made then). The first label a cart gets fades in over its icon; a change is a cut. */
enum { HL_NONE, HL_ASKED, HL_SHOWN, HL_PLAIN };
static struct {
	char key[PP_MEDIA_PATH]; /* the .ppc asked for or shown ("" none) */
	int state;               /* HL_* */
	int shown_any;           /* a label has been shown: the next is a cut */
	int bare;                /* its cover cannot be made: its cart is asked for without one */
	uint64_t sig;            /* what the key was found from: the list's place and count, its media index */
} g_hl[PP_MAX_SYSTEMS];
static char g_hl_theme[600]; /* the pack the labels are of */
static int g_hl_reads;       /* test boots: home labels read so far */
static uint32_t g_hl_on[PP_MAX_SYSTEMS]; /* the carts on screen the asks were last kept to, in order */
static int g_hl_non = -1;

static int home_labels_on(void)
{
#ifdef PP_HOST
	if (getenv("PP_HOME_LABELS_OFF")) return 0; /* host tests: the carts as without the key (a zoom whose cover is not in) */
#endif
	const struct pp_thm *t = cr_values();
	return t && art_view() && home_view() == HV_ROW && t->v[THM_HOME_CART_LABEL] == THM_CART_LABEL_GAME && cr_shelf(NULL) &&
	       cr_shown();
}

/* A masked cart's window part of its mask (sel size), as the plan gives it (shelf_plan): a copy, or NULL (missing). */
static uint8_t *shelf_mask_alpha(const struct shf_entry *e, const struct pp_cover_spec *spec, const struct pp_img *mask)
{
	const int w = spec->win_w, h = spec->win_h, x0 = e->e[SHF_E_COVER_X], y0 = e->e[SHF_E_COVER_Y];
	if (!mask || x0 + w > mask->w || y0 + h > mask->h) return NULL;
	uint8_t *alpha = malloc((size_t)w * (size_t)h);
	for (int y = 0; alpha && y < h; y++)
		for (int x = 0; x < w; x++) alpha[(size_t)y * w + x] = (uint8_t)(mask->px[(size_t)(y0 + y) * mask->w + x0 + x] >> 24);
	return alpha;
}

/* System i's landing game's .ppc and the ask to make its cart (1); 0 none (the plain icon); -1 not known yet. A game
 * without a cover (or bare) whose frame has a colour the icon does not show: the cart without one, in that colour. */
static int home_label_ask_of(int i, struct pp_covers_home *h)
{
	struct pp_dir *d = pp_startup.systems[i];
	const struct shf_values *sv = cr_shelf(NULL);
	if (atomic_load(&d->state) != DIR_READY) return -1;
	if (d->list.count == 0) return 0;
	const int media = atomic_load(&d->media_ready);
	if (d->list.media_dirs && !media) return -1;
	const int sel = d->sel < 0 ? 0 : d->sel >= (int)d->list.count ? (int)d->list.count - 1 : d->sel;
	if (d->list.items[sel].is_dir) return 0;
	const struct shf_entry *e = shf_entry(sv, d->sys->key);
	if (!e) return 0;
	memset(h, 0, sizeof *h);
	h->tag = (uint32_t)i;
	snprintf(h->sys, sizeof h->sys, "%s", d->sys->key);
	h->spec = shelf_spec(sv, e);
	const int colour = shf_colour_of(e, d->list.pool + d->list.items[sel].name, d->list.items[sel].shown);
	if (!g_hl[i].bare) shelf_item_pic(d, h->spec.source, sel, media, h->src, sizeof h->src, &h->lab);
	if (h->src[0]) {
		char rel[PP_MEDIA_PATH];
		item_rel(d, sel, 1, rel, sizeof rel, NULL);
		if (pp_covers_key(d->sys->key, &h->spec, rel, h->key, sizeof h->key)) return 0;
	} else if (colour) {
		snprintf(h->key, sizeof h->key, "%s colour %d", d->sys->key, colour);
	} else {
		return 0;
	}
	h->fit = h->lab ? shf_label_fit(h->spec.fit) : h->spec.fit;
	h->anchor = h->lab ? shf_label_anchor(h->spec.fit, h->spec.anchor) : h->spec.anchor;
	/* The cart's pictures (the Shelf's own, at the selected size, kept with the pack): asked for, not in yet: later. */
	struct hl_parts *pt = &h->parts;
	const int framed = e->frame_key[0] != 0;
	char name[64];
	int in;
	if (framed) {
		shf_frame_item(e, colour, SHF_SIZE_SEL, name, sizeof name);
		pt->frame = cr_picture(name, &in, NULL);
		if (!in) return -1;
		if (!pt->frame) return 0;
		if (e->e[SHF_E_FLAGS] & SHF_OVERLAY) {
			snprintf(name, sizeof name, THM_ITEM_OVERLAY, e->frame_key, SHF_SIZE_SEL);
			pt->overlay = cr_picture(name, &in, NULL);
			if (!in) return -1;
		}
		if (e->e[SHF_E_FLAGS] & SHF_UPRIGHT) {
			snprintf(name, sizeof name, THM_ITEM_UPRIGHT, e->frame_key, SHF_SIZE_SEL);
			pt->upright = cr_picture(name, &in, NULL);
			if (!in) return -1;
			pt->up_x = e->e[SHF_E_UPRIGHT_X];
			pt->up_y = e->e[SHF_E_UPRIGHT_Y];
		}
		pt->win_x = e->e[SHF_E_COVER_X];
		pt->win_y = e->e[SHF_E_COVER_Y];
	}
	/* A masked window: its mask goes to the cache once (a job cuts the cover by it, as the Shelf's do). */
	if ((e->e[SHF_E_FLAGS] & SHF_MASK) && h->spec.mask_hash && !pp_covers_mask_known(h->spec.mask_hash)) {
		snprintf(name, sizeof name, THM_ITEM_MASK, e->frame_key, SHF_SIZE_SEL);
		const struct pp_img *mask = cr_picture(name, &in, NULL);
		if (!in) return -1;
		uint8_t *alpha = shelf_mask_alpha(e, &h->spec, mask);
		if (!alpha) return 0; /* missing: no covers, as in the Shelf */
		pp_covers_mask_add(h->spec.mask_hash, alpha, h->spec.win_w, h->spec.win_h);
		free(alpha);
	}
	pt->win_w = e->e[SHF_E_WIN_W];
	pt->win_h = e->e[SHF_E_WIN_H];
	pt->natural = !framed && e->e[SHF_E_FIT] == SHF_FIT_NATURAL;
	pt->panel = ROLE.panel;
	if (!cr_icon_sizes(d->sys->key, &pt->w, &pt->h, &pt->sel_w, &pt->sel_h)) return -1;
	return 1;
}

/* The row's carts on screen at rest: the selected one, then outwards both ways (+1, -1, +2, ...) as far as each side
 * shows; Settings and a cart seen already left out. Their count. */
static int home_label_carts(int sel, int n_items, uint32_t *tags)
{
	int left = 1, right = 1, n = 0;
	cr_row_reach(&left, &right);
	const int far = left > right ? left : right;
	for (int k = 0; k <= 2 * far; k++) {
		const int off = k == 0 ? 0 : k % 2 ? (k + 1) / 2 : -(k / 2);
		if (off > right || -off > left) continue;
		const int i = ((sel + off) % n_items + n_items) % n_items;
		if (i >= pp_startup.n_systems) continue;
		int seen = 0;
		for (int j = 0; j < n && !seen; j++) seen = tags[j] == (uint32_t)i;
		if (!seen && n < PP_MAX_SYSTEMS) tags[n++] = (uint32_t)i;
	}
	return n;
}

/* What a system's landing game is found from: the list read, its place and size, its media index. */
static uint64_t home_label_sig(struct pp_dir *d)
{
	return (uint64_t)(uint32_t)d->sel << 32 | (uint64_t)(d->list.count & 0xFFFF) << 16 |
	       (uint64_t)(atomic_load(&d->media_ready) & 0x7FFF) << 1 | (atomic_load(&d->state) == DIR_READY);
}

static void home_labels(int n_items, int sel)
{
	if (strcmp(g_hl_theme, cr_dir())) { /* another pack: its entries have no labels */
		snprintf(g_hl_theme, sizeof g_hl_theme, "%s", cr_dir());
		memset(g_hl, 0, sizeof g_hl);
		g_hl_non = -1;
	}
	struct pp_covers_home_done done;
	while (pp_covers_home_take(&done)) { /* the finished ones: on their carts */
		const int i = (int)done.tag;
		if (i < 0 || i >= pp_startup.n_systems || g_hl[i].state != HL_ASKED || done.key_hash != pp_covers_key_hash(g_hl[i].key)) {
			pp_img_free(&done.small);
			pp_img_free(&done.big);
			continue;
		}
		if (done.result == PP_HOME_MADE) { /* its cover was just made: read now */
			g_hl[i].state = HL_NONE;
			continue;
		}
		const int label = done.result == PP_HOME_LABEL;
		const char *key = pp_startup.systems[i]->sys->key;
		const struct shf_entry *e = cr_shelf(NULL) ? shf_entry(cr_shelf(NULL), key) : NULL;
		if (!label && !g_hl[i].bare && e && e->e[SHF_E_COLOURS] > 1) { /* asked again without its cover */
			g_hl[i].bare = 1;
			g_hl[i].state = HL_NONE;
			continue;
		}
		g_hl[i].state = label ? HL_SHOWN : HL_PLAIN;
		if (label || g_hl[i].shown_any) pp_covers_home_bytes(cr_label(key, &done.small, &done.big, label && !g_hl[i].shown_any));
		if (label) g_hl[i].shown_any = 1;
		g_hl_reads++;
		if (pp_testlog)
			pp_log_event("home_label", "sys=%s result=%s read_ms=%llu after_first_frame_ms=%llu n=%d", key, label ? "label" : "plain",
			             (unsigned long long)done.read_ms, (unsigned long long)(pp_now_ms() - ui.first_ms), g_hl_reads);
	}
	if (!home_labels_on()) return;
	static int first;
	if (!first && pp_testlog) {
		first = 1;
		pp_log_event("home_labels_on", "draws_after_shown=%d", g_hl_draws);
	}
	static int hooked;
	if (!hooked) { /* the boot's read-ahead waits for these reads (readahead.h) */
		hooked = 1;
		if (pp_cap.readahead) pp_covers_home_hook(pp_readahead_labels);
	}
	/* The carts on screen, the selected one first: an ask for any other goes (asked again when it is back). */
	uint32_t on[PP_MAX_SYSTEMS];
	const int non = home_label_carts(sel, n_items, on);
	if (non != g_hl_non || memcmp(on, g_hl_on, (size_t)non * sizeof *on)) {
		pp_covers_home_keep(on, non);
		for (int i = 0; i < pp_startup.n_systems; i++) {
			int kept = 0;
			for (int k = 0; k < non && !kept; k++) kept = on[k] == (uint32_t)i;
			if (!kept && g_hl[i].state == HL_ASKED) g_hl[i].state = HL_NONE;
		}
		memcpy(g_hl_on, on, (size_t)non * sizeof *on);
		g_hl_non = non;
	}
	for (int k = 0; k < non; k++) {
		const int i = (int)on[k];
		struct pp_dir *d = pp_startup.systems[i];
		const uint64_t sig = home_label_sig(d);
		if (g_hl[i].sig != sig) g_hl[i].bare = 0;
		if (g_hl[i].state == HL_SHOWN && !cr_has_label(d->sys->key)) g_hl[i].state = HL_NONE; /* the pack was opened again */
		if (g_hl[i].state != HL_NONE && g_hl[i].sig == sig) continue;
		struct pp_covers_home h;
		const int r = home_label_ask_of(i, &h);
		if (r < 0) continue;
		g_hl[i].sig = sig;
		if (r == 0) {
			if (cr_has_label(d->sys->key)) pp_covers_home_bytes(cr_label(d->sys->key, NULL, NULL, 0));
			g_hl[i].key[0] = 0;
			g_hl[i].state = HL_PLAIN;
			continue;
		}
		if (g_hl[i].state == HL_SHOWN && !strcmp(g_hl[i].key, h.key)) continue; /* the same game: as it is */
		if (pp_covers_home_ask(&h, k)) continue;
		snprintf(g_hl[i].key, sizeof g_hl[i].key, "%s", h.key);
		g_hl[i].state = HL_ASKED;
	}
}

/* A system's list was shown: a cart without a label is looked at again (its cover may have been made then); one with
 * a label only if its landing game changed (home_labels: the list's place). */
static void home_label_again(const struct pp_dir *d)
{
	for (int i = 0; i < pp_startup.n_systems; i++) {
		if (pp_startup.systems[i] != d || (g_hl[i].state != HL_PLAIN && !g_hl[i].bare)) continue;
		g_hl[i].state = HL_NONE;
		g_hl[i].bare = 0;
	}
}

/* Every cart on screen whose list and media index are in has been looked at since they changed, and nothing is asked, made
 * or under way. */
static int home_labels_settled(void)
{
	if (!home_labels_on()) return 1;
	if (pp_covers_home_busy() || g_plan.d) return 0; /* g_plan.d: a list just left, not looked at yet (shelf_left) */
	uint32_t on[PP_MAX_SYSTEMS];
	const int non = home_label_carts(ui.sys_sel, pp_startup.n_systems + 1, on);
	for (int k = 0; k < non; k++) {
		struct pp_dir *d = pp_startup.systems[on[k]];
		if (atomic_load(&d->state) != DIR_READY || (d->list.media_dirs && !atomic_load(&d->media_ready))) continue;
		if (g_hl[on[k]].state == HL_NONE || g_hl[on[k]].state == HL_ASKED || g_hl[on[k]].sig != home_label_sig(d)) return 0;
	}
	return 1;
}

static void shelf_plan(const struct shelf_view *v)
{
	struct pp_dir *d = ui.stack[ui.depth - 1];
	const struct shf_entry *e = shf_entry(v->sv, v->sys);
	if (!e) return;
	const int masked = (e->e[SHF_E_FLAGS] & SHF_MASK) != 0;
	struct pp_cover_spec spec = shelf_spec(v->sv, e);
	const int media = atomic_load(&d->media_ready);
	if (g_plan.d == d && g_plan.media == media && g_plan.n == v->n && !memcmp(&g_plan.spec, &spec, sizeof spec)) {
		pp_covers_select(v->sel);
		return;
	}
	/* A masked frame: its mask's window part goes with the plan; until the mask is in, no plan (labels meanwhile). */
	const struct pp_img *mask = NULL;
	if (masked) {
		char name[64];
		int in;
		snprintf(name, sizeof name, THM_ITEM_MASK, e->frame_key, SHF_SIZE_SEL);
		mask = cr_picture(name, &in, NULL);
		if (!in) return;
		const int x0 = e->e[SHF_E_COVER_X], y0 = e->e[SHF_E_COVER_Y];
		if (!mask || x0 + spec.win_w > mask->w || y0 + spec.win_h > mask->h) mask = NULL; /* missing: no covers */
	}
	g_plan.d = d;
	g_plan.media = media;
	g_plan.n = v->n;
	g_plan.spec = spec;
	pp_covers_plan_begin(d->sys->key, &spec, v->n);
	for (int i = 0; i < v->n; i++) {
		size_t shown;
		int is_dir;
		(void)view_name(i, &shown, &is_dir);
		char rel[PP_MEDIA_PATH], pic[PP_MEDIA_PATH] = "";
		int is_label = 0;
		item_rel(d, i, 1, rel, sizeof rel, NULL);
		if (!is_dir) shelf_item_pic(d, spec.source, i, media, pic, sizeof pic, &is_label);
		pp_covers_plan_item(i, rel, is_dir ? "" : pic, is_label);
	}
	if (mask) {
		uint8_t *alpha = shelf_mask_alpha(e, &spec, mask);
		if (alpha) pp_covers_plan_mask(alpha, spec.win_w, spec.win_h);
		free(alpha);
	}
	pp_covers_plan_end();
	pp_covers_select(v->sel);
}

static void shelf_left(void)
{
	oz_shelf_left();
	if (!g_plan.d) return;
	home_label_again(g_plan.d);
	g_plan.d = NULL;
	pp_covers_drop();
	shelf_reset();
}

static int shelf_plan_ok(const struct pp_dir *d);
static void draw_shelf(void)
{
	struct shelf_view v;
	if (g_plan.d && g_plan.d != ui.stack[ui.depth - 1]) shelf_left(); /* another folder, with no other screen between */
	shelf_view_of(&v);
	shelf_plan(&v);
	const struct pp_dir *d = ui.stack[ui.depth - 1];
	oz_shelf_before(&v, d, g_plan.d == d);
	shelf_draw(&v);
	oz_shelf_after(&v, d, shelf_plan_ok(d)); /* its covers read first, its test-boot lines */
	draw_footer(list_hints(ui.stack[ui.depth - 1]->sys));
}

/* Keys in the Shelf: the list's on the other axis (Left/Right one game, round the ends on a press; Up/Down and
 * L1/R1 a page; L2/R2 the letter). 1 when taken. */
static int shelf_key(enum pp_btn b)
{
	int *sel, *top, n = view_count();
	view_cursor(&sel, &top);
	const int from = *sel;
	struct shelf_view v;
	shelf_view_of(&v);
	/* Flip: a held Left or Right steps at most every FLIP_REPEAT_SHARE of a move, so each cart is seen turning. */
	static uint64_t flip_step_ms;
	if (v.flip && ui.repeating && (b == B_LEFT || b == B_RIGHT) &&
	    pp_now_ms() - flip_step_ms < (uint64_t)(FLIP_REPEAT_SHARE * (float)v.move_ms))
		return 1;
	switch (b) {
	case B_LEFT: move_sel(-1, !ui.repeating); break;
	case B_RIGHT: move_sel(1, !ui.repeating); break;
	case B_UP: case B_L1: move_sel(-ROWS, 0); break;
	case B_DOWN: case B_R1: move_sel(ROWS, 0); break;
	case B_L2: jump_letter(-1); break;
	case B_R2: jump_letter(1); break;
	default: return 0;
	}
	if (b == B_LEFT || b == B_RIGHT) flip_step_ms = pp_now_ms();
	shelf_view_of(&v); /* the selection moved */
	const int wrapped = (b == B_LEFT || b == B_RIGHT) && abs(*sel - from) > 1 && n > 2;
	if (*sel != from) shelf_move(&v, from, wrapped, ui.repeating);
	pp_covers_select(*sel);
	return 1;
}

int pp_ui_shelf_launch(void)
{
	if (!shelf_on()) return SHF_LAUNCH_FADE;
	struct shelf_view v;
	shelf_view_of(&v);
	int ms;
	return shelf_launch_kind(&v, &ms);
}

int pp_ui_shelf_motion(int *ms, pp_px *under)
{
	*ms = 0;
	/* Drawn as the list is, not as the launch's screen: its title cleared meanwhile. */
	char launching[sizeof ui.launching];
	memcpy(launching, ui.launching, sizeof launching);
	ui.launching[0] = 0;
	int kind = SHF_LAUNCH_FADE;
	if (shelf_on()) {
		struct shelf_view v;
		shelf_view_of(&v);
		shelf_return_arm(&v);
		kind = shelf_launch_kind(&v, ms);
		if (kind != SHF_LAUNCH_FADE && under) {
			shelf_motion_begin(&v);
			/* The screen as it is without the selected cart and the slot's front: the motion's frames go over it. */
			pp_px *keep = pp_frame;
			shelf_motion_hide(1);
			pp_frame = under;
			pp_ui_draw();
			pp_frame = keep;
			shelf_motion_hide(0);
			if (pp_testlog) pp_log_event("shelf_motion", "kind=%s ms=%d", kind == SHF_LAUNCH_ZOOM ? "zoom" : "insert", *ms);
		}
	}
	memcpy(ui.launching, launching, sizeof launching);
	return under ? kind : SHF_LAUNCH_FADE;
}

void pp_ui_shelf_return_start(void) { shelf_return_start(); }

int pp_ui_shelf_anim_moves(void) { return shelf_on() ? shelf_moves() : -1; }

int pp_ui_shelf_flip(void)
{
	if (!shelf_on()) return 0;
	struct shelf_view v;
	shelf_view_of(&v);
	return v.flip;
}

const char *pp_ui_shelf_sys(void)
{
	if (!shelf_on()) return "";
	struct shelf_view v;
	shelf_view_of(&v);
	return v.sys ? v.sys : "";
}

int pp_ui_shelf_settled(void)
{
	/* A pack theme whose values are not read yet may still turn the list into the Shelf: waited for. */
	if (!ui.theme_known) return 0;
	if (pack_dir() && pack_state() != CR_READY && pack_state() != CR_REFUSED) {
		theme_open(0);
		return 0;
	}
	if (!shelf_on()) return 1;
	if (oz_open_running()) return oz_open_settled(); /* the zoom: not before its end, unless held (host tests) */
	/* The zoom landed with a side cover in after its side carts' screen: that cover's fade starts at the next frame. */
	if (oz_redraw_due()) return 0;
	cr_chrome_request();
	/* The folder's media index in and the plan made from it: until then the covers have no pictures to be made from. */
	const struct pp_dir *d = ui.stack[ui.depth - 1];
	const int media = atomic_load(&d->media_ready);
	if (d->list.media_dirs && (!media || g_plan.media != media)) return 0;
	/* A move held part way (PP_ABN_FREEZE, host tests) counts as still, as Recent games' slide does (switcher.h). */
	const int moving = shelf_animating() && !(getenv("PP_ABN_FREEZE") && shelf_only_moving());
	return g_plan.d == d && cr_chrome_ready() && shelf_pictures_in() && !moving && pp_covers_settled();
}

#ifdef PP_HOST
void pp_ui_settle_state(char *buf, size_t len)
{
	char oz[200] = "";
	if (oz_open_running()) oz_open_state(oz, sizeof oz);
	const struct pp_dir *d = ui.depth ? ui.stack[ui.depth - 1] : NULL;
	char hl[300] = "", q[300] = "";
	size_t at = 0;
	if (home_labels_on()) { /* each cart the home shows a label on: its state (HL_*) and whether its signature holds */
		uint32_t on[PP_MAX_SYSTEMS];
		const int non = home_label_carts(ui.sys_sel, pp_startup.n_systems + 1, on);
		for (int k = 0; k < non && at < sizeof hl; k++) {
			struct pp_dir *s = pp_startup.systems[on[k]];
			at += (size_t)snprintf(hl + at, sizeof hl - at, " %s:%d/%d/%d", s->sys->key, g_hl[on[k]].state,
			                       g_hl[on[k]].sig == home_label_sig(s), atomic_load(&s->state));
		}
		pp_covers_home_state(q, sizeof q);
	}
	snprintf(buf, len, "theme_known=%d pack=%d shelf=%d redraw=%d plan=%d media=%d chrome=%d pictures=%d animating=%d "
	         "covers=%d bg=%d logged_all=%d shown=%d ui_animating=%d labels_on=%d home_busy=%d plan_d=%d carts=[%s] queue=[%s] %s",
	         ui.theme_known, pack_dir() ? pack_state() : -1, ui.theme_known && shelf_on(), oz_redraw_due(),
	         d && g_plan.d == d, d ? atomic_load(&d->media_ready) : -1, cr_chrome_ready(),
	         ui.theme_known && shelf_on() ? shelf_pictures_in() : -1, ui.theme_known && shelf_on() ? shelf_animating() : -1,
	         pp_covers_settled(), cr_bg_settled(art_view()), g_ab_logged_all, cr_shown(), pp_ui_animating(), home_labels_on(),
	         pp_covers_home_busy(), g_plan.d != NULL, hl, q, oz);
}
#endif

/* The folder's plan made from its media index (none needed: made): until then its covers have no pictures. */
static int shelf_plan_ok(const struct pp_dir *d)
{
	const int media = atomic_load(&d->media_ready);
	return g_plan.d == d && (!d->list.media_dirs || (media && g_plan.media == media));
}

/* ---- what the opening zoom and its exit need of the menu's state (openzoom.h) ---- */

void oz_host_view(struct shelf_view *v) { shelf_view_of(v); }

int oz_host_plan_ok(const struct pp_dir *d) { return shelf_plan_ok(d); }

const struct pp_dir *oz_host_shelf(void) { return ui.depth == 1 && shelf_on() ? ui.stack[0] : NULL; }

int oz_host_home_row(void) { return ui.depth == 0 && art_view() && home_view() == HV_ROW; }

const struct pp_img *oz_host_home_icon(int *cx, int *cy)
{
	struct cr_item it[PP_MAX_SYSTEMS + 1];
	char counts[PP_MAX_SYSTEMS][24];
	const int n = artbook_items(it, counts);
	return cr_selected_icon(it, n, ui.sys_sel, NULL, cx, cy);
}

int oz_host_home_label(struct pp_dir *d, const struct pp_img *cover, int fit, int anchor, int make)
{
	int i = -1;
	for (int k = 0; k < pp_startup.n_systems && i < 0; k++)
		if (pp_startup.systems[k] == d) i = k;
	if (i < 0 || !cover->px || !home_labels_on()) return 0;
	struct pp_covers_home h;
	if (home_label_ask_of(i, &h) != 1) return 0;
	if (g_hl[i].state == HL_SHOWN && !strcmp(g_hl[i].key, h.key) && cr_has_label(d->sys->key)) return 0; /* shown */
	if (!make) return 1;
	struct pp_img small, big;
	if (hl_compose(&h.parts, cover, fit, anchor, &small, &big)) return 0;
	pp_covers_home_bytes(cr_label(d->sys->key, &small, &big, 0));
	snprintf(g_hl[i].key, sizeof g_hl[i].key, "%s", h.key);
	g_hl[i].state = HL_SHOWN;
	g_hl[i].shown_any = 1;
	g_hl[i].sig = home_label_sig(d);
	return 1;
}

/* The preview's boxes for the layout and theme in force (preview.h): a pack theme's values once read, else Hangar's. */
static void preview_boxes(struct pv_boxes *b)
{
	const struct pp_thm *t = ui.theme_known && pack_dir() && pack_state() == CR_READY ? cr_values() : NULL;
	pv_boxes(&LAY, t, &ROLE, b);
}

void pp_ui_art_rect(int *x, int *y, int *w, int *h)
{
	struct pv_boxes b;
	preview_boxes(&b);
	*x = b.art.x; *y = b.art.y; *w = b.art.w; *h = b.art.h;
}

/* The picture or the clip's frame, centred in the art area on the screen's background, in the theme's border; the
 * box's background drawn again first (a clip's frame, or a picture of another size, over the last). */
void pp_ui_draw_art(void)
{
	struct pv_boxes b;
	preview_boxes(&b);
	const struct pp_rect *a = &b.art;
	pp_chrome_restore(a->x, a->y, a->w, a->h);
	const struct pp_image *img = pp_media_current();
	const int bw = pp_chrome_border_px();
	if (!img || img->w > a->w - 2 * bw || img->h > a->h - 2 * bw) return;
	int x0 = a->x + (a->w - img->w) / 2, y0 = a->y + (a->h - img->h) / 2;
	for (int y = 0; y < img->h; y++) {
		const pp_px *s = img->px + (size_t)y * img->w;
		pp_px *d = pp_frame + (size_t)(y0 + y) * pp_screen.w + x0;
		if (!img->alpha) {
			for (int x = 0; x < img->w; x++) d[x] = s[x] & 0xFFFFFFu;
			continue;
		}
		for (int x = 0; x < img->w; x++) {
			unsigned a8 = s[x] >> 24, b8 = 255 - a8;
			pp_px p = s[x], q = d[x];
			unsigned r = (((p >> 16) & 0xFF) * a8 + ((q >> 16) & 0xFF) * b8 + 127) / 255;
			unsigned g = (((p >> 8) & 0xFF) * a8 + ((q >> 8) & 0xFF) * b8 + 127) / 255;
			unsigned bl = ((p & 0xFF) * a8 + (q & 0xFF) * b8 + 127) / 255;
			d[x] = (r << 16) | (g << 8) | bl;
		}
	}
	pp_chrome_border(x0, y0, img->w, img->h);
}

int pp_ui_synopsis_in(int *x, int *y, int *w, int *h)
{
	int rating, year, wait;
	const char *text;
	size_t len;
	if (pp_gi_get(&rating, &year, &text, &len, &wait) != PP_GI_OK || wait) return 0;
	return pv_syn_redraw(text, len, x, y, w, h);
}

/* What the preview shows for an item: "Game picture"'s choice of its pictures (gamepic.h). */
static void picture_path(const struct pp_dir *d, size_t item, char *out, size_t len)
{
	const struct pp_media_index *m = &d->media;
	const uint32_t rel[GP_KINDS] = { m->art[item], m->box3d[item], m->shot[item], m->title[item], m->logo[item] };
	static char path[GP_KINDS][PP_MEDIA_PATH]; /* the main thread's */
	const char *p[GP_KINDS];
	for (int k = 0; k < GP_KINDS; k++) {
		pp_media_index_path(m, rel[k], path[k], sizeof path[k]);
		p[k] = path[k];
	}
	gp_choose(ui.set ? ui.set->game_picture : GP_BOXART, p, out, len);
}

/* The game the preview on show is of, and where it is: the one selected in a list with a preview, or among the games the
 * search found. 0 when the screen has none (the Shelf: no art area and no clips, its covers come from the cover cache). */
static int preview_of(struct pp_dir **d, int *i)
{
	if (pp_fnd_active()) return pp_fnd_listing() && pp_fnd_at(pp_fnd_sel(), d, i) == 0;
	if (shelf_on() || !split_view()) return 0;
	int *sel, *top;
	view_cursor(&sel, &top);
	*d = ui.stack[ui.depth - 1];
	*i = *sel;
	return 1;
}

static int media_in(struct pp_dir *d, int i)
{
	return atomic_load(&d->media_ready) && i >= 0 && (size_t)i < d->media.count;
}

int pp_ui_media_want(struct pp_media_want *w)
{
	w->active = 0;
	w->dir = NULL;
	w->index = -1;
	w->art[0] = w->video[0] = w->near_art[0][0] = w->near_art[1][0] = 0;
	w->saver = w->box_w = w->box_h = w->volume = 0;
	if (ui.overlay != OV_NONE || ui.launching[0] || pp_sw_active()) return 0;
	struct pp_dir *d;
	int i;
	if (!preview_of(&d, &i)) return 0;
	screen_layout(); /* asked before the list's first draw, after a screen with another layout */
	struct pv_boxes b;
	preview_boxes(&b);
	if (!b.art_on) return 0; /* the theme hides the art and the clips */
	w->active = 1;
	w->dir = d;
	w->index = i;
	/* Pictures and clips fit the art area inside the theme's border round them. */
	w->box_w = b.art.w - 2 * pp_chrome_border_px();
	w->box_h = b.art.h - 2 * pp_chrome_border_px();
	if (!media_in(d, i)) return 1;
	picture_path(d, (size_t)i, w->art, sizeof w->art);
	pp_media_index_path(&d->media, d->media.video[i], w->video, sizeof w->video);
	for (int k = 0; k < 2; k++) { /* the next one's picture and the one's before */
		struct pp_dir *nd = d;
		int ni = i + (k ? -1 : 1);
		if (pp_fnd_active() && pp_fnd_at(pp_fnd_sel() + (k ? -1 : 1), &nd, &ni)) continue;
		if (media_in(nd, ni)) picture_path(nd, (size_t)ni, w->near_art[k], sizeof w->near_art[k]);
	}
	return 1;
}

/* The game the preview shows, for its rating, year and synopsis (gameinfo.h): item sel of folder d by its path below its
 * system's folder, as its system's info index knows it; NULL for a folder. Nothing for a system without a gamelist. */
static void info_want(const struct pp_dir *d, int sel)
{
	if (!sys_has_gamelist(d)) {
		pp_gi_want(NULL, "", NULL);
		return;
	}
	char rel[PP_MEDIA_PATH], folder[PP_FOLDER_NAME] = "";
	const int game = sel >= 0 && (size_t)sel < d->list.count && !d->list.items[sel].is_dir;
	if (sel >= 0 && (size_t)sel < d->list.count) item_rel(d, sel, 0, rel, sizeof rel, folder);
	pp_gi_want(d->sys, folder, game ? rel : NULL);
}

void pp_ui_info_want(void)
{
	struct pp_dir *d;
	int i;
	if (ui.overlay != OV_NONE || ui.launching[0] || pp_sw_active() || !preview_of(&d, &i)) return;
	info_want(d, i);
}

/* The preview (preview.h) of item sel of folder d: its art or clip, its year and rating's stars, and its synopsis, as
 * far as the theme shows them and the game has them. */
static void draw_preview(struct pp_dir *d, int sel)
{
	struct pv_boxes b;
	preview_boxes(&b);
	if (b.art_on) pp_ui_draw_art();
	info_want(d, sel);
	int rating, year, wait;
	const char *text;
	size_t len;
	const int known = pp_gi_get(&rating, &year, &text, &len, &wait) == PP_GI_OK;
	if (known) pv_rating_row(&b, year, rating);
	if (b.synopsis_on) pv_syn_draw(&b.synopsis, b.text, d, sel, known ? text : NULL, known ? len : 0, b.synopsis_colour);
}

/* The scroll bar beside rows of a list of n from its top, in the height those rows take. */
static void list_scroll_bar(int x, int w, int top, int n, int rows)
{
	if (n <= rows) return;
	const int h = rows * LIST_H / ROWS;
	int bar_h = h * rows / n;
	if (bar_h < LAY.scroll_min) bar_h = LAY.scroll_min;
	int bar_y = LIST_Y + (int)((long long)(h - bar_h) * top / (n - rows));
	pp_chrome_scroll(x + w - LAY.scroll_right, bar_y, LAY.scroll_w, bar_h);
}

/* Test boots: the first screen to choose a game from is up, to compare Single system mode's start with Off's. */
static void boot_list_log(const char *view, int items)
{
	static int done;
	if (!pp_testlog || done) return;
	done = 1;
	pp_log_event("boot_list", "view=%s items=%d", view, items);
}

static void draw_list(void)
{
	int *sel, *top, n = view_count();
	view_cursor(&sel, &top);
	clamp(sel, top, n);
	int split = split_view();
	int list_x = LAY.list.x, list_w = split ? SPLIT_W - list_x : LAY.list.w;
	int list_cols = split ? (list_w - 2 * TEXT_X - LAY.scroll_room) / BODY_CW : LIST_COLS;
	for (int row = 0; row < ROWS && *top + row < n; row++) {
		int i = *top + row;
		size_t shown;
		int is_dir;
		const char *name = view_name(i, &shown, &is_dir);
		int y = LIST_Y + row * ROW_H;
		pp_px col = ROLE.text;
		if (ui.depth == 0 && i == pp_startup.n_systems) col = ROLE.text_dim; /* Settings */
		if (i == *sel) {
			pp_chrome_row(list_x, y, list_w - LAY.scroll_room, ROW_H);
			col = ROLE.selected_text;
		}
		int cols = list_cols - (is_dir ? 1 : 0), ty = y + LAY.row_text_y;
		int cut = i == *sel ? pp_marquee_text(list_x + TEXT_X, ty, cols, name, shown, col, ROLE.selected_row)
		                    : pp_text_fit(&pp_font_body, list_x + TEXT_X, ty, cols, name, shown, col);
		if (is_dir && !cut) {
			size_t w = pp_utf8_cols(name, shown);
			pp_text(&pp_font_body, list_x + TEXT_X + (int)w * BODY_CW, ty, "/", i == *sel ? ROLE.selected_text : ROLE.text_dim);
		}
	}
	list_scroll_bar(list_x, list_w, *top, n, ROWS);
	if (split) draw_preview(ui.stack[ui.depth - 1], *sel);
	else pp_gi_want(NULL, "", NULL);
	if (g_open.d && ui.depth > 0 && ui.stack[ui.depth - 1] == g_open.d && atomic_load(&g_open.d->state) == DIR_READY) {
		pp_log_event("list_open", "items=%d ms=%llu path=%s", n, (unsigned long long)(pp_now_ms() - g_open.t0), g_open.d->path);
		g_open.d = NULL;
	}
	draw_footer(ui.depth == 0 ? home_hints(find_hints(HOME_FIND_HINTS, START_HINTS)) : list_hints(ui.stack[ui.depth - 1]->sys));
	if (ui.depth > 0 && n > 0) { /* the selected game's name and place, where the theme placed them */
		size_t shown;
		int is_dir;
		const char *name = view_name(*sel, &shown, &is_dir);
		char line[300];
		snprintf(line, sizeof line, "%.*s", (int)shown, name);
		cr_item_draw(TI_GAMES_NAME, line, ROLE.text);
		snprintf(line, sizeof line, "%d/%d", *sel + 1, n);
		cr_item_draw(TI_GAMES_PLACE, line, ROLE.text_dim);
	}
}

/* The search (search_screen.h): the title is the selected game's system once its games have the screen, its preview beside
 * them as in a list. */
static void draw_find(void)
{
	struct pp_dir *d;
	int i;
	const int sel = preview_of(&d, &i);
	draw_title(sel ? pp_system_title(d->sys) : T("Search"));
	pp_fnd_draw(SPLIT_W - LAY.list.x);
	if (sel) draw_preview(d, i);
	else pp_gi_want(NULL, "", NULL);
	draw_footer(pp_fnd_hints());
}

/* The systems page as icons (grid.c). Same footer as the list. */
static void draw_grid(void)
{
	pp_grid_draw(view_count(), ui.sys_sel, &ui.sys_top);
	draw_footer(home_hints(find_hints(HOME_FIND_HINTS, START_HINTS)));
}

static void draw_about(void);

/* Settings' hint line: an "i" in a ring, d x d (the body font's height), 1-bit, its strokes a
 * twelfth of d (2 px at steps 1 and 2, 4 at step 3). */
void pp_ui_info_icon(int x, int y, int d, pp_px c)
{
	const int t = d / 12 > 1 ? d / 12 : 1, r2o = d * d, r2i = (d - 2 * t) * (d - 2 * t);
	for (int py = 0; py < d; py++) {
		for (int px = 0; px < d; px++) {
			int dx = 2 * px + 1 - d, dy = 2 * py + 1 - d, q = dx * dx + dy * dy; /* in half pixels */
			if (q <= r2o && q >= r2i) pp_fill(x + px, y + py, 1, 1, c);
		}
	}
	const int sx = x + (d - t) / 2;
	pp_fill(sx, y + d / 4, t, t, c);                   /* the dot */
	pp_fill(sx, y + d * 5 / 12, t, d * 3 / 4 - d * 5 / 12, c); /* the stem */
}

/* Settings' tab bar (layout.h pp_layout.set): the tabs' names in a row, the one on show in the text colour over a
 * line in the title line's colour as high as the title bar's, the others dim; L1 and R1 at its ends in the hint colour, the names between
 * them. Where they do not fit, they shift so that the tab on show is in the middle (as far as the ends allow), and a
 * name cut at an edge fades out over two columns, so that it does not read as a word. */
static void draw_tab_bar(void)
{
	const int y0 = LAY.set.tab_y, h = LAY.set.tab_h, ty = y0 + LAY.set.tab_text_y, cw = BODY_CW;
	pp_fill(0, y0 + h - 1, pp_screen.w, 1, ROLE.panel); /* the bar's bottom edge */
	pp_px hb = hint_button();
	pp_text(&pp_font_body, TEXT_X, ty, "L1", hb);
	pp_text(&pp_font_body, pp_screen.w - TEXT_X - 2 * cw, ty, "R1", hb);
	const int x0 = TEXT_X + 3 * cw, x1 = pp_screen.w - TEXT_X - 3 * cw, room = x1 - x0;
	const int pad = cw * 3 / 4; /* each side of a name */
	int total = 0, at[TAB_COUNT], w[TAB_COUNT];
	for (int i = 0; i < TAB_COUNT; i++) {
		at[i] = total;
		w[i] = tab_shown(i) ? (int)pp_text_cols(pp_tr(g_tab_names[i])) * cw + 2 * pad : 0;
		total += w[i];
	}
	const int cur = ui.set_tab;
	int off;
	if (total <= room) off = -(room - total) / 2; /* centred between L1 and R1 */
	else {
		off = at[cur] + w[cur] / 2 - room / 2;
		if (off < 0) off = 0;
		if (off > total - room) off = total - room;
	}
	for (int i = 0; i < TAB_COUNT; i++) {
		int x = x0 + at[i] - off;
		if (!w[i] || x + w[i] <= x0 || x >= x1) continue;
		const char *name = pp_tr(g_tab_names[i]);
		pp_text_clip(&pp_font_body, x + pad, ty, x0, x1, name, strlen(name), i == cur ? ROLE.text : ROLE.text_dim);
		if (i == cur) {
			int ux = x > x0 ? x : x0, ux1 = x + w[i] < x1 ? x + w[i] : x1;
			pp_chrome_tab_line(ux, ux1, y0 + h, LAY.accent_h);
		}
	}
	if (total <= room) return;
	const int fw = 2 * cw;
	for (int side = 0; side < 2; side++) {
		if (side == 0 ? off <= 0 : off >= total - room) continue;
		for (int y = y0; y < y0 + h - 1; y++)
			for (int i = 0; i < fw; i++) {
				int x = side == 0 ? x0 + i : x1 - 1 - i, t = 256 * i / fw; /* t: 0 at the edge */
				pp_px *p = &pp_frame[(size_t)y * (size_t)pp_screen.w + (size_t)x], c = *p, bg = pp_chrome_under(x, y);
				unsigned r = (((bg >> 16) & 255) * (256 - t) + ((c >> 16) & 255) * t) >> 8;
				unsigned g = (((bg >> 8) & 255) * (256 - t) + ((c >> 8) & 255) * t) >> 8;
				unsigned bl = ((bg & 255) * (256 - t) + (c & 255) * t) >> 8;
				*p = (pp_px)(r << 16 | g << 8 | bl);
			}
	}
}


/* A Settings row's value at y: text is "  value", or "< value >" with the arrows. Cut with "..." where it does not fit
 * the value column; on the selected row such a value scrolls instead, as a cut name does in the lists (draw.h
 * pp_marquee_text), between the arrows, which stay where they are. */
static void draw_set_value(int y, const char *text, int selected, pp_px col)
{
	const size_t n = strlen(text);
	if (!selected || n < 2 || pp_utf8_cols(text, n) <= (size_t)SET_VALUE_COLS) {
		pp_text_fit(&pp_font_body, SET_VALUE_X, y, SET_VALUE_COLS, text, n, col);
		return;
	}
	const int arrows = text[0] == '<' && n >= 4 && !strcmp(text + n - 2, " >");
	const int cols = SET_VALUE_COLS - (arrows ? 4 : 2);
	if (arrows) {
		pp_text(&pp_font_body, SET_VALUE_X, y, "<", col);
		pp_text(&pp_font_body, SET_VALUE_X + (SET_VALUE_COLS - 1) * BODY_CW, y, ">", col);
	}
	pp_marquee_text(SET_VALUE_X + 2 * BODY_CW, y, cols, text + 2, n - (arrows ? 4 : 2), col, ROLE.selected_row);
}
/* "Preparing theme" over Settings, for the theme chosen there until B (theme_boxes_poll, theme_hint). */
static void theme_prep_show(void)
{
	if (!g_prep_want || ui.overlay != OV_NONE || !ui.settings_open) return;
	ui.overlay = OV_THEME_PREP;
	g_prep_drawn = INT_MIN;
#ifdef PP_HOST
	pp_log_event("theme_box_host", "box=preparing id=%s", ui.set->theme);
#endif
}

/* The Theme row's hint for a community theme chosen: "Preparing..." while its build is made, "Can't open theme" with
 * the converter's reason when it was refused (without one when its pack is refused, once its build has been checked
 * this run: a build missing at the start is made when the menu is idle), none otherwise. Host builds log each change
 * (tests). */
static const char *theme_hint(void)
{
	const char *id = ui.set->theme, *hint = NULL, *word = "none";
	int why = TDIR_WHY_OTHER;
	if (!pp_theme_is_builtin(id) && !pp_theme_absent(id) && !g_on_tv) {
		if (pp_tdir_building(id)) {
			hint = T("Preparing...");
			word = "preparing";
			theme_prep_show(); /* with the hint, from the same look at the build */
		} else if (!pp_tdir_preparing(id) &&
		           (pp_tdir_refused(id) || (g_tdir_idle_done && pack_state_of(pp_theme_dir(id)) == CR_REFUSED))) {
			why = pp_tdir_refused_reason(id);
			hint = pp_tr(REFUSED_HINTS[why]);
			if (!pp_layout_cols_fit(hint, FOOT_COLS - HINT_COLS)) hint = pp_tr(REFUSED_HINTS[TDIR_WHY_OTHER]);
			word = "refused";
		}
	}
#ifdef PP_HOST
	static const char *logged;
	static int logged_why;
	if (word != logged || why != logged_why) {
		if (why != TDIR_WHY_OTHER) pp_log_event("theme_hint_host", "hint=%s id=%s why=%s", word, id, pp_tdir_reason_word(why));
		else pp_log_event("theme_hint_host", "hint=%s id=%s", word, id);
	}
	logged = word;
	logged_why = why;
#else
	(void)word;
#endif
	return hint;
}

static void draw_settings(void)
{
	char value[64], text[128];
	int nrows = set_rows();
	if (ui.about_open) {
		draw_about();
		return;
	}
	if (g_choice.on) {
		draw_choice();
		return;
	}
	if (pp_wsc_active()) { /* the Wi-Fi screen, or its keyboard */
		draw_title(pp_wsc_title());
		pp_wsc_draw();
		draw_footer(pp_wsc_hints());
		return;
	}
	if (pp_bsc_active()) {
		draw_title(pp_bsc_title());
		pp_bsc_draw();
		draw_footer(pp_bsc_hints());
		return;
	}
	if (pp_fsc_active()) { /* Files, or its keyboard */
		draw_title(pp_fsc_title());
		pp_fsc_draw();
		draw_footer(pp_fsc_hints());
		return;
	}
	if (pp_xsc_active()) {
		draw_title(pp_xsc_title());
		pp_xsc_draw();
		draw_footer(pp_xsc_hints());
		return;
	}
	if (pp_usc_active()) {
		draw_title(update_title());
		pp_usc_draw();
		draw_footer(pp_usc_hints());
		return;
	}
	if (pp_nsc_active()) {
		draw_title(pp_nsc_title());
		pp_nsc_draw();
		draw_footer(pp_nsc_hints());
		return;
	}
	if (pp_ssc_active()) {
		draw_title(pp_ssc_title());
		pp_ssc_draw();
		draw_footer(pp_ssc_hints());
		return;
	}
	if (pp_rsc_active()) {
		draw_title(pp_rsc_title());
		pp_rsc_draw();
		draw_footer(pp_rsc_hints());
		return;
	}
	if (pp_csc_active()) {
		draw_title(pp_csc_title());
		pp_csc_draw();
		draw_footer(pp_csc_hints());
		return;
	}
	if (pp_p8s_active()) {
		draw_title(pp_p8s_title());
		pp_p8s_draw();
		draw_footer(pp_p8s_hints());
		return;
	}
	if (pp_itest_active()) {
		draw_title(T("Input test"));
		pp_itest_draw();
		draw_footer(T("Hold B  Back"));
		return;
	}
	if (ui.set_tab < TAB_COUNT) {
		draw_title(T("Settings"));
		draw_tab_bar();
	} else draw_title(pp_tr(g_tab_names[ui.set_tab]));
	/* The selected row shown, also after the text size changed how many rows show. */
	if (SET_SEL >= nrows) SET_SEL = nrows > 0 ? nrows - 1 : 0; /* a row gone since (Install PortMaster, Install PICO-8) */
	if (SET_SEL >= SET_TOP + SET_VISIBLE) SET_TOP = SET_SEL - SET_VISIBLE + 1;
	if (SET_TOP > nrows - SET_VISIBLE) SET_TOP = nrows - SET_VISIBLE > 0 ? nrows - SET_VISIBLE : 0;
	if (SET_TOP > SET_SEL) SET_TOP = SET_SEL;
	for (int r = 0; r < SET_VISIBLE && SET_TOP + r < nrows; r++) {
		int i = row_kind(SET_TOP + r);
		int y = SET_LIST_Y + r * SET_ROW_H;
		int selected = SET_TOP + r == SET_SEL;
		pp_px col = selected ? ROLE.selected_text : ROLE.text;
		pp_px vcol = selected ? ROLE.selected_text : ROLE.text_dim;
		if (selected) pp_chrome_row(0, y, pp_screen.w, SET_ROW_H);
		if (i >= ROW_HK(0) && i < ROW_HK_RESET) { /* a hotkey: its button, Not set or Other (dimmer) */
			int v = ui.hk.value[i - ROW_HK(0)];
			pp_text(&pp_font_body, TEXT_X, y + LAY.set.text_y, pp_hk_label((enum pp_hk)(i - ROW_HK(0))), col);
			snprintf(text, sizeof text, "  %s", pp_hk_value_name(v));
			if (v < 0 && !selected) vcol = ROLE.line;
		} else if (i == ROW_HK_RESET) {
			pp_text(&pp_font_body, TEXT_X, y + LAY.set.text_y, T("Reset to defaults"), col);
			continue;
		} else if (i == ROW_WIFI) {
			pp_text(&pp_font_body, TEXT_X, y + LAY.set.text_y, "Wi-Fi", col);
			pp_wifi_row_value(wifi_now(), value, sizeof value);
			snprintf(text, sizeof text, "  %s", value);
		} else if (i == ROW_BT) {
			pp_text(&pp_font_body, TEXT_X, y + LAY.set.text_y, "Bluetooth", col);
			/* At most the columns the row shows after its two spaces, so that a "+1" is never cut off. */
			size_t vcap = SET_VALUE_COLS - 2 + 1 < (int)sizeof value ? (size_t)(SET_VALUE_COLS - 2 + 1) : sizeof value;
			pp_bt_row_value(bt_now(), value, sizeof value, vcap);
			snprintf(text, sizeof text, "  %s", value);
		} else if (i == ROW_TAILSCALE || i == ROW_SYNCTHING) {
			pp_text(&pp_font_body, TEXT_X, y + LAY.set.text_y, i == ROW_TAILSCALE ? "Tailscale" : "Syncthing", col);
			pp_nsc_row_value(i == ROW_TAILSCALE ? PP_NET_TAILSCALE : PP_NET_SYNCTHING, value, sizeof value);
			snprintf(text, sizeof text, "  %s", value);
		} else if (i == ROW_TIME_AUTO || i == ROW_SSH || i == ROW_CARD) {
			const int on = i == ROW_SSH ? ui.ssh == 1 : i == ROW_TIME_AUTO ? ui.time_auto : ui.card_to >= 0 ? ui.card_to : pp_gc_in_use();
			pp_text(&pp_font_body, TEXT_X, y + LAY.set.text_y,
			        i == ROW_SSH ? "SSH" : i == ROW_CARD ? pp_tr(TXT_CARD) : T("Set time automatically"), col);
			const char *v = on ? T("On") : T("Off");
			if (selected) snprintf(text, sizeof text, "< %s >", v);
			else snprintf(text, sizeof text, "  %s", v);
		} else if (i >= SET_COUNT) { /* the rows that open something, and Reset: no value */
			const char *label = row_page(i) ? pp_tr(g_tab_names[row_page(i)])
			                  : i == ROW_FILES ? T("Files") : i == ROW_XFER ? T("File transfer") : i == ROW_SCRAPER ? T("Scraper")
			                  : i == ROW_ROMM ? "RomM" : i == ROW_CHEEVOS ? "RetroAchievements"
			                  : i == ROW_RA_MENU ? T("Open RetroArch")
			                  : i == ROW_RA_RESET ? T("Reset RetroArch") : i == ROW_INPUT_TEST ? T("Input test")
			                  : i == ROW_PORTMASTER ? T("Install PortMaster") : i == ROW_PICO8 ? T("Install PICO-8") : i == ROW_UPDATE ? T("Update")
			                  : T("About");
			pp_text(&pp_font_body, TEXT_X, y + LAY.set.text_y, label, col);
			continue;
		} else {
			pp_text(&pp_font_body, TEXT_X, y + LAY.set.text_y, pp_setting_label((enum pp_setting_id)i), col);
			pp_setting_value(ui.set, (enum pp_setting_id)i, value, sizeof value);
			if (pp_setting_locked(ui.set, (enum pp_setting_id)i)) { /* its step cannot come: dimmed, no arrows */
				snprintf(text, sizeof text, "  %s", value);
				if (!selected) vcol = ROLE.line;
			} else if (selected) snprintf(text, sizeof text, "< %s >", value);
			else snprintf(text, sizeof text, "  %s", value);
		}
		draw_set_value(y + LAY.set.text_y, text, selected, vcol);
	}
	if (nrows > SET_VISIBLE) { /* scroll bar: more rows than fit */
		int area = SET_VISIBLE * SET_ROW_H, bar_h = area * SET_VISIBLE / nrows;
		int bar_y = SET_LIST_Y + (area - bar_h) * SET_TOP / (nrows - SET_VISIBLE);
		pp_chrome_scroll(pp_screen.w - LAY.scroll_right, bar_y, LAY.scroll_w, bar_h);
	}
	/* The selected row's hint, dim, above the footer; none for the others. */
	int kind = row_kind(SET_SEL);
	char ssh_hint[96], hk_hint[64], net_hint[96];
	if (kind > ROW_HK(PP_HK_HOTKEY) && kind < ROW_HK_RESET) { /* an action with a button: the whole combination */
		int v = ui.hk.value[kind - ROW_HK(0)], h = ui.hk.value[PP_HK_HOTKEY];
		if (v >= 0 && h >= 0) snprintf(hk_hint, sizeof hk_hint, "%s + %s", pp_hk_value_name(h), pp_hk_value_name(v));
		else hk_hint[0] = 0;
	}
	if (kind == ROW_SSH) {
		const struct pp_wifi_summary *ws = wifi_now();
		int iplen = (int)strcspn(ws->ip, "/"); /* the address alone, without a /prefix */
		if (ws->connected && iplen > 0) {
			/* Where the full hint does not fit its line (Large text), the address alone; the
			 * password stays in the hint before Wi-Fi connects. */
			int n = snprintf(ssh_hint, sizeof ssh_hint, T("root@%.*s, password paperplane"), iplen, ws->ip);
			if (n + HINT_COLS > FOOT_COLS) snprintf(ssh_hint, sizeof ssh_hint, "root@%.*s", iplen, ws->ip);
		} else snprintf(ssh_hint, sizeof ssh_hint, "%s", pp_tr(SSH_HINT));
	}
	net_hint[0] = 0;
	if (kind == ROW_TAILSCALE) {
		/* Connected with SSH on: how to log in over the tailnet, the address alone where that does not fit (Large
		 * text), as the SSH row's hint; connected with SSH off: the device's name and address; otherwise none. */
		const char *ts_ip = pp_nsc_ts_address(), *form = "none";
		if (ts_ip && ui.ssh == 1) {
			int n = snprintf(net_hint, sizeof net_hint, T("root@%s, password paperplane"), ts_ip);
			form = "ssh";
			if (n + HINT_COLS > FOOT_COLS) {
				snprintf(net_hint, sizeof net_hint, "root@%s", ts_ip);
				form = "ssh-short";
			}
		} else {
			pp_nsc_row_hint(PP_NET_TAILSCALE, net_hint, sizeof net_hint);
			if (net_hint[0]) form = "name";
		}
#ifdef PP_HOST
		static const char *logged; /* host tests only: which form shows, once a change, never the address */
		if (form != logged) pp_log_event("tailscale_hint_host", "form=%s", form);
		logged = form;
#else
		(void)form;
#endif
	}
	const char *what = kind == SET_SCREEN_OFF ? (ui.set->screensaver_s ? HINT_FROM_SAVER : HINT_FROM_KEY)
	                  : kind == SET_SCREENSAVER ? HINT_FROM_KEY : kind == SET_SLEEP_POWEROFF ? HINT_FROM_SLEEP
	                  : kind == SET_SCREENSAVER_SOUND ? (pp_setting_locked(ui.set, SET_SCREENSAVER_SOUND) ? HINT_NEEDS_SAVER : HINT_SAVER_SOUND)
	                  : kind == SET_GAME_SWITCHER ? HINT_RECENT : kind == SET_FOCUS ? HINT_ONE_SYSTEM : kind == SET_GAME_VIDEO ? HINT_VIDEO
	                  : kind == SET_TAP_TO_POWER ? HINT_TAP_TO_POWER : kind == SET_SEARCH_BUTTON ? HINT_SEARCH
	                  : (kind == SET_GAME_VIDEO_AUDIO || kind == SET_VIDEO_DELAY) && pp_setting_locked(ui.set, (enum pp_setting_id)kind) ? HINT_NEEDS_VIDEO
	                  : kind == SET_SLEEP_AFTER ? (pp_setting_locked(ui.set, SET_SLEEP_AFTER) ? HINT_NEEDS_SCREEN_OFF : HINT_FROM_SCREEN_OFF)
	                  : NULL;
	const char *hint = kind == SET_THEME ? theme_hint() : kind == ROW_FILES ? T("Manage files on the card") : kind == ROW_XFER ? T("Copy files over Wi-Fi")
	                 : kind == ROW_SCRAPER ? T("Data: ScreenScraper.fr") : kind == ROW_ROMM ? T("Games from your server") : kind == ROW_CARD ? pp_tr(HINT_CARD)
	                 : kind == ROW_SSH ? ssh_hint : kind == SET_RESUME_GAME ? pp_tr(RESUME_HINT) : what ? pp_tr(what)
	                 : kind == ROW_PORTMASTER ? T("Download over Wi-Fi") : kind == ROW_PICO8 ? pp_tr(HINT_PICO8)
	                 : kind == ROW_RA_RESET ? (atomic_load(&pp_startup.ra_saved) ? T("Saved settings in use") : T("Defaults in use"))
	                 : kind > ROW_HK(PP_HK_HOTKEY) && kind < ROW_HK_RESET && hk_hint[0] ? hk_hint
	                 : net_hint[0] ? net_hint : NULL;
#ifdef PP_HOST
	static char logged_hint[128] = "-"; /* host tests only: a setting row's hint, once a change (never a network row's) */
	if (kind >= 0 && kind < SET_COUNT && strcmp(logged_hint, hint ? hint : "")) {
		snprintf(logged_hint, sizeof logged_hint, "%s", hint ? hint : "");
		pp_log("host settings_hint %s", logged_hint);
	}
#endif
	if (hint) { /* the info icon, a gap, the hint: HINT_COLS columns before the text; a long one in the smaller font */
		const int room = (FOOT_COLS - HINT_COLS) * BODY_CW;
		const struct pp_font *f = pp_layout_line_font((int)pp_text_cols(hint), room);
		pp_ui_info_icon(TEXT_X, LAY.set.hint_y, LAY.lh, ROLE.text_dim);
		pp_text_fit(f, TEXT_X + HINT_COLS * BODY_CW, LAY.set.hint_y + (pp_font_body.h - f->h) / 2, room / f->w, hint, strlen(hint),
		            ROLE.text_dim);
	}
	draw_footer(kind == ROW_RA_MENU || kind == ROW_WIFI || kind == ROW_FILES || kind == ROW_XFER || kind == ROW_UPDATE || kind == ROW_ABOUT ||
	                        row_page(kind) || kind == ROW_INPUT_TEST || kind == ROW_SCRAPER || kind == ROW_ROMM || kind == ROW_CHEEVOS || kind == ROW_PICO8
	                        || kind == ROW_BT || kind == ROW_TAILSCALE || kind == ROW_SYNCTHING
	                        ? T("A Open    B Back") : kind == ROW_RA_RESET ? T("A Reset    B Back")
	            : kind == ROW_PORTMASTER ? T("A Install    B Back")
	            : kind == ROW_HK(PP_HK_HOTKEY) ? T("A Change    B Back") : kind == ROW_HK_RESET ? T("A Reset    B Back")
	            : kind > ROW_HK(PP_HK_HOTKEY) && kind < ROW_HK_RESET ? T("A Change    X Clear    B Back")
	            : kind >= 0 && kind < SET_COUNT && pp_setting_locked(ui.set, (enum pp_setting_id)kind) ? T("B Back")
	            : row_choices(kind) ? pp_tr(CHOICE_ROW_HINTS)
	            : T("Left/Right Change    B Back"));
}

/* About's Memory: MemTotal less MemAvailable of /proc/meminfo, in MB (on the host, the file
 * $PP_PROC_MEMINFO names, and none without it). */
static void read_memory(char *out, size_t len)
{
#ifdef PP_HOST
	const char *path = getenv("PP_PROC_MEMINFO");
#else
	const char *path = "/proc/meminfo";
#endif
	char buf[2048];
	long long total = -1, avail = -1;
	FILE *f = path ? fopen(path, "r") : NULL;
	if (f) {
		size_t n = fread(buf, 1, sizeof buf - 1, f);
		buf[n] = 0;
		fclose(f);
		const char *t = strstr(buf, "MemTotal:"), *a = strstr(buf, "MemAvailable:");
		if (t) total = atoll(t + 9);
		if (a) avail = atoll(a + 13);
	}
	if (total > 0 && avail >= 0 && avail <= total)
		snprintf(out, len, T("%lld MB used of %lld MB"), (total - avail) / 1024, total / 1024);
	else
		snprintf(out, len, "%s", T("Unknown"));
}

/* One About row: its label, and its value on the line beside it, going on to a second line where it
 * is longer (broken where it may that fits, draw.h pp_text_break, or cut there), cut with "..." where it is longer
 * still. Returns the y under it. */
static int about_row(int y, const char *label, const char *value)
{
	const int label_cols = about_label_cols(), x = TEXT_X + label_cols * BODY_CW, cols = FOOT_COLS - label_cols;
	pp_text(&pp_font_body, TEXT_X, y, label, ROLE.text_dim);
	size_t len = strlen(value);
	if ((int)pp_utf8_cols(value, len) <= cols) {
		pp_text(&pp_font_body, x, y, value, ROLE.text);
		return y + LAY.lh;
	}
	size_t next, split = pp_text_break(value, len, (size_t)cols, &next);
	const char *rest;
	if (split) {
		pp_text_n(&pp_font_body, x, y, cols, value, split, ROLE.text);
		rest = value + next;
	} else {
		rest = pp_text_n(&pp_font_body, x, y, cols, value, len, ROLE.text);
	}
	pp_text_fit(&pp_font_body, x, y + LAY.lh, cols, rest, len - (size_t)(rest - value), ROLE.text);
	return y + 2 * LAY.lh;
}

/* Settings > About: the device's name, PaperPlane's version (on an image with its release file), the display, the
 * battery, the memory and the menu's version. */
static void draw_about(void)
{
	draw_title(T("About"));
	const struct pp_battery *b = &ui.bat;
	char bat[96];
	if (b->valid && b->mv > 0)
		snprintf(bat, sizeof bat, "%d%%, %d.%02d V", b->percent, b->mv / 1000, (b->mv % 1000) / 10);
	else if (b->valid)
		snprintf(bat, sizeof bat, "%d%%", b->percent);
	else
		snprintf(bat, sizeof bat, "%s", T("Unknown"));
	const char *values[ABOUT_ROWS] = { pp_cap.device_name, ui.release_version, ui.display_info[0] ? ui.display_info : T("Unknown"),
	                                   bat, ui.memory_info, ui.version_info };
	int y = LIST_Y + LAY.set.text_y;
	for (int i = 0; i < ABOUT_ROWS; i++) {
		if (!values[i][0] && i == 1) continue; /* no release file: no Version row */
		y = about_row(y, pp_tr(g_about_labels[i]), values[i]) + LAY.set.about_gap;
	}
	draw_footer(T("B Back"));
}

static void draw_screen(void);

/* The roles in force (ui_colours.h ROLE): Hangar's until the saved settings are in, and on a launch's and a resume's
 * screens (black, as the game they lead into: Hangar's light text on them); else the theme's roles with Background
 * and Accent colour (theme.h pp_roles_resolve), worked out again only when one of them changes. The theme's roles:
 * its pack's values once read, else those kept in the settings (theme_roles), else Hangar's; a refused pack: Hangar's.
 * Values read that differ from the kept ones go into the settings (theme_roles, theme_font), saved with the next
 * write; Font at Theme takes a new body font at once. Background other than Theme: no background picture. The pack's
 * own game list goes into theme_flip (not saved). */
static void roles_in_force(void)
{
	static struct pp_roles hangar, last_theme;
	static int have_hangar, last_bg = -2, last_ac = -2;
	if (!have_hangar) {
		pp_roles_hangar(&hangar);
		have_hangar = 1;
	}
	struct pp_roles theme = hangar;
	int bg = PP_SET_THEME, ac = PP_SET_THEME;
	if (ui.theme_known && ui.set && !ui.launching[0]) {
		bg = ui.set->background;
		ac = ui.set->accent;
		if (pack_dir()) {
			theme_open(0);
			const int st = pack_state();
			const int own = !strcmp(theme_id(), ui.set->theme); /* not a theme kept while the chosen one is prepared */
			if (st == CR_READY) {
				const struct pp_thm *v = cr_values();
				thm_roles(v, &theme);
				if (own && (!ui.set->theme_roles_ok || memcmp(&ui.set->theme_roles, &theme, sizeof theme))) {
					ui.set->theme_roles = theme;
					ui.set->theme_roles_ok = 1;
				}
				if (own) {
					const struct shf_values *sv = cr_shelf(NULL);
					ui.set->theme_flip = sv && sv->v[SHF_FLIP] == SHF_FLIP_DEFAULT;
				}
				if (own && ui.set->theme_font != v->v[THM_FONT_BODY]) {
					ui.set->theme_font = v->v[THM_FONT_BODY];
					if (ui.set->font == PP_SET_THEME) pp_fonts_select(pp_ui_body_font());
				}
			} else if (st != CR_REFUSED && own && ui.set->theme_roles_ok) {
				theme = ui.set->theme_roles;
			}
		}
		cr_plain_background(bg != PP_SET_THEME);
	}
	if (bg == last_bg && ac == last_ac && !memcmp(&theme, &last_theme, sizeof theme)) return;
	struct pp_roles r;
	pp_roles_resolve(&theme, bg, ac, &r);
	pp_roles_use(&r);
	last_theme = theme;
	last_bg = bg;
	last_ac = ac;
}

/* The pack's chrome items (the background picture or tile, the title font) are wanted: once the pack's home view has
 * its first screen up, or at once where the home view is not the pack's own or another screen shows. So they never
 * hold up the home view's pictures at boot. */
static int chrome_items_wanted(void)
{
	return !carousel_home() || cr_shown() || !(art_view() || art_waiting());
}

/* A home entry's key for its pictures (n systems, then Settings: NULL), i going round. */
static const char *home_entry_key(int i, int n)
{
	i = ((i % (n + 1)) + n + 1) % (n + 1);
	return i < n ? pp_startup.systems[i]->sys->key : NULL;
}

/* The per-system picture of the screen on show (carousel.h cr_system_background): on a list or grid home view's
 * systems page the selected entry's (its neighbours' read ahead first: they never let go of the one on show), on a game
 * list its system's; NULL for none, or not in yet (*waiting 1). */
static const uint32_t *screen_system_background(int *waiting)
{
	*waiting = 0;
	const int v = home_view(), own = !ui.settings_open && !over_menu() && !pp_ui_picker_on();
	if (own && ui.depth == 0 && (v == HV_LIST || v == HV_GRID)) {
		const int n = pp_ui_systems_known() ? pp_startup.n_systems : 0;
		for (int d = -1; n && d <= 1; d += 2) cr_system_background_ahead(home_entry_key(ui.sys_sel + d, n), 1);
		return n ? cr_system_background(home_entry_key(ui.sys_sel, n), 1, waiting) : NULL;
	}
	return own && ui.depth > 0 ? cr_system_background(ui.stack[0]->sys->key, 0, waiting) : NULL;
}

/* The chrome in force (chrome.h), after roles_in_force: Hangar's (with the background role's colour) for a Hangar
 * theme, on the TV, while launching and until a theme's pack values are read; then the theme's values, its background
 * picture or tile once in (Background at Theme; on a list or grid home view's systems page the selected entry's own
 * picture, else its home picture, where it has them; on a game list its system's own picture), and its title font
 * once in. A per-system picture not in yet: the theme's own until it is (a cut). No pack code runs for a Hangar
 * theme. */
static void chrome_sync(void)
{
	const char *dir = ui.theme_known && ui.set && !ui.launching[0] ? pack_dir() : NULL;
	if (!dir || pack_state() != CR_READY) {
		g_bg_picture = 0;
		pp_chrome_use(NULL);
		pp_chrome_background_use(NULL, 0, 0, 0);
		g_title.font = NULL;
		g_title.upper = 0;
		return;
	}
	pp_chrome_use(cr_values());
	cr_text_size(ui.set->text_size == 1);
	if (chrome_items_wanted()) cr_chrome_request();
	int w = 0, h = 0, tile = 0, waiting;
	const uint32_t *px = screen_system_background(&waiting);
	if (px) w = pp_screen.w, h = pp_screen.h;
	else if (ui.depth == 0 && (home_view() == HV_LIST || home_view() == HV_GRID) && !ui.settings_open && !over_menu() &&
	         !pp_ui_picker_on())
		px = cr_home_background(&w, &h);
	if (!px) px = cr_background(&w, &h, &tile);
	pp_chrome_background_use(px, w, h, tile);
	g_bg_picture = px != NULL;
	g_title.font = cr_title_font(&g_title.upper);
}

static int moved_title_left(int games);

/* The text items a theme moves out of the title bar (carousel.h cr_item_placed) on the screen draw_screen draws: 0 the
 * systems page as a list or a grid, 1 a game list (every state of one), -1 any other screen. */
static int items_screen(void)
{
	if (ui.overlay == OV_POWERING || ui.launching[0] || ui.busy[0] || start_black() || pp_ui_picker_on() || over_menu() ||
	    ui.settings_open || art_view() || art_waiting())
		return -1;
	return ui.depth > 0;
}

/* Every screen but the first frame. The title line along the bottom of the title bar goes on last,
 * and only once the saved choice is known, so that it never shows in another colour first.
 * The first frame (pp_ui_first_frame, drawn before the card is read) has none, and runs none
 * of this. */
static void ui_draw(void);

void pp_ui_draw(void)
{
	shelf_frame_begin();
	ui_draw();
	shelf_frame_end();
}

static void ui_draw(void)
{
	screen_layout();
	focus_sync();
	card_row_sync();
	find_sync();
	roles_in_force();
	chrome_sync();
	if (!shelf_on() && !ui.launching[0]) shelf_left(); /* the cover cache's queue is the folder on show's */
	if (oz_draw()) return; /* a frame of a Shelf's opening zoom or of its exit */
	if (pp_sw_exit_running()) { /* leaving Recent games for a game: the zoom or the fade */
		pp_sw_exit_draw();
		return;
	}
	if (ui.launching[0] && !ui.resuming && ui.launch_dark) { /* after a launch's fade: black, or Starting fading in */
		const int dark = ui.launch_dark;
		if (dark == 1) {
			pp_fill(0, 0, pp_screen.w, pp_screen.h, 0x000000);
			return;
		}
		ui.launch_dark = 0;
		pp_ui_draw();
		ui.launch_dark = dark;
		pp_sw_box_fade_screen();
		return;
	}
	pp_marquee_begin(pp_now_ms()); /* a cut name drawn in this frame scrolls (draw.h) */
	pv_syn_begin(pp_now_ms());     /* and a synopsis drawn in it (preview.h) */
	if (ui.launching[0] || art_view() || art_waiting() || start_black()) { /* no title bar: none of its Wi-Fi icon, mark or line */
		draw_screen();
		art_hold_check();
		return;
	}
	art_hold_check();
	/* A clock or status the theme placed elsewhere on this screen, or hid, is left out of the title bar (its title gets
	 * the room); the placed ones are drawn by draw_screen (draw_moved), from the clock as it is now. */
	const int isc = items_screen();
	const int clock_out = isc >= 0 && (cr_item_placed(isc ? TI_GAMES_CLOCK : TI_HOME_CLOCK, isc) || cr_item_hidden(isc ? TI_GAMES_CLOCK : TI_HOME_CLOCK));
	g_title_status = !(isc >= 0 && (cr_item_placed(isc ? TI_GAMES_STATUS : TI_HOME_STATUS, isc) || cr_item_hidden(isc ? TI_GAMES_STATUS : TI_HOME_STATUS)));
	g_moved = isc >= 0 && cr_items_placed(isc) ? isc : -1;
	snprintf(g_moved_clock, sizeof g_moved_clock, "%s", ui.osd[0] ? ui.osd : ui.clock);
	g_moved_clock_message = ui.osd[0] != 0;
	g_title_left = g_moved >= 0 ? moved_title_left(g_moved) : INT_MAX;
	/* The Wi-Fi icon goes between the battery and the clock. draw_title is the first frame's
	 * own code and draws neither: two spaces after the clock (or the message shown there)
	 * leave the room, and the icon is drawn in it afterwards. Nothing changes without one.
	 * A test boot's mark (testlog.h), the same way: MARK_PAD before the clock (or the message, or
	 * with neither, in their place) leaves the room, and TEST is drawn in it afterwards, in the
	 * title's own colour; the title is what gets shorter. Never on the first frame, which runs
	 * none of this. Nothing changes without the word. */
	enum pp_wifi_icon icon = g_title_status ? pp_wifi_icon_for(wifi_now()) : ICON_NONE;
	int mark = g_title_status && pp_testlog;
	char clock[sizeof ui.clock], osd[sizeof ui.osd];
	memcpy(clock, ui.clock, sizeof clock);
	memcpy(osd, ui.osd, sizeof osd);
	if (clock_out) ui.clock[0] = ui.osd[0] = 0;
	/* The Bluetooth icon the same way: two more spaces, and it goes left of the Wi-Fi fan (centred between the clock
	 * and the fan: 13 px each side at step 1), or alone in the fan's place (centred in its 17 px). */
	enum pp_bt_icon bt = g_title_status ? bt_icon() : BT_ICON_NONE;
	/* A scraper run in the background (scraper.h): its count and its icon before the clock, the icon in two columns
	 * and a column's gap after it; the icon alone where the count would leave the title fewer than SCR_TITLE_MIN
	 * columns. */
	char scount[24] = "", spre[24] = "";
	int scr = g_title_status && scr_shown(scount, sizeof scount);
	if (scr) {
		int room = (LAY.title.w - 2 * TEXT_X) / BODY_CW - (int)pp_text_cols(ui.osd[0] ? osd : clock) - SCR_RIGHT_COLS;
		if ((int)strlen(scount) + 1 + 3 > room - SCR_TITLE_MIN) scount[0] = 0;
		snprintf(spre, sizeof spre, "%.16s%s   ", scount, scount[0] ? " " : "");
	}
	if (icon != ICON_NONE || mark
	    || bt != BT_ICON_NONE || scr
	) {
		const char *pre = mark ? MARK_PAD : "", *post = icon != ICON_NONE ? "  " : "";
		if (bt != BT_ICON_NONE) post = icon != ICON_NONE ? "    " : "  ";
		if (ui.osd[0]) snprintf(ui.osd, sizeof ui.osd, "%s%s%.29s%s", pre, spre, osd, post);
		else snprintf(ui.clock, sizeof ui.clock, "%s%s%.13s%s", pre, spre, clock_out ? "" : clock, post);
	}
	draw_screen();
	g_moved = -1;
	g_title_status = 1;
	g_title_left = INT_MAX;
	if (ui.overlay != OV_NONE) { /* a dialog over the list */
		pp_marquee_hide();
		pv_syn_hide();
	}
	if (icon != ICON_NONE || mark
	    || bt != BT_ICON_NONE || scr
	) {
		int rx = LAY.title.x + LAY.title.w - TEXT_X; /* as draw_title counts from the right */
		if (ui.bat.valid) {
			char pct[8];
			snprintf(pct, sizeof pct, "%d%%", ui.bat.percent);
			rx -= (int)strlen(pct) * BODY_CW + BATT_GAP + BATT_W + CLOCK_GAP;
		}
		/* The padded text's start, as draw_title placed it (the mark's room is its first columns). */
		int text_x = rx - (int)pp_text_cols(ui.osd[0] ? ui.osd : ui.clock) * BODY_CW;
		/* 12 px after the clock, 9 px before the battery (at step 1; scaled with the icons). */
		if (icon != ICON_NONE) draw_wifi_icon(icon, rx - 12 * LAY.status_scale, LAY.title.y + LAY.status_icon_y);
		if (bt != BT_ICON_NONE) {
			const int s = LAY.status_scale, room = icon != ICON_NONE ? 4 * BODY_CW - 12 * s : 17 * s;
			const int at = icon != ICON_NONE ? rx - 4 * BODY_CW : rx - 12 * s; /* the room's left edge */
			draw_bt_icon(bt, at + (room - BT_ICON_W * s) / 2, LAY.title.y + LAY.status_icon_y);
		}
		if (mark) pp_text(&pp_font_body, text_x + MARK_GAP, LAY.title.y + LAY.status_text_y, MARK_TEXT, ROLE.text);
		if (scr) { /* after the mark's room and the count: centred in its two columns */
			int at = text_x + ((mark ? (int)strlen(MARK_PAD) : 0) + (scount[0] ? (int)strlen(scount) + 1 : 0)) * BODY_CW;
			draw_scr_icon(at + (2 * BODY_CW - SCR_ICON_W * LAY.status_scale) / 2, LAY.title.y + LAY.status_icon_y);
		}
	}
	memcpy(ui.clock, clock, sizeof clock);
	memcpy(ui.osd, osd, sizeof osd);
	if (ui.theme_known) pp_chrome_title_line(LAY.title.x, LAY.title.y, LAY.title.w, LAY.title.h, LAY.accent_h);
}

void pp_ui_set_wifi(const struct pp_wifi_summary *s) { ui.wifi = *s; }

/* The question dialog (layout.h pp_layout.dialog): a question in the title font, a line ("": none), the hints, centred. */
static void draw_question(const char *q, const char *what, const char *hints)
{
	const struct pp_rect *d = &LAY.dialog;
	const int qn = (int)pp_text_cols(q), wn = (int)pp_text_cols(what), hn = (int)pp_text_cols(hints);
	pp_chrome_dialog(d->x, d->y, d->w, d->h);
	const struct pp_font *tf = title_font(qn, d->w - 32), *lf = pp_layout_line_font(wn, d->w - 32);
	const int qy = what[0] ? LAY.dialog_row_y[0] : (LAY.dialog_row_y[0] + LAY.dialog_row_y[1]) / 2;
	pp_text(tf, d->x + (d->w - qn * tf->w) / 2, d->y + qy, q, ROLE.text);
	pp_text(lf, d->x + (d->w - wn * lf->w) / 2, d->y + LAY.dialog_row_y[1], what, ROLE.text_dim);
	pp_hints_draw(&pp_font_body, d->x + (d->w - hn * BODY_CW) / 2, d->y + LAY.dialog_row_y[2], hn, hints, hint_button(), ROLE.text_dim);
}

/* "Preparing theme" (OV_THEME_PREP) in the question dialog: the title, the converter's progress as a bar on the line's
 * row and its percentage on the hints' row. */
static void draw_theme_prep(void)
{
	const struct pp_rect *d = &LAY.dialog;
	const int pct = ui.set ? pp_tdir_progress(ui.set->theme) : -1;
#ifdef PP_HOST
	if (pct != g_prep_drawn) pp_log_event("theme_prep_host", "pct=%d", pct);
#endif
	g_prep_drawn = pct;
	const char *t = T("Preparing theme");
	const int tn = (int)pp_text_cols(t), bw = d->w - 32, done = pct > 0 ? bw * pct / 100 : 0;
	pp_chrome_dialog(d->x, d->y, d->w, d->h);
	const struct pp_font *tf = title_font(tn, bw);
	pp_text(tf, d->x + (d->w - tn * tf->w) / 2, d->y + LAY.dialog_row_y[0], t, ROLE.text);
	const int by = d->y + LAY.dialog_row_y[1] + (LAY.lh - LAY.files.bar_h) / 2;
	pp_fill(d->x + 16, by, bw, LAY.files.bar_h, ROLE.line);
	pp_fill(d->x + 16, by, done, LAY.files.bar_h, ROLE.accent);
	char p[8];
	snprintf(p, sizeof p, "%d%%", pct > 0 ? pct : 0);
	const int pn = (int)pp_text_cols(p);
	pp_text(&pp_font_body, d->x + (d->w - pn * BODY_CW) / 2, d->y + LAY.dialog_row_y[2], p, ROLE.text_dim);
}

/* A chosen theme's artwork message (OV_THEME_USES) in the question dialog. */
static void draw_theme_uses(void)
{
	const struct pp_rect *d = &LAY.dialog;
	const char *hints = T("A OK");
	char lines[USES_LINES_MAX][128];
	const int count = uses_lines(g_uses_kind, lines), pitch = uses_pitch(count), hn = (int)pp_text_cols(hints);
	pp_chrome_dialog(d->x, d->y, d->w, d->h);
	for (int i = 0; i < count; i++) {
		const char *line = lines[i];
		const int n = (int)pp_text_cols(line);
		const struct pp_font *lf = pp_layout_line_font(n, d->w - 32);
		pp_text(lf, d->x + (d->w - n * lf->w) / 2, d->y + LAY.dialog_row_y[2] - (count - i) * pitch, line, ROLE.text);
	}
	pp_hints_draw(&pp_font_body, d->x + (d->w - hn * BODY_CW) / 2, d->y + LAY.dialog_row_y[2], hn, hints, hint_button(), ROLE.text_dim);
}

/* The clock and the status as the moved ones show them (status: 24 bytes). */
static struct cr_chrome moved_chrome(char *status)
{
	struct cr_chrome ch = ab_chrome(status, "");
	ch.clock = g_moved_clock;
	ch.clock_message = g_moved_clock_message;
	return ch;
}

/* The clock and the status the theme placed on this screen (items_screen), under any dialog. */
static void draw_moved(void)
{
	if (g_moved < 0) return;
	char status[24];
	struct cr_chrome ch = moved_chrome(status);
	cr_items_status(&ch, g_moved, ROLE.text_dim);
}

/* The leftmost x of what the theme placed in the title bar of this screen (INT_MAX: nothing): the clock, the status,
 * a game list's name and place. */
static int moved_title_left(int games)
{
	char status[24], place[32] = "", name[300] = "";
	struct cr_chrome ch = moved_chrome(status);
	const int n = games ? view_count() : 0;
	if (n > 0) {
		int *sel, *top;
		size_t shown;
		int is_dir;
		view_cursor(&sel, &top);
		const int i = *sel < 0 ? 0 : *sel >= n ? n - 1 : *sel;
		const char *nm = view_name(i, &shown, &is_dir);
		snprintf(name, sizeof name, "%.*s", (int)shown, nm);
		snprintf(place, sizeof place, "%d/%d", i + 1, n);
	}
	return cr_items_title_left(games, LAY.title.h, &ch, name, place);
}

static void draw_screen(void)
{
	char title[300];
	theme_refused_log();
	/* The background picture or tile under every screen but those that draw their whole frame themselves (the
	 * launch's and the resume's black screens, the start's black, the pack's own home views). */
	if (ui.launching[0] || start_black() || art_view() || art_waiting()) pp_fill(0, 0, pp_screen.w, pp_screen.h, ROLE.background);
	else pp_chrome_background();

	if (ui.overlay == OV_POWERING) {
		draw_home_title();
		draw_center(ui.restarting ? T("Restarting...") : T("Powering off..."), NULL, NULL);
		draw_foot_bar();
		return;
	}
	if (ui.launching[0] && ui.resuming) {
		draw_resuming();
		return;
	}
	if (ui.launching[0]) {
		draw_starting();
		return;
	}
	const int checking = pp_gc_checking() && pp_ui_systems_known(); /* while running; the start's screens say it themselves */
	if (ui.busy[0] || checking) {
		draw_home_title();
		draw_center(checking ? T("Checking card...") : ui.busy, NULL, NULL);
		draw_foot_bar();
		return;
	}
	int card = atomic_load(&pp_startup.card);
	int ready = pp_ui_systems_known();

	if (start_black()) {
		pp_fill(0, 0, pp_screen.w, pp_screen.h, 0x000000);
		return;
	}
	if (g_lpick.on) {
		draw_langpick();
	} else if (g_pick.on) {
		draw_picker();
	} else if (g_fpick.on) {
		draw_focuspick();
	} else if (pp_sw_active()) {
		draw_title(pp_tr(SW_TITLE));
		pp_sw_draw();
		draw_footer(pp_sw_hints());
	} else if (pp_fnd_active()) {
		draw_find();
	} else if (ui.settings_open) {
		draw_settings();
	} else if (art_view()) {
		draw_artbook(); /* the whole screen: no title bar, its own clock and status */
		boot_list_log("home", pp_startup.n_systems);
	} else if (art_waiting()) {
		draw_artbook_waiting();
	} else if (ui.depth == 0 && ui.focus && card != CARD_MOUNT_FAILED) { /* its list not pushed yet (focus_sync) */
		draw_title(ui.focus->title);
		draw_center(pp_gc_checking() ? T("Checking card...") : T("Reading..."), NULL, NULL);
		draw_footer("");
	} else if (ui.depth == 0) {
		draw_home_title();
		if (card == CARD_MOUNT_FAILED) {
			draw_center(TXT_CANNOT_READ, "Check the card on a computer.", NULL);
			draw_footer(start_hints());
		} else if (!ready) {
			draw_center(pp_gc_checking() ? T("Checking card...") : T("Reading the card..."), NULL, NULL);
			draw_footer("");
		} else if (pp_startup.n_systems == 0) {
			draw_no_games();
			draw_footer(start_hints());
		} else if (grid_view()) {
			draw_grid();
			boot_list_log("home", pp_startup.n_systems);
		} else {
			draw_list();
			boot_list_log("home", pp_startup.n_systems);
		}
	} else {
		struct pp_dir *d = ui.stack[ui.depth - 1];
		const int floor = ui.depth == focus_floor(); /* the focused system's list: no B */
		const char *leaf = strrchr(d->path, '/');
		leaf = leaf ? leaf + 1 : d->path;
		snprintf(title, sizeof title, "%s", ui.depth == 1 ? pp_system_title(d->sys) : leaf);
		draw_title(title);
		switch (atomic_load(&d->state)) {
		case DIR_READY:
			if (d->list.count == 0 && floor) { /* as the home screen says with no games */
				draw_no_games();
				draw_footer(start_hints());
			} else if (d->list.count == 0) {
				draw_center(T("This folder is empty"), NULL, NULL);
				draw_footer(T("B Back"));
			} else if (shelf_on()) {
				draw_shelf();
			} else {
				draw_list();
			}
			if (floor) boot_list_log("focus", (int)d->list.count);
			break;
		case DIR_FAILED:
			draw_center(T("Failed to open folder"), NULL, NULL);
			draw_footer(floor ? start_hints() : T("B Back"));
			break;
		default: {
			char msg[64];
			unsigned got = atomic_load(&d->progress);
			if (got) snprintf(msg, sizeof msg, T("Reading... %u"), got);
			else snprintf(msg, sizeof msg, "%s", T("Reading..."));
			draw_center(msg, NULL, NULL);
			draw_footer(floor ? "" : T("B Back"));
		}
		}
	}
	draw_moved();
	if (ui.overlay == OV_POWER) {
		const struct pp_rect *d = &LAY.power;
		int ty = d->y + LAY.power_row_y[0], hy = d->y + LAY.power_row_y[1];
		pp_chrome_dialog(d->x, d->y, d->w, d->h);
		const char *q = T("Power off?"), *power_hints = T("A Yes     X Restart     B No");
		const int qn = (int)pp_text_cols(q), hn = (int)pp_text_cols(power_hints);
		const struct pp_font *tf = title_font(qn, d->w - 32);
		pp_text(tf, d->x + (d->w - qn * tf->w) / 2, ty + (pp_font_title.h - tf->h) / 2, q, ROLE.text);
		pp_hints_draw(&pp_font_body, d->x + (d->w - hn * BODY_CW) / 2, hy, hn, power_hints, hint_button(), ROLE.text_dim);
	}
	if (ui.overlay == OV_RA_RESET) draw_question(T("Reset RetroArch settings?"), T("Saved settings, overrides and remaps go."), T("A Yes     B No"));
	if (ui.overlay == OV_HK_CAPTURE) draw_question(pp_hk_label((enum pp_hk)ui.hk_row), T("Press a button"), T("B Cancel"));
	if (ui.overlay == OV_HK_CONFLICT) {
		char q[96], what[128];
		snprintf(q, sizeof q, T("%s in use"), pp_hk_value_name(ui.hk_btn));
		snprintf(what, sizeof what, T("Used by %s"), pp_hk_label((enum pp_hk)ui.hk_other));
		draw_question(q, what, T("A Swap    B Cancel"));
	}
	if (ui.overlay == OV_HK_RESET) draw_question(T("Reset hotkeys?"), T("All hotkeys go back to their defaults."), T("A Yes     B No"));
	if (ui.overlay == OV_THEME_PREP) draw_theme_prep();
	if (ui.overlay == OV_THEME_USES) draw_theme_uses();
	if (ui.overlay == OV_CARD) draw_question(pp_tr(TXT_CARD_ASK), "", T("A Yes     B No"));
	if (ui.overlay == OV_SW_LOSE) draw_question(T("Quit this game?"), T("Unsaved progress will be lost."), T("A Yes     B No"));
}

void pp_ui_first_frame(void)
{
	snprintf(ui.display_info, sizeof ui.display_info, "%dx%d", pp_screen.w, pp_screen.h);
	ui.first_ms = pp_now_ms();
	pp_fill(0, 0, pp_screen.w, pp_screen.h, 0x000000); /* black, no text: the settings decide what comes next */
}

int pp_ui_is_loading(void)
{
	if (ui.settings_open || pp_ui_picker_on()) return 0;
	if (ui.depth == 0) return !pp_ui_systems_known() || (ui.focus && atomic_load(&pp_startup.card) == CARD_READY);
	int st = atomic_load(&ui.stack[ui.depth - 1]->state);
	return st == DIR_NEW || st == DIR_QUEUED;
}

int pp_ui_calm(void)
{
	if (!ui.theme_known || !pp_ui_systems_known() || pp_ui_picker_on()) return 0;
	if (ui.overlay != OV_NONE || ui.launching[0] || ui.busy[0] || ui.resuming || pp_ui_is_loading() || pp_ui_animating())
		return 0;
	return !ui.settings_open || settings_on_show();
}

void pp_ui_bind_settings(struct pp_settings *s) { ui.set = s; }
void pp_ui_settings_loaded(void)
{
	ui.theme_known = 1;
	ui.focus = pp_focus_system(ui.set); /* the worker read the same file: its folder alone (focus_sync) */
	/* The first start: the language list, then the theme picker; a settings file without a theme line: the picker. */
	if (!pp_startup.theme_saved && (pp_startup.language_saved || !langpick_open())) picker_open(0);
	theme_open(1); /* a theme with a pack: its values read now, on the loader thread, while the card's systems are read */
}
/* "Preparing theme" closed: its build ended, or the converter stopped. */
static void theme_box_close(void)
{
	ui.overlay = OV_NONE;
#ifdef PP_HOST
	pp_log_event("theme_box_host", "box=none key=none");
#endif
}

static int theme_boxes_poll(void);
int pp_ui_themes_poll(void)
{
	struct pp_tdir_done d;
	int any = 0;
	while (pp_tdir_poll(&d)) {
		any = 1;
		if (pp_testlog && d.result == TDIR_BUILT)
			pp_log_event("theme_build", "id=%s ms=%d ok=1 exit=%d", d.id, d.ms, d.exit);
		else if (pp_testlog && d.result == TDIR_REFUSED)
			pp_log_event("theme_build", "id=%s ms=%d ok=0 exit=%d why=%s", d.id, d.ms, d.exit, pp_tdir_reason_word(d.reason));
		else if (pp_testlog && d.result == TDIR_CURRENT)
			pp_log_event("theme_check", "id=%s ms=%d current=1", d.id, d.ms);
		if (ui.set && !strcmp(d.id, ui.set->theme)) {
			g_prep_want = 0;
			if (ui.overlay == OV_THEME_PREP) theme_box_close();
		}
		if (!ui.set || strcmp(d.id, ui.set->theme) || d.result == TDIR_STOPPED) continue; /* another theme's, or ended */
		g_keep[0] = 0; /* the chosen theme from the next frame: its build, or Hangar - List's look when refused */
		if (d.result != TDIR_CURRENT && !strcmp(cr_dir(), pp_theme_dir(d.id))) cr_close(); /* the old build let go */
	}
	return theme_boxes_poll() | any;
}

/* The boxes of the theme chosen in Settings (theme_chosen): "Preparing theme" once the converter runs for it, redrawn
 * at each larger percent; its artwork message once its values are read, when it declares one, it is in force (not
 * refused, not on the TV) and Settings is still open. 1 when the screen changes. */
static int theme_boxes_poll(void)
{
	if (!ui.set) return 0;
	const char *id = ui.set->theme;
	if (ui.overlay == OV_THEME_PREP) {
		if (!pp_tdir_preparing(id)) { /* its job dropped (themes_dir.h pp_tdir_stop) */
			g_prep_want = 0;
			theme_box_close();
			return 1;
		}
		return pp_tdir_progress(id) != g_prep_drawn;
	}
	if (g_prep_want && ui.overlay == OV_NONE && ui.settings_open && pp_tdir_building(id)) {
		theme_prep_show();
		return 1;
	}
	if (!g_uses_want[0]) return 0;
	if (!ui.settings_open || strcmp(g_uses_want, id)) {
		g_uses_want[0] = 0;
		return 0;
	}
	if (ui.overlay != OV_NONE || pp_tdir_preparing(id)) return 0;
	if (strcmp(theme_id(), id)) { /* the theme drawn before it, while it is prepared; else refused or absent */
		if (!g_keep[0]) g_uses_want[0] = 0;
		return 0;
	}
	const int st = pack_state();
	if (st == CR_REFUSED) g_uses_want[0] = 0;
	if (st != CR_READY) return 0;
	g_uses_want[0] = 0;
	const int u = cr_values()->v[THM_USES];
	if (u <= THM_USES_NONE || u >= THM_USES_COUNT) return 0;
	g_uses_kind = u;
	ui.overlay = OV_THEME_USES;
#ifdef PP_HOST
	pp_log_event("theme_box_host", "box=uses id=%s uses=%s", id, thm_words_uses[u]);
#endif
	return 1;
}

int pp_ui_themes_idle_wanted(void)
{
	if (g_tdir_idle_done || !ui.theme_known || !ui.set || g_on_tv) return 0;
	const char *id = ui.set->theme;
	return !pp_theme_is_builtin(id) && !pp_theme_absent(id) && !pp_tdir_preparing(id);
}

void pp_ui_themes_idle(void)
{
	if (!pp_ui_themes_idle_wanted()) return;
	g_tdir_idle_done = 1;
	pp_tdir_prepare(ui.set->theme, pp_screen.w, pp_screen.h, pp_worker_wake_ui);
}

void pp_ui_themes_stop(void)
{
	if (ui.set && pp_tdir_preparing(ui.set->theme)) g_tdir_idle_done = 0; /* again once idle after the game */
	pp_tdir_stop();
}

int pp_ui_in_settings(void) { return ui.settings_open; }
int pp_ui_in_list(void) { return (ui.depth > 0 || pp_fnd_active()) && !ui.settings_open; }
int pp_ui_search_typing(void) { return pp_fnd_active() && !pp_fnd_listing() && !pp_sw_active() && ui.overlay == OV_NONE; }
int pp_ui_focused(void) { return ui.focus != NULL; }
int pp_ui_power_asking(void) { return ui.overlay == OV_POWER; }
void pp_ui_card_ask(int on)
{
	if (on) ui.overlay = OV_CARD;
	else if (ui.overlay == OV_CARD) ui.overlay = OV_NONE;
}
int pp_ui_card_asking(void) { return ui.overlay == OV_CARD; }
int pp_ui_can_ask(void) { return pp_ui_calm() && !over_menu(); }
void pp_ui_card_switch(int to) { ui.card_to = to; }
void pp_ui_set_battery(const struct pp_battery *b) { ui.bat = *b; }
void pp_ui_set_clock(const char *text) { snprintf(ui.clock, sizeof ui.clock, "%s", text); }
void pp_ui_set_display_info(const char *text) { snprintf(ui.display_info, sizeof ui.display_info, "%s", text); }
void pp_ui_set_version_info(const char *text) { snprintf(ui.version_info, sizeof ui.version_info, "%s", text); }
void pp_ui_set_osd(const char *text, uint64_t until_ms) { (void)until_ms; snprintf(ui.osd, sizeof ui.osd, "%s", text); }
void pp_ui_osd_expired(void) { ui.osd[0] = 0; }
void pp_ui_banner(const char *text)
{
	snprintf(ui.banner, sizeof ui.banner, "%s", text);
	ui.toast = 0;
#ifdef PP_HOST
	pp_log("host banner %s", ui.banner); /* the tests read what the footer says */
#endif
}
void pp_ui_toast(const char *text)
{
	pp_ui_banner(text);
	ui.toast = 1;
}
void pp_ui_toast_expired(const char *text)
{
	if (ui.toast && !strcmp(ui.banner, text)) ui.banner[0] = 0;
	ui.toast = 0;
}
void pp_ui_launching(const char *title) { snprintf(ui.launching, sizeof ui.launching, "%s", title); }
void pp_ui_resuming(const char *title, const char *system)
{
	pp_ui_launching(title);
	snprintf(ui.resume_system, sizeof ui.resume_system, "%s", system ? system : "");
	ui.resuming = 1;
}
void pp_ui_resume_picture(const struct pp_resume_screen *pic) { ui.resume_pic = pic; }
void pp_ui_resume_quiet(int quiet) { ui.resume_quiet = quiet; }
void pp_ui_resume_box(int on) { ui.resume_box = on; }
void pp_ui_launch_dark(int dark) { ui.launch_dark = dark; }
void pp_ui_switcher_close(void)
{
	if (!pp_sw_active()) return;
	pp_sw_close();
	pp_log_event("switcher_close", "why=launch");
}
pp_px *pp_ui_drawn_apart(void)
{
	pp_px *under = malloc((size_t)pp_screen.w * (size_t)pp_screen.h * sizeof *under), *keep = pp_frame;
	if (!under) return NULL;
	pp_frame = under;
	pp_ui_draw();
	pp_frame = keep;
	return under;
}
int pp_ui_switcher_leave(int zoom, const struct pp_resume_screen *pic)
{
	int rc = -1;
	if (pp_sw_active()) {
		pp_sw_exit_hold(zoom, pic); /* the selected picture left out for a zoom */
		rc = pp_sw_exit_take(pp_ui_drawn_apart());
	}
	pp_ui_switcher_close();
	return rc;
}
int pp_ui_switcher_game(const struct pp_launch_req *req, const struct pp_resume_screen *pic, int lose)
{
	static struct pp_recent_entry cur;
	memset(&cur, 0, sizeof cur);
	snprintf(cur.rom, sizeof cur.rom, "%s", req->rom);
	snprintf(cur.system, sizeof cur.system, "%s", req->sys->key);
	screen_layout();
	focus_sync();
	ui.overlay = OV_NONE;
	ui.banner[0] = 0;
	ui.sw_lose = lose;
	pp_sw_open_game(pp_games_root(), pp_worker_wake_ui, ui.focus ? 1u << (ui.focus - pp_systems) : PP_SW_ALL, &cur, req->sys,
	                req->title, pic);
	if (!pp_sw_in_game()) return -1;
	pp_sw_enter_hold(pic);
	if (pp_sw_exit_take(pp_ui_drawn_apart()) == 0) return 0;
	pp_sw_close();
	return -1;
}
void pp_ui_switcher_entering(void)
{
	pp_sw_enter_redraw(pp_ui_drawn_apart);
}
void pp_ui_switcher_quit(void)
{
	ui.overlay = OV_NONE;
	pp_sw_close();
}

int pp_ui_switcher_back(const struct pp_resume_screen *pic)
{
	ui.overlay = OV_NONE;
	pp_sw_exit_hold_game(pic);
	const int rc = pp_sw_exit_take(pp_ui_drawn_apart());
	pp_sw_close();
	return rc;
}
void pp_ui_launch_done(void)
{
	ui.launching[0] = 0;
	ui.resuming = 0;
	ui.resume_pic = NULL;
	ui.resume_quiet = 0;
	ui.resume_box = 0;
	ui.launch_dark = 0;
}
void pp_ui_busy(const char *text) { snprintf(ui.busy, sizeof ui.busy, "%s", text ? text : ""); }
void pp_ui_powering_off(void) { ui.overlay = OV_POWERING; }
void pp_ui_restarting(void) { ui.overlay = OV_POWERING; ui.restarting = 1; }
void pp_ui_repeating(int repeating) { ui.repeating = repeating; }

/* FNV-1a over the state a key can move. */
static unsigned long long sig_mix(unsigned long long h, long long v)
{
	for (int i = 0; i < 8; i++) {
		h ^= (unsigned long long)((v >> (8 * i)) & 0xff);
		h *= 1099511628211ull;
	}
	return h;
}

unsigned long long pp_ui_nav_sig(void)
{
	if (pp_wsc_active() || pp_bsc_active() || pp_fsc_active() || pp_xsc_active() || pp_usc_active() || pp_nsc_active() ||
	    pp_ssc_active() || pp_rsc_active() || pp_csc_active() || pp_p8s_active() || pp_itest_active() || pp_sw_active())
		return 0;
	int *sel = &ui.sys_sel, *top = &ui.sys_top;
	if (ui.depth > 0) view_cursor(&sel, &top);
	long long v[] = { ui.overlay, ui.settings_open, ui.about_open, ui.set_tab, SET_SEL, ui.time_auto, ui.ssh,
	                  ui.depth, ui.sys_sel, *sel, ui.depth > 0 ? (long long)(uintptr_t)ui.stack[ui.depth - 1] : 0,
	                  g_pick.on, g_pick.sel, g_lpick.on, g_lpick.sel, g_fpick.on, g_fpick.sel, g_choice.on, g_choice.sel };
	long long find[FND_NAV];
	unsigned long long h = 1469598103934665603ull;
	for (size_t i = 0; i < sizeof v / sizeof v[0]; i++) h = sig_mix(h, v[i]);
	for (int i = 0, n = pp_fnd_nav(find); i < n; i++) h = sig_mix(h, find[i]);
	return h ? h : 1;
}

unsigned long long pp_ui_move_sig(void)
{
	long long v[PP_NAV_MAX + 1];
	int n = 0;
	if (pp_sw_active()) { v[0] = 1; n = 1 + pp_sw_nav(v + 1); }
	else if (pp_wsc_active()) { v[0] = 2; n = 1 + pp_wsc_nav(v + 1); }
	else if (pp_bsc_active()) { v[0] = 3; n = 1 + pp_bsc_nav(v + 1); }
	else if (pp_fsc_active()) { v[0] = 4; n = 1 + pp_fsc_nav(v + 1); }
	else if (pp_xsc_active()) { v[0] = 5; n = 1 + pp_xsc_nav(v + 1); }
	else if (pp_nsc_active()) { v[0] = 6; n = 1 + pp_nsc_nav(v + 1); }
	else if (pp_usc_active()) { v[0] = 7; n = 1 + pp_usc_nav(v + 1); }
	else if (pp_ssc_active()) { v[0] = 8; n = 1 + pp_ssc_nav(v + 1); }
	else if (pp_csc_active()) { v[0] = 9; n = 1 + pp_csc_nav(v + 1); }
	else if (pp_p8s_active()) { v[0] = 10; n = 1; }
	else if (pp_rsc_active()) { v[0] = 11; n = 1 + pp_rsc_nav(v + 1); }
	else return pp_ui_nav_sig(); /* Input test: 0, its keys never reach the sounds (main.c) */
	unsigned long long h = 1469598103934665603ull;
	for (int i = 0; i < n; i++) h = sig_mix(h, v[i]);
	return h ? h : 1;
}

/* ---- after Files changed something under Roms ---- */

/* Folders replaced while the worker may still have had them: freed once it is done with them. */
#define OLD_MAX 64
static struct pp_dir *g_old[OLD_MAX];
static int g_n_old;

/* path is top or inside it, by name without case, as FAT. */
static int under(const char *path, const char *top)
{
	size_t n = strlen(top);
	return strlen(path) >= n && !strncasecmp(path, top, n) && (path[n] == 0 || path[n] == '/');
}

/* The worker has nothing more to do with d: not queued, not being read, its media index made. */
static int worker_done(struct pp_dir *d)
{
	int st = atomic_load(&d->state);
	if (d->games_asked && atomic_load(&d->games) == GAMES_UNKNOWN) return 0; /* a count asked for */
	if (st == DIR_NEW || st == DIR_FAILED) return 1;
	return st == DIR_READY && (!d->list.media_dirs || atomic_load(&d->media_ready));
}

static void free_old(void)
{
	int k = 0;
	for (int i = 0; i < g_n_old; i++) {
		struct pp_dir *d = g_old[i];
		if (!worker_done(d)) { g_old[k++] = d; continue; }
		pp_dir_free(d);
	}
	g_n_old = k;
}

/* The list read again has its selection on the same game wherever the names sorted it now; a game gone leaves it at its
 * place. The top of a list stays the top. */
static void keep_sel(struct pp_dir *d)
{
	if (!d->keep || atomic_load(&d->state) != DIR_READY) return;
	int at = -1;
	for (size_t i = 0; i < d->list.count; i++) {
		if (strcasecmp(d->list.pool + d->list.items[i].off, d->keep)) continue;
		if (at < 0 || d->list.items[i].src == d->keep_src) at = (int)i; /* of two folders' files of one name its folder's */
	}
	if (at >= 0) {
		d->top += at - d->sel; /* the same row (clamp) */
		d->sel = at;
	}
	free(d->keep);
	d->keep = NULL;
}

static void keep_sync(void)
{
	if (!atomic_load(&pp_startup.systems_queued)) return; /* the systems are still being filled in */
	for (struct pp_dir *d = ui.known; d; d = d->next_known) keep_sel(d);
	for (int i = 0; i < pp_startup.n_systems; i++) keep_sel(pp_startup.systems[i]);
}

/* rom's name in d's list, when it is one of d's folders' games. */
static int title_in(const struct pp_dir *d, const char *rom, size_t n, char *out, size_t len)
{
	int src = -1; /* the items' */
	for (int i = -1; src < 0 && i < d->n_more; i++) {
		const char *p = i < 0 ? d->path : d->more[i];
		if (strlen(p) == n && !strncmp(p, rom, n)) src = i + 1;
	}
	if (src < 0 || atomic_load(&d->state) != DIR_READY) return 0;
	const char *file = rom + n + 1;
	const size_t stem = pp_name_shown(file);
	for (size_t i = 0; i < d->list.count; i++) {
		const struct pp_item *it = &d->list.items[i];
		if (it->is_dir || (int)it->src != src || it->stem != stem || strcmp(d->list.pool + it->off, file)) continue;
		snprintf(out, len, "%.*s", (int)it->shown, d->list.pool + it->name);
		return 1;
	}
	return 0;
}

int pp_ui_game_title(const char *rom, char *out, size_t len)
{
	const char *name = strrchr(rom, '/');
	if (!name || !atomic_load(&pp_startup.systems_queued)) return 0;
	const size_t n = (size_t)(name - rom);
	for (int i = 0; i < pp_startup.n_systems; i++)
		if (title_in(pp_startup.systems[i], rom, n, out, len)) return 1;
	for (const struct pp_dir *k = ui.known; k; k = k->next_known)
		if (title_in(k, rom, n, out, len)) return 1;
	return 0;
}

static void retire(struct pp_dir *d)
{
	for (int i = 0; i < ui.depth; i++) {
		if (ui.stack[i] == d) return; /* still on screen behind Settings: kept */
	}
	if (g_n_old < OLD_MAX) g_old[g_n_old++] = d; /* else left, as before Files: small */
}

/* Path is a media folder of d's system that has d's pictures too (listing.h pp_media_place top), or in it. */
static int in_top_media(const struct pp_dir *d, const char *path)
{
	size_t n;
	const char *below, *rest, *name = d->whole ? NULL : pp_roms_split(pp_games_root(), d->path, &n, &rest);
	char folder[PP_FOLDER_NAME];
	if (!name || strncasecmp(path, d->path, (size_t)(rest - d->path))) return 0;
	below = path + (rest - d->path);
	return snprintf(folder, sizeof folder, "%.*s", (int)strcspn(below, "/"), below) < (int)sizeof folder &&
	       (pp_media_dir_kind(folder) & pp_media_top_dirs());
}

/* The change from a to b is in, over or under one of d's folders, or in its pictures or texts. */
static int touched(const struct pp_dir *d, const char *a, const char *b)
{
	if (in_top_media(d, a) || in_top_media(d, b)) return 1;
	const char *top = pp_games_top();
	for (int i = -1; i < d->n_more; i++) {
		const char *p = i < 0 ? d->path : d->more[i], *rest;
		size_t n;
		const char *name = pp_roms_split(pp_games_root(), p, &n, &rest);
		if (name && (pp_media_tree_has(top, name, n, a) || pp_media_tree_has(top, name, n, b))) return 1;
		if (under(a, p) || under(p, a) || under(b, p) || under(p, b)) return 1;
	}
	return 0;
}

static int same_folders(const struct pp_dir *a, const struct pp_dir *b)
{
	int same = !strcmp(a->path, b->path) && a->n_more == b->n_more;
	for (int i = 0; same && i < a->n_more; i++) same = !strcmp(a->more[i], b->more[i]);
	return same;
}

/* A new, unread copy of d in its place: in the known list (by the caller), the stack and the
 * systems. Its selection stays. */
static struct pp_dir *renew(struct pp_dir *d, const struct pp_roms *roms)
{
	struct pp_dir *n = d->whole ? pp_dir_new_system(roms, d->sys) : pp_dir_new(d->path, d->sys);
	if (!n) return d;
	n->sel = d->sel;
	n->top = d->top;
	if (d->keep) {
		n->keep = d->keep;
		n->keep_src = d->keep_src;
		d->keep = NULL;
	} else if (atomic_load(&d->state) == DIR_READY && d->sel > 0 && (size_t)d->sel < d->list.count) {
		n->keep = strdup(d->list.pool + d->list.items[d->sel].off);
		n->keep_src = d->list.items[d->sel].src;
	}
	n->next_known = d->next_known;
	for (int i = 0; i < ui.depth; i++) {
		if (ui.stack[i] == d) ui.stack[i] = n;
	}
	for (int i = 0; i < pp_startup.n_systems; i++) {
		if (pp_startup.systems[i] == d) pp_startup.systems[i] = n;
	}
	retire(d);
	return n;
}

/* The top media folders that d's system's folder has now; -1 while it is not read. */
static int tops_now(const struct pp_dir *d)
{
	for (int i = 0; i < pp_startup.n_systems; i++) {
		const struct pp_dir *s = pp_startup.systems[i];
		if (s->sys != d->sys) continue;
		const int state = atomic_load(&s->state);
		if (state == DIR_NEW || state == DIR_QUEUED) return -1;
		for (int k = 0; state == DIR_READY && k <= s->n_more; k++) {
			const char *p = k ? s->more[k - 1] : s->path;
			if (under(d->path, p)) return (int)(s->list.src_media[k] & pp_media_top_dirs());
		}
	}
	return (int)d->top_dirs;
}

/* A folder read before its system's, which then turned out to have pictures for it: read again. */
static void tops_sync(void)
{
	int wait = 0, renewed = 0;
	if (!atomic_load(&pp_startup.tops_changed) || !atomic_load(&pp_startup.systems_queued) || oz_open_running()) return;
	if (pp_fnd_listing()) return; /* a list read again would move the game selected among those found */
	atomic_store(&pp_startup.tops_changed, 0);
	for (struct pp_dir **p = &ui.known; *p; p = &(*p)->next_known) {
		struct pp_dir *d = *p;
		if (d->whole || atomic_load(&d->state) != DIR_READY) continue;
		const int now = tops_now(d);
		wait |= now < 0;
		if (now < 0 || now == (int)d->top_dirs) continue;
		if (!renewed++) {
			pp_fnd_forget();
			free_old();
		}
		*p = renew(d, &pp_startup.roms);
	}
	if (wait) atomic_store(&pp_startup.tops_changed, 1);
	if (!renewed) return;
	for (int i = 0; i < ui.depth; i++)
		if (atomic_load(&ui.stack[i]->state) == DIR_NEW) pp_worker_request(ui.stack[i]);
	pp_media_forget();
}

/* The systems list from a mask of pp_systems (bit i for system i): the lists already there kept, the others new
 * and unread, the rest retired; the systems page's selection stays on its system. */
static void systems_set(const struct pp_roms *roms, unsigned systems_mask)
{
	const int was_n = pp_startup.n_systems;
	const struct pp_system *was = ui.sys_sel < was_n ? pp_startup.systems[ui.sys_sel]->sys : NULL;
	struct pp_dir *now[PP_MAX_SYSTEMS];
	int n = 0;
	for (int i = 0; i < pp_system_count && i < 32 && n < PP_MAX_SYSTEMS; i++) {
		if (!(systems_mask & (1u << i))) continue;
		struct pp_dir *d = NULL;
		for (int k = 0; k < was_n; k++) {
			if (pp_startup.systems[k]->sys == &pp_systems[i]) d = pp_startup.systems[k];
		}
		if (!d) d = pp_dir_new_system(roms, &pp_systems[i]);
		if (d) now[n++] = d;
	}
	for (int k = 0; k < was_n; k++) {
		int kept = 0;
		for (int i = 0; i < n; i++) kept |= now[i] == pp_startup.systems[k];
		if (!kept) retire(pp_startup.systems[k]);
	}
	memcpy(pp_startup.systems, now, (size_t)n * sizeof *now);
	pp_startup.n_systems = n;
	int sel = ui.sys_sel >= was_n ? n : ui.sys_sel < n ? ui.sys_sel : n;
	for (int i = 0; i < n && was; i++) {
		if (pp_startup.systems[i]->sys == was) sel = i;
	}
	ui.sys_sel = sel;
	if (ui.sys_top > ui.sys_sel) ui.sys_top = ui.sys_sel;
}

void pp_ui_folders_changed(const char *rel_a, const char *rel_b, const struct pp_roms *roms)
{
	char a[4200], b[4200];
	const char *root = pp_games_root();
	int renewed = 0;
	snprintf(a, sizeof a, "%s/%s", root, rel_a);
	snprintf(b, sizeof b, "%s/%s", root, rel_b && *rel_b ? rel_b : rel_a);
	pp_fnd_forget(); /* the search's games are those of the lists renewed below */
	free_old();
	const int tree = pp_media_tree_has(pp_games_top(), NULL, 0, a) || pp_media_tree_has(pp_games_top(), NULL, 0, b);
	/* File transfer and a card's change say "Roms" for anything on the card. */
	if (tree || !strcasecmp(rel_a, "Roms") || (rel_b && !strcasecmp(rel_b, "Roms"))) pp_worker_tree_again();
	if (tree) pp_covers_forget_shown();
	pp_pico8_check(); /* installed or removed: its name on the screens */
	pp_saver_forget(); /* its clips' folders are renewed below */
	/* Every folder the change is in or under: listed again when next shown. */
	for (struct pp_dir **p = &ui.known; *p; p = &(*p)->next_known) {
		struct pp_dir *d = *p;
		if (touched(d, a, b)) {
			*p = renew(d, roms);
			renewed++;
		}
	}
	for (int i = 0; i < pp_startup.n_systems; i++) {
		struct pp_dir *d = pp_startup.systems[i], *now = pp_dir_new_system(roms, d->sys);
		const int other = now && !same_folders(d, now); /* a folder of its got or lost its name */
		if (now) pp_dir_free(now);
		if (other || touched(d, a, b)) {
			pp_startup.systems[i] = renew(d, roms);
			renewed++;
		}
	}
	/* The systems list: a system with its first game appears, one with none left goes; Single system mode keeps its one
	 * system, games or not. Only once the worker has queued the ones it found at the start. */
	int was_n = pp_startup.n_systems;
	if (atomic_load(&pp_startup.systems_queued)) {
		if (roms != &pp_startup.roms) pp_startup.roms = *roms;
		systems_set(roms, ui.focus ? 1u << (ui.focus - pp_systems) : roms->systems);
	}
	/* Read again now, in the background, the folders the menu keeps ready: the systems, and
	 * the folders open behind Settings, the deepest last so that it is read first. */
	for (int i = 0; i < pp_startup.n_systems; i++) {
		if (atomic_load(&pp_startup.systems[i]->state) == DIR_NEW) pp_worker_request(pp_startup.systems[i]);
	}
	for (int i = 0; i < ui.depth; i++) {
		if (atomic_load(&ui.stack[i]->state) == DIR_NEW) pp_worker_request(ui.stack[i]);
	}
	pp_media_forget();
	pp_gi_forget(); /* a gamelist may have changed: its index is looked at again */
	/* The cover cache's files of what changed (a game, its picture, a folder of games): made again when next shown. */
	pp_covers_forget(rel_a);
	if (rel_b && *rel_b) pp_covers_forget(rel_b);
	pp_log_event("files_lists", "renewed=%d systems=%d was=%d", renewed, pp_startup.n_systems, was_n);
}

int pp_ui_home_settled(void)
{
	if (!pack_dir() || ui.focus || pp_startup.n_systems <= 0) return 1;
	const int state = pack_state();
	if (state == CR_REFUSED || (state == CR_READY && !carousel_home())) return 1;
	return state == CR_READY && cr_shown() && home_labels_settled();
}

int pp_ui_at_home(void)
{
	return ui.depth == focus_floor() && ui.overlay == OV_NONE && !ui.settings_open && !ui.launching[0] && !over_menu();
}

void pp_ui_card_changed(int home, const struct pp_roms *roms)
{
	if (home) {
		oz_end("card");
		if (pp_sw_active()) {
			pp_sw_close();
			pp_log_event("switcher_close", "why=card");
		}
		pp_fnd_close();
		ui.depth = 0;
	}
	pp_ui_folders_changed("Roms", "", roms);
}

/* ---- Single system mode ---- */

/* Until the worker has queued its systems they are its own, and while the games card changes there is nothing to read: a
 * change made then waits (focus_sync). */
static int g_focus_redo;

/* Single system mode as Settings now has it, when that differs from the one in force: a system's game list, or the home
 * screen with every system that has games. */
static void focus_apply(void)
{
	const struct pp_system *sys = pp_focus_system(ui.set);
	if (sys == ui.focus && !g_focus_redo) return;
	ui.focus = sys;
	if (!atomic_load(&pp_startup.systems_queued) || !atomic_load(&pp_startup.games_ready)) {
		g_focus_redo = 1;
		return;
	}
	g_focus_redo = 0;
	ui.depth = 0;
	pp_fnd_forget();
	pp_saver_forget(); /* its clips' folders change below */
	if (!sys) pp_roms_read(pp_games_root(), NULL, &pp_startup.roms); /* Single system mode read its own folders only */
	systems_set(&pp_startup.roms, sys ? 1u << (sys - pp_systems) : pp_startup.roms.systems);
	if (sys) open_dir(pp_startup.systems[0]);
	else /* read behind the home screen, as at a start with Off */
		for (int i = 0; i < pp_startup.n_systems; i++)
			if (atomic_load(&pp_startup.systems[i]->state) == DIR_NEW) pp_worker_request(pp_startup.systems[i]);
	pp_log_event("focus", "system=%s systems=%d", sys ? sys->key : "off", pp_startup.n_systems);
}

/* Before a key or a frame: the focused system's list under everything once the systems are known (the worker found it
 * alone), or a change that waited for the worker. */
static void focus_sync(void)
{
	tops_sync();
	keep_sync();
	if (g_focus_redo) {
		if (atomic_load(&pp_startup.systems_queued) && atomic_load(&pp_startup.games_ready)) focus_apply();
		return;
	}
	if (!ui.focus || ui.depth || !pp_ui_systems_known() || atomic_load(&pp_startup.card) != CARD_READY) return;
	if (pp_startup.n_systems == 1 && pp_startup.systems[0]->sys == ui.focus) open_dir(pp_startup.systems[0]);
}
