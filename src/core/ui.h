/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: screens. Draws into pp_frame. No I/O except reading worker results. */
#ifndef PP_UI_H
#define PP_UI_H

#include "battery.h"
#include "media.h"
#include "media_proto.h"
#include "pp.h"
#include "settings.h"
#include "wifi.h"
#include "worker.h"

/* ACT_RA_MENU: start RetroArch with no game, in its own menu. ACT_RA_RESET: "Reset RetroArch
 * settings" confirmed. ACT_REBOOT: X in the power dialog. */
/* ACT_LAUNCH: A on a game in a list; ACT_LAUNCH_FRESH: Y there, the game from its start (no auto state loaded). */
enum pp_action { ACT_NONE, ACT_LAUNCH, ACT_LAUNCH_FRESH, ACT_POWEROFF, ACT_TEXT_MENU, ACT_SETTING, ACT_RA_MENU, ACT_RA_RESET, ACT_REBOOT,
                 ACT_PM_INSTALL, /* Settings > Install PortMaster (ports.h) */
                 ACT_P8_INSTALL, /* A on Settings > Install PICO-8's screen (pico8_screen.h) */
                 ACT_SW_RESUME, ACT_SW_RESTART, /* A and Y on Recent games (switcher.h): the game in *out */
                 ACT_CARD_ON, ACT_CARD_OFF, /* the card in the second slot used for games or not (gamescard.h pp_gc_use) */
                 ACT_SW_BACK, /* Recent games in a game: back into it (B, or A on it) */
};

struct pp_launch_req {
	char rom[4096];
	const struct pp_system *sys;
	char title[256];
};

void pp_ui_first_frame(void);
/* The settings the Settings page shows and changes. Owned by the caller, same thread. */
void pp_ui_bind_settings(struct pp_settings *s);
/* The bound settings now hold the saved file (or its defaults if there is none): from here
 * on the accent shows in the title bar too. */
void pp_ui_settings_loaded(void);
/* The text size step (draw.h PP_STEP_*: the device's base step, one more for Settings > Text size's
 * Large): its fonts and layout from the next key or frame; Settings, where it does not fit at this
 * step and size, drawn a step smaller (layout.h PP_SCREEN_SETTINGS). Never before the first frame,
 * which is step 1's. Nothing happens for the step in force: returns 1 if the step changed. */
int pp_ui_text_step(int step);
/* The language changed (lang.h): laid out again at the same step (Settings may be drawn a step smaller in one language
 * and not in another). The next frame draws everything in it. */
void pp_ui_language_changed(void);
/* The screen's size changed (main.c, the TV or the panel again): the fonts and layout of this step at the new size,
 * whatever the step was (pp_ui_text_step's work, done again). tv: the output is the TV, where themes have no pack of
 * its size: every screen there is Hangar's (Hangar - List where chosen, else Hangar - Grid), with Background, Accent
 * colour and Font where they are not Theme. */
void pp_ui_resized(int step, int tv);
/* The body font in force (cellfont.h enum pp_font_id): Settings > Font, or at Theme the theme's (settings.h
 * pp_settings_body_font); on the TV, at Theme, Hangar's. */
int pp_ui_body_font(void);
/* The first start's theme picker (theme_picker.h), host only: the previews' size for a "WxH" screen at its base step,
 * printed as "picker_preview WxH PWxPH" (scripts/build_previews.py makes them at it). 0, or 2 for a bad size. */
int pp_ui_picker_size_query(const char *size);
/* The theme picker is the screen (until a theme is taken). */
int pp_ui_picker_on(void);
/* The host's base step for a screen size (tests/layout_tour.py's references; pp_ui_layout_check). */
int pp_ui_host_base_step(int w, int h);
/* The systems page can be drawn: systems and settings both known (or the card failed). */
int pp_ui_systems_known(void);
/* Handles one press (or repeat). Returns what the main loop should do. ACT_SETTING: the
 * setting in *changed was changed in the bound struct, for the caller to apply and save. */
