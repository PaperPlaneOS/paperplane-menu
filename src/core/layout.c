/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the layout's rules (layout.h). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "draw.h"
#include "hints.h"
#include "icons.h"
#include "layout.h"
#include "media_proto.h"

/* The default style (step 1). With the rules below it gives the screens' original layout at 720x540 and
 * 720x480 (Settings and its rows aside). */
const struct pp_layout_style pp_layout_style_default = {
	.step = PP_STEP_1,
	.margin = 16,
	.title_pad = 8,
	.accent_h = 3,
	.status_icon_h = 14,
	.foot_pad = 4,
	.list_gap = 4,
	.row_pad = 5,
	.scroll_room = 10,
	.scroll_w = 5,
	.scroll_right = 7,
	.scroll_min = 16,
	.art_num = 5, .art_den = 12, /* 300 at 720, the helper's slot (media_proto.h) */
	.art_gap = 8,
	.spare_min = 64,     /* more than the keyboard (52) and File transfer (44) leave at 720x540 */
	.grid_label_cols = 11, .grid_cell_spare = 12, /* 154 x 124: 4 x 3 at 720x540 and 720x480 */
	.grid_icon_max = PP_ICON_PX,
	.grid_gap = 2,
	.grid_right = 8,
	.cell_pad_x = 4, .cell_pad_y = 3,
	.label_margin = 11,
	.dialog_w = 520, .dialog_h = 150,
	.dialog_row_dy = { 14, 62, 104 },
	.power_w = 480, .power_h = 120,
	.power_row_dy = { 16, 66 },
	/* Settings: 27 px rows, the value column at 328 at 720 wide. */
	.set_row_pad = 3,
	.set_label_min = 22,
	.set_value_min = 15,
	.set_value_num = 456, .set_value_den = 1000, /* 328 at 720 wide */
	.set_hint_gap = 5,
	.set_tab_pad = 6,
	.about_label_cols = 10,
	.wifi_info_gap = 4,
	.kb_w = 688,
	.kb_cols = 11, .kb_rows = 5,
	.kb_field_dy = 10,
	.kb_field_pad = 10,
	.kb_msg_gap = 8,
	.kb_keys_gap = 12,
	.kb_key_pad = 14,
	.kb_pitch = 58,
	.kb_pitch_max = 72,
	.xfer_qr = 216,
	.xfer_qr_num = 2, .xfer_qr_den = 5, /* 216 at 540 high */
	.xfer_qr_dy = 12,
	.xfer_qr_gap = 12,
	.xfer_text_cols = 28,
	.xfer_value_title = 1,
	.xfer_value_gap = 2,
	.xfer_row_gap = 14,
	.xfer_line_gap = 24,
	.xfer_rule_min = 8,  /* as at 720x480, where the rule moves up */
	.xfer_line_pad = 16,
	.xfer_bar_gap = 10,
	.xfer_bar_h = 14,
	.files_path_dy = 6,
	.files_actions = 9,
	.files_sel_inset = 8,
	.files_progress_h = 190,
	.files_bar_h = 16, .files_bar_gap = 14,
	.files_info_w = 600,
	.files_info_row_dy = 64,
	.files_info_rows = 6,
	.files_info_label_cols = 10,
	.files_tight_pad = 4,
};

/* Step 2: body 16 x 32, title 24 x 48. What holds text grows with it (rows, dialogs, the keyboard's
 * keys, the boxes' rows); what holds none stays (margins, bars' rules, the art area's share, the
 * scroll bar). The dialogs' rows keep step 1's gaps: a title, 16 px, a line, 18 px, the hints, 22
 * px; the power dialog a title, 18 px, the hints, 30 px. The keyboard and File transfer are tighter,
 * so that they fit 480 high; the grid's labels 9 columns (4 cells across at 720 wide), its icons
 * up to 96 px, three times the line, where two rows of cells hold them. */
const struct pp_layout_style pp_layout_style_step2 = {
	.step = PP_STEP_2,
	.margin = 16,
	.title_pad = 8,      /* the bar 64 */
	.accent_h = 3,
	.status_icon_h = 14,
	.foot_pad = 4,       /* the footer 40 */
	.list_gap = 4,
	.row_pad = 5,        /* rows 42 */
	.scroll_room = 10,
	.scroll_w = 5,
	.scroll_right = 7,
	.scroll_min = 16,
	.art_num = 5, .art_den = 12,
	.art_gap = 8,
	.spare_min = 64,
	.grid_label_cols = 9, .grid_cell_spare = 12, /* 166 x 140: 4 x 2 at 720x540 and 720x480 */
	.grid_icon_max = 96,
	.grid_gap = 2,
	.grid_right = 8,
	.cell_pad_x = 4, .cell_pad_y = 3,
	.label_margin = 11,
	.dialog_w = 680, .dialog_h = 182, /* "Saved settings, overrides and remaps go.": 40 columns and margins */
	.dialog_row_dy = { 14, 78, 128 },
	.power_w = 520, .power_h = 144,   /* "A Yes     X Restart     B No": 28 columns and margins */
	.power_row_dy = { 16, 82 },
	.set_row_pad = 3,
	.set_label_min = 22,
	.set_value_min = 15,
	.set_value_num = 456, .set_value_den = 1000,
	.set_hint_gap = 5,
	.set_tab_pad = 6,
	.about_label_cols = 10,
	.wifi_info_gap = 4,
	.kb_w = 688,
	.kb_cols = 11, .kb_rows = 5,
	.kb_field_dy = 8,
	.kb_field_pad = 6,
	.kb_msg_gap = 6,
	.kb_keys_gap = 8,
	.kb_key_pad = 6,     /* keys 44 */
	.kb_pitch = 48,
	.kb_pitch_max = 80,
	.xfer_qr = 216,      /* less where the height does not allow: 200 at 480 high (5 px modules) */
	.xfer_qr_num = 2, .xfer_qr_den = 5,
	.xfer_qr_dy = 8,
	.xfer_qr_gap = 12,
	.xfer_text_cols = 28,
	.xfer_value_title = 0, /* 28 columns of 24 px leave no room for the code at 720 wide */
	.xfer_value_gap = 0,
	.xfer_row_gap = 4,
	.xfer_line_gap = 8,
	.xfer_rule_min = 4,
	.xfer_line_pad = 4,
	.xfer_bar_gap = 4,
	.xfer_bar_h = 14,
	.files_path_dy = 6,
	.files_actions = 9,
	.files_sel_inset = 8,
	.files_progress_h = 222,
	.files_bar_h = 16, .files_bar_gap = 14,
	.files_info_w = 760, /* 10 label columns, "1023.9 GB (1,099,511,627,776 bytes)" and margins; less on a narrower screen, the values cut */
	.files_info_row_dy = 80,
	.files_info_rows = 6,
	.files_info_label_cols = 10,
	.files_tight_pad = 4,
};

