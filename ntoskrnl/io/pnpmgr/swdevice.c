/*
 * PROJECT:     ReactOS Kernel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Software devices: devnodes user mode creates through cfgmgr32 SwDeviceCreate
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/* INCLUDES ******************************************************************/

#include <ntoskrnl.h>
#include <devpkey.h>
#include <swdevicedef.h>
#include <reactos/swdevioctl.h>

#define NDEBUG
#include <debug.h>

#define TAG_PNP_SWDEVICE            'wSpP'

/* Instance paths are SWD\<enumerator>\<instance id> */
#define PIP_SW_ENUMERATOR           L"SWD"
#define PIP_SW_MAX_ID_CHARS         200

/* TYPES *********************************************************************/

typedef struct _PIP_SW_INTERFACE
{
    LIST_ENTRY Link;
    UNICODE_STRING SymbolicLink;
    BOOLEAN WantEnabled;
    BOOLEAN Enabled;
} PIP_SW_INTERFACE, *PPIP_SW_INTERFACE;

/** @brief Extension of a software device PDO. */
typedef struct _PIP_SW_DEVICE
{
    LIST_ENTRY Link;
    PDEVICE_OBJECT Pdo;
    PDEVICE_OBJECT ParentPdo;
    UNICODE_STRING InstancePath;
    UNICODE_STRING DeviceId;
    UNICODE_STRING InstanceId;
    PWSTR HardwareIds;
    ULONG HardwareIdsSize;
    PWSTR CompatibleIds;
    ULONG CompatibleIdsSize;
    PWSTR Description;
    PWSTR Location;
    ULONG Capabilities;
    SW_DEVICE_LIFETIME Lifetime;
    BOOLEAN Gone;
    BOOLEAN Started;
    BOOLEAN Initialized;
    PIRP CreateIrp;
    LIST_ENTRY Interfaces;
} PIP_SW_DEVICE, *PPIP_SW_DEVICE;

/* GLOBALS *******************************************************************/

static PDRIVER_OBJECT PiSwDriverObject;
static PDEVICE_OBJECT PiSwApiDevice;
static FAST_MUTEX PiSwLock;
static LIST_ENTRY PiSwDevices;

PDEVICE_OBJECT
IopGetDeviceObjectFromDeviceInstance(PUNICODE_STRING DeviceInstance);

NTSTATUS
NTAPI
RtlCheckTokenMembership(
    _In_opt_ PACCESS_TOKEN Token,
    _In_ PSID Sid,
    _Out_ PBOOLEAN IsMember);

NTSTATUS
NTAPI
PiSetInstanceProperty(
    _In_ PCUNICODE_STRING InstancePath,
    _In_ const DEVPROPKEY *PropertyKey,
    _In_opt_ PCUNICODE_STRING LocaleName,
    _In_ DEVPROPTYPE Type,
    _In_ ULONG Size,
    _In_reads_bytes_opt_(Size) PVOID Data);

#if (NTDDI_VERSION < NTDDI_WIN8)
NTSTATUS
NTAPI
IoSetDeviceInterfacePropertyData(
    _In_ PUNICODE_STRING SymbolicLinkName,
    _In_ CONST DEVPROPKEY *PropertyKey,
    _In_ LCID Lcid,
    _In_ ULONG Flags,
    _In_ DEVPROPTYPE Type,
    _In_ ULONG Size,
    _In_reads_bytes_opt_(Size) PVOID Data);
#endif

/* HELPERS *******************************************************************/

static
PPIP_SW_DEVICE
PiSwFromPdo(
    _In_ PDEVICE_OBJECT Pdo)
{
    return Pdo->DeviceExtension;
}

/** @brief Gives the string at an offset of a request, it must end inside the request. */
static
NTSTATUS
PiSwGetString(
    _In_reads_bytes_(Size) PUCHAR Request,
    _In_ ULONG Size,
    _In_ ULONG Offset,
    _In_ BOOLEAN List,
    _Out_ PCWSTR *String,
    _Out_opt_ PULONG Bytes)
{
    PCWSTR Start, End, Cursor;

    *String = NULL;
    if (Bytes)
        *Bytes = 0;

    if (Offset == 0)
        return STATUS_SUCCESS;

    if (Offset >= Size || (Offset % sizeof(WCHAR)) != 0)
        return STATUS_INVALID_PARAMETER;

    Start = (PCWSTR)(Request + Offset);
    End = (PCWSTR)(Request + (Size & ~(sizeof(WCHAR) - 1)));

    for (Cursor = Start; Cursor < End; Cursor++)
    {
        if (*Cursor != UNICODE_NULL)
            continue;

        /* A list ends at an empty string */
        if (!List || Cursor == Start || Cursor[-1] == UNICODE_NULL)
        {
            *String = Start;
            if (Bytes)
                *Bytes = (ULONG)((PUCHAR)(Cursor + 1) - (PUCHAR)Start);
            return STATUS_SUCCESS;
        }
    }

    return STATUS_INVALID_PARAMETER;
}

static
PWSTR
PiSwDuplicate(
    _In_reads_bytes_(Bytes) PCWSTR Source,
    _In_ ULONG Bytes)
{
    PWSTR Copy;

    Copy = ExAllocatePoolWithTag(PagedPool, Bytes, TAG_PNP_SWDEVICE);
    if (Copy)
        RtlCopyMemory(Copy, Source, Bytes);

    return Copy;
}

/** @brief Ids may not hold path separators or control characters. */
static
BOOLEAN
PiSwIsValidId(
    _In_ PCWSTR Id)
{
    SIZE_T Length = wcslen(Id);
    SIZE_T i;

    if (Length == 0 || Length > PIP_SW_MAX_ID_CHARS)
        return FALSE;

    for (i = 0; i < Length; i++)
    {
        if (Id[i] <= L' ' || Id[i] == L'\\' || Id[i] == L',')
            return FALSE;
    }

    return TRUE;
}

