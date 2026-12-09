/*
 * PROJECT:     ReactOS Game Controller Stack
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     USB target, descriptor parsing, pipes and transfers
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "xusb22.h"

#define NDEBUG
#include <debug.h>

#define XUSB_NO_OFFSET  MAXUSHORT

/* Vendor descriptor types: 0x21 on wired devices, 0x22 on the receiver */
#define XUSB_DESC_WIRED     0x21
#define XUSB_DESC_WIRELESS  0x22

/* Endpoint kinds in the vendor descriptor table */
#define XUSB_KIND_OUT  1
#define XUSB_KIND_IN   2

static EVT_WDF_REQUEST_COMPLETION_ROUTINE XusbControlComplete;
static EVT_WDF_REQUEST_COMPLETION_ROUTINE XusbWriteComplete;
static EVT_WDF_REQUEST_COMPLETION_ROUTINE XusbWriterComplete;
static EVT_WDF_REQUEST_COMPLETION_ROUTINE XusbAbortComplete;

/**
 * @brief
 * Offset of the first descriptor of Type at or after Start and before End.
 */
static
USHORT
NTAPI
XusbScanDescriptors(
    _In_ PXUSB_BUS Bus,
    _In_ ULONG Start,
    _In_ ULONG End,
    _In_ UCHAR Type)
{
    PUCHAR Config = (PUCHAR)Bus->Config;
    ULONG Offset;

    for (Offset = Start; Offset < End && Offset + 1 < Bus->ConfigLength; Offset += Config[Offset])
    {
        if (Config[Offset + 1] == Type)
            return (USHORT)Offset;

        /* A zero length descriptor would loop forever */
        if (Config[Offset] == 0)
            break;
    }

    return XUSB_NO_OFFSET;
}

static
USHORT
NTAPI
XusbNextInterface(
    _In_ PXUSB_BUS Bus,
    _In_ ULONG Start)
{
    return XusbScanDescriptors(Bus, Start, Bus->ConfigLength, USB_INTERFACE_DESCRIPTOR_TYPE);
}

NTSTATUS
NTAPI
XusbOpenUsbDevice(
    _In_ PXUSB_BUS Bus)
{
    WDF_USB_DEVICE_SELECT_CONFIG_PARAMS Params;
    USHORT Size = 0;
    NTSTATUS Status;

    Status = WdfUsbTargetDeviceCreate(Bus->Device, WDF_NO_OBJECT_ATTRIBUTES, &Bus->UsbDevice);
    if (!NT_SUCCESS(Status))
    {
        Bus->UsbDevice = NULL;
        return Status;
    }

    Status = WdfUsbTargetDeviceRetrieveConfigDescriptor(Bus->UsbDevice, NULL, &Size);
    if (Status != STATUS_BUFFER_TOO_SMALL || Size < sizeof(*Bus->Config))
    {
        Status = STATUS_UNSUCCESSFUL;
        goto Fail;
    }

    Bus->Config = ExAllocatePoolZero(NonPagedPoolNx, Size, XUSB_POOL_TAG);
    if (Bus->Config == NULL)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Fail;
    }

    Status = WdfUsbTargetDeviceRetrieveConfigDescriptor(Bus->UsbDevice, Bus->Config, &Size);
    if (!NT_SUCCESS(Status))
        goto Fail;

    Bus->ConfigLength = min(Size, Bus->Config->wTotalLength);

    /* Every interface, alternate setting 0 */
    WDF_USB_DEVICE_SELECT_CONFIG_PARAMS_INIT_MULTIPLE_INTERFACES(&Params, 0, NULL);
    Status = WdfUsbTargetDeviceSelectConfig(Bus->UsbDevice, WDF_NO_OBJECT_ATTRIBUTES, &Params);
    if (!NT_SUCCESS(Status))
        goto Fail;

    WdfUsbTargetDeviceGetDeviceDescriptor(Bus->UsbDevice, &Bus->Descriptor);

    if (WdfUsbTargetDeviceGetNumInterfaces(Bus->UsbDevice) == 0)
    {
        Status = STATUS_UNSUCCESSFUL;
        goto Fail;
    }

    return STATUS_SUCCESS;

Fail:
    DPRINT1("xusb22: cannot open the USB device 0x%08lx\n", Status);

    if (Bus->Config != NULL)
    {
        ExFreePoolWithTag(Bus->Config, XUSB_POOL_TAG);
        Bus->Config = NULL;
        Bus->ConfigLength = 0;
    }

    WdfObjectDelete(Bus->UsbDevice);
    Bus->UsbDevice = NULL;
    return Status;
}

