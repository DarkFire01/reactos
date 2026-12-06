/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         ReactOS Kernel Streaming
 * FILE:            drivers/wdm/audio/sysaudio/deviface.c
 * PURPOSE:         System Audio graph builder
 * PROGRAMMER:      Johannes Anderwald
 */

#include "sysaudio.h"

#define NDEBUG
#include <debug.h>

const GUID GUID_DEVICE_INTERFACE_ARRIVAL       = {0xCB3A4004L, 0x46F0, 0x11D0, {0xB0, 0x8F, 0x00, 0x60, 0x97, 0x13, 0x05, 0x3F}};
const GUID GUID_DEVICE_INTERFACE_REMOVAL       = {0xCB3A4005L, 0x46F0, 0x11D0, {0xB0, 0x8F, 0x00, 0x60, 0x97, 0x13, 0x05, 0x3F}};
const GUID GUID_TARGET_DEVICE_QUERY_REMOVE     = {0xCB3A4006L, 0x46F0, 0x11D0, {0xB0, 0x8F, 0x00, 0x60, 0x97, 0x13, 0x05, 0x3F}};
const GUID GUID_TARGET_DEVICE_REMOVE_CANCELLED = {0xCB3A4007L, 0x46F0, 0x11D0, {0xB0, 0x8F, 0x00, 0x60, 0x97, 0x13, 0x05, 0x3F}};
const GUID GUID_TARGET_DEVICE_REMOVE_COMPLETE  = {0xCB3A4008L, 0x46F0, 0x11D0, {0xB0, 0x8F, 0x00, 0x60, 0x97, 0x13, 0x05, 0x3F}};
const GUID KS_CATEGORY_AUDIO                   = {0x6994AD04L, 0x93EF, 0x11D0, {0xA3, 0xCC, 0x00, 0xA0, 0xC9, 0x22, 0x31, 0x96}};
const GUID KS_CATEGORY_TOPOLOGY                = {0xDDA54A40, 0x1E4C, 0x11D1, {0xA0, 0x50, 0x40, 0x57, 0x05, 0xC1, 0x00, 0x00}};
const GUID DMOCATEGORY_ACOUSTIC_ECHO_CANCEL    = {0xBF963D80L, 0xC559, 0x11D0, {0x8A, 0x2B, 0x00, 0xA0, 0xC9, 0x25, 0x5A, 0xC1}};

NTSTATUS
OpenDevice(
    IN PUNICODE_STRING DeviceName,
    IN PHANDLE HandleOut,
    IN PFILE_OBJECT * FileObjectOut)
{
    NTSTATUS Status;
    HANDLE NodeHandle;
    PFILE_OBJECT FileObject;
    OBJECT_ATTRIBUTES ObjectAttributes;
    IO_STATUS_BLOCK IoStatusBlock;

    InitializeObjectAttributes(&ObjectAttributes, DeviceName, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);

    Status = ZwCreateFile(&NodeHandle,
                          GENERIC_READ | GENERIC_WRITE | SYNCHRONIZE,
                          &ObjectAttributes,
                          &IoStatusBlock,
                          NULL,
                          0,
                          0,
                          FILE_OPEN,
                          FILE_SYNCHRONOUS_IO_NONALERT,
                          NULL,
                          0);


    if (!NT_SUCCESS(Status))
    {
        DPRINT("ZwCreateFile failed with %x %S\n", Status, DeviceName->Buffer);
        return Status;
    }

    Status = ObReferenceObjectByHandle(NodeHandle, GENERIC_READ | GENERIC_WRITE, *IoFileObjectType, KernelMode, (PVOID*)&FileObject, NULL);
    if (!NT_SUCCESS(Status))
    {
        ZwClose(NodeHandle);
        DPRINT("ObReferenceObjectByHandle failed with %x\n", Status);
        return Status;
    }

    *HandleOut = NodeHandle;
    *FileObjectOut = FileObject;
    return Status;
}

/**
 * @brief Drops the open handle of an audio device so PnP can remove it.
 */
static
VOID
NTAPI
CloseAudioDevice(
    _In_ PKSAUDIO_DEVICE_ENTRY DeviceEntry)
{
    PSYSAUDIODEVEXT DeviceExtension = DeviceEntry->SysAudioDevice->DeviceExtension;
    PFILE_OBJECT FileObject;
    HANDLE Handle;
    KIRQL OldIrql;

    KeAcquireSpinLock(&DeviceExtension->Lock, &OldIrql);
    FileObject = DeviceEntry->FileObject;
    Handle = DeviceEntry->Handle;
    DeviceEntry->FileObject = NULL;
    DeviceEntry->Handle = NULL;
    KeReleaseSpinLock(&DeviceExtension->Lock, OldIrql);

    if (!FileObject)
        return;

    InterlockedDecrement((PLONG)&DeviceExtension->NumberOfKsAudioDevices);
    ObDereferenceObject(FileObject);
    ZwClose(Handle);
}

