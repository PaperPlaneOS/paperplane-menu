/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the Files screen (files_screen.h). Written for this menu. */
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#include "chrome.h"
#include "condclock.h"
#include "draw.h"
#include "fileops.h"
#include "files_screen.h"
#include "hints.h"
#include "keyboard.h"
#include "lang.h"
#include "layout.h"
#include "listing.h"
#include "settings.h"
#include "systems.h"
#include "theme.h"
#include "tz.h"
#include "ui.h"
#include "ui_colours.h"
#include "worker.h"
#include "device_facts.h"
#include "readahead.h"

/* The layout's (layout.h pp_layout.files): the path line under the title bar, the rows of names
 * (list rows) under a rule, the boxes over them. */
#define LAY       pp_layout
#define TEXT_X    (LAY.margin)
#define CW        (LAY.cw) /* pp_font_body's width */
#define TEXT_COLS ((pp_screen.w - 2 * TEXT_X) / CW)
#define PATH_Y    (LAY.files.path_y)
#define LIST_Y    (LAY.files.list_y)
#define ROW_H     (LAY.row_h)
#define ROWS      (LAY.files.rows) /* 11 at 540 high, 9 at 480: the rows that fit above the footer */
#define TAG_COLS  9  /* "Protected", "1023.9 MB" */
#define TAG_X     (pp_screen.w - TEXT_X - LAY.scroll_room - TAG_COLS * CW)
#define TICK_W    15 /* tick(): its strokes, 15 wide and 11 high from 1 px below its y */
#define TICK_H    11
#define TICK_DY   ((ROW_H - TICK_H) / 2 - 1) /* its strokes centred in a row: 10 below the row's top */
#define MARK_W    22 /* the column for a mark's tick (1 px in), left of the names */
#define NAME_X    (TEXT_X + MARK_W)
#define NAME_COLS ((TAG_X - CW - NAME_X) / CW)
/* The boxes over the list: the question dialog's width (actions, progress, Delete), Info its own. */
#define PANEL_X   (LAY.dialog.x)
#define PANEL_W   (LAY.dialog.w)
#define PANEL_COLS ((PANEL_W - 2 * TEXT_X) / CW) /* body text between the box's margins: 40 */
#define PANEL_TITLE_COLS ((PANEL_W - 2 * TEXT_X) / pp_font_title.w) /* 30 */
#define REL       PP_FO_REL_MAX

#define NAMEBUF   (PP_FO_NAME_MAX + 32)

enum job { JOB_NONE, JOB_LIST, JOB_MKDIR, JOB_RENAME, JOB_MOVE, JOB_COPY, JOB_DELETE, JOB_BATCH, JOB_INFO };
static const char *const g_job_name[] = { "none", "list", "mkdir", "rename", "move", "copy", "delete", "batch", "info" };
enum mode { M_BROWSE, M_ACTIONS, M_CONFIRM, M_KB, M_INFO };
/* Copy, Move and Delete act on the marked items when there are any, else on the selected one;
 * Rename and Info on the selected one. */
enum act { A_COPY, A_MOVE, A_RENAME, A_DELETE, A_INFO, A_NEWDIR, A_PASTE, A_MARK_ALL, A_UNMARK, A_COUNT };
static const char *const g_act_label[A_COUNT] = { N_("Copy"), N_("Move"), N_("Rename"), N_("Delete"), N_("Info"),
                                                  N_("New folder"), N_("Paste here"), N_("Select all"), N_("Deselect all") };

/* ---- the thread: everything that touches the card ---- */

static pthread_mutex_t g_m = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_cv = PTHREAD_COND_INITIALIZER;
static pthread_cond_t g_done_cv = PTHREAD_COND_INITIALIZER;
static atomic_int g_cancel, g_quitting;
static struct pp_fo_progress g_prog;
static struct pp_fo_tally g_tally; /* Info: a folder counted, live */

/* Under g_m. The UI posts a job, the thread takes it, runs it, reads the folder shown again and
 * the free space, and leaves the results. */
static struct {
	int started;
	int job, running, cleanup;
	char a[REL], b[REL], name[NAMEBUF], dir[REL];
	int done, err, list_err, have_space, touched;
	char made[NAMEBUF];
	struct pp_fo_list list;
	uint64_t avail;
	struct pp_roms roms; /* after a change the lists show */
	int op;                  /* a batch: enum pp_fo_op, its names (the thread frees them) */
	char *names;
	size_t count;
	struct pp_fo_report report;
	int info_ready, info_err; /* Info: the item itself, before its folder is counted */
	struct pp_fo_info info;
} J;

/* The game lists show something of the item name in dir (NULL: of dir itself): it is under Roms, or it has to do with the
 * media tree (listing.h). */
static int listed(const char *dir, const char *name)
{
	char rel[REL], path[REL + 600];
	const int n = snprintf(rel, sizeof rel, "%s%s%s", dir, *dir && name ? "/" : "", name ? name : "");
	if (n < 0 || (size_t)n >= sizeof rel) return 0;
	snprintf(path, sizeof path, "%s/%s", pp_games_root(), rel);
	return pp_fo_within(rel, "Roms") || pp_media_tree_has(pp_games_top(), NULL, 0, path);
}

/* A batch's items in dir: any of them. */
static int any_listed(const char *dir, const char *names, size_t count)
{
	for (size_t i = 0; i < count; i++, names += strlen(names) + 1)
		if (listed(dir, names)) return 1;
	return 0;
}

/* Info: the item at once, then a folder counted as it goes. The folder shown is not read again. */
static int run_info(const struct pp_fo_ctx *c, const char *rel)
{
	struct pp_fo_info in;
	int err = pp_fo_info(c, rel, &in), stat_err = err;
	pthread_mutex_lock(&g_m);
	J.info = in;
	J.info_err = err;
	J.info_ready = 1;
	pthread_mutex_unlock(&g_m);
	pp_worker_wake_ui();
	uint64_t t0 = pp_now_ms();
	if (err == FO_OK && in.kind == FO_KIND_DIR) err = pp_fo_tally(c, rel, &g_tally);
	pp_log_event("files_info", "path=%s kind=%s bytes=%llu files=%u dirs=%u ms=%llu result=%s", rel,
	             stat_err != FO_OK ? "?" : in.kind == FO_KIND_DIR ? "folder" : in.kind == FO_KIND_FILE ? "file" : "other",
	             in.kind == FO_KIND_DIR ? (unsigned long long)atomic_load(&g_tally.bytes) : in.size,
	             atomic_load(&g_tally.files), atomic_load(&g_tally.dirs), (unsigned long long)(pp_now_ms() - t0),
	             pp_fo_errname(err));
	return err;
}

static void *thread_main(void *arg)
{
	(void)arg;
	static char a[REL], b[REL], name[NAMEBUF], dir[REL], made[NAMEBUF];
	const char *root = pp_games_root();
	struct pp_fo_ctx c = { root, &g_cancel, &g_prog };
	struct pp_fo_ctx plain = { root, &g_quitting, NULL };
	struct pp_fo_report report;
	pthread_mutex_lock(&g_m);
	for (;;) {
		while (J.job == JOB_NONE) pthread_cond_wait(&g_cv, &g_m);
		int job = J.job, cleanup = J.cleanup, op = J.op;
		char *names = J.names;
		size_t count = J.count;
		J.job = JOB_NONE;
		J.cleanup = 0;
		J.names = NULL;
		memcpy(a, J.a, sizeof a);
		memcpy(b, J.b, sizeof b);
		memcpy(name, J.name, sizeof name);
		memcpy(dir, J.dir, sizeof dir);
		pthread_mutex_unlock(&g_m);
		if (pp_cap.readahead) pp_readahead_files(1); /* the card is the menu's now: the read-ahead waits (readahead.h) */

		if (cleanup) pp_fo_cleanup(root);
		int err = FO_OK;
		made[0] = 0;
		memset(&report, 0, sizeof report);
		if (job == JOB_INFO) {
			free(names);
			err = run_info(&c, a);
			pthread_mutex_lock(&g_m);
			J.err = err;
			J.done = 1;
			J.running = 0;
			pthread_cond_broadcast(&g_done_cv);
			pthread_mutex_unlock(&g_m);
			if (pp_cap.readahead) pp_readahead_files(0);
			pp_worker_wake_ui();
			pthread_mutex_lock(&g_m);
			continue;
		}
		switch (job) {
		case JOB_MKDIR: err = pp_fo_mkdir(&c, a, name); break;
		case JOB_RENAME: err = pp_fo_rename(&c, a, name); break;
		case JOB_MOVE: err = pp_fo_move(&c, a, b); break;
		case JOB_COPY: err = pp_fo_copy(&c, a, b, made, sizeof made); break;
		case JOB_DELETE: err = pp_fo_delete(&c, a); break;
		case JOB_BATCH: {
			struct pp_fo_batch bt = { op, a, names ? names : "", names ? count : 0, b };
			err = pp_fo_batch_run(&c, &bt, &report);
			break;
		}
		default: break;
		}
		/* A failed or cancelled delete may have removed some of it: the lists are read again
		 * for any job that may have changed something they show. Not when the menu is ending. */
		int quitting = atomic_load(&g_quitting);
		int touched = job != JOB_LIST && err != FO_PROTECTED && err != FO_BAD_PATH && err != FO_OTHER_CARD && err != FO_BAD_NAME &&
		              (listed(a, NULL) || ((job == JOB_MOVE || job == JOB_COPY) && listed(b, pp_fo_base(a))));
		if (job == JOB_RENAME || job == JOB_MKDIR) {
			char in[REL];
			if (job == JOB_RENAME) pp_fo_parent(a, in, sizeof in);
			touched |= err == FO_OK && listed(job == JOB_RENAME ? in : a, name);
		}
		if (job == JOB_BATCH)
			touched = (report.done > 0 || report.stop == FO_CANCELLED || report.stop == FO_IO) &&
			          (any_listed(a, names ? names : "", names ? count : 0) ||
			           (op != FO_OP_DELETE && any_listed(b, names ? names : "", names ? count : 0)));
		free(names);
		static struct pp_roms roms;
		if (touched && !quitting) pp_roms_read(root, NULL, &roms);
		struct pp_fo_list l = { NULL, 0, NULL };
		int lerr = quitting ? FO_CANCELLED : pp_fo_list(&plain, dir, &l);
		uint64_t avail = 0, total = 0;
		int hs = !quitting && pp_fo_space(root, dir, &avail, &total) == 0;

		pthread_mutex_lock(&g_m);
		pp_fo_list_free(&J.list);
		J.list = l;
		J.list_err = lerr;
		J.err = err;
		memcpy(J.made, made, sizeof J.made);
		J.avail = avail;
		J.have_space = hs;
		J.touched = touched && !quitting;
		if (touched && !quitting) J.roms = roms;
		J.report = report;
		J.done = 1;
		J.running = 0;
		pthread_cond_broadcast(&g_done_cv);
		pthread_mutex_unlock(&g_m);
		if (pp_cap.readahead) pp_readahead_files(0);
		pp_worker_wake_ui();
		pthread_mutex_lock(&g_m);
	}
	return NULL;
}

