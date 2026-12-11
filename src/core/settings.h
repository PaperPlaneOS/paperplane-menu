/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the settings, GAMES/PaperPlane/settings.txt. Pure: no I/O. */
#ifndef PP_SETTINGS_H
#define PP_SETTINGS_H

#include <stddef.h>

enum pp_power_button { PWR_ASK = 0, PWR_OFF_NOW = 1 };
enum pp_clock { CLOCK_24 = 0, CLOCK_12 = 1, CLOCK_OFF = 2 };
/* The systems page's look, Settings > Theme: "Hangar - List" (the list), "Hangar - Grid" (the grid), or a carousel
 * theme drawn from its folder (src/features/carousel.h): "Art Book Next" or "Pixel". */
enum pp_view { VIEW_LIST = 0, VIEW_GRID = 1, VIEW_ARTBOOK = 2, VIEW_PIXEL = 3, PP_VIEW_COUNT };
/* Settings > PSP emulator: "Standalone" (PPSSPP's own program, src/features/psp_sa.h; the default) or "RetroArch"
 * (PPSSPP's libretro core). An image without the program hides the row and runs PSP games in RetroArch. */
enum pp_psp_emulator { PSP_RETROARCH = 0, PSP_STANDALONE = 1 };

/* Three timers in a chain: screen off after screen_off_s with no key, then suspend to RAM
 * sleep_after_s later (never while on the charger), then power off once asleep for
 * sleep_poweroff_s (an RTC alarm set before the suspend, any suspend). A Power tap or the lid sleeps at once. */
struct pp_settings {
	int volume;           /* 0..20 */
	int brightness;       /* 1..10 */
	int screen_off_s;     /* 0 is never; 5 m by default */
	int sleep_after_s;    /* after the screen went off by screen_off_s: 0 at once, 1 m (the default), 5 m or 15 m. A
	                         Power tap or the lid sleeps at once */
	int sleep_poweroff_s; /* "Power off delay": 0 is never. Time asleep before powering off; 5 m, 10 m,
	                         15 m (the default), 30 m, 1 h, 2 h, 4 h or 8 h */
	int power_button;     /* enum pp_power_button: what holding Power does */
	int clock;            /* enum pp_clock */
	int time_zone;        /* an index into pp_zones (tz.h): "Time zone" */
	int game_video;       /* "Show game video": play a game's clip in the art area. 1 on */
	int game_video_audio; /* "Game video audio": with its sound. 1 on (the default) */
	int systems_view;     /* enum pp_view: "Theme", the systems page's look */
	int background;       /* "Background": an index into pp_palettes (theme.h), the palette of every colour but the
	                         accent's */
	int accent;           /* "Accent colour": an index into pp_themes (theme.h) */
	int font;             /* "Font": enum pp_font_id (cellfont.h), Ubuntu by default */
	int text_size;        /* "Text size": Normal 0 (the device's base step, device_facts.h PP_TEXT_SIZE)
	                         or Large 1 (one step more) */
	int resume_game;      /* "Resume game": 1 on (the default). Holding Power in a game, and Power off delay's alarm
	                         from a game's sleep, save where the game is; the next start goes back there */
	int game_switcher;    /* "Game switcher": 1 on (the default): Fn/Menu on a home screen opens Recent games (recent.h).
	                         0: Recent games and its hint hidden; every game's exit saves its state and last frame
	                         either way (main.c switcher_prepare) */
	int button_sounds;    /* "Button sounds": 1 on (the default). A sound for a move, A, B and a list's end
	                         (uisound.h); 0: the menu never opens the sound device for them */
	int psp_emulator;     /* enum pp_psp_emulator: "PSP emulator", what runs a PSP game (psp_sa.h) */
	int diag_logs;        /* "Diagnostic logs": 0 off (the default). On: the full boot record and the last games' logs
	                         on GAMES, local only (diag_logs.h) */
	int language;         /* "Language": enum pp_lang (lang.h), English by default */
	int screensaver_s;    /* "Screensaver delay": 0 Off; 1 m, 2 m (the default), 5 m or 10 m with no key before the game
	                         clips play full screen (screensaver.h). Screen off delay then counts from its start */
	int screensaver_sound; /* "Screensaver sound": 0 Off (the default), 1 to 3 louder each, 3 as loud as the game list's
	                          clips (screensaver.h PP_SAVER_VOLUMES) */
};

#define PP_VOLUME_MAX 20
#define PP_BRIGHTNESS_MAX 10
#define PP_SAVER_SOUND_MAX 3

void pp_settings_defaults(struct pp_settings *s);
/* Lines of key=value. A bad or unknown line, or a value out of range, leaves that setting
 * as it was: a card pulled during a write must not give a black screen or silence. Unknown keys
 * are dropped on the next write. A sleep_poweroff_s that is not one of the choices moves to the
 * nearest, a tie to the shorter: 6 h becomes 4 h, 24 h becomes 8 h. */
