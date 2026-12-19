/*
 * PROJECT:     ReactOS Remote Desktop Input Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Driver entry, PnP, power and WMI of the remote keyboard and mouse ports
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "terminpt.h"

#define NDEBUG
#include <debug.h>

TERMINPT_GLOBALS TermInptGlobals;

static WMIGUIDREGINFO TermInptKeyboardGuids[] =
{
    { &MSKeyboard_PortInformation_GUID, 1, 0 }
};

static WMIGUIDREGINFO TermInptMouseGuids[] =
{
    { &MSMouse_PortInformation_GUID, 1, 0 }
};

static
NTSTATUS
NTAPI
TermInptQueryKeyboardBlock(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_ ULONG GuidIndex,
    _In_ ULONG InstanceIndex,
    _In_ ULONG InstanceCount,
    _Inout_ PULONG InstanceLengthArray,
    _In_ ULONG BufferAvail,
    _Out_writes_bytes_opt_(BufferAvail) PUCHAR Buffer);

static
NTSTATUS
NTAPI
TermInptQueryMouseBlock(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_ ULONG GuidIndex,
    _In_ ULONG InstanceIndex,
    _In_ ULONG InstanceCount,
    _Inout_ PULONG InstanceLengthArray,
    _In_ ULONG BufferAvail,
    _Out_writes_bytes_opt_(BufferAvail) PUCHAR Buffer);

static
NTSTATUS
NTAPI
TermInptQueryRegInfo(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Out_ PULONG RegFlags,
    _Out_ PUNICODE_STRING InstanceName,
    _Outptr_result_maybenull_ PUNICODE_STRING *RegistryPath,
    _Out_ PUNICODE_STRING MofResourceName,
    _Outptr_result_maybenull_ PDEVICE_OBJECT *Pdo);

static
NTSTATUS
NTAPI
TermInptSetBlock(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_ ULONG GuidIndex,
    _In_ ULONG InstanceIndex,
    _In_ ULONG BufferSize,
    _In_reads_bytes_(BufferSize) PUCHAR Buffer);

static
NTSTATUS
NTAPI
TermInptSetItem(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_ ULONG GuidIndex,
    _In_ ULONG InstanceIndex,
    _In_ ULONG DataItemId,
    _In_ ULONG BufferSize,
    _In_reads_bytes_(BufferSize) PUCHAR Buffer);
static IO_COMPLETION_ROUTINE TermInptSignalCompletion;
static IO_COMPLETION_ROUTINE TermInptPowerUpCompletion;

#ifdef ALLOC_PRAGMA
#pragma alloc_text(INIT, DriverEntry)
#pragma alloc_text(PAGE, TermInptUnload)
#pragma alloc_text(PAGE, TermInptAddDevice)
#pragma alloc_text(PAGE, TermInptPnp)
#pragma alloc_text(PAGE, TermInptSystemControl)
#endif

VOID
NTAPI
TermInptUnload(
    _In_ PDRIVER_OBJECT DriverObject)
{
    UNREFERENCED_PARAMETER(DriverObject);

    PAGED_CODE();

    if (TermInptGlobals.LinkName.Length != 0)
        IoDeleteSymbolicLink(&TermInptGlobals.LinkName);

    if (TermInptGlobals.ControlDevice != NULL)
    {
        IoDeleteDevice(TermInptGlobals.ControlDevice);
        TermInptGlobals.ControlDevice = NULL;
    }

    if (TermInptGlobals.PortsReady)
    {
        if (TermInptGlobals.RegistryPath.Buffer != NULL)
        {
            ExFreePoolWithTag(TermInptGlobals.RegistryPath.Buffer, TERMINPT_TAG);
            RtlZeroMemory(&TermInptGlobals.RegistryPath, sizeof(TermInptGlobals.RegistryPath));
        }
        TermInptGlobals.PortsReady = FALSE;
    }
}

/** @brief Keeps a NUL terminated copy of the service key, WMI hands it out. */
static
NTSTATUS
TermInptSaveRegistryPath(
    _In_ PCUNICODE_STRING RegistryPath)
{
    USHORT Size = RegistryPath->Length + sizeof(UNICODE_NULL);
    PWCHAR Buffer;

    if (Size < RegistryPath->Length)
        return STATUS_INTEGER_OVERFLOW;

    Buffer = ExAllocatePoolZero(NonPagedPoolNx, Size, TERMINPT_TAG);
    if (Buffer == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlCopyMemory(Buffer, RegistryPath->Buffer, RegistryPath->Length);
    TermInptGlobals.RegistryPath.Buffer = Buffer;
    TermInptGlobals.RegistryPath.Length = RegistryPath->Length;
    TermInptGlobals.RegistryPath.MaximumLength = Size;
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath)
{
    UNICODE_STRING DeviceName = RTL_CONSTANT_STRING(TERMINPT_CONTROL_DEVICE_NAME);
    NTSTATUS Status;

    RtlZeroMemory(&TermInptGlobals, sizeof(TermInptGlobals));
    KeInitializeGuardedMutex(&TermInptGlobals.Lock);
    InitializeListHead(&TermInptGlobals.Sessions);

    DriverObject->FastIoDispatch = NULL;
    DriverObject->DriverUnload = TermInptUnload;
    DriverObject->MajorFunction[IRP_MJ_CREATE] = TermInptCreate;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = TermInptClose;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = TermInptDeviceControl;
    DriverObject->MajorFunction[IRP_MJ_INTERNAL_DEVICE_CONTROL] = TermInptInternalDeviceControl;
    DriverObject->MajorFunction[IRP_MJ_PNP] = TermInptPnp;
    DriverObject->MajorFunction[IRP_MJ_POWER] = TermInptPower;
    DriverObject->MajorFunction[IRP_MJ_SYSTEM_CONTROL] = TermInptSystemControl;
    DriverObject->DriverExtension->AddDevice = TermInptAddDevice;

    Status = IoCreateDevice(DriverObject,
                            0,
                            &DeviceName,
                            FILE_DEVICE_TERMSRV,
                            0,
                            FALSE,
                            &TermInptGlobals.ControlDevice);
    if (!NT_SUCCESS(Status))
        goto Fail;

    RtlInitUnicodeString(&TermInptGlobals.LinkName, TERMINPT_CONTROL_LINK_NAME);
    Status = IoCreateSymbolicLink(&TermInptGlobals.LinkName, &DeviceName);
    if (!NT_SUCCESS(Status))
    {
        RtlZeroMemory(&TermInptGlobals.LinkName, sizeof(TermInptGlobals.LinkName));
        goto Fail;
    }

    Status = TermInptSaveRegistryPath(RegistryPath);
    if (!NT_SUCCESS(Status))
        goto Fail;

    TermInptGlobals.PortsReady = TRUE;
    return STATUS_SUCCESS;

Fail:
    DPRINT1("terminpt: load failed 0x%08lx\n", Status);
    TermInptUnload(DriverObject);
    return Status;
}

NTSTATUS
NTAPI
TermInptAddDevice(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PDEVICE_OBJECT PhysicalDeviceObject)
{
    PDEVICE_OBJECT DeviceObject = NULL;
    PTERMINPT_PORT Port;
    ULONG NameSize = 0;
    ULONG ExtensionSize;
    NTSTATUS Status;

    PAGED_CODE();

    /* The extension carries the PDO name, opens of the control device look ports up by it */
    Status = IoGetDeviceProperty(PhysicalDeviceObject,
                                 DevicePropertyPhysicalDeviceObjectName,
                                 0,
                                 NULL,
                                 &NameSize);
    if (Status == STATUS_BUFFER_TOO_SMALL)
        Status = STATUS_SUCCESS;
    if (!NT_SUCCESS(Status))
        return Status;

    if (NameSize > MAXULONG - sizeof(*Port))
        return STATUS_INVALID_PARAMETER;
    ExtensionSize = sizeof(*Port) + NameSize;

    Status = IoCreateDevice(DriverObject,
                            ExtensionSize,
                            NULL,
                            FILE_DEVICE_8042_PORT,
                            FILE_DEVICE_SECURE_OPEN,
                            FALSE,
                            &DeviceObject);
    if (!NT_SUCCESS(Status))
        return Status;

    Port = DeviceObject->DeviceExtension;
    RtlZeroMemory(Port, ExtensionSize);
    KeInitializeSpinLock(&Port->IndicatorLock);

    Status = IoGetDeviceProperty(PhysicalDeviceObject,
                                 DevicePropertyPhysicalDeviceObjectName,
                                 NameSize,
                                 Port + 1,
                                 &NameSize);
    if (!NT_SUCCESS(Status))
        goto Fail;

    if (NameSize > MAXUSHORT || NameSize < sizeof(UNICODE_NULL))
    {
        Status = STATUS_INVALID_DEVICE_STATE;
        goto Fail;
    }

    Port->PdoName.Buffer = (PWCHAR)(Port + 1);
    Port->PdoName.Length = (USHORT)(NameSize - sizeof(UNICODE_NULL));
    Port->PdoName.MaximumLength = Port->PdoName.Length;

    Port->LowerDevice = IoAttachDeviceToDeviceStack(DeviceObject, PhysicalDeviceObject);
    if (Port->LowerDevice == NULL)
    {
        Status = STATUS_NO_SUCH_DEVICE;
        goto Fail;
    }

    Port->Self = DeviceObject;
    Port->Pdo = PhysicalDeviceObject;
    IoInitializeRemoveLock(&Port->RemoveLock, TERMINPT_TAG, 0, 20);

    DeviceObject->Flags |= DO_POWER_PAGABLE;
    DeviceObject->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;

Fail:
    DPRINT1("terminpt: AddDevice failed 0x%08lx\n", Status);
    IoDeleteDevice(DeviceObject);
    return Status;
}

static
NTSTATUS
NTAPI
TermInptSignalCompletion(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_reads_opt_(_Inexpressible_("varies")) PVOID Context)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    UNREFERENCED_PARAMETER(Irp);

    KeSetEvent(Context, IO_NO_INCREMENT, FALSE);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

/** @brief Hands an IRP to the PDO and waits until it comes back up. */
static
NTSTATUS
TermInptForwardAndWait(
    _In_ PTERMINPT_PORT Port,
    _Inout_ PIRP Irp)
{
    KEVENT Done;
    NTSTATUS Status;

    KeInitializeEvent(&Done, SynchronizationEvent, FALSE);
    IoCopyCurrentIrpStackLocationToNext(Irp);
    IoSetCompletionRoutine(Irp, TermInptSignalCompletion, &Done, TRUE, TRUE, TRUE);

    Status = IoCallDriver(Port->LowerDevice, Irp);
    if (Status == STATUS_PENDING)
    {
        KeWaitForSingleObject(&Done, Executive, KernelMode, FALSE, NULL);
        Status = Irp->IoStatus.Status;
    }

    return Status;
}

/** @brief Registers the port with WMI, the keyboard and mouse ports answer different blocks. */
static
NTSTATUS
TermInptRegisterWmi(
    _Inout_ PTERMINPT_PORT Port)
{
    PWMILIB_CONTEXT Wmi = &Port->Wmi;

    RtlZeroMemory(Wmi, sizeof(*Wmi));
    Wmi->GuidCount = 1;
    if (Port->IsKeyboard)
    {
        Wmi->GuidList = TermInptKeyboardGuids;
        Wmi->QueryWmiDataBlock = TermInptQueryKeyboardBlock;
    }
    else
    {
        Wmi->GuidList = TermInptMouseGuids;
        Wmi->QueryWmiDataBlock = TermInptQueryMouseBlock;
    }
    Wmi->QueryWmiRegInfo = TermInptQueryRegInfo;
    Wmi->SetWmiDataBlock = TermInptSetBlock;
    Wmi->SetWmiDataItem = TermInptSetItem;

    return IoWMIRegistrationControl(Port->Self, WMIREG_ACTION_REGISTER);
}

/** @brief Binds a started port to the session named by its PDO, as set by the RDP stack. */
static
NTSTATUS
TermInptBindSession(
    _Inout_ PTERMINPT_PORT Port)
{
    DEVPROPTYPE Type = DEVPROP_TYPE_EMPTY;
    ULONG SessionId = 0;
    ULONG Size = 0;
    NTSTATUS Status;

    Status = IoGetDevicePropertyData(Port->Pdo,
                                     &DEVPKEY_Device_SessionId,
                                     LOCALE_NEUTRAL,
                                     0,
                                     sizeof(SessionId),
                                     &SessionId,
                                     &Size,
                                     &Type);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("terminpt: %wZ has no session 0x%08lx\n", &Port->PdoName, Status);
        return Status;
    }

    return TermInptJoinSession(SessionId, Port);
}

