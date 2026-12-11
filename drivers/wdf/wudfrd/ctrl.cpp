/*
 * PROJECT:     ReactOS User Mode Driver Framework Reflector
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Per device control object the host uses to reach the reflector and the lower stack
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "wudfrd.h"

#define NDEBUG
#include <debug.h>

/* What administrators, everyone and restricted callers may do with the device */
#define RD_CTRL_OPEN_ACCESS (GENERIC_READ | GENERIC_WRITE | GENERIC_EXECUTE)

RdCtrlDevice::RdCtrlDevice(
    _In_ ReflectorDriver *Driver,
    _In_ PCWSTR Name,
    _In_ PDEVICE_OBJECT Pdo,
    _In_ PDEVICE_OBJECT LowerDevice,
    _In_ HANDLE HostProcessId) :
    ReflectorDevice(Driver, Name, Name, Pdo->DeviceType),
    m_HostProcessId(HostProcessId),
    m_ControlOpens(0),
    m_LowerOpens(0)
{
    NTSTATUS Status;

    RtlZeroMemory(m_ReferenceStrings, sizeof(m_ReferenceStrings));

    if (!NT_SUCCESS(m_Status))
        return;

    Status = Secure();
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("WUDFRd: Securing %S failed (0x%lx)\n", m_Name, Status);
        m_Status = Status;
        return;
    }

    /* Opens without a reference string go straight to the stack under the FDO */
    ObReferenceObject(LowerDevice);
    m_LowerDevice = LowerDevice;

    m_DeviceObject->Flags |= LowerDevice->Flags;
    m_DeviceObject->Characteristics = LowerDevice->Characteristics;
    m_DeviceObject->AlignmentRequirement = LowerDevice->AlignmentRequirement;
    m_DeviceObject->Flags &= ~DO_EXCLUSIVE;
    m_DeviceObject->StackSize = LowerDevice->StackSize + 1;

    Status = BuildReferenceStrings();
    if (!NT_SUCCESS(Status))
    {
        m_Status = Status;
        return;
    }

    m_DeviceObject->Flags &= ~DO_DEVICE_INITIALIZING;
}

RdCtrlDevice::~RdCtrlDevice()
{
    ULONG Index;

    for (Index = 0; Index < RTL_NUMBER_OF(m_ReferenceStrings); Index++)
    {
        if (m_ReferenceStrings[Index].Buffer != NULL)
            ExFreePoolWithTag(m_ReferenceStrings[Index].Buffer, RD_POOL_TAG);
    }

    if (m_LowerDevice != NULL)
    {
        ObDereferenceObject(m_LowerDevice);
        m_LowerDevice = NULL;
    }
}

