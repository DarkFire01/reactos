/*
 * PROJECT:     ReactOS User Mode Driver Framework Reflector
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     PnP and power requests on their way through the host and the lower stack
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "wudfrd.h"

#define NDEBUG
#include <debug.h>

/* What the host answers for a host that is gone */
#define RD_DEAD_HOST_STATUS STATUS_DRIVER_PROCESS_TERMINATED

/* Driver verifier may sit above the reflector even when nothing else may */
#define RD_VERIFIER_DRIVER_NAME L"\\DRIVER\\VERIFIER"

static
ULONG
RdResourceListSize(
    _In_opt_ PCM_RESOURCE_LIST List)
{
    /* The reflector passes on the first full descriptor only */
    if (List == NULL)
        return 0;

    return sizeof(CM_RESOURCE_LIST) +
           List->List[0].PartialResourceList.Count * sizeof(CM_PARTIAL_RESOURCE_DESCRIPTOR);
}

static
USHORT
RdIrpInfo(
    _In_ UCHAR MajorFunction,
    _In_ UCHAR MinorFunction)
{
    return (USHORT)((MajorFunction << 8) | MinorFunction);
}

/* Tracker */

RdPnpTracker::RdPnpTracker(
    _In_ ReflectorFdo *Fdo,
    _In_ UCHAR MajorFunction,
    _In_ UCHAR MinorFunction) :
    m_Fdo(Fdo),
    m_Irp(NULL),
    m_Major(MajorFunction),
    m_Minor(MinorFunction),
    m_Route(WudfPnpRoute(MajorFunction, MinorFunction)),
    m_Stage(RdPnpStageNew),
    m_Request(NULL),
    m_WorkItem(NULL),
    m_Event(NULL),
    m_CompletionContext(NULL),
    m_RawCb(0),
    m_TranslatedCb(0),
    m_References(1)
{
    RtlZeroMemory(&m_Parameters, sizeof(m_Parameters));
}

RdPnpTracker::~RdPnpTracker()
{
    if (m_Request != NULL)
        delete m_Request;

    if (m_WorkItem != NULL)
        IoFreeWorkItem(m_WorkItem);
}

/**
 * @brief Builds a tracker; it carries a host message only when the host can be asked at all.
 */
NTSTATUS
RdPnpTracker::Create(
    _In_ ReflectorFdo *Fdo,
    _In_opt_ PIRP Irp,
    _In_ UCHAR MajorFunction,
    _In_ UCHAR MinorFunction,
    _In_ BOOLEAN AssumeDisabled,
    _Outptr_ RdPnpTracker **Tracker)
{
    PIO_STACK_LOCATION Stack;
    RdPnpTracker *Created;
    KmLpcClient *Port = NULL;
    NTSTATUS Status;

    *Tracker = NULL;

    Created = new RdPnpTracker(Fdo, MajorFunction, MinorFunction);
    if (Created == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    if ((Created->m_Route & WUDF_ROUTE_TO_HOST) && !Fdo->IsDisabled() && !AssumeDisabled)
    {
        /* State changes queue behind each other, queries take their own port */
        if (Fdo->m_Process != NULL)
        {
            if (!(Created->m_Route & WUDF_ROUTE_STATE_CHANGING))
                Port = Fdo->m_Process->Port(RdHostPortNonStateChanging);

            if (Port == NULL)
                Port = Fdo->m_Process->Port(RdHostPortSystemEvent);
        }

        if (Port == NULL)
        {
            Status = STATUS_UNSUCCESSFUL;
            goto Fail;
        }

        /* START carries both resource lists in the data section */
        if (Irp != NULL && MajorFunction == IRP_MJ_PNP && MinorFunction == IRP_MN_START_DEVICE)
        {
            Stack = IoGetCurrentIrpStackLocation(Irp);
            if (Stack->Parameters.StartDevice.AllocatedResources != NULL &&
                Stack->Parameters.StartDevice.AllocatedResourcesTranslated != NULL)
            {
                Created->m_RawCb = RdResourceListSize(Stack->Parameters.StartDevice.AllocatedResources);
                Created->m_TranslatedCb = RdResourceListSize(Stack->Parameters.StartDevice.AllocatedResourcesTranslated);
            }
        }

        Status = KmLpcRequest::Create(Port,
                                      sizeof(WUDFMESSAGE_IRP),
                                      sizeof(WUDFMESSAGE_IRP_REPLY),
                                      Created->m_RawCb + Created->m_TranslatedCb,
                                      0,
                                      TRUE,
                                      &Created->m_Request);
        if (!NT_SUCCESS(Status))
            goto Fail;
    }

    Created->m_WorkItem = IoAllocateWorkItem(Fdo->DeviceObject());
    if (Created->m_WorkItem == NULL)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Fail;
    }

    *Tracker = Created;
    return STATUS_SUCCESS;

Fail:
    Created->Release();
    return Status;
}

VOID
RdPnpTracker::AddRef(VOID)
{
    InterlockedIncrement(&m_References);
}

VOID
RdPnpTracker::Release(VOID)
{
    if (InterlockedDecrement(&m_References) == 0)
        delete this;
}

