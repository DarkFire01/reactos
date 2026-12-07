/*
 * PROJECT:     ReactOS Game Controller Stack
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Gamepad slots: connection, output funnels and input reports
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "xusb22.h"

#define NDEBUG
#include <debug.h>

/* First LED pattern of the player ring; slot N lights quadrant N */
#define XUSB_LED_PLAYER_BASE  0x02
#define XUSB_LED_OFF          0x00

/* Gain written to every pad when it is created */
#define XUSB_DEFAULT_GAIN     0x03

/* Battery codes a slot starts with */
#define XUSB_BATTERY_UNKNOWN  0x03

/* Trigger and stick movement that counts as user activity */
#define XUSB_TRIGGER_ACTIVE   0x20
#define XUSB_STICK_ACTIVE     0x1000

/* Bits of the receiver capability flags byte */
#define XUSB_LINK_VOICE       0x03
#define XUSB_LINK_PMD         0x08
#define XUSB_LINK_NO_NAV      0x10

/* Bytes of the receiver capability answer kept as control caps */
#define XUSB_LINK_CTRL_BYTES  12

/**
 * @brief
 * Reports the HID child of Pad to the bus child list as present or missing.
 */
static
NTSTATUS
NTAPI
XusbIndicateChild(
    _In_ PXUSB_PAD Pad,
    _In_ BOOLEAN Present)
{
    XUSB_CHILD_ID ChildId;
    WDFCHILDLIST List;

    List = WdfFdoGetDefaultChildList(Pad->Bus->Device);
    if (List == NULL)
        return STATUS_UNSUCCESSFUL;

    /* Descriptions are compared byte for byte, padding included */
    RtlZeroMemory(&ChildId, sizeof(ChildId));
    WDF_CHILD_IDENTIFICATION_DESCRIPTION_HEADER_INIT(&ChildId.Header, sizeof(ChildId));
    ChildId.Pad = Pad;
    ChildId.Kind = XUSB_CHILD_GAME_HID;

    if (Present)
        return WdfChildListAddOrUpdateChildDescriptionAsPresent(List, &ChildId.Header, NULL);

    return WdfChildListUpdateChildDescriptionAsMissing(List, &ChildId.Header);
}

/**
 * @brief
 * Makes sure the pad has a HID object and its child is announced. Returns FALSE if
 * either step fails.
 */
static
BOOLEAN
NTAPI
XusbChildArrived(
    _In_ PXUSB_PAD Pad,
    _In_ UCHAR Subtype)
{
    struct _XUSB_HID *Hid;
    KIRQL Irql;

    if (Pad->Hid == NULL)
    {
        Hid = XusbHidCreate(Pad, Subtype);
        if (Hid == NULL)
            return FALSE;

        KeAcquireSpinLock(&Pad->Lock, &Irql);
        Pad->Hid = Hid;
        KeReleaseSpinLock(&Pad->Lock, Irql);
    }

    /* A PDO that still exists, or one already on its way, is not announced twice */
    if (XusbHidHasPdo(Pad->Hid) || Pad->HidIndicated)
        return TRUE;

    Pad->HidIndicated = TRUE;
    if (NT_ERROR(XusbIndicateChild(Pad, TRUE)))
    {
        Pad->HidIndicated = FALSE;
        return FALSE;
    }

    return TRUE;
}

/**
 * @brief
 * Reports the HID child missing. The pad keeps its HID object if the child list
 * would not take the report.
 */
static
VOID
NTAPI
XusbChildGone(
    _In_ PXUSB_PAD Pad)
{
    struct _XUSB_HID *Hid;
    KIRQL Irql;

    if (Pad->HidIndicated && NT_ERROR(XusbIndicateChild(Pad, FALSE)))
        return;

    KeAcquireSpinLock(&Pad->Lock, &Irql);
    Hid = Pad->Hid;
    Pad->Hid = NULL;
    KeReleaseSpinLock(&Pad->Lock, Irql);

    if (Hid != NULL)
        XusbHidRelease(Hid);
}

static
VOID
NTAPI
XusbChildReport(
    _In_ PXUSB_PAD Pad,
    _In_reads_(XUSB_RAW_STATE_SIZE) const UCHAR *State)
{
    struct _XUSB_HID *Hid;
    KIRQL Irql;

    /* Exclusive focus keeps reports away from HID readers */
    if (XusbGlobals.InputFlags & XUSB_INPUT_EXCLUSIVE)
        return;

    KeAcquireSpinLock(&Pad->Lock, &Irql);
    Hid = Pad->Hid;
    if (Hid != NULL)
        XusbHidReference(Hid);
    KeReleaseSpinLock(&Pad->Lock, Irql);

    if (Hid == NULL)
        return;

    XusbHidPost(Hid, State);
    XusbHidRelease(Hid);
}