static int start_thread(void)
{
	if (J.started) return 0;
	pthread_t t;
	pthread_attr_t at;
	pp_cond_init_clock(&g_done_cv);
	pthread_attr_init(&at);
	pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
	pthread_attr_setstacksize(&at, 256 * 1024);
	int rc = pthread_create(&t, &at, thread_main, NULL);
	pthread_attr_destroy(&at);
	if (rc != 0) return -1;
	J.started = 1;
	return 0;
}

/* ---- the screen: UI thread only ---- */

/* Names of items in one folder, each ending in a NUL, one after another. */
struct names {
	char *p;
	size_t len, count;
};

static void names_free(struct names *n)
{
	free(n->p);
	memset(n, 0, sizeof *n);
}

static int names_add(struct names *n, const char *name)
{
	size_t k = strlen(name) + 1;
	char *g = realloc(n->p, n->len + k);
	if (!g) return -1;
	memcpy(g + n->len, name, k);
	n->p = g;
	n->len += k;
	n->count++;
	return 0;
}

static int names_dup(const struct names *from, struct names *to)
{
	memset(to, 0, sizeof *to);
	if (!from->len) return 0;
	if (!(to->p = malloc(from->len))) return -1;
	memcpy(to->p, from->p, from->len);
	to->len = from->len;
	to->count = from->count;
	return 0;
}

/* The i-th name. */
static const char *names_at(const struct names *n, size_t i)
{
	const char *p = n->p ? n->p : "";
	for (size_t k = 0; k < i && k < n->count; k++) p += strlen(p) + 1;
	return p;
}

static struct {
	int open;
	const struct pp_settings *set; /* the time zone and clock, for dates */
	char cwd[REL];
	struct pp_fo_list list;
	int have_list, list_err;
	int sel, top;
	unsigned char *mark;      /* one a row, while anything is marked; the list's own order */
	int nmarks;
	char want_sel[NAMEBUF];   /* select this name when the list comes */
	int busy, job, cancel_asked, op;
	char job_a[REL], job_b[REL], job_name[NAMEBUF];
	struct names job_names;   /* a batch's items, for the progress */
	uint64_t next_draw;
	uint64_t avail;
	int have_space;
	int mode, act_sel;
	int clip;                 /* 0, or A_COPY or A_MOVE + 1 */
	char clip_rel[REL];       /* one item */
	char clip_dir[REL];       /* or several, all in clip_dir */
	struct names clip_names;
	struct pp_kb kb;
	int kb_act;
	char target[REL];         /* what rename, delete and Info act on */
	int target_dir;
	struct names del;         /* a delete of several, waiting for A */
	unsigned del_kept;        /* protected items left out of it */
	int info_ready, info_err, info_done, info_count_err;
	struct pp_fo_info info;
} s;

static size_t count(void) { return s.have_list ? s.list.count : 0; }
static const char *item_name(size_t i) { return s.list.pool + s.list.e[i].off; }

static void marks_clear(void)
{
	free(s.mark);
	s.mark = NULL;
	s.nmarks = 0;
}

static int join(const char *dir, const char *name, char *out, size_t len)
{
	int n = *dir ? snprintf(out, len, "%s/%s", dir, name) : snprintf(out, len, "%s", name);
	return n > 0 && (size_t)n < len && pp_fo_rel_ok(out) ? 0 : -1;
}

/* The selected item's path, or -1 when there is none. */
static int selected_rel(char *out, size_t len)
{
	if (!count() || s.sel < 0 || (size_t)s.sel >= count()) return -1;
	return join(s.cwd, item_name((size_t)s.sel), out, len);
}

static void clamp(void)
{
	int n = (int)count();
	if (n <= 0) { s.sel = s.top = 0; return; }
	if (s.sel < 0) s.sel = 0;
	if (s.sel >= n) s.sel = n - 1;
	if (s.sel < s.top) s.top = s.sel;
	if (s.sel >= s.top + ROWS) s.top = s.sel - ROWS + 1;
	if (s.top > n - ROWS) s.top = n - ROWS;
	if (s.top < 0) s.top = 0;
}

static void post(int job, const char *a, const char *b, const char *name, int cleanup)
{
	if (job != JOB_BATCH) names_free(&s.job_names);
	pthread_mutex_lock(&g_m);
	snprintf(J.a, sizeof J.a, "%s", a ? a : "");
	snprintf(J.b, sizeof J.b, "%s", b ? b : "");
	snprintf(J.name, sizeof J.name, "%s", name ? name : "");
	snprintf(J.dir, sizeof J.dir, "%s", s.cwd);
	J.job = job;
	J.cleanup = cleanup;
	J.running = 1;
	J.done = 0;
	atomic_store(&g_cancel, 0);
	atomic_store(&g_prog.bytes_done, 0);
	atomic_store(&g_prog.bytes_total, 0);
	atomic_store(&g_prog.items_done, 0);
	atomic_store(&g_prog.items_total, 0);
	atomic_store(&g_prog.batch_at, 0);
	atomic_store(&g_prog.batch_count, 0);
	atomic_store(&g_tally.bytes, 0);
	atomic_store(&g_tally.files, 0);
	atomic_store(&g_tally.dirs, 0);
	atomic_store(&g_tally.other, 0);
	J.info_ready = 0;
	pthread_cond_signal(&g_cv);
	pthread_mutex_unlock(&g_m);
	s.busy = 1;
	s.job = job;
	s.cancel_asked = 0;
	snprintf(s.job_a, sizeof s.job_a, "%s", a ? a : "");
	snprintf(s.job_b, sizeof s.job_b, "%s", b ? b : "");
	snprintf(s.job_name, sizeof s.job_name, "%s", name ? name : (a ? pp_fo_base(a) : ""));
	s.next_draw = 0;
}

/* Several items of dir at once (names: taken over, freed by the thread). to: copy and move. */
static void post_batch(int op, const char *dir, struct names *names, const char *to)
{
	names_free(&s.job_names);
	if (names_dup(names, &s.job_names) < 0) memset(&s.job_names, 0, sizeof s.job_names);
	pthread_mutex_lock(&g_m);
	free(J.names);
	J.op = op;
	J.names = names->p;
	J.count = names->count;
	pthread_mutex_unlock(&g_m);
	memset(names, 0, sizeof *names);
	s.op = op;
	post(JOB_BATCH, dir, to, "", 0); /* the progress's title says how many: draw_progress */
}

/* A new folder shown: the old list goes, "Reading..." until the new one comes. */
static void go(const char *dir, const char *select)
{
	snprintf(s.cwd, sizeof s.cwd, "%s", dir);
	snprintf(s.want_sel, sizeof s.want_sel, "%s", select ? select : "");
	marks_clear();
	pp_fo_list_free(&s.list);
	s.have_list = 0;
	s.sel = s.top = 0;
	post(JOB_LIST, NULL, NULL, NULL, 0);
}

void pp_fsc_open(uint64_t now, const struct pp_settings *set)
{
	(void)now;
	pp_fo_system_folders = pp_system_folders(); /* the file rules keep this chip's system folders */
	pp_fo_list_free(&s.list);
	pp_kb_clear(&s.kb);
	marks_clear();
	names_free(&s.clip_names);
	names_free(&s.job_names);
	names_free(&s.del);
	memset(&s, 0, sizeof s);
	s.set = set;
	if (start_thread() < 0) {
		pp_ui_banner(T("Failed to open Files"));
		pp_log("files: cannot start the thread");
		return;
	}
#ifdef PP_FO_TEST_HOOKS
	pp_fo_hooks_from_env();
#endif
	s.open = 1;
	pp_log_event("files_screen", "open");
	post(JOB_LIST, NULL, NULL, NULL, 1); /* and what an interrupted copy left goes first */
}

