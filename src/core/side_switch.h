/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the slide switch on a device's side (EV_SW, SW_MUTE_DEVICE: the TrimUI Brick's) and what Settings >
 * Side switch gives it: mute, night mode, or both. Night mode is a warmer picture (platform.h pp_night_set) with a
 * brightness of its own: while it is on, Brightness (Settings and its keys) is night mode's, as the volume is
 * Bluetooth's while a Bluetooth device plays (settings.h pp_settings_light). The switch works in games too: the menu
 * keeps reading it, and both the mixer and the panel's colours hold whichever program plays or draws. */
#ifndef PP_SIDE_SWITCH_H
#define PP_SIDE_SWITCH_H

struct pp_settings;

/* The switch's position, 1 on (slid down). Kept until the settings are known, then done. */
void pp_side_switch_event(int on);
/* The settings, once read and after every change to them. Does what changed; cheap when nothing did. Any thread. */
void pp_side_switch_settings(const struct pp_settings *s);
/* 1 once after the brightness in force changed with the switch: Settings shows it, so draw again. */
int pp_side_switch_changed(void);
/* The device has the switch: its input node was found ($PP_SIDE_SWITCH in the host build). */
int pp_side_switch_present(void);
/* Host and unit tests: as at the start. */
void pp_side_switch_reset(void);

#endif
