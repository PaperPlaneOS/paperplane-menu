/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the Tailscale and Syncthing screens (netapps_screen.h).
 *
 * Its wording. Settings > Network: the rows "Tailscale" and "Syncthing" with "Off", "On", "Sign in", "Syncing...";
 * Tailscale's hint its name and address. Tailscale: the switch row "Tailscale", the status line ("Starting...",
 * "Connecting...", "Connected", "Not signed in", "Waiting for approval", "Wi-Fi not connected", "Card not ready",
 * "Failed to start Tailscale"), "Scan to sign in" and the link without "https://", "Name" and "Address", the question
 * "Sign out of Tailscale?". Syncthing: the switch row "Syncthing", the status line ("Starting...", "Up to date",
 * "Syncing...", "No devices", "Not connected", "Wi-Fi not connected", "Card not ready", "Failed to start Syncthing"), the
 * rows "Sync now", "Folders" (the count on, or "N new"), "Devices" ("N connected" or "N new"), "Web page". Folders:
 * each folder with "On" or "Off", an offered one "New", the question "Sync <name> from <device>?". Devices: the tags
 * "Connected", "Paired", "New", the empty list's "No devices", the questions "Pair <name>?" and "Forget <name>?" with
 * "It goes from the paired devices.". Device ID: this device's name, its ID in groups of 7 and its QR code. Web page:
 * "Address" and "Username" (and "Password" while it is the default) with the web page's address and its QR code. Footers: "Left/Right Change    B Back",
 * "A Open Wi-Fi    B Back", "X Sign out    B Back", "B Back", "A Sync    B Back", "A Open    B Back",
 * "A Accept    Y Decline    B Back", "A Pair  X Show ID  Y Forget  B Back"; questions "A Yes     B No". Anything
 * else it might say is left unsaid. */
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "chrome.h"
#include "draw.h"
#include "hints.h"
#include "lang.h"
#include "layout.h"
#include "netapps_screen.h"
#include "qrcodegen.h"
#include "theme.h"
#include "ui_colours.h"
#include "wifi.h"

#define LAY       pp_layout
#define TEXT_X    (LAY.margin)
#define CW        (LAY.cw)
#define ROW_H     (LAY.row_h)
#define FOOT_Y    (LAY.bottom)
/* As the Bluetooth screen (layout.h pp_layout.wifi): the switch in the list's first row, the status line under it,
 * then what the status needs (Tailscale) or the rows that open something (Syncthing). */
#define SWITCH_Y  (LAY.list.y)
#define STATUS_Y  (LAY.wifi.info_y)
#define BODY_Y    (LAY.wifi.list_y)
/* Folders and Devices: a list from the list's top. */
#define LIST_Y    (LAY.list.y)
#define LIST_ROWS (LAY.rows)
#define TAG_COLS  9 /* "Connected", wider than "< Off >" and "New" */
#define TAG_X     (pp_screen.w - TEXT_X - LAY.scroll_room - TAG_COLS * CW)
#define NAME_COLS ((TAG_X - 8 - TEXT_X) / CW)
/* Device ID and Web page: File transfer's regions (layout.h pp_layout.xfer): values left, the QR code right. */
#define VALUE_FONT (LAY.xfer.value_title ? &pp_font_title : &pp_font_body)
#define QR_X      (LAY.xfer.qr.x)
#define QR_Y      (LAY.xfer.qr.y)
#define QR_BOX    (LAY.xfer.qr.w)
#define VALUES_Y  (LAY.xfer.values_y)
/* A question's title, title-font columns: 30, fewer where the dialog is narrower (steps 2 and 3). */
#define ASK_COLS  ((LAY.dialog.w - 32) / pp_font_title.w < 30 ? (LAY.dialog.w - 32) / pp_font_title.w : 30)
#define YES_NO    N_("A Yes     B No")
#define FORGET_WHAT N_("It goes from the paired devices.")
#define SYNC_ROWS 4 /* Sync now, Folders, Devices, Web page */
#define LOGIN_AGAIN_MS 30000
#define CHANGES_MAX 8
#define GUI_PORT  8384 /* Syncthing's web page (PaperPlane's /etc/ppsync/config.xml) */
/* The web page's password as the first start makes it (PaperPlane's ppsync), shown while the screen file says it is
 * still in use (default_password=1). */
#define WEB_PASSWORD "paperplane"
/* The longest things these screens draw beside a QR code: a sign-in link (Tailscale's are about 45 characters; room
 * for more), the web page's address, a device ID. */
#define LONGEST_LOGIN "https://login.tailscale.com/a/0123456789abcdef0123456789abcdef"
#define LONGEST_WEB "https://255.255.255.255:8384"
#define LONGEST_ID "ABCDEFG-HIJKLMN-OPQRSTU-VWXYZ23-4567ABC-DEFGHIJ-KLMNOPQ-RSTUVWX"
#define LINK_HEAD "login.tailscale.com/a/" /* the link's short form breaks after it where it does not fit */

static const char *const g_usual[] = { "Saves", "States", "Screenshots" };
#define USUAL_COUNT 3

static const char *const g_footers[] = { N_("Left/Right Change    B Back"), N_("A Open Wi-Fi    B Back"),
                                         N_("X Sign out    B Back"), N_("B Back"), N_("A Sync    B Back"), N_("A Open    B Back"),
                                         N_("A Accept    Y Decline    B Back"), N_("A Pair  X Show ID  Y Forget  B Back") };
static const char *const g_status[] = { N_("Starting..."), N_("Connecting..."), N_("Connected"), N_("Not signed in"),
                                        N_("Waiting for approval"), N_("Wi-Fi not connected"), N_("Card not ready"),
                                        N_("Failed to start Tailscale"), N_("Up to date"), N_("Syncing..."), N_("No devices"),
                                        N_("Not connected"), N_("Failed to start Syncthing") };

/* The side of Tailscale's QR code: File transfer's, or less where it would reach the footer. */
static int ts_qr_side(void)
{
	int room = FOOT_Y - 4 - BODY_Y;
	return QR_BOX < room ? QR_BOX : room;
}
static int ts_left_cols(void) { return (pp_screen.w - TEXT_X - ts_qr_side() - TEXT_X - TEXT_X) / CW; }

/* A QR code of text with modules of 3 px or more in a box of side px. */
static int qr_fits(const char *text, int side)
{
	uint8_t qr[qrcodegen_BUFFER_LEN_FOR_VERSION(10)], tmp[sizeof qr];
	return qrcodegen_encodeText(text, tmp, qr, qrcodegen_Ecc_MEDIUM, 1, 10, qrcodegen_Mask_AUTO, true) &&
	       side / (qrcodegen_getSize(qr) + 8) >= 3;
}

/* A folder's switch in the tag column: its own words ("folder"), shorter in some languages than Settings' On and Off. */
#define FOLDER_ON TC("folder", "On")
#define FOLDER_OFF TC("folder", "Off")

/* The widest of a folder switch's values, "< Off >", in columns. */
static int switch_cols(void)
{
	int on = (int)pp_text_cols(FOLDER_ON), off = (int)pp_text_cols(FOLDER_OFF);
	return 4 + (on > off ? on : off);
}

