/*
 * PROJECT:     ReactOS Kernel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     ALPC messages, queues, send, receive and reply
 */

#include <ntoskrnl.h>
#define NDEBUG
#include <debug.h>

static LONG AlpcpNextCallbackId;

/**
 * @brief Next CallbackId; 0 is never handed out.
 */
static
ULONG
NTAPI
AlpcpNewCallbackId(VOID)
{
    LONG CallbackId;

    do
    {
        CallbackId = InterlockedIncrement(&AlpcpNextCallbackId);
    } while (!CallbackId);

    return (ULONG)CallbackId;
}

NTSTATUS
NTAPI
AlpcpAllocateMessage(
    _Out_ PKALPC_MESSAGE *Message)
{
    HANDLE_TABLE_ENTRY Entry;
    PKALPC_MESSAGE NewMessage;
    HANDLE Id;

    NewMessage = ExAllocatePoolZero(PagedPool, sizeof(*NewMessage), TAG_ALPC_MESSAGE);
    if (!NewMessage)
        return STATUS_INSUFFICIENT_RESOURCES;

    InitializeListHead(&NewMessage->Entry);
    InitializeListHead(&NewMessage->CancelListEntry);

    RtlZeroMemory(&Entry, sizeof(Entry));
    Entry.Object = NewMessage;
    Id = ExCreateHandle(AlpcpMessageTable, &Entry);
    if (!Id)
    {
        ExFreePoolWithTag(NewMessage, TAG_ALPC_MESSAGE);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    NewMessage->PortMessage.MessageId = HandleToUlong(Id);
    NewMessage->PortMessage.CallbackId = AlpcpNewCallbackId();
    NewMessage->PortMessage.u1.s1.TotalLength = ALPCP_HEADER_LENGTH;
    *Message = NewMessage;
    return STATUS_SUCCESS;
}

VOID
NTAPI
AlpcpUnlinkMessage(
    _Inout_ PKALPC_MESSAGE Message)
{
    PALPC_PORT Port = Message->PortQueue;

    if (Message->u1.s1.QueueType == ALPCP_QUEUE_NONE)
        return;

    if (Message->u1.s1.QueueType == ALPCP_QUEUE_MAIN)
        Port->MainQueueLength -= 1;
    else if (Message->u1.s1.QueueType == ALPCP_QUEUE_LARGE)
        Port->LargeMessageQueueLength -= 1;
    else if (Message->u1.s1.QueueType == ALPCP_QUEUE_DIRECT)
        Port->DirectQueueLength -= 1;
    else
        Port->PendingQueueLength -= 1;

    RemoveEntryList(&Message->Entry);
    InitializeListHead(&Message->Entry);
    Message->u1.s1.QueueType = ALPCP_QUEUE_NONE;
    Message->PortQueue = NULL;
}

VOID
NTAPI
AlpcpInsertMessage(
    _Inout_ PALPC_PORT Port,
    _Inout_ PKALPC_MESSAGE Message,
    _In_ ULONG QueueType,
    _In_ BOOLEAN AtHead)
{
    PLIST_ENTRY Head;

    if (QueueType == ALPCP_QUEUE_MAIN)
    {
        Head = &Port->MainQueue;
        Port->MainQueueLength += 1;
    }
    else if (QueueType == ALPCP_QUEUE_LARGE)
    {
        Head = &Port->LargeMessageQueue;
        Port->LargeMessageQueueLength += 1;
    }
    else if (QueueType == ALPCP_QUEUE_DIRECT)
    {
        Head = &Port->DirectQueue;
        Port->DirectQueueLength += 1;
    }
    else
    {
        Head = &Port->PendingQueue;
        Port->PendingQueueLength += 1;
    }

    if (AtHead)
        InsertHeadList(Head, &Message->Entry);
    else
        InsertTailList(Head, &Message->Entry);

    Message->u1.s1.QueueType = QueueType;
    Message->u1.s1.QueuePortType = Port->u1.s1.Type;
    Message->PortQueue = Port;
}

/**
 * @brief Take a message out of reach. Caller holds the lock and frees FreeList after dropping it.
 */
VOID
NTAPI
AlpcpRetireMessage(
    _Inout_ PKALPC_MESSAGE Message,
    _Inout_ PLIST_ENTRY FreeList)
{
    AlpcpUnlinkMessage(Message);

    if (Message->WaitBlock)
    {
        Message->WaitBlock->Signaled = TRUE;
        KeSetEvent(&Message->WaitBlock->Event, IO_NO_INCREMENT, FALSE);
        Message->WaitBlock = NULL;
        Message->WaitingThread = NULL;
    }

    /* A cancel notice still waiting on some port keeps the message alive */
    if (Message->u1.s1.OnCanceledQueue || Message->u1.s1.CancelDispatch)
        return;

    /* A reserve message keeps its id, but lookups by that id stop finding it */
    if (Message->u1.s1.ReserveMessage)
        Message->PortMessage.MessageId |= ALPCP_RESERVE_ID_FLAG;
    else
        ExDestroyHandle(AlpcpMessageTable, UlongToHandle(Message->PortMessage.MessageId), NULL);

    InsertTailList(FreeList, &Message->Entry);
}

/* Paged pool a message costs its sender, and the data it holds without an extra buffer */
#define ALPCP_MESSAGE_QUOTA             0x318
#define ALPCP_MESSAGE_INLINE_DATA       0x200

/**
 * @brief Charge the base cost of a new message to the sending process.
 */
NTSTATUS
NTAPI
AlpcpChargeMessageQuota(
    _Inout_ PKALPC_MESSAGE Message)
{
    PEPROCESS Process = PsGetCurrentProcess();
    NTSTATUS Status;

    Status = PsChargeProcessPagedPoolQuota(Process, ALPCP_MESSAGE_QUOTA);
    if (!NT_SUCCESS(Status))
        return Status;

    ObReferenceObject(Process);
    Message->QuotaProcess = Process;
    return STATUS_SUCCESS;
}

/**
 * @brief Charge the data a message is about to hold beyond its inline room.
 *
 * The charge goes to the process that paid for the message, also for a reply.
 */
NTSTATUS
NTAPI
AlpcpChargeMessageData(
    _Inout_ PKALPC_MESSAGE Message,
    _In_ ULONG DataLength)
{
    SIZE_T Inline = ALPCP_MESSAGE_INLINE_DATA;
    SIZE_T Needed = 0;
    NTSTATUS Status;

    if (!Message->QuotaProcess)
        return STATUS_SUCCESS;

    if (Message->Reserve)
        Inline = Message->Reserve->Size - ALPCP_HEADER_LENGTH;
    if (DataLength > Inline)
        Needed = DataLength - Inline;

    if (Needed > Message->QuotaExtension)
    {
        Status = PsChargeProcessPagedPoolQuota(Message->QuotaProcess, Needed - Message->QuotaExtension);
        if (!NT_SUCCESS(Status))
            return Status;
    }
    else if (Needed < Message->QuotaExtension)
    {
        PsReturnProcessPagedPoolQuota(Message->QuotaProcess, Message->QuotaExtension - Needed);
    }

    Message->QuotaExtension = Needed;
    return STATUS_SUCCESS;
}

VOID
NTAPI
AlpcpReturnMessageQuota(
    _Inout_ PKALPC_MESSAGE Message)
{
    if (!Message->QuotaProcess)
        return;

    PsReturnProcessPagedPoolQuota(Message->QuotaProcess, ALPCP_MESSAGE_QUOTA + Message->QuotaExtension);
    ObDereferenceObject(Message->QuotaProcess);
    Message->QuotaProcess = NULL;
    Message->QuotaExtension = 0;
}

/**
 * @brief Free a message that never left the sender. Called without the lock.
 */
VOID
NTAPI
AlpcpDiscardNewMessage(
    _Inout_ PKALPC_MESSAGE Message)
{
    LIST_ENTRY FreeList;

    InitializeListHead(&FreeList);
    AlpcpAcquireLock();
    AlpcpRetireMessage(Message, &FreeList);
    AlpcpReleaseLock();
    AlpcpFreeMessageList(&FreeList);
}

VOID
NTAPI
AlpcpFreeMessageList(
    _Inout_ PLIST_ENTRY FreeList)
{
    PKALPC_MESSAGE Message;
    PLIST_ENTRY Entry;

    while (!IsListEmpty(FreeList))
    {
        Entry = RemoveHeadList(FreeList);
        Message = CONTAINING_RECORD(Entry, KALPC_MESSAGE, Entry);

        /* Contexts and sections live in the connection, so they go before it */
        AlpcpReleaseMessageAttributes(Message);

        if (Message->OwnerPort)
            ObDereferenceObject(Message->OwnerPort);
        if (Message->CommunicationInfo)
            AlpcpDereferenceCommunicationInfo(Message->CommunicationInfo);
        if (Message->ExtensionBuffer)
            ExFreePoolWithTag(Message->ExtensionBuffer, TAG_ALPC_DATA);

        if (Message->u1.s1.ReserveMessage)
        {
            /* Back to its reserve, unless the reserve is already gone */
            if (AlpcpParkReserveMessage(Message))
                continue;

            ExDestroyHandle(AlpcpMessageTable,
                            UlongToHandle(Message->PortMessage.MessageId & ~ALPCP_RESERVE_ID_FLAG),
                            NULL);
        }

        AlpcpReturnMessageQuota(Message);
        ExFreePoolWithTag(Message, TAG_ALPC_MESSAGE);
    }
}

PVOID
NTAPI
AlpcpMessageData(
    _In_ PKALPC_MESSAGE Message)
{
    return Message->ExtensionBuffer;
}

VOID
NTAPI
AlpcpSetMessageData(
    _Inout_ PKALPC_MESSAGE Message,
    _Inout_ PALPCP_CAPTURED_MESSAGE Captured)
{
    if (Message->ExtensionBuffer)
        ExFreePoolWithTag(Message->ExtensionBuffer, TAG_ALPC_DATA);

    Message->ExtensionBuffer = Captured->Data;
    Message->ExtensionBufferSize = Captured->Header.u1.s1.DataLength;
    Captured->Data = NULL;
    Captured->DataAllocated = FALSE;
}

/**
 * @brief Wait until a receiver finished copying a message. Drops and retakes the lock.
 */
static
VOID
NTAPI
AlpcpWaitForDispatch(
    _Inout_ PKALPC_MESSAGE Message)
{
    LARGE_INTEGER Timeout;

    Message->u1.s1.DispatchWaiter = TRUE;
    KeClearEvent(&AlpcpDispatchEvent);
    AlpcpReleaseLock();

    /* The message may be gone when this returns; the caller looks it up again */
    Timeout.QuadPart = -10 * 10000LL;
    KeWaitForSingleObject(&AlpcpDispatchEvent, Executive, KernelMode, FALSE, &Timeout);

    AlpcpAcquireLock();
}

/**
 * @brief Mark the copy of a message done and wake lookups that wait for it. Caller holds the lock.
 */
VOID
NTAPI
AlpcpEndDispatch(
    _Inout_ PKALPC_MESSAGE Message)
{
    Message->u1.s1.InDispatch = FALSE;
    if (Message->u1.s1.DispatchWaiter)
    {
        Message->u1.s1.DispatchWaiter = FALSE;
        KeSetEvent(&AlpcpDispatchEvent, IO_NO_INCREMENT, FALSE);
    }
}

NTSTATUS
NTAPI
AlpcpLookupMessage(
    _In_ PALPC_PORT Port,
    _In_ ULONG MessageId,
    _In_ ULONG CallbackId,
    _Out_ PKALPC_MESSAGE *Message)
{
    PHANDLE_TABLE_ENTRY Entry;
    PKALPC_MESSAGE Found;
    PKALPC_RESERVE Reserve;

    /* A reserve id names the message parked in that reserve */
    if ((LONG)MessageId < 0)
    {
        Reserve = AlpcpLookupReserveLocked(Port, MessageId & ~ALPCP_RESERVE_ID_FLAG);
        if (!Reserve)
            return STATUS_OBJECTID_NOT_FOUND;

        if (Reserve->Active)
            return STATUS_RESOURCE_IN_USE;

        *Message = Reserve->Message;
        return STATUS_SUCCESS;
    }

    for (;;)
    {
        Entry = ExMapHandleToPointer(AlpcpMessageTable, UlongToHandle(MessageId));
        if (!Entry)
            return STATUS_INVALID_MESSAGE;

        Found = Entry->Object;
        ExUnlockHandleTableEntry(AlpcpMessageTable, Entry);

        if ((Found->PortMessage.MessageId != MessageId) ||
            (CallbackId && (Found->PortMessage.CallbackId != CallbackId)))
        {
            return STATUS_INVALID_MESSAGE;
        }

        if (!Found->u1.s1.InDispatch)
            break;

        AlpcpWaitForDispatch(Found);
    }

    if (!Found->OwnerPort && !Found->PortQueue)
        return STATUS_INVALID_MESSAGE;

    if ((Found->CommunicationInfo != Port->CommunicationInfo) &&
        (Found->ConnectionPort != Port))
    {
        return STATUS_ACCESS_DENIED;
    }

    *Message = Found;
    return STATUS_SUCCESS;
}

/**
 * @brief Post one packet to the I/O completion port tied to a port.
 */
static
VOID
NTAPI
AlpcpPostCompletion(
    _In_ PALPC_PORT Port)
{
    IoSetIoCompletion(Port->CompletionPort, Port->CompletionKey, NULL, STATUS_SUCCESS, 0, FALSE);
}

/**
 * @brief Queue a new message on a port and wake whoever receives there.
 * @return The port, referenced, when its completion packet or callback is due once the lock is dropped.
 */
PALPC_PORT
NTAPI
AlpcpQueueMessage(
    _Inout_ PALPC_PORT Port,
    _Inout_ PKALPC_MESSAGE Message,
    _In_ ULONG DispatchFlags,
    _Inout_ PLIST_ENTRY FreeList)
{
    PALPCP_WAIT_BLOCK WaitBlock;
    PLIST_ENTRY Entry;
    BOOLEAN Signal;

    if (!IsListEmpty(&Port->WaitQueue))
    {
        Entry = RemoveHeadList(&Port->WaitQueue);
        InitializeListHead(Entry);
        WaitBlock = CONTAINING_RECORD(Entry, ALPCP_WAIT_BLOCK, WaitListEntry);
        Message->u1.s1.InDispatch = TRUE;
        WaitBlock->Message = Message;
        WaitBlock->Signaled = TRUE;
        KeSetEvent(&WaitBlock->Event, IO_NO_INCREMENT, FALSE);
        return NULL;
    }

    if (AlpcpPostToCompletionList(Port, Message, FreeList, &Signal))
    {
        if (Port->u1.s1.Waitable && !Port->CompletionPort)
        {
            KeReleaseSemaphore(&Port->Semaphore, IO_NO_INCREMENT, 1, FALSE);
            return NULL;
        }

        if (Port->CompletionPort)
        {
            /* List packets carry no message; the information field marks them */
            if (Signal)
            {
                IoSetIoCompletion(Port->CompletionPort,
                                  Port->CompletionKey,
                                  (PVOID)(LONG_PTR)-1,
                                  STATUS_SUCCESS,
                                  0,
                                  FALSE);
            }
            return NULL;
        }

        if (!Port->CallbackObject || !ObReferenceObjectSafe(Port))
            return NULL;

        return Port;
    }

    AlpcpInsertMessage(Port, Message, ALPCP_QUEUE_MAIN, FALSE);

    if (Port->u1.s1.Waitable && !Port->CompletionPort)
    {
        KeReleaseSemaphore(&Port->Semaphore, IO_NO_INCREMENT, 1, FALSE);
        return NULL;
    }

    if (Port->CompletionPort)
    {
        /* A send through the system call posts the packet once it is done with the port */
        if (!(DispatchFlags & (ALPCP_DISPATCH_DEFERRED_SIGNAL | ALPCP_DISPATCH_SYNC)))
        {
            AlpcpPostCompletion(Port);
            return NULL;
        }
    }
    else if (!Port->CallbackObject)
    {
        return NULL;
    }

    if (!ObReferenceObjectSafe(Port))
        return NULL;

    return Port;
}

/**
 * @brief Finish the signal the queue code handed back: a completion packet or the port callback.
 * Called without the lock.
 */
VOID
NTAPI
AlpcpSignalPort(
    _In_opt_ PALPC_PORT Port,
    _In_ ULONG Flags)
{
    if (!Port)
        return;

    if (Port->CompletionPort)
    {
        AlpcpPostCompletion(Port);
    }
    else
    {
        /* Only the receiving side learns that something arrived; it fetches the message itself */
        ExNotifyCallback(Port->CallbackObject, Port->CallbackContext, UlongToPtr(Flags));
    }

    ObDereferenceObject(Port);
}

/**
 * @brief Wake one receiver of a port for a new cancel notice. Callbacks are not run for these.
 */
static
VOID
NTAPI
AlpcpSignalCanceled(
    _Inout_ PALPC_PORT Port)
{
    PALPCP_WAIT_BLOCK WaitBlock;
    PLIST_ENTRY Entry;

    if (Port->CompletionPort)
    {
        AlpcpPostCompletion(Port);
    }
    else if (Port->u1.s1.Waitable)
    {
        KeReleaseSemaphore(&Port->Semaphore, IO_NO_INCREMENT, 1, FALSE);
    }
    else if (!IsListEmpty(&Port->WaitQueue))
    {
        /* The woken receiver finds the notice on its next pass */
        Entry = RemoveHeadList(&Port->WaitQueue);
        InitializeListHead(Entry);
        WaitBlock = CONTAINING_RECORD(Entry, ALPCP_WAIT_BLOCK, WaitListEntry);
        WaitBlock->Message = NULL;
        WaitBlock->Signaled = TRUE;
        KeSetEvent(&WaitBlock->Event, IO_NO_INCREMENT, FALSE);
    }
}

/**
 * @brief Tell a port that a message it sent was canceled.
 */
static
VOID
NTAPI
AlpcpPostCancelNotice(
    _Inout_ PKALPC_MESSAGE Message,
    _Inout_ PALPC_PORT QueuePort,
    _Inout_ PALPC_PORT SequencePort)
{
    if (Message->u1.s1.OnCanceledQueue || QueuePort->u1.s1.Closed)
        return;

    Message->CancelQueuePort = QueuePort;
    Message->CancelSequencePort = SequencePort;
    Message->CancelSequenceNo = ++SequencePort->SequenceNo;
    Message->MessageAttributes.CancelPortContext = SequencePort->PortContext;

    InsertTailList(&QueuePort->CanceledQueue, &Message->CancelListEntry);
    QueuePort->CanceledQueueLength += 1;
    Message->u1.s1.OnCanceledQueue = TRUE;

    AlpcpSignalCanceled(QueuePort);
}

static
VOID
NTAPI
AlpcpUnlinkCanceledMessage(
    _Inout_ PKALPC_MESSAGE Message)
{
    if (!Message->u1.s1.OnCanceledQueue)
        return;

    RemoveEntryList(&Message->CancelListEntry);
    InitializeListHead(&Message->CancelListEntry);
    Message->CancelQueuePort->CanceledQueueLength -= 1;
    Message->u1.s1.OnCanceledQueue = FALSE;
}

/**
 * @brief Drop the cancel notice side of a message and free it when nothing else holds it.
 */
static
VOID
NTAPI
AlpcpFinishCancelNotice(
    _Inout_ PKALPC_MESSAGE Message,
    _Inout_ PLIST_ENTRY FreeList)
{
    AlpcpUnlinkCanceledMessage(Message);
    Message->u1.s1.CancelDispatch = FALSE;
    Message->CancelQueuePort = NULL;
    Message->CancelSequencePort = NULL;

    if ((Message->u1.s1.QueueType == ALPCP_QUEUE_NONE) && !Message->u1.s1.InDispatch)
        AlpcpRetireMessage(Message, FreeList);
}

/**
 * @brief Wake a synchronous sender without a reply; it returns STATUS_MESSAGE_LOST.
 */
static
VOID
NTAPI
AlpcpWakeSender(
    _Inout_ PKALPC_MESSAGE Message)
{
    PALPCP_WAIT_BLOCK WaitBlock = Message->WaitBlock;

    if (!WaitBlock)
        return;

    Message->WaitBlock = NULL;
    Message->WaitingThread = NULL;
    WaitBlock->Message = NULL;
    WaitBlock->Signaled = TRUE;
    KeSetEvent(&WaitBlock->Event, IO_NO_INCREMENT, FALSE);
}

/**
 * @brief Turn a message into an LPC_CANCELED notice. Data a receiver is copying is left alone.
 */
static
VOID
NTAPI
AlpcpMarkCanceled(
    _Inout_ PKALPC_MESSAGE Message)
{
    Message->u1.s1.Canceled = TRUE;
    if (Message->u1.s1.InDispatch)
        return;

    Message->u1.s1.ReleaseMessage = TRUE;
    if (Message->ExtensionBuffer)
    {
        ExFreePoolWithTag(Message->ExtensionBuffer, TAG_ALPC_DATA);
        Message->ExtensionBuffer = NULL;
        Message->ExtensionBufferSize = 0;
    }

    Message->PortMessage.u2.s2.Type = (Message->PortMessage.u2.s2.Type & 0xFF00 & ~LPC_CONTINUATION_REQUIRED) |
                                      LPC_CANCELED;
    Message->PortMessage.u1.s1.DataLength = 0;
    Message->PortMessage.u1.s1.TotalLength = ALPCP_HEADER_LENGTH;
}

/**
 * @brief Whether Port is the receiving end of a message, judged by the kind of port it was queued on.
 */
static
BOOLEAN
NTAPI
AlpcpIsIncoming(
    _In_ PALPC_PORT Port,
    _In_ PKALPC_MESSAGE Message)
{
    if (Port->u1.s1.Type == ALPCP_CLIENT_PORT)
        return (Message->u1.s1.QueuePortType == ALPCP_CLIENT_PORT);

    return (Message->u1.s1.QueuePortType == ALPCP_CONNECTION_PORT);
}

/**
 * @brief Pick the ports a cancel notice goes to: the sender when the receiver cancels, else Port's own side.
 */
static
VOID
NTAPI
AlpcpGetCancelTarget(
    _In_ PALPC_PORT Port,
    _In_ PKALPC_MESSAGE Message,
    _In_ BOOLEAN Incoming,
    _Out_ PALPC_PORT *QueuePort,
    _Out_ PALPC_PORT *SequencePort)
{
    PALPC_COMMUNICATION_INFO Info = Port->CommunicationInfo;

    *QueuePort = NULL;
    *SequencePort = NULL;

    /* A connection port serves many clients; the message knows which one */
    if (Port->u1.s1.Type == ALPCP_CONNECTION_PORT)
        Info = Message->PortQueue ? Message->CommunicationInfo : NULL;

    if (!Info)
        return;

    if (Port->u1.s1.Type == ALPCP_CLIENT_PORT)
    {
        *QueuePort = Incoming ? Info->ConnectionPort : Port;
        *SequencePort = Incoming ? Info->ServerCommunicationPort : Port;
    }
    else
    {
        *QueuePort = Incoming ? Info->ClientCommunicationPort : Info->ConnectionPort;
        *SequencePort = Incoming ? Info->ClientCommunicationPort : Info->ServerCommunicationPort;
    }
}

/**
 * @brief Receiver side cancel used when a receive fails or the receiving port goes away.
 */
VOID
NTAPI
AlpcpCancelMessage(
    _Inout_ PKALPC_MESSAGE Message,
    _Inout_ PLIST_ENTRY FreeList)
{
    PALPC_PORT Port = Message->PortQueue;
    PALPC_PORT QueuePort = NULL, SequencePort = NULL;

    /* An async sender hears about it through its canceled queue */
    if (Port &&
        !Message->u1.s1.Canceled &&
        !Message->u1.s1.ReleaseMessage &&
        !Message->WaitBlock &&
        AlpcpIsIncoming(Port, Message))
    {
        AlpcpGetCancelTarget(Port, Message, TRUE, &QueuePort, &SequencePort);
    }

    AlpcpWakeSender(Message);
    AlpcpMarkCanceled(Message);

    if (QueuePort && SequencePort)
        AlpcpPostCancelNotice(Message, QueuePort, SequencePort);

    if (Message->u1.s1.InDispatch)
    {
        /* The receiver is copying it out and retires it afterwards */
        AlpcpUnlinkMessage(Message);
        return;
    }

    AlpcpRetireMessage(Message, FreeList);
}

/**
 * @brief Drop the notices waiting on a port, or only those posted for SequencePort.
 */
VOID
NTAPI
AlpcpFlushCanceledQueue(
    _Inout_ PALPC_PORT Port,
    _In_opt_ PALPC_PORT SequencePort,
    _Inout_ PLIST_ENTRY FreeList)
{
    PKALPC_MESSAGE Message;
    PLIST_ENTRY Entry, Next;

    for (Entry = Port->CanceledQueue.Flink; Entry != &Port->CanceledQueue; Entry = Next)
    {
        Next = Entry->Flink;
        Message = CONTAINING_RECORD(Entry, KALPC_MESSAGE, CancelListEntry);
        if (!SequencePort || (Message->CancelSequencePort == SequencePort))
            AlpcpFinishCancelNotice(Message, FreeList);
    }
}

/**
 * @brief Requester side cancel: the message stays queued and turns into LPC_CANCELED.
 */
static
VOID
NTAPI
AlpcpAbandonMessage(
    _Inout_ PKALPC_MESSAGE Message,
    _In_opt_ PALPC_PORT NotifyPort)
{
    PALPC_PORT Owner = Message->OwnerPort;
    BOOLEAN Notify;

    if (Message->u1.s1.Canceled || Message->u1.s1.OnCanceledQueue)
        return;

    /* Async requests tell their sender; sync senders just lose the wait */
    Notify = !Message->WaitBlock && !Message->u1.s1.ReleaseMessage;

    AlpcpWakeSender(Message);
    if (Message->u1.s1.QueueType != ALPCP_QUEUE_PENDING)
        AlpcpMarkCanceled(Message);
    else
        Message->u1.s1.Canceled = TRUE;

    if (Notify && NotifyPort && Owner)
        AlpcpPostCancelNotice(Message, NotifyPort, Owner);
}

static
VOID
NTAPI
AlpcpCancelQueueByOwner(
    _In_ PLIST_ENTRY Head,
    _In_opt_ PALPC_PORT Owner,
    _In_ BOOLEAN RequesterSide,
    _In_opt_ PALPC_PORT NotifyPort,
    _Inout_ PLIST_ENTRY FreeList)
{
    PKALPC_MESSAGE Message;
    PLIST_ENTRY Entry, Next;

    for (Entry = Head->Flink; Entry != Head; Entry = Next)
    {
        Next = Entry->Flink;
        Message = CONTAINING_RECORD(Entry, KALPC_MESSAGE, Entry);

        if (Owner && (Message->OwnerPort != Owner))
            continue;

        if (RequesterSide)
            AlpcpAbandonMessage(Message, NotifyPort);
        else
            AlpcpCancelMessage(Message, FreeList);
    }
}

VOID
NTAPI
AlpcpCancelMessagesByOwner(
    _In_ PALPC_PORT Owner,
    _Inout_ PALPC_PORT Peer,
    _In_ BOOLEAN IncludePending,
    _In_ BOOLEAN RequesterSide,
    _In_opt_ PALPC_PORT NotifyPort,
    _Inout_ PLIST_ENTRY FreeList)
{
    AlpcpCancelQueueByOwner(&Peer->MainQueue, Owner, RequesterSide, NotifyPort, FreeList);
    AlpcpCancelQueueByOwner(&Peer->LargeMessageQueue, Owner, RequesterSide, NotifyPort, FreeList);
    if (IncludePending)
    {
        AlpcpCancelQueueByOwner(&Peer->PendingQueue, Owner, RequesterSide, NotifyPort, FreeList);
        AlpcpCancelQueueByOwner(&Peer->DirectQueue, Owner, RequesterSide, NotifyPort, FreeList);
    }
}

VOID
NTAPI
AlpcpFlushPortQueues(
    _Inout_ PALPC_PORT Port,
    _Inout_ PLIST_ENTRY FreeList)
{
    AlpcpCancelQueueByOwner(&Port->MainQueue, NULL, FALSE, NULL, FreeList);
    AlpcpCancelQueueByOwner(&Port->LargeMessageQueue, NULL, FALSE, NULL, FreeList);
    AlpcpCancelQueueByOwner(&Port->PendingQueue, NULL, FALSE, NULL, FreeList);
    AlpcpCancelQueueByOwner(&Port->DirectQueue, NULL, FALSE, NULL, FreeList);

    /* Notices nobody will receive any more */
    AlpcpFlushCanceledQueue(Port, NULL, FreeList);
}

/**
 * @brief Fill a message header from a captured caller header and stamp the sender.
 */
static
VOID
NTAPI
AlpcpStampMessage(
    _Inout_ PKALPC_MESSAGE Message,
    _In_ PPORT_MESSAGE Header,
    _In_ ULONG Flags)
{
    PETHREAD Thread = PsGetCurrentThread();

    Message->PortMessage.u1.s1.DataLength = Header->u1.s1.DataLength;
    Message->PortMessage.u1.s1.TotalLength = Header->u1.s1.TotalLength;
    Message->PortMessage.u2.s2.Type = Header->u2.s2.Type;
    Message->PortMessage.u2.s2.DataInfoOffset = Header->u2.s2.DataInfoOffset;
    Message->PortMessage.ClientId = Thread->Cid;
    Message->ServerThread = NULL;

    if (Flags & ALPC_MSGFLG_RELEASE_MESSAGE)
    {
        Message->u1.s1.ReleaseMessage = TRUE;
        Message->PortMessage.u2.s2.Type &= ~LPC_CONTINUATION_REQUIRED;
    }
    else
    {
        Message->u1.s1.ReleaseMessage = FALSE;
        Message->PortMessage.u2.s2.Type |= LPC_CONTINUATION_REQUIRED;
    }
}

/**
 * @brief Ports a new message from Port is queued on and numbered by. Caller holds the lock.
 */
static
VOID
NTAPI
AlpcpGetNewMessageTarget(
    _In_ PALPC_PORT Port,
    _Out_ PALPC_PORT *QueuePort,
    _Out_ PALPC_PORT *SequencePort)
{
    PALPC_COMMUNICATION_INFO Info = Port->CommunicationInfo;

    switch (Port->u1.s1.Type)
    {
        case ALPCP_CLIENT_PORT:
            *QueuePort = Info->ConnectionPort;
            *SequencePort = Info->ServerCommunicationPort;
            break;

        case ALPCP_CONNECTION_PORT:
            *QueuePort = Info->ConnectionPort;
            *SequencePort = *QueuePort;
            break;

        default:
            *QueuePort = Info->ClientCommunicationPort;
            *SequencePort = *QueuePort;
            break;
    }
}

/**
 * @brief Route a new message from Port to the other side of its connection.
 */
static
NTSTATUS
NTAPI
AlpcpDispatchNewMessage(
    _In_ PALPC_PORT Port,
    _Inout_ PKALPC_MESSAGE Message,
    _In_ PPORT_MESSAGE Header,
    _In_ ULONG Flags,
    _In_opt_ PALPCP_WAIT_BLOCK WaitBlock,
    _In_ ULONG DispatchFlags,
    _Inout_ PLIST_ENTRY FreeList,
    _Out_ PALPC_PORT *CallbackPort)
{
    PALPC_COMMUNICATION_INFO Info = Port->CommunicationInfo;
    PALPC_PORT QueuePort, SequencePort;

    *CallbackPort = NULL;

    AlpcpGetNewMessageTarget(Port, &QueuePort, &SequencePort);

    if (!QueuePort || !SequencePort ||
        QueuePort->u1.s1.Disconnected || SequencePort->u1.s1.Disconnected)
    {
        return STATUS_PORT_DISCONNECTED;
    }

    if (Port->u1.s1.Disconnected && !(Port->PortAttributes.Flags & ALPC_PORFLG_LPC_MODE))
        return STATUS_PORT_DISCONNECTED;

    if (!(QueuePort->PortAttributes.Flags & ALPC_PORFLG_ALLOW_LPC_REQUESTS))
        return STATUS_LPC_REQUESTS_NOT_ALLOWED;

    if (Header->u1.s1.TotalLength > QueuePort->PortAttributes.MaxMessageLength)
        return STATUS_BUFFER_TOO_SMALL;

    AlpcpStampMessage(Message, Header, Flags);

    ObReferenceObject(Port);
    Message->OwnerPort = Port;
    Message->SequenceNo = ++SequencePort->SequenceNo;
    Message->MessageAttributes.PortContext = SequencePort->PortContext;
    InterlockedIncrement(&Info->ReferenceCount);
    Message->CommunicationInfo = Info;
    Message->ConnectionPort = Info->ConnectionPort;

    if (WaitBlock)
    {
        Message->WaitingThread = PsGetCurrentThread();
        Message->WaitBlock = WaitBlock;
    }

    *CallbackPort = AlpcpQueueMessage(QueuePort, Message, DispatchFlags, FreeList);
    return STATUS_SUCCESS;
}

/**
 * @brief Answer a pending message, or send a new request on it when Release is FALSE.
 */
NTSTATUS
NTAPI
AlpcpDeliverReply(
    _Inout_ PKALPC_MESSAGE Message,
    _In_ PALPC_PORT ReplyPort,
    _Inout_ PALPCP_CAPTURED_MESSAGE Captured,
    _In_ BOOLEAN Release,
    _In_opt_ PALPCP_WAIT_BLOCK WaitBlock,
    _In_ ULONG DispatchFlags,
    _Inout_ PLIST_ENTRY FreeList,
    _Out_ PALPC_PORT *OldOwner,
    _Out_ PALPC_PORT *CallbackPort)
{
    PALPC_PORT Requester = Message->OwnerPort;
    PALPCP_WAIT_BLOCK Waiter;
    PALPC_PORT Target, SequencePort;
    PKEVENT DirectEvent;
    NTSTATUS Status;

    *OldOwner = NULL;
    *CallbackPort = NULL;

    if (!(ReplyPort->PortAttributes.Flags & ALPC_PORFLG_LPC_MODE) &&
        (ReplyPort->u1.s1.Disconnected || Requester->u1.s1.Disconnected))
    {
        AlpcpCancelMessage(Message, FreeList);
        return STATUS_PORT_DISCONNECTED;
    }

    if (Captured->Header.u1.s1.TotalLength > Requester->PortAttributes.MaxMessageLength)
        return STATUS_BUFFER_TOO_SMALL;

    /* Replies to a listener are queued there but sequenced on the accepted port. */
    SequencePort = Requester;
    if (Requester->u1.s1.Type == ALPCP_CONNECTION_PORT && Requester != ReplyPort)
    {
        SequencePort = ReplyPort->CommunicationInfo->ServerCommunicationPort;
        if (!SequencePort || SequencePort->u1.s1.Disconnected)
        {
            AlpcpCancelMessage(Message, FreeList);
            return STATUS_PORT_DISCONNECTED;
        }
    }

    Status = AlpcpChargeMessageData(Message, Captured->Header.u1.s1.DataLength);
    if (!NT_SUCCESS(Status))
        return Status;

    AlpcpUnlinkMessage(Message);
    AlpcpSetMessageData(Message, Captured);
    AlpcpStampMessage(Message, &Captured->Header, Release ? ALPC_MSGFLG_RELEASE_MESSAGE : 0);

    if ((Captured->Header.u2.s2.Type & 0xFF) == LPC_CONNECTION_REPLY)
        Requester->u1.s1.ConnectionPending = FALSE;

    Message->SequenceNo = ++SequencePort->SequenceNo;
    Message->MessageAttributes.PortContext = SequencePort->PortContext;

    ObReferenceObject(ReplyPort);
    Message->OwnerPort = ReplyPort;
    *OldOwner = Requester;

    Waiter = Message->WaitBlock;
    if (Waiter)
    {
        Message->WaitBlock = NULL;
        Message->WaitingThread = NULL;
        Message->u1.s1.InDispatch = TRUE;
        Waiter->Message = Message;
        Waiter->Signaled = TRUE;
        KeSetEvent(&Waiter->Event, IO_NO_INCREMENT, FALSE);
    }

    /* A synchronous request on an existing message waits for its own answer */
    if (WaitBlock)
    {
        Message->WaitingThread = PsGetCurrentThread();
        Message->WaitBlock = WaitBlock;
    }

    if (Waiter)
        return STATUS_SUCCESS;

    /* Asynchronous request: the message goes to the requester's receive queue */
    Target = AlpcpGetReceivePort(Requester);
    if (!Target || Target->u1.s1.Closed)
    {
        AlpcpRetireMessage(Message, FreeList);
    }
    else if (Message->MessageAttributes.DirectEvent)
    {
        /* A direct request completes through its event; the sender picks it up by id */
        DirectEvent = Message->MessageAttributes.DirectEvent;
        Message->MessageAttributes.DirectEvent = NULL;
        AlpcpInsertMessage(Target, Message, ALPCP_QUEUE_DIRECT, FALSE);
        KeSetEvent(DirectEvent, IO_NO_INCREMENT, FALSE);
        if (Message->MessageAttributes.DirectEventReferenced)
            ObDereferenceObject(DirectEvent);
        Message->MessageAttributes.DirectEventReferenced = FALSE;
    }
    else
    {
        *CallbackPort = AlpcpQueueMessage(Target, Message, DispatchFlags, FreeList);
    }

    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
AlpcpWaitForReply(
    _Inout_ PALPCP_WAIT_BLOCK WaitBlock,
    _In_ PKALPC_MESSAGE Message,
    _In_ KPROCESSOR_MODE WaitMode,
    _In_ BOOLEAN Alertable,
    _In_opt_ PLARGE_INTEGER Timeout,
    _Out_ PKALPC_MESSAGE *Reply)
{
    LIST_ENTRY FreeList;
    BOOLEAN SwapEnabled;
    NTSTATUS Status;

    *Reply = NULL;

    /* The wait block lives on this stack */
    SwapEnabled = KeSetKernelStackSwapEnable(FALSE);
    Status = KeWaitForSingleObject(&WaitBlock->Event, WrLpcReply, WaitMode, Alertable, Timeout);
    KeSetKernelStackSwapEnable(SwapEnabled);

    InitializeListHead(&FreeList);
    AlpcpAcquireLock();

    if (WaitBlock->Message)
    {
        *Reply = WaitBlock->Message;
        Status = STATUS_SUCCESS;
    }
    else if (WaitBlock->Signaled)
    {
        Status = STATUS_MESSAGE_LOST;
    }
    else
    {
        /* Timed out or interrupted while the request is still outstanding */
        Message->WaitBlock = NULL;
        Message->WaitingThread = NULL;
        if ((Message->u1.s1.QueueType == ALPCP_QUEUE_NONE) && !Message->u1.s1.InDispatch)
            AlpcpRetireMessage(Message, &FreeList);
        else
            AlpcpAbandonMessage(Message, NULL);
    }

    AlpcpReleaseLock();
    AlpcpFreeMessageList(&FreeList);
    return Status;
}

NTSTATUS
NTAPI
AlpcpCopyMessageOut(
    _In_ PALPC_PORT Port,
    _In_ PKALPC_MESSAGE Message,
    _Out_opt_ PPORT_MESSAGE Buffer,
    _Inout_opt_ PSIZE_T BufferLength,
    _Inout_opt_ PALPC_MESSAGE_ATTRIBUTES Attributes,
    _In_ KPROCESSOR_MODE PreviousMode)
{
    ULONG Required = ALPCP_HEADER_LENGTH + Message->PortMessage.u1.s1.DataLength;
    NTSTATUS Status = STATUS_SUCCESS;
    ULONG Allocated;

    _SEH2_TRY
    {
        if (Buffer)
        {
            if (PreviousMode != KernelMode)
                ProbeForWrite(Buffer, Required, sizeof(ULONG));

            *Buffer = Message->PortMessage;
            if (Port->PortAttributes.Flags & ALPC_PORFLG_LPC_MODE)
                Buffer->u2.s2.Type &= 0xC00F;

            if (Message->PortMessage.u1.s1.DataLength)
            {
                RtlCopyMemory(Buffer + 1,
                              AlpcpMessageData(Message),
                              Message->PortMessage.u1.s1.DataLength);
            }
        }

        if (BufferLength)
            *BufferLength = Required;

        if (Attributes)
        {
            Allocated = AlpcpProbeMessageAttributes(Attributes, TRUE, PreviousMode);
            AlpcpExposeAttributes(Port, Message, Allocated, Attributes);
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    return Status;
}

/**
 * @brief Store the reply a synchronous caller could not take for a later receive.
 */
static
NTSTATUS
NTAPI
AlpcpReturnReply(
    _In_ PALPC_PORT ReceivePort,
    _Inout_ PKALPC_MESSAGE Message,
    _Inout_opt_ PSIZE_T BufferLength,
    _In_ ULONG Required,
    _Inout_opt_ PALPC_MESSAGE_ATTRIBUTES Attributes,
    _In_ KPROCESSOR_MODE PreviousMode)
{
    ALPC_CONTEXT_ATTR Context;
    BOOLEAN ContextValid = FALSE;
    LIST_ENTRY FreeList;
    NTSTATUS Status = STATUS_BUFFER_TOO_SMALL;

    InitializeListHead(&FreeList);
    AlpcpAcquireLock();

    if (ReceivePort->u1.s1.Closed)
    {
        AlpcpEndDispatch(Message);
        AlpcpRetireMessage(Message, &FreeList);
        Status = STATUS_PORT_CLOSED;
    }
    else
    {
        AlpcpFillContextAttribute(ReceivePort, Message, &Context, &ContextValid);
        AlpcpEndDispatch(Message);
        AlpcpInsertMessage(ReceivePort, Message, ALPCP_QUEUE_LARGE, FALSE);
    }

    AlpcpReleaseLock();
    AlpcpFreeMessageList(&FreeList);

    if (Status == STATUS_BUFFER_TOO_SMALL)
    {
        _SEH2_TRY
        {
            *BufferLength = Required;
            if (Attributes)
                AlpcpExposeContextOnly(Attributes, &Context, ContextValid, PreviousMode);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;
    }

    return Status;
}

/**
 * @brief Copy a cancel notice out: an LPC_CANCELED header without data, plus its context.
 */
static
NTSTATUS
NTAPI
AlpcpCopyNoticeOut(
    _In_ PALPC_PORT Port,
    _In_ PKALPC_MESSAGE Message,
    _Out_ PPORT_MESSAGE Buffer,
    _Inout_opt_ PSIZE_T BufferLength,
    _Inout_opt_ PALPC_MESSAGE_ATTRIBUTES Attributes,
    _In_ KPROCESSOR_MODE PreviousMode)
{
    ALPC_CONTEXT_ATTR Context;
    PORT_MESSAGE Header = Message->PortMessage;
    BOOLEAN ContextValid;
    NTSTATUS Status = STATUS_SUCCESS;

    Header.u2.s2.Type = (Header.u2.s2.Type & 0xFF00 & ~LPC_CONTINUATION_REQUIRED) | LPC_CANCELED;
    Header.u1.s1.DataLength = 0;
    Header.u1.s1.TotalLength = ALPCP_HEADER_LENGTH;

    AlpcpFillContextAttribute(Port, Message, &Context, &ContextValid);

    _SEH2_TRY
    {
        if (PreviousMode != KernelMode)
            ProbeForWrite(Buffer, sizeof(*Buffer), sizeof(ULONG));
        *Buffer = Header;

        if (BufferLength)
            *BufferLength = ALPCP_HEADER_LENGTH;

        if (Attributes)
            AlpcpExposeContextOnly(Attributes, &Context, ContextValid, PreviousMode);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    return Status;
}

/**
 * @brief Pick a completed direct message, or a cancel notice, by the id in the receive buffer.
 */
static
NTSTATUS
NTAPI
AlpcpPickDirectMessage(
    _In_ PALPC_PORT Port,
    _In_ ULONG MessageId,
    _In_ ULONG CallbackId,
    _Out_ PKALPC_MESSAGE *Picked,
    _Out_ PBOOLEAN Notice)
{
    PKALPC_MESSAGE Message;
    NTSTATUS Status;

    *Notice = FALSE;

    Status = AlpcpLookupMessage(Port, MessageId, CallbackId, &Message);
    if (!NT_SUCCESS(Status))
        return Status;

    if (Message->PortQueue != Port)
        return STATUS_INVALID_MESSAGE;

    if (Message->u1.s1.OnCanceledQueue && (Message->CancelQueuePort == Port))
        *Notice = TRUE;
    else if (Message->u1.s1.QueueType != ALPCP_QUEUE_DIRECT)
        return STATUS_INVALID_PARAMETER;

    if (Port->u1.s1.Closed)
        return STATUS_PORT_CLOSED;

    if (Port->u1.s1.ConnectionRefused)
        return STATUS_PORT_CONNECTION_REFUSED;

    if (*Notice)
    {
        AlpcpUnlinkCanceledMessage(Message);
        Message->u1.s1.CancelDispatch = TRUE;
    }
    else
    {
        AlpcpUnlinkMessage(Message);
        Message->u1.s1.InDispatch = TRUE;
    }

    *Picked = Message;
    return STATUS_SUCCESS;
}

/**
 * @brief Wait for the next message or cancel notice. On success the lock is held.
 */
static
NTSTATUS
NTAPI
AlpcpTakeNextMessage(
    _In_ PALPC_PORT Port,
    _In_ ULONG Flags,
    _In_opt_ PLARGE_INTEGER Timeout,
    _In_ KPROCESSOR_MODE WaitMode,
    _Out_ PKALPC_MESSAGE *Taken,
    _Out_ PBOOLEAN Notice)
{
    ALPCP_WAIT_BLOCK WaitBlock;
    PKALPC_MESSAGE Message;
    BOOLEAN SwapEnabled;
    NTSTATUS Status;

    *Notice = FALSE;

    for (;;)
    {
        AlpcpAcquireLock();

        if (Port->u1.s1.Closed)
        {
            AlpcpReleaseLock();
            return STATUS_PORT_CLOSED;
        }

        if (Port->u1.s1.ConnectionRefused)
        {
            AlpcpReleaseLock();
            return STATUS_PORT_CONNECTION_REFUSED;
        }

        if (!IsListEmpty(&Port->LargeMessageQueue) || !IsListEmpty(&Port->MainQueue))
        {
            if (!IsListEmpty(&Port->LargeMessageQueue))
                Message = CONTAINING_RECORD(Port->LargeMessageQueue.Flink, KALPC_MESSAGE, Entry);
            else
                Message = CONTAINING_RECORD(Port->MainQueue.Flink, KALPC_MESSAGE, Entry);

            AlpcpUnlinkMessage(Message);
            Message->u1.s1.InDispatch = TRUE;
            break;
        }

        /* Cancel notices come after every regular message */
        if (!IsListEmpty(&Port->CanceledQueue))
        {
            Message = CONTAINING_RECORD(Port->CanceledQueue.Flink, KALPC_MESSAGE, CancelListEntry);
            AlpcpUnlinkCanceledMessage(Message);
            Message->u1.s1.CancelDispatch = TRUE;
            *Notice = TRUE;
            break;
        }

        /* Messages the owner has not taken from its completion list yet */
        if (Port->CompletionList &&
            (Port->CompletionList->Header->State.u1.s1.Head != 0xFFFFFF))
        {
            AlpcpReleaseLock();
            return STATUS_ALPC_CHECK_COMPLETION_LIST;
        }

        if (Port->CompletionPort)
        {
            /* Completion port users wait on the completion port */
            AlpcpReleaseLock();
            return STATUS_UNSUCCESSFUL;
        }

        if (Port->u1.s1.Waitable && !(Port->PortAttributes.Flags & ALPC_PORFLG_LPC_MODE))
        {
            /* Waitable ports are waited on through the port object itself */
            AlpcpReleaseLock();
            return STATUS_UNSUCCESSFUL;
        }

        if (Port->CallbackObject)
        {
            AlpcpReleaseLock();
            return STATUS_TIMEOUT;
        }

        if (PsIsThreadTerminating(PsGetCurrentThread()))
        {
            AlpcpReleaseLock();
            return STATUS_UNSUCCESSFUL;
        }

        KeInitializeEvent(&WaitBlock.Event, SynchronizationEvent, FALSE);
        WaitBlock.Message = NULL;
        WaitBlock.Signaled = FALSE;
        InsertTailList(&Port->WaitQueue, &WaitBlock.WaitListEntry);
        AlpcpReleaseLock();

        SwapEnabled = KeSetKernelStackSwapEnable(FALSE);
        Status = KeWaitForSingleObject(&WaitBlock.Event,
                                       WrLpcReceive,
                                       WaitMode,
                                       (Flags & ALPC_MSGFLG_WAIT_ALERTABLE) != 0,
                                       Timeout);
        KeSetKernelStackSwapEnable(SwapEnabled);

        AlpcpAcquireLock();
        if (WaitBlock.Message)
        {
            Message = WaitBlock.Message;
            break;
        }

        if (!WaitBlock.Signaled)
            RemoveEntryList(&WaitBlock.WaitListEntry);

        AlpcpReleaseLock();

        if (Status != STATUS_SUCCESS)
            return Status;
    }

    *Taken = Message;
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
AlpcpReceive(
    _In_ PALPC_PORT Port,
    _In_ ULONG Flags,
    _Out_ PPORT_MESSAGE ReceiveMessage,
    _Inout_opt_ PSIZE_T BufferLength,
    _In_ SIZE_T BufferSize,
    _Inout_opt_ PALPC_MESSAGE_ATTRIBUTES Attributes,
    _In_opt_ PLARGE_INTEGER Timeout,
    _In_ KPROCESSOR_MODE PreviousMode,
    _In_ KPROCESSOR_MODE WaitMode)
{
    ALPC_CONTEXT_ATTR Context;
    PKALPC_MESSAGE Message;
    LIST_ENTRY FreeList;
    ULONG MessageId = 0, CallbackId = 0;
    BOOLEAN Notice = FALSE, ContextValid;
    ULONG Required;
    NTSTATUS Status;

    InitializeListHead(&FreeList);

    if (Flags & ALPCP_MSGFLG_RECEIVE_DIRECT)
    {
        /* The caller names the message in the header of its receive buffer */
        _SEH2_TRY
        {
            if (PreviousMode != KernelMode)
                ProbeForRead(ReceiveMessage, sizeof(*ReceiveMessage), sizeof(ULONG));
            MessageId = ReceiveMessage->MessageId;
            CallbackId = ReceiveMessage->CallbackId;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            _SEH2_YIELD(return _SEH2_GetExceptionCode());
        }
        _SEH2_END;

        if (!MessageId)
            return STATUS_INVALID_PARAMETER;

        AlpcpAcquireLock();
        Status = AlpcpPickDirectMessage(Port, MessageId, CallbackId, &Message, &Notice);
        if (!NT_SUCCESS(Status))
        {
            AlpcpReleaseLock();
            return Status;
        }
    }
    else
    {
        Status = AlpcpTakeNextMessage(Port, Flags, Timeout, WaitMode, &Message, &Notice);
        if (Status != STATUS_SUCCESS)
            return Status;
    }

    /* Lock held, message unlinked and owned by this receive */
    Required = ALPCP_HEADER_LENGTH;
    if (!Notice)
        Required += Message->PortMessage.u1.s1.DataLength;

    if (BufferLength && (Required > BufferSize))
    {
        /* Back to the end of a queue, and the caller learns which message it was */
        AlpcpFillContextAttribute(Port, Message, &Context, &ContextValid);
        if (Notice)
        {
            Message->u1.s1.CancelDispatch = FALSE;
            InsertTailList(&Port->CanceledQueue, &Message->CancelListEntry);
            Port->CanceledQueueLength += 1;
            Message->u1.s1.OnCanceledQueue = TRUE;
        }
        else
        {
            AlpcpEndDispatch(Message);
            AlpcpInsertMessage(Port, Message, ALPCP_QUEUE_LARGE, FALSE);
        }
        AlpcpReleaseLock();

        _SEH2_TRY
        {
            *BufferLength = Required;
            Status = STATUS_BUFFER_TOO_SMALL;
            if (Attributes)
                AlpcpExposeContextOnly(Attributes, &Context, ContextValid, PreviousMode);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;

        return Status;
    }

    if (Notice)
    {
        AlpcpReleaseLock();
        Status = AlpcpCopyNoticeOut(Port, Message, ReceiveMessage, BufferLength, Attributes, PreviousMode);

        AlpcpAcquireLock();
        AlpcpFinishCancelNotice(Message, &FreeList);
        AlpcpReleaseLock();

        AlpcpFreeMessageList(&FreeList);
        return Status;
    }

    Message->ServerThread = PsGetCurrentThread();
    if (!Message->u1.s1.ReleaseMessage)
        AlpcpInsertMessage(Port, Message, ALPCP_QUEUE_PENDING, FALSE);

    AlpcpReleaseLock();

    Status = AlpcpCopyMessageOut(Port, Message, ReceiveMessage, BufferLength, Attributes, PreviousMode);

    AlpcpAcquireLock();
    AlpcpEndDispatch(Message);
    if (Message->u1.s1.ReleaseMessage ||
        (Message->u1.s1.QueueType == ALPCP_QUEUE_NONE))
    {
        AlpcpRetireMessage(Message, &FreeList);
    }
    else if (!NT_SUCCESS(Status))
    {
        AlpcpCancelMessage(Message, &FreeList);
    }
    AlpcpReleaseLock();

    AlpcpFreeMessageList(&FreeList);
    return Status;
}

/**
 * @brief Work out the message type the way ALPC stamps it for a send.
 */
static
NTSTATUS
NTAPI
AlpcpSetSendType(
    _Inout_ PPORT_MESSAGE Header,
    _In_ ULONG Flags,
    _In_ KPROCESSOR_MODE PreviousMode)
{
    USHORT Type = (USHORT)Header->u2.s2.Type;
    USHORT High;
    USHORT Kind;

    if (PreviousMode != KernelMode)
        Type &= 0x7FFF;

    High = Type & 0xFF00 & ~0x1000;

    if (Header->MessageId && ((LONG)Header->MessageId > 0))
        Kind = (Flags & ALPC_MSGFLG_RELEASE_MESSAGE) ? LPC_REPLY : LPC_REQUEST;
    else
        Kind = (Flags & ALPC_MSGFLG_RELEASE_MESSAGE) ? LPC_DATAGRAM : LPC_REQUEST;

    if (!Header->MessageId &&
        (Header->ClientId.UniqueProcess || Header->ClientId.UniqueThread))
    {
        return STATUS_INVALID_MESSAGE;
    }

    Header->u2.s2.Type = (CSHORT)(Kind | High);
    return STATUS_SUCCESS;
}

/**
 * @brief Find the message a send with a non zero MessageId goes out on. Caller holds the lock.
 */
static
NTSTATUS
NTAPI
AlpcpFindSendTarget(
    _In_ PALPC_PORT Port,
    _In_ PPORT_MESSAGE Header,
    _Out_ PKALPC_MESSAGE *Target)
{
    PKALPC_MESSAGE Message;
    NTSTATUS Status;

    Status = AlpcpLookupMessage(Port, Header->MessageId, Header->CallbackId, &Message);
    if (!NT_SUCCESS(Status))
        return Status;

    /* A parked reserve message is free to go out as a new one */
    if ((LONG)Header->MessageId < 0)
    {
        *Target = Message;
        return STATUS_SUCCESS;
    }

    if (Message->u1.s1.Canceled)
    {
        *Target = Message;
        return STATUS_SUCCESS;
    }

    if ((Message->u1.s1.QueueType != ALPCP_QUEUE_PENDING) ||
        ((Message->PortQueue != Port) &&
         ((Port->u1.s1.Type != ALPCP_SERVER_PORT) ||
          (Port->CommunicationInfo->ConnectionPort != Message->PortQueue))))
    {
        return STATUS_ACCESS_DENIED;
    }

    *Target = Message;
    return STATUS_SUCCESS;
}

/**
 * @brief Map the view of a send for the port it goes to, before it is queued.
 */
static
VOID
NTAPI
AlpcpDeliverViewForSend(
    _In_ PALPC_PORT Port,
    _In_ PPORT_MESSAGE Header,
    _Inout_ PALPCP_SEND_ATTRIBUTES Attributes)
{
    PALPC_PORT Target = NULL, SequencePort;
    PKALPC_MESSAGE Message;

    if (!Attributes->Attributes.View)
        return;

    AlpcpAcquireLock();

    if (!Header->MessageId || ((LONG)Header->MessageId < 0))
    {
        if (Port->CommunicationInfo)
            AlpcpGetNewMessageTarget(Port, &Target, &SequencePort);
    }
    else if (NT_SUCCESS(AlpcpFindSendTarget(Port, Header, &Message)) &&
             !Message->u1.s1.Canceled)
    {
        /* A reply goes back to the port that asked */
        Target = Message->OwnerPort;
    }

    if (Target)
        ObReferenceObject(Target);

    AlpcpReleaseLock();

    /* Without a target the send fails later and the view stays with the sender */
    if (Target)
    {
        AlpcpDeliverSendView(Target, Attributes);
        ObDereferenceObject(Target);
    }
}

static
NTSTATUS
NTAPI
AlpcpSend(
    _In_ PALPC_PORT Port,
    _In_ ULONG Flags,
    _In_ PPORT_MESSAGE SendMessage,
    _In_opt_ PALPC_MESSAGE_ATTRIBUTES SendAttributes,
    _In_ KPROCESSOR_MODE PreviousMode,
    _In_opt_ PALPCP_WAIT_BLOCK WaitBlock,
    _Out_opt_ PKALPC_MESSAGE *SentMessage)
{
    ALPCP_SEND_ATTRIBUTES Attributes, OldAttributes;
    ALPCP_CAPTURED_MESSAGE Captured;
    PKALPC_MESSAGE Message;
    PALPC_PORT OldOwner = NULL, CallbackPort = NULL;
    LIST_ENTRY FreeList;
    ULONG MessageId, CallbackId = 0, CallbackFlags;
    BOOLEAN Release = (Flags & ALPC_MSGFLG_RELEASE_MESSAGE) != 0;
    NTSTATUS Status;

    if (Port->u1.s1.ConnectionRefused)
        return STATUS_PORT_CONNECTION_REFUSED;

    if (Port->u1.s1.ConnectionPending)
        return STATUS_LPC_REQUESTS_NOT_ALLOWED;

    if (Port->u1.s1.Disconnected && !(Port->PortAttributes.Flags & ALPC_PORFLG_LPC_MODE))
        return STATUS_PORT_DISCONNECTED;

    Status = AlpcpCaptureMessage(SendMessage, PreviousMode, &Captured);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = AlpcpSetSendType(&Captured.Header, Flags, PreviousMode);
    if (NT_SUCCESS(Status) &&
        (Captured.Header.u1.s1.TotalLength > Port->PortAttributes.MaxMessageLength))
    {
        Status = STATUS_PORT_MESSAGE_TOO_LONG;
    }

    if (NT_SUCCESS(Status) &&
        (Flags & ALPC_MSGFLG_SYNC_REQUEST) &&
        PsIsThreadTerminating(PsGetCurrentThread()))
    {
        Status = STATUS_UNSUCCESSFUL;
    }

    /* The target message is checked before the attributes are taken */
    MessageId = Captured.Header.MessageId;
    if (NT_SUCCESS(Status) && MessageId)
    {
        AlpcpAcquireLock();
        Status = AlpcpFindSendTarget(Port, &Captured.Header, &Message);
        AlpcpReleaseLock();
    }

    if (NT_SUCCESS(Status))
    {
        Status = AlpcpCaptureAttributes(Port,
                                        MessageId != 0,
                                        Flags,
                                        SendAttributes,
                                        PreviousMode,
                                        &Attributes);
    }

    if (!NT_SUCCESS(Status))
    {
        AlpcpReleaseCapturedMessage(&Captured);
        return Status;
    }

    AlpcpDeliverViewForSend(Port, &Captured.Header, &Attributes);

    InitializeListHead(&FreeList);
    RtlZeroMemory(&OldAttributes, sizeof(OldAttributes));
    CallbackFlags = Flags;
    if (!(Flags & ALPC_MSGFLG_SYNC_REQUEST))
        CallbackFlags |= ALPCP_DISPATCH_DEFERRED_SIGNAL;

    if (!MessageId)
    {
        Status = AlpcpAllocateMessage(&Message);
        if (!NT_SUCCESS(Status))
        {
            AlpcpReleaseSendAttributes(&Attributes);
            AlpcpReleaseCapturedMessage(&Captured);
            return Status;
        }

        Status = AlpcpChargeMessageQuota(Message);
        if (NT_SUCCESS(Status))
            Status = AlpcpChargeMessageData(Message, Captured.Header.u1.s1.DataLength);
        if (!NT_SUCCESS(Status))
        {
            AlpcpDiscardNewMessage(Message);
            AlpcpReleaseSendAttributes(&Attributes);
            AlpcpReleaseCapturedMessage(&Captured);
            return Status;
        }

        AlpcpSetMessageData(Message, &Captured);
        AlpcpWriteContextAttribute(&Attributes,
                                   Port,
                                   Message->PortMessage.MessageId,
                                   Message->PortMessage.CallbackId);

        AlpcpAcquireLock();
        AlpcpInstallAttributes(Message, &Attributes, &OldAttributes);
        Status = AlpcpDispatchNewMessage(Port,
                                         Message,
                                         &Captured.Header,
                                         Flags,
                                         WaitBlock,
                                         CallbackFlags,
                                         &FreeList,
                                         &CallbackPort);
        if (!NT_SUCCESS(Status))
            AlpcpRetireMessage(Message, &FreeList);
        else if (SentMessage)
            *SentMessage = Message;
        AlpcpReleaseLock();

        AlpcpSignalPort(CallbackPort, CallbackFlags);
        AlpcpReleaseSendAttributes(&OldAttributes);
        AlpcpFreeMessageList(&FreeList);
        return Status;
    }

    AlpcpAcquireLock();

    Status = AlpcpFindSendTarget(Port, &Captured.Header, &Message);
    if (!NT_SUCCESS(Status))
    {
        NOTHING;
    }
    else if ((LONG)MessageId < 0)
    {
        Status = AlpcpChargeMessageData(Message, Captured.Header.u1.s1.DataLength);
        if (NT_SUCCESS(Status))
        {
            /* The reserve message goes out under its own id with a fresh CallbackId */
            Message->Reserve->Active = 1;
            Message->PortMessage.MessageId &= ~ALPCP_RESERVE_ID_FLAG;
            Message->PortMessage.CallbackId = AlpcpNewCallbackId();
            MessageId = Message->PortMessage.MessageId;
            CallbackId = Message->PortMessage.CallbackId;

            AlpcpSetMessageData(Message, &Captured);
            AlpcpInstallAttributes(Message, &Attributes, &OldAttributes);
            Status = AlpcpDispatchNewMessage(Port,
                                             Message,
                                             &Captured.Header,
                                             Flags,
                                             WaitBlock,
                                             CallbackFlags,
                                             &FreeList,
                                             &CallbackPort);
            if (!NT_SUCCESS(Status))
                AlpcpRetireMessage(Message, &FreeList);
            else if (SentMessage)
                *SentMessage = Message;
        }
    }
    else if (Message->u1.s1.Canceled)
    {
        AlpcpRetireMessage(Message, &FreeList);
        Status = STATUS_REQUEST_CANCELED;
    }
    else if ((Message->PortMessage.u2.s2.Type & 0xFF) == LPC_CONNECTION_REQUEST)
    {
        /* Connection requests are answered with NtAlpcAcceptConnectPort */
        Status = STATUS_INVALID_MESSAGE;
    }
    else
    {
        CallbackId = Message->PortMessage.CallbackId;
        AlpcpInstallAttributes(Message, &Attributes, &OldAttributes);

        /* Without the release flag this is a new request on the same message */
        Status = AlpcpDeliverReply(Message,
                                   Port,
                                   &Captured,
                                   Release,
                                   Release ? NULL : WaitBlock,
                                   CallbackFlags,
                                   &FreeList,
                                   &OldOwner,
                                   &CallbackPort);
        if (NT_SUCCESS(Status) && !Release && SentMessage)
            *SentMessage = Message;
    }

    AlpcpReleaseLock();

    AlpcpSignalPort(CallbackPort, CallbackFlags);
    if (NT_SUCCESS(Status))
        AlpcpWriteContextAttribute(&Attributes, Port, MessageId, CallbackId);

    AlpcpReleaseSendAttributes(&Attributes);
    AlpcpReleaseSendAttributes(&OldAttributes);
    AlpcpReleaseCapturedMessage(&Captured);
    AlpcpFreeMessageList(&FreeList);
    if (OldOwner)
        ObDereferenceObject(OldOwner);

    return Status;
}

static
NTSTATUS
NTAPI
AlpcpSendSynchronous(
    _In_ PALPC_PORT Port,
    _In_ ULONG Flags,
    _In_ PPORT_MESSAGE SendMessage,
    _In_opt_ PALPC_MESSAGE_ATTRIBUTES SendAttributes,
    _Out_ PPORT_MESSAGE ReceiveMessage,
    _Inout_opt_ PSIZE_T BufferLength,
    _In_ SIZE_T BufferSize,
    _Inout_opt_ PALPC_MESSAGE_ATTRIBUTES ReceiveAttributes,
    _In_opt_ PLARGE_INTEGER Timeout,
    _In_ KPROCESSOR_MODE PreviousMode,
    _In_ KPROCESSOR_MODE WaitMode)
{
    ALPCP_WAIT_BLOCK WaitBlock;
    PKALPC_MESSAGE Message = NULL, Reply;
    PALPC_PORT ReceivePort;
    LIST_ENTRY FreeList;
    ULONG Required;
    NTSTATUS Status;

    AlpcpAcquireLock();
    ReceivePort = AlpcpGetReceivePort(Port);
    if (ReceivePort && !ObReferenceObjectSafe(ReceivePort))
        ReceivePort = NULL;
    AlpcpReleaseLock();

    if (!ReceivePort)
        return STATUS_PORT_DISCONNECTED;

    KeInitializeEvent(&WaitBlock.Event, SynchronizationEvent, FALSE);
    InitializeListHead(&WaitBlock.WaitListEntry);
    WaitBlock.Message = NULL;
    WaitBlock.Signaled = FALSE;

    Status = AlpcpSend(Port, Flags, SendMessage, SendAttributes, PreviousMode, &WaitBlock, &Message);
    if (!NT_SUCCESS(Status))
        goto Done;

    Status = AlpcpWaitForReply(&WaitBlock,
                               Message,
                               WaitMode,
                               (Flags & ALPC_MSGFLG_WAIT_ALERTABLE) != 0,
                               Timeout,
                               &Reply);
    if (Status != STATUS_SUCCESS)
        goto Done;

    Required = ALPCP_HEADER_LENGTH + Reply->PortMessage.u1.s1.DataLength;
    if (BufferLength && (Required > BufferSize))
    {
        Status = AlpcpReturnReply(ReceivePort,
                                  Reply,
                                  BufferLength,
                                  Required,
                                  ReceiveAttributes,
                                  PreviousMode);
        goto Done;
    }

    Status = AlpcpCopyMessageOut(Port, Reply, ReceiveMessage, BufferLength, ReceiveAttributes, PreviousMode);

    InitializeListHead(&FreeList);
    AlpcpAcquireLock();
    AlpcpEndDispatch(Reply);
    if (Reply->u1.s1.ReleaseMessage || Reply->u1.s1.Canceled)
    {
        AlpcpRetireMessage(Reply, &FreeList);
    }
    else if (!NT_SUCCESS(Status))
    {
        AlpcpCancelMessage(Reply, &FreeList);
    }
    else
    {
        /* A request sent back on our message waits here for our answer */
        Reply->ServerThread = PsGetCurrentThread();
        AlpcpInsertMessage(Port, Reply, ALPCP_QUEUE_PENDING, FALSE);
    }
    AlpcpReleaseLock();
    AlpcpFreeMessageList(&FreeList);

Done:
    ObDereferenceObject(ReceivePort);
    return Status;
}

NTSTATUS
NTAPI
NtAlpcSendWaitReceivePort(
    _In_ HANDLE PortHandle,
    _In_ ULONG Flags,
    _In_reads_bytes_opt_(SendMessage->u1.s1.TotalLength) PPORT_MESSAGE SendMessage,
    _Inout_opt_ PALPC_MESSAGE_ATTRIBUTES SendMessageAttributes,
    _Out_writes_bytes_to_opt_(*BufferLength, *BufferLength) PPORT_MESSAGE ReceiveMessage,
    _Inout_opt_ PSIZE_T BufferLength,
    _Inout_opt_ PALPC_MESSAGE_ATTRIBUTES ReceiveMessageAttributes,
    _In_opt_ PLARGE_INTEGER Timeout)
{
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();
    KPROCESSOR_MODE WaitMode = PreviousMode;
    LARGE_INTEGER CapturedTimeout;
    PLARGE_INTEGER WaitTimeout = NULL;
    SIZE_T BufferSize = 0;
    PALPC_PORT Port;
    NTSTATUS Status;

    PAGED_CODE();

    Flags &= 0xFFFF0000;
    if (Flags & ALPC_MSGFLG_WAIT_USER_MODE)
        WaitMode = UserMode;

    Status = ObReferenceObjectByHandle(PortHandle,
                                       PORT_CONNECT,
                                       AlpcPortObjectType,
                                       PreviousMode,
                                       (PVOID*)&Port,
                                       NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    if (Flags & ALPC_MSGFLG_TRACK_PORT_REFERENCES)
        AlpcpTrackPortReference(Port);

    _SEH2_TRY
    {
        if (Timeout)
        {
            if (PreviousMode != KernelMode)
                ProbeForRead(Timeout, sizeof(*Timeout), sizeof(ULONG));
            CapturedTimeout = *Timeout;
            WaitTimeout = &CapturedTimeout;
        }

        if (BufferLength)
        {
            if (PreviousMode != KernelMode)
                ProbeForWrite(BufferLength, sizeof(*BufferLength), sizeof(ULONG));
            BufferSize = *BufferLength;
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        ObDereferenceObject(Port);
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;

    if (Flags & ALPC_MSGFLG_SYNC_REQUEST)
    {
        if (!SendMessage ||
            (Flags & (ALPC_MSGFLG_RELEASE_MESSAGE | ALPCP_MSGFLG_RECEIVE_DIRECT)))
        {
            Status = STATUS_INVALID_PARAMETER_2;
        }
        else if (!ReceiveMessage)
        {
            Status = STATUS_LPC_RECEIVE_BUFFER_EXPECTED;
        }
        else
        {
            Status = AlpcpSendSynchronous(Port,
                                          Flags,
                                          SendMessage,
                                          SendMessageAttributes,
                                          ReceiveMessage,
                                          BufferLength,
                                          BufferSize,
                                          ReceiveMessageAttributes,
                                          WaitTimeout,
                                          PreviousMode,
                                          WaitMode);
        }
    }
    else
    {
        if (SendMessage)
        {
            if (Flags & ALPCP_MSGFLG_RECEIVE_DIRECT)
                Status = STATUS_INVALID_PARAMETER_2;
            else
                Status = AlpcpSend(Port, Flags, SendMessage, SendMessageAttributes, PreviousMode, NULL, NULL);
        }

        if (NT_SUCCESS(Status) && ReceiveMessage)
        {
            Status = AlpcpReceive(Port,
                                  Flags,
                                  ReceiveMessage,
                                  BufferLength,
                                  BufferSize,
                                  ReceiveMessageAttributes,
                                  WaitTimeout,
                                  PreviousMode,
                                  WaitMode);
        }
    }

    ObDereferenceObject(Port);
    return Status;
}

/**
 * @brief Cancel a message for NtAlpcCancelMessage. Caller holds the lock.
 */
static
NTSTATUS
NTAPI
AlpcpCancelRequest(
    _In_ PALPC_PORT Port,
    _Inout_ PKALPC_MESSAGE Message,
    _In_ ULONG Flags,
    _Out_ PALPCP_SEND_ATTRIBUTES Old,
    _Out_ PALPC_PORT *OldOwner,
    _Inout_ PLIST_ENTRY FreeList)
{
    PALPC_PORT QueuePort = NULL, SequencePort = NULL;
    BOOLEAN Incoming, Queued, Proceed, Notify;
    NTSTATUS Status;

    RtlZeroMemory(Old, sizeof(*Old));
    *OldOwner = NULL;

    /* A parked reserve message is not in flight */
    if ((LONG)Message->PortMessage.MessageId < 0)
        return STATUS_MESSAGE_RETRIEVED;

    Incoming = AlpcpIsIncoming(Port, Message);
    if (!Message->u1.s1.ReleaseMessage)
        AlpcpGetCancelTarget(Port, Message, Incoming, &QueuePort, &SequencePort);

    /* A receiver copying the message out counts as still holding it */
    Queued = (Message->PortQueue != NULL);
    if (Incoming)
    {
        Status = STATUS_PENDING;
        Proceed = Queued &&
                  (Message->u1.s1.QueueType == ALPCP_QUEUE_PENDING) &&
                  !Message->u1.s1.InDispatch;
    }
    else if (Queued &&
             ((Message->u1.s1.QueueType != ALPCP_QUEUE_PENDING) || Message->u1.s1.InDispatch))
    {
        Status = STATUS_SUCCESS;
        Proceed = TRUE;
    }
    else
    {
        Status = STATUS_MESSAGE_RETRIEVED;
        Proceed = FALSE;
    }

    if ((Flags & ALPCP_CANCEL_TRY) && !Proceed)
        return Status;

    Notify = QueuePort && SequencePort && (Incoming || (Flags & ALPCP_CANCEL_NOTIFY_SENDER));

    if (!Message->u1.s1.InDispatch)
        AlpcpDetachMessageAttributes(Message, Old);

    AlpcpMarkCanceled(Message);
    Message->u1.s1.ReleaseMessage = TRUE;

    *OldOwner = Message->OwnerPort;
    Message->OwnerPort = NULL;

    /* A synchronous sender stops waiting with STATUS_MESSAGE_LOST; others get a notice */
    if (Message->WaitBlock)
        AlpcpWakeSender(Message);
    else if (Notify)
        AlpcpPostCancelNotice(Message, QueuePort, SequencePort);

    if ((Message->u1.s1.QueueType == ALPCP_QUEUE_PENDING) && Message->u1.s1.InDispatch)
        AlpcpUnlinkMessage(Message);

    /* Nothing left to receive or answer it: it goes now */
    if ((Message->u1.s1.QueueType == ALPCP_QUEUE_NONE) && !Message->u1.s1.InDispatch)
        AlpcpRetireMessage(Message, FreeList);

    return Status;
}

NTSTATUS
NTAPI
NtAlpcCancelMessage(
    _In_ HANDLE PortHandle,
    _In_ ULONG Flags,
    _In_ PALPC_CONTEXT_ATTR MessageContext)
{
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();
    ALPCP_SEND_ATTRIBUTES Old;
    PKALPC_MESSAGE Message;
    PALPC_PORT Port, OldOwner = NULL;
    LIST_ENTRY FreeList;
    PVOID Context;
    PULONG Packed;
    ULONG MessageId, CallbackId;
    NTSTATUS Status;

    PAGED_CODE();

    if (Flags & ~ALPCP_CANCEL_FLAGS_VALID)
        return STATUS_INVALID_PARAMETER;

    _SEH2_TRY
    {
        if ((PreviousMode != KernelMode) && (Flags & ALPCP_CANCEL_WOW64_CONTEXT))
        {
            /* 32 bit layout: PortContext, MessageContext, Sequence, MessageId, CallbackId */
            ProbeForRead(MessageContext, 5 * sizeof(ULONG), sizeof(ULONG));
            Packed = (PULONG)MessageContext;
            Context = ULongToPtr(Packed[1]);
            MessageId = Packed[3];
            CallbackId = Packed[4];
        }
        else
        {
            if (PreviousMode != KernelMode)
                ProbeForRead(MessageContext, sizeof(*MessageContext), sizeof(ULONG));
            Context = MessageContext->MessageContext;
            MessageId = MessageContext->MessageId;
            CallbackId = MessageContext->CallbackId;
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;

    if (!MessageId)
        return STATUS_MESSAGE_NOT_FOUND;

    Status = ObReferenceObjectByHandle(PortHandle,
                                       PORT_CONNECT,
                                       AlpcPortObjectType,
                                       PreviousMode,
                                       (PVOID*)&Port,
                                       NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    RtlZeroMemory(&Old, sizeof(Old));
    InitializeListHead(&FreeList);
    AlpcpAcquireLock();

    Status = AlpcpLookupMessage(Port, MessageId, CallbackId, &Message);
    if (NT_SUCCESS(Status) &&
        (Flags & ALPCP_CANCEL_CHECK_CONTEXT) &&
        (Context != ((Port->u1.s1.Type == ALPCP_CLIENT_PORT) ?
                     Message->MessageAttributes.ClientContext :
                     Message->MessageAttributes.ServerContext)))
    {
        Status = STATUS_CONTEXT_MISMATCH;
    }

    if (NT_SUCCESS(Status))
    {
        if (Message->u1.s1.Canceled)
            Status = STATUS_REQUEST_CANCELED;
        else
            Status = AlpcpCancelRequest(Port, Message, Flags, &Old, &OldOwner, &FreeList);
    }

    AlpcpReleaseLock();
    AlpcpFreeMessageList(&FreeList);

    AlpcpReleaseSendAttributes(&Old);
    if (OldOwner)
        ObDereferenceObject(OldOwner);

    ObDereferenceObject(Port);
    return Status;
}
