/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: Settings > Input test (input_test.h). Written for this menu. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "draw.h"
#include "input.h"
#include "input_test.h"
#include "lang.h"
#include "layout.h"
#include "testlog.h"
#include "ui_colours.h"

/* The button mapped to B_F by its printed name: the chip's (chip.h f_name: "F" on the V4 and the R36S, "Menu" on the
 * H700s). Whether the chip's key map has L3 and R3 (chip.h thumbs: both chips' tables; of the H700s only the RG40XXH
 * sends them): the layout check's widest row. */
#define PP_F_NAME (pp_chip->f_name)
#define CHECK_THUMBS (pp_chip->thumbs)

#define LAY pp_layout

/* ---- the state, while open ---- */

struct point { int x, y; uint64_t t; };
static struct {
	int open;
	int held[PP_BTN_ALL];
	struct pp_itest_hold hold;
	struct pp_input_stick st[2];  /* presence, ranges and the values now: [0] left, [1] right */
	int shown[PP_BTN_ALL];           /* the buttons of the bottom rows this device has */
	unsigned flushes;
	struct point trail[2][ITEST_TRAIL_N]; /* oldest first */
	int tn[2];
	int moved;                    /* a report since the last frame */
	uint64_t last_draw;
	int use_at[2][2];             /* the values at the last report that counted as use */
	int used;
	struct { int n, min[2], max[2]; } win[2]; /* a test boot's stick lines: this second's lowest and highest */
	uint64_t win_at;
	uint64_t freeze_t;            /* host tests (PP_ITEST_FREEZE): a report's time is its number times 20 ms */
	int freeze;
} g;

int pp_itest_active(void) { return g.open; }

static const char *const k_stick_caption[2] = { N_("Left stick"), N_("Right stick") }; /* pp_tr where used */

/* Log names, one word each (test boots). */
static const char *log_name(enum pp_btn b)
{
	static const char *const n[PP_BTN_ALL] = {
		[B_UP] = "Up", [B_DOWN] = "Down", [B_LEFT] = "Left", [B_RIGHT] = "Right", [B_A] = "A", [B_B] = "B", [B_X] = "X",
		[B_Y] = "Y", [B_L1] = "L1", [B_R1] = "R1", [B_L2] = "L2", [B_R2] = "R2", [B_SELECT] = "Select", [B_START] = "Start",
		[B_VOLUP] = "VolUp", [B_VOLDOWN] = "VolDown", [B_POWER] = "Power", [B_L3] = "L3", [B_R3] = "R3",
	};
	if (b == B_F) return PP_F_NAME;
	return (int)b > BTN_NONE_ && (int)b < PP_BTN_ALL && n[b] ? n[b] : "?";
}

static uint64_t clock_now(uint64_t now) { return g.freeze ? g.freeze_t : now; }

/* A report of the joypad's: each stick that moved gets a trail point. */
static void stick_report(void)
{
	uint64_t t = g.freeze ? (g.freeze_t += 20) : pp_now_ms();
	for (int k = 0; k < 2; k++) {
		const struct pp_input_stick *s = &g.st[k];
		if (!s->present) continue;
		int n = g.tn[k];
		if (n && g.trail[k][n - 1].x == s->value[0] && g.trail[k][n - 1].y == s->value[1]) continue;
		if (n == ITEST_TRAIL_N) {
			memmove(g.trail[k], g.trail[k] + 1, (ITEST_TRAIL_N - 1) * sizeof g.trail[k][0]);
			n--;
		}
		g.trail[k][n] = (struct point){ s->value[0], s->value[1], t };
		g.tn[k] = n + 1;
		g.moved = 1;
		/* Use, for the idle timers: a sixteenth of the range from the last such report (a stick at rest that
		 * drifts by a few counts is not). */
		for (int a = 0; a < 2; a++) {
			int step = (s->max[a] - s->min[a]) / 16, d = s->value[a] - g.use_at[k][a];
			if (d > step || -d > step) {
				g.use_at[k][0] = s->value[0];
				g.use_at[k][1] = s->value[1];
				g.used = 1;
				break;
			}
		}
	}
}