int pp_nsc_layout_check(char *why, size_t whylen)
{
	const int cols = (pp_screen.w - 2 * TEXT_X) / CW;
	PP_LAYOUT_RULE(BODY_Y + SYNC_ROWS * ROW_H <= FOOT_Y, "Syncthing: its rows reach the footer");
	PP_LAYOUT_RULE(STATUS_Y + LAY.lh <= BODY_Y - 5, "Tailscale: the status line reaches what is under it");
	PP_LAYOUT_RULE((int)strlen("Tailscale") + 2 + switch_cols() <= cols, "Tailscale: the switch row does not fit");
	for (size_t i = 0; i < sizeof g_status / sizeof g_status[0]; i++)
		PP_LAYOUT_RULE(pp_layout_line_fits(pp_tr(g_status[i]), (int)pp_text_cols(pp_tr(g_status[i])), pp_screen.w - 2 * TEXT_X),
		               "Tailscale: a status line does not fit");
	/* The sign-in: its line and its link's first part beside the code, the code readable; the name and the address. */
	PP_LAYOUT_RULE(ts_left_cols() >= (int)strlen(LINK_HEAD) && pp_layout_cols_fit(T("Scan to sign in"), ts_left_cols()) &&
	               qr_fits(LONGEST_LOGIN, ts_qr_side()), "Tailscale: no room for the sign-in");
	PP_LAYOUT_RULE((int)pp_text_cols(T("Name")) + 2 <= 10 &&
	               (int)pp_text_cols(T("Address")) + 2 + (int)strlen("255.255.255.255") <= cols, "Tailscale: a row does not fit");
	char n_new[64], n_connected[64];
	snprintf(n_new, sizeof n_new, TN("%d new", "%d new", 99), 99);
	snprintf(n_connected, sizeof n_connected, TN("%d connected", "%d connected", 99), 99);
	const int count = pp_text_cols(n_new) > pp_text_cols(n_connected) ? (int)pp_text_cols(n_new) : (int)pp_text_cols(n_connected);
	PP_LAYOUT_RULE((int)strlen("Syncthing") + 2 + (int)pp_text_cols(T("Up to date")) <= cols &&
	               (int)pp_text_cols(T("Devices")) + 2 + count <= cols && (int)pp_text_cols(T("Folders")) + 2 + count <= cols,
	               "Syncthing: a row does not fit");
	PP_LAYOUT_RULE(LIST_ROWS >= 3 && NAME_COLS >= 16, "Folders: no room for a name");
	PP_LAYOUT_RULE(switch_cols() <= TAG_COLS && pp_layout_cols_fit(T("New"), TAG_COLS) &&
	               pp_layout_cols_fit(T("Connected"), TAG_COLS) && pp_layout_cols_fit(T("Paired"), TAG_COLS),
	               "Folders: a value does not fit");
	PP_LAYOUT_RULE(pp_layout_line_fits(T("No devices"), (int)pp_text_cols(T("No devices")), pp_screen.w - 2 * TEXT_X),
	               "Devices: a message does not fit");
	/* The questions: 30 title-font columns (20 at steps 2 and 3), the second line, the answers. */
	const struct pp_rect *d = &LAY.dialog;
	PP_LAYOUT_RULE(ASK_COLS >= (LAY.step == PP_STEP_1 ? 30 : 20) && ASK_COLS * pp_font_title.w + 32 <= d->w &&
	               pp_layout_cols_fit(T("Sign out of Tailscale?"), ASK_COLS) && (int)pp_text_cols(pp_tr(YES_NO)) * CW + 32 <= d->w &&
	               pp_layout_line_fits(pp_tr(FORGET_WHAT), (int)pp_text_cols(pp_tr(FORGET_WHAT)), d->w - 32),
	               "Tailscale: a question does not fit");
	/* Device ID and Web page: the values beside a readable code. */
	PP_LAYOUT_RULE((int)strlen(LONGEST_WEB) <= LAY.xfer.text_cols && qr_fits(LONGEST_WEB, QR_BOX) && qr_fits(LONGEST_ID, QR_BOX) &&
	               (int)strlen("ABCDEFG-HIJKLMN-") * CW <= QR_X - TEXT_X && pp_layout_cols_fit(T("Address"), LAY.xfer.text_cols) &&
	               pp_layout_cols_fit(T("Username"), LAY.xfer.text_cols) && pp_layout_cols_fit(T("Password"), LAY.xfer.text_cols) &&
	               (int)strlen(WEB_PASSWORD) <= LAY.xfer.text_cols, "Web page: no room for the address");
	PP_LAYOUT_RULE(VALUES_Y + LAY.lh * 6 <= FOOT_Y, "Device ID: its lines reach the footer");
	PP_LAYOUT_RULE((int)pp_text_cols(T("Wi-Fi not connected")) * pp_font_title.w <= pp_screen.w - 2 * TEXT_X,
	               "Web page: a message does not fit");
	for (size_t i = 0; i < sizeof g_footers / sizeof g_footers[0]; i++)
		PP_LAYOUT_RULE(pp_layout_hints_fit(pp_tr(g_footers[i])), "Tailscale: the hints do not fit the footer");
	return 0;
}

/* ---- state ---- */

enum page { PG_TS, PG_SYNC, PG_FOLDERS, PG_DEVICES, PG_DEVICE_ID, PG_WEB };
enum ask { ASK_NONE, ASK_SIGN_OUT, ASK_ACCEPT, ASK_PAIR, ASK_FORGET };
/* Tailscale's state as shown. */
enum ts_view { TV_OFF, TV_WIFI_OFF, TV_CARD, TV_FAILED, TV_STARTING, TV_CONNECTING, TV_SIGN_IN, TV_WAITING, TV_CONNECTED };
/* A row of Folders: a folder Syncthing has, one of the usual ones it has not yet, or an offer. */
enum frow_kind { FR_FOLDER, FR_USUAL, FR_OFFER };
struct frow { int kind, idx; };
/* A row of Devices: a paired one, or one that asks. */
struct drow { int asking, idx; };

static struct {
	int open, app, page;
	struct pp_wifi_summary wifi;
	struct pp_ts_status ts;
	struct pp_sync_status sy;
	int enabled;           /* the switch as saved on GAMES */
	int pend_on;           /* -1, or the switch as asked until its command ends */
	long pend_pid;
	long refresh_pid;
	uint64_t next_poll, next_refresh;
	int sel, top;          /* the page's row */
	int sync_sel;          /* the Syncthing screen's row, kept while a page it opened shows */
	long scan_pid;         /* Sync now, until its scan ends */
	long login_pid;        /* "ppts login" asked from here */
	uint64_t login_at;
	int login_asked;       /* a link asked for since the screen opened or the last sign-out */
	long signout_pid;
	/* The changes asked for (ppsync act), one run at a time in order: the first is under way while act_pid is set.
	 * Each: its word and keys (a folder's ID, a usual folder's name, an offer's folder and device, a device's ID); the
	 * rows show their effect until each ends. */
	long act_pid;
	struct change { char word[16], key[PP_SYNC_ID], key2[PP_SYNC_ID]; } changes[CHANGES_MAX];
	int nchanges;
	int ask;
	char ask_a[PP_SYNC_ID], ask_b[PP_SYNC_ID];
	char ask_name[PP_SYNC_TEXT], ask_from[PP_SYNC_TEXT];
	/* The rows of Folders and Devices, made from the screen file at each read. */
	struct frow frows[USUAL_COUNT + 2 * PP_SYNC_MAX];
	int nfrows;
	struct drow drows[2 * PP_SYNC_MAX];
	int ndrows;
	char sel_key[PP_SYNC_ID]; /* keeps the selection on its row when the list changes */
	/* The QR code drawn last and what it says. */
	char qr_for[200];
	uint8_t qr[qrcodegen_BUFFER_LEN_FOR_VERSION(10)];
	int qr_ok;
} n = { .pend_on = -1 };