/* LocalSystem gets everything; administrators, everyone and restricted code may read, write and execute */
NTSTATUS
RdCtrlDevice::Secure(VOID)
{
    PSID Readers[] = { SeExports->SeAliasAdminsSid, SeExports->SeWorldSid, SeExports->SeRestrictedSid };
    PSECURITY_DESCRIPTOR Descriptor;
    HANDLE Handle;
    ULONG AclCb;
    ULONG Index;
    PACL Acl;
    NTSTATUS Status;

    AclCb = sizeof(ACL) + sizeof(ACCESS_ALLOWED_ACE) + RtlLengthSid(SeExports->SeLocalSystemSid);
    for (Index = 0; Index < RTL_NUMBER_OF(Readers); Index++)
        AclCb += sizeof(ACCESS_ALLOWED_ACE) + RtlLengthSid(Readers[Index]);

    Descriptor = ExAllocatePool2(POOL_FLAG_PAGED, sizeof(SECURITY_DESCRIPTOR) + AclCb, RD_POOL_TAG);
    if (Descriptor == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Acl = (PACL)((PUCHAR)Descriptor + sizeof(SECURITY_DESCRIPTOR));

    Status = RtlCreateSecurityDescriptor(Descriptor, SECURITY_DESCRIPTOR_REVISION);
    if (NT_SUCCESS(Status))
        Status = RtlCreateAcl(Acl, AclCb, ACL_REVISION);

    if (NT_SUCCESS(Status))
        Status = RtlAddAccessAllowedAce(Acl, ACL_REVISION, GENERIC_ALL, SeExports->SeLocalSystemSid);

    for (Index = 0; NT_SUCCESS(Status) && Index < RTL_NUMBER_OF(Readers); Index++)
        Status = RtlAddAccessAllowedAce(Acl, ACL_REVISION, RD_CTRL_OPEN_ACCESS, Readers[Index]);

    if (NT_SUCCESS(Status))
        Status = RtlSetDaclSecurityDescriptor(Descriptor, TRUE, Acl, FALSE);

    if (!NT_SUCCESS(Status))
        goto Exit;

    /* Nothing inherited from the directory may widen it */
    ((PISECURITY_DESCRIPTOR)Descriptor)->Control |= SE_DACL_PROTECTED;

    Status = ObOpenObjectByPointer(m_DeviceObject, OBJ_KERNEL_HANDLE, NULL, WRITE_DAC, NULL, KernelMode, &Handle);
    if (NT_SUCCESS(Status))
    {
        Status = ZwSetSecurityObject(Handle, DACL_SECURITY_INFORMATION, Descriptor);
        ZwClose(Handle);
    }

Exit:
    ExFreePoolWithTag(Descriptor, RD_POOL_TAG);
    return Status;
}

/* One reference string selects the host's control handle, the other its null file */
NTSTATUS
RdCtrlDevice::BuildReferenceStrings(VOID)
{
    static const PCWSTR Prefixes[] = { RD_ELEVATION_PREFIX, RD_NULL_FILE_PREFIX };
    PWSTR Name;
    ULONG Index;

    C_ASSERT(RTL_NUMBER_OF(Prefixes) == RTL_NUMBER_OF(m_ReferenceStrings));

    for (Index = 0; Index < RTL_NUMBER_OF(Prefixes); Index++)
    {
        Name = RdCreateUniqueName(Prefixes[Index]);
        if (Name == NULL)
            return STATUS_INSUFFICIENT_RESOURCES;

        RtlInitUnicodeString(&m_ReferenceStrings[Index], Name);
    }

    return STATUS_SUCCESS;
}

BOOLEAN
RdCtrlDevice::IsControlFile(
    _In_ PIRP Irp) const
{
    PFILE_OBJECT FileObject = IoGetCurrentIrpStackLocation(Irp)->FileObject;
    ULONG Index;

    if (FileObject == NULL)
        return FALSE;

    for (Index = 0; Index < RTL_NUMBER_OF(m_ReferenceStrings); Index++)
    {
        if (m_ReferenceStrings[Index].Buffer != NULL &&
            RtlEqualUnicodeString(&FileObject->FileName, &m_ReferenceStrings[Index], FALSE))
        {
            return TRUE;
        }
    }

    return FALSE;
}

VOID
RdCtrlDevice::InheritTransferFlags(
    _In_ PDEVICE_OBJECT Source)
{
    m_DeviceObject->Flags &= ~(DO_BUFFERED_IO | DO_DIRECT_IO);
    m_DeviceObject->Flags |= Source->Flags & (DO_BUFFERED_IO | DO_DIRECT_IO);
}

VOID
RdCtrlDevice::ReleaseRemoveLock(
    _In_ PVOID Tag,
    _In_ UCHAR MajorFunction)
{
    /* A close gives back the hold its open took; cleanup holds nothing */
    if (MajorFunction == IRP_MJ_CLOSE)
        IoReleaseRemoveLock(m_RemoveLock, this);
    else if (MajorFunction != IRP_MJ_CLEANUP)
        IoReleaseRemoveLock(m_RemoveLock, Tag);
}

NTSTATUS
NTAPI
RdCtrlDevice::LowerCreateCompletion(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_reads_opt_(_Inexpressible_("varies")) PVOID Context)
{
    RdCtrlDevice *Ctrl = (RdCtrlDevice *)Context;

    UNREFERENCED_PARAMETER(DeviceObject);

    /* A failed open never gets a close, so its hold goes now */
    if (!NT_SUCCESS(Irp->IoStatus.Status))
    {
        InterlockedDecrement64(&Ctrl->m_LowerOpens);
        IoReleaseRemoveLock(Ctrl->m_RemoveLock, Ctrl);
    }

    if (Irp->PendingReturned)
        IoMarkIrpPending(Irp);

    Ctrl->ReleaseRemoveLock(Irp, IRP_MJ_CREATE);
    return STATUS_CONTINUE_COMPLETION;
}

NTSTATUS
NTAPI
RdCtrlDevice::LowerCloseCompletion(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_reads_opt_(_Inexpressible_("varies")) PVOID Context)
{
    RdCtrlDevice *Ctrl = (RdCtrlDevice *)Context;

    UNREFERENCED_PARAMETER(DeviceObject);

    InterlockedDecrement64(&Ctrl->m_LowerOpens);

    if (Irp->PendingReturned)
        IoMarkIrpPending(Irp);

    Ctrl->ReleaseRemoveLock(Irp, IRP_MJ_CLOSE);
    return STATUS_CONTINUE_COMPLETION;
}

/**
 * @brief Only the host may open the device; a reference string opens the reflector, anything else the lower stack.
 */
NTSTATUS
RdCtrlDevice::OnCreate(
    _In_ PIRP Irp)
{
    NTSTATUS Status;

    if (PsGetCurrentProcessId() != m_HostProcessId)
    {
        DPRINT1("WUDFRd: Process %p may not open %S\n", PsGetCurrentProcessId(), m_Name);
        return CompleteAndRelease(Irp, STATUS_ACCESS_DENIED);
    }

    /* Every open keeps the device alive until its close */
    Status = IoAcquireRemoveLock(m_RemoveLock, this);
    if (!NT_SUCCESS(Status))
        return CompleteAndRelease(Irp, Status);

    if (IsControlFile(Irp))
    {
        InterlockedIncrement64(&m_ControlOpens);
        return CompleteAndRelease(Irp, STATUS_SUCCESS);
    }

    /* An exclusive lower device takes one host handle at a time */
    if (InterlockedIncrement64(&m_LowerOpens) > 1 && (m_LowerDevice->Flags & DO_EXCLUSIVE))
    {
        InterlockedDecrement64(&m_LowerOpens);
        CompleteAndRelease(Irp, STATUS_ACCESS_DENIED);
        IoReleaseRemoveLock(m_RemoveLock, this);
        return STATUS_ACCESS_DENIED;
    }

    IoCopyCurrentIrpStackLocationToNext(Irp);
    IoSetCompletionRoutine(Irp, LowerCreateCompletion, this, TRUE, TRUE, TRUE);
    return IoCallDriver(m_LowerDevice, Irp);
}

NTSTATUS
RdCtrlDevice::OnClose(
    _In_ PIRP Irp)
{
    if (IsControlFile(Irp))
    {
        InterlockedDecrement64(&m_ControlOpens);
        return CompleteAndRelease(Irp, STATUS_SUCCESS);
    }

    IoCopyCurrentIrpStackLocationToNext(Irp);
    IoSetCompletionRoutine(Irp, LowerCloseCompletion, this, TRUE, TRUE, TRUE);
    return IoCallDriver(m_LowerDevice, Irp);
}

/* Host requests on its control handle arrive with the IOCTL stages; lower files pass through */
NTSTATUS
RdCtrlDevice::OnQuerySetInformation(
    _In_ PIRP Irp)
{
    if (IsControlFile(Irp))
        return CompleteAndRelease(Irp, STATUS_INVALID_DEVICE_REQUEST);

    return ForwardOrComplete(Irp);
}

NTSTATUS
RdCtrlDevice::OnDeviceControl(
    _In_ PIRP Irp)
{
    if (IsControlFile(Irp))
        return CompleteAndRelease(Irp, STATUS_INVALID_DEVICE_REQUEST);

    return ForwardOrComplete(Irp);
}

NTSTATUS
RdCtrlDevice::OnOther(
    _In_ PIRP Irp)
{
    UCHAR MajorFunction = IoGetCurrentIrpStackLocation(Irp)->MajorFunction;

    /* Cleanup of a control handle has nothing to undo yet */
    if (IsControlFile(Irp))
    {
        if (MajorFunction == IRP_MJ_CLEANUP)
            return CompleteAndRelease(Irp, STATUS_SUCCESS);

        return CompleteAndRelease(Irp, STATUS_INVALID_DEVICE_REQUEST);
    }

    return ForwardOrComplete(Irp);
}

/* The control device sits in no PnP stack, so these never come from the PnP manager */
NTSTATUS
RdCtrlDevice::OnPnp(
    _In_ PIRP Irp)
{
    return CompleteAndRelease(Irp, Irp->IoStatus.Status);
}

NTSTATUS
RdCtrlDevice::OnPower(
    _In_ PIRP Irp)
{
    PoStartNextPowerIrp(Irp);
    return CompleteAndRelease(Irp, Irp->IoStatus.Status);
}
