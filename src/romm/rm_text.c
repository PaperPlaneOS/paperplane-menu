/* SPDX-License-Identifier: GPL-3.0-or-later */
/* pp-romm: addresses, names and RomM's platforms (rm_text.h). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "folders.h"
#include "rm_text.h"

int rm_url_host(const char *url, char *host, size_t cap, int *port)
{
	const char *p = strstr(url, "://");
	if (!p) return -1;
	*port = !strncmp(url, "http://", 7) ? 80 : 443;
	p += 3;
	size_t n = strcspn(p, "/:");
	if (!n || n >= cap) return -1;
	memcpy(host, p, n);
	host[n] = 0;
	if (p[n] == ':') {
		char *end;
		long v = strtol(p + n + 1, &end, 10);
		if (end == p + n + 1 || (*end && *end != '/') || v < 1 || v > 65535) return -1;
		*port = (int)v;
	}
	return 0;
}

int rm_host_is_home(const char *host)
{
	static const char *const suffix[] = { ".local", ".lan", ".home", ".home.arpa", ".internal", ".fritz.box", NULL };
	unsigned a, b, c, d;
	char more;
	if (sscanf(host, "%3u.%3u.%3u.%3u%c", &a, &b, &c, &d, &more) == 4 && strspn(host, "0123456789.") == strlen(host)) {
		if (a > 255 || b > 255 || c > 255 || d > 255) return 0;
		return a == 10 || a == 127 || (a == 172 && b >= 16 && b < 32) || (a == 192 && b == 168) || (a == 169 && b == 254) ||
		       (a == 100 && b >= 64 && b < 128);
	}
	if (!strchr(host, '.')) return host[0] && strspn(host, "0123456789") != strlen(host);
	const size_t n = strlen(host);
	for (int i = 0; suffix[i]; i++) {
		const size_t k = strlen(suffix[i]);
		if (n > k && !strcasecmp(host + n - k, suffix[i])) return 1;
	}
	return 0;
}

int rm_url_read(const char *typed, char *out, size_t cap, int *guessed)
{
	char t[RM_URL_MAX + 1], host[RM_URL_MAX];
	int port;
	*guessed = 0;
	out[0] = 0;
	while (*typed == ' ') typed++;
	size_t n = strlen(typed);
	while (n && (typed[n - 1] == ' ' || typed[n - 1] == '/')) n--;
	if (!n || n >= sizeof t - 8) return -1;
	memcpy(t, typed, n);
	t[n] = 0;
	for (const char *p = t; *p; p++)
		if ((unsigned char)*p <= ' ' || strchr("@\"\\?#<>", *p) || (unsigned char)*p > 126) return -1;
	char *rest = strstr(t, "://");
	int plain = 0;
	if (rest) {
		*rest = 0;
		rest += 3;
		if (!strcasecmp(t, "http")) plain = 1;
		else if (strcasecmp(t, "https")) return -1;
	} else {
		char probe[RM_URL_MAX + 16];
		rest = t;
		snprintf(probe, sizeof probe, "http://%s", rest);
		if (rm_url_host(probe, host, sizeof host, &port)) return -1;
		plain = rm_host_is_home(host);
		*guessed = 1;
	}
	if ((size_t)snprintf(out, cap, "%s://%s", plain ? "http" : "https", rest) >= cap || rm_url_host(out, host, sizeof host, &port)) {
		out[0] = 0;
		return -1;
	}
	return 0;
}

/* RomM's names that are neither ES-DE's nor another system's folder (folders.h), by the system's key. */
static const struct { const char *slug, *key; } g_slugs[] = {
	{ "game-boy-advance", "GBA" }, { "game-boy-color", "GBC" }, { "game-boy", "GB" }, { "super-gb", "SGB" },
	{ "nes", "NES" }, { "famicom", "NES" }, { "fds", "NES" }, { "family-computer-disk-system", "NES" },
	{ "snes", "SNES" }, { "sfam", "SNES" }, { "super-famicom", "SNES" }, { "n64", "N64" }, { "nintendo-64", "N64" },
	{ "genesis", "MD" }, { "genesis-slash-megadrive", "MD" }, { "sega-mega-drive-slash-genesis", "MD" },
	{ "sms", "SMS" }, { "sega-master-system-slash-mark-iii", "SMS" }, { "sega-master-system", "SMS" },
	{ "gamegear", "GG" }, { "game-gear", "GG" }, { "sega-game-gear", "GG" }, { "sg1000", "SG1000" }, { "sg-1000", "SG1000" },
	{ "segacd", "SEGACD" }, { "sega-cd", "SEGACD" }, { "sega32", "32X" }, { "sega-32x", "32X" },
	{ "dc", "DC" }, { "psx", "PS" }, { "ps", "PS" }, { "ps1", "PS" }, { "playstation", "PS" }, { "psp", "PSP" },
	{ "tg16", "PCE" }, { "turbografx16--1", "PCE" }, { "turbografx-16-slash-pc-engine", "PCE" }, { "turbografx-cd", "PCE" },
	{ "arcade", "ARCADE" }, { "mame", "ARCADE" }, { "cps", "ARCADE" }, { "cps1", "ARCADE" }, { "cps2", "ARCADE" }, { "cps3", "ARCADE" }, { "neogeoaes", "NEOGEO" }, { "neogeomvs", "NEOGEO" }, { "neo-geo-pocket", "NGP" },
	{ "neo-geo-pocket-color", "NGPC" }, { "wonderswan-color", "WSC" }, { "wonderswan", "WS" }, { "supervision", "SUPA" },
	{ "watara-slash-quickshot-supervision", "SUPA" }, { "atari2600", "A2600" }, { "lynx", "LYNX" }, { "atari-lynx", "LYNX" },
	{ "pokemon-mini", "PKM" }, { "pico-8", "PICO8" }, { "pico", "PICO8" },
};

