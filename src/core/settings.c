/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: settings. */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <sys/stat.h>
#include <time.h>

#include "cellfont.h"
#include "emulators.h"
#include "lang.h"
#include "settings.h"
#include "systems.h"
#include "theme.h"
#include "themes_dir.h"
#include "tz.h"

/* What Left and Right step through, in order. In the screen list "never" (0) comes last; the sleep list has no
 * never. Power off delay: Never first, then 5 m to 8 h. Screensaver delay: Off first, then 1 m to 10 m. */
static const int g_screen_steps[] = { 30, 60, 120, 300, 0 };
static const int g_sleep_steps[] = { 0, 60, 300, 900 };
static const int g_sleep_poweroff_steps[] = { 0, 300, 600, 900, 1800, 3600, 7200, 14400, 28800 };
static const int g_screensaver_steps[] = { 0, 60, 120, 300, 600 };
static const int g_video_delay_steps[] = { 500, 800, 1000, 2000, 3000, 5000, 10000 }; /* ms */
#define PP_VIDEO_DELAY_DEFAULT 800
#define PP_NIGHT_WARMTH_DEFAULT 6
#define PP_NIGHT_BRIGHTNESS_DEFAULT 2
static const char *const g_switch_words[PP_SWITCH_COUNT] = { "mute", "night", "both" };
#define NSTEPS(a) ((int)(sizeof a / sizeof a[0]))

/* Defaults: brightness 7 of 10, the screensaver after 2 min, the screen off 5 min after its start, sleep 1 min after
 * that, power off after 15 min asleep, holding Power powers off at once. */