int pp_fsc_active(void) { return s.open; }
int pp_fsc_busy(void) { return s.busy; }
int pp_fsc_writing(void) { return s.busy && s.job != JOB_LIST && s.job != JOB_INFO; }

/* "Skipped: 2 (Name taken)", or "Skipped: 2" when the reasons differ. */
static void skipped_text(unsigned n, int why, int mixed, char *out, size_t len)
{
	if (mixed) snprintf(out, len, T("Skipped: %u"), n);
	else snprintf(out, len, T("Skipped: %u (%s)"), n, pp_tr(pp_fo_errshort(why)));
}

/* Two sentences in one note: "3 copied. Skipped: 1 (Protected)". */
static void sentences(char *out, size_t len, const char *first, const char *second)
{
	snprintf(out, len, TC("two sentences", "%s. %s"), first, second);
}

/* The end of a batch: how many, how many skipped and why, or why it stopped. */
static void batch_note(const struct pp_fo_report *r)
{
	char text[200], first[160], skip[96];
	size_t n = s.job_names.count;
	unsigned done = r->done;
	const char *why = pp_tr(s.op == FO_OP_COPY ? pp_fo_strerror_copy(r->stop) : pp_fo_strerror(r->stop));
	if (r->stop == FO_CANCELLED) {
		if (s.op == FO_OP_COPY) snprintf(text, sizeof text, T("Cancelled. %u of %zu copied"), done, n);
		else if (s.op == FO_OP_MOVE) snprintf(text, sizeof text, T("Stopped. %u of %zu moved"), done, n);
		else snprintf(text, sizeof text, T("Stopped. %u of %zu deleted"), done, n);
	} else if (r->stop != FO_OK && !r->done && !r->refused) {
		snprintf(text, sizeof text, "%s", why); /* nothing tried: no space, or where to */
	} else if (r->stop != FO_OK) {
		if (s.op == FO_OP_COPY) snprintf(first, sizeof first, T("%u of %zu copied"), done, n);
		else if (s.op == FO_OP_MOVE) snprintf(first, sizeof first, T("%u of %zu moved"), done, n);
		else snprintf(first, sizeof first, T("%u of %zu deleted"), done, n);
		sentences(text, sizeof text, first, why);
	} else {
		/* English has one form for any count; other languages may not. */
		if (r->renamed) snprintf(first, sizeof first, TN("%u copied (%u renamed)", "%u copied (%u renamed)", done), done, r->renamed);
		else if (s.op == FO_OP_COPY) snprintf(first, sizeof first, TN("%u copied", "%u copied", done), done);
		else if (s.op == FO_OP_MOVE) snprintf(first, sizeof first, TN("%u moved", "%u moved", done), done);
		else snprintf(first, sizeof first, TN("%u deleted", "%u deleted", done), done);
		if (r->refused) {
			skipped_text(r->refused, r->first_refusal, r->mixed, skip, sizeof skip);
			sentences(text, sizeof text, first, skip);
		} else {
			snprintf(text, sizeof text, "%s", first);
		}
	}
	pp_ui_banner(text);
}

static void result_note(int job, int err, const char *made)
{
	char text[160];
	if (job == JOB_LIST) {
		if (err != FO_OK) pp_ui_banner(pp_tr(pp_fo_strerror(err)));
		return;
	}
	if (err == FO_OK) {
		switch (job) {
		case JOB_COPY:
			if (strcmp(made, pp_fo_base(s.job_a))) snprintf(text, sizeof text, T("Copied as %s"), made);
			else snprintf(text, sizeof text, "%s", T("Copied"));
			break;
		case JOB_MOVE: snprintf(text, sizeof text, "%s", T("Moved")); break;
		case JOB_RENAME: snprintf(text, sizeof text, "%s", T("Renamed")); break;
		case JOB_DELETE: snprintf(text, sizeof text, "%s", T("Deleted")); break;
		default: snprintf(text, sizeof text, "%s", T("Folder created")); break;
		}
	} else if (err == FO_CANCELLED && job == JOB_COPY) {
		snprintf(text, sizeof text, "%s", T("Copy cancelled"));
	} else if (err == FO_CANCELLED && job == JOB_DELETE) {
		snprintf(text, sizeof text, "%s", T("Delete stopped"));
	} else {
		snprintf(text, sizeof text, "%s", pp_tr(job == JOB_COPY ? pp_fo_strerror_copy(err) : pp_fo_strerror(err)));
	}
	pp_ui_banner(text);
}

int pp_fsc_poll(uint64_t now)
{
	if (!s.busy) return 0;
	int took = 0, err = FO_OK, touched = 0, info_now = 0;
	static struct pp_roms roms;
	char made[NAMEBUF] = "";
	struct pp_fo_report report;
	memset(&report, 0, sizeof report);
	pthread_mutex_lock(&g_m);
	if (s.job == JOB_INFO && J.info_ready && !s.info_ready) {
		s.info = J.info;
		s.info_err = J.info_err;
		s.info_ready = info_now = 1;
	}
	if (J.done) {
		took = 1;
		J.done = 0;
		err = J.err;
		if (s.job != JOB_INFO) {
			pp_fo_list_free(&s.list);
			marks_clear();
			s.list = J.list;
			memset(&J.list, 0, sizeof J.list);
			s.list_err = J.list_err;
			s.have_list = J.list_err == FO_OK;
			memcpy(made, J.made, sizeof made);
			s.have_space = J.have_space;
			if (J.have_space) s.avail = J.avail;
			touched = J.touched;
			roms = J.roms;
			report = J.report;
		}
	}
	pthread_mutex_unlock(&g_m);
	if (!took) {
		if (info_now) return s.mode == M_INFO;
		if (now < s.next_draw) return 0;
		s.next_draw = now + FSC_PROGRESS_MS;
		return s.job == JOB_COPY || s.job == JOB_DELETE || s.job == JOB_BATCH || (s.job == JOB_INFO && s.mode == M_INFO);
	}
	s.busy = 0;
	int job = s.job;
	s.job = JOB_NONE;
	if (job == JOB_INFO) {
		/* Closed with B meanwhile: nothing to say. */
		s.info_done = 1;
		s.info_count_err = err;
		return s.mode == M_INFO;
	}
	if (job == JOB_BATCH) {
		batch_note(&report);
		if (s.op == FO_OP_MOVE && report.done) {
			s.clip = 0;
			names_free(&s.clip_names);
		}
	} else {
		result_note(job, job == JOB_LIST ? s.list_err : err, made);
	}
	if (job == JOB_COPY && err == FO_OK) snprintf(s.want_sel, sizeof s.want_sel, "%s", made);
	if (job == JOB_MOVE && err == FO_OK) s.clip = 0;
	/* The selection: the name asked for, else the same row. */
	if (s.want_sel[0] && s.have_list) {
		for (size_t i = 0; i < s.list.count; i++) {
			if (!strcmp(item_name(i), s.want_sel)) { s.sel = (int)i; s.top = s.sel - ROWS / 2; break; }
		}
	}
	s.want_sel[0] = 0;
	clamp();
	if (touched) {
		/* What changed, for the menu's lists: the item where it was and where it is now. */
		char where[REL] = "", dir[REL];
		if (job == JOB_COPY && made[0]) join(s.job_b, made, where, sizeof where);
		else if (job == JOB_MOVE) join(s.job_b, pp_fo_base(s.job_a), where, sizeof where);
		else if (job == JOB_RENAME) { pp_fo_parent(s.job_a, dir, sizeof dir); join(dir, s.job_name, where, sizeof where); }
		else if (job == JOB_MKDIR) join(s.job_a, s.job_name, where, sizeof where);
		if (job == JOB_BATCH) {
			/* The folder the items were in, and where they went ("Roms" for the top: every list). */
			pp_ui_folders_changed(*s.job_a ? s.job_a : "Roms", s.op == FO_OP_DELETE ? "" : *s.job_b ? s.job_b : "Roms", &roms);
			return 1;
		}
		pp_ui_folders_changed(s.job_a, where, &roms);
	}
	return 1;
}

int pp_fsc_timeout(uint64_t now)
{
	if (!s.busy) return -1;
	return s.next_draw <= now ? 0 : (int)(s.next_draw - now);
}

void pp_fsc_abort(int timeout_ms)
{
	if (!s.busy) return;
	struct timespec ts;
	uint64_t t0 = pp_now_ms();
	atomic_store(&g_quitting, 1);
	atomic_store(&g_cancel, 1);
	pp_cond_deadline(&ts, timeout_ms);
	pthread_mutex_lock(&g_m);
	while (J.running) {
		if (pthread_cond_timedwait(&g_done_cv, &g_m, &ts) != 0) break;
	}
	int stopped = !J.running, err = J.err;
	pthread_mutex_unlock(&g_m);
	pp_log_event("files_abort", "job=%s stopped=%d result=%s waited_ms=%llu", g_job_name[s.job], stopped,
	             stopped ? (err == FO_CANCELLED ? "cancelled" : err == FO_OK ? "done" : "failed") : "still_running",
	             (unsigned long long)(pp_now_ms() - t0));
}

int pp_fsc_close(int timeout_ms)
{
	pp_fsc_abort(timeout_ms);
	pthread_mutex_lock(&g_m);
	const int running = J.running;
	if (!running) J.done = 0;
	pthread_mutex_unlock(&g_m);
	if (running) return -1;
	atomic_store(&g_quitting, 0);
	s.busy = 0;
	s.job = JOB_NONE;
	if (!s.open) return 0;
	s.open = 0;
	pp_fo_list_free(&s.list);
	marks_clear();
	pp_log_event("files_screen", "close why=card");
	return 0;
}

