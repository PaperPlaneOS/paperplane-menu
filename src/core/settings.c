/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: settings. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <sys/stat.h>
#include <time.h>

#include "cellfont.h"
#include "lang.h"
#include "settings.h"
#include "theme.h"
#include "tz.h"

/* What Left and Right step through, in order. In the screen list "never" (0) comes last; the sleep list has no
 * never. Power off delay: Never first, then 5 m to 8 h. Screensaver delay: Off first, then 1 m to 10 m. */
static const int g_screen_steps[] = { 30, 60, 120, 300, 0 };
static const int g_sleep_steps[] = { 0, 60, 300, 900 };
static const int g_sleep_poweroff_steps[] = { 0, 300, 600, 900, 1800, 3600, 7200, 14400, 28800 };
static const int g_screensaver_steps[] = { 0, 60, 120, 300, 600 };
#define NSTEPS(a) ((int)(sizeof a / sizeof a[0]))

/* Defaults: brightness 7 of 10, the screensaver after 2 min, the screen off 5 min after its start, sleep 1 min after
 * that, power off after 15 min asleep, holding Power powers off at once. */
void pp_settings_defaults(struct pp_settings *s)
{
	s->volume = 14;
	s->brightness = 7;
	s->screen_off_s = 300;
	s->sleep_after_s = 60;
	s->sleep_poweroff_s = 900;
	s->power_button = PWR_OFF_NOW;
	s->clock = CLOCK_24;
	s->time_zone = pp_zone_utc();
	/* Clips on, with their sound. */
	s->game_video = 1;
	s->game_video_audio = 1;
	/* "Hangar - List" with the Green accent: the menu's first look. */
	s->systems_view = VIEW_LIST;
	s->background = PP_BG_DEFAULT;
	s->accent = PP_THEME_DEFAULT;
	s->font = PP_FONT_UBUNTU; /* its glyph file read at start; missing or refused: Classic (cellfont.h) */
	s->text_size = 0; /* Normal: the device's base step (device_facts.h) */
	s->resume_game = 1;
	s->game_switcher = 1;
	s->button_sounds = 1;
	s->psp_emulator = PSP_STANDALONE;
	s->diag_logs = 0;
	s->language = PP_LANG_EN;
	s->screensaver_s = 120;
	s->screensaver_sound = 0;
}

/* on or off, and nothing else. -1 if neither. */
static int on_off(const char *v)
{
	size_t n = strlen(v);
	while (n && (v[n - 1] == ' ' || v[n - 1] == '\t' || v[n - 1] == '\r')) n--;
	if (n == 2 && !strncmp(v, "on", 2)) return 1;
	if (n == 3 && !strncmp(v, "off", 3)) return 0;
	return -1;
}

/* A whole decimal number and nothing else, or 0. */
static int parse_int(const char *v, long *out)
{
	char *end;
	if (!*v) return 0;
	long n = strtol(v, &end, 10);
	while (*end == ' ' || *end == '\t' || *end == '\r') end++;
	if (*end) return 0;
	*out = n;
	return 1;
}

static int is_word(const char *v, const char *w)
{
	size_t n = strlen(w);
	if (strncmp(v, w, n)) return 0;
	v += n;
	while (*v == ' ' || *v == '\t' || *v == '\r') v++;
	return *v == 0;
}

/* The nearest Power off delay choice to a time not among them (a hand-edited file). A tie goes to the shorter
 * time: 6 h becomes 4 h. */
static int nearest_poweroff(long n)
{
	int best = g_sleep_poweroff_steps[1];
	for (int i = 1; i < NSTEPS(g_sleep_poweroff_steps); i++) {
		long d = labs(n - g_sleep_poweroff_steps[i]), bd = labs(n - best);
		if (d < bd) best = g_sleep_poweroff_steps[i];
	}
	return best;
}

/* The Theme setting's words in settings.txt, in enum pp_view's order. */
static const char *const g_theme_words[PP_VIEW_COUNT] = { "hangar-list", "hangar-grid", "art-book-next", "pixel" };

