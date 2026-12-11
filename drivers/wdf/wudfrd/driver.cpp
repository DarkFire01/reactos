/*
 * PROJECT:     ReactOS User Mode Driver Framework Reflector
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Driver entry, unload and the state shared by all reflector devices
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "wudfrd.h"

#define NDEBUG
#include <debug.h>

/* GUID text is 36 characters plus the terminator */
#define RD_GUID_TEXT_CCH 37

/* Back off from 125 ms up to 8 s while a deleted control device drains */
#define RD_RUNDOWN_FIRST_MS 125
#define RD_RUNDOWN_LAST_MS 8000

static DRIVER_UNLOAD RdUnload;
static FAST_IO_DEVICE_CONTROL RdFastIoDeviceControl;

BOOLEAN
NTAPI
RdReadDword(
    _In_ HANDLE Key,
    _In_ PCWSTR ValueName,
    _Out_ PULONG Value)
{
    union
    {
        KEY_VALUE_PARTIAL_INFORMATION Info;
        UCHAR Bytes[FIELD_OFFSET(KEY_VALUE_PARTIAL_INFORMATION, Data) + sizeof(ULONG)];
    } Buffer;
    UNICODE_STRING Name;
    ULONG ResultLength = 0;
    NTSTATUS Status;

    *Value = 0;

    RtlZeroMemory(&Buffer, sizeof(Buffer));
    RtlInitUnicodeString(&Name, ValueName);

    Status = ZwQueryValueKey(Key, &Name, KeyValuePartialInformation, &Buffer, sizeof(Buffer), &ResultLength);
    if (!NT_SUCCESS(Status) || ResultLength != sizeof(Buffer))
        return FALSE;

    if (Buffer.Info.Type != REG_DWORD || Buffer.Info.DataLength != sizeof(ULONG))
        return FALSE;

    RtlCopyMemory(Value, Buffer.Info.Data, sizeof(ULONG));
    return TRUE;
}

NTSTATUS
NTAPI
RdOpenKey(
    _In_opt_ HANDLE Root,
    _In_ PCWSTR Path,
    _In_ ACCESS_MASK DesiredAccess,
    _Out_ PHANDLE Key)
{
    OBJECT_ATTRIBUTES ObjectAttributes;
    UNICODE_STRING Name;

    RtlInitUnicodeString(&Name, Path);
    InitializeObjectAttributes(&ObjectAttributes, &Name, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, Root, NULL);

    return ZwOpenKey(Key, DesiredAccess, &ObjectAttributes);
}

/**
 * @brief Reads a value of any size into a pool buffer the caller frees with RD_POOL_TAG.
 */
