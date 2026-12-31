/* SPDX-License-Identifier: GPL-3.0-or-later
 * GTA VI (PPSA38500 / PPSA01547, v01.002.001 / v01.003.001) Level 2 Direct 1:1 Raw Mouse Aim.
 */
#include "kbm_gta6_rawaim.h"
#include "kbm_engine.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#if !KBM_DIAG_ONLY && !defined(KBM_HOST_TEST)
#include <pthread.h>
#include <sys/sysctl.h>
#include <sys/types.h>
#include <sys/user.h>
#include <time.h>
#include <unistd.h>
#include <ps5/kernel.h>
static pthread_mutex_t g_raw_lock = PTHREAD_MUTEX_INITIALIZER;
#define RAW_LOCK()   pthread_mutex_lock(&g_raw_lock)
#define RAW_UNLOCK() pthread_mutex_unlock(&g_raw_lock)
#else
#define RAW_LOCK()   ((void)0)
#define RAW_UNLOCK() ((void)0)
#endif

/* ---- Learned vehicle class -> KBM layer table (pure C, host-testable) ---- */
#define GTA6_MAX_VEH_CLASSES 32

typedef struct {
    char     ver[16];
    uint32_t vt;
    int      layer;
} Gta6VehEntry;

static Gta6VehEntry g_veh_classes[GTA6_MAX_VEH_CLASSES];
static int g_n_veh_classes = 0;
static int g_veh_dirty = 0;

static int valid_veh_layer(int l) {
    return l == KBM_LAYER_FOOT || l == KBM_LAYER_VEHICLE ||
           l == KBM_LAYER_BIKE || l == KBM_LAYER_AIR;
}

static const char *veh_layer_word(int l) {
    return l == KBM_LAYER_BIKE ? "bike" :
           l == KBM_LAYER_AIR  ? "air"  :
           l == KBM_LAYER_FOOT ? "foot" : "car";
}

static int parse_veh_layer_word(const char *w) {
    if (!w) return -1;
    if (strcmp(w, "foot") == 0) return KBM_LAYER_FOOT;
    if (strcmp(w, "car")  == 0) return KBM_LAYER_VEHICLE;
    if (strcmp(w, "bike") == 0) return KBM_LAYER_BIKE;
    if (strcmp(w, "air")  == 0) return KBM_LAYER_AIR;
    return -1;
}

static int veh_lookup_locked(const char *ver, uint32_t vt) {
    if (!ver || !ver[0] || !vt) return -1;
    for (int i = 0; i < g_n_veh_classes; ++i) {
        if (g_veh_classes[i].vt == vt && strcmp(g_veh_classes[i].ver, ver) == 0)
            return g_veh_classes[i].layer;
    }
    return -1;
}

static void veh_learn_locked(const char *ver, uint32_t vt, int layer) {
    if (!ver || !ver[0] || !vt || !valid_veh_layer(layer)) return;
    int idx = -1;
    for (int i = 0; i < g_n_veh_classes; ++i) {
        if (g_veh_classes[i].vt == vt && strcmp(g_veh_classes[i].ver, ver) == 0) {
            idx = i;
            break;
        }
    }
    /* KBM_LAYER_VEHICLE (car) is the default: remove any override so accidental B presses undo cleanly. */
    if (layer == KBM_LAYER_VEHICLE) {
        if (idx >= 0) {
            if (idx + 1 < g_n_veh_classes)
                memmove(&g_veh_classes[idx], &g_veh_classes[idx + 1],
                        (size_t)(g_n_veh_classes - idx - 1) * sizeof(g_veh_classes[0]));
            --g_n_veh_classes;
            g_veh_dirty = 1;
        }
        return;
    }
    if (idx < 0) {
        if (g_n_veh_classes == GTA6_MAX_VEH_CLASSES) idx = GTA6_MAX_VEH_CLASSES - 1;
        else idx = g_n_veh_classes++;
        memset(&g_veh_classes[idx], 0, sizeof(g_veh_classes[idx]));
        snprintf(g_veh_classes[idx].ver, sizeof(g_veh_classes[idx].ver), "%s", ver);
        g_veh_classes[idx].vt = vt;
        g_veh_classes[idx].layer = -1;
    }
    if (g_veh_classes[idx].layer != layer) {
        g_veh_classes[idx].layer = layer;
        g_veh_dirty = 1;
    }
}

void gta6_rawaim_learn_for(const char *ver, uint32_t vclass, int layer) {
    RAW_LOCK();
    veh_learn_locked(ver, vclass, layer);
    RAW_UNLOCK();
}

int gta6_rawaim_lookup_for(const char *ver, uint32_t vclass) {
    RAW_LOCK();
    int l = veh_lookup_locked(ver, vclass);
    RAW_UNLOCK();
    return l;
}

void gta6_rawaim_load_learned(const char *path) {
    if (!path || !path[0]) return;
    FILE *f = fopen(path, "r");
    RAW_LOCK();
    g_n_veh_classes = 0;
    g_veh_dirty = 0;
    if (f) {
        char line[128];
        while (fgets(line, sizeof(line), f) && g_n_veh_classes < GTA6_MAX_VEH_CLASSES) {
            char t1[32] = {0}, t2[32] = {0}, t3[32] = {0};
            char ver[16] = {0};
            const char *vt_s = NULL, *w = NULL;
            if (line[0] == '#' || line[0] == '\n' || line[0] == '\r') continue;
            int nt = sscanf(line, "%31s %31s %31s", t1, t2, t3);
            if (nt == 3) {
                snprintf(ver, sizeof(ver), "%s", t1);
                vt_s = t2;
                w = t3;
            } else if (nt == 2) {
                snprintf(ver, sizeof(ver), "01.002.001");
                vt_s = t1;
                w = t2;
            } else {
                continue;
            }
            char *end = NULL;
            unsigned long vtl = strtoul(vt_s, &end, 16);
            if (!end || *end != '\0' || vtl == 0 || vtl > 0xfffffffful) continue;
            uint32_t vt = (uint32_t)vtl;
            int l = parse_veh_layer_word(w);
            if (!valid_veh_layer(l) || l == KBM_LAYER_VEHICLE) continue;
            int dup = 0;
            for (int i = 0; i < g_n_veh_classes; ++i) {
                if (g_veh_classes[i].vt == vt && strcmp(g_veh_classes[i].ver, ver) == 0) {
                    g_veh_classes[i].layer = l;
                    dup = 1;
                    break;
                }
            }
            if (!dup) {
                snprintf(g_veh_classes[g_n_veh_classes].ver,
                         sizeof(g_veh_classes[g_n_veh_classes].ver), "%s", ver);
                g_veh_classes[g_n_veh_classes].vt = vt;
                g_veh_classes[g_n_veh_classes].layer = l;
                ++g_n_veh_classes;
            }
        }
        fclose(f);
    }
    RAW_UNLOCK();
}

