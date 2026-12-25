import crypto from 'node:crypto';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import express from 'express';
import JSZip from 'jszip';

const __filename = fileURLToPath(import.meta.url);
const __dirname = path.dirname(__filename);

const PORT = Number(process.env.PORT) || 3000;
const HOST = '0.0.0.0';
const WEB_DIR = path.join(__dirname, 'app', 'web');
const INDEX_PATH = path.join(WEB_DIR, 'index.html');

const API_TOKEN = crypto.randomBytes(16).toString('hex');

function clampInt(value, min, max, fallback) {
  const num = Number(value);
  if (!Number.isFinite(num)) return fallback;
  const intVal = Math.trunc(num);
  if (intVal < min) return min;
  if (intVal > max) return max;
  return intVal;
}

const VALID_LANGS = new Set(['uk', 'en', 'de', 'ru']);
const VALID_THEMES = new Set([
  'clearly-white',
  'wasabi',
  'just-black',
  'founders-edition',
  'launch-team-2019',
]);
const VALID_MACRO_ACTIONS = new Set([
  'none',
  'play_pause',
  'win_prtsc',
  'f12',
  'win_g',
  'win_alt_g',
  'next_track',
  'volume_mute',
  'custom',
]);

function normalizeTheme(raw) {
  const s = typeof raw === 'string' ? raw.trim().toLowerCase() : '';
  return VALID_THEMES.has(s) ? s : 'clearly-white';
}

function detectThemeFromDescriptor(idOrSerial) {
  const str = String(idOrSerial || '').toLowerCase();
  if (!str) return null;
  if (str.includes('wasabi') || str.includes('mint')) return 'wasabi';
  if (str.includes('black') || str.includes('obsidian')) return 'just-black';
  if (str.includes('founder') || str.includes('blue') || str.includes('navy')) return 'founders-edition';
  if (str.includes('launch') || str.includes('clear') || str.includes('team') || str.includes('polycarbonate')) {
    return 'launch-team-2019';
  }
  if (str.includes('white') || str.includes('premiere')) return 'clearly-white';
  return null;
}

const TURBO_BTN_NAMES = ['A', 'B', 'X', 'Y', 'L1', 'R1', 'L2', 'R2', 'LS', 'RS'];

function formatTurboMask(mask) {
  const clean = mask & 0x03ff;
  if (clean === 0) return 'none';
  const active = [];
  for (let i = 0; i < TURBO_BTN_NAMES.length; i += 1) {
    if ((clean & (1 << i)) !== 0) {
      active.push(TURBO_BTN_NAMES[i]);
    }
  }
  return active.join(', ');
}

const state = {
  lang: 'en',
  slot: 0,
  autoSlot: true,
  slotWireless: false,
  connectedSlotsMask: 0,
  wirelessSlotsMask: 0,
  slotColors: {
    '0': 'clearly-white',
    '1': 'clearly-white',
    '2': 'clearly-white',
    '3': 'clearly-white',
  },
  detectedTheme: '',
  winBleBatteryPct: -1,
  winBatterySource: 'unknown',
  rumbleStopTimer: null,
  logLines: [
    `[${new Date().toISOString()}] StadiaRumble Studio Node.js bridge initialized (Linux/Web runtime)`,
  ],
  gamepad: {
    connected: false,
    lx: 0,
    ly: 0,
    rx: 0,
    ry: 0,
    l2: 0,
    r2: 0,
    buttons: 0,
    assistant: false,
    capture: false,
  },
  telemetry: {
    connected: false,
    isBluetooth: false,
    rumbleFailed: false,
    driverError: 0,
    rumbleError: 0,
    rumbleWrites: 0,
    rumbleFailures: 0,
    strongByte: 0,
    weakByte: 0,
    lastLatencyMs: 0,
    batteryPct: 255,
    batterySource: 'unknown',
    charging: false,
    measuredHz: 0,
    avgGapMs: 0,
    maxGapMs: 0,
    spikes: 0,
    turboToggleSeq: 0,
    bleGattStatus: 0,
    mouseModeActive: false,
    mouseFeatureSupported: false,
    rawHex: '',
  },
  config: {
    strongGainPct: 100,
    weakGainPct: 100,
    stickDeadzonePct: 0,
    stickAntiDeadzonePct: 0,
    stickCurve: 0,
    stickCurveLevel: 4,
    triggerDeadzonePct: 0,
    triggerMaxPct: 100,
    bleIntervalMs: 40,
    blePostAckGapMs: 12,
    bleMinDelta: 8,
    swapSticks: false,
    invertLy: false,
    invertRy: false,
    turboEnabled: true,
    turboHoldMode: false,
    turboHz: 12,
    turboMask: 0,
  },
  macros: {
    macrosEnabled: true,
    win10MacroBridge: false,
    isWin11: true,
    dpadCombos: true,
    assistAction: 'play_pause',
    captureAction: 'win_prtsc',
    customModMask: 0,
    customHidUsage: 0x44,
    couchMouseEnabled: true,
    couchCloseOnlyInMouse: true,
    couchBlockXInput: true,
    couchToggleMask: 0x0c00,
    couchCloseMask: 0x0310,
    mouseLeftBtn: 1,
    mouseRightBtn: 2,
    mouseMiddleBtn: 10,
    mouseBackBtn: 3,
    mouseForwardBtn: 4,
    mouseSlowBtn: 7,
    mouseSpeedPct: 100,
    couchScrollInvert: false,
    couchSwapSticks: false,
    couchHoldMode: 0,
    win10AutoStart: false,
    win10TrayAutoStartMode: 'task',
    win10TrayDelaySec: 0,
    win10TrayNotifyMode: 'once',
    win10TrayAlwaysVisible: false,
    exePath: '',
    inSafePath: true,
  },
};