static
NTSTATUS
NTAPI
DeviceTargetChangeCallback(
    _In_ PVOID NotificationStructure,
    _In_ PVOID Context);

/**
 * @brief Opens an audio device entry and watches its device for removal.
 */
static
NTSTATUS
NTAPI
OpenAudioDevice(
    _In_ PKSAUDIO_DEVICE_ENTRY DeviceEntry)
{
    PSYSAUDIODEVEXT DeviceExtension = DeviceEntry->SysAudioDevice->DeviceExtension;
    PFILE_OBJECT FileObject;
    HANDLE Handle;
    NTSTATUS Status;
    KIRQL OldIrql;

    if (DeviceEntry->FileObject)
        return STATUS_SUCCESS;

    Status = OpenDevice(&DeviceEntry->DeviceName, &Handle, &FileObject);
    if (!NT_SUCCESS(Status))
        return Status;

    if (!DeviceEntry->TargetNotification)
    {
        Status = IoRegisterPlugPlayNotification(EventCategoryTargetDeviceChange,
                                                0,
                                                FileObject,
                                                DeviceEntry->SysAudioDevice->DriverObject,
                                                DeviceTargetChangeCallback,
                                                DeviceEntry,
                                                &DeviceEntry->TargetNotification);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("No removal notifications for %wZ, Status %x\n", &DeviceEntry->DeviceName, Status);
            DeviceEntry->TargetNotification = NULL;
        }
    }

    KeAcquireSpinLock(&DeviceExtension->Lock, &OldIrql);
    DeviceEntry->Handle = Handle;
    DeviceEntry->FileObject = FileObject;
    KeReleaseSpinLock(&DeviceExtension->Lock, OldIrql);

    InterlockedIncrement((PLONG)&DeviceExtension->NumberOfKsAudioDevices);
    return STATUS_SUCCESS;
}

static
VOID
NTAPI
StopWatchingAudioDevice(
    _In_ PKSAUDIO_DEVICE_ENTRY DeviceEntry)
{
    PVOID Notification = DeviceEntry->TargetNotification;

    DeviceEntry->TargetNotification = NULL;
    if (Notification)
        IoUnregisterPlugPlayNotification(Notification);
}

static
NTSTATUS
NTAPI
DeviceTargetChangeCallback(
    _In_ PVOID NotificationStructure,
    _In_ PVOID Context)
{
    PTARGET_DEVICE_REMOVAL_NOTIFICATION Event = NotificationStructure;
    PKSAUDIO_DEVICE_ENTRY DeviceEntry = Context;
    PSYSAUDIODEVEXT DeviceExtension = DeviceEntry->SysAudioDevice->DeviceExtension;

    KeWaitForSingleObject(&DeviceExtension->ArrivalLock, Executive, KernelMode, FALSE, NULL);

    if (IsEqualGUIDAligned(&Event->Event, &GUID_TARGET_DEVICE_QUERY_REMOVE))
    {
        CloseAudioDevice(DeviceEntry);
    }
    else if (IsEqualGUIDAligned(&Event->Event, &GUID_TARGET_DEVICE_REMOVE_CANCELLED))
    {
        if (DeviceEntry->Present)
            OpenAudioDevice(DeviceEntry);
    }
    else if (IsEqualGUIDAligned(&Event->Event, &GUID_TARGET_DEVICE_REMOVE_COMPLETE))
    {
        CloseAudioDevice(DeviceEntry);
        StopWatchingAudioDevice(DeviceEntry);
    }

    KeReleaseMutex(&DeviceExtension->ArrivalLock, FALSE);
    return STATUS_SUCCESS;
}

/**
 * @brief Finds the entry PnP reported under the given symbolic link.
 */
static
PKSAUDIO_DEVICE_ENTRY
NTAPI
FindAudioDevice(
    _In_ PSYSAUDIODEVEXT DeviceExtension,
    _In_ PUNICODE_STRING InterfaceName)
{
    PKSAUDIO_DEVICE_ENTRY DeviceEntry;
    PLIST_ENTRY Entry;
    KIRQL OldIrql;

    KeAcquireSpinLock(&DeviceExtension->Lock, &OldIrql);
    for (Entry = DeviceExtension->KsAudioDeviceList.Flink;
         Entry != &DeviceExtension->KsAudioDeviceList;
         Entry = Entry->Flink)
    {
        DeviceEntry = CONTAINING_RECORD(Entry, KSAUDIO_DEVICE_ENTRY, Entry);
        if (RtlEqualUnicodeString(&DeviceEntry->InterfaceName, InterfaceName, TRUE))
        {
            KeReleaseSpinLock(&DeviceExtension->Lock, OldIrql);
            return DeviceEntry;
        }
    }
    KeReleaseSpinLock(&DeviceExtension->Lock, OldIrql);

    return NULL;
}

