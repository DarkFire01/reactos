/*
 * PROJECT:     ReactOS Game Controller Stack
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Gaming Input Protocol clients shown as USB HID devices
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "xboxgip.h"

#define NDEBUG
#include <debug.h>

/* What the emulated device reports through SELECT_CONFIGURATION */
#define GIP_HID_CONFIG_HANDLE  ((USBD_CONFIGURATION_HANDLE)1)
#define GIP_HID_PIPE_HANDLE    ((USBD_PIPE_HANDLE)1)
#define GIP_HID_PACKET         0x20
#define GIP_HID_ENDPOINT       0x81
#define GIP_HID_INTERVAL       4
#define GIP_HID_MAX_TRANSFER   50

#define GIP_HID_SET_REPORT     0x09
#define GIP_HID_SET_IDLE       0x0A

#define GIP_HID_CLASS_SIZE     9
#define GIP_HID_PORT_ACTIVE    (USBD_PORT_ENABLED | USBD_PORT_CONNECTED)

/* Guide button: the key message carries this virtual key */
#define GIP_KEY_GUIDE          0x5B

/* Console function map is at most this long, zero ends it, one is the share button */
#define GIP_CONSOLE_MAP_SIZE   18

#define GIP_INPUT_MIN          14

static const WCHAR GipHidProduct[] = L"Controller (Xbox One For Windows)";

/* Device descriptor up to the ids, and the configuration around the HID class descriptor */
static const UCHAR GipHidDeviceHead[8] = { 0x12, 0x01, 0x00, 0x02, 0x03, 0x00, 0x00, 0x20 };
static const UCHAR GipHidDeviceTail[6] = { 0x00, 0x00, 0x00, 0x01, 0x00, 0x01 };
static const UCHAR GipHidConfigHead[18] =
{
    0x09, 0x02, 0x22, 0x00, 0x01, 0x01, 0x00, 0xA0, 0x32,
    0x09, 0x04, 0x00, 0x00, 0x01, 0x03, 0x00, 0x00, 0x00
};
static const UCHAR GipHidConfigTail[7] = { 0x07, 0x05, GIP_HID_ENDPOINT, 0x03, 0x20, 0x00, GIP_HID_INTERVAL };
static const UCHAR GipHidLanguages[4] = { 0x04, 0x03, 0x09, 0x04 };

/* D-pad bits (up, down, left, right) to a hat switch value, 0 being centered */
static const UCHAR GipHatTable[16] =
{
    0, 1, 5, 0, 7, 8, 6, 1, 3, 2, 4, 3, 0, 1, 5, 0
};

static EVT_WDF_IO_QUEUE_IO_INTERNAL_DEVICE_CONTROL GipHidEvtIoInternal;
static EVT_WDF_OBJECT_CONTEXT_CLEANUP GipHidEvtCleanup;

static
USHORT
NTAPI
GipWord(
    _In_reads_bytes_(2) const UCHAR *Data)
{
    return (USHORT)(Data[0] | (Data[1] << 8));
}

static
VOID
NTAPI
GipPutWord(
    _Out_writes_bytes_(2) PUCHAR Data,
    _In_ USHORT Value)
{
    Data[0] = (UCHAR)Value;
    Data[1] = (UCHAR)(Value >> 8);
}

/**
 * @brief
 * Looks for the share button in the console function map near the end of the input.
 */
static
BOOLEAN
NTAPI
GipSharePressed(
    _In_ PGIP_METADATA Metadata,
    _In_reads_bytes_(Length) const UCHAR *Payload,
    _In_ ULONG Length)
{
    const UCHAR *Entry;
    ULONG Index;

    if (!Metadata->ConsoleMap || Metadata->ConsoleMapOffset < 0)
        return FALSE;

    if ((ULONG)Metadata->ConsoleMapOffset + GIP_CONSOLE_MAP_SIZE > Length)
        return FALSE;

    Entry = Payload + Length - Metadata->ConsoleMapOffset - GIP_CONSOLE_MAP_SIZE;
    for (Index = 0; Index < GIP_CONSOLE_MAP_SIZE && Entry[Index] != 0; Index++)
    {
        if (Entry[Index] == 1)
            return TRUE;
    }

    return FALSE;
}