/**
 * @brief
 * Records Value as the newest wish and says whether it has to be sent now.
 */
static
BOOLEAN
NTAPI
XusbFunnelOffer(
    _In_ PXUSB_PAD Pad,
    _Inout_ PXUSB_FUNNEL Funnel,
    _In_ USHORT Value)
{
    BOOLEAN Send = FALSE;
    KIRQL Irql;

    KeAcquireSpinLock(&Pad->Lock, &Irql);

    Funnel->Latest = Value;
    if (!Funnel->Busy && (Funnel->Force || Funnel->Sent != Value))
    {
        Funnel->Busy = TRUE;
        Funnel->Force = FALSE;
        Funnel->Sent = Value;
        Send = TRUE;
    }

    KeReleaseSpinLock(&Pad->Lock, Irql);
    return Send;
}

static
VOID
NTAPI
XusbFunnelSend(
    _In_ PXUSB_PAD Pad,
    _Inout_ PXUSB_FUNNEL Funnel)
{
    BOOLEAN Wireless = Pad->Bus->WirelessFormat;
    XUSB_PACKET Packet;
    KIRQL Irql;

    if (Funnel == &Pad->Led)
        XusbFormatLed(Wireless, (UCHAR)Funnel->Sent, &Packet);
    else
        XusbFormatRumble(Wireless, (UCHAR)(Funnel->Sent >> 8), (UCHAR)Funnel->Sent, &Packet);

    if (XusbWrite(Pad, &Packet, Funnel))
        return;

    KeAcquireSpinLock(&Pad->Lock, &Irql);
    Funnel->Busy = FALSE;
    Funnel->Force = TRUE;
    KeReleaseSpinLock(&Pad->Lock, Irql);
}

VOID
NTAPI
XusbSetLed(
    _In_ PXUSB_PAD Pad,
    _In_ UCHAR Pattern)
{
    if (XusbFunnelOffer(Pad, &Pad->Led, Pattern))
        XusbFunnelSend(Pad, &Pad->Led);
}

VOID
NTAPI
XusbSetRumble(
    _In_ PXUSB_PAD Pad,
    _In_ UCHAR Left,
    _In_ UCHAR Right)
{
    if (XusbFunnelOffer(Pad, &Pad->Rumble, (USHORT)((Left << 8) | Right)))
        XusbFunnelSend(Pad, &Pad->Rumble);
}

/**
 * @brief
 * Runs after every OUT pipe write. A canceled write leaves its funnel busy, which
 * matches the original driver.
 */
VOID
NTAPI
XusbWriteDone(
    _In_ PXUSB_PAD Pad,
    _In_opt_ PXUSB_FUNNEL Funnel,
    _In_ NTSTATUS Status)
{
    KIRQL Irql;

    if (Status == STATUS_CANCELLED || Funnel == NULL || Funnel->Pad == NULL)
        return;

    if (Status == STATUS_NO_SUCH_DEVICE)
        XusbPadDisconnected(Pad);

    KeAcquireSpinLock(&Pad->Lock, &Irql);
    Funnel->Busy = FALSE;
    KeReleaseSpinLock(&Pad->Lock, Irql);

    if (XusbFunnelOffer(Pad, Funnel, Funnel->Latest))
        XusbFunnelSend(Pad, Funnel);
}

static
VOID
NTAPI
XusbControlCapsDone(
    _In_ PVOID Owner,
    _In_ ULONG Cookie,
    _In_ NTSTATUS Status,
    _In_reads_bytes_(Length) PUCHAR Data,
    _In_ ULONG Length)
{
    PXUSB_PAD Pad = Owner;
    KIRQL Irql;

    if (NT_ERROR(Status) || Length < XUSB_CTRL_CAPS_SIZE)
        return;

    KeAcquireSpinLock(&Pad->Lock, &Irql);
    if (Cookie == Pad->Generation)
    {
        RtlCopyMemory(Pad->Controller.Caps, &Data[2], XUSB_CAPS_SIZE);
        Pad->Controller.CapsValid = TRUE;
    }
    KeReleaseSpinLock(&Pad->Lock, Irql);
}

