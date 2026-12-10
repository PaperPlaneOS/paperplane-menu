/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the language of the menu's text.
 *
 * The English text is the key, gettext style: T("Back") is the text in the language in force, the English itself
 * when no catalogue is loaded (English, or a catalogue that could not be read) or when the catalogue has no entry for
 * it. English loads nothing and opens no file: T() is then one load and a compare.
 *
 * Catalogues are GNU MO files (little-endian, revision 0), one per language: PP_LANG_DIR/<code>.mo, built from
 * lang/<code>.po by scripts/lang_mo.py. A catalogue is read whole into memory when its language is first used and is
 * kept until the menu exits, so a pointer T() returned stays valid after the language changes, on any thread.
 *
 * Markers, all read by scripts/lang_pot.py into lang/menu.pot:
 *   T("text")                 the text now
 *   N_("text")                the text itself, marked for the catalogue: a table's entry, T() where it is drawn
 *   TN("one", "other", n)     the plural form for n (the language's rule)
 *   TC("context", "text")     the same English text with another meaning, told apart by the context
 *   NC_("context", "text")    TC's marker, for a table's entry; TC() where drawn
 * Only string literals go inside a marker. A translation keeps the English text's printf conversions, in the same
 * order or numbered (%1$s); an entry whose conversions differ is not used (its English shows). */
#ifndef PP_LANG_H
#define PP_LANG_H

#include <stddef.h>

/* The languages offered, in the order the language list and Settings show them. A new language adds its row here,
 * its catalogue lang/<code>.po and its plural rule (lang.c plural_index). */
enum pp_lang { PP_LANG_EN, PP_LANG_ES, PP_LANG_PT, PP_LANG_ZH, PP_LANG_COUNT };
struct pp_lang_info {
	const char *code; /* settings.txt's language= and the catalogue's name: <code>.mo */
	const char *name; /* in its own language: what the list and Settings show, never translated (Chinese's glyphs are
	                   * built into the menu: cjk.h) */
};
extern const struct pp_lang_info pp_langs[PP_LANG_COUNT];
/* The language with this code, or -1. */
int pp_lang_find(const char *code);

/* The catalogues' folder on the image (scripts/make_frontend.py); PP_LANG_DIR on the host. */
#define PP_LANG_DIR "/frontend/paperplane/lang"

/* Whether lang's catalogue is on the image (English: always). One access() a language: the first start's language
 * list (ui.c) shows only on an image with another language. */
int pp_lang_available(int lang);
/* The language in force (enum pp_lang): English until pp_lang_use. */
int pp_lang_current(void);
/* Makes lang the language in force: English at once; another its catalogue, read now from PP_LANG_DIR the first time.
 * 0, or -1 when the catalogue cannot be read or is refused: English is then in force. Logged ("language"). */
int pp_lang_use(int lang);

const char *pp_tr(const char *en) __attribute__((format_arg(1)));
const char *pp_trn(const char *one, const char *other, unsigned long n) __attribute__((format_arg(1), format_arg(2)));
const char *pp_trc(const char *ctx, const char *en) __attribute__((format_arg(2)));
#define T(s) pp_tr(s)
#define TN(one, other, n) pp_trn(one, other, n)
#define TC(ctx, s) pp_trc(ctx, s)
#define N_(s) s
#define NC_(ctx, s) s

/* Pure (unit tests). A catalogue held in memory: the MO file's bytes, checked by pp_mo_open. */
struct pp_mo {
	const char *data;
	size_t size;
	unsigned n;          /* entries */
	unsigned orig, tr;   /* the tables' offsets */
	int lang;            /* enum pp_lang: its plural rule */
};
/* data (size bytes, kept by the caller) as a catalogue for lang: 0, or -1 for a file that is not a little-endian MO
 * file, whose entries run outside it or are not NUL-terminated, or whose keys are not in strcmp order. */
int pp_mo_open(struct pp_mo *mo, const char *data, size_t size, int lang);
/* The translation of key (a context's key is "context\004text"), its plural form for n when plural is set, or NULL
 * when there is none or its printf conversions differ from the key's. */
const char *pp_mo_find(const struct pp_mo *mo, const char *key, int plural, unsigned long n);
/* Whether a and b have the same printf conversions for the same arguments (b may number them: %2$s). */
int pp_fmt_same(const char *a, const char *b);
/* The catalogue in force (NULL: English), and setting it directly (tests, and the host's layout rules comparing a
 * text with its English). */
const struct pp_mo *pp_lang_catalogue(void);
void pp_lang_set_catalogue(const struct pp_mo *mo, int lang);

#endif
