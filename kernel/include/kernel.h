/* SPDX-License-Identifier: Apache-2.0 */
/* Kernel-internal API (Milestone 1). */
#ifndef KERNEL_H
#define KERNEL_H

#include <emberix/types.h>
#include <emberix/version.h>

/* lib/string.c */
void *memcpy(void *d, const void *s, size_t n);
void *memmove(void *d, const void *s, size_t n);
void *memset(void *d, int c, size_t n);
int memcmp(const void *a, const void *b, size_t n);
size_t strlen(const char *s);
size_t strnlen(const char *s, size_t max);
int strcmp(const char *a, const char *b);

/* lib/format.c: allocation-free printf engine */
typedef void (*kputc_fn)(char c, void *ctx);
int kvformat(kputc_fn put, void *ctx, const char *fmt, va_list ap);
int kvsnprintf(char *buf, size_t size, const char *fmt, va_list ap);
int ksnprintf(char *buf, size_t size, const char *fmt, ...) __printf(3, 4);

/* lib/printk.c */
int kprintf(const char *fmt, ...) __printf(1, 2);

/* The loader's ring-3 probes: where a program entered, the bytes at its entry, and what the gate
 * saw. Off by default - the results a boot reports are always printed, the instrumentation that
 * explains them is not - and turned on with the shell's `debug on`. */
extern bool kernel_debug;
/* How many probe lines this boot has printed: the switch is checked by counting, not by reading. */
extern unsigned kernel_probe_lines;

/* The screen changes hands from the boot log to whatever is on it: after this the kernel's own
 * lines go to the serial log only, until a panic reclaims the screen. */
void console_screen_handoff(void);
void console_screen_reclaim(void);
int kvprintf(const char *fmt, va_list ap);

/* console/console.c */
void console_attach_serial(void);
void console_putc(char c);
void console_set_color(uint32_t fg_rgb, uint32_t bg_rgb);
void console_clear(void);
#define COL_FG      0xD0D0D0u
#define COL_BG      0x0C0C14u
#define COL_EMBER   0xFF8C1Au   /* Ember's orange */
#define COL_GOOD    0x5FD068u
#define COL_WARN    0xF0C040u
#define COL_BAD     0xF05050u

/* core/panic.c */
__noreturn void kpanic(const char *fmt, ...) __printf(1, 2);
#define kassert(c) do { if (unlikely(!(c))) \
	kpanic("assertion failed: %s (%s:%d)", #c, __FILE__, __LINE__); } while (0)

#endif
