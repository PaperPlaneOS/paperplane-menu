/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Unit tests: hotkeys (Settings > Hotkeys). */
#include "chip.h"
#include "hotkeys.h"
#include "unit.h"

/* The RG SP's root as render_frontend.py writes it: its joypad numbers, then the hotkeys. */
static const char ROOT[] =
	"# PaperPlane\n"
	"input_player1_b_btn = \"0\"\ninput_player1_a_btn = \"1\"\ninput_player1_y_btn = \"2\"\ninput_player1_x_btn = \"3\"\n"
	"input_player1_l_btn = \"4\"\ninput_player1_r_btn = \"5\"\ninput_player1_l2_btn = \"6\"\ninput_player1_r2_btn = \"7\"\n"
	"input_player1_select_btn = \"8\"\ninput_player1_start_btn = \"9\"\ninput_player1_up_btn = \"11\"\n"
	"input_player1_down_btn = \"12\"\ninput_player1_left_btn = \"13\"\ninput_player1_right_btn = \"14\"\n"
	"input_enable_hotkey_btn = \"10\"\ninput_hold_fast_forward_btn = \"5\"\ninput_toggle_fast_forward_btn = \"4\"\n"
	"input_save_state_btn = \"6\"\ninput_load_state_btn = \"7\"\ninput_state_slot_decrease_btn = \"13\"\n"
	"input_state_slot_increase_btn = \"14\"\ninput_fps_toggle_btn = \"2\"\ninput_screenshot_btn = \"nul\"\n"
	"input_menu_toggle_btn = \"3\"\ninput_exit_emulator_btn = \"9\"\n";

static int no_r2(int btn) { return btn != B_R2; }
static void test_hotkeys_ppsspp(void);
static void test_hotkeys_ppsspp_files(void);