static
NTSTATUS
TermInptStartDevice(
    _Inout_ PTERMINPT_PORT Port,
    _Inout_ PIRP Irp)
{
    NTSTATUS Status;

    Status = TermInptForwardAndWait(Port, Irp);
    if (!NT_SUCCESS(Status) || !NT_SUCCESS(Irp->IoStatus.Status))
        return Irp->IoStatus.Status;

    if (Port->Started)
        return Status;

    /* kbdclass or mouclass must have connected to the port by now */
    if (Port->Connect.ClassService == NULL)
        return STATUS_INVALID_DEVICE_STATE;

    Status = TermInptRegisterWmi(Port);
    if (!NT_SUCCESS(Status))
        return Status;
    Port->WmiRegistered = TRUE;

    Status = TermInptBindSession(Port);
    if (NT_SUCCESS(Status))
        Port->Started = TRUE;

    return Status;
}

/** @brief Marks whether a query remove or stop is outstanding, control opens skip such ports. */
static
VOID
TermInptSetLeaving(
    _Inout_ PTERMINPT_PORT Port,
    _In_ BOOLEAN Leaving)
{
    PTERMINPT_SESSION Session = Port->Session;

    if (Session == NULL)
    {
        Port->Leaving = Leaving;
        return;
    }

    KeAcquireGuardedMutex(&Session->Lock);
    Port->Leaving = Leaving;
    KeReleaseGuardedMutex(&Session->Lock);
}

