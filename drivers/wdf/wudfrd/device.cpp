/*
 * PROJECT:     ReactOS User Mode Driver Framework Reflector
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Reflector device objects and the driver manager control device
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "wudfrd.h"

#define NDEBUG
#include <debug.h>

/* Room for L"\\Device\\" and L"\\DosDevices\\" in front of a WDM name */
#define RD_DEVICE_PREFIX_CCH 8
#define RD_DOS_PREFIX_CCH 12
#define RD_MAX_WDM_NAME_CCH 0xFFF6

PWSTR
NTAPI
RdDuplicateString(
    _In_ PCWSTR Source)
{
    SIZE_T Cb;
    PWSTR Copy;

    if (!NT_SUCCESS(RtlStringCbLengthW(Source, NTSTRSAFE_MAX_CCH * sizeof(WCHAR), &Cb)))
        return NULL;

    Copy = (PWSTR)ExAllocatePool2(POOL_FLAG_NON_PAGED, Cb + sizeof(WCHAR), RD_POOL_TAG);
    if (Copy != NULL)
        RtlCopyMemory(Copy, Source, Cb + sizeof(WCHAR));

    return Copy;
}

/* Builds an absolute descriptor whose DACL grants GENERIC_ALL to one SID */
PSECURITY_DESCRIPTOR
NTAPI
RdBuildSidOnlyDescriptor(
    _In_ PSID Sid)
{
    PSECURITY_DESCRIPTOR Descriptor;
    ULONG AclCb;
    PACL Acl;

    AclCb = sizeof(ACL) + sizeof(ACCESS_ALLOWED_ACE) - sizeof(ULONG) + RtlLengthSid(Sid);

    Descriptor = ExAllocatePool2(POOL_FLAG_PAGED, sizeof(SECURITY_DESCRIPTOR) + AclCb, RD_POOL_TAG);
    if (Descriptor == NULL)
        return NULL;

    Acl = (PACL)((PUCHAR)Descriptor + sizeof(SECURITY_DESCRIPTOR));

    if (!NT_SUCCESS(RtlCreateSecurityDescriptor(Descriptor, SECURITY_DESCRIPTOR_REVISION)) ||
        !NT_SUCCESS(RtlCreateAcl(Acl, AclCb, ACL_REVISION)) ||
        !NT_SUCCESS(RtlAddAccessAllowedAce(Acl, ACL_REVISION, GENERIC_ALL, Sid)) ||
        !NT_SUCCESS(RtlSetDaclSecurityDescriptor(Descriptor, TRUE, Acl, FALSE)))
    {
        ExFreePoolWithTag(Descriptor, RD_POOL_TAG);
        return NULL;
    }

    return Descriptor;
}

static
BOOLEAN
RdIsDeviceTypeAllowed(
    _In_ ULONG DeviceType)
{
    switch (DeviceType)
    {
        /* Storage and file system stacks never run under the reflector */
        case FILE_DEVICE_CD_ROM:
        case FILE_DEVICE_CD_ROM_FILE_SYSTEM:
        case FILE_DEVICE_DISK:
        case FILE_DEVICE_DISK_FILE_SYSTEM:
        case FILE_DEVICE_FILE_SYSTEM:
        case FILE_DEVICE_NETWORK_FILE_SYSTEM:
        case FILE_DEVICE_TAPE:
        case FILE_DEVICE_TAPE_FILE_SYSTEM:
        case FILE_DEVICE_VIRTUAL_DISK:
        case FILE_DEVICE_DFS_FILE_SYSTEM:
            return FALSE;

        default:
            return TRUE;
    }
}

/* Base device */