/* ---- keys ---- */

/* Why the selected item can't be changed, or NULL. */
static const char *protection_note(const char *rel)
{
	if (pp_fo_can_change(rel)) return NULL;
	return pp_fo_protection(rel) == FO_READONLY ? T("Read-only folder") : T("Protected item");
}

/* What Copy, Move or Delete act on: the marked items, in the list's order, or the selected one.
 * Move and Delete leave out protected items and count them in *kept. -1: no memory. */
static int collect(int a, struct names *out, unsigned *kept)
{
	char rel[REL];
	memset(out, 0, sizeof *out);
	*kept = 0;
	if (!s.nmarks) {
		if (selected_rel(rel, sizeof rel) < 0) return 0;
		if (a != A_COPY && !pp_fo_can_change(rel)) { (*kept)++; return 0; }
		return names_add(out, item_name((size_t)s.sel));
	}
	for (size_t i = 0; i < count(); i++) {
		if (!s.mark[i]) continue;
		if (join(s.cwd, item_name(i), rel, sizeof rel) < 0) { (*kept)++; continue; }
		if (a != A_COPY && !pp_fo_can_change(rel)) { (*kept)++; continue; }
		if (names_add(out, item_name(i)) < 0) { names_free(out); return -1; }
	}
	return 0;
}

/* Why an action can't be done now, or NULL. */
static const char *refused(int a)
{
	char rel[REL];
	int have = selected_rel(rel, sizeof rel) == 0;
	switch (a) {
	case A_COPY:
		return have || s.nmarks ? NULL : T("Nothing selected");
	case A_MOVE: case A_DELETE:
		if (s.nmarks) {
			/* Marked: refused only if every one of them is protected. */
			for (size_t i = 0; i < count(); i++) {
				if (s.mark[i] && join(s.cwd, item_name(i), rel, sizeof rel) == 0 && pp_fo_can_change(rel)) return NULL;
			}
			return pp_fo_within(s.cwd, "PaperPlane") ? T("Read-only folder") : T("Protected item");
		}
		/* fall through */
	case A_RENAME:
		if (!have) return T("Nothing selected");
		return protection_note(rel);
	case A_INFO: return have ? NULL : T("Nothing selected");
	case A_NEWDIR: return pp_fo_can_write_in(s.cwd) ? NULL : T("Read-only folder");
	case A_PASTE:
		if (!s.clip) return T("Nothing to paste");
		return pp_fo_can_write_in(s.cwd) ? NULL : T("Read-only folder");
	case A_MARK_ALL: return count() ? NULL : T("This folder is empty");
	case A_UNMARK: return s.nmarks || s.clip ? NULL : T("Nothing selected");
	}
	return NULL;
}

static void open_kb(int act)
{
	char title[96];
	s.mode = M_KB;
	s.kb_act = act;
	if (act == A_RENAME) {
		const char *name = pp_fo_base(s.target);
		snprintf(title, sizeof title, T("Rename %s"), name);
		pp_kb_open(&s.kb, title, 1, PP_FO_NAME_MAX, 0);
		pp_kb_set_text(&s.kb, name);
	} else {
		pp_kb_open(&s.kb, T("New folder"), 1, PP_FO_NAME_MAX, 0);
	}
}

static void paste(void)
{
	const char *why = refused(A_PASTE);
	if (why) { pp_ui_banner(why); return; }
	if (s.clip_names.count > 1) {
		if (s.clip == A_MOVE + 1 && !strcasecmp(s.clip_dir, s.cwd)) { pp_ui_banner(pp_tr(pp_fo_strerror(FO_SAME_PLACE))); return; }
		struct names n;
		if (names_dup(&s.clip_names, &n) < 0) { pp_ui_banner(T("Not enough memory")); return; }
		post_batch(s.clip == A_COPY + 1 ? FO_OP_COPY : FO_OP_MOVE, s.clip_dir, &n, s.cwd);
		return;
	}
	post(s.clip == A_COPY + 1 ? JOB_COPY : JOB_MOVE, s.clip_rel, s.cwd, NULL, 0);
	if (s.clip == A_MOVE + 1) snprintf(s.want_sel, sizeof s.want_sel, "%s", pp_fo_base(s.clip_rel));
}

static void mark_all(void)
{
	if (!count()) return;
	if (!s.mark && !(s.mark = calloc(count(), 1))) { pp_ui_banner(T("Not enough memory")); return; }
	memset(s.mark, 1, count());
	s.nmarks = (int)count();
}

static void toggle_mark(void)
{
	if (!count() || s.sel < 0 || (size_t)s.sel >= count()) return;
	if (!s.mark && !(s.mark = calloc(count(), 1))) { pp_ui_banner(T("Not enough memory")); return; }
	s.mark[s.sel] = !s.mark[s.sel];
	s.nmarks += s.mark[s.sel] ? 1 : -1;
	if (!s.nmarks) marks_clear();
}

/* Copy or Move: remember what to paste, one item or the marked ones. */
static void choose(int a)
{
	char text[160], first[160];
	struct names n;
	unsigned kept;
	if (collect(a, &n, &kept) < 0) { pp_ui_banner(T("Not enough memory")); return; }
	if (!n.count) { pp_ui_banner(refused(a) ? refused(a) : T("Nothing selected")); return; }
	names_free(&s.clip_names);
	s.clip = a + 1;
	snprintf(s.clip_dir, sizeof s.clip_dir, "%s", s.cwd);
	join(s.cwd, n.p, s.clip_rel, sizeof s.clip_rel);
	if (n.count == 1) snprintf(first, sizeof first, a == A_COPY ? T("Copy %s") : T("Move %s"), n.p);
	else if (a == A_COPY) snprintf(first, sizeof first, TN("Copy %zu item", "Copy %zu items", n.count), n.count);
	else snprintf(first, sizeof first, TN("Move %zu item", "Move %zu items", n.count), n.count);
	if (kept) {
		char skip[96];
		skipped_text(kept, FO_PROTECTED, 0, skip, sizeof skip);
		sentences(text, sizeof text, first, skip);
	} else {
		snprintf(text, sizeof text, "%s", first);
	}
	s.clip_names = n;
	marks_clear();
	pp_ui_banner(text);
}

static void do_action(int a)
{
	char rel[REL];
	const char *why = refused(a);
	s.mode = M_BROWSE;
	if (why) { pp_ui_banner(why); return; }
	int have = selected_rel(rel, sizeof rel) == 0;
	switch (a) {
	case A_COPY: case A_MOVE:
		choose(a);
		break;
	case A_RENAME:
		snprintf(s.target, sizeof s.target, "%s", rel);
		open_kb(A_RENAME);
		break;
	case A_DELETE:
		names_free(&s.del);
		if (collect(a, &s.del, &s.del_kept) < 0) { pp_ui_banner(T("Not enough memory")); break; }
		if (!s.del.count) break;
		if (s.del.count == 1) {
			join(s.cwd, s.del.p, s.target, sizeof s.target);
			s.target_dir = 0;
			for (size_t i = 0; i < count(); i++) {
				if (!strcmp(item_name(i), s.del.p)) s.target_dir = s.list.e[i].kind == FO_KIND_DIR;
			}
		}
		s.mode = M_CONFIRM;
		break;
	case A_INFO:
		snprintf(s.target, sizeof s.target, "%s", rel);
		s.target_dir = have && s.list.e[s.sel].kind == FO_KIND_DIR;
		s.info_ready = s.info_done = 0;
		s.info_err = s.info_count_err = FO_OK;
		s.mode = M_INFO;
		post(JOB_INFO, rel, NULL, NULL, 0);
		break;
	case A_NEWDIR:
		open_kb(A_NEWDIR);
		break;
	case A_PASTE:
		paste();
		break;
	case A_MARK_ALL:
		mark_all();
		break;
	case A_UNMARK:
		if (s.clip) pp_ui_banner(T("Selection cleared"));
		marks_clear();
		s.clip = 0;
		names_free(&s.clip_names);
		break;
	}
}

static void kb_key(enum pp_btn b, int repeating)
{
	enum pp_kb_result r = pp_kb_key(&s.kb, b, repeating);
	if (r == KB_CANCEL) { s.mode = M_BROWSE; pp_kb_clear(&s.kb); return; }
	if (r != KB_DONE) return;
	enum pp_fo_name why = pp_fo_name_check(s.kb.text);
	if (why != NAME_OK) { snprintf(s.kb.msg, sizeof s.kb.msg, "%s", pp_tr(pp_fo_name_problem(why))); return; }
	s.mode = M_BROWSE;
	snprintf(s.want_sel, sizeof s.want_sel, "%s", s.kb.text);
	if (s.kb_act == A_RENAME) post(JOB_RENAME, s.target, NULL, s.kb.text, 0);
	else post(JOB_MKDIR, s.cwd, NULL, s.kb.text, 0);
	pp_kb_clear(&s.kb);
}