function addLog(msg) {
  const clean = String(msg ?? '').replace(/[\r\n\0]/g, ' ');
  const line = `[${new Date().toISOString()}] ${clean}`;
  state.logLines.push(line);
  if (state.logLines.length > 100) {
    state.logLines.shift();
  }
}

function safeTokenEquals(a, b) {
  if (typeof a !== 'string' || typeof b !== 'string') return false;
  const bufA = Buffer.from(a, 'utf8');
  const bufB = Buffer.from(b, 'utf8');
  if (bufA.length !== bufB.length) return false;
  return crypto.timingSafeEqual(bufA, bufB);
}

function validateToken(req, res) {
  const headerToken = req.get('X-Stadia-Token');
  const queryToken = typeof req.query.token === 'string' ? req.query.token : '';
  if (safeTokenEquals(headerToken, API_TOKEN) || safeTokenEquals(queryToken, API_TOKEN)) {
    return true;
  }
  res.status(403).json({
    ok: false,
    error: 'Forbidden: Invalid or missing X-Stadia-Token',
  });
  return false;
}

function buildStatusPayload() {
  return {
    desktop: true,
    lang: state.lang,
    slot: state.slot,
    autoSlot: state.autoSlot,
    slotWireless: state.slotWireless,
    connectedSlotsMask: state.connectedSlotsMask,
    wirelessSlotsMask: state.wirelessSlotsMask,
    slotColors: { ...state.slotColors },
    detectedTheme: state.detectedTheme,
    gamepad: {
      connected: state.gamepad.connected,
      id: `Google Stadia Controller (XInput #${state.slot + 1})`,
      lx: state.gamepad.lx,
      ly: state.gamepad.ly,
      rx: state.gamepad.rx,
      ry: state.gamepad.ry,
      l2: state.gamepad.l2,
      r2: state.gamepad.r2,
      buttons: state.gamepad.buttons,
      assistant: state.gamepad.assistant,
      capture: state.gamepad.capture,
    },
    telemetry: {
      ...state.telemetry,
      turboMask: state.config.turboMask,
    },
    config: { ...state.config },
    macros: { ...state.macros },
  };
}

