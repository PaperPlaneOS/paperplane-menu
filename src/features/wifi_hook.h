/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: PaperPlane's Wi-Fi sleep hook.
 *
 * PaperPlane (its system/lib/paperplane/ppwifi) owns Wi-Fi; the menu only tells it
 * about sleeps, on a device whose image has Wi-Fi (/etc/ppwifi/device.conf), and does nothing
 * at all otherwise. Never on the first-frame path. */
#ifndef PP_WIFI_HOOK_H
#define PP_WIFI_HOOK_H

/* Before pp_sleep: Wi-Fi fully off (its modules unloaded). ppwifi bounds itself (its 10 s
 * budget, then a 0.5 s try for each step left; under 2 s normally); it is waited for here up to
 * PP_WIFI_SUSPEND_WAIT_MS, then the sleep goes ahead anyway. Returns ppwifi's status: 0 when
 * everything is off. */
#define PP_WIFI_SUSPEND_WAIT_MS 15000
int pp_wifi_suspend(void);
/* After every suspend, also when the kernel refused the sleep, but not after the Power off delay
 * alarm: in the menu once it draws again, in a game once the game's wake is done (the game runs on). ppwifi returns at once and brings Wi-Fi back detached,
 * only if suspend turned it off. */
void pp_wifi_resume(void);

#endif
