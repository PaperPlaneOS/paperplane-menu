/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the settings, GAMES/PaperPlane/settings.txt. Pure: no I/O. */
#ifndef PP_SETTINGS_H
#define PP_SETTINGS_H

#include <stddef.h>

#include "emulators.h"
#include "gamepic.h"
#include "theme.h"

enum pp_power_button { PWR_ASK = 0, PWR_OFF_NOW = 1 };
enum pp_side_switch { PP_SWITCH_MUTE = 0, PP_SWITCH_NIGHT = 1, PP_SWITCH_BOTH = 2, PP_SWITCH_COUNT };
enum pp_clock { CLOCK_24 = 0, CLOCK_12 = 1, CLOCK_OFF = 2 };
/* Settings > Theme holds a theme's id: its folder's name, 1..PP_THEME_ID_MAX of a-z 0-9 "-" (pp_theme_id_ok).
 * Hangar - List and Hangar - Grid are built in (no folder); Art Book Next and Pixel are built-in themes with a folder
 * of packs on the image (PP_THEMES_DIR). */
#define PP_THEME_ID_MAX 32
#define PP_THEME_HANGAR_LIST "hangar-list"
#define PP_THEME_HANGAR_GRID "hangar-grid"
/* Settings > Hotkeys > Search games: the button that opens the game search on a home screen or a game list
 * (search_screen.h), one that does nothing else there. */
enum pp_search_button { SEARCH_X = 0, SEARCH_SELECT = 1, SEARCH_OFF = 2 };
/* Settings > Update channel: which signed index Update's check over the network reads (update_screen.h): Stable (the
 * default) or Beta. Shown only where that check can run. */
enum pp_update_channel { PP_UPDATE_STABLE = 0, PP_UPDATE_BETA = 1 };
/* Settings > Single system mode: Off, or one system the menu opens on, its game list with no home screen. A string, so that it
 * can grow into a short list of folders. */
#define PP_FOCUS_MAX 15

/* Three timers in a chain: screen off after screen_off_s with no key, then suspend to RAM
 * sleep_after_s later (never while on the charger), then power off once asleep for
 * sleep_poweroff_s (an RTC alarm set before the suspend, any suspend). A Power tap or the lid sleeps at once. */
