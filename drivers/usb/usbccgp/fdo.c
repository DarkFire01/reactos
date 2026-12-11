/*
 * PROJECT:     ReactOS USB Common Class Generic Parent Driver
 * LICENSE:     GPL - See COPYING in the top level directory
 * FILE:        drivers/usb/usbccgp/fdo.c
 * PURPOSE:     Parent FDO PnP, child PDO creation and parent I/O
 * PROGRAMMERS:
 *              Michael Martin (michael.martin@reactos.org)
 *              Johannes Anderwald (johannes.anderwald@reactos.org)
 *              Cameron Gutman
 */

#include "usbccgp.h"

#define NDEBUG
#include <debug.h>

#define USBCCGP_SELECT_RETRIES 3

static
NTSTATUS
FdoQueryParentCapabilities(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension)
{
    KEVENT Event;
    IO_STATUS_BLOCK IoStatus;
    PIO_STACK_LOCATION IoStack;
    PIRP Irp;
    NTSTATUS Status;

    RtlZeroMemory(&FdoExtension->Capabilities, sizeof(FdoExtension->Capabilities));
    FdoExtension->Capabilities.Size = sizeof(FdoExtension->Capabilities);
    FdoExtension->Capabilities.Version = 1;
    FdoExtension->Capabilities.Address = MAXULONG;
    FdoExtension->Capabilities.UINumber = MAXULONG;

    KeInitializeEvent(&Event, NotificationEvent, FALSE);
    Irp = IoBuildSynchronousFsdRequest(IRP_MJ_PNP,
                                       FdoExtension->NextDeviceObject,
                                       NULL,
                                       0,
                                       NULL,
                                       &Event,
                                       &IoStatus);
    if (!Irp)
        return STATUS_INSUFFICIENT_RESOURCES;

    Irp->IoStatus.Status = STATUS_NOT_SUPPORTED;
    IoStack = IoGetNextIrpStackLocation(Irp);
    IoStack->MinorFunction = IRP_MN_QUERY_CAPABILITIES;
    IoStack->Parameters.DeviceCapabilities.Capabilities = &FdoExtension->Capabilities;

    Status = IoCallDriver(FdoExtension->NextDeviceObject, Irp);
    if (Status == STATUS_PENDING)
    {
        KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
        Status = IoStatus.Status;
    }

    return Status;
}

/** TRUE if the parent PDO is itself an interface of another composite device */
static
BOOLEAN
FdoIsInterfaceOfComposite(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension)
{
    PWCHAR Buffer;
    PWCHAR Id;
    ULONG Length = 0;
    SIZE_T IdLength;
    BOOLEAN Result = FALSE;
    NTSTATUS Status;

    Status = IoGetDeviceProperty(FdoExtension->PhysicalDeviceObject,
                                 DevicePropertyHardwareID,
                                 0,
                                 NULL,
                                 &Length);
    if (Status != STATUS_BUFFER_TOO_SMALL || Length == 0)
        return FALSE;

    Buffer = ExAllocatePoolWithTag(PagedPool, Length + 2 * sizeof(WCHAR), USBCCGP_TAG);
    if (!Buffer)
        return FALSE;

    RtlZeroMemory(Buffer, Length + 2 * sizeof(WCHAR));
    Status = IoGetDeviceProperty(FdoExtension->PhysicalDeviceObject,
                                 DevicePropertyHardwareID,
                                 Length,
                                 Buffer,
                                 &Length);
    if (NT_SUCCESS(Status))
    {
        for (Id = Buffer; *Id; Id += IdLength + 1)
        {
            IdLength = wcslen(Id);
            if (IdLength >= 6 && _wcsnicmp(&Id[IdLength - 6], L"&MI_", 4) == 0)
            {
                Result = TRUE;
                break;
            }
        }
    }

    ExFreePoolWithTag(Buffer, USBCCGP_TAG);
    return Result;
}

