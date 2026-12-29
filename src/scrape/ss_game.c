/* SPDX-License-Identifier: GPL-3.0-or-later */
/* pp-scrape: what is taken from a ScreenScraper game and its user block (ss_game.h). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "ss_game.h"

/* ScreenScraper's texts have HTML's character references ("the &quot;Coalition&quot; force", "Luigi&#039;s"): decoded in
 * place, carriage returns left out. */
static void html_text(char *s)
{
	static const struct { const char *ref, *as; } named[] = { /* none is longer than its reference */
		{ "&amp;", "&" }, { "&quot;", "\"" }, { "&apos;", "'" }, { "&lt;", "<" }, { "&gt;", ">" }, { "&copy;", "\xc2\xa9" },
	};
	char *o = s;
	while (*s) {
		if (*s == '\r') {
			s++;
			continue;
		}
		if (*s == '&') {
			size_t i = 0, n = sizeof named / sizeof named[0];
			while (i < n && strncmp(s, named[i].ref, strlen(named[i].ref))) i++;
			if (i < n) {
				for (const char *c = named[i].as; *c; c++) *o++ = *c;
				s += strlen(named[i].ref);
				continue;
			}
			char *e = s;
			long c = s[1] == '#' && s[2] >= '0' && s[2] <= '9' ? strtol(s + 2, &e, 10) : 0;
			if (*e == ';' && c >= 32 && c < 127) {
				*o++ = (char)c;
				s = e + 1;
				continue;
			}
		}
		*o++ = *s++;
	}
	*o = 0;
}

/* The text of the first item of arr whose field key is one of want (in want's order), or with any=1 the first item:
 * into out. 1 when one was taken. */
static int pick_text(const struct ssj *j, int arr, const char *key, const char *const *want, int nwant, int any, char *out,
                     size_t cap, char *which, size_t wcap)
{
	if (arr < 0) return 0;
	int n = j->tok[arr].type == SSJ_ARRAY ? j->tok[arr].count : 0;
	for (int w = 0; w <= nwant; w++) {
		if (w == nwant && !any) break;
		for (int i = 0; i < n; i++) {
			int it = ssj_item(j, arr, i), t = ssj_get(j, it, "text");
			if (t < 0) continue;
			if (w < nwant && !ssj_eq(j, ssj_get(j, it, key), want[w])) continue;
			if (ssj_str(j, t, out, cap) <= 0) continue;
			if (which) ssj_str(j, ssj_get(j, it, key), which, wcap);
			return 1;
		}
	}
	return 0;
}

static void text_of(const struct ssj *j, int obj, char *out, size_t cap)
{
	out[0] = 0;
	ssj_str(j, ssj_get(j, obj, "text"), out, cap);
}

static void date_of(const char *d, char *out, size_t cap)
{
	int y = 0, m = 1, day = 1;
	out[0] = 0;
	if (sscanf(d, "%4d-%2d-%2d", &y, &m, &day) < 1 || y < 1950 || y > 2100) return;
	if (m < 1 || m > 12) m = 1;
	if (day < 1 || day > 31) day = 1;
	snprintf(out, cap, "%04d%02d%02dT000000", y, m, day);
}

static void media_pick(const struct ssj *j, int medias, const char *const *types, int ntypes, const char *const *regions,
                       int nreg, struct ss_media *m)
{
	memset(m, 0, sizeof *m);
	int n = medias >= 0 && j->tok[medias].type == SSJ_ARRAY ? j->tok[medias].count : 0;
	for (int t = 0; t < ntypes; t++) {
		for (int r = 0; r <= nreg; r++) {
			for (int i = 0; i < n; i++) {
				int it = ssj_item(j, medias, i);
				if (!ssj_eq(j, ssj_get(j, it, "type"), types[t])) continue;
				char region[8] = "";
				ssj_str(j, ssj_get(j, it, "region"), region, sizeof region);
				if (r < nreg && strcmp(region, regions[r])) continue;
				int len = ssj_str(j, ssj_get(j, it, "url"), m->url, sizeof m->url);
				if (len <= 0) continue;
				if ((size_t)len > sizeof m->url - 5) m->url[0] = 0; /* ssj_str may have cut it */
				snprintf(m->type, sizeof m->type, "%s", types[t]);
				snprintf(m->region, sizeof m->region, "%s", region);
				ssj_str(j, ssj_get(j, it, "format"), m->format, sizeof m->format);
				if (ssj_long(j, ssj_get(j, it, "size"), &m->size)) m->size = 0;
				m->found = 1;
				return;
			}
		}
	}
}

