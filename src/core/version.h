/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the version a program is built from.
 *
 * The build passes PP_VERSION (the commit, scripts/build_menu.sh and scripts/build_media.sh). The program keeps it
 * behind a fixed prefix, PP_VERSION_PREFIX, so that the host's packaging check (scripts/buildstamp.py) reads it back
 * from the built file and refuses programs built from different trees. The program shows, logs and reports only the
 * part after the prefix (PP_VERSION_TEXT). Included by one file of each program: pp-menu's main.c, pp-media's
 * pp_media.c, ppthemec's main.c, pp-scrape's pp_scrape.c,
 * pp-raproxy's pp_raproxy.c, pp-romm's pp_romm.c. */
#ifndef PP_VERSION_H
#define PP_VERSION_H

#ifndef PP_VERSION
#define PP_VERSION "unknown"
#endif

#define PP_VERSION_PREFIX "pp-version="
static const char pp_version_tag[] = PP_VERSION_PREFIX PP_VERSION;
#define PP_VERSION_TEXT (pp_version_tag + sizeof PP_VERSION_PREFIX - 1)

#endif
