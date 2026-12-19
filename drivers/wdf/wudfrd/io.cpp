/*
 * PROJECT:     ReactOS User Mode Driver Framework Reflector
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     File and I/O requests reflected to the host
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "wudfrd.h"
#include <pseh/pseh2.h>

#define NDEBUG
#include <debug.h>

extern "C"
NTSTATUS
NTAPI
AlpcCreateSecurityContext(
    _In_ HANDLE PortHandle,
    _In_ PETHREAD Thread,
    _Reserved_ ULONG Flags,
    _Inout_ PALPC_SECURITY_ATTR SecurityAttribute);

typedef
PEPROCESS
(NTAPI *PFN_RD_INITIATOR_PROCESS)(
    _In_ PFILE_OBJECT FileObject);

typedef
NTSTATUS
(NTAPI *PFN_RD_ACTIVITY_ID)(
    _In_ PIRP Irp,
    _Out_ LPGUID Guid);

/* A cancel the host could not match yet is sent again after a short wait */
#define RD_CANCEL_ATTEMPTS 50
#define RD_CANCEL_RETRY_DELAY (-100000LL)

/* The host may ask for a buffer before the send returned the message id */
#define RD_LOOKUP_ATTEMPTS 1000
#define RD_LOOKUP_DELAY (-10000LL)

static volatile LONG64 RdLastRequestId;

static DRIVER_CANCEL RdCancelIo;
static IO_WORKITEM_ROUTINE RdCancelWorker;

static
PCSTR
RdMessageName(
    _In_ UCHAR Message)
{
    switch (Message)
    {
        case WudfMsg_CREATE:
            return "CREATE";
        case WudfMsg_CLOSE:
            return "CLOSE";
        case WudfMsg_CLEANUP:
            return "CLEANUP";
        case WudfMsg_READ:
            return "READ";
        case WudfMsg_WRITE:
            return "WRITE";
        case WudfMsg_IOCONTROL:
            return "IOCONTROL";
        default:
            return "I/O";
    }
}

static
PVOID
RdSystemRoutine(
    _In_ PCWSTR Name)
{
    UNICODE_STRING String;

    RtlInitUnicodeString(&String, Name);
    return MmGetSystemRoutineAddress(&String);
}

static
ULONG
RdInitiatorProcessId(
    _In_ PFILE_OBJECT FileObject)
{
    PFN_RD_INITIATOR_PROCESS Routine;
    PEPROCESS Process;

    Routine = (PFN_RD_INITIATOR_PROCESS)RdSystemRoutine(L"IoGetInitiatorProcess");
    if (Routine == NULL)
        return 0;

    Process = Routine(FileObject);
    return (Process != NULL) ? HandleToUlong(PsGetProcessId(Process)) : 0;
}

static
RdFileContext *
RdFileFromObject(
    _In_opt_ PFILE_OBJECT FileObject,
    _In_ ReflectorFdo *Fdo)
{
    RdFileContext *File;

    if (FileObject == NULL || FileObject->FsContext == NULL)
        return NULL;

    File = (RdFileContext *)FileObject->FsContext;
    if (File->m_Signature != RD_FILE_SIGNATURE || File->m_Fdo != Fdo)
        return NULL;

    return File;
}

/* A request with a data view must be built, sent and freed in the system process */
static
VOID
RdDeleteLpc(
    _In_ KmLpcRequest *Lpc)
{
    KAPC_STATE ApcState;
    BOOLEAN Attached = FALSE;

    if (PsGetCurrentProcess() != PsInitialSystemProcess)
    {
        KeStackAttachProcess((PKPROCESS)PsInitialSystemProcess, &ApcState);
        Attached = TRUE;
    }

    delete Lpc;

    if (Attached)
        KeUnstackDetachProcess(&ApcState);
}

static
PVOID
RdXferAddress(
    _In_ PRD_XFER Xfer)
{
    if (Xfer->Address != NULL)
        return Xfer->Address;

    if (Xfer->Mdl == NULL)
        return NULL;

    return MmGetSystemAddressForMdlSafe(Xfer->Mdl, NormalPagePriority | MdlMappingNoExecute);
}

/* Frees the pool copy or unlocks the user pages behind one buffer */
static
VOID
RdDropXferCopy(
    _Inout_ PRD_XFER Xfer)
{
    if (Xfer->Flags & RD_XFER_POOL_COPY)
    {
        ExFreePoolWithTag(Xfer->Pool, RD_POOL_TAG);
        Xfer->Pool = NULL;
        Xfer->Address = NULL;
    }

    if (Xfer->Flags & RD_XFER_LOCKED_MDL)
    {
        MmUnlockPages(Xfer->Mdl);
        IoFreeMdl(Xfer->Mdl);
        Xfer->Mdl = NULL;
    }

    Xfer->Flags &= ~(RD_XFER_POOL_COPY | RD_XFER_LOCKED_MDL);
}

/* Undoes a host mapping in the host and copies a bounce buffer back */
static
VOID
RdUnmapXfer(
    _Inout_ PRD_XFER Xfer,
    _In_ PEPROCESS Host)
{
    KAPC_STATE ApcState;
    PVOID Target;

    if (Xfer->HostAddress != NULL)
    {
        if (PsGetCurrentProcess() != Host)
        {
            KeStackAttachProcess((PKPROCESS)Host, &ApcState);
            MmUnmapLockedPages(Xfer->HostAddress, (Xfer->MapMdl != NULL) ? Xfer->MapMdl : Xfer->Mdl);
            KeUnstackDetachProcess(&ApcState);
        }
        else
        {
            MmUnmapLockedPages(Xfer->HostAddress, (Xfer->MapMdl != NULL) ? Xfer->MapMdl : Xfer->Mdl);
        }

        Xfer->HostAddress = NULL;
    }

    if (Xfer->MapMdl == NULL)
        return;

    if (Xfer->Flags & RD_XFER_FROM_HOST)
    {
        Target = RdXferAddress(Xfer);
        if (Target != NULL)
            RtlCopyMemory(Target, Xfer->MapPool, Xfer->Length);
    }

    MmUnmapLockedPages(Xfer->MapPool, Xfer->MapMdl);
    MmFreePagesFromMdl(Xfer->MapMdl);
    ExFreePool(Xfer->MapMdl);
    Xfer->MapMdl = NULL;
    Xfer->MapPool = NULL;
}

static
VOID
RdLockXfers(
    _In_ RdIoRequest *Request)
{
    KeWaitForSingleObject(&Request->m_XferLock, Executive, KernelMode, FALSE, NULL);
}

static
VOID
RdUnlockXfers(
    _In_ RdIoRequest *Request)
{
    KeSetEvent(&Request->m_XferLock, IO_NO_INCREMENT, FALSE);
}

/* File context */

RdFileContext::RdFileContext(
    _In_ ReflectorFdo *Fdo,
    _In_ KPROCESSOR_MODE OpenMode) :
    m_Signature(RD_FILE_SIGNATURE),
    m_Fdo(Fdo),
    m_HostContext(NULL),
    m_Close(NULL),
    m_UserOpened(OpenMode == UserMode),
    m_CleanupSent(FALSE)
{
    RtlZeroMemory(m_Security, sizeof(m_Security));
}

RdFileContext::~RdFileContext()
{
    RdProcess *Process = m_Fdo->Process();
    KmLpcClient *Client;
    ULONG Index;

    for (Index = 0; Index < RD_REPLY_PORTS; Index++)
    {
        if (m_Security[Index] == NULL || Process == NULL)
            continue;

        Client = Process->Port((RD_HOST_PORT)Index);
        if (Client != NULL && Client->PortHandle() != NULL)
            ZwAlpcDeleteSecurityContext(Client->PortHandle(), 0, m_Security[Index]);
    }

    if (m_Close != NULL)
        delete m_Close;

    m_Signature = 0;
}

/**
 * @brief Captures the opener's token once per I/O port so the host can impersonate it later.
 */
NTSTATUS
RdFileContext::CaptureSecurity(
    _In_ PETHREAD Thread,
    _In_ const SECURITY_QUALITY_OF_SERVICE *Qos)
{
    RdProcess *Process = m_Fdo->Process();
    SECURITY_QUALITY_OF_SERVICE Local = *Qos;
    ALPC_SECURITY_ATTR Attribute;
    KmLpcClient *Client;
    ULONG Index;
    NTSTATUS Status;

    for (Index = 0; Index < RD_REPLY_PORTS; Index++)
    {
        Client = Process->Port((RD_HOST_PORT)Index);
        if (Client == NULL)
            return STATUS_INVALID_DEVICE_STATE;

        RtlZeroMemory(&Attribute, sizeof(Attribute));
        Attribute.QoS = &Local;

        Status = AlpcCreateSecurityContext(Client->PortHandle(), Thread, 0, &Attribute);
        if (!NT_SUCCESS(Status))
            return Status;

        m_Security[Index] = Attribute.ContextHandle;
    }

    return STATUS_SUCCESS;
}