static
NTSTATUS
TermInptRemoveDevice(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PTERMINPT_PORT Port,
    _Inout_ PIRP Irp)
{
    PDEVICE_OBJECT LowerDevice = Port->LowerDevice;
    NTSTATUS Status;

    IoReleaseRemoveLockAndWait(&Port->RemoveLock, Irp);

    if (Port->WmiRegistered)
        IoWMIRegistrationControl(DeviceObject, WMIREG_ACTION_DEREGISTER);

    TermInptLeaveSession(Port);

    if (Port->IsKeyboard)
        InterlockedDecrement(&TermInptGlobals.Keyboards);
    else
        InterlockedDecrement(&TermInptGlobals.Mice);

    IoDetachDevice(LowerDevice);

    Irp->IoStatus.Status = STATUS_SUCCESS;
    IoSkipCurrentIrpStackLocation(Irp);
    Status = IoCallDriver(LowerDevice, Irp);

    IoDeleteDevice(DeviceObject);
    return Status;
}

NTSTATUS
NTAPI
TermInptPnp(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    PTERMINPT_PORT Port;
    NTSTATUS Status;

    PAGED_CODE();

    if (DeviceObject == TermInptGlobals.ControlDevice)
    {
        Status = Irp->IoStatus.Status;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return Status;
    }

    Port = DeviceObject->DeviceExtension;
    Status = IoAcquireRemoveLock(&Port->RemoveLock, Irp);
    if (!NT_SUCCESS(Status))
    {
        Irp->IoStatus.Status = Status;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return Status;
    }

    switch (Stack->MinorFunction)
    {
        case IRP_MN_START_DEVICE:
            Status = TermInptStartDevice(Port, Irp);
            break;

        case IRP_MN_QUERY_REMOVE_DEVICE:
        case IRP_MN_QUERY_STOP_DEVICE:
            Status = TermInptForwardAndWait(Port, Irp);
            if (NT_SUCCESS(Status))
                TermInptSetLeaving(Port, TRUE);
            break;

        case IRP_MN_CANCEL_REMOVE_DEVICE:
        case IRP_MN_CANCEL_STOP_DEVICE:
            Status = TermInptForwardAndWait(Port, Irp);
            if (NT_SUCCESS(Status))
                TermInptSetLeaving(Port, FALSE);
            break;

        case IRP_MN_REMOVE_DEVICE:
            return TermInptRemoveDevice(DeviceObject, Port, Irp);

        case IRP_MN_QUERY_PNP_DEVICE_STATE:
            /* The session may disable its own input device */
            Status = TermInptForwardAndWait(Port, Irp);
            if (Status == STATUS_NOT_SUPPORTED || Status == STATUS_INVALID_DEVICE_REQUEST)
                Status = STATUS_SUCCESS;
            if (NT_SUCCESS(Status))
                Irp->IoStatus.Information &= ~(ULONG_PTR)PNP_DEVICE_NOT_DISABLEABLE;
            Irp->IoStatus.Status = Status;
            IoCompleteRequest(Irp, IO_NO_INCREMENT);
            IoReleaseRemoveLock(&Port->RemoveLock, Irp);
            return Status;

        default:
            IoSkipCurrentIrpStackLocation(Irp);
            Status = IoCallDriver(Port->LowerDevice, Irp);
            IoReleaseRemoveLock(&Port->RemoveLock, Irp);
            return Status;
    }

    /* Start, query and cancel requests end here */
    Irp->IoStatus.Information = 0;
    Irp->IoStatus.Status = Status;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    IoReleaseRemoveLock(&Port->RemoveLock, Irp);
    return Status;
}

