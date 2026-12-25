// Stadia protocol: translates the controller's input reports to Xbox controls
// and rumble to its output report. The transports (usb.c, bluetooth.c) carry
// the reports.

#include "winstadia.h"

// Stadia input report layout:
//   [0] report ID (0x03)
//   [1] d-pad hat: 0 = up, clockwise to 7 = up-left, 8 = released
//   [2] RS click, Options, Menu, Stadia, R2, L2, Assistant, Capture (bit 7..0)
//   [3] -, A, B, X, Y, L1, R1, LS click (bit 7..0)
//   [4..8] left X, left Y, right X, right Y: centered at 128, Y grows downwards
//   [8..10] L2, R2 analog
#define STADIA_INPUT_REPORT_ID 0x03
#define STADIA_INPUT_REPORT_LEN 10
#define STADIA_HAT_RELEASED 8

#define STADIA_B2_RS 0x80
#define STADIA_B2_OPTIONS 0x40
#define STADIA_B2_MENU 0x20
#define STADIA_B2_STADIA 0x10
#define STADIA_B2_ASSISTANT 0x02
#define STADIA_B2_CAPTURE 0x01

#define STADIA_B3_A 0x40
#define STADIA_B3_B 0x20
#define STADIA_B3_X 0x10
#define STADIA_B3_Y 0x08
#define STADIA_B3_L1 0x04
#define STADIA_B3_R1 0x02
#define STADIA_B3_LS 0x01

// Xbox controls, as laid out in PAD_CONTROLS_LEN:
//   [0..8] left X, left Y, right X, right Y: 16 bit little endian, centered
//          at 0x8000, Y grows downwards
//   [8..12] left, right trigger: 10 bit little endian
//   [12] d-pad hat: 1 = up, clockwise to 8 = up-left, 0 = released
//   [13] Menu, View, RB, LB, Y, X, B, A (bit 7..0)
//   [14] RS click, LS click (bit 1..0)
//   [15] Xbox button
#define XBOX_B13_MENU 0x80
#define XBOX_B13_VIEW 0x40
#define XBOX_B13_RB 0x20
#define XBOX_B13_LB 0x10
#define XBOX_B13_Y 0x08
#define XBOX_B13_X 0x04
#define XBOX_B13_B 0x02
#define XBOX_B13_A 0x01

#define XBOX_B14_RS 0x02
#define XBOX_B14_LS 0x01

#define BIT(source, mask, target) (((source) & (mask)) ? (target) : 0)

#define RUMBLE_STOP_RETRY_INITIAL_MS 80
#define RUMBLE_STOP_RETRY_MAX_MS 500
#define RUMBLE_STOP_RETRY_MAX_ATTEMPTS 30
#define RUMBLE_STOP_PARK_WAKE_COOLDOWN_MS 10000
#define RUMBLE_STOP_PARK_WAKE_MAX 2
#define RUMBLE_NONZERO_RETRY_INITIAL_MS 150
#define RUMBLE_NONZERO_RETRY_MAX_MS 1200
#define RUMBLE_NONZERO_RETRY_MAX_ATTEMPTS 5
#define RUMBLE_SHUTDOWN_STOP_WAIT_MS 350
#define RUMBLE_THREAD_JOIN_TIMEOUT_MS 2000

static VOID
PutUshort(UCHAR *Target, ULONG Value)
{
    Target[0] = (UCHAR)Value;
    Target[1] = (UCHAR)(Value >> 8);
}

VOID
StadiaInitDefaultSettings(PDEVICE_CONTEXT Context)
{
    Context->Settings.StrongGainPct = 100;
    Context->Settings.WeakGainPct = 100;
    Context->Settings.StickDeadzonePct = 0;
    Context->Settings.StickAntiDeadzonePct = 0;
    Context->Settings.TriggerDeadzonePct = 0;
    Context->Settings.TriggerMaxPct = 100;
    Context->Settings.BleIntervalMs = 40;
    Context->Settings.BlePostAckGapMs = 12;
    Context->Settings.BleMinDelta = 8;
    Context->Settings.Flags = (UCHAR)(4 << STADIA_FLAG_CURVE_LVL_SHIFT);
    Context->Settings.TurboFlags = STADIA_TURBO_FLAG_ENABLED;
    Context->Settings.TurboHz = 12;
    Context->Settings.TurboMask = 0;

    Context->MacroSettings.Flags = STADIA_MACRO_FLAG_ENABLED | STADIA_MACRO_FLAG_DPAD_MEDIA |
                                   STADIA_MACRO_FLAG_COUCH_MOUSE | STADIA_MACRO_FLAG_CLOSE_IN_MOUSE |
                                   STADIA_MACRO_FLAG_BLOCK_XINPUT;
    Context->MacroSettings.AssistantAction = STADIA_MACRO_PLAY_PAUSE;
    Context->MacroSettings.CaptureAction = STADIA_MACRO_WIN_SCREENSHOT;
    Context->MacroSettings.CustomModMask = 0;
    Context->MacroSettings.CustomHidUsage = 0x44; // F11
    Context->MacroSettings.CouchToggleMask = STADIA_COUCH_MASK_VIEW | STADIA_COUCH_MASK_MENU;
    Context->MacroSettings.CouchCloseMask = STADIA_COUCH_MASK_L1 | STADIA_COUCH_MASK_L3 | STADIA_COUCH_MASK_R3;
    Context->MacroSettings.MouseLeftBtn = STADIA_BTN_ID_A;
    Context->MacroSettings.MouseRightBtn = STADIA_BTN_ID_B;
    Context->MacroSettings.MouseMiddleBtn = STADIA_BTN_ID_R3;
    Context->MacroSettings.MouseSpeedPct = 100;
    Context->MacroSettings.MouseOptions = STADIA_BTN_ID_L2;
    Context->PrevDpadComboHat = STADIA_HAT_RELEASED;
}

static int
MapStickAxis(UCHAR Raw, UCHAR DeadzonePct, UCHAR AntiDeadzonePct, UCHAR CurveType, UCHAR CurveLevel, BOOLEAN Invert)
{
    static const int kCurvePct[8] = {0, 15, 30, 45, 60, 75, 90, 100};
    int d = (int)max(Raw, 1) - 128;

    if (Invert) {
        d = -d;
        if (d < -127) {
            d = -127;
        } else if (d > 127) {
            d = 127;
        }
    }

    int mag = d < 0 ? -d : d;
    int dz = (DeadzonePct > 0) ? (127 * (int)DeadzonePct + 50) / 100 : 0;
    if (mag <= dz) {
        return 0;
    }

    int span = 127 - dz;
    int u = (span > 0) ? (((mag - dz) * 1024) / span) : 1024;
    if (u > 1024) {
        u = 1024;
    }

    int y = u;
    int strength = kCurvePct[CurveLevel & 0x07];
    if (CurveType != STADIA_CURVE_LINEAR && strength > 0) {
        int u2 = (u * u) >> 10;
        int base = u;
        if (CurveType == STADIA_CURVE_PRECISION) {
            base = u2;
        } else if (CurveType == STADIA_CURVE_SCURVE) {
            int u3 = (u2 * u) >> 10;
            base = 3 * u2 - 2 * u3;
        } else if (CurveType == STADIA_CURVE_AGGRESSIVE) {
            int inv = 1024 - u;
            base = 1024 - ((inv * inv) >> 10);
        }
        if (base < 0) base = 0;
        if (base > 1024) base = 1024;
        y = (u * (100 - strength) + base * strength + 50) / 100;
    }

    if (AntiDeadzonePct > 0 && y > 0) {
        int adPct = min((int)AntiDeadzonePct, 25);
        int ad = (1024 * adPct + 50) / 100;
        y = ad + ((y * (1024 - ad)) >> 10);
        if (y > 1024) y = 1024;
    }

    int scaled = (y * 127 + 512) >> 10;
    if (y > 0 && scaled < 1) {
        scaled = 1;
    } else if (scaled > 127) {
        scaled = 127;
    }
    return (d < 0) ? -scaled : scaled;
}

static ULONG
MapTriggerAxis(UCHAR Raw, UCHAR DeadzonePct, UCHAR MaxPct)
{
    int v = (int)Raw;
    int minT = (255 * (int)DeadzonePct) / 100;
    int maxT = (255 * (int)MaxPct) / 100;

    if (maxT <= minT) {
        maxT = minT + 1;
    }
    if (v <= minT) {
        v = 0;
    } else if (v >= maxT) {
        v = 255;
    } else {
        v = ((v - minT) * 255) / (maxT - minT);
    }
    return (ULONG)(v * 4 + (v >> 6));
}

