/*
 * PROJECT:     ReactOS Game Controller Stack
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     HID collection probe, input reads, report translation and rumble
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "xinputhid.h"

#define NDEBUG
#include <debug.h>

/* Usages outside the generic desktop and button pages */
#define XIH_PAGE_DEVICE_CONTROLS   0x06
#define XIH_USAGE_BATTERY          0x20
#define XIH_USAGE_MAIN_MENU        0x85
#define XIH_PAGE_PID               0x0F
#define XIH_USAGE_PID_DURATION     0x50
#define XIH_USAGE_PID_MAGNITUDE    0x70
#define XIH_USAGE_PID_LOOP_COUNT   0x7C
#define XIH_USAGE_PID_ACTUATORS    0x97
#define XIH_USAGE_PID_START_DELAY  0xA7

/* Button usages the parser adds or strips */
#define XIH_BUTTON_GUIDE   11
#define XIH_BUTTON_SHARE   12

/* Synchronous HID requests give up after this long */
#define XIH_HID_TIMEOUT_MS  250

/* Minimum spacing of rumble writes */
#define XIH_WRITE_SPACING_MS  10

/* The Xbox One pad that rumbles without the write throttle */
#define XIH_UNTHROTTLED_VID  0x045E
#define XIH_UNTHROTTLED_PID  0x02FF

/* Hat switch position to XUSB d-pad bits */
static const UCHAR XihHatToDpad[16] =
{
    0x00, 0x01, 0x09, 0x08, 0x0A, 0x02, 0x06, 0x04,
    0x05, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
};

static EVT_WDF_REQUEST_COMPLETION_ROUTINE XihEvtReadComplete;

PHIDP_PREPARSED_DATA
NTAPI
XihSubstitutePreparsed(VOID)
{
    return XihGlobals.Substitute.CollectionDesc[0].PreparsedData;
}

BOOLEAN
NTAPI
XihIsGamepad(
    _In_ PXIH_DEVICE Dev)
{
    return Dev->PreparsedMemory &&
           (Dev->Caps.Usage == HID_USAGE_GENERIC_JOYSTICK ||
            Dev->Caps.Usage == HID_USAGE_GENERIC_GAMEPAD);
}

static
PHIDP_PREPARSED_DATA
NTAPI
XihPreparsed(
    _In_ PXIH_DEVICE Dev)
{
    return (PHIDP_PREPARSED_DATA)WdfMemoryGetBuffer(Dev->PreparsedMemory, NULL);
}

static
BOOLEAN
NTAPI
XihTargetGone(
    _In_ PXIH_DEVICE Dev)
{
    return Dev->Removed ||
           (Dev->SelfTarget && WdfIoTargetGetState(Dev->SelfTarget) > WdfIoTargetStopped);
}

static
LONGLONG
NTAPI
XihMsSinceWrite(
    _In_ PXIH_DEVICE Dev)
{
    LARGE_INTEGER Frequency;
    LARGE_INTEGER Now;

    Now = KeQueryPerformanceCounter(&Frequency);
    if (Now.QuadPart < Dev->LastWrite.QuadPart || !Frequency.QuadPart)
        return 0;

    return ((Now.QuadPart - Dev->LastWrite.QuadPart) * 1000) / Frequency.QuadPart;
}

/**
 * @brief
 * Sends an IOCTL, or a write when IoControlCode is zero, to the collection PDO and waits.
 */
static
NTSTATUS
NTAPI
XihPerformOp(
    _In_ PXIH_DEVICE Dev,
    _In_ ULONG IoControlCode,
    _In_ WDFMEMORY Memory)
{
    WDF_MEMORY_DESCRIPTOR Descriptor;
    WDF_REQUEST_SEND_OPTIONS Options;
    WDFIOTARGET Lower;

    if (XihTargetGone(Dev))
    {
        Dev->Removed = TRUE;
        return STATUS_DEVICE_NOT_CONNECTED;
    }

    Lower = WdfDeviceGetIoTarget(Dev->Device);
    WDF_MEMORY_DESCRIPTOR_INIT_HANDLE(&Descriptor, Memory, NULL);
    WDF_REQUEST_SEND_OPTIONS_INIT(&Options, WDF_REQUEST_SEND_OPTION_TIMEOUT);
    WDF_REQUEST_SEND_OPTIONS_SET_TIMEOUT(&Options, WDF_REL_TIMEOUT_IN_MS(XIH_HID_TIMEOUT_MS));

    if (IoControlCode)
    {
        return WdfIoTargetSendIoctlSynchronously(Lower, NULL, IoControlCode, NULL,
                                                 &Descriptor, &Options, NULL);
    }

    return WdfIoTargetSendWriteSynchronously(Lower, NULL, &Descriptor, NULL, &Options, NULL);
}

static
UCHAR
NTAPI
XihPercent(
    _In_ UCHAR Value)
{
    return (UCHAR)((Value * 100) / 255);
}

/**
 * @brief
 * Fills a PID output report: infinite duration, 0xEB loops, no delay, all four actuators.
 */
