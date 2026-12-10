/*
 * PROJECT:     ReactOS Kernel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     ALPC port objects, port attributes, close and information queries
 */

#include <ntoskrnl.h>
#define NDEBUG
#include <debug.h>

POBJECT_TYPE AlpcPortObjectType;
KGUARDED_MUTEX AlpcpLock;
KEVENT AlpcpDispatchEvent;
PHANDLE_TABLE AlpcpMessageTable;

static LIST_ENTRY AlpcpPortList;

static GENERIC_MAPPING AlpcpPortMapping =
{
    READ_CONTROL | PORT_CONNECT,
    DELETE | PORT_CONNECT,
    0,
    PORT_ALL_ACCESS
};

static
VOID
NTAPI
AlpcpClosePort(
    _In_opt_ PEPROCESS Process,
    _In_ PVOID Object,
    _In_ ACCESS_MASK GrantedAccess,
    _In_ ULONG_PTR ProcessHandleCount,
    _In_ ULONG_PTR SystemHandleCount);

static
VOID
NTAPI
AlpcpDeletePort(
    _In_ PVOID Object);

CODE_SEG("INIT")
BOOLEAN
NTAPI
AlpcInitSystem(VOID)
{
    OBJECT_TYPE_INITIALIZER TypeInit;
    UNICODE_STRING Name;
    NTSTATUS Status;

    KeInitializeGuardedMutex(&AlpcpLock);
    KeInitializeEvent(&AlpcpDispatchEvent, NotificationEvent, FALSE);
    InitializeListHead(&AlpcpPortList);

    RtlZeroMemory(&TypeInit, sizeof(TypeInit));
    RtlInitUnicodeString(&Name, L"ALPC Port");
    TypeInit.Length = sizeof(TypeInit);
    TypeInit.PoolType = NonPagedPool;
    TypeInit.DefaultNonPagedPoolCharge = sizeof(ALPC_PORT);
    TypeInit.GenericMapping = AlpcpPortMapping;
    TypeInit.ValidAccessMask = PORT_ALL_ACCESS;
    TypeInit.InvalidAttributes = OBJ_OPENIF;
    TypeInit.MaintainHandleCount = TRUE;
    TypeInit.UseDefaultObject = FALSE;
    TypeInit.CloseProcedure = AlpcpClosePort;
    TypeInit.DeleteProcedure = AlpcpDeletePort;

    Status = ObCreateObjectType(&Name, &TypeInit, NULL, &AlpcPortObjectType);
    if (!NT_SUCCESS(Status))
        return FALSE;

    AlpcpMessageTable = ExCreateHandleTable(NULL);
    return (AlpcpMessageTable != NULL);
}

