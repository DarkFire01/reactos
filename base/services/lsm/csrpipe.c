/*
 * PROJECT:     ReactOS Local Session Manager
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Session Manager calls and the command pipe to the subsystem of each session
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "lsm.h"

#define NDEBUG
#include <debug.h>

/* Pool quota of the session manager port */
#define LSM_WS_PORT_POOL_USAGE      0x80E00

/* One command waiting for, or being run by, the subsystem of a session */
typedef struct _LSM_CSR_COMMAND
{
    LIST_ENTRY Entry;
    HANDLE Done;
    BOOLEAN Waitable;
    BOOLEAN Delivered;
    BOOLEAN Linked;
    CSR_WS_MESSAGE Message;
} LSM_CSR_COMMAND, *PLSM_CSR_COMMAND;

/* The connection to the subsystem of one session */
typedef struct _LSM_CSR_PIPE
{
    LIST_ENTRY Entry;
    ULONG_PTR Cookie;
    ULONG SessionId;
    HANDLE CommunicationPort;
    BOOLEAN Connected;
    BOOLEAN Closed;
    BOOLEAN RequestPending;
    PORT_MESSAGE PendingRequest;
    ULONG LastMessageId;
    LIST_ENTRY Commands;
} LSM_CSR_PIPE, *PLSM_CSR_PIPE;

/* GLOBALS ******************************************************************/

static HANDLE LsmSmApiPort;
static HANDLE LsmWsPort;
static HANDLE LsmWsThread;
static CRITICAL_SECTION LsmCsrLock;
static LIST_ENTRY LsmPipeList;
static ULONG_PTR LsmLastCookie;
static LONG LsmStartsInFlight;
static volatile BOOLEAN LsmCsrStopping;

/* FUNCTIONS ****************************************************************/

static
PLSM_CSR_PIPE
LsmFindPipeBySession(
    _In_ ULONG SessionId)
{
    PLIST_ENTRY Entry;
    PLSM_CSR_PIPE Pipe;

    for (Entry = LsmPipeList.Flink; Entry != &LsmPipeList; Entry = Entry->Flink)
    {
        Pipe = CONTAINING_RECORD(Entry, LSM_CSR_PIPE, Entry);
        if (Pipe->SessionId == SessionId)
            return Pipe;
    }

    return NULL;
}

static
PLSM_CSR_PIPE
LsmFindPipeByCookie(
    _In_ ULONG_PTR Cookie)
{
    PLIST_ENTRY Entry;
    PLSM_CSR_PIPE Pipe;

    for (Entry = LsmPipeList.Flink; Entry != &LsmPipeList; Entry = Entry->Flink)
    {
        Pipe = CONTAINING_RECORD(Entry, LSM_CSR_PIPE, Entry);
        if (Pipe->Cookie == Cookie)
            return Pipe;
    }

    return NULL;
}

static
PLSM_CSR_PIPE
LsmCreatePipe(
    _In_ ULONG SessionId)
{
    PLSM_CSR_PIPE Pipe;

    Pipe = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Pipe));
    if (!Pipe)
        return NULL;

    Pipe->Cookie = ++LsmLastCookie;
    Pipe->SessionId = SessionId;
    InitializeListHead(&Pipe->Commands);
    InsertTailList(&LsmPipeList, &Pipe->Entry);
    return Pipe;
}

/* Fails every command of a pipe that went away. Caller holds the lock. */
static
VOID
LsmFlushCommands(
    _In_ PLSM_CSR_PIPE Pipe)
{
    PLSM_CSR_COMMAND Command;
    PLIST_ENTRY Entry;

    while (!IsListEmpty(&Pipe->Commands))
    {
        Entry = RemoveHeadList(&Pipe->Commands);
        Command = CONTAINING_RECORD(Entry, LSM_CSR_COMMAND, Entry);
        Command->Linked = FALSE;

        if (Command->Waitable)
        {
            Command->Message.ReturnedStatus = STATUS_PORT_DISCONNECTED;
            SetEvent(Command->Done);
        }
        else
        {
            HeapFree(GetProcessHeap(), 0, Command);
        }
    }
}