/* Request */

RdIoRequest::RdIoRequest(
    _In_ ReflectorFdo *Fdo,
    _In_ PIRP Irp,
    _In_ UCHAR Message,
    _In_ RD_HOST_PORT Which) :
    m_Fdo(Fdo),
    m_Irp(Irp),
    m_MajorFunction(IoGetCurrentIrpStackLocation(Irp)->MajorFunction),
    m_Message(Message),
    m_Which(Which),
    m_Lpc(NULL),
    m_OwnsLpc(TRUE),
    m_File(NULL),
    m_RequestId((ULONG64)InterlockedIncrement64(&RdLastRequestId)),
    m_MessageId(0),
    m_Sent(FALSE),
    m_Finished(FALSE),
    m_BytesCopied(0),
    m_CopiedIntoIrp(FALSE),
    m_CancelItem(NULL),
    m_References(1)
{
    InitializeListHead(&m_Link);
    RtlZeroMemory(m_Xfer, sizeof(m_Xfer));
    KeInitializeEvent(&m_XferLock, SynchronizationEvent, TRUE);
}

RdIoRequest::~RdIoRequest()
{
    if (m_CancelItem != NULL)
        IoFreeWorkItem(m_CancelItem);

    if (m_Lpc != NULL && m_OwnsLpc)
        RdDeleteLpc(m_Lpc);
}

VOID
RdIoRequest::Release(VOID)
{
    if (InterlockedDecrement(&m_References) == 0)
        delete this;
}

/* Host process side: reply callbacks and the list of requests the host holds */

