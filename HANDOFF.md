# Technical Handoff — GTA VI (`PPSA38500 v01.002.001`) Direct 1:1 Raw Mouse Aim

**Author:** `soldsawn`  
**GitHub Repository:** https://github.com/soldsawn/ps5-gta6-rawaim  
**Latest Release:** https://github.com/soldsawn/ps5-gta6-rawaim/releases/latest  
**Target Title / Version:** Grand Theft Auto VI (`PPSA38500`, `v01.002.001`)  
**`VI-Patch` Compatibility:** Fully disjoint from **all** `VI-Patch` options (`src/caves.map`) and `LPZ-Framegen v1.3.2+` (`.eh_frame`).

---

## 1. Unpacked `eboot.elf` Binary Layout

Unpacked from decrypted fSELF `eboot.bin` using `tools/unpack_fself.py` into `<repo>/work/eboot.elf` (gitignored).

| Segment / Region | Virtual Address (`RVA`) | File Offset | Notes |
| --- | --- | --- | --- |
| `.text` (`PT_LOAD`) | `0x0000000` .. `0x8f692dc` | `0x4000` | Section headers stripped; disassemble slices with `objdump -D -b binary -m i386:x86-64 -M intel --adjust-vma=<va>` |
| `.rodata` | `0x8f6c000` | `0x8f70000` | Math constants (`PI`, `2*PI`, `-PI`, etc.) |
| `.data.rel.ro` | `0x9ecc000` .. `0xa3f0000` | — | Vtables are zero in file; populated at runtime via `R_X86_64_RELATIVE` in `RELA` |
| `.data` / `.bss` | `0xa3f0000` .. `0xe7c54e8` | — | Globals & free `.bss` (`0xe7c0000..0xe7c5480`) |

* **Stripped Metadata:** C++ RTTI and RAGE camera/input strings (`camThirdPerson*`, `INPUT_LOOK_*`) are stripped from `eboot.elf`.

---

## 2. Verified RVAs (`PPSA38500 v01.002.001`)

### Camera & Look-Around System
| Symbol / Role | RVA | Verified Behavior & Notes |
| --- | --- | --- |
| `g_camGameplayDirector` | `0x0adb8a30` | `*(uint64_t*)(base + 0xadb8a30)`; `active_cam = *(dir + 0x230)` (`vt = 0xa2df1d8`), unified across hipfire, weapon ADS, and vehicles |
| `camFrame` Builder (`vt+0x108`) | `0x04b9a9a0` | Builds `camFrame` matrix at `[cam+0x20..0x58]` from `[cam+0x3c60]` (pos), `[cam+0x5960]` (lookVec), `[cam+0x42f0]` (up) |
| Component Tick (`vt+0x110`) | `0x04b9acd0` | Iterates component arrays `+0x1a4`, `+0x1b4`, `+0x1c4` (all 25 components live inline inside the ~30 KB `active_cam` struct) |
| `COMP 1a4[5]` Orbit Update | `0x04bd35b0` | `vt = 0x9fb3c80`; performs orbit orientation update, `[-pi, +pi]` heading wrap, and pitch clamping |
| Orbit Add Site (previous hook) | `0x04bd4867` | 13B `c4 c1 78 10 47 fc c4 c1 78 58 5c 24 fc`; superseded by upstream `0x4b97483` |
| **`camLookAroundHelper::Update`** | `0x04b96dc0` | Called by 3rd-person/vehicle/ADS (`0x4bd3e8b`) AND 1st-person (`0x470dc3c`) |
| **Active Hook Site** | **`0x04b97483`** | 13B: `c5 f8 10 43 30 c5 f8 59 03 c5 f8 11 03` (`vmovups xmm0, [rbx+0x30]; vmulps xmm0, xmm0, [rbx]; vmovups [rbx], xmm0`) |
| Hook Return Target | `0x04b97490` | Reads `[rbx+0x3c0] > eps` to set `m_LastLookAroundInputTime` (`[rbx+0x90]`) & `m_IsLookAroundInputActive` (`[rbx+0x94]`) |
| `camLookAroundHelper` Epilogue | `0x04b97525` | End of `0x4b96dc0` (skips clearing `[rbx+0x94]`) |
| Look-Around Reader | `0x04b93806` | Copies `camLookAroundHelper` `+0xaf4` / `+0xe20` into `camGameplayDirector` `+0x274` / `+0x270` |
| Soft pitch limit (not the re-centre) | `0x04bd4bf4` | Calls `0x470e4a0` -> `0x113b0d0`: one spring on the pitch only. Earlier "separate vehicle auto-align" suspect, ruled out |
| **`camFollowAutoCenter::Update(this, cut)`** | **`0x01140f30`** | Turns the follow camera behind the vehicle. `this = cam+0x19e0`; called at `0x4bd465b` and `0x4b98963`. `+0xd8`/`+0xe0` = ptr to current heading / pitch, `+0xe8` = ptr to output, springs `+0x48 +0x64 +0x80 +0x9c +0xb8` (0x1c bytes each), `+0x17c` = block weight (1 = no centring), `+0x180` = release ramp start (`g_gameTimeMs`), `+0x38` = `camLookAroundHelper` |
| **Control table** | **`0x0d7b30ec`** | u32 count (699), then ptr (`0x0d7b30f0`) to 0x160-byte records: `+0x28` = source key (`0x3012`/`0x3013` = right stick X/Y, `0x3010` = left stick X), `+0x128` = joaat name hash, `+0x130` bit 0 = bound in the current input context, `+0x158` bit 1 = enabled. Layout read live on `01.002.001` |
| **Follow-cam hold hook** | **`0x01140f8a`** | 11B `8b 4b 0c 85 c9 0f 84 bd 07 00 00`; returns to `0x1140f95`, or to the native no-centring exit `0x1141752` while held |