/**
 * @brief
 * Answers a pending CsrWsGetCommand request of csrss with a command.
 * Caller holds the lock.
 */
static
VOID
LsmDeliverCommand(
    _In_ PLSM_CSR_COMMAND Command,
    _In_ PPORT_MESSAGE Request)
{
    NTSTATUS Status;

    Command->Message.Header = *Request;
    Command->Message.Header.u1.s1.DataLength = (CSHORT)(sizeof(Command->Message) - sizeof(PORT_MESSAGE));
    Command->Message.Header.u1.s1.TotalLength = (CSHORT)sizeof(Command->Message);

    Status = NtAlpcSendWaitReceivePort(LsmWsPort,
                                       0,
                                       &Command->Message.Header,
                                       NULL,
                                       NULL,
                                       NULL,
                                       NULL,
                                       NULL);
    if (!NT_SUCCESS(Status))
        DPRINT1("LSM: handing command %lu to csrss failed, 0x%08lx\n", Command->Message.ApiNumber, Status);

    if (!Command->Waitable)
    {
        RemoveEntryList(&Command->Entry);
        HeapFree(GetProcessHeap(), 0, Command);
        return;
    }

    if (!NT_SUCCESS(Status))
    {
        RemoveEntryList(&Command->Entry);
        Command->Linked = FALSE;
        Command->Message.ReturnedStatus = Status;
        SetEvent(Command->Done);
        return;
    }

    Command->Delivered = TRUE;
}

static
VOID
LsmReplyToCsr(
    _Inout_ PCSR_WS_MESSAGE Message,
    _In_ NTSTATUS ReturnedStatus)
{
    NTSTATUS Status;

    if (!Message->WaitForReply)
        return;

    Message->ReturnedStatus = ReturnedStatus;
    Message->Header.u1.s1.DataLength = (CSHORT)(sizeof(*Message) - sizeof(PORT_MESSAGE));
    Message->Header.u1.s1.TotalLength = (CSHORT)sizeof(*Message);

    Status = NtAlpcSendWaitReceivePort(LsmWsPort, 0, &Message->Header, NULL, NULL, NULL, NULL, NULL);
    if (!NT_SUCCESS(Status))
        DPRINT1("LSM: replying to csrss failed, 0x%08lx\n", Status);
}

/**
 * @brief
 * csrss asks for its next command. The request also carries the result of
 * the command it ran last, when that one was waited on.
 */
static
VOID
LsmOnGetCommand(
    _In_ PLSM_CSR_PIPE Pipe,
    _In_ PCSR_WS_MESSAGE Message,
    _In_ ULONG Length)
{
    PLSM_CSR_COMMAND Command, Next = NULL;
    PLIST_ENTRY Entry;

    if (Message->WaitForReply)
    {
        for (Entry = Pipe->Commands.Flink; Entry != &Pipe->Commands; Entry = Entry->Flink)
        {
            Command = CONTAINING_RECORD(Entry, LSM_CSR_COMMAND, Entry);
            if (Command->Delivered && Command->Message.MessageId == Message->MessageId)
            {
                RtlCopyMemory(&Command->Message, Message, min(Length, sizeof(Command->Message)));
                RemoveEntryList(&Command->Entry);
                Command->Linked = FALSE;
                SetEvent(Command->Done);
                break;
            }
        }
    }

    for (Entry = Pipe->Commands.Flink; Entry != &Pipe->Commands; Entry = Entry->Flink)
    {
        Command = CONTAINING_RECORD(Entry, LSM_CSR_COMMAND, Entry);
        if (!Command->Delivered)
        {
            Next = Command;
            break;
        }
    }

    if (!Next)
    {
        /* Nothing to do yet, the request stays open until a command shows up */
        Pipe->PendingRequest = Message->Header;
        Pipe->RequestPending = TRUE;
        return;
    }

    LsmDeliverCommand(Next, &Message->Header);
}

