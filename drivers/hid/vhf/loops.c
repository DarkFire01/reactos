/*
 * PROJECT:     ReactOS HID Stack
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Virtual HID Framework driver, report and operation exchange with the client
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "vhf.h"

#define NDEBUG
#include <debug.h>

static EVT_WDF_IO_QUEUE_STATE VhfReadLoopEvtReady;
static EVT_WDF_REQUEST_CANCEL VhfReadLoopEvtWaiterCancel;
static EVT_WDF_IO_QUEUE_STATE VhfPullLoopEvtReady;
static EVT_WDF_REQUEST_CANCEL VhfPullLoopEvtWaiterCancel;
static EVT_WDF_REQUEST_CANCEL VhfPullLoopEvtHidCancel;

/**
 * @brief
 * Copies client bytes, going through a probe when the request came from user mode.
 */
static
NTSTATUS
NTAPI
VhfCopyFromClient(
    _In_ WDFREQUEST Request,
    _Out_writes_bytes_(Length) PVOID Destination,
    _In_ PVOID Source,
    _In_ ULONG Length)
{
    NTSTATUS Status = STATUS_SUCCESS;

    if (WdfRequestGetRequestorMode(Request) == KernelMode)
    {
        RtlCopyMemory(Destination, Source, Length);
        return STATUS_SUCCESS;
    }

    _SEH2_TRY
    {
        ProbeForRead(Source, Length, sizeof(UCHAR));
        RtlCopyMemory(Destination, Source, Length);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    return Status;
}

static
VOID
NTAPI
VhfReleaseWaiterMdl(
    _In_ WDFREQUEST Request)
{
    PVHF_WAITER Waiter = VhfWaiterGet(Request);

    if (!Waiter->Mdl)
        return;

    MmUnlockPages(Waiter->Mdl);
    IoFreeMdl(Waiter->Mdl);
    Waiter->Mdl = NULL;
}

NTSTATUS
NTAPI
VhfReadLoopInit(
    _Inout_ PVHF_READ_LOOP Loop,
    _In_ WDFDEVICE Child,
    _In_ USHORT MaxLength)
{
    WDF_IO_QUEUE_CONFIG Config;
    NTSTATUS Status;

    Loop->MaxLength = MaxLength;
    Loop->Staging = ExAllocatePool2(POOL_FLAG_NON_PAGED, max(MaxLength, 1), VHF_TAG);
    if (!Loop->Staging)
        return STATUS_INSUFFICIENT_RESOURCES;

    KeInitializeSpinLock(&Loop->Lock);

    WDF_IO_QUEUE_CONFIG_INIT(&Config, WdfIoQueueDispatchManual);
    Status = WdfIoQueueCreate(Child, &Config, WDF_NO_OBJECT_ATTRIBUTES, &Loop->Queue);
    if (!NT_SUCCESS(Status))
        return Status;

    return WdfIoQueueReadyNotify(Loop->Queue, VhfReadLoopEvtReady, Loop);
}

/**
 * @brief
 * Hands the staged report to the oldest hidclass read and lets the client send
 * the next one. Called with the loop lock held; drops it.
 */
static
VOID
NTAPI
VhfReadLoopDeliverLocked(
    _Inout_ PVHF_READ_LOOP Loop,
    _In_ KIRQL OldIrql)
{
    WDFREQUEST Read = NULL;
    WDFREQUEST Waiter = NULL;
    PVHF_HID_REQUEST Hid;

    if (NT_SUCCESS(WdfIoQueueRetrieveNextRequest(Loop->Queue, &Read)))
    {
        Hid = VhfHidRequestGet(Read);
        RtlCopyMemory(Hid->ReadBuffer, Loop->Staging, Loop->StagedLength);
        WdfRequestSetInformation(Read, Loop->StagedLength);
        Loop->Staged = FALSE;

        if (Loop->Waiter && NT_SUCCESS(WdfRequestUnmarkCancelable(Loop->Waiter)))
        {
            Waiter = Loop->Waiter;
            Loop->Waiter = NULL;
        }
    }
    else
    {
        Read = NULL;
    }

    KeReleaseSpinLock(&Loop->Lock, OldIrql);

    if (Read)
        WdfRequestComplete(Read, STATUS_SUCCESS);
    if (Waiter)
        WdfRequestComplete(Waiter, STATUS_SUCCESS);
}

static
VOID
NTAPI
VhfReadLoopEvtReady(
    _In_ WDFQUEUE Queue,
    _In_ WDFCONTEXT Context)
{
    PVHF_READ_LOOP Loop = Context;
    KIRQL OldIrql;

    UNREFERENCED_PARAMETER(Queue);

    KeAcquireSpinLock(&Loop->Lock, &OldIrql);
    if (Loop->Staged)
        VhfReadLoopDeliverLocked(Loop, OldIrql);
    else
        KeReleaseSpinLock(&Loop->Lock, OldIrql);
}

static
VOID
NTAPI
VhfReadLoopEvtWaiterCancel(
    _In_ WDFREQUEST Request)
{
    PVHF_READ_LOOP Loop = VhfWaiterGet(Request)->Loop;
    KIRQL OldIrql;

    KeAcquireSpinLock(&Loop->Lock, &OldIrql);
    if (Loop->Waiter == Request)
        Loop->Waiter = NULL;
    KeReleaseSpinLock(&Loop->Lock, OldIrql);

    WdfRequestComplete(Request, STATUS_CANCELLED);
}

/**
 * @brief
 * hidclass read: the buffer must fit the longest input report.
 */
NTSTATUS
NTAPI
VhfReadLoopHidRead(
    _In_ PVHF_READ_LOOP Loop,
    _In_ WDFREQUEST Request)
{
    PVHF_HID_REQUEST Hid = VhfHidRequestGet(Request);
    NTSTATUS Status;

    Status = WdfRequestRetrieveOutputBuffer(Request, Loop->MaxLength, &Hid->ReadBuffer, &Hid->ReadLength);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = WdfRequestForwardToIoQueue(Request, Loop->Queue);
    return NT_SUCCESS(Status) ? STATUS_PENDING : Status;
}

/**
 * @brief
 * Client asks when it may submit. While a report is still staged the request waits.
 */
NTSTATUS
NTAPI
VhfReadLoopWait(
    _In_ PVHF_READ_LOOP Loop,
    _In_ WDFREQUEST Request)
{
    NTSTATUS Status = STATUS_SUCCESS;
    KIRQL OldIrql;

    KeAcquireSpinLock(&Loop->Lock, &OldIrql);
    if (Loop->Closing)
    {
        Status = STATUS_DEVICE_DOES_NOT_EXIST;
    }
    else if (Loop->Staged)
    {
        VhfWaiterGet(Request)->Loop = Loop;
        Status = WdfRequestMarkCancelableEx(Request, VhfReadLoopEvtWaiterCancel);
        if (NT_SUCCESS(Status))
        {
            Loop->Waiter = Request;
            Status = STATUS_PENDING;
        }
    }
    KeReleaseSpinLock(&Loop->Lock, OldIrql);

    return Status;
}

/**
 * @brief
 * Client input report. A report nobody has read yet is replaced.
 */
NTSTATUS
NTAPI
VhfReadLoopSubmit(
    _In_ PVHF_READ_LOOP Loop,
    _In_ WDFREQUEST Request,
    _In_ PVHFW_SUBMIT_IN Input)
{
    ULONG Length = Input->Report.Length;
    PVOID Source;
    NTSTATUS Status;
    KIRQL OldIrql;

    KeAcquireSpinLock(&Loop->Lock, &OldIrql);
    if (Loop->Closing)
        Status = STATUS_DEVICE_DOES_NOT_EXIST;
    else if (Length > Loop->MaxLength)
        Status = STATUS_INVALID_PARAMETER;
    else
        Status = STATUS_SUCCESS;
    KeReleaseSpinLock(&Loop->Lock, OldIrql);

    if (!NT_SUCCESS(Status))
        return Status;

    Source = VHFW_USER_PTR(WdfRequestIsFrom32BitProcess(Request), Input->Report.Buffer);
    Status = VhfCopyFromClient(Request, Loop->Staging, Source, Length);
    if (!NT_SUCCESS(Status))
        return Status;

    KeAcquireSpinLock(&Loop->Lock, &OldIrql);
    if (Loop->Staged)
        DPRINT("Replacing an unread input report\n");
    Loop->Staged = TRUE;
    Loop->StagedLength = Length;
    VhfReadLoopDeliverLocked(Loop, OldIrql);
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
VhfPullLoopInit(
    _Inout_ PVHF_PULL_LOOP Loop,
    _In_ WDFDEVICE Child,
    _In_ ULONG Supported,
    _In_ USHORT MaxLength)
{
    WDF_IO_QUEUE_CONFIG Config;
    NTSTATUS Status;

    Loop->Supported = Supported;
    Loop->MaxLength = MaxLength;
    KeInitializeSpinLock(&Loop->Lock);

    if (!(Supported & VHFW_OP_ALL))
        return STATUS_SUCCESS;

    WDF_IO_QUEUE_CONFIG_INIT(&Config, WdfIoQueueDispatchManual);
    Config.EvtIoStop = VhfPullLoopEvtIoStop;
    Status = WdfIoQueueCreate(Child, &Config, WDF_NO_OBJECT_ATTRIBUTES, &Loop->Queue);
    if (!NT_SUCCESS(Status))
        return Status;

    return WdfIoQueueReadyNotify(Loop->Queue, VhfPullLoopEvtReady, Loop);
}

/**
 * @brief
 * Describes a hidclass request to the client. Outgoing report bytes are copied
 * into the client buffer; reads are capped at the longest report.
 */
static
VOID
NTAPI
VhfPullLoopDescribe(
    _In_ WDFREQUEST HidRequest,
    _In_ PVHF_WAITER Waiter,
    _Inout_ PVHFW_OPERATION Operation)
{
    PVHF_HID_REQUEST Hid = VhfHidRequestGet(HidRequest);
    PHID_XFER_PACKET Packet = Hid->Packet;

    Operation->Operation = (ULONG64)(ULONG_PTR)HidRequest;
    Operation->Type = Hid->Type;
    Operation->Report.ReportId = Packet->reportId;
    Operation->Report.Length = Packet->reportBufferLen;

    switch (Hid->Type)
    {
        case VHFW_OP_WRITE_REPORT:
        case VHFW_OP_SET_FEATURE:
            if (Packet->reportBufferLen <= Waiter->BufferLength)
                RtlCopyMemory(Waiter->Buffer, Packet->reportBuffer, Packet->reportBufferLen);
            break;

        case VHFW_OP_GET_FEATURE:
        case VHFW_OP_GET_INPUT_REPORT:
            if (Operation->Report.Length > Hid->Loop->MaxLength)
                Operation->Report.Length = Hid->Loop->MaxLength;
            break;
    }
}

/**
 * @brief
 * A new hidclass request arrived; give it to a parked client wait if there is one.
 */
static
VOID
NTAPI
VhfPullLoopEvtReady(
    _In_ WDFQUEUE Queue,
    _In_ WDFCONTEXT Context)
{
    PVHF_PULL_LOOP Loop = Context;
    PVHFW_OPERATION Operation;
    WDFREQUEST Done = NULL;
    WDFREQUEST Rejected = NULL;
    WDFREQUEST Waiter;
    WDFREQUEST Hid;
    NTSTATUS DoneStatus = STATUS_SUCCESS;
    NTSTATUS RejectStatus = STATUS_SUCCESS;
    NTSTATUS Status;
    KIRQL OldIrql;

    UNREFERENCED_PARAMETER(Queue);

    KeAcquireSpinLock(&Loop->Lock, &OldIrql);
    Waiter = Loop->Waiter;
    if (!Waiter || !NT_SUCCESS(WdfRequestUnmarkCancelable(Waiter)))
    {
        KeReleaseSpinLock(&Loop->Lock, OldIrql);
        return;
    }

    Status = WdfIoQueueRetrieveNextRequest(Loop->Queue, &Hid);
    if (NT_SUCCESS(Status))
    {
        WdfRequestRetrieveOutputBuffer(Waiter, sizeof(*Operation), (PVOID *)&Operation, NULL);
        VhfPullLoopDescribe(Hid, VhfWaiterGet(Waiter), Operation);

        Status = WdfRequestMarkCancelableEx(Hid, VhfPullLoopEvtHidCancel);
        if (NT_SUCCESS(Status))
        {
            Loop->Waiter = NULL;
            Loop->Active = Hid;
            Done = Waiter;
            goto Unlock;
        }

        Rejected = Hid;
        RejectStatus = Status;
    }

    /* Nothing to hand over, so the wait goes back to being cancelable */
    Status = WdfRequestMarkCancelableEx(Waiter, VhfPullLoopEvtWaiterCancel);
    if (!NT_SUCCESS(Status))
    {
        Loop->Waiter = NULL;
        Done = Waiter;
        DoneStatus = Status;
    }

Unlock:
    KeReleaseSpinLock(&Loop->Lock, OldIrql);

    if (Done)
    {
        VhfReleaseWaiterMdl(Done);
        WdfRequestComplete(Done, DoneStatus);
    }
    if (Rejected)
        WdfRequestComplete(Rejected, RejectStatus);
}

static
VOID
NTAPI
VhfPullLoopEvtWaiterCancel(
    _In_ WDFREQUEST Request)
{
    PVHF_PULL_LOOP Loop = VhfWaiterGet(Request)->Loop;
    KIRQL OldIrql;

    KeAcquireSpinLock(&Loop->Lock, &OldIrql);
    if (Loop->Waiter == Request)
        Loop->Waiter = NULL;
    KeReleaseSpinLock(&Loop->Lock, OldIrql);

    VhfReleaseWaiterMdl(Request);
    WdfRequestComplete(Request, STATUS_CANCELLED);
}

static
VOID
NTAPI
VhfPullLoopEvtHidCancel(
    _In_ WDFREQUEST Request)
{
    PVHF_PULL_LOOP Loop = VhfHidRequestGet(Request)->Loop;
    KIRQL OldIrql;

    KeAcquireSpinLock(&Loop->Lock, &OldIrql);
    if (Loop->Active == Request)
        Loop->Active = NULL;
    KeReleaseSpinLock(&Loop->Lock, OldIrql);

    WdfRequestComplete(Request, STATUS_CANCELLED);
}

/**
 * @brief
 * A purge takes back the request the client is working on.
 */
VOID
NTAPI
VhfPullLoopEvtIoStop(
    _In_ WDFQUEUE Queue,
    _In_ WDFREQUEST Request,
    _In_ ULONG ActionFlags)
{
    PVHF_PULL_LOOP Loop = &VhfChildGet(WdfIoQueueGetDevice(Queue))->Pull;
    BOOLEAN Owned = FALSE;
    KIRQL OldIrql;

    if (ActionFlags == WdfRequestStopActionPurge)
    {
        KeAcquireSpinLock(&Loop->Lock, &OldIrql);
        if (Loop->Active == Request)
        {
            Loop->Active = NULL;
            Owned = NT_SUCCESS(WdfRequestUnmarkCancelable(Request));
        }
        KeReleaseSpinLock(&Loop->Lock, OldIrql);
    }

    if (Owned)
        WdfRequestComplete(Request, STATUS_DEVICE_DOES_NOT_EXIST);
    else
        WdfRequestStopAcknowledge(Request, FALSE);
}

/**
 * @brief
 * hidclass write, feature or input report request; only kinds the client asked for.
 */
NTSTATUS
NTAPI
VhfPullLoopHidRequest(
    _In_ PVHF_PULL_LOOP Loop,
    _In_ WDFREQUEST Request,
    _In_ ULONG IoControlCode)
{
    WDF_REQUEST_PARAMETERS Params;
    PVHF_HID_REQUEST Hid;
    PHID_XFER_PACKET Packet;
    size_t Supplied;
    NTSTATUS Status;
    ULONG Type;

    switch (IoControlCode)
    {
        case IOCTL_HID_WRITE_REPORT:
            Type = VHFW_OP_WRITE_REPORT;
            break;
        case IOCTL_HID_SET_FEATURE:
            Type = VHFW_OP_SET_FEATURE;
            break;
        case IOCTL_HID_GET_FEATURE:
            Type = VHFW_OP_GET_FEATURE;
            break;
        case IOCTL_HID_GET_INPUT_REPORT:
            Type = VHFW_OP_GET_INPUT_REPORT;
            break;
        default:
            return STATUS_NOT_SUPPORTED;
    }

    if (!(Loop->Supported & Type))
        return STATUS_NOT_SUPPORTED;

    WDF_REQUEST_PARAMETERS_INIT(&Params);
    WdfRequestGetParameters(Request, &Params);
    if (Type == VHFW_OP_WRITE_REPORT || Type == VHFW_OP_SET_FEATURE)
        Supplied = Params.Parameters.DeviceIoControl.InputBufferLength;
    else
        Supplied = Params.Parameters.DeviceIoControl.OutputBufferLength;

    if (Supplied < sizeof(HID_XFER_PACKET))
        return STATUS_BUFFER_TOO_SMALL;

    Packet = WdfRequestWdmGetIrp(Request)->UserBuffer;
    if (!Packet)
        return STATUS_INVALID_DEVICE_REQUEST;

    Hid = VhfHidRequestGet(Request);
    Hid->Loop = Loop;
    Hid->Type = Type;
    Hid->Packet = Packet;

    Status = WdfRequestForwardToIoQueue(Request, Loop->Queue);
    return NT_SUCCESS(Status) ? STATUS_PENDING : Status;
}

/**
 * @brief
 * Client waits for the next operation. In caller context its buffer is checked and
 * mapped; a wait that finds nothing there is retried from the queue, where it parks.
 */
NTSTATUS
NTAPI
VhfPullLoopWait(
    _In_ PVHF_PULL_LOOP Loop,
    _In_ WDFREQUEST Request,
    _In_ BOOLEAN InCallerContext)
{
    PVHF_WAITER Waiter = VhfWaiterGet(Request);
    PVHFW_OPERATION Operation;
    WDFREQUEST Hid;
    NTSTATUS Status;
    KIRQL OldIrql;

    Status = WdfRequestRetrieveOutputBuffer(Request, sizeof(*Operation), (PVOID *)&Operation, NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    if (InCallerContext)
    {
        PVOID ClientBuffer;
        PVOID Mapped;
        PMDL Mdl = NULL;

        if (Operation->Report.Length < Loop->MaxLength)
            return STATUS_BUFFER_TOO_SMALL;

        ClientBuffer = VHFW_USER_PTR(WdfRequestIsFrom32BitProcess(Request), Operation->Report.Buffer);
        if (WdfRequestGetRequestorMode(Request) == UserMode)
        {
            Mdl = IoAllocateMdl(ClientBuffer, Operation->Report.Length, FALSE, FALSE, NULL);
            if (!Mdl)
                return STATUS_INSUFFICIENT_RESOURCES;

            _SEH2_TRY
            {
                MmProbeAndLockPages(Mdl, UserMode, IoWriteAccess);
            }
            _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
            {
                Status = _SEH2_GetExceptionCode();
            }
            _SEH2_END;

            if (!NT_SUCCESS(Status))
            {
                IoFreeMdl(Mdl);
                return Status;
            }

            Mapped = MmGetSystemAddressForMdlSafe(Mdl, NormalPagePriority | MdlMappingNoExecute);
            if (!Mapped)
            {
                MmUnlockPages(Mdl);
                IoFreeMdl(Mdl);
                return STATUS_INSUFFICIENT_RESOURCES;
            }
        }
        else
        {
            Mapped = ClientBuffer;
        }

        Waiter->Loop = Loop;
        Waiter->Mdl = Mdl;
        Waiter->Buffer = Mapped;
        Waiter->BufferLength = Operation->Report.Length;
    }

    KeAcquireSpinLock(&Loop->Lock, &OldIrql);
    for (;;)
    {
        Status = WdfIoQueueRetrieveNextRequest(Loop->Queue, &Hid);
        if (!NT_SUCCESS(Status))
            break;

        Status = WdfRequestMarkCancelableEx(Hid, VhfPullLoopEvtHidCancel);
        if (NT_SUCCESS(Status))
        {
            Loop->Active = Hid;
            VhfPullLoopDescribe(Hid, Waiter, Operation);
            break;
        }

        WdfRequestComplete(Hid, STATUS_CANCELLED);
    }

    if (Status == STATUS_NO_MORE_ENTRIES || Status == STATUS_WDF_PAUSED)
    {
        if (Loop->Closing)
        {
            Status = STATUS_DEVICE_DOES_NOT_EXIST;
        }
        else if (InCallerContext)
        {
            Status = STATUS_PENDING;
        }
        else
        {
            Status = WdfRequestMarkCancelableEx(Request, VhfPullLoopEvtWaiterCancel);
            if (NT_SUCCESS(Status))
            {
                Loop->Waiter = Request;
                Status = STATUS_PENDING;
            }
        }
    }
    KeReleaseSpinLock(&Loop->Lock, OldIrql);

    if (Status != STATUS_PENDING)
        VhfReleaseWaiterMdl(Request);

    return Status;
}

/**
 * @brief
 * Client result for the active operation. Read data is copied into the hidclass packet.
 */
NTSTATUS
NTAPI
VhfPullLoopFinish(
    _In_ PVHF_PULL_LOOP Loop,
    _In_ WDFREQUEST Request,
    _In_ PVHFW_FINISH_IN Input)
{
    PHID_XFER_PACKET Packet;
    PVHF_HID_REQUEST Hid;
    WDFREQUEST Active;
    BOOLEAN CopyBack;
    ULONG_PTR Information;
    PVOID Source;
    NTSTATUS Status;
    KIRQL OldIrql;

    KeAcquireSpinLock(&Loop->Lock, &OldIrql);
    Active = Loop->Active;
    if (!Active || (ULONG64)(ULONG_PTR)Active != Input->Operation)
    {
        KeReleaseSpinLock(&Loop->Lock, OldIrql);
        return STATUS_INVALID_DEVICE_REQUEST;
    }

    Hid = VhfHidRequestGet(Active);
    Packet = Hid->Packet;
    switch (Hid->Type)
    {
        case VHFW_OP_WRITE_REPORT:
        case VHFW_OP_SET_FEATURE:
            Information = Packet->reportBufferLen;
            CopyBack = FALSE;
            break;

        case VHFW_OP_GET_FEATURE:
        case VHFW_OP_GET_INPUT_REPORT:
            /* Too long leaves the operation active for another try */
            if (Input->Report.Length > Packet->reportBufferLen)
            {
                KeReleaseSpinLock(&Loop->Lock, OldIrql);
                return STATUS_INVALID_PARAMETER;
            }
            Information = Input->Report.Length;
            CopyBack = TRUE;
            break;

        default:
            KeReleaseSpinLock(&Loop->Lock, OldIrql);
            return STATUS_INVALID_PARAMETER;
    }

    Loop->Active = NULL;
    Status = WdfRequestUnmarkCancelable(Active);
    KeReleaseSpinLock(&Loop->Lock, OldIrql);

    /* Already being cancelled; the cancel routine completes it */
    if (!NT_SUCCESS(Status))
        return Status;

    if (CopyBack)
    {
        Source = VHFW_USER_PTR(WdfRequestIsFrom32BitProcess(Request), Input->Report.Buffer);
        Status = VhfCopyFromClient(Request, Packet->reportBuffer, Source, Input->Report.Length);
        if (!NT_SUCCESS(Status))
        {
            WdfRequestComplete(Active, Status);
            return Status;
        }
    }

    WdfRequestCompleteWithInformation(Active, Input->Status, Information);
    return STATUS_SUCCESS;
}

/**
 * @brief
 * Child is going away: no new waits, and parked ones fail.
 */
VOID
NTAPI
VhfLoopsShutdown(
    _In_ PVHF_CHILD Child)
{
    WDFREQUEST ReadWaiter = NULL;
    WDFREQUEST PullWaiter = NULL;
    KIRQL OldIrql;

    KeAcquireSpinLock(&Child->Read.Lock, &OldIrql);
    Child->Read.Closing = TRUE;
    if (Child->Read.Waiter && NT_SUCCESS(WdfRequestUnmarkCancelable(Child->Read.Waiter)))
    {
        ReadWaiter = Child->Read.Waiter;
        Child->Read.Waiter = NULL;
    }
    KeReleaseSpinLock(&Child->Read.Lock, OldIrql);

    if (ReadWaiter)
        WdfRequestComplete(ReadWaiter, STATUS_DEVICE_DOES_NOT_EXIST);

    KeAcquireSpinLock(&Child->Pull.Lock, &OldIrql);
    Child->Pull.Closing = TRUE;
    if (Child->Pull.Waiter && NT_SUCCESS(WdfRequestUnmarkCancelable(Child->Pull.Waiter)))
    {
        PullWaiter = Child->Pull.Waiter;
        Child->Pull.Waiter = NULL;
    }
    KeReleaseSpinLock(&Child->Pull.Lock, OldIrql);

    if (PullWaiter)
    {
        VhfReleaseWaiterMdl(PullWaiter);
        WdfRequestComplete(PullWaiter, STATUS_DEVICE_DOES_NOT_EXIST);
    }
}
