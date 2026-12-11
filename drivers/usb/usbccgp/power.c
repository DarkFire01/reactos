/*
 * PROJECT:     ReactOS USB Common Class Generic Parent Driver
 * LICENSE:     GPL - See COPYING in the top level directory
 * FILE:        drivers/usb/usbccgp/power.c
 * PURPOSE:     Power IRPs, wait wake and selective suspend across functions
 * PROGRAMMERS:
 *              Michael Martin (michael.martin@reactos.org)
 *              Johannes Anderwald (johannes.anderwald@reactos.org)
 *              Cameron Gutman
 */

#include "usbccgp.h"

#define NDEBUG
#include <debug.h>

static IO_COMPLETION_ROUTINE FdoSystemSetPowerCompletion;
static IO_COMPLETION_ROUTINE FdoDeviceD0Completion;
static IO_COMPLETION_ROUTINE FdoWaitWakeCompletion;
static IO_COMPLETION_ROUTINE UsbcParentIdleIrpCompletion;
static REQUEST_POWER_COMPLETE FdoSxDxCallback;
static REQUEST_POWER_COMPLETE UsbcSignalPowerCallback;
static REQUEST_POWER_COMPLETE UsbcParentWaitWakeCallback;
static REQUEST_POWER_COMPLETE PdoParentD0Callback;
static DRIVER_CANCEL PdoWaitWakeCancel;
static DRIVER_CANCEL PdoIdleCancel;
static IO_WORKITEM_ROUTINE UsbcParentIdleSubmitWorker;
static IO_WORKITEM_ROUTINE UsbcParentIdleFinishWorker;

typedef struct _USBCCGP_POWER_WAIT
{
    KEVENT Event;
    NTSTATUS Status;
} USBCCGP_POWER_WAIT, *PUSBCCGP_POWER_WAIT;

static
VOID
NTAPI
UsbcSignalPowerCallback(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ UCHAR MinorFunction,
    _In_ POWER_STATE PowerState,
    _In_opt_ PVOID Context,
    _In_ PIO_STATUS_BLOCK IoStatus)
{
    PUSBCCGP_POWER_WAIT Wait = Context;

    UNREFERENCED_PARAMETER(DeviceObject);
    UNREFERENCED_PARAMETER(MinorFunction);
    UNREFERENCED_PARAMETER(PowerState);

    Wait->Status = IoStatus->Status;
    KeSetEvent(&Wait->Event, IO_NO_INCREMENT, FALSE);
}

static
NTSTATUS
UsbcRequestFdoPowerSync(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension,
    _In_ DEVICE_POWER_STATE State)
{
    USBCCGP_POWER_WAIT Wait;
    POWER_STATE PowerState;
    NTSTATUS Status;

    KeInitializeEvent(&Wait.Event, NotificationEvent, FALSE);
    Wait.Status = STATUS_SUCCESS;
    PowerState.DeviceState = State;

    Status = PoRequestPowerIrp(FdoExtension->PhysicalDeviceObject,
                               IRP_MN_SET_POWER,
                               PowerState,
                               UsbcSignalPowerCallback,
                               &Wait,
                               NULL);
    if (Status != STATUS_PENDING)
        return Status;

    KeWaitForSingleObject(&Wait.Event, Executive, KernelMode, FALSE, NULL);
    return Wait.Status;
}

NTSTATUS
NTAPI
UsbcFdoSetD0Sync(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension)
{
    if (FdoExtension->Common.PnpState == UsbcStateRemoved ||
        FdoExtension->Common.PnpState == UsbcStateSurpriseRemoved)
    {
        return STATUS_DEVICE_NOT_CONNECTED;
    }

    UsbcCancelParentIdle(FdoExtension);
    if (FdoExtension->Common.DevicePowerState == PowerDeviceD0)
        return STATUS_SUCCESS;

    return UsbcRequestFdoPowerSync(FdoExtension, PowerDeviceD0);
}

static
NTSTATUS
UsbcPassPowerDown(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension,
    _In_ PIRP Irp)
{
    NTSTATUS Status;

    PoStartNextPowerIrp(Irp);
    IoSkipCurrentIrpStackLocation(Irp);
    Status = PoCallDriver(FdoExtension->NextDeviceObject, Irp);
    IoReleaseRemoveLock(&FdoExtension->RemoveLock, Irp);
    return Status;
}

/* Parent FDO */

static
VOID
NTAPI
FdoSxDxCallback(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ UCHAR MinorFunction,
    _In_ POWER_STATE PowerState,
    _In_opt_ PVOID Context,
    _In_ PIO_STATUS_BLOCK IoStatus)
{
    PFDO_DEVICE_EXTENSION FdoExtension = Context;
    PIRP SystemIrp = FdoExtension->PendingSystemIrp;

    UNREFERENCED_PARAMETER(DeviceObject);
    UNREFERENCED_PARAMETER(MinorFunction);
    UNREFERENCED_PARAMETER(PowerState);

    FdoExtension->PendingSystemIrp = NULL;
    PoStartNextPowerIrp(SystemIrp);
    SystemIrp->IoStatus.Status = IoStatus->Status;
    IoCompleteRequest(SystemIrp, IO_NO_INCREMENT);
    IoReleaseRemoveLock(&FdoExtension->RemoveLock, SystemIrp);
}