static
VOID
LsmRejectConnection(
    _In_ PPORT_MESSAGE Request,
    _In_ NTSTATUS Reason)
{
    PCSR_WS_CONNECT_INFO Info = (PCSR_WS_CONNECT_INFO)(Request + 1);
    HANDLE Unused = NULL;

    /* csrss reads the version back and the reason from the low half of Reserved */
    if (Request->u1.s1.DataLength >= sizeof(*Info))
    {
        Info->Version = CSR_WS_CONNECT_VERSION;
        *(PNTSTATUS)&Info->Reserved = Reason;
    }

    NtAlpcAcceptConnectPort(&Unused, LsmWsPort, 0, NULL, NULL, NULL, Request, NULL, FALSE);
}

static
VOID
LsmOnConnectionRequest(
    _In_ PCSR_WS_MESSAGE Message)
{
    PCSR_WS_CONNECT_INFO Info = (PCSR_WS_CONNECT_INFO)(&Message->Header + 1);
    HANDLE CommunicationPort = NULL;
    PLSM_CSR_PIPE Pipe;
    ULONG ProcessId, SessionId;
    NTSTATUS Status;

    ProcessId = HandleToUlong(Message->Header.ClientId.UniqueProcess);

    if (Message->Header.u1.s1.DataLength != sizeof(*Info) ||
        (ULONG)Info->Version != CSR_WS_CONNECT_VERSION)
    {
        DPRINT1("LSM: process %lu connected with a bad version\n", ProcessId);
        LsmRejectConnection(&Message->Header, STATUS_REVISION_MISMATCH);
        return;
    }

    if (!ProcessIdToSessionId(ProcessId, &SessionId))
    {
        DPRINT1("LSM: the session of process %lu is unknown, %lu\n", ProcessId, GetLastError());
        LsmRejectConnection(&Message->Header, STATUS_ACCESS_DENIED);
        return;
    }

    EnterCriticalSection(&LsmCsrLock);

    Pipe = LsmFindPipeBySession(SessionId);

    /* csrss can be faster than the SmStartCsr reply that names its session */
    if (!Pipe && LsmStartsInFlight > 0)
        Pipe = LsmCreatePipe(SessionId);

    if (!Pipe || Pipe->Connected || Pipe->Closed)
    {
        LeaveCriticalSection(&LsmCsrLock);
        DPRINT1("LSM: csrss %lu of session %lu has no pipe\n", ProcessId, SessionId);
        LsmRejectConnection(&Message->Header, STATUS_OBJECTID_NOT_FOUND);
        return;
    }

    Status = NtAlpcAcceptConnectPort(&CommunicationPort,
                                     LsmWsPort,
                                     0,
                                     NULL,
                                     NULL,
                                     (PVOID)Pipe->Cookie,
                                     &Message->Header,
                                     NULL,
                                     TRUE);
    if (!NT_SUCCESS(Status))
    {
        LeaveCriticalSection(&LsmCsrLock);
        DPRINT1("LSM: accepting csrss of session %lu failed, 0x%08lx\n", SessionId, Status);
        return;
    }

    Pipe->CommunicationPort = CommunicationPort;
    Pipe->Connected = TRUE;
    LeaveCriticalSection(&LsmCsrLock);

    DPRINT1("LSM: csrss %lu of session %lu connected\n", ProcessId, SessionId);
    LsmSessionCsrConnected(SessionId);
}

