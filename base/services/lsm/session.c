/*
 * PROJECT:     ReactOS Local Session Manager
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Session table, session creation and teardown
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "lsm.h"

#include <stdio.h>

#define NDEBUG
#include <debug.h>

/* Handed to the thread pool when a watched process of a session exits */
typedef struct _LSM_EXIT_WORK
{
    ULONG SessionId;
    ULONG Serial;
    BOOLEAN Csrss;
} LSM_EXIT_WORK, *PLSM_EXIT_WORK;

/* GLOBALS ******************************************************************/

static CRITICAL_SECTION LsmSessionLock;
static CRITICAL_SECTION LsmEventLock;
static LIST_ENTRY LsmSessionList;
static ULONG LsmLastSerial;

/* Every session gets a serial, so a late exit callback cannot hit a reused id */
#define LSM_SESSION_SERIAL(Session) ((Session)->Serial)

/* FUNCTIONS ****************************************************************/

static
VOID
LsmQueryTime(
    _Out_ PLARGE_INTEGER Time)
{
    NtQuerySystemTime(Time);
}

PSYSTEM_PROCESS_INFORMATION
LsmQueryProcesses(VOID)
{
    PVOID Buffer = NULL;
    ULONG Size = 0x10000;
    NTSTATUS Status;

    for (;;)
    {
        Buffer = HeapAlloc(GetProcessHeap(), 0, Size);
        if (!Buffer)
            return NULL;

        Status = NtQuerySystemInformation(SystemProcessInformation, Buffer, Size, NULL);
        if (NT_SUCCESS(Status))
            return Buffer;

        HeapFree(GetProcessHeap(), 0, Buffer);
        if (Status != STATUS_INFO_LENGTH_MISMATCH || Size >= 0x4000000)
        {
            DPRINT1("LSM: the process list could not be read, 0x%08lx\n", Status);
            return NULL;
        }
        Size *= 2;
    }
}

static
PSYSTEM_PROCESS_INFORMATION
LsmNextProcess(
    _In_ PSYSTEM_PROCESS_INFORMATION Process)
{
    if (!Process->NextEntryOffset)
        return NULL;

    return (PSYSTEM_PROCESS_INFORMATION)((PUCHAR)Process + Process->NextEntryOffset);
}

static
BOOLEAN
LsmImageIs(
    _In_ PSYSTEM_PROCESS_INFORMATION Process,
    _In_ PCWSTR Name)
{
    SIZE_T Length = wcslen(Name) * sizeof(WCHAR);

    if (!Process->ImageName.Buffer || Process->ImageName.Length != Length)
        return FALSE;

    return _wcsnicmp(Process->ImageName.Buffer, Name, Length / sizeof(WCHAR)) == 0;
}

static
ULONG
LsmFindProcessInSession(
    _In_ PSYSTEM_PROCESS_INFORMATION Processes,
    _In_ ULONG SessionId,
    _In_ PCWSTR Name)
{
    PSYSTEM_PROCESS_INFORMATION Process;

    for (Process = Processes; Process; Process = LsmNextProcess(Process))
    {
        if (Process->SessionId == SessionId && LsmImageIs(Process, Name))
            return HandleToUlong(Process->UniqueProcessId);
    }

    return 0;
}

/**
 * @brief
 * Looks for a process of a session that runs under a user account, which
 * tells whether somebody is logged on to it.
 */
/**
 * @brief
 * Adds a session event to the list kept in the WNF state name of all
 * sessions, like CTSSession::PublishWNFNotification. A full list drops its
 * oldest event, the sequence keeps counting.
 */
static
VOID
LsmPublishSessionEvent(
    _In_ ULONG SessionId,
    _In_ ULONG Event)
{
    PLSM_SESSION_EVENT_LIST List;
    PLSM_SESSION_EVENT_ENTRY Entry;
    WNF_CHANGE_STAMP Stamp = 0;
    WNF_STATE_NAME Name;
    ULONG Size = sizeof(*List), Sequence;
    BOOLEAN Known;
    NTSTATUS Status;

    List = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*List));
    if (!List)
        return;

    Name.Data[0] = LSM_WNF_SESSIONS_STATE_LOW;
    Name.Data[1] = LSM_WNF_SESSIONS_STATE_HIGH;

    EnterCriticalSection(&LsmEventLock);

    Status = NtQueryWnfStateData(&Name, NULL, NULL, &Stamp, List, &Size);
    if (!NT_SUCCESS(Status) && Status != STATUS_BUFFER_TOO_SMALL)
    {
        DPRINT1("LSM: the session event list cannot be read, 0x%08lx\n", Status);
        goto Exit;
    }

    /* Data of another size is not a list, it starts over */
    if (Stamp && Size != sizeof(*List))
        RtlZeroMemory(List, sizeof(*List));
    Known = Stamp && Size == sizeof(*List);

    if (List->Count >= LSM_SESSION_EVENT_MAX)
    {
        Sequence = List->Entries[LSM_SESSION_EVENT_MAX - 1].Sequence + 1;
        RtlMoveMemory(&List->Entries[0],
                      &List->Entries[1],
                      (LSM_SESSION_EVENT_MAX - 1) * sizeof(List->Entries[0]));
        List->Count = LSM_SESSION_EVENT_MAX;
        Entry = &List->Entries[LSM_SESSION_EVENT_MAX - 1];
    }
    else if (Known)
    {
        Sequence = List->Count ? List->Entries[List->Count - 1].Sequence + 1 : 1;
        Entry = &List->Entries[List->Count++];
    }
    else
    {
        RtlZeroMemory(List, sizeof(*List));
        Sequence = 1;
        List->Count = 1;
        Entry = &List->Entries[0];
    }

    Entry->SessionId = SessionId;
    Entry->Event = Event;
    Entry->Sequence = Sequence;

    Status = RtlPublishWnfStateData(Name, NULL, List, sizeof(*List), NULL);
    if (!NT_SUCCESS(Status))
        DPRINT1("LSM: event %lu of session %lu was not published, 0x%08lx\n", Event, SessionId, Status);

Exit:
    LeaveCriticalSection(&LsmEventLock);
    HeapFree(GetProcessHeap(), 0, List);
}

static
BOOLEAN
LsmFindUserProcess(
    _In_ PSYSTEM_PROCESS_INFORMATION Processes,
    _In_ ULONG SessionId,
    _Out_ PULONG ProcessId,
    _Out_opt_ PLARGE_INTEGER CreateTime)
{
    static SID_IDENTIFIER_AUTHORITY NtAuthority = {SECURITY_NT_AUTHORITY};
    BYTE Buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    PTOKEN_USER User = (PTOKEN_USER)Buffer;
    PSYSTEM_PROCESS_INFORMATION Process;
    PSID_IDENTIFIER_AUTHORITY Authority;
    HANDLE Handle, Token;
    DWORD Length;
    BOOL Found;

    for (Process = Processes; Process; Process = LsmNextProcess(Process))
    {
        if (Process->SessionId != SessionId || !Process->UniqueProcessId)
            continue;

        Handle = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, HandleToUlong(Process->UniqueProcessId));
        if (!Handle)
            continue;

        Found = FALSE;
        if (OpenProcessToken(Handle, TOKEN_QUERY, &Token))
        {
            if (GetTokenInformation(Token, TokenUser, User, sizeof(Buffer), &Length) &&
                *GetSidSubAuthorityCount(User->User.Sid) >= 1)
            {
                Authority = GetSidIdentifierAuthority(User->User.Sid);
                Found = !memcmp(Authority, &NtAuthority, sizeof(NtAuthority)) &&
                        *GetSidSubAuthority(User->User.Sid, 0) == SECURITY_NT_NON_UNIQUE;
            }
            CloseHandle(Token);
        }
        CloseHandle(Handle);

        if (Found)
        {
            *ProcessId = HandleToUlong(Process->UniqueProcessId);
            if (CreateTime)
                *CreateTime = Process->CreateTime;
            return TRUE;
        }
    }

    return FALSE;
}