/* Another pad's sticks from now on (a controller's, the device's own again). */
static void take_pad(void)
{
	pp_input_sticks(g.st);
	g.tn[0] = g.tn[1] = 0;
	g.win[0].n = g.win[1].n = 0;
	stick_report();
	g.moved = g.used = 1;
	if (pp_testlog) pp_log_event("input_test_pad", "left=%d..%d right=%d..%d", g.st[0].min[0], g.st[0].max[0], g.st[1].min[0], g.st[1].max[0]);
}

static void axis_sink(int axis, int value)
{
	if (!g.open) return;
	if (axis == PP_AXIS_SYNC) { stick_report(); return; }
	if (axis == PP_AXIS_PAD) { take_pad(); return; }
	int k = axis / 2, a = axis % 2;
	if (axis < 0 || axis > PP_AXIS_RY || !g.st[k].present) return;
	if (pp_testlog) {
		if (!g.win[k].n) {
			for (int i = 0; i < 2; i++) g.win[k].min[i] = g.win[k].max[i] = g.st[k].value[i];
			if (!g.win[0].n && !g.win[1].n) g.win_at = pp_now_ms();
		}
		g.win[k].n++;
		if (value < g.win[k].min[a]) g.win[k].min[a] = value;
		if (value > g.win[k].max[a]) g.win[k].max[a] = value;
	}
	g.st[k].value[a] = value;
}

static void log_window(void)
{
	for (int k = 0; k < 2; k++) {
		if (!g.win[k].n) continue;
		pp_log_event("input_test_stick", "stick=%s x_min=%d x_max=%d y_min=%d y_max=%d events=%d", k ? "right" : "left",
		             g.win[k].min[0], g.win[k].max[0], g.win[k].min[1], g.win[k].max[1], g.win[k].n);
		g.win[k].n = 0;
	}
}

void pp_itest_open(uint64_t now)
{
	(void)now;
	memset(&g, 0, sizeof g);
	g.open = 1;
#ifdef PP_HOST
	g.freeze = getenv("PP_ITEST_FREEZE") != NULL;
#endif
	int n = pp_input_sticks(g.st);
	static const enum pp_btn bottom[] = { B_SELECT, B_F, B_START, B_VOLUP, B_VOLDOWN };
	for (size_t i = 0; i < sizeof bottom / sizeof bottom[0]; i++) g.shown[bottom[i]] = pp_input_has(bottom[i]);
	g.shown[B_L3] = g.st[0].present && pp_input_has(B_L3);
	/* R3 with the right stick; a one-stick device's R3 key (device_facts.h sticks 1) with its one stick. */
	g.shown[B_R3] = (g.st[1].present || (pp_cap.sticks == 1 && g.st[0].present)) && pp_input_has(B_R3);
	for (int k = 0; k < 2; k++) {
		g.use_at[k][0] = g.st[k].value[0];
		g.use_at[k][1] = g.st[k].value[1];
	}
	g.flushes = pp_input_flushes();
	pp_input_axis_sink(axis_sink);
	stick_report(); /* each stick's dot where it is */
	g.moved = 0;
	g.used = 0;
	if (pp_testlog)
		pp_log_event("input_test_open", "sticks=%d left=%d..%d,%d..%d right=%d..%d,%d..%d select=%d f=%d start=%d l3=%d r3=%d "
		             "vol_up=%d vol_down=%d", n, g.st[0].min[0], g.st[0].max[0], g.st[0].min[1], g.st[0].max[1], g.st[1].min[0],
		             g.st[1].max[0], g.st[1].min[1], g.st[1].max[1], g.shown[B_SELECT], g.shown[B_F], g.shown[B_START],
		             g.shown[B_L3], g.shown[B_R3], g.shown[B_VOLUP], g.shown[B_VOLDOWN]);
}

static void close_screen(void)
{
	if (pp_testlog) log_window();
	pp_input_axis_sink(NULL);
	g.open = 0;
	if (pp_testlog) pp_log_event("input_test_close", "by=hold_b");
}

/* After a flush (a sleep, say): nothing held, B's hold gone, the sticks as the kernel has them now. */
static int flush_check(void)
{
	if (pp_input_flushes() == g.flushes) return 0;
	g.flushes = pp_input_flushes();
	memset(g.held, 0, sizeof g.held);
	g.hold.down = 0;
	struct pp_input_stick now[2];
	pp_input_sticks(now);
	for (int k = 0; k < 2; k++)
		if (g.st[k].present && now[k].present) memcpy(g.st[k].value, now[k].value, sizeof now[k].value);
	g.tn[0] = g.tn[1] = 0;
	stick_report();
	g.used = 0;
	return 1;
}