void gta6_rawaim_save_learned_if_dirty(const char *path) {
    if (!path || !path[0]) return;
    Gta6VehEntry snap[GTA6_MAX_VEH_CLASSES];
    int n = 0;
    RAW_LOCK();
    if (!g_veh_dirty) {
        RAW_UNLOCK();
        return;
    }
    n = g_n_veh_classes;
    if (n > 0) memcpy(snap, g_veh_classes, (size_t)n * sizeof(snap[0]));
    RAW_UNLOCK();

    const char *slash = strrchr(path, '/');
    if (slash && slash > path) {
        char dir[256];
        size_t dlen = (size_t)(slash - path);
        if (dlen < sizeof(dir)) {
            memcpy(dir, path, dlen);
            dir[dlen] = '\0';
            (void)mkdir(dir, 0755);
        }
    }
    char tmp[320];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE *f = fopen(tmp, "w");
    if (!f) return;
    fprintf(f, "# GTA VI vehicle classes (<build> <vtable RVA> <mode>).\n"
               "# Learned when you press B (or change mode in Web UI) inside a vehicle.\n"
               "# Delete this file to forget them.\n");
    for (int i = 0; i < n; ++i)
        fprintf(f, "%s %08x %s\n", snap[i].ver, snap[i].vt, veh_layer_word(snap[i].layer));
    if (fclose(f) == 0 && rename(tmp, path) == 0) {
        RAW_LOCK();
        if (g_n_veh_classes == n &&
            (n == 0 || memcmp(g_veh_classes, snap, (size_t)n * sizeof(snap[0])) == 0))
            g_veh_dirty = 0;
        RAW_UNLOCK();
    }
}

#if !KBM_DIAG_ONLY && !defined(KBM_HOST_TEST)

extern void ghostpad_status_log(const char *fmt, ...);
#define RLOG(...) ghostpad_status_log("[GTA6-RAWAIM] " __VA_ARGS__)

int sceKernelGetAppInfo(pid_t pid, void *info);

#define GTA6_CAVE_GUARD   16u           /* zero bytes kept free on each side of a new cave */
#define GTA6_PAD_MAX      0x3000u

/* Addresses of one game version. */
typedef struct {
    const char *version;
    uint64_t hook, cave, cave2, camtime, state;
    uint64_t pad_start, pad_end;   /* .text page padding after the code */
    uint64_t cam_dir;              /* g_camGameplayDirector */
    uint64_t dir_inveh;            /* offset of the in-vehicle flag in the director */
    uint64_t dir_vehicle;          /* offset of CVehicle* in the director (0 = disabled) */
    uint64_t relro_lo, relro_hi;   /* .data.rel.ro RVA range for vtable validation */
    uint64_t sig;                  /* code that writes that flag; 0 = no check */
    uint64_t controls;             /* control table: u32 count, then pointer */
    /* follow-cam auto-centre hook */
    uint64_t fc_hook, fc_ret, fc_skip, fc_cave, gametime;
    const uint8_t *fc_orig;        /* the 11 bytes replaced at fc_hook */
    int cam_hold;                  /* 1: the camera cave also acts on enabled == 2 */
} GameBuild;

/* 01.003.001: the director update (RVA 0x1a8ea30) still stores the in-vehicle
 * flag at +0xc1c, as in 01.002.001, and its "changed" bit at +0xc1d:
 * cmp [r9+0xc1c],al / setne [r9+0xc1d] / mov [r9+0xc1c],al */
static const uint8_t SIG_1003[22] = {
    0x41, 0x38, 0x81, 0x1c, 0x0c, 0x00, 0x00,
    0x41, 0x0f, 0x95, 0x81, 0x1d, 0x0c, 0x00, 0x00,
    0x41, 0x88, 0x81, 0x1c, 0x0c, 0x00, 0x00
};

/* camFollowAutoCenter::Update at the hook: load the count, leave if it is zero. The two
 * versions differ only in the register (ecx / eax) and in the jump distance. */
static const uint8_t FC_ORIG_1002[11] = {   /* mov ecx,[rbx+0xc]; test ecx,ecx; je 0x1141752 */
    0x8b, 0x4b, 0x0c, 0x85, 0xc9, 0x0f, 0x84, 0xbd, 0x07, 0x00, 0x00
};
static const uint8_t FC_ORIG_1003[11] = {   /* mov eax,[rbx+0xc]; test eax,eax; je 0x97592c */
    0x8b, 0x43, 0x0c, 0x85, 0xc0, 0x0f, 0x84, 0xb9, 0x07, 0x00, 0x00
};

static const GameBuild BUILDS[] = {
    { "01.002.001", 0x04b97483ull, 0x08f6b400ull, 0x08f6a000ull, 0x0e799610ull, 0x0e7c2100ull,
      0x08f692e0ull, 0x08f6c000ull, 0x0adb8a30ull, 0x0c1cull, 0x0298ull, 0x09ecc000ull, 0x0a3f0000ull, 0,
      0x0d7b30ecull, 0x01140f8aull, 0x01140f95ull, 0x01141752ull, 0x08f6b640ull, 0x0e768850ull,
      FC_ORIG_1002, 1 },
    { "01.003.001", 0x04a5d113ull, 0x08eca000ull, 0x08ecb700ull, 0x0e6b5d30ull, 0x0dba3a00ull,
      0x08ec9300ull, 0x08ecc000ull, 0x0ad0fd40ull, 0x0c1cull, 0x0298ull, 0x09e28000ull, 0x0a34c000ull, 0x01a8ee48ull,
      0x0d6cef2cull, 0x00975168ull, 0x00975173ull, 0x0097592cull, 0x08ecb900ull, 0x0e684f60ull,
      FC_ORIG_1003, 0 },
};
static const GameBuild *g_b = &BUILDS[0];   /* the running version */

#define GTA6_MAGIC        0x52415736u /* 'RAW6' */
#define GTA6_SENS_SCALE   0.00035
#define GTA6_VEH_HOLD_NS  2500000000ull /* 2.5s GTA V PC-style follow-cam hold after mouse move */

/* camFollowAutoCenter::Update turns the follow camera behind the vehicle. */
/* Control table: u32 count, then a pointer to 0x160-byte records. In a record: +0x128 name hash,
 * +0x130 bound in the current input context, +0x158 bit 1 enabled by the game. */
#define GTA6_CTL_SIZE     0x160u
#define GTA6_CTL_HASH_OFF 0x128u

typedef struct {
    uint32_t magic;       /* +0x00: GTA6_MAGIC */
    uint32_t enabled;     /* +0x04: 0 = sync only, 1 = active, 2 = active + hold look-around */
    float    total_yaw;   /* +0x08: producer cumulative rad */
    float    total_pitch; /* +0x0c: producer cumulative rad */
    float    last_yaw;    /* +0x10: consumer last applied */
    float    last_pitch;  /* +0x14: consumer last applied */
    uint32_t frame_hits;  /* +0x18: consumer increments every call */
    uint32_t reset_req;   /* +0x1c: producer increments to resync without delta */
    uint32_t last_reset;  /* +0x20: consumer ack */
    uint32_t last_time;   /* +0x24: g_camTimeMs (0xe799610) of last delta sample */
    float    frame_dyaw;  /* +0x28: cached frame delta yaw (shared across blend cams) */
    float    frame_dpitch;/* +0x2c: cached frame delta pitch (shared across blend cams) */
} RawAimState;