int pp_settings_parse(struct pp_settings *s, const char *text, size_t len);
/* pp_settings_parse's result: the lines it took, as bits. PP_READ_THEME: a theme line with one of the three words (the
 * first start's theme picker shows without one: theme_picker.h). */
#define PP_READ_THEME 1
/* PP_READ_LANGUAGE: a language line with a language the menu has (the first start's language list shows without one,
 * before the theme picker). */
#define PP_READ_LANGUAGE 2
/* The clock stores time_zone=<IANA name>, one from tz.c's list. */
/* Resume into game adds resume_game (on | off): a file without it has On. */
/* The game switcher adds game_switcher (on | off): a file without it has On. */
/* Button sounds add button_sounds (on | off): a file without it has On. */
/* PSP emulator adds psp_emulator (retroarch | standalone): a file without it has Standalone. */
/* Diagnostic logs add diagnostic_logs (on | off): a file without it has Off. */
/* Font adds font (classic | rounded | recursive | ubuntu | departure: cellfont.h pp_font_infos' words): a file without
 * it has Ubuntu. */
/* Languages add language (en | es | pt: lang.h pp_langs' codes): a file without it has English. */
/* The screensaver adds screensaver_s (seconds, 0 off) and screensaver_sound (0 to 3): a file without them has 2 m and
 * Off. */
/* Backgrounds add background (a palette's key, theme.h): a file without it has Charcoal. */
/* A file without game_video, game_video_audio (on | off), theme (hangar-list | hangar-grid | art-book-next | pixel),
 * accent (a preset's key, theme.h) or text_size (normal | large) gets its default (text_size: Normal); nothing
 * else in it changes. */
/* The whole file. Returns its length, or -1 if it does not fit. */
int pp_settings_format(const struct pp_settings *s, char *out, size_t len);

/* The rows of the Settings page that can change. */
enum pp_setting_id {
	SET_VOLUME, SET_BRIGHTNESS, SET_SCREEN_OFF, SET_SLEEP_AFTER, SET_SLEEP_POWEROFF, SET_POWER_BUTTON, SET_RESUME_GAME,
	SET_GAME_SWITCHER, SET_PSP_EMULATOR, SET_CLOCK, SET_TIME_ZONE, SET_GAME_VIDEO, SET_GAME_VIDEO_AUDIO, SET_THEME, SET_BACKGROUND, SET_ACCENT, SET_FONT,
	SET_TEXT_SIZE,
	SET_BUTTON_SOUNDS, SET_DIAG_LOGS, SET_LANGUAGE, SET_SCREENSAVER_SOUND, SET_SCREENSAVER, SET_COUNT
};
/* The label and the value as shown, in the language in force (lang.h); for example "1 m". The time zone's shows its
 * offset now (tz.h); the language's is its own name. */
const char *pp_setting_label(enum pp_setting_id id);
void pp_setting_value(const struct pp_settings *s, enum pp_setting_id id, char *out, size_t len);
/* 1 for a row that cannot act, by another row: Sleep delay while Screen off delay is Never (its count starts at the
 * timer's screen off; a Power tap or the lid sleeps at once anyway), Screensaver sound while Screensaver delay is Off.
 * Power off delay is never dimmed: any sleep starts it. Settings shows the row dimmed, its value as "Never" (the
 * sound's as "Off": pp_setting_value), and it does not step (pp_setting_step); its own value stays as it was and shows
 * again when that row has a time. */
int pp_setting_locked(const struct pp_settings *s, enum pp_setting_id id);
/* The Theme setting's value as shown ("Hangar - List"), and its word in settings.txt ("hangar-list"). A theme's
 * display name is in this one place (settings.c) and, where it is translated, in the catalogues. */
const char *pp_view_name(int view);
/* The carousel themes' folders on the image, each named by its word (scripts/make_frontend.py); PP_THEMES_DIR on the
 * host. A build without a theme (scripts/frontend.sh PP_ART_BOOK_NEXT=0, PP_PIXEL=0, PP_NONCOMMERCIAL=0) has no folder
 * of it. */
#define PP_THEMES_DIR "/frontend/paperplane/themes"
/* 1 for a carousel theme (drawn from its folder), 0 for the Hangar views. */
int pp_view_carousel(int view);
/* A carousel theme's folder: PP_THEMES_DIR (or the host's PP_THEMES_DIR) and its word; "" for a Hangar view. */
const char *pp_view_dir(int view);
/* 1 when a carousel theme's folder is missing: the Theme setting then skips it, and a saved one shows as Hangar - List,
 * the screen it gives without its folder. 0 (offered) for every view until pp_themes_look. */
int pp_view_absent(int view);
/* Once, after the first frame (main.c): one stat of each carousel theme's folder. On the host without PP_THEMES_DIR
 * every theme is offered (the tests' default). */
void pp_themes_look(void);
const char *pp_view_word(int view);
/* One step up (dir 1) or down (dir -1), stopping at the ends; none on a locked row. Returns 1 if it changed. */
int pp_setting_step(struct pp_settings *s, enum pp_setting_id id, int dir);

#endif
