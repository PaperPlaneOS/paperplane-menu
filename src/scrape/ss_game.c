/* SPDX-License-Identifier: GPL-3.0-or-later */
/* pp-scrape: what is taken from a ScreenScraper game and its user block (ss_game.h). */
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "ss_game.h"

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
	int medias = ssj_get(j, jeu, "medias");
	static const char *const box[] = { "box-2D" }, *const shot[] = { "ss", "sstitle" }, *const label[] = { "support-texture" },
	                         *const video[] = { "video-normalized", "video" };
	media_pick(j, medias, box, 1, regions, nreg, &g->media[SK_BOX]);
	media_pick(j, medias, shot, 2, regions, nreg, &g->media[SK_SHOT]);
	media_pick(j, medias, label, 1, regions, nreg, &g->media[SK_LABEL]);
	media_pick(j, medias, video, 2, regions, nreg, &g->media[SK_VIDEO]);
	return 0;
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
