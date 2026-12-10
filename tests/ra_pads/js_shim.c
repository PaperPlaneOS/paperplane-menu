/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu tests: fake joystick nodes for RetroArch's linuxraw (tests/smoke_retroarch_pads.sh), loaded with
 * LD_PRELOAD in the test's container only.
 *
 * linuxraw (RetroArch 1.22.2 input/drivers_joypad/linuxraw_joypad.c) opens /dev/input/jsN, reads struct js_event from
 * it, asks its name with JSIOCGNAME and watches /dev/input with inotify for jsN made or removed. Here /dev/input/jsN
 * is $PP_FAKE_JS/jsN (a FIFO the test writes js_event records into), its name is the text of $PP_FAKE_JS/names/jsN,
 * and the watch is on $PP_FAKE_JS, so the test makes a pad appear (mkfifo) and go (rm) as the kernel's joydev does.
 * Every other path and request goes to the C library as it is. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <unistd.h>

#define JS_PREFIX "/dev/input/js"
#define MAX_FD 1024
static signed char g_js[MAX_FD]; /* fd -> js number + 1 (0: not the shim's) */

static const char *fake_dir(void)
{
	const char *d = getenv("PP_FAKE_JS");
	return d && *d ? d : NULL;
}

/* The shim's path for a /dev/input/jsN path, or NULL. *n: N. */
static const char *map(const char *path, char *out, size_t cap, int *n)
{
	const char *d = fake_dir();
	if (!d || !path || strncmp(path, JS_PREFIX, sizeof JS_PREFIX - 1)) return NULL;
	char *end;
	long v = strtol(path + sizeof JS_PREFIX - 1, &end, 10);
	if (*end || v < 0 || v > 99) return NULL;
	snprintf(out, cap, "%s/js%ld", d, v);
	*n = (int)v;
	return out;
}

static int track(int fd, int n)
{
	if (fd >= 0 && fd < MAX_FD) g_js[fd] = (signed char)(n + 1);
	return fd;
}

static int open_any(const char *path, int flags, mode_t mode, int at, int dirfd, const char *sym)
{
	char buf[512];
	int n = -1;
	const char *p = map(path, buf, sizeof buf, &n);
	if (at) {
		int (*real)(int, const char *, int, ...) = (int (*)(int, const char *, int, ...))dlsym(RTLD_NEXT, sym);
		int fd = real(dirfd, p ? p : path, flags, mode);
		return p ? track(fd, n) : (fd >= 0 && fd < MAX_FD ? (g_js[fd] = 0, fd) : fd);
	}
	int (*real)(const char *, int, ...) = (int (*)(const char *, int, ...))dlsym(RTLD_NEXT, sym);
	int fd = real(p ? p : path, flags, mode);
	return p ? track(fd, n) : (fd >= 0 && fd < MAX_FD ? (g_js[fd] = 0, fd) : fd);
}

#define MODE_ARG(flags) \
	mode_t mode = 0; \
	if ((flags) & (O_CREAT | O_TMPFILE)) { va_list ap; va_start(ap, flags); mode = (mode_t)va_arg(ap, int); va_end(ap); }

int open(const char *path, int flags, ...) { MODE_ARG(flags); return open_any(path, flags, mode, 0, 0, "open"); }
int open64(const char *path, int flags, ...) { MODE_ARG(flags); return open_any(path, flags, mode, 0, 0, "open64"); }
int openat(int dirfd, const char *path, int flags, ...) { MODE_ARG(flags); return open_any(path, flags, mode, 1, dirfd, "openat"); }
int openat64(int dirfd, const char *path, int flags, ...) { MODE_ARG(flags); return open_any(path, flags, mode, 1, dirfd, "openat64"); }

int access(const char *path, int how)
{
	char buf[512];
	int n;
	const char *p = map(path, buf, sizeof buf, &n);
	int (*real)(const char *, int) = (int (*)(const char *, int))dlsym(RTLD_NEXT, "access");
	return real(p ? p : path, how);
}

int inotify_add_watch(int fd, const char *path, uint32_t mask)
{
	const char *d = fake_dir();
	int (*real)(int, const char *, uint32_t) = (int (*)(int, const char *, uint32_t))dlsym(RTLD_NEXT, "inotify_add_watch");
	return real(fd, d && path && !strcmp(path, "/dev/input") ? d : path, mask);
}

int close(int fd)
{
	int (*real)(int) = (int (*)(int))dlsym(RTLD_NEXT, "close");
	if (fd >= 0 && fd < MAX_FD) g_js[fd] = 0;
	return real(fd);
}

/* JSIOCGNAME(len): _IOC(_IOC_READ, 'j', 0x13, len). */
int ioctl(int fd, unsigned long req, ...)
{
	va_list ap;
	va_start(ap, req);
	void *arg = va_arg(ap, void *);
	va_end(ap);
	if (fd >= 0 && fd < MAX_FD && g_js[fd] && _IOC_TYPE(req) == 'j' && _IOC_NR(req) == 0x13 && _IOC_DIR(req) == _IOC_READ) {
		char path[512], name[128];
		size_t cap = _IOC_SIZE(req);
		snprintf(path, sizeof path, "%s/names/js%d", fake_dir(), g_js[fd] - 1);
		FILE *f = fopen(path, "r");
		size_t got = f ? fread(name, 1, sizeof name - 1, f) : 0;
		if (f) fclose(f);
		name[got] = 0;
		name[strcspn(name, "\n")] = 0;
		if (!cap) return 0;
		snprintf((char *)arg, cap, "%s", name);
		return (int)strlen((char *)arg) + 1;
	}
	int (*real)(int, unsigned long, ...) = (int (*)(int, unsigned long, ...))dlsym(RTLD_NEXT, "ioctl");
	return real(fd, req, arg);
}
