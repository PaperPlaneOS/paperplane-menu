/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Unit tests: resume. */
#include "resume.h"
#include "settings.h"
#include "unit.h"

/* Resume into game: the setting, the marker and the core's identity (src/features/resume.h). */
void test_resume(void)
{
	struct pp_settings s, t;
	char buf[6000], v[64];
	pp_settings_defaults(&s);
	CHECK_EQ(s.resume_game, 1); /* On by default */
	parse(&s, "volume=3\n"); /* a file from before: On */
	CHECK_EQ(s.resume_game, 1);
	parse(&s, "resume_game=off\n");
	CHECK_EQ(s.resume_game, 0);
	parse(&s, "resume_game=maybe\n"); /* a bad value leaves it as it was */
	CHECK_EQ(s.resume_game, 0);
	parse(&s, "resume_game=on\r\n");
	CHECK_EQ(s.resume_game, 1);
	s.resume_game = 0;
	int n = pp_settings_format(&s, buf, sizeof buf);
	CHECK(n > 0 && strstr(buf, "\nresume_game=off\n"));
	pp_settings_defaults(&t);
	pp_settings_parse(&t, buf, (size_t)n);
	CHECK(!memcmp(&s, &t, sizeof s));
	CHECK_STR(pp_setting_label(SET_RESUME_GAME), "Resume game");
	CHECK_EQ(SET_RESUME_GAME, SET_POWER_BUTTON + 1); /* the row after "Power button (hold)" */
	pp_setting_value(&s, SET_RESUME_GAME, v, sizeof v); CHECK_STR(v, "Off");
	CHECK(pp_setting_step(&s, SET_RESUME_GAME, 1)); CHECK_EQ(s.resume_game, 1);
	pp_setting_value(&s, SET_RESUME_GAME, v, sizeof v); CHECK_STR(v, "On");
	CHECK(pp_setting_step(&s, SET_RESUME_GAME, -1)); CHECK_EQ(s.resume_game, 0);

	/* The marker: a round trip, both kinds of state. */
	struct pp_resume r, q;
	memset(&r, 0, sizeof r);
	snprintf(r.system, sizeof r.system, "GBA");
	snprintf(r.rom, sizeof r.rom, "/mnt/games/Roms/GBA/A game = (USA).gba");
	r.rom_size = 4194304; r.rom_mtime = 1794571200;
	snprintf(r.core, sizeof r.core, "/frontend/paperplane/cores/gpsp_libretro.so");
	r.core_size = 1102784;
	snprintf(r.core_id, sizeof r.core_id, "build:fae240a693a92949562b3aa47318f92212e2d5d1");
	r.has_state = 1; r.state_size = 1758;
	snprintf(r.why, sizeof r.why, "hold");
	r.saved_at = 1794571300;
	n = pp_resume_format(&r, buf, sizeof buf);
	CHECK_STR(buf, "version=1\nsystem=GBA\nrom=/mnt/games/Roms/GBA/A game = (USA).gba\nrom_size=4194304\n"
	               "rom_mtime=1794571200\ncore=/frontend/paperplane/cores/gpsp_libretro.so\ncore_size=1102784\n"
	               "core_id=build:fae240a693a92949562b3aa47318f92212e2d5d1\nstate=game.state\nstate_size=1758\nwhy=hold\n"
	               "saved_at=1794571300\n");
	CHECK_EQ(pp_resume_parse(&q, buf, (size_t)n), 0);
	r.version = 1;
	CHECK(!memcmp(&r, &q, sizeof r));
	r.has_state = 0; r.state_size = 0; snprintf(r.why, sizeof r.why, "autooff");
	n = pp_resume_format(&r, buf, sizeof buf);
	CHECK(strstr(buf, "\nstate=none\nstate_size=0\nwhy=autooff\n") != NULL);
	CHECK_EQ(pp_resume_parse(&q, buf, (size_t)n), 0);
	CHECK(!memcmp(&r, &q, sizeof r));
	snprintf(r.title, sizeof r.title, "Star = 2"); /* the lists' name, where it is not the file's */
	n = pp_resume_format(&r, buf, sizeof buf);
	CHECK(strstr(buf, "\nsaved_at=1794571300\ntitle=Star = 2\n") != NULL);
	CHECK_EQ(pp_resume_parse(&q, buf, (size_t)n), 0);
	CHECK(!memcmp(&r, &q, sizeof r));
	r.card = PP_GC_KEY(0x1234ABCD); /* a game on a games card; without the line it is the system card's */
	n = pp_resume_format(&r, buf, sizeof buf);
	CHECK(strstr(buf, "\ncard=1234ABCD\n") != NULL);
	CHECK_EQ(pp_resume_parse(&q, buf, (size_t)n), 0);
	CHECK(!memcmp(&r, &q, sizeof r));
	r.note.known = 1; /* the note of the game's saves (save_note.h) */
	r.note.state_size = 1758;
	r.note.n = 1;
	r.note.it[0] = (struct pp_sn_item){ .name = 0xab, .size = 8, .mtime = 1794571201, .hash = 0xcd };
	n = pp_resume_format(&r, buf, sizeof buf);
	CHECK(strstr(buf, "\ncard=1234ABCD\nstate_file=1758 0\nsave=00000000000000ab 8 1794571201 00000000000000cd\n") != NULL);
	CHECK_EQ(pp_resume_parse(&q, buf, (size_t)n), 0);
	CHECK(!memcmp(&r, &q, sizeof r));
	memset(&r.note, 0, sizeof r.note);
	r.title[0] = 0;
	r.card = 0;
	n = pp_resume_format(&r, buf, sizeof buf);
	/* Damaged, short or strange: refused. A later version's extra key: ignored. */
	char bad[6100];
	CHECK_EQ(pp_resume_parse(&q, buf, (size_t)n - 15), -1); /* cut in saved_at's line: no saved_at */
	CHECK_EQ(pp_resume_parse(&q, "", 0), -1);
	snprintf(bad, sizeof bad, "%sextra=1\n", buf);
	CHECK_EQ(pp_resume_parse(&q, bad, strlen(bad)), 0);
	snprintf(bad, sizeof bad, "%ssystem=NES\n", buf); /* a key twice */
	CHECK_EQ(pp_resume_parse(&q, bad, strlen(bad)), -1);
	{
		static const char *const from[] = { "version=1\n", "state=none\n", "rom=/mnt", "core=/frontend", "rom_size=4194304\n" };
		static const char *const to[] = { "version=2\n", "state=other\n", "rom=mnt", "core=frontend", "rom_size=4x\n" };
		for (int i = 0; i < 5; i++) {
			char *at;
			snprintf(bad, sizeof bad, "%s", buf);
			CHECK((at = strstr(bad, from[i])) != NULL);
			if (!at) continue;
			char rest[6000];
			snprintf(rest, sizeof rest, "%s", at + strlen(from[i]));
			snprintf(at, sizeof bad - (size_t)(at - bad), "%s%s", to[i], rest);
			CHECK_EQ(pp_resume_parse(&q, bad, strlen(bad)), -1);
		}
	}
	snprintf(bad, sizeof bad, "%s", buf);
	bad[10] = 0; /* a NUL inside */
	CHECK_EQ(pp_resume_parse(&q, bad, (size_t)n), -1);
	r.has_state = 1; r.state_size = 0; /* a state of no bytes */
	n = pp_resume_format(&r, buf, sizeof buf);
	CHECK_EQ(pp_resume_parse(&q, buf, (size_t)n), -1);

	/* The core's identity: an ELF file's GNU build id, else its time. */
	char path[64];
	snprintf(path, sizeof path, "/tmp/pp-unit-core-%d", (int)getpid());
	unsigned char elf[512];
	memset(elf, 0, sizeof elf);
	memcpy(elf, "\177ELF", 4); elf[4] = 2; elf[5] = 1; elf[6] = 1;
	elf[0x20] = 64;                 /* e_phoff */
	elf[0x36] = 56; elf[0x38] = 2;  /* e_phentsize, e_phnum */
	elf[64] = 1;                    /* PT_LOAD */
	elf[120] = 4;                   /* PT_NOTE */
	elf[120 + 8] = 200;             /* p_offset */
	elf[120 + 32] = 40;             /* p_filesz: an ABI note, then the build id */
	unsigned char *nt = elf + 200;
	nt[0] = 4; nt[4] = 4; nt[8] = 1; memcpy(nt + 12, "GNU", 4);       /* NT_GNU_ABI_TAG, 4 bytes */
	nt += 20;
	nt[0] = 4; nt[4] = 4; nt[8] = 3; memcpy(nt + 12, "GNU", 4);       /* NT_GNU_BUILD_ID, 4 bytes */
	nt[16] = 0xde; nt[17] = 0xad; nt[18] = 0xbe; nt[19] = 0xef;
	FILE *f = fopen(path, "wb");
	CHECK(f && fwrite(elf, 1, sizeof elf, f) == sizeof elf);
	if (f) fclose(f);
	long long size = 0;
	char id[80];
	CHECK_EQ(pp_resume_core_id(path, &size, id, sizeof id), 0);
	CHECK_EQ(size, 512);
	CHECK_STR(id, "build:deadbeef");
	elf[0] = 0; /* not ELF: the time */
	f = fopen(path, "wb");
	CHECK(f && fwrite(elf, 1, 100, f) == 100);
	if (f) fclose(f);
	struct stat st;
	CHECK(stat(path, &st) == 0);
	char want[40];
	snprintf(want, sizeof want, "mtime:%lld", (long long)st.st_mtime);
	CHECK_EQ(pp_resume_core_id(path, &size, id, sizeof id), 0);
	CHECK_EQ(size, 100);
	CHECK_STR(id, want);
	unlink(path);
	CHECK_EQ(pp_resume_core_id(path, &size, id, sizeof id), -1);
}

