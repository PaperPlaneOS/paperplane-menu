/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: Recent games' list (recent.h). */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "folders.h"
#include "pp.h"
#include "recent.h"
#include "synced.h"

#define NOTE_TEXT_MAX (PP_SN_MAX * 80 + 80)

/* What wrote a state with no emulator line: the core whose states were loose (emulators.h). */
static const struct pp_emulator *unnamed(const char *system) { return pp_emu_of_core(system, pp_loose_core(system)); }

int pp_recent_format(const struct pp_recent *l, char *out, size_t len)
{
	size_t at = 0;
	char key[PP_GC_KEY_LEN], note[NOTE_TEXT_MAX];
	int n = snprintf(out, len, "version=1\n");
	if (n < 0 || (size_t)n >= len) return -1;
	at = (size_t)n;
	for (int i = 0; i < l->n; i++) {
		const struct pp_recent_entry *e = &l->e[i];
		const char *word = e->emu && e->emu != unnamed(e->system) ? e->emu->word : "";
		if (pp_sn_format(&e->note, note, sizeof note) < 0) return -1;
		n = snprintf(out + at, len - at, "game=%s\nsystem=%s\nstate=%s\nframe=%s\n%s%s%s%s%s%s%s%s%s%s%s%s%s%splayed_at=%lld\n", e->rom, e->system,
		             e->state[0] ? e->state : "none", e->frame[0] ? e->frame : "none",
		             *word ? "emulator=" : "", word, *word ? "\n" : "", e->core_id[0] ? "core_id=" : "", e->core_id, e->core_id[0] ? "\n" : "", e->no_states ? "states=no\n" : "", e->title[0] ? "title=" : "", e->title,
		             e->title[0] ? "\n" : "", e->card ? "card=" : "", pp_gc_key_text(e->card, key), e->card ? "\n" : "", note, e->played_at);
		if (n < 0 || (size_t)n >= len - at) return -1;
		at += (size_t)n;
	}
	return (int)at;
}

static int copy(const char *v, char *out, size_t len)
{
	size_t n = strlen(v);
	if (!n || n >= len) return -1;
	memcpy(out, v, n + 1);
	return 0;
}

/* A frame file's name: one name in the folder, nothing above it. */
static int frame_ok(const char *v)
{
	return *v && !strchr(v, '/') && strcmp(v, ".") && strcmp(v, "..");
}

enum { K_SYSTEM = 1, K_STATE = 2, K_FRAME = 4, K_PLAYED = 8, K_ALL = 15, K_EMULATOR = 16, K_STATES = 32, K_TITLE = 64, K_CARD = 128, K_CORE_ID = 256 /* optional */ };

/* The entry read so far into the list, when it is whole and good and its game not there yet. */
static void commit(struct pp_recent *l, struct pp_recent_entry *cur, const char *emulator, int in, int bad, unsigned seen)
{
	cur->emu = seen & K_EMULATOR ? pp_emu_find(cur->system, emulator) : unnamed(cur->system);
	if ((seen & K_EMULATOR) && !cur->emu) return;
	if (in && !bad && (seen & K_ALL) == K_ALL && l->n < PP_RECENT_MAX && pp_recent_find(l, cur->rom, cur->card) < 0)
		l->e[l->n++] = *cur;
}