function buildDiagnosticDumpText() {
  const cfg = state.config;
  const tel = state.telemetry;
  return [
    '==========================================================',
    '  STADIA RUMBLE DIAGNOSTIC LOG (v1.2.6)',
    '==========================================================',
    `Timestamp: ${new Date().toISOString()}`,
    `Runtime:   Node.js ${process.version} (${process.platform}/${process.arch})`,
    '',
    '--- XInput & Polling ---',
    `Active Slot:   #${state.slot + 1} (Connected=${state.gamepad.connected})`,
    `Polling Rate:  ${tel.measuredHz.toFixed(1)} Hz`,
    `Input Gap:     avg=${tel.avgGapMs.toFixed(2)} ms, max=${tel.maxGapMs.toFixed(2)} ms, spikes(>45ms)=${tel.spikes}`,
    '',
    '--- Driver Feature Report (0xE1) ---',
    `Transport:      ${tel.isBluetooth ? 'Bluetooth LE' : 'Web / Browser Gamepad Bridge'}`,
    `WriteLatencyMs: ${tel.lastLatencyMs} ms`,
    `RumbleFailed:   ${tel.rumbleFailed}`,
    `DriverError:    0x${tel.driverError.toString(16).padStart(8, '0').toUpperCase()}`,
    `RumbleError:    0x${tel.rumbleError.toString(16).padStart(8, '0').toUpperCase()}`,
    `RumbleWrites:   ${tel.rumbleWrites}`,
    `RumbleFailures: ${tel.rumbleFailures}`,
    `Motors (0-255): Strong=${tel.strongByte}, Weak=${tel.weakByte}`,
    '',
    '--- Driver Settings (0xE2) & Power ---',
    `Motors Gain:    Strong=${cfg.strongGainPct}%, Weak=${cfg.weakGainPct}%`,
    `Deadzones:      Stick=${cfg.stickDeadzonePct}% (AntiDZ=${cfg.stickAntiDeadzonePct}%), Trigger=${cfg.triggerDeadzonePct}%..${cfg.triggerMaxPct}%`,
    `Stick Curve:    Type=${cfg.stickCurve}, Level=${cfg.stickCurveLevel}/7`,
    `Flags:          SwapSticks=${cfg.swapSticks}, InvertLY=${cfg.invertLy}, InvertRY=${cfg.invertRy}`,
    `BLE Pacing:     Interval=${cfg.bleIntervalMs}ms, PostAckGap=${cfg.blePostAckGapMs}ms, MinDelta=${cfg.bleMinDelta}`,
    `Turbo:          Enabled=${cfg.turboEnabled}, Hold=${cfg.turboHoldMode}, Hz=${cfg.turboHz}, Mask=${formatTurboMask(cfg.turboMask)}`,
    '',
    '--- Session Event Log ---',
    ...state.logLines,
  ].join('\n');
}

let cachedIndexHtml = '';
let cachedIndexMtimeMs = -1;

function sendInjectedIndex(res) {
  const stat = fs.statSync(INDEX_PATH);
  if (stat.mtimeMs !== cachedIndexMtimeMs || !cachedIndexHtml) {
    cachedIndexHtml = fs.readFileSync(INDEX_PATH, 'utf8');
    cachedIndexMtimeMs = stat.mtimeMs;
  }
  const tokenScript =
    `<script>` +
    `window.__STADIA_TOKEN__=${JSON.stringify(API_TOKEN)};` +
    `(function(){` +
    `  var origFetch=window.fetch;` +
    `  window.fetch=function(url,init){` +
    `    init=init||{};` +
    `    init.headers=init.headers||{};` +
    `    var u=typeof url==='string'?url:(url&&url.url?url.url:'');` +
    `    if(u.indexOf('/api/')>=0){` +
    `      if(init.headers instanceof Headers){` +
    `        init.headers.set('X-Stadia-Token',window.__STADIA_TOKEN__);` +
    `      }else if(Array.isArray(init.headers)){` +
    `        init.headers.push(['X-Stadia-Token',window.__STADIA_TOKEN__]);` +
    `      }else{` +
    `        init.headers['X-Stadia-Token']=window.__STADIA_TOKEN__;` +
    `      }` +
    `    }` +
    `    return origFetch.apply(this,arguments);` +
    `  };` +
    `})();` +
    `</script>`;

  const html = cachedIndexHtml.replace('</head>', `${tokenScript}</head>`);
  res.setHeader('Cache-Control', 'no-store, no-cache, must-revalidate');
  res.type('text/html; charset=utf-8').send(html);
}

