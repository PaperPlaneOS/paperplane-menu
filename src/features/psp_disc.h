/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: a PSP game's disc id, the start of its save folders' names (Saves/PSP/SAVEDATA/ULUS10041...). */
#ifndef PP_PSP_DISC_H
#define PP_PSP_DISC_H

#define PP_PSP_DISC_LEN 10

/* DISC_ID from the PARAM.SFO of an .iso, a .cso or a .pbp, a few small reads. 0, or -1 with id "" (another format, a
 * damaged file, an id that is not four letters and five digits, as homebrew's may be). */
int pp_psp_disc_id(const char *path, char id[PP_PSP_DISC_LEN]);

#endif