enum pp_action pp_ui_key(enum pp_btn btn, int f_held, struct pp_launch_req *out, enum pp_setting_id *changed);
/* Fn/Menu let go with no other key pressed while it was held (main.c): on a home screen or a system's game list with
 * "Recent games" on, Recent games opens over it (switcher.h); on Recent games, it closes. Returns 1 when either
 * happened. */
int pp_ui_f_released(void);
/* The screen as it is now, drawn into a buffer of its own (malloc'd), for a zoom or a fade to start or end on; NULL when
 * there is no room. */
pp_px *pp_ui_drawn_apart(void);
/* Recent games closed (a launch from it). */
void pp_ui_switcher_close(void);
/* Recent games over the paused game req (main.c quick_*), which it was paused on: pic (copied), and its way in held
 * (switcher.h pp_sw_enter_hold; pic then the caller's until pp_sw_exit_end). lose: leaving it would lose what is not
 * saved in the game, so A and Y ask first. 0, or -1 when it could not open. pp_ui_switcher_entering: once more the
 * screen under the way in, when something new came for it. pp_ui_switcher_back: closed, the zoom back into the game
 * held, as pp_ui_switcher_leave's. pp_ui_switcher_quit: closed with nothing after it: the game quits, then the menu. */
int pp_ui_switcher_game(const struct pp_launch_req *req, const struct pp_resume_screen *pic, int lose);
void pp_ui_switcher_entering(void);
int pp_ui_switcher_back(const struct pp_resume_screen *pic);
void pp_ui_switcher_quit(void);
/* The saved settings are in the screens (pp_ui_settings_loaded has run). */
int pp_ui_settings_known(void);
/* Recent games closed for a game, its way out held for main.c's game loop (switcher.h pp_sw_exit_*): zoom (A, with
 * pic: the game's frame, the caller's until pp_sw_exit_end) or the fade (Y). 0, or -1 when there is none to show. */
int pp_ui_switcher_leave(int zoom, const struct pp_resume_screen *pic);
/* Redraws pp_frame from the state. Cheap: no I/O. */
void pp_ui_draw(void);
void pp_ui_set_battery(const struct pp_battery *b);
/* PaperPlane's Wi-Fi summary from the status thread: the status bar's icon, the Settings row. */
void pp_ui_set_wifi(const struct pp_wifi_summary *s);
/* "14:05", or "" for no clock. */
void pp_ui_set_clock(const char *text);
/* Lines for the information part of the Settings page. */
void pp_ui_set_display_info(const char *text);
void pp_ui_set_version_info(const char *text);
void pp_ui_set_osd(const char *text, uint64_t until_ms);
void pp_ui_osd_expired(void);
void pp_ui_banner(const char *text);
/* Settings' info icon before a hint: a ring of diameter d with a dot and a stem. */
void pp_ui_info_icon(int x, int y, int d, pp_px c);
/* A toast (a controller's, main.c, input.h pp_input_hotplug): a banner in the text colour; pp_ui_toast_expired takes it
 * away if it is still that one. pp_ui_bt_row_shown (PP_BLUETOOTH): the Settings page shows its rows on an image with
 * Bluetooth, so the Bluetooth row's value is read again (bt.h pp_bt_row_poll). */
void pp_ui_toast(const char *text);
void pp_ui_toast_expired(const char *text);
int pp_ui_bt_row_shown(void);
/* Settings > Network shows the Tailscale and Syncthing rows (netapps_screen.h pp_nsc_row_poll while it does). */
int pp_ui_net_rows_shown(void);
/* The question about an empty card in the second slot: over the screen on show, or gone (0) with its card. It answers with
 * ACT_CARD_ON or ACT_CARD_OFF. pp_ui_can_ask: a home screen, a list or Settings itself, with nothing over it. */
void pp_ui_card_ask(int on);
int pp_ui_card_asking(void);
int pp_ui_can_ask(void);
/* What "2nd SD card" goes to while the card is being switched: 1 On, 0 Off, -1 done. */
void pp_ui_card_switch(int to);
void pp_ui_launching(const char *title);
/* The Starting screen of a launch faded from a list (main.c): 1 all black (the fade's end), 2 fading in from black on the
 * Resuming box's clock (switcher.h pp_sw_box_*), 0 drawn whole. Ended by pp_ui_launch_done. */