static USHORT
ExtractPhysicalTurboMask(const UCHAR *Stadia)
{
    USHORT mask = 0;
    UCHAR b2 = Stadia[2];
    UCHAR b3 = Stadia[3];

    if (b3 & STADIA_B3_A) mask |= STADIA_TURBO_BTN_A;
    if (b3 & STADIA_B3_B) mask |= STADIA_TURBO_BTN_B;
    if (b3 & STADIA_B3_X) mask |= STADIA_TURBO_BTN_X;
    if (b3 & STADIA_B3_Y) mask |= STADIA_TURBO_BTN_Y;
    if (b3 & STADIA_B3_L1) mask |= STADIA_TURBO_BTN_L1;
    if (b3 & STADIA_B3_R1) mask |= STADIA_TURBO_BTN_R1;
    if (Stadia[8] >= 80) mask |= STADIA_TURBO_BTN_L2;
    if (Stadia[9] >= 80) mask |= STADIA_TURBO_BTN_R2;
    if (b3 & STADIA_B3_LS) mask |= STADIA_TURBO_BTN_LS;
    if (b2 & STADIA_B2_RS) mask |= STADIA_TURBO_BTN_RS;
    return mask;
}

static ULONG
TurboHalfPeriodMs(UCHAR Hz)
{
    ULONG hz = (Hz < 5) ? 5UL : (Hz > 25 ? 25UL : (ULONG)Hz);
    ULONG halfMs = 500UL / hz;
    return halfMs < 20UL ? 20UL : halfMs;
}

// The buttons carry the same letters in the same places. Options and Menu
// become View and Menu, Stadia the Xbox button. Capture and Assistant have no
// counterpart.
static VOID
MapControls(const UCHAR *Stadia, UCHAR *Controls, UCHAR StickDzPct, UCHAR StickAntiDzPct, UCHAR TrigDzPct, UCHAR TrigMaxPct, UCHAR Flags, USHORT SuppressMask, BOOLEAN SuppressHat)
{
    UCHAR b2 = Stadia[2];
    UCHAR b3 = Stadia[3];
    BOOLEAN swapSticks = (Flags & STADIA_FLAG_SWAP_STICKS) != 0;
    BOOLEAN invertLy = (Flags & STADIA_FLAG_INVERT_LY) != 0;
    BOOLEAN invertRy = (Flags & STADIA_FLAG_INVERT_RY) != 0;
    UCHAR curveType = (UCHAR)((Flags & STADIA_FLAG_CURVE_MASK) >> STADIA_FLAG_CURVE_SHIFT);
    UCHAR curveLevel = (UCHAR)((Flags & STADIA_FLAG_CURVE_LVL_MASK) >> STADIA_FLAG_CURVE_LVL_SHIFT);
    int lx = MapStickAxis(Stadia[swapSticks ? 6 : 4], StickDzPct, StickAntiDzPct, curveType, curveLevel, FALSE);
    int ly = MapStickAxis(Stadia[swapSticks ? 7 : 5], StickDzPct, StickAntiDzPct, curveType, curveLevel, invertLy);
    int rx = MapStickAxis(Stadia[swapSticks ? 4 : 6], StickDzPct, StickAntiDzPct, curveType, curveLevel, FALSE);
    int ry = MapStickAxis(Stadia[swapSticks ? 5 : 7], StickDzPct, StickAntiDzPct, curveType, curveLevel, invertRy);

    if (SuppressMask & STADIA_TURBO_BTN_A) b3 = (UCHAR)(b3 & ~STADIA_B3_A);
    if (SuppressMask & STADIA_TURBO_BTN_B) b3 = (UCHAR)(b3 & ~STADIA_B3_B);
    if (SuppressMask & STADIA_TURBO_BTN_X) b3 = (UCHAR)(b3 & ~STADIA_B3_X);
    if (SuppressMask & STADIA_TURBO_BTN_Y) b3 = (UCHAR)(b3 & ~STADIA_B3_Y);
    if (SuppressMask & STADIA_TURBO_BTN_L1) b3 = (UCHAR)(b3 & ~STADIA_B3_L1);
    if (SuppressMask & STADIA_TURBO_BTN_R1) b3 = (UCHAR)(b3 & ~STADIA_B3_R1);
    if (SuppressMask & STADIA_TURBO_BTN_LS) b3 = (UCHAR)(b3 & ~STADIA_B3_LS);
    if (SuppressMask & STADIA_TURBO_BTN_RS) b2 = (UCHAR)(b2 & ~STADIA_B2_RS);

    UCHAR rawL2 = (SuppressMask & STADIA_TURBO_BTN_L2) ? 0 : Stadia[8];
    UCHAR rawR2 = (SuppressMask & STADIA_TURBO_BTN_R2) ? 0 : Stadia[9];

    PutUshort(Controls + 0, (ULONG)(0x8000 + lx * 258));
    PutUshort(Controls + 2, (ULONG)(0x8000 + ly * 258));
    PutUshort(Controls + 4, (ULONG)(0x8000 + rx * 258));
    PutUshort(Controls + 6, (ULONG)(0x8000 + ry * 258));
    PutUshort(Controls + 8, MapTriggerAxis(rawL2, TrigDzPct, TrigMaxPct));
    PutUshort(Controls + 10, MapTriggerAxis(rawR2, TrigDzPct, TrigMaxPct));
    Controls[12] = (!SuppressHat && Stadia[1] < STADIA_HAT_RELEASED) ? Stadia[1] + 1 : 0;
    Controls[13] = (UCHAR)(BIT(b2, STADIA_B2_MENU, XBOX_B13_MENU) |
                           BIT(b2, STADIA_B2_OPTIONS, XBOX_B13_VIEW) |
                           BIT(b3, STADIA_B3_R1, XBOX_B13_RB) |
                           BIT(b3, STADIA_B3_L1, XBOX_B13_LB) |
                           BIT(b3, STADIA_B3_Y, XBOX_B13_Y) |
                           BIT(b3, STADIA_B3_X, XBOX_B13_X) |
                           BIT(b3, STADIA_B3_B, XBOX_B13_B) |
                           BIT(b3, STADIA_B3_A, XBOX_B13_A));
    Controls[14] = (UCHAR)(BIT(b2, STADIA_B2_RS, XBOX_B14_RS) | BIT(b3, STADIA_B3_LS, XBOX_B14_LS));
    Controls[PAD_GUIDE_INDEX] = (UCHAR)BIT(b2, STADIA_B2_STADIA, 1);
}

VOID
StadiaRecordError(PDEVICE_CONTEXT Context, NTSTATUS Status)
{
    AcquireSRWLockExclusive(&Context->Lock);
    Context->LastError = Status;
    ReleaseSRWLockExclusive(&Context->Lock);
}

// Returns TRUE if the controller needs a wire update for (Strong, Weak).
// Caller holds Context->Lock.
static BOOLEAN
RumbleStateNeedsWrite(PDEVICE_CONTEXT Context, UCHAR Strong, UCHAR Weak)
{
    UCHAR sentStrong = Context->RumbleSentStrong;
    UCHAR sentWeak = Context->RumbleSentWeak;
    UCHAR deltaLimit = Context->IsBluetooth ? Context->Settings.BleMinDelta : Context->Transport->MinRumbleDelta;
    int diffStrong;
    int diffWeak;

    if (Context->RumbleStateUnknown) {
        return TRUE;
    }
    if (Strong == sentStrong && Weak == sentWeak) {
        return FALSE;
    }
    // Never suppress turning either motor on from 0 or off to 0.
    if ((Strong == 0) != (sentStrong == 0) || (Weak == 0) != (sentWeak == 0)) {
        return TRUE;
    }
    if (deltaLimit == 0) {
        return TRUE;
    }
    diffStrong = (int)Strong - (int)sentStrong;
    if (diffStrong < 0) {
        diffStrong = -diffStrong;
    }
    diffWeak = (int)Weak - (int)sentWeak;
    if (diffWeak < 0) {
        diffWeak = -diffWeak;
    }
    return diffStrong >= (int)deltaLimit || diffWeak >= (int)deltaLimit;
}

