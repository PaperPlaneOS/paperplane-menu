/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the selected game's rating, year and synopsis (gameinfo.h). */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/syscall.h>
#endif

#include "folders.h"
#include "gameinfo.h"
#include "pp.h"
#include "ppinfo.h"
#include "testlog.h"
#include "worker.h"

#define GI_SYS PP_FOLDER_NAME /* a folder under Roms */
#define GI_REL 1024

enum { T_NONE, T_LOADING, T_OK, T_MISSING };

static pthread_mutex_t g_m = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_cv = PTHREAD_COND_INITIALIZER;
static int g_started, g_paused;

/* What the UI wants (under g_m). */
static char g_want_sys[GI_SYS], g_want_rel[GI_REL];
static int g_want_has_rel;
static unsigned g_want_gen;

/* The table read (under g_m; its fd the thread's alone). */
static char g_tsys[GI_SYS];
static int g_tstate;          /* T_*: of g_tsys */
static int g_stale;           /* pp_gi_forget: the stamp is looked at again */
static struct ppi_table g_tab;
static int g_fd = -1;

/* The wanted game (under g_m): its record in g_tab (-1 none), its synopsis once read for g_text_gen. */
static int g_rec = -1;
static unsigned g_text_gen;   /* the want the text answers; g_want_gen when it is in (or there is none) */
static char *g_text;
static size_t g_text_len;
static int g_arrived;         /* PP_GI_* since the last pp_gi_take */

/* The UI thread's copy of the wanted game's text (pp_gi_get). */
static char *g_ui_text;

/* The UI's wake-up: a pipe of this module's own, so that an arrival is not taken for news needing a full redraw. */
static int g_pipe[2] = { -1, -1 };

static void wake(int what)
{
	g_arrived |= what;
	char b = 1;
	if (g_pipe[1] >= 0 && write(g_pipe[1], &b, 1) < 0) { /* full: the UI is awake anyway */ }
}

/* ---- the thread ---- */

static void block_signals(void)
{
	sigset_t set; /* the main thread takes the signals */
	sigfillset(&set);
	int sync_sigs[] = { SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT };
	for (size_t i = 0; i < sizeof sync_sigs / sizeof sync_sigs[0]; i++) sigdelset(&set, sync_sigs[i]);
	pthread_sigmask(SIG_BLOCK, &set, NULL);
}

/* Under g_m: until no game runs. */
static void wait_unpaused(void)
{
	while (g_paused) pthread_cond_wait(&g_cv, &g_m);
}

struct build { char src[700], dst[700]; int rc; };

/* The index made from the gamelist, on a thread of its own at nice 19 and the idle I/O class (as the resume screen's
 * reader, worker.c), so that the menu and the card's other reads go first. */
static void *build_main(void *arg)
{
	struct build *b = arg;
	block_signals();
#if defined(__linux__) && !defined(PP_HOST)
	setpriority(PRIO_PROCESS, (id_t)syscall(SYS_gettid), 19);
	syscall(SYS_ioprio_set, 1, 0, 3 << 13); /* IOPRIO_WHO_PROCESS, this thread, IOPRIO_CLASS_IDLE (readahead.c) */
#endif
	b->rc = ppi_build(b->src, b->dst);
	return NULL;
}

/* The index of path read: its table into t (0), or -1 (missing, refused). The fd stays open in *fd for the texts. */
static int read_table(const char *path, struct ppi_table *t, int *fd)
{
	*fd = open(path, O_RDONLY | O_CLOEXEC);
	if (*fd < 0) return -1;
	struct stat st;
	uint8_t head[PPI_HEAD];
	size_t need;
	uint8_t *b = NULL;
	int ok = fstat(*fd, &st) == 0 && pread(*fd, head, sizeof head, 0) == (ssize_t)sizeof head && (need = ppi_table_len(head)) &&
	         (uint64_t)st.st_size >= need && (b = malloc(need)) != NULL && pread(*fd, b, need, 0) == (ssize_t)need &&
	         ppi_parse(b, need, (uint64_t)st.st_size, t) == 0;
	free(b);
	if (!ok) {
		close(*fd);
		*fd = -1;
		return -1;
	}
	return 0;
}

static int same_stamp(const struct ppi_stamp *a, const struct ppi_stamp *b)
{
	return a->size == b->size && a->sec == b->sec && a->nsec == b->nsec;
}