/**
 * @brief
 * Folds an input or guide key message into the gamepad report. Returns TRUE if the
 * report changed and should go to the HID child.
 */
BOOLEAN
NTAPI
GipTranslateInput(
    _Inout_ PGIP_CLIENT Client,
    _In_ UCHAR Command,
    _In_ UCHAR Flags,
    _In_reads_bytes_(Length) const UCHAR *Payload,
    _In_ ULONG Length)
{
    PGIP_METADATA Metadata = &Client->Metadata;
    PUCHAR Report = Client->Report;
    USHORT Buttons;
    UCHAR Extra;

    if (!Metadata->Valid || !Metadata->Gamepad || Metadata->HidLength < GIP_HID_CLASS_SIZE)
        return FALSE;

    /* Only client 0 drives the gamepad report */
    Flags &= GIP_FLAG_SYSTEM | GIP_FLAG_CLIENT_MASK;

    if (Command == GIP_CMD_KEY && Flags == GIP_FLAG_SYSTEM)
    {
        if (Length < 2 || Payload[1] != GIP_KEY_GUIDE)
            return FALSE;

        Report[15] = (UCHAR)((Report[15] & ~1) | (Payload[0] != 0 ? 1 : 0));
        return TRUE;
    }

    if (Command != GIP_CMD_INPUT || Flags != 0 || Length < GIP_INPUT_MIN)
        return FALSE;

    Buttons = GipWord(Payload);

    GipPutWord(&Report[0], (USHORT)(GipWord(Payload + 6) + 0x8000));
    GipPutWord(&Report[2], (USHORT)(0x7FFF - GipWord(Payload + 8)));
    GipPutWord(&Report[4], (USHORT)(GipWord(Payload + 10) + 0x8000));
    GipPutWord(&Report[6], (USHORT)(0x7FFF - GipWord(Payload + 12)));
    GipPutWord(&Report[8], (USHORT)((GipWord(&Report[8]) & ~0x3FF) | (GipWord(Payload + 2) & 0x3FF)));
    GipPutWord(&Report[10], (USHORT)((GipWord(&Report[10]) & ~0x3FF) | (GipWord(Payload + 4) & 0x3FF)));

    /* A B X Y, LB RB, View, Menu */
    Report[12] = (UCHAR)(((Buttons >> 4) & 0x0F) |
                         ((Buttons >> 8) & 0x30) |
                         ((Buttons & 0x08) << 3) |
                         ((Buttons & 0x04) << 5));

    /* Stick clicks, share, paddles */
    Extra = (UCHAR)(Report[13] & 0xF0);
    if (Buttons & 0x4000)
        Extra |= 0x01;
    if (Buttons & 0x8000)
        Extra |= 0x02;
    if (GipSharePressed(Metadata, Payload, Length))
        Extra |= 0x08;

    Extra &= 0x0F;
    if (Metadata->EliteButtons && Metadata->EliteOffset >= 0 && (ULONG)Metadata->EliteOffset + 1 <= Length)
        Extra |= (UCHAR)(Payload[Length - 1 - Metadata->EliteOffset] << 4);

    Report[13] = Extra;
    Report[14] = (UCHAR)((Report[14] & 0xF0) | GipHatTable[(Buttons >> 8) & 0x0F]);
    Report[16] = Client->Status;
    return TRUE;
}

static
PURB
NTAPI
GipRequestUrb(
    _In_ WDFREQUEST Request)
{
    PIRP Irp = WdfRequestWdmGetIrp(Request);

    return (PURB)IoGetCurrentIrpStackLocation(Irp)->Parameters.Others.Argument1;
}

/**
 * @brief
 * Answers one pending interrupt read of the HID child with the client's report.
 */