static BOOLEAN
TriggerMacroActionLocked(PDEVICE_CONTEXT Context, UCHAR ActionId, ULONG *PulseMs)
{
    UCHAR kMod = 0;
    UCHAR kKey = 0;
    UCHAR cBits = 0;

    switch (ActionId) {
    case STADIA_MACRO_PLAY_PAUSE:
        cBits = STADIA_CONSUMER_PLAY_PAUSE;
        break;
    case STADIA_MACRO_WIN_SCREENSHOT:
        kMod = 0x08; // Left Win
        kKey = 0x46; // PrintScreen
        break;
    case STADIA_MACRO_STEAM_F12:
        kKey = 0x45; // F12
        break;
    case STADIA_MACRO_GAMEBAR_OVERLAY:
        kMod = 0x08; // Left Win
        kKey = 0x0A; // G
        break;
    case STADIA_MACRO_GAMEBAR_CLIP:
        kMod = 0x0C; // Left Win + Left Alt
        kKey = 0x0A; // G
        break;
    case STADIA_MACRO_NEXT_TRACK:
    case STADIA_MACRO_PREV_TRACK_DPAD:
        cBits = (ActionId == STADIA_MACRO_PREV_TRACK_DPAD) ? STADIA_CONSUMER_PREV_TRACK : STADIA_CONSUMER_NEXT_TRACK;
        break;
    case STADIA_MACRO_VOLUME_MUTE:
        cBits = STADIA_CONSUMER_MUTE;
        break;
    case STADIA_MACRO_CUSTOM_HOTKEY:
        kMod = Context->MacroSettings.CustomModMask;
        kKey = Context->MacroSettings.CustomHidUsage;
        if (kMod == 0 && kKey == 0) {
            return FALSE;
        }
        break;
    case STADIA_MACRO_VOL_UP_DPAD:
        cBits = STADIA_CONSUMER_VOL_UP;
        break;
    case STADIA_MACRO_VOL_DOWN_DPAD:
        cBits = STADIA_CONSUMER_VOL_DOWN;
        break;
    case STADIA_MACRO_ALT_F4:
        kMod = 0x04; // Left Alt
        kKey = 0x3D; // F4
        break;
    default:
        return FALSE;
    }

    if (Context->ExposeMacroHidCollections) {
        if (kMod != 0 || kKey != 0) {
            if (Context->KeyboardMod != 0 || Context->KeyboardKey != 0) {
                Context->KeyboardReleaseFirst = TRUE;
            }
            Context->KeyboardMod = kMod;
            Context->KeyboardKey = kKey;
            Context->KeyboardChanged = TRUE;
        }
        if (cBits != 0) {
            if (Context->ConsumerBits != 0) {
                Context->ConsumerReleaseFirst = TRUE;
            }
            Context->ConsumerBits = cBits;
            Context->ConsumerChanged = TRUE;
        }
    }
    Context->MacroTriggerSeq++;
    Context->LastMacroId = ActionId;
    *PulseMs = 30;
    return TRUE;
}

VOID
StadiaMacroTimerFunc(WDFTIMER Timer)
{
    PDEVICE_CONTEXT context = GetDeviceContext(WdfTimerGetParentObject(Timer));
    ULONG rearmMs = 0;

    AcquireSRWLockExclusive(&context->Lock);
    if (context->ExposeMacroHidCollections) {
        if (context->KeyboardMod != 0 || context->KeyboardKey != 0 || context->KeyboardReleaseFirst) {
            context->KeyboardMod = 0;
            context->KeyboardKey = context->MouseArrowKey;
            context->KeyboardReleaseFirst = FALSE;
            context->KeyboardChanged = TRUE;
        }
        if (context->ConsumerBits != 0 || context->ConsumerReleaseFirst) {
            context->ConsumerBits = 0;
            context->ConsumerReleaseFirst = FALSE;
            context->ConsumerChanged = TRUE;
            if (context->VolHoldDir == 1 || context->VolHoldDir == 2) {
                context->VolGapWait = TRUE;
                rearmMs = 135;
            }
        } else if (context->VolGapWait && (context->VolHoldDir == 1 || context->VolHoldDir == 2)) {
            UCHAR act = (context->VolHoldDir == 1) ? STADIA_MACRO_VOL_UP_DPAD : STADIA_MACRO_VOL_DOWN_DPAD;
            context->VolGapWait = FALSE;
            TriggerMacroActionLocked(context, act, &rearmMs);
        } else {
            context->VolGapWait = FALSE;
        }
    } else {
        if (context->VolHoldDir == 1 || context->VolHoldDir == 2) {
            if (!context->VolGapWait) {
                context->VolGapWait = TRUE;
                rearmMs = 135;
            } else {
                UCHAR act = (context->VolHoldDir == 1) ? STADIA_MACRO_VOL_UP_DPAD : STADIA_MACRO_VOL_DOWN_DPAD;
                context->VolGapWait = FALSE;
                TriggerMacroActionLocked(context, act, &rearmMs);
            }
        } else {
            context->VolGapWait = FALSE;
        }
    }
    ReleaseSRWLockExclusive(&context->Lock);

    PadFlushPendingReads(context);
    if (rearmMs > 0) {
        WdfTimerStart(Timer, WDF_REL_TIMEOUT_IN_MS(rearmMs));
    }
}

VOID
StadiaTurboTimerFunc(WDFTIMER Timer)
{
    PDEVICE_CONTEXT context = GetDeviceContext(WdfTimerGetParentObject(Timer));
    UCHAR controls[PAD_CONTROLS_LEN];
    BOOLEAN publish = FALSE;
    BOOLEAN rearm = FALSE;
    ULONG timerMs = 42;

    AcquireSRWLockExclusive(&context->Lock);
    BOOLEAN valid = context->RawReportLength >= STADIA_INPUT_REPORT_LEN &&
                    context->RawReport[0] == STADIA_INPUT_REPORT_ID;
    BOOLEAN turboEnabled = (context->Settings.TurboFlags & STADIA_TURBO_FLAG_ENABLED) != 0;
    BOOLEAN holdMode = (context->Settings.TurboFlags & STADIA_TURBO_FLAG_HOLD_MODE) != 0;
    BOOLEAN macrosEnabled = (context->MacroSettings.Flags & STADIA_MACRO_FLAG_ENABLED) != 0;
    BOOLEAN dpadMedia = macrosEnabled && (context->MacroSettings.Flags & STADIA_MACRO_FLAG_DPAD_MEDIA) != 0;
    if (valid && turboEnabled) {
        BOOLEAN assist = (context->RawReport[2] & STADIA_B2_ASSISTANT) != 0;
        UCHAR hat = (UCHAR)(context->RawReport[1] & 0x0F);
        BOOLEAN suppressHat = assist && dpadMedia && (hat < STADIA_HAT_RELEASED);
        USHORT physMask = ExtractPhysicalTurboMask(context->RawReport);
        USHORT activeMask = holdMode ? (assist ? physMask : 0) : context->Settings.TurboMask;
        USHORT heldTurbo = (USHORT)(physMask & activeMask);

        context->TurboHeldMask = heldTurbo;
        if (heldTurbo != 0 &&
            !(context->MouseModeActive && (context->MacroSettings.Flags & STADIA_MACRO_FLAG_BLOCK_XINPUT) != 0)) {
            context->TurboPhaseOff = !context->TurboPhaseOff;
            USHORT suppressMask = (USHORT)((context->TurboPhaseOff ? heldTurbo : 0) |
                                           ((!holdMode && assist) ? physMask : 0));
            MapControls(context->RawReport, controls,
                        context->Settings.StickDeadzonePct,
                        context->Settings.StickAntiDeadzonePct,
                        context->Settings.TriggerDeadzonePct,
                        context->Settings.TriggerMaxPct,
                        context->Settings.Flags,
                        suppressMask,
                        suppressHat);
            publish = TRUE;
            rearm = TRUE;
            timerMs = TurboHalfPeriodMs(context->Settings.TurboHz);
        } else {
            context->TurboPhaseOff = FALSE;
        }
    } else {
        context->TurboHeldMask = 0;
        context->TurboPhaseOff = FALSE;
    }
    ReleaseSRWLockExclusive(&context->Lock);

    if (publish) {
        PadPublishControls(context, controls);
    }
    if (rearm) {
        WdfTimerStart(Timer, WDF_REL_TIMEOUT_IN_MS(timerMs));
    }
}

static VOID
FillNeutralControls(UCHAR *Controls)
{
    RtlZeroMemory(Controls, PAD_CONTROLS_LEN);
    PutUshort(Controls + 0, 0x8000);
    PutUshort(Controls + 2, 0x8000);
    PutUshort(Controls + 4, 0x8000);
    PutUshort(Controls + 6, 0x8000);
}

static USHORT
ExtractCouchMask(const UCHAR *Stadia)
{
    USHORT mask = 0;
    UCHAR b2 = Stadia[2];
    UCHAR b3 = Stadia[3];

    if (b3 & STADIA_B3_A) mask |= STADIA_COUCH_MASK_A;
    if (b3 & STADIA_B3_B) mask |= STADIA_COUCH_MASK_B;
    if (b3 & STADIA_B3_X) mask |= STADIA_COUCH_MASK_X;
    if (b3 & STADIA_B3_Y) mask |= STADIA_COUCH_MASK_Y;
    if (b3 & STADIA_B3_L1) mask |= STADIA_COUCH_MASK_L1;
    if (b3 & STADIA_B3_R1) mask |= STADIA_COUCH_MASK_R1;
    if (Stadia[8] >= 80) mask |= STADIA_COUCH_MASK_L2;
    if (Stadia[9] >= 80) mask |= STADIA_COUCH_MASK_R2;
    if (b3 & STADIA_B3_LS) mask |= STADIA_COUCH_MASK_L3;
    if (b2 & STADIA_B2_RS) mask |= STADIA_COUCH_MASK_R3;
    if (b2 & STADIA_B2_OPTIONS) mask |= STADIA_COUCH_MASK_VIEW;
    if (b2 & STADIA_B2_MENU) mask |= STADIA_COUCH_MASK_MENU;
    if (b2 & STADIA_B2_ASSISTANT) mask |= STADIA_COUCH_MASK_ASSISTANT;
    if (b2 & STADIA_B2_CAPTURE) mask |= STADIA_COUCH_MASK_CAPTURE;
    return mask;
}

