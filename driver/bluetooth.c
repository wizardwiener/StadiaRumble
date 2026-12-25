// Bluetooth transport: the inbox HID over GATT driver stays in the stack and
// this driver sits on top of it, in the same driver host. It asks the driver
// below for Stadia input reports the way the HID class driver would. Stadia
// output reports go around it, through bthserv; further down is why.

#include "winstadia.h"
#include <hidport.h>

#define RETRY_DELAY_MS 500
#define GATT_REOPEN_DELAY_MS 1500
#define GATT_BOOT_WARMUP_DELAY_MS 1500
#define GATT_STOP_REOPEN_DELAY_MS 50
#define GATT_RUMBLE_WRITE_TIMEOUT_MS 500
#define GATT_MAX_CONSECUTIVE_FAILURES 3
#define BLUETOOTH_RUMBLE_MIN_INTERVAL_MS 40
#define BLUETOOTH_RUMBLE_POST_ACK_GAP_MS 12
#define BLUETOOTH_RUMBLE_MIN_DELTA 8
#define BLUETOOTH_ADDRESS_DIGITS 12
// Room for any input report of the controller.
#define READ_BUFFER_LEN 64

#ifndef RO_E_CLOSED
#define RO_E_CLOSED ((HRESULT)0x80000013L)
#endif

EVT_WDF_REQUEST_COMPLETION_ROUTINE EvtBluetoothReadComplete;
EVT_WDF_TIMER EvtBluetoothRetryTimer;

static VOID
ReadFailed(PBLUETOOTH_READER Reader, NTSTATUS Status)
{
    PDEVICE_CONTEXT context = Reader->Context;
    BOOLEAN retry;

    AcquireSRWLockExclusive(&context->Lock);
    Reader->Sent = FALSE;
    // Stopping cancels the reads, that is no error.
    if (Status != STATUS_CANCELLED) {
        context->LastError = Status;
    }
    retry = context->Reading;
    ReleaseSRWLockExclusive(&context->Lock);

    if (retry) {
        WdfTimerStart(context->RetryTimer, WDF_REL_TIMEOUT_IN_MS(RETRY_DELAY_MS));
    }
}

// Sends the reader's request down, unless it is there already or the
// transport is stopped.
static VOID
SendRead(PBLUETOOTH_READER Reader)
{
    PDEVICE_CONTEXT context = Reader->Context;
    WDF_REQUEST_REUSE_PARAMS reuse;
    BOOLEAN send;
    NTSTATUS status;

    AcquireSRWLockExclusive(&context->Lock);
    send = context->Reading && !Reader->Sent;
    if (send) {
        Reader->Sent = TRUE;
    }
    ReleaseSRWLockExclusive(&context->Lock);
    if (!send) {
        return;
    }

    WDF_REQUEST_REUSE_PARAMS_INIT(&reuse, WDF_REQUEST_REUSE_NO_FLAGS, STATUS_SUCCESS);
    WdfRequestReuse(Reader->Request, &reuse);
    status = WdfIoTargetFormatRequestForIoctl(context->LowerDriver, Reader->Request, IOCTL_HID_READ_REPORT, NULL,
                                              NULL, Reader->Buffer, NULL);
    if (NT_SUCCESS(status)) {
        WdfRequestSetCompletionRoutine(Reader->Request, EvtBluetoothReadComplete, Reader);
        if (WdfRequestSend(Reader->Request, context->LowerDriver, WDF_NO_SEND_OPTIONS)) {
            return;
        }
        status = WdfRequestGetStatus(Reader->Request);
    }
    ReadFailed(Reader, status);
}

VOID
EvtBluetoothReadComplete(WDFREQUEST Request, WDFIOTARGET Target, PWDF_REQUEST_COMPLETION_PARAMS Params,
                         WDFCONTEXT Context)
{
    PBLUETOOTH_READER reader = Context;
    PDEVICE_CONTEXT context = reader->Context;
    size_t capacity;
    const UCHAR *report = WdfMemoryGetBuffer(reader->Buffer, &capacity);

    UNREFERENCED_PARAMETER(Request);
    UNREFERENCED_PARAMETER(Target);

    if (!NT_SUCCESS(Params->IoStatus.Status)) {
        ReadFailed(reader, Params->IoStatus.Status);
        return;
    }
    if (Params->IoStatus.Information == 0) {
        // Reading on right away could spin if the driver below keeps doing this.
        ReadFailed(reader, STATUS_NO_DATA_DETECTED);
        return;
    }
    UCHAR reportCopy[READ_BUFFER_LEN];
    size_t bufferedLen = min(min(Params->IoStatus.Information, capacity), sizeof(reportCopy));

    RtlCopyMemory(reportCopy, report, bufferedLen);

    AcquireSRWLockExclusive(&context->Lock);
    reader->Sent = FALSE;
    ReleaseSRWLockExclusive(&context->Lock);
    SendRead(reader);

    StadiaInputReport(context, reportCopy, bufferedLen);
}