static
VOID
LsmOnConnectionClosed(
    _In_ ULONG_PTR Cookie)
{
    PLSM_CSR_PIPE Pipe;
    ULONG SessionId;

    EnterCriticalSection(&LsmCsrLock);

    Pipe = LsmFindPipeByCookie(Cookie);
    if (!Pipe || Pipe->Closed)
    {
        LeaveCriticalSection(&LsmCsrLock);
        return;
    }

    Pipe->Closed = TRUE;
    Pipe->Connected = FALSE;
    Pipe->RequestPending = FALSE;
    LsmFlushCommands(Pipe);
    if (Pipe->CommunicationPort)
    {
        NtClose(Pipe->CommunicationPort);
        Pipe->CommunicationPort = NULL;
    }
    SessionId = Pipe->SessionId;

    LeaveCriticalSection(&LsmCsrLock);

    DPRINT1("LSM: csrss of session %lu disconnected\n", SessionId);
    LsmSessionCsrDisconnected(SessionId);
}

static
VOID
LsmOnRequest(
    _In_ ULONG_PTR Cookie,
    _Inout_ PCSR_WS_MESSAGE Message,
    _In_ ULONG Length)
{
    PLSM_CSR_PIPE Pipe;

    if (Length < FIELD_OFFSET(CSR_WS_MESSAGE, u))
    {
        DPRINT1("LSM: short message from csrss, %lu bytes\n", Length);
        return;
    }

    switch (Message->ApiNumber)
    {
        case CsrWsGetCommand:
            EnterCriticalSection(&LsmCsrLock);
            Pipe = LsmFindPipeByCookie(Cookie);
            if (Pipe && Pipe->Connected)
                LsmOnGetCommand(Pipe, Message, Length);
            LeaveCriticalSection(&LsmCsrLock);
            break;

        case CsrWsReplyMessage:
        case CsrWsBrokenConnection:
        case CsrWsShadowHotkey:
            DPRINT1("LSM: csrss notification %lu\n", Message->ApiNumber);
            LsmReplyToCsr(Message, STATUS_SUCCESS);
            break;

        default:
            LsmReplyToCsr(Message, STATUS_NOT_IMPLEMENTED);
            break;
    }
}

static
DWORD
WINAPI
LsmCsrReceiveThread(
    _In_ PVOID Parameter)
{
    PALPC_MESSAGE_ATTRIBUTES Attributes;
    PALPC_CONTEXT_ATTR Context;
    PCSR_WS_MESSAGE Message;
    SIZE_T AttributesSize = 0, Length;
    ULONG_PTR Cookie;
    NTSTATUS Status;
    USHORT Type;

    UNREFERENCED_PARAMETER(Parameter);

    AlpcInitializeMessageAttribute(ALPC_MESSAGE_CONTEXT_ATTRIBUTE, NULL, 0, &AttributesSize);
    Attributes = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, AttributesSize);
    Message = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Message));
    if (!Attributes || !Message)
    {
        DPRINT1("LSM: no memory for the csrss receive buffers\n");
        goto Quit;
    }

    Status = AlpcInitializeMessageAttribute(ALPC_MESSAGE_CONTEXT_ATTRIBUTE,
                                            Attributes,
                                            AttributesSize,
                                            &AttributesSize);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("LSM: AlpcInitializeMessageAttribute failed, 0x%08lx\n", Status);
        goto Quit;
    }

    while (!LsmCsrStopping)
    {
        Length = sizeof(*Message);
        Attributes->ValidAttributes = 0;
        Status = NtAlpcSendWaitReceivePort(LsmWsPort,
                                           0,
                                           NULL,
                                           NULL,
                                           &Message->Header,
                                           &Length,
                                           Attributes,
                                           NULL);
        if (LsmCsrStopping)
            break;

        if (!NT_SUCCESS(Status))
        {
            DPRINT1("LSM: receiving from the session manager port failed, 0x%08lx\n", Status);
            if (Status == STATUS_INVALID_HANDLE || Status == STATUS_PORT_DISCONNECTED)
                break;
            Sleep(100);
            continue;
        }

        Cookie = 0;
        if (Attributes->ValidAttributes & ALPC_MESSAGE_CONTEXT_ATTRIBUTE)
        {
            Context = AlpcGetMessageAttribute(Attributes, ALPC_MESSAGE_CONTEXT_ATTRIBUTE);
            if (Context)
                Cookie = (ULONG_PTR)Context->PortContext;
        }

        Length = min((SIZE_T)(USHORT)Message->Header.u1.s1.TotalLength, sizeof(*Message));
        Type = Message->Header.u2.s2.Type & 0xFF;
        switch (Type)
        {
            case LPC_CONNECTION_REQUEST:
                LsmOnConnectionRequest(Message);
                break;

            case LPC_PORT_CLOSED:
            case LPC_CLIENT_DIED:
                LsmOnConnectionClosed(Cookie);
                break;

            case LPC_REQUEST:
            case LPC_REPLY:
            case LPC_DATAGRAM:
                LsmOnRequest(Cookie, Message, (ULONG)Length);
                break;

            default:
                DPRINT1("LSM: ignoring message type %u from csrss\n", Type);
                break;
        }
    }