/* Step 3: body 24 x 48, title 32 x 64 (step 1's fonts doubled), for the larger screens (960 wide
 * and more). As step 2, with room for its fonts; the keyboard wider (its bottom row's labels). */
const struct pp_layout_style pp_layout_style_step3 = {
	.step = PP_STEP_3,
	.margin = 16,
	.title_pad = 8,      /* the bar 80 */
	.accent_h = 3,
	.status_icon_h = 14,
	.foot_pad = 4,       /* the footer 56 */
	.list_gap = 4,
	.row_pad = 5,        /* rows 58 */
	.scroll_room = 10,
	.scroll_w = 5,
	.scroll_right = 7,
	.scroll_min = 16,
	.art_num = 5, .art_den = 12,
	.art_gap = 8,
	.spare_min = 64,
	.grid_label_cols = 9, .grid_cell_spare = 12, /* 238 x 172 */
	.grid_icon_max = 144,
	.grid_gap = 2,
	.grid_right = 8,
	.cell_pad_x = 4, .cell_pad_y = 3,
	.label_margin = 11,
	.dialog_w = 920, .dialog_h = 230,
	.dialog_row_dy = { 14, 94, 160 },
	.power_w = 720, .power_h = 176,   /* 28 columns and margins */
	.power_row_dy = { 16, 98 },
	.set_row_pad = 3,
	.set_label_min = 22,
	.set_value_min = 15,
	.set_value_num = 456, .set_value_den = 1000,
	.set_hint_gap = 5,
	.set_tab_pad = 6,
	.about_label_cols = 10,
	.wifi_info_gap = 4,
	.kb_w = 920,         /* "Cancel": 6 columns of 24 px in its key */
	.kb_cols = 11, .kb_rows = 5,
	.kb_field_dy = 8,
	.kb_field_pad = 6,
	.kb_msg_gap = 6,
	.kb_keys_gap = 8,
	.kb_key_pad = 6,     /* keys 60 */
	.kb_pitch = 64,
	.kb_pitch_max = 96,
	.xfer_qr = 216,
	.xfer_qr_num = 2, .xfer_qr_den = 5,
	.xfer_qr_dy = 8,
	.xfer_qr_gap = 12,
	.xfer_text_cols = 28,
	.xfer_value_title = 0,
	.xfer_value_gap = 0,
	.xfer_row_gap = 4,
	.xfer_line_gap = 8,
	.xfer_rule_min = 4,
	.xfer_line_pad = 4,
	.xfer_bar_gap = 4,
	.xfer_bar_h = 14,
	.files_path_dy = 6,
	.files_actions = 9,
	.files_sel_inset = 8,
	.files_progress_h = 270,
	.files_bar_h = 16, .files_bar_gap = 14,
	.files_info_w = 1112, /* as step 2's: less on a narrower screen, the values cut */
	.files_info_row_dy = 96,
	.files_info_rows = 6,
	.files_info_label_cols = 10,
	.files_tight_pad = 4,
};

const struct pp_layout_style *pp_layout_style_for(int step)
{
	return step == PP_STEP_3 ? &pp_layout_style_step3 : step == PP_STEP_2 ? &pp_layout_style_step2 : &pp_layout_style_default;
}

struct pp_layout pp_layout;
int pp_layout_noting;

static int min_i(int a, int b) { return a < b ? a : b; }
static int max_i(int a, int b) { return a > b ? a : b; }

/* The grid's icons (icons.h): every set, smallest first; a big one (any but the first) with
 * this gap between it and its label. */
enum { GRID_BIG_LABEL_GAP = 6, GRID_MIN_COLS = 4, GRID_NARROW_LABEL_MARGIN = 7 };
static const int k_icon_sizes[] = { PP_ICON_SIZES };
#define ICON_SETS ((int)(sizeof k_icon_sizes / sizeof k_icon_sizes[0]))

/* A grid cell's least height with a big icon of px: it, the gap, two label lines and grid_cell_spare. */
static int big_cell_h(const struct pp_layout_style *st, int lh, int px)
{
	return px + GRID_BIG_LABEL_GAP + 2 * lh + st->grid_cell_spare;
}

/* A big icon of px fits: bigger than PP_ICON_PX, no bigger than the style allows, two rows of its
 * cells in grid_h, and it and the selection's inset across a column col_w wide. */
static int big_icon_fits(const struct pp_layout_style *st, int lh, int px, int col_w, int grid_h)
{
	return px > PP_ICON_PX && px <= st->grid_icon_max && grid_h / big_cell_h(st, lh, px) >= 2 &&
	       col_w >= px + 2 * st->cell_pad_x;
}

static struct pp_rect centred_x(int w, int y, int box_w, int box_h, int margin)
{
	int bw = min_i(box_w, w - 2 * margin);
	return (struct pp_rect){ (w - bw) / 2, y, bw, box_h };
}

