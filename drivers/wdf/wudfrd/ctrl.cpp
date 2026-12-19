/*
 * PROJECT:     ReactOS User Mode Driver Framework Reflector
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Per device control object the host uses to reach the reflector and the lower stack
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "wudfrd.h"
#include <initguid.h>
#include <wdmguid.h>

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
    m_Fdo(NULL),
    m_HostProcessId(HostProcessId),
    m_Pdo(Pdo),
    m_ControlOpens(0),
    m_LowerOpens(0),
    m_InterfaceLockReady(FALSE)
{
    NTSTATUS Status;

    RtlZeroMemory(m_ReferenceStrings, sizeof(m_ReferenceStrings));
    InitializeListHead(&m_Interfaces);

    if (NT_SUCCESS(ExInitializeResourceLite(&m_InterfaceLock)))
        m_InterfaceLockReady = TRUE;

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

    FreeInterfaces();
    if (m_InterfaceLockReady)
        ExDeleteResourceLite(&m_InterfaceLock);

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
    if (!IsControlFile(Irp))
        return ForwardOrComplete(Irp);

    switch (IoGetCurrentIrpStackLocation(Irp)->Parameters.DeviceIoControl.IoControlCode)
    {
        case IOCTL_WUDF_REGISTER_DEVICE_INTERFACE:
        case IOCTL_WUDF_SET_DEVICE_INTERFACE_STATE:
        case IOCTL_WUDF_GET_DEVICE_INTERFACE_SYMBOLIC_LINK:
            return OnDeviceInterfaceRequest(Irp);

        case IOCTL_WUDF_COPY_IRP_BUFFER:
        case IOCTL_WUDF_MAP_IRP_BUFFER:
            return OnTransferRequest(Irp);

        case IOCTL_WUDF_OPEN_REGISTRY_KEY:
            return OnOpenRegistryKey(Irp);

        case IOCTL_WUDF_GET_DIRECTORY_PATH:
            return OnGetDirectoryPath(Irp);

        case IOCTL_WUDF_GET_STACK_CAPABILITIES:
            return OnGetStackCapabilities(Irp);

        case IOCTL_WUDF_UNIFIED_PROPERTY_GET:
            return OnGetUnifiedProperty(Irp);

        case IOCTL_WUDF_UNIFIED_PROPERTY_SET:
            return OnSetUnifiedProperty(Irp);

        default:
            return CompleteAndRelease(Irp, STATUS_INVALID_DEVICE_REQUEST);
    }
}

static
NTSTATUS
RdSendPnpQuery(
    _In_ PDEVICE_OBJECT Target,
    _In_ PIO_STACK_LOCATION Query)
{
    PIRP Request;
    NTSTATUS Status;

    /* Reserve one location for the caller of IoForwardIrpSynchronously. */
    Request = IoAllocateIrp(Target->StackSize + 1, FALSE);
    if (!Request)
        return STATUS_INSUFFICIENT_RESOURCES;

    IoSetNextIrpStackLocation(Request);
    *IoGetCurrentIrpStackLocation(Request) = *Query;
    Request->IoStatus.Status = STATUS_NOT_SUPPORTED;
    if (IoForwardIrpSynchronously(Target, Request))
        Status = Request->IoStatus.Status;
    else
        Status = STATUS_UNSUCCESSFUL;

    IoFreeIrp(Request);
    return Status;
}