static
NTSTATUS
FdoCreateChildPdos(
    _In_ PDEVICE_OBJECT DeviceObject)
{
    PFDO_DEVICE_EXTENSION FdoExtension = DeviceObject->DeviceExtension;
    PPDO_DEVICE_EXTENSION PdoExtension;
    PUSBCCGP_FUNCTION Function;
    PUSB_INTERFACE_DESCRIPTOR First;
    PDEVICE_OBJECT Pdo;
    UCHAR Class;
    UCHAR SubClass;
    UCHAR Protocol;
    ULONG Index;
    NTSTATUS Status;

    FdoExtension->ChildPDO = ExAllocatePoolWithTag(NonPagedPool,
                                                   FdoExtension->FunctionCount * sizeof(PDEVICE_OBJECT),
                                                   USBCCGP_TAG);
    if (!FdoExtension->ChildPDO)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlZeroMemory(FdoExtension->ChildPDO, FdoExtension->FunctionCount * sizeof(PDEVICE_OBJECT));

    for (Index = 0; Index < FdoExtension->FunctionCount; Index += 1)
    {
        Function = &FdoExtension->Functions[Index];
        First = Function->InterfaceDescriptorList[0];

        Class = First->bInterfaceClass;
        SubClass = First->bInterfaceSubClass;
        Protocol = First->bInterfaceProtocol;
        if (Function->Association)
        {
            Class = Function->Association->bFunctionClass;
            SubClass = Function->Association->bFunctionSubClass;
            Protocol = Function->Association->bFunctionProtocol;
        }

        /* The hub may veto individual functions */
        if (FdoExtension->HaveBusInterface &&
            FdoExtension->BusInterface.PdoEnableCallback &&
            !FdoExtension->BusInterface.PdoEnableCallback(FdoExtension->BusInterface.Context,
                                                          Function->FirstInterface,
                                                          Function->NumberOfInterfaces,
                                                          Class,
                                                          SubClass,
                                                          Protocol))
        {
            continue;
        }

        Status = IoCreateDevice(FdoExtension->DriverObject,
                                sizeof(*PdoExtension),
                                NULL,
                                FILE_DEVICE_UNKNOWN,
                                FILE_AUTOGENERATED_DEVICE_NAME,
                                FALSE,
                                &Pdo);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("FdoCreateChildPdos: IoCreateDevice failed %lx\n", Status);
            return Status;
        }

        PdoExtension = Pdo->DeviceExtension;
        RtlZeroMemory(PdoExtension, sizeof(*PdoExtension));
        PdoExtension->Common.IsFDO = FALSE;
        PdoExtension->Common.Self = Pdo;
        PdoExtension->Common.PnpState = UsbcStateNotStarted;
        PdoExtension->Common.DevicePowerState = PowerDeviceD0;
        PdoExtension->FDODeviceExtension = FdoExtension;
        PdoExtension->FdoDeviceObject = DeviceObject;
        PdoExtension->Function = Function;
        PdoExtension->FunctionIndex = Index;
        RtlCopyMemory(&PdoExtension->DeviceDescriptor,
                      FdoExtension->DeviceDescriptor,
                      sizeof(PdoExtension->DeviceDescriptor));

        Pdo->StackSize = DeviceObject->StackSize + 1;
        Pdo->Flags |= DO_POWER_PAGABLE;

        FdoExtension->ChildPDO[Index] = Pdo;
    }

    return STATUS_SUCCESS;
}