NTSTATUS
RdProcess::WatchReplies(VOID)
{
    ALPC_PORT_CALLBACK_INFORMATION Information;
    OBJECT_ATTRIBUTES Attributes;
    PRD_REPLY_SINK Sink;
    ULONG Index;
    NTSTATUS Status;

    for (Index = 0; Index < RD_REPLY_PORTS; Index++)
    {
        Sink = &m_Sinks[Index];
        if (m_Ports[Index] == NULL || Sink->Object != NULL)
            continue;

        Sink->Owner = this;
        Sink->Which = (RD_HOST_PORT)Index;

        InitializeObjectAttributes(&Attributes, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
        Status = ExCreateCallback(&Sink->Object, &Attributes, TRUE, FALSE);
        if (!NT_SUCCESS(Status))
        {
            Sink->Object = NULL;
            return Status;
        }

        Sink->Registration = ExRegisterCallback(Sink->Object, ReplyArrived, Sink);
        if (Sink->Registration == NULL)
            return STATUS_INSUFFICIENT_RESOURCES;

        Information.Callback = Sink->Object;
        Information.Context = Sink;
        Status = ZwAlpcSetInformation(m_Ports[Index]->PortHandle(),
                                      AlpcRegisterCallbackInformation,
                                      &Information,
                                      sizeof(Information));
        if (!NT_SUCCESS(Status))
            return Status;
    }

    return STATUS_SUCCESS;
}

/* Waits for running callbacks; the ports drop their own object references when they close */
VOID
RdProcess::StopWatchingReplies(VOID)
{
    PRD_REPLY_SINK Sink;
    ULONG Index;

    for (Index = 0; Index < RD_REPLY_PORTS; Index++)
    {
        Sink = &m_Sinks[Index];

        if (Sink->Registration != NULL)
        {
            ExUnregisterCallback(Sink->Registration);
            Sink->Registration = NULL;
        }

        if (Sink->Object != NULL)
        {
            ObDereferenceObject(Sink->Object);
            Sink->Object = NULL;
        }
    }
}

VOID
NTAPI
RdProcess::ReplyArrived(
    _In_opt_ PVOID CallbackContext,
    _In_opt_ PVOID Argument1,
    _In_opt_ PVOID Argument2)
{
    PRD_REPLY_SINK Sink = (PRD_REPLY_SINK)CallbackContext;

    UNREFERENCED_PARAMETER(Argument1);
    UNREFERENCED_PARAMETER(Argument2);

    if (Sink != NULL && Sink->Owner != NULL)
        Sink->Owner->DrainReplies(Sink->Which);
}

/**
 * @brief Takes every message waiting on a callback port. A reply finds its request through
 * the message context; a closed port fails everything the host still holds.
 */
VOID
RdProcess::DrainReplies(
    _In_ RD_HOST_PORT Which)
{
    KmLpcClient *Client = m_Ports[Which];
    PALPC_MESSAGE_ATTRIBUTES Attributes;
    PALPC_CONTEXT_ATTR Context;
    PPORT_MESSAGE Message;
    RdIoRequest *Request;
    LARGE_INTEGER NoWait;
    SIZE_T AttributesCb = 0;
    SIZE_T MessageCb;
    SIZE_T ReceivedCb;
    SIZE_T Needed;
    PUCHAR Block;
    USHORT Type;
    NTSTATUS Status;

    if (Client == NULL || Client->PortHandle() == NULL)
        return;

    AlpcInitializeMessageAttribute(ALPC_MESSAGE_CONTEXT_ATTRIBUTE, NULL, 0, &AttributesCb);
    AttributesCb = (AttributesCb + sizeof(ULONGLONG) - 1) & ~(SIZE_T)(sizeof(ULONGLONG) - 1);
    MessageCb = m_IsCompanion ? RD_COMPANION_MAX_MESSAGE_LENGTH : RD_MAX_MESSAGE_LENGTH;

    Block = (PUCHAR)ExAllocatePool2(POOL_FLAG_NON_PAGED, AttributesCb + MessageCb, RD_POOL_TAG);
    if (Block == NULL)
    {
        DPRINT1("WUDFRd: No memory to drain host port %d\n", Which);
        return;
    }

    Attributes = (PALPC_MESSAGE_ATTRIBUTES)Block;
    Message = (PPORT_MESSAGE)(Block + AttributesCb);

    for (;;)
    {
        AlpcInitializeMessageAttribute(ALPC_MESSAGE_CONTEXT_ATTRIBUTE, Attributes, AttributesCb, &Needed);
        ReceivedCb = MessageCb;
        NoWait.QuadPart = 0;

        Status = ZwAlpcSendWaitReceivePort(Client->PortHandle(),
                                           0,
                                           NULL,
                                           NULL,
                                           Message,
                                           &ReceivedCb,
                                           Attributes,
                                           &NoWait);
        if (Status == STATUS_TIMEOUT)
            break;

        if (!NT_SUCCESS(Status))
        {
            DPRINT1("WUDFRd: Receive on host port %d failed (0x%lx)\n", Which, Status);
            break;
        }

        Type = Message->u2.s2.Type & 0xFF;
        if (Type == LPC_PORT_CLOSED || Type == LPC_CLIENT_DIED)
        {
            DPRINT1("WUDFRd: Host %lu closed port %d, failing its I/O\n", HandleToUlong(ProcessId()), Which);
            FailOutstandingIo();
            continue;
        }

        Context = (PALPC_CONTEXT_ATTR)AlpcGetMessageAttribute(Attributes, ALPC_MESSAGE_CONTEXT_ATTRIBUTE);
        Request = (RdIoRequest *)Context->MessageContext;
        if (Request == NULL || !UntrackIo(Request))
        {
            DPRINT1("WUDFRd: Message type %u on port %d matches no request\n", Type, Which);
            continue;
        }

        if (Type == LPC_REPLY)
            Request->m_Fdo->FinishIo(Request, (PWUDFMESSAGE_REPLY_HEADER)(Message + 1), Message->u1.s1.DataLength);
        else
            Request->m_Fdo->FinishIo(Request, NULL, 0);

        /* The list's reference */
        Request->Release();
    }

    ExFreePoolWithTag(Block, RD_POOL_TAG);
}

VOID
RdProcess::TrackIo(
    _In_ RdIoRequest *Request)
{
    KIRQL OldIrql;

    Request->Reference();

    KeAcquireSpinLock(&m_IoLock, &OldIrql);
    InsertTailList(&m_IoList, &Request->m_Link);
    KeReleaseSpinLock(&m_IoLock, OldIrql);
}

/* Only the caller that takes a request off the list may finish it */
BOOLEAN
RdProcess::UntrackIo(
    _In_ RdIoRequest *Request)
{
    PLIST_ENTRY Entry;
    BOOLEAN Found = FALSE;
    KIRQL OldIrql;

    KeAcquireSpinLock(&m_IoLock, &OldIrql);
    for (Entry = m_IoList.Flink; Entry != &m_IoList; Entry = Entry->Flink)
    {
        if (CONTAINING_RECORD(Entry, RdIoRequest, m_Link) == Request)
        {
            RemoveEntryList(Entry);
            InitializeListHead(Entry);
            Found = TRUE;
            break;
        }
    }
    KeReleaseSpinLock(&m_IoLock, OldIrql);

    return Found;
}

VOID
RdProcess::MarkSent(
    _In_ RdIoRequest *Request,
    _In_ ULONG MessageId)
{
    KIRQL OldIrql;

    KeAcquireSpinLock(&m_IoLock, &OldIrql);
    Request->m_MessageId = MessageId;
    Request->m_Sent = TRUE;
    KeReleaseSpinLock(&m_IoLock, OldIrql);
}

/**
 * @brief Finds a request the host asks about by message id. ALPC writes the id back
 * after the message is already queued, so a request still in its send is waited for.
 */
RdIoRequest *
RdProcess::ReferenceIo(
    _In_ ULONG MessageId,
    _In_ ReflectorFdo *Fdo)
{
    LARGE_INTEGER Delay;
    PLIST_ENTRY Entry;
    RdIoRequest *Request;
    RdIoRequest *Found;
    BOOLEAN Unsent;
    ULONG Attempt;
    KIRQL OldIrql;

    for (Attempt = 0; Attempt < RD_LOOKUP_ATTEMPTS; Attempt++)
    {
        Found = NULL;
        Unsent = FALSE;

        KeAcquireSpinLock(&m_IoLock, &OldIrql);
        for (Entry = m_IoList.Flink; Entry != &m_IoList; Entry = Entry->Flink)
        {
            Request = CONTAINING_RECORD(Entry, RdIoRequest, m_Link);
            if (!Request->m_Sent)
            {
                Unsent = TRUE;
                continue;
            }

            if (Request->m_MessageId == MessageId && Request->m_Fdo == Fdo)
            {
                Request->Reference();
                Found = Request;
                break;
            }
        }
        KeReleaseSpinLock(&m_IoLock, OldIrql);

        if (Found != NULL || !Unsent)
            return Found;

        Delay.QuadPart = RD_LOOKUP_DELAY;
        KeDelayExecutionThread(KernelMode, FALSE, &Delay);
    }

    return NULL;
}

VOID
RdProcess::FailOutstandingIo(VOID)
{
    RdIoRequest *Request;
    PLIST_ENTRY Entry;
    KIRQL OldIrql;

    for (;;)
    {
        KeAcquireSpinLock(&m_IoLock, &OldIrql);
        if (IsListEmpty(&m_IoList))
        {
            KeReleaseSpinLock(&m_IoLock, OldIrql);
            break;
        }

        Entry = RemoveHeadList(&m_IoList);
        InitializeListHead(Entry);
        KeReleaseSpinLock(&m_IoLock, OldIrql);

        Request = CONTAINING_RECORD(Entry, RdIoRequest, m_Link);
        Request->m_Fdo->FinishIo(Request, NULL, 0);
        Request->Release();
    }
}

/* FDO side */

static
VOID
NTAPI
RdCancelIo(
    _Inout_ PDEVICE_OBJECT DeviceObject,
    _Inout_ _IRQL_uses_cancel_ PIRP Irp)
{
    RdIoRequest *Request = (RdIoRequest *)Irp->Tail.Overlay.DriverContext[0];

    UNREFERENCED_PARAMETER(DeviceObject);

    /* Taken before the cancel lock goes so the completion cannot free it under us */
    Request->Reference();
    IoReleaseCancelSpinLock(Irp->CancelIrql);

    IoQueueWorkItem(Request->m_CancelItem, RdCancelWorker, DelayedWorkQueue, Request);
}

static
VOID
NTAPI
RdCancelWorker(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_opt_ PVOID Context)
{
    RdIoRequest *Request = (RdIoRequest *)Context;

    UNREFERENCED_PARAMETER(DeviceObject);

    Request->m_Fdo->SendCancel(Request);
    Request->Release();
}

/**
 * @brief Tells the host to cancel a request. The IRP still completes through its own reply.
 */
VOID
ReflectorFdo::SendCancel(
    _In_ RdIoRequest *Request)
{
    PWUDFMESSAGE_REPLY_HEADER Reply;
    PWUDFMESSAGE_CANCEL Message;
    KmLpcRequest *Lpc = NULL;
    LARGE_INTEGER Delay;
    ULONG Attempt;
    NTSTATUS Status;

    if (m_Process == NULL || m_Process->Port(RdHostPortIoEvent) == NULL)
        return;

    Status = KmLpcRequest::Create(m_Process->Port(RdHostPortIoEvent),
                                  sizeof(*Message),
                                  sizeof(*Reply),
                                  0,
                                  0,
                                  FALSE,
                                  &Lpc);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("WUDFRd: No cancel message for request %I64u (0x%lx)\n", Request->m_RequestId, Status);
        return;
    }

    for (Attempt = 0; Attempt < RD_CANCEL_ATTEMPTS && !Request->m_Finished; Attempt++)
    {
        Message = (PWUDFMESSAGE_CANCEL)Lpc->Body(sizeof(*Message));
        RtlZeroMemory(Message, sizeof(*Message));
        Message->IoHeader.Header.Message = WudfMsg_Cancel;
        Message->IoHeader.Irp = Request->m_Irp;
        Message->IoHeader.RequestId = Request->m_RequestId;
        Message->RequestIdToCancel = Request->m_RequestId;

        Reply = Lpc->SendWait(RdSecondsToTimeout(HostTimeoutSeconds(FALSE)), &Status);
        if (Reply == NULL)
        {
            DPRINT1("WUDFRd: Cancel of request %I64u not sent (0x%lx)\n", Request->m_RequestId, Status);
            break;
        }

        DPRINT1("WUDFRd: Cancel of %s request %I64u: 0x%lx\n",
                RdMessageName(Request->m_Message),
                Request->m_RequestId,
                Reply->NtStatus);

        if (Reply->NtStatus != STATUS_RETRY)
            break;

        Delay.QuadPart = RD_CANCEL_RETRY_DELAY;
        KeDelayExecutionThread(KernelMode, FALSE, &Delay);
    }

    delete Lpc;
}

VOID
ReflectorFdo::FillIoHeader(
    _In_ PIRP Irp,
    _In_ RdIoRequest *Request,
    _Out_ PWUDFMESSAGE_IO_HEADER Header,
    _In_ UCHAR Message)
{
    PFN_RD_ACTIVITY_ID ActivityRoutine;
    GUID ActivityId;

    Header->Header.Message = Message;
    Header->Irp = Irp;
    Header->RequestId = Request->m_RequestId;
    Header->ProcessId = IoGetRequestorProcessId(Irp);
#ifdef _WIN64
    Header->Is32bitProcess = IoIs32bitProcess(Irp) ? 1 : 0;
#else
    Header->Is32bitProcess = 1;
#endif
    Header->RequestorMode = (CHAR)Irp->RequestorMode;
    Header->DirectMappedTransfer = 0;
    Header->IsActivityIdSet = 0;

    ActivityRoutine = (PFN_RD_ACTIVITY_ID)RdSystemRoutine(L"IoGetActivityIdIrp");
    if (ActivityRoutine != NULL && NT_SUCCESS(ActivityRoutine(Irp, &ActivityId)))
    {
        Header->IsActivityIdSet = 1;
        Header->ActivityId = ActivityId;
    }
}

/* Only transfers that span enough whole pages are mapped into the host */
BOOLEAN
ReflectorFdo::WantsMapping(
    _In_ PMDL Mdl,
    _In_ ULONG Length)
{
    ULONG Pages = ADDRESS_AND_SIZE_TO_SPAN_PAGES(MmGetMdlVirtualAddress(Mdl), Length);

    return ((ULONGLONG)Pages * PAGE_SIZE) >= m_DirectThreshold;
}

/**
 * @brief Decides where one buffer of the IRP comes from. Kernel buffers and MDLs are used
 * as they are; user buffers are locked when the host writes or maps them and copied otherwise.
 */