const app = express();
app.disable('x-powered-by');
app.use((_req, res, next) => {
  res.setHeader('X-Content-Type-Options', 'nosniff');
  res.setHeader('Referrer-Policy', 'no-referrer');
  res.setHeader('Permissions-Policy', 'camera=(), microphone=(), geolocation=()');
  next();
});
app.use(express.json({ limit: '256kb' }));
app.use((err, _req, res, next) => {
  if (err && err.type === 'entity.parse.failed') {
    res.status(400).json({ ok: false, error: 'Invalid JSON request body' });
    return;
  }
  if (err && err.type === 'entity.too.large') {
    res.status(413).json({ ok: false, error: 'Request payload too large' });
    return;
  }
  next(err);
});

app.get('/api/health', (_req, res) => {
  res.setHeader('Cache-Control', 'no-store');
  res.json({
    ok: true,
    version: '1.2.6',
    uptimeSec: Math.floor(process.uptime()),
  });
});

app.get('/api/status', (_req, res) => {
  res.setHeader('Cache-Control', 'no-store');
  res.json(buildStatusPayload());
});

app.post('/api/closing', (_req, res) => {
  res.setHeader('Cache-Control', 'no-store');
  res.json({ ok: true });
});

app.post('/api/config', (req, res) => {
  if (!validateToken(req, res)) return;
  const body = req.body && typeof req.body === 'object' ? req.body : {};
  const c = state.config;

  c.strongGainPct = clampInt(body.strongGainPct, 0, 100, c.strongGainPct);
  c.weakGainPct = clampInt(body.weakGainPct, 0, 100, c.weakGainPct);
  c.stickDeadzonePct = clampInt(body.stickDeadzonePct, 0, 25, c.stickDeadzonePct);
  c.stickAntiDeadzonePct = clampInt(body.stickAntiDeadzonePct, 0, 25, c.stickAntiDeadzonePct);
  c.stickCurve = clampInt(body.stickCurve, 0, 3, c.stickCurve);
  c.stickCurveLevel = clampInt(body.stickCurveLevel, 0, 7, c.stickCurveLevel);
  c.triggerDeadzonePct = clampInt(body.triggerDeadzonePct, 0, 20, c.triggerDeadzonePct);
  c.triggerMaxPct = clampInt(body.triggerMaxPct, 30, 100, c.triggerMaxPct);
  c.bleIntervalMs = clampInt(body.bleIntervalMs, 15, 100, c.bleIntervalMs);
  c.blePostAckGapMs = clampInt(body.blePostAckGapMs, 0, 30, c.blePostAckGapMs);
  c.bleMinDelta = clampInt(body.bleMinDelta, 0, 20, c.bleMinDelta);
  if (typeof body.swapSticks === 'boolean') c.swapSticks = body.swapSticks;
  if (typeof body.invertLy === 'boolean') c.invertLy = body.invertLy;
  if (typeof body.invertRy === 'boolean') c.invertRy = body.invertRy;
  if (typeof body.turboEnabled === 'boolean') c.turboEnabled = body.turboEnabled;
  if (typeof body.turboHoldMode === 'boolean') c.turboHoldMode = body.turboHoldMode;
  c.turboHz = clampInt(body.turboHz, 5, 25, c.turboHz);
  if (body.turboMask !== undefined) {
    c.turboMask = clampInt(body.turboMask, 0, 0x03ff, c.turboMask) & 0x03ff;
  }
  addLog(
    `[0xE2] Strong=${c.strongGainPct}%, Weak=${c.weakGainPct}%, DZ=${c.stickDeadzonePct}%, ADZ=${c.stickAntiDeadzonePct}%, Curve=${c.stickCurve}/${c.stickCurveLevel}, BLE=${c.bleIntervalMs}ms, Turbo=${formatTurboMask(c.turboMask)}`,
  );
  res.json({ ok: true, driverSaved: true, error: 0 });
});