static BOOLEAN
IsCouchBtnDown(USHORT Mask, UCHAR BtnId)
{
    if (BtnId < STADIA_BTN_ID_A || BtnId > STADIA_BTN_ID_CAPTURE) {
        return FALSE;
    }
    return (Mask & (USHORT)(1U << (BtnId - 1U))) != 0;
}

static UCHAR
MapCouchArrowKey(UCHAR Hat)
{
    switch (Hat) {
    case 0: return 0x52; // Up
    case 2: return 0x4F; // Right
    case 4: return 0x51; // Down
    case 6: return 0x50; // Left
    default: return 0;
    }
}

static VOID
TriggerHapticPulseLocked(PDEVICE_CONTEXT Context, ULONGLONG Now, UCHAR Strong, UCHAR Weak, ULONGLONG DurationMs, BOOLEAN *OutWakeRumble)
{
    Context->HapticStrong = Strong;
    Context->HapticWeak = Weak;
    Context->HapticUntilTick = Now + DurationMs;
    if (!Context->RumbleShuttingDown && OutWakeRumble != NULL) {
        *OutWakeRumble = TRUE;
    }
}

static CHAR
ConsumeFixedDelta(LONG *Accum)
{
    LONG whole = *Accum / 256;
    if (whole > 127) {
        whole = 127;
    } else if (whole < -127) {
        whole = -127;
    }
    *Accum -= whole * 256;
    return (CHAR)whole;
}

static BOOLEAN
StepCouchMouseLocked(PDEVICE_CONTEXT Context, ULONGLONG Now, BOOLEAN *OutWakeRumble)
{
    BOOLEAN hasRaw = (Context->RawReportLength >= STADIA_INPUT_REPORT_LEN &&
                      Context->RawReport[0] == STADIA_INPUT_REPORT_ID);
    USHORT phys14 = hasRaw ? ExtractCouchMask(Context->RawReport) : 0;
    BOOLEAN couchEnabled = (Context->MacroSettings.Flags & STADIA_MACRO_FLAG_COUCH_MOUSE) != 0;

    if (Context->HapticUntilTick != 0 && Now >= Context->HapticUntilTick) {
        Context->HapticStrong = 0;
        Context->HapticWeak = 0;
        Context->HapticUntilTick = 0;
        if (OutWakeRumble != NULL) {
            *OutWakeRumble = TRUE;
        }
    }

    if (!couchEnabled) {
        if (Context->MouseModeActive) {
            Context->MouseModeActive = FALSE;
            Context->MouseButtons = 0;
            Context->MouseDx = 0;
            Context->MouseDy = 0;
            Context->MouseWheel = 0;
            Context->MouseHWheel = 0;
            Context->MouseFracX = 0;
            Context->MouseFracY = 0;
            Context->MouseFracV = 0;
            Context->MouseFracH = 0;
            if (Context->ExposeMacroHidCollections) {
                if (Context->ExposeMacroHidCollections) {
                    if (Context->MouseSentButtons != 0) {
                        Context->MouseChanged = TRUE;
                    }
                    if (Context->MouseArrowKey != 0) {
                        Context->MouseArrowKey = 0;
                        if (Context->KeyboardMod == 0) {
                            Context->KeyboardKey = 0;
                            Context->KeyboardReleaseFirst = FALSE;
                            Context->KeyboardChanged = TRUE;
                        }
                    }
                } else {
                    Context->MouseArrowKey = 0;
                }
            } else {
                Context->MouseArrowKey = 0;
            }
        }
        Context->PrevToggleComboDown = FALSE;
        Context->ToggleComboConsumed = FALSE;
        return Context->HapticUntilTick != 0;
    }

    if (Context->PrevToggleComboDown && !Context->ToggleComboConsumed &&
        Context->MacroSettings.CouchToggleMask != 0 &&
        (phys14 & Context->MacroSettings.CouchToggleMask) == Context->MacroSettings.CouchToggleMask) {
        UCHAR holdMode = (UCHAR)((Context->MacroSettings.MouseOptions & STADIA_MOUSE_OPT_HOLD_MASK) >> 6);
        ULONGLONG holdMs = (holdMode == 1) ? 400ULL : ((holdMode == 2) ? 800ULL : 0ULL);
        if (Now - Context->ToggleComboDownTick >= holdMs) {
            Context->ToggleComboConsumed = TRUE;
            Context->MouseModeActive = !Context->MouseModeActive;
            Context->MouseFracX = 0;
            Context->MouseFracY = 0;
            Context->MouseFracV = 0;
            Context->MouseFracH = 0;
            if (!Context->MouseModeActive) {
                Context->MouseButtons = 0;
                Context->MouseDx = 0;
                Context->MouseDy = 0;
                Context->MouseWheel = 0;
                Context->MouseHWheel = 0;
                if (Context->MouseSentButtons != 0) {
                    Context->MouseChanged = TRUE;
                }
                if (Context->MouseArrowKey != 0) {
                    Context->MouseArrowKey = 0;
                    if (Context->KeyboardMod == 0) {
                        Context->KeyboardKey = 0;
                        Context->KeyboardReleaseFirst = FALSE;
                        Context->KeyboardChanged = TRUE;
                    }
                }
            }
            TriggerHapticPulseLocked(
                Context,
                Now,
                Context->MouseModeActive ? 170 : 100,
                Context->MouseModeActive ? 130 : 75,
                Context->MouseModeActive ? 110 : 70,
                OutWakeRumble);
        }
    }

    if (!Context->MouseModeActive || !hasRaw) {
        return Context->PrevToggleComboDown || Context->HapticUntilTick != 0;
    }

    BOOLEAN swapSticks = (Context->MacroSettings.MouseOptions & STADIA_MOUSE_OPT_SWAP_STICKS) != 0;
    BOOLEAN invertScroll = (Context->MacroSettings.MouseOptions & STADIA_MOUSE_OPT_INVERT_SCROLL) != 0;
    UCHAR slowBtn = (UCHAR)(Context->MacroSettings.MouseOptions & STADIA_MOUSE_OPT_SLOW_BTN_MASK);
    BOOLEAN slowDown = IsCouchBtnDown(phys14, slowBtn);

    int cx = (int)max(Context->RawReport[swapSticks ? 6 : 4], 1) - 128;
    int cy = (int)max(Context->RawReport[swapSticks ? 7 : 5], 1) - 128;
    int sx = (int)max(Context->RawReport[swapSticks ? 4 : 6], 1) - 128;
    int sy = (int)max(Context->RawReport[swapSticks ? 5 : 7], 1) - 128;

    LONG speedPct = (LONG)Context->MacroSettings.MouseSpeedPct;
    if (speedPct < 20) speedPct = 20;
    if (speedPct > 200) speedPct = 200;

    int cmagSq = cx * cx + cy * cy;
    const int cDz = 14;
    if (cmagSq > cDz * cDz) {
        LONG absX = (cx < 0) ? -cx : cx;
        LONG absY = (cy < 0) ? -cy : cy;
        LONG dom = (absX > absY) ? absX : absY;
        LONG eff = (dom > cDz) ? (dom - cDz) : 0;
        LONG span = 127 - cDz;
        LONG curve256 = 90 + (166 * eff) / span;
        LONG gain256 = (15 * speedPct * curve256) / (100 * 127);
        if (slowDown) {
            gain256 = (gain256 * 35) / 100;
        }
        LONG deadX = (absX > cDz / 2) ? cx : 0;
        LONG deadY = (absY > cDz / 2) ? cy : 0;
        Context->MouseFracX += deadX * gain256;
        Context->MouseFracY += deadY * gain256;
    } else {
        Context->MouseFracX = 0;
        Context->MouseFracY = 0;
    }

    const int sDz = 20;
    const LONG sSpan = 127 - sDz;
    if (sy > sDz || sy < -sDz) {
        LONG sgn = (sy < 0) ? 1 : -1;
        if (invertScroll) sgn = -sgn;
        if ((sgn > 0 && Context->MouseFracV < 0) || (sgn < 0 && Context->MouseFracV > 0)) {
            Context->MouseFracV = 0;
        }
        LONG mag = ((sy < 0) ? -sy : sy) - sDz;
        if (mag > sSpan) mag = sSpan;
        /* Quadratic curve for gentler slow scroll without abrupt deadzone step */
        LONG shaped = (16 * mag * sSpan + 84 * mag * mag) / (100 * sSpan);
        LONG scrollRate = (shaped * 70 * speedPct) / (100 * sSpan);
        if (slowDown) {
            scrollRate = (scrollRate * 35) / 100;
        }
        if (scrollRate < 1) scrollRate = 1;
        Context->MouseFracV += sgn * scrollRate;
    } else {
        Context->MouseFracV = 0;
    }
    if (sx > sDz || sx < -sDz) {
        LONG sgn = (sx > 0) ? 1 : -1;
        if (invertScroll) sgn = -sgn;
        if ((sgn > 0 && Context->MouseFracH < 0) || (sgn < 0 && Context->MouseFracH > 0)) {
            Context->MouseFracH = 0;
        }
        LONG mag = ((sx < 0) ? -sx : sx) - sDz;
        if (mag > sSpan) mag = sSpan;
        LONG shaped = (16 * mag * sSpan + 84 * mag * mag) / (100 * sSpan);
        LONG hRate = (shaped * 56 * speedPct) / (100 * sSpan);
        if (slowDown) {
            hRate = (hRate * 35) / 100;
        }
        if (hRate < 1) hRate = 1;
        Context->MouseFracH += sgn * hRate;
    } else {
        Context->MouseFracH = 0;
    }

    CHAR dx = ConsumeFixedDelta(&Context->MouseFracX);
    CHAR dy = ConsumeFixedDelta(&Context->MouseFracY);
    CHAR wv = ConsumeFixedDelta(&Context->MouseFracV);
    CHAR wh = ConsumeFixedDelta(&Context->MouseFracH);

    int ndx = (int)Context->MouseDx + (int)dx;
    int ndy = (int)Context->MouseDy + (int)dy;
    int nwv = (int)Context->MouseWheel + (int)wv;
    int nwh = (int)Context->MouseHWheel + (int)wh;
    if (ndx > 127) ndx = 127; else if (ndx < -127) ndx = -127;
    if (ndy > 127) ndy = 127; else if (ndy < -127) ndy = -127;
    if (nwv > 127) nwv = 127; else if (nwv < -127) nwv = -127;
    if (nwh > 127) nwh = 127; else if (nwh < -127) nwh = -127;
    Context->MouseDx = (CHAR)ndx;
    Context->MouseDy = (CHAR)ndy;
    Context->MouseWheel = (CHAR)nwv;
    Context->MouseHWheel = (CHAR)nwh;

    UCHAR mBtns = 0;
    if (IsCouchBtnDown(phys14, Context->MacroSettings.MouseLeftBtn)) mBtns |= 0x01;
    if (IsCouchBtnDown(phys14, Context->MacroSettings.MouseRightBtn)) mBtns |= 0x02;
    if (IsCouchBtnDown(phys14, Context->MacroSettings.MouseMiddleBtn)) mBtns |= 0x04;
    if (IsCouchBtnDown(phys14, STADIA_BTN_ID_X) &&
        Context->MacroSettings.MouseLeftBtn != STADIA_BTN_ID_X &&
        Context->MacroSettings.MouseRightBtn != STADIA_BTN_ID_X &&
        Context->MacroSettings.MouseMiddleBtn != STADIA_BTN_ID_X) mBtns |= 0x08;
    if (IsCouchBtnDown(phys14, STADIA_BTN_ID_Y) &&
        Context->MacroSettings.MouseLeftBtn != STADIA_BTN_ID_Y &&
        Context->MacroSettings.MouseRightBtn != STADIA_BTN_ID_Y &&
        Context->MacroSettings.MouseMiddleBtn != STADIA_BTN_ID_Y) mBtns |= 0x10;
    Context->MouseButtons = mBtns;

    if (Context->ExposeMacroHidCollections &&
        (Context->MouseDx != 0 || Context->MouseDy != 0 ||
         Context->MouseWheel != 0 || Context->MouseHWheel != 0 ||
         Context->MouseButtons != Context->MouseSentButtons)) {
        Context->MouseChanged = TRUE;
    }

    if (Context->ExposeMacroHidCollections) {
        BOOLEAN assistHeld = (Context->RawReport[2] & STADIA_B2_ASSISTANT) != 0;
        UCHAR wantArrow = assistHeld ? 0 : MapCouchArrowKey((UCHAR)(Context->RawReport[1] & 0x0F));
        if (wantArrow != Context->MouseArrowKey && Context->KeyboardMod == 0) {
            Context->MouseArrowKey = wantArrow;
            Context->KeyboardKey = wantArrow;
            Context->KeyboardReleaseFirst = FALSE;
            Context->KeyboardChanged = TRUE;
        }
    }

    return TRUE;
}

