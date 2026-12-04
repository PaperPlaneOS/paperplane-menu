/* Unit tests: hotkeys (Settings > Hotkeys). GPL-2.0-only, see LICENSE. */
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
}