void pp_layout_make(const struct pp_layout_style *st, int w, int h, struct pp_layout *l)
{
	const int size = st->step >= PP_STEP_1 && st->step < PP_STEPS ? st->step : PP_STEP_1;
	const int cw = pp_fonts[size][0].w, lh = pp_fonts[size][0].h, th = pp_fonts[size][1].h;
	*l = (struct pp_layout){ .step = size, .w = w, .h = h, .cw = cw, .lh = lh, .margin = st->margin };

	/* The title bar: the title font and its padding; body text and icons centred in it, the icons
	 * as many times their size as the bar is 48 px (step 1's), rounded: 1, 1, 2. */
	l->title = (struct pp_rect){ 0, 0, w, th + 2 * st->title_pad };
	l->title_text_y = st->title_pad;
	l->status_text_y = (l->title.h - lh) / 2;
	l->status_scale = max_i(1, (l->title.h + 24) / 48);
	l->status_icon_y = (l->title.h - st->status_icon_h * l->status_scale) / 2;
	l->accent_h = st->accent_h;

	/* The footer: one body line (a cut name scrolls in its row instead). */
	int foot_h = lh + 2 * st->foot_pad;
	l->foot = (struct pp_rect){ 0, h - foot_h, w, foot_h };
	l->foot_text_y = st->foot_pad;
	l->foot_cols = (w - 2 * st->margin) / cw;
	l->bottom = st->no_foot ? h : l->foot.y;

	/* The list: between the bars, a gap from each; as many whole rows as fit. */
	int list_y = l->title.y + l->title.h + st->list_gap;
	l->list = (struct pp_rect){ 0, list_y, w, l->bottom - st->list_gap - list_y };
	l->row_h = lh + 2 * st->row_pad;
	l->row_text_y = st->row_pad;
	l->rows = l->list.h / l->row_h;
	l->scroll_room = st->scroll_room;
	l->scroll_w = st->scroll_w;
	l->scroll_right = st->scroll_right;
	l->scroll_min = st->scroll_min;
	l->list_cols = (w - 2 * st->margin - st->scroll_room) / cw;

	/* The preview: a share of the width, as high as the list, at the right. Its top half the art area, no wider or
	 * taller than the helper's slot, centred in it; under it, an art gap apart, the year's and the stars' row (a line
	 * of the smaller text, draw.h pp_fonts_small), then the synopsis to the preview's bottom; both end at the text
	 * margin. */
	const int pv_w = w * st->art_num / st->art_den, top = l->list.h / 2, text_w = pv_w - (st->margin - st->art_gap);
	l->preview = (struct pp_rect){ w - st->art_gap - pv_w, l->list.y, pv_w, l->list.h };
	int art_w = min_i(MEDIA_MAX_W, pv_w), art_h = min_i(MEDIA_MAX_H, top);
	l->art = (struct pp_rect){ l->preview.x + (pv_w - art_w) / 2, l->preview.y + (top - art_h) / 2, art_w, art_h };
	l->rating = (struct pp_rect){ l->preview.x, l->preview.y + top + st->art_gap, text_w, pp_fonts_small[size].h };
	const int syn_y = l->rating.y + l->rating.h + st->art_gap;
	l->synopsis = (struct pp_rect){ l->preview.x, syn_y, text_w, l->preview.y + l->preview.h - syn_y };
	l->split_w = l->preview.x - st->art_gap;

	/* Messages: the three lines' room centred between the bars. */
	int below_title = l->title.y + l->title.h, between = l->bottom - below_title;
	l->msg_line_h = l->row_h;
	l->msg_y = below_title + (between - 3 * l->msg_line_h) / 2;

	/* The grid: the width less the scroll bar's room, the height from just under the title bar to
	 * the footer, in as many equal cells as fit at the smallest cell's size, the room left over
	 * shared among them. Across: grid_label_cols label columns and their margins. The icon: the
	 * largest set (icons.h) up to the style's grid_icon_max for which two rows of cells fit, a
	 * cell the icon, GRID_BIG_LABEL_GAP, two label lines and grid_cell_spare down and the icon and
	 * the selection's inset across; the rows as many of those cells as fit. In such a cell the
	 * icon, the gap and the two label lines are one block, centred top to bottom. Where no bigger
	 * set fits (and at step 1, grid_icon_max PP_ICON_PX), the 64 px icon and two label lines with
	 * grid_cell_spare down (154 x 124 at step 1): the room they leave (spare) is shared out
	 * 3 : 2 : 1 : 4 above the icon, between it and the label, between the label's lines and below
	 * them, from 8, 2, -2 and 4 px at 12 px spare up to 14, 6, 0 and 12 at 32; past 32 px the whole
	 * is centred in the cell. */
	int grid_y = l->title.y + l->title.h + st->grid_gap;
	const int grid_w = w - st->grid_right, grid_h = l->bottom - grid_y;
	int min_cell_w = st->grid_label_cols * cw + 2 * st->label_margin;
	l->grid_cols = max_i(1, grid_w / min_cell_w);
	/* Fewer than GRID_MIN_COLS columns: the labels' margin down to GRID_NARROW_LABEL_MARGIN where
	 * that gives GRID_MIN_COLS (640x480 Large: 4 x 2). */
	l->label_margin = st->label_margin;
	if (l->grid_cols < GRID_MIN_COLS &&
	    grid_w / (st->grid_label_cols * cw + 2 * GRID_NARROW_LABEL_MARGIN) >= GRID_MIN_COLS) {
		l->label_margin = GRID_NARROW_LABEL_MARGIN;
		min_cell_w = st->grid_label_cols * cw + 2 * l->label_margin;
		l->grid_cols = GRID_MIN_COLS;
	}
	l->icon_px = PP_ICON_PX;
	for (int i = ICON_SETS - 1; i > 0 && l->icon_px == PP_ICON_PX; i--) {
		if (big_icon_fits(st, lh, k_icon_sizes[i], grid_w / l->grid_cols, grid_h)) l->icon_px = k_icon_sizes[i];
	}
	int min_cell_h = l->icon_px > PP_ICON_PX ? big_cell_h(st, lh, l->icon_px) : PP_ICON_PX + 2 * lh + st->grid_cell_spare;
	l->grid_rows = max_i(1, grid_h / min_cell_h);
	l->cell_w = grid_w / l->grid_cols;
	l->cell_h = grid_h / l->grid_rows;
	l->grid = (struct pp_rect){ 0, grid_y, l->grid_cols * l->cell_w, l->grid_rows * l->cell_h };
	l->cell_pad_x = st->cell_pad_x;
	l->cell_pad_y = st->cell_pad_y;
	if (l->icon_px > PP_ICON_PX) {
		l->icon_y = (l->cell_h - l->icon_px - GRID_BIG_LABEL_GAP - 2 * lh) / 2;
		l->label_y = l->icon_y + l->icon_px + GRID_BIG_LABEL_GAP;
		l->label_line_h = lh;
	} else {
		int spare = l->cell_h - PP_ICON_PX - 2 * lh, used = min_i(spare, 32);
		l->icon_y = (3 * used + 44) / 10 + (spare - used) / 2;
		l->label_y = l->icon_y + PP_ICON_PX + (2 * used - 4) / 10;
		l->label_line_h = lh + (used - 32) / 10;
	}
	l->label_cols = (l->cell_w - 2 * l->label_margin) / cw;

	/* Dialogs: centred across, and between the bars. */
	l->dialog = centred_x(w, below_title + (between - st->dialog_h) / 2, st->dialog_w, st->dialog_h, st->margin);
	for (int i = 0; i < 3; i++) l->dialog_row_y[i] = st->dialog_row_dy[i];
	l->power = centred_x(w, below_title + (between - st->power_h) / 2, st->power_w, st->power_h, st->margin);
	for (int i = 0; i < 2; i++) l->power_row_y[i] = st->power_row_dy[i];

	/* Settings: the tab bar under the title bar (a body line set_tab_pad from each side, then the accent rule's
	 * height for the current tab's rule); the hint line just above the footer (a list's gap from it), as many rows
	 * as leave set_hint_gap above it, from a list's gap under the tab bar. The values from set_value_num / set_value_den of
	 * the width (rounded), never nearer the margin than the longest label's end; as many columns as
	 * reach the right margin. About: its labels and values from the list's top, a row's pitch apart. */
	int list_end = l->list.y + l->list.h;
	l->set.row_h = lh + st->set_row_pad;
	l->set.text_y = (st->set_row_pad + 1) / 2;
	l->set.hint_y = l->bottom - st->list_gap - lh;
	l->set.tab_y = l->title.y + l->title.h;
	l->set.tab_text_y = st->set_tab_pad;
	l->set.tab_h = lh + 2 * st->set_tab_pad + st->accent_h;
	l->set.list_y = l->set.tab_y + l->set.tab_h + st->list_gap;
	l->set.rows = (l->set.hint_y - st->set_hint_gap - l->set.list_y) / l->set.row_h;
	l->set.value_x = max_i(st->margin + st->set_label_min * cw,
	                       (w * st->set_value_num + st->set_value_den / 2) / st->set_value_den);
	l->set.value_cols = (w - st->margin - l->set.value_x) / cw;
	l->set.about_label_cols = st->about_label_cols;
	l->set.about_gap = l->row_h - lh;

	/* Wi-Fi: the switch in the list's first row; the network line and the status line under it,
	 * a gap apart; the networks from the list's fourth row, as many whole rows as fit. An empty
	 * list's message centred in the networks' room. */
	l->wifi.info_y = l->list.y + l->row_h + st->wifi_info_gap;
	l->wifi.status_y = l->wifi.info_y + lh + st->wifi_info_gap;
	l->wifi.list_y = l->list.y + 3 * l->row_h;
	l->wifi.rows = (list_end - l->wifi.list_y) / l->row_h;
	l->wifi.msg_y = l->wifi.list_y + (list_end - l->wifi.list_y - lh) / 2;

	/* The keyboard: kb_w at most, less where the screen is narrower, centred; a row of
	 * characters' keys share its width. The key rows kb_pitch apart, closer where the footer
	 * would cut the last. Where they would leave spare_min or more free above the footer, the
	 * rows take a sixth of the room under the message line each (kb_pitch_max at most), the keys
	 * as much taller, the keyboard as much wider (in proportion, as far as the width allows), and
	 * the whole keyboard (the field, the message line and the keys) is centred between the bars. */
	const int kb_rows = st->kb_rows, kb_gap = st->kb_pitch - (lh + 2 * st->kb_key_pad);
	int kb_w = min_i(st->kb_w, w - 2 * st->margin);
	int field_y = below_title + st->kb_field_dy, field_h = lh + 2 * st->kb_field_pad;
	l->kb.text_y = st->kb_field_pad;
	l->kb.msg_y = field_y + field_h + st->kb_msg_gap;
	int msg_end = l->kb.msg_y + lh, keys_y = msg_end + st->kb_keys_gap, kb_room = l->bottom - keys_y;
	int pitch = st->kb_pitch;
	if (kb_room - (kb_rows - 1) * pitch - (pitch - kb_gap) >= st->spare_min) {
		pitch = max_i(st->kb_pitch, min_i(st->kb_pitch_max, kb_room / (kb_rows + 1)));
		kb_w = min_i(st->kb_w * pitch / st->kb_pitch, w - 2 * st->margin);
		int kb_h = field_h + st->kb_msg_gap + lh + st->kb_keys_gap + kb_rows * pitch - kb_gap;
		field_y = below_title + (between - kb_h) / 2;
		l->kb.msg_y = field_y + field_h + st->kb_msg_gap;
		keys_y = l->kb.msg_y + lh + st->kb_keys_gap;
	} else {
		pitch = min_i(pitch, (kb_room - (pitch - kb_gap)) / (kb_rows - 1));
	}
	l->kb.field = (struct pp_rect){ (w - kb_w) / 2, field_y, kb_w, field_h };
	l->kb.keys_y = keys_y;
	l->kb.cols = st->kb_cols;
	l->kb.rows = kb_rows;
	l->kb.key_w = kb_w / st->kb_cols;
	l->kb.key_h = max_i(pitch, st->kb_pitch) - kb_gap;
	l->kb.key_text_y = (l->kb.key_h - lh) / 2;
	l->kb.pitch = pitch;

	/* File transfer: the QR code at the right, xfer_qr_num / xfer_qr_den of the screen's height
	 * (without a footer, of one higher by it) and at least xfer_qr, smaller where the values would not have xfer_text_cols beside it, or
	 * where it and an upload's three lines under it would not fit between the bars. The rule under
	 * the taller of the code and the values, higher where an upload's lines would reach the footer.
	 * Where all of it would leave spare_min or more free above the footer, it is centred between
	 * the bars, the values centred on the code. A one-line message (title font) centred between
	 * the bars. */
	const struct pp_font *vf = &pp_fonts[size][st->xfer_value_title ? 1 : 0];
	const int tw = vf->w, vh = vf->h;
	const int xfer_upload_h = st->xfer_line_pad + lh + st->xfer_line_pad + lh + st->xfer_bar_gap + st->xfer_bar_h + st->xfer_bar_gap + lh;
	int qr = min_i(min_i(max_i(st->xfer_qr, (l->bottom + foot_h) * st->xfer_qr_num / st->xfer_qr_den),
	                     w - 2 * st->margin - st->xfer_qr_gap - st->xfer_text_cols * tw),
	               between - st->xfer_qr_dy - st->xfer_rule_min - xfer_upload_h);
	l->xfer.value_title = st->xfer_value_title;
	l->xfer.value_dy = lh + st->xfer_value_gap;
	l->xfer.row_pitch = l->xfer.value_dy + vh + st->xfer_row_gap;
	l->xfer.status_dy = st->xfer_line_pad;
	l->xfer.upload_dy = st->xfer_line_pad + lh + st->xfer_line_pad;
	l->xfer.bar_dy = lh + st->xfer_bar_gap;
	l->xfer.bar_h = st->xfer_bar_h;
	l->xfer.size_dy = l->xfer.bar_dy + st->xfer_bar_h + st->xfer_bar_gap;
	int values_h = 2 * l->xfer.row_pitch + l->xfer.value_dy + vh, top_h = max_i(qr, values_h);
	int upload_h = l->xfer.upload_dy + l->xfer.size_dy + lh, xfer_h = top_h + st->xfer_line_gap + upload_h;
	(void)xfer_upload_h; /* upload_h, as counted for the code's room */
	int qr_y = below_title + st->xfer_qr_dy, values_y = qr_y;
	if (between - st->xfer_qr_dy - xfer_h >= st->spare_min) {
		qr_y = below_title + (between - xfer_h) / 2 + (top_h - qr) / 2;
		values_y = below_title + (between - xfer_h) / 2 + (top_h - values_h) / 2;
	}
	l->xfer.qr = (struct pp_rect){ w - st->margin - qr, qr_y, qr, qr };
	l->xfer.values_y = values_y;
	l->xfer.text_cols = (l->xfer.qr.x - st->xfer_qr_gap - st->margin) / tw;
	l->xfer.line_y = min_i(max_i(qr_y + qr, values_y + values_h) + st->xfer_line_gap, l->bottom - upload_h);
	l->xfer.msg_y = below_title + (between - th) / 2; /* a message in the title font */

	/* Files: the path line under the title bar, the rows a row's pitch under it (a rule 5 px above
	 * them, as Wi-Fi's), as many whole rows as fit. The boxes over the rows are the question
	 * dialog's width, their lines on its rows (dialog_row_y): the actions box a line in the title
	 * row, then one row an action, its top padding again below; the progress box a title, a name
	 * and the bar on the dialog's rows, a line under the bar. Info as wide as files_info_w at most,
	 * centred across; its height that of its most rows. The boxes centred between the bars (Info at
	 * its tallest), an empty folder's message in the rows' room, as Wi-Fi's. The Delete question
	 * without its line is a row's pitch shorter, its hints on the line's row. */
	l->files.path_y = below_title + st->files_path_dy;
	l->files.list_y = l->files.path_y + l->row_h;
	l->files.rows = (list_end - l->files.list_y) / l->row_h;
	l->files.msg_y = l->files.list_y + (list_end - l->files.list_y - lh) / 2;
	/* The actions box: where it would not fit between the bars, its rows closer (at least the body
	 * font's height), and where that is still not enough, its line too (files_tight_pad above and
	 * below it, as much under the last row). */
	int act_top = st->dialog_row_dy[0], act_head = act_top + th, act_pitch = l->row_h, nact = st->files_actions;
	if (act_head + nact * act_pitch + act_top > between) {
		act_pitch = max_i(lh, (between - act_head - act_top) / nact);
		if (act_head + nact * act_pitch + act_top > between) {
			act_top = st->files_tight_pad;
			act_head = act_top + lh + st->files_tight_pad;
			act_pitch = max_i(lh, min_i(l->row_h, (between - act_head - act_top) / nact));
		}
	}
	int act_h = act_head + nact * act_pitch + act_top;
	l->files.actions = centred_x(w, below_title + (between - act_h) / 2, st->dialog_w, act_h, st->margin);
	l->files.actions_row_y = act_head;
	l->files.actions_line_y = act_top;
	l->files.act_pitch = act_pitch;
	l->files.act_text_y = (act_pitch - lh) / 2;
	l->files.sel_inset = st->files_sel_inset;
	l->files.progress = centred_x(w, below_title + (between - st->files_progress_h) / 2, st->dialog_w, st->files_progress_h, st->margin);
	l->files.bar_y = st->dialog_row_dy[2];
	l->files.bar_h = st->files_bar_h;
	l->files.progress_line_y = l->files.bar_y + st->files_bar_h + st->files_bar_gap;
	/* Info: its rows a list row's pitch apart, closer (at least the body font's height) where the
	 * box would not fit between the bars. */
	int info_pitch = l->row_h;
	if (st->files_info_row_dy + st->files_info_rows * info_pitch + st->dialog_row_dy[0] > between)
		info_pitch = max_i(lh, (between - st->files_info_row_dy - st->dialog_row_dy[0]) / st->files_info_rows);
	int info_h = st->files_info_row_dy + st->files_info_rows * info_pitch + st->dialog_row_dy[0];
	l->files.info = centred_x(w, below_title + (between - info_h) / 2, st->files_info_w, info_h, st->margin);
	l->files.info_row_y = st->files_info_row_dy;
	l->files.info_pitch = info_pitch;
	l->files.info_label_cols = st->files_info_label_cols;
	l->files.confirm_drop = st->dialog_row_dy[2] - st->dialog_row_dy[1];
}