static
NTSTATUS
FdoFirstStart(
    _In_ PDEVICE_OBJECT DeviceObject)
{
    PFDO_DEVICE_EXTENSION FdoExtension = DeviceObject->DeviceExtension;
    ULONG ConfigIndex = 0;
    ULONG AltIndex;
    ULONG Attempt;
    NTSTATUS Status;

    Status = FdoQueryParentCapabilities(FdoExtension);
    if (!NT_SUCCESS(Status))
        return Status;

    UsbcQueryBusInterface(FdoExtension);

    UsbcReadRegistryDword(FdoExtension->PhysicalDeviceObject,
                          PLUGPLAY_REGKEY_DEVICE,
                          L"OriginalConfigurationValue",
                          &ConfigIndex);

    Status = UsbcReadDeviceDescriptors(FdoExtension, (UCHAR)ConfigIndex);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = UsbcBuildInterfaceList(FdoExtension);
    if (!NT_SUCCESS(Status))
        return Status;

    for (Attempt = 0; Attempt < USBCCGP_SELECT_RETRIES; Attempt += 1)
    {
        Status = UsbcSelectConfiguration(FdoExtension);
        if (NT_SUCCESS(Status))
            break;

        DPRINT1("FdoFirstStart: select configuration failed %lx\n", Status);

        /* An INF may name a different configuration to fall back to */
        if (Attempt == 0 &&
            NT_SUCCESS(UsbcReadRegistryDword(FdoExtension->PhysicalDeviceObject,
                                             PLUGPLAY_REGKEY_DEVICE,
                                             L"AltConfigurationValue",
                                             &AltIndex)) &&
            AltIndex != ConfigIndex)
        {
            UsbcFreeConfiguration(FdoExtension);
            Status = UsbcReadDeviceDescriptors(FdoExtension, (UCHAR)AltIndex);
            if (NT_SUCCESS(Status))
                Status = UsbcBuildInterfaceList(FdoExtension);
            if (!NT_SUCCESS(Status))
                return Status;
        }

        UsbcSendInternalIoctl(FdoExtension, IOCTL_INTERNAL_USB_RESET_PORT, NULL);
    }

    if (!NT_SUCCESS(Status))
        return Status;

    Status = UsbcCreateFunctionList(DeviceObject);
    if (!NT_SUCCESS(Status))
        return Status;

    UsbcReadCompatIdDescriptor(FdoExtension);

    Status = FdoCreateChildPdos(DeviceObject);
    if (!NT_SUCCESS(Status))
        return Status;

    IoInvalidateDeviceRelations(FdoExtension->PhysicalDeviceObject, BusRelations);
    return STATUS_SUCCESS;
}

static
NTSTATUS
FdoStartDevice(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp)
{
    PFDO_DEVICE_EXTENSION FdoExtension = DeviceObject->DeviceExtension;
    NTSTATUS Status;

    if (FdoIsInterfaceOfComposite(FdoExtension))
        return UsbcCompleteIrp(FdoExtension, Irp, STATUS_UNSUCCESSFUL);

    Status = UsbcForwardIrpSync(FdoExtension->NextDeviceObject, Irp);
    if (NT_SUCCESS(Status))
    {
        switch (FdoExtension->Common.PnpState)
        {
            case UsbcStateNotStarted:
                Status = FdoFirstStart(DeviceObject);
                break;

            case UsbcStateStopped:
                Status = UsbcSelectConfiguration(FdoExtension);
                if (NT_SUCCESS(Status))
                    FdoExtension->IdleDisabled = FALSE;
                break;

            case UsbcStateStarted:
                break;

            default:
                Status = STATUS_INVALID_DEVICE_STATE;
                break;
        }
    }

    FdoExtension->Common.PnpState = NT_SUCCESS(Status) ? UsbcStateStarted : UsbcStateStartFailed;
    return UsbcCompleteIrp(FdoExtension, Irp, Status);
}

static
NTSTATUS
FdoQueryBusRelations(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension,
    _In_ PIRP Irp)
{
    PDEVICE_RELATIONS Old = (PDEVICE_RELATIONS)Irp->IoStatus.Information;
    PDEVICE_RELATIONS Relations;
    ULONG OldCount = Old ? Old->Count : 0;
    ULONG Count = 0;
    ULONG Index;

    if (!FdoExtension->ChildPDO)
        return UsbcCompleteIrp(FdoExtension, Irp, STATUS_DEVICE_DATA_ERROR);

    for (Index = 0; Index < FdoExtension->FunctionCount; Index += 1)
    {
        if (FdoExtension->ChildPDO[Index])
            Count += 1;
    }

    Relations = ExAllocatePoolWithTag(PagedPool,
                                      sizeof(*Relations) + (OldCount + Count) * sizeof(PDEVICE_OBJECT),
                                      USBCCGP_TAG);
    if (!Relations)
        return UsbcCompleteIrp(FdoExtension, Irp, STATUS_INSUFFICIENT_RESOURCES);

    Relations->Count = 0;
    for (Index = 0; Index < OldCount; Index += 1)
    {
        Relations->Objects[Relations->Count] = Old->Objects[Index];
        Relations->Count += 1;
    }

    for (Index = 0; Index < FdoExtension->FunctionCount; Index += 1)
    {
        if (!FdoExtension->ChildPDO[Index])
            continue;

        ObReferenceObject(FdoExtension->ChildPDO[Index]);
        FdoExtension->ChildPDO[Index]->Flags &= ~DO_DEVICE_INITIALIZING;
        Relations->Objects[Relations->Count] = FdoExtension->ChildPDO[Index];
        Relations->Count += 1;
    }

    if (Old)
        ExFreePool(Old);

    Irp->IoStatus.Information = (ULONG_PTR)Relations;
    Irp->IoStatus.Status = STATUS_SUCCESS;
    return UsbcForwardIrp(FdoExtension, FdoExtension->NextDeviceObject, Irp);
}