static
VOID
NTAPI
XusbMotorCapsDone(
    _In_ PVOID Owner,
    _In_ ULONG Cookie,
    _In_ NTSTATUS Status,
    _In_reads_bytes_(Length) PUCHAR Data,
    _In_ ULONG Length)
{
    PXUSB_PAD Pad = Owner;
    KIRQL Irql;

    if (NT_ERROR(Status) || Length < 5 || Data[1] != XUSB_MOTOR_CAPS_SIZE)
        return;

    KeAcquireSpinLock(&Pad->Lock, &Irql);
    if (Cookie == Pad->Generation)
    {
        Pad->Controller.Motors[0] = Data[3];
        Pad->Controller.Motors[1] = Data[4];
        Pad->Controller.MotorsValid = TRUE;
    }
    KeReleaseSpinLock(&Pad->Lock, Irql);
}

/**
 * @brief
 * Brings up the XInput view of the pad and asks the controller for its
 * capabilities. A wired pad without answers to its caps requests has no XInput view.
 */
static
BOOLEAN
NTAPI
XusbCreateController(
    _In_ PXUSB_PAD Pad,
    _In_ UCHAR Subtype)
{
    PXUSB_CONTROLLER Controller = &Pad->Controller;
    XUSB_PACKET Packet;
    ULONG Cookie;
    NTSTATUS Status;
    KIRQL Irql;

    KeAcquireSpinLock(&Pad->Lock, &Irql);
    RtlZeroMemory(Controller, sizeof(*Controller));
    Controller->Subtype = Subtype;
    Controller->Navigation = TRUE;
    Cookie = Pad->Generation;
    KeReleaseSpinLock(&Pad->Lock, Irql);

    if (Pad->Wireless)
    {
        Controller->Voice = TRUE;
        Controller->Pmd = TRUE;

        XusbFormatCapsQuery(Pad->Bus->WirelessFormat, &Packet);
        XusbWrite(Pad, &Packet, NULL);
    }
    else
    {
        Status = XusbSendControl(Pad->Bus,
                                 XUSB_VENDOR_INTERFACE_IN,
                                 XUSB_VENDOR_REQUEST,
                                 0x0100,
                                 Pad->InterfaceNumber,
                                 XUSB_CTRL_CAPS_SIZE,
                                 XusbControlCapsDone,
                                 Pad,
                                 Cookie);
        if (NT_SUCCESS(Status))
        {
            Status = XusbSendControl(Pad->Bus,
                                     XUSB_VENDOR_INTERFACE_IN,
                                     XUSB_VENDOR_REQUEST,
                                     0x0000,
                                     Pad->InterfaceNumber,
                                     XUSB_MOTOR_CAPS_SIZE,
                                     XusbMotorCapsDone,
                                     Pad,
                                     Cookie);
        }

        if (!NT_SUCCESS(Status))
        {
            /* Answers that still arrive belong to a dead generation */
            KeAcquireSpinLock(&Pad->Lock, &Irql);
            Pad->Generation++;
            KeReleaseSpinLock(&Pad->Lock, Irql);
            return FALSE;
        }
    }

    KeAcquireSpinLock(&Pad->Lock, &Irql);
    Controller->Exists = TRUE;
    KeReleaseSpinLock(&Pad->Lock, Irql);
    return TRUE;
}

/**
 * @brief
 * Tears down the XInput view; held waits fail with STATUS_DEVICE_REMOVED. Guide
 * waits stay queued.
 */
static
VOID
NTAPI
XusbDestroyController(
    _In_ PXUSB_PAD Pad)
{
    KIRQL Irql;

    KeAcquireSpinLock(&Pad->Lock, &Irql);
    if (!Pad->Controller.Exists)
    {
        KeReleaseSpinLock(&Pad->Lock, Irql);
        return;
    }

    Pad->Controller.Exists = FALSE;
    Pad->Generation++;
    KeReleaseSpinLock(&Pad->Lock, Irql);

    XusbCompleteHeldRequests(Pad, &Pad->WaitRequests, STATUS_DEVICE_REMOVED);
    XusbCompleteHeldRequests(Pad, &Pad->UnfilteredRequests, STATUS_DEVICE_REMOVED);
}

/**
 * @brief
 * A controller showed up on this slot. Safe to repeat for every link report.
 */