app.post('/api/macros', (req, res) => {
  if (!validateToken(req, res)) return;
  const body = req.body && typeof req.body === 'object' ? req.body : {};
  const m = state.macros;

  if (typeof body.macrosEnabled === 'boolean') m.macrosEnabled = body.macrosEnabled;
  if (typeof body.win10MacroBridge === 'boolean') m.win10MacroBridge = body.win10MacroBridge;
  if (typeof body.dpadCombos === 'boolean') m.dpadCombos = body.dpadCombos;
  if (typeof body.assistAction === 'string' && VALID_MACRO_ACTIONS.has(body.assistAction.trim())) {
    m.assistAction = body.assistAction.trim();
  }
  if (typeof body.captureAction === 'string' && VALID_MACRO_ACTIONS.has(body.captureAction.trim())) {
    m.captureAction = body.captureAction.trim();
  }
  if (body.customModMask !== undefined) {
    m.customModMask = clampInt(body.customModMask, 0, 7, m.customModMask) & 0x07;
  }
  if (body.customHidUsage !== undefined) {
    m.customHidUsage = clampInt(body.customHidUsage, 0x04, 0x73, m.customHidUsage);
  }
  if (typeof body.couchMouseEnabled === 'boolean') m.couchMouseEnabled = body.couchMouseEnabled;
  if (typeof body.couchCloseOnlyInMouse === 'boolean') m.couchCloseOnlyInMouse = body.couchCloseOnlyInMouse;
  if (typeof body.couchBlockXInput === 'boolean') m.couchBlockXInput = body.couchBlockXInput;
  if (body.couchToggleMask !== undefined) {
    m.couchToggleMask = clampInt(body.couchToggleMask, 0, 0x3fff, m.couchToggleMask) & 0x3fff;
  }
  if (body.couchCloseMask !== undefined) {
    m.couchCloseMask = clampInt(body.couchCloseMask, 0, 0x3fff, m.couchCloseMask) & 0x3fff;
  }
  if (body.mouseLeftBtn !== undefined) m.mouseLeftBtn = clampInt(body.mouseLeftBtn, 0, 14, m.mouseLeftBtn);
  if (body.mouseRightBtn !== undefined) m.mouseRightBtn = clampInt(body.mouseRightBtn, 0, 14, m.mouseRightBtn);
  if (body.mouseMiddleBtn !== undefined) m.mouseMiddleBtn = clampInt(body.mouseMiddleBtn, 0, 14, m.mouseMiddleBtn);
  if (body.mouseBackBtn !== undefined) m.mouseBackBtn = clampInt(body.mouseBackBtn, 0, 14, m.mouseBackBtn);
  if (body.mouseForwardBtn !== undefined) m.mouseForwardBtn = clampInt(body.mouseForwardBtn, 0, 14, m.mouseForwardBtn);
  if (body.mouseSlowBtn !== undefined) m.mouseSlowBtn = clampInt(body.mouseSlowBtn, 0, 14, m.mouseSlowBtn);
  if (body.mouseSpeedPct !== undefined) m.mouseSpeedPct = clampInt(body.mouseSpeedPct, 20, 200, m.mouseSpeedPct);
  if (typeof body.couchScrollInvert === 'boolean') m.couchScrollInvert = body.couchScrollInvert;
  if (typeof body.couchSwapSticks === 'boolean') m.couchSwapSticks = body.couchSwapSticks;
  if (body.couchHoldMode !== undefined) m.couchHoldMode = clampInt(body.couchHoldMode, 0, 2, m.couchHoldMode);
  if (typeof body.win10TrayAutoStartMode === 'string') {
    const mode = body.win10TrayAutoStartMode.trim().toLowerCase();
    if (mode === 'task' || mode === 'run' || mode === 'off') {
      m.win10TrayAutoStartMode = mode;
    }
  }
  if (body.win10TrayDelaySec !== undefined) {
    m.win10TrayDelaySec = clampInt(body.win10TrayDelaySec, 0, 120, m.win10TrayDelaySec);
  }
  if (typeof body.win10TrayNotifyMode === 'string') {
    const nMode = body.win10TrayNotifyMode.trim().toLowerCase();
    if (nMode === 'off' || nMode === 'once' || nMode === 'always') {
      m.win10TrayNotifyMode = nMode;
    }
  }
  if (typeof body.win10TrayAlwaysVisible === 'boolean') {
    m.win10TrayAlwaysVisible = body.win10TrayAlwaysVisible;
  }

  addLog('[0xE3] Macros & Couch Mouse updated in session.');
  res.json({ ok: true, driverSaved: true, error: 0, macros: { ...m } });
});