static const uint8_t ORIG_BYTES[13] = {
    0xc5, 0xf8, 0x10, 0x43, 0x30,
    0xc5, 0xf8, 0x59, 0x03,
    0xc5, 0xf8, 0x11, 0x03
};

/* Assembled & verified at 0x8f6b400 -> state 0xe7c2100, camtime 0xe799610,
 * ret 0x4b97490 (camLookAroundHelper::Update). Position-dependent: build_cave()
 * rewrites its three rel32 fields for the slot and game version actually used. */
static const uint8_t CAVE_BYTES[184] = {
    0xc5, 0xf8, 0x10, 0x43, 0x30, 0xc5, 0xf8, 0x59, 0x03, 0xc5, 0xf8, 0x11,
    0x03, 0x50, 0x48, 0x8d, 0x05, 0xeb, 0x6c, 0x85, 0x05, 0xff, 0x40, 0x18,
    0x81, 0x38, 0x36, 0x57, 0x41, 0x52, 0x0f, 0x85, 0x8e, 0x00, 0x00, 0x00,
    0x83, 0x78, 0x04, 0x00, 0x74, 0x22, 0x51, 0x8b, 0x48, 0x1c, 0x3b, 0x48,
    0x20, 0x74, 0x2e, 0x89, 0x48, 0x20, 0xc5, 0xfa, 0x7e, 0x40, 0x08, 0xc5,
    0xf9, 0xd6, 0x40, 0x10, 0xc5, 0xf8, 0x57, 0xc0, 0xc5, 0xf9, 0xd6, 0x40,
    0x28, 0x59, 0xeb, 0x66, 0xc5, 0xfa, 0x7e, 0x40, 0x08, 0xc5, 0xf9, 0xd6,
    0x40, 0x10, 0xc5, 0xf8, 0x57, 0xc0, 0xc5, 0xf9, 0xd6, 0x40, 0x28, 0xeb,
    0x51, 0x8b, 0x0d, 0xa9, 0xe1, 0x82, 0x05, 0x3b, 0x48, 0x24, 0x74, 0x1d,
    0x89, 0x48, 0x24, 0xc5, 0xfa, 0x7e, 0x40, 0x08, 0xc5, 0xfa, 0x7e, 0x48,
    0x10, 0xc5, 0xf8, 0x5c, 0xd1, 0xc5, 0xf9, 0xd6, 0x40, 0x10, 0xc5, 0xf9,
    0xd6, 0x50, 0x28, 0xeb, 0x05, 0xc5, 0xfa, 0x7e, 0x50, 0x28, 0xc5, 0xf8,
    0x10, 0x03, 0xc5, 0xf8, 0x58, 0xc2, 0xc5, 0xf8, 0x11, 0x03, 0x83, 0x78,
    0x04, 0x02, 0x74, 0x07, 0xc4, 0xe2, 0x79, 0x17, 0xd2, 0x74, 0x0a, 0xc7,
    0x83, 0xc0, 0x03, 0x00, 0x00, 0x00, 0x00, 0x80, 0x3f, 0x59, 0x58, 0xe9,
    0xd8, 0xbf, 0xc2, 0xfb
};

/* Holds the auto-centring while RawAimState.enabled == 2 (issue #9). Update decides whether
 * the player is looking around from the pad's right stick, the stick speed or the
 * look-around flag, depending on the vehicle's camera metadata, so setting the flag is not
 * enough for every vehicle. At the hook the output already holds the current heading and
 * pitch: put the springs at rest there, block fully (+0x17c = 1), start the native release
 * ramp from now (+0x180) and leave through the native exit.
 * Assembled at 0x8f6b640; build_fc_cave() rewrites its five rel32 fields. */
static const uint8_t FC_CAVE_BYTES[163] = {
    0x48, 0x8d, 0x05, 0xb9, 0x6a, 0x85, 0x05, 0x81, 0x38, 0x36, 0x57, 0x41,
    0x52, 0x0f, 0x85, 0x80, 0x00, 0x00, 0x00, 0x83, 0x78, 0x04, 0x02, 0x75,
    0x7a, 0x48, 0x8b, 0x8b, 0xd8, 0x00, 0x00, 0x00, 0x8b, 0x11, 0x48, 0x8b,
    0x8b, 0xe0, 0x00, 0x00, 0x00, 0x8b, 0x31, 0x31, 0xc9, 0xb8, 0x00, 0x00,
    0x80, 0x3f, 0x48, 0x89, 0x4b, 0x48, 0x89, 0x4b, 0x58, 0x89, 0x43, 0x60,
    0x48, 0x89, 0x4b, 0x64, 0x89, 0x4b, 0x74, 0x89, 0x43, 0x7c, 0x89, 0x93,
    0x80, 0x00, 0x00, 0x00, 0x89, 0x8b, 0x84, 0x00, 0x00, 0x00, 0x89, 0x93,
    0x90, 0x00, 0x00, 0x00, 0x89, 0x83, 0x98, 0x00, 0x00, 0x00, 0x89, 0xb3,
    0x9c, 0x00, 0x00, 0x00, 0x89, 0x8b, 0xa0, 0x00, 0x00, 0x00, 0x89, 0xb3,
    0xac, 0x00, 0x00, 0x00, 0x89, 0x83, 0xb4, 0x00, 0x00, 0x00, 0x89, 0x8b,
    0x78, 0x01, 0x00, 0x00, 0x89, 0x83, 0x7c, 0x01, 0x00, 0x00, 0x8b, 0x05,
    0x88, 0xd1, 0x7f, 0x05, 0x89, 0x83, 0x80, 0x01, 0x00, 0x00, 0xe9, 0x7f,
    0x60, 0x1d, 0xf8, 0x8b, 0x4b, 0x0c, 0x85, 0xc9, 0x0f, 0x84, 0x74, 0x60,
    0x1d, 0xf8, 0xe9, 0xb2, 0x58, 0x1d, 0xf8
};
#define CAVE_HOLD_CMP  154   /* offset of "cmp dword [rax+4], 2" in CAVE_BYTES */
#define FC_CAVE_REPLAY 147   /* offset of the replayed instructions in FC_CAVE_BYTES */
#define GTA6_CAVE_MAX sizeof(CAVE_BYTES) /* the larger of the two caves */
_Static_assert(sizeof(FC_CAVE_BYTES) <= GTA6_CAVE_MAX, "cave buffer too small");