NTSTATUS
ReflectorFdo::PrepareXfer(
    _In_ PIRP Irp,
    _Inout_ RdIoRequest *Request,
    _In_ ULONG Index,
    _In_ ULONG Flags,
    _In_ ULONG Length,
    _In_opt_ PVOID Address,
    _In_opt_ PMDL Mdl,
    _In_ BOOLEAN UserBuffer)
{
    PRD_XFER Xfer = &Request->m_Xfer[Index];
    LOCK_OPERATION Operation;
    NTSTATUS Status = STATUS_SUCCESS;

    UNREFERENCED_PARAMETER(Irp);

    if (Length == 0 || (Address == NULL && Mdl == NULL))
        return STATUS_SUCCESS;

    Xfer->Flags = Flags;
    Xfer->Length = Length;

    if (Mdl != NULL)
    {
        Xfer->Mdl = Mdl;
        if ((Xfer->Flags & RD_XFER_MAP) && !WantsMapping(Mdl, Length))
            Xfer->Flags &= ~RD_XFER_MAP;
        return STATUS_SUCCESS;
    }

    if (!UserBuffer)
    {
        Xfer->Address = Address;
        Xfer->Flags &= ~RD_XFER_MAP;
        return STATUS_SUCCESS;
    }

    if (Xfer->Flags & (RD_XFER_FROM_HOST | RD_XFER_MAP))
    {
        Mdl = IoAllocateMdl(Address, Length, FALSE, FALSE, NULL);
        if (Mdl == NULL)
            return STATUS_INSUFFICIENT_RESOURCES;

        if ((Flags & RD_XFER_FROM_HOST) && (Flags & RD_XFER_TO_HOST))
            Operation = IoModifyAccess;
        else if (Flags & RD_XFER_FROM_HOST)
            Operation = IoWriteAccess;
        else
            Operation = IoReadAccess;

        _SEH2_TRY
        {
            MmProbeAndLockPages(Mdl, UserMode, Operation);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;

        if (!NT_SUCCESS(Status))
        {
            IoFreeMdl(Mdl);
            Xfer->Flags = 0;
            return Status;
        }

        Xfer->Mdl = Mdl;
        Xfer->Flags |= RD_XFER_LOCKED_MDL;
        if ((Xfer->Flags & RD_XFER_MAP) && !WantsMapping(Mdl, Length))
            Xfer->Flags &= ~RD_XFER_MAP;
        return STATUS_SUCCESS;
    }

    Xfer->Pool = ExAllocatePool2(POOL_FLAG_NON_PAGED, Length, RD_POOL_TAG);
    if (Xfer->Pool == NULL)
    {
        Xfer->Flags = 0;
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    _SEH2_TRY
    {
        ProbeForRead(Address, Length, 1);
        RtlCopyMemory(Xfer->Pool, Address, Length);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    if (!NT_SUCCESS(Status))
    {
        ExFreePoolWithTag(Xfer->Pool, RD_POOL_TAG);
        Xfer->Pool = NULL;
        Xfer->Flags = 0;
        return Status;
    }

    Xfer->Address = Xfer->Pool;
    Xfer->Flags |= RD_XFER_POOL_COPY;
    return STATUS_SUCCESS;
}

NTSTATUS
ReflectorFdo::FindFileContext(
    _In_ PIRP Irp,
    _Outptr_result_maybenull_ RdFileContext **File)
{
    *File = RdFileFromObject(IoGetCurrentIrpStackLocation(Irp)->FileObject, this);

    /* A file the host never saw sends the request to the device stack itself */
    return STATUS_SUCCESS;
}

/**
 * @brief Puts the request on the host's list and sends it. From here on the IRP is pending
 * and only a reply, a lost host or the send failure completes it.
 */
NTSTATUS
ReflectorFdo::StartIo(
    _In_ RdIoRequest *Request)
{
    PIRP Irp = Request->m_Irp;
    BOOLEAN Cancelable;
    NTSTATUS Status;

    IoMarkIrpPending(Irp);

    Cancelable = (Request->m_Message != WudfMsg_CLOSE && Request->m_Message != WudfMsg_CLEANUP);
    if (Cancelable)
    {
        Request->m_CancelItem = IoAllocateWorkItem(m_DeviceObject);
        if (Request->m_CancelItem == NULL)
        {
            AbortIo(Request, STATUS_INSUFFICIENT_RESOURCES);
            return STATUS_PENDING;
        }
    }

    Request->m_Lpc->SetMessageContext(Request);
    Irp->Tail.Overlay.DriverContext[0] = Request;

    m_Process->TrackIo(Request);

    if (Cancelable)
    {
        IoSetCancelRoutine(Irp, RdCancelIo);
        if (Irp->Cancel && IoSetCancelRoutine(Irp, NULL) != NULL)
        {
            if (m_Process->UntrackIo(Request))
            {
                AbortIo(Request, STATUS_CANCELLED);
                Request->Release();
            }
            return STATUS_PENDING;
        }
    }

    DPRINT1("WUDFRd: %s request %I64u for %S to host (irp %p, mode %d, pid %lu)\n",
            RdMessageName(Request->m_Message),
            Request->m_RequestId,
            m_Name,
            Irp,
            Irp->RequestorMode,
            IoGetRequestorProcessId(Irp));

    /* The reply may complete the request before the send returns */
    Request->Reference();

    Status = Request->m_Lpc->Send();
    if (NT_SUCCESS(Status))
    {
        m_Process->MarkSent(Request, Request->m_Lpc->SentMessageId());
    }
    else
    {
        DPRINT1("WUDFRd: Sending %s request %I64u failed (0x%lx)\n",
                RdMessageName(Request->m_Message),
                Request->m_RequestId,
                Status);

        if (m_Process->UntrackIo(Request))
        {
            AbortIo(Request, Status);
            Request->Release();
        }
    }

    Request->Release();
    return STATUS_PENDING;
}

/* A request the host never saw: close and cleanup still succeed */
VOID
ReflectorFdo::AbortIo(
    _In_ RdIoRequest *Request,
    _In_ NTSTATUS Status)
{
    PIRP Irp = Request->m_Irp;

    if (Request->m_CancelItem != NULL && IoSetCancelRoutine(Irp, NULL) == NULL)
    {
        KIRQL Irql;

        IoAcquireCancelSpinLock(&Irql);
        IoReleaseCancelSpinLock(Irql);
    }

    if (Request->m_Message == WudfMsg_CLOSE || Request->m_Message == WudfMsg_CLEANUP)
        Status = STATUS_SUCCESS;

    EndIo(Request, Status, 0);
}

/**
 * @brief Turns a host reply, or the loss of the host when Reply is NULL, into the IRP status.
 */
VOID
ReflectorFdo::FinishIo(
    _In_ RdIoRequest *Request,
    _In_reads_bytes_opt_(ReplyCb) const WUDFMESSAGE_REPLY_HEADER *Reply,
    _In_ SIZE_T ReplyCb)
{
    PIRP Irp = Request->m_Irp;
    ULONG_PTR Information = 0;
    ULONG_PTR Copied;
    WUDF_PROBLEM Problem;
    BOOLEAN HaveProblem = FALSE;
    SIZE_T WantedCb;
    NTSTATUS Status;

    if (Request->m_CancelItem != NULL && IoSetCancelRoutine(Irp, NULL) == NULL)
    {
        KIRQL Irql;

        /* The cancel routine already holds its own reference to the request */
        IoAcquireCancelSpinLock(&Irql);
        IoReleaseCancelSpinLock(Irql);
    }

    switch (Request->m_Message)
    {
        case WudfMsg_CREATE:
            WantedCb = sizeof(WUDFMESSAGE_CREATE_REPLY);
            break;
        case WudfMsg_CLOSE:
        case WudfMsg_CLEANUP:
            WantedCb = sizeof(WUDFMESSAGE_REPLY_HEADER);
            break;
        default:
            WantedCb = sizeof(WUDFMESSAGE_IO_REPLY);
            break;
    }

    if (Reply == NULL)
    {
        RdFillProblem(&Problem, WudfProblem_Disconnect, Request->m_Message, STATUS_DRIVER_PROCESS_TERMINATED);
        HaveProblem = TRUE;
    }
    else if (ReplyCb < WantedCb)
    {
        RdFillProblem(&Problem, WudfProblem_InvalidReply, Request->m_Message, STATUS_INVALID_PARAMETER);
        HaveProblem = TRUE;
    }

    if (HaveProblem)
    {
        Problem.Operation = WudfOperation_IO;
        Status = STATUS_DRIVER_PROCESS_TERMINATED;

        /* A lost reply to an I/O request only fails that request */
        if (Reply != NULL || Request->m_Message == WudfMsg_CREATE ||
            Request->m_Message == WudfMsg_CLOSE || Request->m_Message == WudfMsg_CLEANUP)
        {
            DisableDevice(&Problem);
        }
    }
    else
    {
        Status = Reply->NtStatus;
    }

    switch (Request->m_Message)
    {
        case WudfMsg_CREATE:
            if (!HaveProblem && NT_SUCCESS(Status))
            {
                Request->m_File->m_HostContext = ((const WUDFMESSAGE_CREATE_REPLY *)Reply)->CreateContext;
                InterlockedIncrement(&m_OpenFiles);
            }
            break;

        case WudfMsg_CLEANUP:
        case WudfMsg_CLOSE:
            if (!HaveProblem && !NT_SUCCESS(Status))
            {
                RdFillProblem(&Problem,
                              WudfProblem_FailedCriticalOperation,
                              Request->m_Message,
                              Status);
                Problem.Operation = (Request->m_Message == WudfMsg_CLOSE) ? WudfOperation_Close : WudfOperation_Cleanup;
                DisableDevice(&Problem);
            }
            Status = STATUS_SUCCESS;
            break;

        default:
            if (HaveProblem)
                break;

            Information = (ULONG_PTR)((const WUDFMESSAGE_IO_REPLY *)Reply)->Information;

            /* The I/O manager copies Information bytes out of a buffered IRP; only what the host wrote may leave */
            if ((Irp->Flags & (IRP_BUFFERED_IO | IRP_INPUT_OPERATION)) == (IRP_BUFFERED_IO | IRP_INPUT_OPERATION) &&
                !NT_ERROR(Status) && Status != STATUS_VERIFY_REQUIRED)
            {
                Copied = Request->m_CopiedIntoIrp ? Request->m_BytesCopied : 0;
                if (Information > Copied)
                {
                    if (NT_WARNING(Status))
                    {
                        Information = Copied;
                    }
                    else
                    {
                        DPRINT1("WUDFRd: Host claims 0x%Ix bytes for request %I64u, only 0x%Ix copied\n",
                                Information,
                                Request->m_RequestId,
                                Copied);

                        RdFillProblem(&Problem, WudfProblem_InvalidReply, WudfMsg_IRP, STATUS_INVALID_DEVICE_REQUEST);
                        Problem.Operation = WudfOperation_IO;
                        DisableDevice(&Problem);
                        Status = STATUS_DRIVER_PROCESS_TERMINATED;
                        Information = 0;
                    }
                }
            }
            break;
    }

    EndIo(Request, Status, Information);
}

/* Frees the transfer state, completes the IRP and drops the file of a finished open or close */
VOID
ReflectorFdo::EndIo(
    _In_ RdIoRequest *Request,
    _In_ NTSTATUS Status,
    _In_ ULONG_PTR Information)
{
    PIRP Irp = Request->m_Irp;
    PFILE_OBJECT FileObject = IoGetCurrentIrpStackLocation(Irp)->FileObject;
    PEPROCESS Host = (m_Process != NULL) ? m_Process->m_Process : NULL;
    RdFileContext *File = NULL;
    ULONG Index;

    RdLockXfers(Request);
    Request->m_Finished = TRUE;
    for (Index = 0; Index < IrpBufferIndexMax; Index++)
    {
        if (Host != NULL)
            RdUnmapXfer(&Request->m_Xfer[Index], Host);
        RdDropXferCopy(&Request->m_Xfer[Index]);
    }
    RdUnlockXfers(Request);

    if ((Request->m_Message == WudfMsg_CREATE && !NT_SUCCESS(Status)) || Request->m_Message == WudfMsg_CLOSE)
    {
        File = Request->m_File;
        Request->m_File = NULL;
        if (FileObject != NULL)
            FileObject->FsContext = NULL;

        if (Request->m_Message == WudfMsg_CLOSE && File != NULL && File->m_HostContext != NULL)
            InterlockedDecrement(&m_OpenFiles);
    }

    DPRINT1("WUDFRd: %s request %I64u done: 0x%lx, info 0x%Ix\n",
            RdMessageName(Request->m_Message),
            Request->m_RequestId,
            Status,
            Information);

    Irp->IoStatus.Status = Status;
    Irp->IoStatus.Information = Information;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    ReleaseRemoveLock(Irp, Request->m_MajorFunction);

    /* The open's hold on the device goes last */
    if (File != NULL)
    {
        delete File;
        IoReleaseRemoveLock(m_RemoveLock, FileObject);
    }
}

/**
 * @brief IRP_MJ_CREATE: the host builds its file object and runs the driver's open.
 */
NTSTATUS
ReflectorFdo::OnCreate(
    _In_ PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    PIO_SECURITY_CONTEXT Security = Stack->Parameters.Create.SecurityContext;
    PFILE_OBJECT FileObject = Stack->FileObject;
    SECURITY_QUALITY_OF_SERVICE Qos;
    PWUDFMESSAGE_CREATE Message;
    RdFileContext *Related;
    RdFileContext *File;
    RdIoRequest *Request;
    KAPC_STATE ApcState;
    ULONG NameCb;
    NTSTATUS Status;

    if (Irp->RequestorMode != UserMode && m_KernelModeClientPolicy != RD_KERNEL_CLIENTS_ALLOW)
    {
        DPRINT1("WUDFRd: Kernel mode open of %S refused by policy\n", m_Name);
        return CompleteAndRelease(Irp, STATUS_INVALID_DEVICE_REQUEST);
    }

    if (FileObject == NULL)
        return CompleteAndRelease(Irp, STATUS_INVALID_DEVICE_REQUEST);

    if (m_Process == NULL || IsDisabled() || m_DevnodeContext == NULL ||
        m_Process->Port(RdHostPortIoEvent) == NULL || m_Process->Port(RdHostPortIoCancel) == NULL)
    {
        return CompleteAndRelease(Irp, STATUS_INVALID_DEVICE_STATE);
    }

    /* Every open file keeps the device until its close */
    Status = IoAcquireRemoveLock(m_RemoveLock, FileObject);
    if (!NT_SUCCESS(Status))
        return CompleteAndRelease(Irp, Status);

    File = new RdFileContext(this, Irp->RequestorMode);
    if (File == NULL)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Fail;
    }

    if (m_AllowImpersonation && Security != NULL && Security->SecurityQos != NULL)
    {
        Qos = *Security->SecurityQos;
        if (Qos.ImpersonationLevel > m_ImpersonationLevel)
            Qos.ImpersonationLevel = m_ImpersonationLevel;

        Status = File->CaptureSecurity(Irp->Tail.Overlay.Thread, &Qos);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("WUDFRd: No security context for an open of %S (0x%lx)\n", m_Name, Status);
            goto Fail;
        }
    }

    /* The close must go out even when memory is short */
    Status = KmLpcRequest::Create(m_Process->Port(RdHostPortIoEvent),
                                  sizeof(WUDFMESSAGE_CLOSE),
                                  sizeof(WUDFMESSAGE_REPLY_HEADER),
                                  0,
                                  0,
                                  TRUE,
                                  &File->m_Close);
    if (!NT_SUCCESS(Status))
        goto Fail;

    Request = new RdIoRequest(this, Irp, WudfMsg_CREATE, RdHostPortIoEvent);
    if (Request == NULL)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Fail;
    }

    Request->m_File = File;
    FileObject->FsContext = File;
    NameCb = FileObject->FileName.Length;

    /* The name travels in a view that must not land in the opener's process */
    KeStackAttachProcess((PKPROCESS)PsInitialSystemProcess, &ApcState);

    Status = KmLpcRequest::Create(m_Process->Port(RdHostPortIoEvent),
                                  sizeof(WUDFMESSAGE_CREATE),
                                  sizeof(WUDFMESSAGE_CREATE_REPLY),
                                  NameCb,
                                  0,
                                  TRUE,
                                  &Request->m_Lpc);
    if (!NT_SUCCESS(Status))
    {
        KeUnstackDetachProcess(&ApcState);
        IoMarkIrpPending(Irp);
        AbortIo(Request, Status);
        Request->Release();
        return STATUS_PENDING;
    }

    Message = (PWUDFMESSAGE_CREATE)Request->m_Lpc->Body(sizeof(*Message));
    RtlZeroMemory(Message, sizeof(*Message));
    FillIoHeader(Irp, Request, &Message->IoHeader, WudfMsg_CREATE);
    Message->DevnodeContext = m_DevnodeContext;
    Message->FileNameByteLength = NameCb;
    Message->Options = Stack->Parameters.Create.Options;
    Message->FileAttributes = Stack->Parameters.Create.FileAttributes;
    Message->ShareAccess = Stack->Parameters.Create.ShareAccess;
    Message->DesiredAccess = (Security != NULL) ? Security->DesiredAccess : 0;
    Message->InitiatorProcessId = RdInitiatorProcessId(FileObject);
    Message->RdFileObjectContext = (RD_FILE_OBJECT_CONTEXT)FileObject;

    Related = RdFileFromObject(FileObject->RelatedFileObject, this);
    if (Related != NULL)
        Message->RelatedCreateContext = Related->m_HostContext;

    if (NameCb != 0)
        Request->m_Lpc->CopyData(FileObject->FileName.Buffer, NameCb, 0);

    Request->m_Lpc->SetSecurity(File->Security(RdHostPortIoEvent));

    Status = StartIo(Request);
    KeUnstackDetachProcess(&ApcState);

    Request->Release();
    return Status;

Fail:
    if (File != NULL)
        delete File;

    IoReleaseRemoveLock(m_RemoveLock, FileObject);
    return CompleteAndRelease(Irp, Status);
}

