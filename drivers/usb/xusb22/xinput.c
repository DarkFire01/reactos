/*
 * PROJECT:     ReactOS Game Controller Stack
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     XInput device interface requests
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "xusb22.h"

#define NDEBUG
#include <debug.h>

NTKERNELAPI
HANDLE
NTAPI
PsGetProcessInheritedFromUniqueProcessId(
    _In_ PEPROCESS Process);

#define XUSB_IOCTL_GET_INFORMATION      0x80006000
#define XUSB_IOCTL_GET_CAPABILITIES     0x8000E004
#define XUSB_IOCTL_GET_LED_STATE        0x8000E008
#define XUSB_IOCTL_GET_STATE            0x8000E00C
#define XUSB_IOCTL_SET_STATE            0x8000A010
#define XUSB_IOCTL_WAIT_GUIDE           0x8000E014
#define XUSB_IOCTL_GET_BATTERY          0x8000E018
#define XUSB_IOCTL_POWER_DOWN           0x8000A01C
#define XUSB_IOCTL_GET_AUDIO            0x8000E020
#define XUSB_IOCTL_SHARE_BUTTON         0x80006380
#define XUSB_IOCTL_UNFILTERED           0x8000E388
#define XUSB_IOCTL_SEND_NEXUS           0x8000A38C
#define XUSB_IOCTL_WAIT_INPUT           0x8000E3AC
#define XUSB_IOCTL_GET_INFORMATION_EX   0x8000E3FC

/* Request revisions */
#define XUSB_VERSION_0100  0x0100
#define XUSB_VERSION_0101  0x0101
#define XUSB_VERSION_0102  0x0102
#define XUSB_VERSION_0104  0x0104

/* GetInformationEx request types and payload sizes */
#define XUSB_EX_ALL_BUSES      0
#define XUSB_EX_ALL_SLOTS      1
#define XUSB_EX_THIS_BUS       2
#define XUSB_EX_BUS_ENTRY      27
#define XUSB_EX_SLOT_ENTRY     59
#define XUSB_EX_RECORD         7
#define XUSB_EX_AUDIO_RECORDS  31
#define XUSB_EX_HEADER         5

/* XInput battery and device type codes */
#define XUSB_BATTERY_DISCONNECTED  0x00
#define XUSB_BATTERY_WIRED         0x01
#define XUSB_BATTERY_ALKALINE      0x02
#define XUSB_BATTERY_NIMH          0x03
#define XUSB_BATTERY_UNKNOWN_TYPE  0xFF
#define XUSB_BATTERY_FULL          0x03
#define XUSB_BATTERY_LOW           0x01

/* XInput capability flags */
#define XUSB_CAPS_FFB          0x0001
#define XUSB_CAPS_WIRELESS     0x0002
#define XUSB_CAPS_VOICE        0x0004
#define XUSB_CAPS_PMD          0x0008
#define XUSB_CAPS_NO_NAV       0x0010

#define XUSB_SUBTYPE_MASK      0x7F
#define XUSB_SUBTYPE_FFB       0x80
#define XUSB_SUBTYPE_WHEEL     0x02

/* WaitForInput modes and reasons */
#define XUSB_WAIT_INPUT        1
#define XUSB_WAIT_FOCUS_LOST   2
#define XUSB_WAIT_FOCUS_GAINED 3

/* Marker MarkRequestIfXboxApp leaves for packaged Xbox apps */
#define XUSB_XBOX_APP_MARK     0xCACA

#define XUSB_NEXUS_MAX_MS      500
#define XUSB_SHARE_UNSUPPORTED 1

/* SE_GROUP_ENABLED, which the kernel headers leave out */
#define XUSB_GROUP_ENABLED     0x00000004

/** One request on its way through the dispatcher. */
typedef struct _XUSB_IO
{
    WDFREQUEST Request;
    PXUSB_BUS Bus;
    PUCHAR In;
    PUCHAR Out;
    size_t InLength;
    size_t OutLength;
    ULONG Pid;
    ULONG ParentPid;
    NTSTATUS Status;
    ULONG_PTR Information;
} XUSB_IO, *PXUSB_IO;