VOID
StadiaMouseTimerFunc(WDFTIMER Timer)
{
    PDEVICE_CONTEXT context = GetDeviceContext(WdfTimerGetParentObject(Timer));
    BOOLEAN rearm = FALSE;
    BOOLEAN wakeRumble = FALSE;

    AcquireSRWLockExclusive(&context->Lock);
    rearm = StepCouchMouseLocked(context, GetTickCount64(), &wakeRumble);
    ReleaseSRWLockExclusive(&context->Lock);

    if (wakeRumble && context->RumbleWakeEvent != NULL) {
        SetEvent(context->RumbleWakeEvent);
    }

    PadFlushPendingReads(context);

    if (rearm) {
        WdfTimerStart(Timer, WDF_REL_TIMEOUT_IN_MS(16));
    }
}

VOID
StadiaInputReport(PDEVICE_CONTEXT Context, const UCHAR *Report, size_t Length)
{
    UCHAR controls[PAD_CONTROLS_LEN];
    BOOLEAN valid = Length >= STADIA_INPUT_REPORT_LEN && Report[0] == STADIA_INPUT_REPORT_ID;
    BOOLEAN wakeStop = FALSE;
    BOOLEAN wakeRumble = FALSE;
    BOOLEAN startTimer = FALSE;
    BOOLEAN stopTimer = FALSE;
    BOOLEAN startMacroTimer = FALSE;
    BOOLEAN startMouseTimer = FALSE;
    ULONG timerMs = 42;
    ULONG macroMs = 45;

    AcquireSRWLockExclusive(&Context->Lock);
    Context->RawReportLength = (UCHAR)min(Length, RAW_REPORT_MAX);
    RtlCopyMemory(Context->RawReport, Report, Context->RawReportLength);
    if (valid) {
        BOOLEAN assist = (Report[2] & STADIA_B2_ASSISTANT) != 0;
        BOOLEAN captureDown = (Report[2] & STADIA_B2_CAPTURE) != 0;
        UCHAR hat = (UCHAR)(Report[1] & 0x0F);
        USHORT physMask = ExtractPhysicalTurboMask(Report);
        BOOLEAN turboEnabled = (Context->Settings.TurboFlags & STADIA_TURBO_FLAG_ENABLED) != 0;
        BOOLEAN holdMode = (Context->Settings.TurboFlags & STADIA_TURBO_FLAG_HOLD_MODE) != 0;
        ULONGLONG nowTick = GetTickCount64();
        USHORT phys14 = ExtractCouchMask(Report);
        USHORT rising = (USHORT)(physMask & ~Context->TurboPrevPhysicalMask);
        BOOLEAN macrosEnabled = (Context->MacroSettings.Flags & STADIA_MACRO_FLAG_ENABLED) != 0;
        BOOLEAN dpadMedia = macrosEnabled && (Context->MacroSettings.Flags & STADIA_MACRO_FLAG_DPAD_MEDIA) != 0;
        BOOLEAN prevAssist = Context->TurboPrevAssist;
        BOOLEAN suppressHat = FALSE;

        Context->LastError = STATUS_SUCCESS;

        // Couch Mouse Mode toggle edge tracking
        if ((Context->MacroSettings.Flags & STADIA_MACRO_FLAG_COUCH_MOUSE) != 0 &&
            Context->MacroSettings.CouchToggleMask != 0) {
            BOOLEAN toggleDown = ((phys14 & Context->MacroSettings.CouchToggleMask) == Context->MacroSettings.CouchToggleMask);
            if (toggleDown) {
                if (!Context->PrevToggleComboDown) {
                    Context->PrevToggleComboDown = TRUE;
                    Context->ToggleComboConsumed = FALSE;
                    Context->ToggleComboDownTick = nowTick;
                }
            } else {
                Context->PrevToggleComboDown = FALSE;
                Context->ToggleComboConsumed = FALSE;
            }
        } else {
            Context->PrevToggleComboDown = FALSE;
            Context->ToggleComboConsumed = FALSE;
        }

        // Guarded Quick Window Close (Alt + F4): blocked unless Mouse Mode is ON
        if ((Context->MacroSettings.Flags & STADIA_MACRO_FLAG_COUCH_MOUSE) != 0 &&
            Context->MacroSettings.CouchCloseMask != 0) {
            BOOLEAN closeAllowed = Context->MouseModeActive ||
                                   ((Context->MacroSettings.Flags & STADIA_MACRO_FLAG_CLOSE_IN_MOUSE) == 0);
            BOOLEAN closeDown = closeAllowed &&
                                ((phys14 & Context->MacroSettings.CouchCloseMask) == Context->MacroSettings.CouchCloseMask);
            if (closeDown && !Context->PrevCloseComboDown &&
                (nowTick - Context->LastCloseFiredTick) >= 900ULL) {
                Context->LastCloseFiredTick = nowTick;
                if (TriggerMacroActionLocked(Context, STADIA_MACRO_ALT_F4, &macroMs)) {
                    startMacroTimer = TRUE;
                }
                TriggerHapticPulseLocked(Context, nowTick, 190, 150, 95, &wakeRumble);
            }
            Context->PrevCloseComboDown = closeDown;
        } else {
            Context->PrevCloseComboDown = FALSE;
        }

        if (StepCouchMouseLocked(Context, nowTick, &wakeRumble)) {
            startMouseTimer = TRUE;
        }

        if (turboEnabled && assist && !holdMode && rising != 0) {
            Context->Settings.TurboMask = (USHORT)((Context->Settings.TurboMask ^ rising) & STADIA_TURBO_BTN_ALL);
            Context->TurboToggleSeq++;
            Context->AssistComboUsed = TRUE;
        }
        if (turboEnabled && holdMode && assist && physMask != 0) {
            Context->AssistComboUsed = TRUE;
        }

        if (macrosEnabled) {
            if (captureDown && !Context->PrevCaptureDown &&
                Context->MacroSettings.CaptureAction != STADIA_MACRO_NONE) {
                Context->VolHoldDir = 0;
                Context->VolGapWait = FALSE;
                if (TriggerMacroActionLocked(Context, Context->MacroSettings.CaptureAction, &macroMs)) {
                    startMacroTimer = TRUE;
                }
            }

            if (assist) {
                if (!prevAssist) {
                    if (!(turboEnabled && !holdMode && rising != 0) &&
                        !(turboEnabled && holdMode && physMask != 0)) {
                        Context->AssistComboUsed = FALSE;
                    }
                    Context->PrevDpadComboHat = STADIA_HAT_RELEASED;
                }
                if (dpadMedia && hat < STADIA_HAT_RELEASED) {
                    suppressHat = TRUE;
                    Context->AssistComboUsed = TRUE;
                    if (hat == 0 || hat == 4 || hat == 6 || hat == 2) {
                        if (hat != Context->PrevDpadComboHat) {
                            UCHAR dpadAct = STADIA_MACRO_NONE;
                            if (hat == 0) {
                                dpadAct = STADIA_MACRO_VOL_UP_DPAD;
                                Context->VolHoldDir = 1;
                            } else if (hat == 4) {
                                dpadAct = STADIA_MACRO_VOL_DOWN_DPAD;
                                Context->VolHoldDir = 2;
                            } else if (hat == 6) {
                                dpadAct = STADIA_MACRO_PREV_TRACK_DPAD;
                                Context->VolHoldDir = 0;
                            } else if (hat == 2) {
                                dpadAct = STADIA_MACRO_NEXT_TRACK;
                                Context->VolHoldDir = 0;
                            }
                            Context->VolGapWait = FALSE;
                            if (TriggerMacroActionLocked(Context, dpadAct, &macroMs)) {
                                startMacroTimer = TRUE;
                            }
                        }
                    } else {
                        Context->VolHoldDir = 0;
                        Context->VolGapWait = FALSE;
                    }
                } else {
                    Context->VolHoldDir = 0;
                    Context->VolGapWait = FALSE;
                }
                Context->PrevDpadComboHat = hat;
            } else {
                Context->VolHoldDir = 0;
                Context->VolGapWait = FALSE;
                if (prevAssist && !Context->AssistComboUsed &&
                    Context->MacroSettings.AssistantAction != STADIA_MACRO_NONE) {
                    if (TriggerMacroActionLocked(Context, Context->MacroSettings.AssistantAction, &macroMs)) {
                        startMacroTimer = TRUE;
                    }
                }
                Context->AssistComboUsed = FALSE;
                Context->PrevDpadComboHat = STADIA_HAT_RELEASED;
            }
        } else {
            Context->VolHoldDir = 0;
            Context->VolGapWait = FALSE;
            Context->AssistComboUsed = FALSE;
            Context->PrevDpadComboHat = STADIA_HAT_RELEASED;
        }

        Context->PrevCaptureDown = captureDown;
        Context->TurboPrevPhysicalMask = physMask;
        Context->TurboPrevAssist = assist;

        USHORT activeMask = turboEnabled
                                ? (holdMode ? (assist ? physMask : 0) : Context->Settings.TurboMask)
                                : 0;
        USHORT heldTurbo = (USHORT)(physMask & activeMask);
        BOOLEAN wasHolding = (Context->TurboHeldMask != 0);
        Context->TurboHeldMask = heldTurbo;

        if (heldTurbo == 0) {
            Context->TurboPhaseOff = FALSE;
            stopTimer = wasHolding;
        } else if (!wasHolding) {
            Context->TurboPhaseOff = FALSE;
            startTimer = TRUE;
            timerMs = TurboHalfPeriodMs(Context->Settings.TurboHz);
        }

        USHORT suppressMask = (USHORT)((Context->TurboPhaseOff ? heldTurbo : 0) |
                                       ((turboEnabled && !holdMode && assist) ? physMask : 0));
        if (Context->MouseModeActive &&
            (Context->MacroSettings.Flags & STADIA_MACRO_FLAG_BLOCK_XINPUT) != 0) {
            FillNeutralControls(controls);
        } else {
            MapControls(Report, controls,
                        Context->Settings.StickDeadzonePct,
                        Context->Settings.StickAntiDeadzonePct,
                        Context->Settings.TriggerDeadzonePct,
                        Context->Settings.TriggerMaxPct,
                        Context->Settings.Flags,
                        suppressMask,
                        suppressHat);
        }

        if (Context->RumbleStopParked && Context->RumbleStateUnknown &&
            Context->RumbleStrong == 0 && Context->RumbleWeak == 0 &&
            Context->RumbleStopParkWakeCount < RUMBLE_STOP_PARK_WAKE_MAX &&
            GetTickCount64() - Context->RumbleStopParkedTick >= RUMBLE_STOP_PARK_WAKE_COOLDOWN_MS) {
            Context->RumbleStopParked = FALSE;
            Context->RumbleStopParkWakeCount++;
            wakeStop = TRUE;
        }
    }
    ReleaseSRWLockExclusive(&Context->Lock);

    if ((wakeStop || wakeRumble) && Context->RumbleWakeEvent != NULL) {
        SetEvent(Context->RumbleWakeEvent);
    }

    if (startMouseTimer && Context->MouseTimer != NULL) {
        WdfTimerStart(Context->MouseTimer, WDF_REL_TIMEOUT_IN_MS(16));
    }

    if (Context->TurboTimer != NULL) {
        if (stopTimer) {
            WdfTimerStop(Context->TurboTimer, FALSE);
        } else if (startTimer) {
            WdfTimerStart(Context->TurboTimer, WDF_REL_TIMEOUT_IN_MS(timerMs));
        }
    }

    if (startMacroTimer && Context->MacroTimer != NULL) {
        WdfTimerStart(Context->MacroTimer, WDF_REL_TIMEOUT_IN_MS(macroMs));
    }

    if (valid) {
        PadPublishControls(Context, controls);
    }
}

