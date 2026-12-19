/*
 * PROJECT: ReactOS
 * PURPOSE: File backed virtual Storport adapter
 */

#include "vdisk.h"

static const GUID VdiskInterface = ROSVDISK_INTERFACE;

static VOID
VdiskClose(
    _Inout_ PVDISK_SLOT Slot)
{
    if (!Slot->File)
        return;
    ZwClose(Slot->File);
    Slot->File = NULL;
    if (Slot->Map)
        ExFreePoolWithTag(Slot->Map, VDISK_TAG);
    Slot->Map = NULL;
    Slot->Count = 0;
}

static NTSTATUS
VdiskCheckVolume(
    _In_ PFILE_OBJECT Object)
{
    STORAGE_PROPERTY_QUERY Query = {StorageDeviceProperty, PropertyStandardQuery};
    union
    {
        STORAGE_DEVICE_DESCRIPTOR Descriptor;
        UCHAR Buffer[256];
    } Result;
    IO_STATUS_BLOCK IoStatus;
    PDEVICE_OBJECT Device;
    KEVENT Event;
    PIRP Irp;
    NTSTATUS Status;

    /* The worker cannot service a request for its own backing volume. */
    if (!Object->Vpb || !Object->Vpb->RealDevice)
        return STATUS_INVALID_DEVICE_REQUEST;
    Device = IoGetAttachedDeviceReference(Object->Vpb->RealDevice);
    KeInitializeEvent(&Event, NotificationEvent, FALSE);
    Irp = IoBuildDeviceIoControlRequest(IOCTL_STORAGE_QUERY_PROPERTY,
                                        Device,
                                        &Query,
                                        sizeof(Query),
                                        &Result,
                                        sizeof(Result),
                                        FALSE,
                                        &Event,
                                        &IoStatus);
    if (!Irp)
    {
        ObDereferenceObject(Device);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Status = IoCallDriver(Device, Irp);
    if (Status == STATUS_PENDING)
    {
        KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
        Status = IoStatus.Status;
    }
    ObDereferenceObject(Device);

    if (NT_SUCCESS(Status) && IoStatus.Information >= sizeof(Result.Descriptor) &&
        Result.Descriptor.BusType == BusTypeFileBackedVirtual)
        return STATUS_INVALID_DEVICE_REQUEST;
    return STATUS_SUCCESS;
}

static NTSTATUS
VdiskOpenFile(
    _In_ PROSVDISK_REQUEST Request,
    _In_ KPROCESSOR_MODE Mode,
    _Out_ PHANDLE File)
{
    PFILE_OBJECT Object;
    ACCESS_MASK Access = FILE_READ_DATA | FILE_READ_ATTRIBUTES | SYNCHRONIZE;
    NTSTATUS Status;

    if (!(Request->Disk.Flags & ROSVDISK_READ_ONLY))
        Access |= FILE_WRITE_DATA;

    Status = ObReferenceObjectByHandle(
        (HANDLE)(ULONG_PTR)Request->File, Access, *IoFileObjectType, Mode, (PVOID*)&Object, NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    if (!Object->FsContext || !Object->FileName.Length || !(Object->Flags & FO_SYNCHRONOUS_IO) ||
        (Object->Flags & (FO_DIRECT_DEVICE_OPEN | FO_VOLUME_OPEN | FO_NO_INTERMEDIATE_BUFFERING)) ||
        !Object->DeviceObject ||
        (Object->DeviceObject->DeviceType != FILE_DEVICE_DISK &&
         Object->DeviceObject->DeviceType != FILE_DEVICE_CD_ROM &&
         Object->DeviceObject->DeviceType != FILE_DEVICE_DISK_FILE_SYSTEM &&
         Object->DeviceObject->DeviceType != FILE_DEVICE_CD_ROM_FILE_SYSTEM))
    {
        Status = STATUS_INVALID_DEVICE_REQUEST;
    }
    else
    {
        Status = VdiskCheckVolume(Object);
        if (NT_SUCCESS(Status))
            Status = ObOpenObjectByPointer(
                Object, OBJ_KERNEL_HANDLE, NULL, Access, *IoFileObjectType, KernelMode, File);
    }
    ObDereferenceObject(Object);
    return Status;
}

static NTSTATUS
VdiskValidateMap(
    _In_ PROSVDISK_REQUEST Request,
    _In_ ULONGLONG FileSize)
{
    ULONG Index;
    ULONG Sector = Request->Disk.SectorSize;
    ULONGLONG Capacity = Request->Disk.Capacity;
    ULONGLONG End = 0;

    if ((Sector != 512 && Sector != 4096) || Capacity < Sector || Capacity > MAXLONGLONG ||
        Capacity % Sector || Request->Disk.Flags & ~ROSVDISK_READ_ONLY)
        return STATUS_INVALID_PARAMETER;

    for (Index = 0; Index < Request->Count; Index++)
    {
        PROSVDISK_EXTENT Run = &Request->Extents[Index];

        if (!Run->Length || Run->Start % Sector || Run->Length % Sector ||
            Run->FileOffset % Sector || Run->Start < End || Run->Start > Capacity ||
            Run->Length > Capacity - Run->Start || Run->FileOffset > FileSize ||
            Run->Length > FileSize - Run->FileOffset)
            return STATUS_INVALID_PARAMETER;
        End = Run->Start + Run->Length;
    }

    /* A writable disk must be a flat file, with an optional fixed VHD footer. */
    if (!(Request->Disk.Flags & ROSVDISK_READ_ONLY) &&
        (Request->Count != 1 || Request->Extents[0].Start || Request->Extents[0].FileOffset ||
         End != Capacity || (FileSize != Capacity && FileSize != Capacity + 512)))
        return STATUS_INVALID_PARAMETER;
    return STATUS_SUCCESS;
}

static NTSTATUS
VdiskAttach(
    _Inout_ PVDISK_ADAPTER Adapter,
    _In_ PROSVDISK_REQUEST Request,
    _In_ KPROCESSOR_MODE Mode,
    _Out_ PROSVDISK_INFO Output)
{
    PVDISK_SLOT Slot;
    ULONG Target;
    HANDLE File;
    IO_STATUS_BLOCK IoStatus;
    FILE_STANDARD_INFORMATION Standard;
    NTSTATUS Status;
    PROSVDISK_EXTENT Map = NULL;
    SIZE_T Bytes = Request->Count * sizeof(*Map);

    Status = VdiskOpenFile(Request, Mode, &File);
    if (!NT_SUCCESS(Status))
        return Status;
    Status = ZwQueryInformationFile(
        File, &IoStatus, &Standard, sizeof(Standard), FileStandardInformation);
    if (NT_SUCCESS(Status))
    {
        if (Standard.Directory || Standard.EndOfFile.QuadPart <= 0)
            Status = STATUS_INVALID_PARAMETER;
        else
            Status = VdiskValidateMap(Request, Standard.EndOfFile.QuadPart);
    }
    if (!NT_SUCCESS(Status))
    {
        ZwClose(File);
        return Status;
    }

    if (Bytes)
    {
        Map = ExAllocatePoolWithTag(PagedPool, Bytes, VDISK_TAG);
        if (!Map)
        {
            ZwClose(File);
            return STATUS_INSUFFICIENT_RESOURCES;
        }
        RtlCopyMemory(Map, Request->Extents, Bytes);
    }

    KeWaitForSingleObject(&Adapter->Lock, Executive, KernelMode, FALSE, NULL);
    for (Target = 0; Target < ROSVDISK_SLOTS; Target++)
    {
        Slot = &Adapter->Slots[Target];
        if (!Slot->File && !Slot->Retiring)
            break;
    }
    if (Target == ROSVDISK_SLOTS)
    {
        KeReleaseMutex(&Adapter->Lock, FALSE);
        if (Map)
            ExFreePoolWithTag(Map, VDISK_TAG);
        ZwClose(File);
        return STATUS_DEVICE_BUSY;
    }

    Slot->File = File;
    Slot->Map = Map;
    Slot->Count = Request->Count;
    Slot->Info = Request->Disk;
    Slot->Info.Name[RTL_NUMBER_OF(Slot->Info.Name) - 1] = UNICODE_NULL;
    Slot->Info.Target = Target;
    Slot->Info.Id = ++Adapter->NextId;
    *Output = Slot->Info;
    KeReleaseMutex(&Adapter->Lock, FALSE);
    StorPortNotification(BusChangeDetected, Adapter, 0);
    return STATUS_SUCCESS;
}

static NTSTATUS
VdiskControl(
    _Inout_ PVDISK_ADAPTER Adapter,
    _Inout_ PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    ULONG Input = Stack->Parameters.DeviceIoControl.InputBufferLength;
    ULONG Output = Stack->Parameters.DeviceIoControl.OutputBufferLength;
    PROSVDISK_REQUEST Request = Irp->AssociatedIrp.SystemBuffer;
    ULONG Header = FIELD_OFFSET(ROSVDISK_REQUEST, Extents);
    PVDISK_SLOT Slot;
    NTSTATUS Status = STATUS_SUCCESS;
    IO_STATUS_BLOCK IoStatus;

    if (!Request || Input < Header || Request->Version != ROSVDISK_VERSION ||
        Request->Count > ROSVDISK_MAX_EXTENTS ||
        Input != Header + Request->Count * sizeof(*Request->Extents))
        return STATUS_INVALID_PARAMETER;
    if (Request->Operation != ROSVDISK_QUERY &&
        !SeSinglePrivilegeCheck(
            RtlConvertLongToLuid(SE_MANAGE_VOLUME_PRIVILEGE), Irp->RequestorMode))
        return STATUS_PRIVILEGE_NOT_HELD;

    if (Request->Operation == ROSVDISK_ATTACH)
    {
        if (Output < sizeof(ROSVDISK_INFO))
            return STATUS_BUFFER_TOO_SMALL;
        Status = VdiskAttach(Adapter, Request, Irp->RequestorMode, (PROSVDISK_INFO)Request);
        if (NT_SUCCESS(Status))
            Irp->IoStatus.Information = sizeof(ROSVDISK_INFO);
        return Status;
    }

    if (Request->Disk.Target >= ROSVDISK_SLOTS)
        return STATUS_INVALID_PARAMETER;

    Slot = &Adapter->Slots[Request->Disk.Target];
    KeWaitForSingleObject(&Adapter->Lock, Executive, KernelMode, FALSE, NULL);
    if (!Slot->File)
        Status = STATUS_NO_SUCH_DEVICE;
    else if (Request->Operation == ROSVDISK_QUERY)
    {
        if (Output < sizeof(ROSVDISK_INFO))
            Status = STATUS_BUFFER_TOO_SMALL;
        else
        {
            *(PROSVDISK_INFO)Request = Slot->Info;
            Irp->IoStatus.Information = sizeof(ROSVDISK_INFO);
        }
    }
    else if (Request->Operation == ROSVDISK_DETACH && Request->Disk.Id == Slot->Info.Id)
    {
        if (!(Slot->Info.Flags & ROSVDISK_READ_ONLY))
            Status = ZwFlushBuffersFile(Slot->File, &IoStatus);
        if (NT_SUCCESS(Status))
        {
            InterlockedExchange(&Slot->Retiring, TRUE);
            VdiskClose(Slot);
            StorPortNotification(BusChangeDetected, Adapter, 0);
        }
    }
    else
        Status = STATUS_INVALID_PARAMETER;

    KeReleaseMutex(&Adapter->Lock, FALSE);
    return Status;
}

static VOID
NTAPI
VdiskService(
    _In_ PVOID Extension,
    _In_ PVOID Packet)
{
    PIRP Irp = Packet;

    Irp->IoStatus.Information = 0;
    Irp->IoStatus.Status = VdiskControl(Extension, Irp);
    StorPortCompleteServiceIrp(Extension, Irp);
}

static VOID
NTAPI
VdiskWorker(
    _In_ PVOID Context)
{
    PVDISK_ADAPTER Adapter = Context;
    PVDISK_COMMAND Command;
    PSCSI_REQUEST_BLOCK Srb;
    KIRQL Irql;

    for (;;)
    {
        KeWaitForSingleObject(&Adapter->Ready, Executive, KernelMode, FALSE, NULL);
        KeAcquireSpinLock(&Adapter->QueueLock, &Irql);
        if (IsListEmpty(&Adapter->Queue))
        {
            BOOLEAN Done = Adapter->Stopping;
            KeClearEvent(&Adapter->Ready);
            KeReleaseSpinLock(&Adapter->QueueLock, Irql);
            if (Done)
                break;
            continue;
        }

        Command = CONTAINING_RECORD(RemoveHeadList(&Adapter->Queue), VDISK_COMMAND, Entry);
        Srb = Command->Srb;
        KeReleaseSpinLock(&Adapter->QueueLock, Irql);

        KeWaitForSingleObject(&Adapter->Lock, Executive, KernelMode, FALSE, NULL);
        Srb->SrbStatus = VdiskExecute(Adapter, Srb);
        KeReleaseMutex(&Adapter->Lock, FALSE);
        StorPortNotification(RequestComplete, Adapter, Srb);
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static BOOLEAN
NTAPI
VdiskStartIo(
    _In_ PVOID Extension,
    _Inout_ PSCSI_REQUEST_BLOCK Srb)
{
    PVDISK_ADAPTER Adapter = Extension;
    PVDISK_COMMAND Command = Srb->SrbExtension;
    KIRQL Irql;

    KeAcquireSpinLock(&Adapter->QueueLock, &Irql);
    if (Adapter->Stopping || !Command)
    {
        KeReleaseSpinLock(&Adapter->QueueLock, Irql);
        Srb->SrbStatus = SRB_STATUS_NO_DEVICE;
        StorPortNotification(RequestComplete, Extension, Srb);
        return TRUE;
    }
    Command->Srb = Srb;
    InsertTailList(&Adapter->Queue, &Command->Entry);
    KeSetEvent(&Adapter->Ready, IO_NO_INCREMENT, FALSE);
    KeReleaseSpinLock(&Adapter->QueueLock, Irql);
    return TRUE;
}

static SCSI_UNIT_CONTROL_STATUS
NTAPI
VdiskUnitControl(
    _In_ PVOID Extension,
    _In_ SCSI_UNIT_CONTROL_TYPE Type,
    _In_ PVOID Parameters)
{
    PVDISK_ADAPTER Adapter = Extension;
    PSCSI_SUPPORTED_CONTROL_TYPE_LIST List = Parameters;
    PSTOR_ADDR_BTL8 Address = Parameters;

    if (Type == ScsiQuerySupportedUnitControlTypes)
    {
        if (List->MaxControlType > ScsiUnitRemove)
            List->SupportedTypeList[ScsiUnitRemove] = TRUE;
    }
    else if (Type == ScsiUnitRemove && Address->Target < ROSVDISK_SLOTS)
        InterlockedExchange(&Adapter->Slots[Address->Target].Retiring, FALSE);
    else
        return ScsiUnitControlNotSupported;
    return ScsiUnitControlSuccess;
}

static VOID
NTAPI
VdiskStop(
    _In_ PVOID Extension)
{
    PVDISK_ADAPTER Adapter = Extension;
    ULONG Index;
    KIRQL Irql;

    if (Adapter->Link.Buffer)
    {
        IoSetDeviceInterfaceState(&Adapter->Link, FALSE);
        RtlFreeUnicodeString(&Adapter->Link);
    }
    if (!Adapter->Worker)
        return;

    KeAcquireSpinLock(&Adapter->QueueLock, &Irql);
    Adapter->Stopping = TRUE;
    KeSetEvent(&Adapter->Ready, IO_NO_INCREMENT, FALSE);
    KeReleaseSpinLock(&Adapter->QueueLock, Irql);
    ZwWaitForSingleObject(Adapter->Worker, FALSE, NULL);
    ZwClose(Adapter->Worker);
    Adapter->Worker = NULL;
    for (Index = 0; Index < ROSVDISK_SLOTS; Index++)
        VdiskClose(&Adapter->Slots[Index]);
}

static BOOLEAN
NTAPI
VdiskStart(
    _In_ PVOID Extension)
{
    PVDISK_ADAPTER Adapter = Extension;
    OBJECT_ATTRIBUTES Attributes;
    NTSTATUS Status;

    InitializeObjectAttributes(&Attributes, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    Status = PsCreateSystemThread(
        &Adapter->Worker, SYNCHRONIZE, &Attributes, NULL, NULL, VdiskWorker, Adapter);
    if (!NT_SUCCESS(Status))
        return FALSE;
    Status =
        IoRegisterDeviceInterface(Adapter->PhysicalDevice, &VdiskInterface, NULL, &Adapter->Link);
    if (NT_SUCCESS(Status))
        Status = IoSetDeviceInterfaceState(&Adapter->Link, TRUE);
    if (!NT_SUCCESS(Status))
    {
        VdiskStop(Adapter);
        return FALSE;
    }
    return TRUE;
}

static BOOLEAN
NTAPI
VdiskInitialize(
    _In_ PVOID Extension)
{
    return StorPortEnablePassiveInitialization(Extension, VdiskStart);
}

static ULONG
NTAPI
VdiskFindAdapter(
    _In_ PVOID Extension,
    _In_ PVOID PhysicalDevice,
    _In_ PVOID AdapterDevice,
    _In_ PVOID LowerDevice,
    _In_ PCHAR Arguments,
    _Inout_ PPORT_CONFIGURATION_INFORMATION Config,
    _Out_ PBOOLEAN Again)
{
    PVDISK_ADAPTER Adapter = Extension;

    UNREFERENCED_PARAMETER(AdapterDevice);
    UNREFERENCED_PARAMETER(LowerDevice);
    UNREFERENCED_PARAMETER(Arguments);
    RtlZeroMemory(Adapter, sizeof(*Adapter));
    Adapter->PhysicalDevice = PhysicalDevice;
    KeInitializeSpinLock(&Adapter->QueueLock);
    KeInitializeMutex(&Adapter->Lock, 0);
    KeInitializeEvent(&Adapter->Ready, NotificationEvent, FALSE);
    InitializeListHead(&Adapter->Queue);

    Config->NumberOfBuses = 1;
    Config->MaximumNumberOfTargets = ROSVDISK_SLOTS;
    Config->MaximumNumberOfLogicalUnits = 1;
    Config->MaximumTransferLength = VDISK_MAX_IO;
    Config->NumberOfPhysicalBreaks = VDISK_MAX_IO / PAGE_SIZE + 1;
    Config->VirtualDevice = TRUE;
    Config->CachesData = TRUE;
    Config->ScatterGather = TRUE;
    Config->AutoRequestSense = TRUE;
    Config->SynchronizationModel = StorSynchronizeFullDuplex;
    Config->MaxNumberOfIO = 32;
    Config->AlignmentMask = 0;
    StorPortSetAdapterBusType(Extension, BusTypeFileBackedVirtual);
    *Again = FALSE;
    return SP_RETURN_FOUND;
}

static BOOLEAN
NTAPI
VdiskReset(
    _In_ PVOID Extension,
    _In_ ULONG Path)
{
    UNREFERENCED_PARAMETER(Extension);
    UNREFERENCED_PARAMETER(Path);
    return TRUE;
}

NTSTATUS
NTAPI
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath)
{
    HW_INITIALIZATION_DATA Init = {0};

    Init.HwInitializationDataSize = sizeof(Init);
    Init.AdapterInterfaceType = Internal;
    Init.FeatureSupport = STOR_FEATURE_VIRTUAL_MINIPORT;
    Init.HwFindAdapter = VdiskFindAdapter;
    Init.HwInitialize = VdiskInitialize;
    Init.HwStartIo = VdiskStartIo;
    Init.HwResetBus = VdiskReset;
    Init.HwUnitControl = VdiskUnitControl;
    Init.HwProcessServiceRequest = VdiskService;
    Init.HwFreeAdapterResources = VdiskStop;
    Init.DeviceExtensionSize = sizeof(VDISK_ADAPTER);
    Init.SrbExtensionSize = sizeof(VDISK_COMMAND);
    Init.MapBuffers = STOR_MAP_ALL_BUFFERS;
    Init.AutoRequestSense = TRUE;
    Init.TaggedQueuing = TRUE;
    Init.MultipleRequestPerLu = TRUE;
    return StorPortInitialize(DriverObject, RegistryPath, &Init, NULL);
}
