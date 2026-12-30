/* SPDX-License-Identifier: GPL-3.0-or-later
 * GTA VI (PPSA38500 / PPSA01547, v01.002.001 / v01.003.001) Level 2 Direct 1:1 Raw Mouse Aim.
 * Injects raw mouse radians directly into camLookAroundHelper::Update.
 */
#pragma once
#include <stdint.h>
#include <string.h>

static inline int gta6_is_title(const char *tid) {
    return tid && (strcmp(tid, "PPSA38500") == 0 || strcmp(tid, "PPSA01547") == 0);
}

void gta6_rawaim_poll(uint64_t now_ns, int is_gta6_title);
int  gta6_rawaim_update_active(int is_gta6_title, int pointer_mode,
                               int mouse_dpad, int calib_active,
                               int l1_held, int stick_mode);
int  gta6_rawaim_status(void); /* 0 = waiting, 1 = attached/paused, 2 = active */
int  gta6_rawaim_auto_state(int *in_vehicle, int *in_menu);
/* Read from the game's own control table. *lockpick: a lockpick minigame is running.
 * *hold: the right stick is not the camera now, so it should stay where the mouse leaves it.
 * Returns 0 (and zeroes both) while the table is not readable. */
int  gta6_rawaim_minigame(int *lockpick, int *hold);
void gta6_rawaim_feed(int dx, int dy, int sens, int yratio,
                      int ads_pct, int invert_y, int l2_held);
void gta6_rawaim_shutdown(void);