/**
 * @brief
 * Sorts one vendor interface by protocol and creates the object that serves it.
 */
static
VOID
NTAPI
XusbAddInterface(
    _In_ PXUSB_BUS Bus,
    _In_ USHORT Offset)
{
    PUSB_INTERFACE_DESCRIPTOR Interface;
    USHORT Descriptor;
    PXUSB_PAD First;

    Interface = (PUSB_INTERFACE_DESCRIPTOR)((PUCHAR)Bus->Config + Offset);
    if (Offset + sizeof(*Interface) > Bus->ConfigLength ||
        Interface->bInterfaceClass != XUSB_INTERFACE_CLASS ||
        Interface->bInterfaceSubClass != XUSB_INTERFACE_SUBCLASS)
    {
        return;
    }

    if (!Bus->FormatChosen)
    {
        switch (Interface->bInterfaceProtocol)
        {
            case XUSB_PROTO_WIRED_PAD:
            case XUSB_PROTO_WIRED_AUDIO:
                Bus->FormatChosen = TRUE;
                Bus->WirelessFormat = FALSE;
                break;

            case XUSB_PROTO_WIRELESS_PAD:
            case XUSB_PROTO_WIRELESS_AUDIO:
                Bus->FormatChosen = TRUE;
                Bus->WirelessFormat = TRUE;
                break;
        }
    }

    switch (Interface->bInterfaceProtocol)
    {
        case XUSB_PROTO_WIRED_PAD:
            Bus->Kind = XUSB_BUS_WIRED;
            XusbCreatePad(Bus, Offset, XUSB_PROTO_WIRED_PAD);
            break;

        case XUSB_PROTO_PMD:
            if (Bus->PmdPresent)
                break;

            /* Only an interface with a vendor descriptor keeps its slot */
            Descriptor = XusbFindXusbDescriptor(Bus, Offset);
            if (Descriptor == 0)
                break;

            Bus->PmdSlot = XusbAllocateSlot();
            if (Bus->PmdSlot == XUSB_NO_SLOT)
                break;

            Bus->PmdPresent = TRUE;
            Bus->PmdSubtype = (Descriptor + 4 < Bus->ConfigLength) ? ((PUCHAR)Bus->Config)[Descriptor + 4] : 0;
            First = (Bus->PadCount != 0) ? Bus->Pads[0] : NULL;
            if (First != NULL && First->Controller.Exists)
                First->Controller.Pmd = TRUE;
            break;

        case XUSB_PROTO_WIRED_AUDIO:
            Bus->Kind = XUSB_BUS_WIRED;
            XusbCreateAudio(Bus, Offset);
            break;

        case XUSB_PROTO_WIRELESS_PAD:
            Bus->Kind = XUSB_BUS_WIRELESS;
            Bus->HasWireless = TRUE;
            XusbCreatePad(Bus, Offset, XUSB_PROTO_WIRELESS_PAD);
            break;

        case XUSB_PROTO_WIRELESS_AUDIO:
            Bus->Kind = XUSB_BUS_WIRELESS;
            Bus->HasWireless = TRUE;
            XusbCreateAudio(Bus, Offset);
            break;

        case XUSB_PROTO_CHARGE:
            if (Bus->Charge == NULL)
                XusbCreateCharge(Bus);
            break;

        default:
            break;
    }
}

/**
 * @brief
 * Walks bNumInterfaces interface descriptors, alternate settings included, then
 * starts the headset work.
 */
VOID
NTAPI
XusbCreateChildren(
    _In_ PXUSB_BUS Bus)
{
    ULONG Remaining;
    ULONG Start = 0;
    USHORT Offset;
    UCHAR Index;

    if (Bus->Config == NULL)
        return;

    for (Remaining = Bus->Config->bNumInterfaces; Remaining != 0; Remaining -= 1)
    {
        Offset = XusbNextInterface(Bus, Start);
        if (Offset == XUSB_NO_OFFSET)
            break;

        Start = Offset + ((PUCHAR)Bus->Config)[Offset];
        XusbAddInterface(Bus, Offset);
    }

    for (Index = 0; Index < Bus->AudioCount; Index++)
        XusbAudioStart(Bus->Audio[Index]);
}

