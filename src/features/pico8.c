/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: PICO-8's own program (pico8.h). */
#include <dirent.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "lang.h"
#include "listing.h"
#include "pico8.h"
#include "ports.h"
#include "pp.h"
#include "systems.h"
#include "worker.h"

#define PROGRAM "pico8_64"
#define DATA    "pico8.dat"

static atomic_int g_offered; /* as last looked (pp_pico8_check), as pp_pico8_installed (systems.h) */

static const char *installer(void) { return pp_env("PP_PICO8_INSTALLER", "/frontend/paperplane/pico8-install.py"); }
/* PICO-8's wget (frontend/shared/overlay/frontend/paperplane/pico8-bin) and the curl it runs; its folder is first on
 * PICO-8's PATH alone: the ports' scripts keep an image without wget. */
#define PICO8_BIN "/frontend/paperplane/pico8-bin"
static const char *wget(void) { return pp_env("PP_PICO8_WGET", PICO8_BIN "/wget"); }
static const char *curl(void) { return pp_env("PP_PICO8_CURL", "/usr/bin/curl"); }
static void folder(char *out, size_t len) { snprintf(out, len, "%s/Roms/pico8", pp_games_root()); }

static int installed(void)
{
	static const char *const names[] = { PROGRAM, DATA };
	char dir[600], path[640];
	folder(dir, sizeof dir);
	for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
		snprintf(path, sizeof path, "%s/%s", dir, names[i]);
		if (access(path, F_OK) != 0) return 0;
	}
	return 1;
}

void pp_pico8_check(void)
{
	const int native = installed();
	atomic_store(&pp_pico8_installed, native);
	atomic_store(&g_offered, !native && atomic_load(&pp_startup.card) == CARD_READY && access(installer(), R_OK) == 0 &&
	                         access(pp_ports_python(), X_OK) == 0);
}

int pp_pico8_native(const struct pp_system *sys) { return sys && !strcmp(sys->key, "PICO8") && atomic_load(&pp_pico8_installed); }
int pp_pico8_native_now(const struct pp_system *sys) { return sys && !strcmp(sys->key, "PICO8") && installed(); }
int pp_pico8_offered(void) { return atomic_load(&g_offered); }

int pp_pico8_zips(void)
{
	char dir[600];
	struct dirent *e;
	int found = 0;
	folder(dir, sizeof dir);
	DIR *d = opendir(dir);
	while (d && !found && (e = readdir(d))) {
		const char *dot = strrchr(e->d_name, '.');
		found = dot && dot != e->d_name && e->d_name[0] != '.' && !strcasecmp(dot, ".zip");
	}
	if (d) closedir(d);
	return found;
}

pid_t pp_pico8_install_start(void)
{
	char dir[600];
	folder(dir, sizeof dir);
	return pp_ports_installer_start(installer(), dir, "pico8-install.txt");
}

const char *pp_pico8_install_text(int rc)
{
	switch (rc) {
	case 0: return T("PICO-8 installed");
	case PP_PICO8_NO_ZIP: return T("Install failed (No zip file)");
	case 3: return T("Install failed (Wrong zip file)");
	case 4: return T("Install failed (No space)");
	default: return T("Install failed");
	}
}

int pp_pico8_is_splore(const char *rom)
{
	const char *base = strrchr(rom, '/');
	return !strcasecmp(base ? base + 1 : rom, PP_SPLORE_FILE);
}

pid_t pp_pico8_spawn(const char *rom, char **env)
{
	char dir[600], home[640], shots[600];
	const char *root = pp_games_root();
	folder(dir, sizeof dir);
	snprintf(shots, sizeof shots, "%s/Screenshots", root);
	/* its folders, made where they are missing: PICO-8 makes only what is in its own */
	static const char *const made[] = { "Saves", "Saves/pico8", "Saves/pico8/pico-8", "Screenshots" };
	for (size_t i = 0; i < sizeof made / sizeof made[0]; i++) {
		snprintf(home, sizeof home, "%s/%s", root, made[i]);
		mkdir(home, 0755);
	}
	snprintf(home, sizeof home, "%s/Saves/pico8/pico-8", root);
	const int splore = pp_pico8_is_splore(rom);
	char *argv[] = { (char *)"./" PROGRAM, (char *)"-home", home, (char *)"-root_path", dir, (char *)"-desktop", shots,
	                 (char *)(splore ? "-splore" : "-run"), splore ? NULL : (char *)rom, NULL };
	/* its downloads by curl (pico8.h): both parts or neither, as bash without that wget on its PATH finds none */
	size_t n = 0;
	while (env[n]) n++;
	char **own = calloc(n + 1, sizeof *own);
	const char *sh = own && access(wget(), X_OK) == 0 && access(curl(), X_OK) == 0 && access(pp_ports_bash(), X_OK) == 0
	                 ? pp_ports_bash() : NULL;
	if (sh) {
		for (size_t i = 0; i < n; i++)
			own[i] = strncmp(env[i], "PATH=", 5) ? env[i] : (char *)"PATH=" PICO8_BIN ":/usr/bin:/bin:/usr/sbin:/sbin";
		env = own;
	} else pp_log_event("pico8_wget", "own=0");
	pid_t pid = pp_ports_spawn_program(dir, argv, env, "pico8.txt", sh);
	free(own);
	return pid;
}