int pp_fsc_key(enum pp_btn b, int repeating, uint64_t now)
{
	(void)now;
	if (s.busy) { /* only B, to cancel a copy, a delete or a batch, or to close Info */
		if (s.job == JOB_INFO && s.mode == M_INFO && (b == B_B || b == B_A || b == B_Y)) {
			atomic_store(&g_cancel, 1); /* a folder's count stops; nothing to undo */
			s.mode = M_BROWSE;
		} else if (b == B_B && (s.job == JOB_COPY || s.job == JOB_DELETE || s.job == JOB_BATCH) && !s.cancel_asked) {
			atomic_store(&g_cancel, 1);
			s.cancel_asked = 1;
			pp_log_event("files_cancel", "job=%s", s.job == JOB_BATCH ? (s.op == FO_OP_COPY ? "copy" : s.op == FO_OP_MOVE ? "move" : "delete")
			                                                          : g_job_name[s.job]);
		}
		return 0;
	}
	switch (s.mode) {
	case M_KB:
		kb_key(b, repeating);
		return 0;
	case M_INFO:
		if (b == B_B || b == B_A || b == B_Y) s.mode = M_BROWSE;
		return 0;
	case M_CONFIRM:
		if (b == B_A) {
			s.mode = M_BROWSE;
			if (s.del.count > 1) {
				post_batch(FO_OP_DELETE, s.cwd, &s.del, NULL);
			} else {
				names_free(&s.del);
				post(JOB_DELETE, s.target, NULL, NULL, 0);
			}
		} else if (b == B_B) {
			s.mode = M_BROWSE;
			names_free(&s.del);
		}
		return 0;
	case M_ACTIONS:
		switch (b) {
		case B_UP: s.act_sel = s.act_sel > 0 ? s.act_sel - 1 : repeating ? 0 : A_COUNT - 1; break;
		case B_DOWN: s.act_sel = s.act_sel < A_COUNT - 1 ? s.act_sel + 1 : repeating ? A_COUNT - 1 : 0; break;
		case B_A: do_action(s.act_sel); break;
		case B_B: case B_Y: s.mode = M_BROWSE; break;
		default: break;
		}
		return 0;
	default:
		break;
	}
	int n = (int)count();
	char rel[REL];
	switch (b) {
	case B_UP: if (n) s.sel = s.sel > 0 ? s.sel - 1 : repeating ? 0 : n - 1; break;
	case B_DOWN: if (n) s.sel = s.sel < n - 1 ? s.sel + 1 : repeating ? n - 1 : 0; break;
	case B_LEFT: case B_L1: s.sel -= ROWS; break;
	case B_RIGHT: case B_R1: s.sel += ROWS; break;
	case B_A:
		if (n && s.list.e[s.sel].kind == FO_KIND_DIR) {
			if (selected_rel(rel, sizeof rel) == 0) go(rel, NULL);
			else pp_ui_banner(pp_tr(pp_fo_strerror(FO_TOO_DEEP)));
		}
		break;
	case B_B:
		if (!*s.cwd) {
			s.open = 0;
			pp_fo_list_free(&s.list);
			marks_clear();
			pp_log_event("files_screen", "close");
			return 1;
		} else {
			char up[REL], from[NAMEBUF];
			snprintf(from, sizeof from, "%s", pp_fo_base(s.cwd));
			pp_fo_parent(s.cwd, up, sizeof up);
			go(up, from);
		}
		break;
	case B_Y:
		s.mode = M_ACTIONS;
		s.act_sel = s.clip ? A_PASTE : A_COPY;
		break;
	case B_START:
		if (s.clip) paste();
		break;
	case B_SELECT:
		if (!repeating) toggle_mark();
		break;
	default:
		break;
	}
	clamp();
	return 0;
}

/* ---- drawing ---- */

/* 512 B, 1.5 KB, 12.3 MB, 123 MB, 1.2 GB: units of 1024. */
void pp_fsc_size(uint64_t n, char *out, size_t len)
{
	static const char *const unit[] = { "KB", "MB", "GB", "TB" };
	if (n < 1024) { snprintf(out, len, "%u B", (unsigned)n); return; }
	double v = (double)n / 1024.0;
	int u = 0;
	while (v >= 1024.0 && u < 3) { v /= 1024.0; u++; }
	if (v < 100.0) snprintf(out, len, "%.1f %s", v, unit[u]);
	else snprintf(out, len, "%.0f %s", v, unit[u]);
}

const char *pp_fsc_title(void)
{
	return s.mode == M_KB ? s.kb.title : T("Files");
}

/* 12345678 as "12,345,678". */
static void fmt_count(unsigned long long n, char *out, size_t len)
{
	char d[32];
	int k = snprintf(d, sizeof d, "%llu", n), o = 0;
	for (int i = 0; i < k && (size_t)o + 2 < len; i++) {
		if (i && (k - i) % 3 == 0) out[o++] = ',';
		out[o++] = d[i];
	}
	out[o] = 0;
}

/* The list's hints: with marks, something to paste, or neither. */
static const char *list_hints(char *text, size_t len, int nmarks, int clip)
{
	const char *back = T("B Back");
	if (nmarks && clip)
		snprintf(text, len, TN("%d selected    Start Paste    Y Actions    %s", "%d selected    Start Paste    Y Actions    %s",
		                       (unsigned long)nmarks), nmarks, back);
	else if (nmarks)
		snprintf(text, len, TN("%d selected    Select Mark    Y Actions    %s", "%d selected    Select Mark    Y Actions    %s",
		                       (unsigned long)nmarks), nmarks, back);
	else if (clip) snprintf(text, len, T("Start Paste    Select Mark    Y Actions    %s"), back);
	else snprintf(text, len, T("A Open    Select Mark    Y Actions    %s"), back);
	return text;
}

int pp_fsc_hints_check(char *why, size_t whylen)
{
	/* Every line of hints on one footer line (hints.h pp_hints_fit; layout.h pp_layout_hints_fit), with 999 marks at most. */
	static const char *const fixed[] = { N_("B Back"), N_("Cancelling..."), N_("B Cancel"), N_("A Select    B Back") };
	for (size_t i = 0; i < sizeof fixed / sizeof fixed[0]; i++)
		PP_LAYOUT_RULE(pp_layout_hints_fit(pp_tr(fixed[i])), "Files: the hints do not fit the footer");
	char text[160];
	for (int k = 0; k < 4; k++)
		PP_LAYOUT_RULE(pp_layout_hints_fit(list_hints(text, sizeof text, k & 1 ? 999 : 0, k & 2)),
		               "Files: the hints do not fit the footer");
	return 0;
}

const char *pp_fsc_hints(void)
{
	static char text[160];
	if (s.mode == M_KB) return pp_kb_hints(&s.kb);
	if (s.mode == M_INFO) return T("B Back");
	if (s.busy) {
		if (s.job != JOB_COPY && s.job != JOB_DELETE && s.job != JOB_BATCH) return "";
		return s.cancel_asked ? T("Cancelling...") : T("B Cancel");
	}
	if (s.mode == M_CONFIRM) return "";
	if (s.mode == M_ACTIONS) return T("A Select    B Back");
	return list_hints(text, sizeof text, s.nmarks, s.clip);
}

/* A tick for a marked row: two strokes, 3 px thick, 15 wide and 11 high from 1 px below y (TICK_W, TICK_H). */
static void tick(int x, int y, pp_px c)
{
	for (int i = 0; i <= 4; i++) pp_fill(x + i, y + 5 + i, 3, 3, c);
	for (int i = 0; i <= 8; i++) pp_fill(x + 4 + i, y + 9 - i, 3, 3, c);
}

static void centre(const char *text, int y, pp_px c)
{
	int cols = (int)pp_utf8_cols(text, strlen(text));
	if (cols > TEXT_COLS) cols = TEXT_COLS;
	pp_text_fit(&pp_font_body, (pp_screen.w - cols * CW) / 2, y, TEXT_COLS, text, strlen(text), c);
}

static void draw_rows(void)
{
	char rel[REL], tag[48];
	clamp(); /* fewer rows than when it opened, where Settings has no footer (ui.c footer_on_show) */
	for (int r = 0; r < ROWS && s.top + r < (int)s.list.count; r++) {
		int i = s.top + r, y = LIST_Y + r * ROW_H, sel = i == s.sel;
		const struct pp_fo_entry *e = &s.list.e[i];
		const char *name = item_name((size_t)i);
		if (sel) pp_chrome_row(0, y, pp_screen.w - LAY.scroll_room, ROW_H);
		pp_px fg = sel ? ROLE.selected_text : ROLE.text, dim = sel ? ROLE.selected_text : ROLE.text_dim;
		int dir = e->kind == FO_KIND_DIR, ty = y + LAY.row_text_y;
		if (s.mark && s.mark[i]) tick(TEXT_X + 1, y + TICK_DY, sel ? ROLE.selected_text : ROLE.accent);
		pp_px nc = e->kind == FO_KIND_OTHER ? dim : fg;
		int cut = sel ? pp_marquee_text(NAME_X, ty, NAME_COLS - dir, name, strlen(name), nc, ROLE.selected_row)
		              : pp_text_fit(&pp_font_body, NAME_X, ty, NAME_COLS - dir, name, strlen(name), nc);
		if (dir && !cut) pp_text(&pp_font_body, NAME_X + (int)pp_utf8_cols(name, strlen(name)) * CW, ty, "/", dim);
		tag[0] = 0;
		if (join(s.cwd, name, rel, sizeof rel) == 0 && pp_fo_protection(rel) != FO_FREE && !pp_fo_within(s.cwd, "PaperPlane"))
			snprintf(tag, sizeof tag, "%s", T("Protected"));
		else if (e->kind == FO_KIND_FILE) pp_fsc_size(e->size, tag, sizeof tag);
		else if (e->kind == FO_KIND_OTHER) snprintf(tag, sizeof tag, "%s", T("Link"));
		pp_text(&pp_font_body, pp_screen.w - TEXT_X - LAY.scroll_room - (int)pp_text_cols(tag) * CW, ty, tag, dim);
	}
	int n = (int)s.list.count;
	if (n > ROWS) {
		int area = ROWS * ROW_H, bar_h = area * ROWS / n;
		if (bar_h < LAY.scroll_min) bar_h = LAY.scroll_min;
		int bar_y = LIST_Y + (area - bar_h) * s.top / (n - ROWS);
		pp_chrome_scroll(pp_screen.w - LAY.scroll_right, bar_y, LAY.scroll_w, bar_h);
	}
}