/* IRP_MJ_CLEANUP goes on the cancel port so it passes requests the host still holds */
NTSTATUS
ReflectorFdo::OnCleanup(
    _In_ PIRP Irp)
{
    RdFileContext *File = RdFileFromObject(IoGetCurrentIrpStackLocation(Irp)->FileObject, this);
    PWUDFMESSAGE_CLEANUP Message;
    RdIoRequest *Request;
    NTSTATUS Status;

    if (File == NULL || File->m_HostContext == NULL || m_Process == NULL ||
        m_Process->Port(RdHostPortIoCancel) == NULL)
    {
        return CompleteAndRelease(Irp, STATUS_SUCCESS);
    }

    File->m_CleanupSent = TRUE;

    Request = new RdIoRequest(this, Irp, WudfMsg_CLEANUP, RdHostPortIoCancel);
    if (Request == NULL)
        return CompleteAndRelease(Irp, STATUS_SUCCESS);

    Request->m_File = File;

    Status = KmLpcRequest::Create(m_Process->Port(RdHostPortIoCancel),
                                  sizeof(WUDFMESSAGE_CLEANUP),
                                  sizeof(WUDFMESSAGE_REPLY_HEADER),
                                  0,
                                  0,
                                  TRUE,
                                  &Request->m_Lpc);
    if (!NT_SUCCESS(Status))
    {
        IoMarkIrpPending(Irp);
        AbortIo(Request, Status);
        Request->Release();
        return STATUS_PENDING;
    }

    Message = (PWUDFMESSAGE_CLEANUP)Request->m_Lpc->Body(sizeof(*Message));
    RtlZeroMemory(Message, sizeof(*Message));
    FillIoHeader(Irp, Request, &Message->IoHeader, WudfMsg_CLEANUP);
    Message->CreateContext = File->m_HostContext;
    Request->m_Lpc->SetSecurity(File->Security(RdHostPortIoCancel));

    Status = StartIo(Request);
    Request->Release();
    return Status;
}

