/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Unit tests: RetroAchievements in the menu (cheevos.h): the account's file, RetroArch's settings and PPSSPP's. */
#include "cheevos.h"
#include "systems.h"
#include "unit.h"

static struct pp_chv_account account(int enabled, int mode)
{
	struct pp_chv_account a = { .user = "Tester", .token = "tok", .enabled = enabled, .mode = mode };
	return a;
}

void test_cheevos_account(void)
{
	struct pp_chv_account a;
	char t[300];
	pp_chv_parse("user=Tester\ntoken=tok\n", &a); /* as a login leaves it */
	CHECK_STR(a.user, "Tester");
	CHECK_STR(a.token, "tok");
	CHECK(a.enabled && a.mode == CHV_OFFLINE);
	for (int mode = CHV_PLAIN; mode <= CHV_HARDCORE; mode++) {
		struct pp_chv_account b = account(mode != CHV_OFFLINE, mode);
		CHECK(pp_chv_format(&b, t, sizeof t) > 0);
		pp_chv_parse(t, &a);
		CHECK(!memcmp(&a, &b, sizeof a));
	}
	pp_chv_parse("user=Tester\r\ntoken=tok\r\nenabled=off\r\nmode=what\r\n", &a); /* edited on a computer */
	CHECK(!a.enabled && a.mode == CHV_OFFLINE);
	CHECK_STR(a.token, "tok");
	static const char *const out[] = { "", "user=Tester\n", "token=tok\n", "user=\ntoken=tok\n", "user=a\"b\ntoken=tok\n",
	                                   "user=a b\ntoken=tok\n", "user=Tester\ntoken=t\\k\n" };
	for (size_t i = 0; i < sizeof out / sizeof out[0]; i++) {
		pp_chv_parse(out[i], &a);
		CHECK(!a.user[0] && !a.token[0] && !a.enabled);
	}
	CHECK_EQ(pp_chv_format(&a, t, 10), -1);
}

void test_cheevos_cfg(void)
{
	char t[600];
	struct pp_chv_account a = account(1, CHV_OFFLINE), none = { .user = "" };
	CHECK_EQ(pp_chv_cfg(&none, 5, t, sizeof t), 0); /* nobody: RetroArch's own settings stand */
	CHECK_STR(t, "");
	CHECK(pp_chv_cfg(&a, 5, t, sizeof t) > 0);
	CHECK_STR(t, "cheevos_enable = \"true\"\ncheevos_username = \"Tester\"\ncheevos_password = \"\"\ncheevos_token = \"tok\"\n"
	             "cheevos_hardcore_mode_enable = \"false\"\ncheevos_custom_host = \"http://127.0.0.1:5\"\n");
	pp_chv_cfg(&a, 0, t, sizeof t); /* no socket: the server itself */
	CHECK(strstr(t, "cheevos_custom_host = \"\"\n") != NULL);
	a.mode = CHV_HARDCORE;
	pp_chv_cfg(&a, 5, t, sizeof t); /* never through the port */
	CHECK(strstr(t, "cheevos_hardcore_mode_enable = \"true\"\ncheevos_custom_host = \"\"\n") != NULL);
	a.enabled = 0;
	pp_chv_cfg(&a, 5, t, sizeof t);
	CHECK_STR(t, "cheevos_enable = \"false\"\n");
	CHECK_EQ(pp_chv_cfg(&a, 5, t, 10), -1);
	CHECK(pp_chv_system(NULL));
	for (int i = 0; i < pp_system_count; i++) {
		const char *f = pp_systems[i].folder;
		CHECK_EQ(pp_chv_system(&pp_systems[i]), strcmp(f, "PORTS") && strcmp(f, "PICO8"));
	}
}

#define ON "AchievementsEnable = True\nAchievementsUserName = Tester\nAchievementsHost = http://127.0.0.1:5\n" \
           "AchievementsChallengeMode = False\nAchievementsSaveStateInHardcoreMode = False\n"

static void ini(const char *in, const struct pp_chv_account *a, const char *want)
{
	char *out = pp_chv_ini(in, a, 5);
	CHECK(out != NULL);
	if (!out) return;
	CHECK_STR(out, want);
	CHECK(pp_chv_ini(out, a, 5) == NULL); /* nothing more to write */
	free(out);
}