NTSTATUS
NTAPI
RdQueryValue(
    _In_ HANDLE Key,
    _In_ PCWSTR ValueName,
    _Outptr_ PKEY_VALUE_PARTIAL_INFORMATION *Information)
{
    PKEY_VALUE_PARTIAL_INFORMATION Buffer = NULL;
    UNICODE_STRING Name;
    ULONG Needed = 0;
    ULONG Size;
    NTSTATUS Status;

    *Information = NULL;
    RtlInitUnicodeString(&Name, ValueName);

    Status = ZwQueryValueKey(Key, &Name, KeyValuePartialInformation, NULL, 0, &Needed);
    if (Status != STATUS_BUFFER_TOO_SMALL && Status != STATUS_BUFFER_OVERFLOW)
        return NT_SUCCESS(Status) ? STATUS_UNSUCCESSFUL : Status;

    /* Room for a terminator the stored string may lack */
    Size = Needed + 2 * sizeof(WCHAR);
    if (Size < Needed)
        return STATUS_INTEGER_OVERFLOW;

    Buffer = (PKEY_VALUE_PARTIAL_INFORMATION)ExAllocatePool2(POOL_FLAG_PAGED, Size, RD_POOL_TAG);
    if (Buffer == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Status = ZwQueryValueKey(Key, &Name, KeyValuePartialInformation, Buffer, Needed, &Needed);
    if (!NT_SUCCESS(Status))
    {
        ExFreePoolWithTag(Buffer, RD_POOL_TAG);
        return Status;
    }

    *Information = Buffer;
    return STATUS_SUCCESS;
}

/* Builds Prefix followed by a fresh GUID in registry format without braces */
PWSTR
NTAPI
RdCreateUniqueName(
    _In_ PCWSTR Prefix)
{
    UUID Uuid;
    SIZE_T Cch;
    PWSTR Name;

    if (!NT_SUCCESS(ExUuidCreate(&Uuid)))
        return NULL;

    Cch = wcslen(Prefix) + RD_GUID_TEXT_CCH;
    Name = (PWSTR)ExAllocatePool2(POOL_FLAG_NON_PAGED, Cch * sizeof(WCHAR), RD_POOL_TAG);
    if (Name == NULL)
        return NULL;

    if (!NT_SUCCESS(RtlStringCchPrintfW(Name,
                                        Cch,
                                        L"%s%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x",
                                        Prefix,
                                        Uuid.Data1,
                                        Uuid.Data2,
                                        Uuid.Data3,
                                        Uuid.Data4[0],
                                        Uuid.Data4[1],
                                        Uuid.Data4[2],
                                        Uuid.Data4[3],
                                        Uuid.Data4[4],
                                        Uuid.Data4[5],
                                        Uuid.Data4[6],
                                        Uuid.Data4[7])))
    {
        ExFreePoolWithTag(Name, RD_POOL_TAG);
        return NULL;
    }

    return Name;
}

/* Driver state */

ReflectorDriver::ReflectorDriver(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_opt_ PUNICODE_STRING RegistryPath,
    _In_ BOOLEAN Companion) :
    m_Status(STATUS_SUCCESS),
    m_DriverObject(DriverObject),
    m_LocksReady(FALSE),
    m_ManagerProcess(NULL),
    m_Manager(NULL),
    m_ManagerControl(NULL),
    m_SharedUsers(0),
    m_HostFailKdDebugBreak(RD_HOST_FAIL_BREAK_DEFAULT),
    m_IfrFromPagedPool(FALSE),
    m_IfrDisabled(FALSE),
    m_IsCompanion(Companion),
    m_Deleting(FALSE)
{
    HANDLE RootKey = NULL;
    ULONG Index;
    NTSTATUS Status;

    InitializeListHead(&m_FdoList);
    InitializeListHead(&m_ProcessList);
    RtlInitUnicodeString(&m_RegistryPath, NULL);

    /* Device control on the control devices can skip the IRP path */
    RtlZeroMemory(&m_FastIo, sizeof(m_FastIo));
    m_FastIo.SizeOfFastIoDispatch = sizeof(m_FastIo);
    m_FastIo.FastIoDeviceControl = RdFastIoDeviceControl;
    DriverObject->FastIoDispatch = &m_FastIo;

    if (RegistryPath != NULL)
    {
        m_RegistryPath.Buffer = (PWSTR)ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                                       RegistryPath->Length + sizeof(WCHAR),
                                                       RD_POOL_TAG);
        if (m_RegistryPath.Buffer == NULL)
        {
            Status = STATUS_NO_MEMORY;
            goto Exit;
        }

        m_RegistryPath.MaximumLength = RegistryPath->Length + sizeof(WCHAR);
        RtlCopyUnicodeString(&m_RegistryPath, RegistryPath);
        m_RegistryPath.Buffer[m_RegistryPath.Length / sizeof(WCHAR)] = UNICODE_NULL;
    }

    for (Index = 0; Index <= IRP_MJ_MAXIMUM_FUNCTION; Index++)
        DriverObject->MajorFunction[Index] = RdDispatch;

    DriverObject->DriverExtension->AddDevice = RdAddDevice;
    DriverObject->DriverUnload = RdUnload;

    ExInitializeResourceLite(&m_Lock);
    ExInitializeResourceLite(&m_FdoLock);
    m_LocksReady = TRUE;

    /* Without the driver manager no device can get a host, so loading fails */
    Status = ConnectToManager();
    if (!NT_SUCCESS(Status))
        goto Exit;

    Status = RdOpenKey(NULL, RD_WUDF_ROOT_KEY, KEY_READ, &RootKey);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("WUDFRd: WUDF root key missing (0x%lx)\n", Status);
        goto Exit;
    }

    ReadRootSettings(RootKey);
    ZwClose(RootKey);

    ReadGlobalSettings();