static pid_t    g_pid = -1;
static uint64_t g_base = 0;
static uint64_t g_dmap = 0;
static uint64_t g_cr3  = 0;
static uint64_t g_state_pa = (uint64_t)-1;
static int      g_attached = 0;
static int      g_shutting_down = 0;
static int      g_fc_hooked = 0;   /* follow-cam auto-centre hook in place */
static int      g_hook_live = 0;
static int      g_active = 0;
static uint32_t g_enabled_val = 0;
static int      g_in_vehicle = 0;
static int      g_in_menu = 0;
static uint32_t g_vclass = 0;
/* Controls that tell what the right stick is used for (names are joaat hashes). */
enum { CTL_LOCKPICK, CTL_LOCKPICK_SINGLE, CTL_ROTATE, CTL_LOOK, CTL_LOOK_ONLY, CTL_MOVE, CTL_COUNT };
static const uint32_t CTL_HASH[CTL_COUNT] = {
    0xbd2044f6u,   /* INPUT_LOCKPICK_RIGHT_LR */
    0x8ca2e22au,   /* INPUT_LOCKPICK_SINGLE_STICK_LR */
    0x39ce21f8u,   /* INPUT_MINIGAME_ROTATE_RIGHT_STICK_X */
    0xa987235fu,   /* INPUT_LOOK_LR */
    0x08f8bc6du,   /* INPUT_LOOK_LEFT_ONLY */
    0x4d8fb4c1u,   /* INPUT_MOVE_LR */
};
static int      g_ctl_idx[CTL_COUNT];
static int      g_ctl_ok = 0;            /* g_ctl_idx is valid */
#define CTL_ENABLED 2
#define CTL_ON      3   /* bound and enabled */
static int      g_ctl_st[CTL_COUNT];     /* bit 0 bound, bit 1 enabled */
static int      g_ctl_off_polls = 0;
static int      g_lockpick = 0;
static uint64_t g_last_ctl_scan_ns = 0;
static uint64_t g_last_attach_ns = 0;
static uint64_t g_last_hit_poll_ns = 0;
static uint64_t g_last_hit_change_ns = 0;
static uint64_t g_last_mouse_ns = 0;
static uint32_t g_last_hits = 0;
static uint32_t g_reset_seq = 0;
static double   g_acc_yaw = 0.0;
static double   g_acc_pitch = 0.0;

static uint64_t raw_mono_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static int title_of(pid_t pid, char out[16]) {
    uint8_t info[0x100];
    memset(info, 0, sizeof(info));
    if (sceKernelGetAppInfo(pid, info)) return -1;
    for (size_t i = 0; i + 9 <= sizeof(info); i++) {
        size_t k;
        for (k = 0; k < 9; k++) {
            uint8_t c = info[i + k];
            if (k < 4 ? (c < 'A' || c > 'Z') : (c < '0' || c > '9')) break;
        }
        if (k == 9) {
            memcpy(out, info + i, 9);
            out[9] = '\0';
            return 0;
        }
    }
    return -1;
}

static pid_t find_gta(char out_tid[16]) {
    int mib[4] = { CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0 };
    size_t sz = 0;
    if (sysctl(mib, 4, NULL, &sz, NULL, 0) || !sz) return -1;
    uint8_t *buf = malloc(sz);
    if (!buf) return -1;
    if (sysctl(mib, 4, buf, &sz, NULL, 0)) {
        free(buf);
        return -1;
    }
    pid_t found = -1;
    char tid[16];
    for (uint8_t *p = buf; p < buf + sz;) {
        struct kinfo_proc *ki = (struct kinfo_proc *)p;
        if (ki->ki_structsize <= 0) break;
        p += ki->ki_structsize;
        if (ki->ki_pid <= 0 || strncmp(ki->ki_comm, "eboot.bin", 9)) continue;
        if (!title_of(ki->ki_pid, tid) && gta6_is_title(tid)) {
            if (out_tid) { memcpy(out_tid, tid, 16); }
            found = ki->ki_pid;
            break;
        }
    }
    free(buf);
    return found;
}

static uint64_t eboot_base(pid_t pid) {
    uint32_t h = 0;
    if (kernel_dynlib_handle(pid, "eboot.bin", &h)) return 0;
    intptr_t b = kernel_dynlib_mapbase_addr(pid, h);
    return b > 0 ? (uint64_t)b : 0;
}

static uint64_t proc_cr3(pid_t pid, uint64_t *dmap_out) {
    intptr_t proc = kernel_get_proc(pid);
    if (!proc || !KERNEL_OFFSET_VMSPACE_VM_PMAP) return 0;
    uint64_t vms = (uint64_t)kernel_getlong(proc + KERNEL_OFFSET_PROC_P_VMSPACE);
    uint64_t d[2];
    if (!vms || kernel_copyout((intptr_t)(vms + KERNEL_OFFSET_VMSPACE_VM_PMAP + 32), d, sizeof(d)))
        return 0;
    if (!d[1] || (d[1] & 0xfffull) != 0 || d[0] <= d[1]) return 0;
    if (dmap_out) *dmap_out = d[0] - d[1];
    return d[1];
}

/* Same process, same address space: guards writes against a game that closed
 * (whose page tables may have been freed or reused). */
static int alive_locked(void) {
    return g_attached && g_pid > 0 && g_cr3 != 0 && proc_cr3(g_pid, NULL) == g_cr3;
}

static uint64_t v2p(uint64_t va, uint64_t *lim) {
    uint64_t e = g_cr3 & 0x000ffffffffff000ull;
    for (int sh = 39; sh >= 12; sh -= 9) {
        e = (uint64_t)kernel_getlong((intptr_t)(g_dmap + e + ((va >> sh) & 0x1ff) * 8));
        if (!(e & 1)) return (uint64_t)-1;
        if ((e & 0x80) || sh == 12) {
            e &= (1ull << 52) - (1ull << sh);
            e |= va & ((1ull << sh) - 1);
            if (lim) *lim = (e | ((1ull << sh) - 1)) + 1;
            return e;
        }
        e &= 0x000ffffffffff000ull;
    }
    return (uint64_t)-1;
}

static int phys_rw(uint64_t va, void *buf, size_t len, int wr) {
    uint8_t *p = buf;
    while (len) {
        uint64_t lim = 0, pa = v2p(va, &lim);
        if (pa == (uint64_t)-1) return -1;
        size_t c = (size_t)(lim - pa);
        if (c > len) c = len;
        int r = wr ? kernel_copyin(p, (intptr_t)(g_dmap + pa), c)
                   : kernel_copyout((intptr_t)(g_dmap + pa), p, c);
        if (r) return -1;
        va += c;
        p += c;
        len -= c;
    }
    return 0;
}

static int refresh_state_pa_locked(void) {
    uint64_t lim = 0, pa = v2p(g_base + g_b->state, &lim);
    if (pa == (uint64_t)-1 || lim <= pa || (lim - pa) < sizeof(RawAimState)) {
        g_state_pa = (uint64_t)-1;
        return -1;
    }
    g_state_pa = pa;
    return 0;
}

/* RawAimState lies inside one verified page: one kernel copy per access on the hot path. */
static int state_rw(size_t off, void *buf, size_t len, int wr) {
    if (g_state_pa == (uint64_t)-1 || off + len > sizeof(RawAimState)) return -1;
    intptr_t a = (intptr_t)(g_dmap + g_state_pa + off);
    return wr ? kernel_copyin(buf, a, len) : kernel_copyout(a, buf, len);
}

static void put_rel32(uint8_t *code, uint64_t code_rva, size_t disp_off, uint64_t target_rva) {
    int32_t rel = (int32_t)((int64_t)target_rva - (int64_t)(code_rva + disp_off + 4));
    memcpy(code + disp_off, &rel, 4);
}