ReflectorDevice::ReflectorDevice(
    _In_ ReflectorDriver *Driver,
    _In_ PCWSTR Name,
    _In_opt_ PCWSTR WdmName,
    _In_ ULONG DeviceType) :
    m_Driver(Driver),
    m_Status(STATUS_SUCCESS),
    m_Name(NULL),
    m_DeviceObject(NULL),
    m_LowerDevice(NULL),
    m_RemoveLock(NULL),
    m_Deleting(FALSE)
{
    PRD_DEVICE_EXTENSION Extension;
    UNICODE_STRING NtName;
    PWSTR NtBuffer = NULL;
    PWSTR DosBuffer = NULL;
    SIZE_T NameCch = 0;
    NTSTATUS Status;

    RtlInitUnicodeString(&m_DosName, NULL);
    RtlInitUnicodeString(&NtName, NULL);

    m_Name = RdDuplicateString(Name);
    if (m_Name == NULL)
    {
        Status = STATUS_NO_MEMORY;
        goto Exit;
    }

    if (!RdIsDeviceTypeAllowed(DeviceType))
    {
        DPRINT1("WUDFRd: Device type 0x%lx is not supported\n", DeviceType);
        Status = STATUS_INVALID_PARAMETER;
        goto Exit;
    }

    if (WdmName != NULL)
    {
        Status = RtlStringCchLengthW(WdmName, RD_MAX_WDM_NAME_CCH, &NameCch);
        if (!NT_SUCCESS(Status))
            goto Exit;

        NameCch += 1;
        NtBuffer = (PWSTR)ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                          (NameCch + RD_DEVICE_PREFIX_CCH) * sizeof(WCHAR),
                                          RD_POOL_TAG);
        if (NtBuffer == NULL)
        {
            Status = STATUS_NO_MEMORY;
            goto Exit;
        }

        Status = RtlStringCchPrintfW(NtBuffer, NameCch + RD_DEVICE_PREFIX_CCH, L"\\Device\\%s", WdmName);
        if (!NT_SUCCESS(Status))
            goto Exit;

        RtlInitUnicodeString(&NtName, NtBuffer);
    }

    Status = IoCreateDevice(Driver->DriverObject(),
                            sizeof(RD_DEVICE_EXTENSION),
                            (WdmName != NULL) ? &NtName : NULL,
                            DeviceType,
                            FILE_DEVICE_SECURE_OPEN,
                            FALSE,
                            &m_DeviceObject);
    if (!NT_SUCCESS(Status))
    {
        m_DeviceObject = NULL;
        goto Exit;
    }

    Extension = (PRD_DEVICE_EXTENSION)m_DeviceObject->DeviceExtension;
    Extension->Owner = this;

    if (WdmName != NULL)
    {
        if (NameCch + RD_DOS_PREFIX_CCH + 1 >= 0xFFFF)
        {
            Status = STATUS_INVALID_PARAMETER;
            goto Exit;
        }

        DosBuffer = (PWSTR)ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                           (NameCch + RD_DOS_PREFIX_CCH + 1) * sizeof(WCHAR),
                                           RD_POOL_TAG);
        if (DosBuffer == NULL)
        {
            Status = STATUS_NO_MEMORY;
            goto Exit;
        }

        Status = RtlStringCchPrintfW(DosBuffer, NameCch + RD_DOS_PREFIX_CCH + 1, L"\\DosDevices\\%s", WdmName);
        if (!NT_SUCCESS(Status))
            goto Exit;

        /* From here on the destructor owns the buffer */
        RtlInitUnicodeString(&m_DosName, DosBuffer);
        DosBuffer = NULL;

        Status = IoCreateSymbolicLink(&m_DosName, &NtName);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("WUDFRd: Symbolic link %wZ failed (0x%lx)\n", &m_DosName, Status);
            ExFreePoolWithTag(m_DosName.Buffer, RD_POOL_TAG);
            RtlInitUnicodeString(&m_DosName, NULL);
            goto Exit;
        }
    }

    /* The device holds its own lock until MarkForDelete drops it */
    m_RemoveLock = &Extension->RemoveLock;
    IoInitializeRemoveLock(m_RemoveLock, RD_REMOVE_LOCK_TAG, RD_REMOVE_LOCK_MINUTES, 0);

    Status = IoAcquireRemoveLock(m_RemoveLock, this);
    if (!NT_SUCCESS(Status))
        m_RemoveLock = NULL;