void pp_itest_key(enum pp_btn b, int pressed, uint64_t now)
{
	if (!g.open || !pp_itest_takes(b)) return;
	flush_check();
	if (pp_testlog) pp_log_event("input_test_key", "btn=%s down=%d", log_name(b), pressed != 0);
	g.held[b] = pressed != 0;
	if (b == B_B) pp_itest_hold_key(&g.hold, pressed, now);
}

/* A segment of the trail still shows: the one into the newest point fades from the point before it. */
static int fading(uint64_t now)
{
	if (g.freeze) return 0; /* host tests: frames only on keys and reports */
	for (int k = 0; k < 2; k++)
		if (g.tn[k] >= 2 && now < g.trail[k][g.tn[k] - 2].t + ITEST_TRAIL_MS) return 1;
	return 0;
}

int pp_itest_poll(uint64_t now)
{
	if (!g.open) return 0;
	int r = flush_check() ? ITEST_REDRAW : 0;
	if (pp_itest_hold_left(&g.hold, now) == 0) {
		close_screen();
		return ITEST_REDRAW | ITEST_CLOSED;
	}
	if ((g.moved || fading(now)) && now >= g.last_draw + ITEST_FRAME_MS) r |= ITEST_REDRAW;
	if (g.used) {
		g.used = 0;
		r |= ITEST_USED;
	}
	if (pp_testlog && (g.win[0].n || g.win[1].n) && now >= g.win_at + ITEST_LOG_MS) log_window();
	return r;
}

int pp_itest_timeout(uint64_t now, int screen_off)
{
	if (!g.open) return -1;
	int t = pp_itest_hold_left(&g.hold, now);
	if (!screen_off && (g.moved || fading(now))) {
		int f = g.last_draw + ITEST_FRAME_MS > now ? (int)(g.last_draw + ITEST_FRAME_MS - now) : 0;
		if (t < 0 || f < t) t = f;
	}
	if (pp_testlog && (g.win[0].n || g.win[1].n)) {
		int w = g.win_at + ITEST_LOG_MS > now ? (int)(g.win_at + ITEST_LOG_MS - now) : 0;
		if (t < 0 || w < t) t = w;
	}
	return t;
}

/* ---- the layout ---- */

struct box { int x, y, w, h; };
#define BOTTOM_MAX 7
struct itest_lay {
	int cell, gap;                 /* a button's box height (and a cluster cell's side), the gap between boxes */
	struct box shoulder[4];        /* L2 L1 R1 R2 */
	struct box dpad[4];            /* up, down, left, right */
	struct box face[4];            /* X Y A B */
	int d;                         /* a stick's circle, across */
	struct { int on, cx, cap_y, circle_y, val_y, col_w; } stick[2];
	int nbottom;                   /* Select, F, Start, L3, R3, then Vol + and Vol - */
	struct box bottom[BOTTOM_MAX];
	enum pp_btn bottom_btn[BOTTOM_MAX];
	int top, bot;                  /* the room between the bars */
};

static const char *bottom_label(enum pp_btn b)
{
	if (b == B_SELECT) return "Select";
	if (b == B_F) return PP_F_NAME;
	if (b == B_START) return "Start";
	if (b == B_L3) return "L3";
	if (b == B_R3) return "R3";
	if (b == B_VOLUP) return T("Vol +");
	if (b == B_VOLDOWN) return T("Vol -"); /* its last '-' drawn as a minus sign (draw_label) */
	return "";
}

static int cols_of(const char *s) { return (int)pp_text_cols(s); }
/* A button's box: its label and half a column each side. */
static int box_w(const char *label) { return (cols_of(label) + 1) * LAY.cw; }

/* The values line's columns, "X <n>  Y <n>", for the widest values the stick reports. */
static int digits(int v) { char b[16]; return snprintf(b, sizeof b, "%d", v); }
static int values_cols(const struct pp_input_stick *s)
{
	int x = digits(s->min[0]) > digits(s->max[0]) ? digits(s->min[0]) : digits(s->max[0]);
	int y = digits(s->min[1]) > digits(s->max[1]) ? digits(s->min[1]) : digits(s->max[1]);
	return 2 + x + 2 + 2 + y;
}