static
VOID
FdoCancelChildRequests(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension)
{
    PPDO_DEVICE_EXTENSION PdoExtension;
    ULONG Index;

    if (!FdoExtension->ChildPDO)
        return;

    for (Index = 0; Index < FdoExtension->FunctionCount; Index += 1)
    {
        if (!FdoExtension->ChildPDO[Index])
            continue;

        PdoExtension = FdoExtension->ChildPDO[Index]->DeviceExtension;
        UsbcCompletePdoIdleIrp(PdoExtension, STATUS_CANCELLED);
        UsbcCompletePdoWaitWakeIrp(PdoExtension, STATUS_CANCELLED);
    }
}

static
NTSTATUS
FdoRemoveDevice(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp)
{
    PFDO_DEVICE_EXTENSION FdoExtension = DeviceObject->DeviceExtension;
    PPDO_DEVICE_EXTENSION PdoExtension;
    PDEVICE_OBJECT NextDeviceObject = FdoExtension->NextDeviceObject;
    ULONG Index;
    NTSTATUS Status;

    FdoExtension->Common.PnpState = UsbcStateRemoved;
    FdoExtension->IdleDisabled = TRUE;

    /* Nothing may stay queued against the remove lock */
    UsbcCancelParentIdle(FdoExtension);
    UsbcWaitParentIdleDone(FdoExtension);
    FdoCancelChildRequests(FdoExtension);
    UsbcCancelParentWaitWake(FdoExtension);

    IoReleaseRemoveLockAndWait(&FdoExtension->RemoveLock, Irp);

    if (FdoExtension->IdleIrp)
    {
        IoFreeIrp(FdoExtension->IdleIrp);
        FdoExtension->IdleIrp = NULL;
    }

    if (FdoExtension->ChildPDO)
    {
        for (Index = 0; Index < FdoExtension->FunctionCount; Index += 1)
        {
            if (!FdoExtension->ChildPDO[Index])
                continue;

            PdoExtension = FdoExtension->ChildPDO[Index]->DeviceExtension;
            PdoExtension->Common.PnpState = UsbcStateDeleted;
            IoDeleteDevice(FdoExtension->ChildPDO[Index]);
            FdoExtension->ChildPDO[Index] = NULL;
        }

        ExFreePoolWithTag(FdoExtension->ChildPDO, USBCCGP_TAG);
        FdoExtension->ChildPDO = NULL;
    }

    Irp->IoStatus.Status = STATUS_SUCCESS;
    IoSkipCurrentIrpStackLocation(Irp);
    Status = IoCallDriver(NextDeviceObject, Irp);

    IoDetachDevice(NextDeviceObject);
    UsbcFreeFunctionList(FdoExtension);
    UsbcFreeConfiguration(FdoExtension);

    if (FdoExtension->HaveBusInterface && FdoExtension->BusInterface.InterfaceDereference)
        FdoExtension->BusInterface.InterfaceDereference(FdoExtension->BusInterface.Context);

    IoDeleteDevice(DeviceObject);
    return Status;
}