int pp_recent_parse(struct pp_recent *l, const char *t, size_t len)
{
	char line[4200], emulator[16] = "";
	struct pp_recent_entry cur;
	int version = 0, in = 0, bad = 0;
	unsigned seen = 0;
	memset(l, 0, sizeof *l);
	memset(&cur, 0, sizeof cur);
	for (size_t at = 0; at < len;) {
		size_t end = at;
		while (end < len && t[end] != '\n') end++;
		size_t n = end - at;
		if (n >= sizeof line || memchr(t + at, 0, n)) goto damaged;
		memcpy(line, t + at, n);
		line[n] = 0;
		at = end + 1;
		if (n && line[n - 1] == '\r') line[--n] = 0;
		char *eq = strchr(line, '=');
		if (!eq) {
			if (n) goto damaged;
			continue;
		}
		*eq = 0;
		const char *k = line, *v = eq + 1;
		if (!strcmp(k, "version")) {
			if (version || strcmp(v, "1")) goto damaged;
			version = 1;
		} else if (!strcmp(k, "game")) {
			if (!version) goto damaged;
			commit(l, &cur, emulator, in, bad, seen);
			memset(&cur, 0, sizeof cur);
			in = 1;
			seen = 0;
			bad = copy(v, cur.rom, sizeof cur.rom) || v[0] != '/';
		} else if (in && !pp_sn_parse(&cur.note, k, v)) {
			unsigned key = !strcmp(k, "system") ? K_SYSTEM : !strcmp(k, "state") ? K_STATE : !strcmp(k, "frame") ? K_FRAME
			             : !strcmp(k, "played_at") ? K_PLAYED : !strcmp(k, "emulator") ? K_EMULATOR
			             : !strcmp(k, "states") ? K_STATES : !strcmp(k, "title") ? K_TITLE : !strcmp(k, "card") ? K_CARD
			             : !strcmp(k, "core_id") ? K_CORE_ID : 0;
			if (key & seen) bad = 1;
			seen |= key;
			if (key == K_SYSTEM) {
				bad |= copy(v, cur.system, sizeof cur.system) || strchr(v, '/') != NULL;
			} else if (key == K_STATE) {
				if (strcmp(v, "none")) bad |= copy(v, cur.state, sizeof cur.state) || v[0] != '/';
			} else if (key == K_FRAME) {
				if (strcmp(v, "none")) bad |= copy(v, cur.frame, sizeof cur.frame) || !frame_ok(v);
			} else if (key == K_EMULATOR) {
				bad |= copy(v, emulator, sizeof emulator);
			} else if (key == K_CORE_ID) {
				if (copy(v, cur.core_id, sizeof cur.core_id) != 0) cur.core_id[0] = 0;
			} else if (key == K_STATES) {
				cur.no_states = !strcmp(v, "no");
				bad |= !cur.no_states;
			} else if (key == K_TITLE) {
				bad |= copy(v, cur.title, sizeof cur.title);
			} else if (key == K_CARD) {
				cur.card = pp_gc_key_parse(v);
				bad |= !cur.card;
			} else if (key == K_PLAYED) {
				char *e;
				errno = 0;
				cur.played_at = strtoll(v, &e, 10);
				bad |= !*v || *e || errno;
			}
		}
	}
	commit(l, &cur, emulator, in, bad, seen);
	if (version) return 0;
damaged:
	l->n = 0;
	return -1;
}

int pp_recent_same(const char *a, const char *b)
{
	if (strcasecmp(a, b)) return 0;
	return !strcmp(a, b) || pp_same_file(a, b) || (access(a, F_OK) != 0 && access(b, F_OK) != 0);
}

int pp_recent_find(const struct pp_recent *l, const char *rom, pp_gc_key card)
{
	for (int i = 0; i < l->n; i++)
		if (l->e[i].card == card && pp_recent_same(l->e[i].rom, rom)) return i;
	return -1;
}

int pp_recent_remove(struct pp_recent *l, int i)
{
	if (i < 0 || i >= l->n) return -1;
	memmove(&l->e[i], &l->e[i + 1], (size_t)(l->n - i - 1) * sizeof l->e[0]);
	l->n--;
	return 0;
}

int pp_recent_add(struct pp_recent *l, const struct pp_recent_entry *e, struct pp_recent_entry *out)
{
	int pushed = 0;
	pp_recent_remove(l, pp_recent_find(l, e->rom, e->card));
	if (l->n == PP_RECENT_MAX) {
		if (out) *out = l->e[PP_RECENT_MAX - 1];
		l->n--;
		pushed = 1;
	}
	memmove(&l->e[1], &l->e[0], (size_t)l->n * sizeof l->e[0]);
	l->e[0] = *e;
	l->n++;
	return pushed;
}

void pp_recent_frame_name(const char *rom, pp_gc_key card, char *out, size_t len)
{
	uint64_t h = 0xcbf29ce484222325ULL ^ card;
	for (const unsigned char *p = (const unsigned char *)rom; *p; p++) {
		h ^= *p;
		h *= 0x100000001b3ULL;
	}
	snprintf(out, len, "%016llx.screen", (unsigned long long)h);
}

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
#define LIST_TEXT_MAX (PP_RECENT_MAX * (8800 + NOTE_TEXT_MAX) + 64)

static int load(const char *root, struct pp_recent *l)
{
	char path[700];
	struct stat st;
	memset(l, 0, sizeof *l);
	snprintf(path, sizeof path, "%s/" PP_RECENT_LIST, root);
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return errno == ENOENT ? 0 : -1;
	if (fstat(fd, &st) != 0 || st.st_size < 0 || st.st_size > LIST_TEXT_MAX) {
		close(fd);
		return -1;
	}
	char *text = malloc((size_t)st.st_size + 1);
	ssize_t got = text ? read(fd, text, (size_t)st.st_size) : -1;
	close(fd);
	int rc = got == st.st_size ? pp_recent_parse(l, text, (size_t)got) : -1;
	free(text);
	for (int i = 0; rc == 0 && i < l->n; i++) {
		if (l->e[i].card != pp_gc_card()) continue;
		pp_path_follow(root, l->e[i].rom, sizeof l->e[i].rom);
		pp_path_follow(root, l->e[i].state, sizeof l->e[i].state);
	}
	return rc;
}