static
VOID
LsmReadProcessUser(
    _In_ ULONG ProcessId,
    _Out_writes_(UserLength) PWSTR UserName,
    _In_ DWORD UserLength,
    _Out_writes_(DomainLength) PWSTR Domain,
    _In_ DWORD DomainLength)
{
    BYTE Buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    PTOKEN_USER User = (PTOKEN_USER)Buffer;
    WCHAR Name[256], Dom[256];
    DWORD NameLength = ARRAYSIZE(Name), DomLength = ARRAYSIZE(Dom), Length;
    SID_NAME_USE Use;
    HANDLE Handle, Token;

    UserName[0] = UNICODE_NULL;
    Domain[0] = UNICODE_NULL;

    Handle = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, ProcessId);
    if (!Handle)
        return;

    if (OpenProcessToken(Handle, TOKEN_QUERY, &Token))
    {
        if (GetTokenInformation(Token, TokenUser, User, sizeof(Buffer), &Length) &&
            LookupAccountSidW(NULL, User->User.Sid, Name, &NameLength, Dom, &DomLength, &Use))
        {
            lstrcpynW(UserName, Name, UserLength);
            lstrcpynW(Domain, Dom, DomainLength);
        }
        CloseHandle(Token);
    }
    CloseHandle(Handle);
}

/* Terminates every process of a session but KeepProcessId. Returns how many were still there. */
static
ULONG
LsmTerminateSessionProcesses(
    _In_ ULONG SessionId,
    _In_ ULONG KeepProcessId)
{
    PSYSTEM_PROCESS_INFORMATION Processes, Process;
    ULONG ProcessId, Count = 0;
    HANDLE Handle;

    Processes = LsmQueryProcesses();
    if (!Processes)
        return 0;

    for (Process = Processes; Process; Process = LsmNextProcess(Process))
    {
        ProcessId = HandleToUlong(Process->UniqueProcessId);
        if (Process->SessionId != SessionId || !ProcessId ||
            ProcessId == KeepProcessId || ProcessId == GetCurrentProcessId())
        {
            continue;
        }

        Count++;
        Handle = OpenProcess(PROCESS_TERMINATE, FALSE, ProcessId);
        if (!Handle)
        {
            DPRINT1("LSM: process %lu of session %lu cannot be opened, %lu\n", ProcessId, SessionId, GetLastError());
            continue;
        }

        DPRINT1("LSM: terminating %wZ (%lu) of session %lu\n", &Process->ImageName, ProcessId, SessionId);
        TerminateProcess(Handle, 0);
        CloseHandle(Handle);
    }

    HeapFree(GetProcessHeap(), 0, Processes);
    return Count;
}

static
ULONG
LsmCountSessionProcesses(
    _In_ ULONG SessionId)
{
    PSYSTEM_PROCESS_INFORMATION Processes, Process;
    ULONG Count = 0;

    Processes = LsmQueryProcesses();
    if (!Processes)
        return 0;

    for (Process = Processes; Process; Process = LsmNextProcess(Process))
    {
        if (Process->SessionId == SessionId && Process->UniqueProcessId)
            Count++;
    }

    HeapFree(GetProcessHeap(), 0, Processes);
    return Count;
}

LONG
LsmPublicState(
    _In_ LSM_SESSION_STATE State)
{
    switch (State)
    {
        case LsmStateInit:
        case LsmStateCreated:
            return WTSInit;

        case LsmStateConnected:
        case LsmStateLoggedOff:
            return WTSConnected;

        case LsmStateDisconnected:
        case LsmStateDisconnectedLoggedOn:
        case LsmStateDisconnectedLocked:
            return WTSDisconnected;

        case LsmStateLoggedOn:
        case LsmStateLocked:
            return WTSActive;

        case LsmStateShadow:
            return WTSShadow;

        case LsmStateCsrConnected:
        case LsmStateCsrInitialized:
            return WTSConnectQuery;

        default:
            return WTSDown;
    }
}

static
PLSM_SESSION
LsmAllocateSession(
    _In_ ULONG SessionId,
    _In_ LSM_SESSION_KIND Kind)
{
    PLSM_SESSION Session;

    Session = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Session));
    if (!Session)
        return NULL;

    Session->GoneEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!Session->GoneEvent)
    {
        HeapFree(GetProcessHeap(), 0, Session);
        return NULL;
    }

    /* The list holds the first reference */
    Session->RefCount = 1;
    Session->SessionId = SessionId;
    Session->Kind = Kind;
    Session->State = LsmStateCreated;
    LsmQueryTime(&Session->CreateTime);
    UuidCreate(&Session->ActivityId);

    switch (Kind)
    {
        case LsmKindServices:
            wcscpy(Session->Name, L"Services");
            break;

        case LsmKindConsole:
            wcscpy(Session->Name, L"Console");
            break;

        default:
            break;
    }

    return Session;
}

static
VOID
LsmInsertSession(
    _In_ PLSM_SESSION Session)
{
    PLIST_ENTRY Entry;
    PLSM_SESSION Other;

    EnterCriticalSection(&LsmSessionLock);

    Session->Serial = ++LsmLastSerial;

    /* Kept in id order, which is the order enumeration returns */
    for (Entry = LsmSessionList.Flink; Entry != &LsmSessionList; Entry = Entry->Flink)
    {
        Other = CONTAINING_RECORD(Entry, LSM_SESSION, Entry);
        if (Other->SessionId > Session->SessionId)
            break;
    }
    InsertTailList(Entry, &Session->Entry);

    LeaveCriticalSection(&LsmSessionLock);
}

PLSM_SESSION
LsmFindSession(
    _In_ ULONG SessionId)
{
    PLIST_ENTRY Entry;
    PLSM_SESSION Session;

    EnterCriticalSection(&LsmSessionLock);

    for (Entry = LsmSessionList.Flink; Entry != &LsmSessionList; Entry = Entry->Flink)
    {
        Session = CONTAINING_RECORD(Entry, LSM_SESSION, Entry);
        if (Session->SessionId == SessionId && !Session->Removed)
        {
            InterlockedIncrement(&Session->RefCount);
            LeaveCriticalSection(&LsmSessionLock);
            return Session;
        }
    }

    LeaveCriticalSection(&LsmSessionLock);
    return NULL;
}

VOID
LsmDereferenceSession(
    _In_ PLSM_SESSION Session)
{
    if (InterlockedDecrement(&Session->RefCount))
        return;

    if (Session->Terminal)
        IRcmTerminal_Release(Session->Terminal);
    if (Session->CsrssProcess)
        CloseHandle(Session->CsrssProcess);
    if (Session->InitialProcess)
        CloseHandle(Session->InitialProcess);
    CloseHandle(Session->GoneEvent);
    HeapFree(GetProcessHeap(), 0, Session);
}