/** Device state the parent enters for a sleep state */
static
DEVICE_POWER_STATE
FdoMapSystemState(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension,
    _In_ SYSTEM_POWER_STATE SystemState)
{
    if (FdoExtension->WaitWakeArmed &&
        SystemState < PowerSystemMaximum &&
        FdoExtension->Capabilities.DeviceState[SystemState] != PowerDeviceUnspecified &&
        FdoExtension->Capabilities.DeviceState[SystemState] <= PowerDeviceD2)
    {
        return PowerDeviceD2;
    }

    return PowerDeviceD3;
}

static
NTSTATUS
NTAPI
FdoSystemSetPowerCompletion(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_opt_ PVOID Context)
{
    PFDO_DEVICE_EXTENSION FdoExtension = Context;
    PIO_STACK_LOCATION IoStack = IoGetCurrentIrpStackLocation(Irp);
    SYSTEM_POWER_STATE SystemState = IoStack->Parameters.Power.State.SystemState;
    POWER_STATE PowerState;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(DeviceObject);

    if (NT_SUCCESS(Irp->IoStatus.Status))
    {
        if (SystemState == PowerSystemWorking)
        {
            /* Wake the parent but do not hold up the system IRP */
            PowerState.DeviceState = PowerDeviceD0;
            PoRequestPowerIrp(FdoExtension->PhysicalDeviceObject,
                              IRP_MN_SET_POWER,
                              PowerState,
                              NULL,
                              NULL,
                              NULL);
        }
        else
        {
            PowerState.DeviceState = FdoMapSystemState(FdoExtension, SystemState);
            FdoExtension->PendingSystemIrp = Irp;
            Status = PoRequestPowerIrp(FdoExtension->PhysicalDeviceObject,
                                       IRP_MN_SET_POWER,
                                       PowerState,
                                       FdoSxDxCallback,
                                       FdoExtension,
                                       NULL);
            if (Status == STATUS_PENDING)
                return STATUS_MORE_PROCESSING_REQUIRED;

            FdoExtension->PendingSystemIrp = NULL;
            Irp->IoStatus.Status = Status;
        }
    }

    PoStartNextPowerIrp(Irp);
    IoReleaseRemoveLock(&FdoExtension->RemoveLock, Irp);
    return STATUS_CONTINUE_COMPLETION;
}

static
NTSTATUS
NTAPI
FdoDeviceD0Completion(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_opt_ PVOID Context)
{
    PFDO_DEVICE_EXTENSION FdoExtension = Context;
    PIO_STACK_LOCATION IoStack = IoGetCurrentIrpStackLocation(Irp);

    if (NT_SUCCESS(Irp->IoStatus.Status))
    {
        FdoExtension->Common.DevicePowerState = PowerDeviceD0;
        PoSetPowerState(DeviceObject, DevicePowerState, IoStack->Parameters.Power.State);
    }

    PoStartNextPowerIrp(Irp);
    IoReleaseRemoveLock(&FdoExtension->RemoveLock, Irp);
    return STATUS_CONTINUE_COMPLETION;
}

static
NTSTATUS
FdoSetPower(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp)
{
    PFDO_DEVICE_EXTENSION FdoExtension = DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION IoStack = IoGetCurrentIrpStackLocation(Irp);
    POWER_STATE State = IoStack->Parameters.Power.State;

    if (IoStack->Parameters.Power.Type == SystemPowerState)
    {
        FdoExtension->SystemPowerState = State.SystemState;
        if (State.SystemState != PowerSystemWorking)
            UsbcCancelParentIdle(FdoExtension);

        IoMarkIrpPending(Irp);
        IoCopyCurrentIrpStackLocationToNext(Irp);
        IoSetCompletionRoutine(Irp, FdoSystemSetPowerCompletion, FdoExtension, TRUE, TRUE, TRUE);
        PoCallDriver(FdoExtension->NextDeviceObject, Irp);
        return STATUS_PENDING;
    }

    if (State.DeviceState == PowerDeviceD0)
    {
        IoMarkIrpPending(Irp);
        IoCopyCurrentIrpStackLocationToNext(Irp);
        IoSetCompletionRoutine(Irp, FdoDeviceD0Completion, FdoExtension, TRUE, TRUE, TRUE);
        PoCallDriver(FdoExtension->NextDeviceObject, Irp);
        return STATUS_PENDING;
    }

    /* Going down: record the state before the hub powers the port off */
    PoSetPowerState(DeviceObject, DevicePowerState, State);
    FdoExtension->Common.DevicePowerState = State.DeviceState;
    return UsbcPassPowerDown(FdoExtension, Irp);
}

static
NTSTATUS
NTAPI
FdoWaitWakeCompletion(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_opt_ PVOID Context)
{
    PFDO_DEVICE_EXTENSION FdoExtension = Context;

    UNREFERENCED_PARAMETER(DeviceObject);

    /* A canceler that already took the IRP finishes it */
    if (InterlockedExchangePointer((PVOID *)&FdoExtension->WaitWakeIrp, NULL) == NULL &&
        InterlockedExchange(&FdoExtension->WaitWakeCancelFlag, 1) == 0)
    {
        return STATUS_MORE_PROCESSING_REQUIRED;
    }

    IoReleaseRemoveLock(&FdoExtension->RemoveLock, Irp);
    return STATUS_CONTINUE_COMPLETION;
}