static int parse_line(struct pp_settings *s, char *line)
{
	int read = 0;
	char *eq = strchr(line, '=');
	if (!eq) return 0;
	*eq = 0;
	const char *k = line, *v = eq + 1;
	long n;
	while (*v == ' ') v++;
	if (!strcmp(k, "volume")) {
		if (parse_int(v, &n) && n >= 0 && n <= PP_VOLUME_MAX) s->volume = (int)n;
	} else if (!strcmp(k, "brightness")) {
		if (parse_int(v, &n) && n >= 1 && n <= PP_BRIGHTNESS_MAX) s->brightness = (int)n;
	} else if (!strcmp(k, "screen_off_s")) {
		if (parse_int(v, &n) && (n == 0 || (n >= 5 && n <= 86400))) s->screen_off_s = (int)n;
	} else if (!strcmp(k, "sleep_after_s")) {
		if (parse_int(v, &n) && n >= 0 && n <= 86400) s->sleep_after_s = (int)n;
	} else if (!strcmp(k, "sleep_poweroff_s")) {
		if (parse_int(v, &n) && n == 0) s->sleep_poweroff_s = 0;
		else if (parse_int(v, &n) && n >= 60 && n <= 7 * 86400) s->sleep_poweroff_s = nearest_poweroff(n);
	} else if (!strcmp(k, "power_button")) {
		if (!strncmp(v, "ask", 3)) s->power_button = PWR_ASK;
		else if (!strncmp(v, "off", 3)) s->power_button = PWR_OFF_NOW;
	} else if (!strcmp(k, "clock")) {
		if (!strncmp(v, "24", 2)) s->clock = CLOCK_24;
		else if (!strncmp(v, "12", 2)) s->clock = CLOCK_12;
		else if (!strncmp(v, "off", 3)) s->clock = CLOCK_OFF;
	} else if (!strcmp(k, "time_zone")) {
		char id[64];
		size_t len = strlen(v);
		while (len && (v[len - 1] == ' ' || v[len - 1] == '\t' || v[len - 1] == '\r')) len--;
		if (len < sizeof id) {
			memcpy(id, v, len);
			id[len] = 0;
			int z = pp_zone_find(id);
			if (z >= 0) s->time_zone = z;
		}
	} else if (!strcmp(k, "game_video")) {
		int b = on_off(v);
		if (b >= 0) s->game_video = b;
	} else if (!strcmp(k, "game_video_audio")) {
		int b = on_off(v);
		if (b >= 0) s->game_video_audio = b;
	} else if (!strcmp(k, "theme")) {
		for (int i = 0; i < PP_VIEW_COUNT; i++) {
			if (is_word(v, g_theme_words[i])) {
				s->systems_view = i;
				read |= PP_READ_THEME;
			}
		}
	} else if (!strcmp(k, "background")) {
		for (int i = 0; i < PP_BG_COUNT; i++) {
			if (is_word(v, pp_palettes[i].key)) s->background = i;
		}
	} else if (!strcmp(k, "accent")) {
		for (int i = 0; i < PP_THEME_COUNT; i++) {
			if (is_word(v, pp_themes[i].key)) s->accent = i;
		}
	} else if (!strcmp(k, "font")) {
		for (int i = 0; i < PP_FONT_COUNT; i++)
			if (is_word(v, pp_font_infos[i].word)) s->font = i;
	} else if (!strcmp(k, "resume_game")) {
		int b = on_off(v);
		if (b >= 0) s->resume_game = b;
	} else if (!strcmp(k, "game_switcher")) {
		int b = on_off(v);
		if (b >= 0) s->game_switcher = b;
	} else if (!strcmp(k, "button_sounds")) {
		int b = on_off(v);
		if (b >= 0) s->button_sounds = b;
	} else if (!strcmp(k, "diagnostic_logs")) {
		int b = on_off(v);
		if (b >= 0) s->diag_logs = b;
	} else if (!strcmp(k, "psp_emulator")) {
		if (is_word(v, "retroarch")) s->psp_emulator = PSP_RETROARCH;
		else if (is_word(v, "standalone")) s->psp_emulator = PSP_STANDALONE;
	} else if (!strcmp(k, "language")) {
		for (int i = 0; i < PP_LANG_COUNT; i++) {
			if (is_word(v, pp_langs[i].code)) {
				s->language = i;
				read |= PP_READ_LANGUAGE;
			}
		}
	} else if (!strcmp(k, "screensaver_s")) {
		if (parse_int(v, &n) && (n == 0 || (n >= 5 && n <= 86400))) s->screensaver_s = (int)n;
	} else if (!strcmp(k, "screensaver_sound")) {
		if (parse_int(v, &n) && n >= 0 && n <= PP_SAVER_SOUND_MAX) s->screensaver_sound = (int)n;
	} else if (!strcmp(k, "text_size")) {
		if (is_word(v, "normal")) s->text_size = 0;
		else if (is_word(v, "large")) s->text_size = 1;
	}
	return read;
}