ULONG
LsmSnapshotSessions(
    _Out_ PLSM_SESSION **Sessions)
{
    PLIST_ENTRY Entry;
    PLSM_SESSION Session;
    PLSM_SESSION *Array;
    ULONG Count = 0, Index = 0;

    *Sessions = NULL;

    EnterCriticalSection(&LsmSessionLock);

    for (Entry = LsmSessionList.Flink; Entry != &LsmSessionList; Entry = Entry->Flink)
        Count++;

    Array = HeapAlloc(GetProcessHeap(), 0, max(Count, 1) * sizeof(*Array));
    if (!Array)
    {
        LeaveCriticalSection(&LsmSessionLock);
        return 0;
    }

    for (Entry = LsmSessionList.Flink; Entry != &LsmSessionList; Entry = Entry->Flink)
    {
        Session = CONTAINING_RECORD(Entry, LSM_SESSION, Entry);
        if (Session->Removed)
            continue;
        InterlockedIncrement(&Session->RefCount);
        Array[Index++] = Session;
    }

    LeaveCriticalSection(&LsmSessionLock);

    *Sessions = Array;
    return Index;
}

VOID
LsmFreeSnapshot(
    _In_ PLSM_SESSION *Sessions,
    _In_ ULONG Count)
{
    ULONG Index;

    if (!Sessions)
        return;

    for (Index = 0; Index < Count; Index++)
        LsmDereferenceSession(Sessions[Index]);

    HeapFree(GetProcessHeap(), 0, Sessions);
}

/**
 * @brief
 * Brings the logged on part of a session's state up to date. The user of
 * a session is learned from its user processes.
 */
VOID
LsmRefreshSession(
    _In_ PLSM_SESSION Session)
{
    PSYSTEM_PROCESS_INFORMATION Processes;
    LARGE_INTEGER LogonTime = {0};
    ULONG ProcessId = 0, Event = 0;
    BOOLEAN LoggedOn;

    if (Session->Kind == LsmKindServices || Session->Terminating)
        return;

    Processes = LsmQueryProcesses();
    if (!Processes)
        return;

    LoggedOn = LsmFindUserProcess(Processes, Session->SessionId, &ProcessId, &LogonTime);
    HeapFree(GetProcessHeap(), 0, Processes);

    if (LoggedOn && !Session->UserName[0])
    {
        LsmReadProcessUser(ProcessId,
                           Session->UserName,
                           ARRAYSIZE(Session->UserName),
                           Session->Domain,
                           ARRAYSIZE(Session->Domain));
        Session->LogonTime = LogonTime;
    }
    else if (!LoggedOn)
    {
        Session->UserName[0] = UNICODE_NULL;
        Session->Domain[0] = UNICODE_NULL;
        Session->LogonTime.QuadPart = 0;
    }

    EnterCriticalSection(&LsmSessionLock);
    switch (Session->State)
    {
        case LsmStateConnected:
            if (LoggedOn)
            {
                Session->State = LsmStateLoggedOn;
                Event = WTS_SESSION_LOGON;
            }
            break;

        case LsmStateLoggedOn:
            if (!LoggedOn)
            {
                Session->State = LsmStateConnected;
                Event = WTS_SESSION_LOGOFF;
            }
            break;

        case LsmStateDisconnected:
            if (LoggedOn)
            {
                Session->State = LsmStateDisconnectedLoggedOn;
                Event = WTS_SESSION_LOGON;
            }
            break;

        case LsmStateDisconnectedLoggedOn:
            if (!LoggedOn)
            {
                Session->State = LsmStateDisconnected;
                Event = WTS_SESSION_LOGOFF;
            }
            break;

        default:
            break;
    }
    LeaveCriticalSection(&LsmSessionLock);

    if (Event)
        LsmPublishSessionEvent(Session->SessionId, Event);
}

static
DWORD
WINAPI
LsmTeardownWorker(
    _In_ PVOID Context);

static
VOID
LsmQueueTeardown(
    _In_ PLSM_SESSION Session)
{
    PLSM_EXIT_WORK Work;

    Work = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Work));
    if (!Work)
        return;

    Work->SessionId = Session->SessionId;
    Work->Serial = LSM_SESSION_SERIAL(Session);

    if (!QueueUserWorkItem(LsmTeardownWorker, Work, WT_EXECUTELONGFUNCTION))
    {
        DPRINT1("LSM: queueing the teardown of session %lu failed, %lu\n", Session->SessionId, GetLastError());
        HeapFree(GetProcessHeap(), 0, Work);
    }
}

static
VOID
CALLBACK
LsmProcessExitCallback(
    _In_ PVOID Context,
    _In_ BOOLEAN TimedOut)
{
    PLSM_EXIT_WORK Work = Context;
    PLSM_SESSION Session;

    UNREFERENCED_PARAMETER(TimedOut);

    Session = LsmFindSession(Work->SessionId);
    if (!Session)
        return;

    if (LSM_SESSION_SERIAL(Session) == Work->Serial && !Session->Terminating)
    {
        DPRINT1("LSM: %s of session %lu exited\n", Work->Csrss ? "csrss" : "the initial process", Work->SessionId);

        /* The sessions smss started at boot are never torn down here */
        if (Session->Kind == LsmKindCreated)
            LsmQueueTeardown(Session);
    }

    LsmDereferenceSession(Session);
}

static
VOID
LsmWatchProcess(
    _In_ PLSM_SESSION Session,
    _In_ HANDLE Process,
    _In_ BOOLEAN Csrss,
    _Out_ PHANDLE Wait,
    _Out_ PVOID *WaitContext)
{
    PLSM_EXIT_WORK Work;

    *Wait = NULL;
    *WaitContext = NULL;
    if (!Process)
        return;

    /* Freed once the wait is unregistered */
    Work = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Work));
    if (!Work)
        return;

    Work->SessionId = Session->SessionId;
    Work->Serial = LSM_SESSION_SERIAL(Session);
    Work->Csrss = Csrss;

    if (!RegisterWaitForSingleObject(Wait, Process, LsmProcessExitCallback, Work, INFINITE, WT_EXECUTEONLYONCE))
    {
        DPRINT1("LSM: watching session %lu failed, %lu\n", Session->SessionId, GetLastError());
        HeapFree(GetProcessHeap(), 0, Work);
        *Wait = NULL;
        return;
    }

    *WaitContext = Work;
}

static
VOID
LsmUnwatchSession(
    _In_ PLSM_SESSION Session)
{
    /* Blocks until a callback that already started is done with its context */
    if (Session->CsrssWait)
    {
        UnregisterWaitEx(Session->CsrssWait, INVALID_HANDLE_VALUE);
        Session->CsrssWait = NULL;
    }

    if (Session->InitialWait)
    {
        UnregisterWaitEx(Session->InitialWait, INVALID_HANDLE_VALUE);
        Session->InitialWait = NULL;
    }

    if (Session->CsrssWaitContext)
    {
        HeapFree(GetProcessHeap(), 0, Session->CsrssWaitContext);
        Session->CsrssWaitContext = NULL;
    }

    if (Session->InitialWaitContext)
    {
        HeapFree(GetProcessHeap(), 0, Session->InitialWaitContext);
        Session->InitialWaitContext = NULL;
    }
}

static
VOID
LsmOpenSessionProcesses(
    _In_ PLSM_SESSION Session)
{
    if (Session->CsrssPid)
        Session->CsrssProcess = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_INFORMATION, FALSE, Session->CsrssPid);

    if (Session->InitialPid)
        Session->InitialProcess = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_INFORMATION, FALSE, Session->InitialPid);
}

