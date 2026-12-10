/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Unit tests: the catalogue reader and T() (lang.h). */
#include "lang.h"
#include "unit.h"

/* A little-endian MO file of n entries (keys already in strcmp order), each key and value with its own length (a
 * plural's forms joined by NULs), into buf; its size. */
struct ent { const char *k; size_t kl; const char *v; size_t vl; };
static size_t mo_make(char *buf, const struct ent *e, unsigned n)
{
	uint32_t *w = (uint32_t *)buf;
	size_t at = 28 + 16 * (size_t)n;
	w[0] = 0x950412de; w[1] = 0; w[2] = n; w[3] = 28; w[4] = 28 + 8 * n; w[5] = 0; w[6] = (uint32_t)at;
	for (unsigned i = 0; i < n; i++) {
		w[7 + 2 * i] = (uint32_t)e[i].kl;
		w[7 + 2 * i + 1] = (uint32_t)at;
		memcpy(buf + at, e[i].k, e[i].kl + 1);
		at += e[i].kl + 1;
	}
	for (unsigned i = 0; i < n; i++) {
		w[7 + 2 * n + 2 * i] = (uint32_t)e[i].vl;
		w[7 + 2 * n + 2 * i + 1] = (uint32_t)at;
		memcpy(buf + at, e[i].v, e[i].vl + 1);
		at += e[i].vl + 1;
	}
	return at;
}
#define E(k, v) { k, sizeof k - 1, v, sizeof v - 1 }

void test_lang(void)
{
	static char buf[4096] __attribute__((aligned(4)));
	const struct ent ents[] = {
		E("", "Plural-Forms: nplurals=2; plural=(n > 1);\n"),
		E("%d game\0%d games", "%d jogo\0%d jogos"),
		E("Back", "Voltar"),
		E("Power\004Off", "Desligar"),
		E("Sync %s from %s?", "¿Sincronizar desde %2$s: %1$s?"),
		E("Used by %s", "Usado por %d"), /* a conversion that differs: not used */
		E("Volume", ""),                 /* empty: not used */
	};
	size_t size = mo_make(buf, ents, sizeof ents / sizeof ents[0]);
	struct pp_mo mo;
	CHECK(pp_mo_open(&mo, buf, size, PP_LANG_PT) == 0);
	CHECK_EQ(mo.n, 7);

	/* English: the key itself, no catalogue. */
	pp_lang_set_catalogue(NULL, PP_LANG_EN);
	const char *back = "Back";
	CHECK(T(back) == back);
	CHECK_STR(TN("%d game", "%d games", 1), "%d game");
	CHECK_STR(TN("%d game", "%d games", 0), "%d games");
	CHECK_STR(TC("Power", "Off"), "Off");

	pp_lang_set_catalogue(&mo, PP_LANG_PT);
	CHECK_STR(T("Back"), "Voltar");
	CHECK_STR(T("Not in it"), "Not in it");
	CHECK_STR(T("Volume"), "Volume");
	CHECK_STR(T("Used by %s"), "Used by %s");
	CHECK_STR(T("Sync %s from %s?"), "¿Sincronizar desde %2$s: %1$s?");
	char out[64];
	snprintf(out, sizeof out, T("Sync %s from %s?"), "Saves", "PC");
	CHECK_STR(out, "¿Sincronizar desde PC: Saves?");
	/* Brazilian Portuguese: 0 and 1 are singular. */
	CHECK_STR(TN("%d game", "%d games", 0), "%d jogo");
	CHECK_STR(TN("%d game", "%d games", 1), "%d jogo");
	CHECK_STR(TN("%d game", "%d games", 2), "%d jogos");
	CHECK_STR(TC("Power", "Off"), "Desligar");
	CHECK_STR(T("Off"), "Off"); /* the context's entry only with its context */
	/* Spanish's rule: 0 is plural. */
	mo.lang = PP_LANG_ES;
	CHECK_STR(TN("%d game", "%d games", 0), "%d jogos");
	pp_lang_set_catalogue(NULL, PP_LANG_EN);

	/* Refused: a bad magic, keys out of order, an entry past the end. */
	struct pp_mo bad;
	char copy[4096] __attribute__((aligned(4)));
	memcpy(copy, buf, size);
	copy[0] ^= 1;
	CHECK(pp_mo_open(&bad, copy, size, PP_LANG_ES) < 0);
	const struct ent unsorted[] = { E("b", "x"), E("a", "y") };
	size_t us = mo_make(copy, unsorted, 2);
	CHECK(pp_mo_open(&bad, copy, us, PP_LANG_ES) < 0);
	CHECK(pp_mo_open(&bad, buf, size - 4, PP_LANG_ES) < 0);
	CHECK(pp_mo_open(&bad, buf, 20, PP_LANG_ES) < 0);

	/* printf conversions compared by argument. */
	CHECK(pp_fmt_same("%s %u of %zu %s", "%1$s %2$u de %3$zu %4$s"));
	CHECK(pp_fmt_same("%s %u of %zu", "%3$zu: %1$s %2$u"));
	CHECK(!pp_fmt_same("%s %u", "%u %s"));
	CHECK(pp_fmt_same("%d%%", "%d %%"));
	CHECK(!pp_fmt_same("%lld MB", "%d MB"));
	CHECK(!pp_fmt_same("%1$s %s", "%1$s %s"));
	CHECK(!pp_fmt_same("%s", "%2$s"));
	CHECK(pp_fmt_same("Forget %.*s?", "¿Olvidar %.*s?"));
	CHECK(!pp_fmt_same("Forget %.*s?", "¿Olvidar %s?"));
	CHECK(!pp_fmt_same("%.*s", "%1$.*s"));

	/* The languages: codes and names. */
	CHECK_EQ(pp_lang_find("es"), PP_LANG_ES);
	CHECK_EQ(pp_lang_find("pt"), PP_LANG_PT);
	CHECK_EQ(pp_lang_find("en"), PP_LANG_EN);
	CHECK_EQ(pp_lang_find("zz"), -1);
	CHECK_STR(pp_langs[PP_LANG_ES].name, "Español");
}
