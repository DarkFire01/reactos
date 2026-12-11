/*
 * PROJECT:     ReactOS USB Common Class Generic Parent Driver
 * LICENSE:     GPL - See COPYING in the top level directory
 * FILE:        drivers/usb/usbccgp/pdo.c
 * PURPOSE:     Function PDOs: PnP, identification and URB translation
 * PROGRAMMERS:
 *              Michael Martin (michael.martin@reactos.org)
 *              Johannes Anderwald (johannes.anderwald@reactos.org)
 *              Cameron Gutman
 */

#include "usbccgp.h"

#define NDEBUG
#include <debug.h>

#define USBCCGP_ID_CHARS 1024

static IO_COMPLETION_ROUTINE PdoSelectInterfaceCompletion;

/* Identification */

static
NTSTATUS
PdoQueryParentId(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension,
    _In_ BUS_QUERY_ID_TYPE IdType,
    _Outptr_ PWCHAR *Id)
{
    KEVENT Event;
    IO_STATUS_BLOCK IoStatus;
    PIO_STACK_LOCATION IoStack;
    PIRP Irp;
    NTSTATUS Status;

    *Id = NULL;
    KeInitializeEvent(&Event, NotificationEvent, FALSE);
    Irp = IoBuildSynchronousFsdRequest(IRP_MJ_PNP,
                                       FdoExtension->NextDeviceObject,
                                       NULL,
                                       0,
                                       NULL,
                                       &Event,
                                       &IoStatus);
    if (!Irp)
        return STATUS_INSUFFICIENT_RESOURCES;

    Irp->IoStatus.Status = STATUS_NOT_SUPPORTED;
    IoStack = IoGetNextIrpStackLocation(Irp);
    IoStack->MinorFunction = IRP_MN_QUERY_ID;
    IoStack->Parameters.QueryId.IdType = IdType;

    Status = IoCallDriver(FdoExtension->NextDeviceObject, Irp);
    if (Status == STATUS_PENDING)
    {
        KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
        Status = IoStatus.Status;
    }

    if (NT_SUCCESS(Status))
    {
        *Id = (PWCHAR)IoStatus.Information;
        if (!*Id)
            Status = STATUS_UNSUCCESSFUL;
    }

    return Status;
}

/** Appends one string and its terminator to a multi string under construction */
static
VOID
PdoAppendId(
    _Inout_updates_(Capacity) PWCHAR Buffer,
    _In_ SIZE_T Capacity,
    _Inout_ PSIZE_T Used,
    _In_ PCWSTR Text)
{
    SIZE_T Length = wcslen(Text);

    if (*Used + Length + 2 > Capacity)
        return;

    RtlCopyMemory(&Buffer[*Used], Text, Length * sizeof(WCHAR));
    *Used += Length;
    Buffer[*Used] = UNICODE_NULL;
    *Used += 1;
}

/** Appends a callback supplied ID list, which may or may not be double terminated */
static
VOID
PdoAppendCustomIds(
    _Inout_updates_(Capacity) PWCHAR Buffer,
    _In_ SIZE_T Capacity,
    _Inout_ PSIZE_T Used,
    _In_ PUNICODE_STRING Ids)
{
    SIZE_T Chars = Ids->Length / sizeof(WCHAR);
    SIZE_T Index = 0;

    while (Index < Chars && Ids->Buffer[Index])
    {
        PdoAppendId(Buffer, Capacity, Used, &Ids->Buffer[Index]);
        while (Index < Chars && Ids->Buffer[Index])
            Index += 1;
        Index += 1;
    }
}

static
PWCHAR
PdoAllocateIdBuffer(VOID)
{
    PWCHAR Buffer;

    Buffer = ExAllocatePoolWithTag(PagedPool, USBCCGP_ID_CHARS * sizeof(WCHAR), USBCCGP_TAG);
    if (Buffer)
        RtlZeroMemory(Buffer, USBCCGP_ID_CHARS * sizeof(WCHAR));

    return Buffer;
}

