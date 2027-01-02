/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the device's facts, read at run time (device_facts.h). */
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "device_facts.h"
#include "pp.h"

/* The built-in values: each chip's built-in device's, generated from PaperPlane's device data
 * (scripts/gen_device_facts.py). pp_cap starts with the RK3326's; main.c sets the chip's once the chip is found, before
 * the first frame. */
#include "device_facts_default.h"
static const struct pp_facts g_builtin_rk3326 = PP_FACTS_DEFAULT_RK3326, g_builtin_h700 = PP_FACTS_DEFAULT_H700;

struct pp_facts pp_cap = PP_FACTS_DEFAULT_RK3326;

void pp_facts_default(struct pp_facts *f) { *f = pp_on_allwinner() ? g_builtin_h700 : g_builtin_rk3326; }

/* The file is a few kilobytes (a fixed list of keys); one this size or larger is not used at all. */
#define FACTS_MAX 16384

static int is_lower_word(char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'; }
static int is_entry(char c)
{
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '.' || c == ':'
	       || c == '-';
}
static int is_file(char c) { return (c >= 'a' && c <= 'z') || c == '_'; }

/* PaperPlane's patterns (common.py DEVICE_FACT_KEYS): PP_GPU_MODULES "" or 1..16 words of [a-z0-9_]{1,40}
 * one space apart; PP_RECORD_SUPPLIES "" or 1..16 words [A-Za-z0-9_.:-]{1,40}/[a-z_]{1,32} one space apart. */
static int words_ok(const char *v, size_t n, int supplies)
{
	if (!n) return 1;
	size_t i = 0;
	for (int w = 0; w < 16; w++) {
		size_t a = i;
		if (supplies) {
			while (i < n && is_entry(v[i])) i++;
			if (i == a || i - a > 40 || i >= n || v[i] != '/') return 0;
			size_t b = ++i;
			while (i < n && is_file(v[i])) i++;
			if (i == b || i - b > 32) return 0;
		} else {
			while (i < n && is_lower_word(v[i])) i++;
			if (i == a || i - a > 40) return 0;
		}
		if (i == n) return 1;
		if (v[i] != ' ') return 0;
		i++;
	}
	return 0;
}

static int set_flag(int *out, const char *v, size_t n)
{
	if (n != 1 || (v[0] != '0' && v[0] != '1')) return 0;
	*out = v[0] == '1';
	return 1;
}

/* PaperPlane's pattern: "" (not given: the value stays) or 0 to 4. */
static int set_sticks(int *out, const char *v, size_t n)
{
	if (n != 1 || v[0] < '0' || v[0] > '4') return 0;
	*out = v[0] - '0';
	return 1;
}

/* PaperPlane's pattern: 1, 2 or 3 (the step's index 0, 1, 2). */
static int set_text_step(int *out, const char *v, size_t n)
{
	if (n != 1 || v[0] < '1' || v[0] > '3') return 0;
	*out = v[0] - '1';
	return 1;
}

/* PaperPlane's pattern: "" (none) or 128, 512, 1000 or 2000. */
static int set_hold(int *out, const char *v, size_t n)
{
	static const char *const ms[] = { "", "128", "512", "1000", "2000" };
	for (size_t i = 0; i < sizeof ms / sizeof ms[0]; i++)
		if (n == strlen(ms[i]) && !strncmp(v, ms[i], n)) {
			*out = n ? atoi(ms[i]) : 0;
			return 1;
		}
	return 0;
}

/* PaperPlane's pattern: [A-Za-z0-9][A-Za-z0-9 .+-]{0,39}. */
static int set_name(char *out, const char *v, size_t n)
{
	if (n < 1 || n > 40 || n >= sizeof pp_cap.device_name) return 0;
	for (size_t i = 0; i < n; i++) {
		char c = v[i];
		int alnum = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
		if (!alnum && (i == 0 || (c != ' ' && c != '.' && c != '+' && c != '-'))) return 0;
	}
	memcpy(out, v, n);
	out[n] = 0;
	return 1;
}

/* PaperPlane's pattern: [A-Za-z0-9_][A-Za-z0-9 _.,:+-]{0,63}; empty is not set (the built-in name stays). */
static int set_joypad(char *out, const char *v, size_t n)
{
	if (n < 1 || n > 64 || n >= sizeof pp_cap.joypad) return 0;
	for (size_t i = 0; i < n; i++) {
		char c = v[i];
		int word = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
		if (!word && (i == 0 || !strchr(" .,:+-", c))) return 0;
	}
	memcpy(out, v, n);
	out[n] = 0;
	return 1;
}

static int set_words(int *out, const char *v, size_t n, int supplies)
{
	if (!words_ok(v, n, supplies)) return 0;
	*out = n > 0;
	return 1;
}

/* One line, without its newline. 1 if it set a fact. */
static int apply(struct pp_facts *f, const char *line, size_t len)
{
	size_t k = 0;
	if (len < 3 || strncmp(line, "PP_", 3)) return 0;
	while (k < len && ((line[k] >= 'A' && line[k] <= 'Z') || (line[k] >= '0' && line[k] <= '9') || line[k] == '_')) k++;
	if (k + 3 > len || line[k] != '=' || line[k + 1] != '\'' || line[len - 1] != '\'') return 0;
	const char *v = line + k + 2;
	size_t n = len - k - 3;
	if (memchr(v, '\'', n)) return 0;
#define KEY(name) (k == sizeof name - 1 && !strncmp(line, name, k))
	if (KEY("PP_CAP_LID")) return set_flag(&f->lid, v, n);
	if (KEY("PP_CAP_JACK_SPEAKER")) return set_flag(&f->jack_speaker, v, n);
	if (KEY("PP_CAP_SLEEP_ON_CHARGER")) return set_flag(&f->sleep_on_charger, v, n);
	if (KEY("PP_CAP_READAHEAD")) return set_flag(&f->readahead, v, n);
	if (KEY("PP_CAP_SPEAKER_WARMUP")) return set_flag(&f->speaker_warmup, v, n);
	if (KEY("PP_CAP_TEXT_MENU")) return set_flag(&f->text_menu, v, n);
	if (KEY("PP_CAP_WIFI")) return set_flag(&f->wifi, v, n);
	if (KEY("PP_CAP_HDMI")) return set_flag(&f->hdmi, v, n);
	if (KEY("PP_CAP_BLUETOOTH")) return set_flag(&f->bluetooth, v, n);
	if (KEY("PP_CAP_STICKS")) return set_sticks(&f->sticks, v, n);
	if (KEY("PP_TEXT_SIZE")) return set_text_step(&f->text_step, v, n);
	if (KEY("PP_POWER_ON_HOLD_MS")) return set_hold(&f->power_on_hold_ms, v, n);
	if (KEY("PP_DEVICE_NAME")) return set_name(f->device_name, v, n);
	if (KEY("PP_INPUT_JOYPAD")) return set_joypad(f->joypad, v, n);
	if (KEY("PP_GPU_MODULES")) return set_words(&f->gpu_modules, v, n, 0);
	if (KEY("PP_RECORD_SUPPLIES")) return set_words(&f->record_supplies, v, n, 1);
#undef KEY
	return 0;
}

int pp_facts_parse(const char *text, struct pp_facts *f)
{
	int set = 0;
	for (const char *p = text; p && *p;) {
		const char *nl = strchr(p, '\n');
		size_t len = nl ? (size_t)(nl - p) : strlen(p);
		set += apply(f, p, len);
		p = nl ? nl + 1 : NULL;
	}
	return set;
}

void pp_facts_read(void)
{
#ifdef PP_HOST
	const char *path = getenv("PP_DEVICE_FACTS"); /* host tests only: no file without it */
	if (!path) return;
#else
	const char *path = "/etc/paperplane-device";
#endif
	static char buf[FACTS_MAX];
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return;
	size_t got = 0;
	for (;;) {
		ssize_t n = read(fd, buf + got, sizeof buf - got);
		if (n <= 0) break;
		got += (size_t)n;
		if (got == sizeof buf) break;
	}
	close(fd);
	if (got == sizeof buf) return; /* too large: not this file's form */
	buf[got] = 0;
	if (memchr(buf, 0, got)) return; /* a NUL byte: not this file's form either */
	pp_facts_parse(buf, &pp_cap);
}
