/*
 * PROJECT:     ReactOS USB Common Class Generic Parent Driver
 * LICENSE:     GPL - See COPYING in the top level directory
 * FILE:        drivers/usb/usbccgp/usbio.c
 * PURPOSE:     Synchronous requests to the parent device, descriptors and configuration
 * PROGRAMMERS:
 *              Michael Martin (michael.martin@reactos.org)
 *              Johannes Anderwald (johannes.anderwald@reactos.org)
 *              Cameron Gutman
 */

#include "usbccgp.h"

#define NDEBUG
#include <debug.h>

#define USBCCGP_DESCRIPTOR_RETRIES 3
#define USBCCGP_MS_COMPAT_ID_INDEX 4
#define USBCCGP_MS_COMPAT_ID_HEADER 16

static IO_COMPLETION_ROUTINE UsbcSyncCompletion;

static
NTSTATUS
NTAPI
UsbcSyncCompletion(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_opt_ PVOID Context)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    UNREFERENCED_PARAMETER(Irp);

    KeSetEvent((PKEVENT)Context, IO_NO_INCREMENT, FALSE);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

NTSTATUS
NTAPI
UsbcForwardIrpSync(
    _In_ PDEVICE_OBJECT Target,
    _In_ PIRP Irp)
{
    KEVENT Event;
    NTSTATUS Status;

    KeInitializeEvent(&Event, NotificationEvent, FALSE);
    IoCopyCurrentIrpStackLocationToNext(Irp);
    IoSetCompletionRoutine(Irp, UsbcSyncCompletion, &Event, TRUE, TRUE, TRUE);

    Status = IoCallDriver(Target, Irp);
    if (Status == STATUS_PENDING)
    {
        KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
        Status = Irp->IoStatus.Status;
    }

    return Status;
}

NTSTATUS
NTAPI
UsbcSendInternalIoctl(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension,
    _In_ ULONG IoControlCode,
    _In_opt_ PVOID Argument1)
{
    KEVENT Event;
    IO_STATUS_BLOCK IoStatus;
    PIO_STACK_LOCATION IoStack;
    PIRP Irp;
    NTSTATUS Status;

    KeInitializeEvent(&Event, NotificationEvent, FALSE);

    Irp = IoBuildDeviceIoControlRequest(IoControlCode,
                                        FdoExtension->NextDeviceObject,
                                        NULL,
                                        0,
                                        NULL,
                                        0,
                                        TRUE,
                                        &Event,
                                        &IoStatus);
    if (!Irp)
        return STATUS_INSUFFICIENT_RESOURCES;

    IoStack = IoGetNextIrpStackLocation(Irp);
    IoStack->Parameters.Others.Argument1 = Argument1;

    Status = IoCallDriver(FdoExtension->NextDeviceObject, Irp);
    if (Status == STATUS_PENDING)
    {
        KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
        Status = IoStatus.Status;
    }

    return Status;
}

NTSTATUS
NTAPI
UsbcSubmitUrb(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension,
    _Inout_ PURB Urb)
{
    return UsbcSendInternalIoctl(FdoExtension, IOCTL_INTERNAL_USB_SUBMIT_URB, Urb);
}

NTSTATUS
NTAPI
UsbcGetDescriptor(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension,
    _In_ UCHAR DescriptorType,
    _In_ UCHAR DescriptorIndex,
    _In_ USHORT LanguageId,
    _Out_writes_bytes_(Length) PVOID Buffer,
    _In_ ULONG Length,
    _Out_opt_ PULONG Transferred)
{
    PURB Urb;
    NTSTATUS Status;

    if (Transferred)
        *Transferred = 0;

    Urb = ExAllocatePoolWithTag(NonPagedPool,
                                sizeof(struct _URB_CONTROL_DESCRIPTOR_REQUEST),
                                USBCCGP_TAG);
    if (!Urb)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlZeroMemory(Urb, sizeof(struct _URB_CONTROL_DESCRIPTOR_REQUEST));
    UsbBuildGetDescriptorRequest(Urb,
                                 sizeof(struct _URB_CONTROL_DESCRIPTOR_REQUEST),
                                 DescriptorType,
                                 DescriptorIndex,
                                 LanguageId,
                                 Buffer,
                                 NULL,
                                 Length,
                                 NULL);

    Status = UsbcSubmitUrb(FdoExtension, Urb);
    if (NT_SUCCESS(Status) && !USBD_SUCCESS(Urb->UrbHeader.Status))
        Status = STATUS_UNSUCCESSFUL;

    if (NT_SUCCESS(Status) && Transferred)
        *Transferred = Urb->UrbControlDescriptorRequest.TransferBufferLength;

    ExFreePoolWithTag(Urb, USBCCGP_TAG);
    return Status;
}

