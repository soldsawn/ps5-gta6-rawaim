#!/usr/bin/env python3
"""Overlay PS5 KBM Bridge v0.8 on the srbraboo Ghostcontrol v5 sources.

No GitHub writes. Patch only a local clone. Fails closed if upstream layout differs.
The upstream repository (and third-party source) remain under GPL-3.0-or-later.
"""
from pathlib import Path
import argparse
import shutil
import re
import sys

ROOT = Path(__file__).resolve().parents[1]
SRC = ROOT / "src"
FILE_NAMES = ["hid_boot.c", "hid_boot.h", "kbm_hidfix.c", "kbm_hidfix.h", "kbm_engine.c", "kbm_engine.h",
              "kbm_usbfs.c", "kbm_usbfs.h", "kbm_keys.c", "kbm_keys.h",
              "kbm_config.c", "kbm_config.h", "kbm_builtin_gen.c", "kbm_builtin_gen.h", "kbm_api.c", "kbm_api.h",
              "kbm_http.c", "kbm_http.h", "kbm_webui_gen.h",
              "kbm_bridge.c", "kbm_bridge.h", "kbm_custom.c", "kbm_profiles_io.c", "kbm_profiles_io.h", "kbm_pad.c", "kbm_pad.h", "kbm_gta6_rawaim.c", "kbm_gta6_rawaim.h"]


def replace_once(text: str, old: str, new: str, filename: str) -> str:
    n = text.count(old)
    if n != 1:
        raise ValueError(f"{filename}: expected 1 anchor, found {n}. "
                         "Upstream may have changed; no files have been modified.")
    return text.replace(old, new, 1)


def kbm_version() -> str:
    m = re.search(r'#define KBM_VERSION "([^"]+)"', (SRC / "kbm_bridge.c").read_text(encoding="utf-8"))
    if not m:
        raise ValueError("kbm_bridge.c: KBM_VERSION not found")
    return m.group(1)


