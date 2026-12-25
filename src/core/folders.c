/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the folders under Roms, and whose games are in them (folders.h). */
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "folders.h"
#include "listing.h"
#include "names_rename.h"
#include "pp.h"

/* Other systems' names, as their sources have them. Left out where two of them mean different things: mame (knulli's sets
 * are another version's) and pico (muOS's PICO-8, knulli's Sega Pico). */
static const struct { const char *key, *names; } g_names[] = {
	{ "GBA", " mgba gameboyadvance gbadvance nintendogba nintendogameboyadvance " },
	{ "GBC", " gameboycolor gbcolor nintendogbc nintendogameboycolor " },
	{ "GB", " gameboy originalgameboy dmg nintendogb nintendogameboy " },
	{ "NES", " famicom fc fds famicomdisksystem nintendofamicomdisksystem nintendones nintendofamicom nintendoentertainmentsystem "
	         "nintendonintendoentertainmentsystem " },
	{ "SNES", " sfc snesna superfamicom supernintendo supernes supernintendoentertainmentsystem satellaview sufami nintendosnes "
	          "nintendosfc nintendosupernintendo nintendosupernintendoentertainmentsystem " },
	{ "N64", " nintendo64 nintendon64 nintendonintendo64 " },
	{ "MD", " genesis megadrivejp gen genmd mdgen segamegadrive segagenesis " },
	{ "SMS", " mark3 segamastersystem segasms " },
	{ "GG", " segagamegear segagg " },
	{ "SG1000", " segasg1000 " },
	{ "SEGACD", " megacd megacdjp megadrivecd genesiscd segamegacd segasegacd " },
	{ "32X", " sega32xjp sega32xna sega32 md32x " },
	{ "DC", " segadreamcast segadc " },
	{ "PS", " ps1 playstation sonyplaystation sonyps sonyps1 sonypsx " },
	{ "PSP", " playstationportable sonypsp sonyplaystationportable " },
	{ "PCE", " tg16 tgcd pcenginecd pcecd turbografx turbografx16 turbografxcd nectg16 necturbografx16 necturbografxcd "
	         "necpcengine necpce necpcenginecd necpcecd " },
	{ "ARCADE", " fbneo fba cps cps1 cps2 cps3 " },
	{ "NEOGEO", " snkneogeo " },
	{ "NGP", " neogeopocket ngpocket snkngp snkneogeopocket " },
	{ "NGPC", " neogeopocketcolor ngpocketcolor snkngpc snkneogeopocketcolor " },
	{ "WSC", " wswanc bwsc bandaiwonderswancolor " },
	{ "WS", " wswan bws bandaiwonderswan " },
	{ "SUPA", " watarasupervision " },
	{ "A2600", " 2600 " },
	{ "PKM", " pokemonmini nintendopokemonmini nintendopokemini " },
};

/* The tags that are not our keys. SUPA is a Super Nintendo there, not our Supervision. */
static const struct { const char *tag, *key; } g_tags[] = {
	{ "FC", "NES" }, { "FDS", "NES" }, { "SFC", "SNES" }, { "SUPA", "SNES" }, { "MGBA", "GBA" }, { "FBN", "ARCADE" }, { "P8", "PICO8" },
};

atomic_int pp_roms_is_top;

static const struct pp_system *by_key(const char *key)
{
	for (int i = 0; i < pp_system_count; i++)
		if (!strcasecmp(pp_systems[i].key, key)) return &pp_systems[i];
	return NULL;
}

/* Lower case, without blanks, "-", "_" and "+". */
static void plain(const char *s, size_t n, char *out)
{
	size_t k = 0;
	for (size_t i = 0; i < n; i++)
		if (!strchr(" -_+", s[i])) out[k++] = (char)tolower((unsigned char)s[i]);
	out[k] = 0;
}

static int same(const char *a, const char *s, size_t n) { return strlen(a) == n && !strncasecmp(a, s, n); }