/* The folder's table, made again first when it is not current: T_OK with *t and *fd, or T_MISSING. Without g_m. */
static int load(const char *folder, struct ppi_table *t, int *fd)
{
	static char failed_sys[GI_SYS]; /* a gamelist the index could not be made from, by its stamp: not tried again */
	static struct ppi_stamp failed;
	const uint64_t t0 = pp_now_ms();
	char src[700], dst[700];
	snprintf(src, sizeof src, "%s/Roms/%s/gamelist.xml", pp_games_root(), folder);
	const struct pp_system *of = pp_folder_system(folder, strlen(folder));
	const char *sys = of ? pp_folder_id(of, folder) : folder;
	ppi_path(pp_games_root(), sys, dst, sizeof dst);
	struct ppi_stamp st;
	if (ppi_stamp_of(src, &st)) {
		pp_log_event("game_info", "system=%s state=none", sys);
		return T_MISSING;
	}
	if (read_table(dst, t, fd) == 0) {
		if (same_stamp(&t->stamp, &st)) {
			pp_log_event("game_info", "system=%s state=read games=%u ms=%llu", sys, t->n, (unsigned long long)(pp_now_ms() - t0));
			return T_OK;
		}
		ppi_table_free(t);
		close(*fd);
		*fd = -1;
	}
	if (!strcmp(failed_sys, sys) && same_stamp(&failed, &st)) return T_MISSING;
	pthread_mutex_lock(&g_m);
	wait_unpaused();
	pthread_mutex_unlock(&g_m);
	struct build b;
	snprintf(b.src, sizeof b.src, "%s", src);
	snprintf(b.dst, sizeof b.dst, "%s", dst);
	b.rc = -1;
	pthread_t th;
	if (pthread_create(&th, NULL, build_main, &b) == 0) pthread_join(th, NULL);
	const uint64_t built = pp_now_ms();
	if (b.rc == 0 && read_table(dst, t, fd) == 0) {
		pp_log_event("game_info", "system=%s state=built games=%u build_ms=%llu ms=%llu", sys, t->n,
		             (unsigned long long)(built - t0), (unsigned long long)(pp_now_ms() - t0));
		return T_OK;
	}
	snprintf(failed_sys, sizeof failed_sys, "%s", sys);
	failed = st;
	pp_log_event("game_info", "system=%s state=failed rc=%d", sys, b.rc);
	return T_MISSING;
}

/* Under g_m: the wanted game's record in the table, its rating known; its text asked for when it has one. */
static void find_wanted(void)
{
	g_rec = -1;
	free(g_text);
	g_text = NULL;
	g_text_len = 0;
	g_text_gen = g_want_gen; /* none to read, unless the record has one */
	if (g_tstate != T_OK || strcmp(g_tsys, g_want_sys) || !g_want_has_rel) return;
	g_rec = ppi_find(&g_tab, g_want_rel, strlen(g_want_rel));
	if (g_rec >= 0 && g_tab.rec[g_rec].text_len) g_text_gen = g_want_gen - 1; /* to read */
}

static int need_table(void)
{
	return g_want_sys[0] && (strcmp(g_tsys, g_want_sys) || g_tstate == T_NONE || g_stale);
}

static int need_text(void)
{
	return g_tstate == T_OK && !strcmp(g_tsys, g_want_sys) && g_text_gen != g_want_gen && g_rec >= 0;
}

static void *info_main(void *arg)
{
	(void)arg;
	block_signals();
	pthread_mutex_lock(&g_m);
	for (;;) {
		while (g_paused || (!need_table() && !need_text())) pthread_cond_wait(&g_cv, &g_m);
		if (need_table()) {
			char sys[GI_SYS];
			snprintf(sys, sizeof sys, "%s", g_want_sys);
			/* Another system's list: its table goes now. The same system's, looked at again (pp_gi_forget): the
			 * table on show stays until the new one is in. */
			if (strcmp(g_tsys, sys) || g_tstate != T_OK) {
				ppi_table_free(&g_tab);
				if (g_fd >= 0) close(g_fd);
				g_fd = -1;
				snprintf(g_tsys, sizeof g_tsys, "%s", sys);
				g_tstate = T_LOADING;
				find_wanted();
			}
			g_stale = 0;
			pthread_mutex_unlock(&g_m);
			struct ppi_table t;
			int fd = -1;
			memset(&t, 0, sizeof t);
			int state = load(sys, &t, &fd);
			pthread_mutex_lock(&g_m);
			ppi_table_free(&g_tab);
			if (g_fd >= 0) close(g_fd);
			snprintf(g_tsys, sizeof g_tsys, "%s", sys);
			g_tab = t;
			g_fd = fd;
			g_tstate = state;
			find_wanted();
			wake(PP_GI_TABLE);
			continue;
		}
		/* The wanted game's synopsis: the latest want's only. */
		const unsigned gen = g_want_gen;
		const struct ppi_rec r = g_tab.rec[g_rec];
		const int fd = g_fd;
		pthread_mutex_unlock(&g_m);
		const uint64_t t0 = pp_now_ms();
		char *text = malloc((size_t)r.text_len + 1);
		ssize_t got = -1;
		if (text) {
			do got = pread(fd, text, r.text_len, (off_t)r.text_off);
			while (got < 0 && errno == EINTR);
		}
		if (got != (ssize_t)r.text_len) {
			free(text);
			text = NULL;
		} else {
			text[r.text_len] = 0;
		}
		if (pp_testlog) pp_log_event("synopsis_read", "bytes=%u ok=%d ms=%llu", r.text_len, text != NULL,
		                             (unsigned long long)(pp_now_ms() - t0));
		pthread_mutex_lock(&g_m);
		if (gen != g_want_gen || fd != g_fd) { /* the selection moved on meanwhile */
			free(text);
			continue;
		}
		free(g_text);
		g_text = text;
		g_text_len = text ? r.text_len : 0;
		g_text_gen = gen;
		wake(PP_GI_TEXT);
	}
	return NULL;
}