VOID
NTAPI
XusbPadConnected(
    _In_ PXUSB_PAD Pad,
    _In_ UCHAR Subtype)
{
    UCHAR Port;
    KIRQL Irql;

    Port = XusbGetPort(Pad);

    KeAcquireSpinLock(&Pad->Lock, &Irql);
    Pad->Led.Force = TRUE;
    KeReleaseSpinLock(&Pad->Lock, Irql);

    XusbSetLed(Pad, (Port == XUSB_NO_PORT) ? XUSB_LED_OFF : (UCHAR)(XUSB_LED_PLAYER_BASE + Port));

    if (!Pad->Controller.Exists && !XusbCreateController(Pad, Subtype))
        return;

    if (!XusbChildArrived(Pad, Subtype))
        return;

    Pad->Announced = TRUE;
}

VOID
NTAPI
XusbPadDisconnected(
    _In_ PXUSB_PAD Pad)
{
    Pad->Announced = FALSE;
    XusbDestroyController(Pad);
    XusbClearPort(Pad);
    XusbChildGone(Pad);
}

static
VOID
NTAPI
XusbDeviceIdDone(
    _In_ PVOID Owner,
    _In_ ULONG Cookie,
    _In_ NTSTATUS Status,
    _In_reads_bytes_(Length) PUCHAR Data,
    _In_ ULONG Length)
{
    PXUSB_PAD Pad = Owner;

    UNREFERENCED_PARAMETER(Cookie);

    if (NT_SUCCESS(Status) && Length >= XUSB_ID_SIZE)
    {
        Pad->DeviceId = Data[0] | (Data[1] << 8) | (Data[2] << 16) | ((ULONG)Data[3] << 24);
        Pad->IdValid = TRUE;
    }

    Pad->IdPending = FALSE;
}

VOID
NTAPI
XusbQueryDeviceId(
    _In_ PXUSB_PAD Pad)
{
    NTSTATUS Status;

    Pad->IdPending = TRUE;
    Status = XusbSendControl(Pad->Bus,
                             XUSB_VENDOR_DEVICE_IN,
                             XUSB_VENDOR_REQUEST,
                             0x0000,
                             0,
                             XUSB_ID_SIZE,
                             XusbDeviceIdDone,
                             Pad,
                             0);
    if (!NT_SUCCESS(Status))
        Pad->IdPending = FALSE;
}

VOID
NTAPI
XusbRequestBattery(
    _In_ PXUSB_PAD Pad)
{
    XUSB_PACKET Packet;

    XusbFormatBatteryQuery(Pad->Bus->WirelessFormat, &Packet);
    XusbWrite(Pad, &Packet, NULL);
}

VOID
NTAPI
XusbPollConnection(
    _In_ PXUSB_PAD Pad)
{
    XUSB_PACKET Packet;

    XusbFormatConnectionQuery(Pad->Bus->WirelessFormat, &Packet);
    XusbWrite(Pad, &Packet, NULL);
}

VOID
NTAPI
XusbPowerOff(
    _In_ PXUSB_PAD Pad)
{
    XUSB_PACKET Packet;

    XusbFormatPower(Pad->Bus->WirelessFormat, 0, &Packet);
    XusbWrite(Pad, &Packet, NULL);
}

/**
 * @brief
 * Creates the slot for one gamepad interface. A wired pad is connected at once; a
 * receiver slot waits for a link report.
 */
