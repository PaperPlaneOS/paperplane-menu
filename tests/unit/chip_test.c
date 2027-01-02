/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Unit tests: the chips' tables (chip.h: one pp-menu for every chip). */
#include <string.h>

#include "chip.h"
#include "device_facts.h"
#include "input.h"
#include "unit.h"

/* What the shared code assumes of every table: the RG SP's test-only sleep record and loop need rtc1's alarm and the
 * light-first wake order (main.c); no chip has both the TV and a turned panel (ports.c: their RetroArch lines would
 * share one file); each table maps A at its key_a; the chip found by its compatible, the RK3326's kept otherwise. */
void test_chip_tables(void)
{
	const struct pp_chip *chips[] = { &pp_chip_rk3326, &pp_chip_h700, &pp_chip_a133p };
	for (size_t i = 0; i < sizeof chips / sizeof chips[0]; i++) {
		const struct pp_chip *c = chips[i];
		CHECK(!c->sleep_tests || (c->wake_alarm_rtc1 && c->game_wake_light_first));
		CHECK(!(c->hdmi && c->rot180_env));
		int a = 0;
		for (int k = 0; k < c->nkeys; k++) a |= c->keys[k].code == c->key_a && c->keys[k].btn == B_A;
		CHECK(a);
		CHECK(c->kms_driver && c->gpu_device && c->f_name);
		CHECK(c->bat_capacity && c->bat_status && c->bat_voltage && c->bat_usb_online);
		CHECK(c->panel_w >= 320 && c->panel_h >= 240);
	}
	CHECK(strcmp(pp_chip_rk3326.compatible, pp_chip_h700.compatible) != 0);
	CHECK_EQ(pp_chip_rk3326.id, PP_CHIP_ID_RK3326);
	CHECK_EQ(pp_chip_h700.id, PP_CHIP_ID_H700);
	CHECK_EQ(pp_chip_a133p.id, PP_CHIP_ID_A133P);
	CHECK(strcmp(pp_chip_a133p.compatible, pp_chip_h700.compatible) != 0);
	/* The RK3326's as the start's (chip.c), and each chip's built-in facts: the TV and Bluetooth only on the H700. */
	CHECK(pp_chip == &pp_chip_rk3326);
	struct pp_facts f;
	pp_facts_default(&f);
	CHECK(!f.hdmi && !f.bluetooth && !pp_input_hotplug());
	CHECK(!strcmp(f.joypad, "GO-Super Gamepad")); /* the device's own gamepad: a fact, the built-in device's name */
	pp_chip = &pp_chip_h700;
	pp_facts_default(&f);
	CHECK(f.hdmi && f.bluetooth && f.lid);
	CHECK(!strcmp(f.joypad, "gpio-keys-gamepad"));
	pp_chip = &pp_chip_rk3326;
}
