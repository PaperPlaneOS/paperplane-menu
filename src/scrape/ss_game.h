/* SPDX-License-Identifier: GPL-3.0-or-later */
/* pp-scrape: what is taken from a ScreenScraper game (jeuInfos' "jeu", an item of jeuRecherche's "jeux") and from its
 * "ssuser" block.
 *
 * Texts: the name and release date by the region order (ss_ident.h ss_region_order), then the first listed; the
 * synopsis and genre in the menu's language, else English, else none. The rating is "note" (out of 20) as 0-1 with two
 * decimals. Media: per kind, its types in order (box art box-2D; screenshot ss, then sstitle; label support-texture;
 * video video-normalized, then video), each by the region order, then any region. */
#ifndef PP_SS_GAME_H
#define PP_SS_GAME_H

#include "ss_json.h"
#include "ss_ident.h"

enum ss_kind { SK_BOX, SK_SHOT, SK_LABEL, SK_VIDEO, SK_MEDIA_COUNT };

struct ss_media {
	int found;
	char type[24], region[8], format[8];
	long long size; /* as listed, 0 when not */
	char url[2048]; /* empty when it was longer */
};

struct ss_game {
	long long id;
	char name[256];
	char desc[16384];
	char desc_lang[8];
	char rating[8];
	char date[20];
	char developer[128], publisher[128], genre[128], players[16];
	char region[8]; /* the name's region */
	struct ss_media media[SK_MEDIA_COUNT];
};

struct ss_quota {
	int known;
	long long threads, per_min, per_day, today, ko_today, ko_per_day, speed_kb;
	char user[64];
};

/* The game at token jeu of j. 0, or -1 when it has no id. lang: "en", "es", "pt", "zh". */
int ss_game_read(const struct ssj *j, int jeu, const char *lang, const char *const *regions, int nreg,
                 struct ss_game *g);
/* A file that is a hack is listed under the game it was made from. What a reply says about the file itself: its entry
 * ("rom", else in "roms") and, in "hacks", its own record. A popular game lists hundreds of other ROMs and hacks:
 * ss_own_pick, given to ssj_parse_pick as pick.keep with a struct ss_own and SS_OWN_LISTS, keeps the entries with the
 * file's CRC. A hack's record often has the CRC of its patch instead: then only the file's entry is known. */
struct ss_own {
	uint32_t crc[2]; /* the file's, or a zip's member's and its own */
	int ncrc;
	char file[SS_NAME_MAX]; /* the name sent: what a file without a CRC (a disc) is found by */
};
extern const char *const SS_OWN_LISTS[];
void ss_own_set(struct ss_own *own, const struct ss_ident *id);
int ss_own_pick(void *own, const struct ssj *j, int list, int item);
/* After ss_game_read: the hack's record gives the name, the synopsis, the author and the date; without one, a file listed
 * as a hack has the name it is listed with, when that is not the game's. The rest stays the game's. */
void ss_own_read(const struct ssj *j, int jeu, const struct ss_own *own, const char *lang, struct ss_game *g);
/* An arcade game has no box: its flyer in the box art's place, else its title screen. */
void ss_game_flyer(const struct ssj *j, int jeu, const char *const *regions, int nreg, struct ss_game *g);
/* response.ssuser of a reply (its root at token 0). */
void ss_quota_read(const struct ssj *j, struct ss_quota *q);
/* jeuRecherche's game whose name matches the search's (ss_name_key), or -1. */
int ss_search_pick(const struct ssj *j, const char *want_key);
/* 1 when url is ScreenScraper's over HTTPS (host screenscraper.fr or below it), or host, when set, exactly. */
int ss_url_ok(const char *url, const char *host);

#endif