/**
 * @brief
 * Finds the vendor descriptor that follows an interface descriptor. Returns 0 if
 * there is none.
 */
_Success_(return != 0)
USHORT
NTAPI
XusbFindXusbDescriptor(
    _In_ PXUSB_BUS Bus,
    _In_ USHORT InterfaceOffset)
{
    ULONG Start;
    ULONG End;
    USHORT Found;

    if (InterfaceOffset >= Bus->ConfigLength)
        return 0;

    Start = InterfaceOffset + ((PUCHAR)Bus->Config)[InterfaceOffset];

    End = XusbNextInterface(Bus, Start);
    if (End == XUSB_NO_OFFSET || End == 0)
        End = Bus->ConfigLength;

    Found = XusbScanDescriptors(Bus, Start, End, XUSB_DESC_WIRED);
    if (Found == XUSB_NO_OFFSET)
        Found = XusbScanDescriptors(Bus, Start, End, XUSB_DESC_WIRELESS);

    return (Found == XUSB_NO_OFFSET) ? 0 : Found;
}

/**
 * @brief
 * Looks up an endpoint address in the vendor descriptor's endpoint table.
 * Kind is XUSB_KIND_IN or XUSB_KIND_OUT. Returns 0 if not listed.
 */
UCHAR
NTAPI
XusbFindEndpoint(
    _In_ PXUSB_BUS Bus,
    _In_ USHORT DescriptorOffset,
    _In_ BOOLEAN In,
    _In_ UCHAR Kind)
{
    PUCHAR Config = (PUCHAR)Bus->Config;
    BOOLEAN Wide;
    ULONG Entry;
    ULONG End;
    UCHAR Header;
    UCHAR Address;

    if (DescriptorOffset + 2 > Bus->ConfigLength)
        return 0;

    End = DescriptorOffset + Config[DescriptorOffset];
    if (End > Bus->ConfigLength)
        return 0;

    /* Receiver tables carry two bytes per data item and list both directions as kind 1 */
    Wide = (Config[DescriptorOffset + 1] == XUSB_DESC_WIRELESS);
    if (Wide)
    {
        Entry = DescriptorOffset + 4;
        if (Kind == XUSB_KIND_IN)
            Kind = XUSB_KIND_OUT;
    }
    else
    {
        Entry = DescriptorOffset + 5;
    }

    while (Entry < End)
    {
        Header = Config[Entry];

        if ((Header >> 4) == Kind)
        {
            if (Entry + 1 >= End)
                return 0;

            Address = Config[Entry + 1];
            if (((Address & USB_ENDPOINT_DIRECTION_MASK) != 0) == In)
                return Address;
        }

        Entry += 2 + (Header & 0x0F) * (Wide ? 2 : 1);
    }

    return 0;
}

static
WDFUSBINTERFACE
NTAPI
XusbInterfaceByNumber(
    _In_ PXUSB_BUS Bus,
    _In_ UCHAR Number)
{
    WDFUSBINTERFACE Interface;
    UCHAR Index;
    UCHAR Count;

    Count = WdfUsbTargetDeviceGetNumInterfaces(Bus->UsbDevice);
    for (Index = 0; Index < Count; Index++)
    {
        Interface = WdfUsbTargetDeviceGetInterface(Bus->UsbDevice, Index);
        if (Interface != NULL && WdfUsbInterfaceGetInterfaceNumber(Interface) == Number)
            return Interface;
    }

    return NULL;
}

static
WDFUSBPIPE
NTAPI
XusbPipeByAddress(
    _In_ WDFUSBINTERFACE Interface,
    _In_ UCHAR Address,
    _Out_ PWDF_USB_PIPE_INFORMATION Info)
{
    WDFUSBPIPE Pipe;
    BYTE Index;
    BYTE Count;

    if (Address == 0)
        return NULL;

    Count = WdfUsbInterfaceGetNumConfiguredPipes(Interface);
    for (Index = 0; Index < Count; Index++)
    {
        WDF_USB_PIPE_INFORMATION_INIT(Info);
        Pipe = WdfUsbInterfaceGetConfiguredPipe(Interface, Index, Info);
        if (Pipe != NULL && Info->EndpointAddress == Address)
            return Pipe;
    }

    return NULL;
}

/**
 * @brief
 * The configured pipe at Address on interface InterfaceNumber, or NULL.
 */
