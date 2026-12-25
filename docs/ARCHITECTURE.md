# StadiaRumble v1.2.6 — Architecture Overview

## Layers
1. **UMDF2 Driver (`driver/`)**: Maps Google Stadia Controller (`VID 0x18D1`, `PID 0x9400`) into XInput with SEH-protected private GATT rumble writes and surprise-removal guards.
2. **Windows Companion Host (`archive-assets/app/StadiaRumbleApp.cs`)**: Compiled with the built-in .NET Framework 4.x `csc.exe v4.0.30319` (**strict C# 5 syntax**). Hosts a loopback HTTP bridge (`LocalWebStudioHost`) with per-session `X-Stadia-Token` auth, constant-time token comparison, 256 KB body limit, security headers, `/api/health`, and automatic Windows 10 `SendInput` macro fallback whenever secondary HID collections (`Col02`/`Col03`) fail to start.
3. **Studio Server & UI (`server.js`, `app/web/`)**: Express 5 bridge for the Web runtime, serving the multi-language interface (UK/EN/DE/RU) and generating a cached, checksum-verified release ZIP archive (`SHA256SUMS.txt` + `verify-integrity.ps1`).

## Macro Execution & Tray Architecture (Windows 11 vs Windows 10)
- **Windows 11**: `winstadia.dll` exposes native HID Keyboard (`Col02`, `0x05`), Consumer Control (`Col03`, `0x06`), and **5-button** relative Mouse (`0x07`, same 6-byte report: `Left=0x01, Right=0x02, Middle=0x04, Back=0x08, Forward=0x10`, defaulting to `X`/`Y` for Back/Forward with collision guards against remapped primary buttons) collections so macros and Couch Mouse Mode run autonomously in the driver with zero helper process. `driver/stadia.c` uses a quadratic scroll curve without an abrupt minimum jump threshold.
- **Windows 10**: `winstadia.dll` guards undeclared report IDs `5/6/7` behind `ExposeMacroHidCollections` (`stadia.c` + `winstadia.c`) and uses a lightweight `--win10-tray` companion watcher (`PollWorker` + `TelemetryWorker`; skips the battery scan thread) to dispatch `0xE1[44..47]` / raw USB `0x03` macros, **high-resolution sub-notch `WHEEL_DELTA` Couch Mouse scrolling** (`dt`-scaled quadratic curve, EMA smoothing, `L2` precision multiplier), and flexibly remappable **Back (`XButton1` / `MouseBackBtn=3`, `X`) / Forward (`XButton2` / `MouseForwardBtn=4`, `Y`)** side buttons via `SendInput` (persisted in `HKCU\Software\StadiaRumble`). The `0xE3` Feature Report stays strictly **16 bytes** for binary compatibility with installed drivers. Startup defaults to an instant **Task Scheduler (`AtLogOn`)** entry (`StadiaRumbleWin10Bridge`, configurable to `HKCU\...\Run` or disabled), with persistent delay, notification modes (`once`/`off`/`always`), and tray icon visibility options.

## Security & Reliability Guarantees
- **Token auth**: `X-Stadia-Token` checked in constant time (`crypto.timingSafeEqual` in Node.js, `FixedTimeEqualsUtf8` in C#).
- **No dynamic code eval**: `server.js` extracts embedded archive sources via `JSON.parse` (no `node:vm`).
- **Release integrity**: Every generated ZIP includes `SHA256SUMS.txt` verifiable on Windows via `.\verify-integrity.ps1`.
- **Clean uninstall & reset**: `clean-uninstall.bat` passes paths via environment variables for UAC elevation; `driver/clean-uninstall.ps1` stops StadiaRumble, removes legacy `xinputhid` filters, deletes stale `oem*.inf` packages (`0` remaining), local build caches, `StadiaRumbleWin10Bridge` scheduled task, and tray preference keys, and instructs the user to run `install.bat` manually afterward.

## Verification
```bash
npm run lint   # Syntax check server.js
npm test       # Smoke, security, config clamping, and ZIP SHA-256 integrity tests
```

## Windows Compatibility
| OS / Build | Architecture | Status | Notes |
| --- | --- | --- | --- |
| Windows 11 21H2–26H2+ (`22000–26220+`) / Server 2025 | x64 | **Full** | USB (`MsHidUmdf.inf`) + Bluetooth LE (`hidbthle.inf`) + dynamic `RtlGetVersion` GATT slots + `GattSlots` registry override |
| Windows 10 2004–22H2 (`19041–19045`) | x64 | **Bluetooth LE** | `NTamd64.10.0...19041` INF section uses `hidbthle.inf` + UMDF 2.31 (USB `MsHidUmdf.inf` requires build 22000+) |
| Windows 10 `< 19041` / Win 7 / 8 / 8.1 / x86 / ARM64 | — | **Blocked cleanly** | `driver/install.ps1` and `driver/build.ps1` detect unsupported OS/CPU early with a clear message |

## Roadmap
- Split `StadiaRumbleApp.cs` into partial classes (`Core/`, `Bluetooth/`, `UiHost/`, `Config/`).
- Restore original React/TypeScript `src/` sources for the Web Studio UI.
- Add EV/Authenticode driver signing for zero-prompt installation on Windows 11.