void pp_layout_set(int w, int h)
{
	pp_layout_make(&pp_layout_style_default, w, h, &pp_layout);
}

void pp_layout_use(int step, int foot)
{
	struct pp_layout_style st = *pp_layout_style_for(step);
	st.no_foot = !foot;
	pp_fonts_use(step);
	pp_layout_make(&st, pp_layout.w, pp_layout.h, &pp_layout);
}

const struct pp_font *pp_layout_smaller(void)
{
	return pp_layout.step > PP_STEP_1 ? &pp_fonts[pp_layout.step - 1][0] : &pp_font_body;
}

const struct pp_font *pp_layout_line_font(int cols, int width)
{
	if (pp_layout.step == PP_STEP_1 || cols * pp_font_body.w <= width) return &pp_font_body;
	const struct pp_font *n = pp_layout_smaller();
	return cols * n->w <= width ? n : &pp_font_body;
}

/* A note once a size: the notes said so far (reset when the size changes). */
void pp_layout_note(const char *kind, const char *what)
{
	static char said[4096];
	static int w, h, step;
	char line[256];
	if (!pp_layout_noting) return;
	if (w != pp_layout.w || h != pp_layout.h || step != pp_layout.step) {
		said[0] = 0;
		w = pp_layout.w; h = pp_layout.h; step = pp_layout.step;
	}
	snprintf(line, sizeof line, "%s\"%s\"\n", kind, what);
	if (strstr(said, line)) return;
	if (strlen(said) + strlen(line) < sizeof said) strcat(said, line);
	printf("layout_note %dx%d step %d: %s", pp_layout.w, pp_layout.h, pp_layout.step + 1, line);
}

