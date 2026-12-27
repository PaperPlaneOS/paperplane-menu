/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the systems page as a grid of icons.
 *
 * Linked after the code the first frame runs (Makefile), and only called once the systems are
 * known and the grid is chosen: list view never runs any of it. */
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "chrome.h"
#include "draw.h"
#include "grid.h"
#include "icons.h"
#include "lang.h"
#include "layout.h"
#include "nav.h"
#include "systems.h"
#include "ui_colours.h"
#include "worker.h"

/* The layout's grid (layout.h): GRID_COLS x GRID_ROWS cells between the title bar and the footer,
 * as many as fit, the scroll bar right of them; in a cell an icon (big where the layout says)
 * over a label of up to two lines of LABEL_COLS characters. 720x540: 4 x 3 cells of 178 x 144 from
 * y 50, 13 columns; 720x480: 4 x 3 of 178 x 124, the icon and the label's lines closer. */
#define GRID_X      (pp_layout.grid.x)
#define GRID_Y      (pp_layout.grid.y)
#define CELL_W      (pp_layout.cell_w)
#define CELL_H      (pp_layout.cell_h)
#define CELL_PAD_X  (pp_layout.cell_pad_x)
#define CELL_PAD_Y  (pp_layout.cell_pad_y)
#define LABEL_COLS  (pp_layout.label_cols)
#define ICON_Y      (pp_layout.icon_y)
#define ICON_PX     (pp_layout.icon_px)
#define LABEL_Y     (pp_layout.label_y)
#define LINE_H      (pp_layout.label_line_h)

/* Where a label of len bytes breaks for a first line of LABEL_COLS or fewer (draw.h pp_text_break; 0: none), and
 * where its second line starts. Only asked of a label longer than a line. */
static size_t label_split(const char *s, size_t len, size_t *next)
{
	return pp_text_break(s, len, (size_t)LABEL_COLS, next);
}

/* The label fits whole: one line, or two broken as drawn (draw_label), with no "...". */
static int label_whole(const char *s)
{
	size_t len = strlen(s);
	if (pp_utf8_cols(s, len) <= (size_t)LABEL_COLS) return 1;
	size_t next, split = label_split(s, len, &next);
	return split && pp_utf8_cols(s + next, len - next) <= (size_t)LABEL_COLS;
}

/* The grid's own rules on top of the layout's (pp_layout_check): its page is the layout's; every
 * system's name and Settings whole in its label, at every size and step. 4 x 3 cells at step 1 at
 * 720x540, 720x480 and 640x480; 4 across at 720 wide at step 2. */
int pp_grid_layout_check(char *why, size_t whylen)
{
	PP_LAYOUT_RULE(GRID_COLS >= 1 && GRID_ROWS >= 1, "grid: no cells");
	const int w = pp_layout.w, h = pp_layout.h;
	if (pp_layout.step == PP_STEP_1 && ((w == 720 && (h == 540 || h == 480)) || (w == 640 && h == 480)))
		PP_LAYOUT_RULE(GRID_COLS == 4 && GRID_ROWS == 3, "grid: not 4 x 3 at step 1");
	if (pp_layout.step == PP_STEP_2 && w == 720) PP_LAYOUT_RULE(GRID_COLS == 4, "grid: not 4 across at step 2");
	PP_LAYOUT_RULE(GRID_X + GRID_COLS * CELL_W <= pp_layout.w - pp_layout.scroll_right, "grid: the cells reach the scroll bar");
	for (int i = 0; i < pp_system_count; i++) {
		if (label_whole(pp_systems[i].title)) continue;
		snprintf(why, whylen, "grid: \"%s\" does not fit its label", pp_systems[i].title);
		return -1;
	}
	PP_LAYOUT_RULE(label_whole(T("Settings")), "grid: \"Settings\" does not fit its label");
	return 0;
}

static int g_logged;

