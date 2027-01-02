/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the sign-in form of Settings > Apps (Scraper's ScreenScraper account, RetroAchievements,
 * RomM's server).
 *
 * Username and Password in boxes (A opens the on-screen keyboard, whose Done goes on to the next row), then Sign in,
 * which goes to the first empty field while there is one. A failed sign-in keeps what was typed. The screen that opened
 * the form signs in, says how that ended (msg) and closes the form, which wipes the password. */
#ifndef PP_SIGNIN_FORM_H
#define PP_SIGNIN_FORM_H

#include <stddef.h>

#include "keyboard.h"
#include "pp.h"

#define PP_SIF_USER_MAX 64
#define PP_SIF_PASS_MAX 127

enum pp_sif_page { SIF_FORM, SIF_KB_USER, SIF_KB_PASS, SIF_CHECKING };
/* What a key asks of the screen: nothing, to leave the form, the Wi-Fi screen, to sign in with user and pass. */
enum pp_sif_act { SIF_KEEP, SIF_BACK, SIF_OPEN_WIFI, SIF_SIGN_IN };

struct pp_signin_form {
	int page, sel;           /* enum pp_sif_page; the form's row */
	int user_max, pass_max;  /* the most characters each field takes */
	struct pp_kb kb;
	char user[PP_SIF_USER_MAX + 1], pass[PP_SIF_PASS_MAX + 1];
	const char *msg;         /* an error (English), in the hint line until the next key */
	const char *labels[2];   /* other names for the two fields (N_()), the second then shown as typed: set after pp_sif_open */
};

/* On Username, user in it ("" for none). */
void pp_sif_open(struct pp_signin_form *f, int user_max, int pass_max, const char *user);
/* Everything typed wiped. */
void pp_sif_close(struct pp_signin_form *f);
/* One press. While Checking only B does anything: SIF_BACK. */
enum pp_sif_act pp_sif_key(struct pp_signin_form *f, enum pp_btn b, int repeating);
int pp_sif_on_keyboard(const struct pp_signin_form *f);
const char *pp_sif_hints(const struct pp_signin_form *f);
/* The form, its keyboard or "Checking...", below the title bar. */
void pp_sif_draw(const struct pp_signin_form *f);

/* Host tests: the form's layout rules at the screen's size. */
int pp_sif_layout_check(char *why, size_t whylen);
/* The same with other names for the fields. */
int pp_sif_labels_check(const char *first, const char *second, char *why, size_t whylen);

#endif