struct pp_settings {
	int volume;           /* 0..20 */
	int bt_volume;        /* 0..20: the volume while a Bluetooth audio device is the sound output (main.c); 10 by
	                         default, so that headphones never start at the speaker's level */
	int brightness;       /* 1..10 */
	int side_switch;      /* "Side switch": enum pp_side_switch, on a device with one (side_switch.h): mute by default */
	int night_warmth;     /* "Night warmth": 1..PP_NIGHT_WARMTH_MAX, how warm night mode's picture is */
	int night_brightness; /* 1..10: the brightness while night mode is on, 2 by default */
	int screen_off_s;     /* 0 is never; 5 m by default */
	int sleep_after_s;    /* after the screen went off by screen_off_s: 0 at once, 1 m (the default), 5 m or 15 m. A
	                         Power tap or the lid sleeps at once */
	int sleep_poweroff_s; /* "Power off delay": 0 is never. Time asleep before powering off; 5 m, 10 m,
	                         15 m (the default), 30 m, 1 h, 2 h, 4 h or 8 h */
	int power_button;     /* enum pp_power_button: what holding Power does */
	int tap_to_power;     /* "Tap to power": 1 on (the default), the power chip's shortest power-on hold, else its factory
	                         one (power_hold.h); only where the device has it */
	int clock;            /* enum pp_clock */
	int time_zone;        /* an index into pp_zones (tz.h): "Time zone" */
	int game_video;       /* "Show preview video": play a game's clip in the art area. 1 on */
	int game_video_audio; /* "Play preview audio": with its sound. 1 on (the default) */
	int video_delay_ms;   /* "Preview video delay": the selection rests this long before its clip starts; 500 to 10000,
	                         800 by default */
	int game_picture;     /* "Game picture": enum pp_game_picture (gamepic.h), box art by default */
	char theme[PP_THEME_ID_MAX + 4]; /* "Theme": the theme's id (hangar-list by default) */
	int background;       /* "Background": PP_SET_THEME (the theme's base roles and background pictures, the default)
	                         or an index into pp_palettes (theme.h) */
	int accent;           /* "Accent colour": PP_SET_THEME (the theme's accent family, the default) or an index into
	                         pp_accents (theme.h) */
	int font;             /* "Font": PP_SET_THEME (the theme's body font, the default) or enum pp_font_id
	                         (cellfont.h) */
	/* The theme's own roles and body font (theme_roles, theme_font in the file), kept so that a themed screen draws
	 * from the first frame after the settings without reading the theme: theme_roles_ok 0 until known (a new theme,
	 * or none in the file), theme_font -1. Written with the other settings for a theme other than Hangar; updated
	 * from the theme's pack when it is read (ui.c), never written for that alone. */
	struct pp_roles theme_roles;
	int theme_roles_ok;
	int theme_font;
	int text_size;        /* "Text size": Normal 0 (the device's base step, device_facts.h PP_TEXT_SIZE)
	                         or Large 1 (one step more) */
	int resume_game;      /* "Resume game": 1 on (the default). Holding Power in a game, and Power off delay's alarm
	                         from a game's sleep, save where the game is; the next start goes back there */
	int game_switcher;    /* "Recent games": 1 on (the default): Fn/Menu on a home screen opens Recent games (recent.h).
	                         0: Recent games and its hint hidden; every game's exit saves its state and last frame
	                         either way (main.c switcher_prepare) */
	int button_sounds;    /* "Button sounds": 1 on (the default). A sound for a move, A, B and a list's end
	                         (uisound.h); 0: the menu never opens the sound device for them */
	/* "Emulators": the word (emulators.h) chosen for each of pp_emu_system's systems, "" for none yet: the default. One
	 * the menu does not know is kept as it is. */
#define PP_EMU_WORD_MAX 15
	char emulator[PP_EMU_SYSTEMS][PP_EMU_WORD_MAX + 1];
	int search_button;    /* enum pp_search_button: "Search games", X by default */
	int diag_choice;      /* "Diagnostic logs": -1 not chosen (the default), 0 off, 1 on; see pp_settings_diag_on */
	int language;         /* "Language": enum pp_lang (lang.h), English by default */
	int screensaver_s;    /* "Screensaver delay": 0 Off; 1 m, 2 m (the default), 5 m or 10 m with no key before the game
	                         clips play full screen (screensaver.h). Screen off delay then counts from its start */
	int screensaver_sound; /* "Screensaver sound": 0 Off (the default), 1 to 3 louder each, 3 as loud as the game list's
	                          clips (screensaver.h PP_SAVER_VOLUMES) */
	int game_list;        /* "Game list": PP_SET_THEME (the theme's own choice, the default), PP_GAME_LIST_SHELF or
	                         PP_GAME_LIST_FLIP (flip.h; offered only by a theme with Flip) */
	int theme_flip;       /* the theme's own choice is Flip (shelf.flip = default), from its pack (ui.c); never saved */
	int update_channel;   /* "Update channel": enum pp_update_channel */
	int menu_controls;    /* "Show menu controls": 1 on (the default). 0: no button hints in the footers but those of Recent
	                         games, the search, Input test, Update and Files (ui.c hints_kept) */
	char focus[PP_FOCUS_MAX + 1]; /* "Single system mode": "" for Off (the default), else a system's folder (pp_focus_system) */
};
enum { PP_GAME_LIST_SHELF = 0, PP_GAME_LIST_FLIP = 1 };
/* Flip in force where the theme offers it: the person's choice, else the theme's. */
static inline int pp_settings_flip(const struct pp_settings *s, int theme_flip)
{
	return s->game_list == PP_SET_THEME ? theme_flip : s->game_list == PP_GAME_LIST_FLIP;
}

#define PP_VOLUME_MAX 20
#define PP_BRIGHTNESS_MAX 10
#define PP_NIGHT_WARMTH_MAX 10
#define PP_SAVER_SOUND_MAX 3

void pp_settings_defaults(struct pp_settings *s);
/* Night mode is on (side_switch.h): Brightness is then night_brightness, shown, stepped and lit. */
void pp_settings_night(int on);
/* The brightness to light now. */
int pp_settings_light(const struct pp_settings *s);
/* Until the person chooses, Diagnostic logs is on with the Beta channel and off with Stable. */
static inline int pp_settings_diag_on(const struct pp_settings *s)
{
	return s->diag_choice >= 0 ? s->diag_choice : s->update_channel == PP_UPDATE_BETA;
}
/* Lines of key=value. A bad or unknown line, or a value out of range, leaves that setting
 * as it was: a card pulled during a write must not give a black screen or silence. Unknown keys
 * are dropped on the next write. A sleep_poweroff_s that is not one of the choices moves to the
 * nearest, a tie to the shorter: 6 h becomes 4 h, 24 h becomes 8 h. */
int pp_settings_parse(struct pp_settings *s, const char *text, size_t len);
/* pp_settings_parse's result: the lines it took, as bits. PP_READ_THEME: a theme line with a theme id (the first start's
 * theme picker shows without one: theme_picker.h). */