/** @brief Applies the properties of a request to a device or an interface. */
static
NTSTATUS
PiSwApplyProperties(
    _In_reads_bytes_(Size) PUCHAR Request,
    _In_ ULONG Size,
    _In_ ULONG Count,
    _In_ ULONG Offset,
    _In_opt_ PCUNICODE_STRING InstancePath,
    _In_opt_ PUNICODE_STRING SymbolicLink)
{
    PSWDEV_PROPERTY_ENTRY Entries;
    UNICODE_STRING Locale;
    PCWSTR LocaleName;
    PVOID Data;
    ULONG i;
    NTSTATUS Status;

    if (Count == 0)
        return STATUS_SUCCESS;

    if (Offset == 0 || Offset > Size ||
        Count > (Size - Offset) / sizeof(SWDEV_PROPERTY_ENTRY))
    {
        return STATUS_INVALID_PARAMETER;
    }

    Entries = (PSWDEV_PROPERTY_ENTRY)(Request + Offset);
    for (i = 0; i < Count; i++)
    {
        /* Per user properties live in the user hive, a device stores system ones only */
        if (Entries[i].Store != DEVPROP_STORE_SYSTEM)
            return STATUS_INVALID_PARAMETER;

        if (Entries[i].DataSize != 0 &&
            (Entries[i].DataOffset == 0 || Entries[i].DataOffset > Size ||
             Entries[i].DataSize > Size - Entries[i].DataOffset))
        {
            return STATUS_INVALID_PARAMETER;
        }
        Data = Entries[i].DataSize ? Request + Entries[i].DataOffset : NULL;

        Status = PiSwGetString(Request, Size, Entries[i].LocaleOffset, FALSE, &LocaleName, NULL);
        if (!NT_SUCCESS(Status))
            return Status;
        if (LocaleName)
            RtlInitUnicodeString(&Locale, LocaleName);

        if (SymbolicLink)
        {
            Status = IoSetDeviceInterfacePropertyData(SymbolicLink,
                                                      &Entries[i].Key,
                                                      LOCALE_NEUTRAL,
                                                      0,
                                                      Entries[i].Type,
                                                      Entries[i].DataSize,
                                                      Data);
        }
        else
        {
            Status = PiSetInstanceProperty(InstancePath,
                                           &Entries[i].Key,
                                           LocaleName ? &Locale : NULL,
                                           Entries[i].Type,
                                           Entries[i].DataSize,
                                           Data);
        }

        if (!NT_SUCCESS(Status))
        {
            DPRINT1("Property %lu of %wZ failed 0x%08lx\n", i, InstancePath, Status);
            return Status;
        }
    }

    return STATUS_SUCCESS;
}

static
VOID
PiSwFreeDevice(
    _Inout_ PPIP_SW_DEVICE Device)
{
    PPIP_SW_INTERFACE Interface;

    while (!IsListEmpty(&Device->Interfaces))
    {
        Interface = CONTAINING_RECORD(RemoveHeadList(&Device->Interfaces), PIP_SW_INTERFACE, Link);
        RtlFreeUnicodeString(&Interface->SymbolicLink);
        ExFreePoolWithTag(Interface, TAG_PNP_SWDEVICE);
    }

    if (Device->InstancePath.Buffer)
        ExFreePoolWithTag(Device->InstancePath.Buffer, TAG_PNP_SWDEVICE);
    if (Device->HardwareIds)
        ExFreePoolWithTag(Device->HardwareIds, TAG_PNP_SWDEVICE);
    if (Device->CompatibleIds)
        ExFreePoolWithTag(Device->CompatibleIds, TAG_PNP_SWDEVICE);
    if (Device->Description)
        ExFreePoolWithTag(Device->Description, TAG_PNP_SWDEVICE);
    if (Device->Location)
        ExFreePoolWithTag(Device->Location, TAG_PNP_SWDEVICE);
    if (Device->ParentPdo)
        ObDereferenceObject(Device->ParentPdo);

    RtlZeroMemory(&Device->InstancePath, sizeof(Device->InstancePath));
    Device->HardwareIds = NULL;
    Device->CompatibleIds = NULL;
    Device->Description = NULL;
    Device->Location = NULL;
    Device->ParentPdo = NULL;
}

/** @brief Fills the create output with the instance path and completes it. */
static
VOID
PiSwCompleteCreate(
    _Inout_ PIRP Irp,
    _In_ PPIP_SW_DEVICE Device,
    _In_ NTSTATUS Status)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    ULONG Bytes = Device->InstancePath.Length + sizeof(UNICODE_NULL);

    Irp->IoStatus.Information = 0;
    if (NT_SUCCESS(Status))
    {
        if (Stack->Parameters.DeviceIoControl.OutputBufferLength < Bytes)
        {
            Status = STATUS_BUFFER_TOO_SMALL;
        }
        else
        {
            RtlCopyMemory(Irp->AssociatedIrp.SystemBuffer, Device->InstancePath.Buffer,
                          Device->InstancePath.Length);
            ((PWCHAR)Irp->AssociatedIrp.SystemBuffer)[Device->InstancePath.Length / sizeof(WCHAR)] =
                UNICODE_NULL;
            Irp->IoStatus.Information = Bytes;
        }
    }

    Irp->IoStatus.Status = Status;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
}

static
VOID
NTAPI
PiSwCancelCreate(
    _Inout_ PDEVICE_OBJECT DeviceObject,
    _Inout_ _IRQL_uses_cancel_ PIRP Irp)
{
    PFILE_OBJECT FileObject = IoGetCurrentIrpStackLocation(Irp)->FileObject;
    PDEVICE_OBJECT Pdo = FileObject->FsContext;

    UNREFERENCED_PARAMETER(DeviceObject);

    IoReleaseCancelSpinLock(Irp->CancelIrql);

    if (Pdo)
    {
        ExAcquireFastMutex(&PiSwLock);
        if (PiSwFromPdo(Pdo)->CreateIrp == Irp)
            PiSwFromPdo(Pdo)->CreateIrp = NULL;
        ExReleaseFastMutex(&PiSwLock);
    }

    Irp->IoStatus.Information = 0;
    Irp->IoStatus.Status = STATUS_CANCELLED;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
}

/* PNP HOOKS *****************************************************************/