static
NTSTATUS
NTAPI
TermInptPowerUpCompletion(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_reads_opt_(_Inexpressible_("varies")) PVOID Context)
{
    PTERMINPT_PORT Port = DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);

    UNREFERENCED_PARAMETER(Context);

    if (NT_SUCCESS(Irp->IoStatus.Status))
    {
        Port->PowerState = Stack->Parameters.Power.State.DeviceState;
        PoSetPowerState(DeviceObject, Stack->Parameters.Power.Type, Stack->Parameters.Power.State);
    }

    if (Irp->PendingReturned)
        IoMarkIrpPending(Irp);

    PoStartNextPowerIrp(Irp);
    IoReleaseRemoveLock(&Port->RemoveLock, Irp);
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
TermInptPower(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    PTERMINPT_PORT Port;
    DEVICE_POWER_STATE State;
    NTSTATUS Status;

    if (DeviceObject == TermInptGlobals.ControlDevice)
    {
        PoStartNextPowerIrp(Irp);
        Irp->IoStatus.Status = STATUS_INVALID_DEVICE_REQUEST;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return STATUS_INVALID_DEVICE_REQUEST;
    }

    Port = DeviceObject->DeviceExtension;
    Status = IoAcquireRemoveLock(&Port->RemoveLock, Irp);
    if (!NT_SUCCESS(Status))
    {
        PoStartNextPowerIrp(Irp);
        Irp->IoStatus.Status = Status;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return Status;
    }

    if (Stack->MinorFunction == IRP_MN_SET_POWER &&
        Stack->Parameters.Power.Type == DevicePowerState &&
        Stack->Parameters.Power.State.DeviceState != Port->PowerState)
    {
        State = Stack->Parameters.Power.State.DeviceState;
        if (State == PowerDeviceD0)
        {
            /* Powering up is recorded once the stack below is in D0 */
            IoCopyCurrentIrpStackLocationToNext(Irp);
            IoSetCompletionRoutine(Irp, TermInptPowerUpCompletion, NULL, TRUE, TRUE, TRUE);
            return PoCallDriver(Port->LowerDevice, Irp);
        }

        if (State >= PowerDeviceD1 && State <= PowerDeviceD3)
        {
            PoSetPowerState(DeviceObject, DevicePowerState, Stack->Parameters.Power.State);
            Port->PowerState = State;
            Port->PowerAction = Stack->Parameters.Power.ShutdownType;
        }
    }

    PoStartNextPowerIrp(Irp);
    IoSkipCurrentIrpStackLocation(Irp);
    Status = PoCallDriver(Port->LowerDevice, Irp);
    IoReleaseRemoveLock(&Port->RemoveLock, Irp);
    return Status;
}