/* IRP_MJ_CLOSE uses the message the open set aside */
NTSTATUS
ReflectorFdo::OnClose(
    _In_ PIRP Irp)
{
    PFILE_OBJECT FileObject = IoGetCurrentIrpStackLocation(Irp)->FileObject;
    RdFileContext *File = RdFileFromObject(FileObject, this);
    PWUDFMESSAGE_CLOSE Message;
    RdIoRequest *Request;
    NTSTATUS Status;

    if (File == NULL)
        return CompleteAndRelease(Irp, STATUS_SUCCESS);

    Request = new RdIoRequest(this, Irp, WudfMsg_CLOSE, RdHostPortIoEvent);
    if (Request == NULL)
    {
        /* Without a request the host keeps its file; the reflector side still goes */
        DPRINT1("WUDFRd: Close of a file on %S not sent to the host\n", m_Name);
        FileObject->FsContext = NULL;
        delete File;
        CompleteAndRelease(Irp, STATUS_SUCCESS);
        IoReleaseRemoveLock(m_RemoveLock, FileObject);
        return STATUS_SUCCESS;
    }

    Request->m_File = File;
    IoMarkIrpPending(Irp);

    if (File->m_HostContext == NULL || File->m_Close == NULL)
    {
        AbortIo(Request, STATUS_SUCCESS);
        Request->Release();
        return STATUS_PENDING;
    }

    /* The request owns the message from now on; the file goes away with the reply */
    Request->m_Lpc = File->m_Close;
    File->m_Close = NULL;

    Message = (PWUDFMESSAGE_CLOSE)Request->m_Lpc->Body(sizeof(*Message));
    RtlZeroMemory(Message, sizeof(*Message));
    FillIoHeader(Irp, Request, &Message->IoHeader, WudfMsg_CLOSE);
    Message->CreateContext = File->m_HostContext;

    Status = StartIo(Request);
    Request->Release();
    return Status;
}

NTSTATUS
ReflectorFdo::OnOther(
    _In_ PIRP Irp)
{
    switch (IoGetCurrentIrpStackLocation(Irp)->MajorFunction)
    {
        case IRP_MJ_CLEANUP:
            return OnCleanup(Irp);

        case IRP_MJ_READ:
        case IRP_MJ_WRITE:
            return OnReadWrite(Irp);

        default:
            return ForwardOrComplete(Irp);
    }
}

/* Checks shared by read, write and device control */
static
NTSTATUS
RdCheckIo(
    _In_ PIRP Irp,
    _In_ ULONG KernelPolicy,
    _In_opt_ RdFileContext *File)
{
    if (Irp->RequestorMode != UserMode && KernelPolicy != RD_KERNEL_CLIENTS_ALLOW)
        return STATUS_INVALID_DEVICE_REQUEST;

    /* A user handle that went through cleanup takes no new I/O */
    if (File != NULL && File->m_CleanupSent && File->m_UserOpened)
        return STATUS_CANCELLED;

    return STATUS_SUCCESS;
}

static
VOID
RdSetIoContext(
    _Out_ PWUDFMESSAGE_IO Message,
    _In_opt_ RdFileContext *File,
    _In_ WUDF_DEVNODE_CONTEXT DevnodeContext)
{
    if (File != NULL)
    {
        Message->Context.CreateContext = File->m_HostContext;
        Message->ContextType = WudfIoMessageContextFile;
    }
    else
    {
        Message->Context.DevnodeContext = DevnodeContext;
        Message->ContextType = WudfIoMessageContextDeviceStack;
    }
}

/**
 * @brief IRP_MJ_READ and IRP_MJ_WRITE. The buffer follows the FDO's transfer flags.
 */