WDFUSBPIPE
NTAPI
XusbOpenPipe(
    _In_ PXUSB_BUS Bus,
    _In_ UCHAR InterfaceNumber,
    _In_ UCHAR Address,
    _Out_ PWDF_USB_PIPE_INFORMATION Info)
{
    WDFUSBINTERFACE Interface;

    WDF_USB_PIPE_INFORMATION_INIT(Info);

    Interface = XusbInterfaceByNumber(Bus, InterfaceNumber);
    if (Interface == NULL)
        return NULL;

    return XusbPipeByAddress(Interface, Address, Info);
}

/**
 * @brief
 * Preallocates the write requests of the OUT pipe so writes from the read path
 * never allocate.
 */
static
NTSTATUS
NTAPI
XusbCreateWriteSlots(
    _In_ PXUSB_PAD Pad)
{
    WDF_OBJECT_ATTRIBUTES Attributes;
    PXUSB_WRITE_SLOT Slot;
    NTSTATUS Status;
    UCHAR Index;

    for (Index = 0; Index < XUSB_WRITE_SLOTS; Index++)
    {
        Slot = &Pad->Slots[Index];
        Slot->Pad = Pad;

        WDF_OBJECT_ATTRIBUTES_INIT(&Attributes);
        Attributes.ParentObject = Pad->OutPipe;
        Status = WdfRequestCreate(&Attributes, WdfUsbTargetPipeGetIoTarget(Pad->OutPipe), &Slot->Request);
        if (!NT_SUCCESS(Status))
            return Status;

        WDF_OBJECT_ATTRIBUTES_INIT(&Attributes);
        Attributes.ParentObject = Slot->Request;
        Status = WdfMemoryCreate(&Attributes,
                                 NonPagedPoolNx,
                                 XUSB_POOL_TAG,
                                 XUSB_PACKET_MAX,
                                 &Slot->Memory,
                                 NULL);
        if (!NT_SUCCESS(Status))
            return Status;

        Pad->FreeSlots[Pad->FreeCount++] = Index;
    }

    return STATUS_SUCCESS;
}

/**
 * @brief
 * Binds the interrupt IN and OUT pipes named by the vendor descriptor and sets up
 * the continuous reader. The reader is configured last, so nothing after it fails.
 */
NTSTATUS
NTAPI
XusbOpenPadPipes(
    _In_ PXUSB_PAD Pad,
    _In_ USHORT DescriptorOffset)
{
    PXUSB_BUS Bus = Pad->Bus;
    WDF_USB_CONTINUOUS_READER_CONFIG Reader;
    WDF_USB_PIPE_INFORMATION InInfo;
    WDF_USB_PIPE_INFORMATION OutInfo;
    WDFUSBINTERFACE Interface;
    UCHAR InAddress;
    UCHAR OutAddress;
    NTSTATUS Status;

    Interface = XusbInterfaceByNumber(Bus, Pad->InterfaceNumber);
    if (Interface == NULL)
        return STATUS_DEVICE_CONFIGURATION_ERROR;

    InAddress = XusbFindEndpoint(Bus, DescriptorOffset, TRUE, XUSB_KIND_IN);
    OutAddress = XusbFindEndpoint(Bus, DescriptorOffset, FALSE, XUSB_KIND_OUT);

    Pad->InPipe = XusbPipeByAddress(Interface, InAddress, &InInfo);
    Pad->OutPipe = XusbPipeByAddress(Interface, OutAddress, &OutInfo);
    if (Pad->InPipe == NULL || Pad->OutPipe == NULL)
    {
        Pad->InPipe = NULL;
        Pad->OutPipe = NULL;
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }

    Status = XusbCreateWriteSlots(Pad);
    if (!NT_SUCCESS(Status))
        return Status;

    WDF_USB_CONTINUOUS_READER_CONFIG_INIT(&Reader, XusbEvtReadComplete, Pad, InInfo.MaximumPacketSize);
    return WdfUsbTargetPipeConfigContinuousReader(Pad->InPipe, &Reader);
}

VOID
NTAPI
XusbStartPadPipes(
    _In_ PXUSB_PAD Pad)
{
    NTSTATUS Status;

    Status = WdfIoTargetStart(WdfUsbTargetPipeGetIoTarget(Pad->OutPipe));
    if (!NT_SUCCESS(Status))
        DPRINT1("xusb22: OUT pipe of pad %u did not start 0x%08lx\n", Pad->Index, Status);

    Status = WdfIoTargetStart(WdfUsbTargetPipeGetIoTarget(Pad->InPipe));
    if (!NT_SUCCESS(Status))
        DPRINT1("xusb22: IN pipe of pad %u did not start 0x%08lx\n", Pad->Index, Status);
}