static
VOID
RdQueryWakeDepths(
    _In_ PDEVICE_OBJECT Target,
    _Inout_ PSTACK_DEVICE_CAPABILITIES Caps)
{
    IO_STACK_LOCATION Query = {};
    D3COLD_SUPPORT_INTERFACE Support = {};
    DEVICE_WAKE_DEPTH Depth;
    ULONG State;

    Query.MajorFunction = IRP_MJ_PNP;
    Query.MinorFunction = IRP_MN_QUERY_INTERFACE;
    Query.Parameters.QueryInterface.InterfaceType = &GUID_D3COLD_SUPPORT_INTERFACE;
    Query.Parameters.QueryInterface.Size = sizeof(Support);
    Query.Parameters.QueryInterface.Version = D3COLD_SUPPORT_INTERFACE_VERSION;
    Query.Parameters.QueryInterface.Interface = (PINTERFACE)&Support;
    if (!NT_SUCCESS(RdSendPnpQuery(Target, &Query)))
        return;

    if (Support.GetIdleWakeInfo)
    {
        for (State = PowerSystemWorking; State <= PowerSystemHibernate; State++)
        {
            if (NT_SUCCESS(Support.GetIdleWakeInfo(Support.Context, (SYSTEM_POWER_STATE)State, &Depth)))
                Caps->DeepestWakeableDstate[State] = Depth;
        }
    }
    if (Support.InterfaceDereference)
        Support.InterfaceDereference(Support.Context);
}

NTSTATUS
RdCtrlDevice::OnGetStackCapabilities(
    _In_ PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    PWUDFMESSAGE_GET_STACK_CAPS_REPLY Reply = (PWUDFMESSAGE_GET_STACK_CAPS_REPLY)Irp->AssociatedIrp.SystemBuffer;
    IO_STACK_LOCATION Query = {};
    PDEVICE_OBJECT Target;
    NTSTATUS Status;

    Irp->IoStatus.Information = 0;
    if (Stack->Parameters.DeviceIoControl.OutputBufferLength != sizeof(*Reply))
        return CompleteAndRelease(Irp, STATUS_INFO_LENGTH_MISMATCH);

    RtlZeroMemory(Reply, sizeof(*Reply));
    Reply->caps.DeviceCaps.Size = sizeof(Reply->caps.DeviceCaps);
    Reply->caps.DeviceCaps.Version = 1;
    Reply->caps.DeviceCaps.Address = MAXULONG;
    Reply->caps.DeviceCaps.UINumber = MAXULONG;

    Target = IoGetAttachedDeviceReference(m_Pdo);
    if (!Target)
        return CompleteAndRelease(Irp, STATUS_UNSUCCESSFUL);

    Query.MajorFunction = IRP_MJ_PNP;
    Query.MinorFunction = IRP_MN_QUERY_CAPABILITIES;
    Query.Parameters.DeviceCapabilities.Capabilities = &Reply->caps.DeviceCaps;
    Status = RdSendPnpQuery(Target, &Query);
    ObDereferenceObject(Target);
    if (NT_SUCCESS(Status))
    {
        RdQueryWakeDepths(m_LowerDevice, &Reply->caps);
        Irp->IoStatus.Information = sizeof(*Reply);
    }
    return CompleteAndRelease(Irp, Status);
}

/* Interfaces disappear with the control device; PnP drops them anyway once the device is gone */
VOID
RdCtrlDevice::FreeInterfaces(VOID)
{
    PRD_DEVICE_INTERFACE Entry;

    while (!IsListEmpty(&m_Interfaces))
    {
        Entry = CONTAINING_RECORD(RemoveHeadList(&m_Interfaces), RD_DEVICE_INTERFACE, Link);

        if (Entry->Enabled)
            IoSetDeviceInterfaceState(&Entry->SymbolicLink, FALSE);

        RtlFreeUnicodeString(&Entry->SymbolicLink);
        ExFreePoolWithTag(Entry, RD_POOL_TAG);
    }
}

PRD_DEVICE_INTERFACE
RdCtrlDevice::FindInterfaceLocked(
    _In_ const GUID *InterfaceGuid,
    _In_ PCUNICODE_STRING Reference)
{
    PLIST_ENTRY Link;
    PRD_DEVICE_INTERFACE Entry;

    for (Link = m_Interfaces.Flink; Link != &m_Interfaces; Link = Link->Flink)
    {
        Entry = CONTAINING_RECORD(Link, RD_DEVICE_INTERFACE, Link);
        if (IsEqualGUID(Entry->InterfaceGuid, *InterfaceGuid) &&
            RtlEqualUnicodeString(&Entry->Reference, Reference, TRUE))
        {
            return Entry;
        }
    }

    return NULL;
}

/**
 * @brief Registers an interface on the PDO once; asking again for the same one succeeds.
 */