### Timers, Math & Input (`CPad` / `scePad`)
| Symbol / Role | RVA | Notes |
| --- | --- | --- |
| `g_camTimeMs` (`uint32_t`) | `0x0e799610` | Frame timestamp used by `camLookAroundHelper` (same value across blended cameras in 1 frame) |
| `dt` (`float`) | `0x0e79961c` | Frame timestep (used by `COMP 1b4[1]` `0x4bd2610`) |
| `g_gameTimeMs` (`uint32_t`) | `0x0e768850` | Game ms timer written to `[cam+0x1ca0]` |
| `PI` / `-PI` / `2*PI` | `0x09c7d760` / `0x09c79e28` / `0x09c7c9a0` | Used in orbit angle wrapping |
| `scePadReadState` PLT / GOT | `0x08f67390` / `0x0a3ea780` | Called at `0x06f52802` and `0x084123fd` (`CPad::Update`) |
| `CPad` Array / Active Ptrs | `0x0e064d68` / `0x0e064d48` | Base globals for controller input state |
| `g_camGameplayDirector+0x0c1c` | `0x00000c1c` | `uint8_t` in-vehicle flag (`0` = on foot, `1` = in vehicle; `dir+0x0298` = `CVehicle*`) |
| `ioKeyboardMouse` Staging / Keys | `0x0e063308` / `0x0e063108` | Engine-level `VK_*` buffer (`0x0e063540`, `slot[0]` in `g_Devices`); unused by PS5 `.meta` control maps |
| `InputStateTable` (SwissTable) | `0x0d7b3390` | Live table contains 30 DualSense-only entries (`0x3000..0x3013`, `0x4000..0x4009`) |
| `PROMPT_SRC1` / `PROMPT_SRC2` | `0x0d7b6674` / `0x0d7b6678` | Active prompt source (`0x00300f01` / `0x00301301`, `dev_idx=1`); PS5 UI has no PC icon atlas |