/* CAVE_BYTES relocated to cave_rva: lea rax,[state] @17, mov ecx,[camtime] @99, jmp ret @180. */
static void build_cave(uint64_t cave_rva, uint8_t *out) {
    memcpy(out, CAVE_BYTES, sizeof(CAVE_BYTES));
    put_rel32(out, cave_rva, 17, g_b->state);
    put_rel32(out, cave_rva, 99, g_b->camtime);
    put_rel32(out, cave_rva, 180, g_b->hook + 13);
    /* On 01.003.001 writing the look-around flag on every held frame stopped the mouse
     * camera, so the camera cave must treat enabled == 2 like 1: change its
     * "cmp dword [rax+4], 2" so it never matches. The follow-cam cave still sees 2. */
    if (!g_b->cam_hold) out[CAVE_HOLD_CMP + 3] = 0x7f;
}

static void build_fc_cave(uint64_t cave_rva, uint8_t *out) {
    memcpy(out, FC_CAVE_BYTES, sizeof(FC_CAVE_BYTES));
    put_rel32(out, cave_rva, 3, g_b->state);
    put_rel32(out, cave_rva, 132, g_b->gametime);
    put_rel32(out, cave_rva, 143, g_b->fc_skip);
    put_rel32(out, cave_rva, 154, g_b->fc_skip);
    put_rel32(out, cave_rva, 159, g_b->fc_ret);
    memcpy(out + FC_CAVE_REPLAY, g_b->fc_orig, 5);   /* the replayed mov + test */
}

/* jmp cave, padded with nops to the n bytes it replaces. */
static void build_patch_bytes(uint64_t hook_rva, uint64_t cave_rva, uint8_t *out, size_t n) {
    out[0] = 0xe9;
    put_rel32(out, hook_rva, 1, cave_rva);
    memset(out + 5, 0x90, n - 5);
}

typedef void (*build_cave_fn)(uint64_t cave_rva, uint8_t *out);

/* The .text padding is shared with VI-Patch, ViceTuner, CheatRunner and others, each with
 * its own fixed or chosen-at-start caves (issue #11: ViceTuner sits on 0x8f6b400). Take
 * the first slot whose bytes, plus a guard on each side, are all zero (or already hold
 * this cave): the preferred ones, then any 16-byte aligned gap. Returns 0 when the
 * padding is full. */
static uint64_t pick_cave_slot(const uint8_t *pad, build_cave_fn build, size_t len,
                               const uint64_t *preferred, size_t npref) {
    const uint64_t lo = g_b->pad_start + GTA6_CAVE_GUARD, hi = g_b->pad_end - GTA6_CAVE_GUARD - len;
    uint8_t mine[GTA6_CAVE_MAX];
    for (size_t k = 0; k <= npref; k++) {
        uint64_t first = k < npref ? preferred[k] : (lo + 15) & ~15ull;
        uint64_t last = k < npref ? preferred[k] : hi;
        for (uint64_t rva = first; rva <= last; rva += 16) {
            if (rva < lo || rva > hi) continue;
            const uint8_t *g = pad + (rva - GTA6_CAVE_GUARD - g_b->pad_start);
            build(rva, mine);
            if (memcmp(g + GTA6_CAVE_GUARD, mine, len) == 0) return rva;
            size_t i = 0;
            while (i < len + 2 * GTA6_CAVE_GUARD && g[i] == 0) i++;
            if (i == len + 2 * GTA6_CAVE_GUARD) return rva;
        }
    }
    return 0;
}

static void detach_locked(void) {
    g_attached = 0;
    g_fc_hooked = 0;
    g_hook_live = 0;
    g_active = 0;
    g_enabled_val = 0;
    g_in_vehicle = 0;
    g_in_menu = 0;
    g_vclass = 0;
    g_ctl_ok = 0;
    g_lockpick = 0;
    g_last_mouse_ns = 0;
    g_pid = -1;
    g_base = 0;
    g_cr3 = 0;
    g_dmap = 0;
    g_state_pa = (uint64_t)-1;
}

static void set_enabled_locked(uint32_t en) {
    if (!g_attached) return;
    if (state_rw(0x04, &en, sizeof(en), 1) != 0)
        detach_locked();
}

static void bump_reset_locked(void) {
    if (!g_attached) return;
    g_reset_seq++;
    if (state_rw(0x1c, &g_reset_seq, sizeof(g_reset_seq), 1) != 0)
        detach_locked();
}

/* Points g_b at the version whose camera hook (original or ours) is in memory. */
static int select_build_locked(void) {
    for (size_t i = 0; i < sizeof(BUILDS) / sizeof(BUILDS[0]); i++) {
        const GameBuild *b = &BUILDS[i];
        uint8_t cur[sizeof(ORIG_BYTES)], sig[sizeof(SIG_1003)];
        if (phys_rw(g_base + b->hook, cur, sizeof(cur), 0)) continue;
        if (memcmp(cur, ORIG_BYTES, sizeof(cur))) {
            int32_t rel;
            if (cur[0] != 0xe9) continue;
            memcpy(&rel, cur + 1, 4);
            uint64_t t = b->hook + 5 + (uint64_t)(int64_t)rel;
            if (t < b->pad_start || t >= b->pad_end) continue;
        }
        if (b->sig && (phys_rw(g_base + b->sig, sig, sizeof(sig), 0) ||
                       memcmp(sig, SIG_1003, sizeof(sig)))) continue;
        g_b = b;
        return 1;
    }
    return 0;
}

/* Optional hook: without it Raw Aim still works, but the camera may turn back behind some
 * vehicles while the mouse moves. pad = the .text padding as it is now. */
static void hook_follow_cam_locked(const uint8_t *pad) {
    const uint64_t preferred[] = { g_b->fc_cave };
    uint8_t cur[11], patch[11], cave[sizeof(FC_CAVE_BYTES)];
    if (phys_rw(g_base + g_b->fc_hook, cur, sizeof(cur), 0) != 0) return;

    if (cur[0] == 0xe9) {   /* ours, left by an earlier run? */
        int32_t rel;
        memcpy(&rel, cur + 1, 4);
        uint64_t t = g_b->fc_hook + 5 + (uint64_t)(int64_t)rel;
        if (t >= g_b->pad_start && t + sizeof(cave) <= g_b->pad_end) {
            build_fc_cave(t, cave);
            build_patch_bytes(g_b->fc_hook, t, patch, sizeof(patch));
            if (memcmp(cur, patch, sizeof(cur)) == 0 &&
                memcmp(pad + (t - g_b->pad_start), cave, sizeof(cave)) == 0) {
                g_fc_hooked = 1;
                RLOG("Follow-cam hold: reusing hook, cave=0x%llx\n", (unsigned long long)t);
                return;
            }
        }
    }
    if (memcmp(cur, g_b->fc_orig, sizeof(cur)) != 0) {
        RLOG("Follow-cam hold off: signature mismatch (other GTA6 version, or another mod hooks it)\n");
        return;
    }
    uint64_t rva = pick_cave_slot(pad, build_fc_cave, sizeof(cave), preferred, 1);
    if (!rva) {
        RLOG("Follow-cam hold off: no free cave slot\n");
        return;
    }
    build_fc_cave(rva, cave);
    build_patch_bytes(g_b->fc_hook, rva, patch, sizeof(patch));
    if (phys_rw(g_base + rva, cave, sizeof(cave), 1) != 0 ||
        phys_rw(g_base + g_b->fc_hook, patch, sizeof(patch), 1) != 0) {
        RLOG("Follow-cam hold off: write failed\n");
        return;
    }
    g_fc_hooked = 1;
    RLOG("Follow-cam hold: hooked, cave=0x%llx\n", (unsigned long long)rva);
}

