/* SPDX-License-Identifier: GPL-3.0-or-later
 * PS5 GTA VI (PPSA38500 v01.002.001) Direct 1:1 DualSense Gyro Aim & Gyro Steering.
 * - Camera hook: 0x04b97483 -> cave 0x08f6b400*, RawAimState 0x0e7c2100 (48B)
 * - Pad hook:    0x084123fd -> cave 0x08f6b500*, GyroPadState 0x0e7c2130 (44B)
 *   (* first choice: another free .text padding slot is taken when occupied, see find_slot()) 
 * - Web UI:      http://<PS5-IP>:8098
 * - Stop combo:  Hold L1 + R1 + Options for 1.5s (or click Stop in Web UI)
 */
#include <arpa/inet.h>
#include <errno.h>
#include <math.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/sysctl.h>
#include <sys/types.h>
#include <sys/user.h>
#include <time.h>
#include <unistd.h>
#include <ps5/kernel.h>
#include <ps5/klog.h>

#define GTA6_TITLE_ID       "PPSA38500"
#define GTA6_CAM_HOOK_RVA   0x04b97483ull
#define GTA6_CAM_CAVE_RVA   0x08f6b400ull
#define GTA6_CAM_STATE_RVA  0x0e7c2100ull
#define GTA6_PAD_HOOK_RVA   0x084123fdull
#define GTA6_PAD_CAVE_RVA   0x08f6b500ull
#define GTA6_PAD_STATE_RVA  0x0e7c2130ull
#define GTA6_CAM_RET_RVA    0x04b97490ull
#define GTA6_CAMTIME_RVA    0x0e799610ull
#define GTA6_PAD_READ_RVA   0x08f67390ull /* scePadReadState stub, the call the pad hook replaces */
#define GTA6_TEXT_PAD_START 0x08f692e0ull /* .text page padding after the code (ends 0x8f692dc) */
#define GTA6_TEXT_PAD_END   0x08f6c000ull
#define GTA6_CAVE_GUARD     16u           /* zero bytes kept free on each side of a new cave */
#define GTA6_CAM_DIR_RVA    0x0adb8a30ull
#define GTA6_DIR_INVEH_OFF  0x0c1cull
#define GTA6_MAGIC          0x52415736u
#define GYRO_HTTP_PORT      8098
#define GYRO_CFG_PATH       "/data/ps5-gta6-gyro.ini"

#define BTN_OPTIONS         0x00000008u
#define BTN_L2              0x00000100u
#define BTN_L1              0x00000400u
#define BTN_R1              0x00000800u

typedef struct { char pad[45]; char msg[3075]; } notify_t;
int sceKernelSendNotificationRequest(int, notify_t *, size_t, int);
int sceKernelGetAppInfo(pid_t pid, void *info);

typedef struct {
    uint32_t magic;
    uint32_t enabled;
    float    total_yaw;
    float    total_pitch;
    float    last_yaw;
    float    last_pitch;
    uint32_t frame_hits;
    uint32_t reset_req;
    uint32_t last_reset;
    uint32_t last_time;
    float    frame_dyaw;
    float    frame_dpitch;
} RawAimState;

typedef struct __attribute__((packed)) {
    uint32_t hits;         /* +0x00 */
    uint32_t buttons;      /* +0x04 */
    uint8_t  orig_lx;      /* +0x08 */
    uint8_t  orig_ly;      /* +0x09 */
    uint8_t  l2;           /* +0x0a */
    uint8_t  r2;           /* +0x0b */
    float    gravity[3];   /* +0x0c: ScePadData +0x1c (tilt/gravity ~1G) */
    float    gyro[3];      /* +0x18: ScePadData +0x28 (rad/s angular velocity) */
    uint32_t steer_active; /* +0x24 */
    uint8_t  steer_lx;     /* +0x28 */
    uint8_t  _pad[3];      /* +0x29 */
} GyroPadState;

