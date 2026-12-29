/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: Settings > General > Power management > Tap to power, how long Power must be held to start
 * the device from off. The power chip keeps it while it has a battery: PaperPlane's pphold writes it, at each boot
 * (boot.sh, from the saved setting) and here when the setting changes. */
#ifndef PP_POWER_HOLD_H
#define PP_POWER_HOLD_H

/* Tap to power On: the shortest hold the power chip offers. Off is the device's factory hold (device_facts.h
 * power_on_hold_ms). */
#define PP_HOLD_TAP_MS 128

/* 1 where the device has the setting: its facts give a factory hold and the image has pphold ($PP_PPHOLD on the
 * host). Looked at once. */
int pp_power_hold_available(void);
/* The setting to the chip: pphold run and waited for, its exit logged (power_hold). The worker's (worker.h
 * pp_worker_power_hold), never the menu thread's. */
void pp_power_hold_apply(int on);

#endif