VOID
StadiaSetRumble(PDEVICE_CONTEXT Context, UCHAR Strong, UCHAR Weak)
{
    BOOLEAN wake;

    // Games repeat the same output report a lot; only meaningful changes reach the wire.
    AcquireSRWLockExclusive(&Context->Lock);
    Context->RumbleStrong = Strong;
    Context->RumbleWeak = Weak;
    if (Strong != 0 || Weak != 0) {
        Context->RumbleStopParkWakeCount = 0;
    }
    wake = RumbleStateNeedsWrite(Context, Strong, Weak);
    ReleaseSRWLockExclusive(&Context->Lock);

    if (wake && Context->RumbleWakeEvent != NULL) {
        SetEvent(Context->RumbleWakeEvent);
    }
}

// Dedicated rumble worker thread: coalesces frame-by-frame updates to match the
// transport's natural cadence without blocking the shared WDF workitem pool,
// fires stop (0,0) and initial spin-up immediately, and retries failed stops
// with bounded exponential backoff so vibration never sticks.
DWORD WINAPI
StadiaRumbleThread(LPVOID Parameter)
{
    PDEVICE_CONTEXT context = (PDEVICE_CONTEXT)Parameter;
    HANDLE handles[2] = {context->RumbleStopEvent, context->RumbleWakeEvent};
    HRESULT threadInitHr = PrivateGattThreadInit();
    ULONGLONG lastWriteStartTick = 0;
    ULONGLONG lastWriteEndTick = 0;
    ULONGLONG nextRetryTick = 0;
    ULONG retryDelayMs = 0;
    ULONG retryCount = 0;
    BOOLEAN lastFailedWasStop = FALSE;
    BOOLEAN giveUpNonZero = FALSE;
    UCHAR lastAttemptedStrong = 0;
    UCHAR lastAttemptedWeak = 0;

    for (;;) {
        UCHAR strong;
        UCHAR weak;
        BOOLEAN shuttingDown;
        BOOLEAN changed;
        BOOLEAN isStop;
        DWORD waitMs;

        ULONG minIntervalMs;
        ULONG postAckGapMs;

        if (WaitForSingleObject(context->RumbleStopEvent, 0) == WAIT_OBJECT_0) {
            break;
        }

        AcquireSRWLockShared(&context->Lock);
        strong = context->RumbleStrong;
        weak = context->RumbleWeak;
        if (context->HapticUntilTick != 0 && GetTickCount64() < context->HapticUntilTick) {
            if (context->HapticStrong > strong) strong = context->HapticStrong;
            if (context->HapticWeak > weak) weak = context->HapticWeak;
        }
        shuttingDown = context->RumbleShuttingDown;
        changed = RumbleStateNeedsWrite(context, strong, weak);
        minIntervalMs = context->IsBluetooth ? context->Settings.BleIntervalMs : context->Transport->MinRumbleIntervalMs;
        postAckGapMs = context->IsBluetooth ? context->Settings.BlePostAckGapMs : context->Transport->PostAckGapMs;
        ReleaseSRWLockShared(&context->Lock);

        if (!changed) {
            retryDelayMs = 0;
            retryCount = 0;
            lastFailedWasStop = FALSE;
            giveUpNonZero = FALSE;
            if (shuttingDown && strong == 0 && weak == 0) {
                SetEvent(context->RumbleStopDoneEvent);
                break;
            }
            if (WaitForMultipleObjects(2, handles, FALSE, INFINITE) == WAIT_OBJECT_0) {
                break;
            }
            continue;
        }

        isStop = (strong == 0 && weak == 0);

        // If a new non-zero value was requested after giving up on an earlier
        // non-zero failure, allow fresh retries for the new value.
        if (!isStop && giveUpNonZero &&
            (strong != lastAttemptedStrong || weak != lastAttemptedWeak)) {
            giveUpNonZero = FALSE;
            retryDelayMs = 0;
            retryCount = 0;
        }

        if (!isStop && giveUpNonZero) {
            if (WaitForMultipleObjects(2, handles, FALSE, INFINITE) == WAIT_OBJECT_0) {
                break;
            }
            continue;
        }

        // A pending stop immediately cancels any non-zero retry backoff.
        if (isStop && !lastFailedWasStop) {
            retryDelayMs = 0;
            retryCount = 0;
        }

        waitMs = 0;
        if (retryDelayMs > 0) {
            ULONGLONG now = GetTickCount64();
            if (now < nextRetryTick) {
                waitMs = (DWORD)(nextRetryTick - now);
            }
        } else if (!isStop && lastWriteStartTick != 0) {
            ULONGLONG now = GetTickCount64();
            ULONGLONG minByStart = lastWriteStartTick + minIntervalMs;
            ULONGLONG minByEnd = lastWriteEndTick + postAckGapMs;
            ULONGLONG minNextTick = max(minByStart, minByEnd);
            if (now < minNextTick) {
                waitMs = (DWORD)(minNextTick - now);
            }
        }

        if (waitMs > 0) {
            if (WaitForMultipleObjects(2, handles, FALSE, waitMs) == WAIT_OBJECT_0) {
                break;
            }
            continue;
        }

        // Motor speeds are 16 bit little endian; x * 257 scales 8 to 16 bits.
        UCHAR report[] = {STADIA_RUMBLE_REPORT_ID, strong, strong, weak, weak};
        LARGE_INTEGER qpcFreq, qpcStart, qpcEnd;
        QueryPerformanceFrequency(&qpcFreq);
        QueryPerformanceCounter(&qpcStart);
        ULONGLONG writeStart = GetTickCount64();
        NTSTATUS status;

        lastAttemptedStrong = strong;
        lastAttemptedWeak = weak;

        AcquireSRWLockExclusive(&context->RumbleLock);
        status = context->Transport->SendOutputReport(context, report, sizeof(report));
        ReleaseSRWLockExclusive(&context->RumbleLock);

        QueryPerformanceCounter(&qpcEnd);
        ULONGLONG writeEnd = GetTickCount64();
        lastWriteStartTick = writeStart;
        lastWriteEndTick = writeEnd;
        ULONGLONG elapsedMs = (qpcFreq.QuadPart > 0)
                                  ? (ULONGLONG)(((qpcEnd.QuadPart - qpcStart.QuadPart) * 1000LL) / qpcFreq.QuadPart)
                                  : (writeEnd - writeStart);
        USHORT writeRttMs = (USHORT)min(elapsedMs, (ULONGLONG)65535);

        AcquireSRWLockExclusive(&context->Lock);
        context->LastRumbleLatencyMs = writeRttMs;
        context->RumbleFailed = !NT_SUCCESS(status);
        if (NT_SUCCESS(status)) {
            context->RumbleSentStrong = strong;
            context->RumbleSentWeak = weak;
            context->RumbleStateUnknown = FALSE;
            context->RumbleStopParked = FALSE;
            context->RumbleStopParkWakeCount = 0;
            context->RumbleError = STATUS_SUCCESS;
            context->RumbleWrites++;
        } else {
            context->RumbleStateUnknown = TRUE;
            context->RumbleError = status;
            context->RumbleFailures++;
        }
        shuttingDown = context->RumbleShuttingDown;
        ReleaseSRWLockExclusive(&context->Lock);

        if (NT_SUCCESS(status)) {
            retryDelayMs = 0;
            retryCount = 0;
            lastFailedWasStop = FALSE;
            giveUpNonZero = FALSE;
            if (isStop && shuttingDown) {
                SetEvent(context->RumbleStopDoneEvent);
            }
        } else {
            if (status == STATUS_CANCELLED || status == (NTSTATUS)HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
                break;
            }
            if (shuttingDown) {
                SetEvent(context->RumbleStopDoneEvent);
                break;
            }
            lastFailedWasStop = isStop;
            retryCount++;
            if (isStop) {
                if (retryCount >= RUMBLE_STOP_RETRY_MAX_ATTEMPTS) {
                    // Controller appears out of range or GATT unavailable; park with
                    // cooldown/cap on input-report wakes so we never loop endlessly.
                    AcquireSRWLockExclusive(&context->Lock);
                    context->RumbleStopParked = TRUE;
                    context->RumbleStopParkedTick = GetTickCount64();
                    ReleaseSRWLockExclusive(&context->Lock);
                    if (WaitForMultipleObjects(2, handles, FALSE, INFINITE) == WAIT_OBJECT_0) {
                        break;
                    }
                    AcquireSRWLockExclusive(&context->Lock);
                    context->RumbleStopParked = FALSE;
                    ReleaseSRWLockExclusive(&context->Lock);
                    retryDelayMs = 0;
                    retryCount = 0;
                } else {
                    retryDelayMs = (retryDelayMs == 0)
                                       ? RUMBLE_STOP_RETRY_INITIAL_MS
                                       : min(retryDelayMs * 2, RUMBLE_STOP_RETRY_MAX_MS);
                    nextRetryTick = writeEnd + retryDelayMs;
                }
            } else {
                if (retryCount >= RUMBLE_NONZERO_RETRY_MAX_ATTEMPTS) {
                    giveUpNonZero = TRUE;
                    retryDelayMs = 0;
                } else {
                    retryDelayMs = (retryDelayMs == 0)
                                       ? RUMBLE_NONZERO_RETRY_INITIAL_MS
                                       : min(retryDelayMs * 2, RUMBLE_NONZERO_RETRY_MAX_MS);
                    nextRetryTick = writeEnd + retryDelayMs;
                }
            }
        }
    }

    if (SUCCEEDED(threadInitHr)) {
        PrivateGattThreadUninit();
    }
    return 0;
}