int pp_settings_parse(struct pp_settings *s, const char *text, size_t len)
{
	char line[128];
	size_t at = 0;
	int read = 0;
	while (at < len) {
		size_t end = at;
		while (end < len && text[end] != '\n') end++;
		size_t n = end - at;
		if (n < sizeof line) {
			memcpy(line, text + at, n);
			line[n] = 0;
			if (memchr(line, 0, n) == NULL) read |= parse_line(s, line); /* a NUL inside: damaged */
		}
		at = end + 1;
	}
	return read;
}

int pp_settings_format(const struct pp_settings *s, char *out, size_t len)
{
	static const char *const clock[] = { "24", "12", "off" };
	int n = snprintf(out, len,
		"volume=%d\nbrightness=%d\nscreen_off_s=%d\nsleep_after_s=%d\nsleep_poweroff_s=%d\npower_button=%s\n"
		"clock=%s\ntime_zone=%s\ngame_video=%s\ngame_video_audio=%s\ntheme=%s\nbackground=%s\naccent=%s\nfont=%s\ntext_size=%s\nresume_game=%s\n"
		"game_switcher=%s\nbutton_sounds=%s\npsp_emulator=%s\ndiagnostic_logs=%s\nlanguage=%s\nscreensaver_s=%d\n"
		"screensaver_sound=%d\n",
		s->volume, s->brightness, s->screen_off_s, s->sleep_after_s, s->sleep_poweroff_s,
		s->power_button == PWR_OFF_NOW ? "off" : "ask", clock[s->clock >= 0 && s->clock <= 2 ? s->clock : 0],
		pp_zones[s->time_zone >= 0 && s->time_zone < pp_zone_count ? s->time_zone : pp_zone_utc()].id, s->game_video ? "on" : "off", s->game_video_audio ? "on" : "off",
		g_theme_words[s->systems_view >= 0 && s->systems_view < PP_VIEW_COUNT ? s->systems_view : VIEW_LIST],
		pp_palettes[s->background >= 0 && s->background < PP_BG_COUNT ? s->background : PP_BG_DEFAULT].key,
		pp_themes[s->accent >= 0 && s->accent < PP_THEME_COUNT ? s->accent : PP_THEME_DEFAULT].key,
		pp_font_infos[s->font >= 0 && s->font < PP_FONT_COUNT ? s->font : PP_FONT_CLASSIC].word, s->text_size == 1 ? "large" : "normal", s->resume_game ? "on" : "off",
		s->game_switcher ? "on" : "off", s->button_sounds ? "on" : "off",
		s->psp_emulator == PSP_STANDALONE ? "standalone" : "retroarch", s->diag_logs ? "on" : "off",
		pp_langs[s->language >= 0 && s->language < PP_LANG_COUNT ? s->language : PP_LANG_EN].code, s->screensaver_s,
		s->screensaver_sound);
	return n < 0 || (size_t)n >= len ? -1 : n;
}

/* The labels Settings shows, by pp_setting_id. */
const char *pp_setting_label(enum pp_setting_id id)
{
	static const char *const labels[SET_COUNT] = {
		N_("Volume"), N_("Brightness"), N_("Screen off delay"), N_("Sleep delay"), N_("Power off delay"),
		N_("Power button (hold)"),
		/* Resume into game (resume.h). */
		N_("Resume game"), N_("Game switcher"),
		N_("PSP emulator"),
		N_("Clock"), N_("Time zone"),
		N_("Show game video"), N_("Game video audio"),
		N_("Theme"), N_("Background"), N_("Accent colour"), N_("Font"),
		N_("Text size"),
		N_("Button sounds"),
		N_("Diagnostic logs"),
		N_("Language"),
		N_("Screensaver sound"), N_("Screensaver delay"),
	};
	return id < SET_COUNT ? pp_tr(labels[id]) : "";
}