static
NTSTATUS
UsbcReadStringOnce(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension,
    _In_ UCHAR Index,
    _In_ USHORT LanguageId,
    _Outptr_ PUSB_STRING_DESCRIPTOR *OutDescriptor)
{
    UCHAR Header[4];
    PUSB_STRING_DESCRIPTOR Descriptor;
    ULONG Transferred;
    NTSTATUS Status;

    RtlZeroMemory(Header, sizeof(Header));
    Status = UsbcGetDescriptor(FdoExtension,
                               USB_STRING_DESCRIPTOR_TYPE,
                               Index,
                               LanguageId,
                               Header,
                               sizeof(Header),
                               &Transferred);
    if (!NT_SUCCESS(Status))
        return Status;

    if (Transferred < 2 || Header[0] < 4 || Header[1] != USB_STRING_DESCRIPTOR_TYPE)
        return STATUS_DEVICE_DATA_ERROR;

    Descriptor = ExAllocatePoolWithTag(NonPagedPool, Header[0], USBCCGP_TAG);
    if (!Descriptor)
        return STATUS_INSUFFICIENT_RESOURCES;

    Status = UsbcGetDescriptor(FdoExtension,
                               USB_STRING_DESCRIPTOR_TYPE,
                               Index,
                               LanguageId,
                               Descriptor,
                               Header[0],
                               &Transferred);
    if (NT_SUCCESS(Status) &&
        (Transferred != Header[0] ||
         Descriptor->bLength != Header[0] ||
         Descriptor->bDescriptorType != USB_STRING_DESCRIPTOR_TYPE ||
         (Descriptor->bLength & 1)))
    {
        Status = STATUS_DEVICE_DATA_ERROR;
    }

    if (!NT_SUCCESS(Status))
    {
        ExFreePoolWithTag(Descriptor, USBCCGP_TAG);
        return Status;
    }

    *OutDescriptor = Descriptor;
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
UsbcGetStringDescriptor(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension,
    _In_ UCHAR Index,
    _In_ USHORT LanguageId,
    _Outptr_ PUSB_STRING_DESCRIPTOR *OutDescriptor)
{
    NTSTATUS Status;

    *OutDescriptor = NULL;
    if (Index == 0)
        return STATUS_NOT_FOUND;

    Status = UsbcReadStringOnce(FdoExtension, Index, LanguageId, OutDescriptor);

    /* Devices that only carry US English still get a name */
    if (!NT_SUCCESS(Status) && LanguageId != 0x0409)
        Status = UsbcReadStringOnce(FdoExtension, Index, 0x0409, OutDescriptor);

    return Status;
}

static
BOOLEAN
UsbcValidateConfigurationDescriptor(
    _In_ PUSB_CONFIGURATION_DESCRIPTOR Descriptor,
    _In_ ULONG Length)
{
    PUCHAR Current;
    PUCHAR End;

    if (Length < sizeof(*Descriptor) ||
        Descriptor->bDescriptorType != USB_CONFIGURATION_DESCRIPTOR_TYPE ||
        Descriptor->wTotalLength != Length ||
        Descriptor->bNumInterfaces == 0)
    {
        return FALSE;
    }

    Current = (PUCHAR)Descriptor + Descriptor->bLength;
    End = (PUCHAR)Descriptor + Length;
    while (Current + 2 <= End)
    {
        if (Current[0] < 2 || Current + Current[0] > End)
            return FALSE;

        Current += Current[0];
    }

    return TRUE;
}

NTSTATUS
NTAPI
UsbcReadDeviceDescriptors(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension,
    _In_ UCHAR ConfigurationIndex)
{
    USB_CONFIGURATION_DESCRIPTOR Header;
    PUSB_DEVICE_DESCRIPTOR DeviceDescriptor;
    PUSB_CONFIGURATION_DESCRIPTOR Configuration = NULL;
    ULONG Transferred;
    ULONG Attempt;
    NTSTATUS Status;

    DeviceDescriptor = ExAllocatePoolWithTag(NonPagedPool, sizeof(*DeviceDescriptor), USBCCGP_TAG);
    if (!DeviceDescriptor)
        return STATUS_INSUFFICIENT_RESOURCES;

    Status = UsbcGetDescriptor(FdoExtension,
                               USB_DEVICE_DESCRIPTOR_TYPE,
                               0,
                               0,
                               DeviceDescriptor,
                               sizeof(*DeviceDescriptor),
                               &Transferred);
    if (NT_SUCCESS(Status) &&
        (Transferred != sizeof(*DeviceDescriptor) ||
         DeviceDescriptor->bDescriptorType != USB_DEVICE_DESCRIPTOR_TYPE))
    {
        Status = STATUS_DEVICE_DATA_ERROR;
    }

    if (!NT_SUCCESS(Status))
    {
        ExFreePoolWithTag(DeviceDescriptor, USBCCGP_TAG);
        return Status;
    }

    Status = STATUS_DEVICE_DATA_ERROR;
    for (Attempt = 0; Attempt < USBCCGP_DESCRIPTOR_RETRIES; Attempt += 1)
    {
        RtlZeroMemory(&Header, sizeof(Header));
        Status = UsbcGetDescriptor(FdoExtension,
                                   USB_CONFIGURATION_DESCRIPTOR_TYPE,
                                   ConfigurationIndex,
                                   0,
                                   &Header,
                                   sizeof(Header),
                                   &Transferred);
        if (!NT_SUCCESS(Status))
            continue;

        if (Transferred != sizeof(Header) ||
            Header.bDescriptorType != USB_CONFIGURATION_DESCRIPTOR_TYPE ||
            Header.wTotalLength < sizeof(Header))
        {
            Status = STATUS_DEVICE_DATA_ERROR;
            continue;
        }

        Configuration = ExAllocatePoolWithTag(NonPagedPool, Header.wTotalLength, USBCCGP_TAG);
        if (!Configuration)
        {
            Status = STATUS_INSUFFICIENT_RESOURCES;
            break;
        }

        Status = UsbcGetDescriptor(FdoExtension,
                                   USB_CONFIGURATION_DESCRIPTOR_TYPE,
                                   ConfigurationIndex,
                                   0,
                                   Configuration,
                                   Header.wTotalLength,
                                   &Transferred);
        if (NT_SUCCESS(Status) && UsbcValidateConfigurationDescriptor(Configuration, Transferred))
            break;

        if (NT_SUCCESS(Status))
            Status = STATUS_DEVICE_DATA_ERROR;

        ExFreePoolWithTag(Configuration, USBCCGP_TAG);
        Configuration = NULL;
    }

    if (!Configuration)
    {
        ExFreePoolWithTag(DeviceDescriptor, USBCCGP_TAG);
        return Status;
    }

    if (FdoExtension->DeviceDescriptor)
        ExFreePoolWithTag(FdoExtension->DeviceDescriptor, USBCCGP_TAG);
    if (FdoExtension->ConfigurationDescriptor)
        ExFreePoolWithTag(FdoExtension->ConfigurationDescriptor, USBCCGP_TAG);

    FdoExtension->DeviceDescriptor = DeviceDescriptor;
    FdoExtension->ConfigurationDescriptor = Configuration;
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
UsbcBuildInterfaceList(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension)
{
    PUSB_CONFIGURATION_DESCRIPTOR Configuration = FdoExtension->ConfigurationDescriptor;
    PUSB_INTERFACE_DESCRIPTOR Interface;
    PUSBD_INTERFACE_LIST_ENTRY List;
    ULONG Number;
    ULONG Found = 0;

    List = ExAllocatePoolWithTag(NonPagedPool,
                                 (Configuration->bNumInterfaces + 1) * sizeof(*List),
                                 USBCCGP_TAG);
    if (!List)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlZeroMemory(List, (Configuration->bNumInterfaces + 1) * sizeof(*List));

    /* Interface numbers may have gaps, so look at every possible number */
    for (Number = 0; Number < 0x100 && Found < Configuration->bNumInterfaces; Number += 1)
    {
        Interface = USBD_ParseConfigurationDescriptorEx(Configuration,
                                                        Configuration,
                                                        (LONG)Number,
                                                        0,
                                                        -1,
                                                        -1,
                                                        -1);
        if (!Interface)
            continue;

        List[Found].InterfaceDescriptor = Interface;
        Found += 1;
    }

    if (Found == 0)
    {
        ExFreePoolWithTag(List, USBCCGP_TAG);
        return STATUS_DEVICE_DATA_ERROR;
    }

    FdoExtension->InterfaceList = List;
    FdoExtension->InterfaceListCount = Found;
    return STATUS_SUCCESS;
}

PUSBD_INTERFACE_LIST_ENTRY
NTAPI
UsbcFindInterfaceEntry(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension,
    _In_ UCHAR InterfaceNumber)
{
    ULONG Index;

    for (Index = 0; Index < FdoExtension->InterfaceListCount; Index += 1)
    {
        if (FdoExtension->InterfaceList[Index].InterfaceDescriptor->bInterfaceNumber == InterfaceNumber)
            return &FdoExtension->InterfaceList[Index];
    }

    return NULL;
}

VOID
NTAPI
UsbcStoreInterfaceInfo(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension,
    _In_ PUSBD_INTERFACE_INFORMATION Info)
{
    PUSBD_INTERFACE_LIST_ENTRY Entry;
    PUSBD_INTERFACE_INFORMATION Copy;
    PUSBD_INTERFACE_INFORMATION Old;
    KIRQL OldIrql;

    Entry = UsbcFindInterfaceEntry(FdoExtension, Info->InterfaceNumber);
    if (!Entry)
        return;

    Copy = ExAllocatePoolWithTag(NonPagedPool, Info->Length, USBCCGP_TAG);
    if (!Copy)
        return;

    RtlCopyMemory(Copy, Info, Info->Length);

    KeAcquireSpinLock(&FdoExtension->Lock, &OldIrql);
    Old = Entry->Interface;
    Entry->Interface = Copy;
    KeReleaseSpinLock(&FdoExtension->Lock, OldIrql);

    if (Old)
        ExFreePoolWithTag(Old, USBCCGP_TAG);
}

static
VOID
UsbcFreeInterfaceInfo(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension)
{
    ULONG Index;

    for (Index = 0; Index < FdoExtension->InterfaceListCount; Index += 1)
    {
        if (FdoExtension->InterfaceList[Index].Interface)
        {
            ExFreePoolWithTag(FdoExtension->InterfaceList[Index].Interface, USBCCGP_TAG);
            FdoExtension->InterfaceList[Index].Interface = NULL;
        }
    }
}

NTSTATUS
NTAPI
UsbcSelectConfiguration(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension)
{
    PURB Urb;
    PUSBD_INTERFACE_INFORMATION Info;
    ULONG Index;
    ULONG Pipe;
    NTSTATUS Status;

    UsbcFreeInterfaceInfo(FdoExtension);

    Urb = USBD_CreateConfigurationRequestEx(FdoExtension->ConfigurationDescriptor,
                                            FdoExtension->InterfaceList);
    if (!Urb)
        return STATUS_INSUFFICIENT_RESOURCES;

    for (Index = 0; Index < FdoExtension->InterfaceListCount; Index += 1)
    {
        Info = FdoExtension->InterfaceList[Index].Interface;
        for (Pipe = 0; Pipe < Info->NumberOfPipes; Pipe += 1)
            Info->Pipes[Pipe].PipeFlags = 0;
    }

    Status = UsbcSubmitUrb(FdoExtension, Urb);
    if (NT_SUCCESS(Status) && !USBD_SUCCESS(Urb->UrbHeader.Status))
        Status = STATUS_UNSUCCESSFUL;

    if (NT_SUCCESS(Status))
    {
        FdoExtension->ConfigurationHandle = Urb->UrbSelectConfiguration.ConfigurationHandle;

        /* Keep private copies; the URB memory goes away below */
        for (Index = 0; Index < FdoExtension->InterfaceListCount; Index += 1)
        {
            Info = FdoExtension->InterfaceList[Index].Interface;
            FdoExtension->InterfaceList[Index].Interface =
                ExAllocatePoolWithTag(NonPagedPool, Info->Length, USBCCGP_TAG);
            if (!FdoExtension->InterfaceList[Index].Interface)
            {
                Status = STATUS_INSUFFICIENT_RESOURCES;
                continue;
            }

            RtlCopyMemory(FdoExtension->InterfaceList[Index].Interface, Info, Info->Length);
        }
    }
    else
    {
        for (Index = 0; Index < FdoExtension->InterfaceListCount; Index += 1)
            FdoExtension->InterfaceList[Index].Interface = NULL;
    }

    ExFreePool(Urb);

    if (!NT_SUCCESS(Status))
    {
        UsbcFreeInterfaceInfo(FdoExtension);
        FdoExtension->ConfigurationHandle = NULL;
    }

    return Status;
}

NTSTATUS
NTAPI
UsbcCloseConfiguration(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension)
{
    PURB Urb;
    NTSTATUS Status;

    Urb = ExAllocatePoolWithTag(NonPagedPool, sizeof(struct _URB_SELECT_CONFIGURATION), USBCCGP_TAG);
    if (!Urb)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlZeroMemory(Urb, sizeof(struct _URB_SELECT_CONFIGURATION));
    UsbBuildSelectConfigurationRequest(Urb, sizeof(struct _URB_SELECT_CONFIGURATION), NULL);

    Status = UsbcSubmitUrb(FdoExtension, Urb);
    ExFreePoolWithTag(Urb, USBCCGP_TAG);

    FdoExtension->ConfigurationHandle = NULL;
    UsbcFreeInterfaceInfo(FdoExtension);
    return Status;
}

static
NTSTATUS
UsbcQueryRegistryValue(
    _In_ PDEVICE_OBJECT PhysicalDeviceObject,
    _In_ ULONG KeyType,
    _In_ PCWSTR ValueName,
    _In_ ULONG ExpectedType,
    _Out_writes_bytes_(Length) PVOID Buffer,
    _In_ ULONG Length)
{
    UCHAR Storage[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + 32];
    PKEY_VALUE_PARTIAL_INFORMATION Value = (PKEY_VALUE_PARTIAL_INFORMATION)Storage;
    UNICODE_STRING Name;
    HANDLE Key;
    ULONG ResultLength;
    NTSTATUS Status;

    if (Length > 32)
        return STATUS_INVALID_PARAMETER;

    Status = IoOpenDeviceRegistryKey(PhysicalDeviceObject, KeyType, KEY_READ, &Key);
    if (!NT_SUCCESS(Status))
        return Status;

    RtlInitUnicodeString(&Name, ValueName);
    Status = ZwQueryValueKey(Key,
                             &Name,
                             KeyValuePartialInformation,
                             Value,
                             sizeof(Storage),
                             &ResultLength);
    ZwClose(Key);

    if (!NT_SUCCESS(Status))
        return Status;

    if (Value->Type != ExpectedType || Value->DataLength < Length)
        return STATUS_OBJECT_TYPE_MISMATCH;

    RtlCopyMemory(Buffer, Value->Data, Length);
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
UsbcReadRegistryDword(
    _In_ PDEVICE_OBJECT PhysicalDeviceObject,
    _In_ ULONG KeyType,
    _In_ PCWSTR ValueName,
    _Out_ PULONG Value)
{
    return UsbcQueryRegistryValue(PhysicalDeviceObject, KeyType, ValueName, REG_DWORD, Value, sizeof(*Value));
}

NTSTATUS
NTAPI
UsbcReadRegistryBinary(
    _In_ PDEVICE_OBJECT PhysicalDeviceObject,
    _In_ ULONG KeyType,
    _In_ PCWSTR ValueName,
    _Out_writes_bytes_(Length) PVOID Buffer,
    _In_ ULONG Length)
{
    return UsbcQueryRegistryValue(PhysicalDeviceObject, KeyType, ValueName, REG_BINARY, Buffer, Length);
}

static
NTSTATUS
UsbcGetMsFeatureDescriptor(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension,
    _Out_writes_bytes_(Length) PVOID Buffer,
    _In_ ULONG Length,
    _Out_ PULONG Transferred)
{
    PURB Urb;
    NTSTATUS Status;

    *Transferred = 0;
    Urb = ExAllocatePoolWithTag(NonPagedPool, sizeof(struct _URB_OS_FEATURE_DESCRIPTOR_REQUEST), USBCCGP_TAG);
    if (!Urb)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlZeroMemory(Urb, sizeof(struct _URB_OS_FEATURE_DESCRIPTOR_REQUEST));
    UsbBuildOsFeatureDescriptorRequest(Urb,
                                       sizeof(struct _URB_OS_FEATURE_DESCRIPTOR_REQUEST),
                                       0,
                                       USBCCGP_MS_COMPAT_ID_INDEX,
                                       Buffer,
                                       NULL,
                                       Length,
                                       NULL);

    Status = UsbcSubmitUrb(FdoExtension, Urb);
    if (NT_SUCCESS(Status) && !USBD_SUCCESS(Urb->UrbHeader.Status))
        Status = STATUS_UNSUCCESSFUL;

    if (NT_SUCCESS(Status))
        *Transferred = Urb->UrbOSFeatureDescriptorRequest.TransferBufferLength;

    ExFreePoolWithTag(Urb, USBCCGP_TAG);
    return Status;
}

VOID
NTAPI
UsbcReadCompatIdDescriptor(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension)
{
    UCHAR Header[USBCCGP_MS_COMPAT_ID_HEADER];
    PUCHAR Descriptor;
    ULONG Length;
    ULONG Count;
    ULONG Transferred;
    NTSTATUS Status;

    Status = UsbcGetMsFeatureDescriptor(FdoExtension, Header, sizeof(Header), &Transferred);
    if (!NT_SUCCESS(Status) || Transferred < sizeof(Header))
        return;

    /* bcdVersion 1.00 and wIndex 4 identify the extended compat ID layout */
    Length = *(PULONG)&Header[0];
    Count = Header[8];
    if (*(PULONG)&Header[4] != 0x00040100 ||
        Count == 0 ||
        Length != sizeof(Header) + Count * 24)
    {
        return;
    }

    Descriptor = ExAllocatePoolWithTag(NonPagedPool, Length, USBCCGP_TAG);
    if (!Descriptor)
        return;

    Status = UsbcGetMsFeatureDescriptor(FdoExtension, Descriptor, Length, &Transferred);
    if (!NT_SUCCESS(Status) || Transferred != Length)
    {
        ExFreePoolWithTag(Descriptor, USBCCGP_TAG);
        return;
    }

    FdoExtension->CompatIdDescriptor = Descriptor;
    FdoExtension->CompatIdLength = Length;
}

VOID
NTAPI
UsbcFreeConfiguration(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension)
{
    UsbcFreeInterfaceInfo(FdoExtension);

    if (FdoExtension->InterfaceList)
        ExFreePoolWithTag(FdoExtension->InterfaceList, USBCCGP_TAG);
    if (FdoExtension->ConfigurationDescriptor)
        ExFreePoolWithTag(FdoExtension->ConfigurationDescriptor, USBCCGP_TAG);
    if (FdoExtension->DeviceDescriptor)
        ExFreePoolWithTag(FdoExtension->DeviceDescriptor, USBCCGP_TAG);
    if (FdoExtension->CompatIdDescriptor)
        ExFreePoolWithTag(FdoExtension->CompatIdDescriptor, USBCCGP_TAG);

    FdoExtension->InterfaceList = NULL;
    FdoExtension->InterfaceListCount = 0;
    FdoExtension->ConfigurationDescriptor = NULL;
    FdoExtension->DeviceDescriptor = NULL;
    FdoExtension->CompatIdDescriptor = NULL;
    FdoExtension->CompatIdLength = 0;
    FdoExtension->ConfigurationHandle = NULL;
}