VOID
NTAPI
GipHidPostReport(
    _In_ PGIP_BUS Bus,
    _In_ UCHAR Index)
{
    struct _URB_BULK_OR_INTERRUPT_TRANSFER *Transfer;
    UCHAR Report[GIP_REPORT_SIZE];
    WDFDEVICE Device = NULL;
    WDFREQUEST Request;
    PGIP_HID Hid;
    ULONG Size;
    KIRQL Irql;
    PURB Urb;

    KeAcquireSpinLock(&Bus->Lock, &Irql);
    Hid = Bus->Clients[Index].Hid;
    if (Hid != NULL)
    {
        Device = Hid->Device;
        WdfObjectReference(Device);
        RtlCopyMemory(Report, Bus->Clients[Index].Report, sizeof(Report));
    }
    KeReleaseSpinLock(&Bus->Lock, Irql);

    if (Device == NULL)
        return;

    if (NT_SUCCESS(WdfIoQueueRetrieveNextRequest(Hid->ReadQueue, &Request)))
    {
        Urb = GipRequestUrb(Request);
        Transfer = &Urb->UrbBulkOrInterruptTransfer;
        Size = min(Transfer->TransferBufferLength, sizeof(Report));

        RtlCopyMemory(Transfer->TransferBuffer, Report, Size);
        Transfer->TransferBufferLength = Size;
        Urb->UrbHeader.Status = USBD_STATUS_SUCCESS;
        WdfRequestCompleteWithInformation(Request, STATUS_SUCCESS, Size);
    }

    WdfObjectDereference(Device);
}

static
NTSTATUS
NTAPI
GipHidGetDescriptor(
    _In_ PGIP_HID Hid,
    _Inout_ PURB Urb)
{
    struct _URB_CONTROL_DESCRIPTOR_REQUEST *Request = &Urb->UrbControlDescriptorRequest;
    PUCHAR Buffer = Request->TransferBuffer;
    UCHAR Full[sizeof(GipHidConfigHead) + GIP_HID_CLASS_SIZE + sizeof(GipHidConfigTail)];
    ULONG Size;

    switch (Request->DescriptorType)
    {
        case USB_DEVICE_DESCRIPTOR_TYPE:
            if (Request->TransferBufferLength < sizeof(USB_DEVICE_DESCRIPTOR))
                return STATUS_INVALID_PARAMETER;

            RtlCopyMemory(Buffer, GipHidDeviceHead, sizeof(GipHidDeviceHead));
            GipPutWord(Buffer + 8, Hid->VendorId);
            GipPutWord(Buffer + 10, Hid->ProductId);
            RtlCopyMemory(Buffer + 12, GipHidDeviceTail, sizeof(GipHidDeviceTail));
            return STATUS_SUCCESS;

        case USB_CONFIGURATION_DESCRIPTOR_TYPE:
            /* Only the HID class descriptor sits in the configuration */
            Size = sizeof(GipHidConfigHead) + Hid->Descriptor[0] + sizeof(GipHidConfigTail);
            Size = min(Size, sizeof(Full));
            RtlCopyMemory(Full, GipHidConfigHead, sizeof(GipHidConfigHead));
            RtlCopyMemory(Full + sizeof(GipHidConfigHead), Hid->Descriptor, GIP_HID_CLASS_SIZE);
            RtlCopyMemory(Full + sizeof(GipHidConfigHead) + GIP_HID_CLASS_SIZE, GipHidConfigTail, sizeof(GipHidConfigTail));

            Size = min(Size, Request->TransferBufferLength);
            RtlCopyMemory(Buffer, Full, Size);
            Request->TransferBufferLength = Size;
            return STATUS_SUCCESS;

        case USB_STRING_DESCRIPTOR_TYPE:
            if (Request->Index == 0 && Request->LanguageId == 0)
            {
                if (Request->TransferBufferLength >= sizeof(GipHidLanguages))
                    RtlCopyMemory(Buffer, GipHidLanguages, sizeof(GipHidLanguages));
                Request->TransferBufferLength = sizeof(GipHidLanguages);
                return STATUS_SUCCESS;
            }

            if (Request->Index != 1)
                return STATUS_INVALID_PARAMETER;

            Size = sizeof(GipHidProduct);
            if (Request->TransferBufferLength >= Size)
            {
                Buffer[0] = (UCHAR)Size;
                Buffer[1] = USB_STRING_DESCRIPTOR_TYPE;
                RtlCopyMemory(Buffer + 2, GipHidProduct, Size - sizeof(WCHAR));
            }
            Request->TransferBufferLength = Size;
            return STATUS_SUCCESS;

        default:
            return STATUS_INVALID_PARAMETER;
    }
}

