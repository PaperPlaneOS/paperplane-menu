/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: which game in a folder has box art or a clip.
 *
 * Built by the worker after a folder is listed, from the folder's media folders only
 * (pp_listing.media_dirs): one directory read each, no per-game stat. A game's name is its
 * file name without the extension, compared in any case, as FAT does. In order, the first
 * that exists wins:
 *   picture: boxart/<game>.png, boxart/<game>.jpg, boxart/<game>.jpeg, .media/<game>.png
 *   clip:    video/<game>.mp4, .videos/<game>.mp4
 * (two common conventions, both in the game's own folder). In the Ports folder (MD_PORT_DIRS), a script none of
 * these has a picture for gets its port's own (port_art.h). */
#ifndef PP_MEDIA_INDEX_H
#define PP_MEDIA_INDEX_H

#include "listing.h"

struct pp_media_index {
	uint32_t *art;   /* per item of the listing: 1 + offset in pool of the path relative to the
	                    folder, 0 for none */
	uint32_t *video;
	char *pool;
	size_t count;    /* the listing's count */
	unsigned n_art, n_video;
};

/* dir is the folder that was listed; l its listing. 0, or -1 with nothing kept (no memory). */
int pp_media_index_build(const char *dir, const struct pp_listing *l, struct pp_media_index *out);
void pp_media_index_free(struct pp_media_index *ix);
/* The full path of an item's picture or clip in the folder dir, rel an art[] or video[] value of its index ix, into out
 * (len bytes): "" for none, or when it does not fit. */
void pp_media_index_path(const struct pp_media_index *ix, const char *dir, uint32_t rel, char *out, size_t len);

#endif
