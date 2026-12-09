/*
 * PROJECT:     ReactOS HID Stack
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Kernel mode client library for the Virtual HID Framework
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include <ntifs.h>
#include <vhf.h>
#include "../vhfwire.h"

#define NDEBUG
#include <debug.h>

#define VHFKM_TAG 'KfhV'

typedef struct _VHF_CLIENT VHF_CLIENT, *PVHF_CLIENT;

typedef
VOID
NTAPI
VHF_PUMP_SIGNAL(
    _In_ PVHF_CLIENT Client);

/* Lifetime of one wait/reply exchange with vhf.sys */
typedef enum _VHF_PUMP_STATE
{
    VhfPumpIdle,
    VhfPumpFailed,
    VhfPumpStopped,
    VhfPumpWaiting,
    VhfPumpSignaled,
    VhfPumpReplying
} VHF_PUMP_STATE;

/*
 * A pump keeps one wait IOCTL pending in vhf.sys. When it completes the client
 * callback runs, and the client answer goes back with the reply IOCTL, which
 * re-arms the wait.
 */
typedef struct _VHF_PUMP
{
    PVHF_CLIENT Client;
    KSPIN_LOCK Lock;
    VHF_PUMP_STATE State;
    BOOLEAN StopRequested;
    PIRP Irp;
    ULONG WaitCode;
    PVOID WaitInput;
    ULONG WaitInputLength;
    ULONG WaitOutputLength;
    PMDL WaitMdl;
    ULONG ReplyCode;
    PVOID ReplyInput;
    ULONG ReplyInputLength;
    VHF_PUMP_SIGNAL *OnSignal;
} VHF_PUMP, *PVHF_PUMP;

struct _VHF_CLIENT
{
    VHF_CONFIG Config;
    ULONG Callbacks;
    BOOLEAN Started;
    PDEVICE_OBJECT Lower;
    ULONG64 Device;
    USHORT MaxReportLength;

    VHF_PUMP ReadPump;
    ULONG64 ReadWaitInput;
    VHFW_SUBMIT_IN Submit;

    VHF_PUMP PullPump;
    ULONG64 PullWaitInput;
    VHFW_OPERATION Operation;
    VHFW_FINISH_IN Finish;
    HID_XFER_PACKET Packet;
    PUCHAR ReportBuffer;
    PVOID OperationContext;

    ULONG64 DeleteInput;
    PIRP DeleteIrp;
    KEVENT Deleted;
    LONG PumpsRunning;
    LONG DeleteWaiter;
};

static IO_COMPLETION_ROUTINE VhfPumpWaitDone;
static IO_COMPLETION_ROUTINE VhfPumpReplyDone;
static IO_COMPLETION_ROUTINE VhfClientDeleteDone;
static IO_COMPLETION_ROUTINE VhfClientSubmitDone;
static VHF_PUMP_SIGNAL VhfClientReadReady;
static VHF_PUMP_SIGNAL VhfClientOperationReady;

static
VOID
NTAPI
VhfClientFree(
    _In_ PVHF_CLIENT Client)
{
    if (Client->ReadPump.Irp)
        IoFreeIrp(Client->ReadPump.Irp);
    if (Client->PullPump.Irp)
        IoFreeIrp(Client->PullPump.Irp);
    if (Client->PullPump.WaitMdl)
        IoFreeMdl(Client->PullPump.WaitMdl);
    if (Client->ReportBuffer)
        ExFreePoolWithTag(Client->ReportBuffer, VHFKM_TAG);
    if (Client->OperationContext)
        ExFreePoolWithTag(Client->OperationContext, VHFKM_TAG);
    if (Client->DeleteIrp)
        IoFreeIrp(Client->DeleteIrp);
    if (Client->Lower)
        ObDereferenceObject(Client->Lower);

    ExFreePoolWithTag(Client, VHFKM_TAG);
}

/**
 * @brief
 * Points a reusable IRP at vhf.sys with a device control request.
 */