static
VOID
LsmWaitForCsrDisconnect(
    _In_ ULONG SessionId,
    _In_ ULONG Timeout)
{
    ULONG Waited = 0;

    while (LsmCsrIsConnected(SessionId) && Waited < Timeout)
    {
        Sleep(100);
        Waited += 100;
    }
}

/**
 * @brief
 * Ends a session this service created: every process but csrss goes first,
 * then csrss is told to terminate, and once its pipe is gone smss stops the
 * subsystem. The entry leaves the table at the end.
 */
static
VOID
LsmTeardown(
    _In_ PLSM_SESSION Session)
{
    ULONG SessionId = Session->SessionId;
    ULONG Pass, Left, Unused = 0;
    IRcmTerminal *Terminal;
    BOOLEAN Remote, Uninitialize;
    HANDLE Csrss;
    NTSTATUS Status;

    EnterCriticalSection(&LsmSessionLock);
    if (Session->Terminating)
    {
        LeaveCriticalSection(&LsmSessionLock);
        WaitForSingleObject(Session->GoneEvent, 2 * (LSM_CSR_TERMINATE_TIMEOUT + LSM_PROCESS_EXIT_TIMEOUT));
        return;
    }
    Session->Terminating = TRUE;
    Session->State = LsmStateTerminated;
    Remote = Session->Remote;
    Terminal = Session->Terminal;
    Session->Terminal = NULL;
    Session->TerminalAttached = FALSE;
    LeaveCriticalSection(&LsmSessionLock);

    DPRINT1("LSM: tearing down session %lu\n", SessionId);

    if (Session->Kind != LsmKindServices)
        LsmPublishSessionEvent(SessionId, WTS_SESSION_TERMINATE);
    LsmUnwatchSession(Session);

    /* The connection of a remote session goes with it */
    if (Remote)
    {
        Uninitialize = SUCCEEDED(CoInitializeEx(NULL, COINIT_MULTITHREADED));
        LsmNotifySessionTerminated(SessionId);
        if (Terminal)
            IRcmTerminal_Release(Terminal);
        if (Uninitialize)
            CoUninitialize();
    }

    for (Pass = 0; Pass < LSM_KILL_RETRY_COUNT; Pass++)
    {
        if (!LsmTerminateSessionProcesses(SessionId, Session->CsrssPid))
            break;
        Sleep(LSM_KILL_RETRY_DELAY);
    }

    if (LsmCsrIsConnected(SessionId))
    {
        Status = LsmCsrSendCommand(SessionId, CsrWsTerminate, &Unused, sizeof(Unused), LSM_CSR_TERMINATE_TIMEOUT);
        DPRINT1("LSM: csrss of session %lu answered terminate with 0x%08lx\n", SessionId, Status);
        LsmWaitForCsrDisconnect(SessionId, LSM_CSR_TERMINATE_TIMEOUT);
    }
    else
    {
        DPRINT1("LSM: csrss of session %lu never connected, stopping it directly\n", SessionId);
    }

    LsmCsrStopSession(SessionId);

    Csrss = Session->CsrssProcess;
    if (Csrss && WaitForSingleObject(Csrss, LSM_PROCESS_EXIT_TIMEOUT) == WAIT_TIMEOUT)
    {
        DPRINT1("LSM: csrss %lu of session %lu still runs after SmStopCsr, terminating it\n",
                Session->CsrssPid, SessionId);
        LsmTerminateSessionProcesses(SessionId, 0);
        WaitForSingleObject(Csrss, 5000);
    }

    Left = LsmCountSessionProcesses(SessionId);
    if (Left)
    {
        DPRINT1("LSM: %lu processes are left in session %lu\n", Left, SessionId);
        LsmTerminateSessionProcesses(SessionId, 0);
    }

    LsmCsrDropPipe(SessionId);

    EnterCriticalSection(&LsmSessionLock);
    Session->Removed = TRUE;
    RemoveEntryList(&Session->Entry);
    LeaveCriticalSection(&LsmSessionLock);

    SetEvent(Session->GoneEvent);
    DPRINT1("LSM: session %lu is gone\n", SessionId);

    /* Drop the reference of the list */
    LsmDereferenceSession(Session);
}

static
DWORD
WINAPI
LsmTeardownWorker(
    _In_ PVOID Context)
{
    PLSM_EXIT_WORK Work = Context;
    PLSM_SESSION Session;

    Session = LsmFindSession(Work->SessionId);
    if (Session)
    {
        if (LSM_SESSION_SERIAL(Session) == Work->Serial)
            LsmTeardown(Session);
        LsmDereferenceSession(Session);
    }

    HeapFree(GetProcessHeap(), 0, Work);
    return 0;
}

/**
 * @brief
 * Takes over a session smss started at boot. smss hands back the process
 * ids it started for it; when it cannot, they are looked up by name.
 */
static
VOID
LsmAdoptSession(
    _In_ ULONG SessionId,
    _In_ LSM_SESSION_KIND Kind)
{
    PSYSTEM_PROCESS_INFORMATION Processes;
    ULONG Asked = SessionId, CsrssPid = 0, InitialPid = 0;
    PLSM_SESSION Session;
    NTSTATUS Status;

    Status = LsmCsrStartSession(&Asked, NULL, &CsrssPid, &InitialPid);
    if (NT_SUCCESS(Status) && Asked != SessionId)
    {
        DPRINT1("LSM: SmStartCsr for initial session %lu made session %lu, stopping it\n", SessionId, Asked);
        LsmCsrStopSession(Asked);
        LsmCsrDropPipe(Asked);
        Status = STATUS_UNSUCCESSFUL;
    }

    if (!NT_SUCCESS(Status))
    {
        Processes = LsmQueryProcesses();
        if (Processes)
        {
            CsrssPid = LsmFindProcessInSession(Processes, SessionId, L"csrss.exe");
            InitialPid = LsmFindProcessInSession(Processes, SessionId, L"wininit.exe");
            if (!InitialPid)
                InitialPid = LsmFindProcessInSession(Processes, SessionId, L"winlogon.exe");
            HeapFree(GetProcessHeap(), 0, Processes);
        }
        LsmCsrPreparePipe(SessionId);
        DPRINT1("LSM: adopted session %lu by name, csrss %lu, initial %lu\n", SessionId, CsrssPid, InitialPid);
    }

    Session = LsmAllocateSession(SessionId, Kind);
    if (!Session)
        return;

    Session->CsrssPid = CsrssPid;
    Session->InitialPid = InitialPid;
    LsmOpenSessionProcesses(Session);

    if (Kind == LsmKindServices)
    {
        Session->State = LsmStateDisconnected;
    }
    else
    {
        Session->State = LsmStateConnected;
        Session->ConnectTime = Session->CreateTime;
    }

    LsmInsertSession(Session);
    LsmWatchProcess(Session, Session->CsrssProcess, TRUE, &Session->CsrssWait, &Session->CsrssWaitContext);
    LsmWatchProcess(Session, Session->InitialProcess, FALSE, &Session->InitialWait, &Session->InitialWaitContext);
    if (Kind != LsmKindServices)
        LsmPublishSessionEvent(SessionId, (Kind == LsmKindConsole) ? WTS_CONSOLE_CONNECT : WTS_REMOTE_CONNECT);

    LsmRefreshSession(Session);

    DPRINT1("LSM: session %lu \"%S\" adopted, csrss %lu, initial %lu\n",
            SessionId, Session->Name, CsrssPid, InitialPid);
}