static int shown_on(void) { return n.pend_on >= 0 ? n.pend_on : n.enabled; }
static int sync_ready(void) { return n.sy.state == PP_NS_ON && n.sy.screen.valid; }

static enum ts_view ts_view(void)
{
	if (!shown_on()) return TV_OFF;
	if (!n.wifi.connected) return TV_WIFI_OFF;
	if (n.ts.state == PP_NS_FAILED) return strcmp(n.ts.error, "no_games") ? TV_FAILED : TV_CARD;
	if (n.ts.state != PP_NS_ON || !n.ts.backend[0]) return TV_STARTING;
	if (!strcmp(n.ts.backend, "Running")) return TV_CONNECTED;
	if (!strcmp(n.ts.backend, "NeedsLogin")) return TV_SIGN_IN;
	if (!strcmp(n.ts.backend, "NeedsMachineAuth")) return TV_WAITING;
	return TV_CONNECTING;
}

/* Syncthing's status line in English (draw_status translates it; the host tests' log has it as it is), or "" (*warn 1
 * for a failure). */
static const char *sync_line(int *warn)
{
	*warn = 0;
	if (!shown_on()) return "";
	if (!n.wifi.connected) return N_("Wi-Fi not connected");
	if (n.sy.state == PP_NS_FAILED) {
		*warn = 1;
		return strcmp(n.sy.error, "no_games") ? N_("Failed to start Syncthing") : N_("Card not ready");
	}
	if (!sync_ready()) return N_("Starting...");
	if (n.scan_pid > 0) return N_("Syncing...");
	switch (n.sy.screen.status) {
	case PP_SYNC_NODEVICES: return N_("No devices");
	case PP_SYNC_NOTCONNECTED: return N_("Not connected");
	case PP_SYNC_SYNCING: return N_("Syncing...");
	case PP_SYNC_UPTODATE: return N_("Up to date");
	default: return N_("Starting...");
	}
}

/* Tailscale's, as Syncthing's. */
static const char *ts_line(int *warn)
{
	*warn = 0;
	switch (ts_view()) {
	case TV_WIFI_OFF: return N_("Wi-Fi not connected");
	case TV_CARD: *warn = 1; return N_("Card not ready");
	case TV_FAILED: *warn = 1; return N_("Failed to start Tailscale");
	case TV_STARTING: return N_("Starting...");
	case TV_CONNECTING: return N_("Connecting...");
	case TV_SIGN_IN: return N_("Not signed in");
	case TV_WAITING: return N_("Waiting for approval");
	case TV_CONNECTED: return N_("Connected");
	default: return "";
	}
}

/* ---- Folders' and Devices' rows ---- */

static const struct pp_sync_screen *scr(void) { return &n.sy.screen; }

/* The usual folder's row is the folder Syncthing has at GAMES/NAME (FAT32: any case), if any. */
static int folder_at(const char *name)
{
	for (int i = 0; i < scr()->nfolders; i++)
		if (!strcasecmp(scr()->folders[i].path, name)) return i;
	return -1;
}

static int offer_named(const char *name)
{
	for (int i = 0; i < scr()->noffers; i++)
		if (!strcasecmp(scr()->offers[i].label, name)) return i;
	return -1;
}

/* A change under way or waiting with that word and keys: the offer declined or accepted, the device forgotten or
 * paired, the usual folder made. */
static int hidden(const char *word, const char *key, const char *key2)
{
	for (int i = 0; i < n.nchanges; i++) {
		const struct change *c = &n.changes[i];
		if (!strcmp(c->word, word) && !strcmp(c->key, key) && (!key2 || !strcmp(c->key2, key2))) return 1;
	}
	return 0;
}

/* A folder's switch as the last change asked for it says, else as Syncthing has it. */
static int folder_on(const struct pp_sync_folder *f)
{
	int on = f->on;
	for (int i = 0; i < n.nchanges; i++)
		if (!strcmp(n.changes[i].key, f->id) && !strncmp(n.changes[i].word, "folder-", 7)) on = !strcmp(n.changes[i].word, "folder-on");
	return on;
}

/* The first change waiting, started. */
static void next_change(uint64_t now)
{
	while (n.nchanges > 0 && n.act_pid <= 0) {
		const struct change *c = &n.changes[0];
		long pid = pp_netapp_command(PP_NET_SYNCTHING, "act", c->word, c->key, c->key2[0] ? c->key2 : NULL);
		if (pid > 0) {
			n.act_pid = pid;
			n.next_poll = now + 150;
			return;
		}
		memmove(&n.changes[0], &n.changes[1], sizeof n.changes[0] * (size_t)--n.nchanges); /* not started: dropped */
	}
}

static void frow_key(const struct frow *r, char *out, size_t cap)
{
	if (r->kind == FR_FOLDER) snprintf(out, cap, "f:%s", scr()->folders[r->idx].id);
	else if (r->kind == FR_USUAL) snprintf(out, cap, "u:%s", g_usual[r->idx]);
	else snprintf(out, cap, "o:%s", scr()->offers[r->idx].folder);
}

static void drow_key(const struct drow *r, char *out, size_t cap)
{
	snprintf(out, cap, "%c:%s", r->asking ? 'a' : 'd', r->asking ? scr()->asking[r->idx].id : scr()->devices[r->idx].id);
}

/* Folders: the usual folders first (Syncthing's folder at that place, or the row that makes it; none while a device
 * offers one of that name: its offer is the row), then Syncthing's other folders by label, then the offers by
 * label. Devices: the paired ones by name, then those that ask. */
static void make_rows(void)
{
	int used[PP_SYNC_MAX] = { 0 };
	n.nfrows = 0;
	for (int u = 0; u < USUAL_COUNT; u++) {
		int f = folder_at(g_usual[u]);
		if (f >= 0) {
			used[f] = 1;
			n.frows[n.nfrows++] = (struct frow){ FR_FOLDER, f };
		} else if (offer_named(g_usual[u]) < 0) {
			n.frows[n.nfrows++] = (struct frow){ FR_USUAL, u };
		}
	}
	int first = n.nfrows;
	for (int i = 0; i < scr()->nfolders; i++)
		if (!used[i]) n.frows[n.nfrows++] = (struct frow){ FR_FOLDER, i };
	for (int i = first + 1; i < n.nfrows; i++) /* by label: a few rows, insertion */
		for (int j = i; j > first && strcasecmp(scr()->folders[n.frows[j - 1].idx].label, scr()->folders[n.frows[j].idx].label) > 0; j--) {
			struct frow t = n.frows[j];
			n.frows[j] = n.frows[j - 1];
			n.frows[j - 1] = t;
		}
	for (int i = 0; i < scr()->noffers; i++) /* one being declined is gone already */
		if (!hidden("decline", scr()->offers[i].folder, scr()->offers[i].device)) n.frows[n.nfrows++] = (struct frow){ FR_OFFER, i };
	n.ndrows = 0;
	struct drow paired[PP_SYNC_MAX];
	int np = 0;
	for (int i = 0; i < scr()->ndevices; i++)
		if (!hidden("forget", scr()->devices[i].id, NULL)) paired[np++] = (struct drow){ 0, i };
	for (int i = 1; i < np; i++)
		for (int j = i; j > 0 && strcasecmp(scr()->devices[paired[j - 1].idx].name, scr()->devices[paired[j].idx].name) > 0; j--) {
			struct drow t = paired[j];
			paired[j] = paired[j - 1];
			paired[j - 1] = t;
		}
	for (int i = 0; i < np; i++) n.drows[n.ndrows++] = paired[i];
	for (int i = 0; i < scr()->nasking; i++) n.drows[n.ndrows++] = (struct drow){ 1, i };
}