Quit:
    if (Message)
        HeapFree(GetProcessHeap(), 0, Message);
    if (Attributes)
        HeapFree(GetProcessHeap(), 0, Attributes);
    return 0;
}

NTSTATUS
LsmCsrInitialize(VOID)
{
    PSECURITY_DESCRIPTOR Descriptor = NULL;
    ALPC_PORT_ATTRIBUTES PortAttributes;
    OBJECT_ATTRIBUTES ObjectAttributes;
    UNICODE_STRING PortName;
    NTSTATUS Status;

    InitializeCriticalSection(&LsmCsrLock);
    InitializeListHead(&LsmPipeList);

    Status = SmConnectToSm(NULL, NULL, 0, &LsmSmApiPort);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("LSM: connecting to the Session Manager failed, 0x%08lx\n", Status);
        return Status;
    }

    /* Only SYSTEM (csrss) and administrators may connect */
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:(A;;GA;;;SY)(A;;GA;;;BA)",
                                                              SDDL_REVISION_1,
                                                              &Descriptor,
                                                              NULL))
    {
        DPRINT1("LSM: building the port security failed, %lu\n", GetLastError());
        Descriptor = NULL;
    }

    RtlInitUnicodeString(&PortName, WINSTATION_API_PORT_NAME);
    InitializeObjectAttributes(&ObjectAttributes, &PortName, 0, NULL, Descriptor);

    RtlZeroMemory(&PortAttributes, sizeof(PortAttributes));
    PortAttributes.Flags = ALPC_PORFLG_ALLOW_LPC_REQUESTS;
    PortAttributes.SecurityQos.Length = sizeof(PortAttributes.SecurityQos);
    PortAttributes.SecurityQos.ImpersonationLevel = SecurityImpersonation;
    PortAttributes.SecurityQos.ContextTrackingMode = SECURITY_DYNAMIC_TRACKING;
    PortAttributes.MaxMessageLength = CSR_WS_MESSAGE_SIZE;
    PortAttributes.MaxPoolUsage = LSM_WS_PORT_POOL_USAGE;

    Status = NtAlpcCreatePort(&LsmWsPort, &ObjectAttributes, &PortAttributes);
    if (Descriptor)
        LocalFree(Descriptor);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("LSM: creating %S failed, 0x%08lx\n", WINSTATION_API_PORT_NAME, Status);
        NtClose(LsmSmApiPort);
        LsmSmApiPort = NULL;
        return Status;
    }

    LsmWsThread = CreateThread(NULL, 0, LsmCsrReceiveThread, NULL, 0, NULL);
    if (!LsmWsThread)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        NtClose(LsmWsPort);
        NtClose(LsmSmApiPort);
        LsmWsPort = NULL;
        LsmSmApiPort = NULL;
        return Status;
    }

    DPRINT1("LSM: listening on %S\n", WINSTATION_API_PORT_NAME);
    return STATUS_SUCCESS;
}