/* A preallocated power tracker goes back to its slot for the next SET_POWER */
VOID
RdPnpTracker::Rewind(VOID)
{
    m_Stage = RdPnpStageNew;
    m_CompletionContext = NULL;
    m_Irp = NULL;
    m_Event = NULL;
    RtlZeroMemory(&m_Parameters, sizeof(m_Parameters));
}

/**
 * @brief Runs the request; a synchronous route keeps the dispatch thread until the end.
 */
VOID
RdPnpTracker::Start(
    _In_ PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);

    /* A shared cancel tracker answers for whichever cancel arrives */
    m_Irp = Irp;
    m_Major = Stack->MajorFunction;
    m_Minor = Stack->MinorFunction;

    IoMarkIrpPending(Irp);
    Run();
}

VOID
NTAPI
RdPnpTracker::Worker(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_opt_ PVOID Context)
{
    RdPnpTracker *Tracker = (RdPnpTracker *)Context;

    UNREFERENCED_PARAMETER(DeviceObject);

    Tracker->Run();
    Tracker->Release();
}

/* Host messages wait for replies, so every step runs at passive level in the system process */
VOID
RdPnpTracker::Run(VOID)
{
    KEVENT Done;
    BOOLEAN Wait;

    if (KeGetCurrentIrql() != PASSIVE_LEVEL || PsGetCurrentProcess() != PsInitialSystemProcess)
    {
        AddRef();
        IoQueueWorkItem(m_WorkItem, Worker, DelayedWorkQueue, this);
        return;
    }

    if (m_Stage != RdPnpStageNew)
    {
        Advance();
        return;
    }

    Wait = (m_Route & WUDF_ROUTE_SYNCHRONOUS) != 0;
    if (Wait)
    {
        KeInitializeEvent(&Done, SynchronizationEvent, FALSE);
        m_Event = &Done;
    }

    PreProcess();
    Advance();

    if (Wait)
    {
        /* The last step left the request to this thread */
        KeWaitForSingleObject(&Done, Executive, KernelMode, FALSE, NULL);
        Run();
    }
}

/* Returns TRUE when a waiting dispatch thread takes over the final step */
BOOLEAN
RdPnpTracker::SignalWaiter(VOID)
{
    PKEVENT Event = m_Event;

    if (Event == NULL)
        return FALSE;

    m_Event = NULL;
    KeSetEvent(Event, IO_NO_INCREMENT, FALSE);
    return TRUE;
}

BOOLEAN
RdPnpTracker::WantsLowerCompletion(VOID) const
{
    if (m_CompletionContext != NULL)
        return TRUE;

    if (m_Major == IRP_MJ_POWER)
        return (m_Minor == IRP_MN_SET_POWER || m_Minor == IRP_MN_WAIT_WAKE);

    switch (m_Minor)
    {
        case IRP_MN_START_DEVICE:
        case IRP_MN_QUERY_CAPABILITIES:
        case IRP_MN_FILTER_RESOURCE_REQUIREMENTS:
        case IRP_MN_QUERY_PNP_DEVICE_STATE:
            return TRUE;

        default:
            return FALSE;
    }
}

/**
 * @brief Steps the request until it leaves the reflector or waits on the lower stack.
 */
VOID
RdPnpTracker::Advance(VOID)
{
    for (;;)
    {
        switch (m_Stage)
        {
            case RdPnpStagePreProcessed:
                if (!(m_Route & WUDF_ROUTE_TO_HOST) ||
                    m_Request == NULL ||
                    !NT_SUCCESS(m_Fdo->HostReadyStatus()) ||
                    m_Fdo->IsDisabled())
                {
                    /* Nobody to ask; a request the host had to see counts as seen */
                    if (m_Route & WUDF_ROUTE_HOST_MUST_PROCESS)
                        m_Irp->IoStatus.Status = STATUS_SUCCESS;

                    m_Stage = RdPnpStageProcessedByHost;
                }
                else
                {
                    ForwardToHost(FALSE);
                }
                break;

            case RdPnpStageProcessedByHost:
                CheckHostOutcome();
                PostProcess();
                break;

            case RdPnpStagePostProcessed:
                if (WantsLowerCompletion())
                {
                    m_Stage = RdPnpStageCompletedByLower;
                    SendDown();
                    return;
                }

                Finish(FALSE);
                return;

            case RdPnpStageForwardAndForget:
                ForwardAndForget();
                return;

            case RdPnpStageCompletedByLower:
                PreCompletion();
                break;

            case RdPnpStagePreCompleted:
                if (m_CompletionContext != NULL &&
                    m_Request != NULL &&
                    NT_SUCCESS(m_Fdo->HostReadyStatus()) &&
                    !m_Fdo->IsDisabled())
                {
                    ForwardToHost(TRUE);
                }
                else
                {
                    m_Stage = RdPnpStageCompletedByHost;
                }
                break;

            case RdPnpStageCompletedByHost:
                PostCompletion();
                break;

            case RdPnpStagePostCompleted:
                Finish(TRUE);
                return;

            default:
                ASSERT(FALSE);
                return;
        }
    }
}

