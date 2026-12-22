/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: network details masked in a log written to GAMES. */
#ifndef PP_NET_MASK_H_
#define PP_NET_MASK_H_

#include <stddef.h>

/* pp_net_mask: IN (N bytes, lines) into OUT (at most CAP bytes, not terminated) without network names, MAC addresses
 * or IP addresses (no network details in any log written to BOOT or GAMES), by the rules of
 * PaperPlane's boot record (its boot-record.sh mask_net), line by line:
 *   - a line that starts ssid= or bssid=: ssid=set (the rest of the line goes);
 *   - ssid_hex, connect_ssid_hex, bssid, ip, router, dns, addr, gateway, serverid, server_ip = a value that starts with
 *     a hex digit (after a character that is not a letter, digit or _): key=set, up to a space, ',' or ';';
 *   - a ScreenScraper request's sspassword=, devpassword=, devid= (not part of a longer word) and a query's ?ssid= or
 *     &ssid=: key=set, up to a space or '&';
 *   - SSID 'name' (also SSID='name', SSID = 'name'): SSID '<ssid>', to the line's last ' (a name may hold one);
 *     ssid="name": ssid="<ssid>", to the line's last " (a name may hold an escaped one);
 *   - a MAC address (six hex pairs, ':', '-' or '_' between, as in BlueZ object paths): <mac>;
 *   - an IPv4 address (not part of a longer dotted number; a full stop may end it): <ip>;
 *   - an IPv6 address (eight groups, or one "::"; a whole word of hex digits and ':'): <ip>.
 * Everything else is copied as it is. Returns the bytes written; a line that would not fit ends the output there.
 * Never before the first frame. */
size_t pp_net_mask(const char *in, size_t n, char *out, size_t cap);
/* pp_net_mask, and before it the names of input devices a person can rename (Bluetooth, USB and virtual ones) in the
 * kernel's lines and RetroArch's joypad lines, and the RetroAchievements account's in rcheevos' lines, as <name>. builtin (the device's own gamepad, or NULL) is kept. */
size_t pp_log_mask(const char *in, size_t n, char *out, size_t cap, const char *builtin);
/* pp_log_mask from one file descriptor to another, line by line. 0, or -1 on a read or write error. */
int pp_log_mask_copy(int in, int out, const char *builtin);

#endif
