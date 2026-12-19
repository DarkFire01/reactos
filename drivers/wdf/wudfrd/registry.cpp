/*
 * PROJECT:     ReactOS User Mode Driver Framework Reflector
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Registry keys opened for the host on behalf of its drivers
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "wudfrd.h"

#define NDEBUG
#include <debug.h>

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

#if (NTDDI_VERSION < NTDDI_WIN10_VB)
extern "C"
NTKERNELAPI
NTSTATUS
NTAPI
IoOpenDriverRegistryKey(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ DRIVER_REGKEY_TYPE RegKeyType,
    _In_ ACCESS_MASK DesiredAccess,
    _In_ ULONG Flags,
    _Out_ PHANDLE DriverRegKey);
#endif

/* Property store roots the framework asks for, in wire order */
enum
{
    RdRootHardware = 0,
    RdRootSoftware,
    RdRootInterface,
    RdRootDeviceMap,
    RdRootParameters,
    RdRootState
};

/* Access the host may never ask for: create subkey, write DAC, generic write */
#define RD_REG_FORBIDDEN_ACCESS     (KEY_CREATE_SUB_KEY | WRITE_DAC | GENERIC_WRITE)

/* Read only access allowed on the root of a devnode key */
#define RD_REG_ROOT_ACCESS          (KEY_QUERY_VALUE | KEY_ENUMERATE_SUB_KEYS | KEY_NOTIFY | READ_CONTROL)

static const UNICODE_STRING RdWudfServicesPath =
    RTL_CONSTANT_STRING(L"\\Registry\\Machine\\SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\WUDF\\Services");
static const UNICODE_STRING RdDeviceMapPath = RTL_CONSTANT_STRING(L"\\REGISTRY\\MACHINE\\HARDWARE\\DEVICEMAP");
static const UNICODE_STRING RdParametersName = RTL_CONSTANT_STRING(L"Parameters");
static const UNICODE_STRING RdStateName = RTL_CONSTANT_STRING(L"State");

/**
 * @brief Opens or creates one key. Host keys land in the calling host's handle table.
 */
static
NTSTATUS
RdOpenKey(
    _In_opt_ HANDLE Root,
    _In_ PCUNICODE_STRING Name,
    _In_ BOOLEAN ForHost,
    _In_ BOOLEAN Create,
    _In_ BOOLEAN Volatile,
    _In_ ACCESS_MASK DesiredAccess,
    _Out_ PHANDLE Key,
    _Out_opt_ PULONG Disposition)
{
    OBJECT_ATTRIBUTES Attributes;
    ULONG Created = REG_OPENED_EXISTING_KEY;
    NTSTATUS Status;

    InitializeObjectAttributes(&Attributes,
                               (PUNICODE_STRING)Name,
                               ForHost ? OBJ_CASE_INSENSITIVE : (OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE),
                               Root,
                               NULL);

    if (Create)
    {
        Status = ZwCreateKey(Key,
                             DesiredAccess,
                             &Attributes,
                             0,
                             NULL,
                             Volatile ? REG_OPTION_VOLATILE : REG_OPTION_NON_VOLATILE,
                             &Created);
    }
    else
    {
        Status = ZwOpenKey(Key, DesiredAccess, &Attributes);
    }

    if (NT_SUCCESS(Status) && Disposition != NULL)
        *Disposition = Created;

    return Status;
}

/**
 * @brief Walks a backslash separated path below Root; only the last key goes to the host.
 */