VOID
LsmCsrShutdown(VOID)
{
    PLSM_CSR_PIPE Pipe;
    PLIST_ENTRY Entry;

    LsmCsrStopping = TRUE;

    if (LsmWsPort)
    {
        NtClose(LsmWsPort);
        LsmWsPort = NULL;
    }

    if (LsmWsThread)
    {
        WaitForSingleObject(LsmWsThread, 2000);
        CloseHandle(LsmWsThread);
        LsmWsThread = NULL;
    }

    EnterCriticalSection(&LsmCsrLock);
    while (!IsListEmpty(&LsmPipeList))
    {
        Entry = RemoveHeadList(&LsmPipeList);
        Pipe = CONTAINING_RECORD(Entry, LSM_CSR_PIPE, Entry);
        LsmFlushCommands(Pipe);
        if (Pipe->CommunicationPort)
            NtClose(Pipe->CommunicationPort);
        HeapFree(GetProcessHeap(), 0, Pipe);
    }
    LeaveCriticalSection(&LsmCsrLock);

    if (LsmSmApiPort)
    {
        NtClose(LsmSmApiPort);
        LsmSmApiPort = NULL;
    }
}

/**
 * @brief
 * Has smss start the subsystem and initial command of a session. For a new
 * session SessionId is LSM_NEW_SESSION_ID on input and the id smss picked
 * on output. A pipe for the session is ready before csrss can connect.
 */
NTSTATUS
LsmCsrStartSession(
    _Inout_ PULONG SessionId,
    _In_opt_ PUNICODE_STRING InitialCommand,
    _Out_ PULONG CsrssPid,
    _Out_ PULONG InitialPid)
{
    HANDLE WindowsSubSysProcessId = NULL, InitialCommandProcessId = NULL;
    ULONG Requested = *SessionId;
    NTSTATUS Status;

    *CsrssPid = 0;
    *InitialPid = 0;

    InterlockedIncrement(&LsmStartsInFlight);

    Status = SmStartCsr(LsmSmApiPort,
                        SessionId,
                        InitialCommand,
                        &WindowsSubSysProcessId,
                        &InitialCommandProcessId);
    if (NT_SUCCESS(Status))
    {
        EnterCriticalSection(&LsmCsrLock);
        if (!LsmFindPipeBySession(*SessionId) && !LsmCreatePipe(*SessionId))
            Status = STATUS_NO_MEMORY;
        LeaveCriticalSection(&LsmCsrLock);

        *CsrssPid = HandleToUlong(WindowsSubSysProcessId);
        *InitialPid = HandleToUlong(InitialCommandProcessId);
    }

    InterlockedDecrement(&LsmStartsInFlight);

    DPRINT1("LSM: SmStartCsr(%ld) returned 0x%08lx, session %ld, csrss %lu, initial %lu\n",
            (LONG)Requested, Status, (LONG)*SessionId, *CsrssPid, *InitialPid);
    return Status;
}

NTSTATUS
LsmCsrStopSession(
    _In_ ULONG SessionId)
{
    NTSTATUS Status;

    Status = SmStopCsr(LsmSmApiPort, SessionId);
    DPRINT1("LSM: SmStopCsr(%lu) returned 0x%08lx\n", SessionId, Status);
    return Status;
}

/* Gets a pipe ready for a session whose subsystem was started without SmStartCsr */
VOID
LsmCsrPreparePipe(
    _In_ ULONG SessionId)
{
    EnterCriticalSection(&LsmCsrLock);
    if (!LsmFindPipeBySession(SessionId))
        LsmCreatePipe(SessionId);
    LeaveCriticalSection(&LsmCsrLock);
}