static
VOID
NTAPI
VhfPrepareIrp(
    _Inout_ PIRP Irp,
    _In_ ULONG IoControlCode,
    _In_opt_ PVOID Input,
    _In_ ULONG InputLength,
    _In_ ULONG OutputLength,
    _In_opt_ PMDL Mdl,
    _In_ PIO_COMPLETION_ROUTINE Done,
    _In_opt_ PVOID Context)
{
    PIO_STACK_LOCATION Stack;

    IoReuseIrp(Irp, STATUS_NOT_SUPPORTED);

    Stack = IoGetNextIrpStackLocation(Irp);
    Stack->MajorFunction = IRP_MJ_DEVICE_CONTROL;
    Stack->Parameters.DeviceIoControl.IoControlCode = IoControlCode;
    Stack->Parameters.DeviceIoControl.InputBufferLength = InputLength;
    Stack->Parameters.DeviceIoControl.OutputBufferLength = OutputLength;
    Irp->AssociatedIrp.SystemBuffer = Input;
    Irp->MdlAddress = Mdl;

    IoSetCompletionRoutine(Irp, Done, Context, TRUE, TRUE, TRUE);
}

/**
 * @brief
 * Last step of a delete: the client cleanup callback, then free or wake the waiter.
 */
static
VOID
NTAPI
VhfClientDeleteFinished(
    _In_ PVHF_CLIENT Client)
{
    if (Client->Config.EvtVhfCleanup)
        Client->Config.EvtVhfCleanup(Client->Config.VhfClientContext);

    if (InterlockedCompareExchange(&Client->DeleteWaiter, 0, 1) == 1)
        KeSetEvent(&Client->Deleted, IO_NO_INCREMENT, FALSE);
    else
        VhfClientFree(Client);
}