/**
 * @brief A host that failed what it may not fail loses the device; the request itself goes on.
 */
VOID
RdPnpTracker::CheckHostOutcome(VOID)
{
    NTSTATUS Status = m_Irp->IoStatus.Status;
    BOOLEAN Critical;
    WUDF_PROBLEM Problem;

    Critical = (m_Route & WUDF_ROUTE_HOST_CANNOT_FAIL) && !NT_SUCCESS(Status) && Status != STATUS_NOT_SUPPORTED;

    /* A device leaving while it powers down is not the host's fault */
    if (Critical && Status == STATUS_DELETE_PENDING && m_Major == IRP_MJ_POWER && m_Minor == IRP_MN_SET_POWER)
    {
        Critical = FALSE;
        m_Irp->IoStatus.Status = STATUS_SUCCESS;
    }

    if (!Critical &&
        !((m_Route & WUDF_ROUTE_HOST_MUST_PROCESS) && m_Irp->IoStatus.Status == STATUS_NOT_SUPPORTED))
    {
        return;
    }

    RdFillProblem(&Problem, WudfProblem_FailedCriticalOperation, m_Minor, Status);
    m_Fdo->DisableDevice(&Problem);
    m_Irp->IoStatus.Status = STATUS_SUCCESS;
}

/* Copies what the IRP says into the message body for the host */
VOID
RdPnpTracker::FillMessage(
    _In_ BOOLEAN Completion)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(m_Irp);
    PWUDFMESSAGE_IRP_PARAMETERS Parameters;
    PWUDFMESSAGE_IRP_COMPLETION Done;
    PWUDFMESSAGE_IRP Body;

    if (Completion)
    {
        Done = (PWUDFMESSAGE_IRP_COMPLETION)m_Request->Body(sizeof(*Done));
        RtlZeroMemory(Done, sizeof(*Done));
        Done->Header.Message = WudfMsg_IRP_Completion;
        Done->CompletionContext = m_CompletionContext;
        Done->IoStatus = m_Irp->IoStatus;
        Parameters = &Done->Parameters;
        m_Request->ExpectReply(sizeof(WUDFMESSAGE_IRP_COMPLETION_REPLY));

        /* The resource lists went over with the request already */
        m_Request->DropData();
    }
    else
    {
        Body = (PWUDFMESSAGE_IRP)m_Request->Body(sizeof(*Body));
        RtlZeroMemory(Body, sizeof(*Body));
        Body->Header.Message = WudfMsg_IRP;
        Body->Irp = m_Irp;
        Body->DevnodeContext = m_Fdo->m_DevnodeContext;
        Body->IoStatus = m_Irp->IoStatus;
        Body->MajorCode = m_Major;
        Body->MinorCode = m_Minor;
        Parameters = &Body->Parameters;
        m_Request->ExpectReply(sizeof(WUDFMESSAGE_IRP_REPLY));
    }

    if (m_Major == IRP_MJ_POWER)
    {
        switch (m_Minor)
        {
            case IRP_MN_WAIT_WAKE:
                Parameters->WaitWake.PowerState = Stack->Parameters.WaitWake.PowerState;
                break;

            case IRP_MN_POWER_SEQUENCE:
                Parameters->PowerSequence.PowerSequence = *Stack->Parameters.PowerSequence.PowerSequence;
                break;

            case IRP_MN_SET_POWER:
            case IRP_MN_QUERY_POWER:
                Parameters->Power.SystemContext = Stack->Parameters.Power.SystemContext;
                Parameters->Power.Type = Stack->Parameters.Power.Type;
                Parameters->Power.State = Stack->Parameters.Power.State;
                Parameters->Power.ShutdownType = Stack->Parameters.Power.ShutdownType;
                break;
        }

        return;
    }

    if (m_Minor == IRP_MN_QUERY_CAPABILITIES)
    {
        Parameters->DeviceCapabilities.Capabilities = *Stack->Parameters.DeviceCapabilities.Capabilities;
        return;
    }

    if (m_Minor == IRP_MN_START_DEVICE && !Completion && m_RawCb + m_TranslatedCb != 0)
    {
        /* Raw list first, translated right behind it; the host rebuilds the pointers */
        Parameters->StartDevice.RawSizeInBytes = m_RawCb;
        Parameters->StartDevice.TranslatedSizeInBytes = m_TranslatedCb;
        m_Request->CopyData(Stack->Parameters.StartDevice.AllocatedResources, m_RawCb, 0);
        m_Request->CopyData(Stack->Parameters.StartDevice.AllocatedResourcesTranslated, m_TranslatedCb, m_RawCb);
    }
}

/**
 * @brief Asks the host about the request, or about its result when Completion is set.
 */