static
NTSTATUS
FdoHandleUsageNotification(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp)
{
    PFDO_DEVICE_EXTENSION FdoExtension = DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION IoStack = IoGetCurrentIrpStackLocation(Irp);
    DEVICE_USAGE_NOTIFICATION_TYPE Type = IoStack->Parameters.UsageNotification.Type;
    NTSTATUS Status;

    Status = UsbcForwardIrpSync(FdoExtension->NextDeviceObject, Irp);
    if (NT_SUCCESS(Status))
    {
        if (Type == DeviceUsageTypePaging ||
            Type == DeviceUsageTypeHibernation ||
            Type == DeviceUsageTypeDumpFile)
        {
            if (FdoExtension->NextDeviceObject->Flags & DO_POWER_PAGABLE)
                DeviceObject->Flags |= DO_POWER_PAGABLE;
            else
                DeviceObject->Flags &= ~DO_POWER_PAGABLE;
        }

        /* A device on a special path never selectively suspends again */
        FdoExtension->IdleDisabled = TRUE;
        UsbcCancelParentIdle(FdoExtension);
    }

    return UsbcCompleteIrp(FdoExtension, Irp, Status);
}

static
NTSTATUS
FDO_HandlePnp(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp)
{
    PFDO_DEVICE_EXTENSION FdoExtension = DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION IoStack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS Status;

    /* The parent has to be in D0 for most PnP work */
    if (FdoExtension->Common.DevicePowerState != PowerDeviceD0 &&
        IoStack->MinorFunction != IRP_MN_QUERY_CAPABILITIES &&
        IoStack->MinorFunction != IRP_MN_REMOVE_DEVICE &&
        IoStack->MinorFunction != IRP_MN_SURPRISE_REMOVAL &&
        !(IoStack->MinorFunction == IRP_MN_QUERY_DEVICE_RELATIONS &&
          IoStack->Parameters.QueryDeviceRelations.Type != BusRelations))
    {
        UsbcFdoSetD0Sync(FdoExtension);
    }

    switch (IoStack->MinorFunction)
    {
        case IRP_MN_START_DEVICE:
            return FdoStartDevice(DeviceObject, Irp);

        case IRP_MN_QUERY_REMOVE_DEVICE:
        case IRP_MN_CANCEL_REMOVE_DEVICE:
            Irp->IoStatus.Status = STATUS_SUCCESS;
            break;

        case IRP_MN_REMOVE_DEVICE:
            return FdoRemoveDevice(DeviceObject, Irp);

        case IRP_MN_QUERY_STOP_DEVICE:
            FdoExtension->Common.PnpState = UsbcStateStopPending;
            FdoExtension->IdleDisabled = TRUE;
            UsbcCancelParentIdle(FdoExtension);
            Irp->IoStatus.Status = STATUS_SUCCESS;
            break;

        case IRP_MN_CANCEL_STOP_DEVICE:
            if (FdoExtension->Common.PnpState == UsbcStateStopPending)
            {
                FdoExtension->IdleDisabled = FALSE;
                FdoExtension->Common.PnpState = UsbcStateStarted;
            }
            Irp->IoStatus.Status = STATUS_SUCCESS;
            break;

        case IRP_MN_STOP_DEVICE:
            if (FdoExtension->Common.PnpState == UsbcStateStopPending)
            {
                UsbcWaitParentIdleDone(FdoExtension);
                UsbcCancelParentWaitWake(FdoExtension);
                UsbcCloseConfiguration(FdoExtension);
                FdoExtension->Common.PnpState = UsbcStateStopped;
            }
            Irp->IoStatus.Status = STATUS_SUCCESS;
            break;

        case IRP_MN_QUERY_DEVICE_RELATIONS:
            if (IoStack->Parameters.QueryDeviceRelations.Type == BusRelations)
                return FdoQueryBusRelations(FdoExtension, Irp);
            break;

        case IRP_MN_QUERY_CAPABILITIES:
            Status = UsbcForwardIrpSync(FdoExtension->NextDeviceObject, Irp);
            if (NT_SUCCESS(Status))
                IoStack->Parameters.DeviceCapabilities.Capabilities->SurpriseRemovalOK = TRUE;
            return UsbcCompleteIrp(FdoExtension, Irp, Status);

        case IRP_MN_DEVICE_USAGE_NOTIFICATION:
            return FdoHandleUsageNotification(DeviceObject, Irp);

        case IRP_MN_SURPRISE_REMOVAL:
            FdoExtension->Common.PnpState = UsbcStateSurpriseRemoved;
            UsbcCancelParentIdle(FdoExtension);
            Irp->IoStatus.Status = STATUS_SUCCESS;
            break;

        default:
            break;
    }

    return UsbcForwardIrp(FdoExtension, FdoExtension->NextDeviceObject, Irp);
}

