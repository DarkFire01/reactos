/*
 * PROJECT:     ReactOS User Mode Driver Framework Reflector
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Device and driver state directories handed to the host
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "wudfrd.h"

#define NDEBUG
#include <debug.h>

#if (NTDDI_VERSION < NTDDI_WIN10_VB)
extern "C"
NTKERNELAPI
NTSTATUS
NTAPI
IoGetDeviceDirectory(
    _In_ PDEVICE_OBJECT PhysicalDeviceObject,
    _In_ DEVICE_DIRECTORY_TYPE DirectoryType,
    _In_ ULONG Flags,
    _In_ PVOID Reserved,
    _Out_ PHANDLE DeviceDirectoryHandle);
#endif

#if (NTDDI_VERSION < NTDDI_WIN10_RS3)
extern "C"
NTSYSAPI
NTSTATUS
NTAPI
RtlGetPersistedStateLocation(
    _In_ PCWSTR SourceID,
    _In_opt_ PCWSTR CustomValue,
    _In_opt_ PCWSTR DefaultPath,
    _In_ STATE_LOCATION_TYPE StateLocationType,
    _Out_writes_bytes_to_opt_(BufferLengthIn, *BufferLengthOut) PWCHAR TargetPath,
    _In_ ULONG BufferLengthIn,
    _Out_opt_ PULONG BufferLengthOut);
#endif

/* Longest service name a driver data request may carry, counting its NUL */
#define RD_MAX_SERVICE_NAME_CCH     257

/* What the user mode drivers group gets on a state directory and everything below it */
#define RD_UMDF_DIRECTORY_ACCESS    (SYNCHRONIZE | READ_CONTROL | DELETE | \
                                     FILE_READ_DATA | FILE_WRITE_DATA | FILE_APPEND_DATA | \
                                     FILE_READ_EA | FILE_WRITE_EA | \
                                     FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES)

#define RD_INHERIT_TO_CHILDREN      (OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE)

static const WCHAR RdServiceStateSource[] = L"Win32ServiceStateRoot";
static const WCHAR RdServiceStateDefault[] = L"\\SystemRoot\\ServiceState";
static const WCHAR RdDataDirectoryName[] = L"Data";

/**
 * @brief Opens a directory by full path, creating the last level if it is missing.
 */
static
NTSTATUS
RdOpenDirectory(
    _In_ PCWSTR Path,
    _Out_ PHANDLE Directory)
{
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK IoStatus;
    UNICODE_STRING Name;
    NTSTATUS Status;

    Status = RtlInitUnicodeStringEx(&Name, Path);
    if (!NT_SUCCESS(Status))
        return Status;

    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);

    return ZwCreateFile(Directory,
                        SYNCHRONIZE | FILE_LIST_DIRECTORY,
                        &Attributes,
                        &IoStatus,
                        NULL,
                        FILE_ATTRIBUTE_NORMAL,
                        FILE_SHARE_READ | FILE_SHARE_WRITE,
                        FILE_OPEN_IF,
                        FILE_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT,
                        NULL,
                        0);
}

/**
 * @brief Appends one level to Path and makes sure that directory exists.
 */
static
NTSTATUS
RdAppendDirectory(
    _Inout_updates_z_(PathCch) PWSTR Path,
    _In_ SIZE_T PathCch,
    _In_ PCWSTR Child)
{
    HANDLE Directory;
    NTSTATUS Status;

    Status = RtlStringCchCatW(Path, PathCch, L"\\");
    if (NT_SUCCESS(Status))
        Status = RtlStringCchCatW(Path, PathCch, Child);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = RdOpenDirectory(Path, &Directory);
    if (NT_SUCCESS(Status))
        ZwClose(Directory);

    return Status;
}

/**
 * @brief <service state root>\<service>\Data, created on first use.
 */