VOID
RdPnpTracker::ForwardToHost(
    _In_ BOOLEAN Completion)
{
    PWUDFMESSAGE_REPLY_HEADER Reply;
    WUDF_PROBLEM Problem;
    ULONG Seconds;
    NTSTATUS Status;

    FillMessage(Completion);

    Seconds = m_Fdo->HostTimeoutSeconds(m_Major == IRP_MJ_POWER);
    if (Seconds == 0)
    {
        /* The power watchdog would fire before the host could answer */
        Status = STATUS_IO_TIMEOUT;
        Reply = NULL;
        RdFillProblem(&Problem, WudfProblem_PowerWatchdogTimeout, WudfMsg_IRP, Status);
    }
    else
    {
        Reply = m_Request->SendWait(RdSecondsToTimeout(Seconds), &Status);
        if (Reply == NULL)
            RdFillProblem(&Problem, RdMapSendProblem(Status), WudfMsg_IRP, Status);
    }

    if (Reply == NULL)
    {
        DPRINT1("WUDFRd: PnP 0x%x/0x%x for %S never reached the host (0x%lx)\n",
                m_Major,
                m_Minor,
                m_Fdo->Name(),
                Status);
        Problem.IrpInfo = RdIrpInfo(m_Major, m_Minor);
    }

    if (Completion)
        OnHostCompletionReply((const WUDFMESSAGE_IRP_COMPLETION_REPLY *)Reply, (Reply == NULL) ? &Problem : NULL);
    else
        OnHostReply((const WUDFMESSAGE_IRP_REPLY *)Reply, (Reply == NULL) ? &Problem : NULL);
}

/**
 * @brief Applies the host's answer; a bad answer disables the device and reads as a dead host.
 */
VOID
RdPnpTracker::OnHostReply(
    _In_ const WUDFMESSAGE_IRP_REPLY *Reply,
    _In_opt_ PWUDF_PROBLEM Problem)
{
    WUDFMESSAGE_IRP_REPLY DeadHost;
    WUDF_PROBLEM Rejected;
    NTSTATUS Status;

    if (Problem != NULL)
    {
        Problem->Operation = WudfOperation_Pnp;
        Problem->Message = WudfMsg_IRP;
        Problem->IrpInfo = RdIrpInfo(m_Major, m_Minor);
    }
    else
    {
        Status = Reply->Header.NtStatus;
        RdFillProblem(&Rejected, WudfProblem_InvalidReply, WudfMsg_IRP, STATUS_INVALID_PARAMETER);
        Rejected.IrpInfo = RdIrpInfo(m_Major, m_Minor);

        if (Reply->IrpHandling >= IRP_HANDLING__MAX)
        {
            Problem = &Rejected;
        }
        else if (Status == STATUS_NOT_SUPPORTED && m_Irp->IoStatus.Status != STATUS_NOT_SUPPORTED)
        {
            /* Only the IRP's own status may come back as not supported */
            Rejected.Status = STATUS_NOT_SUPPORTED;
            Problem = &Rejected;
        }
        else if (Reply->IrpHandling == IRP_HANDLING__FORWARD && !NT_SUCCESS(Status) && Status != STATUS_NOT_SUPPORTED)
        {
            Problem = &Rejected;
        }
        else if (Reply->IrpHandling == IRP_HANDLING__COMPLETE && NT_SUCCESS(Status) &&
                 (m_Route & WUDF_ROUTE_FORWARD_ON_SUCCESS))
        {
            Problem = &Rejected;
        }
    }

    if (Problem != NULL)
    {
        m_Fdo->DisableDevice(Problem);

        RtlZeroMemory(&DeadHost, sizeof(DeadHost));
        DeadHost.Header.NtStatus = RD_DEAD_HOST_STATUS;
        DeadHost.IrpHandling = IRP_HANDLING__COMPLETE;
        Reply = &DeadHost;
    }

    m_Irp->IoStatus.Status = Reply->Header.NtStatus;
    m_Irp->IoStatus.Information = (ULONG_PTR)Reply->Information;
    m_Parameters = Reply->Parameters;

    if ((m_Route & WUDF_ROUTE_HOST_CANNOT_FAIL) ||
        Reply->IrpHandling == IRP_HANDLING__FORWARD ||
        (Problem != NULL && (m_Route & WUDF_ROUTE_IGNORE_HOST_PROBLEM)))
    {
        if (!(m_Route & WUDF_ROUTE_HOST_CANNOT_FAIL) && Problem != NULL)
            m_Irp->IoStatus.Status = STATUS_SUCCESS;

        m_CompletionContext = Reply->CompletionContext;
        m_Stage = RdPnpStageProcessedByHost;
        return;
    }

    m_Stage = RdPnpStageCompletedByHost;
}