VOID
LsmCsrDropPipe(
    _In_ ULONG SessionId)
{
    PLSM_CSR_PIPE Pipe;

    EnterCriticalSection(&LsmCsrLock);

    Pipe = LsmFindPipeBySession(SessionId);
    if (Pipe)
    {
        RemoveEntryList(&Pipe->Entry);
        LsmFlushCommands(Pipe);
        if (Pipe->CommunicationPort)
            NtClose(Pipe->CommunicationPort);
        HeapFree(GetProcessHeap(), 0, Pipe);
    }

    LeaveCriticalSection(&LsmCsrLock);
}

BOOLEAN
LsmCsrIsConnected(
    _In_ ULONG SessionId)
{
    PLSM_CSR_PIPE Pipe;
    BOOLEAN Connected;

    EnterCriticalSection(&LsmCsrLock);
    Pipe = LsmFindPipeBySession(SessionId);
    Connected = (Pipe && Pipe->Connected);
    LeaveCriticalSection(&LsmCsrLock);

    return Connected;
}

/**
 * @brief
 * Queues a command for the subsystem of a session. With a Timeout of zero
 * the command is not waited on, otherwise the status csrss returned for it
 * comes back, or STATUS_TIMEOUT.
 */
NTSTATUS
LsmCsrSendCommand(
    _In_ ULONG SessionId,
    _In_ CSR_WS_API_NUMBER ApiNumber,
    _In_reads_bytes_opt_(PayloadSize) PVOID Payload,
    _In_ ULONG PayloadSize,
    _In_ ULONG Timeout)
{
    PLSM_CSR_COMMAND Command;
    PLSM_CSR_PIPE Pipe;
    BOOLEAN Waitable = (Timeout != 0);
    NTSTATUS Status;

    if (PayloadSize > sizeof(Command->Message.u))
        return STATUS_INVALID_PARAMETER;

    Command = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Command));
    if (!Command)
        return STATUS_NO_MEMORY;

    Command->Waitable = Waitable;
    if (Waitable)
    {
        Command->Done = CreateEventW(NULL, TRUE, FALSE, NULL);
        if (!Command->Done)
        {
            HeapFree(GetProcessHeap(), 0, Command);
            return STATUS_INSUFFICIENT_RESOURCES;
        }
    }

    Command->Message.ApiNumber = ApiNumber;
    Command->Message.WaitForReply = Waitable;
    Command->Message.ReturnedStatus = STATUS_UNSUCCESSFUL;
    if (Payload && PayloadSize)
        RtlCopyMemory(Command->Message.u.Data, Payload, PayloadSize);

    EnterCriticalSection(&LsmCsrLock);

    Pipe = LsmFindPipeBySession(SessionId);
    if (!Pipe || !Pipe->Connected)
    {
        LeaveCriticalSection(&LsmCsrLock);
        if (Command->Done)
            CloseHandle(Command->Done);
        HeapFree(GetProcessHeap(), 0, Command);
        return STATUS_PORT_DISCONNECTED;
    }

    Command->Message.MessageId = ++Pipe->LastMessageId;
    InsertTailList(&Pipe->Commands, &Command->Entry);
    Command->Linked = TRUE;

    if (Pipe->RequestPending)
    {
        Pipe->RequestPending = FALSE;
        LsmDeliverCommand(Command, &Pipe->PendingRequest);
    }

    /* A command nobody waits on belongs to the pipe from here on */
    if (!Waitable)
    {
        LeaveCriticalSection(&LsmCsrLock);
        return STATUS_SUCCESS;
    }

    LeaveCriticalSection(&LsmCsrLock);

    WaitForSingleObject(Command->Done, Timeout);

    EnterCriticalSection(&LsmCsrLock);
    if (Command->Linked)
    {
        RemoveEntryList(&Command->Entry);
        Command->Linked = FALSE;
        Status = STATUS_TIMEOUT;
    }
    else
    {
        Status = Command->Message.ReturnedStatus;
    }
    LeaveCriticalSection(&LsmCsrLock);

    CloseHandle(Command->Done);
    HeapFree(GetProcessHeap(), 0, Command);
    return Status;
}