static int page_rows(void)
{
	switch (n.page) {
	case PG_SYNC: return sync_ready() && n.wifi.connected && shown_on() ? 1 + SYNC_ROWS : 1;
	case PG_FOLDERS: return n.nfrows;
	case PG_DEVICES: return n.ndrows;
	default: return 1;
	}
}

static void clamp_sel(void)
{
	int rows = page_rows(), vis = n.page == PG_FOLDERS || n.page == PG_DEVICES ? LIST_ROWS : rows;
	if (n.sel >= rows) n.sel = rows - 1;
	if (n.sel < 0) n.sel = 0;
	if (n.sel < n.top) n.top = n.sel;
	if (n.sel >= n.top + vis) n.top = n.sel - vis + 1;
	if (n.top > rows - vis) n.top = rows - vis;
	if (n.top < 0) n.top = 0;
	n.sel_key[0] = 0;
	if (n.page == PG_FOLDERS && n.sel < n.nfrows) frow_key(&n.frows[n.sel], n.sel_key, sizeof n.sel_key);
	if (n.page == PG_DEVICES && n.sel < n.ndrows) drow_key(&n.drows[n.sel], n.sel_key, sizeof n.sel_key);
}

/* After the rows were made again: the same row stays selected. */
static void keep_sel(void)
{
	char key[PP_SYNC_ID + 4];
	if (n.sel_key[0] && n.page == PG_FOLDERS) {
		for (int i = 0; i < n.nfrows; i++) {
			frow_key(&n.frows[i], key, sizeof key);
			if (!strcmp(key, n.sel_key)) { n.sel = i; break; }
		}
	} else if (n.sel_key[0] && n.page == PG_DEVICES) {
		for (int i = 0; i < n.ndrows; i++) {
			drow_key(&n.drows[i], key, sizeof key);
			if (!strcmp(key, n.sel_key)) { n.sel = i; break; }
		}
	}
	clamp_sel();
}

/* ---- reading and asking ---- */

static void go_page(int page)
{
	if (page == PG_SYNC && n.page != PG_TS) {
		n.page = page;
		n.sel = n.sync_sel;
		n.top = 0;
	} else {
		if (n.page == PG_SYNC) n.sync_sel = n.sel;
		n.page = page;
		n.sel = n.top = 0;
	}
	n.sel_key[0] = 0;
	clamp_sel();
}

static void refresh(uint64_t now)
{
	if (!pp_netapp_done(n.refresh_pid)) return;
	int running = n.app == PP_NET_TAILSCALE ? n.ts.state == PP_NS_ON : n.sy.state == PP_NS_ON;
	n.next_refresh = now + NSC_REFRESH_MS;
	n.refresh_pid = running ? pp_netapp_command(n.app, n.app == PP_NET_TAILSCALE ? "refresh" : "screen", NULL, NULL, NULL) : 0;
}

static void read_files(uint64_t now)
{
	pp_wifi_read_summary(&n.wifi);
	if (n.pend_on >= 0 && pp_netapp_done(n.pend_pid)) { /* the switch saved: its file says what is */
		n.pend_on = -1;
		n.pend_pid = 0;
		n.enabled = pp_netapp_read(n.app);
	}
	if (n.app == PP_NET_TAILSCALE) {
		pp_ts_read(&n.ts);
		if (n.signout_pid > 0 && pp_netapp_done(n.signout_pid)) n.signout_pid = 0;
		/* Not signed in: a new link each time the screen opens and after a sign-out; again when one has run out (at
		 * most every LOGIN_AGAIN_MS: each ask waits for Tailscale's answer). */
		if (ts_view() == TV_SIGN_IN && !n.signout_pid && pp_netapp_done(n.login_pid) &&
		    (!n.login_asked || (!n.ts.login_url[0] && now >= n.login_at + LOGIN_AGAIN_MS))) {
			n.login_pid = pp_netapp_command(PP_NET_TAILSCALE, "login", NULL, NULL, NULL);
			n.login_asked = 1;
			n.login_at = now;
		}
	} else {
		int act_ended = n.act_pid > 0 && pp_netapp_done(n.act_pid);
		pp_sync_read(&n.sy); /* after the change's end was seen: the file it wrote last */
		if (act_ended) {
			n.act_pid = 0;
			memmove(&n.changes[0], &n.changes[1], sizeof n.changes[0] * (size_t)--n.nchanges);
			next_change(now);
		}
		if (n.scan_pid > 0 && pp_netapp_done(n.scan_pid)) {
			n.scan_pid = 0;
			refresh(now); /* the scan's end: the status now */
		}
		make_rows();
		/* A page that needs Syncthing closes when it stops (Wi-Fi off, the switch off, a failure); Web page shows its
		 * own Wi-Fi message. */
		if (n.page != PG_SYNC && !(n.page == PG_WEB && !n.wifi.connected) && (!sync_ready() || !shown_on())) {
			n.ask = ASK_NONE;
			go_page(PG_SYNC);
		}
		keep_sel();
	}
#ifdef PP_HOST
	{ /* host tests only (script waitlog): what the screen now shows, once per change (names and IDs never) */
		static char last[200];
		char cur[200];
		int warn;
		snprintf(cur, sizeof cur, "page=%d on=%d pend=%d line=%s rows=%d frows=%d drows=%d act=%d link=%d ask=%d password=%d", n.page,
		         shown_on(), n.pend_on, n.app == PP_NET_TAILSCALE ? ts_line(&warn) : sync_line(&warn), page_rows(), n.nfrows, n.ndrows,
		         n.nchanges, n.ts.login_url[0] != 0, n.ask, scr()->default_password);
		if (strcmp(cur, last)) pp_log_event("netapp_screen_host", "%s", cur);
		snprintf(last, sizeof last, "%s", cur);
	}
#endif
}

void pp_nsc_open(enum pp_netapp app, uint64_t now)
{
	memset(&n, 0, sizeof n);
	n.pend_on = -1;
	n.open = 1;
	n.app = app;
	n.page = app == PP_NET_TAILSCALE ? PG_TS : PG_SYNC;
	n.enabled = pp_netapp_read(app);
	pp_log_event("netapp_screen", "open app=%s", app == PP_NET_TAILSCALE ? "tailscale" : "syncthing");
	read_files(now);
	refresh(now);
	n.next_poll = now + NSC_POLL_MS;
}

int pp_nsc_active(void) { return n.open; }

void pp_nsc_close(void)
{
	if (!n.open) return;
	/* The changes still waiting start now, side by side (the screen no longer follows them); of several for one folder's
	 * switch only the last. */
	for (int i = n.act_pid > 0 ? 1 : 0; i < n.nchanges; i++) {
		const struct change *c = &n.changes[i];
		int later = 0;
		for (int j = i + 1; j < n.nchanges && !later; j++)
			later = !strncmp(c->word, "folder-", 7) && !strncmp(n.changes[j].word, "folder-", 7) && !strcmp(c->key, n.changes[j].key);
		if (!later) pp_netapp_command(PP_NET_SYNCTHING, "act", c->word, c->key, c->key2[0] ? c->key2 : NULL);
	}
	n.nchanges = 0;
	n.open = 0;
	memset(n.qr_for, 0, sizeof n.qr_for);
	n.qr_ok = 0;
	pp_log_event("netapp_screen", "close app=%s", n.app == PP_NET_TAILSCALE ? "tailscale" : "syncthing");
}