void test_hotkeys(void)
{
	struct pp_hk_pad pad;
	struct pp_hk_set s;
	pp_hk_pad_parse(&pad, ROOT);
	CHECK_EQ(pad.num[B_F], 10);
	CHECK_EQ(pad.num[B_L1], 4);
	CHECK_EQ(pad.num[B_RIGHT], 14);
	CHECK_EQ(pad.num[B_L3], -1); /* no sticks on the RG SP */
	CHECK_EQ(pp_hk_pad_button(&pad, 7), B_R2);
	CHECK_EQ(pp_hk_pad_button(&pad, 15), PP_HK_OTHER);

	/* The root alone: the defaults. */
	pp_hk_read(&s, &pad, ROOT, NULL, NULL, NULL);
	CHECK_EQ(s.value[PP_HK_HOTKEY], B_F);
	CHECK_EQ(s.value[PP_HK_FF_HOLD], B_R1);
	CHECK_EQ(s.value[PP_HK_FF_TOGGLE], B_L1);
	CHECK_EQ(s.value[PP_HK_SAVE], B_L2);
	CHECK_EQ(s.value[PP_HK_LOAD], B_R2);
	CHECK_EQ(s.value[PP_HK_SLOT_MINUS], B_LEFT);
	CHECK_EQ(s.value[PP_HK_FPS], B_Y);
	CHECK_EQ(s.value[PP_HK_SCREENSHOT], PP_HK_NOT_SET);
	CHECK_EQ(s.value[PP_HK_MENU], B_X);
	CHECK_EQ(s.value[PP_HK_QUIT], B_START);
	CHECK_EQ(s.locked, 0);
	CHECK_EQ(memcmp(s.value, s.dflt, sizeof s.value), 0);
	CHECK_STR(pp_hk_value_name(B_L2), "L2");
	CHECK_STR(pp_hk_value_name(B_F), pp_chip->f_name);
	CHECK_STR(pp_hk_value_name(PP_HK_NOT_SET), "Not set");
	CHECK_STR(pp_hk_value_name(PP_HK_OTHER), "Other");

	/* RetroArch's save: a moved button, a cleared one, a stick, a number the pad has not, a keyboard key (ignored);
	 * retroarch-append.cfg wins and locks its row. A button the device lacks shows as Other. */
	const char *saved = "input_save_state_btn = \"8\"\ninput_screenshot_btn = \"2\"\ninput_load_state_btn = \"nul\"\n"
	                    "input_fps_toggle_axis = \"+2\"\ninput_menu_toggle_btn = \"30\"\ninput_exit_emulator = \"escape\"\n"
	                    "input_state_slot_increase_btn = \"h0up\"\nvideo_smooth = \"true\"\n";
	pp_hk_read(&s, &pad, ROOT, saved, "input_hold_fast_forward_btn = \"0\"\n", NULL);
	CHECK_EQ(s.value[PP_HK_SAVE], B_SELECT);
	CHECK_EQ(s.value[PP_HK_SCREENSHOT], B_Y);
	CHECK_EQ(s.value[PP_HK_LOAD], PP_HK_NOT_SET);
	CHECK_EQ(s.value[PP_HK_FPS], PP_HK_OTHER);
	CHECK_EQ(s.value[PP_HK_MENU], PP_HK_OTHER);
	CHECK_EQ(s.value[PP_HK_SLOT_PLUS], PP_HK_OTHER);
	CHECK_EQ(s.value[PP_HK_QUIT], B_START);
	CHECK_EQ(s.value[PP_HK_FF_HOLD], B_B);
	CHECK_EQ(s.locked, 1u << PP_HK_FF_HOLD);
	CHECK_EQ(s.dflt[PP_HK_SAVE], B_L2);
	CHECK_EQ(pp_hk_user(&s, B_Y, PP_HK_SCREENSHOT), -1);
	CHECK_EQ(pp_hk_user(&s, B_Y, PP_HK_FF_TOGGLE), PP_HK_SCREENSHOT);
	CHECK_EQ(pp_hk_user(&s, PP_HK_NOT_SET, PP_HK_SAVE), -1);
	pp_hk_read(&s, &pad, ROOT, NULL, NULL, no_r2);
	CHECK_EQ(s.value[PP_HK_LOAD], PP_HK_OTHER);
	CHECK_EQ(s.dflt[PP_HK_LOAD], B_R2);

	/* The new saved file: other lines kept as they were, the changed hotkeys' lines (btn, axis) replaced; a value
	 * equal to the root's written as no line, Not set as "nul"; the unchanged ones untouched. */
	pp_hk_read(&s, &pad, ROOT, saved, NULL, NULL);
	s.value[PP_HK_SAVE] = B_L2;          /* back to the default: its line goes */
	s.value[PP_HK_FPS] = B_SELECT;       /* was a stick: the axis line goes, the button is written */
	s.value[PP_HK_QUIT] = PP_HK_NOT_SET; /* cleared */
	unsigned changed = 1u << PP_HK_SAVE | 1u << PP_HK_FPS | 1u << PP_HK_QUIT;
	char *t = pp_hk_merge(saved, &s, &pad, changed);
	CHECK_STR(t, "input_screenshot_btn = \"2\"\ninput_load_state_btn = \"nul\"\ninput_menu_toggle_btn = \"30\"\n"
	             "input_exit_emulator = \"escape\"\ninput_state_slot_increase_btn = \"h0up\"\nvideo_smooth = \"true\"\n"
	             "input_fps_toggle_btn = \"8\"\ninput_exit_emulator_btn = \"nul\"\n");
	free(t);
	/* No saved file yet; an Other value is never written. */
	pp_hk_read(&s, &pad, ROOT, NULL, NULL, NULL);
	s.value[PP_HK_HOTKEY] = B_SELECT;
	s.value[PP_HK_MENU] = PP_HK_OTHER;
	t = pp_hk_merge(NULL, &s, &pad, 1u << PP_HK_HOTKEY | 1u << PP_HK_MENU);
	CHECK_STR(t, "input_enable_hotkey_btn = \"8\"\n");
	free(t);
	/* Reset to defaults: every hotkey's lines go. A file without a newline at its end, comments and other keys stay. */
	pp_hk_read(&s, &pad, ROOT, saved, NULL, NULL);
	memcpy(s.value, s.dflt, sizeof s.value);
	t = pp_hk_merge("# kept\ninput_save_state_btn = \"8\"\ninput_save_state_axis = \"-1\"\naudio_latency = \"64\"", &s, &pad,
	                (1u << PP_HK_COUNT) - 1);
	CHECK_STR(t, "# kept\naudio_latency = \"64\"\n");
	free(t);
	/* A root that binds a stick (none of PaperPlane's does): a change writes the stick off too. */
	char root2[sizeof ROOT + 64];
	snprintf(root2, sizeof root2, "%sinput_save_state_axis = \"+3\"\n", ROOT);
	pp_hk_read(&s, &pad, root2, NULL, NULL, NULL);
	CHECK_EQ(s.value[PP_HK_SAVE], PP_HK_OTHER);
	CHECK_EQ(s.dflt[PP_HK_SAVE], PP_HK_OTHER);
	s.value[PP_HK_SAVE] = B_L2;
	t = pp_hk_merge(NULL, &s, &pad, 1u << PP_HK_SAVE);
	CHECK_STR(t, "input_save_state_btn = \"6\"\ninput_save_state_axis = \"nul\"\ninput_save_state_mbtn = \"nul\"\n");
	free(t);
	CHECK_STR(pp_hk_label(PP_HK_FF_TOGGLE), "Fast forward (toggle)");
	CHECK_STR(pp_hk_key(PP_HK_SLOT_MINUS), "state_slot_decrease");
	test_hotkeys_ppsspp();
}