app.post('/api/rumble', (req, res) => {
  if (!validateToken(req, res)) return;
  const body = req.body && typeof req.body === 'object' ? req.body : {};
  const strong = clampInt(body.strong, 0, 100, 0);
  const weak = clampInt(body.weak, 0, 100, 0);
  const durationMs = clampInt(body.durationMs, 0, 12000, 1400);

  state.telemetry.strongByte = Math.round((strong * 255) / 100);
  state.telemetry.weakByte = Math.round((weak * 255) / 100);
  state.telemetry.rumbleWrites += 1;
  state.telemetry.lastLatencyMs = 12;

  if (state.rumbleStopTimer) {
    clearTimeout(state.rumbleStopTimer);
    state.rumbleStopTimer = null;
  }
  if (durationMs > 0 && (strong > 0 || weak > 0)) {
    const safeMs = clampInt(durationMs, 80, 12000, 1400);
    state.rumbleStopTimer = setTimeout(() => {
      state.telemetry.strongByte = 0;
      state.telemetry.weakByte = 0;
      state.rumbleStopTimer = null;
    }, safeMs);
  }

  res.json({ ok: true, error: 0 });
});

app.post('/api/slot', (req, res) => {
  if (!validateToken(req, res)) return;
  const body = req.body && typeof req.body === 'object' ? req.body : {};
  const wantAuto = body.auto === true || Number(body.slot) < 0;

  if (wantAuto) {
    state.autoSlot = true;
    state.slot = 0;
  } else {
    state.autoSlot = false;
    state.slot = clampInt(body.slot, 0, 3, 0);
  }
  addLog(`XInput Slot -> #${state.slot + 1}${state.autoSlot ? ' (Auto)' : ''}`);
  res.json({
    ok: true,
    slot: state.slot,
    autoSlot: state.autoSlot,
    slotWireless: state.slotWireless,
    connectedSlotsMask: state.connectedSlotsMask,
    wirelessSlotsMask: state.wirelessSlotsMask,
  });
});

app.post('/api/slot-auto', (req, res) => {
  if (!validateToken(req, res)) return;
  state.autoSlot = true;
  state.slot = 0;
  addLog(`Auto XInput Slot -> #${state.slot + 1}`);
  res.json({
    ok: true,
    slot: state.slot,
    autoSlot: true,
    slotWireless: state.slotWireless,
    connectedSlotsMask: state.connectedSlotsMask,
    wirelessSlotsMask: state.wirelessSlotsMask,
  });
});

app.post('/api/slot-color', (req, res) => {
  if (!validateToken(req, res)) return;
  const body = req.body && typeof req.body === 'object' ? req.body : {};
  const slotIdx = clampInt(body.slot, 0, 3, state.slot);
  const slotKey = String(slotIdx);

  if (body.auto === true) {
    const detected = detectThemeFromDescriptor(body.descriptor || state.gamepad.id);
    if (detected) {
      state.slotColors[slotKey] = detected;
      state.detectedTheme = detected;
      addLog(`Slot #${slotIdx + 1} auto-detected color -> ${detected}`);
    }
    res.json({
      ok: true,
      slot: slotIdx,
      theme: state.slotColors[slotKey] || 'clearly-white',
      autoDetected: Boolean(detected),
      slotColors: { ...state.slotColors },
    });
    return;
  }

  const rawTheme = typeof body.theme === 'string' ? body.theme.trim().toLowerCase() : '';
  if (!VALID_THEMES.has(rawTheme)) {
    res.status(400).json({ ok: false, error: 'Invalid controller color theme' });
    return;
  }
  const cleanTheme = normalizeTheme(rawTheme);
  state.slotColors[slotKey] = cleanTheme;
  addLog(`Slot #${slotIdx + 1} color -> ${cleanTheme}`);
  res.json({
    ok: true,
    slot: slotIdx,
    theme: cleanTheme,
    autoDetected: false,
    slotColors: { ...state.slotColors },
  });
});

app.post('/api/lang', (req, res) => {
  if (!validateToken(req, res)) return;
  const body = req.body && typeof req.body === 'object' ? req.body : {};
  const raw = typeof body.lang === 'string' ? body.lang.trim().toLowerCase() : 'uk';
  state.lang = VALID_LANGS.has(raw) ? raw : 'uk';
  res.json({ ok: true, lang: state.lang });
});

app.get('/api/dumps', (_req, res) => {
  res.setHeader('Cache-Control', 'no-store');
  res.json({ ok: true, text: buildDiagnosticDumpText() });
});