void pp_settings_defaults(struct pp_settings *s)
{
	memset(s, 0, sizeof *s); /* the theme id's unused bytes too: settings compare whole (tests) */
	s->volume = 14;
	s->bt_volume = 10;
	s->brightness = 7;
	s->side_switch = PP_SWITCH_MUTE;
	s->night_warmth = PP_NIGHT_WARMTH_DEFAULT;
	s->night_brightness = PP_NIGHT_BRIGHTNESS_DEFAULT;
	s->screen_off_s = 300;
	s->sleep_after_s = 60;
	s->sleep_poweroff_s = 900;
	s->power_button = PWR_OFF_NOW;
	s->clock = CLOCK_24;
	s->time_zone = pp_zone_utc();
	/* Clips on, with their sound. */
	s->game_video = 1;
	s->game_video_audio = 1;
	s->video_delay_ms = PP_VIDEO_DELAY_DEFAULT;
	s->game_picture = GP_BOXART;
	/* "Hangar - List" with Background, Accent colour and Font at Theme: Charcoal, Green and Ubuntu, the menu's first
	 * look. Ubuntu's glyph file is read at start; missing or refused: Classic (cellfont.h). */
	snprintf(s->theme, sizeof s->theme, "%s", PP_THEME_HANGAR_LIST);
	s->background = PP_SET_THEME;
	s->accent = PP_SET_THEME;
	s->font = PP_SET_THEME;
	s->theme_roles_ok = 0;
	s->theme_font = -1;
	s->text_size = 0; /* Normal: the device's base step (device_facts.h) */
	s->resume_game = 1;
	s->game_switcher = 1;
	s->button_sounds = 1;
	s->menu_controls = 1;
	s->tap_to_power = 1;
	s->search_button = SEARCH_X;
	s->diag_choice = -1;
	s->language = PP_LANG_EN;
	s->screensaver_s = 120;
	s->screensaver_sound = 0;
	s->game_list = PP_SET_THEME;
	s->update_channel = PP_UPDATE_STABLE;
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

static void set_emulator(struct pp_settings *s, int k, const char *word, size_t n)
{
	memset(s->emulator[k], 0, sizeof s->emulator[k]); /* settings compare whole (tests) */
	memcpy(s->emulator[k], word, n);
}

/* 1 for a line "<system>_emulator". */
static int emulator_line(struct pp_settings *s, const char *key, const char *v)
{
	size_t n = 0;
	for (int k = 0; k < PP_EMU_SYSTEMS; k++) {
		const size_t len = strlen(pp_emu_system(k));
		if (strncasecmp(key, pp_emu_system(k), len) || strcmp(key + len, "_emulator")) continue;
		while ((v[n] >= 'a' && v[n] <= 'z') || (v[n] >= '0' && v[n] <= '9') || v[n] == '-') n++;
		if (n && n <= PP_EMU_WORD_MAX && is_word(v + n, "")) set_emulator(s, k, v, n);
		return 1;
	}
	return 0;
}

/* The built-in themes, in the order Settings offers them: their ids and names. The names are names, not translated, but
 * Pixel's: a working name, in the catalogues. Hangar's two have no folder. */
static const struct { const char *id, *name; int translated, hangar; } g_builtin[] = {
	{ PP_THEME_HANGAR_LIST, "Hangar - List", 0, 1 },
	{ PP_THEME_HANGAR_GRID, "Hangar - Grid", 0, 1 },
	{ "art-book-next", "Art Book Next", 0, 0 },
	{ "pixel", N_("Pixel"), 1, 0 },
	{ "cart", "Cart", 0, 0 },
};
#define BUILTIN_COUNT ((int)(sizeof g_builtin / sizeof g_builtin[0]))

static int builtin(const char *id)
{
	for (int i = 0; i < BUILTIN_COUNT; i++)
		if (!strcmp(g_builtin[i].id, id)) return i;
	return -1;
}

int pp_theme_id_ok(const char *id)
{
	size_t n = 0;
	for (; id[n]; n++)
		if (!((id[n] >= 'a' && id[n] <= 'z') || (id[n] >= '0' && id[n] <= '9') || id[n] == '-')) return 0;
	return n >= 1 && n <= PP_THEME_ID_MAX;
}

/* "theme" or one of n words (each list's i-th entry at stride bytes from the first): PP_SET_THEME or its index; -2
 * for neither. */
static int theme_or_word(const char *v, const char *const *first, size_t stride, int n)
{
	if (is_word(v, "theme")) return PP_SET_THEME;
	for (int i = 0; i < n; i++)
		if (is_word(v, *(const char *const *)((const char *)first + stride * (size_t)i))) return i;
	return -2;
}

/* theme_roles: role:rrggbb pairs, comma-separated, every role once. 0 with *out filled, or -1. */
static int parse_roles(const char *v, struct pp_roles *out)
{
	unsigned seen = 0;
	while (*v) {
		const char *colon = strchr(v, ':');
		if (!colon) return -1;
		int id = -1;
		for (int i = 0; i < PP_ROLE_COUNT; i++)
			if (strlen(pp_role_names[i]) == (size_t)(colon - v) && !strncmp(v, pp_role_names[i], (size_t)(colon - v))) id = i;
		if (id < 0 || (seen >> id & 1u)) return -1;
		pp_px c = 0;
		const char *h = colon + 1;
		for (int k = 0; k < 6; k++) {
			char d = h[k];
			int x = d >= '0' && d <= '9' ? d - '0' : d >= 'a' && d <= 'f' ? d - 'a' + 10 : d >= 'A' && d <= 'F' ? d - 'A' + 10 : -1;
			if (x < 0) return -1;
			c = c << 4 | (pp_px)x;
		}
		pp_role_set(out, id, c);
		seen |= 1u << id;
		v = h + 6;
		if (*v == ',') v++;
		else if (*v == ' ' || *v == '\t' || *v == '\r') {
			while (*v == ' ' || *v == '\t' || *v == '\r') v++;
			if (*v) return -1;
		} else if (*v) return -1;
	}
	return seen == (1u << PP_ROLE_COUNT) - 1 ? 0 : -1;
}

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
	} else if (!strcmp(k, "bt_volume")) {
		if (parse_int(v, &n) && n >= 0 && n <= PP_VOLUME_MAX) s->bt_volume = (int)n;
	} else if (!strcmp(k, "brightness")) {
		if (parse_int(v, &n) && n >= 1 && n <= PP_BRIGHTNESS_MAX) s->brightness = (int)n;
	} else if (!strcmp(k, "side_switch")) {
		for (int i = 0; i < PP_SWITCH_COUNT; i++)
			if (is_word(v, g_switch_words[i])) s->side_switch = i;
	} else if (!strcmp(k, "night_warmth")) {
		if (parse_int(v, &n) && n >= 1 && n <= PP_NIGHT_WARMTH_MAX) s->night_warmth = (int)n;
	} else if (!strcmp(k, "night_brightness")) {
		if (parse_int(v, &n) && n >= 1 && n <= PP_BRIGHTNESS_MAX) s->night_brightness = (int)n;
	} else if (!strcmp(k, "screen_off_s")) {
		if (parse_int(v, &n) && (n == 0 || (n >= 5 && n <= 86400))) s->screen_off_s = (int)n;
	} else if (!strcmp(k, "sleep_after_s")) {
		if (parse_int(v, &n) && n >= 0 && n <= 86400) s->sleep_after_s = (int)n;
	} else if (!strcmp(k, "sleep_poweroff_s")) {
		if (parse_int(v, &n) && (n == 0 || (n >= 60 && n <= 7 * 86400))) s->sleep_poweroff_s = (int)n;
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
	} else if (!strcmp(k, "video_delay_ms")) {
		if (parse_int(v, &n) && n >= 500 && n <= 10000) s->video_delay_ms = (int)n;
	} else if (!strcmp(k, "game_picture")) {
		for (int i = 0; i < GP_COUNT; i++)
			if (is_word(v, gp_words[i])) s->game_picture = i;
	} else if (!strcmp(k, "theme")) {
		char id[PP_THEME_ID_MAX + 2];
		size_t len = strlen(v);
		while (len && (v[len - 1] == ' ' || v[len - 1] == '\t' || v[len - 1] == '\r')) len--;
		if (len < sizeof id) {
			memcpy(id, v, len);
			id[len] = 0;
			if (pp_theme_id_ok(id)) {
				snprintf(s->theme, sizeof s->theme, "%s", id);
				read |= PP_READ_THEME;
			}
		}
	} else if (!strcmp(k, "background")) {
		int i = theme_or_word(v, &pp_palettes[0].key, sizeof pp_palettes[0], PP_BG_COUNT);
		if (i != -2) s->background = i;
	} else if (!strcmp(k, "accent")) {
		int i = theme_or_word(v, &pp_accents[0].key, sizeof pp_accents[0], PP_ACCENT_COUNT);
		if (i != -2) s->accent = i;
	} else if (!strcmp(k, "font")) {
		int i = theme_or_word(v, &pp_font_infos[0].word, sizeof pp_font_infos[0], PP_FONT_COUNT);
		if (i != -2) s->font = i;
	} else if (!strcmp(k, "theme_roles")) {
		struct pp_roles r;
		if (parse_roles(v, &r) == 0) {
			s->theme_roles = r;
			s->theme_roles_ok = 1;
		}
	} else if (!strcmp(k, "theme_font")) {
		for (int i = 0; i < PP_FONT_COUNT; i++)
			if (is_word(v, pp_font_infos[i].word)) s->theme_font = i;
	} else if (!strcmp(k, "resume_game")) {
		int b = on_off(v);
		if (b >= 0) s->resume_game = b;
	} else if (!strcmp(k, "game_switcher")) {
		int b = on_off(v);
		if (b >= 0) s->game_switcher = b;
	} else if (!strcmp(k, "button_sounds")) {
		int b = on_off(v);
		if (b >= 0) s->button_sounds = b;
	} else if (!strcmp(k, "menu_controls")) {
		int b = on_off(v);
		if (b >= 0) s->menu_controls = b;
	} else if (!strcmp(k, "tap_to_power")) {
		int b = on_off(v);
		if (b >= 0) s->tap_to_power = b;
	} else if (!strcmp(k, "diag_logs")) {
		int b = on_off(v);
		if (b >= 0) s->diag_choice = b;
	} else if (emulator_line(s, k, v)) {
	} else if (!strcmp(k, "search_button")) {
		if (is_word(v, "x")) s->search_button = SEARCH_X;
		else if (is_word(v, "select")) s->search_button = SEARCH_SELECT;
		else if (is_word(v, "off")) s->search_button = SEARCH_OFF;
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
	} else if (!strcmp(k, "game_list")) {
		if (is_word(v, "shelf")) s->game_list = PP_GAME_LIST_SHELF;
		else if (is_word(v, "flip")) s->game_list = PP_GAME_LIST_FLIP;
	} else if (!strcmp(k, "focus")) {
		size_t len = 0;
		while (len <= PP_FOCUS_MAX && ((v[len] >= 'A' && v[len] <= 'Z') || (v[len] >= 'a' && v[len] <= 'z') || (v[len] >= '0' && v[len] <= '9')))
			len++;
		char folder[PP_FOCUS_MAX + 1];
		if (is_word(v, "off")) pp_settings_set_focus(s, "");
		else if (len && len <= PP_FOCUS_MAX && is_word(v + len, "")) {
			memcpy(folder, v, len);
			folder[len] = 0;
			pp_settings_set_focus(s, folder);
		}
	} else if (!strcmp(k, "update_channel")) {
		if (is_word(v, "stable")) s->update_channel = PP_UPDATE_STABLE;
		else if (is_word(v, "beta")) s->update_channel = PP_UPDATE_BETA;
	}
	return read;
}