static
NTSTATUS
NTAPI
XihBuildRumble(
    _In_ PXIH_DEVICE Dev,
    _In_ WDFMEMORY Memory,
    _In_ UCHAR Left,
    _In_ UCHAR Right,
    _In_ UCHAR LeftTrigger,
    _In_ UCHAR RightTrigger)
{
    PHIDP_PREPARSED_DATA Preparsed = XihPreparsed(Dev);
    CHAR Magnitude[4];
    size_t Size;
    PCHAR Report;
    NTSTATUS Status;

    Report = (PCHAR)WdfMemoryGetBuffer(Memory, &Size);
    RtlZeroMemory(Report, Size);

    Status = HidP_SetUsageValue(HidP_Output, XIH_PAGE_PID, 0, XIH_USAGE_PID_DURATION, 0xFF,
                                Preparsed, Report, (ULONG)Size);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = HidP_SetUsageValue(HidP_Output, XIH_PAGE_PID, 0, XIH_USAGE_PID_LOOP_COUNT, 0xEB,
                                Preparsed, Report, (ULONG)Size);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = HidP_SetUsageValue(HidP_Output, XIH_PAGE_PID, 0, XIH_USAGE_PID_START_DELAY, 0,
                                Preparsed, Report, (ULONG)Size);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = HidP_SetUsageValue(HidP_Output, XIH_PAGE_PID, 0, XIH_USAGE_PID_ACTUATORS, 0x0F,
                                Preparsed, Report, (ULONG)Size);
    if (!NT_SUCCESS(Status))
        return Status;

    Magnitude[0] = (CHAR)XihPercent(LeftTrigger);
    Magnitude[1] = (CHAR)XihPercent(RightTrigger);
    Magnitude[2] = (CHAR)XihPercent(Left);
    Magnitude[3] = (CHAR)XihPercent(Right);

    return HidP_SetUsageValueArray(HidP_Output, XIH_PAGE_PID, 0, XIH_USAGE_PID_MAGNITUDE,
                                   Magnitude, sizeof(Magnitude), Preparsed, Report, (ULONG)Size);
}

static
NTSTATUS
NTAPI
XihCreateBuffer(
    _In_ PXIH_DEVICE Dev,
    _In_ size_t Size,
    _Out_ WDFMEMORY *Memory)
{
    WDF_OBJECT_ATTRIBUTES Attributes;

    WDF_OBJECT_ATTRIBUTES_INIT(&Attributes);
    Attributes.ParentObject = Dev->Device;
    return WdfMemoryCreate(&Attributes, NonPagedPoolNx, XIH_POOL_TAG, Size, Memory, NULL);
}

static
VOID
NTAPI
XihDeleteObject(
    _Inout_ PVOID Handle)
{
    WDFOBJECT *Object = (WDFOBJECT *)Handle;

    if (*Object)
    {
        WdfObjectDelete(*Object);
        *Object = NULL;
    }
}

static
NTSTATUS
NTAPI
XihCreateThrottle(
    _In_ PXIH_DEVICE Dev)
{
    WDF_OBJECT_ATTRIBUTES Attributes;
    WDF_TIMER_CONFIG TimerConfig;
    WDF_WORKITEM_CONFIG WorkConfig;
    NTSTATUS Status;

    WDF_TIMER_CONFIG_INIT(&TimerConfig, XihEvtThrottleTimer);
    TimerConfig.AutomaticSerialization = FALSE;
    WDF_OBJECT_ATTRIBUTES_INIT(&Attributes);
    Attributes.ParentObject = Dev->Device;
    Attributes.ExecutionLevel = WdfExecutionLevelPassive;
    Status = WdfTimerCreate(&TimerConfig, &Attributes, &Dev->ThrottleTimer);
    if (!NT_SUCCESS(Status))
        return Status;

    WDF_WORKITEM_CONFIG_INIT(&WorkConfig, XihEvtThrottleWork);
    WorkConfig.AutomaticSerialization = FALSE;
    WDF_OBJECT_ATTRIBUTES_INIT(&Attributes);
    Attributes.ParentObject = Dev->Device;
    Status = WdfWorkItemCreate(&WorkConfig, &Attributes, &Dev->ThrottleWork);
    if (!NT_SUCCESS(Status))
        return Status;

    /* All zero rumble, sent when a new report can't be built */
    return XihBuildRumble(Dev, Dev->QuiesceReport, 0, 0, 0, 0);
}

/**
 * @brief
 * Reads the collection identity and preparsed data from hidclass and sizes the report buffers.
 * Runs until a vendor ID is known.
 */
NTSTATUS
NTAPI
XihProbeCollection(
    _In_ PXIH_DEVICE Dev)
{
    HID_COLLECTION_INFORMATION Info;
    HIDP_VALUE_CAPS ValueCaps;
    USHORT CapsCount;
    WDFMEMORY Memory;
    ULONG MaxUsages;
    NTSTATUS Status;
    ULONG Index;

    if (Dev->VendorId)
        return STATUS_SUCCESS;

    RtlZeroMemory(&Info, sizeof(Info));
    Status = WdfMemoryCreatePreallocated(WDF_NO_OBJECT_ATTRIBUTES, &Info, sizeof(Info), &Memory);
    if (NT_SUCCESS(Status))
    {
        Status = XihPerformOp(Dev, IOCTL_HID_GET_COLLECTION_INFORMATION, Memory);
        WdfObjectDelete(Memory);
    }
    if (!NT_SUCCESS(Status))
        goto Fail;

    Dev->VendorId = Info.VendorID;
    Dev->ProductId = Info.ProductID;
    Dev->Version = Info.VersionNumber;
    if (!Info.DescriptorSize)
        return STATUS_SUCCESS;

    Status = XihCreateBuffer(Dev, Info.DescriptorSize, &Dev->PreparsedMemory);
    if (!NT_SUCCESS(Status))
        goto Fail;

    Status = XihPerformOp(Dev, IOCTL_HID_GET_COLLECTION_DESCRIPTOR, Dev->PreparsedMemory);
    if (!NT_SUCCESS(Status))
        goto Fail;

    Status = HidP_GetCaps(XihPreparsed(Dev), &Dev->Caps);
    if (!NT_SUCCESS(Status))
        goto Fail;

    /* Anything but a joystick or gamepad is passed through untouched */
    if (!XihIsGamepad(Dev))
        return STATUS_SUCCESS;

    MaxUsages = HidP_MaxUsageListLength(HidP_Input, HID_USAGE_PAGE_BUTTON, XihPreparsed(Dev));

    RtlZeroMemory(&ValueCaps, sizeof(ValueCaps));
    CapsCount = 1;
    (VOID)HidP_GetSpecificValueCaps(HidP_Input, XIH_PAGE_DEVICE_CONTROLS, 0, XIH_USAGE_BATTERY,
                                    &ValueCaps, &CapsCount, XihPreparsed(Dev));
    if (ValueCaps.ReportID)
        Dev->BatteryHasReportId = TRUE;

    for (Index = 0; Index < XIH_READ_SLOTS; Index++)
    {
        Status = XihCreateBuffer(Dev, Dev->Caps.InputReportByteLength, &Dev->Slots[Index].Buffer);
        if (!NT_SUCCESS(Status))
            goto Fail;
    }

    Status = XihCreateBuffer(Dev, XihGlobals.SubstituteCaps.InputReportByteLength,
                             &Dev->TranslatedReport);
    if (!NT_SUCCESS(Status))
        goto Fail;

    /* Room for the guide, share and view usages the parser appends */
    Status = XihCreateBuffer(Dev, (MaxUsages + 3) * sizeof(USAGE), &Dev->UsageList);
    if (!NT_SUCCESS(Status))
        goto Fail;

    if (Dev->Caps.OutputReportByteLength)
    {
        Status = XihCreateBuffer(Dev, Dev->Caps.OutputReportByteLength, &Dev->QuiesceReport);
        if (!NT_SUCCESS(Status))
            goto Fail;

        if (Dev->VendorId != XIH_UNTHROTTLED_VID || Dev->ProductId != XIH_UNTHROTTLED_PID)
        {
            Status = XihCreateThrottle(Dev);
            if (!NT_SUCCESS(Status))
                goto Fail;

            Dev->Throttled = TRUE;
        }
    }

    return STATUS_SUCCESS;

Fail:
    DPRINT1("Collection probe failed 0x%lx\n", Status);
    Dev->VendorId = 0;
    Dev->ProductId = 0;
    Dev->Version = 0;
    XihDeleteObject(&Dev->PreparsedMemory);
    for (Index = 0; Index < XIH_READ_SLOTS; Index++)
        XihDeleteObject(&Dev->Slots[Index].Buffer);
    XihDeleteObject(&Dev->TranslatedReport);
    XihDeleteObject(&Dev->UsageList);
    XihDeleteObject(&Dev->QuiesceReport);
    XihDeleteObject(&Dev->ThrottleTimer);
    XihDeleteObject(&Dev->ThrottleWork);
    Dev->Throttled = FALSE;
    return Status;
}