int pp_nsc_poll(uint64_t now)
{
	if (!n.open || now < n.next_poll) return 0;
	n.next_poll = now + NSC_POLL_MS;
	static struct pp_sync_status sy;
	struct pp_ts_status ts = n.ts;
	struct pp_wifi_summary w = n.wifi;
	int en = n.enabled, pend = n.pend_on, page = n.page, sel = n.sel, scan = n.scan_pid > 0, changes = n.nchanges;
	sy = n.sy;
	read_files(now);
	if (now >= n.next_refresh) refresh(now);
	return memcmp(&ts, &n.ts, sizeof ts) || memcmp(&sy, &n.sy, sizeof sy) || w.connected != n.wifi.connected ||
	       strcmp(w.ip, n.wifi.ip) || en != n.enabled || pend != n.pend_on || page != n.page || sel != n.sel ||
	       scan != (n.scan_pid > 0) || changes != n.nchanges;
}

int pp_nsc_timeout(uint64_t now)
{
	if (!n.open) return -1;
	return n.next_poll <= now ? 0 : (int)(n.next_poll - now);
}

/* ---- keys ---- */

static void toggle(uint64_t now)
{
	if (n.pend_on >= 0) return; /* the last one still being saved */
	int on = !shown_on();
	long pid = pp_netapp_command(n.app, on ? "on" : "off", NULL, NULL, NULL);
	if (pid <= 0) return;
	n.pend_on = on;
	n.pend_pid = pid;
	if (on) n.login_asked = 0;
	n.next_poll = now + 150;
}

/* A ppsync act, after those asked before it; the rows show its effect until it ends. */
static void act(const char *word, const char *key, const char *key2, uint64_t now)
{
	if (n.nchanges >= CHANGES_MAX) return;
	struct change *c = &n.changes[n.nchanges++];
	snprintf(c->word, sizeof c->word, "%s", word);
	snprintf(c->key, sizeof c->key, "%s", key);
	snprintf(c->key2, sizeof c->key2, "%s", key2 ? key2 : "");
	next_change(now);
	make_rows();
	keep_sel();
}

static void folder_toggle(const struct frow *r, uint64_t now)
{
	if (r->kind == FR_USUAL && !hidden("usual", g_usual[r->idx], NULL)) act("usual", g_usual[r->idx], NULL, now);
	else if (r->kind == FR_FOLDER) {
		const struct pp_sync_folder *f = &scr()->folders[r->idx];
		act(folder_on(f) ? "folder-off" : "folder-on", f->id, NULL, now);
	}
}

static void ask(int what, const char *a, const char *b, const char *name, const char *from)
{
	n.ask = what;
	snprintf(n.ask_a, sizeof n.ask_a, "%s", a ? a : "");
	snprintf(n.ask_b, sizeof n.ask_b, "%s", b ? b : "");
	snprintf(n.ask_name, sizeof n.ask_name, "%s", name ? name : "");
	snprintf(n.ask_from, sizeof n.ask_from, "%s", from ? from : "");
}

static int answer(enum pp_btn b, uint64_t now)
{
	if (b == B_A) {
		switch (n.ask) {
		case ASK_SIGN_OUT:
			n.signout_pid = pp_netapp_command(PP_NET_TAILSCALE, "logout", NULL, NULL, NULL);
			n.login_asked = 0;
			break;
		case ASK_ACCEPT: act("accept", n.ask_a, n.ask_b, now); break;
		case ASK_PAIR: act("pair", n.ask_a, NULL, now); break;
		case ASK_FORGET: act("forget", n.ask_a, NULL, now); break;
		default: break;
		}
		n.ask = ASK_NONE;
	} else if (b == B_B) {
		n.ask = ASK_NONE;
	}
	return NSC_KEEP;
}

/* Up, Down, L1 and R1 on a page's rows (as the Bluetooth screen: round at the ends, not while held). */
static int move(enum pp_btn b, int repeating, int rows, int page_rows)
{
	if (rows <= 0) return 0;
	switch (b) {
	case B_UP: n.sel = n.sel > 0 ? n.sel - 1 : repeating ? 0 : rows - 1; return 1;
	case B_DOWN: n.sel = n.sel < rows - 1 ? n.sel + 1 : repeating ? rows - 1 : 0; return 1;
	case B_L1: n.sel = n.sel > page_rows ? n.sel - page_rows : 0; return 1;
	case B_R1: n.sel = n.sel + page_rows < rows ? n.sel + page_rows : rows - 1; return 1;
	default: return 0;
	}
}

int pp_nsc_key(enum pp_btn b, int repeating, uint64_t now)
{
	if (!n.open) return NSC_KEEP;
	if (n.ask) return answer(b, now);
	switch (n.page) {
	case PG_TS: {
		enum ts_view v = ts_view();
		if (b == B_A && v == TV_WIFI_OFF) {
			pp_nsc_close();
			return NSC_OPEN_WIFI;
		}
		if (b == B_LEFT || b == B_RIGHT || b == B_A) toggle(now);
		else if (b == B_X && v == TV_CONNECTED) ask(ASK_SIGN_OUT, NULL, NULL, NULL, NULL);
		else if (b == B_B || b == B_START) {
			pp_nsc_close();
			return NSC_CLOSED;
		}
		return NSC_KEEP;
	}
	case PG_SYNC:
		if (move(b, repeating, page_rows(), page_rows())) break;
		if (n.sel == 0) {
			if (b == B_A && shown_on() && !n.wifi.connected) {
				pp_nsc_close();
				return NSC_OPEN_WIFI;
			}
			if (b == B_LEFT || b == B_RIGHT || b == B_A) toggle(now);
		} else if (b == B_A) {
			if (n.sel == 1) {
				if (n.scan_pid <= 0) n.scan_pid = pp_sync_now();
				if (n.scan_pid < 0) n.scan_pid = 0;
			} else {
				go_page(n.sel == 2 ? PG_FOLDERS : n.sel == 3 ? PG_DEVICES : PG_WEB);
				return NSC_KEEP;
			}
		}
		if (b == B_B || b == B_START) {
			pp_nsc_close();
			return NSC_CLOSED;
		}
		break;
	case PG_FOLDERS: {
		if (move(b, repeating, n.nfrows, LIST_ROWS)) break;
		const struct frow *r = n.sel < n.nfrows ? &n.frows[n.sel] : NULL;
		if (r && r->kind == FR_OFFER) {
			const struct pp_sync_offer *o = &scr()->offers[r->idx];
			if (b == B_A && !hidden("accept", o->folder, o->device)) ask(ASK_ACCEPT, o->folder, o->device, o->label, o->from);
			else if (b == B_Y && !hidden("accept", o->folder, o->device)) act("decline", o->folder, o->device, now);
		} else if (r && (b == B_LEFT || b == B_RIGHT || b == B_A)) {
			folder_toggle(r, now);
		}
		if (b == B_B || b == B_START) {
			go_page(PG_SYNC);
			return NSC_KEEP;
		}
		break;
	}
	case PG_DEVICES: {
		if (move(b, repeating, n.ndrows, LIST_ROWS)) break;
		const struct drow *r = n.sel < n.ndrows ? &n.drows[n.sel] : NULL;
		if (r && r->asking && b == B_A && !hidden("pair", scr()->asking[r->idx].id, NULL)) {
			const struct pp_sync_device *d = &scr()->asking[r->idx];
			ask(ASK_PAIR, d->id, NULL, d->name, NULL);
		} else if (r && !r->asking && b == B_Y) {
			const struct pp_sync_device *d = &scr()->devices[r->idx];
			ask(ASK_FORGET, d->id, NULL, d->name, NULL);
		} else if (b == B_X) {
			go_page(PG_DEVICE_ID);
			return NSC_KEEP;
		}
		if (b == B_B || b == B_START) {
			go_page(PG_SYNC);
			return NSC_KEEP;
		}
		break;
	}
	case PG_DEVICE_ID:
		if (b == B_B || b == B_START) {
			go_page(PG_DEVICES);
		}
		return NSC_KEEP;
	case PG_WEB:
		if (b == B_A && !n.wifi.connected) {
			pp_nsc_close();
			return NSC_OPEN_WIFI;
		}
		if (b == B_B || b == B_START) go_page(PG_SYNC);
		return NSC_KEEP;
	default: break;
	}
	clamp_sel();
	return NSC_KEEP;
}