def patched_ghost_main(main: str) -> str:
    if '"kbm_bridge.h"' in main:
        raise ValueError("gc_main.c already contains KBM bridge; refusing double patch")
    main = replace_once(main, 'if ((n % 600) == 0)', 'if ((n % 15000) == 0)', 'gc_main.c')
    main = replace_once(main, '#include "controller_xbox.h"',
                        '#include "controller_xbox.h"\n#include "kbm_bridge.h"',
                        'gc_main.c')
    marker = '/* ── ugen detection ───────────────────────────────────────────────────── */'
    callback = '''/* PS5-KBM-Bridge integration: one virtual DualSense, two USB HID inputs. */
static void kbm_forward(const ScePadData *pad) { inject_pad(0, pad); }
/* Turn the physical DualSense off: by its id if klog showed it, else try the ~32
 * device counters just below the newest one seen. -1 = SceShellUI unusable,
 * else the number turned off. */
int shellui_pad_disconnect_ds_range(uint32_t lo, uint32_t hi, uint64_t *last);
static int kbm_pads_off_p1(void) {
    uint64_t phys = g_kbm_phys_dev;
    if (phys) {
        int d = shellui_pad_disconnect_device(phys);
        gp_log("KBM: turn off DualSense 0x%llx ret=%d\\n", (unsigned long long)phys, d);
        g_kbm_phys_dev = 0;
        if (d == 0) return 1;
    }
    uint32_t hi = g_kbm_max_ctr + 2, lo = hi > 34 ? hi - 34 : 1;
    uint64_t last = 0;
    int n = shellui_pad_disconnect_ds_range(lo, hi, &last);
    gp_log("KBM: DualSense range-off 0x%x..0x%x: %d turned off (last 0x%llx)\\n", lo, hi, n, (unsigned long long)last);
    return n;
}
static void klog_drain(void) {
    pthread_mutex_lock(&g_klog_lock);
    g_klog_qr = g_klog_qw;
    pthread_mutex_unlock(&g_klog_lock);
}

'''
    main = replace_once(main, marker, callback + marker, 'gc_main.c')
    # F1 needs the mbus id of the physical DualSense (DEVICE_ADDED with a battery, seen
    # whenever it connects) to turn it off. Our own log lines end up in klog too: skip them.
    main = replace_once(main, 'static void parse_klog_line(const char *line) {\n    if (!strstr(line, "DEVICE_ADDED"))        return;\n    if (!strstr(line, "subType:22"))          return;\n',
                        'static volatile uint64_t g_kbm_phys_dev = 0;  /* physical DualSense (F1 turns it off) */\n'
                        'static volatile uint32_t g_kbm_max_ctr = 0;   /* newest mbus device counter seen */\n'
                        'static uint64_t parse_hex_str(const char *s);\n'
                        'static void parse_klog_line(const char *line) {\n'
                        '    if (strstr(line, "[GC]") || strstr(line, "payload.elf")) return;   /* our own echo */\n'
                        '    if (!strstr(line, "DEVICE_ADDED"))        return;\n'
                        '    if (strstr(line, "LOGIN MGR")) gp_log("klog: %.160s\\n", line);\n'
                        '    {   const char *c = strstr(line, "DeviceId:0x");\n'
                        '        if (!c) c = strstr(line, "deviceId=0x");\n'
                        '        uint32_t ctr = c ? (uint32_t)((parse_hex_str(c + 11) >> 16) & 0xffff) : 0;\n'
                        '        if (ctr > g_kbm_max_ctr && ctr < 0x8000) g_kbm_max_ctr = ctr;\n'
                        '    }\n'
                        '    if (!strstr(line, "subType:22"))          return;\n'
                        '    if (strstr(line, "capabilityBattery:") && !strstr(line, "capabilityBattery:0")) {\n'
                        '        const char *q = strstr(line, "DeviceId:0x");\n'
                        '        if (!q) q = strstr(line, "deviceId=0x");\n'
                        '        uint64_t pid = q ? parse_hex_str(q + 11) : 0;\n'
                        '        if (pid) { g_kbm_phys_dev = pid; gp_log("klog: physical DualSense 0x%llx\\n", (unsigned long long)pid); }\n'
                        '        return;\n'
                        '    }\n', 'gc_main.c')

    # Never signal arbitrary PIDs from stale /data/ghostpad/gc_main.pid.
    old_start = main.find('    /* Kill previous instance */')
    old_end = main.find('    /* Init slots */', old_start)
    if old_start >= 0:
        if old_end < 0:
            raise ValueError('gc_main.c: PID cleanup anchor changed')
        main = main[:old_start] + '    /* No stale PID kill: fully reboot before every test. */\n\n' + main[old_end:]
    # Ghostcontrol's blanket DeleteDevice(0..63) can disrupt unrelated devices.
    cleanup_start = main.find('    /* Clean up any orphaned VDA devices */')
    cleanup_end = main.find('    /* Start klog capture thread first', cleanup_start)
    if cleanup_start < 0 or cleanup_end < 0:
        raise ValueError('gc_main.c: startup cleanup anchor changed')
    main = main[:cleanup_start] + '    /* Preserve other virtual controllers. */\n\n' + main[cleanup_end:]
    a = main.find('    /* Start controller manager — handles all detection, VDA creation, USB threads */')
    b = main.find('    /* Keep-alive */', a)
    if a < 0 or b < 0 or b <= a or 'controller_manager_thread' not in main[a:b]:
        raise ValueError("gc_main.c: controller manager anchor changed")
    replacement = '''    /* KBM v@VERSION@. The DualSense is created only after the USB keyboard and mouse have
     * produced BOTH keyboard and mouse input, or an Xbox controller button press (automatically, or F8 if
     * auto-activation is off in the settings). -DKBM_DIAG_ONLY=1 never creates
     * one and exits after 5 minutes. Ghostcontrol's controller manager stays off. */
#ifndef KBM_DIAG_ONLY
#define KBM_DIAG_ONLY 0
#endif
#if KBM_DIAG_ONLY
#define KBM_TAG "GTA6 Raw Aim v@VERSION@ DIAG"
#define KBM_DIAG_TICKS 1500      /* 5 min @ 200 ms */
#else
#define KBM_TAG "GTA6 Raw Aim v@VERSION@"
#define KBM_DIAG_TICKS 0
#endif
/* Optional idle exit (web UI: General). Default 0 = never: when etaHEN
 * autostarts the bridge it stays running as a service. F12 / web UI stop anytime. */
    if (kbm_bridge_start(kbm_forward, notify) != 0) {
        gp_log("KBM: USB bridge startup failed\\n");
        return 1;
    }
#if KBM_DIAG_ONLY
    notify(kbm_tr(KBM_TAG ": mueve el mouse, manten W, F10 prueba liberar. F12 sale (5 min)",
                  KBM_TAG ": move the mouse, hold W, F10 = release test. F12 exits (5 min)"));
#else
    notify(kbm_tr(KBM_TAG ": mueve el mouse y toca una tecla para activar. F12 sale",
                  KBM_TAG ": move the mouse and press a key to start. F12 exits"));
#endif

    int vda_created = 0, ever_activated = 0;
    const char *stop_reason = "unknown";
    for (int tick = 0; ; tick++) {
        if (kbm_bridge_stop_requested()) { stop_reason = "F12 or web UI"; break; }
        if (KBM_DIAG_ONLY && tick >= KBM_DIAG_TICKS) { stop_reason = "diag 5 min done"; break; }
        uint32_t idle_lim = kbm_bridge_idle_limit_s();
        if (idle_lim && kbm_bridge_idle_seconds() >= idle_lim) {
            stop_reason = "idle limit reached (no keyboard/mouse input)";
            break;
        }
        if (!KBM_DIAG_ONLY && vda_created && kbm_bridge_is_paused()) {
            gp_log("KBM: paused; deleting virtual DualSense handle=0x%x\\n", (uint32_t)g_slots[0].handle);
            kbm_bridge_disable_injection();
            g_slots[0].vdi_ready = 0;
            usleep(50000);
            int d = scePadVirtualDeviceDeleteDevice(g_slots[0].handle);
            gp_log("KBM: delete virtual device return 0x%08x\\n", (uint32_t)d);
            g_slots[0].handle = -1;
            vda_created = 0;
            kbm_bridge_set_vda(0);
        }
        /* F1 back to keyboard/mouse: GTA keeps the pad it has until it disappears, so
         * turn the physical DualSense off first; the resume below recreates the virtual pad. */
        if (!KBM_DIAG_ONLY && kbm_bridge_resume_take()) {
            int k = kbm_pads_off_p1();
            gp_log("KBM: F1 back to keyboard/mouse: DualSense turned off: %d\\n", k);
            kbm_bridge_padoff_result(k > 0 ? 1 : k == 0 ? 0 : 2);
            if (k > 0) usleep(500000);
            kbm_bridge_set_paused(0);
        }
        if (!KBM_DIAG_ONLY && !vda_created && !kbm_bridge_is_paused() && kbm_bridge_activation_requested()) {
            gp_log("KBM: activation; creating virtual DualSense\\n");
            if (!ever_activated) {                /* a DualSense already on would keep GTA: turn it off */
                int k = kbm_pads_off_p1();
                gp_log("KBM: start: DualSense turned off: %d\\n", k);
                if (k > 0) { kbm_bridge_padoff_result(3); usleep(500000); }
            }
            klog_drain();
            int32_t h = create_vda_for_slot(0);
            if (h >= 0) {
                g_slots[0].handle = h;
                g_slots[0].vdi_ready = 1;
                kbm_bridge_enable_injection();
                kbm_bridge_set_vda(1);
                vda_created = 1;
                if (!ever_activated) {
                    ever_activated = 1;
                    notify(kbm_tr(KBM_TAG ": teclado/mouse activo. F1 = DualSense, ajustes: F11",
                                      KBM_TAG ": keyboard/mouse active. F1 = DualSense, settings: F11"));
                } else {
                    notify(kbm_tr(KBM_TAG ": DualSense virtual reconectado",
                                      KBM_TAG ": Virtual DualSense reconnected"));
                }
            } else {
                gp_log("KBM: VDA create failed\\n");
                if (ever_activated) {
                    kbm_bridge_set_paused(1);
                    notify(kbm_tr(KBM_TAG ": No se pudo reconectar — apaga tu DualSense y pulsa F1",
                                      KBM_TAG ": Reconnect failed — turn off your DualSense and press F1"));
                } else {
                    break;
                }
            }
        }
        if ((tick % 300) == 0)
            gp_log("KBM: alive tick=%d VDA=%d diag=%d idle_s=%u\\n", tick, vda_created,
                   KBM_DIAG_ONLY, kbm_bridge_idle_seconds());
        usleep(200000);
    }
    gp_log("KBM: shutting down, reason: %s\\n", stop_reason);
    kbm_bridge_shutdown();
    if (vda_created) {
        kbm_bridge_set_vda(0);
        int d = scePadVirtualDeviceDeleteDevice(g_slots[0].handle);
        gp_log("KBM: delete virtual device return 0x%08x\\n", (uint32_t)d);
        g_slots[0].handle = -1;
        g_slots[0].vdi_ready = 0;
    }
    gp_log("KBM: payload exit\\n");
    notify(kbm_tr(KBM_TAG " detenido", KBM_TAG " stopped"));
    return 0;

'''
    replacement = replacement.replace('@VERSION@', kbm_version())
    return main[:a] + replacement + main[b:]


