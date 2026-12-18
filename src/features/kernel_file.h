/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the kernel's log per boot on GAMES, on a test boot or with Diagnostic logs on (testlog.h
 * pp_diag_or_test).
 *
 * PaperPlane/logs/kernel-<n>.txt, <n> the boot's log number (log.c pp_log_boot_no), beside the menu's boot-<n>.txt and
 * PaperPlane's system-<n>.txt. At each checkpoint the kernel's lines logged since the one before are read from
 * /dev/kmsg (kept open from the first checkpoint on, never before the first frame), written as "<level>[seconds] text",
 * masked (net_mask.h) and appended: a device that stops answering later still has them. Checkpoints: the worker's with
 * the log's first flush (about 2 s after the lists), Diagnostic logs turned on, each game's end, each wake and the
 * menu's exit; and the sleep's own,
 * just before the suspend (on the menu's thread, unsynced: the suspend syncs). The last record's number is kept on
 * tmpfs ($PAPERPLANE_RUN/kernel_seq), so a menu started again in the same boot goes on after it. Records the kernel
 * overwrote before they were read: one line "[kernel: lines lost]". At most PP_KFILE_MAX bytes a file, then one line
 * "[kernel: file full]" and nothing more. PaperPlane's logger rotates the files with its records. */
#ifndef PP_KERNEL_FILE_H_
#define PP_KERNEL_FILE_H_

#define PP_KFILE_MAX (2 * 1024 * 1024)

/* One checkpoint, logged as kernel_file why= bytes= lost= ms=. sync: fsync the file. Nothing unless pp_diag_or_test.
 * Any thread; on the menu's thread (main 1) only once the boot's log number is taken (taking it may wait), else
 * nothing. */
void pp_kfile_checkpoint(const char *games_root, const char *why, int sync, int main);

#endif