VOID
EvtBluetoothRetryTimer(WDFTIMER Timer)
{
    PDEVICE_CONTEXT context = GetDeviceContext(WdfTimerGetParentObject(Timer));

    for (int i = 0; i < BLUETOOTH_READER_COUNT; i++) {
        SendRead(&context->Readers[i]);
    }
}

// Rumble does not go down the HID path. The driver below fails the write with
// 0xC0070057 (invalid parameter), as it does for HidD_SetOutputReport on the
// plain inbox stack. The likely reason is in the controller's GATT table: the
// output report's characteristic (0x2A4D, value handle 0x0044) is declared
// with Read and Write only, where the HID over GATT profile demands Write
// Without Response as well. Protocol Mode and the control point lack it too.
//
// What works is what the driver below uses itself: the WinRT class
// Microsoft.Bluetooth.Profiles.Gatt.Interface.GattClientDevice, served by
// bthserv, with GattClientCharacteristic and GattClientWriteResult next to
// it. It is private, without metadata; private-gatt.cpp calls it by vtable
// slot and writes the characteristic with response.

static VOID
CloseGattSession(PDEVICE_CONTEXT Context)
{
    PrivateGattClose(Context->GattSession);
    Context->GattSession = NULL;
    Context->GattConsecutiveFailures = 0;
}

static BOOLEAN
IsFatalGattError(HRESULT Hr)
{
    return (BOOLEAN)(Hr == RPC_E_DISCONNECTED ||
                     Hr == CO_E_OBJNOTCONNECTED ||
                     Hr == E_HANDLE ||
                     Hr == RO_E_CLOSED ||
                     Hr == E_ACCESSDENIED ||
                     Hr == HRESULT_FROM_WIN32(ERROR_DEVICE_NOT_CONNECTED) ||
                     Hr == HRESULT_FROM_WIN32(ERROR_NOT_FOUND) ||
                     Hr == HRESULT_FROM_WIN32(ERROR_INVALID_DATA) ||
                     Hr == HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED) ||
                     Hr == HRESULT_FROM_WIN32(ERROR_INVALID_FUNCTION) ||
                     Hr == E_UNEXPECTED ||
                     PrivateGattGetFaultStatus() != 0);
}

static NTSTATUS
GetBluetoothAddress(WDFDEVICE Device, UINT64 *Address);

// Opens the session rumble is written through, unless there is one. The
// caller holds RumbleLock.
static HRESULT
OpenGattSession(PDEVICE_CONTEXT Context, BOOLEAN IsStop)
{
    ULONGLONG reopenDelay = (Context->GattOpenStatus == E_PENDING) ? GATT_BOOT_WARMUP_DELAY_MS : (IsStop ? GATT_STOP_REOPEN_DELAY_MS : GATT_REOPEN_DELAY_MS);

    if (Context->GattSession != NULL) {
        return S_OK;
    }
    // An attempt takes seconds to fail, and games write rumble all the time.
    if (Context->GattOpenTick != 0 && GetTickCount64() - Context->GattOpenTick < reopenDelay) {
        return FAILED(Context->GattOpenStatus) ? Context->GattOpenStatus : E_UNEXPECTED;
    }
    if (Context->BluetoothAddress == 0 && Context->Device != NULL) {
        NTSTATUS addrStatus = GetBluetoothAddress(Context->Device, &Context->BluetoothAddress);
        if (!NT_SUCCESS(addrStatus)) {
            StadiaRecordError(Context, addrStatus);
        }
    }
    Context->GattOpenStatus = PrivateGattOpen(Context->BluetoothAddress, STADIA_RUMBLE_REPORT_ID,
                                              Context->RumbleStopEvent, &Context->GattSession);
    Context->GattOpenTick = GetTickCount64();
    Context->GattConsecutiveFailures = 0;
    return Context->GattOpenStatus;
}