int pp_settings_parse(struct pp_settings *s, const char *text, size_t len)
{
	char line[512]; /* the longest: theme_roles, 18 roles of up to 21 bytes each */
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
	const int bg = s->background, ac = s->accent, font = s->font;
	int n = snprintf(out, len,
		"volume=%d\nbrightness=%d\nscreen_off_s=%d\nsleep_after_s=%d\nsleep_poweroff_s=%d\npower_button=%s\n"
		"clock=%s\ntime_zone=%s\ngame_video=%s\ngame_video_audio=%s\ntheme=%s\nbackground=%s\naccent=%s\nfont=%s\ntext_size=%s\nresume_game=%s\n"
		"game_switcher=%s\nbutton_sounds=%s\n%s%s%slanguage=%s\nscreensaver_s=%d\n"
		"screensaver_sound=%d\n%s%s%sbt_volume=%d\nupdate_channel=%s\nfocus=%s\nmenu_controls=%s\ntap_to_power=%s\n",
		s->volume, s->brightness, s->screen_off_s, s->sleep_after_s, s->sleep_poweroff_s,
		s->power_button == PWR_OFF_NOW ? "off" : "ask", clock[s->clock >= 0 && s->clock <= 2 ? s->clock : 0],
		pp_zones[s->time_zone >= 0 && s->time_zone < pp_zone_count ? s->time_zone : pp_zone_utc()].id, s->game_video ? "on" : "off", s->game_video_audio ? "on" : "off",
		pp_theme_id_ok(s->theme) ? s->theme : PP_THEME_HANGAR_LIST,
		bg >= 0 && bg < PP_BG_COUNT ? pp_palettes[bg].key : "theme", ac >= 0 && ac < PP_ACCENT_COUNT ? pp_accents[ac].key : "theme",
		font >= 0 && font < PP_FONT_COUNT ? pp_font_infos[font].word : "theme", s->text_size == 1 ? "large" : "normal", s->resume_game ? "on" : "off",
		s->game_switcher ? "on" : "off", s->button_sounds ? "on" : "off",
		s->diag_choice >= 0 ? "diag_logs=" : "", s->diag_choice < 0 ? "" : s->diag_choice ? "on" : "off",
		s->diag_choice >= 0 ? "\n" : "",
		pp_langs[s->language >= 0 && s->language < PP_LANG_COUNT ? s->language : PP_LANG_EN].code, s->screensaver_s,
		s->screensaver_sound, s->game_list >= 0 ? "game_list=" : "", s->game_list < 0 ? "" : s->game_list == PP_GAME_LIST_FLIP ? "flip" : "shelf",
		s->game_list >= 0 ? "\n" : "", s->bt_volume,
		s->update_channel == PP_UPDATE_BETA ? "beta" : "stable", s->focus[0] ? s->focus : "off", s->menu_controls ? "on" : "off",
		s->tap_to_power ? "on" : "off");
	if (n < 0 || (size_t)n >= len) return -1;
	if (s->video_delay_ms != PP_VIDEO_DELAY_DEFAULT) n += snprintf(out + n, len - (size_t)n, "video_delay_ms=%d\n", s->video_delay_ms);
	if (s->game_picture > GP_BOXART && s->game_picture < GP_COUNT && (size_t)n < len)
		n += snprintf(out + n, len - (size_t)n, "game_picture=%s\n", gp_words[s->game_picture]);
	if (s->search_button != SEARCH_X && (size_t)n < len)
		n += snprintf(out + n, len - (size_t)n, "search_button=%s\n", s->search_button == SEARCH_SELECT ? "select" : "off");
	if (s->side_switch > PP_SWITCH_MUTE && s->side_switch < PP_SWITCH_COUNT && (size_t)n < len)
		n += snprintf(out + n, len - (size_t)n, "side_switch=%s\n", g_switch_words[s->side_switch]);
	if (s->night_warmth != PP_NIGHT_WARMTH_DEFAULT && (size_t)n < len)
		n += snprintf(out + n, len - (size_t)n, "night_warmth=%d\n", s->night_warmth);
	if (s->night_brightness != PP_NIGHT_BRIGHTNESS_DEFAULT && (size_t)n < len)
		n += snprintf(out + n, len - (size_t)n, "night_brightness=%d\n", s->night_brightness);
	for (int k = 0; k < PP_EMU_SYSTEMS && (size_t)n < len; k++) {
		char system[16];
		size_t i = 0;
		if (!s->emulator[k][0]) continue;
		for (const char *p = pp_emu_system(k); p[i] && i < sizeof system - 1; i++) system[i] = (char)tolower((unsigned char)p[i]);
		n += snprintf(out + n, len - (size_t)n, "%.*s_emulator=%s\n", (int)i, system, s->emulator[k]);
	}
	if ((size_t)n >= len) return -1;
	/* The theme's own roles and body font, once known, for a theme other than Hangar. */
	if (!pp_theme_is_hangar(s->theme) && s->theme_roles_ok) {
		n += snprintf(out + n, len - (size_t)n, "theme_roles=");
		for (int i = 0; i < PP_ROLE_COUNT && (size_t)n < len; i++)
			n += snprintf(out + n, len - (size_t)n, "%s%s:%06x", i ? "," : "", pp_role_names[i],
			              (unsigned)pp_role_get(&s->theme_roles, i) & 0xFFFFFFu);
		if ((size_t)n < len) n += snprintf(out + n, len - (size_t)n, "\n");
	}
	if (!pp_theme_is_hangar(s->theme) && s->theme_font >= 0 && s->theme_font < PP_FONT_COUNT && (size_t)n < len)
		n += snprintf(out + n, len - (size_t)n, "theme_font=%s\n", pp_font_infos[s->theme_font].word);
	return n < 0 || (size_t)n >= len ? -1 : n;
}