SHELLUI_USER_HANDLES = r'''

/* PS5-KBM-Bridge: turn off a DualSense whose mbus id is unknown (it was on before
 * the payload started). Physical DualSense ids look like (counter << 16) | 0x0300 or
 * 0x0301, the counter grows with every connected device, so only the counters just
 * below the newest one seen in klog are tried: one short SceShellUI session.
 * Returns the number turned off (*last = last id), -1 if SceShellUI was unusable. */
int
shellui_pad_disconnect_ds_range(uint32_t lo, uint32_t hi, uint64_t *last)
{
    pid_t pids[16];
    if (find_pids("SceShellUI", pids, 16) == 0) return -1;
    pid_t target_pid = pids[0];
    if (sys_ptrace(PT_ATTACH, target_pid, 0, 0) != 0) {
        klog_printf("[Ghostpad] ds_off_range: PT_ATTACH failed errno=%d\n", errno);
        return -1;
    }
    waitpid(target_pid, NULL, 0);
    uint32_t libmbus_h = 0, libpad_h = 0;
    get_lib(target_pid, "libSceMbus", &libmbus_h);
    get_lib(target_pid, "libScePad", &libpad_h);
    intptr_t fn = libmbus_h ? resolve_sym(target_pid, libmbus_h, "sceMbusDisconnectDevice") : 0;
    intptr_t trap_mem = libpad_h ? kernel_dynlib_init_addr(target_pid, libpad_h) : 0;
    if (!trap_mem && libpad_h) trap_mem = kernel_dynlib_fini_addr(target_pid, libpad_h);
    int n = -1;
    if (fn && trap_mem) {
        kernel_set_vmem_protection(target_pid, trap_mem, 16, PROT_READ | PROT_WRITE | PROT_EXEC);
        uint8_t int3 = 0xCC;
        pt_io_write(target_pid, trap_mem, &int3, 1);
        n = 0;
        for (uint32_t c = hi; c >= lo && c > 0; --c) {
            for (uint64_t lowbits = 0x0300; lowbits <= 0x0301; ++lowbits) {
                uint64_t id = ((uint64_t)c << 16) | lowbits;
                int64_t r = pt_call(target_pid, fn, trap_mem, id, 0, 0, 0, 0, 0);
                if ((int32_t)r == 0) {
                    klog_printf("[Ghostpad] ds_off_range: sceMbusDisconnectDevice(0x%llx) -> 0\n", (unsigned long long)id);
                    if (last) *last = id;
                    n++;
                }
            }
        }
        klog_printf("[Ghostpad] ds_off_range: counters 0x%x..0x%x, %d DualSense turned off\n", lo, hi, n);
    } else {
        klog_printf("[Ghostpad] ds_off_range: sceMbusDisconnectDevice @ 0x%lx trap 0x%lx\n", fn, trap_mem);
    }
    sys_ptrace(PT_DETACH, target_pid, (caddr_t)1, 0);
    return n;
}
'''