static
LONG
NTAPI
XihFindSlot(
    _In_ PXIH_DEVICE Dev)
{
    LONG Index;

    for (Index = 0; Index < XIH_READ_SLOTS; Index++)
    {
        if (!Dev->Slots[Index].Request || Dev->Slots[Index].Free)
            return Index;
    }

    return -1;
}

/**
 * @brief
 * Opens the XUSB interface of this very device so the reads carry a file object hidclass accepts.
 */
static
NTSTATUS
NTAPI
XihOpenSelf(
    _In_ PXIH_DEVICE Dev,
    _Out_ WDFIOTARGET *Target)
{
    WDF_IO_TARGET_OPEN_PARAMS Open;
    WDF_OBJECT_ATTRIBUTES Attributes;
    UNICODE_STRING Name;
    WDFSTRING String;
    NTSTATUS Status;

    *Target = NULL;

    WDF_OBJECT_ATTRIBUTES_INIT(&Attributes);
    Attributes.ParentObject = Dev->Device;
    if (!NT_SUCCESS(WdfStringCreate(NULL, &Attributes, &String)))
        return STATUS_DEVICE_NOT_READY;

    if (!NT_SUCCESS(WdfDeviceRetrieveDeviceInterfaceString(Dev->Device, &XihInterfaceGuid,
                                                           NULL, String)))
    {
        WdfObjectDelete(String);
        return STATUS_DEVICE_NOT_READY;
    }
    WdfStringGetUnicodeString(String, &Name);

    Status = WdfIoTargetCreate(Dev->Device, WDF_NO_OBJECT_ATTRIBUTES, Target);
    if (NT_SUCCESS(Status))
    {
        WDF_IO_TARGET_OPEN_PARAMS_INIT_OPEN_BY_NAME(&Open, &Name, GENERIC_READ | GENERIC_WRITE);
        Open.ShareAccess = FILE_SHARE_READ | FILE_SHARE_WRITE;
        Open.FileAttributes = 0;
        Open.CreateDisposition = FILE_OPEN;
        Open.CreateOptions = FILE_NON_DIRECTORY_FILE;

        Status = WdfIoTargetOpen(*Target, &Open);
        if (!NT_SUCCESS(Status))
        {
            WdfObjectDelete(*Target);
            *Target = NULL;
        }
    }

    WdfObjectDelete(String);
    return Status;
}

/**
 * @brief
 * Puts one read on a free slot. Reads go to the self target and come back through OnIoRead.
 */