/**
 * @brief Adds the present software children of a devnode to its bus relations. Gone children
 *        are left out, PnP then removes them.
 *
 * @param[in] DeviceNode The devnode that answered IRP_MN_QUERY_DEVICE_RELATIONS.
 * @param[in,out] Relations What its stack returned, replaced when children are added.
 * @param[in,out] Status The status of the request.
 */
VOID
NTAPI
PiSwAddBusRelations(
    _In_ PDEVICE_NODE DeviceNode,
    _Inout_ PDEVICE_RELATIONS *Relations,
    _Inout_ PNTSTATUS Status)
{
    PDEVICE_OBJECT Parent = DeviceNode->PhysicalDeviceObject;
    PDEVICE_RELATIONS Old = NT_SUCCESS(*Status) ? *Relations : NULL;
    PDEVICE_RELATIONS New;
    PPIP_SW_DEVICE Device;
    PLIST_ENTRY Entry;
    ULONG Present = 0, Known = 0, Count;

    if (!PiSwDriverObject)
        return;

    ExAcquireFastMutex(&PiSwLock);

    for (Entry = PiSwDevices.Flink; Entry != &PiSwDevices; Entry = Entry->Flink)
    {
        Device = CONTAINING_RECORD(Entry, PIP_SW_DEVICE, Link);
        if (Device->ParentPdo != Parent)
            continue;

        Known++;
        if (!Device->Gone)
            Present++;
    }

    /* A stack without bus relations of its own still reports the software children */
    if (Known == 0 || (Present == 0 && (Old || *Status != STATUS_NOT_SUPPORTED)))
    {
        ExReleaseFastMutex(&PiSwLock);
        return;
    }

    Count = (Old ? Old->Count : 0) + Present;
    New = ExAllocatePoolWithTag(PagedPool,
                                FIELD_OFFSET(DEVICE_RELATIONS, Objects) +
                                max(Count, 1) * sizeof(PDEVICE_OBJECT),
                                TAG_PNP_SWDEVICE);
    if (!New)
    {
        ExReleaseFastMutex(&PiSwLock);
        return;
    }

    New->Count = 0;
    if (Old)
    {
        RtlCopyMemory(New->Objects, Old->Objects, Old->Count * sizeof(PDEVICE_OBJECT));
        New->Count = Old->Count;
    }

    for (Entry = PiSwDevices.Flink; Entry != &PiSwDevices; Entry = Entry->Flink)
    {
        Device = CONTAINING_RECORD(Entry, PIP_SW_DEVICE, Link);
        if (Device->ParentPdo != Parent || Device->Gone)
            continue;

        ObReferenceObject(Device->Pdo);
        New->Objects[New->Count++] = Device->Pdo;
    }

    ExReleaseFastMutex(&PiSwLock);

    if (Old)
        ExFreePool(Old);

    *Relations = New;
    *Status = STATUS_SUCCESS;
}

/**
 * @brief Called once PnP set up the devnode of a PDO. The create request of a software device
 *        completes here, its instance key now exists.
 */
VOID
NTAPI
PiSwDeviceInitialized(
    _In_ PDEVICE_NODE DeviceNode)
{
    PDEVICE_OBJECT Pdo = DeviceNode->PhysicalDeviceObject;
    PPIP_SW_DEVICE Device;
    PIRP Irp = NULL;

    if (!PiSwDriverObject || Pdo->DriverObject != PiSwDriverObject)
        return;

    Device = PiSwFromPdo(Pdo);

    ExAcquireFastMutex(&PiSwLock);
    Device->Initialized = TRUE;
    if (Device->CreateIrp && IoSetCancelRoutine(Device->CreateIrp, NULL))
    {
        Irp = Device->CreateIrp;
        Device->CreateIrp = NULL;
    }
    ExReleaseFastMutex(&PiSwLock);

    if (Irp)
        PiSwCompleteCreate(Irp, Device, STATUS_SUCCESS);
}

/* PDO ***********************************************************************/

static
NTSTATUS
PiSwQueryId(
    _In_ PPIP_SW_DEVICE Device,
    _In_ BUS_QUERY_ID_TYPE IdType,
    _Out_ PULONG_PTR Information)
{
    PCWSTR Source;
    ULONG Bytes;
    PWSTR Copy;

    switch (IdType)
    {
        case BusQueryDeviceID:
            Source = Device->DeviceId.Buffer;
            Bytes = Device->DeviceId.Length;
            break;

        case BusQueryInstanceID:
            Source = Device->InstanceId.Buffer;
            Bytes = Device->InstanceId.Length;
            break;

        case BusQueryHardwareIDs:
            if (!Device->HardwareIds)
                return STATUS_NOT_SUPPORTED;
            Source = Device->HardwareIds;
            Bytes = Device->HardwareIdsSize;
            break;

        case BusQueryCompatibleIDs:
            if (!Device->CompatibleIds)
                return STATUS_NOT_SUPPORTED;
            Source = Device->CompatibleIds;
            Bytes = Device->CompatibleIdsSize;
            break;

        default:
            return STATUS_NOT_SUPPORTED;
    }

    /* Ids are NUL terminated, lists carry their own terminators */
    Copy = ExAllocatePoolZero(PagedPool, Bytes + sizeof(UNICODE_NULL), TAG_PNP_SWDEVICE);
    if (!Copy)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlCopyMemory(Copy, Source, Bytes);
    *Information = (ULONG_PTR)Copy;
    return STATUS_SUCCESS;
}

static
NTSTATUS
PiSwQueryText(
    _In_ PPIP_SW_DEVICE Device,
    _In_ DEVICE_TEXT_TYPE TextType,
    _Out_ PULONG_PTR Information)
{
    PCWSTR Source;
    SIZE_T Bytes;
    PWSTR Copy;

    Source = (TextType == DeviceTextDescription) ? Device->Description :
             (TextType == DeviceTextLocationInformation) ? Device->Location : NULL;
    if (!Source)
        return STATUS_NOT_SUPPORTED;

    Bytes = (wcslen(Source) + 1) * sizeof(WCHAR);
    Copy = ExAllocatePoolWithTag(PagedPool, Bytes, TAG_PNP_SWDEVICE);
    if (!Copy)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlCopyMemory(Copy, Source, Bytes);
    *Information = (ULONG_PTR)Copy;
    return STATUS_SUCCESS;
}