### Free Memory Used (Zero Conflicts)
* **Slot choice (v1.2.3+):** caves are relocated at attach (`build_cave()` / `build_cam_cave()` / `build_pad_cave()` rewrite their rel32 fields). The preferred slots below are used when they and 16 guard bytes on each side are all zero; otherwise `0x08f6a000` / `0x08f6a200` (v1.2.1), then the first free 16-byte aligned gap in `0x08f692e0..0x08f6c000`. A hook already pointing at our cave (earlier run, or the other payload) is followed and reused. Reason: `ViceTuner` uses `0x08f6b400..0x08f6b62f` (issue #11).
* **Camera Code Cave:** `0x08f6b400 .. 0x08f6b4b8` (inside the verified-free `.text` gap `0x08f6b3b1..0x08f6b700`; 184 bytes used). Completely disjoint from **all** `VI-Patch` options (`src/caves.map`) and `LPZ-Framegen v1.3.2+` (`.eh_frame`).
* **Follow-cam Hold Cave:** `0x08f6b640 .. 0x08f6b6e3` (163 bytes, free with every `VI-Patch` option and `ViceTuner`), relocatable like the others. Optional: if the hook site or a slot is not available, Raw Aim still attaches and the log says `Follow-cam hold off`.
* **Pad Code Cave (`gyro`):** `0x08f6b500 .. 0x08f6b577` (119 bytes, inside the same `0x08f6b3b1..0x08f6b700` gap).
* **Shared `.bss` State:**
  * `0x0e7c2100` (`RawAimState`, 48 bytes) & `0x0e7c2130` (`GyroPadState`, 44 bytes) — both inside the verified 0-xref `.bss` gap `0x0e7c20a8..0x0e7c217b`.

### Verified `ScePadData` & `CPad::Update` (`0x084123fd`) Findings
* GTA VI reads `ScePadData` via `call 0x08f67390` (`scePadReadState@plt`) at `0x084123fd` (`e8 8e 4f b5 00`) with DualSense motion sensors already active:
  * `+0x00`: `buttons` (`uint32_t`), `+0x04`: `leftStick.x/y`, `+0x08`: `l2/r2`, `+0x4c`: `connected` (`uint8_t`)
  * `+0x0c`: `quat` (`float[4]`, unit quaternion)
  * `+0x1c`: `gravity / accel` (`float[3]`, ~1.0 G vector; `gravity[0]` = left/right tilt for steering)
  * `+0x28`: `gyro / angularVelocity` (`float[3]`, rad/s: `[0]` pitch, `[1]` yaw, `[2]` roll)
* **Pad Hook Cave (`0x08f6b500`, 119 bytes):** Preserves 16-byte stack alignment (`push rsi; push rdi; sub rsp, 8; call 0x8f67390; add rsp, 8; pop rdi; pop rsi`), uses integer-only registers (`rcx`/`rdx`, no XMM/YMM), snapshots `GyroPadState` to `0x0e7c2130`, and overrides `ScePadData.leftStick.x` when `steer_active != 0` and the physical left stick is centered (`104..152`).

---

## 3. Hook Architecture, `RawAimState` & Cave Assembly

### `RawAimState` (`0x0e7c2100`)
```c
typedef struct {
    uint32_t magic;        /* +0x00: 0x52415736 ('RAW6') */
    uint32_t enabled;      /* +0x04: 0 = sync only, 1 = active, 2 = active + hold look-around */
    float    total_yaw;    /* +0x08: producer cumulative rad */
    float    total_pitch;  /* +0x0c: producer cumulative rad */
    float    last_yaw;     /* +0x10: consumer last applied */
    float    last_pitch;   /* +0x14: consumer last applied */
    uint32_t frame_hits;   /* +0x18: consumer increments every call */
    uint32_t reset_req;    /* +0x1c: producer increments to resync without delta */
    uint32_t last_reset;   /* +0x20: consumer ack */
    uint32_t last_time;    /* +0x24: g_camTimeMs of last delta sample */
    float    frame_dyaw;   /* +0x28: cached frame delta yaw (shared across blend cams) */
    float    frame_dpitch; /* +0x2c: cached frame delta pitch (shared across blend cams) */
} RawAimState;
```

### Register Contract at `0x04b97483 -> 0x04b97490`
* `rbx` points to the `camLookAroundHelper` instance:
  * `[rbx + 0x00]` (`float`): frame heading delta in radians (`+` left, `-` right).
  * `[rbx + 0x04]` (`float`): frame pitch delta in radians (`+` up, `-` down).
  * `[rbx + 0x3c0]` (`float`): stick magnitude (`1.0f` when mouse moved so `[rbx+0x90]` & `[rbx+0x94]` update natively).
* Multi-camera blend handling: during hipfire ↔ ADS (~0.5 s), both cameras update in the same frame (`g_camTimeMs`). Caching `frame_dyaw`/`frame_dpitch` keyed by `last_time == g_camTimeMs` ensures every camera updated in that frame receives the exact same delta.

### Cave Assembly (`0x08f6b400`, 184 bytes)
```asm
.intel_syntax noprefix
.global _start
.text
_start:
    vmovups xmm0, XMMWORD PTR [rbx + 0x30]
    vmulps  xmm0, xmm0, XMMWORD PTR [rbx]
    vmovups XMMWORD PTR [rbx], xmm0

    push rax
    lea rax, [rip + g_rawaim_state]
    inc dword ptr [rax + 0x18]

    cmp dword ptr [rax + 0x00], 0x52415736
    jne .Ldone

    cmp dword ptr [rax + 0x04], 0
    je .Lsync_only

    push rcx
    mov ecx, dword ptr [rax + 0x1c]
    cmp ecx, dword ptr [rax + 0x20]
    je .Lcheck_frame
    mov dword ptr [rax + 0x20], ecx
    vmovq xmm0, qword ptr [rax + 0x08]
    vmovq qword ptr [rax + 0x10], xmm0
    vxorps xmm0, xmm0, xmm0
    vmovq qword ptr [rax + 0x28], xmm0
    pop rcx
    jmp .Ldone

.Lsync_only:
    vmovq xmm0, qword ptr [rax + 0x08]
    vmovq qword ptr [rax + 0x10], xmm0
    vxorps xmm0, xmm0, xmm0
    vmovq qword ptr [rax + 0x28], xmm0
    jmp .Ldone

.Lcheck_frame:
    mov ecx, dword ptr [rip + g_camtime_ms]
    cmp ecx, dword ptr [rax + 0x24]
    je .Lreuse_frame
    mov dword ptr [rax + 0x24], ecx
    vmovq xmm0, qword ptr [rax + 0x08]
    vmovq xmm1, qword ptr [rax + 0x10]
    vsubps xmm2, xmm0, xmm1
    vmovq qword ptr [rax + 0x10], xmm0
    vmovq qword ptr [rax + 0x28], xmm2
    jmp .Lapply

.Lreuse_frame:
    vmovq xmm2, qword ptr [rax + 0x28]

.Lapply:
    vmovups xmm0, XMMWORD PTR [rbx]
    vaddps  xmm0, xmm0, xmm2
    vmovups XMMWORD PTR [rbx], xmm0
    cmp     dword ptr [rax + 0x04], 2
    je      .Lset_active
    vptest  xmm2, xmm2
    jz      .Lpop_rcx_done
.Lset_active:
    mov     dword ptr [rbx + 0x3c0], 0x3f800000

.Lpop_rcx_done:
    pop rcx
.Ldone:
    pop rax
    jmp g_hook_ret
```
Assemble & verify in WSL:
```bash
as cave.s -o cave.o && ld -Ttext=0x8f6b400 --oformat=binary \
  --defsym g_rawaim_state=0xe7c2100 --defsym g_camtime_ms=0xe799610 \
  --defsym g_hook_ret=0x4b97490 cave.o -o cave.bin
objdump -D -b binary -m i386:x86-64 -M intel --adjust-vma=0x8f6b400 cave.bin
```

---

## 4. `PS5-KBM-Bridge` Integration & Build Workflow

* **`PS5-KBM-Bridge/src/kbm_gta6_rawaim.c` / `.h`:**
  * Kernel/physical R/W via `proc_cr3` + direct-map `phys_rw` (`<ps5/kernel.h>`).
  * `gta6_rawaim_poll()`: attaches to `PPSA38500`, monitors `frame_hits` (`+0x18`) every 150 ms (`hook_live` detects active gameplay vs pause/menus), and reads `g_camGameplayDirector+0x0c1c` (`in_vehicle`).
  * `gta6_rawaim_auto_state()`: exposes `{in_vehicle, in_menu}` to `inject_thread`, which automatically switches `KbmEngine` between On-Foot, Vehicle (preserving `B` bike/air selection), and Menu/Map (`WASD` = Left Stick) while gating manual `F` mode-toggle (`KbmEngine.auto_layer`) to prevent desyncs.
  * `gta6_rawaim_update_active()`: enables raw aim iff attached, `hook_live`, `!pointer_mode`, `!mouse_dpad`, `!calib_active`, and `!l1_held` (`Tab` weapon wheel).
  * `gta6_rawaim_feed()`: runs on USB mouse HID reports (`on_report` in `kbm_bridge.c`) and writes `{total_yaw, total_pitch}` in one 8-byte `phys_rw`.
  * `inject_thread`: forces `pad.rightStick.x = 128; pad.rightStick.y = 128;` while raw aim is active.
  * `gta6_rawaim_shutdown()`: disables raw aim and restores the original 13 bytes at `0x4b97483` on `F12` exit.
* **Web UI (`PS5-KBM-Bridge/web/index.html`):** Branded `PS5 GTA VI Raw Aim · by soldsawn`, live `Raw Aim: Active (1:1) / Attached (paused/menu) / Waiting for GTA VI` badge & stat row, slider bypass + Auto-Layer note on the `gta6` profile, and a dynamic **PS5 Icon → Keyboard Reference** card updated for the active mode/bindings.

### Build Command (WSL Ubuntu-24.04)
Toolchain: `/opt/ps5-payload-sdk` (v0.50), `clang-21`, `lld-21`, `gcc`, `make`, `python3`, `git`, `unzip`.
```bash
cd PS5-KBM-Bridge
PS5_PAYLOAD_SDK=/opt/ps5-payload-sdk KBM_SKIP_LAUNCHER=1 bash build_wsl.sh
cp out/etaHEN/payloads/ps5-kbm-bridge.elf ../ps5-kbm-bridge-rawaim.elf
```
*(Runs all host tests `test_kbm`, `test_usbfs`, `test_http.py`, `test_patch.py`, clones/overlays `Ghostcontrol`, and builds `ps5-kbm-bridge.elf`.)*

### Known Pitfalls (Do Not Repeat)
1. **Line endings:** Keep Unix LF on `build_wsl.sh` (`sed -i 's/\r$//' build_wsl.sh`).
2. **Dead leads:** `0x4c1a370` & `0x4c1f610` are inactive cameras (`hit=0`); `CPad+0x1d4/1d8` are calibration bounds, not live sticks.
3. **SDK extraction:** Extract `ps5-payload-sdk.zip` with `unzip` (never Python `zipfile`) to preserve symlinks.
4. **`.bss` & Stack Alignment:** `0x0e7c2200` overlaps an active GTA VI `.bss` struct (verified via RIP-relative scan: `0x0e7c20a8..0x0e7c217b` is the safe 0-xref gap). Any cave calling `scePadReadState` (`0x8f67390`) must keep `rsp % 16 == 0` at `call` (e.g., `push rsi; push rdi; sub rsp, 8`).

---

## 5. Roadmap / TODO

### Released in `v1.2.4`
* **Issue #9:** second hook at `0x01140f8a` pauses `camFollowAutoCenter::Update` while `RawAimState.enabled == 2` (vehicle hold). Confirmed in a car on PS5.
* **Issue #8:** lockpick detection from the control table (`0x0d7b30ec`). Slim jim and hotwire confirmed on PS5.
* **Stick Mode:** the right stick holds its position in lockpicks instead of returning to the centre (`KbmEngine.rs_hold`).
* `probe/probe_memread.c`: read-only memory reader over TCP (port 9099) for looking at live game data from a PC.
* The gyro payload is unchanged; the follow-camera hook is only in the KBM bridge.

### Released in `v1.2.3`
* **Fix Issue #11 (`ViceTuner` coexistence — `kbm_gta6_rawaim.c`, `ps5_gta6_gyro.c`):**
  * `ViceTuner` places its eboot hooks at `0x08f6b400..0x08f6b62f`, the slot `v1.2.2` moved to, so `cave_slot_ok()` refused every attach (`Cave slot ... occupied by another patch`): no Raw Aim, no auto-layer.
  * Caves are now relocated at attach: `build_cave()` / `build_cam_cave()` / `build_pad_cave()` rewrite the rel32 fields (camera: state `@17`, camtime `@99`, ret `@180`; pad: `scePadReadState` call `@7`, state `@32`). Slot order: `0x08f6b400` / `0x08f6b500`, then `0x08f6a000` / `0x08f6a200`, then the first 16-byte aligned gap in `0x08f692e0..0x08f6c000` that is all zero with 16 guard bytes on each side. A hook already jumping to our cave is followed and reused, so the KBM and gyro payloads share one camera cave. Host-tested against every `VI-Patch` `caves.map` row + `ViceTuner`.
* **Fix Issue #10 (radio / vehicle wheel — `kbm_bridge.c`):**
  * Holding d-pad left (`LEFT`) now pauses Raw Aim like `L1` (weapon wheel), so the mouse moves the right stick and can pick in the radio / vehicle wheel.

### Pre-release `v1.2.5-test` (`79f3cec`, 2026-12-30)
* **GTA VI `v01.003.001` support (ported from PR #12 by `yota79`, PR closed):**
  * Added `GameBuild` / `BUILDS[]` version table (`01.002.001` and `01.003.001`), `SIG_1003` verification at `0x01a8ee48` (`dir+0xc1c`), `FC_ORIG_1003` (`mov eax,[rbx+0xc]; test eax,eax; je 0x97592c`), and `cam_hold = 0` (`CAVE_HOLD_CMP + 3 = 0x7f` so the camera cave ignores `enabled == 2` on `01.003.001` while `FC_CAVE` still handles it).
  * Intentionally excluded `yota79`'s personal `F6 -> F1` remap, fork version bumps (`0.15.3` / `1.2.7`), and `build_wsl.sh` rename.
  * Safer `inveh` read (`inveh <= 1` check with `0xff` sentinel).
  * **Note:** `01.003.001` `.bss` `state = 0x0dba3a00` is from PR #12 and unverified against a local `01.003.001` eboot; confirm stability via `v1.2.5-test` feedback.
* **`PPSA01547` (EU) title check (Issue #14):**
  * Added `gta6_is_title()` in `kbm_gta6_rawaim.h` matching `PPSA38500` and `PPSA01547` (used in both `kbm_gta6_rawaim.c` and `kbm_bridge.c`); attach/mismatch logs now include `title=` and `ver=`. All writes remain gated by `ORIG_BYTES` + `SIG_1003`.
  * `ps5-gta6-gyro.elf` is **not** updated yet and remains `PPSA38500 v01.002.001` only.
* **Issues & Permissions (2026-12-30):**
  * **#13 (PengVIn catalog):** Written permission granted under `GPL-3.0-or-later` (matches existing SPDX headers and `PS5-KBM-Bridge/LICENSE`; root `LICENSE` file still absent).
  * **#11 (`yota79`) / #14 (`GLO123FF`) / #15 (`GreenRathalos`) / #16 (`nicholson-svg`):** Asked to test `v1.2.5-test` and upload `PS5/data/ghostpad/gc_status.log` (Issue #11's `2026-12-20` `003.001` log confirmed `Hook signature mismatch at 0x4f97483`).
  * **#7 (wheelchair):** Parked here; handled in the next test build (see Unreleased).
* **Asset:** `ps5-kbm-bridge-rawaim.elf` (`1,485,224 B`, SHA-256 `82a438d3c527dad44a18b59c70a35f538e2373fad9fcf106eac314d5cfcad1e8`).

### Unreleased (next test build, on top of `v1.2.5-test`) — ported from upstream `coru182/PS5-Control-Hub` v0.16–v0.28
* **`kbm_hidfix.c/.h` (upstream v0.21.1 #4/#5):** Razer HyperSpeed `1532:00b9` 16-bit X/Y mice (known list + auto-detect after 24 reports, back to boot on any boot X/Y move), int8 clamp with carry (max 508) so fast flicks aren't lost; keyboard reports `< 8` bytes, or `> 8` bytes on a device that also has a mouse, are dropped (`on_report` returns 0 before `g_lock`). Converted bytes feed both `kbm_mouse()` and `gta6_rawaim_feed()`; raw bytes still logged in `mouse sample #N`.
* **Issue #7 wheelchair + vehicle class learning:** `KbmEngine.in_vehicle`; with `auto_layer`, `B` only cycles in a vehicle (`car → bike → air → foot`). `GameBuild` gained `dir_vehicle` / `relro_lo` / `relro_hi` (`01.002.001`: `0x298`, `0x09ecc000..0x0a3f0000`; `01.003.001`: `0x298`, `0x09e28000..0x0a34c000`, added in the yota79 fork, not tested on console). The vtable RVA of the current vehicle is remembered per build in `/data/ps5-kbm/gta6_vehicles.txt` (`<build> <vt> <foot|bike|air>`, old 2-column lines read as `01.002.001`; choosing `car` deletes the entry). `inject_thread` tracks `saved_veh_layer = -1` + `prev_vclass` so a chosen layer survives pause/map/stick mode and a late `CVehicle*` or vehicle swap still applies it. `g_engine.in_vehicle = in_veh && !force_foot` (no learning from `B` in menus). Learning runs outside `g_lock`; saving in the watcher loop, watcher exit and shutdown.
* **Safety (`kbm_gta6_rawaim.c`):** `proc_cr3(pid, &dmap)` no longer overwrites `g_dmap` and checks `d[1]` alignment; `alive_locked()` = same pid + same cr3; `g_state_pa` cached (whole `RawAimState` in one page, re-checked every 150 ms poll) and `state_rw()` used for all state access (hot path = one kernel copy). Leaving the game now detaches if GTA VI closed (before, `!is_gta6_title` kept a stale `g_cr3`). Shutdown race fixed: `kbm_bridge_shutdown()` sets `g_stop_requested` first, `g_shutting_down` blocks re-attach, and `alive_locked()` is checked before `enabled = 0` and again after the 25 ms settle before restoring `ORIG_BYTES` / `fc_orig`.
* **Host tests:** `test_kbm` now compiles `kbm_hidfix.c` + `kbm_gta6_rawaim.c` with `-DKBM_HOST_TEST` (PS5 includes/kernel code compiled out, only the learned table is live): HID16/carry/macro filter, auto-layer `B` cycle, learned table load/save/legacy/invalid lines.
* **SDK / FW 14.00–14.42:** WSL `/opt/ps5-payload-sdk` `crt1.o` rebuilt from `ps5-payload-dev/sdk` master `ca939c8` (2026-12-27, has 14.40/14.42); old SDK kept at `/opt/ps5-payload-sdk.v050.bak`. `build_wsl.sh` warns when `crt1.o` lacks 14.42 and strips CR from `KBM_VERSION`. `.github/workflows/release.yml` and `launcher/tools/setup-native-dependencies.sh` still pin SDK `v0.42` (unused by our local build). **Not tested on a 14.xx console.**
* **Build (2026-12-30):** `ps5-kbm-bridge-rawaim.elf` `1,518,416 B` SHA-256 `0de28245190672abf30b7ec4f36c296e1b5fe8faf0cf14158f127fafd6fa9e99`; `ps5-gta6-gyro.elf` (rebuilt only, source unchanged) `130,424 B` SHA-256 `37745e51a47e1cbab697977c4bb697d3b4d70668a16fd15f7c418e99bc940999`.
* **Pitfall:** `core.autocrlf=true` checks `build_wsl.sh` out with CRLF; convert to LF in WSL with Python (`bytes.replace(b'\r\n', b'\n')`). Do not use `tr -d "\015"` through PowerShell → `wsl bash -c`: the quoting turned it into deleting the digits `0`, `1`, `5`.
* **Not live-tested yet:** everything above. Needs: Razer/other gaming mouse, wheelchair mission (press `B` until on-foot keys, leave/re-enter), pause menu inside a vehicle, `F12` exit with GTA VI open and after closing it.

### Released in `v1.2.2`
* **PR #5 (Fixes Issue #3 — `F7` Stick Mode Arrow Keys):**
  * In `F7` Stick Mode (`e->arrows_rs`), arrow keys hold the Right Stick at full tilt (`127` cardinal, `90` diagonal) while pressed, overriding the mouse only while held and skipping their normal D-pad binding for lockpicking/hotwiring minigames; mouse aiming in Stick Mode is unchanged.
* **PR #6 (`F6` Automatic DualSense Switching):**
  * `F6` resume and payload startup automatically disconnect a physical DualSense via `sceMbusDisconnectDevice` inside `SceShellUI` (`shellui_pad_disconnect_ds_range` + klog `DEVICE_ADDED` battery ID capture), then recreate the virtual DualSense so manual 10s PS-button power-off is no longer required; ignores `F6` until the virtual DualSense has been created (`g_vda_ever`).
* **`ps5-gta6-gyro.elf` Aim Feel Upgrade (`gyro/ps5_gta6_gyro.c`):**
  * Added **World-Space** gravity-projected yaw (`yaw_mode = 3`, new default), 4-sample **Soft Tiered Smoothing** (`gyro_smooth`, default `0.15 rad/s`), and a `60 ms` `L2` ADS settle guard.
* **Full `VI-Patch` & `LPZ-Framegen v1.3.2+` Compatibility (`kbm_gta6_rawaim.c`, `ps5_gta6_gyro.c`):**
  * Relocated camera cave to `0x08f6b400` (184B) and gyro pad cave to `0x08f6b500` (119B) inside the verified-free `.text` gap `0x08f6b3b1..0x08f6b700`, and added `cave_slot_ok()` so attach aborts cleanly instead of overwriting any occupied cave.

### Released in `v1.2.1`
* **Fix Issue #2 (`F6` Pause / DualSense Switching — `kbm_bridge.c/.h`, `apply_to_ghostcontrol.py`, `test_patch.py`):**
  * `F6` Pause now disables injection and deletes the virtual DualSense (`scePadVirtualDeviceDeleteDevice`) so pressing the PS button on a physical DualSense makes it the primary controller in-game; turning off the physical DualSense and pressing `F6` again drains stale klog events and recreates/rebinds the virtual DualSense cleanly.
* **GTA V PC-Style Vehicle Follow-Cam Hold (`kbm_gta6_rawaim.c`, 184-byte cave at `0x08f6a000`):**
  * In vehicles (`g_in_vehicle == 1`), `gta6_rawaim_update_active()` sets `RawAimState.enabled = 2` for `2.5s` (`GTA6_VEH_HOLD_NS`) after mouse movement (`g_last_mouse_ns`), keeping `[rbx+0x3c0] = 1.0f` so GTA VI's native follow-cam auto-align components (`+0xaf4` / `[comp+0x348]`) defer auto-centering while looking around and gently resume afterward.
* **Gyro Vehicle Options (`gyro/ps5_gta6_gyro.c`):**
  * Added **Vehicle Gyro Aim** (`veh_aim`: `0` = Off [default], `1` = `R1` Drive-by Only, `2` = Same as On-Foot) so `L2` brake/reverse does not trigger gyro aim.
  * Added optional **Rotate Camera with Steering** (`steer_cam`, `steer_cam_sens` `10%..200%`) when steering by tilt with centered left stick.

### Released in `v1.2.0`
* **DualSense Direct 1:1 Gyro Aim & Vehicle Gyro Steering (`gyro/ps5_gta6_gyro.c`, `gyro/Makefile`):**
  * Standalone `ps5-gta6-gyro.elf` hooking `0x084123fd -> 0x08f6a200` (`GyroPadState` at `0x0e7c2130`) + `0x04b97483 -> 0x08f6a000` (`RawAimState` at `0x0e7c2100`).
  * Injects DualSense angular velocity directly into `camLookAroundHelper::Update` (Always-On or `L2` ADS-only), with configurable Vehicle Gyro Aim (`Off` by default so `L2` reverse doesn't trigger gyro, `R1 Drive-by Only`, or `Same as On-Foot`), and steers vehicles via `leftStick.x` tilt when `g_camGameplayDirector+0x0c1c == 1` with optional **Rotate Camera with Steering**.
  * Live Web UI on port `8098` (`/api/state`, `/api/set`, `/api/stop`) with `/data/ps5-gta6-gyro.ini` persistence and `L1 + R1 + Options` (1.5s) clean unhook.
* **KBM Usability Fixes (`gta6.json`, `kbm_bridge.c`, `kbm_keys.c/.h`, `web/index.html`):**
  * Added **`Focus Mode (L3+R3)`** action bound to **`V`** (`layer: "both"`), keeping `Touchpad` (`M`) free for the Map.
  * Added **`F6` Pause / Resume Bridge** (and Web UI `/api/pause` button): disables injection, deletes the virtual DualSense (`scePadVirtualDeviceDeleteDevice`) so a physical DualSense becomes the primary controller when turned on via PS button, and recreates/rebinds it on resume (after turning off the physical DualSense) with zero camera snap.
  * Added **`F7` Minigame / Stick Mode** (and Web UI `/api/stick` button): pauses Raw Aim (`Mouse = Right Stick`) and forces `WASD = Left Stick` for car hotwiring, pool aiming, fishing, and Chapter 1 pressure-washer (`L2+R2`); pressing `F7` again restores 1:1 Raw Aim and Auto-Layer.
  * Updated `gta6.json` tips and `README.md` with the in-game **Fishing Option 2** setting note.

### Released in `v1.1.0`
* **Live-Memory Auto-Layer (`kbm_gta6_rawaim.c`, `kbm_engine.c/.h`, `kbm_bridge.c`):**
  * Automatically switches between On-Foot (`0`), Vehicle (`1`, preserving manual `B` bike/aircraft choice), and Map/Pause Menu (`WASD = Left Stick` via `!hook_live`) using `g_camGameplayDirector+0x0c1c`. Manual `F` mode-toggle is gated via `KbmEngine.auto_layer` to prevent desyncs.
* **Dynamic PS5 Icon → Keyboard Reference Card (`web/index.html`):**
  * Shows live on-screen DualSense icon → keyboard key mappings for the active mode/bindings on `http://<PS5>:8099`.
* **Live PS5 Probes (`probe/probe_kbm.c`, `probe_kbm2.c`, `probe_kbm3.c`, `probe_veh.c`):**
  * Verified `ioKeyboardMouse` (`0x0e063540`) is live at engine level but PS5 `.meta` control maps only bind the 30 DualSense inputs in `InputStateTable` (`0x0d7b3390`), and PS5 UI has no PC icon atlas (`PROMPT_SRC1/2` `0x0d7b6674/78`).

### Next TODOs
0. **Compatibility & Open Leads:**
   * **`LPZ-Framegen` conflict (Resolved upstream in `LPZ-Framegen v1.3.2`, 2026-12-03):** Verified in `Lilpez/LPZ-Framegen` (`source/shared/ehcave.h`, `source/boot3/cave.h`, `source/mihawk/main.c`) that `v1.3.2+` moved all code caves out of `.text` (`0x8F69300..0x8F6C000`) into `.eh_frame`, with `.bss` state at `0xE7C6F80` and hooks at `0x851e0d5` / `0x852213b` — zero overlap with our caves (`0x08f6b400`, `0x08f6b500`), hooks (`0x04b97483`, `0x084123fd`), or `.bss` (`0x0e7c2100..0x0e7c215c`). Earlier crashes were from `LPZ-Framegen <= v1.3.1`.
   * **`VI-Patch` `caves.map` coexistence (Resolved in `v1.2.2`):** Earlier `0x08f6a000`/`0x08f6a200` caves overlapped `VI-Patch`'s optional `No clothing` (`0x8F6A000..0x8F6A1F5`), `Ultrawide` (`0x8F6A220..0x8F6A26C`), and `FOV` (`0x8F6A270..0x8F6A39E`). Relocating to `0x08f6b400` / `0x08f6b500` (inside `0x8F6B3B1..0x8F6B700`, verified all-zero in `eboot.elf`) makes our mod 100% disjoint from **all** `VI-Patch` options (`src/caves.map`) as well as `LPZ-Framegen v1.3.2+`.
   * **Right-stick float hook (unverified at runtime):** `CPad::Update` stores the processed right stick at `0x08412d39` (`vmovlps [rbx+0x38], xmm8`) and `0x08412ded` (`vmovlps [rbx+0x40], xmm2`); reported static address `0x0e063668`. Instructions are confirmed in `eboot.elf`, runtime address is not. Could replace the `F7` Stick Mode for minigames, but it is a rate (not a delta), so verify 1:1 feel with a read-only probe first.
   * **FOV-Scaled Sniper Scope Sensitivity (`kbm_gta6_rawaim.c`):** `ads_pct` currently applies one flat multiplier for all `L2` aiming and bypasses GTA VI's native FOV scaling, making zoomed sniper scopes feel overly fast. Next PS5 session: locate active camera FOV in `active_cam` (`*(g_camGameplayDirector + 0x230)`) and auto-scale raw aim sensitivity proportionally when FOV narrows (e.g., `tan(fov/2) / tan(ref_fov/2)`).
   * **Issue #9 — car camera turns back during mouse look (fixed; confirmed in a car on PS5, other vehicles not reported yet):** `camFollowAutoCenter::Update` (`0x1140f30`) decides "the player is looking around" in one of three ways, chosen by the camera metadata: `[meta+0x3d] == 1` reads the pad's right stick controls (always centred with Raw Aim), `[meta+0x3c] != 0` reads the stick speed `[helper+0x8c]`, otherwise the flag `[helper+0x94]` (the only one our `[rbx+0x3c0] = 1.0f` sets). The block weight also depends on speed (`[meta+0x34..0x38]`), so it can be partial. Running the real function on a PC showed the reported behaviour: flag set and flag metadata = camera stays; flag set and pad metadata = camera turns exactly as if nobody looked. Not verified: which of these the game's car metadata uses (not in the eboot). The fix does not depend on it: while `RawAimState.enabled == 2` the hook at `0x1140f8a` leaves through the native no-centring exit with the springs at rest, and centring resumes from standstill after the hold.
   * **Issue #8 — detect lockpicking / hotwiring automatically (works on PS5):** the game sets the enabled bit (`+0x158` bit 1) of `INPUT_LOCKPICK_RIGHT_LR` (`0xbd2044f6`) during a hotwire and of `INPUT_LOCKPICK_SINGLE_STICK_LR` (`0x8ca2e22a`) during a slim jim. Their bound bit (`+0x130`) stays 0, so do not test for it. Both also lock `INPUT_LOOK_LR` and leave `INPUT_LOOK_LEFT_ONLY` on. Confirmed live: Stick Mode switched on and off with both, no false hits in the pause menu or while driving. Do not use the camera lock alone as the signal, other scripts may lock it too. Checked every 150 ms, read-only; gone for ~0.45 s = off. Ignored while a wheel button (`L1` / d-pad left) is held; `F7` still overrides.
   * **Right stick returned to the centre in Stick Mode (works on PS5):** the mouse was always turned into stick *speed*. In a lockpick, a rotate-the-stick minigame, or when the game takes the camera off the right stick outside menus, the mouse now moves a stick *position* that stays where it is left (`KbmEngine.rs_hold`). With `F7` while the camera is still on the stick (pool, pressure washer) it stays speed based.
   * **PR #12 / issue #11 — `v01.003.001` (ported in `v1.2.5-test`, `79f3cec`; awaiting live feedback):** PR #12 is closed; `GameBuild` / `01.003.001` RVAs and follow-cam hold (`0x00975168`) are now in `main`. Still verify `.bss` `0x0dba3a00` on real hardware and `PPSA01547` EU offsets via Issue #14 (`GLO123FF`). Gyro (`ps5-gta6-gyro.elf`) still has no `01.003.001` or `PPSA01547` support.
   * **Issue #7 — wheelchair counts as a vehicle (workaround in Unreleased: `B` → on foot, remembered per vehicle class; still no model-hash list):** `dir+0xc1c` is written at `0x1dcbd48` (change flag `dir+0xc1d`); the vehicle comes from `dir+0x298`, its model index from `[veh+0x9c]`, model info via `0x29d0`. The eboot has no vehicle names (only hashes in game data), so the wheelchair needs a live model-hash read from a player in that mission; then an "on-foot vehicles" list. Workaround: `F7` forces the on-foot layer (`WASD` = left stick).
1. **Extended Playtest Polish:**
   * Collect feedback from extended gameplay testing (foot/car/bike/air/map/weapon-wheel edge cases, 2.5s vehicle follow-cam hold, `F6` VDA reconnect, gyro vehicle options) and polish if needed.
2. **Future GTA VI Patch Porting:**
   * Unpack new `eboot.bin` with `tools/unpack_fself.py`.
   * Search `.text` for `c5 f8 10 43 30 c5 f8 59 03 c5 f8 11 03` (`camLookAroundHelper::Update` hook site).
   * Verify `g_camTimeMs`, `g_camGameplayDirector+0x0c1c`, free `.text` cave, and free `.bss` slot, re-assemble cave with `--defsym`, and update `CAVE_BYTES` + RVAs in `kbm_gta6_rawaim.c`.
