/*
 * PROJECT:     ReactOS HID Stack
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Multi-touch device configuration collection driver
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/* INCLUDES *******************************************************************/

#include <ntifs.h>
#include <hidclass.h>
#include <mtconfig_msg.h>

#define NDEBUG
#include <debug.h>

/* GLOBALS ********************************************************************/

#define MTCONFIG_TAG                'gfCM'

/* Kernel callers hand a feature report in through this code, it leaves the filter as a set feature */
#define IOCTL_MTCONFIG_SET_FEATURE  HID_IN_CTL_CODE(132)

/* A failed configuration is sent again this many times */
#define MTCONFIG_MAX_RETRIES        2

#define MTCONFIG_INFO_CODE_INTEGRITY    103
#define MTCONFIG_CODE_INTEGRITY_TESTSIGN 0x00000002

typedef struct _MTCONFIG_CODE_INTEGRITY
{
    ULONG Length;
    ULONG Options;
} MTCONFIG_CODE_INTEGRITY, *PMTCONFIG_CODE_INTEGRITY;

NTSYSAPI
NTSTATUS
NTAPI
ZwQuerySystemInformation(
    _In_ ULONG SystemInformationClass,
    _Out_writes_bytes_opt_(SystemInformationLength) PVOID SystemInformation,
    _In_ ULONG SystemInformationLength,
    _Out_opt_ PULONG ReturnLength);

typedef struct _MTCONFIG_EXTENSION
{
    PDEVICE_OBJECT Self;
    PDEVICE_OBJECT LowerDevice;
    PDEVICE_OBJECT Pdo;
    IO_REMOVE_LOCK RemoveLock;
    BOOLEAN TestSigning;
} MTCONFIG_EXTENSION, *PMTCONFIG_EXTENSION;

typedef struct _MTCONFIG_COMMAND
{
    PIO_WORKITEM WorkItem;
    PMTCONFIG_EXTENSION Extension;
    ULONG Length;
    UCHAR Report[ANYSIZE_ARRAY];
} MTCONFIG_COMMAND, *PMTCONFIG_COMMAND;

DRIVER_INITIALIZE DriverEntry;
static DRIVER_ADD_DEVICE MtConfigAddDevice;
static DRIVER_UNLOAD MtConfigUnload;
static DRIVER_DISPATCH MtConfigDispatchPassThrough;
static DRIVER_DISPATCH MtConfigDispatchPnp;
static DRIVER_DISPATCH MtConfigDispatchPower;
static DRIVER_DISPATCH MtConfigDispatchDeviceControl;
static IO_WORKITEM_ROUTINE MtConfigSendCommand;

static PDRIVER_OBJECT MtConfigDriverObject;

/* FUNCTIONS ******************************************************************/

/**
 * @brief
 * Records a configuration the device refused, under the event the Windows driver uses.
 */
static
VOID
NTAPI
MtConfigLogFailure(
    _In_ NTSTATUS Status)
{
    PIO_ERROR_LOG_PACKET Entry;

    Entry = IoAllocateErrorLogEntry(MtConfigDriverObject, sizeof(IO_ERROR_LOG_PACKET));
    if (!Entry)
        return;

    RtlZeroMemory(Entry, sizeof(*Entry));
    Entry->ErrorCode = MTCONFIG_INPUT_MODE_FAILED;
    Entry->FinalStatus = Status;
    IoWriteErrorLogEntry(Entry);
}

/**
 * @brief
 * Sends one feature report down through a handle of its own, so the class driver sees an open file.
 */
static
NTSTATUS
NTAPI
MtConfigSendReport(
    _In_ PMTCONFIG_COMMAND Command)
{
    OBJECT_ATTRIBUTES ObjectAttributes;
    UNICODE_STRING PdoName;
    IO_STATUS_BLOCK Iosb;
    WCHAR NameBuffer[256];
    HANDLE Handle;
    ULONG Length;
    NTSTATUS Status;

    Status = IoGetDeviceProperty(Command->Extension->Pdo,
                                 DevicePropertyPhysicalDeviceObjectName,
                                 sizeof(NameBuffer) - sizeof(WCHAR),
                                 NameBuffer,
                                 &Length);
    if (!NT_SUCCESS(Status))
        return Status;

    NameBuffer[Length / sizeof(WCHAR)] = UNICODE_NULL;
    RtlInitUnicodeString(&PdoName, NameBuffer);

    InitializeObjectAttributes(&ObjectAttributes, &PdoName, OBJ_KERNEL_HANDLE, NULL, NULL);
    Status = ZwOpenFile(&Handle,
                        FILE_READ_ATTRIBUTES | SYNCHRONIZE,
                        &ObjectAttributes,
                        &Iosb,
                        FILE_SHARE_READ | FILE_SHARE_WRITE,
                        FILE_SYNCHRONOUS_IO_NONALERT);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = ZwDeviceIoControlFile(Handle, NULL, NULL, NULL, &Iosb,
                                   IOCTL_MTCONFIG_SET_FEATURE,
                                   Command->Report, Command->Length,
                                   NULL, 0);
    ZwClose(Handle);
    return Status;
}