Exit:
    m_Status = Status;
}

ReflectorDriver::~ReflectorDriver()
{
    if (m_Manager != NULL)
        delete m_Manager;

    if (m_LocksReady)
    {
        ExDeleteResourceLite(&m_FdoLock);
        ExDeleteResourceLite(&m_Lock);
    }

    if (m_RegistryPath.Buffer != NULL)
        ExFreePoolWithTag(m_RegistryPath.Buffer, RD_POOL_TAG);

    if (m_DriverObject->FastIoDispatch == &m_FastIo)
        m_DriverObject->FastIoDispatch = NULL;
}

ReflectorDriver *
ReflectorDriver::FromDriverObject(
    _In_ PDRIVER_OBJECT DriverObject)
{
    ReflectorDriver **Slot;

    Slot = (ReflectorDriver **)IoGetDriverObjectExtension(DriverObject, (PVOID)&DriverEntry);
    return (Slot != NULL) ? *Slot : NULL;
}

NTSTATUS
ReflectorDriver::ConnectToManager(VOID)
{
    NTSTATUS Status;

    m_Manager = new KmLpcClient();
    if (m_Manager == NULL)
        return STATUS_NO_MEMORY;

    /* Only a LocalSystem server may answer, and that is the driver manager */
    Status = m_Manager->Connect(RD_PROCESS_MANAGEMENT_PORT,
                                SeExports->SeLocalSystemSid,
                                PsGetCurrentProcessId(),
                                m_IsCompanion ? ClientIdCompanionReflector : ClientIdUmdfReflector,
                                m_IsCompanion ? RD_COMPANION_MAX_MESSAGE_LENGTH : RD_MAX_MESSAGE_LENGTH);
    if (!NT_SUCCESS(Status))
    {
        if (Status == STATUS_OBJECT_NAME_NOT_FOUND)
            DPRINT1("WUDFRd: Driver manager is not running\n");
        else
            DPRINT1("WUDFRd: Connecting to %S failed (0x%lx)\n", RD_PROCESS_MANAGEMENT_PORT, Status);

        delete m_Manager;
        m_Manager = NULL;
        return Status;
    }

    DPRINT1("WUDFRd: Connected to the driver manager\n");
    return STATUS_SUCCESS;
}

VOID
ReflectorDriver::ReadRootSettings(
    _In_ HANDLE RootKey)
{
    ULONG Value;

    if (RdReadDword(RootKey, L"HostFailKdDebugBreak", &Value))
    {
        if ((LONG)Value < RD_HOST_FAIL_BREAK_LIMIT)
            m_HostFailKdDebugBreak = Value;
        else
            DPRINT1("WUDFRd: Ignoring HostFailKdDebugBreak %lu\n", Value);
    }

    if (RdReadDword(RootKey, L"IfrBufferFromPagedPool", &Value) && Value != 0)
        m_IfrFromPagedPool = TRUE;
}

VOID
ReflectorDriver::ReadGlobalSettings(VOID)
{
    HANDLE Key;
    ULONG Value;

    if (!NT_SUCCESS(RdOpenKey(NULL, RD_WDF_CONTROL_KEY, GENERIC_READ, &Key)))
        return;

    if (RdReadDword(Key, L"WdfGlobalLogsDisabled", &Value) && Value == 1)
        m_IfrDisabled = TRUE;

    ZwClose(Key);
}

VOID
ReflectorDriver::MarkForDelete(VOID)
{
    m_Deleting = TRUE;

    if (m_Manager != NULL)
    {
        delete m_Manager;
        m_Manager = NULL;
    }
}

VOID
ReflectorDriver::LockFdoList(VOID)
{
    KeEnterCriticalRegion();
    ExAcquireResourceExclusiveLite(&m_FdoLock, TRUE);
}