/* The labels Settings shows, by pp_setting_id. */
const char *pp_setting_label(enum pp_setting_id id)
{
	static const char *const labels[SET_EMULATOR] = {
		N_("Volume"), N_("Brightness"), N_("Screen off delay"), N_("Sleep delay"), N_("Power off delay"),
		N_("Power button (hold)"),
		/* Resume into game (resume.h). */
		N_("Resume game"), N_("Recent games"),
		N_("Clock"), N_("Time zone"),
		N_("Show preview video"), N_("Play preview audio"),
		N_("Theme"), N_("Background"), N_("Accent colour"), N_("Font"),
		N_("Text size"),
		N_("Button sounds"),
		N_("Diagnostic logs"),
		N_("Language"),
		N_("Screensaver sound"), N_("Screensaver delay"),
		N_("Game list"),
		N_("Update channel"),
		N_("Single system mode"),
		N_("Show menu controls"),
		N_("Tap to power"),
		N_("Preview video delay"), N_("Game picture"),
		N_("Search games"),
		N_("Side switch"), N_("Night warmth"),
	};
	if (id < SET_EMULATOR) return pp_tr(labels[id]);
	for (int i = 0; id < SET_COUNT && i < pp_system_count; i++)
		if (!strcmp(pp_systems[i].key, pp_emu_system(id - SET_EMULATOR))) return pp_systems[i].title;
	return "";
}