VOID
RdPnpTracker::OnHostCompletionReply(
    _In_ const WUDFMESSAGE_IRP_COMPLETION_REPLY *Reply,
    _In_opt_ PWUDF_PROBLEM Problem)
{
    WUDFMESSAGE_IRP_COMPLETION_REPLY DeadHost;
    WUDF_PROBLEM Rejected;
    BOOLEAN FailedStart;

    if (Problem != NULL)
    {
        Problem->Operation = WudfOperation_Pnp;
        Problem->Message = WudfMsg_IRP;
        Problem->IrpInfo = RdIrpInfo(m_Major, m_Minor);
    }
    else if (Reply->Header.NtStatus == STATUS_NOT_SUPPORTED && m_Irp->IoStatus.Status != STATUS_NOT_SUPPORTED)
    {
        RdFillProblem(&Rejected, WudfProblem_InvalidReply, WudfMsg_IRP, STATUS_INVALID_PARAMETER);
        Rejected.IrpInfo = RdIrpInfo(m_Major, m_Minor);
        Problem = &Rejected;
    }

    if (Problem != NULL)
    {
        m_Fdo->DisableDevice(Problem);

        RtlZeroMemory(&DeadHost, sizeof(DeadHost));
        DeadHost.Header.NtStatus = RD_DEAD_HOST_STATUS;
        Reply = &DeadHost;
    }

    /* A failed start keeps the lower stack's status whatever the host says */
    FailedStart = (m_Major == IRP_MJ_PNP && m_Minor == IRP_MN_START_DEVICE && !NT_SUCCESS(m_Irp->IoStatus.Status));

    if ((NT_SUCCESS(Reply->Header.NtStatus) || !(m_Route & WUDF_ROUTE_HOST_CANNOT_FAIL)) && !FailedStart)
    {
        m_Irp->IoStatus.Status = Reply->Header.NtStatus;
        m_Irp->IoStatus.Information = (ULONG_PTR)Reply->Information;
        m_Parameters = Reply->Parameters;
    }

    m_Stage = RdPnpStageCompletedByHost;
}

VOID
RdPnpTracker::SendDown(VOID)
{
    PDEVICE_OBJECT Lower = m_Fdo->LowerDevice();
    PIRP Irp = m_Irp;

    IoCopyCurrentIrpStackLocationToNext(Irp);
    IoSetCompletionRoutine(Irp, LowerCompletion, this, TRUE, TRUE, TRUE);

    if (m_Major == IRP_MJ_POWER)
        PoCallDriver(Lower, Irp);
    else
        IoCallDriver(Lower, Irp);
}

NTSTATUS
NTAPI
RdPnpTracker::LowerCompletion(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_reads_opt_(_Inexpressible_("varies")) PVOID Context)
{
    RdPnpTracker *Tracker = (RdPnpTracker *)Context;

    UNREFERENCED_PARAMETER(DeviceObject);
    UNREFERENCED_PARAMETER(Irp);

    /* The reflector finishes the IRP itself once the host saw the result */
    Tracker->AddRef();
    if (KeGetCurrentIrql() != PASSIVE_LEVEL)
    {
        IoQueueWorkItem(Tracker->m_WorkItem, Worker, DelayedWorkQueue, Tracker);
    }
    else
    {
        Tracker->Run();
        Tracker->Release();
    }

    return STATUS_MORE_PROCESSING_REQUIRED;
}

/**
 * @brief Last step: completes the IRP here or hands it down without looking back.
 */
VOID
RdPnpTracker::Finish(
    _In_ BOOLEAN CompleteHere)
{
    ReflectorFdo *Fdo = m_Fdo;
    PDEVICE_OBJECT Lower = Fdo->LowerDevice();
    PIRP Irp = m_Irp;
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    UCHAR MajorFunction = m_Major;

    if (SignalWaiter())
        return;

    if (MajorFunction == IRP_MJ_POWER)
    {
        if (m_Minor == IRP_MN_SET_POWER)
            Fdo->ReturnPowerTracker(this, Stack->Parameters.Power.Type);

        PoStartNextPowerIrp(Irp);
    }

    Fdo->ReleaseRemoveLock(Irp, MajorFunction);
    Release();

    if (CompleteHere)
    {
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return;
    }

    IoCopyCurrentIrpStackLocationToNext(Irp);
    if (MajorFunction == IRP_MJ_POWER)
        PoCallDriver(Lower, Irp);
    else
        IoCallDriver(Lower, Irp);
}

/**
 * @brief REMOVE goes down last; the FDO waits out every other request and goes away behind it.
 */
VOID
RdPnpTracker::ForwardAndForget(VOID)
{
    ReflectorFdo *Fdo = m_Fdo;
    PDEVICE_OBJECT Lower = Fdo->LowerDevice();
    PIRP Irp = m_Irp;
    UCHAR MajorFunction = m_Major;
    BOOLEAN Remove = (m_Major == IRP_MJ_PNP && m_Minor == IRP_MN_REMOVE_DEVICE);

    if (SignalWaiter())
        return;

    if (MajorFunction == IRP_MJ_POWER)
    {
        if (m_Minor == IRP_MN_SET_POWER)
            Fdo->ReturnPowerTracker(this, IoGetCurrentIrpStackLocation(Irp)->Parameters.Power.Type);

        PoStartNextPowerIrp(Irp);
    }

    Release();

    if (Remove)
        Fdo->MarkForDelete();

    IoCopyCurrentIrpStackLocationToNext(Irp);
    if (MajorFunction == IRP_MJ_POWER)
        PoCallDriver(Lower, Irp);
    else
        IoCallDriver(Lower, Irp);

    if (Remove)
    {
        DPRINT1("WUDFRd: %S removed\n", Fdo->Name());
        delete Fdo;
    }
}

/* Step handlers */