/* A box over the list, x and w (the question dialog's, or Info's), its top at y; a rule along it. */
static void box(int x, int y, int w, int h)
{
	pp_chrome_dialog(x, y, w, h);
	pp_fill(x, y, w, 2, ROLE.line);
}

static void panel(int y, int h) { box(PANEL_X, y, PANEL_W, h); }

/* What the marked items are, for a panel's first line. */
static void marked_text(char *out, size_t len)
{
	snprintf(out, len, TN("%d selected", "%d selected", (unsigned long)s.nmarks), s.nmarks);
}

/* The actions box (layout.h pp_layout.files.actions): what they act on in the title row, then a
 * row an action, its label inset from the selection as the line is from the box's side; what
 * Paste brings, the longest label's width after the labels' start. */
#define ACT        (LAY.files.actions)
#define ACT_SEL_X  (ACT.x + LAY.files.sel_inset)
#define ACT_SEL_W  (ACT.w - 2 * LAY.files.sel_inset)
#define ACT_TEXT_X (ACT.x + TEXT_X + LAY.files.sel_inset)
#define ACT_LABEL_COLS 12 /* "Deselect all", the longest of g_act_label in English (pp_fsc_layout_check) */
#define ACT_PASTE_X (ACT_TEXT_X + ACT_LABEL_COLS * CW)
#define ACT_PASTE_COLS ((ACT.x + ACT.w - TEXT_X - ACT_PASTE_X) / CW) /* 28 */

/* The Info box (layout.h pp_layout.files.info): a title, then a label and a value a row. */
#define INFO       (LAY.files.info)
#define INFO_LABEL_X (INFO.x + TEXT_X)
#define INFO_VAL  (INFO_LABEL_X + info_label_cols() * CW)
#define INFO_COLS ((INFO.x + INFO.w - TEXT_X - INFO_VAL) / CW) /* 37 */

/* Info's rows: Contains only for a folder, Status only for a protected or read-only item. */
enum { IL_TYPE, IL_SIZE, IL_CONTAINS, IL_MODIFIED, IL_WHERE, IL_STATUS, IL_COUNT };
static const char *const g_info_label[IL_COUNT] = { N_("Type"), N_("Size"), N_("Contains"), N_("Modified"), N_("Where"),
                                                    N_("Status") };

/* The labels' column: the style's (layout.h files_info_label_cols), or the longest label in the language in force and
 * a space where that is wider. */
static int info_label_cols(void)
{
	int cols = LAY.files.info_label_cols;
	for (int i = 0; i < IL_COUNT; i++) {
		int c = (int)pp_text_cols(pp_tr(g_info_label[i])) + 1;
		if (c > cols) cols = c;
	}
	return cols;
}

/* A date as the clock shows it: "2026-11-10 14:05", or with 12 hours "2026-11-10 2:05 pm". */
static void fmt_tm(const struct tm *tm, int hours12, char *out, size_t len)
{
	if (hours12) {
		int n = snprintf(out, len, "%04d-%02d-%02d ", tm->tm_year + 1900, tm->tm_mon + 1, tm->tm_mday);
		if (n > 0 && (size_t)n < len)
			snprintf(out + n, len - (size_t)n, tm->tm_hour < 12 ? T("%d:%02d am") : T("%d:%02d pm"),
			         tm->tm_hour % 12 ? tm->tm_hour % 12 : 12, tm->tm_min);
	} else
		snprintf(out, len, "%04d-%02d-%02d %02d:%02d", tm->tm_year + 1900, tm->tm_mon + 1, tm->tm_mday, tm->tm_hour, tm->tm_min);
}

int pp_fsc_layout_check(char *why, size_t whylen)
{
	/* The rows: a name, its mark and its size or tag. layout.c pp_layout_check has the regions. */
	PP_LAYOUT_RULE(NAME_COLS >= 20, "Files: no room for names");
	PP_LAYOUT_RULE(TICK_DY >= 0 && TICK_DY + 1 + TICK_H <= ROW_H && 1 + TICK_W <= MARK_W, "Files: a mark's tick does not fit");
	PP_LAYOUT_RULE(LAY.row_text_y >= 0 && LAY.row_text_y + LAY.lh <= ROW_H, "Files: a row's text does not fit");
	PP_LAYOUT_RULE(pp_layout_cols_fit(T("Protected"), TAG_COLS) && pp_layout_cols_fit(T("Link"), TAG_COLS),
	               "Files: a row's tag does not fit its column");
	char t[200], u[240];
	/* The path line: the free space and 20 columns of the path beside it. */
	snprintf(t, sizeof t, T("%s free"), "1023.9 GB");
	PP_LAYOUT_RULE((int)pp_text_cols(t) + 2 + 20 <= TEXT_COLS, "Files: no room for the path");
	static const char *const msgs[] = { N_("Reading..."), N_("Failed to open folder"), N_("This folder is empty") };
	for (size_t i = 0; i < sizeof msgs / sizeof msgs[0]; i++)
		PP_LAYOUT_RULE(pp_layout_cols_fit(pp_tr(msgs[i]), TEXT_COLS), "Files: a message does not fit");
	/* The actions: every row in the box, every label in its column, 8 columns or more for what
	 * Paste brings; 20 columns for what they act on. */
	PP_LAYOUT_RULE(LAY.files.actions_row_y + A_COUNT * LAY.files.act_pitch + LAY.files.actions_line_y <= ACT.h,
	               "Files: the actions do not fit their box");
	for (int a = 0; a < A_COUNT; a++)
		PP_LAYOUT_RULE(pp_layout_cols_fit(pp_tr(g_act_label[a]), ACT_LABEL_COLS), "Files: an action's label reaches what Paste brings");
	PP_LAYOUT_RULE(ACT_PASTE_COLS >= 8 && ACT_TEXT_X + ACT_LABEL_COLS * CW <= ACT_SEL_X + ACT_SEL_W &&
	               PANEL_COLS >= 20 && ACT.w == PANEL_W && ACT.x == PANEL_X, "Files: the actions box has no room");
	/* The Delete question (the question dialog): 30 title-font columns or fewer of its name, its
	 * line and its hints whole. */
	snprintf(t, sizeof t, TN("Delete %zu item?", "Delete %zu items?", 99999), (size_t)99999);
	skipped_text(99999, FO_PROTECTED, 0, u, sizeof u);
	PP_LAYOUT_RULE(PANEL_TITLE_COLS >= 20 && pp_layout_cols_fit(t, PANEL_TITLE_COLS) && pp_layout_cols_fit(u, PANEL_COLS) &&
	               pp_layout_cols_fit(T("A Yes     B No"), PANEL_COLS), "Files: the Delete question's text does not fit");
	/* Progress: its title, "Item 999 of 999: " and 8 columns of the name, the bar, each line with the
	 * percentage right of it (at steps 2 and 3, in the smaller font where not in the body font:
	 * layout.h pp_layout_line_fits). */
	const struct pp_rect *p = &LAY.files.progress;
	PP_LAYOUT_RULE(p->x == PANEL_X && p->w == PANEL_W, "Files: the progress box's text does not fit");
	for (int i = 0; i < 3; i++) {
		snprintf(t, sizeof t, i == 0 ? TN("Copying %zu item", "Copying %zu items", 99999) : i == 1 ? TN("Moving %zu item", "Moving %zu items", 99999)
		                                                                               : TN("Deleting %zu item", "Deleting %zu items", 99999),
		         (size_t)99999);
		PP_LAYOUT_RULE(pp_layout_cols_fit(t, PANEL_TITLE_COLS), "Files: the progress box's text does not fit");
	}
	static const char *const titles[] = { N_("Copying"), N_("Deleting"), N_("Cancelling..."), N_("Stopping...") };
	for (size_t i = 0; i < sizeof titles / sizeof titles[0]; i++)
		PP_LAYOUT_RULE(pp_layout_cols_fit(pp_tr(titles[i]), PANEL_TITLE_COLS), "Files: the progress box's text does not fit");
	snprintf(t, sizeof t, T("Item %u of %u: "), 999u, 999u);
	PP_LAYOUT_RULE((int)pp_text_cols(t) + 8 <= PANEL_COLS, "Files: the progress box's text does not fit");
	for (int i = 0; i < 5; i++) {
		if (i == 0) snprintf(t, sizeof t, T("%llu of %llu files and folders"), 999999ull, 999999ull);
		else if (i == 1) snprintf(t, sizeof t, T("%llu of %llu moved"), 999999ull, 999999ull);
		else if (i == 2) snprintf(t, sizeof t, T("%s of %s"), "1023.9 MB", "1023.9 MB");
		else snprintf(t, sizeof t, "%s", i == 3 ? T("Checking free space...") : T("Counting..."));
		snprintf(u, sizeof u, "%s 100%%", t);
		PP_LAYOUT_RULE(pp_layout_line_fits(u, (int)pp_text_cols(u), PANEL_W - 2 * TEXT_X), "Files: the progress box's text does not fit");
	}
	/* Info: the labels in their column (info_label_cols: always, by its width); a size in bytes, a
	 * date and a status whole; 20 title-font columns of the name. */
	for (int i = 0; i < IL_COUNT; i++)
		PP_LAYOUT_RULE(pp_layout_cols_fit(pp_tr(g_info_label[i]), info_label_cols() - 1), "Files: an Info label reaches its value");
	PP_LAYOUT_RULE(LAY.files.info_row_y + IL_COUNT * LAY.files.info_pitch + LAY.dialog_row_y[0] <= INFO.h,
	               "Files: the Info box's rows do not fit");
	/* The largest size whole where the box is its style's width; where the screen is narrower (the
	 * box as wide as it allows), a long value is cut, a date whole (12 hours: am and pm). */
	snprintf(t, sizeof t, T("%s (%s bytes)"), "1023.9 GB", "1,099,511,627,776");
	struct tm am = { .tm_year = 126, .tm_mon = 10, .tm_mday = 10, .tm_hour = 0, .tm_min = 43 }, pm = am;
	pm.tm_hour = 12;
	PP_LAYOUT_RULE(((int)pp_text_cols(t) <= INFO_COLS || INFO.w == pp_screen.w - 2 * TEXT_X) && INFO_COLS >= 24 &&
	               (INFO.w - 2 * TEXT_X) / pp_font_title.w >= 20, "Files: the Info box's text does not fit");
	fmt_tm(&am, 1, t, sizeof t);
	fmt_tm(&pm, 1, u, sizeof u);
	PP_LAYOUT_RULE(pp_layout_cols_fit(t, INFO_COLS) && pp_layout_cols_fit(u, INFO_COLS), "Files: the Info box's text does not fit");
	static const char *const status[] = { N_("Protected"), N_("Read-only") };
	for (size_t i = 0; i < sizeof status / sizeof status[0]; i++)
		PP_LAYOUT_RULE(pp_layout_cols_fit(pp_tr(status[i]), INFO_COLS), "Files: the Info box's text does not fit");
	return 0;
}