const char *pp_nsc_title(void)
{
	static const char *const titles[] = { "Tailscale", "Syncthing", N_("Folders"), N_("Devices"), N_("Device ID"), N_("Web page") };
	return n.page == PG_TS || n.page == PG_SYNC ? titles[n.page] : pp_tr(titles[n.page]);
}

const char *pp_nsc_hints(void)
{
	if (n.ask) return "";
	switch (n.page) {
	case PG_TS:
		switch (ts_view()) {
		case TV_WIFI_OFF: return T("A Open Wi-Fi    B Back");
		case TV_CONNECTED: return T("X Sign out    B Back");
		case TV_WAITING: return T("B Back");
		default: return T("Left/Right Change    B Back");
		}
	case PG_SYNC:
		if (n.sel == 0) return shown_on() && !n.wifi.connected ? T("A Open Wi-Fi    B Back") : T("Left/Right Change    B Back");
		return n.sel == 1 ? T("A Sync    B Back") : T("A Open    B Back");
	case PG_FOLDERS:
		return n.sel < n.nfrows && n.frows[n.sel].kind == FR_OFFER ? T("A Accept    Y Decline    B Back")
		                                                            : T("Left/Right Change    B Back");
	case PG_DEVICES: return T("A Pair  X Show ID  Y Forget  B Back");
	case PG_WEB: return n.wifi.connected ? T("B Back") : T("A Open Wi-Fi    B Back");
	default: return T("B Back");
	}
}

/* ---- drawing ---- */

/* A row: the label left, the value right (in the selected row's colour when selected). */
static void draw_row(int y, const char *label, size_t label_bytes, int label_cols, const char *value, int sel, pp_px vcol)
{
	if (sel) pp_chrome_row(0, y, pp_screen.w - LAY.scroll_room, ROW_H);
	pp_px fg = sel ? ROLE.selected_text : ROLE.text;
	if (sel) pp_marquee_text(TEXT_X, y + LAY.row_text_y, label_cols, label, label_bytes, fg, ROLE.selected_row);
	else pp_text_fit(&pp_font_body, TEXT_X, y + LAY.row_text_y, label_cols, label, label_bytes, fg);
	if (value && value[0])
		pp_text(&pp_font_body, pp_screen.w - TEXT_X - LAY.scroll_room - (int)pp_utf8_cols(value, strlen(value)) * CW, y + LAY.row_text_y,
		        value, sel ? ROLE.selected_text : vcol);
}

static void draw_switch(const char *label, int sel)
{
	char text[48];
	if (sel) pp_chrome_row(0, SWITCH_Y, pp_screen.w, ROW_H);
	pp_text(&pp_font_body, TEXT_X, SWITCH_Y + LAY.row_text_y, label, sel ? ROLE.selected_text : ROLE.text);
	snprintf(text, sizeof text, sel ? "< %s >" : "%s", shown_on() ? T("On") : T("Off"));
	pp_text(&pp_font_body, pp_screen.w - TEXT_X - (int)pp_text_cols(text) * CW, SWITCH_Y + LAY.row_text_y, text, sel ? ROLE.selected_text : ROLE.text_dim);
}

static void draw_status(const char *line, int warn)
{
	if (!line[0]) return;
	line = pp_tr(line);
	const struct pp_font *f = pp_layout_line_font((int)pp_text_cols(line), pp_screen.w - 2 * TEXT_X);
	pp_text(f, TEXT_X, STATUS_Y, line, warn ? ROLE.warning : ROLE.text);
}

/* A QR code of text, centred in the square at x, y of side px (white, with its quiet zone). */
static void draw_qr(const char *text, int x, int y, int side)
{
	if (strcmp(n.qr_for, text)) {
		uint8_t tmp[sizeof n.qr];
		snprintf(n.qr_for, sizeof n.qr_for, "%s", text);
		n.qr_ok = text[0] && qrcodegen_encodeText(text, tmp, n.qr, qrcodegen_Ecc_MEDIUM, 1, 10, qrcodegen_Mask_AUTO, true);
		memset(tmp, 0, sizeof tmp);
	}
	if (!n.qr_ok) return;
	int size = qrcodegen_getSize(n.qr), quiet = 4, scale = side / (size + 2 * quiet);
	if (scale < 1) return;
	int full = (size + 2 * quiet) * scale, ox = x + (side - full) / 2, oy = y + (side - full) / 2;
	pp_fill(ox, oy, full, full, 0xFFFFFFu);
	for (int r = 0; r < size; r++)
		for (int c = 0; c < size; c++)
			if (qrcodegen_getModule(n.qr, c, r)) pp_fill(ox + (quiet + c) * scale, oy + (quiet + r) * scale, scale, scale, 0x000000u);
}

static void centred(const struct pp_font *f, int y, const char *s, pp_px c)
{
	int cols = (int)pp_utf8_cols(s, strlen(s));
	pp_text(f, (pp_screen.w - cols * f->w) / 2, y, s, c);
}

/* The question dialog (layout.h), as Bluetooth's: the title cut to fit, a second line, the answers. */
static void draw_ask(void)
{
	char title[PP_SYNC_TEXT * 2 + 32];
	const char *what = NULL;
	switch (n.ask) {
	case ASK_SIGN_OUT: snprintf(title, sizeof title, "%s", T("Sign out of Tailscale?")); break;
	case ASK_ACCEPT: snprintf(title, sizeof title, T("Sync %s from %s?"), n.ask_name, n.ask_from); break;
	case ASK_PAIR: snprintf(title, sizeof title, T("Pair %s?"), n.ask_name); break;
	case ASK_FORGET: snprintf(title, sizeof title, T("Forget %s?"), n.ask_name); what = pp_tr(FORGET_WHAT); break;
	default: return;
	}
	const struct pp_rect *d = &LAY.dialog;
	pp_marquee_hide();
	pp_chrome_dialog(d->x, d->y, d->w, d->h);
	int cols = (int)pp_utf8_cols(title, strlen(title));
	if (cols > ASK_COLS) cols = ASK_COLS;
	pp_text_fit(&pp_font_title, d->x + (d->w - cols * pp_font_title.w) / 2, d->y + LAY.dialog_row_y[0], ASK_COLS, title, strlen(title),
	            ROLE.text);
	if (what) {
		const int what_cols = (int)pp_text_cols(what);
		const struct pp_font *lf = pp_layout_line_font(what_cols, d->w - 32);
		pp_text(lf, d->x + (d->w - what_cols * lf->w) / 2, d->y + LAY.dialog_row_y[1], what, ROLE.text_dim);
	}
	const char *yes_no = pp_tr(YES_NO);
	const int yn_cols = (int)pp_text_cols(yes_no);
	pp_hints_draw(&pp_font_body, d->x + (d->w - yn_cols * CW) / 2, d->y + LAY.dialog_row_y[2], yn_cols, yes_no, ROLE.hint_key,
	              ROLE.text_dim);
}