static
VOID
PiSwQueryCapabilities(
    _In_ PPIP_SW_DEVICE Device,
    _Inout_ PDEVICE_CAPABILITIES Capabilities)
{
    Capabilities->UniqueID = TRUE;
    Capabilities->SurpriseRemovalOK = TRUE;
    Capabilities->Removable = !!(Device->Capabilities & SWDeviceCapabilitiesRemovable);
    Capabilities->SilentInstall = !!(Device->Capabilities & SWDeviceCapabilitiesSilentInstall);
    Capabilities->NoDisplayInUI = !!(Device->Capabilities & SWDeviceCapabilitiesNoDisplayInUI);

    /* Without a driver requirement the device runs raw, opens go to the PDO */
    Capabilities->RawDeviceOK = !(Device->Capabilities & SWDeviceCapabilitiesDriverRequired);
}

/** @brief Turns on the interfaces asked for while the device could not take them. */
static
VOID
PiSwApplyInterfaceStates(
    _Inout_ PPIP_SW_DEVICE Device,
    _In_ BOOLEAN Starting)
{
    PPIP_SW_INTERFACE Interface;
    PLIST_ENTRY Entry;
    BOOLEAN Enable;

    for (Entry = Device->Interfaces.Flink; Entry != &Device->Interfaces; Entry = Entry->Flink)
    {
        Interface = CONTAINING_RECORD(Entry, PIP_SW_INTERFACE, Link);
        Enable = Starting && Interface->WantEnabled;
        if (Enable == Interface->Enabled)
            continue;

        if (NT_SUCCESS(IoSetDeviceInterfaceState(&Interface->SymbolicLink, Enable)))
            Interface->Enabled = Enable;
    }
}