/** Reset and cycle from several functions collapse into one request at a time */
static
NTSTATUS
FdoResetOrCyclePort(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension,
    _In_ PIRP Irp,
    _In_ PLIST_ENTRY ListHead,
    _Inout_ PBOOLEAN Active)
{
    LIST_ENTRY Waiters;
    PLIST_ENTRY Entry;
    PIRP Waiter;
    KIRQL OldIrql;
    NTSTATUS Status;

    KeAcquireSpinLock(&FdoExtension->Lock, &OldIrql);
    if (*Active)
    {
        IoMarkIrpPending(Irp);
        InsertTailList(ListHead, &Irp->Tail.Overlay.ListEntry);
        KeReleaseSpinLock(&FdoExtension->Lock, OldIrql);
        return STATUS_PENDING;
    }
    *Active = TRUE;
    KeReleaseSpinLock(&FdoExtension->Lock, OldIrql);

    Status = UsbcForwardIrpSync(FdoExtension->NextDeviceObject, Irp);

    InitializeListHead(&Waiters);
    KeAcquireSpinLock(&FdoExtension->Lock, &OldIrql);
    *Active = FALSE;
    while (!IsListEmpty(ListHead))
    {
        Entry = RemoveHeadList(ListHead);
        InsertTailList(&Waiters, Entry);
    }
    KeReleaseSpinLock(&FdoExtension->Lock, OldIrql);

    while (!IsListEmpty(&Waiters))
    {
        Entry = RemoveHeadList(&Waiters);
        Waiter = CONTAINING_RECORD(Entry, IRP, Tail.Overlay.ListEntry);
        UsbcCompleteIrp(FdoExtension, Waiter, Status);
    }

    return UsbcCompleteIrp(FdoExtension, Irp, Status);
}

static
NTSTATUS
FDO_HandleInternalDeviceControl(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp)
{
    PFDO_DEVICE_EXTENSION FdoExtension = DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION IoStack = IoGetCurrentIrpStackLocation(Irp);

    if ((FdoExtension->Common.PnpState != UsbcStateStarted &&
         FdoExtension->Common.PnpState != UsbcStateSurpriseRemoved) ||
        FdoExtension->Common.DevicePowerState != PowerDeviceD0)
    {
        return UsbcCompleteIrp(FdoExtension, Irp, STATUS_DEVICE_NOT_READY);
    }

    switch (IoStack->Parameters.DeviceIoControl.IoControlCode)
    {
        case IOCTL_INTERNAL_USB_RESET_PORT:
            return FdoResetOrCyclePort(FdoExtension,
                                       Irp,
                                       &FdoExtension->ResetPortListHead,
                                       &FdoExtension->ResetPortActive);

        case IOCTL_INTERNAL_USB_CYCLE_PORT:
            return FdoResetOrCyclePort(FdoExtension,
                                       Irp,
                                       &FdoExtension->CyclePortListHead,
                                       &FdoExtension->CyclePortActive);

        default:
            return UsbcForwardIrp(FdoExtension, FdoExtension->NextDeviceObject, Irp);
    }
}

NTSTATUS
NTAPI
FDO_Dispatch(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp)
{
    PFDO_DEVICE_EXTENSION FdoExtension = DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION IoStack = IoGetCurrentIrpStackLocation(Irp);

    switch (IoStack->MajorFunction)
    {
        case IRP_MJ_PNP:
            return FDO_HandlePnp(DeviceObject, Irp);

        case IRP_MJ_INTERNAL_DEVICE_CONTROL:
            return FDO_HandleInternalDeviceControl(DeviceObject, Irp);

        case IRP_MJ_DEVICE_CONTROL:
            if (FdoExtension->Common.DevicePowerState != PowerDeviceD0 &&
                KeGetCurrentIrql() == PASSIVE_LEVEL)
            {
                UsbcFdoSetD0Sync(FdoExtension);
            }
            return UsbcForwardIrp(FdoExtension, FdoExtension->NextDeviceObject, Irp);

        default:
            return UsbcForwardIrp(FdoExtension, FdoExtension->NextDeviceObject, Irp);
    }
}