static
NTSTATUS
NTAPI
VhfClientDeleteDone(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_reads_opt_(_Inexpressible_("varies")) PVOID Context)
{
    UNREFERENCED_PARAMETER(DeviceObject);

    if (!NT_SUCCESS(Irp->IoStatus.Status))
        DPRINT1("vhf delete failed 0x%08lx\n", Irp->IoStatus.Status);

    VhfClientDeleteFinished(Context);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

static
VOID
NTAPI
VhfClientSendDelete(
    _In_ PVHF_CLIENT Client)
{
    VhfPrepareIrp(Client->DeleteIrp,
                  IOCTL_VHFW_DELETE,
                  &Client->DeleteInput,
                  sizeof(Client->DeleteInput),
                  0,
                  NULL,
                  VhfClientDeleteDone,
                  Client);

    IoCallDriver(Client->Lower, Client->DeleteIrp);
}

/**
 * @brief
 * Both pumps report here once; the second one tears the device down.
 */
static
VOID
NTAPI
VhfClientPumpStopped(
    _In_ PVHF_CLIENT Client)
{
    if (InterlockedDecrement(&Client->PumpsRunning) == 0)
        VhfClientSendDelete(Client);
}

static
VOID
NTAPI
VhfPumpSendWait(
    _In_ PVHF_PUMP Pump)
{
    VhfPrepareIrp(Pump->Irp,
                  Pump->WaitCode,
                  Pump->WaitInput,
                  Pump->WaitInputLength,
                  Pump->WaitOutputLength,
                  Pump->WaitMdl,
                  VhfPumpWaitDone,
                  Pump);

    IoCallDriver(Pump->Client->Lower, Pump->Irp);
}

static
NTSTATUS
NTAPI
VhfPumpWaitDone(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_reads_opt_(_Inexpressible_("varies")) PVOID Context)
{
    PVHF_PUMP Pump = Context;
    BOOLEAN Stopped = FALSE;
    BOOLEAN Signal = FALSE;
    KIRQL OldIrql;

    UNREFERENCED_PARAMETER(DeviceObject);

    KeAcquireSpinLock(&Pump->Lock, &OldIrql);
    if (Pump->StopRequested)
    {
        Pump->State = VhfPumpStopped;
        Stopped = TRUE;
    }
    else if (NT_SUCCESS(Irp->IoStatus.Status))
    {
        Pump->State = VhfPumpSignaled;
        Signal = TRUE;
    }
    else
    {
        DPRINT1("vhf wait 0x%lx failed 0x%08lx\n", Pump->WaitCode, Irp->IoStatus.Status);
        Pump->State = VhfPumpFailed;
    }
    KeReleaseSpinLock(&Pump->Lock, OldIrql);

    if (Stopped)
        VhfClientPumpStopped(Pump->Client);
    if (Signal)
        Pump->OnSignal(Pump->Client);

    return STATUS_MORE_PROCESSING_REQUIRED;
}

static
NTSTATUS
NTAPI
VhfPumpReplyDone(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_reads_opt_(_Inexpressible_("varies")) PVOID Context)
{
    PVHF_PUMP Pump = Context;
    BOOLEAN Stopped = FALSE;
    BOOLEAN Rearm = FALSE;
    KIRQL OldIrql;

    UNREFERENCED_PARAMETER(DeviceObject);

    KeAcquireSpinLock(&Pump->Lock, &OldIrql);
    if (Pump->StopRequested)
    {
        Pump->State = VhfPumpStopped;
        Stopped = TRUE;
    }
    else if (NT_SUCCESS(Irp->IoStatus.Status))
    {
        Pump->State = VhfPumpWaiting;
        Rearm = TRUE;
    }
    else
    {
        DPRINT1("vhf reply 0x%lx failed 0x%08lx\n", Pump->ReplyCode, Irp->IoStatus.Status);
        Pump->State = VhfPumpFailed;
    }
    KeReleaseSpinLock(&Pump->Lock, OldIrql);

    if (Stopped)
        VhfClientPumpStopped(Pump->Client);
    if (Rearm)
        VhfPumpSendWait(Pump);

    return STATUS_MORE_PROCESSING_REQUIRED;
}

static
VOID
NTAPI
VhfPumpStart(
    _In_ PVHF_PUMP Pump)
{
    KIRQL OldIrql;

    KeAcquireSpinLock(&Pump->Lock, &OldIrql);
    Pump->State = VhfPumpWaiting;
    KeReleaseSpinLock(&Pump->Lock, OldIrql);

    VhfPumpSendWait(Pump);
}

/**
 * @brief
 * Sends the client answer. Only valid between a signal and the reply.
 */
static
NTSTATUS
NTAPI
VhfPumpReply(
    _In_ PVHF_PUMP Pump)
{
    KIRQL OldIrql;

    KeAcquireSpinLock(&Pump->Lock, &OldIrql);
    if (Pump->State != VhfPumpSignaled)
    {
        KeReleaseSpinLock(&Pump->Lock, OldIrql);
        return STATUS_INVALID_DEVICE_STATE;
    }
    Pump->State = VhfPumpReplying;
    KeReleaseSpinLock(&Pump->Lock, OldIrql);

    VhfPrepareIrp(Pump->Irp,
                  Pump->ReplyCode,
                  Pump->ReplyInput,
                  Pump->ReplyInputLength,
                  0,
                  NULL,
                  VhfPumpReplyDone,
                  Pump);

    return IoCallDriver(Pump->Client->Lower, Pump->Irp);
}

/**
 * @brief
 * An outstanding wait is cancelled and a reply in flight finishes first; the
 * completion routine then reports the stop.
 */
static
VOID
NTAPI
VhfPumpStop(
    _In_ PVHF_PUMP Pump)
{
    BOOLEAN Cancel = FALSE;
    BOOLEAN StoppedNow = FALSE;
    KIRQL OldIrql;

    KeAcquireSpinLock(&Pump->Lock, &OldIrql);
    switch (Pump->State)
    {
        case VhfPumpWaiting:
            Pump->StopRequested = TRUE;
            Cancel = TRUE;
            break;

        case VhfPumpReplying:
            Pump->StopRequested = TRUE;
            break;

        default:
            Pump->State = VhfPumpStopped;
            StoppedNow = TRUE;
            break;
    }
    KeReleaseSpinLock(&Pump->Lock, OldIrql);

    if (Cancel)
        IoCancelIrp(Pump->Irp);
    if (StoppedNow)
        VhfClientPumpStopped(Pump->Client);
}

static
VOID
NTAPI
VhfClientReadReady(
    _In_ PVHF_CLIENT Client)
{
    Client->Config.EvtVhfReadyForNextReadReport(Client->Config.VhfClientContext);
}

static
VOID
NTAPI
VhfClientOperationReady(
    _In_ PVHF_CLIENT Client)
{
    PEVT_VHF_ASYNC_OPERATION Callback;

    switch (Client->Operation.Type)
    {
        case VHFW_OP_WRITE_REPORT:
            Callback = Client->Config.EvtVhfAsyncOperationWriteReport;
            break;
        case VHFW_OP_GET_FEATURE:
            Callback = Client->Config.EvtVhfAsyncOperationGetFeature;
            break;
        case VHFW_OP_SET_FEATURE:
            Callback = Client->Config.EvtVhfAsyncOperationSetFeature;
            break;
        case VHFW_OP_GET_INPUT_REPORT:
            Callback = Client->Config.EvtVhfAsyncOperationGetInputReport;
            break;
        default:
            DPRINT1("Unknown vhf operation type 0x%lx\n", Client->Operation.Type);
            return;
    }

    Client->Packet.reportBuffer = Client->Operation.Report.Buffer;
    Client->Packet.reportBufferLen = Client->Operation.Report.Length;
    Client->Packet.reportId = Client->Operation.Report.ReportId;

    if (Client->OperationContext)
        RtlZeroMemory(Client->OperationContext, Client->Config.OperationContextSize);

    Callback(Client->Config.VhfClientContext,
             &Client->PullPump,
             Client->OperationContext,
             &Client->Packet);
}

/**
 * @brief
 * Without a ready callback every report goes out on its own IRP.
 */
static
NTSTATUS
NTAPI
VhfClientSubmitDone(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_reads_opt_(_Inexpressible_("varies")) PVOID Context)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    UNREFERENCED_PARAMETER(Context);

    IoFreeIrp(Irp);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

static
NTSTATUS
NTAPI
VhfClientSubmitOnce(
    _In_ PVHF_CLIENT Client)
{
    PIO_STACK_LOCATION Stack;
    PIRP Irp;

    Irp = IoAllocateIrp(Client->Config.DeviceObject->StackSize, FALSE);
    if (!Irp)
        return STATUS_INSUFFICIENT_RESOURCES;

    Stack = IoGetNextIrpStackLocation(Irp);
    Stack->MajorFunction = IRP_MJ_DEVICE_CONTROL;
    Stack->Parameters.DeviceIoControl.IoControlCode = IOCTL_VHFW_SUBMIT_REPORT;
    Stack->Parameters.DeviceIoControl.InputBufferLength = sizeof(Client->Submit);
    Irp->AssociatedIrp.SystemBuffer = &Client->Submit;
    IoSetCompletionRoutine(Irp, VhfClientSubmitDone, NULL, TRUE, TRUE, TRUE);

    return IoCallDriver(Client->Lower, Irp);
}

/**
 * @brief
 * Sets up the pump that waits for a free read slot.
 */
static
NTSTATUS
NTAPI
VhfClientInitReadPump(
    _Inout_ PVHF_CLIENT Client)
{
    PVHF_PUMP Pump = &Client->ReadPump;

    Pump->Client = Client;
    KeInitializeSpinLock(&Pump->Lock);

    if (!(Client->Callbacks & VHFW_CB_READ_READY))
    {
        Pump->State = VhfPumpStopped;
        return STATUS_SUCCESS;
    }

    Client->ReadWaitInput = Client->Device;
    Client->Submit.Device = Client->Device;

    Pump->Irp = IoAllocateIrp(Client->Config.DeviceObject->StackSize, FALSE);
    if (!Pump->Irp)
        return STATUS_INSUFFICIENT_RESOURCES;

    Pump->State = VhfPumpIdle;
    Pump->WaitCode = IOCTL_VHFW_WAIT_READ_SLOT;
    Pump->WaitInput = &Client->ReadWaitInput;
    Pump->WaitInputLength = sizeof(Client->ReadWaitInput);
    Pump->ReplyCode = IOCTL_VHFW_SUBMIT_REPORT;
    Pump->ReplyInput = &Client->Submit;
    Pump->ReplyInputLength = sizeof(Client->Submit);
    Pump->OnSignal = VhfClientReadReady;
    return STATUS_SUCCESS;
}

/**
 * @brief
 * Sets up the pump that pulls write, feature and input report requests.
 */
static
NTSTATUS
NTAPI
VhfClientInitPullPump(
    _Inout_ PVHF_CLIENT Client)
{
    PVHF_PUMP Pump = &Client->PullPump;

    Pump->Client = Client;
    KeInitializeSpinLock(&Pump->Lock);

    if (!(Client->Callbacks & VHFW_OP_ALL))
    {
        Pump->State = VhfPumpStopped;
        return STATUS_SUCCESS;
    }

    Client->PullWaitInput = Client->Device;
    Client->Finish.Device = Client->Device;

    Client->ReportBuffer = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                           max(Client->MaxReportLength, 1),
                                           VHFKM_TAG);
    if (!Client->ReportBuffer)
        return STATUS_INSUFFICIENT_RESOURCES;

    if (Client->Config.OperationContextSize)
    {
        Client->OperationContext = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                                   Client->Config.OperationContextSize,
                                                   VHFKM_TAG);
        if (!Client->OperationContext)
            return STATUS_INSUFFICIENT_RESOURCES;
    }

    Client->Operation.Report.Length = Client->MaxReportLength;
    Client->Operation.Report.Buffer = Client->ReportBuffer;

    Pump->Irp = IoAllocateIrp(Client->Config.DeviceObject->StackSize, FALSE);
    if (!Pump->Irp)
        return STATUS_INSUFFICIENT_RESOURCES;

    Pump->WaitMdl = IoAllocateMdl(&Client->Operation, sizeof(Client->Operation), FALSE, FALSE, NULL);
    if (!Pump->WaitMdl)
        return STATUS_INSUFFICIENT_RESOURCES;
    MmBuildMdlForNonPagedPool(Pump->WaitMdl);

    Pump->State = VhfPumpIdle;
    Pump->WaitCode = IOCTL_VHFW_WAIT_OPERATION;
    Pump->WaitInput = &Client->PullWaitInput;
    Pump->WaitInputLength = sizeof(Client->PullWaitInput);
    Pump->WaitOutputLength = sizeof(Client->Operation);
    Pump->ReplyCode = IOCTL_VHFW_FINISH_OPERATION;
    Pump->ReplyInput = &Client->Finish;
    Pump->ReplyInputLength = sizeof(Client->Finish);
    Pump->OnSignal = VhfClientOperationReady;
    return STATUS_SUCCESS;
}