NTSTATUS
ReflectorFdo::OnReadWrite(
    _In_ PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    BOOLEAN IsRead = (Stack->MajorFunction == IRP_MJ_READ);
    ULONG Length = Stack->Parameters.Read.Length;
    PWUDFMESSAGE_IO Message;
    RdIoRequest *Request;
    RdFileContext *File;
    PVOID Address = NULL;
    PMDL Mdl = NULL;
    BOOLEAN UserBuffer = FALSE;
    ULONG Flags;
    NTSTATUS Status;

    FindFileContext(Irp, &File);

    Status = RdCheckIo(Irp, m_KernelModeClientPolicy, File);
    if (!NT_SUCCESS(Status))
        return CompleteAndRelease(Irp, Status);

    if (m_Process == NULL || IsDisabled() || m_Process->Port(RdHostPortIoEvent) == NULL)
        return CompleteAndRelease(Irp, STATUS_INVALID_DEVICE_STATE);

    Request = new RdIoRequest(this, Irp, IsRead ? WudfMsg_READ : WudfMsg_WRITE, RdHostPortIoEvent);
    if (Request == NULL)
        return CompleteAndRelease(Irp, STATUS_INSUFFICIENT_RESOURCES);

    Request->m_File = File;

    if (m_DeviceObject->Flags & DO_BUFFERED_IO)
    {
        Address = Irp->AssociatedIrp.SystemBuffer;
    }
    else if (m_DeviceObject->Flags & DO_DIRECT_IO)
    {
        Mdl = Irp->MdlAddress;
    }
    else
    {
        Address = Irp->UserBuffer;
        UserBuffer = (Irp->RequestorMode == UserMode || Address < MmSystemRangeStart);
    }

    Flags = IsRead ? RD_XFER_FROM_HOST : RD_XFER_TO_HOST;
    if (m_DirectIoForReadWrite)
        Flags |= RD_XFER_MAP;

    Status = PrepareXfer(Irp, Request, IrpBufferIndexPrimary, Flags, Length, Address, Mdl, UserBuffer);
    if (NT_SUCCESS(Status))
    {
        Status = KmLpcRequest::Create(m_Process->Port(RdHostPortIoEvent),
                                      sizeof(WUDFMESSAGE_IO),
                                      sizeof(WUDFMESSAGE_IO_REPLY),
                                      0,
                                      0,
                                      TRUE,
                                      &Request->m_Lpc);
    }

    if (!NT_SUCCESS(Status))
    {
        IoMarkIrpPending(Irp);
        AbortIo(Request, Status);
        Request->Release();
        return STATUS_PENDING;
    }

    Message = (PWUDFMESSAGE_IO)Request->m_Lpc->Body(sizeof(*Message));
    RtlZeroMemory(Message, sizeof(*Message));
    FillIoHeader(Irp, Request, &Message->IoHeader, Request->m_Message);
    Message->IoHeader.DirectMappedTransfer = (Request->m_Xfer[IrpBufferIndexPrimary].Flags & RD_XFER_MAP) ? 1 : 0;
    RdSetIoContext(Message, File, m_DevnodeContext);
    Message->ReadWrite.Key = Stack->Parameters.Read.Key;
    Message->ReadWrite.ByteOffset = Stack->Parameters.Read.ByteOffset;
    Message->BufferCb[IrpBufferIndexPrimary] = Length;

    if (File != NULL)
        Request->m_Lpc->SetSecurity(File->Security(RdHostPortIoEvent));

    Status = StartIo(Request);
    Request->Release();
    return Status;
}

/**
 * @brief IRP_MJ_DEVICE_CONTROL. Input always flows to the host; the output direction and
 * whether it may be mapped follow the transfer method of the code.
 */
NTSTATUS
ReflectorFdo::OnDeviceControl(
    _In_ PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    ULONG Code = Stack->Parameters.DeviceIoControl.IoControlCode;
    ULONG InputCb = Stack->Parameters.DeviceIoControl.InputBufferLength;
    ULONG OutputCb = Stack->Parameters.DeviceIoControl.OutputBufferLength;
    ULONG Method = METHOD_FROM_CTL_CODE(Code);
    PWUDFMESSAGE_IO Message;
    RdIoRequest *Request;
    RdFileContext *File;
    ULONG Flags;
    NTSTATUS Status;

    FindFileContext(Irp, &File);

    Status = RdCheckIo(Irp, m_KernelModeClientPolicy, File);
    if (!NT_SUCCESS(Status))
        return CompleteAndRelease(Irp, Status);

    if (m_Process == NULL || IsDisabled() || m_Process->Port(RdHostPortIoEvent) == NULL)
        return CompleteAndRelease(Irp, STATUS_INVALID_DEVICE_STATE);

    /* Drivers have to opt in to METHOD_NEITHER through UmdfMethodNeitherAction */
    if (Method == METHOD_NEITHER)
    {
        DPRINT1("WUDFRd: METHOD_NEITHER IOCTL 0x%lx on %S refused\n", Code, m_Name);
        return CompleteAndRelease(Irp, STATUS_INVALID_PARAMETER);
    }

    Request = new RdIoRequest(this, Irp, WudfMsg_IOCONTROL, RdHostPortIoEvent);
    if (Request == NULL)
        return CompleteAndRelease(Irp, STATUS_INSUFFICIENT_RESOURCES);

    Request->m_File = File;

    /* Buffered and direct methods have their input in the system buffer */
    Status = PrepareXfer(Irp,
                         Request,
                         IrpBufferIndexPrimary,
                         RD_XFER_TO_HOST,
                         InputCb,
                         Irp->AssociatedIrp.SystemBuffer,
                         NULL,
                         FALSE);

    if (NT_SUCCESS(Status) && OutputCb != 0)
    {
        if (Method == METHOD_BUFFERED)
        {
            Status = PrepareXfer(Irp,
                                 Request,
                                 IrpBufferIndexSecondary,
                                 RD_XFER_FROM_HOST,
                                 OutputCb,
                                 Irp->AssociatedIrp.SystemBuffer,
                                 NULL,
                                 FALSE);
        }
        else
        {
            Flags = (Method == METHOD_IN_DIRECT) ? RD_XFER_TO_HOST : RD_XFER_FROM_HOST;
            if (m_DirectIoForIoctl)
                Flags |= RD_XFER_MAP;

            Status = PrepareXfer(Irp,
                                 Request,
                                 IrpBufferIndexSecondary,
                                 Flags,
                                 OutputCb,
                                 NULL,
                                 Irp->MdlAddress,
                                 FALSE);
        }
    }

    if (NT_SUCCESS(Status))
    {
        Status = KmLpcRequest::Create(m_Process->Port(RdHostPortIoEvent),
                                      sizeof(WUDFMESSAGE_IO),
                                      sizeof(WUDFMESSAGE_IO_REPLY),
                                      0,
                                      0,
                                      TRUE,
                                      &Request->m_Lpc);
    }

    if (!NT_SUCCESS(Status))
    {
        IoMarkIrpPending(Irp);
        AbortIo(Request, Status);
        Request->Release();
        return STATUS_PENDING;
    }

    Message = (PWUDFMESSAGE_IO)Request->m_Lpc->Body(sizeof(*Message));
    RtlZeroMemory(Message, sizeof(*Message));
    FillIoHeader(Irp, Request, &Message->IoHeader, WudfMsg_IOCONTROL);
    Message->IoHeader.DirectMappedTransfer = (Request->m_Xfer[IrpBufferIndexSecondary].Flags & RD_XFER_MAP) ? 1 : 0;
    RdSetIoContext(Message, File, m_DevnodeContext);
    Message->Ioctl.IoControlCode = Code;
    Message->Ioctl.MarshallerUsed = 0;
    Message->BufferCb[IrpBufferIndexPrimary] = InputCb;
    Message->BufferCb[IrpBufferIndexSecondary] = OutputCb;

    if (File != NULL)
        Request->m_Lpc->SetSecurity(File->Security(RdHostPortIoEvent));

    DPRINT1("WUDFRd: IOCTL 0x%lx on %S, in 0x%lx out 0x%lx, %s\n",
            Code,
            m_Name,
            InputCb,
            OutputCb,
            (File != NULL) ? "file" : "device stack");

    Status = StartIo(Request);
    Request->Release();
    return Status;
}

/**
 * @brief IOCTL_WUDF_COPY_IRP_BUFFER from the host: moves one buffer of a pending request
 * between the IRP and the host's buffer.
 */