/* A row of boxes centred on cx at y; returns its width. */
static int row_place(struct itest_lay *L, int from, int to, const int *extra_gap, int cx, int y)
{
	int w = 0;
	for (int i = from; i < to; i++) w += L->bottom[i].w + (i > from ? L->gap + extra_gap[i] : 0);
	int x = cx - w / 2;
	for (int i = from; i < to; i++) {
		if (i > from) x += L->gap + extra_gap[i];
		L->bottom[i].x = x;
		L->bottom[i].y = y;
		x += L->bottom[i].w;
	}
	return w;
}

/* Lays the screen out for these sticks (with their values' columns), these bottom buttons (nsys of Select, F,
 * Start, L3, R3, then nvol volume keys). 0, or -1 and why. Tries, in order: the rows apart by half a line (a line
 * without sticks); a quarter line apart; then the volume keys on the buttons' row (where it is wide enough). A cluster's rows close
 * up (from a box and a quarter line apart to half that) so that the circles keep 4 lines across where they can;
 * 2 lines at the least. */
static int lay_out(struct itest_lay *L, const int on[2], const int vcols[2], const enum pp_btn *btn, int nsys, int nvol,
                   char *why, size_t whylen)
{
	memset(L, 0, sizeof *L);
	const int cw = LAY.cw, lh = LAY.lh, m = LAY.margin, W = LAY.w;
	const int cell = lh + lh / 4, gap = cw / 2, gy = lh / 4, gc = lh / 6;
	const int nsticks = on[0] + on[1];
	L->cell = cell;
	L->gap = gap;
	L->top = LAY.list.y;
	L->bot = LAY.foot.y - (LAY.list.y - LAY.title.y - LAY.title.h);
	const int avail = L->bot - L->top;
	/* The bottom boxes, and their row widths: the volume keys a column further from the rest on one row. */
	L->nbottom = nsys + nvol;
	int extra[BOTTOM_MAX] = { 0 }, sys_w = 0, vol_w = 0;
	for (int i = 0; i < L->nbottom; i++) {
		L->bottom_btn[i] = btn[i];
		L->bottom[i].w = box_w(bottom_label(btn[i]));
		L->bottom[i].h = cell;
		if (i < nsys) sys_w += L->bottom[i].w + (i ? gap : 0);
		else vol_w += L->bottom[i].w + (i > nsys ? gap : 0);
	}
	if (nsys && nvol) extra[nsys] = 2 * cw;
	const int room_w = W - 2 * m, merged_w = sys_w + vol_w + (nsys && nvol ? gap + 2 * cw : 0);
	PP_LAYOUT_RULE(sys_w <= room_w && vol_w <= room_w, "Input test: the buttons' row does not fit");
	/* The sticks' columns: each the widest of its circle, its caption and its values, centred on a quarter of the
	 * width; at most half the room less a column, so that two leave a column between them. */
	int col_min[2] = { 0, 0 };
	for (int k = 0; k < 2; k++)
		if (on[k]) {
			const int cap = cols_of(pp_tr(k_stick_caption[k]));
			col_min[k] = (cap > vcols[k] ? cap : vcols[k]) * cw;
		}
	const int col_max = (room_w - cw) / 2;
	PP_LAYOUT_RULE(col_min[0] <= col_max && col_min[1] <= col_max, "Input test: a stick's values do not fit");
	/* The circles' size: 4 lines wanted, at most 5; at least 1.5 lines, the size two button rows leave at 640x480 in
	 * the Large text size with sticks (the RG40XXH's Menu label keeps its bottom row from merging). The largest that
	 * fits is taken, so any size that fitted 2 lines keeps its layout. */
	const int dmax = 5 * lh < col_max ? 5 * lh : col_max, dwant = 4 * lh < dmax ? 4 * lh : dmax, dmin = lh + lh / 2;
	const int pmax = cell + gy, pmin = (cell + gy + 1) / 2;
	int best = -1, best_d = -1, best_p = 0;
	const int G0 = nsticks ? lh / 2 : lh; /* the rows apart: without sticks there is room for a line */
	for (int t = 0; t < 3; t++) {
		const int G = t ? gy : G0, merged = t == 2;
		if (merged && (!nsys || !nvol || merged_w > room_w)) continue;
		int fixed = cell + G + cell; /* the shoulders, a gap, a cluster's rows' own height (its 2 pitches below) */
		if (nsticks) fixed += G + 2 * lh + 2 * gc;
		if (L->nbottom) fixed += G + (merged || !nsys || !nvol ? cell : 2 * cell + gy);
		int rest = avail - fixed, p, d = 0;
		if (!nsticks) {
			p = rest / 2 > pmax ? pmax : rest / 2;
			if (p < pmin) continue;
		} else {
			p = pmax;
			if (rest - 2 * p < dwant) p = (rest - dwant) / 2 < pmin ? pmin : (rest - dwant) / 2;
			d = rest - 2 * p;
			if (d > dmax) d = dmax;
			if (d < dmin) continue;
		}
		if (!nsticks || d >= dwant) { best = t; best_p = p; best_d = d; break; }
		if (d > best_d) { best = t; best_p = p; best_d = d; }
	}
	PP_LAYOUT_RULE(best >= 0, "Input test: it does not fit between the bars");
	const int G = best ? gy : G0, merged = best == 2, p = best_p, d = best_d;
	L->d = d;
	int used = cell + G + 2 * p + cell;
	if (nsticks) used += G + 2 * lh + 2 * gc + d;
	if (L->nbottom) used += G + (merged || !nsys || !nvol ? cell : 2 * cell + gy);
	int y = L->top + (avail - used) / 2;
	const int qL = W / 4, qR = W - W / 4;
	/* The shoulders: L2 L1 on the left quarter, R1 R2 on the right one, inside the margins. */
	{
		static const char *const lab[4] = { "L2", "L1", "R1", "R2" };
		int wl = box_w(lab[0]) + gap + box_w(lab[1]), wr = box_w(lab[2]) + gap + box_w(lab[3]);
		int xl = qL - wl / 2, xr = qR - wr / 2;
		if (xl < m) xl = m;
		if (xr + wr > W - m) xr = W - m - wr;
		PP_LAYOUT_RULE(xl + wl + gap <= xr, "Input test: the shoulder buttons meet");
		L->shoulder[0] = (struct box){ xl, y, box_w(lab[0]), cell };
		L->shoulder[1] = (struct box){ xl + box_w(lab[0]) + gap, y, box_w(lab[1]), cell };
		L->shoulder[2] = (struct box){ xr, y, box_w(lab[2]), cell };
		L->shoulder[3] = (struct box){ xr + box_w(lab[2]) + gap, y, box_w(lab[3]), cell };
		y += cell + G;
	}
	/* The clusters: three cells across, a cell and a gap apart; the rows p apart. */
	{
		const int hp = cell + gap, cwid = 3 * cell + 2 * gap;
		int cl = qL, cr = qR;
		if (cl - cwid / 2 < m) cl = m + cwid / 2;
		if (cr + cwid / 2 > W - m) cr = W - m - cwid / 2;
		PP_LAYOUT_RULE(cl + cwid / 2 + G <= cr - cwid / 2, "Input test: the d-pad and the buttons meet");
		const int xs[3] = { -hp - cell / 2, -cell / 2, hp - cell / 2 };
		/* up, down, left, right; X (top), Y (left), A (right), B (bottom) */
		L->dpad[0] = (struct box){ cl + xs[1], y, cell, cell };
		L->dpad[1] = (struct box){ cl + xs[1], y + 2 * p, cell, cell };
		L->dpad[2] = (struct box){ cl + xs[0], y + p, cell, cell };
		L->dpad[3] = (struct box){ cl + xs[2], y + p, cell, cell };
		L->face[0] = (struct box){ cr + xs[1], y, cell, cell };
		L->face[1] = (struct box){ cr + xs[0], y + p, cell, cell };
		L->face[2] = (struct box){ cr + xs[2], y + p, cell, cell };
		L->face[3] = (struct box){ cr + xs[1], y + 2 * p, cell, cell };
		y += 2 * p + cell;
	}
	/* The sticks: a caption, the circle, the values, each centred on its column. */
	if (nsticks) {
		y += G;
		for (int k = 0; k < 2; k++) {
			if (!on[k]) continue;
			int w = col_min[k] > d ? col_min[k] : d, cx = k ? qR : qL;
			if (cx - w / 2 < m) cx = m + w / 2;
			if (cx + w / 2 > W - m) cx = W - m - w / 2;
			L->stick[k] = (typeof(L->stick[k])){ 1, cx, y, y + lh + gc, y + lh + gc + d + gc, w };
		}
		if (on[0] && on[1])
			PP_LAYOUT_RULE(L->stick[0].cx + L->stick[0].col_w / 2 + cw <= L->stick[1].cx - L->stick[1].col_w / 2,
			               "Input test: the sticks meet");
		y += 2 * lh + 2 * gc + d;
	}
	if (L->nbottom) {
		y += G;
		if (merged || !nsys || !nvol) row_place(L, 0, L->nbottom, extra, W / 2, y);
		else {
			row_place(L, 0, nsys, extra, W / 2, y);
			row_place(L, nsys, L->nbottom, extra, W / 2, y + cell + gy);
		}
		y += merged || !nsys || !nvol ? cell : 2 * cell + gy;
	}
	PP_LAYOUT_RULE(y <= L->bot, "Input test: it does not fit between the bars");
	for (int i = 0; i < L->nbottom; i++)
		PP_LAYOUT_RULE(L->bottom[i].x >= m && L->bottom[i].x + L->bottom[i].w <= W - m, "Input test: a row is wider than the screen");
	return 0;
}

