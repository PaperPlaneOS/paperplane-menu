/* SPDX-License-Identifier: GPL-3.0-or-later */
/* What is made of a card in the second slot (src/features/gamescard.h), on folders that stand for GAMES and the card
 * (tests/test_gamescard.py). gamescard_host ROOT WORD...: each word in turn, start, settle, on, off, park, rejoin, slot,
 * list (the games in the lists), bios (the folder RetroArch gets) or "sh COMMAND"; after each but the last three the
 * card's state. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "folders.h"
#include "gamescard.h"
#include "netapps.h"
#include "pp.h"
#include "saves_layout.h"
#include "worker.h"

const char *pp_games_root(void) { return NULL; }
void pp_worker_wake_ui(void) { }
atomic_int pp_diag_flag;
int pp_netapp_read(enum pp_netapp app) { return app < 0; }
void pp_netapps_card_stop(void) { }

static void list(const char *root)
{
	static struct pp_roms roms;
	static char path[PP_SOURCES_MAX][PP_FOLDER_PATH];
	pp_roms_read(root, NULL, &roms);
	for (int i = 0; i < pp_system_count; i++) {
		struct pp_listing l;
		const int n = pp_roms_paths(&roms, root, &pp_systems[i], path, PP_SOURCES_MAX);
		for (int k = 0; k < n; k++) {
			if (pp_list_dir(path[k], pp_systems[i].exts, &l, NULL, NULL) != 0) continue;
			for (size_t g = 0; g < l.count; g++) printf("game %s %s\n", pp_systems[i].key, l.pool + l.items[g].off);
			pp_listing_free(&l);
		}
	}
}

int main(int argc, char **argv)
{
	const char *root = argv[1];
	for (int i = 2; i < argc; i++) {
		const char *w = argv[i];
		struct pp_gc_news n = { 0 };
		struct pp_gc_slot s;
		char dir[1400];
		if (!strncmp(w, "sh ", 3)) {
			fflush(stdout);
			if (system(w + 3) != 0) return 3;
			continue;
		}
		if (!strcmp(w, "list")) { list(root); continue; }
		if (!strcmp(w, "bios")) {
			pp_bios_dir(root, &pp_systems[0], dir, sizeof dir);
			printf("bios %s\n", dir);
			continue;
		}
		if (!strcmp(w, "start")) {
			if (pp_gc_expected(root)) pp_gc_start(root, &n);
			pp_gc_remember(root);
		}
		else if (!strcmp(w, "settle")) pp_gc_settle(root, &n);
		else if (!strcmp(w, "on") || !strcmp(w, "off")) pp_gc_use(root, !strcmp(w, "on"), &n);
		else if (!strcmp(w, "park")) pp_gc_park(root);
		else if (!strcmp(w, "rejoin")) pp_gc_rejoin(root);
		else if (!strcmp(w, "slot")) pp_gc_slot(&s);
		else return 2;
		printf("%s used=%d offered=%d asks=%d change=%d notice=%d\n", w, pp_gc_in_use(), pp_gc_offered(), pp_gc_asks(), n.change, n.notice);
	}
	return 0;
}
