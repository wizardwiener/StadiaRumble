# Stadia Rumble (`v1.2.6`)

[![Version](https://img.shields.io/badge/version-v1.2.6-FF5238?style=flat-square)](https://github.com/wizardwiener/StadiaRumble/releases)
[![Platform](https://img.shields.io/badge/platform-Windows%2010%2F11%20x64-0078D4?style=flat-square)](https://github.com/wizardwiener/StadiaRumble)
[![Transport](https://img.shields.io/badge/transport-Bluetooth%20LE%20%7C%20USB-0082FC?style=flat-square)](https://github.com/wizardwiener/StadiaRumble)
[![License: GPL-3.0](https://img.shields.io/badge/license-GPL--3.0-2EA44F?style=flat-square)](./LICENSE)

> **Language:** English | [Українська](./README.uk.md) | [Deutsch](./README.de.md) | [Русский](./README.ru.md)

![Stadia Rumble Studio — Controller Tab](docs/controller-tab-en-v126.png)

Windows 10/11 x64 **UMDF2 HID minidriver** and companion control studio (**Stadia Rumble Studio**) for the **Google Stadia Controller** over **Bluetooth LE** and **USB**. It exposes the controller to games as a standard **Xbox Wireless Controller (XInput)** with full dual-motor vibration support, SEH-hardened BLE GATT transport, persistent driver-level profiles (`0xE2`), autonomous driver macros (`0xE3`), and real-time BLE/rumble telemetry (`0xE1`).

*This is an independent open-source project not affiliated with Google or Microsoft. The driver core (`driver/`) is derived from [`aisk/WinStadia`](https://github.com/aisk/WinStadia) under GNU **GPL-3.0** — see [`LICENSE`](./LICENSE), [`THIRD_PARTY_NOTICES.md`](./THIRD_PARTY_NOTICES.md), and [`UPSTREAM_REVISION.txt`](./UPSTREAM_REVISION.txt).*

---

## What's New in `v1.2.6`

- **SEH & `VirtualQuery` GATT Hardening (`driver/private-gatt.cpp`):** Validates COM object and vtable pointers with `VirtualQuery` (readable & executable page checks) and isolates dynamic `bthserv` WinRT calls inside `__try / __except` SEH guards (`0xE1[46]` fault byte), preventing `WUDFHost.exe` crashes across Windows updates.
- **Dynamic OS Build Detection & Registry Slot Overrides:** Uses `RtlGetVersion` (Windows 10/11 Builds `19041–26300+`) and reads optional `HKLM\SYSTEM\CurrentControlSet\Services\winstadia\Parameters\GattSlots` overrides (`advapi32.lib`) without recompiling the driver.
- **Clean Surprise Removal (`driver/stadia.c`):** Aborts timers and rumble worker threads immediately on sudden USB unplug or Bluetooth drop, flushing held keyboard/consumer keys cleanly.
- **Hardened Local Web-Bridge & Studio UX (`app/StadiaRumbleApp.cs`):** Enforces strict `Host` (`127.0.0.1:<port>`) + `X-Stadia-Token` validation, restores the in-app **Browser** chooser (`ChromiumBrowserCatalog`), and compiles cleanly under any Windows locale (`/codepage:65001`).
- **Flexible Windows 10 Tray & Instant Startup:** Adds Task Scheduler `AtLogOn` autostart (0 s delay, bypassing Windows `HKCU\...\Run` login delay), optional startup delay (`0–60 s` / `0–120 s`), persistent tray notification modes (`First time only` / `Off` / `Every connect`), an **always-show tray icon** toggle, lightweight `--win10-tray` polling, right-click quick controls, and cached static UI assets.
- **Smooth High-Resolution Couch Mouse Scrolling & Side Buttons (`X` / `Y`):** Replaces coarse `120`-unit wheel jumps with sub-notch `WHEEL_DELTA` scrolling (`dt`-scaled quadratic curve, EMA jitter smoothing, fine `L2` precision slow mode, and clean direction-reversal reset on Windows 10; smoother quadratic curve on Windows 11 `driver/stadia.c`). Also adds **Mouse Back (`X` / Mouse 4 / `XButton1`)** and **Mouse Forward (`Y` / Mouse 5 / `XButton2`)** side buttons — flexibly remappable (`0` = disabled, `1–14` = any button) on Windows 10 via `SendInput` and natively exposed via a 5-button HID Mouse Report ID `0x07` (defaulting to `X`/`Y` with collision guards) on Windows 11.
- **GitHub Releases CI Workflow (`.github/workflows/release.yml`):** Automated packaging for `StadiaRumble-v1.2.6-win-x64.zip`.

---

## Measured Stability & Benchmarks

Verified on real hardware running **Windows 10/11 x64 (24H2 / 26H2, up to Build 26300+)** over Bluetooth LE:

| Metric | Measured Result |
| :--- | :--- |
| **BLE Input Connection Interval** | `7.5 ms` (~133 Hz quantized steps) |
| **BLE Rumble Write-with-Response ACK** | `11–16 ms` (`WriteLatencyMs`) |
| **Driver / GATT Fault Status (`0xE1[46]`)** | `0x00` (`OK`, `0` `RumbleFailures`) |
| **Driver / GATT Error Codes** | `0x00000000` (`DriverError` & `RumbleError`) |
| **Battery Telemetry** | Live percentage via Windows BLE GATT Battery Service (`0x180F`) + `0xE1` |

---

## Features

### 1. UMDF2 HID Minidriver (`driver/`)
- **USB & Bluetooth LE Transport:** Attaches seamlessly as an Xbox Wireless Controller (`VID_045E / PID_02FD`) via `xinputhid` without altering system files or requiring Test Signing Mode.
- **Dedicated Coalesced Rumble Thread:** Separates `IOCTL_HID_READ_REPORT` input queues from BLE GATT rumble writes (`bthserv`), preventing input stalls and vibration lockups. Immediate `(0, 0)` motor-stop priority with bounded exponential backoff.
- **HID Feature Report `0xE1` (Telemetry):** Exposes live transport type, motor state, write/failure counts, last BLE ACK latency (`ms`), driver/rumble `NTSTATUS`, GATT SEH status (`0xE1[46]`), active Turbo status, and raw Stadia input report (including `Assistant` and `Capture` buttons).
- **HID Feature Report `0xE2` (Runtime Profile & Registry Persistence):**
  - Left (`Strong`) and Right (`Weak`) motor gain scaling (`0–100%`)
  - Stick deadzone (`0–25%`), Trigger deadzone (`0–20%`), Hair-Trigger ceiling (`50–100%`)
  - Swap sticks & invert Left/Right Y-axis flags
  - BLE pacing (`IntervalMs`, `PostAckGapMs`, `MinDelta`) tuned to prevent Bluetooth adapter congestion
  - **Hardware Turbo (`Assistant + Button`):** In-driver `WdfTimer` rapid-fire (`5–25 Hz`, **Toggle** or **Hold** mode) for `A/B/X/Y/L1/R1/L2/R2/LS/RS` persisted via `0xE2`
- **HID Feature Report `0xE3` + Native Keyboard (`0x05`), Consumer (`0x06`) & Mouse (`0x07`) Collections:**
  - `winstadia.dll` exposes native Windows HID Keyboard (`UsagePage 0x01 / Usage 0x06`), Consumer Control (`UsagePage 0x0C / Usage 0x01`), and relative HID Mouse (`UsagePage 0x01 / Usage 0x02`, Windows 11+) Top-Level Collections alongside the Xbox Gamepad (`Col01`).
  - `Assistant`, `Capture`, `Assistant + D-Pad` (Volume +/– and Prev/Next Track with full XInput D-Pad & diagonal suppression), Custom Hotkeys, and **Couch Mouse Mode** run natively inside the driver and persist in `StadiaMacroSettings`.
  - **Couch Mouse Mode («Couch / HTPC Control»):** Toggle pointer mode from your sofa (default **`View + Menu`**, customizable to any button combination + Instant / `0.4s` / `0.8s` hold). Left stick moves the cursor, right stick scrolls horizontally/vertically, D-Pad sends arrow keys, and clicks/precision slow are fully customizable (default Left **`A`**, Right **`B`**, Middle **`R3`** or **`R1`** or any button, Back / Mouse 4 **`X`**, Forward / Mouse 5 **`Y`**, Precision Slow **`L2`**, Speed `20–200%`, Swap Sticks, Invert Scroll, Suppress XInput while active). Back & Forward (`XButton1` / `XButton2`) are persisted and flexibly remappable on Windows 10 (`SendInput`), and exposed natively as a 5-button HID Mouse (`0x07`, same 6-byte report, defaulting to `X`/`Y` with collision guards) on Windows 11. Includes **Quick Window Close (`Alt + F4`, default `L1 + L3 + R3`, customizable)** with a **hard Safety Lock**: `Alt + F4` is completely ignored whenever Mouse Mode is OFF to prevent accidental closes in games.

### 2. Stadia Rumble Studio (`app/` + `app/web/`)
- **60 Hz Web Studio Desktop Interface:** Launching `StadiaRumble.bat` (or `StadiaRumble.exe`) starts a hardened local `127.0.0.1` native driver bridge (XInput + `0xE1`/`0xE2`/`0xE3` + Windows BLE Battery + Event Log dumps) with an isolated Chromium app window, in-app **Browser** selector (`--browser` / `--choose-browser`), and `--classic` WinForms fallback.
- **6 Studio Tabs:** *Gamepad* (photorealistic 5-edition 60 Hz Stadia controller visualizer with Auto-Detect & per-slot `#1–#4` color memory, **Auto** / `#1–#4` XInput slots, and motor test sliders), *BLE Monitor* (real-time latency, RSSI, and write/failure charts), *Power* (`0xE1` + Windows BLE Battery history), *Macros & Turbo* (Windows 10 / Windows 11 switcher, hotkeys, keyboard capture with `Esc` cancel + presets, **Couch Mouse Mode** button/combo/speed customizer, and `0xE2` Hardware Turbo `5–25 Hz`), *WebHID / `0xE2` Configurator* (gains, deadzones, Hair-Trigger, stick swap/invert, BLE pacing + `.bin`/`.reg` export), and *Dump Analyzer* (live Windows WUDF/`bthserv` scan & `.txt` log analyzer).
- **Windows 11 Standalone / Windows 10 Auto-Tray Macro Bridge:** On **Windows 11**, there is no autorun, no tray icon, and no background process — closing `[X]` terminates `StadiaRumble.exe` completely while Macros (`0xE3`), **Couch Mouse Mode (`0x07` + guarded `Alt + F4`)**, and Turbo (`0xE2`) run autonomously inside `winstadia.dll`. On **Windows 10** only, extract the archive to **`C:\StadiaRumble\`** (do not delete the folder): `StadiaRumble` automatically waits silently in Windows startup and shows its **system tray icon only when the controller connects** so macros and Couch Mouse Mode execute cleanly via `SendInput` (`0xE1[44..47]`). Hardware Turbo (`0xE2`) runs inside the driver on both OS versions.
- **Multilingual Interface (`UK / EN / DE / RU`):** Instant 4-language selector (**Українська**, **English**, **Deutsch**, **Русский**) persisted in Windows Registry.
- **Zero-SDK Build:** `StadiaRumble.bat` compiles `StadiaRumble.exe` automatically using Windows' built-in `.NET Framework 4.x` (`csc.exe`) with SHA-256 change detection.

---

## Requirements

- **OS:** Windows 10 2004–22H2 **x64** (Build `19041–19045`, **Bluetooth LE**) or Windows 11 **x64** / Server 2025 (Build `22000+`, **USB + Bluetooth LE**; verified up to **26300+**).
- **Controller:** Google Stadia Controller switched to **Bluetooth LE mode** (or connected via USB-C).
- **Privileges:** Administrator rights (UAC) are required only when installing or uninstalling the driver.
- **Dependencies:** **None required beforehand.** No Visual Studio or WDK installation needed — `driver/build.ps1` downloads official Microsoft portable MSVC + Windows SDK + WDK files automatically when building from source, and `install.bat` / `manage.bat` cleans them up afterward.

---

## Quick Start (End Users)

1. Download the latest archive (`StadiaRumble-v1.2.6-win-x64.zip`) from [**GitHub Releases**](https://github.com/wizardwiener/StadiaRumble/releases) and extract it to a folder.
2. Right-click **`install.bat`** (or **`manage.bat`**) → **Run as administrator**.
   - The script builds `winstadia.dll` if needed, generates a one-time machine-local signing certificate (and immediately deletes the private key after signing), installs the driver package via `pnputil`, and compiles `StadiaRumble.exe`.
3. Connect your **Google Stadia Controller** over Bluetooth LE or USB.
   - **Already paired before installing?** If the controller won't reconnect or still binds to the inbox `hidbthle.inf` driver (`ConfigFlags=32`), open **Settings → Bluetooth & devices**, remove the Stadia controller, hold **Y + Stadia** until the light flashes orange, and pair it again via **Add device → Bluetooth**. Verify Windows shows **Stadia controller (Stadia Rumble)** active before testing input and rumble.
4. Launch **`StadiaRumble.bat`** to test rumble motors, view live BLE latency/battery charts, and save your `0xE2` / `0xE3` profiles to the driver — then close `[X]` whenever you are done.

To uninstall and restore the default Windows HID driver, run **`uninstall.bat`** as administrator (or `.\driver\install.ps1 -Uninstall`).

---

## Build From Source (Developers)

```powershell
# Clone repository
git clone https://github.com/wizardwiener/StadiaRumble.git
cd StadiaRumble

# 1. Build UMDF2 driver package (outputs to driver\out\pkg)
Set-ExecutionPolicy -Scope Process Bypass
.\driver\build.ps1

# 2. Install driver (prompts for UAC)
.\driver\install.ps1

# 3. Check live driver status in PowerShell
.\driver\status.ps1

# 4. Build & launch Stadia Rumble Studio
.\StadiaRumble.bat
```

---

## Architecture & Known Limitations

- **Private WinRT GATT Interface (`private-gatt.cpp`):** Windows' standard inbox `HidOverGatt` stack rejects BLE output reports (`0xC0070057`) because the Stadia controller's GATT output characteristic omits `Write Without Response`. The driver communicates with `bthserv` via `GattClientDevice` guarded by `VirtualQuery`, SEH (`__try/__except`), dynamic build checks, and `GattSlots` registry overrides.
- **Self-Signed Local Package:** Because Windows requires driver packages to be signed, `install.ps1` creates a local certificate trusted only on your PC and permanently deletes its private key right after `winstadia.cat` is signed.
- **Event-Driven BLE Input:** In Bluetooth mode, the Stadia Controller transmits HID packets only when an axis or button changes (there is no idle heartbeat). During continuous stick movement, input updates run smoothly at the controller's **7.5 ms** BLE connection interval.

---

## Troubleshooting

- **Already-paired Bluetooth controller won't reconnect / still uses Microsoft `hidbthle.inf` (`ConfigFlags=32`):** Even when `pnputil` returns exit code `0`, Windows may keep an older non-present HID binding with `ConfigFlags=32` if the controller was paired prior to installing the driver. Open **Settings → Bluetooth & devices**, remove the Stadia device, hold **Y + Stadia** until the light flashes orange, pair it again using **Add device → Bluetooth**, and verify **Stadia controller (Stadia Rumble)** is active before testing input and rumble.

- **Controller won't connect / rapidly connects and disconnects after a Windows reboot (`BTHUSB` HCI errors, especially on laptops):** If the controller works fine on another USB Bluetooth dongle or drops every ~50 ms after restart, the Windows `System` event log often shows `[BTHUSB]` errors (e.g., *HCI event size mismatch* or *command sent to the adapter timed out*). Perform a clean Bluetooth stack reset:
  1. Download the latest Bluetooth driver from your laptop/motherboard manufacturer (Intel, Realtek, Dell, ASUS, etc.) so it's ready offline.
  2. Run **`clean-uninstall.bat`** as administrator (or `driver\clean-uninstall.ps1`) to remove previous `winstadia` packages cleanly.
  3. Open **Device Manager** → **View → Show hidden devices** → expand **Bluetooth**. Right-click your main Bluetooth adapter → **Uninstall device** and check **"Attempt to remove the driver for this device"** (delete driver software). Also remove any faded/ghosted duplicate Stadia entries under **Bluetooth**, **Human Interface Devices**, and **Universal Serial Bus controllers**.
  4. **Restart the PC**, install the manufacturer's Bluetooth driver you downloaded, and uncheck **"Allow the computer to turn off this device to save power"** under the adapter's **Properties → Power Management** tab (also consider turning off **Fast Startup** in Control Panel → Power Options).
  5. **Reset the Stadia Controller:** turn it on, then hold **Assistant + Capture** together for **6 seconds** until it vibrates and blinks. Remove any leftover Stadia pairing in **Settings → Bluetooth & devices**, hold **Stadia + Y** until the light flashes orange, and pair it again.
  6. Right-click **`install.bat`** → **Run as administrator** to install `StadiaRumble` cleanly. *(Tip: keep controller battery charged above ~30–40%, as very low battery increases BLE timeouts and rumble failures.)*

- **Controller not visible in Studio:** Make sure Bluetooth is enabled, reconnect the gamepad, check the XInput slot selector (`Auto` / `#1–#4`), or run `.\driver\status.ps1`.
- **`Driver Settings (0xE2)` or `0xE3` unavailable:** An older version of `winstadia.dll` is active in the Windows Driver Store. Re-run `install.bat` as administrator to rebuild and update the driver package.
- **No rumble in games:** Verify `Strong/Weak Gain %` are above `0%`, test **Pulse** in Studio, confirm `0xE1[46]` shows `0x00 (OK)`, and ensure vibration is enabled in the game's settings.
- **Double input / cursor skipping items in game menus (Steam):** Disable **Xbox Extended Feature Support Driver** in Steam (**Steam → Settings → Controller**). Leaving it enabled alongside `winstadia.dll` causes Steam and XInput to register two presses at once.
- **Clean uninstall & full reset:** Run **`clean-uninstall.bat`** (requests UAC automatically). It stops StadiaRumble, removes legacy `xinputhid` filters, deletes all `oem*.inf` (`winstadia.dll`) packages and stale local build caches, and restores inbox HID — afterward, right-click **`install.bat`** → **Run as administrator** to build and install fresh.
- **Macros on Windows 10 vs Windows 11 (`Macros & Turbo` switcher):** On **Windows 11** (`22000+`), `winstadia.dll` exposes native HID Keyboard (`0x05`) and Consumer Control (`0x06`) collections (`0xE3`), so there is **no tray icon, no autorun, and no background process** — everything runs 100% autonomously even after closing `[X]`. On **Windows 10** (`19041–19045`), the driver exposes only the pure Gamepad collection (`HidDescriptorWin10`) to prevent Bluetooth LE Code 10 startup failures. To use macros on Windows 10, **extract the archive to the root of `C:\` (e.g., `C:\StadiaRumble\`) and do not delete the folder**: enabling **Windows 10 Mode** registers an instant **Task Scheduler (`AtLogOn`)** entry (`StadiaRumbleWin10Bridge`, configurable to classic `HKCU\...\Run` or disabled) with adjustable startup delay, notification mode (`First time only` / `Off` / `Every connect`), and an optional **always-show tray icon** toggle — all accessible in Studio and in the tray icon's right-click menu. Closing `[X]` keeps it ready in the tray (`Exit` in the tray menu quits), and switching back to **Windows 11 Mode** (or running `clean-uninstall.bat`) removes the startup task cleanly. Hardware Turbo (`0xE2`) runs autonomously inside the driver on both OS versions.
- **Motor gain & descriptor inspection:** Motor gain sliders are clamped to **0–100%** across UI, API, and driver (`0xE2`). **Inspect HID/USB Descriptor** uses **WebHID** first (with WebUSB fallback) because Windows hides HID-class controllers from WebUSB pickers.
- **Integrity & tests:** Every generated archive includes **`SHA256SUMS.txt`** verifiable via **`.\verify-integrity.ps1`**. See [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md) and run `npm test` to verify API, security, and archive integrity.