int ss_game_read(const struct ssj *j, int jeu, const char *lang, const char *const *regions, int nreg, struct ss_game *g)
{
	memset(g, 0, sizeof *g);
	if (ssj_long(j, ssj_get(j, jeu, "id"), &g->id) || g->id <= 0) return -1;
	pick_text(j, ssj_get(j, jeu, "noms"), "region", regions, nreg, 1, g->name, sizeof g->name, g->region, sizeof g->region);
	const char *langs[2] = { lang, "en" };
	int nl = strcmp(lang, "en") ? 2 : 1;
	pick_text(j, ssj_get(j, jeu, "synopsis"), "langue", langs, nl, 0, g->desc, sizeof g->desc, g->desc_lang, sizeof g->desc_lang);
	long long note;
	if (!ssj_long(j, ssj_path(j, jeu, "note", "text", NULL), &note) && note >= 0 && note <= 20)
		snprintf(g->rating, sizeof g->rating, "%d.%02d", (int)(note / 20), (int)(note % 20 * 5));
	char d[32];
	if (pick_text(j, ssj_get(j, jeu, "dates"), "region", regions, nreg, 1, d, sizeof d, NULL, 0)) date_of(d, g->date, sizeof g->date);
	text_of(j, ssj_get(j, jeu, "developpeur"), g->developer, sizeof g->developer);
	text_of(j, ssj_get(j, jeu, "editeur"), g->publisher, sizeof g->publisher);
	text_of(j, ssj_get(j, jeu, "joueurs"), g->players, sizeof g->players);
	int genre = ssj_item(j, ssj_get(j, jeu, "genres"), 0);
	if (genre >= 0) pick_text(j, ssj_get(j, genre, "noms"), "langue", langs, nl, 0, g->genre, sizeof g->genre, NULL, 0);
	char *const texts[] = { g->name, g->desc, g->developer, g->publisher, g->genre };
	for (size_t i = 0; i < sizeof texts / sizeof texts[0]; i++) html_text(texts[i]);
	int medias = ssj_get(j, jeu, "medias");
	static const char *const box[] = { "box-2D" }, *const shot[] = { "ss", "sstitle" }, *const label[] = { "support-texture" },
	                         *const video[] = { "video-normalized", "video" };
	media_pick(j, medias, box, 1, regions, nreg, &g->media[SK_BOX]);
	media_pick(j, medias, shot, 2, regions, nreg, &g->media[SK_SHOT]);
	media_pick(j, medias, label, 1, regions, nreg, &g->media[SK_LABEL]);
	media_pick(j, medias, video, 2, regions, nreg, &g->media[SK_VIDEO]);
	return 0;
}

/* ---- the file's own entries ---- */

enum { L_ROMS, L_HACKS };
const char *const SS_OWN_LISTS[] = { "roms", "hacks", NULL };

void ss_own_set(struct ss_own *own, const struct ss_ident *id)
{
	memset(own, 0, sizeof *own);
	if (id->has_crc) own->crc[own->ncrc++] = id->crc;
	if (id->has_zip_crc) own->crc[own->ncrc++] = id->zip_crc;
	snprintf(own->file, sizeof own->file, "%s", id->romnom);
}

/* The entry's CRC, in its member key, is one of the file's. */
static int own_crc(const struct ss_own *own, const struct ssj *j, int entry, const char *key)
{
	char s[16], *e;
	if (ssj_str(j, ssj_get(j, entry, key), s, sizeof s) != 8) return 0;
	unsigned long crc = strtoul(s, &e, 16);
	for (int i = 0; !*e && i < own->ncrc; i++)
		if (crc == own->crc[i]) return 1;
	return 0;
}

static int own_rom(const struct ss_own *own, const struct ssj *j, int rom)
{
	return own->ncrc ? own_crc(own, j, rom, "romcrc") : own->file[0] && ssj_eq(j, ssj_get(j, rom, "romfilename"), own->file);
}

int ss_own_pick(void *own, const struct ssj *j, int list, int item)
{
	return list == L_ROMS ? own_rom(own, j, item) : own_crc(own, j, item, "crc");
}

/* 1 when key is one of the game's names, in any region. */
static int game_named(const struct ssj *j, int jeu, const char *key)
{
	int noms = ssj_get(j, jeu, "noms");
	int n = noms >= 0 && j->tok[noms].type == SSJ_ARRAY ? j->tok[noms].count : 0;
	for (int i = 0; i < n; i++) {
		char name[256], k[256];
		if (ssj_str(j, ssj_get(j, ssj_item(j, noms, i), "text"), name, sizeof name) <= 0) continue;
		ss_name_key(name, k, sizeof k);
		if (!strcmp(k, key)) return 1;
	}
	return 0;
}

/* 1 when a tag of the file name says so: "(SMW1 Hack)", "[HACK]", "(Super Mario World modification)". ScreenScraper's own
 * mark is missing for many. */
static int hack_tag(const char *file)
{
	int depth = 0;
	for (const char *s = file; *s; s++) {
		if (*s == '(' || *s == '[') depth++;
		else if ((*s == ')' || *s == ']') && depth) depth--;
		else if (depth && (!strncasecmp(s, "hack", 4) || !strncasecmp(s, "modification", 12))) return 1;
	}
	return 0;
}