static
NTSTATUS
RdOpenKeyPath(
    _In_ HANDLE Root,
    _In_ PCUNICODE_STRING Path,
    _In_ BOOLEAN ForHost,
    _In_ BOOLEAN Create,
    _In_ BOOLEAN Volatile,
    _In_ ACCESS_MASK DesiredAccess,
    _Out_ PHANDLE Key,
    _Out_opt_ PULONG Disposition)
{
    UNICODE_STRING Rest = *Path;
    UNICODE_STRING Part;
    HANDLE Parent = Root;
    HANDLE Child;
    USHORT Index;
    NTSTATUS Status;

    *Key = NULL;

    for (;;)
    {
        for (Index = 0; Index < Rest.Length / sizeof(WCHAR); Index++)
        {
            if (Rest.Buffer[Index] == OBJ_NAME_PATH_SEPARATOR)
                break;
        }

        if (Index == Rest.Length / sizeof(WCHAR))
            break;

        /* Intermediate keys only need to hold the next level */
        Part.Buffer = Rest.Buffer;
        Part.Length = Index * sizeof(WCHAR);
        Part.MaximumLength = Part.Length;

        Status = RdOpenKey(Parent, &Part, FALSE, Create, Volatile, KEY_CREATE_SUB_KEY, &Child, NULL);
        if (Parent != Root)
            ZwClose(Parent);

        if (!NT_SUCCESS(Status))
            return Status;

        Parent = Child;
        Rest.Buffer += Index + 1;
        Rest.Length -= (Index + 1) * sizeof(WCHAR);
        Rest.MaximumLength = Rest.Length;
    }

    Status = RdOpenKey(Parent, &Rest, ForHost, Create, Volatile, DesiredAccess, Key, Disposition);
    if (Parent != Root)
        ZwClose(Parent);

    return Status;
}

/**
 * @brief The framework keeps its own settings under WUDF and WDF; drivers can't name them.
 */
static
BOOLEAN
RdIsFrameworkSubkey(
    _In_ PCUNICODE_STRING Path)
{
    static const UNICODE_STRING Reserved[] =
    {
        RTL_CONSTANT_STRING(L"WUDF"),
        RTL_CONSTANT_STRING(L"WDF"),
    };
    UNICODE_STRING Head;
    ULONG Index;

    for (Index = 0; Index < RTL_NUMBER_OF(Reserved); Index++)
    {
        if (Path->Length < Reserved[Index].Length)
            continue;

        Head.Buffer = Path->Buffer;
        Head.Length = Reserved[Index].Length;
        Head.MaximumLength = Head.Length;
        if (!RtlEqualUnicodeString(&Head, &Reserved[Index], TRUE))
            continue;

        if (Path->Length == Head.Length ||
            Path->Buffer[Head.Length / sizeof(WCHAR)] == OBJ_NAME_PATH_SEPARATOR)
        {
            return TRUE;
        }
    }

    return FALSE;
}

/**
 * @brief Device or driver (software) key of the devnode, then the driver's path below it.
 */
static
NTSTATUS
RdOpenDevnodeKey(
    _In_ PDEVICE_OBJECT Pdo,
    _In_ ULONG KeyType,
    _In_ PCUNICODE_STRING Name,
    _In_opt_ PCUNICODE_STRING SubPath,
    _In_ BOOLEAN Create,
    _In_ BOOLEAN Volatile,
    _In_ ACCESS_MASK DesiredAccess,
    _Out_ PHANDLE Key,
    _Out_ PULONG Disposition)
{
    HANDLE DevnodeKey;
    HANDLE Middle;
    NTSTATUS Status;

    if (RdIsFrameworkSubkey(Name))
        return STATUS_INVALID_PARAMETER;

    Status = IoOpenDeviceRegistryKey(Pdo, KeyType, DesiredAccess, &DevnodeKey);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("WUDFRd: devnode key type %lu failed (0x%lx)\n", KeyType, Status);
        return Status;
    }

    if (KeyType == PLUGPLAY_REGKEY_DRIVER)
    {
        Status = RdOpenKeyPath(DevnodeKey, Name, TRUE, Create, Volatile, DesiredAccess, Key, Disposition);
    }
    else if (SubPath == NULL)
    {
        Status = RdOpenKey(DevnodeKey, Name, TRUE, Create, Volatile, DesiredAccess, Key, Disposition);
    }
    else
    {
        Status = RdOpenKey(DevnodeKey, Name, FALSE, Create, Volatile, DesiredAccess, &Middle, Disposition);
        if (NT_SUCCESS(Status))
        {
            Status = RdOpenKeyPath(Middle, SubPath, TRUE, Create, Volatile, DesiredAccess, Key, Disposition);
            ZwClose(Middle);
        }
    }

    ZwClose(DevnodeKey);
    return Status;
}

/**
 * @brief HARDWARE\DEVICEMAP\<map>[\<path>]; only volatile keys may be created there.
 */