static
VOID
NTAPI
FreeAudioDeviceEntry(
    _In_ PKSAUDIO_DEVICE_ENTRY DeviceEntry)
{
    if (DeviceEntry->DeviceName.Buffer)
        FreeItem(DeviceEntry->DeviceName.Buffer);
    if (DeviceEntry->InterfaceName.Buffer)
        FreeItem(DeviceEntry->InterfaceName.Buffer);
    FreeItem(DeviceEntry);
}

static
NTSTATUS
NTAPI
InsertAudioDevice(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PUNICODE_STRING DeviceName)
{
    PSYSAUDIODEVEXT DeviceExtension = DeviceObject->DeviceExtension;
    PKSAUDIO_DEVICE_ENTRY DeviceEntry;
    NTSTATUS Status;

    /* A device that comes back reuses its entry, clients may still point at it */
    DeviceEntry = FindAudioDevice(DeviceExtension, DeviceName);
    if (DeviceEntry)
    {
        DeviceEntry->Present = TRUE;
        return OpenAudioDevice(DeviceEntry);
    }

    DeviceEntry = AllocateItem(NonPagedPool, sizeof(*DeviceEntry));
    if (!DeviceEntry)
        return STATUS_INSUFFICIENT_RESOURCES;

    DeviceEntry->SysAudioDevice = DeviceObject;

    DeviceEntry->InterfaceName.MaximumLength = DeviceName->Length;
    DeviceEntry->InterfaceName.Buffer = AllocateItem(NonPagedPool, DeviceName->Length);
    DeviceEntry->DeviceName.MaximumLength = DeviceName->Length + 4 * sizeof(WCHAR);
    DeviceEntry->DeviceName.Buffer = AllocateItem(NonPagedPool, DeviceEntry->DeviceName.MaximumLength);
    if (!DeviceEntry->InterfaceName.Buffer || !DeviceEntry->DeviceName.Buffer)
    {
        FreeAudioDeviceEntry(DeviceEntry);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    RtlCopyUnicodeString(&DeviceEntry->InterfaceName, DeviceName);

    /* Some links open as reported, others only through the DOS device prefix */
    RtlCopyUnicodeString(&DeviceEntry->DeviceName, DeviceName);
    Status = OpenAudioDevice(DeviceEntry);
    if (!NT_SUCCESS(Status))
    {
        DeviceEntry->DeviceName.Length = 0;
        RtlAppendUnicodeToString(&DeviceEntry->DeviceName, L"\\??\\");
        RtlAppendUnicodeStringToString(&DeviceEntry->DeviceName, DeviceName);
        Status = OpenAudioDevice(DeviceEntry);
    }

    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Failed to open audio device %wZ, Status %x\n", DeviceName, Status);
        StopWatchingAudioDevice(DeviceEntry);
        FreeAudioDeviceEntry(DeviceEntry);
        return Status;
    }

    DeviceEntry->Present = TRUE;
    ExInterlockedInsertTailList(&DeviceExtension->KsAudioDeviceList, &DeviceEntry->Entry, &DeviceExtension->Lock);

    DPRINT("Opened audio device %u %wZ\n", DeviceExtension->NumberOfKsAudioDevices, &DeviceEntry->DeviceName);
    return STATUS_SUCCESS;
}

static
VOID
NTAPI
RemoveAudioDevice(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PUNICODE_STRING DeviceName)
{
    PKSAUDIO_DEVICE_ENTRY DeviceEntry;

    DeviceEntry = FindAudioDevice(DeviceObject->DeviceExtension, DeviceName);
    if (!DeviceEntry)
        return;

    DeviceEntry->Present = FALSE;
    CloseAudioDevice(DeviceEntry);
    StopWatchingAudioDevice(DeviceEntry);
}

