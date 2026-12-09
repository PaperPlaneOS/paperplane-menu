/* PaperPlane menu: standalone PPSSPP (psp_sa.h). GPL-2.0-only, see LICENSE. */
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "hdmi.h"
#include "input.h"
#include "pp.h"
#include "psp_sa.h"

static int g_available = -1;

void pp_psp_sa_program(char *out, size_t len)
{
	snprintf(out, len, "%s/PPSSPPSDL", pp_env("PP_PSP_DIR", PP_PSP_SA_DIR));
}

int pp_psp_sa_is_program(const char *path)
{
	char p[600];
	pp_psp_sa_program(p, sizeof p);
	return path && !strcmp(path, p);
}

int pp_psp_sa_exit_state(const char *games, const char *rom, char *out, size_t len)
{
	const char *name = strrchr(rom, '/');
	name = name ? name + 1 : rom;
	const char *dot = strrchr(name, '.');
	int stem = dot && dot > name ? (int)(dot - name) : (int)strlen(name);
	int n = snprintf(out, len, "%s/Saves/PSP/PPSSPP_STATE/%.*s.auto.ppst", games, stem, name);
	return n > 0 && (size_t)n < len && access(out, F_OK) == 0 ? 0 : -1;
}

int pp_psp_sa_right_stick(void)
{
	struct pp_input_stick st[2];
	pp_input_sticks(st);
	return st[1].present;
}

int pp_psp_sa_available(void)
{
	if (g_available < 0) {
		char path[600];
		struct stat st;
		pp_psp_sa_program(path, sizeof path);
		g_available = stat(path, &st) == 0 && S_ISREG(st.st_mode) && (st.st_mode & S_IXUSR);
	}
	return g_available;
}

/* The variables pp_psp_sa_spawn sets from its output (psp_sa.h), left out of the game's environment first. */
static const char *const g_output_vars[] = { "SDL_KMSDRM_ROTATION=", "SDL_VIDEO_DISPLAY_PRIORITY=",
                                             "SDL_AUDIO_ALSA_DEFAULT_PLAYBACK_DEVICE=" };

static int output_var(const char *e)
{
	for (size_t i = 0; i < sizeof g_output_vars / sizeof g_output_vars[0]; i++)
		if (!strncmp(e, g_output_vars[i], strlen(g_output_vars[i]))) return 1;
	return 0;
}

pid_t pp_psp_sa_spawn(const char *rom, char **env, const struct pp_psp_sa_output *out)
{
	static char *const sh = "/bin/sh";
	const char *launcher = pp_env("PP_PSP_LAUNCHER", PP_PSP_SA_LAUNCHER);
	size_t n = 0;
	while (env[n]) n++;
	char **own = calloc(n + 4, sizeof *own);
	if (!own) return -1;
	size_t k = 0;
	for (size_t i = 0; i < n; i++) {
		if (!strncmp(env[i], "MALLOC_ARENA_MAX=", 17) || output_var(env[i])) continue;
		own[k++] = env[i];
	}
	if (out && out->turn) own[k++] = (char *)out->turn;
	if (out && out->tv) own[k++] = (char *)"SDL_VIDEO_DISPLAY_PRIORITY=" PP_HDMI_CONNECTOR;
	if (out && out->sound_tv) own[k++] = (char *)"SDL_AUDIO_ALSA_DEFAULT_PLAYBACK_DEVICE=pp_hdmi";
	own[k] = NULL;
	pid_t pid = fork();
	if (pid == 0) {
		/* The child of a process with threads: only async-signal-safe calls until execve. */
		setpgid(0, 0);
		struct sigaction dfl;
		memset(&dfl, 0, sizeof dfl);
		dfl.sa_handler = SIG_DFL;
		sigaction(SIGPIPE, &dfl, NULL); /* the menu ignores it */
		int null_fd = open("/dev/null", O_RDONLY);
		if (null_fd >= 0) dup2(null_fd, 0);
		char *argv[] = { sh, (char *)launcher, (char *)rom, NULL };
		execve(sh, argv, own);
		_exit(127);
	}
	if (pid > 0) setpgid(pid, pid); /* set on both sides: the group exists before the menu signals it */
	free(own);
	return pid;
}