/* Same test as the console session check of the Windows session manager */
static
BOOLEAN
LsmConsoleSessionFromSmss(VOID)
{
    DWORD Value = 0, Size = sizeof(Value), Type;
    HKEY Key;
    LONG Error;

    Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                          L"SYSTEM\\CurrentControlSet\\Control\\Session Manager",
                          0,
                          KEY_QUERY_VALUE,
                          &Key);
    if (Error != ERROR_SUCCESS)
        return TRUE;

    Error = RegQueryValueExW(Key, L"NumberOfInitialSessions", NULL, &Type, (PBYTE)&Value, &Size);
    RegCloseKey(Key);

    if (Error != ERROR_SUCCESS || Type != REG_DWORD)
        return TRUE;

    return Value == 2;
}

NTSTATUS
LsmSessionInitialize(VOID)
{
    PSYSTEM_PROCESS_INFORMATION Processes;
    BOOLEAN SessionOne = FALSE;

    InitializeCriticalSection(&LsmSessionLock);
    InitializeCriticalSection(&LsmEventLock);
    InitializeListHead(&LsmSessionList);

    /* Session 1 is the console only when smss started it at boot */
    if (LsmConsoleSessionFromSmss())
    {
        Processes = LsmQueryProcesses();
        if (Processes)
        {
            SessionOne = LsmFindProcessInSession(Processes, 1, L"csrss.exe") != 0;
            HeapFree(GetProcessHeap(), 0, Processes);
        }
    }

    if (SessionOne)
    {
        LsmAdoptSession(0, LsmKindServices);
        LsmAdoptSession(1, LsmKindConsole);
    }
    else
    {
        LsmAdoptSession(0, LsmKindConsole);
    }

    return STATUS_SUCCESS;
}

VOID
LsmSessionShutdown(VOID)
{
    PLSM_SESSION Session;
    PLIST_ENTRY Entry;

    /* The system goes down with its sessions, only the table goes away */
    EnterCriticalSection(&LsmSessionLock);
    while (!IsListEmpty(&LsmSessionList))
    {
        Entry = RemoveHeadList(&LsmSessionList);
        Session = CONTAINING_RECORD(Entry, LSM_SESSION, Entry);
        Session->Removed = TRUE;
        LeaveCriticalSection(&LsmSessionLock);

        LsmUnwatchSession(Session);
        SetEvent(Session->GoneEvent);
        LsmDereferenceSession(Session);

        EnterCriticalSection(&LsmSessionLock);
    }
    LeaveCriticalSection(&LsmSessionLock);
}

static
BOOLEAN
LsmBuildInitialCommand(
    _In_opt_ PCWSTR InitialCommand,
    _In_ const GUID *ActivityId,
    _Out_writes_(Length) PWSTR Command,
    _In_ SIZE_T Length)
{
    int Written;

    if (InitialCommand && *InitialCommand)
    {
        if (wcslen(InitialCommand) >= Length)
            return FALSE;
        wcscpy(Command, InitialCommand);
        return TRUE;
    }

    /* winlogon gets the activity of the session it starts for */
    Written = _snwprintf(Command,
                         Length,
                         L"winlogon.exe {%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}",
                         ActivityId->Data1, ActivityId->Data2, ActivityId->Data3,
                         ActivityId->Data4[0], ActivityId->Data4[1], ActivityId->Data4[2],
                         ActivityId->Data4[3], ActivityId->Data4[4], ActivityId->Data4[5],
                         ActivityId->Data4[6], ActivityId->Data4[7]);
    return Written > 0 && (SIZE_T)Written < Length;
}

static
HRESULT
LsmStatusToHresult(
    _In_ NTSTATUS Status)
{
    return HRESULT_FROM_WIN32(RtlNtStatusToDosError(Status));
}

HRESULT
LsmCreateSession(
    _In_opt_ PCWSTR InitialCommand,
    _In_ LSM_CREATE_WAIT_STATE WaitState,
    _In_ ULONG Timeout,
    _Out_ PULONG SessionId,
    _Out_ GUID *ActivityId)
{
    /* smss takes 128 characters of command line */
    WCHAR Command[128];
    UNICODE_STRING CommandString;
    ULONG NewId = LSM_NEW_SESSION_ID, CsrssPid, InitialPid, InitialSession = (ULONG)-1;
    PLSM_SESSION Session;
    ULONG Waited = 0;
    NTSTATUS Status;
    HRESULT Result;
    GUID Activity;

    *SessionId = (ULONG)-1;
    RtlZeroMemory(ActivityId, sizeof(*ActivityId));

    /* No session starts once the system goes down */
    if (LsmShuttingDown)
        return HRESULT_FROM_NT(STATUS_SHUTDOWN_IN_PROGRESS);

    UuidCreate(&Activity);
    if (!LsmBuildInitialCommand(InitialCommand, &Activity, Command, ARRAYSIZE(Command)))
        return E_INVALIDARG;

    RtlInitUnicodeString(&CommandString, Command);

    Status = LsmCsrStartSession(&NewId, &CommandString, &CsrssPid, &InitialPid);
    if (!NT_SUCCESS(Status))
        return LsmStatusToHresult(Status);

    /* The initial command has to run in the session smss made for it */
    if (!ProcessIdToSessionId(InitialPid, &InitialSession) || InitialSession != NewId)
    {
        DPRINT1("LSM: initial process %lu is in session %ld, not %lu\n", InitialPid, (LONG)InitialSession, NewId);
        Result = HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
        goto Fail;
    }

    Session = LsmAllocateSession(NewId, LsmKindCreated);
    if (!Session)
    {
        Result = E_OUTOFMEMORY;
        goto Fail;
    }

    Session->ActivityId = Activity;
    Session->CsrssPid = CsrssPid;
    Session->InitialPid = InitialPid;
    LsmOpenSessionProcesses(Session);
    if (!Session->CsrssProcess || !Session->InitialProcess)
    {
        Result = HRESULT_FROM_WIN32(GetLastError());
        DPRINT1("LSM: the processes of session %lu cannot be opened, 0x%08lx\n", NewId, Result);
        LsmDereferenceSession(Session);
        goto Fail;
    }

    /* No terminal comes with it, so it starts out disconnected */
    Session->State = LsmStateDisconnected;

    LsmInsertSession(Session);
    *ActivityId = Activity;
    LsmWatchProcess(Session, Session->CsrssProcess, TRUE, &Session->CsrssWait, &Session->CsrssWaitContext);
    LsmWatchProcess(Session, Session->InitialProcess, FALSE, &Session->InitialWait, &Session->InitialWaitContext);

    DPRINT1("LSM: created session %lu, csrss %lu, winlogon %lu\n", NewId, CsrssPid, InitialPid);

    if (WaitState != LsmCreateWaitNone && Timeout)
    {
        while (!LsmCsrIsConnected(NewId) && Waited < Timeout)
        {
            Sleep(100);
            Waited += 100;
        }

        if (!LsmCsrIsConnected(NewId))
            DPRINT1("LSM: csrss of session %lu did not connect within %lu ms\n", NewId, Timeout);
    }

    *SessionId = NewId;
    return S_OK;

Fail:
    LsmCsrStopSession(NewId);
    LsmCsrDropPipe(NewId);
    return Result;
}

HRESULT
LsmTerminateSession(
    _In_ ULONG SessionId)
{
    PLSM_SESSION Session;

    Session = LsmFindSession(SessionId);
    if (!Session)
        return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);

    if (Session->Kind != LsmKindCreated)
    {
        DPRINT1("LSM: session %lu was started at boot and stays\n", SessionId);
        LsmDereferenceSession(Session);
        return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
    }

    LsmTeardown(Session);
    LsmDereferenceSession(Session);
    return S_OK;
}