void pp_layout_room(const char *what, int room)
{
#ifdef PP_HOST
	static int on = -1;
	if (on < 0) on = getenv("PP_LAYOUT_ROOMS") != NULL;
	if (on && pp_layout_noting) printf("layout_room %d\t%s\n", room, what);
#else
	(void)what;
	(void)room;
#endif
}
int pp_layout_cols_fit(const char *what, int room)
{
	pp_layout_room(what, room);
	return (int)pp_text_cols(what) <= room;
}
int pp_layout_line_fits(const char *what, int cols, int width)
{
	pp_layout_room(what, pp_layout.step == PP_STEP_1 ? width / pp_font_body.w : width / pp_layout_smaller()->w);
	if (cols * pp_font_body.w <= width) return 1;
	if (pp_layout.step == PP_STEP_1 || cols * pp_layout_smaller()->w > width) return 0;
	pp_layout_note("in the smaller font: ", what);
	return 1;
}

int pp_layout_hints_fit(const char *hints)
{
	pp_layout_room(hints, pp_layout.foot_cols);
	if (pp_hints_fit(hints, pp_layout.foot_cols, NULL, 0)) return 1;
	if (pp_layout.step == PP_STEP_1) return 0;
	const int cols = (pp_layout.w - 2 * pp_layout.margin) / pp_layout_smaller()->w;
	if (!pp_hints_fit(hints, cols, NULL, 0)) return 0;
	pp_layout_note("footer in the smaller font: ", hints);
	return 1;
}

