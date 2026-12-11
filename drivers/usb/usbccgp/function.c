/*
 * PROJECT:     ReactOS USB Common Class Generic Parent Driver
 * LICENSE:     GPL - See COPYING in the top level directory
 * FILE:        drivers/usb/usbccgp/function.c
 * PURPOSE:     Splitting the configuration into functions
 * PROGRAMMERS:
 *              Michael Martin (michael.martin@reactos.org)
 *              Johannes Anderwald (johannes.anderwald@reactos.org)
 *              Cameron Gutman
 */

#include "usbccgp.h"

#define NDEBUG
#include <debug.h>

NTSTATUS
NTAPI
UsbcQueryBusInterface(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension)
{
    KEVENT Event;
    IO_STATUS_BLOCK IoStatus;
    PIO_STACK_LOCATION IoStack;
    PIRP Irp;
    NTSTATUS Status;

    RtlZeroMemory(&FdoExtension->BusInterface, sizeof(FdoExtension->BusInterface));
    FdoExtension->HaveBusInterface = FALSE;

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
    IoStack->MinorFunction = IRP_MN_QUERY_INTERFACE;
    IoStack->Parameters.QueryInterface.InterfaceType = &USB_BUS_INTERFACE_USBC_CONFIGURATION_GUID;
    IoStack->Parameters.QueryInterface.Size = sizeof(FdoExtension->BusInterface);
    IoStack->Parameters.QueryInterface.Version = USBC_DEVICE_CONFIGURATION_INTERFACE_VERSION_1;
    IoStack->Parameters.QueryInterface.Interface = (PINTERFACE)&FdoExtension->BusInterface;
    IoStack->Parameters.QueryInterface.InterfaceSpecificData = NULL;

    Status = IoCallDriver(FdoExtension->NextDeviceObject, Irp);
    if (Status == STATUS_PENDING)
    {
        KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
        Status = IoStatus.Status;
    }

    if (NT_SUCCESS(Status))
        FdoExtension->HaveBusInterface = TRUE;

    return Status;
}

static
PUSBCCGP_FUNCTION
UsbcAllocateFunctions(
    _In_ ULONG Count)
{
    PUSBCCGP_FUNCTION Functions;

    Functions = ExAllocatePoolWithTag(NonPagedPool, Count * sizeof(*Functions), USBCCGP_TAG);
    if (Functions)
        RtlZeroMemory(Functions, Count * sizeof(*Functions));

    return Functions;
}

/** Fills one function from consecutive alternate 0 list entries */
static
NTSTATUS
UsbcInitFunction(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension,
    _Out_ PUSBCCGP_FUNCTION Function,
    _In_ ULONG FunctionNumber,
    _In_ ULONG FirstEntry,
    _In_ ULONG Count)
{
    ULONG Index;

    Function->InterfaceDescriptorList = ExAllocatePoolWithTag(NonPagedPool,
                                                              Count * sizeof(PUSB_INTERFACE_DESCRIPTOR),
                                                              USBCCGP_TAG);
    if (!Function->InterfaceDescriptorList)
        return STATUS_INSUFFICIENT_RESOURCES;

    for (Index = 0; Index < Count; Index += 1)
        Function->InterfaceDescriptorList[Index] = FdoExtension->InterfaceList[FirstEntry + Index].InterfaceDescriptor;

    Function->FunctionNumber = (UCHAR)FunctionNumber;
    Function->NumberOfInterfaces = (UCHAR)Count;
    Function->FirstInterface = Function->InterfaceDescriptorList[0]->bInterfaceNumber;
    return STATUS_SUCCESS;
}

static
VOID
UsbcSetFunctionList(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension,
    _In_ PUSBCCGP_FUNCTION Functions,
    _In_ ULONG Count)
{
    FdoExtension->Functions = Functions;
    FdoExtension->FunctionCount = Count;
}

static
VOID
UsbcFreeFunctions(
    _In_ PUSBCCGP_FUNCTION Functions,
    _In_ ULONG Count)
{
    ULONG Index;

    for (Index = 0; Index < Count; Index += 1)
    {
        if (Functions[Index].InterfaceDescriptorList)
            ExFreePoolWithTag(Functions[Index].InterfaceDescriptorList, USBCCGP_TAG);
    }

    ExFreePoolWithTag(Functions, USBCCGP_TAG);
}