static void draw_actions(void)
{
	char rel[REL], marked[64];
	int y0 = ACT.y;
	panel(y0, ACT.h);
	const char *what = selected_rel(rel, sizeof rel) == 0 ? pp_fo_base(rel) : (*s.cwd ? pp_fo_base(s.cwd) : "GAMES");
	if (s.nmarks) {
		marked_text(marked, sizeof marked);
		what = marked;
	}
	pp_text_fit(&pp_font_body, ACT.x + TEXT_X, y0 + LAY.files.actions_line_y, PANEL_COLS, what, strlen(what), ROLE.text_dim);
	for (int a = 0; a < A_COUNT; a++) {
		int y = y0 + LAY.files.actions_row_y + a * LAY.files.act_pitch, sel = a == s.act_sel, off = refused(a) != NULL;
		if (sel) pp_chrome_row(ACT_SEL_X, y, ACT_SEL_W, LAY.files.act_pitch);
		pp_text(&pp_font_body, ACT_TEXT_X, y + LAY.files.act_text_y, pp_tr(g_act_label[a]), sel ? ROLE.selected_text : off ? ROLE.line : ROLE.text);
		if (a == A_PASTE && s.clip) {
			char items[64];
			const char *c = pp_fo_base(s.clip_rel);
			if (s.clip_names.count > 1) {
				snprintf(items, sizeof items, TN("%zu item", "%zu items", s.clip_names.count), s.clip_names.count);
				c = items;
			}
			pp_text_fit(&pp_font_body, ACT_PASTE_X, y + LAY.files.act_text_y, ACT_PASTE_COLS, c, strlen(c), sel ? ROLE.selected_text : ROLE.text_dim);
		}
	}
}

/* The delete question, sized to what it says: the question, "Skipped: N (Protected)" only when
 * protected items were left out, then the buttons. With the line it is laid out as the menu's
 * other questions (Reset RetroArch settings, Forget); without it the buttons take the line's
 * place and the panel is that much shorter, the same gaps between the rows. Centred on the question
 * dialog's centre line (layout.h pp_layout.dialog: between the bars). */
static void draw_confirm(void)
{
	char text[300], kept[96];
	const char *name = pp_fo_base(s.target);
	int many = s.del.count > 1, line = s.del_kept != 0;
	const struct pp_rect *d = &LAY.dialog;
	const int drop = line ? 0 : LAY.files.confirm_drop;
	int h = d->h - drop, y0 = d->y + d->h / 2 - h / 2;
	panel(y0, h);
	if (many) snprintf(text, sizeof text, TN("Delete %zu item?", "Delete %zu items?", s.del.count), s.del.count);
	else snprintf(text, sizeof text, T("Delete %s?"), name);
	int cols = (int)pp_utf8_cols(text, strlen(text));
	if (cols > PANEL_TITLE_COLS) cols = PANEL_TITLE_COLS;
	pp_text_fit(&pp_font_title, d->x + (d->w - cols * pp_font_title.w) / 2, y0 + LAY.dialog_row_y[0], PANEL_TITLE_COLS, text,
	            strlen(text), ROLE.text);
	if (line) { /* protected items left out, even when one is left to delete */
		skipped_text(s.del_kept, FO_PROTECTED, 0, kept, sizeof kept);
		pp_text(&pp_font_body, d->x + (d->w - (int)pp_text_cols(kept) * CW) / 2, y0 + LAY.dialog_row_y[1], kept, ROLE.warning);
	}
	const char *yes_no = T("A Yes     B No");
	const int yn = (int)pp_text_cols(yes_no);
	pp_hints_draw(&pp_font_body, d->x + (d->w - yn * CW) / 2, y0 + LAY.dialog_row_y[2] - drop, yn, yes_no, ROLE.hint_key, ROLE.text_dim);
}

static void draw_progress(void)
{
	char line[160], a[24], b[24];
	unsigned long long done, total;
	const struct pp_rect *pr = &LAY.files.progress;
	const int x = pr->x + TEXT_X, y0 = pr->y;
	int copy = s.job == JOB_COPY || (s.job == JOB_BATCH && s.op == FO_OP_COPY);
	int move = s.job == JOB_BATCH && s.op == FO_OP_MOVE;
	box(pr->x, y0, pr->w, pr->h);
	char title[96];
	size_t n = s.job_names.count;
	if (s.cancel_asked) snprintf(title, sizeof title, "%s", copy ? T("Cancelling...") : T("Stopping..."));
	else if (s.job != JOB_BATCH) snprintf(title, sizeof title, "%s", copy ? T("Copying") : T("Deleting"));
	else if (copy) snprintf(title, sizeof title, TN("Copying %zu item", "Copying %zu items", n), n);
	else if (move) snprintf(title, sizeof title, TN("Moving %zu item", "Moving %zu items", n), n);
	else snprintf(title, sizeof title, TN("Deleting %zu item", "Deleting %zu items", n), n);
	pp_text(&pp_font_title, x, y0 + LAY.dialog_row_y[0], title, ROLE.text);
	if (s.job == JOB_BATCH) {
		/* Which item, and its name. */
		unsigned at = atomic_load(&g_prog.batch_at), of = atomic_load(&g_prog.batch_count);
		if (at) {
			const char *name = names_at(&s.job_names, at - 1);
			snprintf(line, sizeof line, T("Item %u of %u: "), at, of);
			int k = (int)pp_text_cols(line);
			pp_text(&pp_font_body, x, y0 + LAY.dialog_row_y[1], line, ROLE.text);
			pp_text_fit(&pp_font_body, x + k * CW, y0 + LAY.dialog_row_y[1], PANEL_COLS - k, name, strlen(name), ROLE.text_dim);
		}
	} else {
		pp_text_fit(&pp_font_body, x, y0 + LAY.dialog_row_y[1], PANEL_COLS, s.job_name, strlen(s.job_name), ROLE.text_dim);
	}
	if (copy) {
		done = atomic_load(&g_prog.bytes_done);
		total = atomic_load(&g_prog.bytes_total);
		pp_fsc_size(done, a, sizeof a);
		pp_fsc_size(total, b, sizeof b);
		if (total) snprintf(line, sizeof line, T("%s of %s"), a, b);
		else snprintf(line, sizeof line, "%s", T("Checking free space..."));
	} else {
		done = atomic_load(&g_prog.items_done);
		total = atomic_load(&g_prog.items_total);
		if (total && move) snprintf(line, sizeof line, T("%llu of %llu moved"), done, total);
		else if (total) snprintf(line, sizeof line, T("%llu of %llu files and folders"), done, total);
		else snprintf(line, sizeof line, "%s", T("Counting..."));
	}
	int bar_w = pr->w - 2 * TEXT_X, fill = total ? (int)((double)bar_w * (double)(done > total ? total : done) / (double)total) : 0;
	int bar_y = y0 + LAY.files.bar_y, line_y = y0 + LAY.files.progress_line_y;
	pp_fill(x, bar_y, bar_w, LAY.files.bar_h, ROLE.line);
	pp_fill(x, bar_y, fill, LAY.files.bar_h, ROLE.accent);
	a[0] = 0;
	if (total) snprintf(a, sizeof a, "%d%%", (int)(100.0 * (double)(done > total ? total : done) / (double)total));
	/* At steps 2 and 3, a line that does not fit with the percentage in the smaller font (layout.h). */
	const struct pp_font *lf = pp_layout_line_font((int)pp_text_cols(line) + 1 + (int)pp_text_cols(a), bar_w);
	pp_text(lf, x, line_y, line, ROLE.text);
	if (total) pp_text(lf, x + bar_w - (int)pp_text_cols(a) * lf->w, line_y, a, ROLE.text_dim);
}