VOID
NTAPI
XusbStopPadPipes(
    _In_ PXUSB_PAD Pad)
{
    WdfIoTargetStop(WdfUsbTargetPipeGetIoTarget(Pad->InPipe), WdfIoTargetCancelSentIo);
    WdfIoTargetStop(WdfUsbTargetPipeGetIoTarget(Pad->OutPipe), WdfIoTargetCancelSentIo);
}

static
VOID
NTAPI
XusbControlComplete(
    _In_ WDFREQUEST Request,
    _In_ WDFIOTARGET Target,
    _In_ PWDF_REQUEST_COMPLETION_PARAMS Params,
    _In_ WDFCONTEXT Context)
{
    PXUSB_TRANSFER Transfer = XusbTransferGet(Request);

    UNREFERENCED_PARAMETER(Target);
    UNREFERENCED_PARAMETER(Context);

    /* The handlers look at the whole buffer, like the original, not the transferred count */
    Transfer->Done(Transfer->Owner,
                   Transfer->Cookie,
                   Params->IoStatus.Status,
                   WdfMemoryGetBuffer(Transfer->Memory, NULL),
                   Transfer->Length);

    WdfObjectDelete(Request);
}

/**
 * @brief
 * Sends a control transfer with a buffer of Length bytes, a copy of Data or zeros.
 * Done runs on completion with the buffer, unless sending fails.
 */
static
NTSTATUS
NTAPI
XusbSendControlTransfer(
    _In_ PXUSB_BUS Bus,
    _In_ UCHAR RequestType,
    _In_ UCHAR Request,
    _In_ USHORT Value,
    _In_ USHORT Index,
    _In_reads_bytes_opt_(Length) const UCHAR *Data,
    _In_ USHORT Length,
    _In_ PXUSB_CONTROL_DONE Done,
    _In_ PVOID Owner,
    _In_ ULONG Cookie)
{
    WDF_USB_CONTROL_SETUP_PACKET Setup;
    WDF_OBJECT_ATTRIBUTES Attributes;
    PXUSB_TRANSFER Transfer;
    WDFREQUEST Transmit;
    WDFMEMORY Memory;
    NTSTATUS Status;

    if (Bus->UsbDevice == NULL)
        return STATUS_INVALID_DEVICE_STATE;

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&Attributes, XUSB_TRANSFER);
    Attributes.ParentObject = Bus->UsbDevice;
    Status = WdfRequestCreate(&Attributes, WdfUsbTargetDeviceGetIoTarget(Bus->UsbDevice), &Transmit);
    if (!NT_SUCCESS(Status))
        return Status;

    WDF_OBJECT_ATTRIBUTES_INIT(&Attributes);
    Attributes.ParentObject = Transmit;
    Status = WdfMemoryCreate(&Attributes, NonPagedPoolNx, XUSB_POOL_TAG, Length, &Memory, NULL);
    if (!NT_SUCCESS(Status))
        goto Fail;

    if (Data != NULL)
        RtlCopyMemory(WdfMemoryGetBuffer(Memory, NULL), Data, Length);
    else
        RtlZeroMemory(WdfMemoryGetBuffer(Memory, NULL), Length);

    Transfer = XusbTransferGet(Transmit);
    Transfer->Done = Done;
    Transfer->Owner = Owner;
    Transfer->Cookie = Cookie;
    Transfer->Length = Length;
    Transfer->Memory = Memory;

    /* wLength is spelled out instead of relying on the transfer buffer size */
    RtlZeroMemory(&Setup, sizeof(Setup));
    Setup.Packet.bm.Byte = RequestType;
    Setup.Packet.bRequest = Request;
    Setup.Packet.wValue.Value = Value;
    Setup.Packet.wIndex.Value = Index;
    Setup.Packet.wLength = Length;

    Status = WdfUsbTargetDeviceFormatRequestForControlTransfer(Bus->UsbDevice, Transmit, &Setup, Memory, NULL);
    if (!NT_SUCCESS(Status))
        goto Fail;

    WdfRequestSetCompletionRoutine(Transmit, XusbControlComplete, NULL);
    if (WdfRequestSend(Transmit, WdfUsbTargetDeviceGetIoTarget(Bus->UsbDevice), WDF_NO_SEND_OPTIONS))
        return STATUS_SUCCESS;

    Status = WdfRequestGetStatus(Transmit);