static void try_attach_locked(uint64_t now_ns) {
    char tid[16] = { 0 };
    pid_t pid = find_gta(tid);
    if (pid <= 0) return;

    uint64_t base = eboot_base(pid);
    if (!base) return;

    uint64_t dmap = 0, cr3 = proc_cr3(pid, &dmap);
    if (!cr3) return;

    g_pid = pid;
    g_base = base;
    g_cr3 = cr3;
    g_dmap = dmap;

    if (!select_build_locked()) {
        static pid_t told = -1;
        if (told != pid) {
            told = pid;
            RLOG("Unsupported GTA6 build (title=%s, not 01.002.001 nor 01.003.001), or another mod hooks the camera\n",
                 tid[0] ? tid : "?");
        }
        detach_locked();
        return;
    }

    static uint8_t pad[GTA6_PAD_MAX];
    uint8_t cur[13], expected_patch[13], cave[sizeof(CAVE_BYTES)];
    if (phys_rw(base + g_b->hook, cur, sizeof(cur), 0) != 0 ||
        phys_rw(base + g_b->pad_start, pad, (size_t)(g_b->pad_end - g_b->pad_start), 0) != 0) {
        detach_locked();
        return;
    }

    /* Already hooked by us (an earlier run, or ps5-gta6-gyro.elf): follow the jmp to its cave. */
    uint64_t cave_rva = 0;
    int already_patched = 0;
    if (cur[0] == 0xe9) {
        int32_t rel;
        memcpy(&rel, cur + 1, 4);
        uint64_t t = g_b->hook + 5 + (uint64_t)(int64_t)rel;
        if (t >= g_b->pad_start && t + sizeof(cave) <= g_b->pad_end) {
            build_cave(t, cave);
            build_patch_bytes(g_b->hook, t, expected_patch, sizeof(expected_patch));
            if (memcmp(cur, expected_patch, sizeof(cur)) == 0 &&
                memcmp(pad + (t - g_b->pad_start), cave, sizeof(cave)) == 0) {
                cave_rva = t;
                already_patched = 1;
            }
        }
    }
    if (!already_patched && memcmp(cur, ORIG_BYTES, sizeof(cur)) != 0) {
        RLOG("Hook signature mismatch at 0x%llx (wrong GTA6 version, or another mod hooks it)\n",
             (unsigned long long)(base + g_b->hook));
        detach_locked();
        return;
    }
    if (!already_patched) {
        /* 0x8f6b400: free with every VI-Patch option; 0x8f6a000: used by v1.2.1 */
        const uint64_t preferred[] = { g_b->cave, g_b->cave2 };
        cave_rva = pick_cave_slot(pad, build_cave, sizeof(cave), preferred, 2);
        if (!cave_rva) {
            RLOG("No free %u-byte cave slot left in .text padding (other mods); aborting attach\n",
                 (unsigned)sizeof(cave));
            detach_locked();
            return;
        }
        build_cave(cave_rva, cave);
        build_patch_bytes(g_b->hook, cave_rva, expected_patch, sizeof(expected_patch));
    }

    if (already_patched) {
        uint32_t magic = 0;
        if (phys_rw(base + g_b->state, &magic, sizeof(magic), 0) != 0 || magic != GTA6_MAGIC) {
            RLOG("Hook already patched but magic=0x%x mismatch\n", magic);
            detach_locked();
            return;
        }
    }

    RawAimState st;
    memset(&st, 0, sizeof(st));
    st.magic = GTA6_MAGIC;
    st.enabled = 0;
    st.reset_req = 1;
    g_reset_seq = 1;
    g_acc_yaw = 0.0;
    g_acc_pitch = 0.0;

    if (refresh_state_pa_locked() != 0) {
        RLOG("State page invalid at 0x%llx, aborting attach\n",
             (unsigned long long)(base + g_b->state));
        detach_locked();
        return;
    }

    if (phys_rw(base + cave_rva, cave, sizeof(cave), 1) != 0 ||
        state_rw(0, &st, sizeof(st), 1) != 0) {
        RLOG("Failed writing cave/state\n");
        detach_locked();
        return;
    }

    if (!already_patched &&
        phys_rw(base + g_b->hook, expected_patch, sizeof(expected_patch), 1) != 0) {
        RLOG("Failed patching hook site\n");
        detach_locked();
        return;
    }

    g_attached = 1;
    g_hook_live = 0;
    g_active = 0;
    g_enabled_val = 0;
    g_last_hits = 0;
    g_last_hit_poll_ns = now_ns;
    g_last_hit_change_ns = 0;
    g_last_mouse_ns = 0;
    RLOG("Attached title=%s ver=%s pid=%d base=0x%llx cr3=0x%llx cave=0x%llx (reattach=%d)\n",
         tid[0] ? tid : "?", g_b->version, (int)pid, (unsigned long long)base,
         (unsigned long long)cr3, (unsigned long long)cave_rva, already_patched);

    memcpy(pad + (cave_rva - g_b->pad_start), cave, sizeof(cave));   /* taken now */
    hook_follow_cam_locked(pad);
}

static int controls_table(uint64_t *ptr, uint32_t *count) {
    if (phys_rw(g_base + g_b->controls, count, sizeof(*count), 0) != 0 ||
        phys_rw(g_base + g_b->controls + 4, ptr, sizeof(*ptr), 0) != 0) return -1;
    return (*count == 0 || *count > 5000 || *ptr < 0x400000ull ||
            *ptr >= (1ull << 47) || (*ptr & 7)) ? -1 : 0;
}

/* Finds the controls by name hash, so the order in the table does not matter. */
static void find_controls_locked(uint64_t ptr, uint32_t count) {
    static uint8_t buf[32 * GTA6_CTL_SIZE];
    int found = 0;
    for (int k = 0; k < CTL_COUNT; ++k) g_ctl_idx[k] = -1;
    for (uint32_t i = 0; i < count; i += 32) {
        uint32_t n = count - i < 32 ? count - i : 32;
        if (phys_rw(ptr + (uint64_t)i * GTA6_CTL_SIZE, buf, n * GTA6_CTL_SIZE, 0) != 0) return;
        for (uint32_t j = 0; j < n; ++j) {
            uint32_t h;
            memcpy(&h, buf + j * GTA6_CTL_SIZE + GTA6_CTL_HASH_OFF, 4);
            for (int k = 0; k < CTL_COUNT; ++k)
                if (h == CTL_HASH[k] && g_ctl_idx[k] < 0) { g_ctl_idx[k] = (int)(i + j); ++found; }
        }
    }
    g_ctl_ok = found == CTL_COUNT;
    RLOG("Controls: %u in table, %d of %d found%s\n", (unsigned)count, found, (int)CTL_COUNT,
         g_ctl_ok ? "" : " (lockpick detection off)");
}