static
NTSTATUS
NTAPI
TermInptQueryKeyboardBlock(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_ ULONG GuidIndex,
    _In_ ULONG InstanceIndex,
    _In_ ULONG InstanceCount,
    _Inout_ PULONG InstanceLengthArray,
    _In_ ULONG BufferAvail,
    _Out_writes_bytes_opt_(BufferAvail) PUCHAR Buffer)
{
    PKEYBOARD_PORT_WMI_STD_DATA Data = (PKEYBOARD_PORT_WMI_STD_DATA)Buffer;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(InstanceIndex);
    UNREFERENCED_PARAMETER(InstanceCount);

    if (GuidIndex != 0)
    {
        Status = STATUS_WMI_GUID_NOT_FOUND;
    }
    else if (BufferAvail < sizeof(*Data))
    {
        Status = STATUS_BUFFER_TOO_SMALL;
    }
    else
    {
        Data->ConnectorType = KEYBOARD_PORT_WMI_STD_I8042;
        Data->DataQueueSize = 1;
        Data->ErrorCount = 0;
        Data->FunctionKeys = 12;
        Data->Indicators = 3;
        *InstanceLengthArray = sizeof(*Data);
        Status = STATUS_SUCCESS;
    }

    return WmiCompleteRequest(DeviceObject, Irp, Status, sizeof(*Data), IO_NO_INCREMENT);
}