static void draw_ts(void)
{
	int warn;
	draw_switch("Tailscale", 1);
	draw_status(ts_line(&warn), warn);
	enum ts_view v = ts_view();
	if (v == TV_SIGN_IN && n.ts.login_url[0]) {
		int side = ts_qr_side(), cols = ts_left_cols(), y = BODY_Y + LAY.row_text_y;
		const char *link = n.ts.login_url + strlen("https://");
		pp_text(&pp_font_body, TEXT_X, y, T("Scan to sign in"), ROLE.text);
		y += 2 * LAY.lh;
		const char *tail = strstr(link, "/a/");
		if ((int)strlen(link) <= cols || !tail) {
			pp_text_fit(&pp_font_body, TEXT_X, y, cols, link, strlen(link), ROLE.text_dim);
		} else { /* after "/a/" on a line of its own */
			pp_text_fit(&pp_font_body, TEXT_X, y, cols, link, (size_t)(tail + 3 - link), ROLE.text_dim);
			pp_text_fit(&pp_font_body, TEXT_X, y + LAY.lh, cols, tail + 3, strlen(tail + 3), ROLE.text_dim);
		}
		draw_qr(n.ts.login_url, pp_screen.w - TEXT_X - side, BODY_Y, side);
	} else if (v == TV_CONNECTED || v == TV_WAITING) {
		const int cols = (pp_screen.w - 2 * TEXT_X) / CW;
		const char *name = n.ts.name;
		pp_text(&pp_font_body, TEXT_X, BODY_Y + LAY.row_text_y, T("Name"), ROLE.text);
		int nc = (int)pp_utf8_cols(name, strlen(name));
		if (nc > cols - 10) nc = cols - 10;
		pp_text_fit(&pp_font_body, pp_screen.w - TEXT_X - nc * CW, BODY_Y + LAY.row_text_y, nc, name, strlen(name), ROLE.text_dim);
		if (v == TV_CONNECTED && n.ts.address[0]) {
			pp_text(&pp_font_body, TEXT_X, BODY_Y + ROW_H + LAY.row_text_y, T("Address"), ROLE.text);
			pp_text(&pp_font_body, pp_screen.w - TEXT_X - (int)strlen(n.ts.address) * CW, BODY_Y + ROW_H + LAY.row_text_y, n.ts.address, ROLE.text_dim);
		}
	}
}

/* Folders' value on the Syncthing screen: the folders on, or the offers waiting ("1 new"); Devices': those connected,
 * or those asking. Empty when none. */
static void sync_values(char *folders, char *devices, size_t cap)
{
	int on = 0, connected = 0, offers = 0;
	for (int i = 0; i < n.nfrows; i++) {
		const struct frow *r = &n.frows[i];
		if (r->kind == FR_OFFER) offers++;
		else if (r->kind == FR_FOLDER && scr()->folders[r->idx].on) on++;
	}
	for (int i = 0; i < scr()->ndevices; i++) connected += scr()->devices[i].connected;
	folders[0] = devices[0] = 0;
	if (offers) snprintf(folders, cap, TN("%d new", "%d new", offers), offers);
	else if (on) snprintf(folders, cap, "%d", on);
	if (scr()->nasking) snprintf(devices, cap, TN("%d new", "%d new", scr()->nasking), scr()->nasking);
	else if (connected) snprintf(devices, cap, TN("%d connected", "%d connected", connected), connected);
}

static void draw_sync(void)
{
	int warn;
	draw_switch("Syncthing", n.sel == 0);
	draw_status(sync_line(&warn), warn);
	if (page_rows() <= 1) return;
	char fv[64], dv[64];
	sync_values(fv, dv, sizeof fv);
	static const char *const labels[SYNC_ROWS] = { N_("Sync now"), N_("Folders"), N_("Devices"), N_("Web page") };
	const char *values[SYNC_ROWS] = { "", fv, dv, "" };
	for (int r = 0; r < SYNC_ROWS; r++) {
		const char *label = pp_tr(labels[r]);
		draw_row(BODY_Y + r * ROW_H, label, strlen(label), NAME_COLS, values[r], n.sel == r + 1, ROLE.text_dim);
	}
}

static void draw_scroll(int rows)
{
	if (rows <= LIST_ROWS) return;
	int area = LIST_ROWS * ROW_H, bar_h = area * LIST_ROWS / rows;
	if (bar_h < LAY.scroll_min) bar_h = LAY.scroll_min;
	int bar_y = LIST_Y + (area - bar_h) * n.top / (rows - LIST_ROWS);
	pp_chrome_scroll(pp_screen.w - LAY.scroll_right, bar_y, LAY.scroll_w, bar_h);
}

static void draw_folders(void)
{
	char value[48];
	for (int r = 0; r < LIST_ROWS && n.top + r < n.nfrows; r++) {
		const struct frow *f = &n.frows[n.top + r];
		int sel = n.sel == n.top + r, on;
		const char *label;
		pp_px vcol = ROLE.text_dim;
		if (f->kind == FR_OFFER) {
			const struct pp_sync_offer *o = &scr()->offers[f->idx];
			label = o->label;
			if (hidden("accept", o->folder, o->device)) snprintf(value, sizeof value, sel ? "< %s >" : "%s", FOLDER_ON);
			else snprintf(value, sizeof value, "%s", T("New"));
		} else {
			if (f->kind == FR_USUAL) {
				label = g_usual[f->idx];
				on = hidden("usual", label, NULL);
			} else {
				const struct pp_sync_folder *d = &scr()->folders[f->idx];
				label = d->label;
				on = folder_on(d);
			}
			snprintf(value, sizeof value, sel ? "< %s >" : "%s", on ? FOLDER_ON : FOLDER_OFF);
		}
		draw_row(LIST_Y + r * ROW_H, label, strlen(label), NAME_COLS, value, sel, vcol);
	}
	draw_scroll(n.nfrows);
}

static void draw_devices(void)
{
	if (!n.ndrows) {
		const char *msg = T("No devices");
		const struct pp_font *f = pp_layout_line_font((int)pp_text_cols(msg), pp_screen.w - 2 * TEXT_X);
		centred(f, LAY.msg_y, msg, ROLE.text_dim);
		return;
	}
	for (int r = 0; r < LIST_ROWS && n.top + r < n.ndrows; r++) {
		const struct drow *d = &n.drows[n.top + r];
		const struct pp_sync_device *dev = d->asking ? &scr()->asking[d->idx] : &scr()->devices[d->idx];
		int sel = n.sel == n.top + r;
		const char *tag = d->asking ? (hidden("pair", dev->id, NULL) ? T("Paired") : T("New"))
		                  : dev->connected ? T("Connected") : T("Paired");
		draw_row(LIST_Y + r * ROW_H, dev->name, strlen(dev->name), NAME_COLS, tag, sel,
		         !d->asking && dev->connected ? ROLE.charging : ROLE.text_dim);
	}
	draw_scroll(n.ndrows);
}

