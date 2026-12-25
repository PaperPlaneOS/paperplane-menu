/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Unit tests: runs every module's tests in order (unit.h). */
#include "pp.h"
#include "unit.h"

int g_fail, g_checks;

int main(void)
{
	test_stick();
	test_turn_for();
	test_turn_copy();
	test_unblit();
	test_picture_bars();
	test_input_test();
	test_panel_and_wifi_fact(); /* before the screen is set: pp_panel as built in */
	CHECK(pp_screen_set(pp_chip_rk3326.panel_w, pp_chip_rk3326.panel_h) == 0); /* the RK3326 (chip.c's default): 720x540 */
	CHECK(pp_screen_set(pp_chip_rk3326.panel_w, pp_chip_rk3326.panel_h) == 0 && pp_screen_set(720, 480) < 0); /* set once */
	test_settings();
	test_settings_locked_timers();
	test_settings_screensaver();
	test_settings_video();
	test_settings_button_sounds();
	test_settings_psp_emulator();
	test_settings_game_list();
	test_settings_menu_controls();
	test_settings_choices();
	test_settings_focus();
	test_settings_diag_logs();
	test_settings_update_channel();
	test_resume();
	test_resume_screen();
	test_recent();
	test_save_note();
	test_psp_disc();
	test_setnames();
	test_saves_dirs();
	test_options_keep();
	test_idle();
	test_idle_saver();
	test_battery();
	test_media_index();
	test_port_json();
	test_port_gameinfo();
	test_port_art();
	test_settings_view_accent();
	test_settings_theme();
	test_settings_theme_saved();
	test_tdir_name_scan();
	test_tdir_sort();
	test_tdir_stamp();
	test_tdir_reason();
	test_tdir_list();
	test_themev2();
	test_themev2_hangar();
	test_themebg();
	test_themev2_place();
	test_themev2_home_check();
	test_themepack();
	test_shelfv();
	test_shelfv_place();
	test_shelf_zoom();
	test_flip_layout();
	test_flip_poses();
	test_flip_draw();
	test_flip_mirror_recess();
	test_flip_scale();
	test_flip_parts();
	test_flip_profile();
	test_flip_fit();
	test_home_label();
	test_covers();
	test_systems();
	test_scrape_json();
	test_scrape_game();
	test_scrape_gamelist();
	test_scrape_ident();
	test_scrape_sched();
	test_scraper_files();
	test_raproxy_form();
	test_raproxy_hashes();
	test_raproxy_json();
	test_raproxy_images();
	test_cheevos_account();
	test_cheevos_cfg();
	test_cheevos_ini();
	test_cheevos_files();
	test_ppinfo_values();
	test_ppinfo_index();
	test_ppinfo_files();
	test_preview_wrap();
	test_preview_scroll();
	test_preview_star();
	test_preview_boxes();
	test_preview_rating_row();
	test_preview_synopsis_timing();
	test_themes();
	test_palettes();
	test_hint_rule();
	test_roles_derive();
	test_roles_resolve();
	test_hints();
	test_grid_nav();
	test_icons();
	test_ra_config();
	test_hotkeys();
	test_wifi_parse();
	test_netapps();
	test_bt_parse();
	test_keyboard();
	test_log_prune();
	test_rename_synced();
	test_tz();
	test_fileops();
	test_xfer();
	test_testlog();
	test_update();
	test_ports_exit();
	test_ports_env_size();
	test_port_mounts();
	test_gamescard_volume();
	test_gamescard_next();
	test_gamescard_uevent();
	test_gamescard_key();
	test_device_facts();
	test_chip_tables();
	test_net_mask();
	test_diag_logs();
	test_lang();
	test_cjk();
	test_cellfont();
	test_chrome();
	test_logo();
	test_settings_language();
	test_log_diag_room(); /* last two: they fill the log's memory */
	test_log_test_room();
	printf("%d checks, %d failed\n", g_checks, g_fail);
	return g_fail ? 1 : 0;
}