static uint64_t now_us(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

static void entry(int i, const char **label, const char **icon, int *dim)
{
	if (i < pp_startup.n_systems) {
		*label = pp_system_title(pp_startup.systems[i]->sys);
		*icon = pp_startup.systems[i]->sys->key;
		*dim = 0;
	} else {
		*label = T("Settings");
		*icon = "_settings";
		*dim = 1;
	}
}

static void line_centred(int cx, int y, const char *s, size_t bytes, pp_px c, int *cut)
{
	size_t cols = pp_utf8_cols(s, bytes);
	if (cols > (size_t)LABEL_COLS) cols = (size_t)LABEL_COLS;
	int x = cx + (CELL_W - (int)cols * pp_font_body.w) / 2;
	if (pp_text_fit(&pp_font_body, x, y, LABEL_COLS, s, bytes, c)) *cut = 1;
}

/* One line if it fits, else broken where it may (label_split) for a first line that fits; the
 * second line ends in "..." if it is still too long. */
static int draw_label(int cx, int cy, const char *s, pp_px c)
{
	size_t len = strlen(s), split, next;
	int cut = 0;
	if (pp_utf8_cols(s, len) <= (size_t)LABEL_COLS) {
		line_centred(cx, cy + LABEL_Y, s, len, c, &cut);
		return cut;
	}
	split = label_split(s, len, &next);
	if (!split) {
		line_centred(cx, cy + LABEL_Y, s, len, c, &cut);
		return 1;
	}
	line_centred(cx, cy + LABEL_Y, s, split, c, &cut);
	line_centred(cx, cy + LABEL_Y + LINE_H, s + next, len - next, c, &cut);
	return cut;
}

void pp_grid_draw(int n, int sel, int *top)
{
	uint64_t t0 = now_us();
	unsigned decode_us0;
	unsigned decoded0 = pp_icon_decoded(&decode_us0);
	if (n <= 0) return;
	*top = pp_grid_top(sel, *top, n, GRID_COLS, GRID_ROWS);
	int missing = 0;
	for (int k = 0; k < GRID_COLS * GRID_ROWS && *top + k < n; k++) {
		int i = *top + k, dim;
		const char *label, *key;
		entry(i, &label, &key, &dim);
		int cx = GRID_X + (k % GRID_COLS) * CELL_W, cy = GRID_Y + (k / GRID_COLS) * CELL_H;
		pp_px fg = dim ? ROLE.text_dim : ROLE.text;
		if (i == sel) {
			pp_fill(cx + CELL_PAD_X, cy + CELL_PAD_Y, CELL_W - 2 * CELL_PAD_X, CELL_H - 2 * CELL_PAD_Y, ROLE.accent);
			fg = ROLE.selected_text;
		}
		const uint8_t *icon = pp_icon_get_px(key, ICON_PX);
		if (!icon) { icon = pp_icon_fallback_px(ICON_PX); missing++; }
		pp_icon_draw_px(icon, ICON_PX, cx + (CELL_W - ICON_PX) / 2, cy + ICON_Y, fg);
		draw_label(cx, cy, label, fg);
	}
	int n_rows = (n + GRID_COLS - 1) / GRID_COLS;
	if (n_rows > GRID_ROWS) { /* scroll bar, as the list's */
		int area = GRID_ROWS * CELL_H, bar_h = area * GRID_ROWS / n_rows;
		int bar_y = GRID_Y + (area - bar_h) * (*top / GRID_COLS) / (n_rows - GRID_ROWS);
		pp_chrome_scroll(pp_layout.w - pp_layout.scroll_right, bar_y, pp_layout.scroll_w, bar_h);
	}
	if (!g_logged) {
		g_logged = 1;
		unsigned decode_us;
		unsigned decoded = pp_icon_decoded(&decode_us);
		pp_log_event("grid_first_draw", "items=%d icons_decoded=%u decode_us=%u draw_us=%llu missing=%d", n,
		             decoded - decoded0, decode_us - decode_us0, (unsigned long long)(now_us() - t0), missing);
	}
}