Exit:
    if (NtBuffer != NULL)
        ExFreePoolWithTag(NtBuffer, RD_POOL_TAG);

    if (DosBuffer != NULL)
        ExFreePoolWithTag(DosBuffer, RD_POOL_TAG);

    m_Status = Status;
}

ReflectorDevice::~ReflectorDevice()
{
    if (m_DeviceObject != NULL)
        IoDeleteDevice(m_DeviceObject);

    if (m_DosName.Buffer != NULL)
    {
        IoDeleteSymbolicLink(&m_DosName);
        ExFreePoolWithTag(m_DosName.Buffer, RD_POOL_TAG);
    }

    if (m_Name != NULL)
        ExFreePoolWithTag(m_Name, RD_POOL_TAG);
}

VOID
ReflectorDevice::MarkForDelete(VOID)
{
    m_Deleting = TRUE;

    if (m_RemoveLock != NULL)
        IoReleaseRemoveLockAndWait(m_RemoveLock, this);
}

VOID
ReflectorDevice::ReleaseRemoveLock(
    _In_ PVOID Tag,
    _In_ UCHAR MajorFunction)
{
    /* Close and cleanup never took the lock in RdDispatch */
    if (MajorFunction != IRP_MJ_CLOSE && MajorFunction != IRP_MJ_CLEANUP)
        IoReleaseRemoveLock(m_RemoveLock, Tag);
}

NTSTATUS
ReflectorDevice::CompleteAndRelease(
    _In_ PIRP Irp,
    _In_ NTSTATUS Status)
{
    UCHAR MajorFunction = IoGetCurrentIrpStackLocation(Irp)->MajorFunction;

    Irp->IoStatus.Status = Status;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    ReleaseRemoveLock(Irp, MajorFunction);

    return Status;
}

NTSTATUS
NTAPI
ReflectorDevice::ForwardCompletion(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_reads_opt_(_Inexpressible_("varies")) PVOID Context)
{
    PRD_DEVICE_EXTENSION Extension = (PRD_DEVICE_EXTENSION)DeviceObject->DeviceExtension;

    UNREFERENCED_PARAMETER(Context);

    if (Irp->PendingReturned)
        IoMarkIrpPending(Irp);

    Extension->Owner->ReleaseRemoveLock(Irp, IoGetCurrentIrpStackLocation(Irp)->MajorFunction);
    return STATUS_CONTINUE_COMPLETION;
}

NTSTATUS
ReflectorDevice::ForwardOrComplete(
    _In_ PIRP Irp)
{
    UCHAR MajorFunction = IoGetCurrentIrpStackLocation(Irp)->MajorFunction;
    NTSTATUS Status;

    if (MajorFunction == IRP_MJ_POWER)
        PoStartNextPowerIrp(Irp);

    /* Control devices have nobody below them and finish the IRP as it is */
    if (m_LowerDevice == NULL)
    {
        Status = Irp->IoStatus.Status;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        ReleaseRemoveLock(Irp, MajorFunction);
        return Status;
    }

    IoCopyCurrentIrpStackLocationToNext(Irp);
    IoSetCompletionRoutine(Irp, ForwardCompletion, this, TRUE, TRUE, TRUE);

    if (MajorFunction == IRP_MJ_POWER)
        return PoCallDriver(m_LowerDevice, Irp);

    return IoCallDriver(m_LowerDevice, Irp);
}

NTSTATUS
ReflectorDevice::DispatchIrp(
    _In_ PIRP Irp)
{
    switch (IoGetCurrentIrpStackLocation(Irp)->MajorFunction)
    {
        case IRP_MJ_CREATE:
            return OnCreate(Irp);

        case IRP_MJ_CLOSE:
            return OnClose(Irp);

        case IRP_MJ_QUERY_INFORMATION:
        case IRP_MJ_SET_INFORMATION:
            return OnQuerySetInformation(Irp);

        case IRP_MJ_DEVICE_CONTROL:
            return OnDeviceControl(Irp);

        case IRP_MJ_PNP:
            return OnPnp(Irp);

        case IRP_MJ_POWER:
            return OnPower(Irp);

        case IRP_MJ_CREATE_NAMED_PIPE:
        case IRP_MJ_CREATE_MAILSLOT:
            return CompleteAndRelease(Irp, STATUS_NOT_SUPPORTED);

        default:
            return OnOther(Irp);
    }
}