#define PP_READ_THEME 1
/* PP_READ_LANGUAGE: a language line with a language the menu has (the first start's language list shows without one,
 * before the theme picker). */
#define PP_READ_LANGUAGE 2
/* The clock stores time_zone=<IANA name>, one from tz.c's list. */
/* Resume into game adds resume_game (on | off): a file without it has On. */
/* Recent games adds game_switcher (on | off): a file without it has On. */
/* Button sounds add button_sounds (on | off): a file without it has On. */
/* Emulators add <system>_emulator (psp_emulator, gba_emulator: emulators.h's words), only once chosen. */
/* Diagnostic logs add diag_logs (on | off) only once chosen. The older diagnostic_logs line is ignored: every save
 * wrote it, so it never meant a choice. */
/* Font adds font (classic | rounded | recursive | ubuntu | departure: cellfont.h pp_font_infos' words): a file without
 * it has Ubuntu. */
/* Languages add language (en | es | pt: lang.h pp_langs' codes): a file without it has English. */
/* The screensaver adds screensaver_s (seconds, 0 off) and screensaver_sound (0 to 3): a file without them has 2 m and
 * Off. */
/* Flip adds game_list (shelf | flip), written once chosen: a file without it follows the theme. */
/* Bluetooth audio adds bt_volume (0..20): a file without it has 10. */
/* Update channel adds update_channel (stable | beta): a file without it has Stable. */
/* Single system mode adds focus (off | a system's folder): a file without it has Off. */
/* Show menu controls adds menu_controls (on | off): a file without it has On. */
/* Tap to power adds tap_to_power (on | off): a file without it has On. */
/* Night mode adds side_switch (mute | night | both), night_warmth (1 to 10) and night_brightness (1 to 10), each written
 * once it is not the default. */
/* Preview video delay adds video_delay_ms (500 to 10000) and Game picture adds game_picture (gamepic.h gp_words), each
 * written once it is not the default. */
/* Search games adds search_button (x | select | off), written once it is not X. */
/* Themes: theme=<id>; background, accent and font are "theme" or a palette's, preset's or font's word; theme_roles=
 * <role>:<rrggbb>,... (every role of theme.h, once each; else the line is ignored) and theme_font=<font word>, written
 * after the other lines for a theme other than Hangar once known. A file without them has hangar-list and Theme. */
/* A file without game_video, game_video_audio (on | off) or text_size (normal | large) gets its default (text_size:
 * Normal); nothing else in it changes. */
/* The whole file. Returns its length, or -1 if it does not fit. */
int pp_settings_format(const struct pp_settings *s, char *out, size_t len);

/* The rows of the Settings page that can change. */
enum pp_setting_id {
	SET_VOLUME, SET_BRIGHTNESS, SET_SCREEN_OFF, SET_SLEEP_AFTER, SET_SLEEP_POWEROFF, SET_POWER_BUTTON, SET_RESUME_GAME,
	SET_GAME_SWITCHER, SET_CLOCK, SET_TIME_ZONE, SET_GAME_VIDEO, SET_GAME_VIDEO_AUDIO, SET_THEME, SET_BACKGROUND, SET_ACCENT, SET_FONT,
	SET_TEXT_SIZE,
	SET_BUTTON_SOUNDS, SET_DIAG_LOGS, SET_LANGUAGE, SET_SCREENSAVER_SOUND, SET_SCREENSAVER, SET_GAME_LIST, SET_UPDATE_CHANNEL,
	SET_FOCUS, SET_MENU_CONTROLS, SET_TAP_TO_POWER, SET_VIDEO_DELAY, SET_GAME_PICTURE, SET_SEARCH_BUTTON,
	SET_SIDE_SWITCH, SET_NIGHT_WARMTH,
	SET_EMULATOR, /* on the Emulators page, one a system: SET_EMULATOR + k is pp_emu_system(k)'s */
	SET_COUNT = SET_EMULATOR + PP_EMU_SYSTEMS
};
/* The word chosen for a system's emulator, or "". */
const char *pp_settings_emulator(const struct pp_settings *s, const char *system);
/* The label and the value as shown, in the language in force (lang.h); for example "1 m". The time zone's shows its
 * offset now (tz.h); the language's is its own name. */
const char *pp_setting_label(enum pp_setting_id id);
/* Volume's value and step are bt_volume's while bt is 1 (main.c: a Bluetooth audio device is the sound output), else
 * volume's. 0 at the start. */