VOID
ReflectorDriver::UnlockFdoList(VOID)
{
    ExReleaseResourceLite(&m_FdoLock);
    KeLeaveCriticalRegion();
}

ReflectorFdo *
ReflectorDriver::FindFdoLocked(
    _In_ PCWSTR PdoName)
{
    PLIST_ENTRY Entry;
    ReflectorFdo *Fdo;

    for (Entry = m_FdoList.Flink; Entry != &m_FdoList; Entry = Entry->Flink)
    {
        Fdo = CONTAINING_RECORD(Entry, ReflectorFdo, m_Link);
        if (!Fdo->IsDeleting() && wcscmp(Fdo->Name(), PdoName) == 0)
            return Fdo;
    }

    return NULL;
}

VOID
ReflectorDriver::InsertFdoLocked(
    _In_ ReflectorFdo *Fdo)
{
    InsertHeadList(&m_FdoList, &Fdo->m_Link);
}

VOID
ReflectorDriver::RemoveFdo(
    _In_ ReflectorFdo *Fdo)
{
    LockFdoList();
    RemoveEntryList(&Fdo->m_Link);
    InitializeListHead(&Fdo->m_Link);
    UnlockFdoList();
}

/* Shared resources */

KmLpcRequest *
ReflectorDriver::BuildControlObjectName(
    _In_ PCWSTR ControlName)
{
    PWDFPROCMGMT_MESSAGE_CONTROL_OBJECT_NAME Body;
    KmLpcRequest *Request;
    SIZE_T NameCb;
    NTSTATUS Status;

    Status = RtlStringCbLengthW(ControlName, 0xFFFF, &NameCb);
    if (!NT_SUCCESS(Status))
        return NULL;

    /* The name travels in the data section, terminator included */
    NameCb += sizeof(WCHAR);
    Status = KmLpcRequest::Create(m_Manager,
                                  sizeof(*Body),
                                  sizeof(WDFPROCMGMT_MESSAGE_CONTROL_OBJECT_NAME_REPLY),
                                  NameCb,
                                  0,
                                  TRUE,
                                  &Request);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("WUDFRd: ControlObjectName request failed (0x%lx)\n", Status);
        return NULL;
    }

    Body = (PWDFPROCMGMT_MESSAGE_CONTROL_OBJECT_NAME)Request->Body(sizeof(*Body));
    Body->Header.Message = WdfProcMgmt_Message_ControlObjectName;
    Body->ServiceType = m_IsCompanion ? WudfServiceTypeCompanion : WudfServiceTypeDriver;
    Body->ControlObjectNameOffset = 0;

    Request->CopyData(ControlName, NameCb, 0);
    return Request;
}

/* The first FDO creates the manager control device and names it to the driver manager */
NTSTATUS
ReflectorDriver::PrepareSharedResources(VOID)
{
    PWUDFMESSAGE_REPLY_HEADER Reply;
    KmLpcRequest *Request = NULL;
    PWSTR ControlName = NULL;
    NTSTATUS Status = STATUS_SUCCESS;

    KeEnterCriticalRegion();
    ExAcquireResourceExclusiveLite(&m_Lock, TRUE);

    if (m_Manager == NULL)
        goto Unlock;

    if (m_SharedUsers != 0)
    {
        m_SharedUsers += 1;
        goto Unlock;
    }

    ControlName = RdCreateUniqueName(RD_MANAGER_CONTROL_PREFIX);
    if (ControlName == NULL)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Unlock;
    }

    m_ManagerControl = new MgrControlDevice(this, ControlName, m_Manager->PeerProcessId());
    if (m_ManagerControl == NULL)
    {
        Status = STATUS_NO_MEMORY;
        goto Unlock;
    }

    Status = m_ManagerControl->Status();
    if (!NT_SUCCESS(Status))
        goto Unlock;

    Request = BuildControlObjectName(m_ManagerControl->Name());
    if (Request == NULL)
    {
        Status = STATUS_NO_MEMORY;
        goto Unlock;
    }

    Reply = Request->SendWait(RD_MANAGER_REPLY_TIMEOUT, NULL);
    if (Reply == NULL)
    {
        DPRINT1("WUDFRd: Driver manager did not take the control device name\n");
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Unlock;
    }

    if (!NT_SUCCESS(Reply->NtStatus))
    {
        DPRINT1("WUDFRd: Driver manager refused %S (0x%lx)\n", ControlName, Reply->NtStatus);
        Status = Reply->NtStatus;
        goto Unlock;
    }

    /* The cancel safe queue for host requests joins here with C4 */
    m_SharedUsers += 1;
    DPRINT1("WUDFRd: Driver manager control device is %S\n", ControlName);