/* ---- the UI thread ---- */

static void start(void)
{
	if (g_started) return;
	g_started = 1;
	if (pipe(g_pipe) == 0) {
		for (int i = 0; i < 2; i++) {
			fcntl(g_pipe[i], F_SETFD, FD_CLOEXEC);
			fcntl(g_pipe[i], F_SETFL, O_NONBLOCK);
		}
	} else {
		g_pipe[0] = g_pipe[1] = -1;
	}
	pthread_t t;
	pthread_attr_t a;
	pthread_attr_init(&a);
	pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
	if (pthread_create(&t, &a, info_main, NULL) != 0) g_started = -1;
	pthread_attr_destroy(&a);
}

void pp_gi_want(const struct pp_system *system, const char *folder, const char *rel)
{
	const char *sys = system ? folder : "";
	const int has_rel = rel != NULL;
	if (!rel) rel = "";
	if (!sys[0] && !g_started) return; /* nothing until the first list with an art area */
	pthread_mutex_lock(&g_m);
	if (!strcmp(sys, g_want_sys) && has_rel == g_want_has_rel && !strcmp(rel, g_want_rel)) {
		pthread_mutex_unlock(&g_m);
		return;
	}
	snprintf(g_want_sys, sizeof g_want_sys, "%s", sys);
	snprintf(g_want_rel, sizeof g_want_rel, "%s", rel);
	g_want_has_rel = has_rel;
	g_want_gen++;
	g_arrived = 0;
	find_wanted();
	pthread_cond_signal(&g_cv);
	pthread_mutex_unlock(&g_m);
	if (sys[0]) start();
}

int pp_gi_get(int *rating, int *year, const char **text, size_t *len, int *text_wait)
{
	static unsigned ui_gen; /* the text g_ui_text is a copy of */
	*rating = -1;
	*year = 0;
	*text = NULL;
	*len = 0;
	*text_wait = 0;
	pthread_mutex_lock(&g_m);
	int r;
	if (!g_want_sys[0] || strcmp(g_tsys, g_want_sys) || g_tstate == T_LOADING || g_tstate == T_NONE) {
		r = g_want_sys[0] && g_started > 0 ? PP_GI_WAIT : PP_GI_NONE;
	} else if (g_tstate != T_OK || g_rec < 0) {
		r = PP_GI_NONE;
	} else {
		r = PP_GI_OK;
		const struct ppi_rec *e = &g_tab.rec[g_rec];
		*rating = e->rating == PPI_NO_RATING ? -1 : e->rating;
		*year = e->year;
		*text_wait = g_text_gen != g_want_gen;
		if (!*text_wait && g_text) {
			if (!g_ui_text || ui_gen != g_text_gen) {
				free(g_ui_text);
				g_ui_text = malloc(g_text_len + 1);
				if (g_ui_text) memcpy(g_ui_text, g_text, g_text_len + 1);
				ui_gen = g_text_gen;
			}
			if (g_ui_text) {
				*text = g_ui_text;
				*len = g_text_len;
			}
		}
	}
	pthread_mutex_unlock(&g_m);
	return r;
}

int pp_gi_fd(void) { return g_started > 0 ? g_pipe[0] : -1; }

int pp_gi_take(void)
{
	if (g_started <= 0) return 0;
	char b[16];
	while (g_pipe[0] >= 0 && read(g_pipe[0], b, sizeof b) > 0) {
	}
	pthread_mutex_lock(&g_m);
	int a = g_arrived;
	g_arrived = 0;
	pthread_mutex_unlock(&g_m);
	return a;
}

void pp_gi_forget(void)
{
	pthread_mutex_lock(&g_m);
	g_stale = 1;
	pthread_cond_signal(&g_cv);
	pthread_mutex_unlock(&g_m);
}

void pp_gi_pause(int paused)
{
	pthread_mutex_lock(&g_m);
	g_paused = paused;
	pthread_cond_broadcast(&g_cv);
	pthread_mutex_unlock(&g_m);
}

int pp_gi_settled(void)
{
	pthread_mutex_lock(&g_m);
	int s = !g_want_sys[0] || g_started <= 0 ||
	        (!strcmp(g_tsys, g_want_sys) && g_tstate != T_LOADING && g_tstate != T_NONE && !g_stale && !need_text() && !g_arrived);
	pthread_mutex_unlock(&g_m);
	return s;
}
