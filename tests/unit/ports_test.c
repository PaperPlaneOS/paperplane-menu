/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Unit tests: ports. */
#include "ports.h"
#include "unit.h"

/* A real child's end, as waitpid gives it: exit code, or a signal (sig > 0). */
static int child_status(int code, int sig)
{
	pid_t pid = fork();
	if (pid == 0) {
		if (sig > 0) {
			signal(sig, SIG_DFL);
			raise(sig);
		}
		_exit(code);
	}
	int st = -1;
	if (pid < 0 || waitpid(pid, &st, 0) != pid) return -1;
	return st;
}

/* A port's end (ports.h pp_ports_exit_failed): a quit by SIGTERM, SIGKILL or SIGINT is no error (Yatka: gptokeyb's
 * pkill -f reached bash, status 143), nor by SIGPIPE (the same pkill reached the script's tee: Neverball, status
 * 141), nor any exit code of the script's but bash's own 126 and 127; a crash is; nothing the menu asked to stop is. */
/* PortMaster's size from a process's environment (ports.h pp_ports_env_size): NUL-separated, either order, the last
 * entry without its NUL, a name that only starts the same is not it; either missing or not a size: none. */
void test_ports_env_size(void)
{
	static const char env[] = "HOME=/x\0DISPLAY_WIDTHX=9\0DISPLAY_HEIGHT=480\0PATH=/bin\0DISPLAY_WIDTH=720";
	int w, h;
	CHECK(pp_ports_env_size(env, sizeof env - 1, &w, &h) && w == 720 && h == 480);
	CHECK(!pp_ports_env_size(env, 30, &w, &h) && w == -1 && h == -1); /* cut before DISPLAY_HEIGHT's value is whole */
	static const char half[] = "DISPLAY_WIDTH=720\0DISPLAY_HEIGHT=";
	CHECK(!pp_ports_env_size(half, sizeof half - 1, &w, &h) && w == 720 && h == -1);
	CHECK(!pp_ports_env_size("", 0, &w, &h));
}

void test_ports_exit(void)
{
	int term = child_status(0, SIGTERM), kill9 = child_status(0, SIGKILL), intr = child_status(0, SIGINT);
	int segv = child_status(0, SIGSEGV), abrt = child_status(0, SIGABRT), hup = child_status(0, SIGHUP);
	int pipe_ = child_status(0, SIGPIPE);
	CHECK(WIFSIGNALED(term) && WTERMSIG(term) == SIGTERM);
	CHECK(!pp_ports_exit_failed(term, 0));
	CHECK(!pp_ports_exit_failed(kill9, 0));
	CHECK(!pp_ports_exit_failed(intr, 0));
	CHECK(WIFSIGNALED(pipe_) && WTERMSIG(pipe_) == SIGPIPE);
	CHECK(!pp_ports_exit_failed(pipe_, 0));
	CHECK(pp_ports_exit_failed(segv, 0));
	CHECK(pp_ports_exit_failed(abrt, 0));
	CHECK(pp_ports_exit_failed(hup, 0));
	CHECK(!pp_ports_exit_failed(segv, 1)); /* the menu asked it to stop */
	static const int fine[] = { 0, 1, 2, 3, 125, 128, 130, 137, 139, 143, 255 };
	for (size_t i = 0; i < sizeof fine / sizeof fine[0]; i++) CHECK(!pp_ports_exit_failed(child_status(fine[i], 0), 0));
	CHECK(pp_ports_exit_failed(child_status(126, 0), 0));
	CHECK(pp_ports_exit_failed(child_status(127, 0), 0));
	CHECK(!pp_ports_exit_failed(child_status(127, 0), 1));
}