Unlock:
    ExReleaseResourceLite(&m_Lock);
    KeLeaveCriticalRegion();

    if (!NT_SUCCESS(Status) && m_ManagerControl != NULL)
        DeleteManagerControl();

    if (ControlName != NULL)
        ExFreePoolWithTag(ControlName, RD_POOL_TAG);

    if (Request != NULL)
        delete Request;

    return Status;
}

VOID
ReflectorDriver::UnprepareSharedResources(VOID)
{
    KeEnterCriticalRegion();
    ExAcquireResourceExclusiveLite(&m_Lock, TRUE);

    m_SharedUsers -= 1;
    if (m_SharedUsers == 0)
        DeleteManagerControl();

    ExReleaseResourceLite(&m_Lock);
    KeLeaveCriticalRegion();
}

VOID
ReflectorDriver::DeleteManagerControl(VOID)
{
    PDEVICE_OBJECT DeviceObject = m_ManagerControl->DeviceObject();

    m_ManagerControl->MarkForDelete();
    delete m_ManagerControl;
    m_ManagerControl = NULL;

    if (DeviceObject != NULL)
        WaitForDeviceRundown(DeviceObject);
}

BOOLEAN
ReflectorDriver::DeviceStillListed(
    _In_ PDEVICE_OBJECT DeviceObject)
{
    PDEVICE_OBJECT Inline[2];
    PDEVICE_OBJECT *List = Inline;
    PDEVICE_OBJECT *Allocated = NULL;
    ULONG Count = 0;
    ULONG Index;
    BOOLEAN Found = FALSE;
    NTSTATUS Status;

    /* When the list cannot be read the device is assumed to still be there */
    Status = IoEnumerateDeviceObjectList(m_DriverObject, Inline, sizeof(Inline), &Count);
    if (!NT_SUCCESS(Status))
    {
        if (Count > MAXULONG / sizeof(PDEVICE_OBJECT))
            return TRUE;

        Allocated = (PDEVICE_OBJECT *)ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                                      Count * sizeof(PDEVICE_OBJECT),
                                                      RD_POOL_TAG);
        if (Allocated == NULL)
            return TRUE;

        Status = IoEnumerateDeviceObjectList(m_DriverObject, Allocated, Count * sizeof(PDEVICE_OBJECT), &Count);
        if (!NT_SUCCESS(Status))
        {
            ExFreePoolWithTag(Allocated, RD_POOL_TAG);
            return TRUE;
        }

        List = Allocated;
    }

    for (Index = 0; Index < Count; Index++)
    {
        if (List[Index] == DeviceObject)
            Found = TRUE;

        ObDereferenceObject(List[Index]);
    }

    if (Allocated != NULL)
        ExFreePoolWithTag(Allocated, RD_POOL_TAG);

    return Found;
}

VOID
ReflectorDriver::WaitForDeviceRundown(
    _In_ PDEVICE_OBJECT DeviceObject)
{
    LARGE_INTEGER Delay;
    ULONG Milliseconds;

    if (!DeviceStillListed(DeviceObject))
        return;

    for (Milliseconds = RD_RUNDOWN_FIRST_MS; Milliseconds <= RD_RUNDOWN_LAST_MS; Milliseconds *= 2)
    {
        Delay.QuadPart = -10000LL * Milliseconds;
        KeDelayExecutionThread(KernelMode, FALSE, &Delay);

        if (!DeviceStillListed(DeviceObject))
            return;
    }
}