NTSTATUS
StadiaPrepareHardware(WDFDEVICE Device, WDFCMRESLIST ResourcesRaw, WDFCMRESLIST ResourcesTranslated)
{
    UNREFERENCED_PARAMETER(ResourcesRaw);
    UNREFERENCED_PARAMETER(ResourcesTranslated);

    return GetDeviceContext(Device)->Transport->PrepareHardware(Device);
}

NTSTATUS
StadiaD0Entry(WDFDEVICE Device, WDF_POWER_DEVICE_STATE PreviousState)
{
    PDEVICE_CONTEXT context = GetDeviceContext(Device);
    NTSTATUS status;

    UNREFERENCED_PARAMETER(PreviousState);

    // The motors are off after power up, whatever was requested before.
    AcquireSRWLockExclusive(&context->Lock);
    context->RumbleStrong = 0;
    context->RumbleWeak = 0;
    context->RumbleSentStrong = 0;
    context->RumbleSentWeak = 0;
    context->RumbleStateUnknown = TRUE;
    context->RumbleShuttingDown = FALSE;
    context->RumbleStopParked = FALSE;
    context->RumbleStopParkWakeCount = 0;
    context->RumbleStopParkedTick = 0;
    ReleaseSRWLockExclusive(&context->Lock);

    status = context->Transport->Start(context);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    if (context->RumbleThread == NULL) {
        ResetEvent(context->RumbleStopEvent);
        ResetEvent(context->RumbleStopDoneEvent);
        context->RumbleThread = CreateThread(NULL, 0, StadiaRumbleThread, context, 0, NULL);
        if (context->RumbleThread == NULL) {
            StadiaRecordError(context, (NTSTATUS)HRESULT_FROM_WIN32(GetLastError()));
        }
    }
    // Warm up GATT / ensure motors are off asynchronously in the background.
    StadiaSetRumble(context, 0, 0);
    return STATUS_SUCCESS;
}

