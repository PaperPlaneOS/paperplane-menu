/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: rotation of its own logs on GAMES. */
#ifndef PP_LOG_PRUNE_H_
#define PP_LOG_PRUNE_H_

/* GAMES/PaperPlane/logs keeps the newest PP_LOG_KEEP boot-<number>.txt by number, this boot's
 * always among them; at most PP_LOG_PRUNE_MAX are removed per boot, so a card with thousands from
 * before is cleaned over a few boots. Other files there are never touched: boot_count.txt,
 * kernel-<number>.txt and system-<number>.txt (PaperPlane's logger rotates those), retroarch-last.txt,
 * retroarch-crash-N.txt, a .tmp, anything else.
 *
 * pp_log_prune: worker thread only, once per boot, after a flush has written this boot's file
 * (pp_log_flush_to_card), so this boot's number is the one in boot_count.txt. Logs log_prune.
 * pp_log_prune_dir: the rule on one folder (current -1: none); returns how many files it removed,
 * -1 if the folder can't be read. */
#define PP_LOG_KEEP 100
#define PP_LOG_PRUNE_MAX 100
void pp_log_prune(const char *games_root);
int pp_log_prune_dir(const char *dir, long current, int keep, int max_remove);

#endif