// Waits for the controller's answer, up to GATT_RUMBLE_WRITE_TIMEOUT_MS.
// Transient write failures keep the discovered GATT session open to avoid
// unnecessary GATT re-scans; only fatal session errors or repeated consecutive
// failures trigger a session reopen.
static NTSTATUS
BluetoothSendOutputReport(PDEVICE_CONTEXT Context, PUCHAR Report, size_t Length)
{
    BOOLEAN started;
    BOOLEAN isStop;
    HRESULT hr;

    AcquireSRWLockShared(&Context->Lock);
    started = Context->Reading;
    ReleaseSRWLockShared(&Context->Lock);
    if (!started) {
        return STATUS_DEVICE_NOT_READY;
    }

    isStop = Length >= 5 && Report[1] == 0 && Report[2] == 0 && Report[3] == 0 && Report[4] == 0;
    hr = OpenGattSession(Context, isStop);
    if (SUCCEEDED(hr)) {
        if (Context->GattSession == NULL) {
            hr = E_UNEXPECTED;
        } else {
            // The report ID is in the characteristic's Report Reference
            // descriptor, not in its value.
            hr = PrivateGattWrite(Context->GattSession, Report + 1, (ULONG)(Length - 1),
                                  GATT_RUMBLE_WRITE_TIMEOUT_MS, Context->RumbleStopEvent);
        }
        if (SUCCEEDED(hr)) {
            Context->GattConsecutiveFailures = 0;
        } else if (hr != HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
            Context->GattConsecutiveFailures++;
            if (IsFatalGattError(hr) ||
                Context->GattConsecutiveFailures >= GATT_MAX_CONSECUTIVE_FAILURES) {
                CloseGattSession(Context);
                Context->GattOpenStatus = hr;
                Context->GattOpenTick = GetTickCount64();
            }
        }
    }
    return (NTSTATUS)hr;
}

static NTSTATUS
GetBluetoothAddress(WDFDEVICE Device, UINT64 *Address)
{
    // DEVPKEY_Bluetooth_DeviceAddress: twelve hex digits.
    static const DEVPROPKEY addressKey = {
        {0x2bd67d8b, 0x8beb, 0x48d5, {0x87, 0xe0, 0x6c, 0xda, 0x34, 0x28, 0x04, 0x0a}}, 1
    };
    WDF_DEVICE_PROPERTY_DATA property;
    WDF_OBJECT_ATTRIBUTES attributes;
    WDFMEMORY memory;
    DEVPROPTYPE type;
    NTSTATUS status;
    size_t size;
    WCHAR *text;
    WCHAR *end;

    WDF_DEVICE_PROPERTY_DATA_INIT(&property, &addressKey);
    WDF_OBJECT_ATTRIBUTES_INIT(&attributes);
    attributes.ParentObject = Device;
    status = WdfDeviceAllocAndQueryPropertyEx(Device, &property, NonPagedPoolNx, &attributes, &memory, &type);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    status = STATUS_INVALID_PARAMETER;
    text = WdfMemoryGetBuffer(memory, &size);
    if (text != NULL) {
        if (type == DEVPROP_TYPE_UINT64 && size == sizeof(UINT64)) {
            UINT64 rawAddress = 0;
            RtlCopyMemory(&rawAddress, text, sizeof(rawAddress));
            if (rawAddress != 0) {
                *Address = rawAddress;
                status = STATUS_SUCCESS;
            }
        } else if (type == DEVPROP_TYPE_STRING && size >= BLUETOOTH_ADDRESS_DIGITS * sizeof(WCHAR)) {
            WCHAR digits[BLUETOOTH_ADDRESS_DIGITS + 1];
            size_t maxChars = size / sizeof(WCHAR);
            size_t digitCount = 0;
            BOOLEAN valid = TRUE;

            for (size_t i = 0; i < maxChars && text[i] != L'\0'; i++) {
                WCHAR ch = text[i];
                if (ch == L':' || ch == L'-' || ch == L' ' || ch == L'\t') {
                    continue;
                }
                if (!((ch >= L'0' && ch <= L'9') ||
                      (ch >= L'a' && ch <= L'f') ||
                      (ch >= L'A' && ch <= L'F'))) {
                    valid = FALSE;
                    break;
                }
                if (digitCount >= BLUETOOTH_ADDRESS_DIGITS) {
                    valid = FALSE;
                    break;
                }
                digits[digitCount++] = ch;
            }

            if (valid && digitCount == BLUETOOTH_ADDRESS_DIGITS) {
                digits[BLUETOOTH_ADDRESS_DIGITS] = L'\0';
                *Address = _wcstoui64(digits, &end, 16);
                if (end == digits + BLUETOOTH_ADDRESS_DIGITS && *Address != 0) {
                    status = STATUS_SUCCESS;
                }
            }
        }
    }
    WdfObjectDelete(memory);
    return status;
}