/**
 * @brief
 * Asks vhf.sys for the child device and waits for the answer.
 */
static
NTSTATUS
NTAPI
VhfClientCreateChild(
    _Inout_ PVHF_CLIENT Client)
{
    PVHF_CONFIG Config = &Client->Config;
    PVHFW_CREATE_IN Input;
    VHFW_CREATE_OUT Output;
    IO_STATUS_BLOCK IoStatus;
    KEVENT Event;
    NTSTATUS Status;
    PIRP Irp;

    Input = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*Input), VHFKM_TAG);
    if (!Input)
        return STATUS_INSUFFICIENT_RESOURCES;

    Input->VendorID = Config->VendorID;
    Input->ProductID = Config->ProductID;
    Input->VersionNumber = Config->VersionNumber;
    Input->ContainerID = Config->ContainerID;
    Input->Callbacks = Client->Callbacks;
    Input->ReportDescriptorLength = Config->ReportDescriptorLength;
    Input->ReportDescriptor = Config->ReportDescriptor;
    Input->InstanceIDLength = Config->InstanceIDLength;
    Input->InstanceID = Config->InstanceID;
    Input->HardwareIDsLength = Config->HardwareIDsLength;
    Input->HardwareIDs = Config->HardwareIDs;

    RtlZeroMemory(&Output, sizeof(Output));
    KeInitializeEvent(&Event, NotificationEvent, FALSE);

    Irp = IoBuildDeviceIoControlRequest(IOCTL_VHFW_CREATE,
                                        Client->Lower,
                                        Input,
                                        sizeof(*Input),
                                        &Output,
                                        sizeof(Output),
                                        FALSE,
                                        &Event,
                                        &IoStatus);
    if (!Irp)
    {
        ExFreePoolWithTag(Input, VHFKM_TAG);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Irp->IoStatus.Status = STATUS_NOT_SUPPORTED;
    Irp->IoStatus.Information = 0;

    Status = IoCallDriver(Client->Lower, Irp);
    if (Status == STATUS_PENDING)
    {
        KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
        Status = IoStatus.Status;
    }

    ExFreePoolWithTag(Input, VHFKM_TAG);

    if (!NT_SUCCESS(Status))
    {
        DPRINT1("vhf create failed 0x%08lx\n", Status);
        return Status;
    }

    Client->Device = Output.Device;
    Client->DeleteInput = Output.Device;
    Client->MaxReportLength = Output.MaxReportLength;
    return STATUS_SUCCESS;
}

