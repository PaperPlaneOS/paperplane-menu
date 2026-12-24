/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the layout, one description of where the shared parts of every screen go,
 * made once from the screen's size and the fonts when the display opens (screen.c). Drawing
 * reads it; nothing is laid out per frame.
 *
 * Two steps, so that a theme can later place and style the regions: a style (struct
 * pp_layout_style: margins, gaps, paddings, counts; pp_layout_style_default is the built-in one) and the
 * rules in layout.c that turn a style and a size into regions (struct pp_layout). A theme can
 * change the style, or move a region after the rules have run; pp_layout_check() says whether the
 * result still holds together.
 *
 * Every number below is a rule, not a choice per size: at 720x540 (the V4) and 720x480 (the RG SP)
 * the rules give the screens' original numbers, and at other sizes regions that fit. The messages
 * and dialogs in the middle of a screen are centred between the title bar and the footer. The few
 * values no rule gives yet are marked "exception" in layout.c (Files' boxes and message). */
#ifndef PP_LAYOUT_H
#define PP_LAYOUT_H

#include <stddef.h>

#include "pp.h"

struct pp_rect { int x, y, w, h; };
struct pp_font;

/* The style: what the rules start from, in pixels unless said. A theme's. */
struct pp_layout_style {
	int step;            /* the text size step it is for (draw.h PP_STEP_*): its fonts */
	int margin;          /* text inset from the screen's left and right */
	int title_pad;       /* above and below the title font in the title bar */
	int accent_h;        /* the accent rule along the bottom of the title bar */
	int status_icon_h;   /* the battery and Wi-Fi icons in the title bar */
	int foot_pad;        /* above and below the footer's line */
	int no_foot;         /* the body to the screen's bottom (pp_layout_use) */
	int list_gap;        /* between a bar (title, footer) and the list */
	int row_pad;         /* above and below the text of a list row */
	int scroll_room;     /* right of a list's rows: where its scroll bar goes */
	int scroll_w;        /* the scroll bar's width */
	int scroll_right;    /* its left edge, counted from the right edge of what it scrolls */
	int scroll_min;      /* its shortest height */
	int art_num, art_den;  /* the art area's width: this share of the screen's, at most the helper's slot */
	int art_gap;         /* right of the art area, and between the list and it */
	/* Tall screens: a block (the keyboard, File transfer) that would leave at least this much
	 * free under it grows and is centred in its room; less, and it stays at the top as it is. */
	int spare_min;
	int grid_label_cols; /* the grid's smallest cell: this many label columns (step 1: 11; steps 2 and 3: 9,
	                        the longest word "(fake-08)") */
	int grid_cell_spare; /* and the icon and two label lines with this much room left over */
	int grid_icon_max;   /* the largest icon set (icons.h PP_ICON_SIZES) the grid may draw: the largest
	                        up to it for which two rows of cells fit, or PP_ICON_PX (layout.c) */
	int grid_gap;        /* between the title bar and the grid */
	int grid_right;      /* right of the cells: the grid's scroll bar */
	int cell_pad_x, cell_pad_y;  /* the selection's inset in a cell */
	int label_margin;    /* least room between a cell's label and the cell's side */
	int dialog_w, dialog_h;  /* the question dialog (Reset RetroArch settings?, Forget, Delete) */
	int dialog_row_dy[3];  /* its title, its line and its hints, from its top */
	int power_w, power_h;  /* the power dialog (Power off?) */
	int power_row_dy[2];   /* its title and hints, from its top */

	/* Settings, and its About page. */
	int set_row_pad;     /* a row: the body font and this much */
	int set_label_min;   /* the longest labels, "Set time automatically": the values at least after it */
	int set_value_min;   /* the longest value that is always the same, "< Immediately >" */
	int set_value_num, set_value_den;  /* the values from this share of the width where that is more */
	int set_hint_gap;    /* the rows to the hint line over the footer */
	int set_tab_pad;     /* the tab bar under the title bar: above and below its line, then the accent rule */
	int about_label_cols;  /* About: Device, Display, Battery, Memory, Menu, and their values after them */
	/* The Wi-Fi screen: the switch, the network and its address, a status line, then the networks
	 * from the fourth row. */
	int wifi_info_gap;   /* the switch to the network line, and that line to the status line */
	/* The keyboard: the text field, a message line, then kb_rows rows of keys. */
	int kb_w;            /* at most: 11 keys of 62 px, and the bottom row's 688 */
	int kb_cols, kb_rows;  /* keys in a row of characters (11); rows, the bottom one included (5) */
	int kb_field_dy;     /* the field, below the title bar */
	int kb_field_pad;    /* above and below the field's text */
	int kb_msg_gap;      /* the field to the message line */
	int kb_keys_gap;     /* the message line to the keys */
	int kb_key_pad;      /* above and below a key's label */
	int kb_pitch;        /* key rows apart, at most, where there is no spare room */
	int kb_pitch_max;    /* and where there is: the keys grow, at most to this */
	/* File transfer: address, user and password (a label over a title-font value each) left of the
	 * QR code; under a rule, the connections and an upload's name, bar and size. */
	int xfer_qr;         /* the QR code's square, at least where the width and the height allow */
	int xfer_qr_num, xfer_qr_den;  /* and this share of the screen's height where that is more */
	int xfer_qr_dy;      /* its top, below the title bar */
	int xfer_qr_gap;     /* between the values and it */
	int xfer_text_cols;  /* value-font columns for the values: the longest address, "http://255.255.255.255:65535" */
	int xfer_value_title;  /* the values in the title font (1) or the body font (0) */
	int xfer_value_gap;  /* a label to its value */
	int xfer_row_gap;    /* a value to the next label */
	int xfer_line_gap;   /* the values or the code to the rule under them */
	int xfer_rule_min;   /* the code to the rule at least, where the rule moves up (an upload's lines above the footer) */
	int xfer_line_pad;   /* the rule to the first line under it, and that line to the next */
	int xfer_bar_gap;    /* the upload's name to its bar, the bar to its size */
	int xfer_bar_h;
	/* Files: the path line, a rule, the rows of names; over them the actions box, the progress box
	 * and the Info box (the question dialog's width, Info its own). */
	int files_path_dy;   /* the path line, below the title bar */
	int files_actions;   /* rows in the actions box */
	int files_sel_inset; /* the selection's inset in the actions box */
	int files_progress_h;
	int files_bar_h, files_bar_gap;  /* the progress bar, and the bar to the line under it */
	int files_info_w;    /* the Info box, at most */
	int files_info_row_dy;  /* its first row, below its top */
	int files_info_rows; /* its rows at most: Type, Size, Contains, Modified, Where, Status */
	int files_info_label_cols;  /* Contains, Modified: the least; wider for a language's labels (files_screen.c) */
	int files_tight_pad; /* the actions box where its rows do not fit at a row's pitch: above and below its line */
};
/* Step 1's, and steps 2 and 3's: the same rules with their fonts and room for them. */
extern const struct pp_layout_style pp_layout_style_default;
extern const struct pp_layout_style pp_layout_style_step2, pp_layout_style_step3;
/* The style for a text size step (draw.h PP_STEP_*). */
const struct pp_layout_style *pp_layout_style_for(int step);

/* The screens laid out by pp_layout_check_screens. Settings is the one screen that may be drawn
 * one step smaller, where it does not fit at a step (its longest label and value side by side: ui.c,
 * a rule for it alone); every other screen fits at every step. */
enum { PP_SCREEN_SETTINGS = 1, PP_SCREEN_FILES = 2, PP_SCREEN_XFER = 4 };

/* The regions, from a style, the screen's size and the fonts. y values inside a region (…_y) are
 * from that region's top. */
struct pp_layout {
	int step;            /* the style's: the fonts it was made for (draw.h pp_fonts) */
	int w, h;            /* the screen */
	int cw, lh;          /* the body font's cell (12 x 24) */
	int margin;          /* text from the screen's sides: 16 */

	/* The title bar: the screen's title on the left, clock (or a message), Wi-Fi and battery on the
	 * right; the accent rule along its bottom. */
	struct pp_rect title;      /* 0, 0, w, 48 */
	int title_text_y;          /* the title font: 8 */
	int status_text_y;         /* body text on the right: 12 */
	int status_icon_y;         /* the battery and Wi-Fi icons: 17 */
	int status_scale;          /* the icons drawn this many times their size: the bar's height over 48, rounded */
	int accent_h;              /* 3 */

	/* The footer: button hints or a message, one line. */
	struct pp_rect foot;       /* 0, h - 32, w, 32 */
	int foot_text_y;           /* 4 */
	int foot_cols;             /* columns between the margins: 57 at 720 */
	int bottom;                /* where the body ends: the footer's top; without a footer the screen's bottom (foot is then
	                              where a message goes, over the body) */

	/* A list (systems, games): rows of body text with a scroll bar on the right. */
	struct pp_rect list;       /* 0, 52, w, 452 at 540 high, 392 at 480 */
	int row_h;                 /* 34 */
	int row_text_y;            /* 5 */
	int rows;                  /* rows shown: 12, 10 */
	int list_cols;             /* name columns at the full width: 56 at 720 */
	int scroll_room, scroll_w, scroll_right, scroll_min;  /* 10, 5, 7, 16 */

	/* List + preview's right side, the preview, right of a game list in a folder with box art, clips or a system
	 * with a gamelist, and the list's width beside it; in it the view's own boxes: the box art or clip (the top
	 * half; the helper scales pictures and clips to fit it, media.c), the row of the release year and the rating's
	 * five stars under it, then the synopsis to the preview's bottom (ui.c, where a theme may place them elsewhere in
	 * the preview). */
	struct pp_rect preview;    /* 412, 52, 300, 452 at 720x540; 412, 52, 300, 392 at 720x480 */
	struct pp_rect art;        /* 412, 52, 300, 226; 412, 52, 300, 196 */
	struct pp_rect rating;     /* 412, 286, 292, 20; 412, 256, 292, 20 */
	struct pp_rect synopsis;   /* 412, 314, 292, 190; 412, 284, 292, 160 */
	int split_w;               /* 404 */

	/* Messages in the middle of the screen (Reading the card..., Starting): up to three lines, their
	 * room centred between the bars. */
	int msg_y, msg_line_h;     /* 214 at 540 high, 184 at 480; 34 */

	/* The systems grid: grid_cols x grid_rows cells, each an icon over a label of up to two lines;
	 * as many cells as fit at the smallest cell's size. */
	struct pp_rect grid;       /* 0, 50, 712, 432 at 540 high, 372 at 480 */
	int grid_cols, grid_rows;  /* 4 x 3 at 720x540 and 720x480 */
	int cell_w, cell_h;        /* 178 x 144, 178 x 124 */
	int cell_pad_x, cell_pad_y;  /* 4, 3 */
	int icon_y;                /* the icon's top: 14, 8 */
	int icon_px;               /* the icon's set (icons.h PP_ICON_SIZES): 64, or a bigger one where the style
	                            * allows it and two rows of cells hold it */
	int label_y, label_line_h; /* 84 and 24, 74 and 22 */
	int label_cols;            /* 13 */
	int label_margin;          /* the labels' least margin: the style's, or narrower for a fourth column */

	/* Dialogs over a screen, centred between the bars. */
	struct pp_rect dialog;     /* the question dialog: 100, 190, 520, 150 at 540 high; y 160 at 480 */
	int dialog_row_y[3];       /* 14, 62, 104 */
	struct pp_rect power;      /* Power off?: 120, 205, 480, 120 at 540 high; y 175 at 480 */
	int power_row_y[2];        /* 16, 66 */

	/* Settings: a label and a value column in rows shorter than a list's, under them a hint line for
	 * the selected row just above the footer. About: a label and its value a row, a value too long for
	 * its line going on to a second. Values at 720x540 (720x480). */
	struct {
		int row_h, text_y;     /* 27, 2 */
		/* The tab bar (General, Appearance, ...): under the title bar, its line tab_pad down, the current
		 * tab's accent rule at its bottom; the rows from list_y, a list's gap under it. */
		int tab_y, tab_h, tab_text_y;  /* 48, 39, 6 */
		int list_y;            /* 91 */
		int rows;              /* rows shown at most: 13 (11) */
		int value_x, value_cols;  /* 328, 31 at 720 wide; 292, 27 at 640 (the longest label decides) */
		int hint_y;            /* the hint line: 454 (394) */
		int about_label_cols;  /* 10 */
		int about_gap;         /* About: a value's last line to the next label: a row's pitch less a line */
	} set;
	/* The Wi-Fi screen: the switch is a list row at list.y; the network line, the status line, and
	 * the networks (list rows, a rule 5 px above them). */
	struct {
		int info_y, status_y;  /* 90, 118 */
		int list_y, rows;      /* 154; 9 (7) */
		int msg_y;             /* an empty list's message, centred in the networks' room: 304 (274) */
	} wifi;
	/* The keyboard: the field (its text field_text_y down), the message line, then rows of keys,
	 * each key_w (the bottom row's keys in proportion, across the field's width). On a tall screen
	 * the keys are taller (wider too where the width allows) and the whole keyboard is centred
	 * between the bars. */
	struct {
		struct pp_rect field;  /* 16, 58, 688, 44 at 720 wide; 608 wide at 640 */
		int text_y;            /* 10 */
		int msg_y, keys_y;     /* 110, 146 */
		int cols, rows;        /* 11 keys in a row of characters; 5 rows, the bottom one's included */
		int key_w, key_h, key_text_y, pitch;  /* 62 (55 at 640), 52, 14, 58 (56) */
	} kb;
	/* File transfer: on a tall screen the code is larger and everything centred between the bars,
	 * the values centred on the code. */
	struct {
		struct pp_rect qr;     /* the QR code's square: 488, 60, 216, 216 at 720 wide */
		int values_y;          /* the first label: 60, the code's top */
		int text_cols;         /* value-font columns left of it: 28 */
		int value_title;       /* the values in the title font (step 1) or the body font (steps 2, 3) */
		int value_dy, row_pitch;  /* a value below its label, a label below the one before: 26, 72 */
		int line_y;            /* the rule: 300 (284) */
		int status_dy, upload_dy;  /* below the rule: Connected 16, Receiving 56 */
		int bar_dy, bar_h, size_dy;  /* below Receiving: the bar 34 (14 high), the size 58 */
		int msg_y;             /* a one-line message, centred between the bars: 249 (219) */
	} xfer;
	/* Files: the path line and the free space; a rule 5 px above the rows (list rows); a message
	 * in an empty folder. Boxes over the rows: actions (a line, then one row an action), progress
	 * (title, name, bar, line) and Info (title, then up to info_rows rows; info.h is the tallest).
	 * The Delete question is the question dialog. Values at 720x540 (720x480). */
	struct {
		int path_y;            /* 54 */
		int list_y, rows;      /* 88; 11 (9) */
		int msg_y;             /* 271 (241) */
		struct pp_rect actions;  /* 100, 82, 520, 366 (y 52) */
		int actions_row_y;     /* the first action's row, from the box's top: 46 */
		int actions_line_y;    /* the line in its title row, from the box's top: 14 */
		int act_pitch, act_text_y;  /* an action's row and its text in it: a list row's (34, 5), tighter where
		                         the box would not fit between the bars */
		int sel_inset;         /* 8 */
		struct pp_rect progress; /* 100, 170, 520, 190 (y 140) */
		int bar_y, bar_h, progress_line_y;  /* from the box's top: 104, 16, 134 */
		struct pp_rect info;   /* 60, 124, 600, 282 (y 94) */
		int info_row_y;        /* 64 */
		int info_pitch;        /* its rows apart: a list row's (34), tighter where the box would not fit */
		int info_label_cols;   /* 10 */
		int confirm_drop;      /* 42 */
	} files;
};

/* The screen's layout, made by pp_layout_set() when the display opens (screen.c), again by
 * pp_layout_use for another text size. */
extern struct pp_layout pp_layout;

/* The rules: a style and a size into regions, with the style's step's fonts (draw.h pp_fonts). */
void pp_layout_make(const struct pp_layout_style *st, int w, int h, struct pp_layout *out);
/* pp_layout from the default style (step 1) at this size. */
void pp_layout_set(int w, int h);
/* The fonts in force and pp_layout for this step at the screen's size (after the first frame: the
 * device's base step, Settings > Text size, Settings drawn a step smaller where it does not fit). foot 0: without the
 * footer, the body as on a screen higher by it. */
void pp_layout_use(int step, int foot);
/* What a layout must hold at any size: every region on the screen, the bars, the list, the grid
 * and the dialogs apart where they must be, text rows inside their regions. 0, or -1 and why.
 * pp_layout_check_screens: only the regions of these screens (PP_SCREEN_*); pp_layout_check: the
 * rest and the screens not in smaller (one drawn a step smaller is checked in that step's layout). */
int pp_layout_check(const struct pp_layout *l, unsigned smaller, char *why, size_t whylen);
int pp_layout_check_screens(const struct pp_layout *l, unsigned screens, char *why, size_t whylen);

/* A line of text at step 2 or 3 that is longer than its room in the body font is drawn in the step
 * below's body font, where it fits that (a provisional rule for footer hints, messages and dialog
 * lines, not names; decided per screen). pp_layout_line_font: the font for cols columns in
 * width px (the body font at step 1, and wherever it fits). pp_layout_line_fits: whether it fits
 * either way, said as a note while pp_layout_noting is set (pp_ui_layout_check) when only in the
 * smaller font. pp_layout_hints_fit: a footer's hints, as pp_hints_fit (hints.h), either way.
 * pp_layout_smaller: that smaller body font (the body font at step 1). */
const struct pp_font *pp_layout_smaller(void);
const struct pp_font *pp_layout_line_font(int cols, int width);
int pp_layout_line_fits(const char *what, int cols, int width);
int pp_layout_hints_fit(const char *hints);
extern int pp_layout_noting;
/* Whether what (UTF-8) fits room columns (pp_text_cols). The layout rules' check for a text in a fixed number of
 * columns: a label, a value, a key. While pp_layout_noting is set and PP_LAYOUT_ROOMS is in the environment (host
 * tests), each text and its room is said ("layout_room <room>\t<text>": scripts/lang_review.py reads the tightest), as
 * pp_layout_line_fits and pp_layout_hints_fit say theirs. */
int pp_layout_cols_fit(const char *what, int room);
void pp_layout_room(const char *what, int room);
/* Says a note (as pp_layout_line_fits) while pp_layout_noting is set, once a size. */
void pp_layout_note(const char *kind, const char *what);

#endif
