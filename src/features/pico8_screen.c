/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: Settings > Apps > Install PICO-8 (pico8_screen.h). */
#include <stdio.h>
#include <string.h>

#include "draw.h"
#include "hints.h"
#include "lang.h"
#include "layout.h"
#include "pico8.h"
#include "pico8_screen.h"
#include "preview.h"
#include "theme.h"
#include "ui.h"
#include "ui_colours.h"

#define LAY       pp_layout
#define TEXT_X    (LAY.margin)
#define CW        (LAY.cw)
#define TOP_Y     (LAY.list.y + LAY.set.text_y)
#define GAP       (LAY.set.about_gap)
#define NUM_COLS  3 /* "1. " */
#define LINES_MAX 4 /* a step's, wrapped */
#define TITLE     N_("Install PICO-8")
#define HINTS     N_("A Install    B Back")

static const char *const g_steps[] = { N_("Download the Raspberry Pi version of PICO-8"), N_("Copy the zip file to Roms/pico8"),
                                       N_("Press A to install") };
#define STEPS ((int)(sizeof g_steps / sizeof g_steps[0]))
#define NO_ZIP N_("Zip file not found")

static struct {
	int open;
	int zips; /* Roms/pico8 has a zip, as last looked */
} p;

static int step_lines(int i, uint32_t *starts, uint32_t *lens)
{
	const char *s = pp_tr(g_steps[i]);
	return pv_wrap(s, strlen(s), (pp_screen.w - 2 * TEXT_X) / CW - NUM_COLS, starts, lens, LINES_MAX);
}

int pp_p8s_layout_check(char *why, size_t whylen)
{
	uint32_t starts[LINES_MAX], lens[LINES_MAX];
	const int cols = (pp_screen.w - 2 * TEXT_X) / CW;
	int y = TOP_Y;
	for (int i = 0; i < STEPS; i++) {
		const char *s = pp_tr(g_steps[i]);
		const int n = step_lines(i, starts, lens);
		PP_LAYOUT_RULE(n > 0 && starts[n - 1] + lens[n - 1] == strlen(s), "Install PICO-8: a step does not fit");
		y += n * LAY.lh + GAP;
	}
	PP_LAYOUT_RULE(y + LAY.lh + pp_font_body.h <= LAY.bottom, "Install PICO-8: no room for its steps");
	PP_LAYOUT_RULE(pp_layout_cols_fit(pp_tr(NO_ZIP), cols), "Install PICO-8: a message does not fit");
	PP_LAYOUT_RULE(pp_layout_hints_fit(pp_tr(HINTS)), "Install PICO-8: its hints do not fit the footer");
	static const int rcs[] = { 0, PP_PICO8_NO_ZIP, 3, 4, 1 };
	for (size_t i = 0; i < sizeof rcs / sizeof rcs[0]; i++)
		PP_LAYOUT_RULE(pp_layout_line_fits(pp_pico8_install_text(rcs[i]), (int)pp_text_cols(pp_pico8_install_text(rcs[i])),
		                                   LAY.foot.w - 2 * TEXT_X), "Install PICO-8: a result does not fit the footer");
	return 0;
}

static void look(void)
{
	p.zips = pp_pico8_zips();
	pp_log_event("pico8_screen", "zips=%d", p.zips);
}

void pp_p8s_open(void)
{
	p.open = 1;
	look();
}

void pp_p8s_close(void) { p.open = 0; }
int pp_p8s_active(void) { return p.open; }

int pp_p8s_key(enum pp_btn b, int repeating)
{
	if (b == B_B || b == B_START) {
		p.open = 0;
		return P8S_CLOSED;
	}
	if (b != B_A || repeating) return P8S_KEEP;
	look(); /* copied over Wi-Fi since, perhaps */
	return P8S_INSTALL;
}

const char *pp_p8s_title(void) { return pp_tr(TITLE); }
const char *pp_p8s_hints(void) { return pp_tr(HINTS); }

void pp_p8s_draw(void)
{
	uint32_t starts[LINES_MAX], lens[LINES_MAX];
	const int cols = (pp_screen.w - 2 * TEXT_X) / CW;
	int y = TOP_Y;
	char text[300];
	for (int i = 0; i < STEPS; i++) {
		const char *s = pp_tr(g_steps[i]);
		const int n = step_lines(i, starts, lens);
		snprintf(text, sizeof text, "%d.", i + 1);
		pp_text(&pp_font_body, TEXT_X, y, text, ROLE.text_dim);
		for (int k = 0; k < n; k++, y += LAY.lh)
			pp_text_n(&pp_font_body, TEXT_X + NUM_COLS * CW, y, cols - NUM_COLS, s + starts[k], lens[k], ROLE.text);
		y += GAP;
	}
	if (!p.zips) pp_text(&pp_font_body, TEXT_X, y + LAY.lh, pp_tr(NO_ZIP), ROLE.warning);
}