_IRQL_requires_(PASSIVE_LEVEL)
_Must_inspect_result_
NTSTATUS
VhfCreate(
    _In_ PVHF_CONFIG VhfConfig,
    _Out_ VHFHANDLE *VhfHandle)
{
    PVHF_CLIENT Client;
    NTSTATUS Status;

    PAGED_CODE();

    *VhfHandle = NULL;

    Client = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*Client), VHFKM_TAG);
    if (!Client)
        return STATUS_INSUFFICIENT_RESOURCES;

    KeInitializeEvent(&Client->Deleted, NotificationEvent, FALSE);
    RtlCopyMemory(&Client->Config, VhfConfig, sizeof(Client->Config));

    if (Client->Config.EvtVhfReadyForNextReadReport)
        Client->Callbacks |= VHFW_CB_READ_READY;
    if (Client->Config.EvtVhfAsyncOperationWriteReport)
        Client->Callbacks |= VHFW_OP_WRITE_REPORT;
    if (Client->Config.EvtVhfAsyncOperationGetFeature)
        Client->Callbacks |= VHFW_OP_GET_FEATURE;
    if (Client->Config.EvtVhfAsyncOperationSetFeature)
        Client->Callbacks |= VHFW_OP_SET_FEATURE;
    if (Client->Config.EvtVhfAsyncOperationGetInputReport)
        Client->Callbacks |= VHFW_OP_GET_INPUT_REPORT;

    /* vhf.sys is the lower filter under the source driver */
    Client->Lower = IoGetLowerDeviceObject(Client->Config.DeviceObject);
    if (!Client->Lower)
    {
        DPRINT1("No vhf device below the source driver\n");
        VhfClientFree(Client);
        return STATUS_INVALID_PARAMETER;
    }

    Client->DeleteIrp = IoAllocateIrp(Client->Config.DeviceObject->StackSize, FALSE);
    if (!Client->DeleteIrp)
    {
        VhfClientFree(Client);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Status = VhfClientCreateChild(Client);
    if (!NT_SUCCESS(Status))
    {
        VhfClientFree(Client);
        return Status;
    }

    Status = VhfClientInitReadPump(Client);
    if (NT_SUCCESS(Status))
        Status = VhfClientInitPullPump(Client);

    if (!NT_SUCCESS(Status))
    {
        /* The child exists by now, so take it down the normal way */
        VhfDelete(Client, TRUE);
        return Status;
    }

    *VhfHandle = Client;
    return STATUS_SUCCESS;
}

