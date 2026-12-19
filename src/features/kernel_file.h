/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the kernel's log per boot, PaperPlane/logs/kernel-<log number>.txt, on a test boot or with
 * Diagnostic logs on.
 *
 * Lines are appended at checkpoints rather than at the end, so a device that later hangs still has them. The last
 * record's sequence number is kept on tmpfs, so a restarted menu carries on without repeating lines. /dev/kmsg is
 * never opened before the first frame. */
#ifndef PP_KERNEL_FILE_H_
#define PP_KERNEL_FILE_H_

#define PP_KFILE_MAX (2 * 1024 * 1024)

/* main: called on the menu's thread, which must not wait for the log number, so it does nothing until one is taken. */
void pp_kfile_checkpoint(const char *games_root, const char *why, int sync, int main);

#endif