const struct pp_system *pp_folder_system(const char *name, size_t n)
{
	char p[PP_FOLDER_NAME + 2], own[32];
	if (!n || n >= PP_FOLDER_NAME || name[0] == '.' || memchr(name, 0, n)) return NULL;
	for (int i = 0; i < pp_system_count; i++)
		if (pp_folder_ours(&pp_systems[i], name, n)) return &pp_systems[i];
	size_t open = n;
	while (open > 0 && name[open - 1] != '(') open--;
	if (open > 1 && name[n - 1] == ')') {
		snprintf(p, sizeof p, "%.*s", (int)(n - 1 - open), name + open);
		for (size_t i = 0; i < sizeof g_tags / sizeof g_tags[0]; i++)
			if (!strcasecmp(p, g_tags[i].tag)) return by_key(g_tags[i].key);
		const struct pp_system *s = by_key(p);
		return s && !(s->flags & PP_SYS_F_PORTS) ? s : NULL; /* PortMaster's ports only run from our own */
	}
	p[0] = ' ';
	plain(name, n, p + 1);
	if (!p[1]) return NULL;
	for (int i = 0; i < pp_system_count; i++) {
		plain(pp_systems[i].folder, strlen(pp_systems[i].folder), own);
		if (!strcmp(p + 1, own)) return &pp_systems[i];
	}
	strcat(p, " ");
	for (size_t i = 0; i < sizeof g_names / sizeof g_names[0]; i++)
		if (strstr(g_names[i].names, p)) return by_key(g_names[i].key);
	return NULL;
}

int pp_folder_ours(const struct pp_system *sys, const char *name, size_t n)
{
	return strlen(sys->folder) == n && !strncmp(sys->folder, name, n) ? 1 : same(sys->folder, name, n) || same(sys->key, name, n) ? 2 : 0;
}

int pp_folder_moved(const struct pp_system *sys) { return strcasecmp(sys->folder, sys->key) != 0; }

const char *pp_folder_id(const struct pp_system *sys, const char *folder)
{
	return pp_folder_ours(sys, folder, strlen(folder)) ? sys->key : folder;
}

const char *const *pp_system_folders(void)
{
	static const char *names[PP_MAX_SYSTEMS + 1];
	for (int i = 0; i < pp_system_count; i++) names[i] = pp_systems[i].folder;
	return names;
}

/* ---- Roms ---- */