NTSTATUS
ReflectorFdo::CopyIrpBuffer(
    _In_ PIRP HostIrp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(HostIrp);
    PVOID HostBuffer = HostIrp->UserBuffer;
    ULONG CopyCb = Stack->Parameters.DeviceIoControl.OutputBufferLength;
    WUDFMESSAGE_COPY_IRP_BUFFER_INPUT Input;
    RdIoRequest *Request;
    PRD_XFER Xfer;
    PVOID Kernel;
    BOOLEAN ToHost;
    PIRP Irp;
    NTSTATUS Status = STATUS_SUCCESS;

    if (Stack->Parameters.DeviceIoControl.InputBufferLength < sizeof(Input))
        return STATUS_INVALID_PARAMETER;

    _SEH2_TRY
    {
        if (HostIrp->RequestorMode != KernelMode)
            ProbeForRead(Stack->Parameters.DeviceIoControl.Type3InputBuffer, sizeof(Input), 1);
        RtlCopyMemory(&Input, Stack->Parameters.DeviceIoControl.Type3InputBuffer, sizeof(Input));
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    if (!NT_SUCCESS(Status))
        return Status;

    if (Input.MessageId == 0 || Input.BufferIndex >= IrpBufferIndexMax ||
        (Input.Direction != CopyDirectionToHost && Input.Direction != CopyDirectionFromHost))
    {
        return STATUS_INVALID_PARAMETER;
    }

    Request = m_Process->ReferenceIo(Input.MessageId, this);
    if (Request == NULL)
    {
        DPRINT1("WUDFRd: Copy for unknown message %lu\n", Input.MessageId);
        return STATUS_NOT_FOUND;
    }

    ToHost = (Input.Direction == CopyDirectionToHost);
    Xfer = &Request->m_Xfer[Input.BufferIndex];
    Irp = Request->m_Irp;

    RdLockXfers(Request);

    if (Request->m_Finished)
    {
        Status = STATUS_NOT_FOUND;
    }
    else if (!(Xfer->Flags & (ToHost ? RD_XFER_TO_HOST : RD_XFER_FROM_HOST)) || (Xfer->Flags & RD_XFER_DONE))
    {
        Status = STATUS_INVALID_PARAMETER;
    }
    else if (CopyCb > Xfer->Length)
    {
        Status = STATUS_BUFFER_TOO_SMALL;
    }
    else
    {
        Kernel = RdXferAddress(Xfer);
        if (Kernel == NULL && CopyCb != 0)
            Status = STATUS_INSUFFICIENT_RESOURCES;
    }

    if (NT_SUCCESS(Status) && CopyCb != 0)
    {
        _SEH2_TRY
        {
            if (ToHost)
            {
                ProbeForWrite(HostBuffer, CopyCb, 1);
                RtlCopyMemory(HostBuffer, Kernel, CopyCb);
            }
            else
            {
                ProbeForRead(HostBuffer, CopyCb, 1);
                RtlCopyMemory(Kernel, HostBuffer, CopyCb);
            }
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;
    }

    if (NT_SUCCESS(Status))
    {
        /* A buffer that goes both ways stays for its second trip */
        if (!(ToHost && (Xfer->Flags & RD_XFER_FROM_HOST)))
        {
            RdDropXferCopy(Xfer);
            Xfer->Flags |= RD_XFER_DONE;
        }

        if (!ToHost)
        {
            Request->m_BytesCopied = CopyCb;
            if ((Irp->Flags & (IRP_BUFFERED_IO | IRP_INPUT_OPERATION)) == (IRP_BUFFERED_IO | IRP_INPUT_OPERATION))
            {
                Irp->IoStatus.Information = CopyCb;
                Request->m_CopiedIntoIrp = TRUE;
            }
        }

        HostIrp->IoStatus.Information = CopyCb;
    }

    RdUnlockXfers(Request);

    DPRINT1("WUDFRd: Copy %s 0x%lx bytes, buffer %u of request %I64u: 0x%lx\n",
            ToHost ? "to host" : "from host",
            CopyCb,
            Input.BufferIndex,
            Request->m_RequestId,
            Status);

    Request->Release();
    return Status;
}

/**
 * @brief IOCTL_WUDF_MAP_IRP_BUFFER from the host: maps a direct buffer into the host.
 * Buffers that do not cover whole pages go through a page aligned copy.
 */
NTSTATUS
ReflectorFdo::MapIrpBuffer(
    _In_ PIRP HostIrp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(HostIrp);
    WUDFMESSAGE_MAP_IRP_BUFFER_INPUT Input;
    PHYSICAL_ADDRESS Low;
    PHYSICAL_ADDRESS High;
    PHYSICAL_ADDRESS Skip;
    RdIoRequest *Request;
    PVOID Source;
    PVOID Mapped = NULL;
    PRD_XFER Xfer;
    PMDL Target;
    SIZE_T Rounded;
    NTSTATUS Status = STATUS_SUCCESS;

    if (Stack->Parameters.DeviceIoControl.InputBufferLength < sizeof(Input) ||
        Stack->Parameters.DeviceIoControl.OutputBufferLength < sizeof(WUDFMESSAGE_MAP_IRP_BUFFER_OUTPUT))
    {
        return STATUS_INVALID_PARAMETER;
    }

    _SEH2_TRY
    {
        if (HostIrp->RequestorMode != KernelMode)
            ProbeForRead(Stack->Parameters.DeviceIoControl.Type3InputBuffer, sizeof(Input), 1);
        RtlCopyMemory(&Input, Stack->Parameters.DeviceIoControl.Type3InputBuffer, sizeof(Input));
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    if (!NT_SUCCESS(Status))
        return Status;

    if (Input.MessageId == 0 || Input.BufferIndex >= IrpBufferIndexMax)
        return STATUS_INVALID_PARAMETER;

    Request = m_Process->ReferenceIo(Input.MessageId, this);
    if (Request == NULL)
        return STATUS_NOT_FOUND;

    Xfer = &Request->m_Xfer[Input.BufferIndex];

    RdLockXfers(Request);

    if (Request->m_Finished)
    {
        Status = STATUS_NOT_FOUND;
        goto Exit;
    }

    if (!(Xfer->Flags & RD_XFER_MAP) || Xfer->Mdl == NULL || Xfer->HostAddress != NULL || (Xfer->Flags & RD_XFER_DONE))
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Exit;
    }

    Target = Xfer->Mdl;
    if (MmGetMdlByteOffset(Xfer->Mdl) != 0 || (Xfer->Length & (PAGE_SIZE - 1)) != 0)
    {
        Rounded = ROUND_TO_PAGES(Xfer->Length);
        Low.QuadPart = 0;
        High.QuadPart = -1;
        Skip.QuadPart = 0;

        Xfer->MapMdl = MmAllocatePagesForMdlEx(Low, High, Skip, Rounded, MmCached, MM_ALLOCATE_FULLY_REQUIRED);
        if (Xfer->MapMdl == NULL)
        {
            Status = STATUS_INSUFFICIENT_RESOURCES;
            goto Exit;
        }

        Xfer->MapPool = MmGetSystemAddressForMdlSafe(Xfer->MapMdl, NormalPagePriority | MdlMappingNoExecute);
        Source = RdXferAddress(Xfer);
        if (Xfer->MapPool == NULL || Source == NULL)
        {
            if (Xfer->MapPool != NULL)
                MmUnmapLockedPages(Xfer->MapPool, Xfer->MapMdl);
            MmFreePagesFromMdl(Xfer->MapMdl);
            ExFreePool(Xfer->MapMdl);
            Xfer->MapMdl = NULL;
            Xfer->MapPool = NULL;
            Status = STATUS_INSUFFICIENT_RESOURCES;
            goto Exit;
        }

        RtlZeroMemory(Xfer->MapPool, Rounded);
        if (Xfer->Flags & RD_XFER_TO_HOST)
            RtlCopyMemory(Xfer->MapPool, Source, Xfer->Length);

        Target = Xfer->MapMdl;
    }

    _SEH2_TRY
    {
        Mapped = MmMapLockedPagesSpecifyCache(Target, UserMode, MmCached, NULL, FALSE, NormalPagePriority);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Mapped = NULL;
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    if (Mapped == NULL)
    {
        if (NT_SUCCESS(Status))
            Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Exit;
    }

    Xfer->HostAddress = Mapped;

    _SEH2_TRY
    {
        ProbeForWrite(HostIrp->UserBuffer, sizeof(WUDFMESSAGE_MAP_IRP_BUFFER_OUTPUT), 1);
        ((PWUDFMESSAGE_MAP_IRP_BUFFER_OUTPUT)HostIrp->UserBuffer)->Address = Mapped;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    if (NT_SUCCESS(Status))
        HostIrp->IoStatus.Information = sizeof(WUDFMESSAGE_MAP_IRP_BUFFER_OUTPUT);

Exit:
    RdUnlockXfers(Request);

    DPRINT1("WUDFRd: Map buffer %u of request %I64u: 0x%lx\n", Input.BufferIndex, Request->m_RequestId, Status);

    Request->Release();
    return Status;
}

/* The host's COPY_IRP_BUFFER and MAP_IRP_BUFFER requests on its control handle */
NTSTATUS
RdCtrlDevice::OnTransferRequest(
    _In_ PIRP Irp)
{
    ULONG Code = IoGetCurrentIrpStackLocation(Irp)->Parameters.DeviceIoControl.IoControlCode;
    NTSTATUS Status;

    Irp->IoStatus.Information = 0;

    if (m_Fdo == NULL || m_Fdo->Process() == NULL)
        Status = STATUS_INVALID_DEVICE_STATE;
    else if (Code == IOCTL_WUDF_COPY_IRP_BUFFER)
        Status = m_Fdo->CopyIrpBuffer(Irp);
    else
        Status = m_Fdo->MapIrpBuffer(Irp);

    return CompleteAndRelease(Irp, Status);
}