/* This device's layout: what pp_itest_open found. */
static int lay_device(struct itest_lay *L)
{
	static const enum pp_btn order[] = { B_SELECT, B_F, B_START, B_L3, B_R3, B_VOLUP, B_VOLDOWN };
	enum pp_btn btn[BOTTOM_MAX];
	int nsys = 0, nvol = 0, on[2] = { g.st[0].present, g.st[1].present }, vc[2] = { 0, 0 };
	for (size_t i = 0; i < sizeof order / sizeof order[0]; i++) {
		if (!g.shown[order[i]]) continue;
		btn[nsys + nvol] = order[i];
		if (order[i] == B_VOLUP || order[i] == B_VOLDOWN) nvol++;
		else nsys++;
	}
	for (int k = 0; k < 2; k++)
		if (on[k]) vc[k] = values_cols(&g.st[k]);
	char why[120];
	return lay_out(L, on, vc, btn, nsys, nvol, why, sizeof why);
}

int pp_itest_layout_check(char *why, size_t whylen)
{
	struct itest_lay L;
	const enum pp_btn all[] = { B_SELECT, B_F, B_START, B_L3, B_R3, B_VOLUP, B_VOLDOWN };
	const enum pp_btn some[] = { B_SELECT, B_F, B_START, B_VOLUP, B_VOLDOWN };
	const int nsys = CHECK_THUMBS ? 5 : 3;
	/* Both sticks with 16-bit values ("X -32768  Y -32768"), every button of the platform; then no sticks. */
	const int both[2] = { 1, 1 }, none[2] = { 0, 0 }, wide[2] = { 18, 18 };
	if (lay_out(&L, both, wide, CHECK_THUMBS ? all : some, nsys, 2, why, whylen)) return -1;
	if (lay_out(&L, none, wide, some, 3, 2, why, whylen)) return -1;
	return 0;
}