HRESULT
LsmDisconnectSession(
    _In_ ULONG SessionId,
    _In_ ULONG Reason)
{
    PLSM_SESSION Session;
    HRESULT Result;
    LONG State;

    Session = LsmFindSession(SessionId);
    if (!Session)
        return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);

    /* A remote session hands its terminal back to the connection manager */
    if (Session->Remote)
    {
        LsmDereferenceSession(Session);
        return LsmDisconnectTerminal(SessionId, Reason);
    }

    /* The console keeps its terminal */
    LsmRefreshSession(Session);
    State = LsmPublicState(Session->State);
    Result = (State == WTSDisconnected) ? S_OK : HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);

    LsmDereferenceSession(Session);
    return Result;
}

/**
 * @brief
 * Starts a session for a connection the connection manager accepted. It has
 * no terminal yet and waits in the connect query state for one.
 */
HRESULT
LsmCreateTerminalSession(
    _In_ ULONG Timeout,
    _Out_ PULONG SessionId,
    _Out_ GUID *ActivityId)
{
    PLSM_SESSION Session;
    HRESULT Result;
    ULONG NewId;

    *SessionId = (ULONG)-1;

    Result = LsmCreateSession(NULL, LsmCreateWaitConnected, Timeout, &NewId, ActivityId);
    if (FAILED(Result))
        return Result;

    Session = LsmFindSession(NewId);
    if (!Session)
        return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);

    if (!LsmCsrIsConnected(NewId))
    {
        DPRINT1("LSM: csrss of terminal session %lu never connected\n", NewId);
        LsmDereferenceSession(Session);
        LsmTerminateSession(NewId);
        return HRESULT_FROM_WIN32(ERROR_TIMEOUT);
    }

    EnterCriticalSection(&LsmSessionLock);
    Session->Remote = TRUE;
    Session->State = LsmStateCsrConnected;
    LeaveCriticalSection(&LsmSessionLock);

    LsmDereferenceSession(Session);
    *SessionId = NewId;
    return S_OK;
}

static
VOID
LsmCopyName(
    _Out_writes_(Count) PWSTR Target,
    _In_ SIZE_T Count,
    _In_reads_(SourceCount) const WCHAR *Source,
    _In_ SIZE_T SourceCount)
{
    SIZE_T Index;

    for (Index = 0; Index + 1 < Count && Index < SourceCount && Source[Index]; Index++)
        Target[Index] = Source[Index];
    Target[Index] = UNICODE_NULL;
}

/* Fills the block csrss of the session hands to win32k */
static
VOID
LsmBuildDoConnect(
    _In_ PLSM_SESSION Session,
    _In_ PLSM_TERMINAL_CONNECT Connect,
    _Out_ PCSR_WS_DOCONNECT Block)
{
    RtlZeroMemory(Block, sizeof(*Block));

    Block->DynamicReconnect = !!(Connect->Flags & LSM_TERMINAL_DYNAMIC_RECONNECT);
    Block->EnableWindowsKey = !!(Connect->Flags & LSM_TERMINAL_WINDOWS_KEY);
    Block->Mouse = !!(Connect->Flags & LSM_TERMINAL_MOUSE);
    Block->DoubleClickDetect = !!(Connect->Flags & LSM_TERMINAL_DOUBLE_CLICK);
    Block->KeyboardLayoutSync = !!(Connect->Flags & LSM_TERMINAL_KEYBOARD_SYNC);
    Block->MouseRelative = !!(Connect->Flags & LSM_TERMINAL_MOUSE_RELATIVE);

    Block->VideoChannel = (HANDLE)(ULONG_PTR)Connect->VideoChannel;
    Block->MouseChannel = (HANDLE)(ULONG_PTR)Connect->MouseChannel;
    Block->KeyboardChannel = (HANDLE)(ULONG_PTR)Connect->KeyboardChannel;
    Block->BeepChannel = (HANDLE)(ULONG_PTR)Connect->BeepChannel;
    Block->CommandChannel = (HANDLE)(ULONG_PTR)Connect->CommandChannel;
    Block->ThinwireChannel = (HANDLE)(ULONG_PTR)Connect->ThinwireChannel;
    Block->ChannelOwnerProcessId = Connect->OwnerProcessId;

    LsmCopyName(Block->WinStationName, ARRAYSIZE(Block->WinStationName),
                Connect->TerminalName, ARRAYSIZE(Connect->TerminalName));
    LsmCopyName(Block->ProtocolName, ARRAYSIZE(Block->ProtocolName),
                Connect->ProtocolName, ARRAYSIZE(Connect->ProtocolName));
    LsmCopyName(Block->DisplayDriverName, ARRAYSIZE(Block->DisplayDriverName),
                Connect->DisplayDriverName, ARRAYSIZE(Connect->DisplayDriverName));
    LsmCopyName(Block->AudioDriverName, ARRAYSIZE(Block->AudioDriverName),
                Connect->AudioDriverName, ARRAYSIZE(Connect->AudioDriverName));
    LsmCopyName(Block->DisplayDeviceName, ARRAYSIZE(Block->DisplayDeviceName),
                Connect->DisplayDeviceName, ARRAYSIZE(Connect->DisplayDeviceName));

    Block->HRes = Connect->HRes;
    Block->VRes = Connect->VRes;
    Block->ColorDepth = Connect->ColorDepth;
    Block->ProtocolType = Connect->ProtocolType;
    Block->KeyboardType = Connect->KeyboardType;
    Block->KeyboardSubType = Connect->KeyboardSubType;
    Block->KeyboardFunctionKey = Connect->KeyboardFunctionKey;
    Block->ClientProductId = Connect->ClientProductId;
    Block->ClientBuild = Connect->ClientBuild;
    Block->ActivityId = Session->ActivityId;

    /* The terminal names the remote display device csrss creates for the session */
    Block->TerminalLuid = Connect->TerminalLuid;
    Block->CreateDisplayDevice = Connect->CreateDisplayDevice;
    LsmCopyName(Block->DisplayHardwareId, ARRAYSIZE(Block->DisplayHardwareId),
                Connect->DisplayHardwareId, ARRAYSIZE(Connect->DisplayHardwareId));
    LsmCopyName(Block->DisplayInstanceId, ARRAYSIZE(Block->DisplayInstanceId),
                Connect->DisplayInstanceId, ARRAYSIZE(Connect->DisplayInstanceId));
}

static
DWORD
WINAPI
LsmReconnectWorker(
    _In_ PVOID Context)
{
    LsmLoggedOnCompleted(PtrToUlong(Context));
    return 0;
}

/**
 * @brief
 * Attaches a remote terminal to a session, like CTSSession::ConnectToTerminal:
 * the terminal fills in its channels, csrss of the session takes them and
 * hands them to win32k, then the session counts as connected.
 */