_IRQL_requires_max_(DISPATCH_LEVEL)
_Must_inspect_result_
NTSTATUS
VhfStart(
    _In_ VHFHANDLE VhfHandle)
{
    PVHF_CLIENT Client = VhfHandle;

    if (Client->Started)
    {
        DPRINT("VhfStart called twice\n");
        return STATUS_SUCCESS;
    }

    if (Client->Callbacks & VHFW_CB_READ_READY)
        VhfPumpStart(&Client->ReadPump);
    if (Client->Callbacks & VHFW_OP_ALL)
        VhfPumpStart(&Client->PullPump);

    Client->Started = TRUE;
    return STATUS_SUCCESS;
}

_When_(Wait == TRUE, _IRQL_requires_(PASSIVE_LEVEL))
_When_(Wait == FALSE, _IRQL_requires_max_(DISPATCH_LEVEL))
VOID
VhfDelete(
    _In_ VHFHANDLE VhfHandle,
    _In_ BOOLEAN Wait)
{
    PVHF_CLIENT Client = VhfHandle;
    BOOLEAN Waiting = FALSE;

    if (Wait)
    {
        if (KeGetCurrentIrql() == PASSIVE_LEVEL)
        {
            Waiting = TRUE;
            InterlockedExchange(&Client->DeleteWaiter, 1);
        }
        else
        {
            DPRINT1("VhfDelete wait ignored at IRQL %u\n", KeGetCurrentIrql());
        }
    }

    if (Client->Started)
    {
        InterlockedExchange(&Client->PumpsRunning, 2);
        VhfPumpStop(&Client->ReadPump);
        VhfPumpStop(&Client->PullPump);
    }
    else
    {
        VhfClientSendDelete(Client);
    }

    if (Waiting)
    {
        KeWaitForSingleObject(&Client->Deleted, Executive, KernelMode, FALSE, NULL);
        VhfClientFree(Client);
    }
}