def patched_shellui_pad(src: str) -> str:
    if 'shellui_pad_disconnect_ds_range' in src:
        raise ValueError("shellui_pad.c already contains the KBM helper; refusing double patch")
    for need in ('shellui_pad_force_bind(uint64_t virtualDeviceId, int32_t userId)', 'pt_call(pid_t pid', 'resolve_sym(pid_t pid'):
        if need not in src:
            raise ValueError(f"shellui_pad.c: '{need}' not found. Upstream may have changed.")
    return src + SHELLUI_USER_HANDLES


def patched_makefile(mk: str) -> str:
    mk = replace_once(mk, 'TARGET   := ghost-control-xbox-ps5.elf',
                      'TARGET   ?= ps5-kbm-bridge.elf', 'Makefile')
    mk = replace_once(mk, 'CFLAGS  += -D__PROSPERO__',
                      'CFLAGS  += $(KBM_CFLAGS) -D__PROSPERO__', 'Makefile')
    mk = replace_once(mk,
            'SRC := gc_main.c shellui_pad.c usb_helpers.c controller_nintendo.c controller_xbox.c',
            'SRC := gc_main.c shellui_pad.c usb_helpers.c controller_nintendo.c controller_xbox.c kbm_engine.c hid_boot.c kbm_hidfix.c kbm_usbfs.c kbm_keys.c kbm_config.c kbm_builtin_gen.c kbm_api.c kbm_http.c kbm_bridge.c kbm_custom.c kbm_profiles_io.c kbm_pad.c kbm_gta6_rawaim.c',
            'Makefile')
    mk = replace_once(mk, 'LDFLAGS += -lScePad -lSceUserService',
                      'LDFLAGS += -lScePad -lSceUserService -lSceSystemService', 'Makefile')
    return mk


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('ghostcontrol_dir', type=Path,
                    help='path to locally cloned srbraboo/Ghostcontrol-PS5-USB-Controller-Patcher')
    ap.add_argument('--reapply', action='store_true',
                    help='undo a previous KBM overlay (from the .kbm-backup files) and apply this version')
    args = ap.parse_args()
    payload = args.ghostcontrol_dir.resolve() / 'payload'
    if not payload.is_dir():
        ap.error(f"{payload} not found")
    gc = payload / 'gc_main.c'
    mf = payload / 'Makefile'
    sp = payload / 'shellui_pad.c'
    spb = sp.with_suffix('.c.kbm-backup')
    if args.reapply:
        gb, mb = gc.with_suffix('.c.kbm-backup'), mf.with_name('Makefile.kbm-backup')
        if not (gb.exists() and mb.exists()):
            print("ERROR: --reapply needs gc_main.c.kbm-backup and Makefile.kbm-backup", file=sys.stderr)
            return 1
        shutil.copy2(gb, gc); shutil.copy2(mb, mf); gb.unlink(); mb.unlink()
        if spb.exists():
            shutil.copy2(spb, sp); spb.unlink()
        for f in list(payload.glob('kbm_*')) + list(payload.glob('hid_boot.*')):
            f.unlink()
        for f in payload.glob('*.o'):
            f.unlink()
        print("previous KBM overlay removed")
    try:
        old_gc = gc.read_text(encoding='utf-8')
        old_mf = mf.read_text(encoding='utf-8')
        new_gc = patched_ghost_main(old_gc)
        new_mf = patched_makefile(old_mf)
        new_sp = patched_shellui_pad(sp.read_text(encoding='utf-8'))
        for name in FILE_NAMES:
            if (payload / name).exists():
                raise ValueError(f"{name}: already exists in upstream clone")
        if (gc.with_suffix('.c.kbm-backup').exists() or mf.with_name('Makefile.kbm-backup').exists() or spb.exists()):
            raise ValueError('existing KBM backups detected; refusing to overwrite')
    except (ValueError, OSError) as e:
        print(f"ERROR: {e}", file=sys.stderr)
        return 1
    # Only modify filesystem once all checks pass.
    shutil.copy2(gc, gc.with_suffix('.c.kbm-backup'))
    shutil.copy2(mf, mf.with_name('Makefile.kbm-backup'))
    shutil.copy2(sp, spb)
    for name in FILE_NAMES:
        shutil.copy2(SRC / name, payload / name)
    gc.write_text(new_gc, encoding='utf-8')
    mf.write_text(new_mf, encoding='utf-8')
    sp.write_text(new_sp, encoding='utf-8')
    print(f"KBM overlay applied to: {payload}")
    print("Build in WSL/Linux with: make -C payload clean all PS5_PAYLOAD_SDK=/opt/ps5-payload-sdk")
    return 0


if __name__ == '__main__':
    sys.exit(main())
