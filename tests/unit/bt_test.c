/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Unit tests: bt. */
#include "bt.h"
#include "chip.h"
#include "device_facts.h"
#include "unit.h"

/* ppbt's frontend files under /run/ppbt, as ppbt writes them. */
void test_bt_parse(void)
{
	struct pp_bt_summary s;
	const char *t = "gen=52722\nbt=on\nscan=done\nfound=8\nop=pair\nop_id=d13\nop_state=ok\nop_reason=\npaired=1\nconnected=1\n"
	                "input=1\nconnected_name_hex=50726f20436f6e74726f6c6c6572\nfuture_key=whatever\n";
	pp_bt_parse_summary(t, strlen(t), &s);
	CHECK(s.valid && s.bt == BT_ON && s.scan == BT_SCAN_DONE && s.found == 8 && s.op == BT_OP_PAIR && s.op_state == BT_OPS_OK);
	CHECK_STR(s.gen, "52722");
	CHECK_STR(s.op_id, "d13");
	CHECK(s.paired == 1 && s.connected == 1 && s.input == 1 && s.connected_name.len == 14 &&
	      !memcmp(s.connected_name.b, "Pro Controller", 14));
	char v[64];
	pp_bt_row_value(&s, v, sizeof v, sizeof v);
	CHECK_STR(v, "Pro Controller");
	/* Two controllers with their input ("<first name> +1"), three; the "+1" kept when the name is cut. */
	s.input = 2;
	pp_bt_row_value(&s, v, sizeof v, sizeof v);
	CHECK_STR(v, "Pro Controller +1");
	s.input = 3;
	pp_bt_row_value(&s, v, sizeof v, sizeof v);
	CHECK_STR(v, "Pro Controller +2");
	s.input = 2;
	pp_bt_row_value(&s, v, sizeof v, 12); /* 11 bytes and the NUL */
	CHECK_STR(v, "Pro Cont +1");
	/* A link without the controller's input (a pairing's link): not shown as connected. */
	t = "bt=on\npaired=1\nconnected=1\ninput=0\nconnected_name_hex=\n";
	pp_bt_parse_summary(t, strlen(t), &s);
	pp_bt_row_value(&s, v, sizeof v, sizeof v);
	CHECK_STR(v, "On");
	t = "bt=off\nconnected=1\ninput=1\nconnected_name_hex=41\n"; /* nothing connected unless on */
	pp_bt_parse_summary(t, strlen(t), &s);
	CHECK(s.bt == BT_OFF && s.connected == 0 && s.input == 0 && s.connected_name.len == 0);
	pp_bt_row_value(&s, v, sizeof v, sizeof v);
	CHECK_STR(v, "Off");
	static const struct { const char *bt; const char *row; } rows[] = {
		{ "starting", "Turning on..." }, { "on", "On" }, { "stopping", "Off" }, { "stuck", "Restart needed" }, { "nonsense", "Off" },
	};
	for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
		char line[48];
		snprintf(line, sizeof line, "bt=%s\n", rows[i].bt);
		pp_bt_parse_summary(line, strlen(line), &s);
		pp_bt_row_value(&s, v, sizeof v, sizeof v);
		CHECK_STR(v, rows[i].row);
	}
	memset(&s, 0, sizeof s); /* no file: off */
	pp_bt_row_value(&s, v, sizeof v, sizeof v);
	CHECK_STR(v, "Off");
	CHECK_EQ(pp_bt_icon_for(&s), BT_ICON_NONE);
	/* The status bar's icon: on, also turning on; green only with a controller's input. */
	static const struct { const char *text; enum pp_bt_icon icon; } icons[] = {
		{ "bt=off\n", BT_ICON_NONE }, { "bt=starting\n", BT_ICON_ON }, { "bt=on\n", BT_ICON_ON },
		{ "bt=on\nconnected=1\ninput=0\n", BT_ICON_ON }, { "bt=on\nconnected=1\ninput=1\n", BT_ICON_CONNECTED },
		{ "bt=on\nconnected=2\ninput=2\n", BT_ICON_CONNECTED }, { "bt=stopping\nconnected=1\ninput=1\n", BT_ICON_NONE },
		{ "bt=stuck\n", BT_ICON_NONE }, { "bt=nonsense\n", BT_ICON_NONE },
	};
	for (size_t i = 0; i < sizeof icons / sizeof icons[0]; i++) {
		pp_bt_parse_summary(icons[i].text, strlen(icons[i].text), &s);
		CHECK_EQ(pp_bt_icon_for(&s), icons[i].icon);
	}
	/* Audio devices: counted with the controllers in the row and the icon; the sound card only while on with a stream. */
	t = "bt=on\npaired=2\nconnected=1\ninput=0\naudio=1\naudio_card=2\nconnected_name_hex=4a61627261\n";
	pp_bt_parse_summary(t, strlen(t), &s);
	CHECK(s.audio == 1 && s.audio_card == 2 && pp_bt_sound_card(&s) == 2 && pp_bt_icon_for(&s) == BT_ICON_CONNECTED);
	pp_bt_row_value(&s, v, sizeof v, sizeof v);
	CHECK_STR(v, "Jabra");
	s.input = 1;
	pp_bt_row_value(&s, v, sizeof v, sizeof v);
	CHECK_STR(v, "Jabra +1");
	t = "bt=on\naudio=1\naudio_card=\n"; /* the stream, the card not there yet */
	pp_bt_parse_summary(t, strlen(t), &s);
	CHECK(s.audio_card == -1 && pp_bt_sound_card(&s) == -1);
	t = "bt=on\naudio=0\naudio_card=3\n"; /* the card stays loaded after the stream went */
	pp_bt_parse_summary(t, strlen(t), &s);
	CHECK(pp_bt_sound_card(&s) == -1 && pp_bt_icon_for(&s) == BT_ICON_ON);
	t = "bt=stopping\naudio=1\naudio_card=3\n";
	pp_bt_parse_summary(t, strlen(t), &s);
	CHECK(s.audio == 0 && pp_bt_sound_card(&s) == -1);
	t = "bt=on\naudio=1\naudio_card=x\n";
	pp_bt_parse_summary(t, strlen(t), &s);
	CHECK(pp_bt_sound_card(&s) == -1);
	memset(&s, 0, sizeof s); /* no file */
	CHECK(pp_bt_sound_card(&s) == -1);
	t = "op=connect\nop_state=failed\nop_reason=no_answer\nscan=running\n";
	pp_bt_parse_summary(t, strlen(t), &s);
	CHECK(s.op == BT_OP_CONNECT && s.op_state == BT_OPS_FAILED && s.scan == BT_SCAN_RUNNING);
	CHECK_STR(s.op_reason, "no_answer");

	struct pp_bt_dev d[4];
	t = "id=d13 kind=pad paired=1 connected=1 input=1 bearer=classic rssi=-28 name_hex=50726f20436f6e74726f6c6c6572\n"
	    "id=d7 kind=unknown paired=0 connected=0 bearer=le rssi=-30 name_hex=49494e452047414d45504144\n"
	    "id=x9 kind=pad paired=0 connected=0 bearer=classic rssi= name_hex=41\n" /* not an id ppbt takes: left out */
	    "id=d2 kind=other paired=0 connected=0 bearer=classic rssi= name_hex=0050ff\n"
	    "\n"
	    "id=d3 kind=pad paired=0 connected=0 bearer=classic rssi= name_hex=zz\n"
	    "id=d4 kind=pad\n";
	int n = pp_bt_parse_devices(t, strlen(t), d, 4);
	CHECK_EQ(n, 4);
	CHECK_STR(d[0].id, "d13");
	CHECK(d[0].kind == BT_KIND_PAD && d[0].paired && d[0].connected && d[0].input && !d[0].le && d[0].name.len == 14);
	CHECK(d[1].kind == BT_KIND_UNKNOWN && d[1].le && !d[1].paired && !d[1].input);
	CHECK_STR(d[2].id, "d2");
	CHECK(d[2].kind == BT_KIND_OTHER && d[2].name.len == 3);
	char text[16];
	CHECK(pp_bt_name_text(&d[2].name, text, sizeof text) == 3 && !strcmp(text, "?P\xff")); /* a NUL as '?' */
	CHECK_STR(d[3].id, "d3");
	CHECK(d[3].name.len == 0); /* bad hex: no name */
	CHECK_EQ(pp_bt_parse_devices(t, strlen(t), d, 2), 2); /* at most max */
	t = "id=d8 kind=audio paired=1 connected=1 input=0 audio=1 bearer=classic rssi= name_hex=4a61627261\n";
	CHECK_EQ(pp_bt_parse_devices(t, strlen(t), d, 4), 1);
	CHECK(d[0].kind == BT_KIND_AUDIO && d[0].audio && !d[0].input && pp_bt_dev_connected(&d[0]));
	d[0].audio = 0;
	d[0].input = 1; /* an audio device is connected by its stream, not by an input */
	CHECK(!pp_bt_dev_connected(&d[0]));
	d[0].kind = BT_KIND_PAD;
	CHECK(pp_bt_dev_connected(&d[0]));
	d[0].paired = 0;
	CHECK(!pp_bt_dev_connected(&d[0]));
	struct pp_bt_name nm;
	char longhex[2 * (PP_BT_NAME_MAX + 10) + 1];
	for (int i = 0; i < PP_BT_NAME_MAX + 10; i++) memcpy(longhex + 2 * i, "41", 2);
	longhex[sizeof longhex - 1] = 0;
	CHECK(pp_bt_name_from_hex(longhex, strlen(longhex), &nm) == 0 && nm.len == PP_BT_NAME_MAX); /* cut, not refused */
	CHECK(pp_bt_name_from_hex("414", 3, &nm) < 0 && nm.len == 0);

	/* The screen's list: hidden only kind=other and nameless devices unless paired;
	 * controllers first, then audio devices (paired or not), then paired, then the rest, each in ppbt's order. */
	struct pp_bt_dev l[10];
	t = "id=d1 kind=pad paired=1 connected=1 input=1 bearer=classic rssi= name_hex=41\n"
	    "id=d5 kind=unknown paired=1 connected=0 input=0 bearer=le rssi= name_hex=42\n" /* paired: kept */
	    "id=d9 kind=other paired=1 connected=0 input=0 bearer=classic rssi= name_hex=45\n" /* paired: kept, can be forgotten */
	    "id=d12 kind=unknown paired=0 connected=0 input=0 bearer=le rssi=-30 name_hex=49494e452047414d45504144\n"
	    "id=d4 kind=pad paired=0 connected=0 input=0 bearer=classic rssi=-40 name_hex=43\n"
	    "id=d2 kind=other paired=0 connected=0 input=0 bearer=classic rssi=-50 name_hex=44\n" /* a phone: hidden */
	    "id=d6 kind=unknown paired=0 connected=0 input=0 bearer=le rssi=-60 name_hex=\n" /* no name: hidden */
	    "id=d10 kind=audio paired=1 connected=1 input=0 audio=1 bearer=classic rssi= name_hex=46\n"
	    "id=d11 kind=audio paired=0 connected=0 input=0 audio=0 bearer=classic rssi=-45 name_hex=47\n"; /* not paired: kept */
	n = pp_bt_screen_list(l, pp_bt_parse_devices(t, strlen(t), l, 10));
	CHECK_EQ(n, 7);
	CHECK(!strcmp(l[0].id, "d1") && !strcmp(l[1].id, "d4") && !strcmp(l[2].id, "d10") && !strcmp(l[3].id, "d11") &&
	      !strcmp(l[4].id, "d5") && !strcmp(l[5].id, "d9") && !strcmp(l[6].id, "d12"));
	CHECK_EQ(pp_bt_screen_list(l, 0), 0);

	/* Audio devices' toasts: a new stream "connected" at once; one gone held PP_BT_AUDIO_HOLD_MS, then "disconnected";
	 * back within the hold, neither; Bluetooth off or turning off drops everything without a toast; a controller's
	 * toasts are its node's, never these. */
	{
		struct pp_bt_audio_state st;
		struct pp_bt_audio_toast o[4];
		struct pp_bt_summary on, off;
		struct pp_bt_dev a[3];
		memset(&st, 0, sizeof st);
		t = "bt=on\naudio=1\n";
		pp_bt_parse_summary(t, strlen(t), &on);
		t = "bt=stopping\n";
		pp_bt_parse_summary(t, strlen(t), &off);
		const char *with = "id=d5 kind=audio paired=1 connected=1 input=0 audio=1 bearer=classic rssi= name_hex=4a61627261\n"
		                   "id=d1 kind=pad paired=1 connected=1 input=1 audio=1 bearer=classic rssi= name_hex=41\n";
		const char *without = "id=d5 kind=audio paired=1 connected=1 input=0 audio=0 bearer=classic rssi= name_hex=4a61627261\n";
		int na = pp_bt_parse_devices(with, strlen(with), a, 3);
		CHECK_EQ(pp_bt_audio_track(&st, &on, a, na, 1000, o, 4), 1);
		CHECK(o[0].connected && o[0].name.len == 5 && !memcmp(o[0].name.b, "Jabra", 5)); /* the pad: none */
		CHECK_EQ(pp_bt_audio_track(&st, &on, a, na, 1100, o, 4), 0); /* the same again: nothing */
		CHECK_EQ(pp_bt_audio_wait(&st, 1100), -1);
		na = pp_bt_parse_devices(without, strlen(without), a, 3);
		CHECK_EQ(pp_bt_audio_track(&st, &on, a, na, 2000, o, 4), 0); /* gone: held */
		CHECK_EQ(pp_bt_audio_wait(&st, 2000), PP_BT_AUDIO_HOLD_MS);
		CHECK_EQ(pp_bt_audio_due(&st, 2000 + PP_BT_AUDIO_HOLD_MS - 1, o, 4), 0);
		na = pp_bt_parse_devices(with, strlen(with), a, 3);
		CHECK_EQ(pp_bt_audio_track(&st, &on, a, na, 3000, o, 4), 0); /* back within the hold: neither toast */
		CHECK_EQ(pp_bt_audio_wait(&st, 3000), -1);
		CHECK_EQ(pp_bt_audio_due(&st, 9000, o, 4), 0);
		na = pp_bt_parse_devices(without, strlen(without), a, 3);
		CHECK_EQ(pp_bt_audio_track(&st, &on, a, na, 10000, o, 4), 0);
		CHECK_EQ(pp_bt_audio_due(&st, 10000 + PP_BT_AUDIO_HOLD_MS, o, 4), 1); /* the hold ran out */
		CHECK(!o[0].connected && o[0].name.len == 5 && st.n == 0);
		/* A sleep: the stream goes, then Bluetooth turns off within the hold: no toast; after the wake one "connected". */
		na = pp_bt_parse_devices(with, strlen(with), a, 3);
		CHECK_EQ(pp_bt_audio_track(&st, &on, a, na, 20000, o, 4), 1);
		na = pp_bt_parse_devices(without, strlen(without), a, 3);
		CHECK_EQ(pp_bt_audio_track(&st, &on, a, na, 21000, o, 4), 0);
		CHECK_EQ(pp_bt_audio_track(&st, &off, NULL, 0, 21500, o, 4), 0);
		CHECK(st.n == 0 && pp_bt_audio_wait(&st, 21500) == -1 && pp_bt_audio_due(&st, 99000, o, 4) == 0);
		na = pp_bt_parse_devices(with, strlen(with), a, 3);
		CHECK_EQ(pp_bt_audio_track(&st, &on, a, na, 40000, o, 4), 1);
		CHECK(o[0].connected);
	}

	/* Player 1 shared by the device's gamepad (js0, user 1) and the first controller (js1, user 2), a second controller
	 * (js2, user 3) player 2: RetroArch's users' core ports, from user 1 on. */
	CHECK(!strcmp(PP_BT_PORT_MAP, "0,0,1,2"));
}

