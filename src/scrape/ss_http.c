/* SPDX-License-Identifier: GPL-3.0-or-later */
/* pp-scrape: one HTTPS request by the image's curl (ss_http.h). */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/prctl.h>
#endif

#include "ss_http.h"

#define SLOTS 8

static volatile pid_t g_child[SLOTS];
static pthread_mutex_t g_spawn = PTHREAD_MUTEX_INITIALIZER;

void ss_http_kill_all(void)
{
	for (int i = 0; i < SLOTS; i++) {
		pid_t p = g_child[i];
		if (p > 0) kill(p, SIGTERM);
	}
}

/* A config value in double quotes, with curl's escapes. */
static size_t quoted(char *o, size_t cap, const char *key, const char *v)
{
	size_t n = (size_t)snprintf(o, cap, "%s = \"", key);
	for (; *v && n + 4 < cap; v++) {
		if (*v == '"' || *v == '\\') o[n++] = '\\';
		if (*v == '\n' || *v == '\r') continue;
		o[n++] = *v;
	}
	n += (size_t)snprintf(o + n, cap > n ? cap - n : 0, "\"\n");
	return n < cap ? n : cap - 1;
}

static int cloexec_pipe(int p[2])
{
	if (pipe(p)) return -1;
	fcntl(p[0], F_SETFD, FD_CLOEXEC);
	fcntl(p[1], F_SETFD, FD_CLOEXEC);
	return 0;
}

int ss_http_get(const struct ss_http_cfg *c, const char *url, const char *out, long max_time, long long max_size, int json,
                struct ss_http *h)
{
	memset(h, 0, sizeof *h);
	h->curl_rc = -1;
	size_t cap = strlen(url) * 2 + strlen(out) * 2 + 2048;
	char *cfg = malloc(cap);
	if (!cfg) return -1;
	size_t n = 0;
	n += quoted(cfg + n, cap - n, "url", url);
	n += quoted(cfg + n, cap - n, "output", out);
	n += quoted(cfg + n, cap - n, "cacert", c->cacert);
	n += quoted(cfg + n, cap - n, "user-agent", c->agent);
	n += (size_t)snprintf(cfg + n, cap - n,
	                      "silent\nproto = \"=https\"\nproto-redir = \"=https\"\nlocation\nmax-redirs = 3\n"
	                      "connect-timeout = 15\nmax-time = %ld\nspeed-limit = 256\nspeed-time = 60\n%s",
	                      max_time, json ? "compressed\n" : "");
	if (max_size > 0) n += (size_t)snprintf(cfg + n, cap - n, "max-filesize = %lld\n", max_size);
	if (c->speed_kb > 0) n += (size_t)snprintf(cfg + n, cap - n, "limit-rate = \"%lldk\"\n", c->speed_kb);
	n += (size_t)snprintf(cfg + n, cap - n, "write-out = \"%%{http_code} %%{size_download} %%{content_type}|%%header{retry-after}\\n\"\n");
	if (n >= cap - 1) {
		free(cfg);
		return -1;
	}

	char *argv[] = { "curl", "-q", "-K", "-", NULL };
	char *envp[] = { "PATH=/usr/bin:/bin", "LC_ALL=C", "HOME=/nonexistent", NULL };
	int in[2], res[2], slot = -1;
	pthread_mutex_lock(&g_spawn);
	for (int i = 0; i < SLOTS; i++)
		if (g_child[i] == 0) { slot = i; break; }
	if (slot < 0 || cloexec_pipe(in)) {
		pthread_mutex_unlock(&g_spawn);
		free(cfg);
		return -1;
	}
	if (cloexec_pipe(res)) {
		close(in[0]);
		close(in[1]);
		pthread_mutex_unlock(&g_spawn);
		free(cfg);
		return -1;
	}
	pid_t parent = getpid();
	pid_t pid = fork();
	if (pid == 0) {
#ifdef __linux__
		prctl(PR_SET_PDEATHSIG, SIGKILL); /* never outlives pp-scrape */
		if (getppid() != parent) _exit(127);
#else
		(void)parent;
#endif
		int null = open("/dev/null", O_WRONLY);
		sigset_t none;
		sigemptyset(&none);
		sigprocmask(SIG_SETMASK, &none, NULL);
		signal(SIGPIPE, SIG_DFL);
		if (null < 0 || dup2(in[0], 0) < 0 || dup2(res[1], 1) < 0 || dup2(null, 2) < 0) _exit(127);
		execve(c->curl, argv, envp);
		_exit(127);
	}
	if (pid > 0) g_child[slot] = pid;
	pthread_mutex_unlock(&g_spawn);
	close(in[0]);
	close(res[1]);
	if (pid < 0) {
		close(in[1]);
		close(res[0]);
		free(cfg);
		return -1;
	}
	for (size_t done = 0; done < n;) {
		ssize_t w = write(in[1], cfg + done, n - done);
		if (w < 0 && errno == EINTR) continue;
		if (w <= 0) break;
		done += (size_t)w;
	}
	memset(cfg, 0, n); /* the URL holds both passwords */
	free(cfg);
	close(in[1]);
	char line[256];
	size_t got = 0;
	for (;;) {
		ssize_t r = read(res[0], line + got, sizeof line - 1 - got);
		if (r < 0 && errno == EINTR) continue;
		if (r <= 0) break;
		got += (size_t)r;
		if (got >= sizeof line - 1) break;
	}
	line[got] = 0;
	close(res[0]);
	int st = 0;
	while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
	pthread_mutex_lock(&g_spawn);
	g_child[slot] = 0;
	pthread_mutex_unlock(&g_spawn);
	if (!WIFEXITED(st)) return -1;
	h->curl_rc = WEXITSTATUS(st);
	if (h->curl_rc == 127) return -1;
	char type[128] = "", retry[32] = "";
	char *bar = strchr(line, '|');
	if (bar) {
		*bar = 0;
		snprintf(retry, sizeof retry, "%s", bar + 1);
	}
	sscanf(line, "%d %lld %127s", &h->code, &h->bytes, type);
	type[strcspn(type, ";")] = 0;
	for (char *p = type; *p; p++)
		if (*p >= 'A' && *p <= 'Z') *p = (char)(*p + 32);
	snprintf(h->type, sizeof h->type, "%s", type);
	h->retry_after = atoi(retry);
	if (h->retry_after < 0) h->retry_after = 0;
	return 0;
}