app.get('/api/battery-scan', (_req, res) => {
  res.setHeader('Cache-Control', 'no-store');
  res.json({
    ok: true,
    winBleBatteryPct: state.winBleBatteryPct,
    batterySource: state.winBatterySource,
  });
});

app.post('/api/choose-browser', (req, res) => {
  if (!validateToken(req, res)) return;
  res.json({
    ok: true,
    relaunched: false,
    browser: 'web',
    lang: state.lang,
  });
});

function addDirectoryToZip(zip, absDir, relPrefix) {
  if (!fs.existsSync(absDir)) return;
  for (const entry of fs.readdirSync(absDir, { withFileTypes: true })) {
    if (entry.name === 'node_modules' || entry.name === '.git') continue;
    const absPath = path.join(absDir, entry.name);
    const relPath = relPrefix ? `${relPrefix}/${entry.name}` : entry.name;
    if (entry.isDirectory()) {
      addDirectoryToZip(zip, absPath, relPath);
    } else if (entry.isFile()) {
      zip.file(relPath, fs.readFileSync(absPath));
    }
  }
}

let cachedArchiveKey = '';
let cachedArchiveBuf = null;

function computeArchiveSourceFingerprint() {
  const probePaths = [
    path.join(__dirname, 'server.js'),
    path.join(__dirname, 'package.json'),
    path.join(__dirname, 'archive-assets', 'app', 'StadiaRumbleApp.cs'),
    path.join(__dirname, 'archive-assets', 'driver', 'clean-uninstall.ps1'),
    path.join(__dirname, 'archive-assets', 'clean-uninstall.bat'),
    path.join(__dirname, 'archive-assets', 'verify-integrity.ps1'),
    path.join(__dirname, 'docs', 'ARCHITECTURE.md'),
    path.join(__dirname, 'tests', 'smoke.test.mjs'),
    path.join(__dirname, '.github', 'workflows', 'ci.yml'),
    INDEX_PATH,
  ];
  try {
    const assetsDir = path.join(WEB_DIR, 'assets');
    if (fs.existsSync(assetsDir)) {
      for (const f of fs.readdirSync(assetsDir)) {
        if (f.endsWith('.js') || f.endsWith('.css')) {
          probePaths.push(path.join(assetsDir, f));
        }
      }
    }
  } catch {}
  return probePaths
    .map((p) => {
      try {
        const s = fs.statSync(p);
        return `${path.basename(p)}:${s.mtimeMs}:${s.size}`;
      } catch {
        return `${path.basename(p)}:0`;
      }
    })
    .join('|');
}

function extractEmbeddedSources() {
  try {
    const assetsDir = path.join(WEB_DIR, 'assets');
    const jsFile = fs.readdirSync(assetsDir).find((f) => f.endsWith('.js'));
    if (!jsFile) return [];
    const code = fs.readFileSync(path.join(assetsDir, jsFile), 'utf8');
    let start = code.indexOf('Ne=[{"path":');
    if (start < 0) start = code.indexOf('Ne=[{path:');
    const end = code.indexOf('}],Pe=', start);
    if (start < 0 || end < 0) return [];
    const expr = code.slice(start + 3, end + 2);
    const entries = JSON.parse(expr);
    return Array.isArray(entries) ? entries : [];
  } catch {
    return [];
  }
}