/* Standalone PPSSPP's controls.ini (hotkeys.h): PPSSPP's names and codes, a file made whole, the file read back as the
 * menu's values, and a merge that keeps what it does not write. */
static void test_hotkeys_ppsspp(void)
{
	struct pp_hk_pad pad;
	struct pp_hk_set s;
	int v[PP_HK_COUNT];
	pp_hk_pad_parse(&pad, ROOT);
	pp_hk_read(&s, &pad, ROOT, NULL, NULL, NULL);
	CHECK_STR(pp_hk_ppsspp_action(PP_HK_QUIT), "Exit App");
	CHECK_STR(pp_hk_ppsspp_action(PP_HK_FF_TOGGLE), "SpeedToggle");
	CHECK(pp_hk_ppsspp_action(PP_HK_FPS) == NULL);    /* PPSSPP has no FPS toggle */
	CHECK(pp_hk_ppsspp_action(PP_HK_HOTKEY) == NULL); /* the combinations have it */
	CHECK_EQ(pp_hk_ppsspp_code(B_A), 189);
	CHECK_EQ(pp_hk_ppsspp_code(B_X), 191);
	CHECK_EQ(pp_hk_ppsspp_code(B_L2), 4034);
	CHECK_EQ(pp_hk_ppsspp_code(B_F), 4);

	/* A new file: the PSP's buttons, the left stick, the hotkeys with the hotkey button; the right stick on request. */
	char *t = pp_hk_ppsspp_merge(NULL, &s, 0, 0);
	CHECK_STR(t, "[ControlMapping]\nUp = 10-19\nDown = 10-20\nLeft = 10-21\nRight = 10-22\nCircle = 10-189\nCross = 10-190\n"
	             "Square = 10-188\nTriangle = 10-191\nStart = 10-197\nSelect = 10-196\nL = 10-193\nR = 10-192\n"
	             "An.Up = 10-4003\nAn.Down = 10-4002\nAn.Left = 10-4001\nAn.Right = 10-4000\n"
	             "Fast-forward = 10-4:10-192\nSpeedToggle = 10-4:10-193\nSave State = 10-4:10-4034\n"
	             "Load State = 10-4:10-4036\nPrevious Slot = 10-4:10-21\nNext Slot = 10-4:10-22\nScreenshot = \n"
	             "Pause = 10-4:10-191\nExit App = 10-4:10-197\n");
	for (int k = 0; k < PP_HK_COUNT; k++) v[k] = -9;
	CHECK_EQ(pp_hk_ppsspp_read(v, t, B_F), 0);
	for (int k = 0; k < PP_HK_COUNT; k++)
		CHECK_EQ(v[k], pp_hk_ppsspp_action((enum pp_hk)k) ? s.value[k] : -9);
	free(t);
	t = pp_hk_ppsspp_merge(NULL, &s, 0, 1);
	CHECK(strstr(t, "An.Right = 10-4000\nRightAn.Up = 10-4029\nRightAn.Down = 10-4028\nRightAn.Left = 10-4023\n"
	                "RightAn.Right = 10-4022\n") == NULL); /* after the hotkeys */
	CHECK(strstr(t, "Exit App = 10-4:10-197\nRightAn.Up = 10-4029\nRightAn.Down = 10-4028\nRightAn.Left = 10-4023\n"
	                "RightAn.Right = 10-4022\n") != NULL);
	free(t);

	/* PPSSPP's own file (it writes every name, empty ones too, and other devices' mappings): read as the menu's values.
	 * The other order of a combination, a keyboard mapping first, no line, a lone button, another modifier. */
	const char *ini = "[ControlMapping]\nUp = 10-19\nCircle = 10-189,1-62\nExit App = 10-197:10-4\n"
	                  "Save State = 1-131,10-4:10-196\nLoad State = \nPause = 10-191\nFast-forward = 10-196:10-192\n"
	                  "Screenshot = 10-4:10-999\nRightAn.Up = \n[Other]\nNext Slot = 10-4:10-22\n";
	CHECK_EQ(pp_hk_ppsspp_read(v, ini, B_F), 0);
	CHECK_EQ(v[PP_HK_QUIT], B_START);
	CHECK_EQ(v[PP_HK_SAVE], B_SELECT);
	CHECK_EQ(v[PP_HK_LOAD], PP_HK_NOT_SET);
	CHECK_EQ(v[PP_HK_MENU], PP_HK_OTHER);       /* no hotkey button */
	CHECK_EQ(v[PP_HK_FF_HOLD], PP_HK_OTHER);    /* another modifier */
	CHECK_EQ(v[PP_HK_SCREENSHOT], PP_HK_OTHER); /* a code no button has */
	CHECK_EQ(v[PP_HK_SLOT_PLUS], PP_HK_NOT_SET); /* only in another section: no line */
	CHECK_EQ(v[PP_HK_FPS], -9);                 /* untouched */
	/* With no hotkey button, a lone button is the action's. */
	pp_hk_ppsspp_read(v, ini, PP_HK_NOT_SET);
	CHECK_EQ(v[PP_HK_MENU], B_X);
	CHECK_EQ(v[PP_HK_QUIT], PP_HK_OTHER);

	/* A merge: only the changed actions' lines are new (after the section's header), the rest as it was; the second
	 * stick's empty line filled. An Other value keeps its line. */
	s.value[PP_HK_SAVE] = B_SELECT;
	s.value[PP_HK_MENU] = PP_HK_OTHER;
	t = pp_hk_ppsspp_merge(ini, &s, 1u << PP_HK_SAVE | 1u << PP_HK_MENU, 1);
	CHECK_STR(t, "[ControlMapping]\nSave State = 10-4:10-196\nRightAn.Up = 10-4029\nRightAn.Down = 10-4028\n"
	             "RightAn.Left = 10-4023\nRightAn.Right = 10-4022\nUp = 10-19\nCircle = 10-189,1-62\n"
	             "Exit App = 10-197:10-4\nLoad State = \nPause = 10-191\nFast-forward = 10-196:10-192\n"
	             "Screenshot = 10-4:10-999\n[Other]\nNext Slot = 10-4:10-22\n");
	free(t);
	/* A new hotkey button: every action's line again; no hotkey button, the buttons alone. */
	pp_hk_read(&s, &pad, ROOT, NULL, NULL, NULL);
	s.value[PP_HK_HOTKEY] = B_SELECT;
	t = pp_hk_ppsspp_merge("[ControlMapping]\nExit App = 10-4:10-197\n", &s, 1u << PP_HK_HOTKEY, 0);
	CHECK(strstr(t, "Exit App = 10-196:10-197\n") && strstr(t, "Pause = 10-196:10-191\n") && !strstr(t, "10-4:"));
	free(t);
	s.value[PP_HK_HOTKEY] = PP_HK_NOT_SET;
	t = pp_hk_ppsspp_merge("[ControlMapping]\nUp = 10-19\n", &s, 1u << PP_HK_QUIT, 0);
	CHECK_STR(t, "[ControlMapping]\nExit App = 10-197\nUp = 10-19\n");
	free(t);
	/* A file PPSSPP reads no controls from (no such section, or one without a setting): the section whole, at the end,
	 * as in a new file; nothing read from it. */
	pp_hk_read(&s, &pad, ROOT, NULL, NULL, NULL);
	char *whole = pp_hk_ppsspp_merge(NULL, &s, 0, 0);
	t = pp_hk_ppsspp_merge("[Other]\nx = 1\n", &s, 1u << PP_HK_QUIT, 0);
	CHECK(!strncmp(t, "[Other]\nx = 1\n", 14) && !strcmp(t + 14, whole));
	free(t);
	t = pp_hk_ppsspp_merge("[ControlMapping]\n# a comment\n[Other]\nx = 1\n", &s, 0, 0);
	CHECK(!strncmp(t, "[Other]\nx = 1\n", 14) && !strcmp(t + 14, whole));
	free(t);
	free(whole);
	for (int k = 0; k < PP_HK_COUNT; k++) v[k] = -9;
	CHECK_EQ(pp_hk_ppsspp_read(v, "[Other]\nExit App = 10-4:10-197\n", B_F), -1);
	CHECK_EQ(pp_hk_ppsspp_read(v, "[ControlMapping]\n\n", B_F), -1);
	CHECK_EQ(pp_hk_ppsspp_read(v, "", B_F), -1);
	CHECK_EQ(v[PP_HK_QUIT], -9);
	test_hotkeys_ppsspp_files();
}