void pp_ui_launch_dark(int dark);
/* A screen of one line while something runs that the menu waits for (Install PortMaster, Install PICO-8); NULL ends it. */
void pp_ui_busy(const char *text);
/* The resume boot's launch: its own screen, all black, no title bar: "Resuming", the game's name (title font), the
 * system's full name, centred, over the game's last frame (pp_ui_resume_picture, NULL for none) darkened. */
void pp_ui_resuming(const char *title, const char *system);
void pp_ui_resume_picture(const struct pp_resume_screen *pic);
/* Resuming from Recent games: 1, the picture alone at full brightness, as the zoom ends (switcher.h); 0, the lines
 * over it darkened, as above. pp_ui_resume_box: with quiet, the Resuming box over the picture (switcher.h
 * pp_sw_box_*). */
void pp_ui_resume_quiet(int quiet);
void pp_ui_resume_box(int on);
void pp_ui_launch_done(void);
/* A launch from the Shelf (shelf.h): the selected game's launch motion (shelfv.h SHF_LAUNCH_*; SHF_LAUNCH_FADE elsewhere,
 * and for a folder). pp_ui_shelf_motion: for insert or zoom, under (a buffer of the screen's size) is drawn with the
 * screen as it is without the selected cart, the motion is set up (shelf_motion_draw draws its frames) and the return
 * motion armed; *ms its length. */
int pp_ui_shelf_launch(void);
int pp_ui_shelf_motion(int *ms, pp_px *under);
/* The menu's first frame after a game is up: the return motion armed at the launch starts. */
void pp_ui_shelf_return_start(void);
/* The Shelf's moves since the last call, or -1 when the Shelf is not on show (a run of moving frames' line). */
int pp_ui_shelf_anim_moves(void);
/* 1 when the Shelf on show is in Flip (flip.h): its runs of moving frames log flip_anim and flip_frames. */
int pp_ui_shelf_flip(void);
/* The system folder of the Shelf on show (or of the one opening or closing), "" when none: the test boot's lines. */
const char *pp_ui_shelf_sys(void);
/* Host tests: the Shelf has every picture in, its covers settled and nothing moving (1 when not on show). */
int pp_ui_shelf_settled(void);
/* Host tests: what pp_ui_shelf_settled and pp_ui_theme_settled look at, as one line (a wait that gave up names it). */
void pp_ui_settle_state(char *buf, size_t len);
void pp_ui_powering_off(void);
void pp_ui_restarting(void); /* as pp_ui_powering_off, with "Restarting..." */
int pp_ui_is_loading(void);
/* A screen the screensaver may cover (screensaver.h), so that a key brings it back as it was: the systems page in any
 * theme, a game list, Recent games or the Settings page itself, with nothing over it, nothing moving or loading.
 * Never the first start's lists, a launch, a dialog or a screen Settings opened (Wi-Fi, Files, Update, ...). */
int pp_ui_calm(void);
int pp_ui_in_settings(void);
/* A game list (or a folder in one) on show, Settings closed: what the scraper waits for before it renews lists
 * (scraper_screen.h). */
int pp_ui_in_list(void);
int pp_ui_search_typing(void); /* the search's keyboard is on show (search_screen.h): B repeats while held */
int pp_ui_focused(void); /* Settings > Single system mode on a system, in force */
int pp_ui_power_asking(void); /* the "Power off?" question is up */
void pp_ui_repeating(int repeating); /* a held key does not wrap round the list */
/* For the button sounds (main.c): a value that changes when a key moves a selection, opens or closes a screen or a
 * dialog, or toggles a row the page keeps (Set time automatically, SSH); 0 while a screen with its own keys is open
 * (Wi-Fi, Bluetooth, Files, File transfer, Input test, Recent games), whose moves it does not see. */
unsigned long long pp_ui_nav_sig(void);
/* The same for the move keys, which also see the moves of the screens with their own keys (their pp_*_nav: Recent
 * games, Wi-Fi, Bluetooth, Files, File transfer), so a held key ticks only when something moved there too. */