int pp_theme_is_builtin(const char *id) { return builtin(id) >= 0; }

int pp_theme_is_hangar(const char *id)
{
	int b = builtin(id);
	return b >= 0 && g_builtin[b].hangar;
}

const char *pp_theme_name(const char *id)
{
	int b = builtin(id);
	if (b < 0) return pp_tdir_name(id); /* a community theme's theme.name, as its author wrote it */
	return g_builtin[b].translated ? pp_tr(g_builtin[b].name) : g_builtin[b].name;
}

const char *pp_theme_dir(const char *id)
{
	static char dirs[BUILTIN_COUNT][512];
	int b = builtin(id);
	if (b < 0) return pp_tdir_build_dir(id);
	if (g_builtin[b].hangar) return "";
	if (!dirs[b][0]) {
		const char *root = getenv("PP_THEMES_DIR");
		snprintf(dirs[b], sizeof dirs[b], "%s/%s", root && *root ? root : PP_THEMES_DIR, id);
	}
	return dirs[b];
}

static int g_absent[BUILTIN_COUNT];
int pp_theme_absent(const char *id)
{
	int b = builtin(id);
	return b < 0 ? !pp_tdir_present(id) : g_absent[b];
}

void pp_themes_look(void)
{
	memset(g_absent, 0, sizeof g_absent);
#ifdef PP_HOST
	const char *root = getenv("PP_THEMES_DIR");
	if (!root || !*root) return;
#endif
	for (int b = 0; b < BUILTIN_COUNT; b++) {
		struct stat st;
		g_absent[b] = !g_builtin[b].hangar && (stat(pp_theme_dir(g_builtin[b].id), &st) != 0 || !S_ISDIR(st.st_mode));
	}
}

int pp_theme_count(void)
{
	int n = 0;
	for (int b = 0; b < BUILTIN_COUNT; b++) n += !g_absent[b];
	return n + pp_tdir_count();
}

const char *pp_theme_at(int i)
{
	for (int b = 0; b < BUILTIN_COUNT; b++)
		if (!g_absent[b] && i-- == 0) return g_builtin[b].id;
	return i < pp_tdir_count() ? pp_tdir_at(i) : PP_THEME_HANGAR_LIST;
}

const char *pp_theme_shown(const struct pp_settings *s) { return pp_theme_absent(s->theme) ? PP_THEME_HANGAR_LIST : s->theme; }

void pp_settings_set_theme(struct pp_settings *s, const char *id)
{
	snprintf(s->theme, sizeof s->theme, "%s", pp_theme_id_ok(id) ? id : PP_THEME_HANGAR_LIST);
	s->background = s->accent = s->font = s->game_list = PP_SET_THEME;
	s->theme_flip = 0;
	s->theme_roles_ok = 0;
	memset(&s->theme_roles, 0, sizeof s->theme_roles);
	s->theme_font = -1;
}

void pp_settings_set_focus(struct pp_settings *s, const char *folder)
{
	memset(s->focus, 0, sizeof s->focus); /* settings compare whole (tests) */
	snprintf(s->focus, sizeof s->focus, "%s", folder);
}