async function handleDownloadArchive(_req, res) {
  try {
    const cacheKey = computeArchiveSourceFingerprint();

    if (cachedArchiveBuf && cachedArchiveKey === cacheKey) {
      res.setHeader('Content-Type', 'application/zip');
      res.setHeader('Content-Disposition', 'attachment; filename="StadiaRumble-v1.2.6-test-archive.zip"');
      res.setHeader('Cache-Control', 'no-store');
      res.send(cachedArchiveBuf);
      return;
    }

    const zip = new JSZip();
    const rootFolder = zip.folder('StadiaRumble-v1.2.6-test');

    // 1. Add embedded driver, workflow, and batch/ps1 files
    const embedded = extractEmbeddedSources();
    for (const item of embedded) {
      if (item && typeof item.path === 'string' && typeof item.content === 'string') {
        rootFolder.file(item.path, item.content);
      }
    }

    // 2. Add current disk workspace files (app/web, server.js, package.json, docs, READMEs, LICENSE)
    const diskTopFiles = [
      'package.json',
      'server.js',
      '.env.example',
      'LICENSE',
      'README.md',
      'README.uk.md',
      'README.de.md',
      'README.ru.md',
      'THIRD_PARTY_NOTICES.md',
      'UPSTREAM_REVISION.txt',
    ];
    for (const fname of diskTopFiles) {
      const fpath = path.join(__dirname, fname);
      if (fs.existsSync(fpath)) {
        rootFolder.file(fname, fs.readFileSync(fpath));
      }
    }
    addDirectoryToZip(rootFolder, path.join(__dirname, 'app', 'web'), 'app/web');
    // Ensure the downloaded studio never shows the archive download button even if opened directly.
    if (fs.existsSync(INDEX_PATH)) {
      const localHtml = fs
        .readFileSync(INDEX_PATH, 'utf8')
        .replace(
          '</head>',
          '<style>#studio-download-archive-btn,[data-download-archive]{display:none!important;}</style><script>window.__STADIA_LOCAL_APP__=true;</script></head>',
        );
      rootFolder.file('app/web/index.html', localHtml);
    }
    addDirectoryToZip(rootFolder, path.join(__dirname, 'docs'), 'docs');
    addDirectoryToZip(rootFolder, path.join(__dirname, 'tests'), 'tests');
    const ciYmlPath = path.join(__dirname, '.github', 'workflows', 'ci.yml');
    if (fs.existsSync(ciYmlPath)) {
      rootFolder.file('.github/workflows/ci.yml', fs.readFileSync(ciYmlPath));
    }
    addDirectoryToZip(rootFolder, path.join(__dirname, 'archive-assets'), '');

    const checksumLines = [];
    const archivePrefix = 'StadiaRumble-v1.2.6-test/';
    const fileEntries = Object.keys(zip.files)
      .filter((name) => !zip.files[name].dir && name.startsWith(archivePrefix) && !name.endsWith('SHA256SUMS.txt'))
      .sort();
    for (const fullName of fileEntries) {
      const content = await zip.file(fullName).async('nodebuffer');
      const digest = crypto.createHash('sha256').update(content).digest('hex');
      checksumLines.push(`${digest}  ${fullName.slice(archivePrefix.length)}`);
    }
    rootFolder.file('SHA256SUMS.txt', `${checksumLines.join('\n')}\n`);

    const buf = await zip.generateAsync({
      type: 'nodebuffer',
      compression: 'DEFLATE',
      compressionOptions: { level: 6 },
    });

    cachedArchiveKey = cacheKey;
    cachedArchiveBuf = buf;

    addLog(`Test archive generated (${buf.length} bytes)`);
    res.setHeader('Content-Type', 'application/zip');
    res.setHeader('Content-Disposition', 'attachment; filename="StadiaRumble-v1.2.6-test-archive.zip"');
    res.setHeader('Cache-Control', 'no-store');
    res.send(buf);
  } catch (err) {
    res.status(500).json({ ok: false, error: err?.message || 'Archive generation failed' });
  }
}

app.get('/api/download-archive', handleDownloadArchive);
app.get('/StadiaRumble-v1.2.6-win-x64.zip', handleDownloadArchive);

app.get(['/', '/index.html'], (_req, res) => {
  sendInjectedIndex(res);
});

app.use(
  express.static(WEB_DIR, {
    index: false,
    setHeaders: (res) => {
      res.setHeader('Cache-Control', 'no-store, no-cache, must-revalidate');
    },
  }),
);

app.use((_req, res) => {
  sendInjectedIndex(res);
});

const server = app.listen(PORT, HOST, () => {
  console.log(`StadiaRumble Studio running at http://${HOST}:${PORT}`);
});

function gracefulShutdown(signal) {
  if (state.rumbleStopTimer) {
    clearTimeout(state.rumbleStopTimer);
    state.rumbleStopTimer = null;
  }
  console.log(`Received ${signal}, shutting down StadiaRumble Studio...`);
  server.close(() => {
    process.exit(0);
  });
  setTimeout(() => process.exit(0), 3000).unref();
}

process.on('SIGTERM', () => gracefulShutdown('SIGTERM'));
process.on('SIGINT', () => gracefulShutdown('SIGINT'));