void test_cheevos_ini(void)
{
	struct pp_chv_account a = account(1, CHV_OFFLINE);
	ini("", &a, "[Achievements]\n" ON);
	ini("[General]\nX = 1", &a, "[General]\nX = 1\n[Achievements]\n" ON);
	/* its byte order mark, its other lines and the sections around stay */
	ini("\xef\xbb\xbf[Achievements]\nAchievementsEncoreMode = True\nAchievementsEnable = False\nAchievementsHost = \n"
	    "AchievementsEnableRAIntegration = False\n[CPU]\nCPUCore = 1\n", &a,
	    "\xef\xbb\xbf[Achievements]\nAchievementsEncoreMode = True\nAchievementsEnable = True\nAchievementsHost = http://127.0.0.1:5\n"
	    "AchievementsEnableRAIntegration = False\nAchievementsUserName = Tester\nAchievementsChallengeMode = False\n"
	    "AchievementsSaveStateInHardcoreMode = False\n[CPU]\nCPUCore = 1\n");
	a.mode = CHV_HARDCORE;
	char *out = pp_chv_ini("[Achievements]\n" ON, &a, 5);
	CHECK(out && strstr(out, "AchievementsChallengeMode = True\n") && strstr(out, "AchievementsHost = http://127.0.0.1:5\n"));
	free(out);
	/* whose login it is: the menu's only with pp-raproxy's address */
	static const struct { const char *text; int ours; } whose[] = {
		{ "", 0 }, { "[Achievements]\n" ON, 1 }, { "\xef\xbb\xbf[Achievements]\r\nAchievementsHost = http://127.0.0.1:47836\r\n", 1 },
		{ "[Achievements]\nAchievementsEnable = True\nAchievementsUserName = Own\nAchievementsHost = \n", 0 },
		{ "[Achievements]\nAchievementsUserName = Own\n[Other]\nAchievementsHost = http://127.0.0.1:5\n", 0 },
		{ "[Achievements]\nAchievementsHost = http://192.0.2.1:5\n", 0 }, { "[Achievements]\nAchievementsHost", 0 },
	};
	for (size_t i = 0; i < sizeof whose / sizeof whose[0]; i++) CHECK_EQ(pp_chv_ini_ours(whose[i].text), whose[i].ours);
	ini("[Achievements]\n" ON, NULL, "[Achievements]\nAchievementsEnable = False\nAchievementsUserName = \nAchievementsHost = \n"
	    "AchievementsChallengeMode = False\nAchievementsSaveStateInHardcoreMode = False\n");
}

void test_cheevos_files(void)
{
	struct pp_chv_account a = account(1, CHV_HARDCORE), b;
	setenv("PAPERPLANE_GAMES", g_dir, 1);
	CHECK(!pp_chv_read(&b));
	puts_("PaperPlane/accounts/retroachievements.txt", "user=Tester\ntoken=tok\n");
	CHECK(pp_chv_read(&b) && b.mode == CHV_OFFLINE);
	CHECK_EQ(pp_chv_write(&a), 0);
	CHECK(pp_chv_read(&b) && !memcmp(&a, &b, sizeof a));
	pp_chv_logout();
	CHECK(!pp_chv_read(&b));
	/* a sign-out takes from PPSSPP what the menu gave it, not a login made inside PPSSPP */
	const char *dat = "Saves/PSP/SYSTEM/ppsspp_retroachievements.dat";
	char path[600];
	snprintf(path, sizeof path, "%s/%s", g_dir, dat);
	puts_("Saves/PSP/SYSTEM/ppsspp.ini", "[Achievements]\nAchievementsEnable = True\nAchievementsUserName = Own\nAchievementsHost = \n");
	puts_(dat, "own");
	pp_chv_logout();
	CHECK_EQ(access(path, F_OK), 0);
	puts_("Saves/PSP/SYSTEM/ppsspp.ini", "[Achievements]\n" ON);
	pp_chv_logout();
	CHECK(access(path, F_OK) != 0);
	unsetenv("PAPERPLANE_GAMES");
}