/* The Theme setting's values, as Settings shows them. The theme names are names, not translated, but Pixel's: a working
 * name, in the catalogues. */
const char *pp_view_name(int view)
{
	static const char *const names[PP_VIEW_COUNT] = { "Hangar - List", "Hangar - Grid", "Art Book Next", N_("Pixel") };
	view = view >= 0 && view < PP_VIEW_COUNT ? view : VIEW_LIST;
	return view == VIEW_PIXEL ? pp_tr(names[view]) : names[view];
}

int pp_view_carousel(int view) { return view == VIEW_ARTBOOK || view == VIEW_PIXEL; }

const char *pp_view_dir(int view)
{
	static char dirs[PP_VIEW_COUNT][512];
	if (!pp_view_carousel(view)) return "";
	const char *root = getenv("PP_THEMES_DIR");
	snprintf(dirs[view], sizeof dirs[view], "%s/%s", root && *root ? root : PP_THEMES_DIR, g_theme_words[view]);
	return dirs[view];
}

static int g_absent[PP_VIEW_COUNT];
int pp_view_absent(int view) { return view >= 0 && view < PP_VIEW_COUNT && g_absent[view]; }

void pp_themes_look(void)
{
	memset(g_absent, 0, sizeof g_absent);
#ifdef PP_HOST
	const char *root = getenv("PP_THEMES_DIR");
	if (!root || !*root) return;
#endif
	for (int v = 0; v < PP_VIEW_COUNT; v++) {
		struct stat st;
		g_absent[v] = pp_view_carousel(v) && (stat(pp_view_dir(v), &st) != 0 || !S_ISDIR(st.st_mode));
	}
}

const char *pp_view_word(int view) { return g_theme_words[view >= 0 && view < PP_VIEW_COUNT ? view : VIEW_LIST]; }

/* 30 s, 1 m, 1 m 30 s, 6 h. */
static void duration(int s, char *out, size_t len)
{
	if (s < 60) snprintf(out, len, T("%d s"), s);
	else if (s % 3600 == 0) snprintf(out, len, T("%d h"), s / 3600);
	else if (s % 60 == 0) snprintf(out, len, T("%d m"), s / 60);
	else snprintf(out, len, T("%d m %d s"), s / 60, s % 60);
}

int pp_setting_locked(const struct pp_settings *s, enum pp_setting_id id)
{
	switch (id) {
	case SET_SLEEP_AFTER: return s->screen_off_s == 0;
	case SET_SCREENSAVER_SOUND: return s->screensaver_s == 0;
	default: return 0;
	}
}