Fail:
    WdfObjectDelete(Transmit);
    return Status;
}

/**
 * @brief
 * Sends a vendor IN control transfer with a zeroed buffer of Length bytes.
 */
NTSTATUS
NTAPI
XusbSendControl(
    _In_ PXUSB_BUS Bus,
    _In_ UCHAR RequestType,
    _In_ UCHAR Request,
    _In_ USHORT Value,
    _In_ USHORT Index,
    _In_ USHORT Length,
    _In_ PXUSB_CONTROL_DONE Done,
    _In_ PVOID Owner,
    _In_ ULONG Cookie)
{
    return XusbSendControlTransfer(Bus, RequestType, Request, Value, Index, NULL, Length, Done, Owner, Cookie);
}

/**
 * @brief
 * Sends a vendor OUT control transfer to the device with a copy of Data.
 */
NTSTATUS
NTAPI
XusbSendControlOut(
    _In_ PXUSB_BUS Bus,
    _In_ UCHAR Request,
    _In_ USHORT Value,
    _In_ USHORT Index,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ USHORT Length,
    _In_ PXUSB_CONTROL_DONE Done,
    _In_ PVOID Owner,
    _In_ ULONG Cookie)
{
    return XusbSendControlTransfer(Bus,
                                   XUSB_VENDOR_DEVICE_OUT,
                                   Request,
                                   Value,
                                   Index,
                                   Data,
                                   Length,
                                   Done,
                                   Owner,
                                   Cookie);
}

static
VOID
NTAPI
XusbBindInfoDone(
    _In_ PVOID Owner,
    _In_ ULONG Cookie,
    _In_ NTSTATUS Status,
    _In_reads_bytes_(Length) PUCHAR Data,
    _In_ ULONG Length)
{
    PXUSB_BUS Bus = Owner;

    UNREFERENCED_PARAMETER(Cookie);

    if (NT_SUCCESS(Status) && Length >= XUSB_BIND_SIZE)
    {
        RtlCopyMemory(Bus->Bind, Data, XUSB_BIND_SIZE);
        Bus->BindValid = TRUE;
    }

    Bus->BindPending = FALSE;
}

/**
 * @brief
 * Reads the receiver's 7 byte binding record, handed to Play & Charge cables.
 */
VOID
NTAPI
XusbQueryBindInfo(
    _In_ PXUSB_BUS Bus)
{
    NTSTATUS Status;

    Bus->BindPending = TRUE;
    Status = XusbSendControl(Bus,
                             XUSB_VENDOR_DEVICE_IN,
                             XUSB_VENDOR_REQUEST,
                             0x0001,
                             0,
                             XUSB_BIND_SIZE,
                             XusbBindInfoDone,
                             Bus,
                             0);
    if (!NT_SUCCESS(Status))
        Bus->BindPending = FALSE;
}

static
VOID
NTAPI
XusbWriteComplete(
    _In_ WDFREQUEST Request,
    _In_ WDFIOTARGET Target,
    _In_ PWDF_REQUEST_COMPLETION_PARAMS Params,
    _In_ WDFCONTEXT Context)
{
    PXUSB_WRITE_SLOT Slot = Context;
    PXUSB_PAD Pad = Slot->Pad;
    WDF_REQUEST_REUSE_PARAMS Reuse;
    PXUSB_FUNNEL Funnel;
    NTSTATUS Status;
    KIRQL Irql;

    UNREFERENCED_PARAMETER(Target);

    Status = Params->IoStatus.Status;

    WDF_REQUEST_REUSE_PARAMS_INIT(&Reuse, WDF_REQUEST_REUSE_NO_FLAGS, STATUS_SUCCESS);
    WdfRequestReuse(Request, &Reuse);

    KeAcquireSpinLock(&Pad->Lock, &Irql);
    Funnel = Slot->Funnel;
    Slot->Funnel = NULL;
    Pad->FreeSlots[Pad->FreeCount++] = (UCHAR)(Slot - Pad->Slots);
    KeReleaseSpinLock(&Pad->Lock, Irql);

    XusbWriteDone(Pad, Funnel, Status);
}