void pp_settings_volume_bt(int bt);
void pp_setting_value(const struct pp_settings *s, enum pp_setting_id id, char *out, size_t len);
/* 1 for a row that cannot act, by another row: Sleep delay while Screen off delay is Never (its count starts at the
 * timer's screen off; a Power tap or the lid sleeps at once anyway), Screensaver sound while Screensaver delay is Off,
 * Play preview audio and Preview video delay while Show preview video is Off. Power off delay is never dimmed: any sleep starts it. Settings
 * shows the row dimmed, its value as "Never" (the sounds' as "Off": pp_setting_value), and it does not step (pp_setting_step); its own value stays as it was and shows
 * again when that row has a time. */
int pp_setting_locked(const struct pp_settings *s, enum pp_setting_id id);
/* A theme id as settings.txt holds it: 1..PP_THEME_ID_MAX of a-z 0-9 "-". */
int pp_theme_id_ok(const char *id);
/* 1 for a theme built into the image (Hangar's two, Art Book Next, Pixel); any other id is a community theme's
 * (themes_dir.h). */
int pp_theme_is_builtin(const char *id);
/* 1 for Hangar - List and Hangar - Grid (built in, no pack). */
int pp_theme_is_hangar(const char *id);
/* The theme's name as Settings shows it: a built-in theme's ("Hangar - List"; Pixel's translated, a working name), in
 * this one place and, where translated, in the catalogues; a community theme's theme.name (themes_dir.h pp_tdir_name);
 * "" for an id the menu does not know. */
const char *pp_theme_name(const char *id);
/* The built-in themes' folders on the image, each named by its id (scripts/make_frontend.py); PP_THEMES_DIR on the
 * host. A build without a theme (scripts/frontend.sh PP_ART_BOOK_NEXT=0, PP_PIXEL=0, PP_NONCOMMERCIAL=0) has no folder
 * of it. */
#define PP_THEMES_DIR "/frontend/paperplane/themes"
/* A theme's folder of packs ("<dir>/<id>", its <W>x<H>.pack in it; a community theme's build folder,
 * themes_dir.h); "" for Hangar and for an id the menu does not know. */
const char *pp_theme_dir(const char *id);
/* 1 when a theme cannot be shown: an id the menu does not know, a built-in theme whose folder is missing, or a
 * community theme whose source is not on the card (themes_dir.h pp_tdir_present). The Theme setting then skips it,
 * and a saved one shows as Hangar - List, the screen it gives without its folder. A built-in theme with a folder is
 * offered until pp_themes_look. */
int pp_theme_absent(const char *id);
/* Once, after the first frame (main.c): one stat of each built-in theme's folder. On the host without PP_THEMES_DIR
 * every theme is offered (the tests' default). */
void pp_themes_look(void);
/* The themes Settings offers, in order (Hangar - List, Hangar - Grid, Art Book Next, Pixel, absent ones skipped; then
 * the community themes listed, by name: themes_dir.h): how many, and the id of the i-th. */
int pp_theme_count(void);
const char *pp_theme_at(int i);
/* The theme in force: s->theme, or Hangar - List when that one is absent. */
const char *pp_theme_shown(const struct pp_settings *s);
/* Chooses a theme: its id, Background, Accent colour and Font back to Theme (Game list kept), and the theme's own roles
 * and body font not known until its pack is read (theme_roles_ok 0, theme_font -1). */
void pp_settings_set_theme(struct pp_settings *s, const char *id);
/* The body font in force (enum pp_font_id): Font's, or with Font at Theme the theme's (Hangar's and an unknown one:
 * Ubuntu). */
int pp_settings_body_font(const struct pp_settings *s);
/* The system Single system mode is set to, from the chip's list (systems.h pp_systems); NULL for Off and for a folder the chip
 * does not have. */
const struct pp_system *pp_focus_system(const struct pp_settings *s);
/* Sets it: a system's folder, or "" for Off. */
void pp_settings_set_focus(struct pp_settings *s, const char *folder);
/* One step up (dir 1) or down (dir -1), stopping at the ends; none on a locked row. Returns 1 if it changed. Theme,
 * Background, Accent colour, Font and Single system mode (Off, then the chip's systems) go round; Theme's step chooses the theme as pp_settings_set_theme does. */
int pp_setting_step(struct pp_settings *s, enum pp_setting_id id, int dir);
/* The choices of a setting that A opens as a list (ui.c), in the order pp_setting_step goes through them: how many (0
 * for On and Off, a number, and an id with none), the one in force (for a value of a hand-edited file that is not
 * among them, one beside it), and choosing the i-th. */
int pp_setting_choices(const struct pp_settings *s, enum pp_setting_id id);
int pp_setting_choice(const struct pp_settings *s, enum pp_setting_id id);
void pp_setting_choose(struct pp_settings *s, enum pp_setting_id id, int i);

#endif