void pp_setting_value(const struct pp_settings *s, enum pp_setting_id id, char *out, size_t len)
{
	if (pp_setting_locked(s, id)) {
		snprintf(out, len, "%s", id == SET_SCREENSAVER_SOUND ? T("Off") : T("Never"));
		return;
	}
	switch (id) {
	case SET_VOLUME: snprintf(out, len, "%d", s->volume); break;
	case SET_BRIGHTNESS: snprintf(out, len, "%d", s->brightness); break;
	case SET_SCREEN_OFF:
		if (s->screen_off_s == 0) snprintf(out, len, "%s", T("Never"));
		else duration(s->screen_off_s, out, len);
		break;
	case SET_SLEEP_AFTER:
		if (s->sleep_after_s == 0) snprintf(out, len, "%s", T("Immediately"));
		else duration(s->sleep_after_s, out, len);
		break;
	case SET_SLEEP_POWEROFF:
		if (s->sleep_poweroff_s == 0) snprintf(out, len, "%s", T("Never"));
		else duration(s->sleep_poweroff_s, out, len);
		break;
	case SET_POWER_BUTTON: snprintf(out, len, "%s", s->power_button == PWR_OFF_NOW ? T("Power off") : T("Ask first")); break;
	case SET_CLOCK: snprintf(out, len, "%s", s->clock == CLOCK_12 ? T("12-hour") : s->clock == CLOCK_OFF ? T("Off") : T("24-hour")); break;
	case SET_RESUME_GAME: snprintf(out, len, "%s", s->resume_game ? T("On") : T("Off")); break;
	case SET_GAME_SWITCHER: snprintf(out, len, "%s", s->game_switcher ? T("On") : T("Off")); break;
	case SET_PSP_EMULATOR: snprintf(out, len, "%s", s->psp_emulator == PSP_STANDALONE ? T("Standalone") : "RetroArch"); break;
	case SET_BUTTON_SOUNDS: snprintf(out, len, "%s", s->button_sounds ? T("On") : T("Off")); break;
	case SET_SCREENSAVER_SOUND:
		if (s->screensaver_sound) snprintf(out, len, "%d", s->screensaver_sound);
		else snprintf(out, len, "%s", T("Off"));
		break;
	case SET_SCREENSAVER:
		if (s->screensaver_s) duration(s->screensaver_s, out, len);
		else snprintf(out, len, "%s", T("Off"));
		break;
	case SET_DIAG_LOGS: snprintf(out, len, "%s", s->diag_logs ? T("On") : T("Off")); break;
	case SET_GAME_VIDEO: snprintf(out, len, "%s", s->game_video ? T("On") : T("Off")); break;
	case SET_GAME_VIDEO_AUDIO: snprintf(out, len, "%s", s->game_video_audio ? T("On") : T("Off")); break;
	case SET_THEME:
		snprintf(out, len, "%s", pp_view_name(pp_view_absent(s->systems_view) ? VIEW_LIST : s->systems_view));
		break;
	case SET_TEXT_SIZE: snprintf(out, len, "%s", s->text_size == 1 ? T("Large") : T("Normal")); break;
	case SET_BACKGROUND:
		snprintf(out, len, "%s", pp_tr(pp_palettes[s->background >= 0 && s->background < PP_BG_COUNT ? s->background : PP_BG_DEFAULT].name));
		break;
	case SET_FONT: /* the fonts' own names, not translated; Classic is */
		snprintf(out, len, "%s", s->font > PP_FONT_CLASSIC && s->font < PP_FONT_COUNT ? pp_font_infos[s->font].name : T("Classic"));
		break;
	case SET_ACCENT:
		snprintf(out, len, "%s", pp_tr(pp_themes[s->accent >= 0 && s->accent < PP_THEME_COUNT ? s->accent : PP_THEME_DEFAULT].name));
		break;
	case SET_LANGUAGE: snprintf(out, len, "%s", pp_langs[s->language >= 0 && s->language < PP_LANG_COUNT ? s->language : 0].name); break;
	case SET_TIME_ZONE: {
		char o[16];
		int z = s->time_zone >= 0 && s->time_zone < pp_zone_count ? s->time_zone : pp_zone_utc();
		pp_zone_offset_text(z, (long long)time(NULL), o, sizeof o);
		if (pp_zones[z].label[0]) snprintf(out, len, "%s %s", o, pp_tr(pp_zones[z].label));
		else snprintf(out, len, "%s", o);
		break;
	}
	default: snprintf(out, len, "?");
	}
}

/* Steps through a list; an entry equal to never sorts after everything. A value not in the
 * list, from a hand-edited file, moves to the nearest listed value in that direction. */
static int step_list(int *v, const int *steps, int n, int never, int dir)
{
	int cur = *v == never ? 1 << 30 : *v;
	int pick = -1;
	for (int i = 0; i < n; i++) {
		int x = steps[i] == never ? 1 << 30 : steps[i];
		if (dir > 0 && x > cur) { pick = i; break; }
		if (dir < 0 && x < cur) pick = i;
	}
	if (pick < 0) return 0;
	*v = steps[pick];
	return 1;
}

static int step_range(int *v, int lo, int hi, int by, int dir)
{
	int n = *v + dir * by;
	if (n < lo) n = lo;
	if (n > hi) n = hi;
	if (n == *v) return 0;
	*v = n;
	return 1;
}