/* Driver manager control device */

MgrControlDevice::MgrControlDevice(
    _In_ ReflectorDriver *Driver,
    _In_ PCWSTR Name,
    _In_ HANDLE ServiceProcessId) :
    ReflectorDevice(Driver, Name, Name, FILE_DEVICE_UNKNOWN),
    m_ServiceProcessId(ServiceProcessId)
{
    PSECURITY_DESCRIPTOR Descriptor;
    HANDLE Handle = NULL;
    NTSTATUS Status = m_Status;

    if (!NT_SUCCESS(Status))
        return;

    /* Only LocalSystem may open it, the driver manager included */
    Descriptor = RdBuildSidOnlyDescriptor(SeExports->SeLocalSystemSid);
    if (Descriptor == NULL)
    {
        m_Status = STATUS_INSUFFICIENT_RESOURCES;
        return;
    }

    Status = ObOpenObjectByPointer(m_DeviceObject,
                                   OBJ_KERNEL_HANDLE,
                                   NULL,
                                   WRITE_DAC,
                                   NULL,
                                   KernelMode,
                                   &Handle);
    if (NT_SUCCESS(Status))
    {
        Status = ZwSetSecurityObject(Handle, DACL_SECURITY_INFORMATION, Descriptor);
        ZwClose(Handle);
    }

    ExFreePoolWithTag(Descriptor, RD_POOL_TAG);

    if (!NT_SUCCESS(Status))
    {
        DPRINT1("WUDFRd: Securing %S failed (0x%lx)\n", m_Name, Status);
        m_Status = Status;
        return;
    }

    m_DeviceObject->StackSize = 1;
    m_DeviceObject->Flags |= DO_BUFFERED_IO;
    m_DeviceObject->Flags &= ~DO_DEVICE_INITIALIZING;
}

VOID
MgrControlDevice::ReleaseRemoveLock(
    _In_ PVOID Tag,
    _In_ UCHAR MajorFunction)
{
    /* Close gives back the hold its create took, cleanup holds nothing */
    if (MajorFunction == IRP_MJ_CLOSE)
        IoReleaseRemoveLock(m_RemoveLock, this);
    else if (MajorFunction != IRP_MJ_CLEANUP)
        IoReleaseRemoveLock(m_RemoveLock, Tag);
}

NTSTATUS
MgrControlDevice::OnCreate(
    _In_ PIRP Irp)
{
    NTSTATUS Status;

    /* Every open handle keeps the device alive until its close */
    Status = IoAcquireRemoveLock(m_RemoveLock, this);

    Irp->IoStatus.Status = Status;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    ReleaseRemoveLock(Irp, IRP_MJ_CREATE);

    return Status;
}

NTSTATUS
MgrControlDevice::OnClose(
    _In_ PIRP Irp)
{
    Irp->IoStatus.Status = STATUS_SUCCESS;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    ReleaseRemoveLock(Irp, IRP_MJ_CLOSE);

    return STATUS_SUCCESS;
}

NTSTATUS
MgrControlDevice::OnQuerySetInformation(
    _In_ PIRP Irp)
{
    if (IoGetCurrentIrpStackLocation(Irp)->MajorFunction != IRP_MJ_QUERY_INFORMATION)
        return ForwardOrComplete(Irp);

    return CompleteAndRelease(Irp, STATUS_NOT_SUPPORTED);
}

NTSTATUS
MgrControlDevice::OnDeviceControl(
    _In_ PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);

    if (Stack->Parameters.DeviceIoControl.IoControlCode != WUDF_PROCMGMT_SET_PROCESS_ID)
        return CompleteAndRelease(Irp, STATUS_NOT_IMPLEMENTED);

    return CompleteAndRelease(Irp, m_Driver->SetProcessId(Irp));
}