NTSTATUS
RdCtrlDevice::RegisterInterface(
    _In_ const GUID *InterfaceGuid,
    _In_ PCUNICODE_STRING Reference)
{
    PRD_DEVICE_INTERFACE Entry;
    NTSTATUS Status = STATUS_SUCCESS;

    if (FindInterfaceLocked(InterfaceGuid, Reference) != NULL)
        return STATUS_SUCCESS;

    /* The reference string is kept right behind the entry */
    Entry = (PRD_DEVICE_INTERFACE)ExAllocatePool2(POOL_FLAG_PAGED,
                                                  sizeof(*Entry) + Reference->Length + sizeof(WCHAR),
                                                  RD_POOL_TAG);
    if (Entry == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Entry->InterfaceGuid = *InterfaceGuid;
    Entry->Reference.Buffer = (PWSTR)(Entry + 1);
    Entry->Reference.Length = Reference->Length;
    Entry->Reference.MaximumLength = Reference->Length + sizeof(WCHAR);
    RtlCopyMemory(Entry->Reference.Buffer, Reference->Buffer, Reference->Length);
    Entry->Reference.Buffer[Reference->Length / sizeof(WCHAR)] = UNICODE_NULL;
    RtlInitEmptyUnicodeString(&Entry->SymbolicLink, NULL, 0);
    Entry->Enabled = FALSE;

    Status = IoRegisterDeviceInterface(m_Pdo,
                                       InterfaceGuid,
                                       (Reference->Length != 0) ? &Entry->Reference : NULL,
                                       &Entry->SymbolicLink);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("WUDFRd: registering an interface on %S failed (0x%lx)\n", m_Name, Status);
        ExFreePoolWithTag(Entry, RD_POOL_TAG);
        return Status;
    }

    DPRINT("WUDFRd: %wZ registered for %S\n", &Entry->SymbolicLink, m_Name);
    InsertTailList(&m_Interfaces, &Entry->Link);
    return STATUS_SUCCESS;
}

/**
 * @brief Register, enable or disable, and name lookup for the framework's device interfaces.
 * Input is the interface GUID and a NUL terminated reference string, after a state or size field.
 */