VOID
RdPnpTracker::PreProcess(VOID)
{
    NTSTATUS Status = STATUS_SUCCESS;

    m_Stage = RdPnpStagePreProcessed;

    if (m_Major != IRP_MJ_PNP)
        return;

    switch (m_Minor)
    {
        case IRP_MN_START_DEVICE:
            /* The host opens the lower stack through the control device with the same buffering */
            if (m_Fdo->m_Ctrl != NULL)
                m_Fdo->m_Ctrl->InheritTransferFlags(m_Fdo->LowerDevice());

            Status = m_Fdo->CheckUpperDrivers();
            break;

        case IRP_MN_QUERY_REMOVE_DEVICE:
            Status = m_Fdo->PreallocateTracker(IRP_MJ_PNP, IRP_MN_CANCEL_REMOVE_DEVICE, &m_Fdo->m_CancelTracker);
            if (!NT_SUCCESS(Status))
                Status = STATUS_INSUFFICIENT_RESOURCES;
            break;

        case IRP_MN_QUERY_STOP_DEVICE:
            Status = m_Fdo->PreallocateTracker(IRP_MJ_PNP, IRP_MN_CANCEL_STOP_DEVICE, &m_Fdo->m_CancelTracker);
            if (!NT_SUCCESS(Status))
                Status = STATUS_INSUFFICIENT_RESOURCES;
            break;

        default:
            break;
    }

    if (!NT_SUCCESS(Status))
    {
        m_Irp->IoStatus.Status = Status;
        m_Stage = RdPnpStagePostCompleted;
    }
}

/* Takes the capability bits a UMDF driver may set over those of the lower stack */
VOID
RdPnpTracker::CopyCapabilities(VOID)
{
    PDEVICE_CAPABILITIES Target = IoGetCurrentIrpStackLocation(m_Irp)->Parameters.DeviceCapabilities.Capabilities;
    const DEVICE_CAPABILITIES *Source = &m_Parameters.DeviceCapabilities.Capabilities;

    Target->LockSupported = Source->LockSupported;
    Target->EjectSupported = Source->EjectSupported;
    Target->Removable = Source->Removable;
    Target->DockDevice = Source->DockDevice;
    Target->UniqueID = Source->UniqueID;
    Target->SilentInstall = Source->SilentInstall;
    Target->SurpriseRemovalOK = Source->SurpriseRemovalOK;
    Target->NoDisplayInUI = Source->NoDisplayInUI;
    Target->WakeFromInterrupt = Source->WakeFromInterrupt;
}

VOID
RdPnpTracker::PostProcess(VOID)
{
    NTSTATUS Status = m_Irp->IoStatus.Status;

    if (m_Major == IRP_MJ_PNP)
    {
        switch (m_Minor)
        {
            case IRP_MN_REMOVE_DEVICE:
                RemoveAfterHost();
                return;

            case IRP_MN_STOP_DEVICE:
            case IRP_MN_SURPRISE_REMOVAL:
                m_Fdo->ClearResources();
                m_Stage = RdPnpStagePostProcessed;
                return;

            case IRP_MN_QUERY_CAPABILITIES:
                if (NT_SUCCESS(Status))
                    CopyCapabilities();
                m_Stage = RdPnpStagePostProcessed;
                return;

            case IRP_MN_QUERY_PNP_DEVICE_STATE:
                if (m_Fdo->IsDisabled())
                {
                    /* PnP tears the device down once it reads this */
                    m_Irp->IoStatus.Information |= PNP_DEVICE_FAILED;
                    m_Irp->IoStatus.Status = STATUS_SUCCESS;
                    if (m_Fdo->m_Process != NULL)
                        m_Fdo->m_Process->DisableProcess();
                }
                m_Stage = RdPnpStagePostProcessed;
                return;

            default:
                break;
        }
    }

    /* Success and requests nobody handled go down, failures come back up */
    if (NT_SUCCESS(Status) || Status == STATUS_NOT_SUPPORTED)
        m_Stage = RdPnpStagePostProcessed;
    else
        m_Stage = RdPnpStagePostCompleted;
}

VOID
RdPnpTracker::PreCompletion(VOID)
{
    NTSTATUS Status;

    m_Stage = RdPnpStagePreCompleted;

    if (m_Major != IRP_MJ_PNP)
        return;

    if (m_Minor == IRP_MN_START_DEVICE && NT_SUCCESS(m_Irp->IoStatus.Status))
    {
        Status = m_Fdo->StoreResources(m_Irp);
        if (!NT_SUCCESS(Status))
            m_Irp->IoStatus.Status = Status;
    }
    else if (m_Minor == IRP_MN_QUERY_PNP_DEVICE_STATE && m_Fdo->IsDisabled())
    {
        m_Irp->IoStatus.Information |= PNP_DEVICE_FAILED;
        m_Irp->IoStatus.Status = STATUS_SUCCESS;
    }
}

VOID
RdPnpTracker::PostCompletion(VOID)
{
    m_Stage = RdPnpStagePostCompleted;

    if (m_Major != IRP_MJ_PNP)
        return;

    if (m_Minor == IRP_MN_START_DEVICE)
    {
        /* Only the first good start counts */
        if (!NT_SUCCESS(m_Fdo->m_StartDeviceStatus))
            m_Fdo->m_StartDeviceStatus = m_Irp->IoStatus.Status;

        DPRINT1("WUDFRd: %S started (0x%lx)\n", m_Fdo->Name(), m_Irp->IoStatus.Status);
    }
    else if (m_Minor == IRP_MN_QUERY_CAPABILITIES && NT_SUCCESS(m_Irp->IoStatus.Status))
    {
        CopyCapabilities();
    }
}