/* Dispatch */

NTSTATUS
NTAPI
RdDispatch(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PRD_DEVICE_EXTENSION Extension = (PRD_DEVICE_EXTENSION)DeviceObject->DeviceExtension;
    UCHAR MajorFunction = IoGetCurrentIrpStackLocation(Irp)->MajorFunction;
    NTSTATUS Status;

    /* Close and cleanup must get through even while the device is going away */
    if (MajorFunction != IRP_MJ_CLOSE && MajorFunction != IRP_MJ_CLEANUP)
    {
        Status = IoAcquireRemoveLock(&Extension->RemoveLock, Irp);
        if (!NT_SUCCESS(Status))
        {
            if (MajorFunction == IRP_MJ_POWER)
                PoStartNextPowerIrp(Irp);

            Irp->IoStatus.Status = Status;
            IoCompleteRequest(Irp, IO_NO_INCREMENT);
            return Status;
        }
    }

    return Extension->Owner->DispatchIrp(Irp);
}

static
BOOLEAN
NTAPI
RdFastIoDeviceControl(
    _In_ PFILE_OBJECT FileObject,
    _In_ BOOLEAN Wait,
    _In_opt_ PVOID InputBuffer,
    _In_ ULONG InputBufferLength,
    _Out_opt_ PVOID OutputBuffer,
    _In_ ULONG OutputBufferLength,
    _In_ ULONG IoControlCode,
    _Out_ PIO_STATUS_BLOCK IoStatus,
    _In_ PDEVICE_OBJECT DeviceObject)
{
    UNREFERENCED_PARAMETER(FileObject);
    UNREFERENCED_PARAMETER(Wait);
    UNREFERENCED_PARAMETER(InputBuffer);
    UNREFERENCED_PARAMETER(InputBufferLength);
    UNREFERENCED_PARAMETER(OutputBuffer);
    UNREFERENCED_PARAMETER(OutputBufferLength);
    UNREFERENCED_PARAMETER(IoControlCode);
    UNREFERENCED_PARAMETER(IoStatus);
    UNREFERENCED_PARAMETER(DeviceObject);

    /* Host control devices take the fast path once they exist (C4) */
    return FALSE;
}

/* Entry and unload */

static
VOID
NTAPI
RdUnload(
    _In_ PDRIVER_OBJECT DriverObject)
{
    ReflectorDriver **Slot;

    WdfDriverMiniportUnload(WdfGetDriver());

    Slot = (ReflectorDriver **)IoGetDriverObjectExtension(DriverObject, (PVOID)&DriverEntry);
    if (Slot == NULL || *Slot == NULL)
        return;

    (*Slot)->MarkForDelete();
    delete *Slot;
    *Slot = NULL;
}

extern "C"
NTSTATUS
NTAPI
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath)
{
    WDF_DRIVER_CONFIG Config;
    WDFDRIVER Driver;
    ReflectorDriver **Slot = NULL;
    NTSTATUS Status;

    /* The reflector owns every dispatch entry and AddDevice itself */
    WDF_DRIVER_CONFIG_INIT(&Config, WDF_NO_EVENT_CALLBACK);
    Config.DriverInitFlags |= WdfDriverInitNoDispatchOverride;

    Status = WdfDriverCreate(DriverObject, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES, &Config, &Driver);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("WUDFRd: WdfDriverCreate failed (0x%lx)\n", Status);
        return Status;
    }

    Status = IoAllocateDriverObjectExtension(DriverObject, (PVOID)&DriverEntry, sizeof(*Slot), (PVOID *)&Slot);
    if (!NT_SUCCESS(Status))
        goto Fail;

    *Slot = new ReflectorDriver(DriverObject, RegistryPath, FALSE);
    if (*Slot == NULL)
    {
        Status = STATUS_NO_MEMORY;
        goto Fail;
    }

    Status = (*Slot)->Status();
    if (NT_SUCCESS(Status))
        return Status;

    DPRINT1("WUDFRd: Reflector setup failed (0x%lx)\n", Status);

Fail:
    RdUnload(DriverObject);
    return Status;
}