NTSTATUS
RdCtrlDevice::OnDeviceInterfaceRequest(
    _In_ PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    ULONG Code = Stack->Parameters.DeviceIoControl.IoControlCode;
    ULONG InputCb = Stack->Parameters.DeviceIoControl.InputBufferLength;
    ULONG OutputCb = Stack->Parameters.DeviceIoControl.OutputBufferLength;
    PUCHAR Buffer = (PUCHAR)Irp->AssociatedIrp.SystemBuffer;
    PWUDFMESSAGE_REGISTER_DEVICE_INTERFACE2 Info;
    PRD_DEVICE_INTERFACE Entry;
    UNICODE_STRING Reference;
    GUID InterfaceGuid;
    BOOLEAN Enable = FALSE;
    ULONG WantedCb = 0;
    ULONG HeaderCb;
    ULONG RefCb;
    ULONG LinkCb;
    SIZE_T RefCch;
    NTSTATUS Status;

    Irp->IoStatus.Information = 0;

    if (!m_InterfaceLockReady)
        return CompleteAndRelease(Irp, STATUS_INSUFFICIENT_RESOURCES);

    if (Code == IOCTL_WUDF_REGISTER_DEVICE_INTERFACE)
        HeaderCb = FIELD_OFFSET(WUDFMESSAGE_REGISTER_DEVICE_INTERFACE2, InterfaceReferenceString);
    else
        HeaderCb = FIELD_OFFSET(WUDFMESSAGE_SET_DEVICE_INTERFACE_STATE2, InterfaceInfo.InterfaceReferenceString);

    if (Buffer == NULL || InputCb < HeaderCb)
        return CompleteAndRelease(Irp, STATUS_BUFFER_TOO_SMALL);

    RefCb = InputCb - HeaderCb;
    if (RefCb > 0xFFFF || (RefCb & 1) != 0)
        return CompleteAndRelease(Irp, STATUS_INVALID_PARAMETER);

    if (Code == IOCTL_WUDF_REGISTER_DEVICE_INTERFACE)
    {
        Info = (PWUDFMESSAGE_REGISTER_DEVICE_INTERFACE2)Buffer;
    }
    else if (Code == IOCTL_WUDF_SET_DEVICE_INTERFACE_STATE)
    {
        Enable = (((PWUDFMESSAGE_SET_DEVICE_INTERFACE_STATE2)Buffer)->Enable != 0);
        Info = &((PWUDFMESSAGE_SET_DEVICE_INTERFACE_STATE2)Buffer)->InterfaceInfo;
    }
    else
    {
        WantedCb = ((PWUDFMESSAGE_GET_DEVICE_INTERFACE_SYMBOLIC_LINK2)Buffer)->SymbolicLinkSizeCb;
        Info = &((PWUDFMESSAGE_GET_DEVICE_INTERFACE_SYMBOLIC_LINK2)Buffer)->InterfaceInfo;

        if (WantedCb > MAXULONG - sizeof(ULONG) || OutputCb < WantedCb + sizeof(ULONG))
            return CompleteAndRelease(Irp, STATUS_BUFFER_TOO_SMALL);
    }

    /* A reference string must end with its only NUL */
    RtlInitEmptyUnicodeString(&Reference, NULL, 0);
    if (RefCb != 0)
    {
        RefCch = RefCb / sizeof(WCHAR);
        if (!NT_SUCCESS(RtlStringCchLengthW(Info->InterfaceReferenceString, RefCch, (size_t *)&RefCch)) ||
            RefCch != RefCb / sizeof(WCHAR) - 1)
        {
            return CompleteAndRelease(Irp, STATUS_INVALID_PARAMETER);
        }

        Reference.Buffer = Info->InterfaceReferenceString;
        Reference.Length = (USHORT)(RefCch * sizeof(WCHAR));
        Reference.MaximumLength = (USHORT)RefCb;
    }

    /* The output overwrites the input of a buffered request */
    InterfaceGuid = Info->InterfaceGuid;

    KeEnterCriticalRegion();
    ExAcquireResourceExclusiveLite(&m_InterfaceLock, TRUE);

    if (Code == IOCTL_WUDF_REGISTER_DEVICE_INTERFACE)
    {
        Status = RegisterInterface(&InterfaceGuid, &Reference);
        goto Unlock;
    }

    Entry = FindInterfaceLocked(&InterfaceGuid, &Reference);
    if (Entry == NULL)
    {
        Status = STATUS_NOT_FOUND;
        goto Unlock;
    }

    if (Code == IOCTL_WUDF_SET_DEVICE_INTERFACE_STATE)
    {
        Status = STATUS_SUCCESS;
        if (Enable != Entry->Enabled)
        {
            Status = IoSetDeviceInterfaceState(&Entry->SymbolicLink, Enable);
            if (NT_SUCCESS(Status))
                Entry->Enabled = Enable;
        }

        DPRINT1("WUDFRd: %wZ %s (0x%lx)\n", &Entry->SymbolicLink, Enable ? "enabled" : "disabled", Status);
        goto Unlock;
    }

    /* The name goes back with its NUL behind the size it needs */
    LinkCb = Entry->SymbolicLink.Length + sizeof(WCHAR);
    *(PULONG)Buffer = LinkCb;
    if (WantedCb < LinkCb)
    {
        Irp->IoStatus.Information = sizeof(ULONG);
        Status = STATUS_BUFFER_OVERFLOW;
        goto Unlock;
    }

    RtlCopyMemory(Buffer + sizeof(ULONG), Entry->SymbolicLink.Buffer, Entry->SymbolicLink.Length);
    *(PWCHAR)(Buffer + sizeof(ULONG) + Entry->SymbolicLink.Length) = UNICODE_NULL;
    Irp->IoStatus.Information = WantedCb + sizeof(ULONG);
    Status = STATUS_SUCCESS;

Unlock:
    ExReleaseResourceLite(&m_InterfaceLock);
    KeLeaveCriticalRegion();

    return CompleteAndRelease(Irp, Status);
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