void ss_own_read(const struct ssj *j, int jeu, const struct ss_own *own, const char *lang, struct ss_game *g)
{
	int hack = ssj_item(j, ssj_get(j, jeu, "hacks"), 0);
	char name[sizeof g->name], d[32];
	if (ssj_str(j, ssj_get(j, hack, "name"), name, sizeof name) > 0) {
		const char *langs[2] = { lang, "en" };
		html_text(name);
		memcpy(g->name, name, sizeof name);
		if (pick_text(j, ssj_get(j, hack, "synopsis"), "langue", langs, 2, 1, g->desc, sizeof g->desc, g->desc_lang,
		              sizeof g->desc_lang))
			html_text(g->desc);
		if (ssj_str(j, ssj_get(j, hack, "developpeur"), g->developer, sizeof g->developer) > 0) html_text(g->developer);
		if (ssj_str(j, ssj_get(j, hack, "datecreation"), d, sizeof d) > 0) date_of(d, g->date, sizeof g->date);
		return;
	}
	int rom = ssj_get(j, jeu, "rom");
	if (!own_rom(own, j, rom)) rom = ssj_item(j, ssj_get(j, jeu, "roms"), 0);
	char file[SS_NAME_MAX], title[SS_NAME_MAX], key[SS_NAME_MAX];
	if (ssj_str(j, ssj_get(j, rom, "romfilename"), file, sizeof file) <= 0) return;
	if (!ssj_eq(j, ssj_get(j, rom, "hack"), "1") && !hack_tag(file)) return;
	ss_search_name(file, title, sizeof title);
	ss_name_key(title, key, sizeof key);
	if (key[0] && !game_named(j, jeu, key)) snprintf(g->name, sizeof g->name, "%s", title);
}

void ss_game_flyer(const struct ssj *j, int jeu, const char *const *regions, int nreg, struct ss_game *g)
{
	static const char *const flyer[] = { "flyer", "sstitle" };
	if (!g->media[SK_BOX].found) media_pick(j, ssj_get(j, jeu, "medias"), flyer, 2, regions, nreg, &g->media[SK_BOX]);
}

void ss_quota_read(const struct ssj *j, struct ss_quota *q)
{
	int u = ssj_path(j, 0, "response", "ssuser", NULL);
	if (u < 0) return;
	long long v;
	q->known = 1;
	ssj_str(j, ssj_get(j, u, "id"), q->user, sizeof q->user);
	if (!ssj_long(j, ssj_get(j, u, "maxthreads"), &v)) q->threads = v;
	if (!ssj_long(j, ssj_get(j, u, "maxrequestspermin"), &v) || !ssj_long(j, ssj_get(j, u, "maxrequestsperdmin"), &v)) q->per_min = v;
	if (!ssj_long(j, ssj_get(j, u, "maxrequestsperday"), &v)) q->per_day = v;
	if (!ssj_long(j, ssj_get(j, u, "requeststoday"), &v)) q->today = v;
	if (!ssj_long(j, ssj_get(j, u, "requestskotoday"), &v)) q->ko_today = v;
	if (!ssj_long(j, ssj_get(j, u, "maxrequestskoperday"), &v)) q->ko_per_day = v;
	if (!ssj_long(j, ssj_get(j, u, "maxdownloadspeed"), &v)) q->speed_kb = v;
}

int ss_search_pick(const struct ssj *j, const char *want_key)
{
	int jeux = ssj_path(j, 0, "response", "jeux", NULL);
	int n = jeux >= 0 && j->tok[jeux].type == SSJ_ARRAY ? j->tok[jeux].count : 0;
	if (!want_key[0]) return -1;
	for (int i = 0; i < n; i++) {
		int jeu = ssj_item(j, jeux, i), noms = ssj_get(j, jeu, "noms");
		int k = noms >= 0 && j->tok[noms].type == SSJ_ARRAY ? j->tok[noms].count : 0;
		for (int x = 0; x < k; x++) {
			char name[256], key[256];
			if (ssj_str(j, ssj_get(j, ssj_item(j, noms, x), "text"), name, sizeof name) <= 0) continue;
			ss_name_key(name, key, sizeof key);
			if (!strcmp(key, want_key)) return jeu;
		}
	}
	return -1;
}

int ss_url_ok(const char *url, const char *host)
{
	if (strncmp(url, "https://", 8)) return 0;
	const char *h = url + 8;
	size_t n = strcspn(h, "/?#");
	if (host) return strlen(host) == n && !strncasecmp(h, host, n);
	/* nothing curl would decode or read as a user, a port or another host */
	if (strspn(h, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-") < n) return 0;
	static const char dom[] = "screenscraper.fr";
	size_t d = sizeof dom - 1;
	if (n == d) return !strncasecmp(h, dom, d);
	return n > d + 1 && h[n - d - 1] == '.' && !strncasecmp(h + n - d, dom, d);
}
