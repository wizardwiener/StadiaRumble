import assert from 'node:assert/strict';
import crypto from 'node:crypto';
import fs from 'node:fs';
import path from 'node:path';
import { describe, it } from 'node:test';
import JSZip from 'jszip';

const BASE = process.env.TEST_BASE_URL || 'http://127.0.0.1:3000';
const ROOT = path.resolve(import.meta.dirname, '..');

async function getToken() {
  const html = await (await fetch(`${BASE}/`)).text();
  const match = html.match(/window\.__STADIA_TOKEN__="([a-f0-9]+)"/i);
  assert.ok(match && match[1], 'Expected injected session token in index.html');
  return match[1];
}

describe('StadiaRumble Studio API & security', () => {
  it('exposes /api/health and strips X-Powered-By with safe headers', async () => {
    const res = await fetch(`${BASE}/api/health`);
    assert.equal(res.status, 200);
    assert.equal(res.headers.get('x-powered-by'), null);
    assert.equal(res.headers.get('x-content-type-options'), 'nosniff');
    assert.equal(res.headers.get('referrer-policy'), 'no-referrer');
    const data = await res.json();
    assert.equal(data.ok, true);
    assert.equal(data.version, '1.2.6');
    assert.equal(typeof data.uptimeSec, 'number');
    const homeHtml = await (await fetch(`${BASE}/`)).text();
    assert.ok(!homeHtml.includes('__STADIA_LOCAL_APP__'), 'Online studio must keep the Download archive button visible');
  });

  it('rejects mutating endpoints without a valid X-Stadia-Token', async () => {
    const res = await fetch(`${BASE}/api/config`, {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ strongGainPct: 50 }),
    });
    assert.equal(res.status, 403);
    const data = await res.json();
    assert.equal(data.ok, false);
  });

  it('returns clean 400 JSON for malformed JSON bodies', async () => {
    const res = await fetch(`${BASE}/api/config`, {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: '{invalid-json',
    });
    assert.equal(res.status, 400);
    const data = await res.json();
    assert.equal(data.ok, false);
  });

  it('clamps config values and does not expose removed auto-off/BT shutoff routes', async () => {
    const token = await getToken();
    const headers = { 'Content-Type': 'application/json', 'X-Stadia-Token': token };

    const cfgRes = await fetch(`${BASE}/api/config`, {
      method: 'POST',
      headers,
      body: JSON.stringify({
        strongGainPct: -5,
        weakGainPct: 150,
        stickAntiDeadzonePct: 99,
        stickCurve: 7,
        stickCurveLevel: 12,
        triggerMaxPct: 10,
      }),
    });
    assert.equal(cfgRes.status, 200);

    const status = await (await fetch(`${BASE}/api/status`)).json();
    assert.equal(status.config.strongGainPct, 0);
    assert.equal(status.config.weakGainPct, 100);
    assert.equal(status.config.stickAntiDeadzonePct, 25);
    assert.equal(status.config.stickCurve, 3);
    assert.equal(status.config.stickCurveLevel, 7);
    assert.equal(status.config.triggerMaxPct, 30);
    assert.equal('idle' in status, false, '/api/status must not include removed idle state');
    assert.equal('idleShutoffEnabled' in status.config, false);
    assert.equal('idleShutoffMinutes' in status.config, false);
    assert.equal('btShutoffMode' in status.config, false);
    assert.equal('btDedicatedAdapterId' in status.config, false);

    // Restore defaults
    await fetch(`${BASE}/api/config`, {
      method: 'POST',
      headers,
      body: JSON.stringify({
        strongGainPct: 100,
        weakGainPct: 100,
        stickDeadzonePct: 0,
        stickAntiDeadzonePct: 0,
        stickCurve: 0,
        stickCurveLevel: 4,
        triggerDeadzonePct: 0,
        triggerMaxPct: 100,
      }),
    });
  });

  it('builds a valid, cached downloadable archive free of unsafe cmd.exe/radio-off patterns', async () => {
    const t1 = Date.now();
    const r1 = await fetch(`${BASE}/api/download-archive`);
    assert.equal(r1.status, 200);
    assert.equal(r1.headers.get('content-type'), 'application/zip');
    const buf1 = Buffer.from(await r1.arrayBuffer());
    const d1 = Date.now() - t1;

    const t2 = Date.now();
    const r2 = await fetch(`${BASE}/api/download-archive`);
    assert.equal(r2.status, 200);
    const buf2 = Buffer.from(await r2.arrayBuffer());
    const d2 = Date.now() - t2;

    assert.equal(buf1.length, buf2.length);
    assert.ok(buf1.length > 500_000, 'Archive should be substantial');
    assert.ok(d2 <= d1 + 100, 'Cached archive response should be fast');

    const zip = await JSZip.loadAsync(buf1);
    const names = Object.keys(zip.files).filter((k) => !zip.files[k].dir);
    assert.ok(names.length >= 35, `Expected >= 35 files in archive, got ${names.length}`);

    const csPath = names.find((n) => n.endsWith('StadiaRumbleApp.cs'));
    const srvPath = names.find((n) => n.endsWith('server.js'));
    const psPath = names.find((n) => n.endsWith('clean-uninstall.ps1'));
    const batPath = names.find((n) => n.endsWith('clean-uninstall.bat'));
    const gattPath = names.find((n) => n.endsWith('private-gatt.cpp'));
    assert.ok(csPath && srvPath && psPath && batPath && gattPath);
    assert.ok(!names.some((n) => n.endsWith('clean-reinstall.ps1') || n.endsWith('clean-reinstall.bat')), 'Old clean-reinstall scripts must not remain in archive');

    const cs = await zip.file(csPath).async('string');
    assert.ok(cs.includes('FixedTimeEqualsUtf8'), 'C# must use constant-time token comparison');
    assert.ok(cs.includes('path == "/api/health"'), 'C# host must expose /api/health');
    assert.ok(cs.includes('const int maxBytes = 262144;'), 'C# host must cap request body at 256 KB');
    assert.ok(cs.includes('WriteJson(res, 413,'), 'C# host must return HTTP 413 JSON on oversized payloads');
    assert.ok(cs.includes('X-Content-Type-Options'), 'C# host must send security headers');
    assert.ok(cs.includes('CleanCommandOutput'), 'C# must strip PowerShell CLIXML progress noise');
    assert.ok(cs.includes('window.__STADIA_LOCAL_APP__=true;'), 'C# local studio host must hide the Download archive button');
    assert.ok(cs.includes('MapVirtualKeyW'), 'C# SendKeyCombo must populate scan codes via MapVirtualKeyW');
    assert.ok(cs.includes('DispatchMacroViaSendInput'), 'C# host must provide SendInput dispatcher for Windows 10 macro bridge');
    assert.ok(cs.includes('SendMouseInput') && cs.includes('StepWin10CouchMouse') && cs.includes('CouchToggleMask') && cs.includes('CouchCloseMask'), 'C# host must implement customizable Win10 Couch Mouse Mode via SendInput');
    assert.ok(cs.includes('report[47]'), 'C# host must parse Couch Mouse telemetry flags from 0xE1 report[47]');
    assert.ok(cs.includes('Win10MacroBridge'), 'C# host must persist Win10MacroBridge toggle');
    assert.ok(cs.includes('StadiaRumbleWin10Bridge') && cs.includes('--win10-tray'), 'C# host must manage Windows 10 Run-key autorun with --win10-tray');
    assert.ok(cs.includes('Win10TrayApplicationContext') && cs.includes('NotifyIcon'), 'C# host must show NotifyIcon automatically on Windows 10 controller connect');
    assert.ok(cs.includes('SignalStopWin10TrayDaemon') && cs.includes('EnsureWin10TrayDaemonRunning') && cs.includes('IsSafeRootCPath'), 'C# host must coordinate tray daemon lifecycle and check C:\\ root path');
    assert.ok(cs.includes('LoadAllSlotColors') && cs.includes('/api/slot-color'), 'C# host must persist and serve per-slot controller colors');
    assert.ok(cs.includes('StickAntiDeadzonePct') && cs.includes('StickCurve') && cs.includes('StickCurveLevel'), 'C# DriverSettings must persist 0xE2 stick curves & anti-deadzone');
    assert.ok(!cs.slice(cs.indexOf('class MainForm')).includes('ApplyLanguage('), 'MainForm must call ApplyLanguageToUi(), not ApplyLanguage()');
    assert.ok(cs.includes('IsWindows11OrNewer'), 'C# host must detect Windows 11 build >= 22000 via RtlGetVersion');
    assert.ok(!cs.includes('_hidKeyboardHealthy') && !cs.includes('_hidConsumerHealthy') && !cs.includes('_hidHealthCheckedTicks'), 'Unused CS0414 HID health fields must stay removed');
    assert.ok(!cs.includes('CheckIdleAutoOff'), 'Auto-off timer must be removed from C# host');
    assert.ok(!cs.includes('DisconnectBluetoothController'), 'BT shutoff logic must be removed from C# host');
    assert.ok(!cs.includes('AutoOffMinutes'), 'AutoOffMinutes must be removed from C# host');
    assert.ok(!cs.includes('/api/disconnect-bt'), '/api/disconnect-bt must be removed from C# host');
    assert.ok(!cs.includes('TrySetWinRtBluetoothRadioState'), 'Global BT radio off must stay removed');
    assert.ok(!cs.includes('BuildCmdEnableNodeList'), 'Unsafe cmd.exe enable helper must be removed');
    {
      const lexerErrors = [];
      let i = 0;
      let line = 1;
      let braces = 0, parens = 0, brackets = 0;
      while (i < cs.length) {
        const c = cs[i];
        const n = cs[i + 1];
        if (c === '/' && n === '/') { while (i < cs.length && cs[i] !== '\n') i++; continue; }
        if (c === '/' && n === '*') {
          const sl = line; i += 2; let closed = false;
          while (i < cs.length) { if (cs[i] === '\n') line++; if (cs[i] === '*' && cs[i + 1] === '/') { i += 2; closed = true; break; } i++; }
          if (!closed) lexerErrors.push(`unclosed block comment at line ${sl}`);
          continue;
        }
        if (c === '$' && (n === '"' || (n === '@' && cs[i + 2] === '"'))) { lexerErrors.push(`interpolated string at line ${line}`); i++; continue; }
        if (c === '@' && n === '"') {
          const sl = line; i += 2; let closed = false;
          while (i < cs.length) { if (cs[i] === '\n') line++; if (cs[i] === '"') { if (cs[i + 1] === '"') { i += 2; continue; } i++; closed = true; break; } i++; }
          if (!closed) lexerErrors.push(`unclosed verbatim string at line ${sl}`);
          continue;
        }
        if (c === '@' && /[A-Za-z_]/.test(n || '')) { i++; while (i < cs.length && /[A-Za-z0-9_]/.test(cs[i])) i++; continue; }
        if (c === '@') { lexerErrors.push(`stray '@' (CS1646) at line ${line}`); i++; continue; }
        if (c === '"') {
          const sl = line; i++; let closed = false;
          while (i < cs.length) { if (cs[i] === '\\') { i += 2; continue; } if (cs[i] === '"') { i++; closed = true; break; } if (cs[i] === '\n') break; i++; }
          if (!closed) lexerErrors.push(`unclosed string literal at line ${sl}`);
          continue;
        }
        if (c === "'") {
          const sl = line; i++; let closed = false;
          while (i < cs.length) { if (cs[i] === '\\') { i += 2; continue; } if (cs[i] === "'") { i++; closed = true; break; } if (cs[i] === '\n') break; i++; }
          if (!closed) lexerErrors.push(`unclosed char literal at line ${sl}`);
          continue;
        }
        if (c === '{') braces++; else if (c === '}') braces--;
        else if (c === '(') parens++; else if (c === ')') parens--;
        else if (c === '[') brackets++; else if (c === ']') brackets--;
        if (c === '\n') line++;
        i++;
      }
      assert.deepEqual(lexerErrors, [], `C# 5 lexer errors in StadiaRumbleApp.cs: ${lexerErrors.join('; ')}`);
      assert.equal(braces, 0, `Unbalanced braces in StadiaRumbleApp.cs: ${braces}`);
      assert.equal(parens, 0, `Unbalanced parens in StadiaRumbleApp.cs: ${parens}`);
      assert.equal(brackets, 0, `Unbalanced brackets in StadiaRumbleApp.cs: ${brackets}`);
    }

    const srv = await zip.file(srvPath).async('string');
    assert.ok(!srv.includes("from 'node:vm'"), 'server.js must not use node:vm');
    assert.ok(srv.includes('timingSafeEqual'), 'server.js must use crypto.timingSafeEqual');
    assert.ok(!srv.includes('/api/disconnect-bt'), 'server.js must not expose /api/disconnect-bt');
    assert.ok(!srv.includes('/api/bt-adapters'), 'server.js must not expose /api/bt-adapters');
    assert.ok(!srv.includes('/api/enable-bt'), 'server.js must not expose /api/enable-bt');
    assert.ok(!srv.includes('/api/idle-reset'), 'server.js must not expose /api/idle-reset');
    assert.ok(!names.some((n) => n.endsWith('StadiaRumble_Test_AutoOff_Profile.json')), 'Archive must not include AutoOff test profile JSON');

    const inf = await zip.file('StadiaRumble-v1.2.6-test/driver/winstadia.inf').async('string');
    assert.ok(inf.includes('[Devices.NTamd64.10.0...19041]'), 'INF must support Windows 10 2004+ Bluetooth LE');
    assert.ok(inf.includes('[Devices.NTamd64.10.0...22000]'), 'INF must support Windows 11 USB + Bluetooth LE');
    assert.ok(inf.includes('DriverVer=12/20/2026,1.2.6.0'), 'INF DriverVer must be bumped so Windows replaces cached oem*.inf (1.0.0.0)');
    assert.ok(!inf.includes('InstallGenericHid'), 'INF must not override child HID collections, leaving them to standard Windows drivers');
    const winstadiaH = await zip.file('StadiaRumble-v1.2.6-test/driver/winstadia.h').async('string');
    assert.ok(winstadiaH.includes('ExposeMacroHidCollections'), 'winstadia.h must declare ExposeMacroHidCollections');
    assert.ok(winstadiaH.includes('STADIA_MACRO_ALT_F4') && winstadiaH.includes('CouchToggleMask') && winstadiaH.includes('CouchCloseMask'), 'winstadia.h must declare Alt+F4 macro ID and Couch Mouse settings');
    assert.ok(winstadiaH.includes('StickAntiDeadzonePct') && winstadiaH.includes('STADIA_FLAG_CURVE_MASK'), 'winstadia.h must declare StickAntiDeadzonePct & stick curve flag macros');
    const winstadiaC = await zip.file('StadiaRumble-v1.2.6-test/driver/winstadia.c').async('string');
    assert.ok(winstadiaC.includes('GetInputBuffer(Request, 1, &report, &length)'), 'winstadia.c must accept single-byte LED/control reports');
    assert.ok(winstadiaC.includes('if (length < 2 || report[1] != 1)'), 'SetFeature must guard report[1] and return STATUS_NOT_SUPPORTED for unknown short reports');
    assert.ok(winstadiaC.includes('#define KEYBOARD_REPORT_LEN 9') && winstadiaC.includes('Report[3] = Context->KeyboardKey;'), 'Keyboard report must use standard 9-byte USB HID boot layout (ID + mod + reserved + 6 keys)');
    assert.ok(winstadiaC.includes('languageIds[] = {0x0409, 0x0000}'), 'String ID 0 language list must be null-terminated');
    assert.ok(winstadiaC.includes('GAMEPAD_TLC_DESCRIPTOR_LEN 339') && winstadiaC.includes('HidDescriptorWin10') && winstadiaC.includes('IsWindows11OrNewer'), 'winstadia.c must omit Keyboard/Consumer/Mouse TLCs on Windows 10 to prevent Code 10');
    assert.ok(winstadiaC.includes('REPORT_ID_MOUSE'), 'winstadia.c must include HID Mouse TLC (0x07) in Windows 11 descriptor');
    const zipIndexHtml = await zip.file('StadiaRumble-v1.2.6-test/app/web/index.html').async('string');
    assert.ok(zipIndexHtml.includes('window.__STADIA_LOCAL_APP__=true;'), 'Packaged app/web/index.html must hide Download archive button');
    assert.ok(zipIndexHtml.includes('#studio-download-archive-btn'), 'Packaged app/web/index.html must include hide CSS for download button');
    const gatt = await zip.file(gattPath).async('string');
    assert.ok(!gatt.includes('hr == static_cast<HRESULT>(0x80004005L)'), 'Call() must not latch g_GattFaultDetected on normal E_FAIL');
    assert.ok(gatt.includes('InvokeWithSeh(&sehFaulted,'), 'Call() must track actual SEH faults separately from E_FAIL');
    assert.ok(gatt.includes('#define ADDRESS_TYPE_PUBLIC 0') && gatt.includes('kAddressTypes[] = {ADDRESS_TYPE_RANDOM, ADDRESS_TYPE_PUBLIC}'), 'OpenDevice must fall back to ADDRESS_TYPE_PUBLIC on Windows 10');
    assert.ok(!gatt.includes('if (count != 1)'), 'OpenHidService/ReadReportReference must tolerate duplicate cached entries on Windows 10');
    assert.ok(gatt.includes('#define AWAIT_TIMEOUT_MS 3500'), 'GATT discovery timeout should allow slower Windows 10 enumeration');
    assert.ok(gatt.includes('0xf5f25357, 0xc382, 0x41af'), 'private-gatt.cpp must include verified Win10 DeviceStaticsIid');
    assert.ok(gatt.includes('0xa377e574, 0x1d41, 0x43a5'), 'private-gatt.cpp must include verified Win10 DeviceIid');
    assert.ok(gatt.includes('if (hr == E_NOINTERFACE)'), 'OpenDevice must fall back to Win10 IIDs on E_NOINTERFACE');
    assert.ok(gatt.includes('static const GATT_SLOT_TABLE kWin10Slots') && gatt.includes('if (buildNumber > 0 && buildNumber < 22000)'), 'private-gatt.cpp must select verified Win10 MIDL slot table on builds < 22000');
    assert.ok(!gatt.includes('PrivateGattWriteHidControlPoint'), 'HOGP suspend writer must be removed from private-gatt.cpp');
    const btPath = names.find((n) => n.endsWith('driver/bluetooth.c'));
    assert.ok(btPath, 'driver/bluetooth.c must be in archive');
    const bt = await zip.file(btPath).async('string');
    assert.ok(bt.includes('type == DEVPROP_TYPE_UINT64'), 'GetBluetoothAddress must accept DEVPROP_TYPE_UINT64');
    assert.ok(bt.includes("ch == L':' || ch == L'-'"), 'GetBluetoothAddress must ignore colon/hyphen separators');
    assert.ok(!bt.includes('BluetoothSendHidSuspend'), 'BluetoothSendHidSuspend must be removed from driver/bluetooth.c');
    const stadiaC = await zip.file('StadiaRumble-v1.2.6-test/driver/stadia.c').async('string');
    assert.ok(!stadiaC.includes('StadiaAutoOffTimerFunc') && !stadiaC.includes('StadiaSetAutoOff'), 'Auto-off timer/setter must be removed from driver/stadia.c');
    assert.ok(stadiaC.includes('Context->ExposeMacroHidCollections'), 'stadia.c must gate Keyboard/Consumer/Mouse HID emission on ExposeMacroHidCollections');
    assert.ok(stadiaC.includes('StepCouchMouseLocked') && stadiaC.includes('STADIA_MACRO_ALT_F4'), 'stadia.c must implement Couch Mouse Mode and guarded Alt+F4');
    assert.ok(stadiaC.includes('MapStickAxis') && stadiaC.includes('AntiDeadzonePct'), 'stadia.c must implement fixed-point Stick Response Curves & Anti-Deadzone');
    const instPs = await zip.file('StadiaRumble-v1.2.6-test/driver/install.ps1').async('string');
    assert.ok(instPs.includes('$certSubject = ') && instPs.includes('$stores = @('), 'install.ps1 must define $certSubject and $stores');
    assert.ok(instPs.includes('$pkg = ') && instPs.includes('$inf = ') && instPs.includes('$cat = ') && instPs.includes('$log = '), 'install.ps1 must define $pkg, $inf, $cat, and $log before Split-Path/Start-Transcript');
    assert.ok(instPs.includes('IsInRole($admin)'), 'install.ps1 must keep UAC Administrator self-elevation');
    assert.ok(instPs.includes('Get-WindowsOsCheck') && instPs.includes('CurrentBuildNumber'), 'install.ps1 must validate OS build & arch via registry');
    assert.ok(instPs.includes('^(USB\\\\VID_18D1&PID_9400&MI_01\\\\|BTHLEDevice\\\\.*VID&0218D1_PID&9400)'), 'Get-ConnectedStadiaDeviceInstances must only disable parent USB/BTHLEDevice nodes, never child HID PDOs');
    assert.ok(instPs.includes('pnputil /scan-devices'), 'install.ps1 must rescan PnP devices');
    assert.ok(!instPs.includes('Set-StadiaWin10ConsumerRawHid'), 'install.ps1 must not force Col03 overrides now that Win10 exposes TLC #1 cleanly');
    const bldPs = await zip.file('StadiaRumble-v1.2.6-test/driver/build.ps1').async('string');
    assert.ok(bldPs.includes('3072') && bldPs.includes('12288') && bldPs.includes('Is64BitOperatingSystem'), 'build.ps1 must enable TLS 1.2/1.3 and verify x64');

    // Verify verify-integrity.ps1, ARCHITECTURE.md, tests/, ci.yml, and every hash in SHA256SUMS.txt
    assert.ok(names.some((n) => n.endsWith('verify-integrity.ps1')), 'verify-integrity.ps1 must be in archive');
    assert.ok(names.some((n) => n.endsWith('docs/ARCHITECTURE.md')), 'docs/ARCHITECTURE.md must be in archive');
    assert.ok(names.some((n) => n.endsWith('tests/smoke.test.mjs')), 'tests/smoke.test.mjs must be in archive');
    assert.ok(names.some((n) => n.endsWith('.github/workflows/ci.yml')), 'ci.yml must be in archive');
    const sumsPath = names.find((n) => n.endsWith('SHA256SUMS.txt'));
    assert.ok(sumsPath, 'SHA256SUMS.txt must be included in archive');
    const sumsText = await zip.file(sumsPath).async('string');
    const sumLines = sumsText.split(/\r?\n/).filter(Boolean);
    assert.ok(sumLines.length >= 35, `Expected >= 35 checksum entries, got ${sumLines.length}`);
    for (const line of sumLines) {
      const m = line.match(/^([0-9a-f]{64})  (.+)$/);
      assert.ok(m, `Malformed SHA256SUMS line: ${line}`);
      const [, expectedHex, rel] = m;
      const entry = zip.file(`StadiaRumble-v1.2.6-test/${rel}`);
      assert.ok(entry, `Checksum target missing from ZIP: ${rel}`);
      const bytes = await entry.async('nodebuffer');
      const actualHex = crypto.createHash('sha256').update(bytes).digest('hex');
      assert.equal(actualHex, expectedHex, `SHA-256 mismatch for ${rel}`);
    }
  });

  it('keeps critical repository scripts clean', () => {
    const readScript = (rel) => {
      const inAssets = path.join(ROOT, 'archive-assets', rel);
      return fs.readFileSync(fs.existsSync(inAssets) ? inAssets : path.join(ROOT, rel), 'utf8');
    };
    const bat = readScript('clean-uninstall.bat');
    assert.ok(bat.includes('$env:SR_SELF'), 'clean-uninstall.bat must safely pass path via env var');
    assert.ok(bat.includes('clean-uninstall.ps1'), 'clean-uninstall.bat must invoke clean-uninstall.ps1');
    assert.ok(!/^title\s+[^\r\n^]*[^^]&/mi.test(bat), 'clean-uninstall.bat title line must not contain unescaped & (which triggers reset.exe)');
    const ubat = readScript('uninstall.bat');
    assert.ok(ubat.includes('$env:SR_SELF'), 'uninstall.bat must safely elevate via env var');
    const st = readScript(path.join('driver', 'status.ps1'));
    assert.ok(st.includes('[Math]::Min([int]$report[6], $report.Length - 7)'), 'status.ps1 must clamp raw report length');
    const cr = readScript(path.join('driver', 'clean-uninstall.ps1'));
    assert.ok((cr.match(/\$global:LASTEXITCODE = 0/g) || []).length >= 3, 'clean-uninstall.ps1 must reset LASTEXITCODE before scripts');
    assert.ok(!cr.includes('& $buildScript') && !cr.includes('& $installScript\n'), 'clean-uninstall.ps1 must only clean/uninstall and must not auto-build or auto-install');
    assert.ok(cr.includes('& $installScript -Uninstall'), 'clean-uninstall.ps1 must invoke install.ps1 -Uninstall');
    assert.ok(cr.includes('Remove-StadiaSigningTrust'), 'clean-uninstall.ps1 must clean local signing trust');
    assert.ok(cr.includes('StadiaRumbleWin10Bridge') && cr.includes('CurrentVersion\\Run'), 'clean-uninstall.ps1 must remove Win10 autorun entry');
    assert.ok(cr.includes("'PreferredBrowser'"), 'clean-uninstall.ps1 must clear PreferredBrowser so the browser chooser opens on next launch');
  });

  it('omits removed Bluetooth shutoff metadata from /api/dumps', async () => {
    const res = await fetch(`${BASE}/api/dumps`);
    assert.equal(res.status, 200);
    const data = await res.json();
    assert.equal(data.ok, true);
    assert.ok(!data.text.includes('BtShutoffMode:'));
    assert.ok(!data.text.includes('BtAdapterId:'));
    assert.ok(!data.text.includes('Idle Shutoff:'));
  });

  it('caps motor gain sliders at 100% and uses WebHID-first descriptor inspection', () => {
    const bundlePath = path.join(ROOT, 'app', 'web', 'assets', 'index-mhWg61YL.js');
    const js = fs.readFileSync(bundlePath, 'utf8');
    const html = fs.readFileSync(path.join(ROOT, 'app', 'web', 'index.html'), 'utf8');
    assert.ok(!js.includes('max:150,value:M.strongGainPct'), 'strongGainPct slider must not allow 150%');
    assert.ok(!js.includes('max:150,value:M.weakGainPct'), 'weakGainPct slider must not allow 150%');
    assert.ok(js.includes('max:100,value:Math.max(0,Math.min(100,M.strongGainPct))'), 'strongGainPct slider must cap at 100%');
    assert.ok(js.includes('max:100,value:Math.max(0,Math.min(100,M.weakGainPct))'), 'weakGainPct slider must cap at 100%');
    assert.ok(js.includes('HID-дескриптор:'), 'USB descriptor reader must inspect WebHID descriptor metadata');
    assert.ok(js.includes('{usagePage:1,usage:5}'), 'WebHID filters must include generic gamepad usage');
    assert.ok(!js.includes('Windows 11 UMDF2 v1.1.1'), 'Header badge must say Windows 10/11 x64');
    assert.ok(!js.includes('Windows 11 UMDF2 v1.2.6'), 'Header badge must say Windows 10/11 x64');
    assert.ok(js.includes('Windows 10/11 x64 UMDF2 v1.2.6'), 'Header badge must be updated to Windows 10/11 x64 v1.2.6');
    assert.ok(js.includes('!window.__STADIA_LOCAL_APP__&&'), 'Archive download buttons must be hidden inside the downloaded local studio');
    assert.ok(!js.includes('(Windows 11 x64)'), 'Archive panel must say (Windows 10/11 x64)');
    assert.ok(!js.includes('Стан WebUSB-сесії та дескриптор'), 'Descriptor card title must reference WebHID/USB');
    assert.ok(js.includes('win10MacroBridge'), 'Web Studio UI must include win10MacroBridge toggle');
    assert.ok(js.includes('clearly-white') && js.includes('wasabi') && js.includes('just-black') && js.includes('founders-edition') && js.includes('launch-team-2019'), 'Web Studio UI must include all 5 official Stadia color editions');
    assert.ok(js.includes('stadia_rumble_slot_colors_v1') && js.includes('srAutoDetectColor'), 'Web Studio UI must persist per-slot controller colors and provide Auto-Detect');
    assert.ok(js.includes('Режим Windows 10: авто-трей при підключенні геймпада') && js.includes('Режим Windows 11: повністю автономні драйверні макроси'), 'Macros & Turbo tab must dynamically switch guides between Windows 10 auto-tray and Windows 11 autonomous mode');
    assert.ok(js.includes('C:\\\\StadiaRumble\\\\') && js.includes('inSafePath'), 'Macros & Turbo tab must instruct Win10 users to extract to C:\\StadiaRumble\\ and warn on Downloads/Temp');
    assert.ok(!js.includes('(0,w.jsxDEV)(()=>{'), 'Bundle must not wrap Couch Mouse IIFE inside w.jsxDEV(...)');
    assert.ok(js.includes('couchMouseEnabled') && js.includes('couchCloseOnlyInMouse') && js.includes('couchToggleMask') && js.includes('couchCloseMask'), 'Web Studio UI must include customizable Couch Mouse Mode & guarded Alt+F4');
    assert.ok(js.includes('srEvalStickCurve') && js.includes('stickAntiDeadzonePct') && js.includes('Circularity'), 'Web Studio UI must include Stick Response Curves, Anti-Deadzone, Circularity Test & live visualizer');
    assert.ok(js.includes('sr-e2-workbench') && js.includes('sr-e2-sticky') && js.includes('runDriftScan') && js.includes('undoDriftFix'), 'WebHID / 0xE2 tab must render sticky side-by-side workbench and 1-click drift analyzer/auto-fix');
    const css = fs.readFileSync(path.join(ROOT, 'app', 'web', 'assets', 'index-CEmT5xFW.css'), 'utf8');
    assert.ok(css.includes('.sr-e2-workbench') && css.includes('.sr-e2-sticky'), 'Stylesheet must define .sr-e2-workbench and .sr-e2-sticky for side-by-side pinned visualizer');
    assert.ok(js.includes('new Uint8Array(15)'), 'WebHID 0xE3 macro write must use 15-byte Couch Mouse payload');
    assert.ok(html.includes('index-mhWg61YL.js?v='), 'index.html must include cache-busting query string');
  });

  it('persists controller color themes independently per XInput slot #1..#4 with auto-detect', async () => {
    const noAuth = await fetch(`${BASE}/api/slot-color`, {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ slot: 0, theme: 'wasabi' }),
    });
    assert.equal(noAuth.status, 403);

    const token = await getToken();
    const headers = { 'Content-Type': 'application/json', 'X-Stadia-Token': token };

    const bad = await fetch(`${BASE}/api/slot-color`, {
      method: 'POST',
      headers,
      body: JSON.stringify({ slot: 0, theme: 'neon-pink' }),
    });
    assert.equal(bad.status, 400);

    const r0 = await (await fetch(`${BASE}/api/slot-color`, {
      method: 'POST',
      headers,
      body: JSON.stringify({ slot: 0, theme: 'wasabi' }),
    })).json();
    assert.equal(r0.ok, true);
    assert.equal(r0.slot, 0);
    assert.equal(r0.theme, 'wasabi');

    const r1 = await (await fetch(`${BASE}/api/slot-color`, {
      method: 'POST',
      headers,
      body: JSON.stringify({ slot: 1, theme: 'launch-team-2019' }),
    })).json();
    assert.equal(r1.ok, true);
    assert.equal(r1.slot, 1);
    assert.equal(r1.slotColors['0'], 'wasabi');
    assert.equal(r1.slotColors['1'], 'launch-team-2019');

    const rAuto = await (await fetch(`${BASE}/api/slot-color`, {
      method: 'POST',
      headers,
      body: JSON.stringify({ slot: 2, auto: true, descriptor: 'Google Stadia Controller Founders Night Blue' }),
    })).json();
    assert.equal(rAuto.ok, true);
    assert.equal(rAuto.autoDetected, true);
    assert.equal(rAuto.theme, 'founders-edition');

    const status = await (await fetch(`${BASE}/api/status`)).json();
    assert.equal(status.slotColors['0'], 'wasabi');
    assert.equal(status.slotColors['1'], 'launch-team-2019');
    assert.equal(status.slotColors['2'], 'founders-edition');
    assert.equal(status.slotColors['3'], 'clearly-white');

    // Restore default slot colors
    for (let s = 0; s < 4; s += 1) {
      await fetch(`${BASE}/api/slot-color`, {
        method: 'POST',
        headers,
        body: JSON.stringify({ slot: s, theme: 'clearly-white' }),
      });
    }
  });

  it('persists and clamps Couch Mouse Mode settings via /api/macros', async () => {
    const token = await getToken();
    const headers = { 'Content-Type': 'application/json', 'X-Stadia-Token': token };

    const res = await fetch(`${BASE}/api/macros`, {
      method: 'POST',
      headers,
      body: JSON.stringify({
        couchMouseEnabled: true,
        couchCloseOnlyInMouse: true,
        couchBlockXInput: true,
        couchToggleMask: 0x0C00,
        couchCloseMask: 0x0310,
        mouseLeftBtn: 1,
        mouseRightBtn: 2,
        mouseMiddleBtn: 6,
        mouseSlowBtn: 13,
        mouseSpeedPct: 999,
        couchScrollInvert: true,
        couchSwapSticks: true,
        couchHoldMode: 2,
      }),
    });
    assert.equal(res.status, 200);
    const body = await res.json();
    assert.equal(body.ok, true);
    assert.equal(body.macros.couchMouseEnabled, true);
    assert.equal(body.macros.couchCloseOnlyInMouse, true);
    assert.equal(body.macros.couchToggleMask, 0x0C00);
    assert.equal(body.macros.couchCloseMask, 0x0310);
    assert.equal(body.macros.mouseMiddleBtn, 6);
    assert.equal(body.macros.mouseSpeedPct, 200);
    assert.equal(body.macros.couchHoldMode, 2);

    const status = await (await fetch(`${BASE}/api/status`)).json();
    assert.equal(status.macros.couchCloseOnlyInMouse, true);
    assert.equal(status.macros.mouseMiddleBtn, 6);
    assert.equal(status.macros.mouseSpeedPct, 200);
    assert.equal(typeof status.telemetry.mouseModeActive, 'boolean');

    // Restore Couch Mouse defaults
    await fetch(`${BASE}/api/macros`, {
      method: 'POST',
      headers,
      body: JSON.stringify({
        couchMouseEnabled: true,
        couchCloseOnlyInMouse: true,
        couchBlockXInput: true,
        couchToggleMask: 0x0C00,
        couchCloseMask: 0x0310,
        mouseLeftBtn: 1,
        mouseRightBtn: 2,
        mouseMiddleBtn: 10,
        mouseSlowBtn: 13,
        mouseSpeedPct: 100,
        couchScrollInvert: false,
        couchSwapSticks: false,
        couchHoldMode: 0,
      }),
    });
  });
});