/**
 * @brief After the host saw REMOVE: close the device stack, then the host process, then let REMOVE go down.
 */
VOID
RdPnpTracker::RemoveAfterHost(VOID)
{
    ReflectorFdo *Fdo = m_Fdo;
    WUDF_PROBLEM Problem;

    /* REMOVE holds no lock past this point; MarkForDelete waits for everything else */
    Fdo->ReleaseRemoveLock(m_Irp, IRP_MJ_PNP);
    Fdo->PrepareForDelete();
    Fdo->SendCloseDeviceStack();

    if (Fdo->m_Ctrl != NULL && Fdo->m_Ctrl->OpenHandles() != 0)
    {
        RdFillProblem(&Problem, WudfProblem_LeakingHandle, WudfMsg_IRP, STATUS_DRIVER_INTERNAL_ERROR);
        Problem.ExitCode = WdfHostExit_StillActive;
        Fdo->DisableDevice(&Problem);
    }

    /* CloseProcess may already be gone through DisableDevice; then wait for it to finish */
    if (NT_SUCCESS(Fdo->m_OpenProcessStatus) && !NT_SUCCESS(Fdo->SendCloseProcess()))
        KeWaitForSingleObject(&Fdo->m_CloseProcessDone, Executive, KernelMode, FALSE, NULL);

    m_Irp->IoStatus.Status = STATUS_SUCCESS;
    m_Stage = RdPnpStageForwardAndForget;
}

/* FDO side */

/**
 * @brief Upper filters would see I/O the host never does; only driver verifier may sit on top.
 */
NTSTATUS
ReflectorFdo::CheckUpperDrivers(VOID)
{
    UNICODE_STRING Verifier = RTL_CONSTANT_STRING(RD_VERIFIER_DRIVER_NAME);
    PDEVICE_OBJECT Top;
    PDEVICE_OBJECT Next;
    NTSTATUS Status = STATUS_SUCCESS;

    Top = IoGetAttachedDeviceReference(m_DeviceObject);
    if (Top == NULL)
        return STATUS_INTERNAL_ERROR;

    if (m_KernelModeClientPolicy != RD_KERNEL_CLIENTS_ALLOW)
    {
        while (Top != m_DeviceObject)
        {
            if (!RtlPrefixUnicodeString(&Verifier, &Top->DriverObject->DriverName, FALSE))
            {
                DPRINT1("WUDFRd: %wZ is attached above %S\n", &Top->DriverObject->DriverName, m_Name);
                Status = STATUS_DEVICE_CONFIGURATION_ERROR;
                break;
            }

            Next = IoGetLowerDeviceObject(Top);
            ObDereferenceObject(Top);
            Top = Next;
            if (Top == NULL)
                return STATUS_INTERNAL_ERROR;
        }
    }

    ObDereferenceObject(Top);
    return Status;
}

NTSTATUS
ReflectorFdo::StoreResources(
    _In_ PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    PCM_RESOURCE_LIST Raw = Stack->Parameters.StartDevice.AllocatedResources;
    PCM_RESOURCE_LIST Translated = Stack->Parameters.StartDevice.AllocatedResourcesTranslated;
    ULONG RawCb = RdResourceListSize(Raw);
    ULONG TranslatedCb = RdResourceListSize(Translated);

    ClearResources();

    if (RawCb + TranslatedCb == 0)
        return STATUS_SUCCESS;

    if (RawCb != 0)
    {
        m_RawResources = (PCM_RESOURCE_LIST)ExAllocatePool2(POOL_FLAG_NON_PAGED, RawCb, RD_POOL_TAG);
        if (m_RawResources == NULL)
            goto Fail;

        RtlCopyMemory(m_RawResources, Raw, RawCb);
    }

    if (TranslatedCb != 0)
    {
        m_TranslatedResources = (PCM_RESOURCE_LIST)ExAllocatePool2(POOL_FLAG_NON_PAGED, TranslatedCb, RD_POOL_TAG);
        if (m_TranslatedResources == NULL)
            goto Fail;

        RtlCopyMemory(m_TranslatedResources, Translated, TranslatedCb);
    }

    return STATUS_SUCCESS;

Fail:
    ClearResources();
    return STATUS_INSUFFICIENT_RESOURCES;
}

VOID
ReflectorFdo::ClearResources(VOID)
{
    if (m_RawResources != NULL)
    {
        ExFreePoolWithTag(m_RawResources, RD_POOL_TAG);
        m_RawResources = NULL;
    }

    if (m_TranslatedResources != NULL)
    {
        ExFreePoolWithTag(m_TranslatedResources, RD_POOL_TAG);
        m_TranslatedResources = NULL;
    }
}

