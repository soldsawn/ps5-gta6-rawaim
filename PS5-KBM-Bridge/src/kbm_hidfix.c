/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "kbm_hidfix.h"
#include <string.h>

#define KBM_HID16_RUN   24      /* reports in a row before an unknown mouse is switched */
#define KBM_CARRY_MAX   508     /* at most 4 reports' worth of leftover movement */

static const struct { uint16_t vid, pid; } k_hid16[] = {
    { 0x1532, 0x00b9 },          /* Razer Basilisk V3 X HyperSpeed receiver */
};

void kbm_mouse_fmt_init(KbmMouseFmt *f, uint16_t vid, uint16_t pid) {
    memset(f, 0, sizeof(*f));
    for (size_t i = 0; i < sizeof(k_hid16) / sizeof(k_hid16[0]); ++i)
        if (k_hid16[i].vid == vid && k_hid16[i].pid == pid) { f->mode = KBM_MFMT_HID16; f->known = 1; }
}

static int clamp_carry(int *carry, int v) {
    v += *carry;
    int o = v > 127 ? 127 : v < -127 ? -127 : v;
    int rest = v - o;
    *carry = rest > KBM_CARRY_MAX ? KBM_CARRY_MAX : rest < -KBM_CARRY_MAX ? -KBM_CARRY_MAX : rest;
    return o;
}

int kbm_mouse_fix(KbmMouseFmt *f, const uint8_t *r, size_t n, uint8_t out[4], int *switched) {
    if (switched) *switched = 0;
    if (!r || n < 3) return 0;
    if (!f->known) {
        if (r[1] || r[2]) {                         /* boot X/Y moved: it is a boot mouse */
            if (f->mode != KBM_MFMT_BOOT && switched) *switched = KBM_MFMT_BOOT;
            f->mode = KBM_MFMT_BOOT; f->run = 0; f->carry_x = f->carry_y = 0;
            return 0;
        }
        if (f->mode != KBM_MFMT_HID16) {
            if (n >= 8 && memcmp(r + 4, f->last, 4) != 0 && (r[4] | r[5] | r[6] | r[7])) {
                if (++f->run >= KBM_HID16_RUN) {
                    f->mode = KBM_MFMT_HID16;
                    if (switched) *switched = KBM_MFMT_HID16;
                }
            } else if (n < 8) {
                f->run = 0;
            }
            if (n >= 8) memcpy(f->last, r + 4, 4);
            if (f->mode != KBM_MFMT_HID16) return 0;
        }
    }
    if (n < 8) return 0;
    int dx = (int16_t)(r[4] | (r[5] << 8));
    int dy = (int16_t)(r[6] | (r[7] << 8));
    out[0] = r[0];
    out[1] = (uint8_t)(int8_t)clamp_carry(&f->carry_x, dx);
    out[2] = (uint8_t)(int8_t)clamp_carry(&f->carry_y, dy);
    out[3] = r[3];
    return 1;
}

int kbm_keyboard_ignore(size_t n, int device_has_mouse) {
    if (n < 8) return 1;
    if (n > 8 && device_has_mouse) return 1;
    return 0;
}