/* ---- drawing ---- */

static pp_px mix(pp_px a, pp_px b, int k) /* k/256 of b over a */
{
	unsigned r = (((a >> 16) & 0xFF) * (256 - k) + ((b >> 16) & 0xFF) * k) >> 8;
	unsigned gg = (((a >> 8) & 0xFF) * (256 - k) + ((b >> 8) & 0xFF) * k) >> 8;
	unsigned bl = ((a & 0xFF) * (256 - k) + (b & 0xFF) * k) >> 8;
	return (r << 16) | (gg << 8) | bl;
}

static void disc(int cx, int cy, int r, pp_px c)
{
	for (int dy = -r; dy <= r; dy++) {
		int h = (int)pp_itest_isqrt((long long)r * r - (long long)dy * dy);
		pp_fill(cx - h, cy + dy, 2 * h + 1, 1, c);
	}
}

/* A line of square t x t dots from a to b. */
static void line(int x0, int y0, int x1, int y1, int t, pp_px c)
{
	int dx = abs(x1 - x0), dy = -abs(y1 - y0), sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1, err = dx + dy;
	for (;;) {
		pp_fill(x0 - t / 2, y0 - t / 2, t, t, c);
		if (x0 == x1 && y0 == y1) break;
		int e2 = 2 * err;
		if (e2 >= dy) { err += dy; x0 += sx; }
		if (e2 <= dx) { err += dx; y0 += sy; }
	}
}