static int is_dir_entry(const char *path, const struct dirent *e)
{
	struct stat st;
	if (e->d_type != DT_UNKNOWN && e->d_type != DT_LNK) return e->d_type == DT_DIR;
	return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static void log_unknown(const char *names, int count)
{
	static int said;
	if (!count || said) return;
	said = 1;
	pp_log("Roms: %d folders of no system here: %s", count, names);
}

/* A system's folder: in the list when it has something to show. */
static void look(const char *roms, const struct pp_system *sys, const char *name, struct pp_roms *out)
{
	char path[PP_FOLDER_PATH + 260];
	snprintf(path, sizeof path, "%s/%s", roms, name);
	if (pp_dir_has_visible(path, sys->exts) <= 0) return;
	if (out->n == PP_FOLDERS_MAX) {
		pp_log("Roms: too many folders: %s", name);
		return;
	}
	out->dir[out->n].sys = (unsigned char)(sys - pp_systems);
	snprintf(out->dir[out->n++].name, PP_FOLDER_NAME, "%s", name);
	out->systems |= 1u << (sys - pp_systems);
}

int pp_roms_read(const char *root, const struct pp_system *only, struct pp_roms *out)
{
	char roms[PP_FOLDER_PATH], path[PP_FOLDER_PATH + 260], unknown[600] = "";
	int count = 0, finished = 0;
	struct dirent *e;
	snprintf(roms, sizeof roms, "%s/Roms", root);
again:
	memset(out, 0, sizeof *out);
	DIR *d = opendir(roms);
	if (!d) return -1;
	while ((e = readdir(d))) {
		char name[256];
		const size_t n = strlen(e->d_name);
		if (e->d_name[0] == '.' || n >= sizeof name) continue;
		snprintf(path, sizeof path, "%s/%s", roms, e->d_name);
		if (!is_dir_entry(path, e)) continue;
		memcpy(name, e->d_name, n + 1);
		const size_t cut = strlen(PP_RENAME_CUT);
		if (n > cut && !strcmp(name + n - cut, PP_RENAME_CUT) && finished < pp_system_count) {
			name[n - cut] = 0;
			closedir(d); /* not renamed under the read */
			finished = pp_rename_finish(roms, name) ? finished + 1 : pp_system_count;
			unknown[0] = 0;
			count = 0;
			goto again;
		}
		const struct pp_system *sys = pp_folder_system(name, n);
		if (!sys) {
			const size_t at = strlen(unknown);
			if (pp_name_visible(e->d_name, 1, NULL) && ++count && at + n + 3 < sizeof unknown)
				snprintf(unknown + at, sizeof unknown - at, "%s%s", at ? ", " : "", name);
			continue;
		}
		if (sys->flags & PP_SYS_F_PORTS && atomic_load(&pp_roms_is_top)) continue;
		const int i = (int)(sys - pp_systems);
		out->there |= 1u << i;
		if (pp_folder_ours(sys, name, strlen(name)) == 2) out->renames |= 1u << i;
		if (!only || sys == only) look(roms, sys, name, out);
	}
	closedir(d);
	log_unknown(unknown, count);
	return 0;
}

void pp_roms_again(const char *root, const struct pp_system *sys, struct pp_roms *r)
{
	char roms[PP_FOLDER_PATH];
	int k = 0;
	for (int i = 0; i < r->n; i++)
		if (&pp_systems[r->dir[i].sys] != sys) r->dir[k++] = r->dir[i];
	r->n = k;
	r->systems &= ~(1u << (sys - pp_systems));
	snprintf(roms, sizeof roms, "%s/Roms", root);
	look(roms, sys, sys->folder, r);
}

struct source { int rank; const char *name; };

static int source_cmp(const void *a, const void *b)
{
	const struct source *x = a, *y = b;
	return x->rank != y->rank ? x->rank - y->rank : strcasecmp(x->name, y->name);
}

int pp_roms_paths(const struct pp_roms *r, const char *root, const struct pp_system *sys, char path[][PP_FOLDER_PATH], int max)
{
	struct source s[PP_FOLDERS_MAX];
	int n = 0;
	for (int i = 0; i < r->n; i++) {
		if (&pp_systems[r->dir[i].sys] != sys) continue;
		const int ours = pp_folder_ours(sys, r->dir[i].name, strlen(r->dir[i].name));
		s[n].rank = ours ? ours : 3;
		s[n++].name = r->dir[i].name;
	}
	qsort(s, (size_t)n, sizeof *s, source_cmp);
	if (n > max) pp_log("%s: %d folders, %d read", sys->folder, n, max);
	if (n > max) n = max;
	for (int i = 0; i < n; i++) snprintf(path[i], PP_FOLDER_PATH, "%s/Roms/%s", root, s[i].name);
	return n;
}

const char *pp_roms_split(const char *root, const char *path, size_t *n, const char **rest)
{
	const size_t r = strlen(root);
	if (strncmp(path, root, r) || strncasecmp(path + r, "/Roms/", 6)) return NULL;
	const char *name = path + r + 6;
	*n = strcspn(name, "/");
	*rest = name[*n] ? name + *n + 1 : name + *n;
	return *n ? name : NULL;
}

int pp_path_follow(const char *root, char *path, size_t len)
{
	static const char *const tops[] = { "/Roms/", "/States/" };
	const size_t r = strlen(root);
	char now[4096];
	if (strncmp(path, root, r)) return 0;
	for (size_t t = 0; t < sizeof tops / sizeof tops[0]; t++) {
		const size_t k = strlen(tops[t]);
		if (strncasecmp(path + r, tops[t], k)) continue;
		const char *name = path + r + k;
		const size_t n = strcspn(name, "/");
		for (int i = 0; i < pp_system_count; i++) {
			const struct pp_system *s = &pp_systems[i];
			if (!same(s->key, name, n) || !pp_folder_moved(s)) continue;
			const int m = snprintf(now, sizeof now, "%s%s%s%s", root, tops[t], s->folder, name + n);
			if (m < 0 || (size_t)m >= sizeof now || (size_t)m >= len || access(path, F_OK) == 0 || access(now, F_OK) != 0) return 0;
			memcpy(path, now, (size_t)m + 1);
			return 1;
		}
	}
	return 0;
}