/* The screen file's header (RetroArch's, 0003-resume-into-game.patch) and the picture's size on the screen. */
static void put16(unsigned char *b, unsigned v) { b[0] = (unsigned char)v; b[1] = (unsigned char)(v >> 8); }
static void screen_head(unsigned char *h, unsigned ver, unsigned w, unsigned hh, unsigned long n, const unsigned sh[4])
{
	memcpy(h, "PPSC", 4);
	put16(h + 4, ver); put16(h + 6, 1); put16(h + 8, w); put16(h + 10, hh);
	put16(h + 12, (unsigned)(n & 0xFFFF)); put16(h + 14, (unsigned)(n >> 16));
	for (int i = 0; i < 4; i++) put16(h + 16 + 2 * i, sh[i]);
}

void test_resume_screen(void)
{
	unsigned char h[PP_RESUME_SCREEN_HEAD];
	static const unsigned nes[4] = { 627, 480, 720, 480 }; /* fceumm on the RG SP (from a test boot's log) */
	struct pp_resume_screen s;
	CHECK_EQ(PP_RESUME_SCREEN_HEAD, 24);
	screen_head(h, 2, 256, 240, 256UL * 240 * 2, nes);
	CHECK_EQ(pp_resume_screen_head(h, sizeof h, 24 + 256 * 240 * 2, &s), 0);
	CHECK(s.w == 256 && s.h == 240 && s.shown_w == 627 && s.shown_h == 480 && s.scr_w == 720 && s.scr_h == 480 && !s.px);
	/* Refused: a short read, a file of another size, a size field that is not w*h*2, another version or format,
	 * no magic, a side of 0 or over PP_RESUME_SCREEN_MAX. */
	CHECK_EQ(pp_resume_screen_head(h, 23, 24 + 256 * 240 * 2, &s), -1);
	CHECK_EQ(pp_resume_screen_head(h, sizeof h, 24 + 256 * 240 * 2 - 1, &s), -1);
	CHECK_EQ(s.w, 0);
	screen_head(h, 2, 256, 240, 256UL * 240 * 2 + 2, nes);
	CHECK_EQ(pp_resume_screen_head(h, sizeof h, 24 + 256 * 240 * 2 + 2, &s), -1);
	screen_head(h, 1, 256, 240, 256UL * 240 * 2, nes); /* an older version */
	CHECK_EQ(pp_resume_screen_head(h, sizeof h, 24 + 256 * 240 * 2, &s), -1);
	screen_head(h, 2, 256, 240, 256UL * 240 * 2, nes);
	put16(h + 6, 2);
	CHECK_EQ(pp_resume_screen_head(h, sizeof h, 24 + 256 * 240 * 2, &s), -1);
	screen_head(h, 2, 256, 240, 256UL * 240 * 2, nes);
	h[0] = 'X';
	CHECK_EQ(pp_resume_screen_head(h, sizeof h, 24 + 256 * 240 * 2, &s), -1);
	screen_head(h, 2, 0, 240, 0, nes);
	CHECK_EQ(pp_resume_screen_head(h, sizeof h, 24, &s), -1);
	screen_head(h, 2, 4097, 1, 4097UL * 2, nes);
	CHECK_EQ(pp_resume_screen_head(h, sizeof h, 24 + 4097 * 2, &s), -1);
	screen_head(h, 2, 4096, 1, 4096UL * 2, nes);
	CHECK_EQ(pp_resume_screen_head(h, sizeof h, 24 + 4096 * 2, &s), 0);

	/* The size on the screen: as shown; with RetroArch's screen another size, scaled with it; not known: the largest
	 * whole multiple that fits; larger than the screen: fitted, aspect kept. */
	int ow, oh;
	struct pp_resume_screen p = { 256, 240, 627, 480, 720, 480, NULL };
	pp_resume_screen_fit(&p, 720, 480, &ow, &oh); CHECK(ow == 627 && oh == 480);
	struct pp_resume_screen gba = { 240, 160, 720, 480, 720, 480, NULL };
	pp_resume_screen_fit(&gba, 720, 480, &ow, &oh); CHECK(ow == 720 && oh == 480); /* 3x */
	struct pp_resume_screen n64 = { 320, 240, 640, 480, 720, 480, NULL }; /* the GPU read-back at half size */
	pp_resume_screen_fit(&n64, 720, 480, &ow, &oh); CHECK(ow == 640 && oh == 480); /* 2x */
	pp_resume_screen_fit(&n64, 640, 480, &ow, &oh); CHECK(ow == 640 && oh == 480); /* 720x480 at 640x480: the same height */
	pp_resume_screen_fit(&n64, 1440, 960, &ow, &oh); CHECK(ow == 1280 && oh == 960);
	struct pp_resume_screen none = { 256, 240, 0, 0, 0, 0, NULL };
	pp_resume_screen_fit(&none, 720, 480, &ow, &oh); CHECK(ow == 512 && oh == 480);
	pp_resume_screen_fit(&none, 200, 200, &ow, &oh); CHECK(ow == 200 && oh == 187);
	struct pp_resume_screen big = { 1280, 720, 1280, 720, 1280, 720, NULL };
	pp_resume_screen_fit(&big, 720, 480, &ow, &oh); CHECK(ow == 720 && oh == 405);
	struct pp_resume_screen shown_only = { 256, 240, 640, 480, 0, 0, NULL };
	pp_resume_screen_fit(&shown_only, 640, 480, &ow, &oh); CHECK(ow == 640 && oh == 480);
}