VOID
NTAPI
UsbcFreeFunctionList(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension)
{
    if (FdoExtension->Functions)
        UsbcFreeFunctions(FdoExtension->Functions, FdoExtension->FunctionCount);

    if (FdoExtension->CallbackFunctionBuffer)
        ExFreePool(FdoExtension->CallbackFunctionBuffer);

    FdoExtension->Functions = NULL;
    FdoExtension->FunctionCount = 0;
    FdoExtension->CallbackFunctionBuffer = NULL;
}

/** Function list supplied by the hub through the USBC configuration interface */
static
NTSTATUS
UsbcEnumerateWithCallback(
    _In_ PDEVICE_OBJECT DeviceObject)
{
    PFDO_DEVICE_EXTENSION FdoExtension = DeviceObject->DeviceExtension;
    PUSBC_FUNCTION_DESCRIPTOR Buffer = NULL;
    PUSBCCGP_FUNCTION Functions;
    ULONG Length = 0;
    ULONG Count;
    ULONG Index;
    ULONG Entry;
    NTSTATUS Status;

    Status = FdoExtension->BusInterface.StartDeviceCallback(FdoExtension->DeviceDescriptor,
                                                            FdoExtension->ConfigurationDescriptor,
                                                            &Buffer,
                                                            &Length,
                                                            DeviceObject,
                                                            FdoExtension->PhysicalDeviceObject);
    if (!NT_SUCCESS(Status))
        return Status;

    Count = Length / sizeof(*Buffer);
    if (!Buffer || Count == 0)
    {
        if (Buffer)
            ExFreePool(Buffer);
        return STATUS_NOT_SUPPORTED;
    }

    Functions = UsbcAllocateFunctions(Count);
    if (!Functions)
    {
        ExFreePool(Buffer);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    for (Index = 0; Index < Count; Index += 1)
    {
        if (Buffer[Index].NumberOfInterfaces == 0 || !Buffer[Index].InterfaceDescriptorList)
        {
            Status = STATUS_DEVICE_DATA_ERROR;
            break;
        }

        Functions[Index].InterfaceDescriptorList =
            ExAllocatePoolWithTag(NonPagedPool,
                                  Buffer[Index].NumberOfInterfaces * sizeof(PUSB_INTERFACE_DESCRIPTOR),
                                  USBCCGP_TAG);
        if (!Functions[Index].InterfaceDescriptorList)
        {
            Status = STATUS_INSUFFICIENT_RESOURCES;
            break;
        }

        for (Entry = 0; Entry < Buffer[Index].NumberOfInterfaces; Entry += 1)
            Functions[Index].InterfaceDescriptorList[Entry] = Buffer[Index].InterfaceDescriptorList[Entry];

        Functions[Index].FunctionNumber = Buffer[Index].FunctionNumber;
        Functions[Index].NumberOfInterfaces = Buffer[Index].NumberOfInterfaces;
        Functions[Index].FirstInterface = Buffer[Index].InterfaceDescriptorList[0]->bInterfaceNumber;
        Functions[Index].HardwareId = Buffer[Index].HardwareId;
        Functions[Index].CompatibleId = Buffer[Index].CompatibleId;
        Functions[Index].FunctionDescription = Buffer[Index].FunctionDescription;
        Functions[Index].FunctionFlags = Buffer[Index].FunctionFlags;
    }

    if (!NT_SUCCESS(Status))
    {
        UsbcFreeFunctions(Functions, Count);
        ExFreePool(Buffer);
        return Status;
    }

    /* The strings live in the callback buffer, so it stays until removal */
    FdoExtension->CallbackFunctionBuffer = Buffer;
    UsbcSetFunctionList(FdoExtension, Functions, Count);
    return STATUS_SUCCESS;
}

static
PUSB_COMMON_DESCRIPTOR
UsbcNextDescriptor(
    _In_ PUSB_CONFIGURATION_DESCRIPTOR Configuration,
    _In_ PVOID Start,
    _In_ UCHAR Type)
{
    return USBD_ParseDescriptors(Configuration,
                                 Configuration->wTotalLength,
                                 Start,
                                 Type);
}

/** Returns the index in the interface list of an interface number */
static
LONG
UsbcInterfaceIndex(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension,
    _In_ UCHAR InterfaceNumber)
{
    ULONG Index;

    for (Index = 0; Index < FdoExtension->InterfaceListCount; Index += 1)
    {
        if (FdoExtension->InterfaceList[Index].InterfaceDescriptor->bInterfaceNumber == InterfaceNumber)
            return (LONG)Index;
    }

    return -1;
}

static
PUSB_INTERFACE_ASSOCIATION_DESCRIPTOR
UsbcFindAssociation(
    _In_ PUSB_CONFIGURATION_DESCRIPTOR Configuration,
    _In_ UCHAR InterfaceNumber)
{
    PUSB_INTERFACE_ASSOCIATION_DESCRIPTOR Association;

    Association = (PUSB_INTERFACE_ASSOCIATION_DESCRIPTOR)
        UsbcNextDescriptor(Configuration, Configuration, USB_INTERFACE_ASSOCIATION_DESCRIPTOR_TYPE);
    while (Association)
    {
        if (Association->bLength >= sizeof(*Association) &&
            InterfaceNumber >= Association->bFirstInterface &&
            InterfaceNumber < Association->bFirstInterface + Association->bInterfaceCount)
        {
            return Association;
        }

        Association = (PUSB_INTERFACE_ASSOCIATION_DESCRIPTOR)
            UsbcNextDescriptor(Configuration,
                               (PUCHAR)Association + Association->bLength,
                               USB_INTERFACE_ASSOCIATION_DESCRIPTOR_TYPE);
    }

    return NULL;
}

/** IAD grouping: one function per IAD plus one per interface outside any IAD */
static
NTSTATUS
UsbcEnumerateWithAssociations(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension)
{
    PUSB_CONFIGURATION_DESCRIPTOR Configuration = FdoExtension->ConfigurationDescriptor;
    PUSB_INTERFACE_ASSOCIATION_DESCRIPTOR Association;
    PUSB_INTERFACE_DESCRIPTOR Interface;
    PUSBCCGP_FUNCTION Functions;
    ULONG Count = 0;
    ULONG Pass;
    ULONG Index;
    ULONG Member;
    LONG First;
    NTSTATUS Status;

    Functions = NULL;
    for (Pass = 0; Pass < 2; Pass += 1)
    {
        if (Pass == 1)
        {
            if (Count == 0)
                return STATUS_DEVICE_DATA_ERROR;

            Functions = UsbcAllocateFunctions(Count);
            if (!Functions)
                return STATUS_INSUFFICIENT_RESOURCES;
            Count = 0;
        }

        Index = 0;
        while (Index < FdoExtension->InterfaceListCount)
        {
            Interface = FdoExtension->InterfaceList[Index].InterfaceDescriptor;
            Association = UsbcFindAssociation(Configuration, Interface->bInterfaceNumber);

            if (!Association)
            {
                if (Interface->bInterfaceClass != USBCCGP_CLASS_CONTENT_SECURITY)
                {
                    if (Pass == 1)
                    {
                        Status = UsbcInitFunction(FdoExtension, &Functions[Count], Count, Index, 1);
                        if (!NT_SUCCESS(Status))
                            goto Fail;
                    }
                    Count += 1;
                }

                Index += 1;
                continue;
            }

            /* Members of an IAD must be present and numbered without gaps */
            First = UsbcInterfaceIndex(FdoExtension, Association->bFirstInterface);
            if (First < 0 ||
                Association->bInterfaceCount == 0 ||
                (ULONG)First + Association->bInterfaceCount > FdoExtension->InterfaceListCount)
            {
                Status = STATUS_DEVICE_DATA_ERROR;
                goto Fail;
            }

            for (Member = 0; Member < Association->bInterfaceCount; Member += 1)
            {
                Interface = FdoExtension->InterfaceList[First + Member].InterfaceDescriptor;
                if (Interface->bInterfaceNumber != Association->bFirstInterface + Member)
                {
                    Status = STATUS_DEVICE_DATA_ERROR;
                    goto Fail;
                }
            }

            if (Pass == 1)
            {
                Status = UsbcInitFunction(FdoExtension,
                                          &Functions[Count],
                                          Count,
                                          (ULONG)First,
                                          Association->bInterfaceCount);
                if (!NT_SUCCESS(Status))
                    goto Fail;

                Functions[Count].Association = Association;
            }
            Count += 1;

            Index = (ULONG)First + Association->bInterfaceCount;
        }
    }

    UsbcSetFunctionList(FdoExtension, Functions, Count);
    return STATUS_SUCCESS;

Fail:
    if (Functions)
        UsbcFreeFunctions(Functions, Pass == 1 ? Count + 1 : 0);
    return Status;
}

/** How many list entries the legacy function starting at Index spans */
static
ULONG
UsbcLegacySpan(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension,
    _In_ ULONG Index)
{
    PUSB_INTERFACE_DESCRIPTOR First = FdoExtension->InterfaceList[Index].InterfaceDescriptor;
    PUSB_INTERFACE_DESCRIPTOR Next;
    ULONG Span = 1;

    if (First->bInterfaceClass != USBCCGP_CLASS_AUDIO)
        return 1;

    /* Audio control and its streaming interfaces form one function */
    while (Index + Span < FdoExtension->InterfaceListCount)
    {
        Next = FdoExtension->InterfaceList[Index + Span].InterfaceDescriptor;
        if (Next->bInterfaceClass != USBCCGP_CLASS_AUDIO ||
            Next->bInterfaceSubClass == First->bInterfaceSubClass)
        {
            break;
        }
        Span += 1;
    }

    return Span;
}

static
NTSTATUS
UsbcEnumerateLegacy(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension)
{
    PUSBCCGP_FUNCTION Functions = NULL;
    PUSB_INTERFACE_DESCRIPTOR Interface;
    ULONG Count = 0;
    ULONG Pass;
    ULONG Index;
    ULONG Span;
    NTSTATUS Status;

    for (Pass = 0; Pass < 2; Pass += 1)
    {
        if (Pass == 1)
        {
            if (Count == 0)
                return STATUS_DEVICE_DATA_ERROR;

            Functions = UsbcAllocateFunctions(Count);
            if (!Functions)
                return STATUS_INSUFFICIENT_RESOURCES;
            Count = 0;
        }

        Index = 0;
        while (Index < FdoExtension->InterfaceListCount)
        {
            Interface = FdoExtension->InterfaceList[Index].InterfaceDescriptor;
            if (Interface->bInterfaceClass == USBCCGP_CLASS_CONTENT_SECURITY)
            {
                Index += 1;
                continue;
            }

            Span = UsbcLegacySpan(FdoExtension, Index);
            if (Pass == 1)
            {
                Status = UsbcInitFunction(FdoExtension, &Functions[Count], Count, Index, Span);
                if (!NT_SUCCESS(Status))
                {
                    UsbcFreeFunctions(Functions, Count + 1);
                    return Status;
                }
            }

            Count += 1;
            Index += Span;
        }
    }

    UsbcSetFunctionList(FdoExtension, Functions, Count);
    return STATUS_SUCCESS;
}

/** Finds the CDC union descriptor that belongs to a control interface */
static
PUCHAR
UsbcFindUnionDescriptor(
    _In_ PUSB_CONFIGURATION_DESCRIPTOR Configuration,
    _In_ PUSB_INTERFACE_DESCRIPTOR Control)
{
    PUCHAR Current = (PUCHAR)Control + Control->bLength;
    PUCHAR End = (PUCHAR)Configuration + Configuration->wTotalLength;

    while (Current + 2 <= End && Current[0] >= 2)
    {
        if (Current[1] == USB_INTERFACE_DESCRIPTOR_TYPE)
            break;

        if (Current[1] == USBCCGP_CS_INTERFACE &&
            Current[0] >= 5 &&
            Current[2] == USBCCGP_CDC_UNION_SUBTYPE &&
            Current[3] == Control->bInterfaceNumber)
        {
            return Current;
        }

        Current += Current[0];
    }

    return NULL;
}

/** CDC grouping by union functional descriptors, enabled by the EnumeratorClass value */
static
NTSTATUS
UsbcEnumerateCdc(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension)
{
    PUSB_CONFIGURATION_DESCRIPTOR Configuration = FdoExtension->ConfigurationDescriptor;
    PUSB_INTERFACE_DESCRIPTOR Interface;
    PUSBCCGP_FUNCTION Functions;
    PUCHAR Claimed;
    PUCHAR Union;
    ULONG Count = 0;
    ULONG Index;
    ULONG Member;
    ULONG Members;
    LONG Slave;
    NTSTATUS Status = STATUS_SUCCESS;

    Claimed = ExAllocatePoolWithTag(NonPagedPool, FdoExtension->InterfaceListCount, USBCCGP_TAG);
    if (!Claimed)
        return STATUS_INSUFFICIENT_RESOURCES;

    Functions = UsbcAllocateFunctions(FdoExtension->InterfaceListCount);
    if (!Functions)
    {
        ExFreePoolWithTag(Claimed, USBCCGP_TAG);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    RtlZeroMemory(Claimed, FdoExtension->InterfaceListCount);

    for (Index = 0; Index < FdoExtension->InterfaceListCount; Index += 1)
    {
        if (Claimed[Index])
            continue;

        Interface = FdoExtension->InterfaceList[Index].InterfaceDescriptor;
        Union = NULL;
        if (Interface->bInterfaceClass == USBCCGP_CLASS_CDC)
            Union = UsbcFindUnionDescriptor(Configuration, Interface);

        Members = Union ? (Union[0] - 4) : 0;
        Functions[Count].InterfaceDescriptorList =
            ExAllocatePoolWithTag(NonPagedPool, (Members + 1) * sizeof(PUSB_INTERFACE_DESCRIPTOR), USBCCGP_TAG);
        if (!Functions[Count].InterfaceDescriptorList)
        {
            Status = STATUS_INSUFFICIENT_RESOURCES;
            break;
        }

        Claimed[Index] = TRUE;
        Functions[Count].InterfaceDescriptorList[0] = Interface;
        Functions[Count].NumberOfInterfaces = 1;

        for (Member = 0; Member < Members; Member += 1)
        {
            Slave = UsbcInterfaceIndex(FdoExtension, Union[4 + Member]);
            if (Slave < 0 || Claimed[Slave])
                continue;

            Claimed[Slave] = TRUE;
            Functions[Count].InterfaceDescriptorList[Functions[Count].NumberOfInterfaces] =
                FdoExtension->InterfaceList[Slave].InterfaceDescriptor;
            Functions[Count].NumberOfInterfaces += 1;
        }

        Functions[Count].FunctionNumber = (UCHAR)Count;
        Functions[Count].FirstInterface = Interface->bInterfaceNumber;
        Count += 1;
    }

    ExFreePoolWithTag(Claimed, USBCCGP_TAG);

    if (!NT_SUCCESS(Status) || Count == 0)
    {
        UsbcFreeFunctions(Functions, FdoExtension->InterfaceListCount);
        return NT_SUCCESS(Status) ? STATUS_DEVICE_DATA_ERROR : Status;
    }

    UsbcSetFunctionList(FdoExtension, Functions, Count);
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
UsbcCreateFunctionList(
    _In_ PDEVICE_OBJECT DeviceObject)
{
    PFDO_DEVICE_EXTENSION FdoExtension = DeviceObject->DeviceExtension;
    UCHAR EnumeratorClass[3];
    NTSTATUS Status;

    UsbcFreeFunctionList(FdoExtension);

    /* A class callback from the hub, or the CDC class one when the INF asks for it */
    if (FdoExtension->HaveBusInterface && FdoExtension->BusInterface.StartDeviceCallback)
    {
        Status = UsbcEnumerateWithCallback(DeviceObject);
        if (NT_SUCCESS(Status))
            return Status;
    }
    else if (NT_SUCCESS(UsbcReadRegistryBinary(FdoExtension->PhysicalDeviceObject,
                                               PLUGPLAY_REGKEY_DRIVER,
                                               L"EnumeratorClass",
                                               EnumeratorClass,
                                               sizeof(EnumeratorClass))) &&
             EnumeratorClass[0] == USBCCGP_CLASS_CDC &&
             EnumeratorClass[1] == 0 &&
             EnumeratorClass[2] == 0)
    {
        Status = UsbcEnumerateCdc(FdoExtension);
        if (NT_SUCCESS(Status))
            return Status;
    }

    if (UsbcNextDescriptor(FdoExtension->ConfigurationDescriptor,
                           FdoExtension->ConfigurationDescriptor,
                           USB_INTERFACE_ASSOCIATION_DESCRIPTOR_TYPE))
    {
        return UsbcEnumerateWithAssociations(FdoExtension);
    }

    return UsbcEnumerateLegacy(FdoExtension);
}
