/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: button hints in two colours (hints.h). Written for this menu. */
#include <string.h>

#include "hints.h"
#include "lang.h"

static const char *const g_buttons[] = { "A", "B", "X", "Y", "Select", "Start", "L1", "R1", "L2", "R2", "L/R",
                                         "L2/R2", "Left/Right", "Up/Down", "F+Start",
                                         "Hold" /* before a button: "Hold B" (Settings > Input test) */ };

/* The names printed on the button that opens Recent games (chip.h f_name): words too ("F+Start Menu texto"), so a
 * button only as a pair's first word. */
static const char *const g_first_only[] = { "F", "Menu" };

/* The words of a button that a language translates: as they read in the language in force (lang.h). */
static const char *const g_button_words[] = { N_("Left/Right"), N_("Up/Down"), N_("Hold") };

int pp_hints_is_button(const char *s, size_t n)
{
	for (size_t i = 0; i < sizeof g_buttons / sizeof g_buttons[0]; i++) {
		if (strlen(g_buttons[i]) == n && !memcmp(g_buttons[i], s, n)) return 1;
	}
	for (size_t i = 0; i < sizeof g_button_words / sizeof g_button_words[0]; i++) {
		const char *w = pp_tr(g_button_words[i]);
		if (w != g_button_words[i] && strlen(w) == n && !memcmp(w, s, n)) return 1;
	}
	return 0;
}

int pp_hints_word_is_button(const char *s, size_t n, int first)
{
	if (!first && n == 6 && !memcmp(s, "Select", 6)) return 0; /* "A Select": what A does */
	if (pp_hints_is_button(s, n)) return 1;
	for (size_t i = 0; first && i < sizeof g_first_only / sizeof g_first_only[0]; i++)
		if (strlen(g_first_only[i]) == n && !memcmp(g_first_only[i], s, n)) return 1;
	return 0;
}

int pp_hints_fit(const char *hints, int max_cols, char *out, size_t outlen)
{
	enum { GAPS = 16 };
	size_t len = strlen(hints);
	int cols = (int)pp_utf8_cols(hints, len);
	/* The gaps between pairs: where each starts, its width, and the width it is drawn. */
	const char *at[GAPS];
	int was[GAPS], now[GAPS], n = 0;
	for (const char *p = hints; n < GAPS && (p = strstr(p, "  ")) != NULL;) {
		const char *q = p;
		while (*q == ' ') q++;
		at[n] = p;
		was[n] = now[n] = (int)(q - p);
		n++;
		p = q;
	}
	/* One space at a time off the widest gap (the first of equals), never below two. */
	while (cols > max_cols) {
		int widest = -1;
		for (int i = 0; i < n; i++)
			if (now[i] > 2 && (widest < 0 || now[i] > now[widest])) widest = i;
		if (widest < 0) break;
		now[widest]--;
		cols--;
	}
	if (out && outlen) {
		size_t o = 0;
		const char *p = hints;
		for (int i = 0; i <= n; i++) {
			const char *end = i < n ? at[i] : hints + len;
			for (; p < end && o + 1 < outlen; p++) out[o++] = *p;
			if (i == n) break;
			for (int k = 0; k < now[i] && o + 1 < outlen; k++) out[o++] = ' ';
			p = end + was[i];
		}
		out[o] = 0;
	}
	return cols <= max_cols;
}

int pp_hints_draw(const struct pp_font *f, int x, int y, int max_cols, const char *hints, pp_px button, pp_px text)
{
	size_t len = strlen(hints);
	if (max_cols <= 0) return 1;
	int cut = pp_utf8_cols(hints, len) > (size_t)max_cols;
	int room = cut ? (max_cols > 3 ? max_cols - 3 : 0) : max_cols; /* columns of the hints themselves */
	const char *p = hints, *end = hints + len;
	int col = 0, lead = 1, first = 1; /* lead: still in a pair's leading words; first: none of them drawn yet */
	while (p < end && col < room) {
		const char *q = p;
		if (*p == ' ') {
			while (q < end && *q == ' ') q++;
			if (q - p >= 2) lead = first = 1; /* the next pair */
			col += (int)(q - p);
			p = q;
			continue;
		}
		while (q < end && *q != ' ') q++;
		lead = lead && pp_hints_word_is_button(p, (size_t)(q - p), first);
		first = 0;
		pp_text_n(f, x + col * f->w, y, room - col, p, (size_t)(q - p), lead ? button : text);
		col += (int)pp_utf8_cols(p, (size_t)(q - p));
		p = q;
	}
	if (cut) pp_text_n(f, x + room * f->w, y, max_cols - room, "...", 3, text);
	return cut;
}