/* Control caps reported when a controller never answered */
static const UCHAR XusbWheelCaps[16] =
    {0x3F, 0xF7, 0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
static const UCHAR XusbGamepadCaps[16] =
    {0xFF, 0xF7, 0xFF, 0xFF, 0xC0, 0xFF, 0xC0, 0xFF, 0xC0, 0xFF, 0xC0, 0xFF, 0x00, 0x00, 0x00, 0x00};

static
USHORT
NTAPI
XusbGetWord(
    _In_reads_(2) const UCHAR *Data)
{
    return (USHORT)(Data[0] | (Data[1] << 8));
}

static
ULONG
NTAPI
XusbGetLong(
    _In_reads_(4) const UCHAR *Data)
{
    return Data[0] | (Data[1] << 8) | (Data[2] << 16) | ((ULONG)Data[3] << 24);
}

static
VOID
NTAPI
XusbPutWord(
    _Out_writes_(2) PUCHAR Data,
    _In_ USHORT Value)
{
    Data[0] = (UCHAR)Value;
    Data[1] = (UCHAR)(Value >> 8);
}

static
VOID
NTAPI
XusbPutLong(
    _Out_writes_(4) PUCHAR Data,
    _In_ ULONG Value)
{
    XusbPutWord(Data, (USHORT)Value);
    XusbPutWord(Data + 2, (USHORT)(Value >> 16));
}

static
PXUSB_PAD
NTAPI
XusbPadByIndex(
    _In_ PXUSB_BUS Bus,
    _In_ UCHAR Index)
{
    if (Index >= Bus->PadCount || Index >= XUSB_MAX_PADS)
        return NULL;

    return Bus->Pads[Index];
}

/**
 * @brief
 * The requester owns input focus, directly or through its parent.
 */
static
BOOLEAN
NTAPI
XusbIsOwner(
    _In_ ULONG Pid,
    _In_ ULONG ParentPid)
{
    if (Pid == XusbGlobals.FocusPid || Pid == XusbGlobals.AdminPid)
        return TRUE;

    return ParentPid != 0 &&
           (ParentPid == XusbGlobals.FocusPid || ParentPid == XusbGlobals.AdminPid);
}

/**
 * @brief
 * The 24 byte state image: packet number, a zero byte, then the raw report state.
 */
static
VOID
NTAPI
XusbBuildImage(
    _In_ PXUSB_CONTROLLER Controller,
    _Out_writes_(XUSB_IMAGE_SIZE) PUCHAR Image)
{
    XusbPutLong(Image, Controller->Packet[XUSB_IMAGE_0101]);
    Image[4] = 0;
    RtlCopyMemory(&Image[5], Controller->Raw, XUSB_RAW_STATE_SIZE);
}

/**
 * @brief
 * Takes a held request off its list. Fails if the cancel routine already owns it.
 * Called with the list lock held.
 */
static
BOOLEAN
NTAPI
XusbTakeHeld(
    _In_ PXUSB_REQUEST Context)
{
    if (!NT_SUCCESS(WdfRequestUnmarkCancelable((WDFREQUEST)WdfObjectContextGetObject(Context))))
        return FALSE;

    RemoveEntryList(&Context->Link);
    Context->Queued = FALSE;
    return TRUE;
}

static
NTSTATUS
NTAPI
XusbHoldRequest(
    _In_ PXUSB_PAD Pad,
    _In_ PLIST_ENTRY Head,
    _In_ PXUSB_IO Io)
{
    PXUSB_REQUEST Context = XusbRequestGet(Io->Request);
    NTSTATUS Status;
    KIRQL Irql;

    Context->Lock = &Pad->Lock;
    Context->Irp = WdfRequestWdmGetIrp(Io->Request);
    Context->Buffer = Io->Out;
    Context->Pid = Io->Pid;
    Context->ParentPid = Io->ParentPid;

    KeAcquireSpinLock(&Pad->Lock, &Irql);

    if (!Pad->Controller.Exists)
    {
        KeReleaseSpinLock(&Pad->Lock, Irql);
        return STATUS_DEVICE_NOT_CONNECTED;
    }

    Status = WdfRequestMarkCancelableEx(Io->Request, XusbEvtHeldRequestCancel);
    if (!NT_SUCCESS(Status))
    {
        KeReleaseSpinLock(&Pad->Lock, Irql);
        return Status;
    }

    Context->Queued = TRUE;
    InsertTailList(Head, &Context->Link);
    KeReleaseSpinLock(&Pad->Lock, Irql);

    return STATUS_PENDING;
}

VOID
NTAPI
XusbEvtHeldRequestCancel(
    _In_ WDFREQUEST Request)
{
    PXUSB_REQUEST Context = XusbRequestGet(Request);
    BOOLEAN Mine = FALSE;
    KIRQL Irql;

    KeAcquireSpinLock(Context->Lock, &Irql);
    if (Context->Queued)
    {
        RemoveEntryList(&Context->Link);
        Context->Queued = FALSE;
        Mine = TRUE;
    }
    KeReleaseSpinLock(Context->Lock, Irql);

    if (Mine)
        WdfRequestCompleteWithInformation(Request, STATUS_CANCELLED, 0);
}

VOID
NTAPI
XusbCompleteHeldRequests(
    _In_ PXUSB_PAD Pad,
    _In_ PLIST_ENTRY Head,
    _In_ NTSTATUS Status)
{
    LIST_ENTRY Done;
    PLIST_ENTRY Entry;
    PLIST_ENTRY Next;
    PXUSB_REQUEST Context;
    KIRQL Irql;

    InitializeListHead(&Done);

    KeAcquireSpinLock(&Pad->Lock, &Irql);
    for (Entry = Head->Flink; Entry != Head; Entry = Next)
    {
        Next = Entry->Flink;
        Context = CONTAINING_RECORD(Entry, XUSB_REQUEST, Link);
        if (XusbTakeHeld(Context))
            InsertTailList(&Done, &Context->Link);
    }
    KeReleaseSpinLock(&Pad->Lock, Irql);

    while (!IsListEmpty(&Done))
    {
        Context = CONTAINING_RECORD(RemoveHeadList(&Done), XUSB_REQUEST, Link);
        WdfRequestCompleteWithInformation((WDFREQUEST)WdfObjectContextGetObject(Context), Status, 0);
    }
}

/**
 * @brief
 * Answers the waits of processes that own focus. Everyone else keeps waiting.
 */
static
VOID
NTAPI
XusbProcessWaits(
    _In_ PXUSB_PAD Pad)
{
    UCHAR Image[XUSB_IMAGE_SIZE];
    LIST_ENTRY Done;
    PLIST_ENTRY Entry;
    PLIST_ENTRY Next;
    PXUSB_REQUEST Context;
    PUCHAR Buffer;
    BOOLEAN Chord;
    USHORT Buttons;
    ULONG NexusPid;
    UCHAR AudioPort;
    KIRQL Irql;

    if (IsListEmpty(&Pad->WaitRequests))
        return;

    /* Claims a player slot as a side effect, like the original */
    AudioPort = XusbAudioPortByte(Pad);

    InitializeListHead(&Done);

    KeAcquireSpinLock(&Pad->Lock, &Irql);
    for (Entry = Pad->WaitRequests.Flink; Entry != &Pad->WaitRequests; Entry = Next)
    {
        Next = Entry->Flink;
        Context = CONTAINING_RECORD(Entry, XUSB_REQUEST, Link);
        if (XusbIsOwner(Context->Pid, Context->ParentPid) && XusbTakeHeld(Context))
            InsertTailList(&Done, &Context->Link);
    }

    XusbBuildImage(&Pad->Controller, Image);
    NexusPid = Pad->Controller.NexusPid;
    Chord = Pad->Controller.ChordMatched;
    KeReleaseSpinLock(&Pad->Lock, Irql);

    while (!IsListEmpty(&Done))
    {
        Context = CONTAINING_RECORD(RemoveHeadList(&Done), XUSB_REQUEST, Link);
        Buffer = Context->Buffer;

        Buffer[2] = XUSB_WAIT_INPUT;
        Buffer[3] = Pad->Index;
        Buffer[4] = AudioPort;
        RtlCopyMemory(&Buffer[5], Image, sizeof(Image));

        Buttons = XusbGetWord(&Buffer[11]);
        if ((XusbGlobals.InputFlags & XUSB_INPUT_HIDE_GUIDE) &&
            Context->Pid != XusbGlobals.AdminPid &&
            XusbGetWord(Buffer) != XUSB_XBOX_APP_MARK)
        {
            Buttons &= ~XUSB_BUTTON_GUIDE;
        }

        if (Context->Pid == NexusPid || Chord)
            Buttons |= XUSB_BUTTON_GUIDE;

        XusbPutWord(&Buffer[11], Buttons);
        XusbPutWord(Buffer, XUSB_REVISION);

        WdfRequestCompleteWithInformation((WDFREQUEST)WdfObjectContextGetObject(Context),
                                          STATUS_SUCCESS,
                                          XUSB_WAIT_SIZE);
    }
}

static
BOOLEAN
NTAPI
XusbChordMatched(
    _In_reads_(XUSB_RAW_STATE_SIZE) const UCHAR *State)
{
    static const USHORT Order[] = {0x1000, 0x2000, 0x4000, 0x8000, 0x0100,
                                   0x0200, 0x0020, 0x0010, 0x0040, 0x0080};
    ULONG Mask = XusbGlobals.ChordMask;
    USHORT Buttons = XusbGetWord(&State[1]);
    ULONG Held = 0;
    ULONG Bit;

    if (Mask == 0)
        return FALSE;

    for (Bit = 0; Bit < RTL_NUMBER_OF(Order); Bit++)
    {
        if (Buttons & Order[Bit])
            Held |= 1 << Bit;
    }

    return (Held & Mask) == Mask;
}

/**
 * @brief
 * Stores a new input report and answers the requests waiting for one. Each process
 * gets its oldest unfiltered request answered.
 */
VOID
NTAPI
XusbStateArrived(
    _In_ PXUSB_PAD Pad,
    _In_reads_(XUSB_RAW_STATE_SIZE) const UCHAR *State,
    _In_ BOOLEAN GuidePressed)
{
    PXUSB_CONTROLLER Controller = &Pad->Controller;
    UCHAR Image[XUSB_IMAGE_SIZE];
    LIST_ENTRY Done;
    PLIST_ENTRY Entry;
    PLIST_ENTRY Next;
    PLIST_ENTRY Seen;
    PXUSB_REQUEST Context;
    BOOLEAN Repeat;
    KIRQL Irql;

    InitializeListHead(&Done);

    KeAcquireSpinLock(&Pad->Lock, &Irql);

    if (!Controller->Exists)
    {
        KeReleaseSpinLock(&Pad->Lock, Irql);
        return;
    }

    RtlCopyMemory(Controller->Raw, State, XUSB_RAW_STATE_SIZE);

    if (++Controller->Packet[XUSB_IMAGE_0100] == 0)
        Controller->Reported[XUSB_IMAGE_0100] = 0;
    if (++Controller->Packet[XUSB_IMAGE_0101] == 0)
        Controller->Reported[XUSB_IMAGE_0101] = 0;

    Controller->GuidePressed = GuidePressed;
    Controller->ChordMatched = XusbChordMatched(State);
    XusbBuildImage(Controller, Image);

    for (Entry = Pad->UnfilteredRequests.Flink; Entry != &Pad->UnfilteredRequests; Entry = Next)
    {
        Next = Entry->Flink;
        Context = CONTAINING_RECORD(Entry, XUSB_REQUEST, Link);

        Repeat = FALSE;
        for (Seen = Done.Flink; Seen != &Done; Seen = Seen->Flink)
        {
            if (CONTAINING_RECORD(Seen, XUSB_REQUEST, Link)->Pid == Context->Pid)
            {
                Repeat = TRUE;
                break;
            }
        }

        if (!Repeat && XusbTakeHeld(Context))
            InsertTailList(&Done, &Context->Link);
    }

    KeReleaseSpinLock(&Pad->Lock, Irql);

    while (!IsListEmpty(&Done))
    {
        Context = CONTAINING_RECORD(RemoveHeadList(&Done), XUSB_REQUEST, Link);
        RtlCopyMemory(Context->Buffer, Image, sizeof(Image));
        WdfRequestCompleteWithInformation((WDFREQUEST)WdfObjectContextGetObject(Context),
                                          STATUS_SUCCESS,
                                          XUSB_IMAGE_SIZE);
    }

    XusbProcessWaits(Pad);
}

static
VOID
NTAPI
XusbGetInformation(
    _Inout_ PXUSB_IO Io)
{
    PUCHAR Out = Io->Out;

    if (Out == NULL)
        return;

    Io->Information = XUSB_INFO_SIZE;
    if (Io->OutLength < XUSB_INFO_SIZE)
        return;

    RtlZeroMemory(Out, XUSB_INFO_SIZE);
    XusbPutWord(Out, XUSB_REVISION);
    Out[2] = Io->Bus->PadCount;

    /* Byte 3 counts slots in a HID state nothing ever sets, so it stays 0 */
    if (Io->Bus->UsbDevice != NULL)
    {
        XusbPutWord(&Out[8], Io->Bus->Descriptor.idVendor);
        XusbPutWord(&Out[10], Io->Bus->Descriptor.idProduct);
    }

    Io->Status = STATUS_SUCCESS;
}

/**
 * @brief
 * Device descriptor bytes 0..17, zero when the USB target is gone.
 */
static
VOID
NTAPI
XusbPutDescriptor(
    _In_ PXUSB_BUS Bus,
    _Out_writes_(sizeof(USB_DEVICE_DESCRIPTOR)) PUCHAR Out)
{
    if (Bus->UsbDevice != NULL)
        RtlCopyMemory(Out, &Bus->Descriptor, sizeof(Bus->Descriptor));
    else
        RtlZeroMemory(Out, sizeof(Bus->Descriptor));
}

static
VOID
NTAPI
XusbPutBusEntry(
    _In_opt_ PXUSB_BUS Bus,
    _Out_writes_(XUSB_EX_BUS_ENTRY) PUCHAR Entry)
{
    Entry[0] = 0;
    Entry[19] = 0;

    if (Bus == NULL)
        return;

    Entry[0] = 1;
    XusbPutDescriptor(Bus, &Entry[1]);
    RtlCopyMemory(&Entry[20], Bus->Bind, XUSB_BIND_SIZE);
    if (Bus->BindValid)
        Entry[19] = 1;
}

static
VOID
NTAPI
XusbPutSlotEntry(
    _In_opt_ PXUSB_BUS Bus,
    _Out_writes_(XUSB_EX_SLOT_ENTRY) PUCHAR Entry)
{
    PXUSB_AUDIO Audio;
    PUCHAR Record;
    PXUSB_PAD Pad;
    UCHAR Index;

    RtlZeroMemory(Entry, 3);
    if (Bus == NULL)
        return;

    Entry[0] = 1;
    Entry[1] = Bus->PadCount;
    Entry[2] = Bus->AudioCount;

    for (Index = 0; Index < Entry[1]; Index++)
    {
        Record = &Entry[3 + Index * XUSB_EX_RECORD];
        Record[0] = 0;
        Record[1] = 0;

        Pad = XusbPadByIndex(Bus, Index);
        if (Pad == NULL)
            continue;

        Record[0] = Pad->Present ? 1 : 0;
        Record[1] = Pad->Announced ? 1 : 0;
        Record[2] = Pad->InterfaceNumber;
        Record[3] = Pad->Controller.Exists ? Pad->Controller.Subtype : 0xFF;
        Record[4] = Pad->Wireless ? 1 : 0;
        Record[5] = Pad->BatteryType;
        Record[6] = Pad->BatteryLevel;
    }

    for (Index = 0; Index < Entry[2] && Index < XUSB_MAX_PADS; Index++)
    {
        Record = &Entry[XUSB_EX_AUDIO_RECORDS + Index * XUSB_EX_RECORD];
        Record[0] = 0;
        Record[1] = 0;

        Audio = Bus->Audio[Index];
        if (Audio == NULL)
            continue;

        Record[0] = Audio->Present ? 1 : 0;
        Record[1] = Audio->Active ? 1 : 0;
        Record[2] = Audio->InterfaceNumber;
        Record[3] = Audio->Vport;
        Record[4] = Audio->Known ? 1 : 0;
        Record[5] = Audio->BatteryType;
        Record[6] = Audio->BatteryLevel;
    }
}

static
VOID
NTAPI
XusbGetInformationEx(
    _Inout_ PXUSB_IO Io)
{
    PUCHAR Out = Io->Out;
    PXUSB_BUS Bus = Io->Bus;
    UCHAR Type;
    ULONG Slot;
    KIRQL Irql;

    if (Io->In == NULL || Out == NULL || Io->InLength < 2)
        return;

    if (XusbGetWord(Io->In) != XUSB_VERSION_0104)
        return;

    if (Io->InLength < XUSB_INFO_EX_REQUEST || Io->OutLength < XUSB_INFO_EX_SIZE)
        return;

    Type = Io->In[2];
    Io->Information = XUSB_INFO_EX_SIZE;
    Io->Status = STATUS_SUCCESS;

    /* Bytes 0 and 1 keep the request revision */
    switch (Type)
    {
        case XUSB_EX_ALL_BUSES:
            KeAcquireSpinLock(&XusbGlobals.Lock, &Irql);
            for (Slot = 0; Slot < XUSB_MAX_BUSES; Slot++)
                XusbPutBusEntry(XusbGlobals.Buses[Slot], &Out[XUSB_EX_HEADER + Slot * XUSB_EX_BUS_ENTRY]);
            KeReleaseSpinLock(&XusbGlobals.Lock, Irql);

            XusbPutWord(&Out[3], XUSB_MAX_BUSES * XUSB_EX_BUS_ENTRY);
            break;

        case XUSB_EX_ALL_SLOTS:
            KeAcquireSpinLock(&XusbGlobals.Lock, &Irql);
            for (Slot = 0; Slot < XUSB_MAX_BUSES; Slot++)
                XusbPutSlotEntry(XusbGlobals.Buses[Slot], &Out[XUSB_EX_HEADER + Slot * XUSB_EX_SLOT_ENTRY]);
            KeReleaseSpinLock(&XusbGlobals.Lock, Irql);

            XusbPutWord(&Out[3], XUSB_MAX_BUSES * XUSB_EX_SLOT_ENTRY);
            break;

        case XUSB_EX_THIS_BUS:
            XusbPutDescriptor(Bus, &Out[5]);
            XusbPutWord(&Out[23], (Bus->UsbDevice != NULL) ? Bus->Descriptor.idVendor : 0);
            XusbPutWord(&Out[25], (Bus->UsbDevice != NULL) ? Bus->Descriptor.idProduct : 0);
            XusbPutWord(&Out[27], (Bus->UsbDevice != NULL) ? Bus->Descriptor.bcdDevice : 0);
            Out[29] = Bus->BindValid ? 1 : 0;
            RtlCopyMemory(&Out[30], Bus->Bind, XUSB_BIND_SIZE);
            XusbPutWord(&Out[3], 32);
            break;

        default:
            XusbPutWord(&Out[3], 0);
            Out[2] = 1;
            return;
    }

    Out[2] = 0;
}

/**
 * @brief
 * Fills the parts shared by both capability layouts: control caps, caps flags and
 * motors, from the controller or from the defaults.
 */
static
VOID
NTAPI
XusbPutCaps(
    _In_ PXUSB_PAD Pad,
    _Out_writes_(16) PUCHAR Controls,
    _Out_writes_(2) PUCHAR Flags,
    _Out_writes_(2) PUCHAR Motors)
{
    PXUSB_CONTROLLER Controller = &Pad->Controller;
    UCHAR Subtype = Controller->Subtype & XUSB_SUBTYPE_MASK;

    if (Controller->CapsValid)
    {
        RtlCopyMemory(Controls, Controller->Caps, 16);
        Flags[0] = Controller->Caps[16];
        Flags[1] = Controller->Caps[17];
    }
    else
    {
        if (Pad->Wireless && Subtype == XUSB_SUBTYPE_WHEEL)
            RtlCopyMemory(Controls, XusbWheelCaps, 16);
        else
            RtlCopyMemory(Controls, XusbGamepadCaps, 16);

        Flags[0] = 0;
        Flags[1] = 0;
    }

    if (Controller->MotorsValid)
    {
        Motors[0] = Controller->Motors[0];
        Motors[1] = Controller->Motors[1];
    }
    else
    {
        Motors[0] = 0xFF;
        Motors[1] = 0xFF;
    }
}

static
USHORT
NTAPI
XusbCapsFlags(
    _In_ PXUSB_PAD Pad)
{
    PXUSB_CONTROLLER Controller = &Pad->Controller;
    USHORT Flags = 0;

    if (Controller->Subtype & XUSB_SUBTYPE_FFB)
        Flags |= XUSB_CAPS_FFB;

    if (Pad->Wireless)
    {
        Flags |= XUSB_CAPS_WIRELESS;
        if (!Controller->Navigation)
            Flags |= XUSB_CAPS_NO_NAV;
    }
    else if (Controller->CapsValid)
    {
        if (Controller->Caps[16] & 0x01)
            Flags |= XUSB_CAPS_FFB;
        if (Controller->Caps[16] & 0x10)
            Flags |= XUSB_CAPS_NO_NAV;
    }

    if (Controller->Voice)
        Flags |= XUSB_CAPS_VOICE;
    if (Controller->Pmd)
        Flags |= XUSB_CAPS_PMD;

    return Flags;
}

static
VOID
NTAPI
XusbGetCapabilities(
    _Inout_ PXUSB_IO Io)
{
    UCHAR Answer[XUSB_CAPS_0102_SIZE];
    USHORT Version;
    ULONG Size;
    PXUSB_PAD Pad;
    KIRQL Irql;

    if (Io->In == NULL || Io->Out == NULL || Io->InLength < 2 || Io->OutLength < 2)
        return;

    Version = XusbGetWord(Io->In);
    if (Version == XUSB_VERSION_0101)
        Size = XUSB_CAPS_0101_SIZE;
    else if (Version == XUSB_VERSION_0102)
        Size = XUSB_CAPS_0102_SIZE;
    else
        return;

    Io->Information = Size;
    if (Io->InLength < 3 || Io->OutLength < Size)
        return;

    Pad = XusbPadByIndex(Io->Bus, Io->In[2]);
    if (Pad == NULL)
        return;

    RtlZeroMemory(Answer, sizeof(Answer));

    KeAcquireSpinLock(&Pad->Lock, &Irql);
    if (!Pad->Controller.Exists)
    {
        KeReleaseSpinLock(&Pad->Lock, Irql);
        Io->Status = STATUS_DEVICE_NOT_CONNECTED;
        return;
    }

    XusbPutWord(Answer, XUSB_REVISION);
    Answer[3] = Pad->Controller.Subtype & XUSB_SUBTYPE_MASK;

    if (Version == XUSB_VERSION_0101)
    {
        Answer[2] = 0;
        XusbPutCaps(Pad, &Answer[4], &Answer[20], &Answer[22]);
    }
    else
    {
        Answer[2] = 1;
        XusbPutWord(&Answer[4], XusbCapsFlags(Pad));
        XusbPutWord(&Answer[6], Pad->VendorId);
        XusbPutWord(&Answer[8], Pad->ProductId);
        XusbPutWord(&Answer[10], Pad->Version);
        if (Pad->IdValid)
            XusbPutLong(&Answer[12], RtlUlongByteSwap(Pad->DeviceId));
        XusbPutCaps(Pad, &Answer[16], &Answer[32], &Answer[34]);
    }
    KeReleaseSpinLock(&Pad->Lock, Irql);

    RtlCopyMemory(Io->Out, Answer, Size);
    Io->Status = STATUS_SUCCESS;
}

static
VOID
NTAPI
XusbGetLedState(
    _Inout_ PXUSB_IO Io)
{
    PXUSB_PAD Pad;

    if (Io->In == NULL || Io->Out == NULL || Io->InLength < 2)
        return;

    if (XusbGetWord(Io->In) > XUSB_VERSION_0101)
        return;

    Io->Information = 3;
    if (Io->OutLength < 3 || Io->InLength < 3)
        return;

    Pad = XusbPadByIndex(Io->Bus, Io->In[2]);
    if (Pad == NULL)
        return;

    /* The newest requested pattern, even if it is still on its way */
    XusbPutWord(Io->Out, XUSB_REVISION);
    Io->Out[2] = (UCHAR)Pad->Led.Latest;
    Io->Status = STATUS_SUCCESS;
}

/**
 * @brief
 * Live input for the 0x0100 layout: no focus publisher, or the caller may read.
 */
static
BOOLEAN
NTAPI
XusbDeliverState0100(
    _In_ PXUSB_IO Io)
{
    BOOLEAN Owner = XusbIsOwner(Io->Pid, Io->ParentPid);
    BOOLEAN Background = FALSE;

    if (XusbGlobals.InputFlags & XUSB_INPUT_EXCLUSIVE)
        return FALSE;

    if (XusbGlobals.XInputFocusEnabled == 0)
        return !XusbGlobals.DeviceLocked || Owner;

    return Owner || (Background && !XusbGlobals.DeviceLocked);
}

static
VOID
NTAPI
XusbGetState0100(
    _Inout_ PXUSB_IO Io)
{
    PXUSB_CONTROLLER Controller;
    UCHAR Answer[XUSB_STATE_0100_SIZE];
    PUCHAR Image = &Answer[3];
    USHORT Buttons;
    PXUSB_PAD Pad;
    ULONG Packet;
    KIRQL Irql;

    Pad = XusbPadByIndex(Io->Bus, Io->In[0]);

    RtlZeroMemory(Io->Out, XUSB_STATE_0100_SIZE);
    Io->Out[2] = XUSB_NO_SLOT;

    if (Pad == NULL)
        return;

    if (!Pad->Controller.Exists)
    {
        Io->Status = STATUS_DEVICE_NOT_CONNECTED;
        return;
    }

    RtlZeroMemory(Answer, sizeof(Answer));
    Answer[0] = 1;
    Answer[2] = XusbAudioPortByte(Pad);

    Controller = &Pad->Controller;

    KeAcquireSpinLock(&Pad->Lock, &Irql);
    if (XusbDeliverState0100(Io))
    {
        Packet = Controller->Packet[XUSB_IMAGE_0100];
        if (Packet >= Controller->Reported[XUSB_IMAGE_0100])
            Controller->Reported[XUSB_IMAGE_0100] = Packet;

        /* Guide and the unused bit never show in this layout */
        Buttons = XusbGetWord(&Controller->Raw[1]) & ~(XUSB_BUTTON_GUIDE | XUSB_BUTTON_UNUSED);
        XusbPutLong(Image, Packet);
        XusbPutWord(&Image[5], Buttons);
        RtlCopyMemory(&Image[7], &Controller->Raw[3], 10);
    }
    else
    {
        /* Same packet number until real input arrives */
        Packet = Controller->Reported[XUSB_IMAGE_0100] + 1;
        if (Controller->Packet[XUSB_IMAGE_0100] <= Controller->Reported[XUSB_IMAGE_0100])
            Controller->Packet[XUSB_IMAGE_0100] = Packet;
        XusbPutLong(Image, Packet);
    }
    KeReleaseSpinLock(&Pad->Lock, Irql);

    RtlCopyMemory(Io->Out, Answer, sizeof(Answer));
    Io->Status = STATUS_SUCCESS;
}

/**
 * @brief
 * The focus decision of the 0x0101 layout. Deliver gives live input, GuideOk lets
 * the guide bit through, Special allows the chord and nexus guide overrides.
 */
static
VOID
NTAPI
XusbFocusState0101(
    _In_ PXUSB_IO Io,
    _Out_ PBOOLEAN Deliver,
    _Out_ PBOOLEAN GuideOk,
    _Out_ PBOOLEAN Special)
{
    BOOLEAN Owner = XusbIsOwner(Io->Pid, Io->ParentPid);
    BOOLEAN Exclusive = (XusbGlobals.InputFlags & XUSB_INPUT_EXCLUSIVE) != 0;
    ULONG Nexus = XusbGlobals.NexusListenerPid;
    BOOLEAN Background = FALSE;

    *Deliver = FALSE;
    *GuideOk = TRUE;
    *Special = FALSE;

    if (XusbGlobals.XInputFocusEnabled == 0)
    {
        if (Exclusive)
            return;

        if (XusbGlobals.DeviceLocked)
        {
            *Deliver = Owner;
            *GuideOk = Owner;
            *Special = Owner;
            return;
        }

        *Deliver = TRUE;
        *Special = Owner || Background;
        return;
    }

    if (Exclusive)
    {
        if (Nexus != 0)
            *GuideOk = (Io->Pid == Nexus);
        return;
    }

    *Deliver = Owner || (Background && !XusbGlobals.DeviceLocked);
    if (Nexus != 0)
    {
        *GuideOk = (Io->Pid == Nexus);
        *Special = *Deliver && Io->Pid != Nexus;
    }
    else
    {
        *Special = *Deliver;
    }
}

static
VOID
NTAPI
XusbGetState0101(
    _Inout_ PXUSB_IO Io)
{
    PXUSB_CONTROLLER Controller;
    BOOLEAN Deliver;
    BOOLEAN GuideOk;
    BOOLEAN Special;
    BOOLEAN Guide = FALSE;
    PUCHAR Out = Io->Out;
    USHORT Buttons;
    PXUSB_PAD Pad;
    ULONG Packet;
    KIRQL Irql;

    Pad = XusbPadByIndex(Io->Bus, Io->In[2]);
    if (Pad == NULL)
        return;

    if (!Pad->Controller.Exists)
    {
        Io->Status = STATUS_DEVICE_NOT_CONNECTED;
        return;
    }

    /* Byte 3 is left as it came in */
    XusbPutWord(Out, XUSB_REVISION);
    Out[2] = 1;
    Out[4] = XusbAudioPortByte(Pad);

    XusbFocusState0101(Io, &Deliver, &GuideOk, &Special);
    Controller = &Pad->Controller;
    Io->Status = STATUS_SUCCESS;

    KeAcquireSpinLock(&Pad->Lock, &Irql);
    if (Deliver)
    {
        Packet = Controller->Packet[XUSB_IMAGE_0101];
        if (Packet >= Controller->Reported[XUSB_IMAGE_0101])
            Controller->Reported[XUSB_IMAGE_0101] = Packet;
        XusbBuildImage(Controller, &Out[5]);
    }
    else
    {
        Packet = Controller->Reported[XUSB_IMAGE_0101] + 1;
        if (Controller->Packet[XUSB_IMAGE_0101] <= Controller->Reported[XUSB_IMAGE_0101])
            Controller->Packet[XUSB_IMAGE_0101] = Packet;
        XusbPutLong(&Out[5], Packet);
        RtlZeroMemory(&Out[10], XUSB_STATE_0101_SIZE - 10);
    }

    if (GuideOk && Controller->GuidePressed)
        Guide = TRUE;
    if (Special && (Controller->ChordMatched || Controller->NexusPid == Io->Pid))
        Guide = TRUE;
    KeReleaseSpinLock(&Pad->Lock, Irql);

    /* Masked callers with no guide rights get nothing more */
    if (!Deliver && !GuideOk && !Special)
        return;

    if (Guide)
    {
        Buttons = XusbGetWord(&Out[11]) | XUSB_BUTTON_GUIDE;
        XusbPutWord(&Out[11], Buttons);
    }
}

static
VOID
NTAPI
XusbGetState(
    _Inout_ PXUSB_IO Io)
{
    USHORT Version;
    ULONG Size;

    if (Io->In == NULL || Io->Out == NULL || Io->OutLength < 2)
        return;

    if (Io->InLength < 2)
    {
        Version = XUSB_VERSION_0100;
        Size = XUSB_STATE_0100_SIZE;
    }
    else
    {
        Version = XusbGetWord(Io->In);
        if (Version > XUSB_VERSION_0101)
            return;
        Size = XUSB_STATE_0101_SIZE;
    }

    Io->Information = Size;
    if (Io->OutLength < Size)
        return;

    if (Version == XUSB_VERSION_0100)
        XusbGetState0100(Io);
    else if (Version == XUSB_VERSION_0101)
        XusbGetState0101(Io);
}

static
VOID
NTAPI
XusbSetState(
    _Inout_ PXUSB_IO Io)
{
    UCHAR Request[9];
    UCHAR Room;
    UCHAR Extra;
    PXUSB_PAD Pad;

    if (Io->In == NULL || Io->InLength < 5)
        return;

    RtlZeroMemory(Request, sizeof(Request));
    RtlCopyMemory(Request, Io->In, min(Io->InLength, sizeof(Request)));

    /* The long form folds the trigger motors into the right motor */
    if (Io->InLength >= 7)
    {
        if (XusbGetWord(&Request[5]) != XUSB_VERSION_0101 || Io->InLength < 9)
            return;

        Room = (Request[3] >= 0x99) ? 0 : (UCHAR)((0x99 - Request[3]) / 2);
        Extra = (UCHAR)((Request[7] + Request[8]) >> 2);
        Request[3] += min(Extra, Room);
    }

    Io->Status = STATUS_DEVICE_NOT_CONNECTED;

    Pad = XusbPadByIndex(Io->Bus, Request[0]);
    if (Pad == NULL || !Pad->Controller.Exists)
        return;

    if (Request[4] & 0x02)
        XusbSetRumble(Pad, Request[2], Request[3]);
    if (Request[4] & 0x01)
        XusbSetLed(Pad, Request[1]);

    Io->Status = STATUS_SUCCESS;
}

/**
 * @brief
 * Parks the request on the pad's guide queue. Nothing ever takes it off again; it
 * ends on cancel or device removal.
 */
static
VOID
NTAPI
XusbWaitForGuide(
    _Inout_ PXUSB_IO Io)
{
    NTSTATUS Status;
    PXUSB_PAD Pad;

    if (Io->In == NULL || Io->Out == NULL || Io->InLength < 2)
        return;

    if (XusbGetWord(Io->In) != XUSB_VERSION_0102)
        return;

    Io->Information = XUSB_WAIT_SIZE;
    if (Io->OutLength < XUSB_WAIT_SIZE || Io->InLength < 3)
        return;

    Pad = XusbPadByIndex(Io->Bus, Io->In[2]);
    if (Pad == NULL)
        return;

    if (!Pad->Controller.Exists || Pad->GuideQueue == NULL)
    {
        Io->Status = STATUS_DEVICE_NOT_CONNECTED;
        return;
    }

    Status = WdfRequestForwardToIoQueue(Io->Request, Pad->GuideQueue);
    if (Status == STATUS_CANCELLED)
        Io->Status = STATUS_CANCELLED;
    else if (NT_ERROR(Status))
        Io->Status = STATUS_INSUFFICIENT_RESOURCES;
    else
        Io->Status = STATUS_PENDING;
}

static
UCHAR
NTAPI
XusbBatteryType(
    _In_ UCHAR Code)
{
    if (Code == 0)
        return XUSB_BATTERY_NIMH;
    if (Code == 1)
        return XUSB_BATTERY_ALKALINE;
    return XUSB_BATTERY_UNKNOWN_TYPE;
}

static
VOID
NTAPI
XusbGetBattery(
    _Inout_ PXUSB_IO Io)
{
    PXUSB_AUDIO Audio;
    PXUSB_PAD Pad;
    UCHAR Index;
    UCHAR Type;

    if (Io->In == NULL || Io->Out == NULL || Io->InLength < 2)
        return;

    if (XusbGetWord(Io->In) != XUSB_VERSION_0102)
        return;

    Io->Information = 4;
    if (Io->OutLength < 4 || Io->InLength < 4)
        return;

    Index = Io->In[2];
    Type = Io->In[3];
    XusbPutLong(Io->Out, XUSB_REVISION);

    if (Type == 0)
    {
        Pad = XusbPadByIndex(Io->Bus, Index);
        if (Pad == NULL)
        {
            Io->Status = STATUS_DEVICE_NOT_CONNECTED;
            return;
        }

        if (!Pad->Controller.Exists)
        {
            /* Disconnected, empty */
        }
        else if (!Pad->Wireless)
        {
            Io->Out[2] = XUSB_BATTERY_WIRED;
            Io->Out[3] = XUSB_BATTERY_FULL;
        }
        else
        {
            Io->Out[2] = XusbBatteryType(Pad->BatteryType);
            Io->Out[3] = (Pad->BatteryLevel <= XUSB_BATTERY_FULL) ? Pad->BatteryLevel : XUSB_BATTERY_LOW;
        }

        Io->Status = STATUS_SUCCESS;
    }
    else if (Type == 1)
    {
        /* The index names a headset port; no headset reads as disconnected */
        Audio = XusbAudioByPort(Index);
        if (Audio != NULL && !Audio->Known)
        {
            Io->Out[2] = XUSB_BATTERY_WIRED;
            Io->Out[3] = XUSB_BATTERY_FULL;
        }
        else if (Audio != NULL)
        {
            Io->Out[2] = XusbBatteryType(Audio->BatteryType);
            Io->Out[3] = (Audio->BatteryLevel <= XUSB_BATTERY_FULL) ? Audio->BatteryLevel : XUSB_BATTERY_LOW;
        }

        Io->Status = STATUS_SUCCESS;
    }
}

static
VOID
NTAPI
XusbGetAudioDevice(
    _Inout_ PXUSB_IO Io)
{
    PXUSB_AUDIO Audio;

    if (Io->In == NULL || Io->Out == NULL || Io->InLength < 2)
        return;

    if (XusbGetWord(Io->In) != XUSB_VERSION_0102)
        return;

    if (Io->InLength < 3 || Io->OutLength < 7)
        return;

    XusbPutLong(Io->Out, XUSB_REVISION);
    XusbPutWord(&Io->Out[4], 0);
    Io->Out[6] = XUSB_NO_SLOT;

    /* The vendor and product words overwrite the top of the revision */
    Audio = (Io->In[2] != XUSB_NO_PORT) ? XusbAudioByPort(Io->In[2]) : NULL;
    if (Audio != NULL)
    {
        XusbPutWord(&Io->Out[2], Audio->Bus->Descriptor.idVendor);
        XusbPutWord(&Io->Out[4], Audio->Bus->Descriptor.idProduct);
        Io->Out[6] = Audio->Slot;
    }

    Io->Information = 7;
    Io->Status = STATUS_SUCCESS;
}

static
VOID
NTAPI
XusbPowerDown(
    _Inout_ PXUSB_IO Io)
{
    PXUSB_PAD Pad;

    if (Io->In == NULL || Io->InLength < 3 || XusbGetWord(Io->In) != XUSB_VERSION_0102)
        return;

    Pad = XusbPadByIndex(Io->Bus, Io->In[2]);
    if (Pad == NULL)
    {
        Io->Status = STATUS_DEVICE_NOT_CONNECTED;
        return;
    }

    XusbPowerOff(Pad);
    Io->Status = STATUS_SUCCESS;
}

static
VOID
NTAPI
XusbShareButton(
    _Inout_ PXUSB_IO Io)
{
    if (Io->Out == NULL || Io->OutLength < 4)
    {
        Io->Status = STATUS_BUFFER_TOO_SMALL;
        return;
    }

    XusbPutLong(Io->Out, XUSB_SHARE_UNSUPPORTED);
    Io->Information = 4;
    Io->Status = STATUS_SUCCESS;
}

/**
 * @brief
 * Remembers a guide press to hand to a process when it gains focus. Focus never
 * changes without a publisher, so the entry only waits.
 */
static
VOID
NTAPI
XusbSendNexus(
    _Inout_ PXUSB_IO Io)
{
    PXUSB_PAD Pad;
    ULONG Target;
    ULONG Duration;
    KIRQL Irql;

    if (Io->In == NULL || Io->InLength < 12)
        return;

    Target = XusbGetLong(&Io->In[4]);
    Duration = XusbGetLong(&Io->In[8]);
    if (Target == 0 || Duration == 0 || Duration > XUSB_NEXUS_MAX_MS)
        return;

    Pad = XusbPadByIndex(Io->Bus, Io->In[0]);
    if (Pad == NULL)
        return;

    KeAcquireSpinLock(&Pad->Lock, &Irql);
    if (Pad->Controller.Exists)
    {
        Pad->Controller.PendingNexusPid = Target;
        Pad->Controller.PendingNexusDuration = Duration;
        Io->Status = STATUS_SUCCESS;
    }
    else
    {
        Io->Status = STATUS_DEVICE_NOT_CONNECTED;
    }
    KeReleaseSpinLock(&Pad->Lock, Irql);
}

static
VOID
NTAPI
XusbWaitForInput(
    _Inout_ PXUSB_IO Io)
{
    UCHAR Request[4];
    BOOLEAN Focused;
    UCHAR Reason = 0;
    PXUSB_PAD Pad;

    if (Io->In == NULL || Io->Out == NULL || Io->InLength < 2)
        return;

    if (XusbGetWord(Io->In) != XUSB_VERSION_0102)
        return;

    if (Io->OutLength < XUSB_WAIT_SIZE || Io->InLength < 4)
        return;

    RtlCopyMemory(Request, Io->In, sizeof(Request));

    /* Not a packaged Xbox app, so the mark stays 0 */
    XusbPutWord(Io->Out, 0);

    Pad = XusbPadByIndex(Io->Bus, Request[2]);
    if (Pad == NULL)
        return;

    if (!Pad->Controller.Exists)
    {
        Io->Status = STATUS_DEVICE_NOT_CONNECTED;
        return;
    }

    Focused = (Io->Pid == XusbGlobals.FocusPid || Io->Pid == XusbGlobals.AdminPid);
    if (Request[3] == XUSB_WAIT_FOCUS_GAINED && !Focused)
        Reason = XUSB_WAIT_FOCUS_LOST;
    else if (Request[3] == XUSB_WAIT_FOCUS_LOST && Focused)
        Reason = XUSB_WAIT_FOCUS_GAINED;

    if (Reason != 0)
    {
        RtlZeroMemory(&Io->Out[3], XUSB_WAIT_SIZE - 3);
        Io->Out[2] = Reason;
        XusbPutWord(Io->Out, XUSB_REVISION);
        Io->Information = XUSB_WAIT_SIZE;
        Io->Status = STATUS_SUCCESS;
        return;
    }

    Io->Status = XusbHoldRequest(Pad, &Pad->WaitRequests, Io);
}

static
VOID
NTAPI
XusbUnfilteredInput(
    _Inout_ PXUSB_IO Io)
{
    PXUSB_PAD Pad;
    KIRQL Irql;

    if (!XusbRequestGet(Io->Request)->SystemCaller)
    {
        Io->Status = STATUS_ACCESS_DENIED;
        return;
    }

    if (Io->In == NULL || Io->Out == NULL || Io->InLength < 4 || Io->OutLength < XUSB_IMAGE_SIZE)
        return;

    if (XusbGetWord(Io->In) != XUSB_REVISION)
        return;

    Pad = XusbPadByIndex(Io->Bus, Io->In[2]);
    if (Pad == NULL)
        return;

    if (!Pad->Controller.Exists)
    {
        Io->Status = STATUS_DEVICE_NOT_CONNECTED;
        return;
    }

    if (Io->In[3] == 0)
    {
        Io->Status = XusbHoldRequest(Pad, &Pad->UnfilteredRequests, Io);
        return;
    }

    /* The caller wants the current state right now */
    KeAcquireSpinLock(&Pad->Lock, &Irql);
    XusbBuildImage(&Pad->Controller, Io->Out);
    KeReleaseSpinLock(&Pad->Lock, Irql);

    Io->Information = XUSB_IMAGE_SIZE;
    Io->Status = STATUS_SUCCESS;
}

VOID
NTAPI
XusbEvtIoDeviceControl(
    _In_ WDFQUEUE Queue,
    _In_ WDFREQUEST Request,
    _In_ size_t OutputBufferLength,
    _In_ size_t InputBufferLength,
    _In_ ULONG IoControlCode)
{
    PEPROCESS Process;
    XUSB_IO Io;
    PIRP Irp;

    RtlZeroMemory(&Io, sizeof(Io));
    Io.Request = Request;
    Io.Bus = XusbBusGet(WdfIoQueueGetDevice(Queue));
    Io.Status = STATUS_INVALID_PARAMETER;

    /* Zero length buffers come back as NULL */
    if (InputBufferLength != 0 &&
        NT_SUCCESS(WdfRequestRetrieveInputBuffer(Request, 0, (PVOID *)&Io.In, NULL)))
    {
        Io.InLength = InputBufferLength;
    }

    if (OutputBufferLength != 0 &&
        NT_SUCCESS(WdfRequestRetrieveOutputBuffer(Request, 0, (PVOID *)&Io.Out, NULL)))
    {
        Io.OutLength = OutputBufferLength;
    }

    Irp = WdfRequestWdmGetIrp(Request);
    Io.Pid = IoGetRequestorProcessId(Irp);
    Process = IoGetRequestorProcess(Irp);
    if (Process != NULL)
        Io.ParentPid = HandleToUlong(PsGetProcessInheritedFromUniqueProcessId(Process));

    switch (IoControlCode)
    {
        case XUSB_IOCTL_GET_INFORMATION:
            XusbGetInformation(&Io);
            break;

        case XUSB_IOCTL_GET_CAPABILITIES:
            XusbGetCapabilities(&Io);
            break;

        case XUSB_IOCTL_GET_LED_STATE:
            XusbGetLedState(&Io);
            break;

        case XUSB_IOCTL_GET_STATE:
            XusbGetState(&Io);
            break;

        case XUSB_IOCTL_SET_STATE:
            XusbSetState(&Io);
            break;

        case XUSB_IOCTL_WAIT_GUIDE:
            XusbWaitForGuide(&Io);
            break;

        case XUSB_IOCTL_GET_BATTERY:
            XusbGetBattery(&Io);
            break;

        case XUSB_IOCTL_POWER_DOWN:
            XusbPowerDown(&Io);
            break;

        case XUSB_IOCTL_GET_AUDIO:
            XusbGetAudioDevice(&Io);
            break;

        case XUSB_IOCTL_SHARE_BUTTON:
            XusbShareButton(&Io);
            break;

        case XUSB_IOCTL_UNFILTERED:
            XusbUnfilteredInput(&Io);
            break;

        case XUSB_IOCTL_SEND_NEXUS:
            XusbSendNexus(&Io);
            break;

        case XUSB_IOCTL_WAIT_INPUT:
            XusbWaitForInput(&Io);
            break;

        case XUSB_IOCTL_GET_INFORMATION_EX:
            XusbGetInformationEx(&Io);
            break;

        default:
            break;
    }

    if (Io.Status == STATUS_PENDING)
        return;

    /* Requests that never reached the original dispatcher carry no information on failure */
    if (NT_ERROR(Io.Status) &&
        (IoControlCode == XUSB_IOCTL_WAIT_INPUT || IoControlCode == XUSB_IOCTL_UNFILTERED))
    {
        Io.Information = 0;
    }

    WdfRequestCompleteWithInformation(Request, Io.Status, Io.Information);
}

VOID
NTAPI
XusbEvtIoDefault(
    _In_ WDFQUEUE Queue,
    _In_ WDFREQUEST Request)
{
    UNREFERENCED_PARAMETER(Queue);
    WdfRequestComplete(Request, STATUS_INVALID_PARAMETER);
}

/**
 * @brief
 * Held requests stay with the driver across power changes. On a purge they fail
 * with STATUS_DEVICE_REMOVED.
 */
VOID
NTAPI
XusbEvtIoStop(
    _In_ WDFQUEUE Queue,
    _In_ WDFREQUEST Request,
    _In_ ULONG ActionFlags)
{
    PXUSB_REQUEST Context = XusbRequestGet(Request);
    BOOLEAN Mine = FALSE;
    KIRQL Irql;

    UNREFERENCED_PARAMETER(Queue);

    if (ActionFlags & WdfRequestStopActionSuspend)
    {
        WdfRequestStopAcknowledge(Request, FALSE);
        return;
    }

    if (!(ActionFlags & WdfRequestStopActionPurge) || Context->Lock == NULL)
        return;

    KeAcquireSpinLock(Context->Lock, &Irql);
    if (Context->Queued)
        Mine = XusbTakeHeld(Context);
    KeReleaseSpinLock(Context->Lock, Irql);

    if (Mine)
        WdfRequestCompleteWithInformation(Request, STATUS_DEVICE_REMOVED, 0);
}

/**
 * @brief
 * TRUE if the calling thread runs as LocalSystem.
 */
BOOLEAN
NTAPI
XusbIsLocalSystem(VOID)
{
    SECURITY_SUBJECT_CONTEXT Subject;
    PACCESS_TOKEN Token;
    PTOKEN_USER User;
    PTOKEN_GROUPS Groups;
    BOOLEAN Match = FALSE;
    ULONG Index;

    PAGED_CODE();

    SeCaptureSubjectContext(&Subject);
    Token = SeQuerySubjectContextToken(&Subject);

    if (NT_SUCCESS(SeQueryInformationToken(Token, TokenUser, (PVOID *)&User)))
    {
        Match = RtlEqualSid(User->User.Sid, SeExports->SeLocalSystemSid);
        ExFreePool(User);
    }

    if (!Match && NT_SUCCESS(SeQueryInformationToken(Token, TokenGroups, (PVOID *)&Groups)))
    {
        for (Index = 0; Index < Groups->GroupCount && !Match; Index++)
        {
            if ((Groups->Groups[Index].Attributes & XUSB_GROUP_ENABLED) &&
                RtlEqualSid(Groups->Groups[Index].Sid, SeExports->SeLocalSystemSid))
            {
                Match = TRUE;
            }
        }
        ExFreePool(Groups);
    }

    SeReleaseSubjectContext(&Subject);
    return Match;
}