/* Read-only: which use of the right stick has the game bound right now? */
static void poll_controls_locked(uint64_t now_ns) {
    uint64_t ptr;
    uint32_t count;
    int st[CTL_COUNT];
    if (!g_ctl_ok) {
        g_lockpick = 0;
        if (g_last_ctl_scan_ns && now_ns - g_last_ctl_scan_ns < 10000000000ull) return;
        g_last_ctl_scan_ns = now_ns;
        if (controls_table(&ptr, &count) == 0) find_controls_locked(ptr, count);
        memset(g_ctl_st, 0, sizeof(g_ctl_st));
        g_ctl_st[CTL_LOOK] = CTL_ON;
        if (!g_ctl_ok) return;
    }
    if (controls_table(&ptr, &count) != 0) { g_ctl_ok = 0; return; }
    for (int k = 0; k < CTL_COUNT; ++k) {
        uint32_t r[13];   /* +0x128 .. +0x15b */
        if ((uint32_t)g_ctl_idx[k] >= count ||
            phys_rw(ptr + (uint64_t)g_ctl_idx[k] * GTA6_CTL_SIZE + GTA6_CTL_HASH_OFF, r, sizeof(r), 0) != 0 ||
            r[0] != CTL_HASH[k]) { g_ctl_ok = 0; return; }
        st[k] = (int)((r[2] & 1u) | (r[12] & 2u));
    }
    if (memcmp(st, g_ctl_st, sizeof(st)) != 0) {
        memcpy(g_ctl_st, st, sizeof(st));
        RLOG("Controls (1 bound, 2 enabled): lockpick=%d single=%d rotate=%d look=%d look_only=%d move=%d\n",
             st[CTL_LOCKPICK], st[CTL_LOCKPICK_SINGLE], st[CTL_ROTATE], st[CTL_LOOK],
             st[CTL_LOOK_ONLY], st[CTL_MOVE]);
    }
    /* Seen live: the game enables LOCKPICK_RIGHT_LR for a hotwire and LOCKPICK_SINGLE_STICK_LR
     * for a slim jim, without setting their bound bit. Both are 0 the rest of the time. */
    if ((st[CTL_LOCKPICK] | st[CTL_LOCKPICK_SINGLE]) & CTL_ENABLED) { g_lockpick = 1; g_ctl_off_polls = 0; }
    else if (g_lockpick && ++g_ctl_off_polls >= 3) g_lockpick = 0;   /* ~0.45 s: ignore short gaps */
}

#endif /* !KBM_DIAG_ONLY && !KBM_HOST_TEST */

void gta6_rawaim_poll(uint64_t now_ns, int is_gta6_title) {
#if KBM_DIAG_ONLY || defined(KBM_HOST_TEST)
    (void)now_ns;
    (void)is_gta6_title;
    return;
#else
    pthread_mutex_lock(&g_raw_lock);
    if (g_shutting_down) {
        pthread_mutex_unlock(&g_raw_lock);
        return;
    }
    if (!is_gta6_title) {
        if (g_attached) {
            if (!alive_locked()) {
                RLOG("GTA6 closed while unfocused, detaching\n");
                detach_locked();
            } else if (g_active || g_enabled_val != 0) {
                g_active = 0;
                g_enabled_val = 0;
                set_enabled_locked(0);
            }
        }
        g_hook_live = 0;
        g_in_vehicle = 0;
        g_in_menu = 0;
        g_vclass = 0;
        g_lockpick = 0;
        pthread_mutex_unlock(&g_raw_lock);
        return;
    }

    if (!g_attached) {
        if (now_ns - g_last_attach_ns >= 2000000000ull) {
            g_last_attach_ns = now_ns;
            try_attach_locked(now_ns);
        }
        pthread_mutex_unlock(&g_raw_lock);
        return;
    }

    if (now_ns - g_last_hit_poll_ns >= 150000000ull) {
        g_last_hit_poll_ns = now_ns;
        if (!alive_locked() || refresh_state_pa_locked() != 0) {
            RLOG("Lost GTA6 process, detaching\n");
            detach_locked();
            pthread_mutex_unlock(&g_raw_lock);
            return;
        }
        uint32_t hits = 0;
        if (state_rw(0x18, &hits, sizeof(hits), 0) != 0) {
            RLOG("Lost GTA6 state page, detaching\n");
            detach_locked();
            pthread_mutex_unlock(&g_raw_lock);
            return;
        }
        if (hits != g_last_hits) {
            g_last_hits = hits;
            g_last_hit_change_ns = now_ns;
        }
        g_hook_live = (g_last_hit_change_ns != 0) &&
                      ((now_ns - g_last_hit_change_ns) < 350000000ull);
        g_in_menu = !g_hook_live;

        uint64_t dir = 0;
        uint8_t inveh = 0xff;   /* 0xff = could not read */
        if (phys_rw(g_base + g_b->cam_dir, &dir, sizeof(dir), 0) == 0 &&
            dir >= 0x400000ull && (dir & 7) == 0 &&
            phys_rw(dir + g_b->dir_inveh, &inveh, sizeof(inveh), 0) == 0 && inveh <= 1) {
            g_in_vehicle = inveh;
            uint32_t cls = 0;
            if (inveh && g_b->dir_vehicle && g_b->relro_lo < g_b->relro_hi) {
                uint64_t veh = 0, vt = 0;
                if (phys_rw(dir + g_b->dir_vehicle, &veh, sizeof(veh), 0) == 0 &&
                    veh >= 0x400000ull && (veh & 7) == 0 &&
                    phys_rw(veh, &vt, sizeof(vt), 0) == 0 &&
                    vt >= g_base + g_b->relro_lo && vt < g_base + g_b->relro_hi) {
                    cls = (uint32_t)(vt - g_base);
                }
            }
            if (cls != g_vclass) {
                g_vclass = cls;
                if (cls) {
                    int l = veh_lookup_locked(g_b->version, cls);
                    RLOG("Vehicle class %08x%s%s\n", cls,
                         l >= 0 ? " (learned: " : "", l >= 0 ? veh_layer_word(l) : "");
                }
            }
        } else {
            g_vclass = 0;
        }
        poll_controls_locked(now_ns);
    }
    pthread_mutex_unlock(&g_raw_lock);
#endif
}