/* A fixture's text (tests/ppsspp_controls/), malloc'd. */
static char *fixture(const char *name)
{
	char path[512];
	const char *here = __FILE__, *slash = strrchr(here, '/');
	snprintf(path, sizeof path, "%.*s/../ppsspp_controls/%s", slash ? (int)(slash - here) : 1, slash ? here : ".", name);
	FILE *f = fopen(path, "rb");
	if (!f) { perror(path); exit(2); }
	char *b = malloc(65536);
	size_t n = fread(b, 1, 65535, f);
	fclose(f);
	b[n] = 0;
	return b;
}

/* The files as PPSSPP writes them (tests/ppsspp_controls/): ppsspp-written.ini is PPSSPP's own save of the menu's new
 * file (a UTF-8 byte order mark first, unmapped actions left out); card-two-sections.ini the same with a second
 * [ControlMapping] after it, which PPSSPP never reads, and card-retroarch.cfg RetroArch's saved settings with every
 * hotkey cleared, as an earlier menu that could not read the mark left them. */
static void test_hotkeys_ppsspp_files(void)
{
	struct pp_hk_pad pad;
	struct pp_hk_set s, d;
	int v[PP_HK_COUNT];
	char *pw = fixture("ppsspp-written.ini"), *card = fixture("card-two-sections.ini");
	char *ra = fixture("card-retroarch.cfg");
	CHECK(!memcmp(pw, "\xEF\xBB\xBF[ControlMapping]\n", 20));
	pp_hk_pad_parse(&pad, ROOT);
	pp_hk_read(&d, &pad, ROOT, NULL, NULL, NULL);

	/* Read as PPSSPP reads it: every hotkey there, Screenshot (no line) unmapped. */
	for (int k = 0; k < PP_HK_COUNT; k++) v[k] = -9;
	CHECK_EQ(pp_hk_ppsspp_read(v, pw, B_F), 0);
	for (int k = 0; k < PP_HK_COUNT; k++)
		CHECK_EQ(v[k], pp_hk_ppsspp_action((enum pp_hk)k) ? d.value[k] : -9);
	CHECK_EQ(pp_hk_ppsspp_read(v, card, B_F), 0);
	for (int k = 0; k < PP_HK_COUNT; k++)
		if (pp_hk_ppsspp_action((enum pp_hk)k)) CHECK_EQ(v[k], d.value[k]);
	/* PPSSPP's save of the menu's file changes no action; a change of its own shows. CRLF line ends, other spacing,
	 * another case of the names, a comment and quotes read alike. */
	char *menu = pp_hk_ppsspp_merge(NULL, &d, 0, 1);
	CHECK_EQ(pp_hk_ppsspp_diff(menu, pw, B_F), 0);
	CHECK_EQ(pp_hk_ppsspp_diff(menu, card, B_F), 0);
	CHECK_EQ(pp_hk_ppsspp_diff(pw, "\xEF\xBB\xBF[controlmapping]\r\nexit app=10-4:10-197 # quit\r\n"
	                                "Save State = \"10-4:10-4034\"\r\nPause =10-4:10-191\r\nFast-forward = 10-192:10-4\r\n"
	                                "SpeedToggle = 10-4:10-193\r\nLoad State = 10-4:10-4036\r\nPrevious Slot = 10-4:10-21\r\n"
	                                "Next Slot = 10-4:10-22\r\n", B_F), 0);
	char changed[1024];
	snprintf(changed, sizeof changed, "%s", pw);
	char *at = strstr(changed, "Load State = 10-4:10-4036");
	memcpy(at, "Load State = 10-4:10-188 ", 25); /* Menu+Y, the line's length kept */
	CHECK_EQ(pp_hk_ppsspp_diff(menu, changed, B_F), 1u << PP_HK_LOAD);
	CHECK_EQ(pp_hk_ppsspp_read(v, changed, B_F), 0);
	CHECK_EQ(v[PP_HK_LOAD], B_Y);
	/* A file PPSSPP reads no controls from changes nothing. */
	CHECK_EQ(pp_hk_ppsspp_diff(menu, "\xEF\xBB\xBF", B_F), 0);
	CHECK_EQ(pp_hk_ppsspp_diff("", pw, B_F), 0);

	/* The second section goes and nothing else changes: the mark, the first section's lines and their order stay. */
	char *t = pp_hk_ppsspp_merge(card, &d, 0, 1);
	CHECK_STR(t, pw);
	free(t);
	t = pp_hk_ppsspp_merge(pw, &d, 0, 1);
	CHECK_STR(t, pw); /* nothing to write */
	free(t);
	/* A key's second line in the section goes too; a change lands after the header, behind the mark. */
	t = pp_hk_ppsspp_merge("\xEF\xBB\xBF[ControlMapping]\r\nUp = 10-19\r\nExit App = 10-4:10-197\r\nUP = 10-20\r\n"
	                       "exit app = 10-4:10-196\r\n[Other]\r\nUp = 1\r\n", &d, 1u << PP_HK_QUIT, 0);
	CHECK_STR(t, "\xEF\xBB\xBF[ControlMapping]\r\nExit App = 10-4:10-197\nUp = 10-19\r\n[Other]\r\nUp = 1\r\n");
	free(t);

	/* The card's files: RetroArch's every hotkey cleared. RetroArch's values into PPSSPP's file (the Hotkeys tab, a
	 * RetroArch game) clear PPSSPP's alike; Reset to defaults (every hotkey back to the root's, every action into
	 * PPSSPP's file) gives RetroArch's saved file no hotkey line and PPSSPP's file the defaults, one section. */
	pp_hk_read(&s, &pad, ROOT, ra, NULL, NULL);
	for (int k = 1; k < PP_HK_COUNT; k++)
		if (k != PP_HK_FPS && k != PP_HK_SCREENSHOT) CHECK_EQ(s.value[k], PP_HK_NOT_SET);
	CHECK_EQ(pp_hk_ppsspp_read(v, card, s.value[PP_HK_HOTKEY]), 0);
	unsigned diff = 0;
	for (int k = 0; k < PP_HK_COUNT; k++)
		if (pp_hk_ppsspp_action((enum pp_hk)k) && v[k] != s.value[k]) diff |= 1u << k;
	CHECK_EQ(diff, 1662u); /* the eight actions PPSSPP has besides Screenshot */
	t = pp_hk_ppsspp_merge(card, &s, diff, 1);
	CHECK_EQ(pp_hk_ppsspp_read(v, t, B_F), 0);
	for (int k = 0; k < PP_HK_COUNT; k++)
		if (pp_hk_ppsspp_action((enum pp_hk)k)) CHECK_EQ(v[k], PP_HK_NOT_SET);
	CHECK(strstr(t, "[ControlMapping]") == strstr(t, "\xEF\xBB\xBF[ControlMapping]") + 3);
	CHECK(strstr(strstr(t, "[ControlMapping]") + 1, "[ControlMapping]") == NULL);
	CHECK(strstr(t, "Up = 10-19\n") && strstr(t, "RightAn.Right = 10-4022\n"));
	unsigned all = 0, reset = 0;
	for (int k = 0; k < PP_HK_COUNT; k++) {
		if (s.value[k] != s.dflt[k]) reset |= 1u << k;
		if (k != PP_HK_HOTKEY) all |= 1u << k;
	}
	memcpy(s.value, s.dflt, sizeof s.value);
	char *saved = pp_hk_merge(ra, &s, &pad, reset);
	CHECK_STR(saved, "");
	free(saved);
	char *after = pp_hk_ppsspp_merge(t, &s, all, 1);
	CHECK_EQ(pp_hk_ppsspp_read(v, after, B_F), 0);
	for (int k = 0; k < PP_HK_COUNT; k++)
		if (pp_hk_ppsspp_action((enum pp_hk)k)) CHECK_EQ(v[k], d.value[k]);
	CHECK_EQ(pp_hk_ppsspp_diff(after, pw, B_F), 0);
	free(after);
	after = pp_hk_ppsspp_merge(card, &s, all, 1); /* straight from the card's file */
	CHECK_EQ(pp_hk_ppsspp_diff(after, pw, B_F), 0);
	CHECK(strstr(strstr(after, "[ControlMapping]") + 1, "[ControlMapping]") == NULL);
	free(after);
	free(t);
	free(menu);
	free(pw);
	free(card);
	free(ra);
}