#define RULE(cond, ...) do { if (!(cond)) { snprintf(why, whylen, __VA_ARGS__); return -1; } } while (0)

static int on_screen(const struct pp_layout *l, const struct pp_rect *r)
{
	return r->w > 0 && r->h > 0 && r->x >= 0 && r->y >= 0 && r->x + r->w <= l->w && r->y + r->h <= l->h;
}

/* r lies inside a. */
static int inside(const struct pp_rect *a, const struct pp_rect *r)
{
	return r->x >= a->x && r->y >= a->y && r->x + r->w <= a->x + a->w && r->y + r->h <= a->y + a->h;
}

/* r lies between the title bar and the footer. */
static int between_bars(const struct pp_layout *l, const struct pp_rect *r)
{
	return r->y >= l->title.y + l->title.h && r->y + r->h <= l->bottom;
}

int pp_layout_check(const struct pp_layout *l, unsigned smaller, char *why, size_t whylen)
{
	const int lh = l->lh, th = pp_fonts[l->step][1].h, list_end = l->list.y + l->list.h;
	const struct pp_layout_style *st = pp_layout_style_for(l->step);
	const struct { const char *name; const struct pp_rect *r; } regions[] = {
		{ "title bar", &l->title }, { "footer", &l->foot }, { "list", &l->list }, { "preview", &l->preview },
		{ "grid", &l->grid }, { "question dialog", &l->dialog }, { "power dialog", &l->power },
	};
	for (size_t i = 0; i < sizeof regions / sizeof regions[0]; i++)
		RULE(on_screen(l, regions[i].r), "layout: the %s is not on the screen", regions[i].name);
	/* Text rows inside their bars. */
	RULE(l->title_text_y >= 0 && l->title_text_y + th <= l->title.h, "layout: the title does not fit its bar");
	RULE(l->status_text_y >= 0 && l->status_text_y + lh <= l->title.h, "layout: the clock does not fit the title bar");
	RULE(l->status_scale >= 1 && l->status_icon_y >= 0 && l->status_icon_y + st->status_icon_h * l->status_scale <= l->title.h - l->accent_h,
	     "layout: the battery reaches the accent rule");
	RULE(l->foot_text_y >= 0 && l->foot_text_y + lh <= l->foot.h, "layout: a hint line does not fit the footer");
	/* The bars and the list apart; whole rows; room for names. */
	RULE(l->title.y + l->title.h <= l->bottom, "layout: the title bar and the footer overlap");
	RULE(between_bars(l, &l->list), "layout: the list overlaps a bar");
	RULE(l->rows >= 1 && l->rows * l->row_h <= l->list.h, "layout: the list's rows do not fit");
	RULE(l->row_text_y >= 0 && l->row_text_y + lh <= l->row_h, "layout: a row's text does not fit its row");
	RULE(l->list_cols >= 20 && (l->w - 2 * l->margin) / pp_fonts[PP_STEP_1][0].w >= 43, "layout: too few columns for names or hints");
	RULE(l->scroll_right >= l->scroll_w && l->scroll_right <= l->scroll_room, "layout: the scroll bar is not in its room");
	/* The preview beside the list, as high as it, with room for names left of it; its boxes inside it, one under the
	 * other: the art in the top half, the stars, then the synopsis, at least two lines of twelve columns. */
	RULE(l->preview.y == l->list.y && l->preview.h == l->list.h && l->preview.x + l->preview.w <= l->w, "layout: the preview is not beside the list");
	RULE(inside(&l->preview, &l->art) && l->art.y + l->art.h <= l->preview.y + l->preview.h / 2, "layout: the art area is not in the preview's top half");
	RULE(l->art.w <= MEDIA_MAX_W && l->art.h <= MEDIA_MAX_H, "layout: the art area is larger than the helper's pictures");
	RULE(inside(&l->preview, &l->rating) && l->rating.y >= l->art.y + l->art.h && l->rating.h >= 8, "layout: the stars are not under the art");
	RULE(inside(&l->preview, &l->synopsis) && l->synopsis.y >= l->rating.y + l->rating.h, "layout: the synopsis is not under the stars");
	RULE(l->synopsis.h >= 2 * lh && l->synopsis.w / l->cw >= 12, "layout: the synopsis has room for fewer than two lines of 12 columns");
	RULE(l->split_w <= l->preview.x && (l->split_w - 2 * l->margin - l->scroll_room) / l->cw >= 16,
	     "layout: no room for names beside the preview");
	/* The grid between the bars, its cells holding an icon over two label lines. */
	RULE(between_bars(l, &l->grid) && l->grid.x + l->grid.w <= l->w - l->scroll_right, "layout: the grid overlaps a bar or its scroll bar");
	RULE(l->cell_w * l->grid_cols <= l->grid.w && l->cell_h * l->grid_rows <= l->grid.h, "layout: the cells do not fit the grid");
	RULE(l->cell_w >= l->icon_px + 2 * l->cell_pad_x && l->icon_y >= l->cell_pad_y, "layout: the icon does not fit its cell");
	RULE(l->icon_y + l->icon_px <= l->label_y && l->label_y + l->label_line_h + lh <= l->cell_h - l->cell_pad_y + 1,
	     "layout: the icon and two label lines do not fit in a cell");
	RULE(l->label_line_h >= lh - 4 && l->label_cols >= 8 && l->label_cols * l->cw <= l->cell_w - 2 * l->cell_pad_x,
	     "layout: a label line does not fit its cell");
	/* The icon: a set; PP_ICON_PX, or the largest set the style allows for which two rows of cells
	 * fit (big_icon_fits): it fits, and no bigger set does. */
	const int grid_w = l->w - st->grid_right, grid_h = l->bottom - l->grid.y;
	int is_set = 0;
	for (int i = 0; i < ICON_SETS; i++) {
		is_set |= l->icon_px == k_icon_sizes[i];
		RULE(k_icon_sizes[i] <= l->icon_px || !big_icon_fits(st, lh, k_icon_sizes[i], l->cell_w, grid_h),
		     "grid: a %d px icon fits, %d drawn", k_icon_sizes[i], l->icon_px);
	}
	RULE(is_set && (l->icon_px == PP_ICON_PX || big_icon_fits(st, lh, l->icon_px, l->cell_w, grid_h)),
	     "grid: the icon's size, %d px", l->icon_px);
	RULE(l->icon_px == PP_ICON_PX || l->icon_y + l->icon_px + GRID_BIG_LABEL_GAP == l->label_y,
	     "grid: the big icon apart from its label");
	/* As many cells as fit, none smaller than the smallest (the step's style: every label as whole
	 * as at 720 wide, the icon's cell), the room left over shared among them: no room for another
	 * column or row, none left over beside or under the cells. */
	const int cell_min_w = st->grid_label_cols * l->cw + 2 * l->label_margin,
	          cell_min_h = l->icon_px > PP_ICON_PX ? big_cell_h(st, lh, l->icon_px) : PP_ICON_PX + 2 * lh + st->grid_cell_spare;
	RULE(l->cell_w >= cell_min_w && l->cell_h >= cell_min_h && l->label_cols >= st->grid_label_cols,
	     "grid: a cell is smaller than the smallest");
	RULE(l->label_margin == st->label_margin ||
	     (l->label_margin == GRID_NARROW_LABEL_MARGIN && l->grid_cols == GRID_MIN_COLS &&
	      grid_w / (st->grid_label_cols * l->cw + 2 * st->label_margin) < GRID_MIN_COLS),
	     "grid: the narrow label margin where the usual one gives enough columns");
	RULE((l->grid_cols + 1) * cell_min_w > grid_w && (l->grid_rows + 1) * cell_min_h > grid_h, "grid: room for more cells");
	RULE(grid_w - l->grid.w < l->grid_cols && grid_h - l->grid.h < l->grid_rows, "grid: room left beside or under the cells");
	/* Messages and dialogs between the bars. */
	RULE(l->msg_y >= l->title.y + l->title.h && l->msg_y + 2 * l->msg_line_h + lh <= l->bottom, "layout: three message lines do not fit");
	RULE(between_bars(l, &l->dialog) && l->dialog_row_y[2] + lh <= l->dialog.h, "layout: the question dialog does not fit");
	RULE(l->dialog_row_y[0] + th <= l->dialog_row_y[1] && l->dialog_row_y[1] + lh <= l->dialog_row_y[2], "layout: the question dialog's rows overlap");
	RULE(between_bars(l, &l->power) && l->power_row_y[0] + th <= l->power_row_y[1] && l->power_row_y[1] + lh <= l->power.h,
	     "layout: the power dialog does not fit");
	/* Wi-Fi: the switch, the network and status lines above the rule over the networks, which are
	 * whole rows above the footer; an empty list's message among them. */
	RULE(l->wifi.info_y >= l->list.y + l->row_h && l->wifi.info_y + lh <= l->wifi.status_y &&
	     l->wifi.status_y + lh <= l->wifi.list_y - 5, "Wi-Fi: the lines over the networks overlap");
	RULE(l->wifi.rows >= 3 && l->wifi.list_y + l->wifi.rows * l->row_h <= list_end, "Wi-Fi: the list reaches the footer");
	RULE(l->wifi.msg_y >= l->wifi.list_y && l->wifi.msg_y + lh <= list_end, "Wi-Fi: an empty list's message does not fit");
	/* The keyboard: the field, the message line and the key rows in order, all above the footer;
	 * a row of keys inside the field's width. */
	RULE(on_screen(l, &l->kb.field) && l->kb.field.x >= l->margin && l->kb.field.y >= l->title.y + l->title.h,
	     "keyboard: the field is not on the screen");
	RULE(l->kb.text_y >= 0 && l->kb.text_y + lh <= l->kb.field.h && l->kb.field.y + l->kb.field.h <= l->kb.msg_y &&
	     l->kb.msg_y + lh <= l->kb.keys_y, "keyboard: the field and message overlap the keys");
	RULE(l->kb.key_text_y >= 0 && l->kb.key_text_y + lh <= l->kb.key_h && l->kb.pitch >= l->kb.key_h,
	     "keyboard: the keys overlap");
	RULE(l->kb.keys_y + (l->kb.rows - 1) * l->kb.pitch + l->kb.key_h <= l->bottom,
	     "keyboard: the keys reach the footer");
	RULE(l->kb.key_w >= l->cw + 4, "keyboard: a key is narrower than a character");
	/* Keys no smaller than the style's, no larger than its most, the label centred, kb_keys_gap
	 * under the message line; a keyboard that would leave spare_min or more free above the footer
	 * is centred between the bars, the field, the message line and the keys together. */
	const int kb_gap = st->kb_pitch - (lh + 2 * st->kb_key_pad);
	const int kb_end = l->kb.keys_y + (l->kb.rows - 1) * l->kb.pitch + l->kb.key_h;
	const int kb_above = l->kb.field.y - (l->title.y + l->title.h), kb_below = l->bottom - kb_end;
	RULE(l->kb.keys_y == l->kb.msg_y + lh + st->kb_keys_gap, "keyboard: the keys are not under the message line");
	RULE(l->kb.key_h >= lh + 2 * st->kb_key_pad && l->kb.key_h + kb_gap <= st->kb_pitch_max && l->kb.pitch <= st->kb_pitch_max,
	     "keyboard: keys smaller than the style's or larger than its most");
	RULE(l->kb.key_text_y == (l->kb.key_h - lh) / 2, "keyboard: a key's label is not centred");
	RULE(kb_below < st->spare_min || (kb_above - kb_below <= 1 && kb_below - kb_above <= 1),
	     "keyboard: room left under the keys");
	return pp_layout_check_screens(l, (PP_SCREEN_SETTINGS | PP_SCREEN_FILES | PP_SCREEN_XFER) & ~smaller, why, whylen);
}

