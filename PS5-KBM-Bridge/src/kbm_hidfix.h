/* SPDX-License-Identifier: GPL-3.0-or-later
 * PS5 KBM Bridge — receivers that say "boot protocol" but don't send boot reports.
 * Pure C, host-tested.
 *
 * Mice: the Razer HyperSpeed receiver (1532:00b9) answers GET_PROTOCOL = boot
 * but keeps sending [buttons, 0, 0, wheel, X lo, X hi, Y lo, Y hi] (int16 X/Y). Known
 * devices switch at once; any other mouse switches after a run of 8-byte reports whose
 * boot X/Y bytes stay 0 while bytes 4-7 change, and switches back the moment bytes
 * 1-2 move. Large deltas are clamped to the engine's int8 and the rest is carried
 * to the next report, so fast flicks aren't lost.
 *
 * Keyboards: a boot keyboard report is 8 bytes. A shorter one is never a key
 * report, and a longer one from a device that also has a mouse interface is a macro-key
 * interface in its own format; read as boot it looks like a held key and blocks the
 * real keyboard, so both are ignored.
 */
#pragma once
#include <stddef.h>
#include <stdint.h>

#define KBM_MFMT_UNKNOWN 0
#define KBM_MFMT_BOOT    1
#define KBM_MFMT_HID16   2

typedef struct {
    int mode;             /* KBM_MFMT_* */
    int known;            /* listed device: never switches back */
    unsigned run;         /* reports in a row that look like the 16-bit layout */
    uint8_t last[4];      /* bytes 4-7 of the previous report */
    int carry_x, carry_y;
} KbmMouseFmt;

void kbm_mouse_fmt_init(KbmMouseFmt *f, uint16_t vid, uint16_t pid);
/* Returns 1 and writes a 4-byte boot report to out when the report must be
 * converted; 0 to use the original report as it is. *switched is set to the new
 * mode when the mode changed on this report (for a log line), else 0. */
int kbm_mouse_fix(KbmMouseFmt *f, const uint8_t *r, size_t n, uint8_t out[4], int *switched);

/* 1 = drop this keyboard report (not a boot key report). */
int kbm_keyboard_ignore(size_t n, int device_has_mouse);