/* The font's minus sign, which it does not have: '-''s rows, as wide as '+''s bar (the glyphs' own pixels). */
static void draw_minus(int x, int y, pp_px c)
{
	const struct pp_font *f = &pp_font_body;
	const int s = f->scale, gh = f->h / s;
	const uint8_t *minus = f->bits + (size_t)('-' - 32) * (size_t)gh * 2, *plus = f->bits + (size_t)('+' - 32) * (size_t)gh * 2;
	unsigned widest = 0;
	for (int r = 0; r < gh; r++) {
		unsigned b = ((unsigned)plus[r * 2] << 8) | plus[r * 2 + 1];
		if (__builtin_popcount(b) > __builtin_popcount(widest)) widest = b;
	}
	int c0 = -1, c1 = -1;
	for (int col = 0; col < 16; col++)
		if (widest & (0x8000u >> col)) { if (c0 < 0) c0 = col; c1 = col; }
	if (c0 < 0) return;
	for (int r = 0; r < gh; r++)
		if (((unsigned)minus[r * 2] << 8 | minus[r * 2 + 1]) != 0) pp_fill(x + c0 * s, y + r * s, (c1 - c0 + 1) * s, s, c);
}

/* An arrow in a cell's box, pointing up (0), down (1), left (2) or right (3): a head and a stem, original drawing. */
static void draw_arrow(const struct box *b, int dir, pp_px c)
{
	const int a = b->w * 5 / 8, head = a / 2, t = a / 6 > 2 ? a / 6 : 2;
	const int x0 = b->x + (b->w - a) / 2, y0 = b->y + (b->h - a) / 2;
	for (int u = 0; u < a; u++) {      /* along the arrow, from its tip */
		for (int v = 0; v < a; v++) {  /* across it */
			int across = 2 * v - (a - 1); /* in half pixels from the middle */
			int in = u < head ? (across < 0 ? -across : across) <= 2 * u + 1 : (across < 0 ? -across : across) < t;
			if (!in) continue;
			int px = dir < 2 ? v : dir == 2 ? u : a - 1 - u, py = dir < 2 ? (dir == 0 ? u : a - 1 - u) : v;
			pp_fill(x0 + px, y0 + py, 1, 1, c);
		}
	}
}

static void draw_box(const struct box *b, int lit)
{
	pp_fill(b->x, b->y, b->w, b->h, lit ? ROLE.accent : ROLE.panel);
}

static void draw_label(const struct box *b, const char *s, int lit)
{
	pp_px c = lit ? ROLE.selected_text : ROLE.text;
	int n = cols_of(s), x = b->x + (b->w - n * LAY.cw) / 2, y = b->y + (b->h - LAY.lh) / 2;
	size_t len = strlen(s);
	if (len > 1 && s[len - 1] == '-') { /* Vol -: the text, then the minus sign in the last column */
		pp_text_n(&pp_font_body, x, y, n - 1, s, len - 1, c);
		draw_minus(x + (n - 1) * LAY.cw, y, c);
		return;
	}
	pp_text(&pp_font_body, x, y, s, c);
}