NTSTATUS
NTAPI
AlpcpCreatePortObject(
    _In_ KPROCESSOR_MODE PreviousMode,
    _In_opt_ POBJECT_ATTRIBUTES ObjectAttributes,
    _In_ ULONG Type,
    _In_ BOOLEAN Waitable,
    _Out_ PALPC_PORT *Port)
{
    PALPC_PORT NewPort;
    NTSTATUS Status;

    Status = ObCreateObject(PreviousMode,
                            AlpcPortObjectType,
                            ObjectAttributes,
                            PreviousMode,
                            NULL,
                            sizeof(*NewPort),
                            0,
                            0,
                            (PVOID*)&NewPort);
    if (!NT_SUCCESS(Status))
        return Status;

    RtlZeroMemory(NewPort, sizeof(*NewPort));
    InitializeListHead(&NewPort->MainQueue);
    InitializeListHead(&NewPort->LargeMessageQueue);
    InitializeListHead(&NewPort->PendingQueue);
    InitializeListHead(&NewPort->WaitQueue);
    InitializeListHead(&NewPort->DirectQueue);
    InitializeListHead(&NewPort->CanceledQueue);
    InitializeListHead(&NewPort->ResourceListHead);
    NewPort->u1.s1.Type = Type;
    NewPort->u1.s1.Waitable = Waitable;

    /* A wait on a port that is not waitable is satisfied at once */
    KeInitializeSemaphore(&NewPort->Semaphore, Waitable ? 0 : MAXLONG, MAXLONG);
    if (Waitable)
        NewPort->PortAttributes.Flags |= ALPC_PORFLG_WAITABLE_PORT;

    AlpcpAcquireLock();
    InsertTailList(&AlpcpPortList, &NewPort->PortListEntry);
    NewPort->u1.s1.Initialized = TRUE;
    AlpcpReleaseLock();

    *Port = NewPort;
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
AlpcpSetPortAttributes(
    _Inout_ PALPC_PORT Port,
    _In_opt_ PALPC_PORT_ATTRIBUTES Attributes,
    _In_opt_ PALPC_PORT ConnectionPort)
{
    ALPC_PORT_ATTRIBUTES Local;
    BOOLEAN Defaults = FALSE;

    if (Attributes)
    {
        if ((Attributes->MaxMessageLength < ALPCP_HEADER_LENGTH) ||
            (Attributes->MaxMessageLength > MAXUSHORT))
        {
            return STATUS_INVALID_PARAMETER;
        }

        if ((Attributes->Flags & ALPCP_PORT_FLAGS_KERNEL_ONLY) &&
            (ExGetPreviousMode() != KernelMode))
        {
            return STATUS_INVALID_PARAMETER;
        }

        Local = *Attributes;
        Local.Flags &= ALPCP_PORT_FLAGS_VALID;
        Local.DupObjectTypes &= 0xFFD;
    }
    else
    {
        RtlZeroMemory(&Local, sizeof(Local));
        Defaults = TRUE;
        Local.SecurityQos.Length = sizeof(Local.SecurityQos);
        Local.SecurityQos.ImpersonationLevel = SecurityAnonymous;
        Local.SecurityQos.ContextTrackingMode = SECURITY_DYNAMIC_TRACKING;
        Local.SecurityQos.EffectiveOnly = TRUE;
        Local.MaxMessageLength = 0x200;
        Local.MaxPoolUsage = 0x4000;
        Local.MaxSectionSize = 0x4000;
        Local.MaxTotalSectionSize = 0x20000;
    }

    switch (Port->u1.s1.Type)
    {
        case ALPCP_CONNECTION_PORT:
            Local.Flags |= ALPC_PORFLG_ALLOW_LPC_REQUESTS;
            break;

        case ALPCP_CLIENT_PORT:
            if (Defaults)
                Local.Flags |= ALPC_PORFLG_ALLOW_IMPERSONATION;
            if (Local.MaxMessageLength > ConnectionPort->PortAttributes.MaxMessageLength)
                Local.MaxMessageLength = ConnectionPort->PortAttributes.MaxMessageLength;
            break;

        default:
            Local.Flags &= ~ALPC_PORFLG_ALLOW_LPC_REQUESTS;
            break;
    }

    if ((Local.SecurityQos.ContextTrackingMode != SECURITY_STATIC_TRACKING) &&
        (Local.SecurityQos.ContextTrackingMode != SECURITY_DYNAMIC_TRACKING))
    {
        return STATUS_INVALID_PARAMETER;
    }

    if ((ULONG)Local.SecurityQos.ImpersonationLevel > SecurityDelegation)
        return STATUS_BAD_IMPERSONATION_LEVEL;

    Port->PortAttributes = Local;
    return STATUS_SUCCESS;
}

VOID
NTAPI
AlpcpSetOwnerProcess(
    _Inout_ PALPC_PORT Port)
{
    PEPROCESS Owner;

    if (Port->PortAttributes.Flags & ALPC_PORFLG_SYSTEM_PROCESS)
        Owner = PsInitialSystemProcess;
    else
        Owner = PsGetCurrentProcess();

    ObReferenceObject(Owner);
    Port->OwnerProcess = Owner;
}

PALPC_COMMUNICATION_INFO
NTAPI
AlpcpAllocateCommunicationInfo(VOID)
{
    PALPC_COMMUNICATION_INFO Info;

    Info = ExAllocatePoolZero(NonPagedPool, sizeof(*Info), TAG_ALPC_CONNECTION);
    if (!Info)
        return NULL;

    InitializeListHead(&Info->CommunicationList);
    Info->ReferenceCount = 1;
    return Info;
}

VOID
NTAPI
AlpcpDereferenceCommunicationInfo(
    _In_ PALPC_COMMUNICATION_INFO CommunicationInfo)
{
    PALPC_PORT ConnectionPort = NULL;
    LIST_ENTRY FreeList;

    if (InterlockedDecrement(&CommunicationInfo->ReferenceCount))
        return;

    InitializeListHead(&FreeList);
    AlpcpAcquireLock();

    /* A client connection holds a reference on its connection port */
    if (CommunicationInfo->CommunicationList.Flink != &CommunicationInfo->CommunicationList)
    {
        RemoveEntryList(&CommunicationInfo->CommunicationList);
        ConnectionPort = CommunicationInfo->ConnectionPort;
    }

    if (CommunicationInfo->CloseMessage)
        AlpcpRetireMessage(CommunicationInfo->CloseMessage, &FreeList);

    AlpcpReleaseLock();

    AlpcpFreeMessageList(&FreeList);
    if (ConnectionPort)
        ObDereferenceObject(ConnectionPort);

    AlpcpFreeHandleTable(&CommunicationInfo->HandleTable);
    ExFreePoolWithTag(CommunicationInfo, TAG_ALPC_CONNECTION);
}

NTSTATUS
NTAPI
AlpcpCaptureMessageHeader(
    _In_ PPORT_MESSAGE Message,
    _In_ KPROCESSOR_MODE PreviousMode,
    _Out_ PPORT_MESSAGE Captured)
{
    USHORT DataLength;

    _SEH2_TRY
    {
        if (PreviousMode != KernelMode)
            ProbeForRead(Message, sizeof(*Message), sizeof(ULONG));

        *Captured = *Message;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;

    DataLength = Captured->u1.s1.DataLength;
    if ((ULONG)DataLength + ALPCP_HEADER_LENGTH > MAXUSHORT)
        return STATUS_INVALID_PARAMETER;

    if ((USHORT)Captured->u1.s1.TotalLength != DataLength + ALPCP_HEADER_LENGTH)
        return STATUS_INVALID_PARAMETER;

    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
AlpcpCaptureMessage(
    _In_ PPORT_MESSAGE Message,
    _In_ KPROCESSOR_MODE PreviousMode,
    _Out_ PALPCP_CAPTURED_MESSAGE Captured)
{
    NTSTATUS Status;
    USHORT DataLength;

    Captured->Data = NULL;
    Captured->DataAllocated = FALSE;

    Status = AlpcpCaptureMessageHeader(Message, PreviousMode, &Captured->Header);
    if (!NT_SUCCESS(Status))
        return Status;

    DataLength = Captured->Header.u1.s1.DataLength;
    if (!DataLength)
        return STATUS_SUCCESS;

    Captured->Data = ExAllocatePoolWithTag(PagedPool, DataLength, TAG_ALPC_DATA);
    if (!Captured->Data)
        return STATUS_INSUFFICIENT_RESOURCES;

    Captured->DataAllocated = TRUE;

    _SEH2_TRY
    {
        if (PreviousMode != KernelMode)
            ProbeForRead(Message + 1, DataLength, 1);

        RtlCopyMemory(Captured->Data, Message + 1, DataLength);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        AlpcpReleaseCapturedMessage(Captured);
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;

    return STATUS_SUCCESS;
}

VOID
NTAPI
AlpcpReleaseCapturedMessage(
    _In_ PALPCP_CAPTURED_MESSAGE Captured)
{
    if (Captured->DataAllocated)
        ExFreePoolWithTag(Captured->Data, TAG_ALPC_DATA);

    Captured->Data = NULL;
    Captured->DataAllocated = FALSE;
}

/**
 * @brief Queue the connection's LPC_PORT_CLOSED message to the other side.
 */
static
VOID
NTAPI
AlpcpSendCloseMessage(
    _In_ PALPC_PORT Port)
{
    PALPC_COMMUNICATION_INFO Info = Port->CommunicationInfo;
    PALPC_PORT QueuePort, SequencePort, CallbackPort = NULL;
    PKALPC_MESSAGE Message;
    LIST_ENTRY FreeList;
    LONGLONG CreateTime;

    if ((Port->u1.s1.Type == ALPCP_CONNECTION_PORT) || !Info)
        return;

    CreateTime = PsGetProcessCreateTimeQuadPart(PsGetCurrentProcess());
    InitializeListHead(&FreeList);
    AlpcpAcquireLock();

    if (Port->u1.s1.ConnectionPending)
        goto Done;

    Message = Info->CloseMessage;
    Info->CloseMessage = NULL;
    if (!Message)
        goto Done;

    if (Port->u1.s1.Type == ALPCP_CLIENT_PORT)
    {
        QueuePort = Info->ConnectionPort;
        SequencePort = Info->ServerCommunicationPort;
    }
    else
    {
        QueuePort = Info->ClientCommunicationPort;
        SequencePort = QueuePort;
    }

    if (!QueuePort || !SequencePort ||
        QueuePort->u1.s1.Disconnected || SequencePort->u1.s1.Disconnected ||
        !(QueuePort->PortAttributes.Flags & ALPC_PORFLG_ALLOW_LPC_REQUESTS))
    {
        AlpcpRetireMessage(Message, &FreeList);
        goto Done;
    }

    *(PLONGLONG)AlpcpMessageData(Message) = CreateTime;
    Message->PortMessage.u1.s1.DataLength = sizeof(LONGLONG);
    Message->PortMessage.u1.s1.TotalLength = ALPCP_HEADER_LENGTH + sizeof(LONGLONG);
    Message->PortMessage.u2.s2.Type = LPC_PORT_CLOSED;
    Message->PortMessage.u2.s2.DataInfoOffset = 0;
    Message->PortMessage.ClientId.UniqueProcess = NULL;
    Message->PortMessage.ClientId.UniqueThread = NULL;
    Message->u1.s1.ReleaseMessage = TRUE;
    Message->SequenceNo = ++SequencePort->SequenceNo;
    Message->MessageAttributes.PortContext = SequencePort->PortContext;
    Message->OwnerPort = Port;
    ObReferenceObject(Port);
    Message->CommunicationInfo = Info;
    InterlockedIncrement(&Info->ReferenceCount);
    Message->ConnectionPort = Info->ConnectionPort;
    CallbackPort = AlpcpQueueMessage(QueuePort, Message, ALPCP_DISPATCH_CLOSE, &FreeList);

Done:
    AlpcpReleaseLock();
    AlpcpSignalPort(CallbackPort, ALPCP_DISPATCH_CLOSE);
    AlpcpFreeMessageList(&FreeList);
}

/**
 * @brief Mark a port disconnected and abandon what it sent to its peer.
 */
static
NTSTATUS
NTAPI
AlpcpDisconnectPortLocked(
    _Inout_ PALPC_PORT Port,
    _In_ ULONG Flags,
    _Inout_ PLIST_ENTRY FreeList)
{
    PALPC_COMMUNICATION_INFO Info = Port->CommunicationInfo;
    PALPC_PORT Peer = NULL, NotifyPort = NULL;

    if (Flags & ALPCP_DISCONNECT_NO_FLUSH)
        Port->u1.s1.NoFlushOnClose = TRUE;

    if (Port->u1.s1.Disconnected)
        return STATUS_PORT_DISCONNECTED;

    Port->u1.s1.Disconnected = TRUE;

    /* Async requests this side sent come back to it as LPC_CANCELED notices */
    if (Info)
    {
        if (Port->u1.s1.Type == ALPCP_CLIENT_PORT)
        {
            Peer = Info->ConnectionPort;
            NotifyPort = Port;
        }
        else if (Port->u1.s1.Type == ALPCP_SERVER_PORT)
        {
            Peer = Info->ClientCommunicationPort;
            NotifyPort = Info->ConnectionPort;
        }
    }

    if (Peer)
        AlpcpCancelMessagesByOwner(Port, Peer, TRUE, TRUE, NotifyPort, FreeList);

    return STATUS_SUCCESS;
}

static
VOID
NTAPI
AlpcpWakeReceivers(
    _Inout_ PALPC_PORT Port)
{
    PALPCP_WAIT_BLOCK WaitBlock;
    PLIST_ENTRY Entry;

    while (!IsListEmpty(&Port->WaitQueue))
    {
        Entry = RemoveHeadList(&Port->WaitQueue);
        InitializeListHead(Entry);
        WaitBlock = CONTAINING_RECORD(Entry, ALPCP_WAIT_BLOCK, WaitListEntry);
        WaitBlock->Message = NULL;
        WaitBlock->Signaled = TRUE;
        KeSetEvent(&WaitBlock->Event, IO_NO_INCREMENT, FALSE);
    }

    if (Port->u1.s1.Waitable)
        KeReleaseSemaphore(&Port->Semaphore, IO_NO_INCREMENT, 1, FALSE);
}

static
VOID
NTAPI
AlpcpDoPortCleanup(
    _Inout_ PALPC_PORT Port)
{
    PALPC_COMMUNICATION_INFO Info = Port->CommunicationInfo;
    PALPC_PORT ConnectionPort, ClientPort;
    PALPC_COMPLETION_LIST List;
    LIST_ENTRY FreeList;

    InitializeListHead(&FreeList);
    AlpcpAcquireLock();

    AlpcpDisconnectPortLocked(Port, 0, &FreeList);
    Port->u1.s1.Closed = TRUE;
    List = AlpcpDetachCompletionList(Port);
    AlpcpFlushPortQueues(Port, &FreeList);

    /* A server port also takes its client's requests out of the connection port */
    if ((Port->u1.s1.Type == ALPCP_SERVER_PORT) && Info)
    {
        ConnectionPort = Info->ConnectionPort;
        ClientPort = Info->ClientCommunicationPort;
        if (ConnectionPort && !ConnectionPort->u1.s1.Closed &&
            ClientPort && !ClientPort->u1.s1.ConnectionPending)
        {
            AlpcpCancelMessagesByOwner(ClientPort,
                                       ConnectionPort,
                                       !Port->u1.s1.NoFlushOnClose,
                                       FALSE,
                                       NULL,
                                       &FreeList);
            AlpcpFlushCanceledQueue(ConnectionPort, Port, &FreeList);
        }
    }

    AlpcpWakeReceivers(Port);
    AlpcpReleaseLock();

    AlpcpFreeCompletionList(List);
    AlpcpFreeMessageList(&FreeList);

    /* Sections, views and contexts go with the owner's last handle */
    AlpcpFlushResourcesPort(Port);
}

static
VOID
NTAPI
AlpcpClosePort(
    _In_opt_ PEPROCESS Process,
    _In_ PVOID Object,
    _In_ ACCESS_MASK GrantedAccess,
    _In_ ULONG_PTR ProcessHandleCount,
    _In_ ULONG_PTR SystemHandleCount)
{
    PALPC_PORT Port = Object;

    UNREFERENCED_PARAMETER(GrantedAccess);
    UNREFERENCED_PARAMETER(SystemHandleCount);

    if (ProcessHandleCount != 1)
        return;

    if (!(Port->PortAttributes.Flags & ALPC_PORFLG_SYSTEM_PROCESS) &&
        (Port->OwnerProcess != Process))
    {
        return;
    }

    AlpcpDoPortCleanup(Port);

    if (!(Port->PortAttributes.Flags & ALPC_PORFLG_LPC_MODE))
        AlpcpSendCloseMessage(Port);
}

static
VOID
NTAPI
AlpcpDeletePort(
    _In_ PVOID Object)
{
    PALPC_PORT Port = Object;
    PALPC_COMMUNICATION_INFO Info = Port->CommunicationInfo;
    PALPC_COMPLETION_LIST List;
    PALPC_PORT Other;
    LIST_ENTRY FreeList;

    InitializeListHead(&FreeList);
    AlpcpAcquireLock();

    if (Port->u1.s1.Initialized)
        RemoveEntryList(&Port->PortListEntry);

    Port->u1.s1.Closed = TRUE;
    List = AlpcpDetachCompletionList(Port);
    AlpcpFlushPortQueues(Port, &FreeList);
    AlpcpWakeReceivers(Port);

    if (Info)
    {
        switch (Port->u1.s1.Type)
        {
            case ALPCP_CLIENT_PORT:
                if (Info->ClientCommunicationPort == Port)
                    Info->ClientCommunicationPort = NULL;
                Other = Info->ServerCommunicationPort;
                break;

            case ALPCP_SERVER_PORT:
                if (Info->ServerCommunicationPort == Port)
                    Info->ServerCommunicationPort = NULL;
                Other = Info->ClientCommunicationPort;
                break;

            default:
                if (Info->ConnectionPort == Port)
                    Info->ConnectionPort = NULL;
                Other = NULL;
                break;
        }

        if (Other)
        {
            Other->TargetQueuePort = NULL;
            Other->TargetSequencePort = NULL;
        }
    }

    AlpcpReleaseLock();
    AlpcpFreeCompletionList(List);
    AlpcpFreeMessageList(&FreeList);

    if (Info)
        AlpcpDereferenceCommunicationInfo(Info);

    if ((Port->u1.s1.Type == ALPCP_CLIENT_PORT) && Port->StaticSecurity.ClientToken)
        SeDeleteClientSecurity(&Port->StaticSecurity);

    if (Port->OwnerProcess)
        ObDereferenceObject(Port->OwnerProcess);

    if (Port->CompletionPort)
        ObDereferenceObject(Port->CompletionPort);

    if (Port->CallbackObject)
        ObDereferenceObject(Port->CallbackObject);
}

NTSTATUS
NTAPI
NtAlpcCreatePort(
    _Out_ PHANDLE PortHandle,
    _In_opt_ POBJECT_ATTRIBUTES ObjectAttributes,
    _In_opt_ PALPC_PORT_ATTRIBUTES PortAttributes)
{
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();
    ALPC_PORT_ATTRIBUTES Captured;
    PALPC_PORT_ATTRIBUTES Attributes = NULL;
    PALPC_COMMUNICATION_INFO Info;
    PALPC_PORT Port;
    HANDLE Handle;
    NTSTATUS Status;

    PAGED_CODE();

    _SEH2_TRY
    {
        if (PreviousMode != KernelMode)
        {
            ProbeForWriteHandle(PortHandle);
            if (PortAttributes)
                ProbeForRead(PortAttributes, sizeof(*PortAttributes), sizeof(ULONG));
        }

        if (PortAttributes)
        {
            Captured = *PortAttributes;
            Attributes = &Captured;
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;

    Status = AlpcpCreatePortObject(PreviousMode,
                                   ObjectAttributes,
                                   ALPCP_CONNECTION_PORT,
                                   Attributes && (Attributes->Flags & ALPC_PORFLG_WAITABLE_PORT),
                                   &Port);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = AlpcpSetPortAttributes(Port, Attributes, NULL);
    if (!NT_SUCCESS(Status))
    {
        ObDereferenceObject(Port);
        return Status;
    }

    AlpcpSetOwnerProcess(Port);

    Info = AlpcpAllocateCommunicationInfo();
    if (!Info)
    {
        ObDereferenceObject(Port);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Info->ConnectionPort = Port;
    Port->CommunicationInfo = Info;

    Status = ObInsertObject(Port, NULL, PORT_ALL_ACCESS, 0, NULL, &Handle);
    if (!NT_SUCCESS(Status))
        return Status;

    _SEH2_TRY
    {
        *PortHandle = Handle;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    return Status;
}

NTSTATUS
NTAPI
NtAlpcDisconnectPort(
    _In_ HANDLE PortHandle,
    _In_ ULONG Flags)
{
    PALPC_PORT Port;
    LIST_ENTRY FreeList;
    NTSTATUS Status;

    PAGED_CODE();

    if (Flags & ~ALPCP_DISCONNECT_NO_FLUSH)
        return STATUS_INVALID_PARAMETER;

    Status = ObReferenceObjectByHandle(PortHandle,
                                       PORT_CONNECT,
                                       AlpcPortObjectType,
                                       ExGetPreviousMode(),
                                       (PVOID*)&Port,
                                       NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    InitializeListHead(&FreeList);
    AlpcpAcquireLock();
    Status = AlpcpDisconnectPortLocked(Port, Flags, &FreeList);
    AlpcpReleaseLock();

    AlpcpFreeMessageList(&FreeList);
    ObDereferenceObject(Port);
    return Status;
}

/**
 * @brief Reference the port on the other end of a connection.
 */
PALPC_PORT
NTAPI
AlpcpReferenceConnectedPort(
    _In_ PALPC_PORT Port)
{
    PALPC_COMMUNICATION_INFO Info = Port->CommunicationInfo;
    PALPC_PORT Connected = NULL;

    AlpcpAcquireLock();

    if (Port->u1.s1.Type == ALPCP_CONNECTION_PORT)
        Connected = Port;
    else if (Info && (Port->u1.s1.Type == ALPCP_CLIENT_PORT))
        Connected = Info->ServerCommunicationPort;
    else if (Info)
        Connected = Info->ClientCommunicationPort;

    if (Connected && !ObReferenceObjectSafe(Connected))
        Connected = NULL;

    AlpcpReleaseLock();
    return Connected;
}

NTSTATUS
NTAPI
AlpcpCheckProcessUserSid(
    _In_ PEPROCESS Process,
    _In_ PSID Sid)
{
    PTOKEN_USER User;
    PACCESS_TOKEN Token;
    NTSTATUS Status;

    Token = PsReferencePrimaryToken(Process);
    Status = SeQueryInformationToken(Token, TokenUser, (PVOID*)&User);
    PsDereferencePrimaryToken(Token);
    if (!NT_SUCCESS(Status))
        return Status;

    if (!RtlEqualSid(Sid, User->User.Sid))
        Status = STATUS_SERVER_SID_MISMATCH;

    ExFreePool(User);
    return Status;
}

static
NTSTATUS
NTAPI
AlpcpQueryConnectedSid(
    _In_ PALPC_PORT Port,
    _In_ PVOID PortInformation,
    _In_ KPROCESSOR_MODE PreviousMode)
{
    PALPC_PORT Connected;
    PSID Sid;
    NTSTATUS Status;

    Status = SepCaptureSid(PortInformation, PreviousMode, PagedPool, FALSE, &Sid);
    if (!NT_SUCCESS(Status))
        return Status;

    Connected = AlpcpReferenceConnectedPort(Port);
    if (!Connected || !Connected->OwnerProcess)
        Status = STATUS_PORT_DISCONNECTED;
    else
        Status = AlpcpCheckProcessUserSid(Connected->OwnerProcess, Sid);

    if (Connected)
        ObDereferenceObject(Connected);

    SepReleaseSid(Sid, PreviousMode, FALSE);
    return Status;
}

/**
 * @brief Count a send that tracks port references and wake the thread waiting for that count.
 */
VOID
NTAPI
AlpcpTrackPortReference(
    _Inout_ PALPC_PORT Port)
{
    LONG Count = InterlockedIncrement(&Port->ReferenceNo);

    if (!Port->ReferenceNoWait)
        return;

    AlpcpAcquireLock();
    if (Port->ReferenceNoWait && (Port->ReferenceNoWait->Target == Count))
        KeSetEvent(&Port->ReferenceNoWait->Event, IO_NO_INCREMENT, FALSE);
    AlpcpReleaseLock();
}

/**
 * @brief Wait until ReferenceNo equals the count the caller passes. One waiter per port.
 */
static
NTSTATUS
NTAPI
AlpcpWaitForPortReferences(
    _In_opt_ PALPC_PORT Port,
    _In_reads_bytes_(Length) PVOID PortInformation,
    _In_ ULONG Length,
    _In_ KPROCESSOR_MODE PreviousMode,
    _Out_opt_ PULONG ReturnLength)
{
    ALPCP_REFERENCE_WAIT Wait;
    NTSTATUS Status;

    if (!Port || (Length != sizeof(ULONG)))
        return STATUS_INVALID_PARAMETER;

    _SEH2_TRY
    {
        if (PreviousMode != KernelMode)
            Wait.Target = *(volatile LONG *)min((ULONG_PTR)PortInformation, (ULONG_PTR)MmUserProbeAddress);
        else
            Wait.Target = *(PLONG)PortInformation;

        if (ReturnLength)
            *ReturnLength = 0;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;

    if (Port->ReferenceNo == Wait.Target)
        return STATUS_SUCCESS;

    KeInitializeEvent(&Wait.Event, SynchronizationEvent, FALSE);

    AlpcpAcquireLock();

    if (Port->ReferenceNoWait)
    {
        AlpcpReleaseLock();
        return STATUS_INVALID_PARAMETER;
    }

    if (Port->ReferenceNo == Wait.Target)
    {
        AlpcpReleaseLock();
        return STATUS_SUCCESS;
    }

    Port->ReferenceNoWait = &Wait;
    AlpcpReleaseLock();

    for (;;)
    {
        Status = KeWaitForSingleObject(&Wait.Event, WrUserRequest, KernelMode, TRUE, NULL);
        if (Status == STATUS_SUCCESS)
            break;

        if (PsIsThreadTerminating(PsGetCurrentThread()))
        {
            Status = STATUS_THREAD_IS_TERMINATING;
            break;
        }
    }

    AlpcpAcquireLock();
    Port->ReferenceNoWait = NULL;
    AlpcpReleaseLock();

    return Status;
}

/**
 * @brief Find the message a thread is blocked on in a synchronous request and reference its ports.
 *
 * @param[out] ConnectionPort
 * Connection port of the request, for the name.
 *
 * @param[out] Peer
 * Port whose owner process the thread waits on.
 */
static
VOID
NTAPI
AlpcpFindBlockedRequest(
    _In_ PETHREAD Thread,
    _Out_ PALPC_PORT *ConnectionPort,
    _Out_ PALPC_PORT *Peer)
{
    PLIST_ENTRY Queues[4], Head, Entry, PortEntry;
    PALPC_COMMUNICATION_INFO Info;
    PKALPC_MESSAGE Message = NULL;
    PALPC_PORT Port, Requester, Other;
    ULONG Index;

    *ConnectionPort = NULL;
    *Peer = NULL;

    AlpcpAcquireLock();

    for (PortEntry = AlpcpPortList.Flink; PortEntry != &AlpcpPortList && !Message; PortEntry = PortEntry->Flink)
    {
        Port = CONTAINING_RECORD(PortEntry, ALPC_PORT, PortListEntry);
        if (!Port->u1.s1.Initialized || Port->u1.s1.Closed)
            continue;

        Queues[0] = &Port->MainQueue;
        Queues[1] = &Port->PendingQueue;
        Queues[2] = &Port->LargeMessageQueue;
        Queues[3] = &Port->DirectQueue;

        for (Index = 0; (Index < RTL_NUMBER_OF(Queues)) && !Message; Index += 1)
        {
            Head = Queues[Index];
            for (Entry = Head->Flink; Entry != Head; Entry = Entry->Flink)
            {
                if (CONTAINING_RECORD(Entry, KALPC_MESSAGE, Entry)->WaitingThread == Thread)
                {
                    Message = CONTAINING_RECORD(Entry, KALPC_MESSAGE, Entry);
                    break;
                }
            }
        }
    }

    Requester = Message ? Message->OwnerPort : NULL;
    Info = Requester ? Requester->CommunicationInfo : NULL;
    if (Info && Info->ConnectionPort && ObReferenceObjectSafe(Info->ConnectionPort))
    {
        *ConnectionPort = Info->ConnectionPort;

        /* A server port waits on its client; everything else on the server */
        if (Requester->u1.s1.Type == ALPCP_SERVER_PORT)
            Other = Info->ClientCommunicationPort;
        else
            Other = Info->ConnectionPort;

        if (Other && ((Other == *ConnectionPort) || ObReferenceObjectSafe(Other)))
        {
            *Peer = Other;
        }
        else
        {
            ObDereferenceObject(*ConnectionPort);
            *ConnectionPort = NULL;
        }
    }

    AlpcpReleaseLock();
}

/**
 * @brief Tell which server a thread is blocked on and the name of its connection port.
 */
static
NTSTATUS
NTAPI
AlpcpQueryServerInformation(
    _In_opt_ PALPC_PORT Port,
    _Inout_updates_bytes_(Length) PVOID PortInformation,
    _In_ ULONG Length,
    _In_ KPROCESSOR_MODE PreviousMode,
    _Out_opt_ PULONG ReturnLength)
{
    PALPC_SERVER_INFORMATION Info = PortInformation;
    POBJECT_NAME_INFORMATION Name = NULL;
    PALPC_PORT ConnectionPort, Peer;
    HANDLE ThreadHandle, ProcessId = NULL;
    BOOLEAN Blocked = FALSE;
    ULONG Room = 0, NameSize = 0, Required;
    PETHREAD Thread;
    NTSTATUS Status;

    if (Port || (Length < sizeof(HANDLE)))
        return STATUS_INVALID_PARAMETER;

    _SEH2_TRY
    {
        if ((PreviousMode != KernelMode) && ((ULONG_PTR)PortInformation & (sizeof(ULONG) - 1)))
            ExRaiseDatatypeMisalignment();

        ThreadHandle = Info->In.ThreadHandle;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;

    Status = ObReferenceObjectByHandle(ThreadHandle,
                                       THREAD_QUERY_INFORMATION,
                                       PsThreadType,
                                       PreviousMode,
                                       (PVOID*)&Thread,
                                       NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    AlpcpFindBlockedRequest(Thread, &ConnectionPort, &Peer);
    ObDereferenceObject(Thread);

    if (ConnectionPort)
    {
        if (Peer->OwnerProcess)
        {
            ProcessId = PsGetProcessId(Peer->OwnerProcess);

            /* The name goes behind the fixed part of the output */
            if (Length > (ULONG)FIELD_OFFSET(ALPC_SERVER_INFORMATION, Out.ConnectionPortName))
                Room = Length - FIELD_OFFSET(ALPC_SERVER_INFORMATION, Out.ConnectionPortName);

            Status = ObQueryNameString(ConnectionPort, NULL, 0, &NameSize);
            if (Status == STATUS_INFO_LENGTH_MISMATCH && (NameSize <= Room))
            {
                Name = ExAllocatePoolZero(PagedPool, NameSize, TAG_ALPC_NAME);
                if (!Name)
                {
                    Status = STATUS_NO_MEMORY;
                }
                else
                {
                    Status = ObQueryNameString(ConnectionPort, Name, NameSize, &NameSize);
                    if (!NT_SUCCESS(Status))
                    {
                        ExFreePoolWithTag(Name, TAG_ALPC_NAME);
                        Name = NULL;
                    }
                }
            }

            Blocked = NT_SUCCESS(Status);
        }

        if (Peer != ConnectionPort)
            ObDereferenceObject(Peer);
        ObDereferenceObject(ConnectionPort);
    }

    Required = sizeof(*Info);
    if (Name)
        Required += Name->Name.MaximumLength;
    else if (Status == STATUS_INFO_LENGTH_MISMATCH)
        Required = FIELD_OFFSET(ALPC_SERVER_INFORMATION, Out.ConnectionPortName) + NameSize;

    if (Length < Required)
        Status = STATUS_INFO_LENGTH_MISMATCH;

    _SEH2_TRY
    {
        if (NT_SUCCESS(Status))
        {
            Info->Out.ThreadBlocked = Blocked;
            Info->Out.ConnectedProcessId = ProcessId;
            if (Name)
            {
                Info->Out.ConnectionPortName.Length = Name->Name.Length;
                Info->Out.ConnectionPortName.MaximumLength = Name->Name.MaximumLength;
                Info->Out.ConnectionPortName.Buffer = (PWSTR)(Info + 1);
                RtlCopyMemory(Info + 1, Name->Name.Buffer, Name->Name.MaximumLength);
            }
            else
            {
                Info->Out.ConnectionPortName.Length = 0;
                Info->Out.ConnectionPortName.MaximumLength = 0;
                Info->Out.ConnectionPortName.Buffer = NULL;
            }
        }

        if (ReturnLength && (NT_SUCCESS(Status) || (Status == STATUS_INFO_LENGTH_MISMATCH)))
            *ReturnLength = Required;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    if (Name)
        ExFreePoolWithTag(Name, TAG_ALPC_NAME);

    return Status;
}

NTSTATUS
NTAPI
NtAlpcQueryInformation(
    _In_opt_ HANDLE PortHandle,
    _In_ ALPC_PORT_INFORMATION_CLASS PortInformationClass,
    _Inout_updates_bytes_to_(Length, *ReturnLength) PVOID PortInformation,
    _In_ ULONG Length,
    _Out_opt_ PULONG ReturnLength)
{
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();
    PALPC_PORT Port = NULL;
    PALPC_PORT Connected;
    PALPC_BASIC_INFORMATION Basic;
    PALPC_SERVER_SESSION_INFORMATION Session;
    ULONG Written = 0;
    BOOLEAN SetLength = FALSE;
    NTSTATUS Status;

    PAGED_CODE();

    if (!PortInformation)
        return STATUS_INVALID_PARAMETER;

    if (PreviousMode != KernelMode)
    {
        _SEH2_TRY
        {
            if ((PortInformationClass != AlpcConnectedSIDInformation) &&
                (PortInformationClass != AlpcWaitForPortReferences) &&
                Length)
            {
                ProbeForWrite(PortInformation, Length, sizeof(ULONG));
            }

            if (ReturnLength)
                ProbeForWriteUlong(ReturnLength);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            _SEH2_YIELD(return _SEH2_GetExceptionCode());
        }
        _SEH2_END;
    }

    if (PortHandle)
    {
        Status = ObReferenceObjectByHandle(PortHandle,
                                           READ_CONTROL,
                                           AlpcPortObjectType,
                                           PreviousMode,
                                           (PVOID*)&Port,
                                           NULL);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    switch (PortInformationClass)
    {
        case AlpcBasicInformation:
            if (!Port)
            {
                Status = STATUS_INVALID_PARAMETER;
                break;
            }

            Written = sizeof(*Basic);
            SetLength = TRUE;
            if (Length < sizeof(*Basic))
            {
                Status = STATUS_INFO_LENGTH_MISMATCH;
                break;
            }

            Basic = PortInformation;
            _SEH2_TRY
            {
                Basic->Flags = Port->PortAttributes.Flags & ALPCP_PORT_FLAGS_VALID;
                Basic->SequenceNo = Port->SequenceNo;
                Basic->PortContext = Port->PortContext;
                Status = STATUS_SUCCESS;
            }
            _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
            {
                Status = _SEH2_GetExceptionCode();
            }
            _SEH2_END;
            break;

        case AlpcConnectedSIDInformation:
            if (!Port)
            {
                Status = STATUS_INVALID_PARAMETER;
                break;
            }

            SetLength = TRUE;
            Status = AlpcpQueryConnectedSid(Port, PortInformation, PreviousMode);
            break;

        case AlpcServerSessionInformation:
            Connected = Port ? AlpcpReferenceConnectedPort(Port) : NULL;
            if (!Connected || !Connected->OwnerProcess)
            {
                if (Connected)
                    ObDereferenceObject(Connected);
                Status = STATUS_INVALID_PARAMETER;
                break;
            }

            Written = sizeof(*Session);
            SetLength = TRUE;
            if (Length < sizeof(*Session))
            {
                ObDereferenceObject(Connected);
                Status = STATUS_INFO_LENGTH_MISMATCH;
                break;
            }

            Session = PortInformation;
            _SEH2_TRY
            {
                Session->SessionId = PsGetProcessSessionId(Connected->OwnerProcess);
                Session->ProcessId = HandleToUlong(PsGetProcessId(Connected->OwnerProcess));
                Status = STATUS_SUCCESS;
            }
            _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
            {
                Status = _SEH2_GetExceptionCode();
            }
            _SEH2_END;

            ObDereferenceObject(Connected);
            break;

        case AlpcServerInformation:
            Status = AlpcpQueryServerInformation(Port, PortInformation, Length, PreviousMode, ReturnLength);
            break;

        case AlpcWaitForPortReferences:
            Status = AlpcpWaitForPortReferences(Port, PortInformation, Length, PreviousMode, ReturnLength);
            break;

        default:
            Status = STATUS_INVALID_PARAMETER;
            break;
    }

    if (SetLength && ReturnLength)
    {
        _SEH2_TRY
        {
            *ReturnLength = Written;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;
    }

    if (Port)
        ObDereferenceObject(Port);

    return Status;
}