const struct pp_system *pp_focus_system(const struct pp_settings *s)
{
	if (!s->focus[0]) return NULL;
	for (int i = 0; i < pp_system_count; i++)
		if (!strcasecmp(pp_systems[i].key, s->focus)) return &pp_systems[i];
	return NULL;
}

int pp_settings_body_font(const struct pp_settings *s)
{
	if (s->font >= 0 && s->font < PP_FONT_COUNT) return s->font;
	if (pp_theme_is_hangar(s->theme) || s->theme_font < 0 || s->theme_font >= PP_FONT_COUNT) return PP_FONT_UBUNTU;
	return s->theme_font;
}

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
	case SET_NIGHT_WARMTH: return s->side_switch == PP_SWITCH_MUTE;
	case SET_GAME_VIDEO_AUDIO: case SET_VIDEO_DELAY: return !s->game_video;
	default: return 0;
	}
}

static int is_emulator(enum pp_setting_id id) { return id >= SET_EMULATOR && id < SET_COUNT; }

static int g_volume_bt; /* pp_settings_volume_bt */
void pp_settings_volume_bt(int bt) { g_volume_bt = bt != 0; }

static int g_night_on; /* pp_settings_night: written under side_switch.c's lock, read by any thread */
void pp_settings_night(int on) { __atomic_store_n(&g_night_on, on != 0, __ATOMIC_RELAXED); }
static int night(void) { return __atomic_load_n(&g_night_on, __ATOMIC_RELAXED); }
int pp_settings_light(const struct pp_settings *s) { return night() ? s->night_brightness : s->brightness; }