int pp_setting_step(struct pp_settings *s, enum pp_setting_id id, int dir)
{
	if (pp_setting_locked(s, id)) return 0;
	switch (id) {
	case SET_VOLUME: return step_range(&s->volume, 0, PP_VOLUME_MAX, 1, dir);
	case SET_BRIGHTNESS: return step_range(&s->brightness, 1, PP_BRIGHTNESS_MAX, 1, dir);
	case SET_SCREEN_OFF: return step_list(&s->screen_off_s, g_screen_steps, NSTEPS(g_screen_steps), 0, dir);
	case SET_SLEEP_AFTER:
		return step_list(&s->sleep_after_s, g_sleep_steps, NSTEPS(g_sleep_steps), -1, dir);
	case SET_SLEEP_POWEROFF:
		/* Never (0) first: no value sorts after the rest. */
		return step_list(&s->sleep_poweroff_s, g_sleep_poweroff_steps, NSTEPS(g_sleep_poweroff_steps), -1, dir);
	case SET_POWER_BUTTON: {
		int n = s->power_button == PWR_ASK ? PWR_OFF_NOW : PWR_ASK;
		s->power_button = n;
		return 1;
	}
	case SET_CLOCK: s->clock = (s->clock + (dir > 0 ? 1 : 2)) % 3; return 1;
	case SET_RESUME_GAME: s->resume_game = !s->resume_game; return 1;
	case SET_GAME_SWITCHER: s->game_switcher = !s->game_switcher; return 1;
	case SET_PSP_EMULATOR: s->psp_emulator = s->psp_emulator == PSP_STANDALONE ? PSP_RETROARCH : PSP_STANDALONE; return 1;
	case SET_BUTTON_SOUNDS: s->button_sounds = !s->button_sounds; return 1;
	case SET_SCREENSAVER_SOUND: return step_range(&s->screensaver_sound, 0, PP_SAVER_SOUND_MAX, 1, dir);
	case SET_SCREENSAVER: /* Off (0) first, as Power off delay's Never */
		return step_list(&s->screensaver_s, g_screensaver_steps, NSTEPS(g_screensaver_steps), -1, dir);
	case SET_DIAG_LOGS: s->diag_logs = !s->diag_logs; return 1;
	case SET_GAME_VIDEO: s->game_video = !s->game_video; return 1;
	case SET_GAME_VIDEO_AUDIO: s->game_video_audio = !s->game_video_audio; return 1;
	case SET_THEME: { /* round the themes, both ways, past those whose folder is missing */
		int v = pp_view_absent(s->systems_view) ? VIEW_LIST : s->systems_view;
		do v = ((v + (dir > 0 ? 1 : -1)) % PP_VIEW_COUNT + PP_VIEW_COUNT) % PP_VIEW_COUNT;
		while (pp_view_absent(v));
		s->systems_view = v;
		return 1;
	}
	case SET_TEXT_SIZE: s->text_size = !s->text_size; return 1;
	case SET_FONT: /* round the fonts, both ways */
		s->font = ((s->font + (dir > 0 ? 1 : -1)) % PP_FONT_COUNT + PP_FONT_COUNT) % PP_FONT_COUNT;
		return 1;
	case SET_LANGUAGE: /* round the languages, both ways */
		s->language = ((s->language + (dir > 0 ? 1 : -1)) % PP_LANG_COUNT + PP_LANG_COUNT) % PP_LANG_COUNT;
		return 1;
	case SET_BACKGROUND: /* round the palettes, both ways */
		s->background = ((s->background + (dir > 0 ? 1 : -1)) % PP_BG_COUNT + PP_BG_COUNT) % PP_BG_COUNT;
		return 1;
	case SET_ACCENT: /* round the presets, both ways */
		s->accent = ((s->accent + (dir > 0 ? 1 : -1)) % PP_THEME_COUNT + PP_THEME_COUNT) % PP_THEME_COUNT;
		return 1;
	case SET_TIME_ZONE: return step_range(&s->time_zone, 0, pp_zone_count - 1, 1, dir); /* west to east */
	default: return 0;
	}
}