static
NTSTATUS
NTAPI
XihIssueRead(
    _In_ PXIH_DEVICE Dev)
{
    WDF_OBJECT_ATTRIBUTES Attributes;
    WDFIOTARGET Opened = NULL;
    WDFIOTARGET Stale = NULL;
    WDFREQUEST Request = NULL;
    PXIH_READ_SLOT Slot;
    NTSTATUS Status;
    LONG Index;

    if (XihTargetGone(Dev))
    {
        Dev->Removed = TRUE;
        return STATUS_DEVICE_NOT_CONNECTED;
    }

    if (!Dev->SelfTarget)
    {
        Status = XihOpenSelf(Dev, &Opened);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    WdfSpinLockAcquire(Dev->Lock);

    /* Another caller may have opened it first */
    if (Dev->SelfTarget)
        Stale = Opened;
    else
        Dev->SelfTarget = Opened;

    Index = XihFindSlot(Dev);
    if (Index < 0 || Dev->Removed)
    {
        Status = STATUS_INVALID_DEVICE_REQUEST;
        goto Done;
    }
    Slot = &Dev->Slots[Index];

    if (Slot->Request)
    {
        Request = Slot->Request;
        Slot->Free = FALSE;
    }
    else
    {
        WDF_OBJECT_ATTRIBUTES_INIT(&Attributes);
        Attributes.ParentObject = Dev->Device;
        Status = WdfRequestCreate(&Attributes, Dev->SelfTarget, &Request);
        if (NT_ERROR(Status))
            goto Done;

        Slot->Request = Request;
    }

    Status = WdfIoTargetFormatRequestForRead(Dev->SelfTarget, Request, Slot->Buffer, NULL, NULL);
    if (NT_SUCCESS(Status))
    {
        WdfRequestSetCompletionRoutine(Request, XihEvtReadComplete, Dev);
        Slot->Sending = TRUE;
        WdfSpinLockRelease(Dev->Lock);

        if (!WdfRequestSend(Request, Dev->SelfTarget, WDF_NO_SEND_OPTIONS))
        {
            Status = WdfRequestGetStatus(Request);
            if (NT_SUCCESS(Status))
                Status = STATUS_UNSUCCESSFUL;
        }

        WdfSpinLockAcquire(Dev->Lock);
        Slot->Sending = FALSE;
    }

    if (NT_ERROR(Status) && Slot->Request == Request)
    {
        Slot->Request = NULL;
        Slot->Sending = FALSE;
        Slot->Free = FALSE;
        WdfObjectDelete(Request);
    }

Done:
    WdfSpinLockRelease(Dev->Lock);
    if (Stale)
        WdfObjectDelete(Stale);
    return Status;
}

/**
 * @brief
 * Keeps a read in flight once XInput or a HID client has touched the device.
 */
NTSTATUS
NTAPI
XihStartInput(
    _In_ PXIH_DEVICE Dev)
{
    if (XihFindSlot(Dev) < 0)
        return STATUS_SUCCESS;

    if (Dev->PreparsedMemory && Dev->Slots[0].Buffer)
        return XihIssueRead(Dev);

    XihProbeCollection(Dev);
    if (Dev->Slots[0].Buffer && XihIsGamepad(Dev))
        return XihIssueRead(Dev);

    return STATUS_DEVICE_NOT_READY;
}

/**
 * @brief
 * Turns a GIP style HID report into pad state and refreshes the translated report.
 * @return TRUE when the state changed.
 */
static
BOOLEAN
NTAPI
XihParseReport(
    _In_ PXIH_DEVICE Dev,
    _In_reads_bytes_(Length) PCHAR Report,
    _In_ ULONG Length)
{
    PHIDP_PREPARSED_DATA Preparsed = XihPreparsed(Dev);
    PHIDP_PREPARSED_DATA Substitute;
    size_t ListSize;
    size_t OutSize;
    PUSAGE Usages;
    PCHAR Out;
    ULONG Capacity;
    ULONG Count;
    ULONG Value;
    ULONG Index;
    ULONG Combined;
    XIH_PAD Pad;
    USHORT Z;

    Usages = (PUSAGE)WdfMemoryGetBuffer(Dev->UsageList, &ListSize);
    Capacity = (ULONG)(ListSize / sizeof(*Usages));
    RtlZeroMemory(&Pad, sizeof(Pad));

    if (NT_SUCCESS(HidP_GetUsageValue(HidP_Input, HID_USAGE_PAGE_GENERIC, 0,
                                      HID_USAGE_GENERIC_HATSWITCH, &Value, Preparsed,
                                      Report, Length)))
    {
        Pad.Hat = (UCHAR)(Value & 0x0F);
    }

    Pad.LeftX = Pad.LeftY = Pad.RightX = Pad.RightY = 0x8000;
    if (NT_SUCCESS(HidP_GetUsageValue(HidP_Input, HID_USAGE_PAGE_GENERIC, 0, HID_USAGE_GENERIC_X,
                                      &Value, Preparsed, Report, Length)))
    {
        Pad.LeftX = (USHORT)Value;
    }
    if (NT_SUCCESS(HidP_GetUsageValue(HidP_Input, HID_USAGE_PAGE_GENERIC, 0, HID_USAGE_GENERIC_Y,
                                      &Value, Preparsed, Report, Length)))
    {
        Pad.LeftY = (USHORT)Value;
    }
    if (NT_SUCCESS(HidP_GetUsageValue(HidP_Input, HID_USAGE_PAGE_GENERIC, 0, HID_USAGE_GENERIC_RX,
                                      &Value, Preparsed, Report, Length)))
    {
        Pad.RightX = (USHORT)Value;
    }
    if (NT_SUCCESS(HidP_GetUsageValue(HidP_Input, HID_USAGE_PAGE_GENERIC, 0, HID_USAGE_GENERIC_RY,
                                      &Value, Preparsed, Report, Length)))
    {
        Pad.RightY = (USHORT)Value;
    }

    /* Triggers are 10 bit on Z and Rz */
    if (NT_SUCCESS(HidP_GetUsageValue(HidP_Input, HID_USAGE_PAGE_GENERIC, 0, HID_USAGE_GENERIC_Z,
                                      &Value, Preparsed, Report, Length)))
    {
        Pad.LeftTrigger = (USHORT)(Value & 0x3FF);
    }
    if (NT_SUCCESS(HidP_GetUsageValue(HidP_Input, HID_USAGE_PAGE_GENERIC, 0, HID_USAGE_GENERIC_RZ,
                                      &Value, Preparsed, Report, Length)))
    {
        Pad.RightTrigger = (USHORT)(Value & 0x3FF);
    }

    /* The guide button is System Main Menu on the generic desktop page */
    Count = Capacity;
    if (NT_SUCCESS(HidP_GetUsages(HidP_Input, HID_USAGE_PAGE_GENERIC, 0, Usages, &Count,
                                  Preparsed, Report, Length)) &&
        Count && Usages[0] == XIH_USAGE_MAIN_MENU)
    {
        Pad.Extra |= XIH_EXTRA_GUIDE;
    }

    Count = Capacity;
    if (NT_SUCCESS(HidP_GetUsages(HidP_Input, HID_USAGE_PAGE_BUTTON, 0, Usages, &Count,
                                  Preparsed, Report, Length)))
    {
        for (Index = 0; Index < Count; Index++)
        {
            switch (Usages[Index])
            {
                case 1: case 2: case 3: case 4:
                case 5: case 6: case 7: case 8:
                    Pad.Face |= (UCHAR)(1 << (Usages[Index] - 1));
                    break;
                case 9:
                    Pad.Extra |= XIH_EXTRA_LTHUMB;
                    break;
                case 10:
                    Pad.Extra |= XIH_EXTRA_RTHUMB;
                    break;
                case XIH_BUTTON_GUIDE:
                    Pad.Extra |= XIH_EXTRA_GUIDE;
                    break;
                case XIH_BUTTON_SHARE:
                    Pad.Extra |= XIH_EXTRA_SHARE;
                    break;
                case 13: case 14: case 15: case 16:
                    /* Paddles P1 to P4 */
                    Pad.Extra |= (UCHAR)(0x04 << (Usages[Index] - 13));
                    break;
                default:
                    break;
            }
        }

        /* The translated report carries guide and share as buttons 11 and 12 */
        if ((Pad.Extra & XIH_EXTRA_GUIDE) && Count < Capacity)
            Usages[Count++] = XIH_BUTTON_GUIDE;
        if ((Pad.Extra & XIH_EXTRA_SHARE) && Count < Capacity)
            Usages[Count++] = XIH_BUTTON_SHARE;

        if (XihGlobals.ChordMask)
        {
            Combined = Pad.Face | ((Pad.Extra & (XIH_EXTRA_LTHUMB | XIH_EXTRA_RTHUMB)) << 8);
            Pad.ChordMatched = (XihGlobals.ChordMask & Combined) == XihGlobals.ChordMask;
        }
    }
    else
    {
        Count = 0;
    }

    if (RtlCompareMemory(&Pad, &Dev->Pad, sizeof(Pad)) == sizeof(Pad))
        return FALSE;

    Dev->Pad = Pad;
    if (!XihGlobals.SubstituteCaps.InputReportByteLength)
        return TRUE;

    Out = (PCHAR)WdfMemoryGetBuffer(Dev->TranslatedReport, &OutSize);
    RtlZeroMemory(Out, OutSize);
    Substitute = XihSubstitutePreparsed();

    HidP_SetUsageValue(HidP_Input, HID_USAGE_PAGE_GENERIC, 0, HID_USAGE_GENERIC_HATSWITCH,
                       Pad.Hat & 0x0F, Substitute, Out, (ULONG)OutSize);
    HidP_SetUsageValue(HidP_Input, HID_USAGE_PAGE_GENERIC, 0, HID_USAGE_GENERIC_X,
                       Pad.LeftX, Substitute, Out, (ULONG)OutSize);
    HidP_SetUsageValue(HidP_Input, HID_USAGE_PAGE_GENERIC, 0, HID_USAGE_GENERIC_Y,
                       Pad.LeftY, Substitute, Out, (ULONG)OutSize);
    HidP_SetUsageValue(HidP_Input, HID_USAGE_PAGE_GENERIC, 0, HID_USAGE_GENERIC_RX,
                       Pad.RightX, Substitute, Out, (ULONG)OutSize);
    HidP_SetUsageValue(HidP_Input, HID_USAGE_PAGE_GENERIC, 0, HID_USAGE_GENERIC_RY,
                       Pad.RightY, Substitute, Out, (ULONG)OutSize);

    /* A nexus owner hides the first guide press from HID clients */
    if (XihGlobals.NexusPid && (Pad.Extra & XIH_EXTRA_GUIDE))
    {
        for (Index = 0; Index < Count; Index++)
        {
            if (Usages[Index] == XIH_BUTTON_GUIDE)
            {
                Usages[Index] = 0;
                break;
            }
        }
    }

    for (Index = 0; Index < Count; Index++)
    {
        if ((Usages[Index] == XIH_BUTTON_GUIDE && (XihGlobals.InputFlags & XIH_POLICY_XBOX_APP)) ||
            (Usages[Index] == XIH_BUTTON_SHARE && (XihGlobals.InputFlags & XIH_POLICY_HIDE_SHARE)))
        {
            Usages[Index] = 0;
        }
    }

    HidP_SetUsages(HidP_Input, HID_USAGE_PAGE_BUTTON, 0, Usages, &Count, Substitute,
                   Out, (ULONG)OutSize);

    /* Both triggers share Z, centered at 0x8000 */
    Z = (USHORT)(0x8000 + (((Pad.LeftTrigger >> 2) & 0xFF) << 7) -
                 (((Pad.RightTrigger >> 2) & 0xFF) << 7));
    HidP_SetUsageValue(HidP_Input, HID_USAGE_PAGE_GENERIC, 0, HID_USAGE_GENERIC_Z, Z,
                       Substitute, Out, (ULONG)OutSize);
    return TRUE;
}

static
VOID
NTAPI
XihSwapQueues(
    _Inout_ WDFQUEUE *Pending,
    _Inout_ WDFQUEUE *Spare)
{
    WDFQUEUE Queue = *Pending;

    *Pending = *Spare;
    *Spare = Queue;
}

/**
 * @brief
 * Parks a request on the spare queue. Returns TRUE if it got there.
 */
static
BOOLEAN
NTAPI
XihDefer(
    _In_ WDFREQUEST Request,
    _In_ WDFQUEUE Spare,
    _Out_opt_ NTSTATUS *Result)
{
    NTSTATUS Status;

    Status = WdfRequestForwardToIoQueue(Request, Spare);
    if (Result)
        *Result = Status;

    if (NT_ERROR(Status))
    {
        WdfRequestCompleteWithPriorityBoost(Request, STATUS_CANCELLED, IO_KEYBOARD_INCREMENT);
        return FALSE;
    }

    return TRUE;
}

/**
 * @brief
 * Completes pending reads with Data. One read per handle is served; the rest wait on Spare.
 * A nonzero Pid limits delivery to that process. Called with the device lock held.
 */
static
ULONG
NTAPI
XihDistribute(
    _Inout_ WDFQUEUE *Pending,
    _Inout_ WDFQUEUE *Spare,
    _In_reads_bytes_(Length) PVOID Data,
    _In_ ULONG Length,
    _In_ ULONG Pid,
    _In_ BOOLEAN Strict,
    _In_ BOOLEAN AppOnly)
{
    WDFFILEOBJECT FileObject;
    WDFREQUEST Request = NULL;
    WDFREQUEST Twin;
    WDFMEMORY Memory;
    PXIH_REQUEST Context;
    BOOLEAN Deferred = FALSE;
    ULONG Delivered = 0;
    ULONG Requestor;
    NTSTATUS Status;

    while (NT_SUCCESS(WdfIoQueueRetrieveNextRequest(*Pending, &Request)) && Request)
    {
        FileObject = WdfRequestGetFileObject(Request);
        while (FileObject)
        {
            Twin = NULL;
            WdfIoQueueRetrieveRequestByFileObject(*Pending, FileObject, &Twin);
            if (!Twin)
                break;

            if (XihDefer(Twin, *Spare, &Status))
            {
                Deferred = TRUE;
                if (!NT_SUCCESS(Status))
                    break;
            }
        }

        Requestor = IoGetRequestorProcessId(WdfRequestWdmGetIrp(Request));
        Context = XihGetRequest(Request);

        if (Pid && (Strict || Requestor) &&
            (Requestor != Pid || (AppOnly && !Context->XboxApp)))
        {
            if (XihDefer(Request, *Spare, NULL))
                Deferred = TRUE;
        }
        else
        {
            Status = WdfRequestRetrieveOutputMemory(Request, &Memory);
            if (NT_SUCCESS(Status))
            {
                Status = WdfMemoryCopyFromBuffer(Memory, 0, Data, Length);
                if (NT_SUCCESS(Status))
                    WdfRequestSetInformation(Request, Length);
            }

            Delivered++;
            WdfRequestCompleteWithPriorityBoost(Request, Status, IO_KEYBOARD_INCREMENT);
        }

        Request = NULL;
    }

    if (Deferred)
        XihSwapQueues(Pending, Spare);

    return Delivered;
}

/**
 * @brief
 * Completes XInput waits from Pid or its children with a 29 byte wait report.
 * Called with the device lock held.
 */
static
ULONG
NTAPI
XihDistributeXInput(
    _Inout_ WDFQUEUE *Pending,
    _Inout_ WDFQUEUE *Spare,
    _In_reads_bytes_(XIH_WAIT_SIZE) PVOID Data,
    _In_ ULONG Pid,
    _In_ BOOLEAN AppOnly)
{
    WDFREQUEST Request = NULL;
    PXIH_REQUEST Context;
    PXIH_REQUEST Other;
    PLIST_ENTRY Entry;
    LIST_ENTRY Ready;
    WDFMEMORY Memory;
    BOOLEAN Deferred = FALSE;
    BOOLEAN Take;
    ULONG Delivered = 0;
    NTSTATUS Status;

    InitializeListHead(&Ready);

    while (NT_SUCCESS(WdfIoQueueRetrieveNextRequest(*Pending, &Request)) && Request)
    {
        Context = XihGetRequest(Request);
        Take = (!Pid || Pid == Context->Pid || Pid == Context->ParentPid) &&
               (!AppOnly || Context->XboxApp);

        /* Same handle and process already answered this round */
        for (Entry = Ready.Flink; Take && Entry != &Ready; Entry = Entry->Flink)
        {
            Other = CONTAINING_RECORD(Entry, XIH_REQUEST, Link);
            if (WdfRequestGetFileObject(Request) == WdfRequestGetFileObject(Other->Request) &&
                Context->Pid == Other->Pid)
            {
                Take = FALSE;
            }
        }

        if (Take)
            InsertTailList(&Ready, &Context->Link);
        else if (XihDefer(Request, *Spare, NULL))
            Deferred = TRUE;

        Request = NULL;
    }

    while (!IsListEmpty(&Ready))
    {
        Context = CONTAINING_RECORD(RemoveHeadList(&Ready), XIH_REQUEST, Link);
        Request = Context->Request;

        Status = WdfRequestRetrieveOutputMemory(Request, &Memory);
        if (NT_SUCCESS(Status))
        {
            Status = WdfMemoryCopyFromBuffer(Memory, 0, Data, XIH_WAIT_SIZE);
            if (NT_SUCCESS(Status))
                WdfRequestSetInformation(Request, XIH_WAIT_SIZE);
        }

        WdfRequestCompleteWithPriorityBoost(Request, Status, IO_KEYBOARD_INCREMENT);
        Delivered++;
    }

    if (Deferred)
        XihSwapQueues(Pending, Spare);

    return Delivered;
}

static
VOID
NTAPI
XihPutWord(
    _Out_writes_(2) PUCHAR Data,
    _In_ USHORT Value)
{
    Data[0] = (UCHAR)Value;
    Data[1] = (UCHAR)(Value >> 8);
}

static
USHORT
NTAPI
XihPadButtons(
    _In_ PXIH_PAD Pad)
{
    static const struct
    {
        UCHAR Bit;
        USHORT Button;
    } Face[] =
    {
        { XIH_FACE_A, XIH_XUSB_A },
        { XIH_FACE_B, XIH_XUSB_B },
        { XIH_FACE_X, XIH_XUSB_X },
        { XIH_FACE_Y, XIH_XUSB_Y },
        { XIH_FACE_LB, XIH_XUSB_LB },
        { XIH_FACE_RB, XIH_XUSB_RB },
        { XIH_FACE_VIEW, XIH_XUSB_BACK },
        { XIH_FACE_MENU, XIH_XUSB_START },
    };
    USHORT Buttons = XihHatToDpad[Pad->Hat & 0x0F];
    ULONG Index;

    for (Index = 0; Index < RTL_NUMBER_OF(Face); Index++)
    {
        if (Pad->Face & Face[Index].Bit)
            Buttons |= Face[Index].Button;
    }

    if (Pad->Extra & XIH_EXTRA_LTHUMB)
        Buttons |= XIH_XUSB_LTHUMB;
    if (Pad->Extra & XIH_EXTRA_RTHUMB)
        Buttons |= XIH_XUSB_RTHUMB;
    if ((Pad->Extra & XIH_EXTRA_GUIDE) && !XihGlobals.NexusPid)
        Buttons |= XIH_XUSB_GUIDE;

    return Buttons;
}

static
BOOLEAN
NTAPI
XihStickActive(
    _In_ const UCHAR *Data)
{
    USHORT Value = (USHORT)(Data[0] | (Data[1] << 8));

    return (USHORT)(Value + 0x1000) > 0x2000;
}

/**
 * @brief
 * Rebuilds both XUSB images from the parsed pad and hands the new state to every listener.
 * Called with the device lock held.
 */
static
VOID
NTAPI
XihPublish(
    _In_ PXIH_DEVICE Dev)
{
    PUCHAR Image = XIH_IMAGE(Dev);
    PUCHAR Legacy = Dev->LegacyImage;
    UCHAR Copy[XIH_WAIT_SIZE];
    PVOID Translated;
    USHORT Buttons;
    ULONG Packet;
    ULONG Focus = XihGlobals.FocusPid;
    ULONG Admin = XihGlobals.AdminPid;
    ULONG Flags = XihGlobals.InputFlags;

    Buttons = XihPadButtons(&Dev->Pad);

    /* Version 0x0100 image: packet, zero, buttons, triggers, sticks */
    RtlCopyMemory(&Packet, Legacy, sizeof(Packet));
    Packet++;
    RtlCopyMemory(Legacy, &Packet, sizeof(Packet));
    Legacy[4] = 0;
    XihPutWord(&Legacy[5], Buttons & 0xF3FF);

    /* Version 0x0101 image restarts the masked counter when it wraps */
    RtlCopyMemory(&Packet, Image, sizeof(Packet));
    if (Packet == MAXULONG)
        Dev->MaskedPacket = 0;
    Packet++;
    RtlCopyMemory(Image, &Packet, sizeof(Packet));
    Image[4] = 0;
    Image[5] = 0x13;
    XihPutWord(&Image[6], Buttons);
    Image[23] = (UCHAR)((Dev->Pad.Extra >> 7) | ((Dev->Pad.Extra >> 1) & 0x1E));

    Image[8] = Legacy[7] = (UCHAR)(Dev->Pad.LeftTrigger >> 2);
    Image[9] = Legacy[8] = (UCHAR)(Dev->Pad.RightTrigger >> 2);
    XihPutWord(&Image[10], (USHORT)(Dev->Pad.LeftX + 0x8000));
    XihPutWord(&Image[12], (USHORT)(0x7FFF - Dev->Pad.LeftY));
    XihPutWord(&Image[14], (USHORT)(Dev->Pad.RightX + 0x8000));
    XihPutWord(&Image[16], (USHORT)(0x7FFF - Dev->Pad.RightY));
    RtlCopyMemory(&Legacy[9], &Image[10], 8);

    if (!XihGlobals.SuppressWake &&
        (Buttons || Image[8] > 0x20 || Image[9] > 0x20 ||
         XihStickActive(&Image[10]) || XihStickActive(&Image[12]) ||
         XihStickActive(&Image[14]) || XihStickActive(&Image[16])))
    {
        PoSetSystemState(ES_DISPLAY_REQUIRED | ES_USER_PRESENT);
    }

    if (!(Flags & XIH_POLICY_EXCLUSIVE) && Dev->TranslatedReport)
    {
        size_t Size;

        Translated = WdfMemoryGetBuffer(Dev->TranslatedReport, &Size);
        XihDistribute(&Dev->HidReads, &Dev->Spare, Translated, (ULONG)Size, Admin, FALSE, FALSE);
        if (Focus)
        {
            XihDistribute(&Dev->HidReads, &Dev->Spare, Translated, (ULONG)Size, Focus,
                          FALSE, FALSE);
        }
    }

    XihPutWord(&Dev->WaitReport[0], XIH_REVISION);
    Dev->WaitReport[2] = 1;
    Dev->WaitReport[4] = 0xFF;
    XihDistribute(&Dev->Waits, &Dev->Spare, Dev->WaitReport, XIH_WAIT_SIZE, Admin, FALSE, FALSE);

    XihCompleteUnfiltered(Dev);

    RtlCopyMemory(Copy, Dev->WaitReport, sizeof(Copy));
    if (Dev->Pad.ChordMatched ||
        (Dev->AccessibleNexusPid && Dev->AccessibleNexusPid == Focus))
    {
        Copy[12] |= XIH_XUSB_GUIDE >> 8;
    }

    if (Flags & XIH_POLICY_XBOX_APP)
    {
        ULONG Served = XihDistributeXInput(&Dev->Waits, &Dev->Spare, Copy, Focus, TRUE);

        /* The Xbox app consumes guide and share */
        Image[23] &= ~1;
        XihPutWord(&Image[6], Buttons & 0xF3FF);
        if (Served)
            return;
    }

    XihDistributeXInput(&Dev->Waits, &Dev->Spare, Copy, Focus, FALSE);
}

static
VOID
NTAPI
XihEvtReadComplete(
    _In_ WDFREQUEST Request,
    _In_ WDFIOTARGET Target,
    _In_ PWDF_REQUEST_COMPLETION_PARAMS Params,
    _In_ WDFCONTEXT Context)
{
    PXIH_DEVICE Dev = (PXIH_DEVICE)Context;
    WDF_REQUEST_REUSE_PARAMS Reuse;
    BOOLEAN Sending = FALSE;
    NTSTATUS Status;
    PCHAR Report;
    size_t Length;
    ULONG Value;
    ULONG Index;

    UNREFERENCED_PARAMETER(Target);

    WdfSpinLockAcquire(Dev->Lock);

    if (NT_SUCCESS(Params->IoStatus.Status))
    {
        Report = (PCHAR)WdfMemoryGetBuffer(Params->Parameters.Read.Buffer, &Length);

        Status = HidP_GetUsageValue(HidP_Input, XIH_PAGE_DEVICE_CONTROLS, 0, XIH_USAGE_BATTERY,
                                    &Value, XihPreparsed(Dev), Report, (ULONG)Length);
        if (NT_SUCCESS(Status))
            Dev->Battery = Value;

        /* A battery report carries no pad state when the battery has its own report ID */
        if ((!NT_SUCCESS(Status) || !Dev->BatteryHasReportId) &&
            XihParseReport(Dev, Report, (ULONG)Length))
        {
            XihPublish(Dev);
        }
    }

    for (Index = 0; Index < XIH_READ_SLOTS; Index++)
    {
        if (Dev->Slots[Index].Request == Request)
        {
            Sending = Dev->Slots[Index].Sending;
            Dev->Slots[Index].Free = TRUE;
            WDF_REQUEST_REUSE_PARAMS_INIT(&Reuse, WDF_REQUEST_REUSE_NO_FLAGS, STATUS_SUCCESS);
            WdfRequestReuse(Request, &Reuse);
            break;
        }
    }

    WdfSpinLockRelease(Dev->Lock);

    /* A read that finished inside WdfRequestSend is reissued by the next caller */
    if (!Sending)
        XihStartInput(Dev);
}

/**
 * @brief
 * Sends rumble, spaced at least 10 ms apart unless this pad is exempt.
 */
VOID
NTAPI
XihRumble(
    _In_ PXIH_DEVICE Dev,
    _In_ UCHAR Left,
    _In_ UCHAR Right,
    _In_ UCHAR LeftTrigger,
    _In_ UCHAR RightTrigger)
{
    WDFMEMORY Memory = NULL;
    WDFMEMORY Replaced;
    BOOLEAN Enqueue = FALSE;
    LONGLONG Delay = 0;
    LONGLONG Elapsed;

    if (!Dev->Caps.OutputReportByteLength || !Dev->QuiesceReport)
        return;

    if (!Dev->Throttled)
    {
        if (NT_SUCCESS(XihCreateBuffer(Dev, Dev->Caps.OutputReportByteLength, &Memory)))
        {
            if (NT_SUCCESS(XihBuildRumble(Dev, Memory, Left, Right, LeftTrigger, RightTrigger)))
                XihPerformOp(Dev, 0, Memory);

            WdfObjectDelete(Memory);
        }
        return;
    }

    if (Left || Right || LeftTrigger || RightTrigger)
    {
        if (NT_SUCCESS(XihCreateBuffer(Dev, Dev->Caps.OutputReportByteLength, &Memory)) &&
            !NT_SUCCESS(XihBuildRumble(Dev, Memory, Left, Right, LeftTrigger, RightTrigger)))
        {
            WdfObjectDelete(Memory);
            Memory = NULL;
        }
    }

    if (!Memory)
        Memory = Dev->QuiesceReport;

    WdfSpinLockAcquire(Dev->Lock);
    Replaced = Dev->PendingWrite;
    Dev->PendingWrite = Memory;
    if (!Dev->WriteBusy)
    {
        Dev->WriteBusy = TRUE;
        Elapsed = XihMsSinceWrite(Dev);
        if (Elapsed >= XIH_WRITE_SPACING_MS)
            Enqueue = TRUE;
        else
            Delay = XIH_WRITE_SPACING_MS - Elapsed;
    }
    WdfSpinLockRelease(Dev->Lock);

    if (Enqueue)
        WdfWorkItemEnqueue(Dev->ThrottleWork);
    else if (Delay)
        WdfTimerStart(Dev->ThrottleTimer, WDF_REL_TIMEOUT_IN_MS(Delay));

    if (Replaced && Replaced != Dev->QuiesceReport)
        WdfObjectDelete(Replaced);
}

static
VOID
NTAPI
XihThrottleIssue(
    _In_ PXIH_DEVICE Dev)
{
    WDFMEMORY Memory;
    LONGLONG Delay = 0;
    LONGLONG Elapsed;

    WdfSpinLockAcquire(Dev->Lock);
    Memory = Dev->PendingWrite;
    Dev->PendingWrite = NULL;
    if (Memory)
        Dev->LastWrite = KeQueryPerformanceCounter(NULL);
    WdfSpinLockRelease(Dev->Lock);

    if (Memory)
    {
        XihPerformOp(Dev, 0, Memory);
        if (Memory != Dev->QuiesceReport)
            WdfObjectDelete(Memory);
    }

    WdfSpinLockAcquire(Dev->Lock);
    if (Dev->PendingWrite)
    {
        Elapsed = XihMsSinceWrite(Dev);
        Delay = (Elapsed >= XIH_WRITE_SPACING_MS) ? 1 : XIH_WRITE_SPACING_MS - Elapsed;
    }
    else
    {
        Dev->WriteBusy = FALSE;
    }
    WdfSpinLockRelease(Dev->Lock);

    if (Delay)
        WdfTimerStart(Dev->ThrottleTimer, WDF_REL_TIMEOUT_IN_MS(Delay));
}

VOID
NTAPI
XihEvtThrottleTimer(
    _In_ WDFTIMER Timer)
{
    XihThrottleIssue(XihGetDevice(WdfTimerGetParentObject(Timer)));
}

VOID
NTAPI
XihEvtThrottleWork(
    _In_ WDFWORKITEM WorkItem)
{
    XihThrottleIssue(XihGetDevice(WdfWorkItemGetParentObject(WorkItem)));
}