static
NTSTATUS
RdOpenDriverDataDirectory(
    _In_ PCWSTR ServiceName,
    _Out_ PHANDLE Directory)
{
    ULONG RootCb = 0;
    SIZE_T PathCb;
    SIZE_T NameCch;
    PWSTR Path;
    NTSTATUS Status;

    *Directory = NULL;

    Status = RtlGetPersistedStateLocation(RdServiceStateSource,
                                          NULL,
                                          RdServiceStateDefault,
                                          LocationTypeFileSystem,
                                          NULL,
                                          0,
                                          &RootCb);
    if (Status != STATUS_BUFFER_OVERFLOW)
        return NT_SUCCESS(Status) ? STATUS_UNSUCCESSFUL : Status;

    /* Root, "\" service, "\Data" and the NUL */
    NameCch = wcslen(ServiceName);
    PathCb = RootCb + (NameCch + 1 + RTL_NUMBER_OF(RdDataDirectoryName)) * sizeof(WCHAR);

    Path = (PWSTR)ExAllocatePool2(POOL_FLAG_PAGED, PathCb, RD_POOL_TAG);
    if (Path == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Status = RtlGetPersistedStateLocation(RdServiceStateSource,
                                          NULL,
                                          RdServiceStateDefault,
                                          LocationTypeFileSystem,
                                          Path,
                                          (ULONG)PathCb,
                                          NULL);
    if (NT_SUCCESS(Status))
        Status = RdAppendDirectory(Path, PathCb / sizeof(WCHAR), ServiceName);
    if (NT_SUCCESS(Status))
        Status = RdAppendDirectory(Path, PathCb / sizeof(WCHAR), RdDataDirectoryName);
    if (NT_SUCCESS(Status))
        Status = RdOpenDirectory(Path, Directory);

    if (!NT_SUCCESS(Status))
        DPRINT1("WUDFRd: data directory of %S failed (0x%lx)\n", ServiceName, Status);

    ExFreePoolWithTag(Path, RD_POOL_TAG);
    return Status;
}

/**
 * @brief Gives the user mode drivers group inheritable read/write on a state directory.
 * An existing explicit entry is widened; otherwise a new one goes in front.
 */
static
NTSTATUS
RdGrantUserModeDrivers(
    _In_ HANDLE Directory)
{
    PSID UmdfSid = SeExports->SeUserModeDriversSid;
    PSECURITY_DESCRIPTOR Current = NULL;
    SECURITY_DESCRIPTOR Updated;
    PACCESS_ALLOWED_ACE Ace;
    PACL Dacl = NULL;
    PACL NewDacl = NULL;
    PVOID FirstAce;
    BOOLEAN Present = FALSE;
    BOOLEAN Defaulted = FALSE;
    BOOLEAN Widened = FALSE;
    ULONG AcesCb = 0;
    ULONG NewCb;
    ULONG Length = 0;
    ULONG Index;
    NTSTATUS Status;

    if (UmdfSid == NULL)
        return STATUS_NOT_SUPPORTED;

    Status = ZwQuerySecurityObject(Directory, DACL_SECURITY_INFORMATION, NULL, 0, &Length);
    if (Status != STATUS_BUFFER_TOO_SMALL)
        return STATUS_UNSUCCESSFUL;

    Current = ExAllocatePool2(POOL_FLAG_PAGED, Length, RD_POOL_TAG);
    if (Current == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Status = ZwQuerySecurityObject(Directory, DACL_SECURITY_INFORMATION, Current, Length, &Length);
    if (NT_SUCCESS(Status))
        Status = RtlGetDaclSecurityDescriptor(Current, &Present, &Dacl, &Defaulted);
    if (!NT_SUCCESS(Status))
        goto Exit;

    /* No DACL already lets everyone in */
    if (!Present || Dacl == NULL)
        goto Exit;

    for (Index = 0; NT_SUCCESS(RtlGetAce(Dacl, Index, (PVOID *)&Ace)); Index++)
    {
        AcesCb += Ace->Header.AceSize;

        if (Widened ||
            Ace->Header.AceType != ACCESS_ALLOWED_ACE_TYPE ||
            (Ace->Header.AceFlags & RD_INHERIT_TO_CHILDREN) != RD_INHERIT_TO_CHILDREN ||
            !RtlEqualSid(&Ace->SidStart, UmdfSid))
        {
            continue;
        }

        if ((Ace->Mask & RD_UMDF_DIRECTORY_ACCESS) == RD_UMDF_DIRECTORY_ACCESS)
            goto Exit;

        /* An inherited entry would come back from the parent; leave it and add our own */
        if ((Ace->Header.AceFlags & INHERITED_ACE) == 0)
        {
            Ace->Mask |= RD_UMDF_DIRECTORY_ACCESS;
            Widened = TRUE;
        }
    }

    Status = RtlGetAce(Dacl, 0, &FirstAce);
    if (!NT_SUCCESS(Status))
        goto Exit;

    NewCb = Dacl->AclSize;
    if (!Widened)
        NewCb += FIELD_OFFSET(ACCESS_ALLOWED_ACE, SidStart) + RtlLengthSid(UmdfSid);

    NewDacl = (PACL)ExAllocatePool2(POOL_FLAG_PAGED, NewCb, RD_POOL_TAG);
    if (NewDacl == NULL)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Exit;
    }

    Status = RtlCreateAcl(NewDacl, NewCb, ACL_REVISION);
    if (NT_SUCCESS(Status) && !Widened)
    {
        Status = RtlAddAccessAllowedAceEx(NewDacl,
                                          ACL_REVISION,
                                          RD_INHERIT_TO_CHILDREN,
                                          RD_UMDF_DIRECTORY_ACCESS,
                                          UmdfSid);
    }
    if (NT_SUCCESS(Status))
        Status = RtlAddAce(NewDacl, ACL_REVISION, MAXULONG, FirstAce, AcesCb);
    if (NT_SUCCESS(Status))
        Status = RtlCreateSecurityDescriptor(&Updated, SECURITY_DESCRIPTOR_REVISION);
    if (NT_SUCCESS(Status))
        Status = RtlSetDaclSecurityDescriptor(&Updated, TRUE, NewDacl, FALSE);
    if (!NT_SUCCESS(Status))
        goto Exit;

    /* Keep the directory taking part in inheritance like before */
    /* The queried descriptor is self relative; the control word sits at the same place either way */
    if (((PISECURITY_DESCRIPTOR_RELATIVE)Current)->Control & SE_DACL_AUTO_INHERITED)
        Updated.Control |= SE_DACL_AUTO_INHERITED;

    if (!RtlValidSecurityDescriptor(&Updated))
    {
        Status = STATUS_UNSUCCESSFUL;
        goto Exit;
    }

    Status = ZwSetSecurityObject(Directory, DACL_SECURITY_INFORMATION, &Updated);

Exit:
    if (NewDacl != NULL)
        ExFreePoolWithTag(NewDacl, RD_POOL_TAG);
    ExFreePoolWithTag(Current, RD_POOL_TAG);
    return Status;
}

/**
 * @brief IOCTL_WUDF_GET_DIRECTORY_PATH. Creates the device or driver data directory,
 * opens it to the user mode drivers group and returns its DOS path.
 * A reply buffer of only the size field learns how much to send.
 */
NTSTATUS
RdCtrlDevice::OnGetDirectoryPath(
    _In_ PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    ULONG InputCb = Stack->Parameters.DeviceIoControl.InputBufferLength;
    ULONG OutputCb = Stack->Parameters.DeviceIoControl.OutputBufferLength;
    PWUDFMESSAGE_GET_DIRECTORY_PATH Request = (PWUDFMESSAGE_GET_DIRECTORY_PATH)Irp->AssociatedIrp.SystemBuffer;
    PWUDFMESSAGE_GET_DIRECTORY_PATH_REPLY Reply;
    POBJECT_NAME_INFORMATION DosName = NULL;
    PFILE_OBJECT FileObject;
    PWSTR ServiceName = NULL;
    HANDLE Directory = NULL;
    ULONG NameCch;
    ULONG NeededCb;
    UCHAR Type;
    NTSTATUS Status;

    Irp->IoStatus.Information = 0;

    if (Request == NULL || InputCb < sizeof(*Request))
        return CompleteAndRelease(Irp, STATUS_INVALID_PARAMETER);

    if (OutputCb < FIELD_OFFSET(WUDFMESSAGE_GET_DIRECTORY_PATH_REPLY, DirectoryPath))
        return CompleteAndRelease(Irp, STATUS_BUFFER_TOO_SMALL);

    Type = Request->Type;
    if (Type == WudfGetDirectoryTypeDeviceData)
    {
        Status = IoGetDeviceDirectory(m_Pdo, DeviceDirectoryData, 0, NULL, &Directory);
    }
    else if (Type == WudfGetDirectoryTypeDriverData)
    {
        NameCch = Request->DriverData.ServiceNameLengthCch;
        if (NameCch > RD_MAX_SERVICE_NAME_CCH ||
            NameCch > (InputCb - FIELD_OFFSET(WUDFMESSAGE_GET_DIRECTORY_PATH, DriverData.ServiceName)) / sizeof(WCHAR))
        {
            return CompleteAndRelease(Irp, STATUS_INVALID_PARAMETER);
        }

        ServiceName = (PWSTR)ExAllocatePool2(POOL_FLAG_PAGED, NameCch * sizeof(WCHAR), RD_POOL_TAG);
        if (ServiceName == NULL)
            return CompleteAndRelease(Irp, STATUS_INSUFFICIENT_RESOURCES);

        Status = RtlStringCchCopyW(ServiceName, NameCch, Request->DriverData.ServiceName);
        if (NT_SUCCESS(Status))
            Status = RdOpenDriverDataDirectory(ServiceName, &Directory);
    }
    else
    {
        return CompleteAndRelease(Irp, STATUS_INVALID_PARAMETER);
    }

    if (!NT_SUCCESS(Status))
        goto Exit;

    Status = ObReferenceObjectByHandle(Directory,
                                       FILE_READ_ATTRIBUTES,
                                       *IoFileObjectType,
                                       KernelMode,
                                       (PVOID *)&FileObject,
                                       NULL);
    if (!NT_SUCCESS(Status))
        goto Exit;

    Status = IoQueryFileDosDeviceName(FileObject, &DosName);
    ObDereferenceObject(FileObject);
    if (!NT_SUCCESS(Status))
        goto Exit;

    /* The reply overwrites the request in the shared buffer */
    Reply = (PWUDFMESSAGE_GET_DIRECTORY_PATH_REPLY)Irp->AssociatedIrp.SystemBuffer;
    NeededCb = DosName->Name.Length + sizeof(WCHAR);
    Reply->DirectoryPathSizeRequiredCb = NeededCb;

    if (OutputCb - FIELD_OFFSET(WUDFMESSAGE_GET_DIRECTORY_PATH_REPLY, DirectoryPath) < NeededCb)
    {
        Irp->IoStatus.Information = FIELD_OFFSET(WUDFMESSAGE_GET_DIRECTORY_PATH_REPLY, DirectoryPath);
        Status = STATUS_BUFFER_OVERFLOW;
        goto Exit;
    }

    RtlCopyMemory(Reply->DirectoryPath, DosName->Name.Buffer, DosName->Name.Length);
    ((PWCHAR)Reply->DirectoryPath)[DosName->Name.Length / sizeof(WCHAR)] = UNICODE_NULL;
    Irp->IoStatus.Information = FIELD_OFFSET(WUDFMESSAGE_GET_DIRECTORY_PATH_REPLY, DirectoryPath) + NeededCb;

    Status = RdGrantUserModeDrivers(Directory);
    if (!NT_SUCCESS(Status))
        DPRINT1("WUDFRd: granting the user mode drivers group a directory failed (0x%lx)\n", Status);

Exit:
    if (DosName != NULL)
        ExFreePool(DosName);
    if (Directory != NULL)
        ZwClose(Directory);
    if (ServiceName != NULL)
        ExFreePoolWithTag(ServiceName, RD_POOL_TAG);

    if (!NT_SUCCESS(Status) && Status != STATUS_BUFFER_OVERFLOW)
        DPRINT1("WUDFRd: directory type %u for %S failed (0x%lx)\n", Type, m_Name, Status);

    return CompleteAndRelease(Irp, Status);
}