static const uint8_t CAM_ORIG[13] = {
    0xc5, 0xf8, 0x10, 0x43, 0x30,
    0xc5, 0xf8, 0x59, 0x03,
    0xc5, 0xf8, 0x11, 0x03
};
static const uint8_t CAM_CAVE[184] = {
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

static const uint8_t PAD_ORIG[5] = { 0xe8, 0x8e, 0x4f, 0xb5, 0x00 };
static const uint8_t PAD_CAVE[119] = {
    0x56, 0x57, 0x48, 0x83, 0xec, 0x08, 0xe8, 0x85, 0xbe, 0xff, 0xff, 0x48,
    0x83, 0xc4, 0x08, 0x5f, 0x5e, 0x85, 0xc0, 0x75, 0x61, 0x80, 0x7e, 0x4c,
    0x00, 0x74, 0x5b, 0x51, 0x52, 0x48, 0x8d, 0x15, 0x0c, 0x6c, 0x85, 0x05,
    0xff, 0x02, 0x8b, 0x0e, 0x89, 0x4a, 0x04, 0x66, 0x8b, 0x4e, 0x04, 0x66,
    0x89, 0x4a, 0x08, 0x66, 0x8b, 0x4e, 0x08, 0x66, 0x89, 0x4a, 0x0a, 0x48,
    0x8b, 0x4e, 0x1c, 0x48, 0x89, 0x4a, 0x0c, 0x8b, 0x4e, 0x24, 0x89, 0x4a,
    0x14, 0x48, 0x8b, 0x4e, 0x28, 0x48, 0x89, 0x4a, 0x18, 0x8b, 0x4e, 0x30,
    0x89, 0x4a, 0x20, 0x83, 0x7a, 0x24, 0x00, 0x74, 0x17, 0x0f, 0xb6, 0x4e,
    0x04, 0x83, 0xf9, 0x68, 0x72, 0x0e, 0x81, 0xf9, 0x98, 0x00, 0x00, 0x00,
    0x77, 0x06, 0x8a, 0x4a, 0x28, 0x88, 0x4e, 0x04, 0x5a, 0x59, 0xc3
};

typedef struct {
    int gyro_aim;       /* 0/1 */
    int ads_only;       /* 0 = always on, 1 = only while L2 held */
    int veh_aim;        /* 0 = off in vehicle, 1 = R1 drive-by only, 2 = same as on-foot */
    int yaw_mode;       /* 0 = yaw (Y), 1 = roll (Z), 2 = combined (Y+Z), 3 = world space */
    int gyro_sens;      /* 1..50 (10 = 1.0x) */
    int gyro_yratio;    /* 25..200 % */
    int gyro_dz;        /* 0..50 (*0.01 rad/s) */
    int gyro_smooth;    /* 0..50 (*0.01 rad/s soft tiered smoothing threshold, 0 = off) */
    int invert_x;       /* 0/1 */
    int invert_y;       /* 0/1 */
    int gyro_steer;     /* 0/1 */
    int steer_sens;     /* 25..300 (100 = 1.0x) */
    int steer_dz;       /* 0..30 (*0.01 G) */
    int steer_invert;   /* 0/1 */
    int steer_cam;      /* 0/1: rotate camera with gyro steering */
    int steer_cam_sens; /* 10..200 (%) */
} GyroConfig;

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static volatile int g_stop = 0;
static GyroConfig g_cfg = {
    .gyro_aim = 1, .ads_only = 1, .veh_aim = 0, .yaw_mode = 3,
    .gyro_sens = 15, .gyro_yratio = 100, .gyro_dz = 2, .gyro_smooth = 15,
    .invert_x = 0, .invert_y = 0,
    .gyro_steer = 1, .steer_sens = 160, .steer_dz = 5, .steer_invert = 0,
    .steer_cam = 0, .steer_cam_sens = 80
};

static pid_t    g_pid = -1;
static uint64_t g_base = 0, g_dmap = 0, g_cr3 = 0;
static int      g_attached = 0, g_hook_live = 0, g_aim_active = 0, g_cam_active = 0, g_in_vehicle = 0;
static uint32_t g_last_cam_hits = 0, g_reset_seq = 1;
static uint64_t g_last_cam_change_ns = 0;
static double   g_acc_yaw = 0.0, g_acc_pitch = 0.0;
static float    g_live_gyro[3] = {0}, g_live_grav[3] = {0};
static float    g_grav_filt[3] = {0.0f, -1.0f, 0.0f};
static float    g_smooth_y[4] = {0}, g_smooth_p[4] = {0};
static uint32_t g_smooth_idx = 0;
static uint64_t g_ads_settle_until_ns = 0;
static uint8_t  g_live_steer_lx = 128;

static void notify(const char *fmt, ...) {
    notify_t n;
    va_list ap;
    memset(&n, 0, sizeof n);
    va_start(ap, fmt);
    vsnprintf(n.msg, 2000, fmt, ap);
    va_end(ap);
    klog_printf("[gta6-gyro] %s\n", n.msg);
    sceKernelSendNotificationRequest(0, &n, sizeof n, 0);
}

static uint64_t mono_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static int clampi(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }

static float fast_sqrtf(float x) {
    if (!(x > 0.0f)) return 0.0f;
    float r = x;
    for (int i = 0; i < 6; i++) r = 0.5f * (r + x / r);
    return r;
}

/* Soft tiered smoothing: average small jitter over 4 frames, pass fast moves raw. */
static float soft_smooth(float *h, uint32_t idx, float w, float thr) {
    h[idx & 3u] = w;
    if (!(thr > 0.0f)) return w;
    float avg = 0.25f * (h[0] + h[1] + h[2] + h[3]);
    float k = (fabsf(w) - 0.5f * thr) / (0.5f * thr);
    if (k < 0.0f) k = 0.0f;
    else if (k > 1.0f) k = 1.0f;
    return w * k + avg * (1.0f - k);
}

static void cfg_clamp(GyroConfig *c) {
    c->gyro_aim       = c->gyro_aim ? 1 : 0;
    c->ads_only       = c->ads_only ? 1 : 0;
    c->veh_aim        = clampi(c->veh_aim, 0, 2);
    c->yaw_mode       = clampi(c->yaw_mode, 0, 3);
    c->gyro_sens      = clampi(c->gyro_sens, 1, 50);
    c->gyro_yratio    = clampi(c->gyro_yratio, 25, 200);
    c->gyro_dz        = clampi(c->gyro_dz, 0, 50);
    c->gyro_smooth    = clampi(c->gyro_smooth, 0, 50);
    c->invert_x       = c->invert_x ? 1 : 0;
    c->invert_y       = c->invert_y ? 1 : 0;
    c->gyro_steer     = c->gyro_steer ? 1 : 0;
    c->steer_sens     = clampi(c->steer_sens, 25, 300);
    c->steer_dz       = clampi(c->steer_dz, 0, 30);
    c->steer_invert   = c->steer_invert ? 1 : 0;
    c->steer_cam      = c->steer_cam ? 1 : 0;
    c->steer_cam_sens = clampi(c->steer_cam_sens, 10, 200);
}

static void cfg_load(void) {
    FILE *f = fopen(GYRO_CFG_PATH, "r");
    if (!f) return;
    char line[128];
    while (fgets(line, sizeof line, f)) {
        char k[64];
        int v = 0;
        if (sscanf(line, "%63[^=]=%d", k, &v) == 2) {
            if (!strcmp(k, "gyro_aim")) g_cfg.gyro_aim = v;
            else if (!strcmp(k, "ads_only")) g_cfg.ads_only = v;
            else if (!strcmp(k, "veh_aim")) g_cfg.veh_aim = v;
            else if (!strcmp(k, "yaw_mode")) g_cfg.yaw_mode = v;
            else if (!strcmp(k, "gyro_sens")) g_cfg.gyro_sens = v;
            else if (!strcmp(k, "gyro_yratio")) g_cfg.gyro_yratio = v;
            else if (!strcmp(k, "gyro_dz")) g_cfg.gyro_dz = v;
            else if (!strcmp(k, "gyro_smooth")) g_cfg.gyro_smooth = v;
            else if (!strcmp(k, "invert_x")) g_cfg.invert_x = v;
            else if (!strcmp(k, "invert_y")) g_cfg.invert_y = v;
            else if (!strcmp(k, "gyro_steer")) g_cfg.gyro_steer = v;
            else if (!strcmp(k, "steer_sens")) g_cfg.steer_sens = v;
            else if (!strcmp(k, "steer_dz")) g_cfg.steer_dz = v;
            else if (!strcmp(k, "steer_invert")) g_cfg.steer_invert = v;
            else if (!strcmp(k, "steer_cam")) g_cfg.steer_cam = v;
            else if (!strcmp(k, "steer_cam_sens")) g_cfg.steer_cam_sens = v;
        }
    }
    fclose(f);
    cfg_clamp(&g_cfg);
}

static void cfg_save_locked(void) {
    FILE *f = fopen(GYRO_CFG_PATH, "w");
    if (!f) return;
    fprintf(f,
        "gyro_aim=%d\nads_only=%d\nveh_aim=%d\nyaw_mode=%d\ngyro_sens=%d\ngyro_yratio=%d\n"
        "gyro_dz=%d\ngyro_smooth=%d\ninvert_x=%d\ninvert_y=%d\ngyro_steer=%d\nsteer_sens=%d\n"
        "steer_dz=%d\nsteer_invert=%d\nsteer_cam=%d\nsteer_cam_sens=%d\n",
        g_cfg.gyro_aim, g_cfg.ads_only, g_cfg.veh_aim, g_cfg.yaw_mode, g_cfg.gyro_sens, g_cfg.gyro_yratio,
        g_cfg.gyro_dz, g_cfg.gyro_smooth, g_cfg.invert_x, g_cfg.invert_y, g_cfg.gyro_steer, g_cfg.steer_sens,
        g_cfg.steer_dz, g_cfg.steer_invert, g_cfg.steer_cam, g_cfg.steer_cam_sens);
    fclose(f);
}

static int title_of(pid_t pid, char out[16]) {
    uint8_t info[0x100];
    memset(info, 0, sizeof info);
    if (sceKernelGetAppInfo(pid, info)) return -1;
    for (size_t i = 0; i + 9 <= sizeof info; i++) {
        size_t k;
        for (k = 0; k < 9; k++) {
            uint8_t c = info[i + k];
            if (k < 4 ? (c < 'A' || c > 'Z') : (c < '0' || c > '9')) break;
        }
        if (k == 9) { memcpy(out, info + i, 9); out[9] = 0; return 0; }
    }
    return -1;
}

static pid_t find_gta(void) {
    int mib[4] = { CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0 };
    size_t sz = 0;
    if (sysctl(mib, 4, NULL, &sz, NULL, 0) || !sz) return -1;
    uint8_t *buf = malloc(sz);
    if (!buf) return -1;
    if (sysctl(mib, 4, buf, &sz, NULL, 0)) { free(buf); return -1; }
    pid_t found = -1;
    char tid[16];
    for (uint8_t *p = buf; p < buf + sz;) {
        struct kinfo_proc *ki = (struct kinfo_proc *)p;
        if (ki->ki_structsize <= 0) break;
        p += ki->ki_structsize;
        if (ki->ki_pid <= 0 || strncmp(ki->ki_comm, "eboot.bin", 9)) continue;
        if (!title_of(ki->ki_pid, tid) && !strcmp(tid, GTA6_TITLE_ID)) { found = ki->ki_pid; break; }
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

static uint64_t proc_cr3(pid_t pid) {
    intptr_t proc = kernel_get_proc(pid);
    if (!proc || !KERNEL_OFFSET_VMSPACE_VM_PMAP) return 0;
    uint64_t vms = (uint64_t)kernel_getlong(proc + KERNEL_OFFSET_PROC_P_VMSPACE);
    uint64_t d[2];
    if (!vms || kernel_copyout((intptr_t)(vms + KERNEL_OFFSET_VMSPACE_VM_PMAP + 32), d, sizeof d)) return 0;
    g_dmap = d[0] - d[1];
    return d[1];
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
        va += c; p += c; len -= c;
    }
    return 0;
}

static void put_rel32(uint8_t *code, uint64_t code_rva, size_t disp_off, uint64_t target_rva) {
    int32_t rel = (int32_t)((int64_t)target_rva - (int64_t)(code_rva + disp_off + 4));
    memcpy(code + disp_off, &rel, 4);
}

/* The caves relocated to rva: CAM lea [state] @17, mov ecx,[camtime] @99, jmp ret @180;
 * PAD call scePadReadState @7, lea rdx,[pad state] @32. */
static void build_cam_cave(uint64_t rva, uint8_t *out) {
    memcpy(out, CAM_CAVE, sizeof CAM_CAVE);
    put_rel32(out, rva, 17, GTA6_CAM_STATE_RVA);
    put_rel32(out, rva, 99, GTA6_CAMTIME_RVA);
    put_rel32(out, rva, 180, GTA6_CAM_RET_RVA);
}

static void build_pad_cave(uint64_t rva, uint8_t *out) {
    memcpy(out, PAD_CAVE, sizeof PAD_CAVE);
    put_rel32(out, rva, 7, GTA6_PAD_READ_RVA);
    put_rel32(out, rva, 32, GTA6_PAD_STATE_RVA);
}

/* The .text padding is shared with VI-Patch, ViceTuner, CheatRunner and others (issue #11:
 * ViceTuner sits on 0x8f6b400..0x8f6b62f). First slot whose bytes, plus a guard on each
 * side, are all zero or already hold this cave: the preferred ones, then any 16-byte
 * aligned gap. 0 when the padding is full. */
static uint64_t find_slot(const uint8_t *pad, size_t len, const uint64_t *pref, size_t npref,
                          void (*build)(uint64_t, uint8_t *)) {
    const uint64_t lo = GTA6_TEXT_PAD_START + GTA6_CAVE_GUARD, hi = GTA6_TEXT_PAD_END - GTA6_CAVE_GUARD - len;
    uint8_t mine[256];
    if (len > sizeof mine) return 0;
    for (size_t k = 0; k <= npref; k++) {
        uint64_t first = k < npref ? pref[k] : (lo + 15) & ~15ull;
        uint64_t last = k < npref ? pref[k] : hi;
        for (uint64_t rva = first; rva <= last; rva += 16) {
            if (rva < lo || rva > hi) continue;
            const uint8_t *g = pad + (rva - GTA6_CAVE_GUARD - GTA6_TEXT_PAD_START);
            build(rva, mine);
            if (memcmp(g + GTA6_CAVE_GUARD, mine, len) == 0) return rva;
            size_t i = 0;
            while (i < len + 2 * GTA6_CAVE_GUARD && g[i] == 0) i++;
            if (i == len + 2 * GTA6_CAVE_GUARD) return rva;
        }
    }
    return 0;
}

/* Where an e8/e9 rel32 at hook_rva lands, when that is our cave (built for that spot). */
static uint64_t hooked_cave(const uint8_t *pad, const uint8_t *hook, uint64_t hook_rva, size_t len,
                            void (*build)(uint64_t, uint8_t *)) {
    int32_t rel;
    uint8_t mine[256];
    memcpy(&rel, hook + 1, 4);
    uint64_t t = hook_rva + 5 + (uint64_t)(int64_t)rel;
    if (t < GTA6_TEXT_PAD_START || t + len > GTA6_TEXT_PAD_END || len > sizeof mine) return 0;
    build(t, mine);
    return memcmp(pad + (t - GTA6_TEXT_PAD_START), mine, len) == 0 ? t : 0;
}

static void detach_locked(void) {
    g_attached = 0; g_hook_live = 0; g_aim_active = 0; g_cam_active = 0; g_in_vehicle = 0;
    g_pid = -1; g_base = 0; g_cr3 = 0;
}

static void try_attach_locked(void) {
    pid_t pid = find_gta();
    if (pid <= 0) return;
    uint64_t base = eboot_base(pid);
    uint64_t cr3 = proc_cr3(pid);
    if (!base || !cr3) return;
    g_pid = pid; g_base = base; g_cr3 = cr3;

    static uint8_t pad[GTA6_TEXT_PAD_END - GTA6_TEXT_PAD_START];
    uint8_t cam_cur[13], pad_cur[5], cam_patch[13], pad_patch[5];
    uint8_t cam_cave[sizeof CAM_CAVE], pad_cave[sizeof PAD_CAVE];
    if (phys_rw(base + GTA6_CAM_HOOK_RVA, cam_cur, sizeof cam_cur, 0) != 0 ||
        phys_rw(base + GTA6_PAD_HOOK_RVA, pad_cur, sizeof pad_cur, 0) != 0 ||
        phys_rw(base + GTA6_TEXT_PAD_START, pad, sizeof pad, 0) != 0) {
        detach_locked();
        return;
    }

    /* Hooked already (an earlier run, or ps5-kbm-bridge-rawaim.elf for the camera): reuse that cave. */
    uint64_t cam_rva = 0, pad_rva = 0;
    if (cam_cur[0] == 0xe9 && cam_cur[5] == 0x90 && cam_cur[12] == 0x90)
        cam_rva = hooked_cave(pad, cam_cur, GTA6_CAM_HOOK_RVA, sizeof cam_cave, build_cam_cave);
    if (pad_cur[0] == 0xe8)
        pad_rva = hooked_cave(pad, pad_cur, GTA6_PAD_HOOK_RVA, sizeof pad_cave, build_pad_cave);
    int cam_patched = cam_rva != 0, pad_patched = pad_rva != 0;
    if ((!cam_patched && memcmp(cam_cur, CAM_ORIG, sizeof CAM_ORIG) != 0) ||
        (!pad_patched && memcmp(pad_cur, PAD_ORIG, sizeof PAD_ORIG) != 0)) {
        klog_printf("[gta6-gyro] Hook signature mismatch (wrong GTA6 version, or another mod hooks it)\n");
        detach_locked();
        return;
    }
    if (!cam_patched) {
        static const uint64_t pref[] = { GTA6_CAM_CAVE_RVA, 0x08f6a000ull };
        cam_rva = find_slot(pad, sizeof cam_cave, pref, 2, build_cam_cave);
    }
    if (cam_rva) {
        /* the pad cave must not land on the camera cave chosen just now */
        build_cam_cave(cam_rva, cam_cave);
        memcpy(pad + (cam_rva - GTA6_TEXT_PAD_START), cam_cave, sizeof cam_cave);
    }
    if (!pad_patched) {
        static const uint64_t pref[] = { GTA6_PAD_CAVE_RVA, 0x08f6a200ull };
        pad_rva = find_slot(pad, sizeof pad_cave, pref, 2, build_pad_cave);
    }
    if (!cam_rva || !pad_rva) {
        klog_printf("[gta6-gyro] No free cave slot left in .text padding (other mods); aborting attach\n");
        detach_locked();
        return;
    }
    build_pad_cave(pad_rva, pad_cave);
    cam_patch[0] = 0xe9; put_rel32(cam_patch, GTA6_CAM_HOOK_RVA, 1, cam_rva); memset(cam_patch + 5, 0x90, 8);
    pad_patch[0] = 0xe8; put_rel32(pad_patch, GTA6_PAD_HOOK_RVA, 1, pad_rva);

    RawAimState st;
    memset(&st, 0, sizeof st);
    st.magic = GTA6_MAGIC; st.enabled = 0; st.reset_req = 1;
    GyroPadState ps;
    memset(&ps, 0, sizeof ps);
    ps.orig_lx = 128; ps.orig_ly = 128; ps.steer_lx = 128;

    g_reset_seq = 1; g_acc_yaw = 0.0; g_acc_pitch = 0.0;

    if (phys_rw(base + cam_rva, cam_cave, sizeof cam_cave, 1) != 0 ||
        phys_rw(base + GTA6_CAM_STATE_RVA, &st, sizeof st, 1) != 0 ||
        phys_rw(base + pad_rva, pad_cave, sizeof pad_cave, 1) != 0 ||
        phys_rw(base + GTA6_PAD_STATE_RVA, &ps, sizeof ps, 1) != 0) {
        detach_locked();
        return;
    }

    if ((!cam_patched && phys_rw(base + GTA6_CAM_HOOK_RVA, cam_patch, sizeof cam_patch, 1) != 0) ||
        (!pad_patched && phys_rw(base + GTA6_PAD_HOOK_RVA, pad_patch, sizeof pad_patch, 1) != 0)) {
        phys_rw(base + GTA6_CAM_HOOK_RVA, (void *)CAM_ORIG, sizeof CAM_ORIG, 1);
        phys_rw(base + GTA6_PAD_HOOK_RVA, (void *)PAD_ORIG, sizeof PAD_ORIG, 1);
        detach_locked();
        return;
    }

    g_attached = 1; g_hook_live = 0; g_aim_active = 0; g_cam_active = 0; g_in_vehicle = 0;
    g_last_cam_hits = 0; g_last_cam_change_ns = 0;
    klog_printf("[gta6-gyro] caves: camera 0x%llx, pad 0x%llx\n",
                (unsigned long long)cam_rva, (unsigned long long)pad_rva);
    notify("GTA VI Gyro attached! Web UI on port %d", GYRO_HTTP_PORT);
}

static void unhook_locked(void) {
    if (!g_attached) return;
    uint32_t zero = 0;
    phys_rw(g_base + GTA6_CAM_STATE_RVA + 0x04, &zero, sizeof zero, 1);
    phys_rw(g_base + GTA6_PAD_STATE_RVA + 0x24, &zero, sizeof zero, 1);
    usleep(30000);
    phys_rw(g_base + GTA6_CAM_HOOK_RVA, (void *)CAM_ORIG, sizeof CAM_ORIG, 1);
    phys_rw(g_base + GTA6_PAD_HOOK_RVA, (void *)PAD_ORIG, sizeof PAD_ORIG, 1);
    detach_locked();
    notify("GTA VI Gyro: Unhooked cleanly");
}

/* ---------------------------------------------------------------- Web UI */
static const char HTML_PAGE[] =
"<!doctype html><html><head><meta charset='utf-8'><meta name='viewport' content='width=device-width,initial-scale=1'>"
"<title>GTA VI Gyro Aim & Steering</title>"
"<style>body{font-family:system-ui,sans-serif;background:#0f172a;color:#e2e8f0;max-width:680px;margin:20px auto;padding:0 14px}"
".card{background:#1e293b;border:1px solid #334155;border-radius:10px;padding:14px;margin-bottom:14px}"
"h1{font-size:1.25rem;margin:0 0 8px}h2{font-size:1rem;margin:0 0 10px;color:#93c5fd}"
".row{display:flex;justify-content:space-between;align-items:center;margin:8px 0;gap:10px}"
".grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(140px,1fr));gap:8px}"
".stat{background:#0f172a;border-radius:6px;padding:8px;font-size:.85rem}.stat b{display:block;color:#94a3b8;font-size:.75rem}"
"input[type=range]{width:180px}select,button{background:#334155;color:#f8fafc;border:1px solid #475569;border-radius:6px;padding:6px 10px;cursor:pointer}"
"button.danger{background:#991b1b;border-color:#dc2626}.badge{padding:3px 8px;border-radius:99px;font-size:.8rem;background:#334155}</style></head><body>"
"<div class='card'><div class='row'><h1>GTA VI DualSense Gyro</h1><span id='st' class='badge'>...</span></div>"
"<div class='grid' id='stats'></div></div>"
"<div class='card'><h2>Gyro Aim (1:1 Direct Camera)</h2>"
"<div class='row'><label>Enable Gyro Aim</label><input type='checkbox' id='gyro_aim'></div>"
"<div class='row'><label>ADS Only (L2 held)</label><input type='checkbox' id='ads_only'></div>"
"<div class='row'><label>Vehicle Gyro Aim</label><select id='veh_aim'><option value='0'>Off (Recommended)</option><option value='1'>R1 Drive-by Only</option><option value='2'>Same as On-Foot</option></select></div>"
"<div class='row'><label>Yaw Axis</label><select id='yaw_mode'><option value='3'>World Space (Recommended)</option><option value='0'>Yaw (Y)</option><option value='1'>Roll (Z)</option><option value='2'>Combined (Y+Z)</option></select></div>"
"<div class='row'><label>Sensitivity (<span id='v_sens'></span>)</label><input type='range' id='gyro_sens' min='1' max='50'></div>"
"<div class='row'><label>Vertical % (<span id='v_yr'></span>)</label><input type='range' id='gyro_yratio' min='25' max='200'></div>"
"<div class='row'><label>Deadzone (<span id='v_gdz'></span>)</label><input type='range' id='gyro_dz' min='0' max='50'></div>"
"<div class='row'><label>Smoothing (<span id='v_sm'></span>)</label><input type='range' id='gyro_smooth' min='0' max='50'></div>"
"<div class='row'><label>Invert X / Y</label><span><input type='checkbox' id='invert_x'> X &nbsp; <input type='checkbox' id='invert_y'> Y</span></div></div>"
"<div class='card'><h2>Gyro Steering (Vehicles)</h2>"
"<div class='row'><label>Enable Gyro Steering</label><input type='checkbox' id='gyro_steer'></div>"
"<div class='row'><label>Steering Sensitivity (<span id='v_ssens'></span>)</label><input type='range' id='steer_sens' min='25' max='300'></div>"
"<div class='row'><label>Steering Deadzone (<span id='v_sdz'></span>)</label><input type='range' id='steer_dz' min='0' max='30'></div>"
"<div class='row'><label>Invert Steering</label><input type='checkbox' id='steer_invert'></div>"
"<div class='row'><label>Rotate Camera with Steering</label><input type='checkbox' id='steer_cam'></div>"
"<div class='row'><label>Camera Rotate Strength (<span id='v_scam'></span>)</label><input type='range' id='steer_cam_sens' min='10' max='200'></div></div>"
"<div class='card row'><span>Hold <b>L1+R1+Options</b> (1.5s) or click:</span><button class='danger' id='stop'>Stop &amp; Unhook</button></div>"
"<script>const $=id=>document.getElementById(id);"
"const IDS=['gyro_aim','ads_only','veh_aim','yaw_mode','gyro_sens','gyro_yratio','gyro_dz','gyro_smooth','invert_x','invert_y','gyro_steer','steer_sens','steer_dz','steer_invert','steer_cam','steer_cam_sens'];"
"let busy=0;async function poll(){try{const r=await(await fetch('/api/state',{cache:'no-store'})).json();"
"$('st').textContent=!r.attached?'Waiting for GTA VI':r.aim_active?'Gyro Aim ACTIVE':r.hook_live?'Attached (idle)':'Attached (menu)';"
"$('st').style.color=r.aim_active?'#4ade80':r.attached?'#facc15':'';"
"$('stats').innerHTML=`<div class='stat'><b>Mode</b>${r.in_vehicle?'In Vehicle':'On Foot'}</div>"
"<div class='stat'><b>Gyro (rad/s)</b>${r.gx.toFixed(2)}, ${r.gy.toFixed(2)}, ${r.gz.toFixed(2)}</div>"
"<div class='stat'><b>Tilt (G)</b>${r.ax.toFixed(2)}, ${r.ay.toFixed(2)}, ${r.az.toFixed(2)}</div>"
"<div class='stat'><b>Steer LX</b>${r.steer_lx}</div>`;"
"if(!busy){IDS.forEach(k=>{const el=$(k);if(el.type==='checkbox')el.checked=!!r.cfg[k];else el.value=r.cfg[k];});"
"$('v_sens').textContent=(r.cfg.gyro_sens/10).toFixed(1)+'x';$('v_yr').textContent=r.cfg.gyro_yratio+'%';"
"$('v_gdz').textContent=(r.cfg.gyro_dz/100).toFixed(2);$('v_sm').textContent=r.cfg.gyro_smooth?(r.cfg.gyro_smooth/100).toFixed(2):'Off';$('v_ssens').textContent=r.cfg.steer_sens+'%';"
"$('v_sdz').textContent=(r.cfg.steer_dz/100).toFixed(2);$('v_scam').textContent=r.cfg.steer_cam_sens+'%';}}catch(e){}}"
"IDS.forEach(k=>{const el=$(k);const fn=async()=>{busy=1;const v=el.type==='checkbox'?(el.checked?1:0):el.value;"
"await fetch(`/api/set?${k}=${v}`,{cache:'no-store'});busy=0;poll();};"
"if(el.type==='range')el.oninput=fn;else el.onchange=fn;});"
"$('stop').onclick=()=>fetch('/api/stop',{cache:'no-store'});poll();setInterval(poll,400);</script></body></html>";

static int parse_qint(const char *qs, const char *key, int *out) {
    size_t kl = strlen(key);
    const char *p = qs;
    while (p && *p) {
        if (!strncmp(p, key, kl) && p[kl] == '=') {
            *out = atoi(p + kl + 1);
            return 1;
        }
        p = strchr(p, '&');
        if (p) p++;
    }
    return 0;
}

static void handle_http(int fd) {
    char req[1024];
    ssize_t n = recv(fd, req, sizeof req - 1, 0);
    if (n <= 0) { close(fd); return; }
    req[n] = 0;

    char path[256] = "/";
    sscanf(req, "GET %255s", path);
    char *qs = strchr(path, '?');
    if (qs) *qs++ = 0;

    char body[4096];
    const char *resp = body;
    size_t rlen = 0;
    const char *ctype = "application/json";
    if (!strcmp(path, "/")) {
        ctype = "text/html; charset=utf-8";
        resp = HTML_PAGE;
        rlen = sizeof(HTML_PAGE) - 1;
    } else if (!strcmp(path, "/api/state")) {
        pthread_mutex_lock(&g_lock);
        int w = snprintf(body, sizeof body,
            "{\"attached\":%d,\"hook_live\":%d,\"aim_active\":%d,\"in_vehicle\":%d,"
            "\"gx\":%.3f,\"gy\":%.3f,\"gz\":%.3f,\"ax\":%.3f,\"ay\":%.3f,\"az\":%.3f,\"steer_lx\":%u,"
            "\"cfg\":{\"gyro_aim\":%d,\"ads_only\":%d,\"veh_aim\":%d,\"yaw_mode\":%d,\"gyro_sens\":%d,\"gyro_yratio\":%d,"
            "\"gyro_dz\":%d,\"gyro_smooth\":%d,\"invert_x\":%d,\"invert_y\":%d,\"gyro_steer\":%d,\"steer_sens\":%d,\"steer_dz\":%d,\"steer_invert\":%d,"
            "\"steer_cam\":%d,\"steer_cam_sens\":%d}}",
            g_attached, g_hook_live, g_aim_active, g_in_vehicle,
            g_live_gyro[0], g_live_gyro[1], g_live_gyro[2],
            g_live_grav[0], g_live_grav[1], g_live_grav[2], (unsigned)g_live_steer_lx,
            g_cfg.gyro_aim, g_cfg.ads_only, g_cfg.veh_aim, g_cfg.yaw_mode, g_cfg.gyro_sens, g_cfg.gyro_yratio,
            g_cfg.gyro_dz, g_cfg.gyro_smooth, g_cfg.invert_x, g_cfg.invert_y, g_cfg.gyro_steer, g_cfg.steer_sens,
            g_cfg.steer_dz, g_cfg.steer_invert, g_cfg.steer_cam, g_cfg.steer_cam_sens);
        pthread_mutex_unlock(&g_lock);
        rlen = w > 0 ? (size_t)w : 0;
    } else if (!strcmp(path, "/api/set") && qs) {
        pthread_mutex_lock(&g_lock);
        parse_qint(qs, "gyro_aim", &g_cfg.gyro_aim);
        parse_qint(qs, "ads_only", &g_cfg.ads_only);
        parse_qint(qs, "veh_aim", &g_cfg.veh_aim);
        parse_qint(qs, "yaw_mode", &g_cfg.yaw_mode);
        parse_qint(qs, "gyro_sens", &g_cfg.gyro_sens);
        parse_qint(qs, "gyro_yratio", &g_cfg.gyro_yratio);
        parse_qint(qs, "gyro_dz", &g_cfg.gyro_dz);
        parse_qint(qs, "gyro_smooth", &g_cfg.gyro_smooth);
        parse_qint(qs, "invert_x", &g_cfg.invert_x);
        parse_qint(qs, "invert_y", &g_cfg.invert_y);
        parse_qint(qs, "gyro_steer", &g_cfg.gyro_steer);
        parse_qint(qs, "steer_sens", &g_cfg.steer_sens);
        parse_qint(qs, "steer_dz", &g_cfg.steer_dz);
        parse_qint(qs, "steer_invert", &g_cfg.steer_invert);
        parse_qint(qs, "steer_cam", &g_cfg.steer_cam);
        parse_qint(qs, "steer_cam_sens", &g_cfg.steer_cam_sens);
        cfg_clamp(&g_cfg);
        cfg_save_locked();
        pthread_mutex_unlock(&g_lock);
        rlen = (size_t)snprintf(body, sizeof body, "{\"ok\":true}");
    } else if (!strcmp(path, "/api/stop")) {
        g_stop = 1;
        rlen = (size_t)snprintf(body, sizeof body, "{\"ok\":true}");
    } else {
        rlen = (size_t)snprintf(body, sizeof body, "{\"ok\":false}");
    }

    char hdr[256];
    int hl = snprintf(hdr, sizeof hdr,
        "HTTP/1.1 200 OK\r\nContent-Type: %s\r\nCache-Control: no-store\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n",
        ctype, rlen);
    send(fd, hdr, (size_t)hl, 0);
    size_t sent = 0;
    while (sent < rlen) {
        ssize_t s = send(fd, resp + sent, rlen - sent, 0);
        if (s <= 0) break;
        sent += (size_t)s;
    }
    close(fd);
}

static void *http_thread(void *arg) {
    int srv = *(int *)arg;
    while (!g_stop) {
        struct sockaddr_in cli;
        socklen_t cl = sizeof cli;
        int c = accept(srv, (struct sockaddr *)&cli, &cl);
        if (c < 0) {
            if (errno == EINTR) continue;
            usleep(20000);
            continue;
        }
        handle_http(c);
    }
    return NULL;
}

int main(void) {
    cfg_load();

    int srv = socket(AF_INET, SOCK_STREAM, 0);
    if (srv >= 0) {
        int yes = 1;
        setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes);
        struct sockaddr_in addr;
        memset(&addr, 0, sizeof addr);
        addr.sin_family = AF_INET;
        addr.sin_port = htons(GYRO_HTTP_PORT);
        addr.sin_addr.s_addr = INADDR_ANY;
        if (bind(srv, (struct sockaddr *)&addr, sizeof addr) == 0 && listen(srv, 8) == 0) {
            pthread_t ht;
            if (pthread_create(&ht, NULL, http_thread, &srv) == 0) pthread_detach(ht);
        } else {
            close(srv); srv = -1;
        }
    }

    notify("GTA VI Gyro started! Web UI: http://<PS5-IP>:%d", GYRO_HTTP_PORT);

    uint64_t last_attach_ns = 0, last_poll_ns = 0, last_tick_ns = mono_ns(), stop_hold_ns = 0;
    while (!g_stop) {
        uint64_t now = mono_ns();
        double dt = (double)(now - last_tick_ns) / 1e9;
        last_tick_ns = now;
        if (dt < 0.001) dt = 0.001;
        if (dt > 0.05) dt = 0.05;

        pthread_mutex_lock(&g_lock);
        if (!g_attached) {
            if (now - last_attach_ns >= 2000000000ull) {
                last_attach_ns = now;
                try_attach_locked();
            }
            pthread_mutex_unlock(&g_lock);
            usleep(20000);
            continue;
        }

        if (now - last_poll_ns >= 100000000ull) {
            last_poll_ns = now;
            uint32_t hits = 0;
            if (phys_rw(g_base + GTA6_CAM_STATE_RVA + 0x18, &hits, sizeof hits, 0) != 0) {
                detach_locked();
                pthread_mutex_unlock(&g_lock);
                continue;
            }
            if (hits != g_last_cam_hits) {
                g_last_cam_hits = hits;
                g_last_cam_change_ns = now;
            }
            g_hook_live = (g_last_cam_change_ns != 0) && ((now - g_last_cam_change_ns) < 350000000ull);

            uint64_t dir = 0;
            if (phys_rw(g_base + GTA6_CAM_DIR_RVA, &dir, sizeof dir, 0) == 0 &&
                dir >= 0x400000ull && (dir & 7) == 0) {
                uint8_t iv = 0;
                if (phys_rw(dir + GTA6_DIR_INVEH_OFF, &iv, 1, 0) == 0)
                    g_in_vehicle = (iv != 0) ? 1 : 0;
            }
        }

        GyroPadState ps;
        if (phys_rw(g_base + GTA6_PAD_STATE_RVA, &ps, sizeof ps, 0) != 0) {
            detach_locked();
            pthread_mutex_unlock(&g_lock);
            continue;
        }

        memcpy(g_live_gyro, ps.gyro, sizeof g_live_gyro);
        memcpy(g_live_grav, ps.gravity, sizeof g_live_grav);
        for (int i = 0; i < 3; i++) {
            float a = ps.gravity[i];
            if (!(a == a) || a > 4.0f || a < -4.0f) a = g_grav_filt[i];
            g_grav_filt[i] += 0.08f * (a - g_grav_filt[i]);
            if (!(g_grav_filt[i] == g_grav_filt[i])) g_grav_filt[i] = 0.0f;
        }

        /* Hold L1 + R1 + Options for 1.5s to cleanly unhook and exit */
        if ((ps.buttons & (BTN_L1 | BTN_R1 | BTN_OPTIONS)) == (BTN_L1 | BTN_R1 | BTN_OPTIONS)) {
            if (!stop_hold_ns) stop_hold_ns = now;
            else if (now - stop_hold_ns >= 1500000000ull) { g_stop = 1; pthread_mutex_unlock(&g_lock); break; }
        } else {
            stop_hold_ns = 0;
        }

        int l1 = (ps.buttons & BTN_L1) != 0;
        int r1 = (ps.buttons & BTN_R1) != 0;
        int l2 = (ps.buttons & BTN_L2) != 0;
        int want_aim = 0;
        if (g_cfg.gyro_aim && g_hook_live && !l1) {
            if (g_in_vehicle) {
                want_aim = (g_cfg.veh_aim == 1) ? r1
                         : (g_cfg.veh_aim == 2) ? (!g_cfg.ads_only || l2) : 0;
            } else {
                want_aim = (!g_cfg.ads_only || l2);
            }
        }

        int want_steer = g_cfg.gyro_steer && g_hook_live && g_in_vehicle;
        uint32_t s_act = want_steer ? 1u : 0u;
        uint8_t s_lx = 128;
        float steer_norm = 0.0f;
        if (want_steer) {
            float tilt = ps.gravity[0];
            float sdz = (float)g_cfg.steer_dz * 0.01f;
            if (fabsf(tilt) < sdz) tilt = 0.0f;
            else tilt -= (tilt > 0.0f ? sdz : -sdz);
            float raw = (g_cfg.steer_invert ? tilt : -tilt) * ((float)g_cfg.steer_sens * 0.01f);
            if (raw < -1.0f) raw = -1.0f;
            if (raw > 1.0f) raw = 1.0f;
            steer_norm = raw;
            s_lx = (uint8_t)(128 + clampi((int)lroundf(raw * 127.0f), -127, 127));
        }
        g_live_steer_lx = s_lx;

        int stick_centered = (ps.orig_lx >= 104 && ps.orig_lx <= 152);
        int prev_aim = g_aim_active;
        int want_steer_cam = want_steer && g_cfg.steer_cam && !want_aim && stick_centered;
        int want_cam = want_aim || want_steer_cam;
        g_aim_active = want_aim;
        if (want_aim && !prev_aim) {
            memset(g_smooth_y, 0, sizeof g_smooth_y);
            memset(g_smooth_p, 0, sizeof g_smooth_p);
            g_smooth_idx = 0;
            if (g_cfg.ads_only && l2 && !g_in_vehicle)
                g_ads_settle_until_ns = now + 60000000ull;
            else
                g_ads_settle_until_ns = 0;
        } else if (!want_aim) {
            g_ads_settle_until_ns = 0;
        }

        if (want_cam != g_cam_active) {
            g_cam_active = want_cam;
            uint32_t en = want_cam ? 1u : 0u;
            if (want_cam) {
                g_reset_seq++;
                phys_rw(g_base + GTA6_CAM_STATE_RVA + 0x1c, &g_reset_seq, sizeof g_reset_seq, 1);
            }
            phys_rw(g_base + GTA6_CAM_STATE_RVA + 0x04, &en, sizeof en, 1);
        }

        if (want_aim && now >= g_ads_settle_until_ns) {
            float yaw_rate;
            if (g_cfg.yaw_mode == 3) {
                float gx = g_grav_filt[0], gy = g_grav_filt[1], gz = g_grav_filt[2];
                float gn = fast_sqrtf(gx * gx + gy * gy + gz * gz);
                yaw_rate = (gn > 0.5f)
                         ? (ps.gyro[0] * gx + ps.gyro[1] * gy + ps.gyro[2] * gz) / gn
                         : ps.gyro[1];
            } else {
                yaw_rate = (g_cfg.yaw_mode == 0) ? ps.gyro[1]
                         : (g_cfg.yaw_mode == 1) ? ps.gyro[2]
                         : (ps.gyro[1] + ps.gyro[2]);
            }
            float pitch_rate = ps.gyro[0];
            float dz = (float)g_cfg.gyro_dz * 0.01f;
            if (fabsf(yaw_rate) < dz) yaw_rate = 0.0f;
            else yaw_rate -= (yaw_rate > 0.0f ? dz : -dz);
            if (fabsf(pitch_rate) < dz) pitch_rate = 0.0f;
            else pitch_rate -= (pitch_rate > 0.0f ? dz : -dz);

            float sm = (float)g_cfg.gyro_smooth * 0.01f;
            yaw_rate   = soft_smooth(g_smooth_y, g_smooth_idx, yaw_rate, sm);
            pitch_rate = soft_smooth(g_smooth_p, g_smooth_idx, pitch_rate, sm);
            g_smooth_idx++;

            double sx = (double)g_cfg.gyro_sens * 0.1;
            double sy = sx * ((double)g_cfg.gyro_yratio * 0.01);
            g_acc_yaw   += (double)(g_cfg.invert_x ? -yaw_rate : yaw_rate) * sx * dt;
            g_acc_pitch += (double)(g_cfg.invert_y ? -pitch_rate : pitch_rate) * sy * dt;

            if (fabs(g_acc_yaw) > 1000.0 || fabs(g_acc_pitch) > 1000.0) {
                g_acc_yaw = 0.0; g_acc_pitch = 0.0;
                g_reset_seq++;
                phys_rw(g_base + GTA6_CAM_STATE_RVA + 0x1c, &g_reset_seq, sizeof g_reset_seq, 1);
            }
            float pair[2] = { (float)g_acc_yaw, (float)g_acc_pitch };
            phys_rw(g_base + GTA6_CAM_STATE_RVA + 0x08, pair, sizeof pair, 1);
        } else if (want_steer_cam && steer_norm != 0.0f) {
            g_acc_yaw += -(double)steer_norm * ((double)g_cfg.steer_cam_sens * 0.01) * 1.5 * dt;
            if (fabs(g_acc_yaw) > 1000.0) {
                g_acc_yaw = 0.0; g_acc_pitch = 0.0;
                g_reset_seq++;
                phys_rw(g_base + GTA6_CAM_STATE_RVA + 0x1c, &g_reset_seq, sizeof g_reset_seq, 1);
            }
            float pair[2] = { (float)g_acc_yaw, (float)g_acc_pitch };
            phys_rw(g_base + GTA6_CAM_STATE_RVA + 0x08, pair, sizeof pair, 1);
        }

        uint8_t steer_buf[5];
        memcpy(steer_buf, &s_act, 4);
        steer_buf[4] = s_lx;
        phys_rw(g_base + GTA6_PAD_STATE_RVA + 0x24, steer_buf, sizeof steer_buf, 1);

        pthread_mutex_unlock(&g_lock);
        usleep(4000);
    }

    pthread_mutex_lock(&g_lock);
    unhook_locked();
    pthread_mutex_unlock(&g_lock);
    if (srv >= 0) close(srv);
    return 0;
}