static
NTSTATUS
RdOpenDeviceMapKey(
    _In_ PCUNICODE_STRING MapName,
    _In_opt_ PCUNICODE_STRING SubPath,
    _In_ BOOLEAN Create,
    _In_ BOOLEAN Volatile,
    _In_ ACCESS_MASK DesiredAccess,
    _Out_ PHANDLE Key,
    _Out_ PULONG Disposition)
{
    HANDLE DeviceMap;
    HANDLE MapKey;
    NTSTATUS Status;

    if (Create && !Volatile)
        return STATUS_INVALID_PARAMETER;

    Status = RdOpenKey(NULL, &RdDeviceMapPath, FALSE, FALSE, FALSE, KEY_ALL_ACCESS, &DeviceMap, NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = RdOpenKey(DeviceMap, MapName, (SubPath == NULL), Create, Volatile, DesiredAccess, &MapKey, Disposition);
    if (NT_SUCCESS(Status))
    {
        if (SubPath == NULL)
        {
            *Key = MapKey;
        }
        else
        {
            Status = RdOpenKeyPath(MapKey, SubPath, TRUE, Create, Volatile, DesiredAccess, Key, Disposition);
            ZwClose(MapKey);
        }
    }

    ZwClose(DeviceMap);
    return Status;
}

/**
 * @brief Service key under the persisted driver state location, or under WUDF\Services without one.
 */
static
NTSTATUS
RdOpenStateServiceKey(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PCUNICODE_STRING ServiceName,
    _Out_ PHANDLE Key)
{
    UNICODE_STRING StatePath;
    HANDLE Parent = NULL;
    HANDLE Probe;
    PWCHAR Buffer;
    ULONG BufferCb = 0;
    NTSTATUS Status;

    *Key = NULL;

    Status = RtlGetPersistedStateLocation(L"DriverStatePath", NULL, NULL, LocationTypeRegistry, NULL, 0, &BufferCb);
    if (Status == STATUS_OBJECT_NAME_NOT_FOUND)
    {
        Status = RdOpenKey(NULL, &RdWudfServicesPath, FALSE, FALSE, FALSE, KEY_ALL_ACCESS, &Parent, NULL);
        if (NT_SUCCESS(Status))
        {
            Status = RdOpenKey(Parent, ServiceName, FALSE, FALSE, FALSE, KEY_ALL_ACCESS, Key, NULL);
            ZwClose(Parent);
        }
        return Status;
    }

    if (Status != STATUS_BUFFER_OVERFLOW)
        return NT_SUCCESS(Status) ? STATUS_UNSUCCESSFUL : Status;

    Buffer = (PWCHAR)ExAllocatePool2(POOL_FLAG_PAGED, BufferCb, RD_POOL_TAG);
    if (Buffer == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Status = RtlGetPersistedStateLocation(L"DriverStatePath", NULL, NULL, LocationTypeRegistry, Buffer, BufferCb, NULL);
    if (NT_SUCCESS(Status))
    {
        /* The reflector's own state key has to be reachable first */
        Status = IoOpenDriverRegistryKey(DriverObject, DriverRegKeyPersistentState, KEY_READ, 0, &Probe);
        if (NT_SUCCESS(Status))
            ZwClose(Probe);
    }

    if (NT_SUCCESS(Status))
        Status = RtlInitUnicodeStringEx(&StatePath, Buffer);

    if (NT_SUCCESS(Status))
        Status = RdOpenKey(NULL, &StatePath, FALSE, FALSE, FALSE, KEY_ALL_ACCESS, &Parent, NULL);

    if (NT_SUCCESS(Status))
    {
        Status = RdOpenKey(Parent, ServiceName, FALSE, TRUE, FALSE, KEY_ALL_ACCESS, Key, NULL);
        ZwClose(Parent);
    }

    ExFreePoolWithTag(Buffer, RD_POOL_TAG);
    return Status;
}

/**
 * @brief Parameters or State key of one driver in the stack; the key is always created.
 */
static
NTSTATUS
RdOpenServiceKey(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PCUNICODE_STRING ServiceName,
    _In_ BOOLEAN StateKey,
    _In_ ACCESS_MASK DesiredAccess,
    _Out_ PHANDLE Key,
    _Out_ PULONG Disposition)
{
    HANDLE Services;
    HANDLE Service = NULL;
    NTSTATUS Status;

    if (StateKey)
    {
        Status = RdOpenStateServiceKey(DriverObject, ServiceName, &Service);
    }
    else
    {
        Status = RdOpenKey(NULL, &RdWudfServicesPath, FALSE, FALSE, FALSE, KEY_ALL_ACCESS, &Services, NULL);
        if (NT_SUCCESS(Status))
        {
            Status = RdOpenKey(Services, ServiceName, FALSE, FALSE, FALSE, KEY_ALL_ACCESS, &Service, NULL);
            ZwClose(Services);
        }
    }

    if (!NT_SUCCESS(Status))
        return Status;

    Status = RdOpenKey(Service,
                       StateKey ? &RdStateName : &RdParametersName,
                       TRUE,
                       TRUE,
                       FALSE,
                       DesiredAccess,
                       Key,
                       Disposition);
    ZwClose(Service);
    return Status;
}

BOOLEAN
ReflectorFdo::IsStackService(
    _In_ PCUNICODE_STRING ServiceName)
{
    UNICODE_STRING Known;
    PLIST_ENTRY Entry;
    PRD_MODULE Module;

    /* The module list is filled before the host starts and lives as long as the FDO */
    for (Entry = m_Modules.Flink; Entry != &m_Modules; Entry = Entry->Flink)
    {
        Module = CONTAINING_RECORD(Entry, RD_MODULE, Link);
        if (Module->ServiceName == NULL)
            continue;

        RtlInitUnicodeString(&Known, Module->ServiceName);
        if (RtlEqualUnicodeString(&Known, ServiceName, TRUE))
            return TRUE;
    }

    return FALSE;
}

/**
 * @brief Captures the host's interface GUID and reference string and copies the symbolic
 * link of the matching interface this stack registered. Free the link with ExFreePoolWithTag.
 */
NTSTATUS
RdCtrlDevice::CopyInterfaceLink(
    _In_ PWUDF_INTERFACE_STORE_PARAMETERS HostParameters,
    _In_ ULONG HostParametersCb,
    _Out_ PUNICODE_STRING Link)
{
    PWUDF_INTERFACE_STORE_PARAMETERS Captured;
    PRD_DEVICE_INTERFACE Entry;
    UNICODE_STRING Reference;
    SIZE_T Cch;
    NTSTATUS Status;

    RtlInitEmptyUnicodeString(Link, NULL, 0);

    if (HostParametersCb < sizeof(*Captured))
        return STATUS_INVALID_PARAMETER;

    if (!m_InterfaceLockReady)
        return STATUS_INSUFFICIENT_RESOURCES;

    Captured = (PWUDF_INTERFACE_STORE_PARAMETERS)ExAllocatePool2(POOL_FLAG_PAGED, HostParametersCb, RD_POOL_TAG);
    if (Captured == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    _SEH2_TRY
    {
        ProbeForRead(HostParameters, HostParametersCb, TYPE_ALIGNMENT(ULONG64));
        RtlCopyMemory(Captured, HostParameters, HostParametersCb);
        Status = STATUS_SUCCESS;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    if (!NT_SUCCESS(Status))
        goto Exit;

    /* The reference string fills the rest and ends with its only NUL */
    if (Captured->ReferenceCch != (HostParametersCb - sizeof(*Captured)) / sizeof(WCHAR))
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Exit;
    }

    RtlInitEmptyUnicodeString(&Reference, NULL, 0);
    if (Captured->ReferenceCch != 0)
    {
        if (!NT_SUCCESS(RtlStringCchLengthW(Captured->Reference, Captured->ReferenceCch, (size_t *)&Cch)) ||
            Cch != Captured->ReferenceCch - 1)
        {
            Status = STATUS_INVALID_PARAMETER;
            goto Exit;
        }

        Reference.Buffer = Captured->Reference;
        Reference.Length = (USHORT)(Cch * sizeof(WCHAR));
        Reference.MaximumLength = Reference.Length + sizeof(WCHAR);
    }

    KeEnterCriticalRegion();
    ExAcquireResourceSharedLite(&m_InterfaceLock, TRUE);

    Entry = FindInterfaceLocked(&Captured->InterfaceGuid, &Reference);
    if (Entry == NULL)
        Status = STATUS_INVALID_PARAMETER;
    else
    {
        Link->MaximumLength = Entry->SymbolicLink.Length + sizeof(WCHAR);
        Link->Buffer = (PWSTR)ExAllocatePool2(POOL_FLAG_PAGED, Link->MaximumLength, RD_POOL_TAG);
        if (Link->Buffer == NULL)
        {
            Status = STATUS_INSUFFICIENT_RESOURCES;
        }
        else
        {
            RtlCopyUnicodeString(Link, &Entry->SymbolicLink);
            Link->Buffer[Link->Length / sizeof(WCHAR)] = UNICODE_NULL;
            Status = STATUS_SUCCESS;
        }
    }

    ExReleaseResourceLite(&m_InterfaceLock);
    KeLeaveCriticalRegion();

Exit:
    ExFreePoolWithTag(Captured, RD_POOL_TAG);
    return Status;
}

/**
 * @brief Parameters key of an interface the stack registered, then the driver's path below it.
 */
NTSTATUS
RdCtrlDevice::OpenInterfaceKey(
    _In_ PWUDF_INTERFACE_STORE_PARAMETERS HostParameters,
    _In_ ULONG HostParametersCb,
    _In_opt_ PCUNICODE_STRING SubPath,
    _In_ BOOLEAN Create,
    _In_ BOOLEAN Volatile,
    _In_ ACCESS_MASK DesiredAccess,
    _Out_ PHANDLE Key,
    _Out_ PULONG Disposition)
{
    static const UNICODE_STRING Self = RTL_CONSTANT_STRING(L"");
    UNICODE_STRING Link;
    HANDLE InterfaceKey;
    NTSTATUS Status;

    Status = CopyInterfaceLink(HostParameters, HostParametersCb, &Link);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = IoOpenDeviceInterfaceRegistryKey(&Link, DesiredAccess, &InterfaceKey);
    ExFreePoolWithTag(Link.Buffer, RD_POOL_TAG);
    if (!NT_SUCCESS(Status))
        return Status;

    /* The interface key comes back as a kernel handle; the host gets its own */
    if (SubPath == NULL)
        Status = RdOpenKey(InterfaceKey, &Self, TRUE, FALSE, FALSE, DesiredAccess, Key, NULL);
    else
        Status = RdOpenKeyPath(InterfaceKey, SubPath, TRUE, Create, Volatile, DesiredAccess, Key, Disposition);

    ZwClose(InterfaceKey);
    return Status;
}

/**
 * @brief IOCTL_WUDF_OPEN_REGISTRY_KEY. Opens the key in kernel mode and returns
 * a handle in the calling host, since the host account can't write these keys itself.
 */
NTSTATUS
RdCtrlDevice::OnOpenRegistryKey(
    _In_ PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    ULONG InputCb = Stack->Parameters.DeviceIoControl.InputBufferLength;
    ULONG OutputCb = Stack->Parameters.DeviceIoControl.OutputBufferLength;
    PWUDF_OPEN_REGISTRY_KEY_REQUEST Request = (PWUDF_OPEN_REGISTRY_KEY_REQUEST)Irp->AssociatedIrp.SystemBuffer;
    PWUDF_OPEN_REGISTRY_KEY_REPLY Reply;
    UNICODE_STRING NameString;
    UNICODE_STRING SubPathString;
    PUNICODE_STRING Name = NULL;
    PUNICODE_STRING SubPath = NULL;
    ULONG MaxRoot;
    ULONG StringsCch;
    SIZE_T Cch;
    HANDLE Key = NULL;
    ULONG Disposition = 0;
    BOOLEAN Create;
    BOOLEAN Volatile;
    ULONG Access;
    NTSTATUS Status;

    Irp->IoStatus.Information = 0;

    if (Request == NULL || InputCb < sizeof(*Request))
        return CompleteAndRelease(Irp, STATUS_BUFFER_TOO_SMALL);

    MaxRoot = (m_Fdo != NULL && m_Fdo->IsLegacyStack()) ? RdRootDeviceMap
                                                         : RdRootState;
    Create = (Request->CreateIfMissing == TRUE);
    Volatile = (Request->CreateVolatile == TRUE);
    Access = Request->DesiredAccess;

    if (Request->RootClass > MaxRoot ||
        (Volatile && !Create) ||
        (Access & RD_REG_FORBIDDEN_ACCESS) != 0 ||
        OutputCb != sizeof(*Reply))
    {
        return CompleteAndRelease(Irp, STATUS_INVALID_PARAMETER);
    }

    /* Both strings fill the rest of the buffer exactly */
    StringsCch = Request->NameCch + Request->SubPathCch;
    if (StringsCch < Request->NameCch ||
        StringsCch != (InputCb - FIELD_OFFSET(WUDF_OPEN_REGISTRY_KEY_REQUEST, Strings)) / sizeof(WCHAR))
    {
        return CompleteAndRelease(Irp, STATUS_INVALID_PARAMETER);
    }

    if (Request->NameCch == 0 ||
        !NT_SUCCESS(RtlStringCchLengthW(Request->Strings, Request->NameCch, (size_t *)&Cch)) ||
        Cch != Request->NameCch - 1)
    {
        return CompleteAndRelease(Irp, STATUS_INVALID_PARAMETER);
    }

    if (Cch == 0)
    {
        /* Only an interface key may name no path */
        if (Request->RootClass != RdRootInterface)
            return CompleteAndRelease(Irp, STATUS_INVALID_PARAMETER);
    }
    else
    {
        /* A lone backslash is the devnode key itself, read only */
        if (Request->Strings[0] == OBJ_NAME_PATH_SEPARATOR)
        {
            if (Request->RootClass > RdRootSoftware ||
                Request->Strings[1] != UNICODE_NULL ||
                Request->CreateIfMissing != FALSE ||
                (Access & ~RD_REG_ROOT_ACCESS) != 0)
            {
                return CompleteAndRelease(Irp, STATUS_INVALID_PARAMETER);
            }

            Request->Strings[0] = UNICODE_NULL;
        }

        RtlInitUnicodeString(&NameString, Request->Strings);
        Name = &NameString;
    }

    if (Request->SubPathCch > 1)
    {
        if (!NT_SUCCESS(RtlStringCchLengthW(Request->Strings + Request->NameCch, Request->SubPathCch, (size_t *)&Cch)) ||
            Cch != Request->SubPathCch - 1)
        {
            return CompleteAndRelease(Irp, STATUS_INVALID_PARAMETER);
        }

        RtlInitUnicodeString(&SubPathString, Request->Strings + Request->NameCch);
        SubPath = &SubPathString;
    }

    if (Name == NULL && SubPath != NULL)
        return CompleteAndRelease(Irp, STATUS_INVALID_PARAMETER);

    switch (Request->RootClass)
    {
        case RdRootHardware:
        case RdRootSoftware:
            Status = RdOpenDevnodeKey(m_Pdo,
                                      (Request->RootClass == RdRootHardware) ? PLUGPLAY_REGKEY_DEVICE : PLUGPLAY_REGKEY_DRIVER,
                                      Name,
                                      SubPath,
                                      Create,
                                      Volatile,
                                      Access,
                                      &Key,
                                      &Disposition);
            break;

        case RdRootInterface:
            Status = OpenInterfaceKey(Request->InterfaceParameters,
                                      Request->InterfaceParametersCb,
                                      Name,
                                      Create,
                                      Volatile,
                                      Access,
                                      &Key,
                                      &Disposition);
            break;

        case RdRootDeviceMap:
            Status = RdOpenDeviceMapKey(Name, SubPath, Create, Volatile, Access, &Key, &Disposition);
            break;

        default:
            if (m_Fdo == NULL || !m_Fdo->IsStackService(Name))
            {
                Status = STATUS_INVALID_PARAMETER;
                break;
            }

            Status = RdOpenServiceKey(m_Driver->DriverObject(),
                                      Name,
                                      (Request->RootClass == RdRootState),
                                      Access,
                                      &Key,
                                      &Disposition);
            break;
    }

    if (!NT_SUCCESS(Status))
    {
        DPRINT1("WUDFRd: registry root %lu for %S failed (0x%lx)\n", Request->RootClass, m_Name, Status);
        return CompleteAndRelease(Irp, Status);
    }

    /* The reply overwrites the request in the shared buffer */
    Reply = (PWUDF_OPEN_REGISTRY_KEY_REPLY)Irp->AssociatedIrp.SystemBuffer;
    RtlZeroMemory(Reply, sizeof(*Reply));
    Reply->Key = Key;
    Reply->Disposition = Disposition;
    Irp->IoStatus.Information = sizeof(*Reply);
    return CompleteAndRelease(Irp, STATUS_SUCCESS);
}