static
NTSTATUS
FdoWaitWake(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension,
    _In_ PIRP Irp)
{
    FdoExtension->WaitWakeCancelFlag = 0;
    InterlockedExchangePointer((PVOID *)&FdoExtension->WaitWakeIrp, Irp);

    PoStartNextPowerIrp(Irp);
    IoCopyCurrentIrpStackLocationToNext(Irp);
    IoSetCompletionRoutine(Irp, FdoWaitWakeCompletion, FdoExtension, TRUE, TRUE, TRUE);
    return PoCallDriver(FdoExtension->NextDeviceObject, Irp);
}

VOID
NTAPI
UsbcCancelParentWaitWake(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension)
{
    PIRP Irp;

    Irp = InterlockedExchangePointer((PVOID *)&FdoExtension->WaitWakeIrp, NULL);
    if (!Irp)
        return;

    IoCancelIrp(Irp);
    if (InterlockedExchange(&FdoExtension->WaitWakeCancelFlag, 1) == 1)
    {
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        IoReleaseRemoveLock(&FdoExtension->RemoveLock, Irp);
    }
}

NTSTATUS
NTAPI
FDO_HandlePower(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp)
{
    PFDO_DEVICE_EXTENSION FdoExtension = DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION IoStack = IoGetCurrentIrpStackLocation(Irp);

    if (FdoExtension->Common.PnpState == UsbcStateNotStarted)
        return UsbcPassPowerDown(FdoExtension, Irp);

    switch (IoStack->MinorFunction)
    {
        case IRP_MN_WAIT_WAKE:
            return FdoWaitWake(FdoExtension, Irp);

        case IRP_MN_SET_POWER:
            return FdoSetPower(DeviceObject, Irp);

        case IRP_MN_QUERY_POWER:
            if (IoStack->Parameters.Power.Type == SystemPowerState &&
                IoStack->Parameters.Power.State.SystemState != PowerSystemWorking)
            {
                UsbcCancelParentIdle(FdoExtension);
            }
            return UsbcPassPowerDown(FdoExtension, Irp);

        default:
            return UsbcPassPowerDown(FdoExtension, Irp);
    }
}

/* Parent wait wake, armed while any function has a wait wake IRP */

static
VOID
UsbcCompleteAllPdoWaitWake(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension,
    _In_ NTSTATUS Status)
{
    ULONG Index;

    if (!FdoExtension->ChildPDO)
        return;

    for (Index = 0; Index < FdoExtension->FunctionCount; Index += 1)
    {
        if (FdoExtension->ChildPDO[Index])
            UsbcCompletePdoWaitWakeIrp(FdoExtension->ChildPDO[Index]->DeviceExtension, Status);
    }
}

static
VOID
NTAPI
UsbcParentWaitWakeCallback(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ UCHAR MinorFunction,
    _In_ POWER_STATE PowerState,
    _In_opt_ PVOID Context,
    _In_ PIO_STATUS_BLOCK IoStatus)
{
    PFDO_DEVICE_EXTENSION FdoExtension = Context;

    UNREFERENCED_PARAMETER(DeviceObject);
    UNREFERENCED_PARAMETER(MinorFunction);
    UNREFERENCED_PARAMETER(PowerState);

    FdoExtension->WaitWakeArmed = FALSE;
    UsbcCompleteAllPdoWaitWake(FdoExtension, IoStatus->Status);
}

VOID
NTAPI
UsbcCheckParentWaitWake(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension)
{
    PPDO_DEVICE_EXTENSION PdoExtension;
    POWER_STATE PowerState;
    ULONG Armed = 0;
    ULONG Index;
    BOOLEAN Submit = FALSE;
    BOOLEAN Cancel = FALSE;
    KIRQL OldIrql;
    NTSTATUS Status;

    KeAcquireSpinLock(&FdoExtension->Lock, &OldIrql);
    for (Index = 0; FdoExtension->ChildPDO && Index < FdoExtension->FunctionCount; Index += 1)
    {
        if (!FdoExtension->ChildPDO[Index])
            continue;

        PdoExtension = FdoExtension->ChildPDO[Index]->DeviceExtension;
        if (PdoExtension->WaitWakeIrp)
            Armed += 1;
    }

    if (Armed && !FdoExtension->WaitWakeArmed)
    {
        FdoExtension->WaitWakeArmed = TRUE;
        Submit = TRUE;
    }
    else if (!Armed && FdoExtension->WaitWakeArmed)
    {
        Cancel = TRUE;
    }
    KeReleaseSpinLock(&FdoExtension->Lock, OldIrql);

    if (Cancel)
        UsbcCancelParentWaitWake(FdoExtension);

    if (!Submit)
        return;

    PowerState.SystemState = FdoExtension->Capabilities.SystemWake;
    Status = PoRequestPowerIrp(FdoExtension->PhysicalDeviceObject,
                               IRP_MN_WAIT_WAKE,
                               PowerState,
                               UsbcParentWaitWakeCallback,
                               FdoExtension,
                               NULL);
    if (Status != STATUS_PENDING && !NT_SUCCESS(Status))
    {
        FdoExtension->WaitWakeArmed = FALSE;
        UsbcCompleteAllPdoWaitWake(FdoExtension, Status);
    }
}

/* Child PDO */