/* Two paired controllers that are off, ppbt's files the same all the time: 6 s are free before each call, and the second one gets its
 * call too. Without a ppbt the commands fail, which changes nothing here. */
void test_bt_calls(void)
{
	static const int want[] = { PP_BT_CALL_GAP_MS, 1500, PP_BT_CALL_GAP_MS, 1500, PP_BT_CALL_GAP_MS, -1 };
	const struct pp_chip *const chip = pp_chip;
	const struct pp_facts facts = pp_cap;
	char path[300];
	uint64_t now = 1000;
	puts_("ppbt/summary", "gen=1\nbt=on\nscan=idle\nop=connect\nop_state=failed\n");
	puts_("ppbt/devices", "id=d1 kind=pad paired=1 connected=0 bearer=classic\nid=d2 kind=pad paired=1 connected=0 bearer=classic\n"
	                      "id=d3 kind=audio paired=1 connected=0 bearer=classic\n");
	snprintf(path, sizeof path, "%s/ppbt", g_dir);
	setenv("PP_PPBT_RUN", path, 1);
	setenv("PAPERPLANE_LIB", path, 1);
	snprintf(path, sizeof path, "%s/ppbt/summary", g_dir);
	setenv("PP_PPBT_CONF", path, 1);
	pp_chip = &pp_chip_h700;
	pp_cap.bluetooth = 1;
	CHECK(pp_bt_available());
	pp_bt_call_start(0);
	for (int i = 0; i < 6; i++) {
		CHECK_EQ(pp_bt_call_wait(now), 0);
		pp_bt_call_tick(now, 0);
		CHECK_EQ(pp_bt_call_wait(now), want[i]);
		now += (uint64_t)(want[i] > 0 ? want[i] : 0);
	}
	pp_chip = chip;
	pp_cap = facts;
	unsetenv("PP_PPBT_RUN");
	unsetenv("PAPERPLANE_LIB");
	unsetenv("PP_PPBT_CONF");
}