static void draw_device_id(void)
{
	const char *id = scr()->me;
	int y = VALUES_Y, cols = (QR_X - TEXT_X - TEXT_X) / CW;
	pp_text_fit(&pp_font_body, TEXT_X, y, cols, scr()->name, strlen(scr()->name), ROLE.text);
	/* The ID in groups of 7, two groups a line, each group's dash kept at the line's end. */
	size_t len = strlen(id);
	y += 2 * LAY.lh;
	for (size_t at = 0; at < len; at += 16, y += LAY.lh) {
		size_t k = len - at < 16 ? len - at : 16;
		pp_text_fit(&pp_font_body, TEXT_X, y, cols, id + at, k, ROLE.text);
	}
	draw_qr(id, QR_X, QR_Y, QR_BOX);
}

static void draw_web(void)
{
	char addr[80];
	if (!n.wifi.connected) {
		centred(&pp_font_title, LAY.xfer.msg_y, T("Wi-Fi not connected"), ROLE.text);
		return;
	}
	int iplen = (int)strcspn(n.wifi.ip, "/");
	snprintf(addr, sizeof addr, "https://%.*s:%d", iplen, n.wifi.ip, GUI_PORT);
	const char *user = scr()->user[0] ? scr()->user : "paperplane";
	pp_text(&pp_font_body, TEXT_X, VALUES_Y, T("Address"), ROLE.text_dim);
	pp_text_fit(VALUE_FONT, TEXT_X, VALUES_Y + LAY.xfer.value_dy, LAY.xfer.text_cols, addr, strlen(addr), ROLE.text);
	pp_text(&pp_font_body, TEXT_X, VALUES_Y + LAY.xfer.row_pitch, T("Username"), ROLE.text_dim);
	pp_text_fit(VALUE_FONT, TEXT_X, VALUES_Y + LAY.xfer.row_pitch + LAY.xfer.value_dy, LAY.xfer.text_cols, user, strlen(user), ROLE.text);
	if (scr()->default_password) { /* changed on the web page: not shown */
		pp_text(&pp_font_body, TEXT_X, VALUES_Y + 2 * LAY.xfer.row_pitch, T("Password"), ROLE.text_dim);
		pp_text_fit(VALUE_FONT, TEXT_X, VALUES_Y + 2 * LAY.xfer.row_pitch + LAY.xfer.value_dy, LAY.xfer.text_cols, WEB_PASSWORD,
		            strlen(WEB_PASSWORD), ROLE.text);
	}
	draw_qr(addr, QR_X, QR_Y, QR_BOX);
}

void pp_nsc_draw(void)
{
	switch (n.page) {
	case PG_TS: draw_ts(); break;
	case PG_SYNC: draw_sync(); break;
	case PG_FOLDERS: draw_folders(); break;
	case PG_DEVICES: draw_devices(); break;
	case PG_DEVICE_ID: draw_device_id(); break;
	case PG_WEB: draw_web(); break;
	default: break;
	}
	if (n.ask) draw_ask();
}

int pp_nsc_nav(long long *v)
{
	v[0] = n.page;
	v[1] = n.sel;
	v[2] = n.ask;
	v[3] = n.pend_on;
	return 4;
}

/* ---- the Settings rows ---- */

static struct {
	int known;
	int enabled[PP_NET_COUNT];
	struct pp_ts_status ts;
	struct pp_sync_status sy;
	uint64_t next_read, next_refresh;
	long refresh_pid[PP_NET_COUNT];
} g_row;

/* A row's value in English (the host tests' log has it so). */
static const char *row_word(enum pp_netapp app)
{
	if ((unsigned)app >= PP_NET_COUNT || !g_row.enabled[app]) return N_("Off");
	if (app == PP_NET_TAILSCALE && g_row.ts.state == PP_NS_ON && !strcmp(g_row.ts.backend, "NeedsLogin")) return N_("Sign in");
	if (app == PP_NET_SYNCTHING && g_row.sy.state == PP_NS_ON && g_row.sy.screen.valid && g_row.sy.screen.status == PP_SYNC_SYNCING)
		return N_("Syncing...");
	return N_("On");
}

int pp_nsc_row_poll(uint64_t now, int force)
{
	if (!force && now < g_row.next_read) return 0;
	g_row.next_read = now + NSC_ROW_POLL_MS;
	char before[2][64], hint[96], hint_before[96];
	for (int a = 0; a < PP_NET_COUNT; a++) pp_nsc_row_value((enum pp_netapp)a, before[a], sizeof before[a]);
	pp_nsc_row_hint(PP_NET_TAILSCALE, hint_before, sizeof hint_before);
	if (force || !g_row.known) {
		for (int a = 0; a < PP_NET_COUNT; a++)
			g_row.enabled[a] = pp_netapp_available((enum pp_netapp)a) && pp_netapp_read((enum pp_netapp)a);
		g_row.known = 1;
	}
	pp_ts_read(&g_row.ts);
	pp_sync_read(&g_row.sy);
	/* Fresh files asked for only while the rows show (the polls that are not forced: main.c), the first time at once. */
	if (force) {
		g_row.next_refresh = 0;
	} else if (now >= g_row.next_refresh) {
		g_row.next_refresh = now + NSC_ROW_REFRESH_MS;
		if (g_row.ts.state == PP_NS_ON && pp_netapp_done(g_row.refresh_pid[PP_NET_TAILSCALE]))
			g_row.refresh_pid[PP_NET_TAILSCALE] = pp_netapp_command(PP_NET_TAILSCALE, "refresh", NULL, NULL, NULL);
		if (g_row.sy.state == PP_NS_ON && pp_netapp_done(g_row.refresh_pid[PP_NET_SYNCTHING]))
			g_row.refresh_pid[PP_NET_SYNCTHING] = pp_netapp_command(PP_NET_SYNCTHING, "screen", NULL, NULL, NULL);
	}
	int changed = 0;
	for (int a = 0; a < PP_NET_COUNT; a++) {
		char now_v[64];
		pp_nsc_row_value((enum pp_netapp)a, now_v, sizeof now_v);
		changed |= strcmp(now_v, before[a]) != 0;
	}
	pp_nsc_row_hint(PP_NET_TAILSCALE, hint, sizeof hint);
	changed = changed || strcmp(hint, hint_before) != 0;
#ifdef PP_HOST
	if (changed || force) { /* host tests only (script waitlog): the rows' values as shown, and whether a hint shows */
		pp_log_event("netapp_rows_host", "tailscale=%s syncthing=%s hint=%d", row_word(PP_NET_TAILSCALE), row_word(PP_NET_SYNCTHING),
		             hint[0] != 0);
	}
#endif
	return changed;
}

void pp_nsc_row_value(enum pp_netapp app, char *out, size_t len) { snprintf(out, len, "%s", pp_tr(row_word(app))); }

const char *pp_nsc_ts_address(void)
{
	return g_row.enabled[PP_NET_TAILSCALE] && g_row.ts.state == PP_NS_ON && !strcmp(g_row.ts.backend, "Running") &&
	               g_row.ts.address[0]
	           ? g_row.ts.address
	           : NULL;
}

void pp_nsc_row_hint(enum pp_netapp app, char *out, size_t len)
{
	out[0] = 0;
	if (app == PP_NET_TAILSCALE && g_row.enabled[app] && g_row.ts.state == PP_NS_ON && !strcmp(g_row.ts.backend, "Running") &&
	    g_row.ts.name[0] && g_row.ts.address[0])
		snprintf(out, len, "%s  %s", g_row.ts.name, g_row.ts.address);
}