static
NTSTATUS
PiSwPdoPnp(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    PPIP_SW_DEVICE Device = PiSwFromPdo(DeviceObject);
    PDEVICE_RELATIONS Relations;
    NTSTATUS Status = Irp->IoStatus.Status;
    BOOLEAN Delete;

    switch (Stack->MinorFunction)
    {
        case IRP_MN_START_DEVICE:
            Device->Started = TRUE;
            ExAcquireFastMutex(&PiSwLock);
            PiSwApplyInterfaceStates(Device, TRUE);
            ExReleaseFastMutex(&PiSwLock);
            Status = STATUS_SUCCESS;
            break;

        case IRP_MN_QUERY_STOP_DEVICE:
        case IRP_MN_CANCEL_STOP_DEVICE:
        case IRP_MN_STOP_DEVICE:
        case IRP_MN_QUERY_REMOVE_DEVICE:
        case IRP_MN_CANCEL_REMOVE_DEVICE:
            Status = STATUS_SUCCESS;
            break;

        case IRP_MN_SURPRISE_REMOVAL:
            Device->Started = FALSE;
            ExAcquireFastMutex(&PiSwLock);
            PiSwApplyInterfaceStates(Device, FALSE);
            ExReleaseFastMutex(&PiSwLock);
            Status = STATUS_SUCCESS;
            break;

        case IRP_MN_REMOVE_DEVICE:
            Device->Started = FALSE;
            ExAcquireFastMutex(&PiSwLock);
            PiSwApplyInterfaceStates(Device, FALSE);
            Delete = Device->Gone;
            if (Delete)
                RemoveEntryList(&Device->Link);
            ExReleaseFastMutex(&PiSwLock);

            Irp->IoStatus.Status = STATUS_SUCCESS;
            IoCompleteRequest(Irp, IO_NO_INCREMENT);

            /* A device still wanted stays, PnP reports it again with its parent */
            if (Delete)
            {
                PiSwFreeDevice(Device);
                IoDeleteDevice(DeviceObject);
            }
            return STATUS_SUCCESS;

        case IRP_MN_QUERY_ID:
            Status = PiSwQueryId(Device, Stack->Parameters.QueryId.IdType, &Irp->IoStatus.Information);
            if (Status == STATUS_NOT_SUPPORTED)
                Status = Irp->IoStatus.Status;
            break;

        case IRP_MN_QUERY_DEVICE_TEXT:
            Status = PiSwQueryText(Device,
                                   Stack->Parameters.QueryDeviceText.DeviceTextType,
                                   &Irp->IoStatus.Information);
            if (Status == STATUS_NOT_SUPPORTED)
                Status = Irp->IoStatus.Status;
            break;

        case IRP_MN_QUERY_CAPABILITIES:
            PiSwQueryCapabilities(Device, Stack->Parameters.DeviceCapabilities.Capabilities);
            Status = STATUS_SUCCESS;
            break;

        case IRP_MN_QUERY_DEVICE_RELATIONS:
            if (Stack->Parameters.QueryDeviceRelations.Type != TargetDeviceRelation)
                break;

            Relations = ExAllocatePoolWithTag(PagedPool, sizeof(*Relations), TAG_PNP_SWDEVICE);
            if (!Relations)
            {
                Status = STATUS_INSUFFICIENT_RESOURCES;
                break;
            }
            ObReferenceObject(DeviceObject);
            Relations->Count = 1;
            Relations->Objects[0] = DeviceObject;
            Irp->IoStatus.Information = (ULONG_PTR)Relations;
            Status = STATUS_SUCCESS;
            break;

        case IRP_MN_QUERY_PNP_DEVICE_STATE:
            if (Device->Capabilities & SWDeviceCapabilitiesNoDisplayInUI)
            {
                Irp->IoStatus.Information |= PNP_DEVICE_DONT_DISPLAY_IN_UI;
                Status = STATUS_SUCCESS;
            }
            break;

        default:
            break;
    }

    Irp->IoStatus.Status = Status;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

/* API DEVICE ****************************************************************/

/** @brief SYSTEM, administrators and the service accounts may create software devices. */
static
BOOLEAN
PiSwIsCallerAllowed(
    _In_ PIRP Irp)
{
    PSID Allowed[] = { SeLocalSystemSid, SeAliasAdminsSid, SeLocalServiceSid, SeNetworkServiceSid };
    BOOLEAN Member;
    ULONG i;

    if (Irp->RequestorMode == KernelMode)
        return TRUE;

    for (i = 0; i < RTL_NUMBER_OF(Allowed); i++)
    {
        if (NT_SUCCESS(RtlCheckTokenMembership(NULL, Allowed[i], &Member)) && Member)
            return TRUE;
    }

    return FALSE;
}

static
NTSTATUS
PiSwCaptureIds(
    _Inout_ PPIP_SW_DEVICE Device,
    _In_reads_bytes_(Size) PUCHAR Request,
    _In_ ULONG Size,
    _In_ PSWDEV_CREATE_REQUEST Create,
    _Out_ PCWSTR *Parent)
{
    PCWSTR Enumerator, InstanceId, Ids, Text;
    SIZE_T EnumChars, InstanceChars;
    ULONG Bytes;
    PWSTR Path;
    NTSTATUS Status;

    Status = PiSwGetString(Request, Size, Create->EnumeratorOffset, FALSE, &Enumerator, NULL);
    if (NT_SUCCESS(Status))
        Status = PiSwGetString(Request, Size, Create->ParentOffset, FALSE, Parent, NULL);
    if (NT_SUCCESS(Status))
        Status = PiSwGetString(Request, Size, Create->InstanceIdOffset, FALSE, &InstanceId, NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    if (!Enumerator || !*Parent || !InstanceId ||
        !PiSwIsValidId(Enumerator) || !PiSwIsValidId(InstanceId))
    {
        return STATUS_INVALID_PARAMETER;
    }

    /* SWD\<enumerator>\<instance id> */
    EnumChars = wcslen(Enumerator);
    InstanceChars = wcslen(InstanceId);
    Bytes = (ULONG)((RTL_NUMBER_OF(PIP_SW_ENUMERATOR) + EnumChars + 1 + InstanceChars + 1) * sizeof(WCHAR));
    Path = ExAllocatePoolZero(PagedPool, Bytes, TAG_PNP_SWDEVICE);
    if (!Path)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlStringCbPrintfW(Path, Bytes, L"%s\\%s\\%s", PIP_SW_ENUMERATOR, Enumerator, InstanceId);
    Device->InstancePath.Buffer = Path;
    Device->InstancePath.Length = (USHORT)(Bytes - sizeof(WCHAR));
    Device->InstancePath.MaximumLength = (USHORT)Bytes;

    Device->DeviceId.Buffer = Path;
    Device->DeviceId.Length = (USHORT)((RTL_NUMBER_OF(PIP_SW_ENUMERATOR) - 1 + 1 + EnumChars) * sizeof(WCHAR));
    Device->DeviceId.MaximumLength = Device->DeviceId.Length;

    Device->InstanceId.Buffer = Path + RTL_NUMBER_OF(PIP_SW_ENUMERATOR) + EnumChars + 1;
    Device->InstanceId.Length = (USHORT)(InstanceChars * sizeof(WCHAR));
    Device->InstanceId.MaximumLength = Device->InstanceId.Length;

    Status = PiSwGetString(Request, Size, Create->HardwareIdsOffset, TRUE, &Ids, &Bytes);
    if (NT_SUCCESS(Status) && Ids)
    {
        Device->HardwareIds = PiSwDuplicate(Ids, Bytes);
        Device->HardwareIdsSize = Bytes;
        if (!Device->HardwareIds)
            Status = STATUS_INSUFFICIENT_RESOURCES;
    }
    if (!NT_SUCCESS(Status))
        return Status;

    Status = PiSwGetString(Request, Size, Create->CompatibleIdsOffset, TRUE, &Ids, &Bytes);
    if (NT_SUCCESS(Status) && Ids)
    {
        Device->CompatibleIds = PiSwDuplicate(Ids, Bytes);
        Device->CompatibleIdsSize = Bytes;
        if (!Device->CompatibleIds)
            Status = STATUS_INSUFFICIENT_RESOURCES;
    }
    if (!NT_SUCCESS(Status))
        return Status;

    Status = PiSwGetString(Request, Size, Create->DescriptionOffset, FALSE, &Text, &Bytes);
    if (NT_SUCCESS(Status) && Text)
    {
        Device->Description = PiSwDuplicate(Text, Bytes);
        if (!Device->Description)
            Status = STATUS_INSUFFICIENT_RESOURCES;
    }
    if (!NT_SUCCESS(Status))
        return Status;

    Status = PiSwGetString(Request, Size, Create->LocationOffset, FALSE, &Text, &Bytes);
    if (NT_SUCCESS(Status) && Text)
    {
        Device->Location = PiSwDuplicate(Text, Bytes);
        if (!Device->Location)
            Status = STATUS_INSUFFICIENT_RESOURCES;
    }

    return Status;
}

/** @brief Is an instance path taken by a devnode or another software device. */
static
BOOLEAN
PiSwIsInstanceTaken(
    _In_ PUNICODE_STRING InstancePath)
{
    PDEVICE_OBJECT Existing;
    PPIP_SW_DEVICE Device;
    PLIST_ENTRY Entry;

    for (Entry = PiSwDevices.Flink; Entry != &PiSwDevices; Entry = Entry->Flink)
    {
        Device = CONTAINING_RECORD(Entry, PIP_SW_DEVICE, Link);
        if (RtlEqualUnicodeString(&Device->InstancePath, InstancePath, TRUE))
            return TRUE;
    }

    Existing = IopGetDeviceObjectFromDeviceInstance(InstancePath);
    if (Existing)
    {
        ObDereferenceObject(Existing);
        return TRUE;
    }

    return FALSE;
}

static
NTSTATUS
PiSwCreate(
    _In_ PFILE_OBJECT FileObject,
    _Inout_ PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    ULONG Size = Stack->Parameters.DeviceIoControl.InputBufferLength;
    PUCHAR Request = Irp->AssociatedIrp.SystemBuffer;
    PSWDEV_CREATE_REQUEST Create = (PSWDEV_CREATE_REQUEST)Request;
    UNICODE_STRING ParentName;
    PDEVICE_OBJECT Pdo = NULL;
    PPIP_SW_DEVICE Device;
    PCWSTR Parent = NULL;
    HANDLE InstanceKey;
    NTSTATUS Status;

    if (FileObject->FsContext)
        return STATUS_DEVICE_ALREADY_ATTACHED;

    if (!Request || Size < sizeof(*Create) || Size > SWDEV_MAX_REQUEST_BYTES || Create->Size != Size)
        return STATUS_INVALID_PARAMETER;

    if (Stack->Parameters.DeviceIoControl.OutputBufferLength < SWDEV_MAX_INSTANCE_PATH * sizeof(WCHAR))
        return STATUS_BUFFER_TOO_SMALL;

    if (Create->CapabilityFlags & ~(SWDeviceCapabilitiesRemovable | SWDeviceCapabilitiesSilentInstall |
                                    SWDeviceCapabilitiesNoDisplayInUI | SWDeviceCapabilitiesDriverRequired))
    {
        return STATUS_INVALID_PARAMETER;
    }

    Status = IoCreateDevice(PiSwDriverObject,
                            sizeof(*Device),
                            NULL,
                            FILE_DEVICE_UNKNOWN,
                            FILE_AUTOGENERATED_DEVICE_NAME | FILE_DEVICE_SECURE_OPEN,
                            FALSE,
                            &Pdo);
    if (!NT_SUCCESS(Status))
        return Status;

    Device = Pdo->DeviceExtension;
    RtlZeroMemory(Device, sizeof(*Device));
    InitializeListHead(&Device->Interfaces);
    Device->Pdo = Pdo;
    Device->Capabilities = Create->CapabilityFlags;
    Device->Lifetime = SWDeviceLifetimeHandle;

    Status = PiSwCaptureIds(Device, Request, Size, Create, &Parent);
    if (!NT_SUCCESS(Status))
        goto Fail;

    RtlInitUnicodeString(&ParentName, Parent);
    Device->ParentPdo = IopGetDeviceObjectFromDeviceInstance(&ParentName);
    if (!Device->ParentPdo || !IopGetDeviceNode(Device->ParentPdo))
    {
        Status = STATUS_NO_SUCH_DEVICE;
        goto Fail;
    }

    ExAcquireFastMutex(&PiSwLock);
    if (PiSwIsInstanceTaken(&Device->InstancePath))
    {
        ExReleaseFastMutex(&PiSwLock);
        Status = STATUS_OBJECT_NAME_COLLISION;
        goto Fail;
    }
    InsertTailList(&PiSwDevices, &Device->Link);
    ExReleaseFastMutex(&PiSwLock);

    /* The instance key and its properties exist before PnP first sees the device */
    Status = IopCreateDeviceKeyPath(&Device->InstancePath, REG_OPTION_NON_VOLATILE, &InstanceKey);
    if (NT_SUCCESS(Status))
    {
        ZwClose(InstanceKey);
        Status = PiSwApplyProperties(Request,
                                     Size,
                                     Create->PropertyCount,
                                     Create->PropertiesOffset,
                                     &Device->InstancePath,
                                     NULL);
    }

    if (NT_SUCCESS(Status) && Create->HasContainerId)
    {
        PiSetInstanceProperty(&Device->InstancePath,
                              &DEVPKEY_Device_ContainerId,
                              NULL,
                              DEVPROP_TYPE_GUID,
                              sizeof(GUID),
                              &Create->ContainerId);
    }

    if (!NT_SUCCESS(Status))
    {
        ExAcquireFastMutex(&PiSwLock);
        RemoveEntryList(&Device->Link);
        ExReleaseFastMutex(&PiSwLock);
        goto Fail;
    }

    ObReferenceObject(Pdo);
    FileObject->FsContext = Pdo;
    Pdo->Flags &= ~DO_DEVICE_INITIALIZING;

    /* The request waits until the devnode exists */
    ExAcquireFastMutex(&PiSwLock);
    Device->CreateIrp = Irp;
    IoMarkIrpPending(Irp);
    IoSetCancelRoutine(Irp, PiSwCancelCreate);
    if (Irp->Cancel && IoSetCancelRoutine(Irp, NULL))
    {
        Device->CreateIrp = NULL;
        ExReleaseFastMutex(&PiSwLock);
        Irp->IoStatus.Status = STATUS_CANCELLED;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return STATUS_PENDING;
    }
    ExReleaseFastMutex(&PiSwLock);

    DPRINT1("Software device %wZ created under %wZ\n", &Device->InstancePath, &ParentName);
    IoInvalidateDeviceRelations(Device->ParentPdo, BusRelations);
    return STATUS_PENDING;

Fail:
    DPRINT1("Software device create failed 0x%08lx\n", Status);
    PiSwFreeDevice(Device);
    IoDeleteDevice(Pdo);
    return Status;
}

/** @brief Takes a software device away, PnP removes its devnode on the next enumeration. */
static
VOID
PiSwRemove(
    _In_ PDEVICE_OBJECT Pdo)
{
    PPIP_SW_DEVICE Device = PiSwFromPdo(Pdo);
    PDEVICE_OBJECT Parent;
    PIRP Irp = NULL;

    ExAcquireFastMutex(&PiSwLock);
    if (Device->Gone)
    {
        ExReleaseFastMutex(&PiSwLock);
        return;
    }

    Device->Gone = TRUE;
    if (Device->CreateIrp && IoSetCancelRoutine(Device->CreateIrp, NULL))
    {
        Irp = Device->CreateIrp;
        Device->CreateIrp = NULL;
    }

    Parent = Device->ParentPdo;
    ObReferenceObject(Parent);
    ExReleaseFastMutex(&PiSwLock);

    if (Irp)
        PiSwCompleteCreate(Irp, Device, STATUS_CANCELLED);

    IoInvalidateDeviceRelations(Parent, BusRelations);
    ObDereferenceObject(Parent);
}

static
NTSTATUS
PiSwInterfaceRequest(
    _In_ PPIP_SW_DEVICE Device,
    _In_ ULONG IoControlCode,
    _Inout_ PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    ULONG Size = Stack->Parameters.DeviceIoControl.InputBufferLength;
    ULONG OutputSize = Stack->Parameters.DeviceIoControl.OutputBufferLength;
    PUCHAR Request = Irp->AssociatedIrp.SystemBuffer;
    PSWDEV_INTERFACE_REQUEST Interface = (PSWDEV_INTERFACE_REQUEST)Request;
    UNICODE_STRING Link = { 0 }, Reference;
    PPIP_SW_INTERFACE Entry = NULL;
    PCWSTR Text;
    PLIST_ENTRY ListEntry;
    NTSTATUS Status;

    if (!Request || Size < sizeof(*Interface) || Interface->Size != Size)
        return STATUS_INVALID_PARAMETER;

    if (IoControlCode == IOCTL_SWDEV_INTERFACE_REGISTER)
    {
        Status = PiSwGetString(Request, Size, Interface->ReferenceOffset, FALSE, &Text, NULL);
        if (!NT_SUCCESS(Status))
            return Status;
        if (Text)
            RtlInitUnicodeString(&Reference, Text);

        Status = IoRegisterDeviceInterface(Device->Pdo,
                                           &Interface->InterfaceClass,
                                           Text ? &Reference : NULL,
                                           &Link);
        if (!NT_SUCCESS(Status))
            return Status;

        if (OutputSize < Link.Length + sizeof(UNICODE_NULL))
        {
            RtlFreeUnicodeString(&Link);
            return STATUS_BUFFER_TOO_SMALL;
        }

        Status = PiSwApplyProperties(Request, Size, Interface->PropertyCount,
                                     Interface->PropertiesOffset, NULL, &Link);
        if (!NT_SUCCESS(Status))
        {
            RtlFreeUnicodeString(&Link);
            return Status;
        }

        ExAcquireFastMutex(&PiSwLock);
        for (ListEntry = Device->Interfaces.Flink; ListEntry != &Device->Interfaces; ListEntry = ListEntry->Flink)
        {
            Entry = CONTAINING_RECORD(ListEntry, PIP_SW_INTERFACE, Link);
            if (RtlEqualUnicodeString(&Entry->SymbolicLink, &Link, TRUE))
                break;
            Entry = NULL;
        }

        if (!Entry)
        {
            Entry = ExAllocatePoolZero(PagedPool, sizeof(*Entry), TAG_PNP_SWDEVICE);
            if (!Entry)
            {
                ExReleaseFastMutex(&PiSwLock);
                RtlFreeUnicodeString(&Link);
                return STATUS_INSUFFICIENT_RESOURCES;
            }
            Entry->SymbolicLink = Link;
            Link.Buffer = NULL;
            InsertTailList(&Device->Interfaces, &Entry->Link);
        }

        Entry->WantEnabled = (Interface->Enabled != 0);
        if (Entry->WantEnabled != Entry->Enabled &&
            NT_SUCCESS(IoSetDeviceInterfaceState(&Entry->SymbolicLink, Entry->WantEnabled)))
        {
            Entry->Enabled = Entry->WantEnabled;
        }

        RtlCopyMemory(Irp->AssociatedIrp.SystemBuffer, Entry->SymbolicLink.Buffer,
                      Entry->SymbolicLink.Length);
        ((PWCHAR)Irp->AssociatedIrp.SystemBuffer)[Entry->SymbolicLink.Length / sizeof(WCHAR)] =
            UNICODE_NULL;
        Irp->IoStatus.Information = Entry->SymbolicLink.Length + sizeof(UNICODE_NULL);
        ExReleaseFastMutex(&PiSwLock);

        if (Link.Buffer)
            RtlFreeUnicodeString(&Link);
        return STATUS_SUCCESS;
    }

    Status = PiSwGetString(Request, Size, Interface->LinkOffset, FALSE, &Text, NULL);
    if (!NT_SUCCESS(Status) || !Text)
        return STATUS_INVALID_PARAMETER;
    RtlInitUnicodeString(&Link, Text);

    /* Only interfaces of the caller's device */
    ExAcquireFastMutex(&PiSwLock);
    for (ListEntry = Device->Interfaces.Flink; ListEntry != &Device->Interfaces; ListEntry = ListEntry->Flink)
    {
        Entry = CONTAINING_RECORD(ListEntry, PIP_SW_INTERFACE, Link);
        if (RtlEqualUnicodeString(&Entry->SymbolicLink, &Link, TRUE))
            break;
        Entry = NULL;
    }

    if (!Entry)
    {
        ExReleaseFastMutex(&PiSwLock);
        return STATUS_OBJECT_NAME_NOT_FOUND;
    }

    if (IoControlCode == IOCTL_SWDEV_INTERFACE_SET_STATE)
    {
        Entry->WantEnabled = (Interface->Enabled != 0);
        Status = STATUS_SUCCESS;
        if (Entry->WantEnabled != Entry->Enabled)
        {
            Status = IoSetDeviceInterfaceState(&Entry->SymbolicLink, Entry->WantEnabled);
            if (NT_SUCCESS(Status))
                Entry->Enabled = Entry->WantEnabled;
        }
        ExReleaseFastMutex(&PiSwLock);
        return Status;
    }

    ExReleaseFastMutex(&PiSwLock);
    return PiSwApplyProperties(Request, Size, Interface->PropertyCount,
                               Interface->PropertiesOffset, NULL, &Link);
}

static
NTSTATUS
PiSwApiDeviceControl(
    _In_ PIO_STACK_LOCATION Stack,
    _Inout_ PIRP Irp)
{
    ULONG IoControlCode = Stack->Parameters.DeviceIoControl.IoControlCode;
    PDEVICE_OBJECT Pdo = Stack->FileObject->FsContext;
    PSWDEV_PROPERTY_REQUEST Properties;
    PPIP_SW_DEVICE Device;
    PULONG Value = Irp->AssociatedIrp.SystemBuffer;

    if (IoControlCode == IOCTL_SWDEV_CREATE)
        return PiSwCreate(Stack->FileObject, Irp);

    if (!Pdo)
        return STATUS_INVALID_DEVICE_STATE;

    Device = PiSwFromPdo(Pdo);
    if (Device->Gone)
        return STATUS_NO_SUCH_DEVICE;

    switch (IoControlCode)
    {
        case IOCTL_SWDEV_SET_LIFETIME:
            if (!Value || Stack->Parameters.DeviceIoControl.InputBufferLength < sizeof(ULONG))
                return STATUS_INVALID_PARAMETER;
            if (*Value != SWDeviceLifetimeHandle && *Value != SWDeviceLifetimeParentPresent)
                return STATUS_INVALID_PARAMETER;
            Device->Lifetime = *Value;
            return STATUS_SUCCESS;

        case IOCTL_SWDEV_GET_LIFETIME:
            if (!Value || Stack->Parameters.DeviceIoControl.OutputBufferLength < sizeof(ULONG))
                return STATUS_BUFFER_TOO_SMALL;
            *Value = Device->Lifetime;
            Irp->IoStatus.Information = sizeof(ULONG);
            return STATUS_SUCCESS;

        case IOCTL_SWDEV_PROPERTY_SET:
            Properties = Irp->AssociatedIrp.SystemBuffer;
            if (!Properties ||
                Stack->Parameters.DeviceIoControl.InputBufferLength < sizeof(*Properties) ||
                Properties->Size != Stack->Parameters.DeviceIoControl.InputBufferLength)
            {
                return STATUS_INVALID_PARAMETER;
            }
            return PiSwApplyProperties((PUCHAR)Properties,
                                       Properties->Size,
                                       Properties->PropertyCount,
                                       Properties->PropertiesOffset,
                                       &Device->InstancePath,
                                       NULL);

        case IOCTL_SWDEV_INTERFACE_REGISTER:
        case IOCTL_SWDEV_INTERFACE_SET_STATE:
        case IOCTL_SWDEV_INTERFACE_PROPERTY_SET:
            if (!Device->Initialized)
                return STATUS_INVALID_DEVICE_STATE;
            return PiSwInterfaceRequest(Device, IoControlCode, Irp);

        default:
            return STATUS_INVALID_DEVICE_REQUEST;
    }
}

static
NTSTATUS
NTAPI
PiSwDispatch(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    UNICODE_STRING SwDeviceName = RTL_CONSTANT_STRING(L"\\SwDevice");
    PDEVICE_OBJECT Pdo;
    NTSTATUS Status = STATUS_SUCCESS;

    PAGED_CODE();

    Irp->IoStatus.Information = 0;

    if (DeviceObject != PiSwApiDevice)
    {
        /* Opens of a raw software device end at its PDO */
        switch (Stack->MajorFunction)
        {
            case IRP_MJ_PNP:
                return PiSwPdoPnp(DeviceObject, Irp);

            case IRP_MJ_POWER:
                PoStartNextPowerIrp(Irp);
                Status = Irp->IoStatus.Status;
                if (Stack->MinorFunction == IRP_MN_SET_POWER || Stack->MinorFunction == IRP_MN_QUERY_POWER)
                    Status = STATUS_SUCCESS;
                Irp->IoStatus.Status = Status;
                IoCompleteRequest(Irp, IO_NO_INCREMENT);
                return Status;

            case IRP_MJ_SYSTEM_CONTROL:
                Status = Irp->IoStatus.Status;
                break;

            case IRP_MJ_CREATE:
            case IRP_MJ_CLEANUP:
            case IRP_MJ_CLOSE:
                break;

            default:
                Status = STATUS_INVALID_DEVICE_REQUEST;
                break;
        }

        Irp->IoStatus.Status = Status;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return Status;
    }

    switch (Stack->MajorFunction)
    {
        case IRP_MJ_CREATE:
            if (!RtlEqualUnicodeString(&Stack->FileObject->FileName, &SwDeviceName, TRUE))
                Status = STATUS_OBJECT_NAME_NOT_FOUND;
            else if (!PiSwIsCallerAllowed(Irp))
                Status = STATUS_ACCESS_DENIED;
            else
                Stack->FileObject->FsContext = NULL;
            break;

        case IRP_MJ_CLEANUP:
            /* The owner went away, a device living as long as its handle goes too */
            Pdo = Stack->FileObject->FsContext;
            if (Pdo && PiSwFromPdo(Pdo)->Lifetime == SWDeviceLifetimeHandle)
                PiSwRemove(Pdo);
            break;

        case IRP_MJ_CLOSE:
            Pdo = Stack->FileObject->FsContext;
            if (Pdo)
            {
                Stack->FileObject->FsContext = NULL;
                ObDereferenceObject(Pdo);
            }
            break;

        case IRP_MJ_DEVICE_CONTROL:
            Status = PiSwApiDeviceControl(Stack, Irp);
            if (Status == STATUS_PENDING)
                return Status;
            break;

        default:
            Status = STATUS_INVALID_DEVICE_REQUEST;
            break;
    }

    Irp->IoStatus.Status = Status;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

static
NTSTATUS
NTAPI
PiSwDriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath)
{
    ULONG i;

    UNREFERENCED_PARAMETER(RegistryPath);

    for (i = 0; i <= IRP_MJ_MAXIMUM_FUNCTION; i++)
        DriverObject->MajorFunction[i] = PiSwDispatch;

    PiSwDriverObject = DriverObject;
    return STATUS_SUCCESS;
}

/**
 * @brief Creates the driver of software device PDOs and \Device\DeviceApi, cfgmgr32 opens
 *        \Device\DeviceApi\SwDevice to create devices.
 */
CODE_SEG("INIT")
NTSTATUS
NTAPI
PiSwInitialize(VOID)
{
    UNICODE_STRING DriverName = RTL_CONSTANT_STRING(L"\\Driver\\SoftwareDevice");
    UNICODE_STRING DeviceName = RTL_CONSTANT_STRING(L"\\Device\\DeviceApi");
    NTSTATUS Status;

    ExInitializeFastMutex(&PiSwLock);
    InitializeListHead(&PiSwDevices);

    Status = IoCreateDriver(&DriverName, PiSwDriverEntry);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Software device driver failed 0x%08lx\n", Status);
        return Status;
    }

    Status = IoCreateDevice(PiSwDriverObject,
                            0,
                            &DeviceName,
                            FILE_DEVICE_UNKNOWN,
                            FILE_DEVICE_SECURE_OPEN,
                            FALSE,
                            &PiSwApiDevice);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("\\Device\\DeviceApi failed 0x%08lx\n", Status);
        return Status;
    }

    PiSwApiDevice->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}