static
NTSTATUS
NTAPI
TermInptQueryMouseBlock(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_ ULONG GuidIndex,
    _In_ ULONG InstanceIndex,
    _In_ ULONG InstanceCount,
    _Inout_ PULONG InstanceLengthArray,
    _In_ ULONG BufferAvail,
    _Out_writes_bytes_opt_(BufferAvail) PUCHAR Buffer)
{
    PPOINTER_PORT_WMI_STD_DATA Data = (PPOINTER_PORT_WMI_STD_DATA)Buffer;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(InstanceIndex);
    UNREFERENCED_PARAMETER(InstanceCount);

    if (GuidIndex != 0)
    {
        Status = STATUS_WMI_GUID_NOT_FOUND;
    }
    else if (BufferAvail < sizeof(*Data))
    {
        Status = STATUS_BUFFER_TOO_SMALL;
    }
    else
    {
        Data->ConnectorType = POINTER_PORT_WMI_STD_I8042;
        Data->DataQueueSize = 0;
        Data->ErrorCount = 0;
        Data->Buttons = 2;
        Data->HardwareType = POINTER_PORT_WMI_STD_MOUSE;
        *InstanceLengthArray = sizeof(*Data);
        Status = STATUS_SUCCESS;
    }

    return WmiCompleteRequest(DeviceObject, Irp, Status, sizeof(*Data), IO_NO_INCREMENT);
}

static
NTSTATUS
NTAPI
TermInptQueryRegInfo(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Out_ PULONG RegFlags,
    _Out_ PUNICODE_STRING InstanceName,
    _Outptr_result_maybenull_ PUNICODE_STRING *RegistryPath,
    _Out_ PUNICODE_STRING MofResourceName,
    _Outptr_result_maybenull_ PDEVICE_OBJECT *Pdo)
{
    PTERMINPT_PORT Port = DeviceObject->DeviceExtension;

    UNREFERENCED_PARAMETER(InstanceName);
    UNREFERENCED_PARAMETER(MofResourceName);

    PAGED_CODE();

    *RegFlags = WMIREG_FLAG_INSTANCE_PDO;
    *RegistryPath = &TermInptGlobals.RegistryPath;
    *Pdo = Port->Pdo;
    return STATUS_SUCCESS;
}

/** @brief Port data blocks are read only. */
static
NTSTATUS
NTAPI
TermInptSetBlock(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_ ULONG GuidIndex,
    _In_ ULONG InstanceIndex,
    _In_ ULONG BufferSize,
    _In_reads_bytes_(BufferSize) PUCHAR Buffer)
{
    NTSTATUS Status = (GuidIndex == 0) ? STATUS_WMI_READ_ONLY : STATUS_WMI_GUID_NOT_FOUND;

    UNREFERENCED_PARAMETER(InstanceIndex);
    UNREFERENCED_PARAMETER(BufferSize);
    UNREFERENCED_PARAMETER(Buffer);

    return WmiCompleteRequest(DeviceObject, Irp, Status, 0, IO_NO_INCREMENT);
}

static
NTSTATUS
NTAPI
TermInptSetItem(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_ ULONG GuidIndex,
    _In_ ULONG InstanceIndex,
    _In_ ULONG DataItemId,
    _In_ ULONG BufferSize,
    _In_reads_bytes_(BufferSize) PUCHAR Buffer)
{
    NTSTATUS Status = (GuidIndex == 0) ? STATUS_WMI_READ_ONLY : STATUS_WMI_GUID_NOT_FOUND;

    UNREFERENCED_PARAMETER(InstanceIndex);
    UNREFERENCED_PARAMETER(DataItemId);
    UNREFERENCED_PARAMETER(BufferSize);
    UNREFERENCED_PARAMETER(Buffer);

    return WmiCompleteRequest(DeviceObject, Irp, Status, 0, IO_NO_INCREMENT);
}

NTSTATUS
NTAPI
TermInptSystemControl(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    SYSCTL_IRP_DISPOSITION Disposition = IrpProcessed;
    PTERMINPT_PORT Port;
    NTSTATUS Status;

    PAGED_CODE();

    if (DeviceObject == TermInptGlobals.ControlDevice)
    {
        Status = Irp->IoStatus.Status;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return Status;
    }

    Port = DeviceObject->DeviceExtension;
    Status = IoAcquireRemoveLock(&Port->RemoveLock, Irp);
    if (!NT_SUCCESS(Status))
    {
        Irp->IoStatus.Information = 0;
        Irp->IoStatus.Status = Status;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return Status;
    }

    Status = WmiSystemControl(&Port->Wmi, DeviceObject, Irp, &Disposition);
    if (Disposition == IrpNotCompleted)
    {
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
    }
    else if (Disposition != IrpProcessed)
    {
        IoSkipCurrentIrpStackLocation(Irp);
        Status = IoCallDriver(Port->LowerDevice, Irp);
    }

    IoReleaseRemoveLock(&Port->RemoveLock, Irp);
    return Status;
}