/**
 * @brief
 * Copies the report descriptor, whose size is the sum of the descriptor lengths in
 * the HID class descriptor.
 */
static
NTSTATUS
NTAPI
GipHidGetReportDescriptor(
    _In_ PGIP_HID Hid,
    _Inout_ PURB Urb)
{
    struct _URB_CONTROL_DESCRIPTOR_REQUEST *Request = &Urb->UrbControlDescriptorRequest;
    ULONG Total = 0;
    ULONG Count;
    ULONG Index;

    if (Request->TransferBuffer == NULL)
        return STATUS_INVALID_PARAMETER;

    Count = Hid->Descriptor[5];
    for (Index = 0; Index < Count && 7 + Index * 3 + 2 <= GIP_HID_CLASS_SIZE; Index++)
        Total += GipWord(&Hid->Descriptor[7 + Index * 3]);

    Total = min(Total, (ULONG)Hid->DescriptorLength - GIP_HID_CLASS_SIZE);
    RtlCopyMemory(Request->TransferBuffer,
                  Hid->Descriptor + GIP_HID_CLASS_SIZE,
                  min(Total, min(Request->TransferBufferLength, MAXUSHORT)));
    Request->TransferBufferLength = Total;
    return STATUS_SUCCESS;
}

static
VOID
NTAPI
GipHidSelectConfig(
    _Inout_ PURB Urb)
{
    struct _URB_SELECT_CONFIGURATION *Select = &Urb->UrbSelectConfiguration;
    PUSBD_INTERFACE_INFORMATION Interface = &Select->Interface;

    Select->ConfigurationHandle = GIP_HID_CONFIG_HANDLE;
    Interface->Class = 0x03;
    Interface->SubClass = 0x00;
    Interface->Protocol = 0x00;
    Interface->InterfaceHandle = NULL;
    Interface->NumberOfPipes = 1;
    Interface->Pipes[0].MaximumPacketSize = GIP_HID_PACKET;
    Interface->Pipes[0].EndpointAddress = GIP_HID_ENDPOINT;
    Interface->Pipes[0].Interval = GIP_HID_INTERVAL;
    Interface->Pipes[0].PipeType = UsbdPipeTypeInterrupt;
    Interface->Pipes[0].PipeHandle = GIP_HID_PIPE_HANDLE;
    Interface->Pipes[0].MaximumTransferSize = GIP_HID_MAX_TRANSFER;
}

/**
 * @brief
 * The URB side of the emulated device. Returns STATUS_PENDING once a read is parked.
 */
static
NTSTATUS
NTAPI
GipHidDispatchUrb(
    _In_ PGIP_HID Hid,
    _In_ WDFREQUEST Request,
    _Inout_ PURB Urb)
{
    struct _URB_BULK_OR_INTERRUPT_TRANSFER *Transfer;
    struct _URB_CONTROL_VENDOR_OR_CLASS_REQUEST *Class;
    NTSTATUS Status;

    switch (Urb->UrbHeader.Function)
    {
        case URB_FUNCTION_SELECT_CONFIGURATION:
            GipHidSelectConfig(Urb);
            return STATUS_SUCCESS;

        case URB_FUNCTION_ABORT_PIPE:
            return STATUS_SUCCESS;

        case URB_FUNCTION_BULK_OR_INTERRUPT_TRANSFER:
            Transfer = &Urb->UrbBulkOrInterruptTransfer;
            if (Transfer->TransferBuffer == NULL || !(Transfer->TransferFlags & USBD_TRANSFER_DIRECTION_IN))
            {
                Urb->UrbHeader.Status = USBD_STATUS_INVALID_PARAMETER;
                return STATUS_INVALID_PARAMETER;
            }

            Status = WdfRequestForwardToIoQueue(Request, Hid->ReadQueue);
            return NT_SUCCESS(Status) ? STATUS_PENDING : Status;

        case URB_FUNCTION_GET_DESCRIPTOR_FROM_DEVICE:
            return GipHidGetDescriptor(Hid, Urb);

        case URB_FUNCTION_CLASS_INTERFACE:
            Class = &Urb->UrbControlVendorClassRequest;
            if (Class->Request == GIP_HID_SET_IDLE)
                return STATUS_SUCCESS;

            if (Class->Request != GIP_HID_SET_REPORT || Class->TransferBuffer == NULL)
                return STATUS_INVALID_PARAMETER;

            return GipSendOutputReport(Hid->Bus, Hid->Client, Class->TransferBuffer, Class->TransferBufferLength);

        case URB_FUNCTION_GET_DESCRIPTOR_FROM_INTERFACE:
            return GipHidGetReportDescriptor(Hid, Urb);

        default:
            return STATUS_INVALID_PARAMETER;
    }
}