_IRQL_requires_max_(DISPATCH_LEVEL)
_Must_inspect_result_
NTSTATUS
VhfReadReportSubmit(
    _In_ VHFHANDLE VhfHandle,
    _In_ PHID_XFER_PACKET HidTransferPacket)
{
    PVHF_CLIENT Client = VhfHandle;
    NTSTATUS Status;

    Client->Submit.Device = Client->Device;
    Client->Submit.Report.ReportId = HidTransferPacket->reportId;
    Client->Submit.Report.Length = HidTransferPacket->reportBufferLen;
    Client->Submit.Report.Buffer = HidTransferPacket->reportBuffer;

    if (Client->Callbacks & VHFW_CB_READ_READY)
        Status = VhfPumpReply(&Client->ReadPump);
    else
        Status = VhfClientSubmitOnce(Client);

    return (Status == STATUS_PENDING) ? STATUS_SUCCESS : Status;
}

_IRQL_requires_max_(DISPATCH_LEVEL)
NTSTATUS
VhfAsyncOperationComplete(
    _In_ VHFOPERATIONHANDLE VhfOperationHandle,
    _In_ NTSTATUS CompletionStatus)
{
    PVHF_CLIENT Client = ((PVHF_PUMP)VhfOperationHandle)->Client;
    VHFW_REPORT Report = Client->Operation.Report;

    /* The answer describes the report vhf.sys asked about; the wait buffer is rearmed */
    Client->Finish.Operation = Client->Operation.Operation;
    Client->Operation.Report.Length = Client->MaxReportLength;
    Client->Operation.Report.Buffer = Client->ReportBuffer;
    Client->Finish.Report = Report;
    Client->Finish.Status = CompletionStatus;

    return VhfPumpReply(&Client->PullPump);
}