/**
 * @brief
 * Applies a captured configuration, sending it again when the device refuses it.
 */
static
VOID
NTAPI
MtConfigSendCommand(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_opt_ PVOID Context)
{
    PMTCONFIG_COMMAND Command = Context;
    PMTCONFIG_EXTENSION Extension = Command->Extension;
    ULONG Attempt;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(DeviceObject);

    for (Attempt = 0; ; Attempt++)
    {
        Status = MtConfigSendReport(Command);
        if (NT_SUCCESS(Status) || Status == STATUS_CANCELLED)
            break;

        DPRINT1("Input mode configuration failed, 0x%lx\n", Status);
        MtConfigLogFailure(Status);

        if (Attempt >= MTCONFIG_MAX_RETRIES)
            break;
    }

    IoReleaseRemoveLock(&Extension->RemoveLock, Command);
    IoFreeWorkItem(Command->WorkItem);
    ExFreePoolWithTag(Command, MTCONFIG_TAG);
}

/**
 * @brief
 * Takes a set feature request: kernel callers get it applied in the background, user mode is
 * ignored unless test signing is on.
 */
static
NTSTATUS
NTAPI
MtConfigCaptureSetFeature(
    _In_ PMTCONFIG_EXTENSION Extension,
    _In_ PIRP Irp,
    _In_ ULONG InputLength)
{
    PMTCONFIG_COMMAND Command;
    NTSTATUS Status;

    if (Irp->RequestorMode == UserMode && !Extension->TestSigning)
        return STATUS_SUCCESS;

    if (InputLength == 0 || !Irp->AssociatedIrp.SystemBuffer)
        return STATUS_SUCCESS;

    Command = ExAllocatePoolZero(NonPagedPool,
                                 FIELD_OFFSET(MTCONFIG_COMMAND, Report[InputLength]),
                                 MTCONFIG_TAG);
    if (!Command)
        return STATUS_SUCCESS;

    Command->WorkItem = IoAllocateWorkItem(Extension->Self);
    if (!Command->WorkItem)
    {
        ExFreePoolWithTag(Command, MTCONFIG_TAG);
        return STATUS_SUCCESS;
    }

    Status = IoAcquireRemoveLock(&Extension->RemoveLock, Command);
    if (!NT_SUCCESS(Status))
    {
        IoFreeWorkItem(Command->WorkItem);
        ExFreePoolWithTag(Command, MTCONFIG_TAG);
        return Status;
    }

    Command->Extension = Extension;
    Command->Length = InputLength;
    RtlCopyMemory(Command->Report, Irp->AssociatedIrp.SystemBuffer, InputLength);

    IoQueueWorkItem(Command->WorkItem, MtConfigSendCommand, DelayedWorkQueue, Command);
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
MtConfigDispatchDeviceControl(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PMTCONFIG_EXTENSION Extension = DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION IoStack = IoGetCurrentIrpStackLocation(Irp);
    ULONG IoControlCode = IoStack->Parameters.DeviceIoControl.IoControlCode;
    NTSTATUS Status;

    Status = IoAcquireRemoveLock(&Extension->RemoveLock, Irp);
    if (!NT_SUCCESS(Status))
    {
        Irp->IoStatus.Status = Status;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return Status;
    }

    if (IoControlCode == IOCTL_HID_SET_FEATURE)
    {
        Status = MtConfigCaptureSetFeature(Extension, Irp, IoStack->Parameters.DeviceIoControl.InputBufferLength);
        Irp->IoStatus.Status = Status;
        Irp->IoStatus.Information = 0;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        IoReleaseRemoveLock(&Extension->RemoveLock, Irp);
        return Status;
    }

    if (IoControlCode == IOCTL_MTCONFIG_SET_FEATURE)
    {
        /* Only this driver sends the private code, anyone else in user mode is ignored */
        if (Irp->RequestorMode == UserMode)
        {
            Irp->IoStatus.Status = STATUS_SUCCESS;
            Irp->IoStatus.Information = 0;
            IoCompleteRequest(Irp, IO_NO_INCREMENT);
            IoReleaseRemoveLock(&Extension->RemoveLock, Irp);
            return STATUS_SUCCESS;
        }

        IoStack->Parameters.DeviceIoControl.IoControlCode = IOCTL_HID_SET_FEATURE;
    }

    IoSkipCurrentIrpStackLocation(Irp);
    Status = IoCallDriver(Extension->LowerDevice, Irp);
    IoReleaseRemoveLock(&Extension->RemoveLock, Irp);
    return Status;
}

static
NTSTATUS
NTAPI
MtConfigDispatchPassThrough(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PMTCONFIG_EXTENSION Extension = DeviceObject->DeviceExtension;
    NTSTATUS Status;

    Status = IoAcquireRemoveLock(&Extension->RemoveLock, Irp);
    if (!NT_SUCCESS(Status))
    {
        Irp->IoStatus.Status = Status;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return Status;
    }

    IoSkipCurrentIrpStackLocation(Irp);
    Status = IoCallDriver(Extension->LowerDevice, Irp);
    IoReleaseRemoveLock(&Extension->RemoveLock, Irp);
    return Status;
}

static
NTSTATUS
NTAPI
MtConfigDispatchPower(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PMTCONFIG_EXTENSION Extension = DeviceObject->DeviceExtension;
    NTSTATUS Status;

    Status = IoAcquireRemoveLock(&Extension->RemoveLock, Irp);
    if (!NT_SUCCESS(Status))
    {
        PoStartNextPowerIrp(Irp);
        Irp->IoStatus.Status = Status;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return Status;
    }

    PoStartNextPowerIrp(Irp);
    IoSkipCurrentIrpStackLocation(Irp);
    Status = PoCallDriver(Extension->LowerDevice, Irp);
    IoReleaseRemoveLock(&Extension->RemoveLock, Irp);
    return Status;
}

static
NTSTATUS
NTAPI
MtConfigDispatchPnp(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PMTCONFIG_EXTENSION Extension = DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION IoStack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS Status;

    Status = IoAcquireRemoveLock(&Extension->RemoveLock, Irp);
    if (!NT_SUCCESS(Status))
    {
        Irp->IoStatus.Status = Status;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return Status;
    }

    if (IoStack->MinorFunction == IRP_MN_REMOVE_DEVICE)
    {
        /* Wait for configurations still being sent before the stack goes away */
        IoReleaseRemoveLockAndWait(&Extension->RemoveLock, Irp);

        IoSkipCurrentIrpStackLocation(Irp);
        Status = IoCallDriver(Extension->LowerDevice, Irp);

        IoDetachDevice(Extension->LowerDevice);
        IoDeleteDevice(DeviceObject);
        return Status;
    }

    IoSkipCurrentIrpStackLocation(Irp);
    Status = IoCallDriver(Extension->LowerDevice, Irp);
    IoReleaseRemoveLock(&Extension->RemoveLock, Irp);
    return Status;
}

static
NTSTATUS
NTAPI
MtConfigAddDevice(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PDEVICE_OBJECT PhysicalDeviceObject)
{
    MTCONFIG_CODE_INTEGRITY CodeIntegrity;
    PMTCONFIG_EXTENSION Extension;
    PDEVICE_OBJECT DeviceObject;
    NTSTATUS Status;

    Status = IoCreateDevice(DriverObject,
                            sizeof(*Extension),
                            NULL,
                            FILE_DEVICE_UNKNOWN,
                            FILE_DEVICE_SECURE_OPEN,
                            FALSE,
                            &DeviceObject);
    if (!NT_SUCCESS(Status))
        return Status;

    Extension = DeviceObject->DeviceExtension;
    RtlZeroMemory(Extension, sizeof(*Extension));
    Extension->Self = DeviceObject;
    Extension->Pdo = PhysicalDeviceObject;
    IoInitializeRemoveLock(&Extension->RemoveLock, MTCONFIG_TAG, 0, 0);

    Extension->LowerDevice = IoAttachDeviceToDeviceStack(DeviceObject, PhysicalDeviceObject);
    if (!Extension->LowerDevice)
    {
        IoDeleteDevice(DeviceObject);
        return STATUS_NO_SUCH_DEVICE;
    }

    /* User mode may only change the input mode on a test signed system */
    CodeIntegrity.Length = sizeof(CodeIntegrity);
    CodeIntegrity.Options = 0;
    if (NT_SUCCESS(ZwQuerySystemInformation(MTCONFIG_INFO_CODE_INTEGRITY,
                                            &CodeIntegrity,
                                            sizeof(CodeIntegrity),
                                            NULL)) &&
        (CodeIntegrity.Options & MTCONFIG_CODE_INTEGRITY_TESTSIGN))
    {
        Extension->TestSigning = TRUE;
    }

    DeviceObject->Flags |= Extension->LowerDevice->Flags & (DO_BUFFERED_IO | DO_DIRECT_IO | DO_POWER_PAGABLE);
    DeviceObject->DeviceType = Extension->LowerDevice->DeviceType;
    DeviceObject->Characteristics = Extension->LowerDevice->Characteristics;
    DeviceObject->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

static
VOID
NTAPI
MtConfigUnload(
    _In_ PDRIVER_OBJECT DriverObject)
{
    UNREFERENCED_PARAMETER(DriverObject);
}

NTSTATUS
NTAPI
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath)
{
    ULONG Index;

    UNREFERENCED_PARAMETER(RegistryPath);

    MtConfigDriverObject = DriverObject;

    for (Index = 0; Index <= IRP_MJ_MAXIMUM_FUNCTION; Index++)
        DriverObject->MajorFunction[Index] = MtConfigDispatchPassThrough;

    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = MtConfigDispatchDeviceControl;
    DriverObject->MajorFunction[IRP_MJ_PNP] = MtConfigDispatchPnp;
    DriverObject->MajorFunction[IRP_MJ_POWER] = MtConfigDispatchPower;
    DriverObject->DriverExtension->AddDevice = MtConfigAddDevice;
    DriverObject->DriverUnload = MtConfigUnload;
    return STATUS_SUCCESS;
}

/* EOF */