static void draw_stick(const struct itest_lay *L, int k, uint64_t now)
{
	const struct pp_input_stick *s = &g.st[k];
	const int cw = LAY.cw, r = L->d / 2, cx = L->stick[k].cx, cy = L->stick[k].circle_y + r;
	const char *cap = pp_tr(k_stick_caption[k]);
	pp_text(&pp_font_body, cx - cols_of(cap) * cw / 2, L->stick[k].cap_y, cap, ROLE.text_dim);
	const int ring = LAY.lh / 12 > 2 ? LAY.lh / 12 : 2, dot = r / 8 > 3 ? r / 8 : 3, rin = r - ring - dot;
	disc(cx, cy, r, ROLE.line);
	disc(cx, cy, r - ring, ROLE.panel);
	/* The trail: each segment into a newer report, fading with the older one's age. */
	const int tw = dot / 2 > 2 ? dot / 2 : 2;
	int px[ITEST_TRAIL_N], py[ITEST_TRAIL_N];
	for (int i = 0; i < g.tn[k]; i++) {
		px[i] = pp_itest_axis_px(g.trail[k][i].x, s->min[0], s->max[0], rin);
		py[i] = pp_itest_axis_px(g.trail[k][i].y, s->min[1], s->max[1], rin);
		pp_itest_clamp(&px[i], &py[i], rin);
	}
	for (int i = 1; i < g.tn[k]; i++) {
		uint64_t age = now - g.trail[k][i - 1].t;
		if (age >= ITEST_TRAIL_MS) continue;
		int a = (int)((ITEST_TRAIL_MS - age) * 200 / ITEST_TRAIL_MS);
		line(cx + px[i - 1], cy + py[i - 1], cx + px[i], cy + py[i], tw, mix(ROLE.panel, ROLE.accent, a));
	}
	int dx = pp_itest_axis_px(s->value[0], s->min[0], s->max[0], rin), dy = pp_itest_axis_px(s->value[1], s->min[1], s->max[1], rin);
	pp_itest_clamp(&dx, &dy, rin);
	disc(cx + dx, cy + dy, dot, ROLE.accent);
	char v[48];
	snprintf(v, sizeof v, "X %d  Y %d", s->value[0], s->value[1]);
	int n = cols_of(v), cols = L->stick[k].col_w / cw;
	if (n > cols) n = cols;
	pp_text_fit(&pp_font_body, cx - n * cw / 2, L->stick[k].val_y, cols, v, strlen(v), ROLE.text);
}

void pp_itest_draw(void)
{
	if (!g.open) return;
	flush_check();
	uint64_t now = pp_now_ms(), t = clock_now(now);
	struct itest_lay L;
	if (lay_device(&L)) return; /* never at a size the host tests check (pp_itest_layout_check) */
	static const char *const shoulder[4] = { "L2", "L1", "R1", "R2" };
	static const enum pp_btn sb[4] = { B_L2, B_L1, B_R1, B_R2 };
	for (int i = 0; i < 4; i++) {
		draw_box(&L.shoulder[i], g.held[sb[i]]);
		draw_label(&L.shoulder[i], shoulder[i], g.held[sb[i]]);
	}
	static const enum pp_btn db[4] = { B_UP, B_DOWN, B_LEFT, B_RIGHT };
	for (int i = 0; i < 4; i++) {
		draw_box(&L.dpad[i], g.held[db[i]]);
		draw_arrow(&L.dpad[i], i, g.held[db[i]] ? ROLE.selected_text : ROLE.text);
	}
	static const char *const face[4] = { "X", "Y", "A", "B" };
	static const enum pp_btn fb[4] = { B_X, B_Y, B_A, B_B };
	for (int i = 0; i < 4; i++) {
		draw_box(&L.face[i], g.held[fb[i]]);
		draw_label(&L.face[i], face[i], g.held[fb[i]]);
	}
	for (int k = 0; k < 2; k++)
		if (L.stick[k].on) draw_stick(&L, k, t);
	for (int i = 0; i < L.nbottom; i++) {
		enum pp_btn b = L.bottom_btn[i];
		draw_box(&L.bottom[i], g.held[b]);
		draw_label(&L.bottom[i], bottom_label(b), g.held[b]);
	}
	g.last_draw = now;
	g.moved = 0;
	/* Points no segment needs any more: all but the newest once faded. */
	for (int k = 0; k < 2; k++) {
		int drop = 0;
		while (drop < g.tn[k] - 1 && t >= g.trail[k][drop].t + ITEST_TRAIL_MS) drop++;
		if (drop) {
			memmove(g.trail[k], g.trail[k] + drop, (size_t)(g.tn[k] - drop) * sizeof g.trail[k][0]);
			g.tn[k] -= drop;
		}
	}
}