static
NTSTATUS
PdoBuildDeviceOrHardwareIds(
    _In_ PPDO_DEVICE_EXTENSION PdoExtension,
    _In_ BUS_QUERY_ID_TYPE IdType,
    _Outptr_ PWCHAR *Result)
{
    PFDO_DEVICE_EXTENSION FdoExtension = PdoExtension->FDODeviceExtension;
    WCHAR Entry[256];
    PWCHAR Parent;
    PWCHAR Current;
    PWCHAR Buffer;
    SIZE_T Used = 0;
    NTSTATUS Status;

    *Result = NULL;
    Status = PdoQueryParentId(FdoExtension, IdType, &Parent);
    if (!NT_SUCCESS(Status))
        return Status;

    Buffer = PdoAllocateIdBuffer();
    if (!Buffer)
    {
        ExFreePool(Parent);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    /* Each parent ID gets the first interface number of the function */
    for (Current = Parent; *Current; Current += wcslen(Current) + 1)
    {
        Status = RtlStringCchPrintfW(Entry,
                                     RTL_NUMBER_OF(Entry),
                                     L"%s&MI_%02x",
                                     Current,
                                     PdoExtension->Function->FirstInterface);
        if (NT_SUCCESS(Status))
            PdoAppendId(Buffer, USBCCGP_ID_CHARS, &Used, Entry);

        if (IdType == BusQueryDeviceID)
            break;
    }

    ExFreePool(Parent);

    if (IdType == BusQueryHardwareIDs && PdoExtension->Function->HardwareId.Length)
        PdoAppendCustomIds(Buffer, USBCCGP_ID_CHARS, &Used, &PdoExtension->Function->HardwareId);

    if (Used == 0)
    {
        ExFreePoolWithTag(Buffer, USBCCGP_TAG);
        return STATUS_UNSUCCESSFUL;
    }

    *Result = Buffer;
    return STATUS_SUCCESS;
}

/** Copies an 8 byte ASCII MS OS ID, dropping trailing padding */
static
BOOLEAN
PdoCopyMsOsId(
    _Out_writes_(9) PCHAR Out,
    _In_reads_(8) PUCHAR In)
{
    ULONG Index;

    for (Index = 0; Index < 8 && In[Index]; Index += 1)
        Out[Index] = (CHAR)In[Index];
    Out[Index] = ANSI_NULL;
    return Index != 0;
}

static
NTSTATUS
PdoBuildCompatibleIds(
    _In_ PPDO_DEVICE_EXTENSION PdoExtension,
    _Outptr_ PWCHAR *Result)
{
    PFDO_DEVICE_EXTENSION FdoExtension = PdoExtension->FDODeviceExtension;
    PUSBCCGP_FUNCTION Function = PdoExtension->Function;
    PUSB_INTERFACE_DESCRIPTOR First = Function->InterfaceDescriptorList[0];
    WCHAR Entry[96];
    CHAR CompatId[9];
    CHAR SubCompatId[9];
    PUCHAR Record;
    PWCHAR Buffer;
    SIZE_T Used = 0;
    ULONG Count;
    ULONG Index;
    USHORT Vendor = PdoExtension->DeviceDescriptor.idVendor;
    UCHAR Class = First->bInterfaceClass;
    UCHAR SubClass = First->bInterfaceSubClass;
    UCHAR Protocol = First->bInterfaceProtocol;

    *Result = NULL;
    Buffer = PdoAllocateIdBuffer();
    if (!Buffer)
        return STATUS_INSUFFICIENT_RESOURCES;

    /* MS OS extended compat ID record for the first interface of this function */
    if (FdoExtension->CompatIdDescriptor)
    {
        Count = FdoExtension->CompatIdDescriptor[8];
        for (Index = 0; Index < Count; Index += 1)
        {
            Record = FdoExtension->CompatIdDescriptor + 16 + Index * 24;
            if (Record[0] != Function->FirstInterface)
                continue;

            if (!PdoCopyMsOsId(CompatId, &Record[2]))
                break;

            if (PdoCopyMsOsId(SubCompatId, &Record[10]))
            {
                RtlStringCchPrintfW(Entry, RTL_NUMBER_OF(Entry), L"USB\\MS_COMP_%S&MS_SUBCOMP_%S", CompatId, SubCompatId);
                PdoAppendId(Buffer, USBCCGP_ID_CHARS, &Used, Entry);
            }

            RtlStringCchPrintfW(Entry, RTL_NUMBER_OF(Entry), L"USB\\MS_COMP_%S", CompatId);
            PdoAppendId(Buffer, USBCCGP_ID_CHARS, &Used, Entry);
            break;
        }
    }

    if (Function->Association)
    {
        Class = Function->Association->bFunctionClass;
        SubClass = Function->Association->bFunctionSubClass;
        Protocol = Function->Association->bFunctionProtocol;
    }

    RtlStringCchPrintfW(Entry, RTL_NUMBER_OF(Entry), L"USB\\COMPAT_VID_%04x&Class_%02x&SubClass_%02x&Prot_%02x",
                        Vendor, Class, SubClass, Protocol);
    PdoAppendId(Buffer, USBCCGP_ID_CHARS, &Used, Entry);
    RtlStringCchPrintfW(Entry, RTL_NUMBER_OF(Entry), L"USB\\COMPAT_VID_%04x&Class_%02x&SubClass_%02x",
                        Vendor, Class, SubClass);
    PdoAppendId(Buffer, USBCCGP_ID_CHARS, &Used, Entry);
    RtlStringCchPrintfW(Entry, RTL_NUMBER_OF(Entry), L"USB\\COMPAT_VID_%04x&Class_%02x", Vendor, Class);
    PdoAppendId(Buffer, USBCCGP_ID_CHARS, &Used, Entry);
    RtlStringCchPrintfW(Entry, RTL_NUMBER_OF(Entry), L"USB\\Class_%02x&SubClass_%02x&Prot_%02x", Class, SubClass, Protocol);
    PdoAppendId(Buffer, USBCCGP_ID_CHARS, &Used, Entry);
    RtlStringCchPrintfW(Entry, RTL_NUMBER_OF(Entry), L"USB\\Class_%02x&SubClass_%02x", Class, SubClass);
    PdoAppendId(Buffer, USBCCGP_ID_CHARS, &Used, Entry);
    RtlStringCchPrintfW(Entry, RTL_NUMBER_OF(Entry), L"USB\\Class_%02x", Class);
    PdoAppendId(Buffer, USBCCGP_ID_CHARS, &Used, Entry);

    if (Function->CompatibleId.Length)
        PdoAppendCustomIds(Buffer, USBCCGP_ID_CHARS, &Used, &Function->CompatibleId);

    *Result = Buffer;
    return STATUS_SUCCESS;
}

static
NTSTATUS
PdoHandleQueryId(
    _In_ PPDO_DEVICE_EXTENSION PdoExtension,
    _In_ PIRP Irp)
{
    PIO_STACK_LOCATION IoStack = IoGetCurrentIrpStackLocation(Irp);
    PWCHAR Buffer = NULL;
    NTSTATUS Status;

    switch (IoStack->Parameters.QueryId.IdType)
    {
        case BusQueryDeviceID:
        case BusQueryHardwareIDs:
            Status = PdoBuildDeviceOrHardwareIds(PdoExtension, IoStack->Parameters.QueryId.IdType, &Buffer);
            break;

        case BusQueryCompatibleIDs:
            Status = PdoBuildCompatibleIds(PdoExtension, &Buffer);
            break;

        case BusQueryInstanceID:
            Buffer = ExAllocatePoolWithTag(PagedPool, 5 * sizeof(WCHAR), USBCCGP_TAG);
            if (!Buffer)
                return STATUS_INSUFFICIENT_RESOURCES;

            Status = RtlStringCchPrintfW(Buffer, 5, L"%04x", PdoExtension->Function->FirstInterface);
            break;

        default:
            return Irp->IoStatus.Status;
    }

    if (NT_SUCCESS(Status))
        Irp->IoStatus.Information = (ULONG_PTR)Buffer;
    else if (Buffer)
        ExFreePoolWithTag(Buffer, USBCCGP_TAG);

    return Status;
}

static
NTSTATUS
PdoReadGenericCompositeString(
    _Out_ PUNICODE_STRING Text)
{
    RTL_QUERY_REGISTRY_TABLE Table[2];

    RtlInitUnicodeString(Text, NULL);
    RtlZeroMemory(Table, sizeof(Table));
    Table[0].Flags = RTL_QUERY_REGISTRY_DIRECT | RTL_QUERY_REGISTRY_REQUIRED;
    Table[0].Name = L"GenericCompositeUSBDeviceString";
    Table[0].EntryContext = Text;

    return RtlQueryRegistryValues(RTL_REGISTRY_CONTROL, L"usbflags", Table, NULL, NULL);
}

static
NTSTATUS
PdoStringFromDescriptor(
    _In_ PUSB_STRING_DESCRIPTOR Descriptor,
    _Outptr_ PWCHAR *Result)
{
    ULONG Chars = (Descriptor->bLength - 2) / sizeof(WCHAR);
    PWCHAR Buffer;

    Buffer = ExAllocatePoolWithTag(PagedPool, (Chars + 1) * sizeof(WCHAR), USBCCGP_TAG);
    if (!Buffer)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlCopyMemory(Buffer, Descriptor->bString, Chars * sizeof(WCHAR));
    Buffer[Chars] = UNICODE_NULL;
    *Result = Buffer;
    return STATUS_SUCCESS;
}

static
NTSTATUS
PdoStringFromUnicode(
    _In_ PCUNICODE_STRING Source,
    _Outptr_ PWCHAR *Result)
{
    PWCHAR Buffer;

    Buffer = ExAllocatePoolWithTag(PagedPool, Source->Length + sizeof(WCHAR), USBCCGP_TAG);
    if (!Buffer)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlCopyMemory(Buffer, Source->Buffer, Source->Length);
    Buffer[Source->Length / sizeof(WCHAR)] = UNICODE_NULL;
    *Result = Buffer;
    return STATUS_SUCCESS;
}

static
NTSTATUS
PdoQueryDescription(
    _In_ PPDO_DEVICE_EXTENSION PdoExtension,
    _In_ LCID LocaleId,
    _Outptr_ PWCHAR *Result)
{
    PFDO_DEVICE_EXTENSION FdoExtension = PdoExtension->FDODeviceExtension;
    PUSBCCGP_FUNCTION Function = PdoExtension->Function;
    PUSB_STRING_DESCRIPTOR Descriptor;
    UNICODE_STRING Generic;
    USHORT LanguageId;
    UCHAR Index;
    NTSTATUS Status;

    if (Function->FunctionDescription.Length)
        return PdoStringFromUnicode(&Function->FunctionDescription, Result);

    LanguageId = (USHORT)(LocaleId >> 16);
    if (LanguageId == 0)
        LanguageId = 0x0409;

    Index = Function->InterfaceDescriptorList[0]->iInterface;
    if (Function->Association && Function->Association->iFunction)
        Index = Function->Association->iFunction;

    Status = UsbcGetStringDescriptor(FdoExtension, Index, LanguageId, &Descriptor);
    if (NT_SUCCESS(Status))
    {
        Status = PdoStringFromDescriptor(Descriptor, Result);
        ExFreePoolWithTag(Descriptor, USBCCGP_TAG);
        return Status;
    }

    if (NT_SUCCESS(PdoReadGenericCompositeString(&Generic)))
    {
        Status = PdoStringFromUnicode(&Generic, Result);
        RtlFreeUnicodeString(&Generic);
        return Status;
    }

    Status = UsbcGetStringDescriptor(FdoExtension,
                                     PdoExtension->DeviceDescriptor.iProduct,
                                     LanguageId,
                                     &Descriptor);
    if (NT_SUCCESS(Status))
    {
        Status = PdoStringFromDescriptor(Descriptor, Result);
        ExFreePoolWithTag(Descriptor, USBCCGP_TAG);
    }

    return Status;
}

static
NTSTATUS
PdoQueryLocation(
    _In_ PPDO_DEVICE_EXTENSION PdoExtension,
    _Outptr_ PWCHAR *Result)
{
    USB_TOPOLOGY_ADDRESS Topology;
    PWCHAR Buffer;
    NTSTATUS Status;

    RtlZeroMemory(&Topology, sizeof(Topology));
    Status = UsbcSendInternalIoctl(PdoExtension->FDODeviceExtension,
                                   IOCTL_INTERNAL_USB_GET_TOPOLOGY_ADDRESS,
                                   &Topology);
    if (!NT_SUCCESS(Status))
        return Status;

    Buffer = ExAllocatePoolWithTag(PagedPool, 64 * sizeof(WCHAR), USBCCGP_TAG);
    if (!Buffer)
        return STATUS_INSUFFICIENT_RESOURCES;

    Status = RtlStringCchPrintfW(Buffer,
                                 64,
                                 L"%4.4x.%4.4x.%4.4x.%3.3d.%3.3d.%3.3d.%3.3d.%3.3d.%3.3d",
                                 Topology.PciBusNumber,
                                 Topology.PciDeviceNumber,
                                 Topology.PciFunctionNumber,
                                 Topology.RootHubPortNumber,
                                 Topology.HubPortNumber[0],
                                 Topology.HubPortNumber[1],
                                 Topology.HubPortNumber[2],
                                 Topology.HubPortNumber[3],
                                 Topology.HubPortNumber[4]);
    if (!NT_SUCCESS(Status))
    {
        ExFreePoolWithTag(Buffer, USBCCGP_TAG);
        return Status;
    }

    *Result = Buffer;
    return STATUS_SUCCESS;
}

static
NTSTATUS
PdoHandleQueryDeviceText(
    _In_ PPDO_DEVICE_EXTENSION PdoExtension,
    _In_ PIRP Irp)
{
    PIO_STACK_LOCATION IoStack = IoGetCurrentIrpStackLocation(Irp);
    PWCHAR Text = NULL;
    NTSTATUS Status;

    switch (IoStack->Parameters.QueryDeviceText.DeviceTextType)
    {
        case DeviceTextDescription:
            Status = PdoQueryDescription(PdoExtension, IoStack->Parameters.QueryDeviceText.LocaleId, &Text);
            break;

        case DeviceTextLocationInformation:
            Status = PdoQueryLocation(PdoExtension, &Text);
            break;

        default:
            return Irp->IoStatus.Status;
    }

    /* Nothing found leaves the request as it came in */
    if (!NT_SUCCESS(Status))
        return Irp->IoStatus.Status;

    Irp->IoStatus.Information = (ULONG_PTR)Text;
    return STATUS_SUCCESS;
}

/* Location interface */

static
VOID
NTAPI
PdoLocationReference(
    _In_ PVOID Context)
{
    UNREFERENCED_PARAMETER(Context);
}

static
NTSTATUS
NTAPI
PdoGetLocationStrings(
    _Inout_opt_ PVOID Context,
    _Outptr_ PZZWSTR *LocationStrings)
{
    PPDO_DEVICE_EXTENSION PdoExtension = Context;
    PWCHAR Buffer;
    PWCHAR End;
    SIZE_T Remaining;
    SIZE_T Chars;
    NTSTATUS Status;

    *LocationStrings = NULL;

    /* The first function also carries the parent's port location */
    Chars = PdoExtension->FunctionIndex == 0 ? 22 : 12;
    Buffer = ExAllocatePoolWithTag(PagedPool, Chars * sizeof(WCHAR), USBCCGP_TAG);
    if (!Buffer)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlZeroMemory(Buffer, Chars * sizeof(WCHAR));
    Status = RtlStringCchPrintfExW(Buffer,
                                   Chars,
                                   &End,
                                   &Remaining,
                                   STRSAFE_FILL_BEHIND_NULL,
                                   L"USBMI(%d)",
                                   PdoExtension->FunctionIndex);
    if (NT_SUCCESS(Status) && PdoExtension->FunctionIndex == 0)
    {
        Status = RtlStringCchPrintfExW(End + 1,
                                       Remaining - 1,
                                       NULL,
                                       NULL,
                                       STRSAFE_FILL_BEHIND_NULL,
                                       L"USB(%d)",
                                       PdoExtension->FDODeviceExtension->Capabilities.Address);
    }

    if (!NT_SUCCESS(Status))
    {
        ExFreePoolWithTag(Buffer, USBCCGP_TAG);
        return Status;
    }

    *LocationStrings = Buffer;
    return STATUS_SUCCESS;
}

static
NTSTATUS
PdoHandleQueryInterface(
    _In_ PPDO_DEVICE_EXTENSION PdoExtension,
    _In_ PIRP Irp)
{
    PFDO_DEVICE_EXTENSION FdoExtension = PdoExtension->FDODeviceExtension;
    PIO_STACK_LOCATION IoStack = IoGetCurrentIrpStackLocation(Irp);
    PPNP_LOCATION_INTERFACE Location;

    if (IsEqualGUID(IoStack->Parameters.QueryInterface.InterfaceType, &GUID_PNP_LOCATION_INTERFACE))
    {
        if (IoStack->Parameters.QueryInterface.Size < sizeof(*Location) ||
            IoStack->Parameters.QueryInterface.Version == 0)
        {
            return UsbcCompleteIrp(FdoExtension, Irp, Irp->IoStatus.Status);
        }

        Location = (PPNP_LOCATION_INTERFACE)IoStack->Parameters.QueryInterface.Interface;
        Location->Size = sizeof(*Location);
        Location->Version = 1;
        Location->Context = PdoExtension;
        Location->InterfaceReference = PdoLocationReference;
        Location->InterfaceDereference = PdoLocationReference;
        Location->GetLocationString = PdoGetLocationStrings;
        return UsbcCompleteIrp(FdoExtension, Irp, STATUS_SUCCESS);
    }

    /* No D3cold support at this level */
    if (IsEqualGUID(IoStack->Parameters.QueryInterface.InterfaceType, &GUID_D3COLD_SUPPORT_INTERFACE))
        return UsbcCompleteIrp(FdoExtension, Irp, Irp->IoStatus.Status);

    /* USBDI and the rest come from the hub through the parent stack */
    return UsbcForwardIrp(FdoExtension, FdoExtension->Common.Self, Irp);
}

static
NTSTATUS
PdoHandleQueryCapabilities(
    _In_ PPDO_DEVICE_EXTENSION PdoExtension,
    _In_ PIRP Irp)
{
    PFDO_DEVICE_EXTENSION FdoExtension = PdoExtension->FDODeviceExtension;
    PIO_STACK_LOCATION IoStack = IoGetCurrentIrpStackLocation(Irp);
    PDEVICE_CAPABILITIES Caps = IoStack->Parameters.DeviceCapabilities.Capabilities;
    USHORT Size = Caps->Size;
    USHORT Version = Caps->Version;

    RtlCopyMemory(Caps, &FdoExtension->Capabilities, min(Size, sizeof(*Caps)));
    Caps->Size = Size;
    Caps->Version = Version;

    /* Functions are not removable on their own and their IDs are only unique below the parent */
    Caps->Removable = FALSE;
    Caps->UniqueID = FALSE;
    Caps->RawDeviceOK = FALSE;
    Caps->Address = FdoExtension->Capabilities.Address + PdoExtension->Function->FirstInterface;
    return STATUS_SUCCESS;
}

static
NTSTATUS
PdoHandleUsageNotification(
    _In_ PPDO_DEVICE_EXTENSION PdoExtension,
    _In_ PIRP Irp)
{
    PFDO_DEVICE_EXTENSION FdoExtension = PdoExtension->FDODeviceExtension;
    PIO_STACK_LOCATION IoStack = IoGetCurrentIrpStackLocation(Irp);
    PIO_STACK_LOCATION NextStack;
    PDEVICE_OBJECT Top;
    IO_STATUS_BLOCK IoStatus;
    KEVENT Event;
    PIRP NewIrp;
    NTSTATUS Status;

    /* The parent stack must agree before a function joins a special path */
    Top = IoGetAttachedDeviceReference(FdoExtension->PhysicalDeviceObject);
    KeInitializeEvent(&Event, NotificationEvent, FALSE);
    NewIrp = IoBuildSynchronousFsdRequest(IRP_MJ_PNP, Top, NULL, 0, NULL, &Event, &IoStatus);
    if (!NewIrp)
    {
        ObDereferenceObject(Top);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    NewIrp->IoStatus.Status = STATUS_NOT_SUPPORTED;
    NextStack = IoGetNextIrpStackLocation(NewIrp);
    NextStack->MinorFunction = IRP_MN_DEVICE_USAGE_NOTIFICATION;
    NextStack->Parameters.UsageNotification = IoStack->Parameters.UsageNotification;

    Status = IoCallDriver(Top, NewIrp);
    if (Status == STATUS_PENDING)
    {
        KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
        Status = IoStatus.Status;
    }
    ObDereferenceObject(Top);

    if (NT_SUCCESS(Status) && IoStack->Parameters.UsageNotification.Type == DeviceUsageTypePaging)
    {
        if (IoStack->Parameters.UsageNotification.InPath)
        {
            if (InterlockedIncrement(&PdoExtension->PagingCount) == 1)
                PdoExtension->Common.Self->Flags &= ~DO_POWER_PAGABLE;
        }
        else
        {
            if (InterlockedDecrement(&PdoExtension->PagingCount) == 0)
                PdoExtension->Common.Self->Flags |= DO_POWER_PAGABLE;
        }
    }

    return Status;
}

static
NTSTATUS
PDO_HandlePnp(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp)
{
    PPDO_DEVICE_EXTENSION PdoExtension = DeviceObject->DeviceExtension;
    PFDO_DEVICE_EXTENSION FdoExtension = PdoExtension->FDODeviceExtension;
    PIO_STACK_LOCATION IoStack = IoGetCurrentIrpStackLocation(Irp);
    PDEVICE_RELATIONS Relations;
    PPNP_BUS_INFORMATION BusInfo;
    NTSTATUS Status;

    switch (IoStack->MinorFunction)
    {
        case IRP_MN_START_DEVICE:
            UsbcCancelParentIdle(FdoExtension);
            PdoExtension->Common.PnpState = UsbcStateStarted;
            PdoExtension->Common.DevicePowerState = PowerDeviceD0;
            Status = STATUS_SUCCESS;
            break;

        case IRP_MN_QUERY_REMOVE_DEVICE:
        case IRP_MN_CANCEL_REMOVE_DEVICE:
        case IRP_MN_QUERY_STOP_DEVICE:
        case IRP_MN_CANCEL_STOP_DEVICE:
        case IRP_MN_QUERY_RESOURCE_REQUIREMENTS:
            Status = STATUS_SUCCESS;
            break;

        case IRP_MN_STOP_DEVICE:
            if (PdoExtension->Common.PnpState == UsbcStateStarted)
                PdoExtension->Common.PnpState = UsbcStateStopped;
            Status = STATUS_SUCCESS;
            break;

        case IRP_MN_REMOVE_DEVICE:
            /* The PDO lives on until the parent goes away */
            PdoExtension->Common.PnpState = UsbcStateRemoved;
            UsbcCompletePdoIdleIrp(PdoExtension, STATUS_CANCELLED);
            UsbcCompletePdoWaitWakeIrp(PdoExtension, STATUS_CANCELLED);
            UsbcCheckParentIdle(FdoExtension);
            Status = STATUS_SUCCESS;
            break;

        case IRP_MN_SURPRISE_REMOVAL:
            PdoExtension->Common.PnpState = UsbcStateSurpriseRemoved;
            Status = STATUS_SUCCESS;
            break;

        case IRP_MN_QUERY_DEVICE_RELATIONS:
            if (IoStack->Parameters.QueryDeviceRelations.Type != TargetDeviceRelation)
            {
                Status = Irp->IoStatus.Status;
                break;
            }

            Relations = ExAllocatePoolWithTag(PagedPool, sizeof(*Relations), USBCCGP_TAG);
            if (!Relations)
            {
                Status = STATUS_INSUFFICIENT_RESOURCES;
                break;
            }

            ObReferenceObject(DeviceObject);
            Relations->Count = 1;
            Relations->Objects[0] = DeviceObject;
            Irp->IoStatus.Information = (ULONG_PTR)Relations;
            Status = STATUS_SUCCESS;
            break;

        case IRP_MN_QUERY_INTERFACE:
            return PdoHandleQueryInterface(PdoExtension, Irp);

        case IRP_MN_QUERY_CAPABILITIES:
            Status = PdoHandleQueryCapabilities(PdoExtension, Irp);
            break;

        case IRP_MN_QUERY_DEVICE_TEXT:
            Status = PdoHandleQueryDeviceText(PdoExtension, Irp);
            break;

        case IRP_MN_QUERY_ID:
            Status = PdoHandleQueryId(PdoExtension, Irp);
            break;

        case IRP_MN_QUERY_PNP_DEVICE_STATE:
            if (PdoExtension->Common.PnpState == UsbcStateStartFailed)
                Irp->IoStatus.Information |= PNP_DEVICE_FAILED;
            else if (PdoExtension->Common.PnpState == UsbcStateStopped)
                Irp->IoStatus.Information |= PNP_DEVICE_DISABLED;
            else if (PdoExtension->Common.PnpState == UsbcStateRemoved)
                Irp->IoStatus.Information |= PNP_DEVICE_REMOVED;
            Status = STATUS_SUCCESS;
            break;

        case IRP_MN_QUERY_BUS_INFORMATION:
            BusInfo = ExAllocatePoolWithTag(PagedPool, sizeof(*BusInfo), USBCCGP_TAG);
            if (!BusInfo)
            {
                Status = STATUS_INSUFFICIENT_RESOURCES;
                break;
            }

            BusInfo->BusTypeGuid = GUID_BUS_TYPE_USB;
            BusInfo->LegacyBusType = PNPBus;
            BusInfo->BusNumber = 0;
            Irp->IoStatus.Information = (ULONG_PTR)BusInfo;
            Status = STATUS_SUCCESS;
            break;

        case IRP_MN_DEVICE_USAGE_NOTIFICATION:
            Status = PdoHandleUsageNotification(PdoExtension, Irp);
            break;

        default:
            Status = Irp->IoStatus.Status;
            break;
    }

    return UsbcCompleteIrp(FdoExtension, Irp, Status);
}

/* URB translation */

static
PVOID
PdoMapTransferBuffer(
    _In_opt_ PVOID Buffer,
    _In_opt_ PMDL Mdl)
{
    if (Buffer)
        return Buffer;

    if (Mdl)
        return MmGetSystemAddressForMdlSafe(Mdl, NormalPagePriority);

    return NULL;
}

/** Span of descriptors that belong to one interface, all alternate settings included */
static
ULONG
PdoInterfaceSpan(
    _In_ PUSB_CONFIGURATION_DESCRIPTOR Configuration,
    _In_ PUSB_INTERFACE_DESCRIPTOR Interface,
    _Out_writes_bytes_opt_(Space) PUCHAR Out,
    _In_ ULONG Space)
{
    PUCHAR Current = (PUCHAR)Interface;
    PUCHAR End = (PUCHAR)Configuration + Configuration->wTotalLength;
    ULONG Total = 0;

    while (Current + 2 <= End && Current[0] >= 2)
    {
        if (Current != (PUCHAR)Interface &&
            Current[1] == USB_INTERFACE_DESCRIPTOR_TYPE &&
            Current[2] != Interface->bInterfaceNumber)
        {
            break;
        }

        /* Association descriptors would describe interfaces this child does not see */
        if (Current[1] != USB_INTERFACE_ASSOCIATION_DESCRIPTOR_TYPE)
        {
            if (Out)
            {
                if (Total + Current[0] > Space)
                    break;
                RtlCopyMemory(Out + Total, Current, Current[0]);
            }
            Total += Current[0];
        }

        Current += Current[0];
    }

    return Total;
}

static
NTSTATUS
PdoBuildConfigurationDescriptor(
    _In_ PPDO_DEVICE_EXTENSION PdoExtension,
    _Out_writes_bytes_opt_(Length) PVOID Buffer,
    _In_ ULONG Length,
    _Out_ PULONG Transferred)
{
    PUSB_CONFIGURATION_DESCRIPTOR Configuration = PdoExtension->FDODeviceExtension->ConfigurationDescriptor;
    PUSBCCGP_FUNCTION Function = PdoExtension->Function;
    PUSB_CONFIGURATION_DESCRIPTOR Built;
    ULONG Total = sizeof(USB_CONFIGURATION_DESCRIPTOR);
    ULONG Offset;
    ULONG Index;

    *Transferred = 0;
    if (!Buffer || Length < sizeof(USB_CONFIGURATION_DESCRIPTOR))
        return STATUS_INVALID_BUFFER_SIZE;

    for (Index = 0; Index < Function->NumberOfInterfaces; Index += 1)
        Total += PdoInterfaceSpan(Configuration, Function->InterfaceDescriptorList[Index], NULL, 0);

    Built = ExAllocatePoolWithTag(NonPagedPool, Total, USBCCGP_TAG);
    if (!Built)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlCopyMemory(Built, Configuration, sizeof(USB_CONFIGURATION_DESCRIPTOR));
    Offset = sizeof(USB_CONFIGURATION_DESCRIPTOR);
    for (Index = 0; Index < Function->NumberOfInterfaces; Index += 1)
    {
        Offset += PdoInterfaceSpan(Configuration,
                                   Function->InterfaceDescriptorList[Index],
                                   (PUCHAR)Built + Offset,
                                   Total - Offset);
    }

    /* The child sees a configuration made only of its own interfaces */
    Built->bLength = sizeof(USB_CONFIGURATION_DESCRIPTOR);
    Built->wTotalLength = (USHORT)Offset;
    Built->bNumInterfaces = Function->NumberOfInterfaces;

    *Transferred = min(Length, Offset);
    RtlCopyMemory(Buffer, Built, *Transferred);
    ExFreePoolWithTag(Built, USBCCGP_TAG);
    return STATUS_SUCCESS;
}

static
USBD_STATUS
PdoUrbStatusFromNt(
    _In_ NTSTATUS Status)
{
    if (NT_SUCCESS(Status))
        return USBD_STATUS_SUCCESS;
    if (Status == STATUS_INVALID_PARAMETER)
        return USBD_STATUS_INVALID_PARAMETER;
    if (Status == STATUS_PENDING)
        return USBD_STATUS_PENDING;
    return USBCCGP_URB_STATUS_FAILED;
}

/** Selects an alternate setting on behalf of a child that asked through select configuration */
static
NTSTATUS
PdoSendSelectInterface(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension,
    _Inout_ PUSBD_INTERFACE_INFORMATION Info)
{
    PURB Urb;
    ULONG UrbLength;
    NTSTATUS Status;

    UrbLength = FIELD_OFFSET(struct _URB_SELECT_INTERFACE, Interface) + Info->Length;
    Urb = ExAllocatePoolWithTag(NonPagedPool, UrbLength, USBCCGP_TAG);
    if (!Urb)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlZeroMemory(Urb, UrbLength);
    Urb->UrbHeader.Length = (USHORT)UrbLength;
    Urb->UrbHeader.Function = URB_FUNCTION_SELECT_INTERFACE;
    Urb->UrbSelectInterface.ConfigurationHandle = FdoExtension->ConfigurationHandle;
    RtlCopyMemory(&Urb->UrbSelectInterface.Interface, Info, Info->Length);

    Status = UsbcSubmitUrb(FdoExtension, Urb);
    if (NT_SUCCESS(Status) && !USBD_SUCCESS(Urb->UrbHeader.Status))
        Status = STATUS_UNSUCCESSFUL;

    if (NT_SUCCESS(Status))
    {
        UsbcStoreInterfaceInfo(FdoExtension, &Urb->UrbSelectInterface.Interface);
        RtlCopyMemory(Info, &Urb->UrbSelectInterface.Interface, Info->Length);
    }

    ExFreePoolWithTag(Urb, USBCCGP_TAG);
    return Status;
}

/** Returns a copy of the interface as the parent configured it */
static
PUSBD_INTERFACE_INFORMATION
PdoCopyCurrentInterface(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension,
    _In_ UCHAR InterfaceNumber)
{
    PUSBD_INTERFACE_LIST_ENTRY Entry;
    PUSBD_INTERFACE_INFORMATION Copy = NULL;
    KIRQL OldIrql;

    Entry = UsbcFindInterfaceEntry(FdoExtension, InterfaceNumber);
    if (!Entry)
        return NULL;

    KeAcquireSpinLock(&FdoExtension->Lock, &OldIrql);
    if (Entry->Interface)
    {
        Copy = ExAllocatePoolWithTag(NonPagedPool, Entry->Interface->Length, USBCCGP_TAG);
        if (Copy)
            RtlCopyMemory(Copy, Entry->Interface, Entry->Interface->Length);
    }
    KeReleaseSpinLock(&FdoExtension->Lock, OldIrql);

    return Copy;
}

static
BOOLEAN
PdoFunctionOwnsInterface(
    _In_ PUSBCCGP_FUNCTION Function,
    _In_ UCHAR InterfaceNumber)
{
    ULONG Index;

    for (Index = 0; Index < Function->NumberOfInterfaces; Index += 1)
    {
        if (Function->InterfaceDescriptorList[Index]->bInterfaceNumber == InterfaceNumber)
            return TRUE;
    }

    return FALSE;
}

/** The device stays configured; a child select configuration only hands out its pipes */
static
NTSTATUS
PdoSelectConfiguration(
    _In_ PPDO_DEVICE_EXTENSION PdoExtension,
    _In_ PIRP Irp,
    _Inout_ PURB Urb)
{
    PFDO_DEVICE_EXTENSION FdoExtension = PdoExtension->FDODeviceExtension;
    PUSBCCGP_FUNCTION Function = PdoExtension->Function;
    PUSBD_INTERFACE_INFORMATION Info;
    PUSBD_INTERFACE_INFORMATION Current;
    PUCHAR End;
    ULONG Index;
    ULONG Pipe;
    USHORT Length;
    BOOLEAN Reselect;
    NTSTATUS Status = STATUS_SUCCESS;

    if (!Urb->UrbSelectConfiguration.ConfigurationDescriptor)
        goto Done;

    if (Urb->UrbHeader.Length < sizeof(struct _URB_SELECT_CONFIGURATION))
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Done;
    }

    End = (PUCHAR)Urb + Urb->UrbHeader.Length;
    Info = &Urb->UrbSelectConfiguration.Interface;

    for (Index = 0; Index < Function->NumberOfInterfaces && (PUCHAR)Info < End; Index += 1)
    {
        Length = Info->Length;
        if (Length < FIELD_OFFSET(USBD_INTERFACE_INFORMATION, Pipes) ||
            (PUCHAR)Info + Length > End ||
            !PdoFunctionOwnsInterface(Function, Info->InterfaceNumber))
        {
            Status = STATUS_INVALID_PARAMETER;
            break;
        }

        Current = PdoCopyCurrentInterface(FdoExtension, Info->InterfaceNumber);
        if (!Current)
        {
            Status = STATUS_INSUFFICIENT_RESOURCES;
            break;
        }

        /* A different alternate setting or pipe flags need a real select interface */
        Reselect = (Info->AlternateSetting != Current->AlternateSetting);
        for (Pipe = 0; !Reselect && Pipe < Info->NumberOfPipes; Pipe += 1)
        {
            if (FIELD_OFFSET(USBD_INTERFACE_INFORMATION, Pipes[Pipe + 1]) > Length)
                break;
            if (Info->Pipes[Pipe].PipeFlags & USBD_PF_CHANGE_MAX_PACKET)
                Reselect = TRUE;
        }

        if (Reselect)
        {
            Status = PdoSendSelectInterface(FdoExtension, Info);
        }
        else if (Length >= Current->Length)
        {
            RtlCopyMemory(Info, Current, Current->Length);
        }
        else
        {
            Status = STATUS_INVALID_PARAMETER;
        }

        ExFreePoolWithTag(Current, USBCCGP_TAG);
        if (!NT_SUCCESS(Status))
            break;

        Info = (PUSBD_INTERFACE_INFORMATION)((PUCHAR)Info + Length);
    }

Done:
    if (NT_SUCCESS(Status))
        Urb->UrbSelectConfiguration.ConfigurationHandle = FdoExtension->ConfigurationHandle;

    Urb->UrbHeader.Status = PdoUrbStatusFromNt(Status);
    return UsbcCompleteIrp(FdoExtension, Irp, Status);
}

static
NTSTATUS
NTAPI
PdoSelectInterfaceCompletion(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_opt_ PVOID Context)
{
    PPDO_DEVICE_EXTENSION PdoExtension = Context;
    PFDO_DEVICE_EXTENSION FdoExtension = PdoExtension->FDODeviceExtension;
    PURB Urb;

    UNREFERENCED_PARAMETER(DeviceObject);

    if (Irp->PendingReturned)
        IoMarkIrpPending(Irp);

    /* Later select configuration calls must report the setting now active */
    if (NT_SUCCESS(Irp->IoStatus.Status))
    {
        Urb = IoGetCurrentIrpStackLocation(Irp)->Parameters.Others.Argument1;
        UsbcStoreInterfaceInfo(FdoExtension, &Urb->UrbSelectInterface.Interface);
    }

    IoReleaseRemoveLock(&FdoExtension->RemoveLock, Irp);
    return STATUS_CONTINUE_COMPLETION;
}

static
NTSTATUS
PdoHandleUrb(
    _In_ PPDO_DEVICE_EXTENSION PdoExtension,
    _In_ PIRP Irp)
{
    PFDO_DEVICE_EXTENSION FdoExtension = PdoExtension->FDODeviceExtension;
    PIO_STACK_LOCATION IoStack = IoGetCurrentIrpStackLocation(Irp);
    PURB Urb = IoStack->Parameters.Others.Argument1;
    struct _URB_CONTROL_DESCRIPTOR_REQUEST *Request;
    PVOID Buffer;
    ULONG Transferred;
    NTSTATUS Status;

    if (!Urb)
        return UsbcCompleteIrp(FdoExtension, Irp, STATUS_INVALID_PARAMETER);

    if (FdoExtension->Common.PnpState == UsbcStateStopPending ||
        FdoExtension->Common.PnpState == UsbcStateStopped)
    {
        return UsbcCompleteIrp(FdoExtension, Irp, STATUS_INVALID_DEVICE_STATE);
    }

    switch (Urb->UrbHeader.Function)
    {
        case URB_FUNCTION_SELECT_CONFIGURATION:
            return PdoSelectConfiguration(PdoExtension, Irp, Urb);

        case URB_FUNCTION_SELECT_INTERFACE:
            IoCopyCurrentIrpStackLocationToNext(Irp);
            IoSetCompletionRoutine(Irp, PdoSelectInterfaceCompletion, PdoExtension, TRUE, TRUE, TRUE);
            return IoCallDriver(FdoExtension->NextDeviceObject, Irp);

        case URB_FUNCTION_GET_DESCRIPTOR_FROM_DEVICE:
            Request = &Urb->UrbControlDescriptorRequest;
            Buffer = PdoMapTransferBuffer(Request->TransferBuffer, Request->TransferBufferMDL);

            if (Request->DescriptorType == USB_DEVICE_DESCRIPTOR_TYPE)
            {
                if (!Buffer || Request->TransferBufferLength < sizeof(USB_DEVICE_DESCRIPTOR))
                {
                    Status = STATUS_INVALID_BUFFER_SIZE;
                }
                else
                {
                    RtlCopyMemory(Buffer, &PdoExtension->DeviceDescriptor, sizeof(USB_DEVICE_DESCRIPTOR));
                    Status = STATUS_SUCCESS;
                }

                Request->TransferBufferLength = sizeof(USB_DEVICE_DESCRIPTOR);
                Urb->UrbHeader.Status = PdoUrbStatusFromNt(Status);
                return UsbcCompleteIrp(FdoExtension, Irp, Status);
            }

            if (Request->DescriptorType == USB_CONFIGURATION_DESCRIPTOR_TYPE)
            {
                Status = PdoBuildConfigurationDescriptor(PdoExtension,
                                                         Buffer,
                                                         Request->TransferBufferLength,
                                                         &Transferred);
                Request->TransferBufferLength = Transferred;
                Urb->UrbHeader.Status = PdoUrbStatusFromNt(Status);
                return UsbcCompleteIrp(FdoExtension, Irp, Status);
            }

            /* String and other descriptors come from the device itself, header included */
            return UsbcForwardIrp(FdoExtension, FdoExtension->NextDeviceObject, Irp);

        default:
            return UsbcForwardIrp(FdoExtension, FdoExtension->NextDeviceObject, Irp);
    }
}

static
NTSTATUS
PDO_HandleInternalDeviceControl(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp)
{
    PPDO_DEVICE_EXTENSION PdoExtension = DeviceObject->DeviceExtension;
    PFDO_DEVICE_EXTENSION FdoExtension = PdoExtension->FDODeviceExtension;
    PIO_STACK_LOCATION IoStack = IoGetCurrentIrpStackLocation(Irp);
    ULONG Code = IoStack->Parameters.DeviceIoControl.IoControlCode;
    PURB Urb;

    if (PdoExtension->Common.PnpState != UsbcStateStarted &&
        PdoExtension->Common.PnpState != UsbcStateSurpriseRemoved)
    {
        return UsbcCompleteIrp(FdoExtension, Irp, STATUS_INVALID_DEVICE_STATE);
    }

    /* A function out of D0 may only tear down streams */
    if (PdoExtension->Common.DevicePowerState != PowerDeviceD0)
    {
        Urb = IoStack->Parameters.Others.Argument1;
        if (Code != IOCTL_INTERNAL_USB_SUBMIT_URB ||
            !Urb ||
            Urb->UrbHeader.Function != URB_FUNCTION_CLOSE_STATIC_STREAMS)
        {
            return UsbcCompleteIrp(FdoExtension, Irp, STATUS_POWER_STATE_INVALID);
        }
    }

    switch (Code)
    {
        case IOCTL_INTERNAL_USB_SUBMIT_URB:
            return PdoHandleUrb(PdoExtension, Irp);

        case IOCTL_INTERNAL_USB_SUBMIT_IDLE_NOTIFICATION:
            return PDO_HandleIdleNotification(DeviceObject, Irp);

        case IOCTL_INTERNAL_USB_RESET_PORT:
        case IOCTL_INTERNAL_USB_CYCLE_PORT:
            /* The parent serializes port operations for all functions */
            return UsbcForwardIrp(FdoExtension, FdoExtension->Common.Self, Irp);

        default:
            return UsbcForwardIrp(FdoExtension, FdoExtension->NextDeviceObject, Irp);
    }
}

NTSTATUS
NTAPI
PDO_Dispatch(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp)
{
    PIO_STACK_LOCATION IoStack = IoGetCurrentIrpStackLocation(Irp);

    if (IoStack->MajorFunction == IRP_MJ_PNP)
        return PDO_HandlePnp(DeviceObject, Irp);

    return PDO_HandleInternalDeviceControl(DeviceObject, Irp);
}