static const struct pp_system *by_slug(const char *slug)
{
	for (size_t i = 0; i < sizeof g_slugs / sizeof g_slugs[0]; i++) {
		if (strcasecmp(g_slugs[i].slug, slug)) continue;
		for (int s = 0; s < pp_system_count; s++)
			if (!strcmp(pp_systems[s].key, g_slugs[i].key)) return &pp_systems[s];
	}
	return NULL;
}

const struct pp_system *rm_system(const char *fs_slug, const char *slug)
{
	/* the page's name first: the server may have any folder under it (its config's platform bindings) */
	const struct pp_system *s = by_slug(slug);
	if (!s) s = by_slug(fs_slug);
	if (!s && fs_slug[0]) s = pp_folder_system(fs_slug, strlen(fs_slug));
	if (!s && slug[0]) s = pp_folder_system(slug, strlen(slug));
	return s && !(s->flags & PP_SYS_F_PORTS) ? s : NULL;
}

int rm_file_name(const char *name, char *out, size_t cap)
{
	size_t n = strlen(name);
	out[0] = 0;
	while (n && (name[n - 1] == ' ' || name[n - 1] == '.')) n--; /* FAT drops them */
	if (!n || n >= cap || n > 240 || name[0] == '.') return -1;
	for (size_t i = 0; i < n; i++) out[i] = (unsigned char)name[i] < 32 || strchr("/\\:*?\"<>|", name[i]) ? '_' : name[i];
	out[n] = 0;
	return 0;
}

void rm_bios_name(const char *name, char *out, size_t cap)
{
	static const char *const known[] = {
		"bios_CD_U.bin", "bios_CD_E.bin", "bios_CD_J.bin", "syscard1.pce", "syscard2.pce", "syscard3.pce", "gexpress.pce",
		"neogeo.zip", "disksys.rom", "dc_boot.bin", "dc_flash.bin", "lynxboot.img", "gba_bios.bin", "gb_bios.bin",
		"gbc_bios.bin", "sgb_bios.bin", "bios.min", "psxonpsp660.bin", "ps1_rom.bin", NULL
	};
	snprintf(out, cap, "%s", name);
	for (int i = 0; known[i]; i++)
		if (!strcasecmp(known[i], name)) {
			snprintf(out, cap, "%s", known[i]);
			return;
		}
	if (strncasecmp(name, "scph", 4) || !rm_has_ext(name, (const char *const[]){ "bin", NULL })) return;
	const char *digits = name + 4 + (name[4] == '-' || name[4] == '_' || name[4] == ' ');
	if (strspn(digits, "0123456789") + 4 == strlen(digits)) snprintf(out, cap, "scph%.*s.bin", (int)strlen(digits) - 4, digits);
}

int rm_has_ext(const char *name, const char *const *exts)
{
	const char *dot = strrchr(name, '.');
	if (!dot || dot == name) return 0;
	for (int i = 0; exts && exts[i]; i++)
		if (!strcasecmp(dot + 1, exts[i])) return 1;
	return 0;
}

int rm_is_disc(const char *name)
{
	return rm_has_ext(name, (const char *const[]){ "cue", "chd", "ccd", "gdi", "cdi", "pbp", "iso", "toc", NULL });
}