int gta6_rawaim_update_active(int is_gta6_title, int pointer_mode,
                              int mouse_dpad, int calib_active,
                              int l1_held, int stick_mode) {
#if KBM_DIAG_ONLY || defined(KBM_HOST_TEST)
    (void)is_gta6_title; (void)pointer_mode; (void)mouse_dpad;
    (void)calib_active; (void)l1_held; (void)stick_mode;
    return 0;
#else
    pthread_mutex_lock(&g_raw_lock);
    int want = g_attached && !g_shutting_down && g_hook_live && is_gta6_title &&
               !pointer_mode && !mouse_dpad && !calib_active && !l1_held && !stick_mode;
    uint32_t want_en = 0u;
    if (want) {
        /* enabled = 2: vehicle look-around hold. Where the camera cave ignores it, it
         * only matters to the follow-cam hook. */
        int hold = (g_b->cam_hold || g_fc_hooked) && g_in_vehicle && g_last_mouse_ns != 0 &&
                   (raw_mono_ns() - g_last_mouse_ns) < GTA6_VEH_HOLD_NS;
        want_en = hold ? 2u : 1u;
    }
    if (want != g_active) {
        g_active = want;
        if (want) bump_reset_locked();
    }
    if (want_en != g_enabled_val) {
        g_enabled_val = want_en;
        set_enabled_locked(want_en);
    }
    int res = g_active;
    pthread_mutex_unlock(&g_raw_lock);
    return res;
#endif
}

int gta6_rawaim_status(void) {
#if KBM_DIAG_ONLY || defined(KBM_HOST_TEST)
    return 0;
#else
    pthread_mutex_lock(&g_raw_lock);
    int st = !g_attached ? 0 : (g_active ? 2 : 1);
    pthread_mutex_unlock(&g_raw_lock);
    return st;
#endif
}

int gta6_rawaim_auto_state(int *in_vehicle, int *in_menu) {
#if KBM_DIAG_ONLY || defined(KBM_HOST_TEST)
    if (in_vehicle) *in_vehicle = 0;
    if (in_menu) *in_menu = 0;
    return 0;
#else
    pthread_mutex_lock(&g_raw_lock);
    int att = g_attached;
    if (in_vehicle) *in_vehicle = att ? g_in_vehicle : 0;
    if (in_menu) *in_menu = att ? g_in_menu : 0;
    pthread_mutex_unlock(&g_raw_lock);
    return att;
#endif
}

int gta6_rawaim_vehicle_info(uint32_t *vclass, int *learned_layer) {
    if (vclass) *vclass = 0;
    if (learned_layer) *learned_layer = -1;
#if KBM_DIAG_ONLY || defined(KBM_HOST_TEST)
    return 0;
#else
    pthread_mutex_lock(&g_raw_lock);
    int ok = g_attached && g_in_vehicle && g_vclass != 0;
    if (ok) {
        if (vclass) *vclass = g_vclass;
        if (learned_layer) *learned_layer = veh_lookup_locked(g_b->version, g_vclass);
    }
    pthread_mutex_unlock(&g_raw_lock);
    return ok;
#endif
}

void gta6_rawaim_learn_layer(int layer) {
#if KBM_DIAG_ONLY || defined(KBM_HOST_TEST)
    (void)layer;
    return;
#else
    pthread_mutex_lock(&g_raw_lock);
    if (g_attached && g_in_vehicle && g_vclass != 0) {
        int prev = veh_lookup_locked(g_b->version, g_vclass);
        veh_learn_locked(g_b->version, g_vclass, layer);
        int now = veh_lookup_locked(g_b->version, g_vclass);
        if (now != prev) {
            RLOG("Learned vehicle %08x (%s) -> %s\n", g_vclass, g_b->version,
                 now >= 0 ? veh_layer_word(now) : "car (default)");
        }
    }
    pthread_mutex_unlock(&g_raw_lock);
#endif
}

int gta6_rawaim_minigame(int *lockpick, int *hold) {
    *lockpick = *hold = 0;
#if KBM_DIAG_ONLY || defined(KBM_HOST_TEST)
    return 0;
#else
    pthread_mutex_lock(&g_raw_lock);
    int ok = g_attached && g_ctl_ok;
    if (ok) {
        *lockpick = g_lockpick;
        *hold = g_lockpick || g_ctl_st[CTL_ROTATE] == CTL_ON ||
                (g_ctl_st[CTL_LOOK] != CTL_ON && !g_in_menu);
    }
    pthread_mutex_unlock(&g_raw_lock);
    return ok;
#endif
}

void gta6_rawaim_feed(int dx, int dy, int sens, int yratio,
                      int ads_pct, int invert_y, int l2_held) {
#if KBM_DIAG_ONLY || defined(KBM_HOST_TEST)
    (void)dx; (void)dy; (void)sens; (void)yratio;
    (void)ads_pct; (void)invert_y; (void)l2_held;
    return;
#else
    pthread_mutex_lock(&g_raw_lock);
    if (!g_attached || !g_active || g_shutting_down) {
        pthread_mutex_unlock(&g_raw_lock);
        return;
    }

    if (dx == 0 && dy == 0) {
        if (fabs(g_acc_yaw) > 1000.0 || fabs(g_acc_pitch) > 1000.0) {
            float zero[2] = { 0.0f, 0.0f };
            g_acc_yaw = 0.0;
            g_acc_pitch = 0.0;
            bump_reset_locked();
            if (g_attached && state_rw(0x08, zero, sizeof(zero), 1) != 0)
                detach_locked();
        }
        pthread_mutex_unlock(&g_raw_lock);
        return;
    }

    g_last_mouse_ns = raw_mono_ns();
    if (sens < 1) sens = 1;
    if (sens > 50) sens = 50;
    if (yratio < 25) yratio = 25;
    if (yratio > 400) yratio = 400;
    if (ads_pct < 25) ads_pct = 25;
    if (ads_pct > 400) ads_pct = 400;

    double rad_x = GTA6_SENS_SCALE * (double)sens * (l2_held ? ((double)ads_pct / 100.0) : 1.0);
    double rad_y = rad_x * ((double)yratio / 100.0);

    g_acc_yaw   -= (double)dx * rad_x;
    g_acc_pitch += (double)(invert_y ? dy : -dy) * rad_y;

    float pair[2] = { (float)g_acc_yaw, (float)g_acc_pitch };
    if (state_rw(0x08, pair, sizeof(pair), 1) != 0)
        detach_locked();
    pthread_mutex_unlock(&g_raw_lock);
#endif
}

void gta6_rawaim_shutdown(void) {
#if !KBM_DIAG_ONLY && !defined(KBM_HOST_TEST)
    pthread_mutex_lock(&g_raw_lock);
    g_shutting_down = 1;
    if (g_attached) {
        if (!alive_locked()) {
            RLOG("Shutdown: GTA6 already closed, skipping hook restore\n");
            detach_locked();
        } else {
            uint32_t en = 0;
            state_rw(0x04, &en, sizeof(en), 1);
            usleep(25000);
            if (alive_locked()) {
                phys_rw(g_base + g_b->hook, (void *)ORIG_BYTES, sizeof(ORIG_BYTES), 1);
                if (g_fc_hooked)
                    phys_rw(g_base + g_b->fc_hook, (void *)g_b->fc_orig, 11, 1);
                RLOG("Hook restored cleanly on shutdown\n");
            } else {
                RLOG("Shutdown: GTA6 exited during settle, skipping hook restore\n");
            }
            detach_locked();
        }
    }
    pthread_mutex_unlock(&g_raw_lock);
#endif
}