static
VOID
NTAPI
PdoWaitWakeCancel(
    _Inout_ PDEVICE_OBJECT DeviceObject,
    _Inout_ _IRQL_uses_cancel_ PIRP Irp)
{
    PPDO_DEVICE_EXTENSION PdoExtension = DeviceObject->DeviceExtension;
    PFDO_DEVICE_EXTENSION FdoExtension = PdoExtension->FDODeviceExtension;
    KIRQL OldIrql;

    IoReleaseCancelSpinLock(Irp->CancelIrql);

    KeAcquireSpinLock(&FdoExtension->Lock, &OldIrql);
    if (PdoExtension->WaitWakeIrp == Irp)
        PdoExtension->WaitWakeIrp = NULL;
    KeReleaseSpinLock(&FdoExtension->Lock, OldIrql);

    PoStartNextPowerIrp(Irp);
    UsbcCompleteIrp(FdoExtension, Irp, STATUS_CANCELLED);
    UsbcCheckParentWaitWake(FdoExtension);
}

VOID
NTAPI
UsbcCompletePdoWaitWakeIrp(
    _In_ PPDO_DEVICE_EXTENSION PdoExtension,
    _In_ NTSTATUS Status)
{
    PFDO_DEVICE_EXTENSION FdoExtension = PdoExtension->FDODeviceExtension;
    PIRP Irp;
    KIRQL OldIrql;

    KeAcquireSpinLock(&FdoExtension->Lock, &OldIrql);
    Irp = PdoExtension->WaitWakeIrp;
    if (Irp && IoSetCancelRoutine(Irp, NULL))
        PdoExtension->WaitWakeIrp = NULL;
    else
        Irp = NULL;
    KeReleaseSpinLock(&FdoExtension->Lock, OldIrql);

    if (!Irp)
        return;

    PoStartNextPowerIrp(Irp);
    UsbcCompleteIrp(FdoExtension, Irp, Status);
}

static
NTSTATUS
PdoWaitWake(
    _In_ PPDO_DEVICE_EXTENSION PdoExtension,
    _In_ PIRP Irp)
{
    PFDO_DEVICE_EXTENSION FdoExtension = PdoExtension->FDODeviceExtension;
    KIRQL OldIrql;

    if (PdoExtension->Common.PnpState != UsbcStateStarted)
        return STATUS_INVALID_DEVICE_STATE;

    if (FdoExtension->Capabilities.SystemWake <= PowerSystemWorking)
        return STATUS_NOT_SUPPORTED;

    KeAcquireSpinLock(&FdoExtension->Lock, &OldIrql);
    if (PdoExtension->WaitWakeIrp)
    {
        KeReleaseSpinLock(&FdoExtension->Lock, OldIrql);
        return STATUS_DEVICE_BUSY;
    }

    IoMarkIrpPending(Irp);
    IoSetCancelRoutine(Irp, PdoWaitWakeCancel);
    if (Irp->Cancel && IoSetCancelRoutine(Irp, NULL))
    {
        KeReleaseSpinLock(&FdoExtension->Lock, OldIrql);
        PoStartNextPowerIrp(Irp);
        UsbcCompleteIrp(FdoExtension, Irp, STATUS_CANCELLED);
        return STATUS_PENDING;
    }

    PdoExtension->WaitWakeIrp = Irp;
    KeReleaseSpinLock(&FdoExtension->Lock, OldIrql);

    UsbcCheckParentWaitWake(FdoExtension);
    return STATUS_PENDING;
}

static
VOID
NTAPI
PdoParentD0Callback(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ UCHAR MinorFunction,
    _In_ POWER_STATE PowerState,
    _In_opt_ PVOID Context,
    _In_ PIO_STATUS_BLOCK IoStatus)
{
    PIRP Irp = Context;
    PIO_STACK_LOCATION IoStack = IoGetCurrentIrpStackLocation(Irp);
    PPDO_DEVICE_EXTENSION PdoExtension = IoStack->DeviceObject->DeviceExtension;

    UNREFERENCED_PARAMETER(DeviceObject);
    UNREFERENCED_PARAMETER(MinorFunction);
    UNREFERENCED_PARAMETER(PowerState);
    UNREFERENCED_PARAMETER(IoStatus);

    /* The function enters D0 even if the parent could not */
    PdoExtension->Common.DevicePowerState = PowerDeviceD0;
    PoSetPowerState(IoStack->DeviceObject, DevicePowerState, IoStack->Parameters.Power.State);
    UsbcCompletePdoIdleIrp(PdoExtension, STATUS_SUCCESS);

    PoStartNextPowerIrp(Irp);
    UsbcCompleteIrp(PdoExtension->FDODeviceExtension, Irp, STATUS_SUCCESS);
}

