/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The one-time rename of the system folders (src/features/names_rename.h) on a folder that stands for GAMES
 * (tests/test_names_rename.py).
 *   names_rename_check ROOT due          1 or 0
 *   names_rename_check ROOT run          the rename, if it is due
 *   names_rename_check ROOT list         a line for each game in the lists: key, path, save folder, state folder
 *   names_rename_check ROOT bios         a line for each system: key, the folder RetroArch gets for its BIOS files
 *   names_rename_check ROOT scan N       N reads of Roms, for the count of calls */
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "folders.h"
#include "gamescard.h"
#include "names_rename.h"
#include "netapps.h"
#include "pp.h"
#include "saves_layout.h"
#include "worker.h"

const char *pp_games_root(void) { return NULL; }
void pp_worker_wake_ui(void) { }
atomic_int pp_diag_flag;

static const char *g_root;
int pp_netapp_read(enum pp_netapp app)
{
	char path[1400], c = 0;
	(void)app;
	snprintf(path, sizeof path, "%s/PaperPlane/sync/enabled", g_root);
	FILE *f = fopen(path, "r");
	if (f) {
		c = (char)getc(f);
		fclose(f);
	}
	return c == '1';
}

/* PP_TEST_SWITCH_ON: the switch goes on between the look and the rename. */
void pp_netapps_card_stop(void)
{
	char path[1400];
	snprintf(path, sizeof path, "%s/PaperPlane/sync/enabled", g_root);
	FILE *f = getenv("PP_TEST_SWITCH_ON") ? fopen(path, "w") : NULL;
	if (!f) return;
	fputs("1\n", f);
	fclose(f);
}

static void list(const char *root, const struct pp_roms *r)
{
	static char path[PP_SOURCES_MAX][PP_FOLDER_PATH];
	for (int i = 0; i < pp_system_count; i++) {
		const struct pp_system *sys = &pp_systems[i];
		const char *dirs[PP_SOURCES_MAX];
		struct pp_listing l;
		const int n = pp_roms_paths(r, root, sys, path, PP_SOURCES_MAX);
		for (int k = 0; k < n; k++) dirs[k] = path[k];
		if (!n || pp_list_dirs(dirs, n, sys->exts, &l, NULL, NULL) != 0) continue;
		for (size_t k = 0; k < l.count; k++) {
			char rom[1400], saves[600], states[600];
			snprintf(rom, sizeof rom, "%s/%s", dirs[l.items[k].src], l.pool + l.items[k].off);
			if (pp_saves_dirs(root, sys, rom, saves, sizeof saves, states, sizeof states) != 0) saves[0] = states[0] = 0;
			printf("%s\t%s\t%s\t%s\n", sys->key, rom, saves, states);
		}
		pp_listing_free(&l);
	}
}

int main(int argc, char **argv)
{
	static struct pp_roms roms;
	struct pp_gc_news news;
	if (argc < 3) return 2;
	const char *root = argv[1], *what = argv[2];
	g_root = root;
	if (getenv("PP_GAMESCARD_DEV")) pp_gc_start(root, &news);
	if (!strcmp(what, "scan")) {
		for (int i = 0; i < atoi(argv[3]); i++) pp_roms_read(root, NULL, &roms);
		return 0;
	}
	if (!strcmp(what, "bios")) {
		for (int i = 0; i < pp_system_count; i++) {
			char dir[1400];
			if (!pp_systems[i].core) continue;
			pp_bios_dir(root, &pp_systems[i], dir, sizeof dir);
			printf("%s\t%s\n", pp_systems[i].key, dir);
		}
		return 0;
	}
	pp_roms_read(root, NULL, &roms);
	const int due = !strcmp(what, "list") ? 0 : pp_rename_due(root, &roms);
	if (!strcmp(what, "due")) printf("%d\n", due);
	else if (!strcmp(what, "list")) list(root, &roms);
	else if (due) pp_rename_run(root);
	return 0;
}