void pp_setting_value(const struct pp_settings *s, enum pp_setting_id id, char *out, size_t len)
{
	if (pp_setting_locked(s, id)) {
		snprintf(out, len, "%s", id == SET_SLEEP_AFTER ? T("Never") : T("Off"));
		return;
	}
	switch (id) {
	case SET_VOLUME: snprintf(out, len, "%d", g_volume_bt ? s->bt_volume : s->volume); break;
	case SET_BRIGHTNESS: snprintf(out, len, "%d", pp_settings_light(s)); break;
	case SET_SIDE_SWITCH:
		snprintf(out, len, "%s", s->side_switch == PP_SWITCH_NIGHT ? T("Night mode") : s->side_switch == PP_SWITCH_BOTH ? T("Both") : T("Mute"));
		break;
	case SET_NIGHT_WARMTH: snprintf(out, len, "%d", s->night_warmth); break;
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
	case SET_BUTTON_SOUNDS: snprintf(out, len, "%s", s->button_sounds ? T("On") : T("Off")); break;
	case SET_SCREENSAVER_SOUND:
		if (s->screensaver_sound) snprintf(out, len, "%d", s->screensaver_sound);
		else snprintf(out, len, "%s", T("Off"));
		break;
	case SET_SCREENSAVER:
		if (s->screensaver_s) duration(s->screensaver_s, out, len);
		else snprintf(out, len, "%s", T("Off"));
		break;
	case SET_DIAG_LOGS: snprintf(out, len, "%s", pp_settings_diag_on(s) ? T("On") : T("Off")); break;
	case SET_UPDATE_CHANNEL: snprintf(out, len, "%s", s->update_channel == PP_UPDATE_BETA ? T("Beta") : T("Stable")); break;
	case SET_GAME_VIDEO: snprintf(out, len, "%s", s->game_video ? T("On") : T("Off")); break;
	case SET_GAME_VIDEO_AUDIO: snprintf(out, len, "%s", s->game_video_audio ? T("On") : T("Off")); break;
	case SET_VIDEO_DELAY:
		if (s->video_delay_ms % 1000) snprintf(out, len, T("%d.%d s"), s->video_delay_ms / 1000, s->video_delay_ms % 1000 / 100);
		else snprintf(out, len, T("%d s"), s->video_delay_ms / 1000);
		break;
	case SET_GAME_PICTURE: {
		static const char *const names[GP_COUNT] = { N_("Box art"), N_("3D box"), N_("Screenshot"), N_("Title screen"), N_("Logo"),
			N_("Mix, screenshot"), N_("Mix, title screen"), N_("Screenshot and logo") };
		snprintf(out, len, "%s", pp_tr(names[s->game_picture >= 0 && s->game_picture < GP_COUNT ? s->game_picture : GP_BOXART]));
		break;
	}
	case SET_MENU_CONTROLS: snprintf(out, len, "%s", s->menu_controls ? T("On") : T("Off")); break;
	case SET_TAP_TO_POWER: snprintf(out, len, "%s", s->tap_to_power ? T("On") : T("Off")); break;
	case SET_SEARCH_BUTTON: /* the buttons' own names, not translated */
		snprintf(out, len, "%s", s->search_button == SEARCH_OFF ? T("Off") : s->search_button == SEARCH_SELECT ? "Select" : "X");
		break;
	case SET_THEME: snprintf(out, len, "%s", pp_theme_name(pp_theme_shown(s))); break;
	case SET_GAME_LIST: snprintf(out, len, "%s", pp_settings_flip(s, s->theme_flip) ? T("Flip") : T("Shelf")); break;
	case SET_TEXT_SIZE: snprintf(out, len, "%s", s->text_size == 1 ? T("Large") : T("Normal")); break;
	case SET_FOCUS: {
		const struct pp_system *sys = pp_focus_system(s);
		snprintf(out, len, "%s", sys ? pp_system_title(sys) : T("Off"));
		break;
	}
	case SET_BACKGROUND:
		snprintf(out, len, "%s", s->background >= 0 && s->background < PP_BG_COUNT ? pp_tr(pp_palettes[s->background].name) : T("Theme"));
		break;
	case SET_FONT: /* the fonts' own names, not translated; Classic is */
		snprintf(out, len, "%s", s->font > PP_FONT_CLASSIC && s->font < PP_FONT_COUNT ? pp_font_infos[s->font].name
		                         : s->font == PP_FONT_CLASSIC                        ? T("Classic")
		                                                                             : T("Theme"));
		break;
	case SET_ACCENT:
		snprintf(out, len, "%s", s->accent >= 0 && s->accent < PP_ACCENT_COUNT ? pp_tr(pp_accents[s->accent].name) : T("Theme"));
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
	default: {
		const struct pp_emulator *e = is_emulator(id) ? pp_emu_offer(pp_emu_system(id - SET_EMULATOR), pp_setting_choice(s, id)) : NULL;
		snprintf(out, len, "%s", e ? e->name : "?");
	}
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

/* The times a delay offers, in Left and Right's order, *n of them, and where its value is; NULL for any other setting. */
static const int *delay_steps(struct pp_settings *s, enum pp_setting_id id, int **v, int *n)
{
	switch (id) {
	case SET_SCREEN_OFF: *v = &s->screen_off_s; *n = NSTEPS(g_screen_steps); return g_screen_steps;
	case SET_SLEEP_AFTER: *v = &s->sleep_after_s; *n = NSTEPS(g_sleep_steps); return g_sleep_steps;
	case SET_SLEEP_POWEROFF: *v = &s->sleep_poweroff_s; *n = NSTEPS(g_sleep_poweroff_steps); return g_sleep_poweroff_steps;
	case SET_SCREENSAVER: *v = &s->screensaver_s; *n = NSTEPS(g_screensaver_steps); return g_screensaver_steps;
	case SET_VIDEO_DELAY: *v = &s->video_delay_ms; *n = NSTEPS(g_video_delay_steps); return g_video_delay_steps;
	default: return NULL;
	}
}

/* Where a setting kept as one of *n numbers in a row is, the first of them *first; NULL for any other. */
static int *word_of(struct pp_settings *s, enum pp_setting_id id, int *n, int *first)
{
	*n = 2;
	*first = 0;
	switch (id) {
	case SET_POWER_BUTTON: return &s->power_button;
	case SET_SEARCH_BUTTON: *n = 3; return &s->search_button;
	case SET_UPDATE_CHANNEL: return &s->update_channel;
	case SET_TEXT_SIZE: return &s->text_size;
	case SET_CLOCK: *n = 3; return &s->clock;
	case SET_SIDE_SWITCH: *n = PP_SWITCH_COUNT; return &s->side_switch;
	case SET_GAME_PICTURE: *n = GP_COUNT; return &s->game_picture;
	case SET_LANGUAGE: *n = PP_LANG_COUNT; return &s->language;
	case SET_TIME_ZONE: *n = pp_zone_count; return &s->time_zone; /* west to east */
	default: *first = PP_SET_THEME; /* Theme, then the others */
	}
	switch (id) {
	case SET_BACKGROUND: *n = PP_BG_COUNT + 1; return &s->background;
	case SET_ACCENT: *n = PP_ACCENT_COUNT + 1; return &s->accent;
	case SET_FONT: *n = PP_FONT_COUNT + 1; return &s->font;
	default: return NULL;
	}
}

int pp_setting_choices(const struct pp_settings *s, enum pp_setting_id id)
{
	int n, first, *v;
	if (id == SET_THEME) return pp_theme_count();
	if (id == SET_GAME_LIST) return 2;
	if (id == SET_FOCUS) return pp_system_count + 1;
	if (is_emulator(id)) return pp_emu_offers(pp_emu_system(id - SET_EMULATOR));
	return delay_steps((struct pp_settings *)s, id, &v, &n) || word_of((struct pp_settings *)s, id, &n, &first) ? n : 0;
}

int pp_setting_choice(const struct pp_settings *s, enum pp_setting_id id)
{
	int n, first, at = 0, *v;
	const int *steps = delay_steps((struct pp_settings *)s, id, &v, &n);
	if (steps) {
		for (int i = 0; i < n; i++)
			if (steps[i] == *v || (steps[i] && steps[i] < *v)) at = i;
		return at;
	}
	if ((v = word_of((struct pp_settings *)s, id, &n, &first))) return *v >= first && *v < first + n ? *v - first : 0;
	if (id == SET_GAME_LIST) return pp_settings_flip(s, s->theme_flip) ? PP_GAME_LIST_FLIP : PP_GAME_LIST_SHELF;
	if (id == SET_FOCUS) {
		const struct pp_system *sys = pp_focus_system(s);
		return sys ? (int)(sys - pp_systems) + 1 : 0;
	}
	if (is_emulator(id)) {
		const struct pp_emulator *e;
		for (int i = 0; (e = pp_emu_offer(pp_emu_system(id - SET_EMULATOR), i)); i++)
			if (!strcmp(e->word, s->emulator[id - SET_EMULATOR])) return i;
		return 0; /* the default */
	}
	for (int i = 0; id == SET_THEME && i < pp_theme_count(); i++)
		if (!strcmp(pp_theme_at(i), pp_theme_shown(s))) at = i;
	return at;
}

void pp_setting_choose(struct pp_settings *s, enum pp_setting_id id, int i)
{
	int n, first, *v;
	const int *steps = delay_steps(s, id, &v, &n);
	if (steps) *v = steps[i];
	else if ((v = word_of(s, id, &n, &first))) *v = first + i;
	else if (id == SET_GAME_LIST) s->game_list = i;
	else if (id == SET_FOCUS) pp_settings_set_focus(s, i ? pp_systems[i - 1].key : "");
	else if (id == SET_THEME) pp_settings_set_theme(s, pp_theme_at(i));
	else if (is_emulator(id)) {
		const struct pp_emulator *e = pp_emu_offer(pp_emu_system(id - SET_EMULATOR), i);
		if (e) set_emulator(s, id - SET_EMULATOR, e->word, strlen(e->word));
	}
}

const char *pp_settings_emulator(const struct pp_settings *s, const char *system)
{
	for (int k = 0; k < PP_EMU_SYSTEMS; k++)
		if (!strcmp(pp_emu_system(k), system)) return s->emulator[k];
	return "";
}

int pp_setting_step(struct pp_settings *s, enum pp_setting_id id, int dir)
{
	int n, *v;
	if (pp_setting_locked(s, id)) return 0;
	const int *steps = delay_steps(s, id, &v, &n);
	if (steps) return step_list(v, steps, n, id == SET_SCREEN_OFF ? 0 : -1, dir); /* its Never last, the others' 0 first */
	switch (id) {
	case SET_VOLUME: return step_range(g_volume_bt ? &s->bt_volume : &s->volume, 0, PP_VOLUME_MAX, 1, dir);
	case SET_BRIGHTNESS: return step_range(night() ? &s->night_brightness : &s->brightness, 1, PP_BRIGHTNESS_MAX, 1, dir);
	case SET_NIGHT_WARMTH: return step_range(&s->night_warmth, 1, PP_NIGHT_WARMTH_MAX, 1, dir);
	case SET_SCREENSAVER_SOUND: return step_range(&s->screensaver_sound, 0, PP_SAVER_SOUND_MAX, 1, dir);
	case SET_TIME_ZONE: return step_range(&s->time_zone, 0, pp_zone_count - 1, 1, dir); /* stops at the ends */
	case SET_RESUME_GAME: s->resume_game = !s->resume_game; return 1;
	case SET_GAME_SWITCHER: s->game_switcher = !s->game_switcher; return 1;
	case SET_BUTTON_SOUNDS: s->button_sounds = !s->button_sounds; return 1;
	case SET_DIAG_LOGS: s->diag_choice = !pp_settings_diag_on(s); return 1; /* the opposite of what is shown */
	case SET_GAME_VIDEO: s->game_video = !s->game_video; return 1;
	case SET_GAME_VIDEO_AUDIO: s->game_video_audio = !s->game_video_audio; return 1;
	case SET_MENU_CONTROLS: s->menu_controls = !s->menu_controls; return 1;
	case SET_TAP_TO_POWER: s->tap_to_power = !s->tap_to_power; return 1;
	default: /* round the choices, both ways */
		n = pp_setting_choices(s, id);
		if (n) pp_setting_choose(s, id, ((pp_setting_choice(s, id) + (dir > 0 ? 1 : -1)) % n + n) % n);
		return n > 0;
	}
}