unsigned long long pp_ui_move_sig(void);
/* What the art area should show now, from memory only: active 0 when there is no art area
 * on screen. Returns w->active. */
int pp_ui_media_want(struct pp_media_want *w);
/* The art area: the view's (layout.h pp_layout.art) or the theme's (preview.h); pictures and clips are asked for at
 * its size less the theme's border (media.h box_w, box_h). Draws only the art area into pp_frame, and where it is, for
 * a new clip frame. */
void pp_ui_draw_art(void);
void pp_ui_art_rect(int *x, int *y, int *w, int *h);
/* The selected game the preview shows, named to gameinfo.h (pp_gi_want) at once after a key, before the screen is
 * drawn, as its media are (pp_ui_media_want): nothing while no preview is on screen. */
void pp_ui_info_want(void);
/* The selected game's synopsis has arrived (gameinfo.h PP_GI_TEXT): only its box drawn again, and where (1); 0 when no
 * synopsis box is on screen (then nothing need be drawn). */
int pp_ui_synopsis_in(int *x, int *y, int *w, int *h);
/* Files changed something under Roms: rel_a where the item was, rel_b where it is now (paths
 * relative to GAMES; rel_b may be ""). Every folder of the menu's that it is in or under is
 * listed again, with its box art and clips; roms (Roms as it is now) gives the systems list and
 * each one's folders. The decoded pictures are dropped (media.h pp_media_forget). */
void pp_ui_folders_changed(const char *rel_a, const char *rel_b, const struct pp_roms *roms);
/* The games card changed (main.c gc_*): every list read again. home: it is another card's games, so back to the home
 * screen, Recent games closed. */
void pp_ui_card_changed(int home, const struct pp_roms *roms);
/* The home screen, or the only list of Single system mode, with nothing over it. */
int pp_ui_at_home(void);
/* At home: its first screen is up, and its carts have their labels (or none is to come). */
int pp_ui_home_settled(void);
/* The name the game lists show for the game at rom, from the lists in memory (nothing is read): 1 with it in out, 0 when
 * its folder has not been read. */
int pp_ui_game_title(const char *rom, char *out, size_t len);

/* Art Book Next (carousel.h): a move or a fade-in is on screen, or Recent games slides (switcher.h), so frames are
 * due every 16.7 ms (main.c); Art Book Next's moves since the last call (the test log's line); the screen has every picture
 * and font it shows, is up and nothing moves, and a theme's chrome items (its background picture or tile and title
 * font, chrome.h) are in once wanted, a theme just chosen with its values read (host scripts' waittheme; 1 when no
 * theme's screen or item is waited for). */
int pp_ui_animating(void);
int pp_ui_anim_moves(void);
int pp_ui_theme_settled(void);
/* Community themes (themes_dir.h), from the main loop. pp_ui_themes_poll: each build job's end taken (a test boot logs
 * theme_build, or theme_check for a build found current); the chosen theme takes over from the next frame; 1 when any
 * ended (redraw). pp_ui_themes_idle_wanted: the chosen community theme's build is still to be compared with its source
 * this run (never on the TV); pp_ui_themes_idle: that, now (main.c calls it after PP_TDIR_IDLE_MS with no key, never
 * before the settings are in nor while a game runs). pp_ui_themes_stop: a game's launch or the menu's exit: the job
 * under way ends (the converter killed); a chosen theme's job is done again once idle after the game. */
int pp_ui_themes_poll(void);
int pp_ui_themes_idle_wanted(void);
void pp_ui_themes_idle(void);
void pp_ui_themes_stop(void);

/* Host tests: the layout's rules and every screen's at 720x540, 720x480 and the sizes to come, at the
 * steps used there, one line each on stdout ("layout_check 720x540 step 1 (Normal) ok", "layout_check
 * 640x480 step 2 (Large) ok (Settings at the step below)"), and a layout_note line for each text drawn
 * in the smaller font. 0, or -1 if a rule does not hold. */
int pp_ui_layout_check(void);

#endif