HRESULT
LsmConnectTerminal(
    _In_ ULONG SessionId,
    _In_ IRcmTerminal *Terminal)
{
    LSM_TERMINAL_CONNECT Connect;
    CSR_WS_DOCONNECT Block;
    PLSM_SESSION Session;
    BOOLEAN Reconnect;
    NTSTATUS Status;
    HRESULT Result;

    Session = LsmFindSession(SessionId);
    if (!Session)
        return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);

    /* The console has its own terminal and is not handed to a connection */
    EnterCriticalSection(&LsmSessionLock);
    if (Session->Kind != LsmKindCreated || !Session->Remote || Session->Terminating)
        Result = HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
    else if (Session->TerminalAttached)
        Result = HRESULT_FROM_WIN32(ERROR_BUSY);
    else
        Result = S_OK;

    /* Claimed now, so a second terminal cannot slip in while csrss works */
    if (SUCCEEDED(Result))
        Session->TerminalAttached = TRUE;
    LeaveCriticalSection(&LsmSessionLock);

    if (FAILED(Result))
        goto Exit;

    if (!LsmCsrIsConnected(SessionId))
    {
        Result = HRESULT_FROM_WIN32(ERROR_NOT_READY);
        goto Release;
    }

    RtlZeroMemory(&Connect, sizeof(Connect));
    Result = IRcmTerminal_DoConnect(Terminal, (LONG)SessionId, &Connect);
    if (FAILED(Result))
    {
        DPRINT1("LSM: the terminal of session %lu has no channels, 0x%08lx\n", SessionId, Result);
        goto Release;
    }

    LsmBuildDoConnect(Session, &Connect, &Block);

    Status = LsmCsrSendCommand(SessionId, CsrWsDoConnect, &Block, sizeof(Block), LSM_CSR_TERMINATE_TIMEOUT);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("LSM: csrss of session %lu refused the terminal, 0x%08lx\n", SessionId, Status);
        Result = LsmStatusToHresult(Status);
        goto Release;
    }

    IRcmTerminal_AddRef(Terminal);

    EnterCriticalSection(&LsmSessionLock);
    switch (Session->State)
    {
        case LsmStateDisconnectedLoggedOn:
            Session->State = LsmStateLoggedOn;
            break;

        case LsmStateDisconnectedLocked:
            Session->State = LsmStateLocked;
            break;

        default:
            Session->State = LsmStateConnected;
            break;
    }
    Session->Terminal = Terminal;
    LsmCopyName(Session->Name, ARRAYSIZE(Session->Name), Connect.TerminalName, ARRAYSIZE(Connect.TerminalName));
    LsmQueryTime(&Session->ConnectTime);
    LeaveCriticalSection(&LsmSessionLock);

    LsmPublishSessionEvent(SessionId, WTS_REMOTE_CONNECT);
    LsmRefreshSession(Session);

    /* A session that has a user already gets it reported once winlogon is done */
    EnterCriticalSection(&LsmSessionLock);
    Reconnect = Session->UserName[0] != UNICODE_NULL;
    if (Reconnect)
        Session->LogonNotifyPending = TRUE;
    LeaveCriticalSection(&LsmSessionLock);

    /*
     * winlogon has no reconnect handling to report it, so this stands in for
     * it the way it reports when the workstation is not locked on reconnect.
     */
    if (Reconnect && !QueueUserWorkItem(LsmReconnectWorker, UlongToPtr(SessionId), WT_EXECUTEDEFAULT))
        DPRINT1("LSM: the logon of session %lu is not reported, %lu\n", SessionId, GetLastError());

    DPRINT1("LSM: session %lu connected to terminal %S\n", SessionId, Session->Name);
    goto Exit;

Release:
    EnterCriticalSection(&LsmSessionLock);
    Session->TerminalAttached = FALSE;
    LeaveCriticalSection(&LsmSessionLock);

Exit:
    LsmDereferenceSession(Session);
    return Result;
}

/**
 * @brief
 * Takes the remote terminal away from a session, like
 * CTSSession::DisconnectSession: the terminal is told first, then csrss lets
 * go, then the connection manager learns the session is disconnected.
 */
HRESULT
LsmDisconnectTerminal(
    _In_ ULONG SessionId,
    _In_ ULONG Reason)
{
    CSR_WS_DODISCONNECT Block;
    IRcmTerminal *Terminal;
    PLSM_SESSION Session;
    NTSTATUS Status;
    HRESULT Result;
    BOOLEAN Uninitialize;

    Session = LsmFindSession(SessionId);
    if (!Session)
        return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);

    EnterCriticalSection(&LsmSessionLock);
    if (!Session->Remote || !Session->Terminal || Session->Terminating)
    {
        LeaveCriticalSection(&LsmSessionLock);
        LsmDereferenceSession(Session);
        return S_OK;
    }
    Terminal = Session->Terminal;
    Session->Terminal = NULL;
    LeaveCriticalSection(&LsmSessionLock);

    Uninitialize = SUCCEEDED(CoInitializeEx(NULL, COINIT_MULTITHREADED));

    Result = IRcmTerminal_DoDisconnect(Terminal, (LONG)SessionId, Reason);
    if (FAILED(Result))
        DPRINT1("LSM: the terminal of session %lu failed DoDisconnect, 0x%08lx\n", SessionId, Result);

    RtlZeroMemory(&Block, sizeof(Block));
    Block.ActivityId = Session->ActivityId;

    if (LsmCsrIsConnected(SessionId))
    {
        Status = LsmCsrSendCommand(SessionId, CsrWsDoDisconnect, &Block, sizeof(Block), LSM_CSR_TERMINATE_TIMEOUT);
        if (!NT_SUCCESS(Status))
            DPRINT1("LSM: csrss of session %lu failed the disconnect, 0x%08lx\n", SessionId, Status);
    }

    EnterCriticalSection(&LsmSessionLock);
    switch (Session->State)
    {
        case LsmStateLoggedOn:
            Session->State = LsmStateDisconnectedLoggedOn;
            break;

        case LsmStateLocked:
            Session->State = LsmStateDisconnectedLocked;
            break;

        default:
            Session->State = LsmStateDisconnected;
            break;
    }
    Session->TerminalAttached = FALSE;
    Session->LogonNotifyPending = FALSE;
    Session->Name[0] = UNICODE_NULL;
    LsmQueryTime(&Session->DisconnectTime);
    LeaveCriticalSection(&LsmSessionLock);

    LsmPublishSessionEvent(SessionId, WTS_REMOTE_DISCONNECT);
    LsmNotifyTerminalDisconnected(SessionId);
    IRcmTerminal_Release(Terminal);

    if (Uninitialize)
        CoUninitialize();

    LsmRefreshSession(Session);
    DPRINT1("LSM: session %lu disconnected from its terminal\n", SessionId);

    LsmDereferenceSession(Session);
    return S_OK;
}

/* A connection that failed before it got its terminal takes its session along */
HRESULT
LsmAbandonTerminalSession(
    _In_ ULONG SessionId)
{
    PLSM_SESSION Session;
    BOOLEAN Unused;

    Session = LsmFindSession(SessionId);
    if (!Session)
        return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);

    EnterCriticalSection(&LsmSessionLock);
    Unused = Session->Kind == LsmKindCreated && Session->Remote &&
             !Session->TerminalAttached && Session->State == LsmStateCsrConnected;
    LeaveCriticalSection(&LsmSessionLock);

    if (!Unused)
    {
        LsmDereferenceSession(Session);
        return HRESULT_FROM_WIN32(ERROR_ACCESS_DENIED);
    }

    LsmTeardown(Session);
    LsmDereferenceSession(Session);
    return S_OK;
}

/**
 * @brief
 * Session arbitration for a connecting user: a remote session the user is
 * logged on to. One without a terminal is preferred.
 */