NTSTATUS
StadiaD0Exit(WDFDEVICE Device, WDF_POWER_DEVICE_STATE TargetState)
{
    PDEVICE_CONTEXT context = GetDeviceContext(Device);
    BOOLEAN needStopWrite;

    UNREFERENCED_PARAMETER(TargetState);

    BOOLEAN flushReleasedKeys = FALSE;

    if (context->TurboTimer != NULL) {
        WdfTimerStop(context->TurboTimer, TRUE);
    }
    if (context->MacroTimer != NULL) {
        WdfTimerStop(context->MacroTimer, TRUE);
    }
    if (context->MouseTimer != NULL) {
        WdfTimerStop(context->MouseTimer, TRUE);
    }

    AcquireSRWLockExclusive(&context->Lock);
    context->TurboHeldMask = 0;
    context->TurboPhaseOff = FALSE;
    context->TurboPrevPhysicalMask = 0;
    context->TurboPrevAssist = FALSE;
    context->PrevCaptureDown = FALSE;
    context->AssistComboUsed = FALSE;
    context->PrevDpadComboHat = STADIA_HAT_RELEASED;
    context->VolHoldDir = 0;
    context->VolGapWait = FALSE;
    context->KeyboardReleaseFirst = FALSE;
    context->ConsumerReleaseFirst = FALSE;
    if (context->KeyboardMod != 0 || context->KeyboardKey != 0) {
        context->KeyboardMod = 0;
        context->KeyboardKey = 0;
        context->KeyboardChanged = TRUE;
        flushReleasedKeys = TRUE;
    } else {
        context->KeyboardChanged = FALSE;
    }
    if (context->ConsumerBits != 0) {
        context->ConsumerBits = 0;
        context->ConsumerChanged = TRUE;
        flushReleasedKeys = TRUE;
    } else {
        context->ConsumerChanged = FALSE;
    }
    context->MouseModeActive = FALSE;
    context->PrevToggleComboDown = FALSE;
    context->ToggleComboConsumed = FALSE;
    context->PrevCloseComboDown = FALSE;
    context->MouseArrowKey = 0;
    context->HapticStrong = 0;
    context->HapticWeak = 0;
    context->HapticUntilTick = 0;
    if (context->MouseSentButtons != 0 || context->MouseButtons != 0) {
        context->MouseButtons = 0;
        context->MouseDx = 0;
        context->MouseDy = 0;
        context->MouseWheel = 0;
        context->MouseHWheel = 0;
        context->MouseChanged = TRUE;
        flushReleasedKeys = TRUE;
    } else {
        context->MouseChanged = FALSE;
    }
    needStopWrite = context->RumbleStateUnknown || context->RumbleSentStrong != 0 ||
                    context->RumbleSentWeak != 0;
    context->RumbleStrong = 0;
    context->RumbleWeak = 0;
    context->RumbleShuttingDown = TRUE;
    if (context->RumbleStopDoneEvent != NULL) {
        ResetEvent(context->RumbleStopDoneEvent);
    }
    ReleaseSRWLockExclusive(&context->Lock);

    if (flushReleasedKeys) {
        PadFlushPendingReads(context);
    }

    if (context->RumbleThread != NULL) {
        if (needStopWrite && context->RumbleWakeEvent != NULL && context->RumbleStopDoneEvent != NULL) {
            SetEvent(context->RumbleWakeEvent);
            WaitForSingleObject(context->RumbleStopDoneEvent, RUMBLE_SHUTDOWN_STOP_WAIT_MS);
        }
        if (context->RumbleStopEvent != NULL) {
            SetEvent(context->RumbleStopEvent);
        }
        WaitForSingleObject(context->RumbleThread, RUMBLE_THREAD_JOIN_TIMEOUT_MS);
        CloseHandle(context->RumbleThread);
        context->RumbleThread = NULL;
    }

    context->Transport->Stop(context);
    return STATUS_SUCCESS;
}


VOID
StadiaSurpriseRemoval(WDFDEVICE Device)
{
    PDEVICE_CONTEXT context = GetDeviceContext(Device);
    BOOLEAN flushReleasedKeys = FALSE;

    // 1. Immediately stop all active WDF timers without waiting
    if (context->TurboTimer != NULL) {
        WdfTimerStop(context->TurboTimer, FALSE);
    }
    if (context->MacroTimer != NULL) {
        WdfTimerStop(context->MacroTimer, FALSE);
    }
    if (context->MouseTimer != NULL) {
        WdfTimerStop(context->MouseTimer, FALSE);
    }
    if (context->RetryTimer != NULL) {
        WdfTimerStop(context->RetryTimer, FALSE);
    }

    // 2. Abort and join the rumble worker thread before stopping transport
    //    so Transport->Stop cannot deadlock on RumbleLock during disconnect/reboot.
    if (context->RumbleStopEvent != NULL) {
        SetEvent(context->RumbleStopEvent);
    }
    BOOLEAN rumbleStopped = TRUE;
    if (context->RumbleThread != NULL) {
        DWORD waitRes = WaitForSingleObject(context->RumbleThread, RUMBLE_THREAD_JOIN_TIMEOUT_MS);
        if (waitRes == WAIT_OBJECT_0) {
            CloseHandle(context->RumbleThread);
            context->RumbleThread = NULL;
        } else {
            // Do not close GattSession out from under a thread still unwinding; DeviceCleanup will join it.
            rumbleStopped = FALSE;
        }
    }

    // 3. Halt underlying transport safely after worker exit
    if (rumbleStopped && context->Transport != NULL && context->Transport->Stop != NULL) {
        context->Transport->Stop(context);
    }

    // 4. Zero all held macro modifiers, keys, consumer controls, and turbo flags
    AcquireSRWLockExclusive(&context->Lock);
    context->Reading = FALSE;
    context->RumbleShuttingDown = TRUE;
    context->TurboHeldMask = 0;
    context->TurboPhaseOff = FALSE;
    context->TurboPrevPhysicalMask = 0;
    context->TurboPrevAssist = FALSE;
    context->PrevCaptureDown = FALSE;
    context->AssistComboUsed = FALSE;
    context->PrevDpadComboHat = STADIA_HAT_RELEASED;
    context->VolHoldDir = 0;
    context->VolGapWait = FALSE;
    context->KeyboardReleaseFirst = FALSE;
    context->ConsumerReleaseFirst = FALSE;

    if (context->KeyboardMod != 0 || context->KeyboardKey != 0) {
        context->KeyboardMod = 0;
        context->KeyboardKey = 0;
        context->KeyboardChanged = TRUE;
        flushReleasedKeys = TRUE;
    } else {
        context->KeyboardChanged = FALSE;
    }

    if (context->ConsumerBits != 0) {
        context->ConsumerBits = 0;
        context->ConsumerChanged = TRUE;
        flushReleasedKeys = TRUE;
    } else {
        context->ConsumerChanged = FALSE;
    }
    context->MouseModeActive = FALSE;
    context->PrevToggleComboDown = FALSE;
    context->ToggleComboConsumed = FALSE;
    context->PrevCloseComboDown = FALSE;
    context->MouseArrowKey = 0;
    context->HapticStrong = 0;
    context->HapticWeak = 0;
    context->HapticUntilTick = 0;
    if (context->MouseSentButtons != 0 || context->MouseButtons != 0) {
        context->MouseButtons = 0;
        context->MouseDx = 0;
        context->MouseDy = 0;
        context->MouseWheel = 0;
        context->MouseHWheel = 0;
        context->MouseChanged = TRUE;
        flushReleasedKeys = TRUE;
    } else {
        context->MouseChanged = FALSE;
    }

    context->RumbleStrong = 0;
    context->RumbleWeak = 0;
    ReleaseSRWLockExclusive(&context->Lock);

    // 5. Release any pending requests with neutral state
    if (flushReleasedKeys) {
        PadFlushPendingReads(context);
    }
}

VOID
StadiaDeviceCleanup(WDFOBJECT DeviceObject)
{
    PDEVICE_CONTEXT context = GetDeviceContext(DeviceObject);

    if (context->RumbleThread != NULL) {
        if (context->RumbleStopEvent != NULL) {
            SetEvent(context->RumbleStopEvent);
        }
        WaitForSingleObject(context->RumbleThread, RUMBLE_THREAD_JOIN_TIMEOUT_MS);
        CloseHandle(context->RumbleThread);
        context->RumbleThread = NULL;
    }
    if (context->RumbleWakeEvent != NULL) {
        CloseHandle(context->RumbleWakeEvent);
        context->RumbleWakeEvent = NULL;
    }
    if (context->RumbleStopEvent != NULL) {
        CloseHandle(context->RumbleStopEvent);
        context->RumbleStopEvent = NULL;
    }
    if (context->RumbleStopDoneEvent != NULL) {
        CloseHandle(context->RumbleStopDoneEvent);
        context->RumbleStopDoneEvent = NULL;
    }
}