static NTSTATUS
BluetoothPrepareHardware(WDFDEVICE Device)
{
    PDEVICE_CONTEXT context = GetDeviceContext(Device);
    WDF_OBJECT_ATTRIBUTES attributes;
    WDF_TIMER_CONFIG timerConfig;
    NTSTATUS status;

    // Survives a stop and restart of the device, so set it up only once.
    if (context->LowerDriver != NULL) {
        return STATUS_SUCCESS;
    }

    WDF_OBJECT_ATTRIBUTES_INIT(&attributes);
    attributes.ParentObject = Device;
    for (int i = 0; i < BLUETOOTH_READER_COUNT; i++) {
        PBLUETOOTH_READER reader = &context->Readers[i];

        reader->Context = context;
        status = WdfRequestCreate(&attributes, WdfDeviceGetIoTarget(Device), &reader->Request);
        if (!NT_SUCCESS(status)) {
            return status;
        }
        status = WdfMemoryCreate(&attributes, NonPagedPoolNx, 0, READ_BUFFER_LEN, &reader->Buffer, NULL);
        if (!NT_SUCCESS(status)) {
            return status;
        }
    }

    WDF_TIMER_CONFIG_INIT(&timerConfig, EvtBluetoothRetryTimer);
    timerConfig.AutomaticSerialization = FALSE;
    status = WdfTimerCreate(&timerConfig, &attributes, &context->RetryTimer);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    // Only rumble needs the address, so input works without.
    status = GetBluetoothAddress(Device, &context->BluetoothAddress);
    if (!NT_SUCCESS(status)) {
        StadiaRecordError(context, status);
    }

    context->LowerDriver = WdfDeviceGetIoTarget(Device);
    return STATUS_SUCCESS;
}

static NTSTATUS
BluetoothStart(PDEVICE_CONTEXT Context)
{
    NTSTATUS status = WdfIoTargetStart(Context->LowerDriver);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    AcquireSRWLockExclusive(&Context->Lock);
    Context->Reading = TRUE;
    ReleaseSRWLockExclusive(&Context->Lock);
    for (int i = 0; i < BLUETOOTH_READER_COUNT; i++) {
        SendRead(&Context->Readers[i]);
    }

    // Retry address lookup if it was not yet available during PrepareHardware.
    if (Context->BluetoothAddress == 0 && Context->Device != NULL) {
        NTSTATUS addrStatus = GetBluetoothAddress(Context->Device, &Context->BluetoothAddress);
        if (!NT_SUCCESS(addrStatus)) {
            StadiaRecordError(Context, addrStatus);
        }
    }

    // Reset session backoff; the dedicated rumble thread opens the GATT
    // session asynchronously right after D0Entry so PnP start is never blocked.
    AcquireSRWLockExclusive(&Context->RumbleLock);
    Context->GattOpenTick = GetTickCount64();
    Context->GattOpenStatus = E_PENDING;
    Context->GattConsecutiveFailures = 0;
    ReleaseSRWLockExclusive(&Context->RumbleLock);

    return STATUS_SUCCESS;
}

static VOID
BluetoothStop(PDEVICE_CONTEXT Context)
{
    // Keep the lock-order consistent with the rumble thread: the write path takes
    // RumbleLock before Context->Lock. Reversing the order here can deadlock one
    // path while the other is mid-write.
    // Stop reads first so HidOverGatt cannot stall behind a pending GATT close during reboot/sleep.
    AcquireSRWLockExclusive(&Context->Lock);
    Context->Reading = FALSE;
    ReleaseSRWLockExclusive(&Context->Lock);

    // A retry that slips in after this finds Reading cleared and does nothing.
    WdfTimerStop(Context->RetryTimer, TRUE);
    WdfIoTargetStop(Context->LowerDriver, WdfIoTargetCancelSentIo);

    // Keep consistent lock order (RumbleThread is joined before Transport->Stop in D0Exit/SurpriseRemoval).
    AcquireSRWLockExclusive(&Context->RumbleLock);
    CloseGattSession(Context);
    ReleaseSRWLockExclusive(&Context->RumbleLock);
}

const TRANSPORT BluetoothTransport = {
    BluetoothPrepareHardware,
    BluetoothStart,
    BluetoothStop,
    BluetoothSendOutputReport,
    BLUETOOTH_RUMBLE_MIN_INTERVAL_MS,
    BLUETOOTH_RUMBLE_POST_ACK_GAP_MS,
    BLUETOOTH_RUMBLE_MIN_DELTA,
};