HRESULT
LsmFindUserSession(
    _In_ PCWSTR UserName,
    _In_opt_ PCWSTR Domain,
    _Out_ PULONG SessionId)
{
    PLSM_SESSION *Sessions;
    PLSM_SESSION Session;
    ULONG Count, Index, Found = (ULONG)-1;
    BOOLEAN FoundFree = FALSE;

    *SessionId = (ULONG)-1;

    if (!UserName || !*UserName)
        return E_INVALIDARG;

    Count = LsmSnapshotSessions(&Sessions);
    for (Index = 0; Index < Count; Index++)
    {
        Session = Sessions[Index];
        if (Session->Kind != LsmKindCreated || !Session->Remote || Session->Terminating)
            continue;

        LsmRefreshSession(Session);
        if (!Session->UserName[0] || _wcsicmp(Session->UserName, UserName))
            continue;

        if (Domain && *Domain && _wcsicmp(Session->Domain, Domain))
            continue;

        if (!Session->TerminalAttached && !FoundFree)
        {
            Found = Session->SessionId;
            FoundFree = TRUE;
        }
        else if (Found == (ULONG)-1)
        {
            Found = Session->SessionId;
        }
    }
    LsmFreeSnapshot(Sessions, Count);

    if (Found == (ULONG)-1)
        return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);

    *SessionId = Found;
    return S_OK;
}

HRESULT
LsmWaitForPublicState(
    _In_ ULONG SessionId,
    _In_ LONG PublicState,
    _In_ ULONG Timeout)
{
    PLSM_SESSION Session;
    ULONG Waited = 0;
    LONG State;

    for (;;)
    {
        Session = LsmFindSession(SessionId);
        if (!Session)
            return (PublicState == WTSDown) ? S_OK : HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);

        LsmRefreshSession(Session);
        State = LsmPublicState(Session->State);
        LsmDereferenceSession(Session);

        if (State == PublicState)
            return S_OK;

        if (Timeout != INFINITE && Waited >= Timeout)
            return HRESULT_FROM_WIN32(ERROR_TIMEOUT);

        Sleep(100);
        Waited += 100;
    }
}

HRESULT
LsmGetSessionUserToken(
    _In_ ULONG SessionId,
    _Out_ PHANDLE Token)
{
    PSYSTEM_PROCESS_INFORMATION Processes;
    HANDLE Process, ProcessToken;
    ULONG ProcessId;
    HRESULT Result = S_OK;
    BOOLEAN Found;

    *Token = NULL;

    Processes = LsmQueryProcesses();
    if (!Processes)
        return E_OUTOFMEMORY;

    Found = LsmFindUserProcess(Processes, SessionId, &ProcessId, NULL);
    HeapFree(GetProcessHeap(), 0, Processes);
    if (!Found)
        return HRESULT_FROM_WIN32(ERROR_NO_TOKEN);

    Process = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, ProcessId);
    if (!Process)
        return HRESULT_FROM_WIN32(GetLastError());

    if (!OpenProcessToken(Process, TOKEN_DUPLICATE | TOKEN_QUERY, &ProcessToken))
    {
        Result = HRESULT_FROM_WIN32(GetLastError());
        CloseHandle(Process);
        return Result;
    }

    if (!DuplicateTokenEx(ProcessToken, MAXIMUM_ALLOWED, NULL, SecurityImpersonation, TokenPrimary, Token))
        Result = HRESULT_FROM_WIN32(GetLastError());

    CloseHandle(ProcessToken);
    CloseHandle(Process);
    return Result;
}

VOID
LsmSessionCsrConnected(
    _In_ ULONG SessionId)
{
    PLSM_SESSION Session;

    Session = LsmFindSession(SessionId);
    if (!Session)
        return;

    EnterCriticalSection(&LsmSessionLock);
    if (Session->State == LsmStateCreated)
        Session->State = LsmStateDisconnected;
    LeaveCriticalSection(&LsmSessionLock);

    LsmDereferenceSession(Session);
}

VOID
LsmSessionCsrDisconnected(
    _In_ ULONG SessionId)
{
    PLSM_SESSION Session;

    Session = LsmFindSession(SessionId);
    if (!Session)
        return;

    if (Session->Kind == LsmKindCreated && !Session->Terminating)
    {
        DPRINT1("LSM: csrss of session %lu went away, cleaning up\n", SessionId);
        LsmQueueTeardown(Session);
    }

    LsmDereferenceSession(Session);
}

/**
 * @brief
 * winlogon is done with a logon or a reconnect of the session. Like
 * CTSSession::OnLogonCompleted and OnDesktopUnlock, the terminal of the
 * session learns who logged on and the pending report is cleared.
 */
HRESULT
LsmLoggedOnCompleted(
    _In_ ULONG SessionId)
{
    WCHAR UserName[RTL_FIELD_SIZE(LSM_SESSION, UserName) / sizeof(WCHAR)];
    WCHAR Domain[RTL_FIELD_SIZE(LSM_SESSION, Domain) / sizeof(WCHAR)];
    IRcmTerminal *Terminal = NULL;
    PLSM_SESSION Session;
    BOOLEAN Uninitialize;
    HRESULT Result;

    Session = LsmFindSession(SessionId);
    if (!Session)
        return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);

    LsmRefreshSession(Session);

    EnterCriticalSection(&LsmSessionLock);
    if (Session->Terminal && Session->UserName[0] && !Session->Terminating)
    {
        Terminal = Session->Terminal;
        IRcmTerminal_AddRef(Terminal);
        RtlCopyMemory(UserName, Session->UserName, sizeof(UserName));
        RtlCopyMemory(Domain, Session->Domain, sizeof(Domain));
    }
    Session->LogonNotifyPending = FALSE;
    LeaveCriticalSection(&LsmSessionLock);

    if (!Terminal)
    {
        LsmDereferenceSession(Session);
        return S_OK;
    }

    Uninitialize = SUCCEEDED(CoInitializeEx(NULL, COINIT_MULTITHREADED));

    Result = IRcmTerminal_LoggedOnCompleted(Terminal, (LONG)SessionId, UserName, Domain);
    if (FAILED(Result))
        DPRINT1("LSM: the terminal of session %lu missed the logon, 0x%08lx\n", SessionId, Result);

    IRcmTerminal_Release(Terminal);

    if (Uninitialize)
        CoUninitialize();

    LsmDereferenceSession(Session);
    return Result;
}

/**
 * @brief
 * TermService went away. Each session whose terminal no longer answers is
 * disconnected, like CConnectionManagerItem::DisconnectMySession.
 */
VOID
LsmDisconnectLostTerminals(
    _In_ ULONG Reason)
{
    PLSM_SESSION *Sessions;
    IRcmTerminal *Terminal;
    ULONG Count, Index, Unused;
    HRESULT Result;

    Count = LsmSnapshotSessions(&Sessions);

    for (Index = 0; Index < Count; Index++)
    {
        EnterCriticalSection(&LsmSessionLock);
        Terminal = Sessions[Index]->Terminal;
        if (Terminal)
            IRcmTerminal_AddRef(Terminal);
        LeaveCriticalSection(&LsmSessionLock);

        if (!Terminal)
            continue;

        Result = IRcmTerminal_GetConnectionId(Terminal, &Unused);
        IRcmTerminal_Release(Terminal);

        if (FAILED(Result))
        {
            DPRINT1("LSM: the terminal of session %lu is gone, 0x%08lx\n", Sessions[Index]->SessionId, Result);
            LsmDisconnectTerminal(Sessions[Index]->SessionId, Reason);
        }
    }

    LsmFreeSnapshot(Sessions, Count);
}