static
VOID
NTAPI
GipHidEvtIoInternal(
    _In_ WDFQUEUE Queue,
    _In_ WDFREQUEST Request,
    _In_ size_t OutputBufferLength,
    _In_ size_t InputBufferLength,
    _In_ ULONG IoControlCode)
{
    PGIP_HID Hid = GipHidGet(WdfIoQueueGetDevice(Queue));
    WDF_REQUEST_PARAMETERS Params;
    NTSTATUS Status = STATUS_SUCCESS;
    PURB Urb;

    UNREFERENCED_PARAMETER(OutputBufferLength);
    UNREFERENCED_PARAMETER(InputBufferLength);

    switch (IoControlCode)
    {
        case IOCTL_INTERNAL_USB_SUBMIT_URB:
            Urb = GipRequestUrb(Request);
            if (Urb == NULL)
            {
                Status = STATUS_INVALID_PARAMETER;
                break;
            }

            Status = GipHidDispatchUrb(Hid, Request, Urb);
            if (Status == STATUS_PENDING)
                return;

            if (NT_SUCCESS(Status))
                Urb->UrbHeader.Status = USBD_STATUS_SUCCESS;
            break;

        case IOCTL_INTERNAL_USB_GET_PORT_STATUS:
            WDF_REQUEST_PARAMETERS_INIT(&Params);
            WdfRequestGetParameters(Request, &Params);
            if (Params.Parameters.Others.Arg1 != NULL)
                *(PULONG)Params.Parameters.Others.Arg1 = GIP_HID_PORT_ACTIVE;
            break;

        default:
            break;
    }

    WdfRequestComplete(Request, Status);
}

static
VOID
NTAPI
GipHidEvtCleanup(
    _In_ WDFOBJECT Object)
{
    PGIP_HID Hid = GipHidGet((WDFDEVICE)Object);
    PGIP_CLIENT Client;
    KIRQL Irql;

    if (Hid->Bus == NULL)
        return;

    Client = &Hid->Bus->Clients[Hid->Client];

    KeAcquireSpinLock(&Hid->Bus->Lock, &Irql);
    if (Client->Hid == Hid)
        Client->Hid = NULL;
    KeReleaseSpinLock(&Hid->Bus->Lock, Irql);
}