static int save(const char *root, const struct pp_recent *l)
{
	char path[700], tmp[720];
	char *text = malloc(LIST_TEXT_MAX);
	int n = text ? pp_recent_format(l, text, LIST_TEXT_MAX) : -1;
	snprintf(path, sizeof path, "%s/" PP_RECENT_DIR, root);
	if (n < 0 || (pp_mkdir_synced(path) != 0 && errno != EEXIST)) {
		free(text);
		return -1;
	}
	snprintf(path, sizeof path, "%s/" PP_RECENT_LIST, root);
	snprintf(tmp, sizeof tmp, "%s.tmp", path);
	int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	int ok = fd >= 0 && write(fd, text, (size_t)n) == n && fsync(fd) == 0;
	if (fd >= 0 && close(fd) != 0) ok = 0;
	ok = ok && pp_rename_synced(tmp, path) == 0;
	if (!ok) unlink(tmp);
	free(text);
	return ok ? 0 : -1;
}

int pp_recent_load(const char *root, struct pp_recent *l)
{
	pthread_mutex_lock(&g_lock);
	int rc = load(root, l);
	pthread_mutex_unlock(&g_lock);
	return rc;
}

int pp_recent_save(const char *root, const struct pp_recent *l)
{
	pthread_mutex_lock(&g_lock);
	int rc = save(root, l);
	pthread_mutex_unlock(&g_lock);
	return rc;
}

int pp_recent_played(const char *root, const struct pp_recent_entry *e)
{
	struct pp_recent *l = malloc(sizeof *l);
	struct pp_recent_entry *out = malloc(sizeof *out);
	int rc = -1;
	if (l && out) {
		pthread_mutex_lock(&g_lock);
		load(root, l); /* a damaged list starts again empty */
		const int before = pp_recent_find(l, e->rom, e->card);
		if (before >= 0) *out = l->e[before];
		int pushed = pp_recent_add(l, e, before >= 0 ? NULL : out) || before >= 0;
		rc = save(root, l);
		if (rc == 0 && pushed && out->frame[0] && strcmp(out->frame, e->frame)) { /* its path had another folder's name */
			char path[700];
			snprintf(path, sizeof path, "%s/" PP_RECENT_DIR "/%s", root, out->frame);
			unlink(path);
		}
		pthread_mutex_unlock(&g_lock);
	}
	free(l);
	free(out);
	return rc;
}

int pp_recent_forget(const char *root, const char *rom, pp_gc_key card)
{
	struct pp_recent *l = malloc(sizeof *l);
	int rc = -1;
	if (!l) return -1;
	pthread_mutex_lock(&g_lock);
	if (load(root, l) == 0) {
		int i = pp_recent_find(l, rom, card);
		char frame[sizeof l->e[0].frame] = "";
		if (i >= 0) snprintf(frame, sizeof frame, "%s", l->e[i].frame);
		rc = i < 0 ? 0 : pp_recent_remove(l, i) == 0 ? save(root, l) : -1;
		if (rc == 0 && frame[0]) {
			char path[700];
			snprintf(path, sizeof path, "%s/" PP_RECENT_DIR "/%s", root, frame);
			unlink(path);
		}
	}
	pthread_mutex_unlock(&g_lock);
	free(l);
	return rc;
}

void pp_recent_fill_notes(const char *root, pp_gc_key card, int (*stop)(void))
{
	struct pp_recent *l = malloc(sizeof *l), *now = malloc(sizeof *now);
	int changed[PP_RECENT_MAX] = { 0 }, any = 0;
	if (l && now && pp_recent_load(root, l) == 0) {
		for (int i = 0; i < l->n; i++) {
			const struct pp_system *sys = NULL;
			for (int k = 0; k < pp_system_count && !sys; k++)
				if (!strcmp(pp_systems[k].key, l->e[i].system)) sys = &pp_systems[k];
			if (sys && l->e[i].card == card) any |= changed[i] = pp_sn_fill(&l->e[i].note, root, sys, l->e[i].rom, stop);
		}
		pthread_mutex_lock(&g_lock);
		if (any && load(root, now) == 0) {
			for (int i = 0; i < l->n; i++) {
				const int k = changed[i] ? pp_recent_find(now, l->e[i].rom, l->e[i].card) : -1;
				if (k >= 0 && now->e[k].played_at == l->e[i].played_at) now->e[k].note = l->e[i].note;
			}
			save(root, now);
		}
		pthread_mutex_unlock(&g_lock);
	}
	free(l);
	free(now);
}