/**
 * @brief
 * Queues Packet on the pad's OUT pipe. An empty packet succeeds without I/O; a
 * write with no free slot is dropped.
 */
BOOLEAN
NTAPI
XusbWrite(
    _In_ PXUSB_PAD Pad,
    _In_ PXUSB_PACKET Packet,
    _In_opt_ PXUSB_FUNNEL Funnel)
{
    WDF_REQUEST_REUSE_PARAMS Reuse;
    WDFMEMORY_OFFSET Range;
    PXUSB_WRITE_SLOT Slot;
    NTSTATUS Status;
    KIRQL Irql;

    if (Packet->Length == 0)
        return TRUE;

    if (Pad->OutPipe == NULL || Packet->Length > XUSB_PACKET_MAX)
        return FALSE;

    KeAcquireSpinLock(&Pad->Lock, &Irql);
    if (Pad->FreeCount == 0)
    {
        KeReleaseSpinLock(&Pad->Lock, Irql);
        return FALSE;
    }

    Pad->FreeCount -= 1;
    Slot = &Pad->Slots[Pad->FreeSlots[Pad->FreeCount]];
    Slot->Funnel = Funnel;
    KeReleaseSpinLock(&Pad->Lock, Irql);

    RtlCopyMemory(WdfMemoryGetBuffer(Slot->Memory, NULL), Packet->Data, Packet->Length);

    Range.BufferOffset = 0;
    Range.BufferLength = Packet->Length;

    Status = WdfUsbTargetPipeFormatRequestForWrite(Pad->OutPipe, Slot->Request, Slot->Memory, &Range);
    if (NT_SUCCESS(Status))
    {
        WdfRequestSetCompletionRoutine(Slot->Request, XusbWriteComplete, Slot);
        if (WdfRequestSend(Slot->Request, WdfUsbTargetPipeGetIoTarget(Pad->OutPipe), WDF_NO_SEND_OPTIONS))
            return TRUE;
    }

    WDF_REQUEST_REUSE_PARAMS_INIT(&Reuse, WDF_REQUEST_REUSE_NO_FLAGS, STATUS_SUCCESS);
    WdfRequestReuse(Slot->Request, &Reuse);

    KeAcquireSpinLock(&Pad->Lock, &Irql);
    Slot->Funnel = NULL;
    Pad->FreeSlots[Pad->FreeCount++] = (UCHAR)(Slot - Pad->Slots);
    KeReleaseSpinLock(&Pad->Lock, Irql);

    return FALSE;
}

/**
 * @brief
 * Preallocates Count writes of up to XUSB_WRITER_SIZE bytes for an OUT pipe.
 */
NTSTATUS
NTAPI
XusbWriterCreate(
    _Out_ PXUSB_WRITER Writer,
    _In_ WDFUSBPIPE Pipe,
    _In_ UCHAR Count)
{
    WDF_OBJECT_ATTRIBUTES Attributes;
    NTSTATUS Status;
    UCHAR Index;

    RtlZeroMemory(Writer, sizeof(*Writer));
    KeInitializeSpinLock(&Writer->Lock);
    Writer->Pipe = Pipe;

    for (Index = 0; Index < min(Count, XUSB_WRITER_SLOTS); Index++)
    {
        WDF_OBJECT_ATTRIBUTES_INIT(&Attributes);
        Attributes.ParentObject = Pipe;
        Status = WdfRequestCreate(&Attributes, WdfUsbTargetPipeGetIoTarget(Pipe), &Writer->Requests[Index]);
        if (!NT_SUCCESS(Status))
            return Status;

        WDF_OBJECT_ATTRIBUTES_INIT(&Attributes);
        Attributes.ParentObject = Writer->Requests[Index];
        Status = WdfMemoryCreate(&Attributes,
                                 NonPagedPoolNx,
                                 XUSB_POOL_TAG,
                                 XUSB_WRITER_SIZE,
                                 &Writer->Memory[Index],
                                 NULL);
        if (!NT_SUCCESS(Status))
            return Status;

        Writer->Count += 1;
        Writer->Free[Writer->FreeCount++] = Index;
    }

    return STATUS_SUCCESS;
}