static
NTSTATUS
NTAPI
GipHidAssignIds(
    _In_ PGIP_BUS Bus,
    _In_ UCHAR Index,
    _In_ USHORT VendorId,
    _In_ USHORT ProductId,
    _Inout_ PWDFDEVICE_INIT ChildInit)
{
    static const PCWSTR Compatible[] =
    {
        L"USB\\Class_03&Subclass_00&Prot_00",
        L"USB\\Class_03&Subclass_00",
        L"USB\\Class_03"
    };
    UNICODE_STRING Text;
    WCHAR Buffer[48];
    ULONG Item;
    NTSTATUS Status;

    Status = RtlStringCchPrintfW(Buffer, RTL_NUMBER_OF(Buffer), L"USB\\VID_%04X&PID_%04X&IG_00", VendorId, ProductId);
    if (!NT_SUCCESS(Status))
        return Status;

    RtlInitUnicodeString(&Text, Buffer);
    Status = WdfPdoInitAssignDeviceID(ChildInit, &Text);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = WdfPdoInitAddHardwareID(ChildInit, &Text);
    if (!NT_SUCCESS(Status))
        return Status;

    /* kb's input.inf only lists the short class match, so all three forms are given */
    for (Item = 0; Item < RTL_NUMBER_OF(Compatible); Item++)
    {
        RtlInitUnicodeString(&Text, Compatible[Item]);
        Status = WdfPdoInitAddCompatibleID(ChildInit, &Text);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    Status = RtlStringCchPrintfW(Buffer, RTL_NUMBER_OF(Buffer), L"%02X&%02X&%016I64X", Bus->Index, Index, Bus->DeviceId);
    if (!NT_SUCCESS(Status))
        return Status;

    RtlInitUnicodeString(&Text, Buffer);
    Status = WdfPdoInitAssignInstanceID(ChildInit, &Text);
    if (!NT_SUCCESS(Status))
        return Status;

    RtlInitUnicodeString(&Text, GipHidProduct);
    Status = WdfPdoInitAddDeviceText(ChildInit, &Text, &Text, 0x409);
    if (!NT_SUCCESS(Status))
        return Status;

    WdfPdoInitSetDefaultLocale(ChildInit, 0x409);
    return STATUS_SUCCESS;
}

static
VOID
NTAPI
GipHidSetCapabilities(
    _In_ WDFDEVICE Device)
{
    WDF_DEVICE_PNP_CAPABILITIES Pnp;
    WDF_DEVICE_POWER_CAPABILITIES Power;

    WDF_DEVICE_PNP_CAPABILITIES_INIT(&Pnp);
    Pnp.UniqueID = WdfTrue;
    Pnp.SurpriseRemovalOK = WdfTrue;
    WdfDeviceSetPnpCapabilities(Device, &Pnp);

    WDF_DEVICE_POWER_CAPABILITIES_INIT(&Power);
    Power.DeviceD1 = WdfFalse;
    Power.DeviceD2 = WdfFalse;
    Power.WakeFromD0 = WdfTrue;
    Power.DeviceWake = PowerDeviceD0;
    Power.DeviceState[PowerSystemWorking] = PowerDeviceD0;
    WdfDeviceSetPowerCapabilities(Device, &Power);
}

/**
 * @brief
 * Child list callback: builds the HID PDO of one client.
 */
NTSTATUS
NTAPI
GipEvtChildCreate(
    _In_ WDFCHILDLIST ChildList,
    _In_ PWDF_CHILD_IDENTIFICATION_DESCRIPTION_HEADER IdentificationDescription,
    _In_ PWDFDEVICE_INIT ChildInit)
{
    PGIP_CHILD_ID ChildId = CONTAINING_RECORD(IdentificationDescription, GIP_CHILD_ID, Header);
    PGIP_BUS Bus = ChildId->Bus;
    UCHAR Index = ChildId->Client;
    WDF_OBJECT_ATTRIBUTES Attributes;
    WDF_IO_QUEUE_CONFIG QueueConfig;
    PGIP_CLIENT Client;
    PGIP_HID Hid;
    WDFDEVICE Device;
    USHORT VendorId;
    USHORT ProductId;
    NTSTATUS Status;
    KIRQL Irql;

    UNREFERENCED_PARAMETER(ChildList);

    if (Bus == NULL || Index >= GIP_MAX_CLIENTS)
        return STATUS_INVALID_PARAMETER;

    Client = &Bus->Clients[Index];

    KeAcquireSpinLock(&Bus->Lock, &Irql);
    if (!Client->Metadata.Valid || Client->Metadata.HidLength < GIP_HID_CLASS_SIZE)
    {
        KeReleaseSpinLock(&Bus->Lock, Irql);
        return STATUS_DEVICE_NOT_CONNECTED;
    }

    /* USB gamepads all look like one product to the HID side */
    if (Client->Metadata.Gamepad)
    {
        VendorId = GIP_VID_MICROSOFT;
        ProductId = GIP_PID_GAMEPAD;
    }
    else
    {
        VendorId = Client->VendorId;
        ProductId = Client->ProductId;
    }
    KeReleaseSpinLock(&Bus->Lock, Irql);

    WdfDeviceInitSetDeviceType(ChildInit, FILE_DEVICE_UNKNOWN);
    WdfDeviceInitSetExclusive(ChildInit, FALSE);

    Status = GipHidAssignIds(Bus, Index, VendorId, ProductId, ChildInit);
    if (!NT_SUCCESS(Status))
        return Status;

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&Attributes, GIP_HID);
    Attributes.EvtCleanupCallback = GipHidEvtCleanup;

    Status = WdfDeviceCreate(&ChildInit, &Attributes, &Device);
    if (!NT_SUCCESS(Status))
        return Status;

    Hid = GipHidGet(Device);
    Hid->Device = Device;
    Hid->Client = Index;
    Hid->VendorId = VendorId;
    Hid->ProductId = ProductId;

    GipHidSetCapabilities(Device);

    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&QueueConfig, WdfIoQueueDispatchParallel);
    QueueConfig.PowerManaged = WdfFalse;
    QueueConfig.EvtIoInternalDeviceControl = GipHidEvtIoInternal;
    Status = WdfIoQueueCreate(Device, &QueueConfig, WDF_NO_OBJECT_ATTRIBUTES, WDF_NO_HANDLE);
    if (!NT_SUCCESS(Status))
        return Status;

    WDF_IO_QUEUE_CONFIG_INIT(&QueueConfig, WdfIoQueueDispatchManual);
    QueueConfig.PowerManaged = WdfFalse;
    Status = WdfIoQueueCreate(Device, &QueueConfig, WDF_NO_OBJECT_ATTRIBUTES, &Hid->ReadQueue);
    if (!NT_SUCCESS(Status))
        return Status;

    KeAcquireSpinLock(&Bus->Lock, &Irql);
    if (!Client->Metadata.Valid || Client->Metadata.HidLength < GIP_HID_CLASS_SIZE)
    {
        KeReleaseSpinLock(&Bus->Lock, Irql);
        return STATUS_DEVICE_NOT_CONNECTED;
    }

    Hid->DescriptorLength = Client->Metadata.HidLength;
    RtlCopyMemory(Hid->Descriptor, Client->Metadata.Hid, Hid->DescriptorLength);
    Hid->Bus = Bus;
    Client->Hid = Hid;
    KeReleaseSpinLock(&Bus->Lock, Irql);

    return STATUS_SUCCESS;
}

