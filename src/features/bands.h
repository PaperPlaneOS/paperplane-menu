/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: a piece of drawing split into parts that run at once on the CPU's cores (Flip's turned carts and
 * pictures, flip.h). The parts must write apart (each its own columns or rows), so the result is the same bytes
 * however they are shared out. UI thread only. */
#ifndef PP_BANDS_H
#define PP_BANDS_H

/* At most this many threads run the parts: the calling one and up to BANDS_MAX - 1 helpers. */
#define BANDS_MAX 4

/* fn(arg, part) for every part 0..parts-1, each once; the calling thread and the helpers (started on first use, one
 * fewer than the online cores, at most BANDS_MAX - 1) take the parts in order as each comes free. Returns once every
 * part is done and no helper still holds fn or arg. Without helpers (one core, or none could be started) the parts run
 * here in turn. Never called from fn. */
void bands_run(void (*fn)(void *arg, int part), void *arg, int parts);

#endif
