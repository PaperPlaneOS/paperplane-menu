/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: PaperPlane's Wi-Fi, as the menu sees it.
 *
 * PaperPlane owns Wi-Fi (its system/lib/paperplane/ppwifi). The
 * menu reads ppwifi's small files under /run/ppwifi and starts ppwifi's commands, which return
 * at once and work detached; it never waits for one. On an image without Wi-Fi
 * (/etc/ppwifi/device.conf missing) none of this does anything. Never on the first-frame path.
 *
 * The parsers are pure (tests/unit/wifi_test.c). The rest reads tmpfs files and spawns, nothing else. */
#ifndef PP_WIFI_H
#define PP_WIFI_H

#include <stddef.h>
#include <stdint.h>

#define PP_SSID_MAX 32
#define PP_WIFI_NETS 48

enum pp_wifi_state { WIFI_OFF, WIFI_STARTING, WIFI_ON, WIFI_STOPPING, WIFI_STUCK };
enum pp_wifi_scan { SCAN_IDLE, SCAN_RUNNING, SCAN_DONE, SCAN_FAILED };
enum pp_wifi_conn { CONN_IDLE, CONN_RUNNING, CONN_ASSOCIATED, CONN_OK, CONN_FAILED };
/* What a network asks for, from its scan flags. Only OPEN and PSK can be joined here: PaperPlane's
 * wpa_supplicant has no SAE, EAP or WEP. */
enum pp_wifi_sec { SEC_OPEN, SEC_PSK, SEC_SAE_ONLY, SEC_EAP, SEC_WEP, SEC_OTHER };
/* The status bar's icon. */
enum pp_wifi_icon { ICON_NONE, ICON_ON, ICON_CONNECTED };

struct pp_ssid {
	uint8_t b[PP_SSID_MAX];
	int len; /* 0: none */
};

/* run/ppwifi/summary. valid 0: no file (Wi-Fi not used this boot), which reads as off. */
struct pp_wifi_summary {
	int valid;
	char gen[24];
	int wifi;      /* enum pp_wifi_state */
	char link[24]; /* wpa_supplicant's wpa_state */
	struct pp_ssid ssid;
	char ip[48];
	int connected;
	int scan;      /* enum pp_wifi_scan */
	int scan_count;
	int connect;   /* enum pp_wifi_conn */
	struct pp_ssid connect_ssid;
	char reason[24];
};

struct pp_wifi_net {
	struct pp_ssid ssid;
	int signal; /* dBm */
	int sec;    /* enum pp_wifi_sec */
	int saved;
};

/* ---- pure ---- */
int pp_wifi_parse_summary(const char *text, size_t len, struct pp_wifi_summary *out);
/* Lowercase hex of the bytes (out holds 2 * PP_SSID_MAX + 1). */
void pp_ssid_hex(const struct pp_ssid *s, char *out);
/* Hex (either case) to bytes. Returns 0, or -1 for anything that isn't 1-32 bytes of hex. */
int pp_ssid_from_hex(const char *hex, size_t len, struct pp_ssid *out);
/* wpa_supplicant's printf_encode undone (\" \\ \e \n \r \t \xHH). -1 if too long or bad. */
int pp_ssid_unescape(const char *text, size_t len, struct pp_ssid *out);
int pp_ssid_eq(const struct pp_ssid *a, const struct pp_ssid *b);
/* A hidden network: no name, or only NUL bytes. */
int pp_ssid_hidden(const struct pp_ssid *s);
int pp_wifi_security(const char *flags);
/* 0..4 bars from dBm. */
int pp_wifi_bars(int dbm);
/* Scan results (bssid TAB freq TAB signal TAB flags TAB ssid lines): one entry per name,
 * its strongest access point, strongest first, hidden ones left out; then saved marked from
 * the saved list (one hex per line). Returns the count. */
int pp_wifi_parse_networks(const char *scan, size_t scan_len, const char *saved, size_t saved_len,
                           struct pp_wifi_net *out, int max);
enum pp_wifi_icon pp_wifi_icon_for(const struct pp_wifi_summary *s);

/* ---- files and commands ---- */
/* /etc/ppwifi/device.conf exists. Looked at once, then remembered. Always 0 on a device whose facts
 * say it has no Wi-Fi (device_facts.h PP_CAP_WIFI 0), so the Wi-Fi, time and file transfer rows and
 * the status bar icon follow. Never asked before pp_facts_read (main.c). */
int pp_wifi_available(void);
/* Reads run/ppwifi/summary. Returns 1 if it changed since the last read into *s. */
int pp_wifi_read_summary(struct pp_wifi_summary *s);
/* Connected at this moment, by the same file. */
int pp_wifi_connected(void);
/* Reads run/ppwifi/scan_results and run/ppwifi/saved. Returns the count. */
int pp_wifi_read_networks(struct pp_wifi_net *out, int max);
/* Starts "ppwifi WORD [ARG1 [ARG2]]" with posix_spawn and does not wait: ppwifi returns at
 * once anyway. ARG2 may be a password: never logged. Returns 0 if it started. */
int pp_wifi_command(const char *word, const char *arg1, const char *arg2);
/* Reaps finished commands. Cheap; call it on any pass of the main loop. */
void pp_wifi_reap(void);

/* The status thread's copy, read every few seconds there (battery.c), for the status bar and
 * the Settings row. pp_wifi_status_poll returns 1 when what they show changed. */
int pp_wifi_status_poll(void);
void pp_wifi_status_get(struct pp_wifi_summary *out);

/* One of PaperPlane's commands in /lib/paperplane (PROG WORD [ARG1]), not waited for: each returns at once, and is
 * reaped with the Wi-Fi commands. Returns posix_spawn's error, 0 when it started. */
int pp_base_command(const char *prog, const char *word, const char *arg1);

/* ---- PaperPlane's clock: its pptime ---- */
/* The image sets the time over Wi-Fi: Wi-Fi, /lib/paperplane/pptime and /usr/sbin/ppsntp are
 * there. Looked at once, then remembered. Settings shows "Set time automatically" only then. */
int pp_time_auto_available(void);
/* "Set time automatically" as saved on GAMES (PaperPlane/time/auto): 1 unless it says 0. Reads
 * the card: call it after the first frame, when Settings opens. */
int pp_time_auto_read(void);
/* Starts "pptime auto on|off", which saves the choice and, when turned on with a lease, sets the
 * time at once. Does not wait. Returns 0 if it started. */
int pp_time_auto_set(int on);

/* ---- PaperPlane's SSH server: its ppssh ---- */
/* The image has it: Wi-Fi, /lib/paperplane/ppssh and /usr/sbin/dropbear are there. Looked at once,
 * then remembered. Settings shows "SSH" after "Wi-Fi" only then. */
int pp_ssh_available(void);
/* "SSH" as saved on GAMES (PaperPlane/ssh/enabled): 1 only if it says 1 (off by default). Reads
 * the card: call it after the first frame, when Settings opens. */
int pp_ssh_read(void);
/* Starts "ppssh on|off", which saves the choice and starts or stops the server (it runs only while
 * Wi-Fi is on too). Does not wait. Returns 0 if it started. */
int pp_ssh_set(int on);

#endif