VOID
NTAPI
GipHidAnnounce(
    _In_ PGIP_BUS Bus,
    _In_ UCHAR Index)
{
    GIP_CHILD_ID ChildId;
    NTSTATUS Status;

    /* Descriptions are compared byte for byte, padding included */
    RtlZeroMemory(&ChildId, sizeof(ChildId));
    WDF_CHILD_IDENTIFICATION_DESCRIPTION_HEADER_INIT(&ChildId.Header, sizeof(ChildId));
    ChildId.Bus = Bus;
    ChildId.Client = Index;

    Status = WdfChildListAddOrUpdateChildDescriptionAsPresent(WdfFdoGetDefaultChildList(Bus->Device),
                                                              &ChildId.Header,
                                                              NULL);
    if (!NT_SUCCESS(Status) && Status != STATUS_OBJECT_NAME_EXISTS)
        DPRINT1("Client %u HID child not added 0x%08lx\n", Index, Status);
}

VOID
NTAPI
GipHidWithdraw(
    _In_ PGIP_BUS Bus,
    _In_ UCHAR Index)
{
    GIP_CHILD_ID ChildId;

    /* Descriptions are compared byte for byte, padding included */
    RtlZeroMemory(&ChildId, sizeof(ChildId));
    WDF_CHILD_IDENTIFICATION_DESCRIPTION_HEADER_INIT(&ChildId.Header, sizeof(ChildId));
    ChildId.Bus = Bus;
    ChildId.Client = Index;

    WdfChildListUpdateChildDescriptionAsMissing(WdfFdoGetDefaultChildList(Bus->Device), &ChildId.Header);
}