/* Roms/<a system's folder>, or anything in one: that system. */
static const struct pp_system *system_of(const char *rel)
{
	if (!pp_fo_within(rel, "Roms") || rel[4] != '/') return NULL;
	return pp_folder_system(rel + 5, strcspn(rel + 5, "/"));
}

/* A date in the menu's time zone, as the clock shows it: 24 or 12 hours. */
static void fmt_date(long long t, char *out, size_t len)
{
	int zone = s.set ? s.set->time_zone : pp_zone_utc();
	time_t local = (time_t)(t + pp_zone_offset(zone, t));
	struct tm tm;
	if (!gmtime_r(&local, &tm)) { snprintf(out, len, "%s", T("Unknown")); return; }
	fmt_tm(&tm, s.set && s.set->clock == CLOCK_12, out, len);
}

static void info_row(int y, const char *label, const char *value, pp_px c)
{
	pp_text(&pp_font_body, INFO_LABEL_X, y, label, ROLE.text_dim);
	pp_text_fit(&pp_font_body, INFO_VAL, y, INFO_COLS, value, strlen(value), c);
}

/* Info: the selected item. A folder's size and contents count up while they are read. */
static void draw_info(void)
{
	char v[REL + 32], a[24], b[40], c[40];
	const char *name = pp_fo_base(s.target);
	/* Status only for a protected or read-only item. */
	enum pp_fo_prot prot = pp_fo_protection(s.target);
	int status = s.info_ready && s.info_err == FO_OK && (prot != FO_FREE || s.info.read_only);
	/* Its height from its rows: four, a folder's Contains, a Status; INFO.h is the tallest. */
	int rows = (s.info_ready && s.info.kind == FO_KIND_DIR ? 5 : 4) + status;
	int y0 = INFO.y, h = LAY.files.info_row_y + rows * LAY.files.info_pitch + LAY.dialog_row_y[0];
	box(INFO.x, y0, INFO.w, h);
	pp_text_fit(&pp_font_title, INFO_LABEL_X, y0 + LAY.dialog_row_y[0], (INFO.w - 2 * TEXT_X) / pp_font_title.w, name, strlen(name),
	            ROLE.text);
	int y = y0 + LAY.files.info_row_y;
	if (!s.info_ready) { info_row(y, "", T("Reading..."), ROLE.text); return; }
	if (s.info_err != FO_OK) { info_row(y, "", pp_tr(pp_fo_strerror(s.info_err)), ROLE.warning); return; }
	const struct pp_system *sys = system_of(s.target);
	const char *kind = s.info.kind == FO_KIND_DIR ? T("Folder") : s.info.kind == FO_KIND_FILE ? T("File") : T("Other");
	if (sys) snprintf(v, sizeof v, "%s (%s)", kind, pp_system_title(sys));
	else snprintf(v, sizeof v, "%s", kind);
	info_row(y, pp_tr(g_info_label[IL_TYPE]), v, ROLE.text);
	y += LAY.files.info_pitch;
	if (s.info.kind == FO_KIND_DIR) {
		unsigned long long bytes = atomic_load(&g_tally.bytes);
		unsigned files = atomic_load(&g_tally.files), dirs = atomic_load(&g_tally.dirs), other = atomic_load(&g_tally.other);
		pp_fsc_size(bytes, a, sizeof a);
		fmt_count(bytes, b, sizeof b);
		int counting = !s.info_done;
		if (s.info_done && s.info_count_err != FO_OK) {
			snprintf(v, sizeof v, T("%s (incomplete)"), a);
			info_row(y, pp_tr(g_info_label[IL_SIZE]), v, ROLE.warning);
		} else if (counting) {
			snprintf(v, sizeof v, T("Counting... %s"), a);
			info_row(y, pp_tr(g_info_label[IL_SIZE]), v, ROLE.text);
		} else {
			if (bytes < 1024) snprintf(v, sizeof v, "%s", a);
			else snprintf(v, sizeof v, T("%s (%s bytes)"), a, b);
			info_row(y, pp_tr(g_info_label[IL_SIZE]), v, ROLE.text);
		}
		y += LAY.files.info_pitch;
		/* "1,234 files, 5 folders" and ", 2 other": each count with its own plural. */
		char fs[64], ds[64], os[48];
		fmt_count(files, b, sizeof b);
		fmt_count(dirs, c, sizeof c);
		snprintf(fs, sizeof fs, TN("%s file", "%s files", files), b);
		snprintf(ds, sizeof ds, TN("%s folder", "%s folders", dirs), c);
		if (other) {
			snprintf(os, sizeof os, TN("%u other", "%u other", other), other);
			snprintf(v, sizeof v, TC("list", "%s, %s, %s"), fs, ds, os);
		} else {
			snprintf(v, sizeof v, TC("list", "%s, %s"), fs, ds);
		}
		info_row(y, pp_tr(g_info_label[IL_CONTAINS]), v, ROLE.text);
	} else {
		pp_fsc_size(s.info.size, a, sizeof a);
		fmt_count(s.info.size, b, sizeof b);
		if (s.info.size < 1024) snprintf(v, sizeof v, "%s", a);
		else snprintf(v, sizeof v, T("%s (%s bytes)"), a, b);
		info_row(y, pp_tr(g_info_label[IL_SIZE]), v, ROLE.text);
	}
	y += LAY.files.info_pitch;
	fmt_date(s.info.mtime, v, sizeof v);
	info_row(y, pp_tr(g_info_label[IL_MODIFIED]), v, ROLE.text);
	y += LAY.files.info_pitch;
	/* Where: the folder it is in, its end in view. */
	char dir[REL];
	pp_fo_parent(s.target, dir, sizeof dir);
	snprintf(v, sizeof v, "GAMES%s%s", *dir ? "/" : "", dir);
	const char *p = v;
	while ((int)pp_utf8_cols(p, strlen(p)) > INFO_COLS && *p) {
		p++;
		while (((unsigned char)*p & 0xC0) == 0x80) p++;
	}
	info_row(y, pp_tr(g_info_label[IL_WHERE]), p, ROLE.text);
	y += LAY.files.info_pitch;
	if (status)
		info_row(y, pp_tr(g_info_label[IL_STATUS]), prot == FO_KEEP ? T("Protected") : T("Read-only"), prot != FO_FREE ? ROLE.warning : ROLE.text);
}

void pp_fsc_draw(void)
{
	char where[REL + 8], path[REL + 72], free_text[64], size[24];
	if (s.mode == M_KB) { pp_kb_draw(&s.kb); return; }
	/* Where: GAMES and the folder, and the free space on the right. */
	free_text[0] = 0;
	if (s.have_space) {
		pp_fsc_size(s.avail, size, sizeof size);
		snprintf(free_text, sizeof free_text, T("%s free"), size);
	}
	int free_cols = (int)pp_text_cols(free_text);
	snprintf(where, sizeof where, "GAMES%s%s", *s.cwd ? "/" : "", s.cwd);
	if (pp_fo_within(s.cwd, "PaperPlane") && *s.cwd) snprintf(path, sizeof path, T("%s  (Read-only)"), where);
	else snprintf(path, sizeof path, "%s", where);
	/* The end of a long path matters most: cut from the front. */
	int max = TEXT_COLS - free_cols - 2;
	const char *p = path;
	while ((int)pp_utf8_cols(p, strlen(p)) > max && *p) {
		p++;
		while (((unsigned char)*p & 0xC0) == 0x80) p++; /* a character's start */
	}
	pp_text_n(&pp_font_body, TEXT_X, PATH_Y, max, p, strlen(p), ROLE.text_dim);
	pp_text(&pp_font_body, pp_screen.w - TEXT_X - free_cols * CW, PATH_Y, free_text, ROLE.text_dim);
	pp_fill(TEXT_X, LIST_Y - 5, pp_screen.w - 2 * TEXT_X, 1, ROLE.line); /* the rule, as Wi-Fi's */
	if (!s.have_list) {
		if (s.busy && s.job == JOB_LIST) centre(T("Reading..."), LAY.files.msg_y, ROLE.text);
		else centre(T("Failed to open folder"), LAY.files.msg_y, ROLE.text);
	} else if (!s.list.count) {
		centre(T("This folder is empty"), LAY.files.msg_y, ROLE.text);
	} else {
		draw_rows();
	}
	if (s.mode == M_ACTIONS) draw_actions();
	if (s.mode == M_CONFIRM) draw_confirm();
	if (s.mode == M_INFO) draw_info();
	if (s.busy && (s.job == JOB_COPY || s.job == JOB_DELETE || s.job == JOB_BATCH)) draw_progress();
	if (s.mode != M_BROWSE || (s.busy && (s.job == JOB_COPY || s.job == JOB_DELETE || s.job == JOB_BATCH)))
		pp_marquee_hide(); /* a box over the rows */
}

int pp_fsc_nav(long long *v)
{
	v[0] = s.mode;
	v[1] = s.sel;
	v[2] = s.act_sel;
	v[3] = s.busy;
	v[4] = s.mode == M_KB ? pp_kb_nav(&s.kb) : 0;
	return 5;
}