NTSTATUS
NTAPI
XusbCreatePad(
    _In_ PXUSB_BUS Bus,
    _In_ USHORT InterfaceOffset,
    _In_ UCHAR Protocol)
{
    WDF_IO_QUEUE_CONFIG QueueConfig;
    PUCHAR Config = (PUCHAR)Bus->Config;
    XUSB_PACKET Packet;
    USHORT Descriptor;
    PXUSB_PAD Pad;
    NTSTATUS Status;

    PAGED_CODE();

    if (Bus->PadCount >= XUSB_MAX_PADS)
        return STATUS_INSUFFICIENT_RESOURCES;

    Descriptor = XusbFindXusbDescriptor(Bus, InterfaceOffset);
    if (Descriptor == 0 || InterfaceOffset + sizeof(USB_INTERFACE_DESCRIPTOR) > Bus->ConfigLength)
        return STATUS_DEVICE_CONFIGURATION_ERROR;

    Pad = ExAllocatePoolZero(NonPagedPoolNx, sizeof(*Pad), XUSB_POOL_TAG);
    if (Pad == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    /* The slot is taken before anything else, as the HID child IDs use it */
    Pad->Slot = XusbAllocateSlot();
    if (Pad->Slot == XUSB_NO_SLOT)
    {
        ExFreePoolWithTag(Pad, XUSB_POOL_TAG);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    KeInitializeSpinLock(&Pad->Lock);
    KeInitializeSpinLock(&Pad->ReportLock);
    InitializeListHead(&Pad->WaitRequests);
    InitializeListHead(&Pad->UnfilteredRequests);
    Pad->Bus = Bus;
    Pad->Index = Bus->PadCount;
    Pad->Protocol = Protocol;
    Pad->InterfaceNumber = ((PUSB_INTERFACE_DESCRIPTOR)&Config[InterfaceOffset])->bInterfaceNumber;
    Pad->AcceptReports = TRUE;
    Pad->BatteryType = XUSB_BATTERY_UNKNOWN;
    Pad->BatteryLevel = XUSB_BATTERY_UNKNOWN;
    Pad->Led.Pad = Pad;
    Pad->Led.Force = TRUE;
    Pad->Rumble.Pad = Pad;

    /* Created here at PASSIVE_LEVEL since connects arrive from the read path */
    WDF_IO_QUEUE_CONFIG_INIT(&QueueConfig, WdfIoQueueDispatchManual);
    QueueConfig.PowerManaged = WdfFalse;
    Status = WdfIoQueueCreate(Bus->Device, &QueueConfig, WDF_NO_OBJECT_ATTRIBUTES, &Pad->GuideQueue);
    if (!NT_SUCCESS(Status))
        goto Fail;

    Status = XusbOpenPadPipes(Pad, Descriptor);
    if (!NT_SUCCESS(Status))
        goto Fail;

    if (Protocol == XUSB_PROTO_WIRED_PAD)
    {
        Pad->Subtype = (Descriptor + 4 < Bus->ConfigLength) ? Config[Descriptor + 4] : 0;
        Pad->VendorId = Bus->Descriptor.idVendor;
        Pad->ProductId = Bus->Descriptor.idProduct;
        Pad->Version = Bus->Descriptor.bcdDevice;
        Pad->Present = TRUE;
        XusbPadConnected(Pad, Pad->Subtype);
    }
    else
    {
        Pad->Wireless = TRUE;
    }

    XusbFormatGain(Bus->WirelessFormat, XUSB_DEFAULT_GAIN, &Packet);
    XusbWrite(Pad, &Packet, NULL);

    Bus->Pads[Bus->PadCount++] = Pad;
    Bus->PadsCreated = Bus->PadCount;
    return STATUS_SUCCESS;

Fail:
    DPRINT1("xusb22: pad on interface %u failed 0x%08lx\n", Pad->InterfaceNumber, Status);
    XusbFreeSlot(Pad->Slot);
    ExFreePoolWithTag(Pad, XUSB_POOL_TAG);
    return Status;
}

/**
 * @brief
 * Frees a pad once the bus and every child PDO are gone.
 */
VOID
NTAPI
XusbDestroyPad(
    _In_ PXUSB_PAD Pad)
{
    if (Pad->Hid != NULL)
    {
        XusbHidRelease(Pad->Hid);
        Pad->Hid = NULL;
    }

    XusbFreeSlot(Pad->Slot);
    ExFreePoolWithTag(Pad, XUSB_POOL_TAG);
}

static
BOOLEAN
NTAPI
XusbStickActive(
    _In_reads_(2) const UCHAR *Axis)
{
    SHORT Value = (SHORT)(Axis[0] | (Axis[1] << 8));

    return (Value < -XUSB_STICK_ACTIVE || Value > XUSB_STICK_ACTIVE);
}

/**
 * @brief
 * Any button, a trigger past 0x20 or a stick out of the center zone counts as a
 * user at the controller.
 */
static
BOOLEAN
NTAPI
XusbStateActive(
    _In_reads_(XUSB_RAW_STATE_SIZE) const UCHAR *State)
{
    if (State[1] != 0 || State[2] != 0)
        return TRUE;

    if (State[3] > XUSB_TRIGGER_ACTIVE || State[4] > XUSB_TRIGGER_ACTIVE)
        return TRUE;

    return XusbStickActive(&State[5]) ||
           XusbStickActive(&State[7]) ||
           XusbStickActive(&State[9]) ||
           XusbStickActive(&State[11]);
}

static
VOID
NTAPI
XusbProcessStatus(
    _In_ PXUSB_PAD Pad,
    _In_reads_(XUSB_REPORT_MAX) const UCHAR *Report)
{
    BOOLEAN Wireless = Pad->Bus->WirelessFormat;
    UCHAR Caps[XUSB_LINK_CAPS_SIZE];
    PXUSB_CONTROLLER Controller;
    BOOLEAN Connected;
    XUSB_LINK Link;
    UCHAR Level;
    UCHAR Type;
    KIRQL Irql;

    if (Pad->Wireless && XusbDecodeConnection(Wireless, Report, &Connected))
    {
        Pad->Present = Connected;
        if (Connected)
            XusbRequestBattery(Pad);
        else if (Pad->Announced)
            XusbPadDisconnected(Pad);
        return;
    }

    if (XusbDecodeLink(Wireless, Report, &Link))
    {
        Pad->Present = TRUE;
        Pad->DeviceId = Link.Serial;
        Pad->Link = Link.Link;
        Pad->VendorId = Link.VendorId;
        Pad->Version = Link.Version;
        Pad->Subtype = Link.Subtype;
        XusbPadConnected(Pad, Link.Subtype);
        XusbRequestBattery(Pad);
        return;
    }

    if (XusbDecodeBattery(Wireless, Report, &Level, &Type))
    {
        Pad->BatteryLevel = Level;
        Pad->BatteryType = Type;
        return;
    }

    if (!XusbDecodeCaps(Wireless, Report, Caps))
        return;

    Controller = &Pad->Controller;

    KeAcquireSpinLock(&Pad->Lock, &Irql);
    if (Controller->Exists)
    {
        /* The receiver reports buttons, triggers and sticks; reserved and flags stay 0 */
        RtlZeroMemory(Controller->Caps, sizeof(Controller->Caps));
        RtlCopyMemory(Controller->Caps, Caps, XUSB_LINK_CTRL_BYTES);
        Controller->Motors[0] = Caps[12];
        Controller->Motors[1] = Caps[13];
        Controller->CapsValid = TRUE;
        Controller->MotorsValid = TRUE;

        if ((Caps[14] & XUSB_LINK_VOICE) == 0)
            Controller->Voice = FALSE;
        if ((Caps[14] & XUSB_LINK_PMD) == 0)
            Controller->Pmd = FALSE;
        if (Caps[14] & XUSB_LINK_NO_NAV)
            Controller->Navigation = FALSE;
    }
    KeReleaseSpinLock(&Pad->Lock, Irql);

    Pad->ProductId = Caps[16] | (Caps[17] << 8);
}

static
VOID
NTAPI
XusbProcessReport(
    _In_ PXUSB_PAD Pad,
    _In_reads_(XUSB_REPORT_MAX) const UCHAR *Report)
{
    UCHAR State[XUSB_RAW_STATE_SIZE];
    const UCHAR *Found;
    BOOLEAN Guide;

    if (!Pad->AcceptReports)
        return;

    if (!XusbDecodeState(Pad->Bus->WirelessFormat, Report, &Found))
    {
        XusbProcessStatus(Pad, Report);
        return;
    }

    RtlCopyMemory(State, Found, sizeof(State));
    Guide = (State[2] & (XUSB_BUTTON_GUIDE >> 8)) != 0;

    /* A nexus listener takes the guide button away from everyone else */
    if (XusbGlobals.NexusListenerPid != 0)
        State[2] &= ~(XUSB_BUTTON_GUIDE >> 8);

    XusbChildReport(Pad, State);

    if (!Pad->Controller.Exists)
        return;

    XusbStateArrived(Pad, State, Guide);

    if (XusbStateActive(State))
        PoSetSystemState(ES_DISPLAY_REQUIRED | ES_USER_PRESENT);
}

VOID
NTAPI
XusbEvtReadComplete(
    _In_ WDFUSBPIPE Pipe,
    _In_ WDFMEMORY Buffer,
    _In_ size_t NumBytesTransferred,
    _In_ WDFCONTEXT Context)
{
    UCHAR Report[XUSB_REPORT_MAX] = {0};
    PXUSB_PAD Pad = Context;
    size_t Size = 0;
    PVOID Data;
    KIRQL Irql;

    UNREFERENCED_PARAMETER(Pipe);

    if (Pad == NULL || NumBytesTransferred == 0)
        return;

    Data = WdfMemoryGetBuffer(Buffer, &Size);
    Size = min(Size, NumBytesTransferred);
    Size = min(Size, sizeof(Report));
    RtlCopyMemory(Report, Data, Size);

    /* The reader keeps two reads in flight; their completions must not overlap */
    KeAcquireSpinLock(&Pad->ReportLock, &Irql);
    XusbProcessReport(Pad, Report);
    KeReleaseSpinLock(&Pad->ReportLock, Irql);
}
