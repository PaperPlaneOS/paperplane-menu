/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the pictures PortMaster's ports bring, for the Ports list.
 *
 * Roms/PORTS holds the scripts the list shows and one folder per port. A port's folder has port.json (PortMaster's
 * format 4: "items" names the port's scripts and its folder, "attr"."image" its pictures) and gameinfo.xml
 * (EmulationStation's gamelist: <path>./<script></path>, <image>./<folder>/<picture></image>). For each script still
 * without a picture (media_index.h: the user's own box art comes first), in order, the first file that exists:
 *   1. <folder>/cover.png, where <folder> holds a port.json whose "items" names the script;
 *   2. that port.json's "covers" in their order, then its "cover";
 *   3. its "screenshot", then <folder>/screenshot.png, <folder>/screenshot.jpg;
 *   4. for a script no port.json names: the <image> of its <game> in a gameinfo.xml, then cover.png, screenshot.png
 *      and screenshot.jpg in that gameinfo.xml's folder. Only the gameinfo.xml files that can name such a script are
 *      read: those of folders without a usable port.json, and of ports whose port.json has "items_opt" (scripts
 *      outside "items").
 * The files are data from the internet: each is read at most once, up to PP_PORT_FILE_MAX bytes (a larger one is
 * left out), parsed with bounded depth and lengths, and a file that does not parse is treated as missing. A picture
 * is a relative path inside Roms/PORTS (pp_port_rel_ok); it is used only if lstat finds a regular file there.
 * Matching ignores case, as FAT does. */
#ifndef PP_PORT_ART_H
#define PP_PORT_ART_H

#include <stddef.h>
#include <stdint.h>
#include "listing.h"

#define PP_PORT_FILE_MAX (256u * 1024u)
#define PP_PORT_NAME_MAX 256  /* a name or path from port.json or gameinfo.xml, with its NUL */
#define PP_PORT_ITEMS_MAX 16
#define PP_PORT_COVERS_MAX 8

/* What the list needs from a port.json. Entries that do not fit (too many, too long, not strings) are left out. */
struct pp_port_json {
	char items[PP_PORT_ITEMS_MAX][PP_PORT_NAME_MAX];
	unsigned n_items;
	char covers[PP_PORT_COVERS_MAX][PP_PORT_NAME_MAX]; /* "covers", then "cover" */
	unsigned n_covers;
	char screenshot[PP_PORT_NAME_MAX];                 /* "" for none */
	int has_opt;                                       /* "items_opt" lists at least one entry */
};

/* text (len bytes, no NUL needed) as port.json. 0, or -1 when it is not valid JSON with an object at the top (out
 * then holds nothing usable). Pure. */
int pp_port_json_parse(const char *text, size_t len, struct pp_port_json *out);

/* rel with any leading "./" removed, when it is a picture path the list may use: relative, no empty, "." or ".."
 * part, no backslash or control character, ending in .png, .jpg or .jpeg (any case). NULL otherwise. Pure. */
const char *pp_port_rel_ok(const char *rel);

/* gameinfo.xml's text: calls game(ctx, path, image) for each <game> with both, each entity-decoded, trimmed and with
 * "./" removed; stops when game returns nonzero. Pure. */
void pp_port_gameinfo_scan(const char *text, size_t len, int (*game)(void *ctx, const char *path, const char *image),
                           void *ctx);

/* dir: the Ports folder; l: its listing. For each script (a file item) with have[i] == 0 (have may be NULL: every
 * script), the picture above: found(ctx, i, rel) with rel relative to dir. Returns how many were found, or -1 when
 * found returned nonzero or memory ran out (what was found until then stays found). */
int pp_port_art_find(const char *dir, const struct pp_listing *l, const uint32_t *have,
                     int (*found)(void *ctx, size_t item, const char *rel), void *ctx);

#endif