static
VOID
NTAPI
XusbWriterGiveBack(
    _In_ PXUSB_WRITER Writer,
    _In_ WDFREQUEST Request)
{
    WDF_REQUEST_REUSE_PARAMS Reuse;
    KIRQL Irql;
    UCHAR Index;

    WDF_REQUEST_REUSE_PARAMS_INIT(&Reuse, WDF_REQUEST_REUSE_NO_FLAGS, STATUS_SUCCESS);
    WdfRequestReuse(Request, &Reuse);

    for (Index = 0; Index < Writer->Count; Index++)
    {
        if (Writer->Requests[Index] != Request)
            continue;

        KeAcquireSpinLock(&Writer->Lock, &Irql);
        Writer->Free[Writer->FreeCount++] = Index;
        KeReleaseSpinLock(&Writer->Lock, Irql);
        return;
    }
}

static
VOID
NTAPI
XusbWriterComplete(
    _In_ WDFREQUEST Request,
    _In_ WDFIOTARGET Target,
    _In_ PWDF_REQUEST_COMPLETION_PARAMS Params,
    _In_ WDFCONTEXT Context)
{
    UNREFERENCED_PARAMETER(Target);
    UNREFERENCED_PARAMETER(Params);

    XusbWriterGiveBack(Context, Request);
}

/**
 * @brief
 * Queues Data on the writer's pipe. Fails without a free write or for an empty packet.
 */
BOOLEAN
NTAPI
XusbWriterSend(
    _In_ PXUSB_WRITER Writer,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length)
{
    WDFMEMORY_OFFSET Range;
    WDFREQUEST Request;
    WDFMEMORY Memory;
    NTSTATUS Status;
    KIRQL Irql;
    UCHAR Index;

    if (Writer->Pipe == NULL || Length == 0 || Length > XUSB_WRITER_SIZE)
        return FALSE;

    KeAcquireSpinLock(&Writer->Lock, &Irql);
    if (Writer->FreeCount == 0)
    {
        KeReleaseSpinLock(&Writer->Lock, Irql);
        return FALSE;
    }

    Writer->FreeCount -= 1;
    Index = Writer->Free[Writer->FreeCount];
    KeReleaseSpinLock(&Writer->Lock, Irql);

    Request = Writer->Requests[Index];
    Memory = Writer->Memory[Index];
    RtlCopyMemory(WdfMemoryGetBuffer(Memory, NULL), Data, Length);

    Range.BufferOffset = 0;
    Range.BufferLength = Length;

    Status = WdfUsbTargetPipeFormatRequestForWrite(Writer->Pipe, Request, Memory, &Range);
    if (NT_SUCCESS(Status))
    {
        WdfRequestSetCompletionRoutine(Request, XusbWriterComplete, Writer);
        if (WdfRequestSend(Request, WdfUsbTargetPipeGetIoTarget(Writer->Pipe), WDF_NO_SEND_OPTIONS))
            return TRUE;
    }

    XusbWriterGiveBack(Writer, Request);
    return FALSE;
}

static
VOID
NTAPI
XusbAbortComplete(
    _In_ WDFREQUEST Request,
    _In_ WDFIOTARGET Target,
    _In_ PWDF_REQUEST_COMPLETION_PARAMS Params,
    _In_ WDFCONTEXT Context)
{
    UNREFERENCED_PARAMETER(Target);
    UNREFERENCED_PARAMETER(Params);
    UNREFERENCED_PARAMETER(Context);

    WdfObjectDelete(Request);
}

/**
 * @brief
 * Sends ABORT_PIPE for Pipe without waiting for it.
 */
BOOLEAN
NTAPI
XusbAbortPipe(
    _In_ WDFUSBPIPE Pipe)
{
    WDF_OBJECT_ATTRIBUTES Attributes;
    WDFREQUEST Request;
    NTSTATUS Status;

    if (Pipe == NULL)
        return FALSE;

    WDF_OBJECT_ATTRIBUTES_INIT(&Attributes);
    Attributes.ParentObject = Pipe;
    Status = WdfRequestCreate(&Attributes, WdfUsbTargetPipeGetIoTarget(Pipe), &Request);
    if (!NT_SUCCESS(Status))
        return FALSE;

    Status = WdfUsbTargetPipeFormatRequestForAbort(Pipe, Request);
    if (NT_SUCCESS(Status))
    {
        WdfRequestSetCompletionRoutine(Request, XusbAbortComplete, NULL);
        if (WdfRequestSend(Request, WdfUsbTargetPipeGetIoTarget(Pipe), WDF_NO_SEND_OPTIONS))
            return TRUE;
    }

    WdfObjectDelete(Request);
    return FALSE;
}
