/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Unit tests: RomM: addresses, names and platforms (rm_text.h), .local names (rm_mdns.h), the menu's side (romm.h). */
#include <stdlib.h>

#include "rm_mdns.h"
#include "rm_text.h"
#include "romm.h"
#include "unit.h"

void test_romm_address(void)
{
	static const struct { const char *typed, *url; int guessed; } ok[] = {
		{ "192.168.1.5:8080", "http://192.168.1.5:8080", 1 }, { " nas.local:7676/ ", "http://nas.local:7676", 1 },
		{ "nas", "http://nas", 1 }, { "romm.example.com", "https://romm.example.com", 1 }, { "172.32.0.1", "https://172.32.0.1", 1 },
		{ "100.64.0.1", "http://100.64.0.1", 1 }, { "HTTPS://nas.local", "https://nas.local", 0 }, { "http://a.b/romm/", "http://a.b/romm", 0 },
	};
	static const char *const bad[] = { "", "  ", "ftp://nas", "me:pw@nas", "nas:", "nas:0", "nas:99999", "nas:80x", "a b", "nas\"", "http://" };
	char url[RM_URL_MAX + 16], host[RM_URL_MAX];
	int guessed, port;
	for (size_t i = 0; i < sizeof ok / sizeof ok[0]; i++) {
		CHECK_EQ(rm_url_read(ok[i].typed, url, sizeof url, &guessed), 0);
		CHECK_STR(url, ok[i].url);
		CHECK_EQ(guessed, ok[i].guessed);
	}
	for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) CHECK_EQ(rm_url_read(bad[i], url, sizeof url, &guessed), -1);
	CHECK_EQ(rm_url_host("https://nas.local/x", host, sizeof host, &port), 0);
	CHECK_STR(host, "nas.local");
	CHECK_EQ(port, 443);
	static const char *const away[] = { "8.8.8.8", "172.15.0.1", "example.com", "evil.local.com", "10.0.0.1.evil.com", "300.1.1.1", "", "3232235777" };
	for (size_t i = 0; i < sizeof away / sizeof away[0]; i++) CHECK(!rm_host_is_home(away[i]));
}

void test_romm_names(void)
{
	static const struct { const char *fs, *slug, *key; } sys[] = {
		{ "gba", "gba", "GBA" }, { "anything", "psx", "PS" }, { "megadrive", "genesis-slash-megadrive", "MD" }, { "fds", "fds", "NES" },
		{ "wonderswancolor", "?", "WSC" }, { "dc", "dc", "DC" }, { "tg16", "tg16", "PCE" }, { "fbneo", "fbneo", "ARCADE" }, { "mame", "arcade", "ARCADE" },
		{ "neogeo", "neogeoaes", "NEOGEO" }, { "ps2", "ps2", NULL }, { "ports", "ports", NULL }, { "", "", NULL },
	};
	for (size_t i = 0; i < sizeof sys / sizeof sys[0]; i++) {
		const struct pp_system *s = rm_system(sys[i].fs, sys[i].slug);
		CHECK_STR(s ? s->key : "-", sys[i].key ? sys[i].key : "-");
	}
	char n[256];
	CHECK_EQ(rm_file_name("a/b:c?.gba", n, sizeof n), 0);
	CHECK_STR(n, "a_b_c_.gba");
	CHECK_EQ(rm_file_name("Dr. X. ", n, sizeof n), 0);
	CHECK_STR(n, "Dr. X");
	CHECK_EQ(rm_file_name(".hidden", n, sizeof n), -1);
	CHECK_EQ(rm_file_name("..", n, sizeof n), -1);
	static const char *const bios[][2] = { { "SCPH-1001.BIN", "scph1001.bin" }, { "scph5501.bin", "scph5501.bin" }, { "BIOS_CD_U.BIN", "bios_CD_U.bin" },
	                                       { "scph.bin", "scph.bin" }, { "Other.ROM", "Other.ROM" }, { "NeoGeo.zip", "neogeo.zip" } };
	for (size_t i = 0; i < sizeof bios / sizeof bios[0]; i++) {
		rm_bios_name(bios[i][0], n, sizeof n);
		CHECK_STR(n, bios[i][1]);
	}
}

void test_romm_mdns(void)
{
	static const unsigned char a[] = { 0, 0, 0x84, 0, 0, 0, 0, 2, 0, 0, 0, 0, 3, 'n', 'a', 's', 5, 'l', 'o', 'c', 'a', 'l', 0, 0, 28, 0x80, 1, 0, 0, 0,
		                           120, 0, 1, 9, 0xC0, 12, 0, 1, 0x80, 1, 0, 0, 0, 120, 0, 4, 192, 168, 1, 5 };
	static const unsigned char loop[] = { 0, 0, 0x84, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0xC0, 12 };
	unsigned char q[64];
	char ip[20] = "";
	CHECK_EQ(rm_mdns_query("nas.local", q, sizeof q), 27);
	CHECK(!memcmp(q + 12, "\3nas\5local\0\0\1\x80\1", 15));
	CHECK_EQ(rm_mdns_query("a..b", q, sizeof q), -1);
	CHECK_EQ(rm_mdns_answer(a, sizeof a, "NAS.local", ip, sizeof ip), 0);
	CHECK_STR(ip, "192.168.1.5");
	CHECK_EQ(rm_mdns_answer(a, sizeof a, "other.local", ip, sizeof ip), -1);
	for (size_t n = 0; n < sizeof a; n++) CHECK_EQ(rm_mdns_answer(a, n, "nas.local", ip, sizeof ip), -1);
	CHECK_EQ(rm_mdns_answer(loop, sizeof loop, "nas.local", ip, sizeof ip), -1);
}

void test_romm_menu(void)
{
	struct pp_romm_row r;
	struct pp_romm_state s;
	CHECK_EQ(pp_romm_row_parse(strdup("12\t3\t4096\tGBA\tA.gba\t\tA game"), &r), 0);
	CHECK(r.id == 12 && r.have == ROMM_QUEUED && r.size == 4096);
	CHECK_STR(r.sys->key, "GBA");
	CHECK_STR(r.file, "A.gba");
	CHECK_STR(r.title, "A game");
	free(r.line);
	CHECK_EQ(pp_romm_row_parse(strdup("12\t3\t4096\tGBA\tA.gba"), &r), -1);
	CHECK_EQ(pp_romm_row_parse(strdup("12\t9\t4096\tGBA\tA.gba\t\tx"), &r), -1);
	CHECK_EQ(pp_romm_row_parse(strdup("12\t0\t4096\tNONE\tA.gba\t\tx"), &r), -1);
	pp_romm_parse_state("state=waiting\nreason=wifi\nname=A = B\ndone=1\ntotal=3\nfailed=-4\nsize=5000000000\nbytes=7\ngen=1\nchanged=GBA,PS\n", &s);
	CHECK(s.run == ROMM_RUN_WAITING && s.done == 1 && s.total == 3 && s.failed == 0 && s.size == 5000000000LL && s.bytes == 7);
	CHECK_STR(s.reason, "wifi");
	CHECK_STR(s.name, "A = B");
	CHECK_STR(s.changed, "GBA,PS");
	pp_romm_parse_state("", &s);
	CHECK_EQ(s.run, ROMM_RUN_NONE);
}