NTSTATUS
NTAPI
DeviceInterfaceChangeCallback(
    _In_ PVOID NotificationStructure,
    _In_ PVOID Context)
{
    PDEVICE_INTERFACE_CHANGE_NOTIFICATION Event = NotificationStructure;
    PDEVICE_OBJECT DeviceObject = Context;
    PSYSAUDIODEVEXT DeviceExtension = DeviceObject->DeviceExtension;

    KeWaitForSingleObject(&DeviceExtension->ArrivalLock, Executive, KernelMode, FALSE, NULL);

    if (IsEqualGUIDAligned(&Event->Event, &GUID_DEVICE_INTERFACE_ARRIVAL))
        InsertAudioDevice(DeviceObject, Event->SymbolicLinkName);
    else if (IsEqualGUIDAligned(&Event->Event, &GUID_DEVICE_INTERFACE_REMOVAL))
        RemoveAudioDevice(DeviceObject, Event->SymbolicLinkName);

    KeReleaseMutex(&DeviceExtension->ArrivalLock, FALSE);
    return STATUS_SUCCESS;
}

NTSTATUS
SysAudioRegisterNotifications(
    IN PDRIVER_OBJECT  DriverObject,
    IN PDEVICE_OBJECT DeviceObject)
{
    NTSTATUS Status;
    PSYSAUDIODEVEXT DeviceExtension;

    DeviceExtension = (PSYSAUDIODEVEXT)DeviceObject->DeviceExtension;

    Status = IoRegisterPlugPlayNotification(EventCategoryDeviceInterfaceChange,
                                            PNPNOTIFY_DEVICE_INTERFACE_INCLUDE_EXISTING_INTERFACES,
                                            (PVOID)&KS_CATEGORY_AUDIO,
                                            DriverObject,
                                            DeviceInterfaceChangeCallback,
                                            (PVOID)DeviceObject,
                                            (PVOID*)&DeviceExtension->KsAudioNotificationEntry);

    if (!NT_SUCCESS(Status))
    {
        DPRINT("IoRegisterPlugPlayNotification failed with %x\n", Status);
    }

    Status = IoRegisterPlugPlayNotification(EventCategoryDeviceInterfaceChange,
                                            PNPNOTIFY_DEVICE_INTERFACE_INCLUDE_EXISTING_INTERFACES,
                                            (PVOID)&DMOCATEGORY_ACOUSTIC_ECHO_CANCEL,
                                            DriverObject,
                                            DeviceInterfaceChangeCallback,
                                            (PVOID)DeviceObject,
                                            (PVOID*)&DeviceExtension->EchoCancelNotificationEntry);

    if (!NT_SUCCESS(Status))
    {
        /* ignore failure for now */
        DPRINT("IoRegisterPlugPlayNotification failed for DMOCATEGORY_ACOUSTIC_ECHO_CANCEL\n", Status);
    }

    return STATUS_SUCCESS;
}



NTSTATUS
SysAudioRegisterDeviceInterfaces(
    IN PDEVICE_OBJECT DeviceObject)
{
    NTSTATUS Status;
    UNICODE_STRING SymbolicLink;

    Status = IoRegisterDeviceInterface(DeviceObject, &KSCATEGORY_PREFERRED_MIDIOUT_DEVICE, NULL, &SymbolicLink);
    if (NT_SUCCESS(Status))
    {
        IoSetDeviceInterfaceState(&SymbolicLink, TRUE);
        RtlFreeUnicodeString(&SymbolicLink);
    }
    else
    {
        DPRINT("Failed to register KSCATEGORY_PREFERRED_MIDIOUT_DEVICE interface Status %x\n", Status);
        return Status;
    }

    Status = IoRegisterDeviceInterface(DeviceObject, &KSCATEGORY_PREFERRED_WAVEIN_DEVICE, NULL, &SymbolicLink);
    if (NT_SUCCESS(Status))
    {
        IoSetDeviceInterfaceState(&SymbolicLink, TRUE);
        RtlFreeUnicodeString(&SymbolicLink);
    }
    else
    {
        DPRINT("Failed to register KSCATEGORY_PREFERRED_WAVEIN_DEVICE interface Status %x\n", Status);
        return Status;
    }

    Status = IoRegisterDeviceInterface(DeviceObject, &KSCATEGORY_PREFERRED_WAVEOUT_DEVICE, NULL, &SymbolicLink);
    if (NT_SUCCESS(Status))
    {
        IoSetDeviceInterfaceState(&SymbolicLink, TRUE);
        RtlFreeUnicodeString(&SymbolicLink);
    }
    else
    {
        DPRINT("Failed to register KSCATEGORY_PREFERRED_WAVEOUT_DEVICE interface Status %x\n", Status);
    }

    Status = IoRegisterDeviceInterface(DeviceObject, &KSCATEGORY_SYSAUDIO, NULL, &SymbolicLink);
    if (NT_SUCCESS(Status))
    {
        IoSetDeviceInterfaceState(&SymbolicLink, TRUE);
        RtlFreeUnicodeString(&SymbolicLink);
    }
    else
    {
        DPRINT("Failed to register KSCATEGORY_SYSAUDIO interface Status %x\n", Status);
    }

    return Status;
}