RdPnpTracker *
ReflectorFdo::TakePreallocatedTracker(
    _In_ PIO_STACK_LOCATION Stack)
{
    RdPnpTracker **Slot = NULL;

    if (Stack->MajorFunction == IRP_MJ_PNP)
    {
        switch (Stack->MinorFunction)
        {
            case IRP_MN_REMOVE_DEVICE:
                Slot = &m_RemoveTracker;
                break;

            case IRP_MN_CANCEL_REMOVE_DEVICE:
            case IRP_MN_CANCEL_STOP_DEVICE:
                Slot = &m_CancelTracker;
                break;

            case IRP_MN_SURPRISE_REMOVAL:
                Slot = &m_SurpriseTracker;
                break;
        }
    }
    else if (Stack->MajorFunction == IRP_MJ_POWER && Stack->MinorFunction == IRP_MN_SET_POWER)
    {
        if (Stack->Parameters.Power.Type == SystemPowerState)
            Slot = &m_SystemPowerTracker;
        else if (Stack->Parameters.Power.Type == DevicePowerState)
            Slot = &m_DevicePowerTracker;
    }

    if (Slot == NULL)
        return NULL;

    return (RdPnpTracker *)InterlockedExchangePointer((PVOID *)Slot, NULL);
}

/* Puts a used SET_POWER tracker back so the next one cannot fail for memory */
VOID
ReflectorFdo::ReturnPowerTracker(
    _In_ RdPnpTracker *Tracker,
    _In_ POWER_STATE_TYPE Type)
{
    RdPnpTracker **Slot;

    if (m_MarkedForDelete)
        return;

    if (Type == SystemPowerState)
        Slot = &m_SystemPowerTracker;
    else if (Type == DevicePowerState)
        Slot = &m_DevicePowerTracker;
    else
        return;

    Tracker->AddRef();
    Tracker->Rewind();

    if (InterlockedCompareExchangePointer((PVOID *)Slot, Tracker, NULL) != NULL)
        Tracker->Release();
}

VOID
ReflectorFdo::ReleaseTrackers(VOID)
{
    RdPnpTracker **Slots[] =
    {
        &m_SurpriseTracker,
        &m_CancelTracker,
        &m_RemoveTracker,
        &m_SystemPowerTracker,
        &m_DevicePowerTracker
    };
    RdPnpTracker *Tracker;
    ULONG Index;

    for (Index = 0; Index < RTL_NUMBER_OF(Slots); Index++)
    {
        Tracker = (RdPnpTracker *)InterlockedExchangePointer((PVOID *)Slots[Index], NULL);
        if (Tracker != NULL)
            Tracker->Release();
    }
}

/* The FDO leaves the driver's list and gives up its spare trackers before REMOVE goes down */
VOID
ReflectorFdo::PrepareForDelete(VOID)
{
    m_MarkedForDelete = TRUE;
    m_Driver->RemoveFdo(this);
    ReleaseTrackers();
}

/**
 * @brief Entry for every PnP and power IRP on the FDO.
 */
NTSTATUS
ReflectorFdo::DispatchPnpPower(
    _In_ PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    UCHAR MajorFunction = Stack->MajorFunction;
    UCHAR MinorFunction = Stack->MinorFunction;
    PDEVICE_OBJECT Lower = m_LowerDevice;
    RdPnpTracker *Tracker;
    NTSTATUS Status;

    /* Only the power policy owner has a say in wake */
    if (MajorFunction == IRP_MJ_POWER && MinorFunction == IRP_MN_WAIT_WAKE && !m_PowerPolicyOwner)
    {
        PoStartNextPowerIrp(Irp);
        IoCopyCurrentIrpStackLocationToNext(Irp);
        Status = PoCallDriver(Lower, Irp);
        ReleaseRemoveLock(Irp, MajorFunction);
        return Status;
    }

    Tracker = TakePreallocatedTracker(Stack);
    if (Tracker == NULL)
    {
        Status = RdPnpTracker::Create(this,
                                      Irp,
                                      MajorFunction,
                                      MinorFunction,
                                      !NT_SUCCESS(HostReadyStatus()),
                                      &Tracker);
        if (!NT_SUCCESS(Status))
        {
            if (WudfPnpRoute(MajorFunction, MinorFunction) & WUDF_ROUTE_IGNORE_FAILURE)
            {
                if (MajorFunction == IRP_MJ_POWER)
                    PoStartNextPowerIrp(Irp);

                IoSkipCurrentIrpStackLocation(Irp);
                if (MajorFunction == IRP_MJ_POWER)
                    Status = PoCallDriver(Lower, Irp);
                else
                    Status = IoCallDriver(Lower, Irp);
            }
            else
            {
                Status = STATUS_INSUFFICIENT_RESOURCES;
                Irp->IoStatus.Status = Status;
                if (MajorFunction == IRP_MJ_POWER)
                    PoStartNextPowerIrp(Irp);

                IoCompleteRequest(Irp, IO_NO_INCREMENT);
            }

            ReleaseRemoveLock(Irp, MajorFunction);
            return Status;
        }
    }

    /* REMOVE may delete this FDO before Start returns */
    Tracker->Start(Irp);
    return STATUS_PENDING;
}