/* The regions of Settings, File transfer and Files (PP_SCREEN_* in screens). */
int pp_layout_check_screens(const struct pp_layout *l, unsigned screens, char *why, size_t whylen)
{
	const int lh = l->lh, th = pp_fonts[l->step][1].h, list_end = l->list.y + l->list.h;
	const struct pp_layout_style *st = pp_layout_style_for(l->step);
	(void)list_end;
	if (screens & PP_SCREEN_SETTINGS) {
		/* Settings: rows, then the hint line above the footer; text inside a row; a value column. */
		RULE(l->set.rows >= 5 && l->set.list_y + l->set.rows * l->set.row_h + st->set_hint_gap <= l->set.hint_y &&
		     l->set.hint_y + lh <= l->bottom, "Settings: the rows and the hint line do not fit above the footer");
		RULE(l->set.text_y >= 0 && l->set.text_y + lh <= l->set.row_h, "Settings: a row's text does not fit");
		RULE(l->set.value_x > l->margin && l->set.value_cols >= st->set_value_min &&
		     l->set.value_x + l->set.value_cols * l->cw <= l->w - l->margin, "Settings: no room for values");
	}
	if (screens & PP_SCREEN_XFER) {
		/* File transfer: the code on the screen right of the values, which have room for the longest
		 * address; the code and the values above the rule; an upload's lines above the footer. */
		const int tw = pp_fonts[l->step][l->xfer.value_title ? 1 : 0].w, vh = pp_fonts[l->step][l->xfer.value_title ? 1 : 0].h;
		RULE(on_screen(l, &l->xfer.qr) && l->xfer.qr.y >= l->title.y + l->title.h, "File transfer: the QR code is not on the screen");
		RULE(l->xfer.text_cols >= 28 && l->margin + l->xfer.text_cols * tw <= l->xfer.qr.x, "File transfer: no room for the address");
		RULE(l->xfer.qr.y + l->xfer.qr.h <= l->xfer.line_y && l->xfer.values_y >= l->title.y + l->title.h &&
		     l->xfer.values_y + 2 * l->xfer.row_pitch + l->xfer.value_dy + vh <= l->xfer.line_y,
		     "File transfer: the code or the values reach the rule");
		RULE(l->xfer.value_dy >= lh && l->xfer.row_pitch >= l->xfer.value_dy + vh && l->xfer.bar_dy >= lh &&
		     l->xfer.size_dy >= l->xfer.bar_dy + l->xfer.bar_h, "File transfer: lines overlap");
		RULE(l->xfer.line_y + l->xfer.upload_dy + l->xfer.size_dy + lh <= l->bottom, "File transfer: the upload's lines reach the footer");
		/* The code at least the style's size where the width and the height allow (its modules no
		 * smaller than at 720x540), xfer_rule_min or more above the rule; the values level with its top
		 * or its middle; where it would all leave spare_min or more free above the footer, it is
		 * centred between the bars. */
		const int upload_h = l->xfer.upload_dy + l->xfer.size_dy + lh;
		const int between = l->bottom - (l->title.y + l->title.h);
		int qr_room = l->w - 2 * l->margin - st->xfer_qr_gap - st->xfer_text_cols * tw;
		if (between - st->xfer_qr_dy - st->xfer_rule_min - upload_h < qr_room) qr_room = between - st->xfer_qr_dy - st->xfer_rule_min - upload_h;
		const int values_h = 2 * l->xfer.row_pitch + l->xfer.value_dy + vh;
		RULE(l->xfer.qr.w >= (qr_room < st->xfer_qr ? qr_room : st->xfer_qr), "File transfer: the QR code is smaller than the style's");
		RULE(l->xfer.qr.y + l->xfer.qr.h + st->xfer_rule_min <= l->xfer.line_y, "File transfer: the code reaches the rule");
		const int off_mid = 2 * l->xfer.values_y + values_h - (2 * l->xfer.qr.y + l->xfer.qr.h);  /* twice the middles' distance */
		RULE(l->xfer.values_y == l->xfer.qr.y || (off_mid >= -2 && off_mid <= 2), "File transfer: the values are not level with the code");
		const int xf_top = l->xfer.qr.y < l->xfer.values_y ? l->xfer.qr.y : l->xfer.values_y;
		const int xf_above = xf_top - (l->title.y + l->title.h);
		const int xf_below = l->bottom - (l->xfer.line_y + l->xfer.upload_dy + l->xfer.size_dy + lh);
		RULE(xf_below < st->spare_min || (xf_above - xf_below <= 1 && xf_below - xf_above <= 1), "File transfer: room left under it");
		RULE(l->xfer.msg_y >= l->title.y + l->title.h && l->xfer.msg_y + th <= l->bottom, "File transfer: the message does not fit");
	}
	if (screens & PP_SCREEN_FILES) {
		/* Files: the path line above the rule over the rows, which are whole rows above the footer;
		 * an empty folder's message among them; the boxes on the screen between the bars, their lines
		 * inside them. */
		const struct pp_rect *fa = &l->files.actions, *fp = &l->files.progress, *fi = &l->files.info;
		RULE(l->files.path_y >= l->title.y + l->title.h && l->files.path_y + lh <= l->files.list_y - 5,
		     "Files: the path line reaches the rows");
		RULE(l->files.rows >= 3 && l->files.list_y + l->files.rows * l->row_h <= list_end, "Files: the list reaches the footer");
		RULE(l->files.msg_y >= l->files.list_y && l->files.msg_y + lh <= list_end, "Files: an empty folder's message does not fit");
		RULE(on_screen(l, fa) && between_bars(l, fa) && on_screen(l, fp) && between_bars(l, fp) && on_screen(l, fi) &&
		     between_bars(l, fi), "Files: a box is not between the bars");
		RULE(l->files.actions_line_y >= 0 && l->files.actions_row_y >= l->files.actions_line_y + lh &&
		     l->files.actions_row_y + st->files_actions * l->files.act_pitch + l->files.actions_line_y <= fa->h &&
		     l->files.act_pitch >= lh && l->files.act_pitch <= l->row_h && l->files.act_text_y == (l->files.act_pitch - lh) / 2 &&
		     l->files.sel_inset >= 0 && l->files.sel_inset < l->margin, "Files: the actions do not fit their box");
		RULE(l->dialog_row_y[0] + th <= l->dialog_row_y[1] && l->dialog_row_y[1] + lh <= l->files.bar_y &&
		     l->files.bar_y + l->files.bar_h <= l->files.progress_line_y && l->files.progress_line_y + lh <= fp->h,
		     "Files: the progress box's lines do not fit");
		RULE(l->files.info_row_y >= l->dialog_row_y[0] + th && l->files.info_label_cols * l->cw + 20 * l->cw <= fi->w - 2 * l->margin &&
		     l->files.info_pitch >= lh && l->files.info_pitch <= l->row_h &&
		     l->files.info_row_y + st->files_info_rows * l->files.info_pitch + l->dialog_row_y[0] <= fi->h,
		     "Files: the Info box's lines do not fit");
		RULE(l->files.confirm_drop >= 0 && l->dialog_row_y[2] - l->files.confirm_drop >= l->dialog_row_y[0] + th,
		     "Files: the Delete question's rows overlap");
	}
	return 0;
}
