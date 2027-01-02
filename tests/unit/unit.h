/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The menu's unit tests (make unit): one file a module, tests/unit/<module>_test.c, each test a function
 * test_<what>(void) that main.c runs in its order. CHECK, CHECK_EQ and CHECK_STR count a check and print a failed one
 * with its file and line; main.c prints the count and exits 1 when any failed. helpers.c: stand-in files under a
 * folder (g_dir). With the RK3326 as the chip (chip.c's default). */
#ifndef PP_UNIT_H
#define PP_UNIT_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

extern int g_fail, g_checks;
#define CHECK(c) do { g_checks++; if (!(c)) { g_fail++; fprintf(stderr, "%s:%d: CHECK(%s)\n", __FILE__, __LINE__, #c); } } while (0)
#define CHECK_EQ(a, b) do { long long a_ = (long long)(a), b_ = (long long)(b); g_checks++; \
	if (a_ != b_) { g_fail++; fprintf(stderr, "%s:%d: %s = %lld, want %lld\n", __FILE__, __LINE__, #a, a_, b_); } } while (0)
#define CHECK_STR(a, b) do { g_checks++; if (strcmp((a), (b))) { g_fail++; \
	fprintf(stderr, "%s:%d: \"%s\", want \"%s\"\n", __FILE__, __LINE__, (a), (b)); } } while (0)

/* The frame's bytes at the screen's size (main sets the V4's, as the display would). */
#define FRAME_BYTES ((size_t)pp_screen.w * (size_t)pp_screen.h * sizeof *pp_frame)

/* helpers.c: files under g_dir, the folder a test stands in for /sys or GAMES with (its folders made as needed). */
extern char g_dir[256];
void put(const char *rel, const char *text, size_t len);
void puts_(const char *rel, const char *text);
void be32(const char *rel, uint32_t v); /* 4 bytes, big-endian, as a device tree's cells */
/* A zip of up to 8 stored files into out: its length (scrape_test.c). */
size_t make_zip(unsigned char *out, const char *const *names, const char *const *datas, int n);
struct pp_media_index;
/* A file of the index by its path below g_dir/Roms/<system>; "" for none. */
const char *media_rel(const struct pp_media_index *ix, uint32_t file);
struct pp_settings;
void parse(struct pp_settings *s, const char *text); /* pp_settings_parse of a string */

/* The tests, in main.c's order. */
void test_scrape_json(void);
void test_scrape_pick(void);
void test_scrape_own(void);
void test_scrape_game(void);
void test_scrape_gamelist(void);
void test_scrape_ident(void);
void test_scrape_sched(void);
void test_scraper_files(void);
void test_raproxy_form(void);
void test_raproxy_hashes(void);
void test_raproxy_json(void);
void test_raproxy_images(void);
void test_romm_address(void);
void test_romm_names(void);
void test_romm_mdns(void);
void test_romm_menu(void);
void test_cheevos_account(void);
void test_cheevos_cfg(void);
void test_cheevos_ini(void);
void test_cheevos_files(void);
void test_ppinfo_values(void);
void test_ppinfo_index(void);
void test_ppinfo_files(void);
void test_ppinfo_two_gamelists(void);
void test_names(void);
void test_names_media_tree(void);
void test_names_clean(void);
void test_names_folders(void);
void test_names_old_folder(void);
void test_preview_wrap(void);
void test_preview_scroll(void);
void test_preview_star(void);
void test_preview_boxes(void);
void test_preview_rating_row(void);
void test_preview_synopsis_timing(void);
void test_stick(void);
void test_search_fold(void);
void test_search_query(void);
void test_search_rank(void);
void test_turn_for(void);
void test_turn_copy(void);
void test_unblit(void);
void test_picture_bars(void);
void test_input_test(void);
void test_panel_and_wifi_fact(void);
void test_settings(void);
void test_settings_locked_timers(void);
void test_settings_screensaver(void);
void test_settings_video(void);
void test_settings_button_sounds(void);
void test_settings_diag_logs(void);
void test_settings_update_channel(void);
void test_settings_emulators(void);
void test_emulators(void);
void test_settings_game_list(void);
void test_settings_menu_controls(void);
void test_settings_tap_to_power(void);
void test_settings_search_button(void);
void test_settings_choices(void);
void test_settings_picture(void);
void test_settings_focus(void);
void test_resume(void);
void test_resume_screen(void);
void test_recent(void);
void test_save_note(void);
void test_psp_disc(void);
void test_setnames(void);
void test_saves_dirs(void);
void test_loose_states(void);
void test_state_keep(void);
void test_options_keep(void);
void test_idle(void);
void test_idle_saver(void);
void test_battery(void);
void test_media_index(void);
void test_media_places(void);
void test_media_other_systems(void);
void test_media_tree(void);
void test_media_hidden_folders(void);
void test_port_json(void);
void test_port_gameinfo(void);
void test_port_art(void);
void test_settings_view_accent(void);
void test_settings_theme(void);
void test_settings_theme_saved(void);
void test_tdir_name_scan(void);
void test_tdir_sort(void);
void test_tdir_stamp(void);
void test_tdir_reason(void);
void test_tdir_list(void);
void test_themev2(void);
void test_themev2_hangar(void);
void test_themebg(void);
void test_themev2_place(void);
void test_themev2_home_check(void);
void test_themepack(void);
void test_shelfv(void);
void test_shelfv_place(void);
void test_shelf_zoom(void);
void test_flip_layout(void);
void test_flip_poses(void);
void test_flip_draw(void);
void test_flip_mirror_recess(void);
void test_flip_scale(void);
void test_flip_parts(void);
void test_flip_profile(void);
void test_flip_fit(void);
void test_home_label(void);
void test_covers(void);
void test_systems(void);
void test_folder_names(void);
void test_folders_read(void);
void test_listing_playlists(void);
void test_themes(void);
void test_palettes(void);
void test_hint_rule(void);
void test_roles_derive(void);
void test_roles_resolve(void);
void test_hints(void);
void test_cjk(void);
void test_cellfont(void);
void test_chrome(void);
void test_logo(void);
void test_lang(void);
void test_settings_language(void);
void test_grid_nav(void);
void test_icons(void);
void test_ra_config(void);
void test_hotkeys(void);
void test_wifi_parse(void);
void test_netapps(void);
void test_bt_parse(void);
void test_keyboard(void);
void test_log_prune(void);
void test_rename_synced(void);
void test_tz(void);
void test_fileops(void);
void test_xfer(void);
void test_testlog(void);
void test_log_diag_room(void);
void test_log_test_room(void);
void test_update(void);
void test_ports_exit(void);
void test_ports_env_size(void);
void test_port_mounts(void);
void test_gamescard_volume(void);
void test_gamescard_next(void);
void test_gamescard_uevent(void);
void test_gamescard_key(void);
void test_device_facts(void);
void test_chip_tables(void);
void test_net_mask(void);
void test_diag_logs(void);

#endif
