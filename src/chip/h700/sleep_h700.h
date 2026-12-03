/* PaperPlane menu: what the sleep lines record on PLATFORM=h700, and its test words. The keys
 * and their spellings are a format contract with PaperPlane's tools/h700_bootstage.py, which reads
 * them; main.c writes the lines, and makes these reads, only with the word pp_testlog=1
 * (kernel_h700_mainline.h): without it the sleep lines have the V4's keys and none of this is read. Every
 * read tolerates a missing file: "?" for a value that could not be read, "-" for one that does not
 * apply. Nothing here runs before the first frame, and nothing between a wake and its redraw but
 * the counter (pp_cnt_now). PP_SYSFS stands in for /sys in tests. GPL-2.0-only, see LICENSE. */
#ifndef PP_SLEEP_H700_H
#define PP_SLEEP_H700_H

#include <stddef.h>

/* The ARM generic counter, CNTVCT_EL0, as decimal ticks into out ("?" where there is none: the
 * host tests). One instruction: the same moment as the line's own ms. */
const char *pp_cnt_text(char *out, size_t len);

/* "capacity=<%> voltage_now=<uV> current_now=<uA>" from the battery's files, as the kernel gives
 * them (battery.c finds the battery by its type). */
void pp_sleep_battery(char *out, size_t len);

/* /sys/power/suspend_stats: "suspend_success=<n> suspend_fail=<n>", then with dev
 * " last_failed_dev=<name|->", with step " last_failed_step=<step|->" (spaces as "_"). */
void pp_sleep_stats(char *out, size_t len, int dev, int step);

/* The wakeup sources (/sys/class/wakeup/wakeup<n>: name, event_count, wakeup_count). pp_wakeup_before
 * keeps a read, just before the write of mem; pp_wakeup_after reads again and puts every source
 * whose counts changed into out as <name>:<event change>/<wakeup change>, joined by ",", in the
 * folder's order (by entry name), "none" if none changed, "unreadable" if the folder could not be
 * listed (then or before). Names: space , : ' = as "_". */
void pp_wakeup_before(void);
void pp_wakeup_after(char *out, size_t len);

/* /sys/power/pm_wakeup_irq: the number, "none" if the file is there and its read fails (no
 * wakeup interrupt recorded), "absent" with no file (kernels without CONFIG_PM_SLEEP_DEBUG). */
void pp_wake_irq(char *out, size_t len);

/* Auto power off on this platform: rtc1, the SoC's RTC, the only one that can wake the unit (rtc0,
 * the PCF8563, has no interrupt line: kernel_h700_mainline.h). 1 if rtc1's wakealarm and
 * since_epoch are there, looked at once (after the first frame: the first Settings page or the
 * first sleep with the setting on); 0 otherwise, with one line, and then the row is hidden and no
 * alarm is armed. pp_autopoweroff_refused: rtc1 would not take the alarm (or its time could not be
 * read) at a sleep: one line, and from then on as if rtc1 were missing. */
int pp_autopoweroff_available(void);
void pp_autopoweroff_refused(int rc);
/* rtc1's since_epoch (its own seconds, not the wall clock): 0 on success. */
int pp_rtc1_now(long long *out);
/* rtc1's wakealarm at `at` (rtc1 seconds), cleared first; 0: only cleared. 0 on success, else
 * -errno. */
int pp_rtc1_wakealarm(long long at);

/* Test only. pp_sleeploop=<1..200>: that many sleeps and wakes by rtc1's alarm while a game runs
 * (main.c), else 0. Read once; nothing of it without the word. */
int pp_sleeploop_word(void);
/* The sound's state for the loop's snd_probe lines, reads only (PP_PROC stands in for /proc in
 * tests): /proc/asound/card0/pcm0p/sub0/status (state, hw_ptr, appl_ptr; the read fetches the
 * DMA's position, nothing is opened), the first CPU column of /proc/interrupts' 3002000.dma-controller
 * line, and from debugfs (if something has mounted it; never mounted here) the first line of the
 * DAPM widgets Speaker (asoc/<card>/dapm) and DAC Enable (asoc/<card>/<codec>/dapm). "-" or -1
 * where unread. */
struct pp_snd_probe {
	char state[24];
	long long hw_ptr, appl_ptr, dma_irq;
	char spk[8], dac[8];
};
void pp_snd_probe_read(struct pp_snd_probe *p);

/* Test only. pp_sleeploop_gap=<500..60000>: every loop round's gap in ms (from the wake), else 0 (the
 * loop's default cycle). Read once. */
int pp_sleeploop_gap_word(void);

/* Test only: the loop's two files on GAMES, PaperPlane/logs/loop-marks-<n>.txt and loop-data-<n>.txt (<n>: the menu
 * log's boot number), written by a writer thread started with the first loop (main.c). The main thread only queues a
 * line ("<ms> <event> <fmt...>", pp_loop_line) and never waits for the card; a line that finds the queue full is
 * dropped and counted (pp_loop_files_dropped). Marks are synced one by one, data lines before each loop sleep and at
 * the close. Two calls write in the caller's thread: pp_loop_files_drain waits until the queue is written out (at most
 * 5 s) and syncs the data file; pp_loop_mark_write writes and syncs one mark. pp_loop_files_hold, called right after a
 * wake's write of mem returns, keeps the thread off the card for PP_LOOP_CARD_HOLDOFF_MS while lines keep being queued
 * (the first card access after a resume re-initialises the card). pp_loop_files_stop
 * finishes the queue, syncs, closes and ends the thread, waiting at most wait_ms. Every call is a no-op until a loop
 * has started. Host tests only: PP_FAKE_LOOP_QUEUE=<n> fewer queue slots, PP_FAKE_LOOP_MARK_DELAY_MS=<ms> a slow
 * card. */
enum pp_loop_file { PP_LOOP_MARKS, PP_LOOP_DATA };
void pp_loop_files_open(const char *games_root);
void pp_loop_line(enum pp_loop_file file, const char *event, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
void pp_loop_files_drain(void);
void pp_loop_mark_write(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
#define PP_LOOP_CARD_HOLDOFF_MS 1500
void pp_loop_files_hold(void);
void pp_loop_files_close(void);
int pp_loop_files_dropped(void);
void pp_loop_files_stop(int wait_ms);
/* log.c, PLATFORM=h700 only: the menu log's boot number (logs/boot_count.txt's next, taken at the log's
 * first flush, or now if none has run). Waits for a flush under way: not for the main thread. */
int pp_log_boot_no(const char *games_root);

#endif
