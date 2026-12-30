# PS5 GTA VI — Raw Mouse & Keyboard + Direct DualSense Gyro Aim & Steering (`PPSA38500`)

**By [`soldsawn`](https://github.com/soldsawn)** · Built on [`PS5-KBM-Bridge`](https://github.com/coru182/PS5-KBM-Bridge)

Play **Grand Theft Auto VI (`PPSA38500` / `PPSA01547`, `v01.002.001` and `v01.003.001`)** on jailbroken PS5 with:
1. **`ps5-kbm-bridge-rawaim.elf`** — **True 1:1 raw mouse aim** (no right-stick emulation), full keyboard controls, and automatic on-foot / vehicle / menu switching.
2. **`ps5-gta6-gyro.elf`** — **Direct 1:1 DualSense Gyro Aim** (injected straight into GTA VI's camera) and **Vehicle Gyro Steering** (`leftStick.x` tilt steering).

Instead of emulating a right analog stick (which suffers from Rockstar's deadzone, acceleration ramp-up, and turn-speed cap), both payloads inject deltas directly in radians into GTA VI's live camera update.

---

## Features

* **True 1:1 Raw Input:** Zero deadzone, zero stick acceleration, zero turn-speed cap in hipfire, weapon ADS, and vehicle cameras.
* **Smooth Hipfire ↔ ADS Blending:** Shares the per-frame delta across blended cameras using the engine's camera timestamp (`0xe799610`) so entering or exiting ADS never stalls.
* **No Fighting Auto-Centering (On-Foot & GTA V PC-Style in Vehicles):** Injects directly into `camLookAroundHelper::Update` (`0x4b97483`) and signals look-around activity (`[rbx+0x3c0]`), so walking/ADS/1st-person follow-cam timers stay natively suppressed. In vehicles, the game's own follow-camera centering (`camFollowAutoCenter::Update`, `0x1140f30`) is paused while the mouse moves and for 2.5s afterward, then it starts again from a standstill, like GTA V on PC.
* **Automatic Lockpick / Hotwire Mode:** Reads from the game when a slim jim or hotwire minigame is running, switches the mouse to the right stick by itself and returns to Raw Aim when it ends. The stick stays where you leave the mouse instead of springing back to the center.
* **Live-Memory Auto-Layer Switching:** Automatically switches between **On-Foot**, **Vehicle** (preserving manual **`B`** bike/aircraft mode), and **Pause/Map Menu** (`WASD` = Left Stick) directly from GTA VI memory (`g_camGameplayDirector+0x0c1c`) without needing to press `F` (manual `F` mode-toggle is gated while auto-layer is active to prevent desyncs).
* **Smart Mode Switching:**
  * Holding **`Tab` (`L1`)** temporarily hands control back to the virtual right stick for the weapon wheel.
  * Pressing **`F6` (Pause / Resume Bridge)** disconnects (deletes) the virtual DualSense and pauses Raw Aim so you can press the PS button on a physical DualSense to take over (e.g., for flying missions) without stopping the payload; pressing **`F6`** again automatically turns off the physical DualSense and reconnects the virtual DualSense cleanly with zero camera snap.
  * Pressing **`F7` (Minigame / Stick Mode)** temporarily pauses Raw Aim and switches to virtual sticks (`Mouse` / `Arrow Keys` = Right Stick, `WASD` = Left Stick) for **pool aiming**, **fishing** (set Fishing controls to **Option 2** in GTA VI Settings), and **Chapter 1 pressure-washer (`L2+R2`)**. Press **`F7`** again to return to 1:1 Raw Aim and Auto-Layer. **Slim jim and hotwire** switch by themselves; `F7` still overrides them.
  * **`V`** is bound to **Focus Mode (`L3+R3`)** so **`M` (`Touchpad`)** stays free for the Map.
  * **`F11` (Pointer / Settings mode)** or opening the pause menu automatically pauses raw aim and resyncs cleanly on return with zero camera jump.
  * **`F12`** cleanly restores the original code bytes in GTA VI memory before exiting.
* **`VI-Patch`, `ViceTuner` & `LPZ-Framegen` Compatible:** Code caves go to `0x8f6b400` (camera) / `0x8f6b500` (gyro pad) / `0x8f6b640` (vehicle follow-camera) when free, disjoint from **all** [`VI-Patch`](https://github.com/ZiZc3/VI-Patch) options (`src/caves.map`) and [`LPZ-Framegen`](https://github.com/Lilpez/LPZ-Framegen) `v1.3.2+` (`.eh_frame`). When another mod already uses them (e.g. [`ViceTuner`](https://github.com/HSgod/ViceTuner) at `0x8f6b400..0x8f6b62f`), the payload picks another all-zero slot in the `.text` padding (`0x8f692e0..0x8f6c000`) at attach and relocates its caves there. `.bss` state stays at `0xe7c2100`.
* **Live Web UI (`http://<PS5-IP>:8099` / `F11`):** Shows live `Raw Aim` status (`Active / Attached / Waiting`), a dynamic **PS5 Icon → Keyboard Reference** card for the active mode/bindings, and adjusts **Sensitivity**, **Vertical (% of X)**, **Aiming sensitivity (ADS)**, and **Invert vertical axis** in real time.

---

## Requirements

* Jailbroken PS5 with `elfldr` (port `9021`) or etaHEN payload loader
* **Grand Theft Auto VI (`PPSA38500` v01.002.001 or v01.003.001; `PPSA01547` EU builds probed with signature checks, untested; `ps5-gta6-gyro.elf` is `PPSA38500` v01.002.001 only)**
* USB Keyboard + USB Mouse connected to the PS5
* Physical DualSense turned **OFF** (so GTA VI listens to the virtual DualSense created by the bridge)

---

## Quick Usage (PS5)

1. Turn off your physical DualSense controller.
2. Send `ps5-kbm-bridge-rawaim.elf` to your PS5 via `elfldr` (port `9021`).
3. Press any key on the keyboard and move the mouse until you see **`DualSense active`** on screen.
4. Launch or switch to **GTA VI (`PPSA38500` / `PPSA01547`)** — raw mouse aim attaches automatically.
5. Open `http://<PS5-IP>:8099` in a browser (or press **`F11`**) to customize keybinds and mouse sensitivity.
6. Press **`F12`** at any time to cleanly unhook GTA VI and stop the payload.

---

## DualSense Direct Gyro Aim & Gyro Steering (`ps5-gta6-gyro.elf`)

For DualSense controller players, `ps5-gta6-gyro.elf` provides:
* **1:1 Direct Camera Gyro Aim:** Injects DualSense angular velocity directly into GTA VI's camera (`camLookAroundHelper::Update`) with zero right-stick emulation (Always-On or `L2` ADS-only).
* **Vehicle Gyro Aim Modes:** Automatically disables gyro aim in vehicles by default (so `L2` braking/reversing never triggers gyro aim), or can be set to **R1 Drive-by Only** or **Same as On-Foot** in the Web UI.
* **Vehicle Gyro Steering & Camera Follow:** Tilting the DualSense steers vehicles smoothly (`leftStick.x`) whenever you are in a vehicle (`g_camGameplayDirector+0x0c1c`), with an optional **Rotate Camera with Steering** toggle and strength slider.
* **Live Web UI (`http://<PS5-IP>:8098`):** Adjust Gyro Aim sensitivity, vertical ratio, yaw axis (World Space / Yaw / Roll / Combined), smoothing, deadzone, axis inversion, and Gyro Steering settings in real time (saved to `/data/ps5-gta6-gyro.ini`).
* **Clean Exit:** Hold **`L1 + R1 + Options`** for 1.5 seconds (or click **Stop & Unhook** in the Web UI) to restore GTA VI's original bytes.

---

## Building from Source (WSL / Ubuntu)

Prerequisites: `clang`, `lld`, `gcc`, `make`, `python3`, `git`, `unzip`, and [`ps5-payload-sdk`](https://github.com/ps5-payload-dev/sdk) installed at `/opt/ps5-payload-sdk`.

```bash
# Mouse & Keyboard Bridge
cd PS5-KBM-Bridge
PS5_PAYLOAD_SDK=/opt/ps5-payload-sdk KBM_SKIP_LAUNCHER=1 bash build_wsl.sh

# DualSense Gyro Aim & Steering
cd ../gyro
PS5_PAYLOAD_SDK=/opt/ps5-payload-sdk make clean all
```

The compiled ELFs are written to `PS5-KBM-Bridge/out/etaHEN/payloads/ps5-kbm-bridge.elf` and `gyro/ps5-gta6-gyro.elf`.

---

## Repository Layout

* `PS5-KBM-Bridge/src/kbm_gta6_rawaim.c` / `.h` — Kernel/physical R/W attachment, code cave installer, lock-free delta producer, live-memory auto-layer detection, and clean unhook.
* `PS5-KBM-Bridge/src/kbm_bridge.c` — Integrates raw mouse feeding on USB HID reports, centers virtual `rx/ry` when raw aim is active, and applies auto-layer switching.
* `gyro/` — Standalone DualSense Direct 1:1 Gyro Aim & Vehicle Gyro Steering payload (`ps5_gta6_gyro.c`, `Makefile`).
* `probe/` — Lightweight read-only PS5 memory probes (`probe.c`, `probe_kbm*.c`, `probe_veh.c`, `probe_memread.c`) used during reverse engineering.
* `tools/unpack_fself.py` — Helper to unpack decrypted fSELF `eboot.bin` into an ELF for offline analysis.
* `HANDOFF.md` — Full reverse-engineering notes, RVAs, memory layout, and cave disassembly for future updates.

---

## Credits & License

* GTA VI Raw Aim reverse engineering, code cave & integration by [`soldsawn`](https://github.com/soldsawn).
* Built on [`PS5-KBM-Bridge`](https://github.com/coru182/PS5-KBM-Bridge) by `coru182` and [`Ghostcontrol`](https://github.com/srbraboo/Ghostcontrol-PS5-USB-Controller-Patcher) by `srbraboo` (**GPL-3.0-or-later**).
* `proc_cr3` / `phys_rw` approach inspired by [`VI-Patch`](https://github.com/ZiZc3/VI-Patch).