static
NTSTATUS
PdoSetPower(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp)
{
    PPDO_DEVICE_EXTENSION PdoExtension = DeviceObject->DeviceExtension;
    PFDO_DEVICE_EXTENSION FdoExtension = PdoExtension->FDODeviceExtension;
    PIO_STACK_LOCATION IoStack = IoGetCurrentIrpStackLocation(Irp);
    POWER_STATE State = IoStack->Parameters.Power.State;
    POWER_STATE ParentState;
    NTSTATUS Status;

    if (IoStack->Parameters.Power.Type == SystemPowerState)
        return STATUS_SUCCESS;

    if (State.DeviceState == PowerDeviceD0)
    {
        UsbcCancelParentIdle(FdoExtension);

        if (FdoExtension->Common.DevicePowerState != PowerDeviceD0 &&
            FdoExtension->Common.PnpState == UsbcStateStarted)
        {
            IoMarkIrpPending(Irp);
            ParentState.DeviceState = PowerDeviceD0;
            Status = PoRequestPowerIrp(FdoExtension->PhysicalDeviceObject,
                                       IRP_MN_SET_POWER,
                                       ParentState,
                                       PdoParentD0Callback,
                                       Irp,
                                       NULL);
            if (Status == STATUS_PENDING)
                return STATUS_PENDING;

            PoStartNextPowerIrp(Irp);
            UsbcCompleteIrp(FdoExtension, Irp, Status);
            return STATUS_PENDING;
        }

        PdoExtension->Common.DevicePowerState = PowerDeviceD0;
        PoSetPowerState(DeviceObject, DevicePowerState, State);
        UsbcCompletePdoIdleIrp(PdoExtension, STATUS_SUCCESS);
        return STATUS_SUCCESS;
    }

    /* A wake request that cannot fire from D3 is failed before the transition */
    if (State.DeviceState == PowerDeviceD3 &&
        FdoExtension->Capabilities.DeviceWake < PowerDeviceD3)
    {
        UsbcCompletePdoWaitWakeIrp(PdoExtension, STATUS_POWER_STATE_INVALID);
    }

    PdoExtension->Common.DevicePowerState = State.DeviceState;
    PoSetPowerState(DeviceObject, DevicePowerState, State);
    UsbcCheckParentIdle(FdoExtension);
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
PDO_HandlePower(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp)
{
    PPDO_DEVICE_EXTENSION PdoExtension = DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION IoStack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS Status;

    switch (IoStack->MinorFunction)
    {
        case IRP_MN_WAIT_WAKE:
            Status = PdoWaitWake(PdoExtension, Irp);
            break;

        case IRP_MN_SET_POWER:
            Status = PdoSetPower(DeviceObject, Irp);
            break;

        case IRP_MN_QUERY_POWER:
            Status = STATUS_SUCCESS;
            break;

        default:
            Status = Irp->IoStatus.Status;
            break;
    }

    if (Status == STATUS_PENDING)
        return Status;

    PoStartNextPowerIrp(Irp);
    return UsbcCompleteIrp(PdoExtension->FDODeviceExtension, Irp, Status);
}

/* Selective suspend: the parent idles only once every function is idle */

static
BOOLEAN
UsbcQueueFdoWork(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension,
    _In_ PIO_WORKITEM_ROUTINE Routine)
{
    PIO_WORKITEM WorkItem;

    WorkItem = IoAllocateWorkItem(FdoExtension->Common.Self);
    if (!WorkItem)
        return FALSE;

    if (!NT_SUCCESS(IoAcquireRemoveLock(&FdoExtension->RemoveLock, WorkItem)))
    {
        IoFreeWorkItem(WorkItem);
        return FALSE;
    }

    IoQueueWorkItem(WorkItem, Routine, DelayedWorkQueue, WorkItem);
    return TRUE;
}

static
VOID
UsbcCompleteAllPdoIdle(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension,
    _In_ NTSTATUS Status)
{
    ULONG Index;

    if (!FdoExtension->ChildPDO)
        return;

    for (Index = 0; Index < FdoExtension->FunctionCount; Index += 1)
    {
        if (FdoExtension->ChildPDO[Index])
            UsbcCompletePdoIdleIrp(FdoExtension->ChildPDO[Index]->DeviceExtension, Status);
    }
}

/** Ends a parent idle cycle: parent back to D0, every function request completed */
static
VOID
UsbcParentIdleFinish(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension,
    _In_ NTSTATUS Status)
{
    BOOLEAN HubCycle;
    KIRQL OldIrql;

    if (FdoExtension->Common.DevicePowerState != PowerDeviceD0 &&
        FdoExtension->Common.PnpState == UsbcStateStarted)
    {
        UsbcRequestFdoPowerSync(FdoExtension, PowerDeviceD0);
    }

    KeAcquireSpinLock(&FdoExtension->Lock, &OldIrql);
    HubCycle = FdoExtension->IdleSentToHub;
    FdoExtension->IdleSentToHub = FALSE;
    FdoExtension->IdleCancelRequested = FALSE;
    FdoExtension->IdleState = UsbcIdleNone;
    KeReleaseSpinLock(&FdoExtension->Lock, OldIrql);

    if (HubCycle)
        IoReleaseRemoveLock(&FdoExtension->RemoveLock, &FdoExtension->IdleIrp);

    UsbcCompleteAllPdoIdle(FdoExtension, Status);
    KeSetEvent(&FdoExtension->IdleDoneEvent, IO_NO_INCREMENT, FALSE);
}

static
VOID
NTAPI
UsbcParentIdleFinishWorker(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_opt_ PVOID Context)
{
    PFDO_DEVICE_EXTENSION FdoExtension = DeviceObject->DeviceExtension;
    PIO_WORKITEM WorkItem = Context;

    UsbcParentIdleFinish(FdoExtension, FdoExtension->IdleFinishStatus);
    IoReleaseRemoveLock(&FdoExtension->RemoveLock, WorkItem);
    IoFreeWorkItem(WorkItem);
}

static
VOID
UsbcScheduleIdleFinish(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension,
    _In_ NTSTATUS Status)
{
    BOOLEAN HubCycle;
    KIRQL OldIrql;

    FdoExtension->IdleFinishStatus = Status;
    if (UsbcQueueFdoWork(FdoExtension, UsbcParentIdleFinishWorker))
        return;

    /* No worker: release the functions, their D0 requests wake the parent */
    KeAcquireSpinLock(&FdoExtension->Lock, &OldIrql);
    HubCycle = FdoExtension->IdleSentToHub;
    FdoExtension->IdleSentToHub = FALSE;
    FdoExtension->IdleCancelRequested = FALSE;
    FdoExtension->IdleState = UsbcIdleNone;
    KeReleaseSpinLock(&FdoExtension->Lock, OldIrql);

    if (HubCycle)
        IoReleaseRemoveLock(&FdoExtension->RemoveLock, &FdoExtension->IdleIrp);

    UsbcCompleteAllPdoIdle(FdoExtension, Status);
    KeSetEvent(&FdoExtension->IdleDoneEvent, IO_NO_INCREMENT, FALSE);
}

/** Hub callback: the functions power down, then the parent */
static
VOID
NTAPI
UsbcParentIdleCallback(
    _In_ PVOID Context)
{
    PFDO_DEVICE_EXTENSION FdoExtension = Context;
    PPDO_DEVICE_EXTENSION PdoExtension;
    PUSB_IDLE_CALLBACK_INFO Info;
    USB_IDLE_CALLBACK Callback;
    PVOID CallbackContext;
    BOOLEAN AllIdle = TRUE;
    BOOLEAN Resend;
    KIRQL OldIrql;
    ULONG Index;
    NTSTATUS Status;

    KeAcquireSpinLock(&FdoExtension->Lock, &OldIrql);
    if (FdoExtension->IdleState != UsbcIdleSubmitted || FdoExtension->IdleCancelRequested)
    {
        Resend = FdoExtension->IdleSentToHub && FdoExtension->IdleCancelRequested;
        KeReleaseSpinLock(&FdoExtension->Lock, OldIrql);
        if (Resend)
            IoCancelIrp(FdoExtension->IdleIrp);
        return;
    }
    FdoExtension->IdleState = UsbcIdleCallback;

    /* Every function must still be idle before any of them is told to power down */
    for (Index = 0; Index < FdoExtension->FunctionCount; Index += 1)
    {
        if (!FdoExtension->ChildPDO[Index])
            continue;

        PdoExtension = FdoExtension->ChildPDO[Index]->DeviceExtension;
        if (!PdoExtension->IdleIrp &&
            PdoExtension->Common.PnpState == UsbcStateStarted &&
            PdoExtension->Common.DevicePowerState == PowerDeviceD0)
        {
            AllIdle = FALSE;
            break;
        }
    }
    KeReleaseSpinLock(&FdoExtension->Lock, OldIrql);

    for (Index = 0; AllIdle && Index < FdoExtension->FunctionCount; Index += 1)
    {
        if (!FdoExtension->ChildPDO[Index])
            continue;

        PdoExtension = FdoExtension->ChildPDO[Index]->DeviceExtension;
        Callback = NULL;
        CallbackContext = NULL;

        KeAcquireSpinLock(&FdoExtension->Lock, &OldIrql);
        if (PdoExtension->IdleIrp)
        {
            Info = IoGetCurrentIrpStackLocation(PdoExtension->IdleIrp)->Parameters.DeviceIoControl.Type3InputBuffer;
            Callback = Info->IdleCallback;
            CallbackContext = Info->IdleContext;
        }
        KeReleaseSpinLock(&FdoExtension->Lock, OldIrql);

        if (Callback)
            Callback(CallbackContext);
    }

    KeAcquireSpinLock(&FdoExtension->Lock, &OldIrql);
    if (FdoExtension->IdleCancelRequested)
        AllIdle = FALSE;
    FdoExtension->IdleState = AllIdle ? UsbcIdleSuspended : UsbcIdleSubmitted;
    KeReleaseSpinLock(&FdoExtension->Lock, OldIrql);

    if (AllIdle)
    {
        Status = UsbcRequestFdoPowerSync(FdoExtension,
                                         FdoExtension->WaitWakeArmed ? PowerDeviceD2 : PowerDeviceD3);
        if (NT_SUCCESS(Status))
            return;
    }

    UsbcCancelParentIdle(FdoExtension);
}

static
NTSTATUS
NTAPI
UsbcParentIdleIrpCompletion(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_opt_ PVOID Context)
{
    PFDO_DEVICE_EXTENSION FdoExtension = Context;
    KIRQL OldIrql;

    UNREFERENCED_PARAMETER(DeviceObject);

    KeAcquireSpinLock(&FdoExtension->Lock, &OldIrql);
    FdoExtension->IdleState = UsbcIdleFinishing;
    KeReleaseSpinLock(&FdoExtension->Lock, OldIrql);

    UsbcScheduleIdleFinish(FdoExtension, Irp->IoStatus.Status);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

static
VOID
NTAPI
UsbcParentIdleSubmitWorker(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_opt_ PVOID Context)
{
    PFDO_DEVICE_EXTENSION FdoExtension = DeviceObject->DeviceExtension;
    PIO_WORKITEM WorkItem = Context;
    PIO_STACK_LOCATION IoStack;
    PIRP Irp;
    BOOLEAN Cancel;
    BOOLEAN ToHub;
    KIRQL OldIrql;

    /* The IRP lives as long as the FDO, so a late cancel never touches freed memory */
    if (!FdoExtension->IdleIrp)
        FdoExtension->IdleIrp = IoAllocateIrp(FdoExtension->NextDeviceObject->StackSize, FALSE);
    Irp = FdoExtension->IdleIrp;

    /* With nothing armed for wake there is no point asking the hub; idle right away */
    ToHub = FdoExtension->WaitWakeArmed && Irp &&
            NT_SUCCESS(IoAcquireRemoveLock(&FdoExtension->RemoveLock, &FdoExtension->IdleIrp));

    KeAcquireSpinLock(&FdoExtension->Lock, &OldIrql);
    Cancel = FdoExtension->IdleCancelRequested;
    if (!Cancel && ToHub)
        FdoExtension->IdleSentToHub = TRUE;
    if (Cancel)
        FdoExtension->IdleState = UsbcIdleFinishing;
    KeReleaseSpinLock(&FdoExtension->Lock, OldIrql);

    if (Cancel)
    {
        if (ToHub)
            IoReleaseRemoveLock(&FdoExtension->RemoveLock, &FdoExtension->IdleIrp);
        FdoExtension->IdleWorkerActive = FALSE;
        UsbcParentIdleFinish(FdoExtension, STATUS_CANCELLED);
        goto Done;
    }

    if (ToHub)
    {
        FdoExtension->IdleCallbackInfo.IdleCallback = UsbcParentIdleCallback;
        FdoExtension->IdleCallbackInfo.IdleContext = FdoExtension;

        IoReuseIrp(Irp, STATUS_NOT_SUPPORTED);
        IoStack = IoGetNextIrpStackLocation(Irp);
        IoStack->MajorFunction = IRP_MJ_INTERNAL_DEVICE_CONTROL;
        IoStack->Parameters.DeviceIoControl.IoControlCode = IOCTL_INTERNAL_USB_SUBMIT_IDLE_NOTIFICATION;
        IoStack->Parameters.DeviceIoControl.InputBufferLength = sizeof(FdoExtension->IdleCallbackInfo);
        IoStack->Parameters.DeviceIoControl.Type3InputBuffer = &FdoExtension->IdleCallbackInfo;
        IoSetCompletionRoutine(Irp, UsbcParentIdleIrpCompletion, FdoExtension, TRUE, TRUE, TRUE);

        FdoExtension->IdleWorkerActive = FALSE;
        IoCallDriver(FdoExtension->NextDeviceObject, Irp);

        /* A cancel that raced the submission */
        KeAcquireSpinLock(&FdoExtension->Lock, &OldIrql);
        Cancel = FdoExtension->IdleCancelRequested && FdoExtension->IdleSentToHub;
        KeReleaseSpinLock(&FdoExtension->Lock, OldIrql);
        if (Cancel)
            IoCancelIrp(Irp);
        goto Done;
    }

    UsbcParentIdleCallback(FdoExtension);

    KeAcquireSpinLock(&FdoExtension->Lock, &OldIrql);
    FdoExtension->IdleWorkerActive = FALSE;
    Cancel = FdoExtension->IdleCancelRequested;
    if (Cancel)
        FdoExtension->IdleState = UsbcIdleFinishing;
    KeReleaseSpinLock(&FdoExtension->Lock, OldIrql);

    if (Cancel)
        UsbcParentIdleFinish(FdoExtension, STATUS_CANCELLED);

Done:
    IoReleaseRemoveLock(&FdoExtension->RemoveLock, WorkItem);
    IoFreeWorkItem(WorkItem);
}

VOID
NTAPI
UsbcCheckParentIdle(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension)
{
    PPDO_DEVICE_EXTENSION PdoExtension;
    ULONG Pending = 0;
    ULONG Index;
    KIRQL OldIrql;

    KeAcquireSpinLock(&FdoExtension->Lock, &OldIrql);
    if (FdoExtension->IdleState != UsbcIdleNone ||
        FdoExtension->IdleDisabled ||
        FdoExtension->Common.PnpState != UsbcStateStarted ||
        FdoExtension->SystemPowerState != PowerSystemWorking ||
        FdoExtension->Common.DevicePowerState != PowerDeviceD0 ||
        !FdoExtension->ChildPDO)
    {
        KeReleaseSpinLock(&FdoExtension->Lock, OldIrql);
        return;
    }

    for (Index = 0; Index < FdoExtension->FunctionCount; Index += 1)
    {
        if (!FdoExtension->ChildPDO[Index])
            continue;

        PdoExtension = FdoExtension->ChildPDO[Index]->DeviceExtension;
        if (PdoExtension->IdleIrp)
        {
            Pending += 1;
            continue;
        }

        /* A started function still in D0 without an idle request keeps the parent awake */
        if (PdoExtension->Common.PnpState == UsbcStateStarted &&
            PdoExtension->Common.DevicePowerState == PowerDeviceD0)
        {
            KeReleaseSpinLock(&FdoExtension->Lock, OldIrql);
            return;
        }
    }

    if (Pending == 0)
    {
        KeReleaseSpinLock(&FdoExtension->Lock, OldIrql);
        return;
    }

    FdoExtension->IdleState = UsbcIdleSubmitted;
    FdoExtension->IdleCancelRequested = FALSE;
    FdoExtension->IdleWorkerActive = TRUE;
    KeClearEvent(&FdoExtension->IdleDoneEvent);
    KeReleaseSpinLock(&FdoExtension->Lock, OldIrql);

    if (!UsbcQueueFdoWork(FdoExtension, UsbcParentIdleSubmitWorker))
    {
        KeAcquireSpinLock(&FdoExtension->Lock, &OldIrql);
        FdoExtension->IdleState = UsbcIdleNone;
        FdoExtension->IdleWorkerActive = FALSE;
        KeReleaseSpinLock(&FdoExtension->Lock, OldIrql);
        KeSetEvent(&FdoExtension->IdleDoneEvent, IO_NO_INCREMENT, FALSE);
    }
}

VOID
NTAPI
UsbcCancelParentIdle(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension)
{
    PIRP Irp = NULL;
    BOOLEAN Finish = FALSE;
    KIRQL OldIrql;

    KeAcquireSpinLock(&FdoExtension->Lock, &OldIrql);
    if (FdoExtension->IdleState == UsbcIdleNone ||
        FdoExtension->IdleState == UsbcIdleFinishing ||
        FdoExtension->IdleCancelRequested)
    {
        KeReleaseSpinLock(&FdoExtension->Lock, OldIrql);
        return;
    }

    FdoExtension->IdleCancelRequested = TRUE;
    if (FdoExtension->IdleSentToHub)
    {
        Irp = FdoExtension->IdleIrp;
    }
    else if (!FdoExtension->IdleWorkerActive && FdoExtension->IdleState != UsbcIdleCallback)
    {
        FdoExtension->IdleState = UsbcIdleFinishing;
        Finish = TRUE;
    }
    KeReleaseSpinLock(&FdoExtension->Lock, OldIrql);

    /* The IRP is only freed with the FDO, so this is safe */
    if (Irp)
        IoCancelIrp(Irp);

    if (Finish)
        UsbcScheduleIdleFinish(FdoExtension, STATUS_CANCELLED);
}

VOID
NTAPI
UsbcWaitParentIdleDone(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension)
{
    KeWaitForSingleObject(&FdoExtension->IdleDoneEvent, Executive, KernelMode, FALSE, NULL);
}

static
VOID
NTAPI
PdoIdleCancel(
    _Inout_ PDEVICE_OBJECT DeviceObject,
    _Inout_ _IRQL_uses_cancel_ PIRP Irp)
{
    PPDO_DEVICE_EXTENSION PdoExtension = DeviceObject->DeviceExtension;
    PFDO_DEVICE_EXTENSION FdoExtension = PdoExtension->FDODeviceExtension;
    KIRQL OldIrql;

    IoReleaseCancelSpinLock(Irp->CancelIrql);

    KeAcquireSpinLock(&FdoExtension->Lock, &OldIrql);
    if (PdoExtension->IdleIrp == Irp)
        PdoExtension->IdleIrp = NULL;
    KeReleaseSpinLock(&FdoExtension->Lock, OldIrql);

    UsbcCompleteIrp(FdoExtension, Irp, STATUS_CANCELLED);

    /* One function needs the device again, so the whole parent resumes */
    UsbcCancelParentIdle(FdoExtension);
}

VOID
NTAPI
UsbcCompletePdoIdleIrp(
    _In_ PPDO_DEVICE_EXTENSION PdoExtension,
    _In_ NTSTATUS Status)
{
    PFDO_DEVICE_EXTENSION FdoExtension = PdoExtension->FDODeviceExtension;
    PIRP Irp;
    KIRQL OldIrql;

    KeAcquireSpinLock(&FdoExtension->Lock, &OldIrql);
    Irp = PdoExtension->IdleIrp;
    if (Irp && IoSetCancelRoutine(Irp, NULL))
        PdoExtension->IdleIrp = NULL;
    else
        Irp = NULL;
    KeReleaseSpinLock(&FdoExtension->Lock, OldIrql);

    if (Irp)
        UsbcCompleteIrp(FdoExtension, Irp, Status);
}

NTSTATUS
NTAPI
PDO_HandleIdleNotification(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp)
{
    PPDO_DEVICE_EXTENSION PdoExtension = DeviceObject->DeviceExtension;
    PFDO_DEVICE_EXTENSION FdoExtension = PdoExtension->FDODeviceExtension;
    PIO_STACK_LOCATION IoStack = IoGetCurrentIrpStackLocation(Irp);
    PUSB_IDLE_CALLBACK_INFO Info;
    KIRQL OldIrql;

    Info = IoStack->Parameters.DeviceIoControl.Type3InputBuffer;
    if (!Info || !Info->IdleCallback)
        return UsbcCompleteIrp(FdoExtension, Irp, STATUS_NO_CALLBACK_ACTIVE);

    KeAcquireSpinLock(&FdoExtension->Lock, &OldIrql);
    if (PdoExtension->IdleIrp)
    {
        KeReleaseSpinLock(&FdoExtension->Lock, OldIrql);
        return UsbcCompleteIrp(FdoExtension, Irp, STATUS_DEVICE_BUSY);
    }

    IoMarkIrpPending(Irp);
    IoSetCancelRoutine(Irp, PdoIdleCancel);
    if (Irp->Cancel && IoSetCancelRoutine(Irp, NULL))
    {
        KeReleaseSpinLock(&FdoExtension->Lock, OldIrql);
        UsbcCompleteIrp(FdoExtension, Irp, STATUS_CANCELLED);
        return STATUS_PENDING;
    }

    PdoExtension->IdleIrp = Irp;
    KeReleaseSpinLock(&FdoExtension->Lock, OldIrql);

    UsbcCheckParentIdle(FdoExtension);
    return STATUS_PENDING;
}
