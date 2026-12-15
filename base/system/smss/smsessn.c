/*
 * PROJECT:         ReactOS Windows-Compatible Session Manager
 * LICENSE:         BSD 2-Clause License
 * FILE:            base/system/smss/smsessn.c
 * PURPOSE:         Main SMSS Code
 * PROGRAMMERS:     Alex Ionescu
 */

/* INCLUDES *******************************************************************/

#include "smss.h"

#define NDEBUG
#include <debug.h>

/* GLOBALS ********************************************************************/

typedef struct _SMP_SESSION
{
    LIST_ENTRY Entry;
    ULONG SessionId;
    PSMP_SUBSYSTEM Subsystem;
    PSMP_SUBSYSTEM OtherSubsystem;
} SMP_SESSION, *PSMP_SESSION;

RTL_CRITICAL_SECTION SmpSessionListLock;
LIST_ENTRY SmpSessionListHead;
ULONG SmpNextSessionId;
BOOLEAN SmpNextSessionIdScanMode;
BOOLEAN SmpDbgSsLoaded;
HANDLE SmpSessionsObjectDirectory;

/* FUNCTIONS ******************************************************************/

BOOLEAN
NTAPI
SmpCheckDuplicateMuSessionId(IN ULONG MuSessionId)
{
    PSMP_SUBSYSTEM Subsystem;
    BOOLEAN FoundDuplicate = FALSE;
    PLIST_ENTRY NextEntry;

    /* Lock the subsystem database */
    RtlEnterCriticalSection(&SmpKnownSubSysLock);

    /* Scan each entry */
    NextEntry = SmpKnownSubSysHead.Flink;
    while (NextEntry != &SmpKnownSubSysHead)
    {
        /* Check if this entry has the same session ID */
        Subsystem = CONTAINING_RECORD(NextEntry, SMP_SUBSYSTEM, Entry);
        if (Subsystem->MuSessionId == MuSessionId)
        {
            /* Break out of here! */
            FoundDuplicate = TRUE;
            break;
        }

        /* Keep going */
        NextEntry = NextEntry->Flink;
    }

    /* Release the database and return the result */
    RtlLeaveCriticalSection(&SmpKnownSubSysLock);
    return FoundDuplicate;
}

PSMP_SESSION
NTAPI
SmpSessionIdToSession(IN ULONG SessionId)
{
    PSMP_SESSION Session, FoundSession = NULL;
    PLIST_ENTRY NextEntry;

    /* Loop the session list -- lock must already be held! */
    NextEntry = SmpSessionListHead.Flink;
    while (NextEntry != &SmpSessionListHead)
    {
        /* Check if this session's ID matches */
        Session = CONTAINING_RECORD(NextEntry, SMP_SESSION, Entry);
        if (Session->SessionId == SessionId)
        {
            /* Set this as the found session and break out */
            FoundSession = Session;
            break;
        }

        /* Keep going */
        NextEntry = NextEntry->Flink;
    }

    /* Return the session that was found and exit */
    return FoundSession;
}

VOID
NTAPI
SmpDeleteSession(IN ULONG SessionId)
{
    PSMP_SESSION Session;

    /* Enter the lock and get the session structure */
    RtlEnterCriticalSection(&SmpSessionListLock);
    Session = SmpSessionIdToSession(SessionId);
    if (Session)
    {
        /* Remove it from the list */
        RemoveEntryList(&Session->Entry);
        RtlLeaveCriticalSection(&SmpSessionListLock);

        /* Now free the structure outside of the lock */
        RtlFreeHeap(SmpHeap, 0, Session);
    }
    else
    {
        /* ID doesn't map to one of our structures, nothing to do... */
        RtlLeaveCriticalSection(&SmpSessionListLock);
    }
}

ULONG
NTAPI
SmpAllocateSessionId(IN PSMP_SUBSYSTEM Subsystem,
                     IN PSMP_SUBSYSTEM OtherSubsystem)
{
    ULONG SessionId;
    PSMP_SESSION Session;

    /* Allocate a new ID while under the lock */
    RtlEnterCriticalSection(&SmpSessionListLock);
    SessionId = SmpNextSessionId++;

    /* Check for overflow */
    if (SmpNextSessionIdScanMode)
    {
        /* Break if it happened */
        UNIMPLEMENTED_DBGBREAK("SMSS: SessionId's Wrapped\n");
    }
    else
    {
        /* Detect it for next time */
        if (!SmpNextSessionId)
            SmpNextSessionIdScanMode = TRUE;
    }

    /* Allocate a session structure */
    Session = RtlAllocateHeap(SmpHeap, 0, sizeof(SMP_SESSION));
    if (Session)
    {
        /* Write the session data and insert it into the session list */
        Session->Subsystem = Subsystem;
        Session->SessionId = SessionId;
        Session->OtherSubsystem = OtherSubsystem;
        InsertTailList(&SmpSessionListHead, &Session->Entry);
    }
    else
    {
        DPRINT1("SMSS: Unable to keep track of session ID -- no memory available\n");
    }

    /* Release the session lock */
    RtlLeaveCriticalSection(&SmpSessionListLock);
    return SessionId;
}

NTSTATUS
NTAPI
SmpGetProcessMuSessionId(IN HANDLE ProcessHandle,
                         OUT PULONG SessionId)
{
    NTSTATUS Status;
    ULONG ProcessSession;

    /* Query the kernel for the session ID */
    Status = NtQueryInformationProcess(ProcessHandle,
                                       ProcessSessionInformation,
                                       &ProcessSession,
                                       sizeof(ProcessSession),
                                       NULL);
    if (NT_SUCCESS(Status))
    {
        /* Copy it back into the buffer */
        *SessionId = ProcessSession;
    }
    else
    {
        /* Failure -- assume session zero */
        DPRINT1("SMSS: GetProcessMuSessionId, Process=%p, Status=%x\n",
                ProcessHandle, Status);
        *SessionId = 0;
    }

    /* Return result */
    return Status;
}

NTSTATUS
NTAPI
SmpSetProcessMuSessionId(IN HANDLE ProcessHandle,
                         IN ULONG SessionId)
{
    NTSTATUS Status;

    /* Tell the kernel about the session ID */
    Status = NtSetInformationProcess(ProcessHandle,
                                     ProcessSessionInformation,
                                     &SessionId,
                                     sizeof(SessionId));
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("SMSS: SetProcessMuSessionId, Process=%p, Status=%x\n",
                ProcessHandle, Status);
    }

    /* Return */
    return Status;
}

/* SESSION CONTROL ************************************************************/

RTL_CRITICAL_SECTION SmpSessionControlLock;
LIST_ENTRY SmpSessionControlHead;
ULONG SmpNumberInitialSessions = 1;
BOOLEAN SmpServiceSessionMode;
PSMP_CORE_SESSION SmpCoreSessions;
static UNICODE_STRING SmpServiceSessionCommand;
static HANDLE SmpSharedSection;

#define SMP_HELPER_COMMAND          L"smss.exe"
#define SMP_MAX_INITIAL_SESSIONS    16

/**
 * @brief
 * Reads one value of the Session Manager key into a pool buffer.
 */
static
PKEY_VALUE_PARTIAL_INFORMATION
SmpQuerySessionManagerValue(
    _In_ HANDLE KeyHandle,
    _In_ PCWSTR Name)
{
    PKEY_VALUE_PARTIAL_INFORMATION Info;
    UNICODE_STRING ValueName;
    ULONG Length = 0;
    NTSTATUS Status;

    RtlInitUnicodeString(&ValueName, Name);
    Status = NtQueryValueKey(KeyHandle, &ValueName, KeyValuePartialInformation, NULL, 0, &Length);
    if ((Status != STATUS_BUFFER_TOO_SMALL) && (Status != STATUS_BUFFER_OVERFLOW))
        return NULL;

    Info = RtlAllocateHeap(SmpHeap, SmBaseTag, Length + sizeof(UNICODE_NULL));
    if (!Info)
        return NULL;

    Status = NtQueryValueKey(KeyHandle, &ValueName, KeyValuePartialInformation, Info, Length, &Length);
    if (!NT_SUCCESS(Status))
    {
        RtlFreeHeap(SmpHeap, 0, Info);
        return NULL;
    }

    /* Strings are used as is, make sure they end */
    ((PUCHAR)Info)[Length] = 0;
    ((PUCHAR)Info)[Length + 1] = 0;
    return Info;
}

/**
 * @brief
 * Decides how many sessions start at boot and what session 0 runs.
 *
 * @remarks
 * Session 0 only becomes a service session when S0InitialCommand names its
 * program. Without it the console logon runs in session 0 and only one
 * session is created at boot.
 */
VOID
NTAPI
SmpReadInitialSessionConfig(VOID)
{
    UNICODE_STRING KeyName = RTL_CONSTANT_STRING(L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\Session Manager");
    OBJECT_ATTRIBUTES ObjectAttributes;
    PKEY_VALUE_PARTIAL_INFORMATION Info;
    HANDLE KeyHandle;
    ULONG Count = 2;
    NTSTATUS Status;

    InitializeObjectAttributes(&ObjectAttributes, &KeyName, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtOpenKey(&KeyHandle, KEY_QUERY_VALUE, &ObjectAttributes);
    if (NT_SUCCESS(Status))
    {
        Info = SmpQuerySessionManagerValue(KeyHandle, L"NumberOfInitialSessions");
        if (Info)
        {
            if ((Info->Type == REG_DWORD) && (Info->DataLength == sizeof(ULONG)))
                Count = *(PULONG)Info->Data;
            RtlFreeHeap(SmpHeap, 0, Info);
        }

        Info = SmpQuerySessionManagerValue(KeyHandle, L"S0InitialCommand");
        if (Info)
        {
            if (((Info->Type == REG_SZ) || (Info->Type == REG_EXPAND_SZ)) && *(PWCHAR)Info->Data)
                RtlCreateUnicodeString(&SmpServiceSessionCommand, (PCWSTR)Info->Data);
            RtlFreeHeap(SmpHeap, 0, Info);
        }

        NtClose(KeyHandle);
    }

    if (SmpServiceSessionCommand.Length && (Count >= 2))
    {
        SmpServiceSessionMode = TRUE;
        SmpNumberInitialSessions = min(Count, SMP_MAX_INITIAL_SESSIONS);
    }
    else
    {
        SmpServiceSessionMode = FALSE;
        SmpNumberInitialSessions = 1;
    }

    DPRINT1("SMSS: %lu initial session(s), session 0 runs %S\n",
            SmpNumberInitialSessions,
            SmpServiceSessionMode ? SmpServiceSessionCommand.Buffer : L"the console logon");
}

static
ULONG
SmpSharedStringSize(
    _In_ PCUNICODE_STRING String)
{
    return String->Length + sizeof(UNICODE_NULL);
}

static
VOID
SmpWriteSharedString(
    _In_ PUCHAR Base,
    _Inout_ PULONG Cursor,
    _Out_ PSMP_SHARED_STRING Target,
    _In_ PCUNICODE_STRING Source)
{
    Target->Offset = *Cursor;
    Target->Length = Source->Length;
    RtlCopyMemory(Base + *Cursor, Source->Buffer, Source->Length);
    *(PWCHAR)(Base + *Cursor + Source->Length) = UNICODE_NULL;
    *Cursor += SmpSharedStringSize(Source);
}

/**
 * @brief
 * Builds the read only configuration section every child smss maps.
 */
NTSTATUS
NTAPI
SmpCreateSharedConfig(VOID)
{
    PSMP_SHARED_CONFIG Config;
    PSMP_SHARED_STRING Strings;
    PSMP_REGISTRY_VALUE RegEntry;
    PLIST_ENTRY NextEntry;
    LARGE_INTEGER MaximumSize;
    HANDLE SectionHandle;
    PVOID BaseAddress = NULL;
    SIZE_T ViewSize = 0;
    ULONG KmodeCount = 0, SubSystemCount = 0, ExecuteCount = 0;
    ULONG DataSize = 0, Cursor, Index;
    NTSTATUS Status;

    DataSize += SmpSharedStringSize(&SmpDefaultLibPath);
    DataSize += SmpSharedStringSize(&SmpServiceSessionCommand);

    for (NextEntry = SmpSubSystemList.Flink; NextEntry != &SmpSubSystemList; NextEntry = NextEntry->Flink)
    {
        RegEntry = CONTAINING_RECORD(NextEntry, SMP_REGISTRY_VALUE, Entry);
        if (_wcsicmp(RegEntry->Name.Buffer, L"Kmode") != 0)
            continue;
        KmodeCount++;
        DataSize += SmpSharedStringSize(&RegEntry->Value);
    }
    for (NextEntry = SmpSubSystemsToLoad.Flink; NextEntry != &SmpSubSystemsToLoad; NextEntry = NextEntry->Flink)
    {
        RegEntry = CONTAINING_RECORD(NextEntry, SMP_REGISTRY_VALUE, Entry);
        SubSystemCount++;
        DataSize += SmpSharedStringSize(&RegEntry->Name) + SmpSharedStringSize(&RegEntry->Value);
    }
    for (NextEntry = SmpExecuteList.Flink; NextEntry != &SmpExecuteList; NextEntry = NextEntry->Flink)
    {
        RegEntry = CONTAINING_RECORD(NextEntry, SMP_REGISTRY_VALUE, Entry);
        ExecuteCount++;
        DataSize += SmpSharedStringSize(&RegEntry->Name);
    }

    MaximumSize.QuadPart = sizeof(*Config) +
                           (KmodeCount + 2 * SubSystemCount + ExecuteCount) * sizeof(*Strings) +
                           DataSize;
    Status = NtCreateSection(&SectionHandle,
                             SECTION_ALL_ACCESS,
                             NULL,
                             &MaximumSize,
                             PAGE_READWRITE,
                             SEC_COMMIT,
                             NULL);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("SMSS: Shared configuration section failed - Status == %lx\n", Status);
        return Status;
    }

    Status = NtMapViewOfSection(SectionHandle,
                                NtCurrentProcess(),
                                &BaseAddress,
                                0,
                                0,
                                NULL,
                                &ViewSize,
                                ViewUnmap,
                                0,
                                PAGE_READWRITE);
    if (!NT_SUCCESS(Status))
    {
        NtClose(SectionHandle);
        return Status;
    }

    Config = BaseAddress;
    Config->Size = MaximumSize.LowPart;
    Config->Debug = SmpDebug;
    Strings = (PSMP_SHARED_STRING)(Config + 1);
    Cursor = sizeof(*Config) + (KmodeCount + 2 * SubSystemCount + ExecuteCount) * sizeof(*Strings);

    SmpWriteSharedString(BaseAddress, &Cursor, &Config->LibPath, &SmpDefaultLibPath);
    SmpWriteSharedString(BaseAddress, &Cursor, &Config->ServiceSessionCommand, &SmpServiceSessionCommand);

    Index = 0;
    Config->KmodeCount = KmodeCount;
    Config->KmodeOffset = (ULONG)((PUCHAR)&Strings[Index] - (PUCHAR)BaseAddress);
    for (NextEntry = SmpSubSystemList.Flink; NextEntry != &SmpSubSystemList; NextEntry = NextEntry->Flink)
    {
        RegEntry = CONTAINING_RECORD(NextEntry, SMP_REGISTRY_VALUE, Entry);
        if (_wcsicmp(RegEntry->Name.Buffer, L"Kmode") == 0)
            SmpWriteSharedString(BaseAddress, &Cursor, &Strings[Index++], &RegEntry->Value);
    }

    Config->SubSystemCount = SubSystemCount;
    Config->SubSystemOffset = (ULONG)((PUCHAR)&Strings[Index] - (PUCHAR)BaseAddress);
    for (NextEntry = SmpSubSystemsToLoad.Flink; NextEntry != &SmpSubSystemsToLoad; NextEntry = NextEntry->Flink)
    {
        RegEntry = CONTAINING_RECORD(NextEntry, SMP_REGISTRY_VALUE, Entry);
        SmpWriteSharedString(BaseAddress, &Cursor, &Strings[Index++], &RegEntry->Name);
        SmpWriteSharedString(BaseAddress, &Cursor, &Strings[Index++], &RegEntry->Value);
    }

    Config->ExecuteCount = ExecuteCount;
    Config->ExecuteOffset = (ULONG)((PUCHAR)&Strings[Index] - (PUCHAR)BaseAddress);
    for (NextEntry = SmpExecuteList.Flink; NextEntry != &SmpExecuteList; NextEntry = NextEntry->Flink)
    {
        RegEntry = CONTAINING_RECORD(NextEntry, SMP_REGISTRY_VALUE, Entry);
        SmpWriteSharedString(BaseAddress, &Cursor, &Strings[Index++], &RegEntry->Name);
    }

    ASSERT(Cursor == Config->Size);
    NtUnmapViewOfSection(NtCurrentProcess(), BaseAddress);

    /* Children inherit a handle that can only read it */
    Status = NtDuplicateObject(NtCurrentProcess(),
                               SectionHandle,
                               NtCurrentProcess(),
                               &SmpSharedSection,
                               SECTION_MAP_READ | SECTION_QUERY,
                               OBJ_INHERIT,
                               0);
    NtClose(SectionHandle);
    return Status;
}

static
VOID
SmpFreeSessionControl(
    _In_ PSMP_SESSION_CONTROL Control)
{
    if (Control->Window) NtUnmapViewOfSection(NtCurrentProcess(), Control->Window);
    if (Control->SectionHandle) NtClose(Control->SectionHandle);
    if (Control->StartedEvent) NtClose(Control->StartedEvent);
    if (Control->RegisteredEvent) NtClose(Control->RegisteredEvent);
    if (Control->ProcessHandle) NtClose(Control->ProcessHandle);
    RtlFreeHeap(SmpHeap, 0, Control);
}

static
PSMP_SESSION_CONTROL
SmpAllocateSessionControl(VOID)
{
    PSMP_SESSION_CONTROL Control;
    OBJECT_ATTRIBUTES ObjectAttributes;
    LARGE_INTEGER MaximumSize;
    SIZE_T ViewSize = 0;
    PVOID BaseAddress = NULL;
    NTSTATUS Status;

    Control = RtlAllocateHeap(SmpHeap, HEAP_ZERO_MEMORY, sizeof(*Control));
    if (!Control)
        return NULL;

    Control->ReferenceCount = 1;
    Control->CoreIndex = -1;

    /* The child inherits the window and both events */
    InitializeObjectAttributes(&ObjectAttributes, NULL, OBJ_INHERIT, NULL, NULL);
    MaximumSize.QuadPart = sizeof(SMP_SESSION_WINDOW);
    Status = NtCreateSection(&Control->SectionHandle,
                             SECTION_MAP_READ | SECTION_MAP_WRITE | SECTION_QUERY,
                             &ObjectAttributes,
                             &MaximumSize,
                             PAGE_READWRITE,
                             SEC_COMMIT,
                             NULL);
    if (NT_SUCCESS(Status))
    {
        Status = NtMapViewOfSection(Control->SectionHandle,
                                    NtCurrentProcess(),
                                    &BaseAddress,
                                    0,
                                    0,
                                    NULL,
                                    &ViewSize,
                                    ViewUnmap,
                                    0,
                                    PAGE_READWRITE);
        if (NT_SUCCESS(Status))
            Control->Window = BaseAddress;
    }
    if (NT_SUCCESS(Status))
    {
        Status = NtCreateEvent(&Control->StartedEvent,
                               EVENT_ALL_ACCESS,
                               &ObjectAttributes,
                               SynchronizationEvent,
                               FALSE);
    }
    if (NT_SUCCESS(Status))
    {
        Status = NtCreateEvent(&Control->RegisteredEvent,
                               EVENT_ALL_ACCESS,
                               &ObjectAttributes,
                               SynchronizationEvent,
                               FALSE);
    }
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("SMSS: Session control setup failed - Status == %lx\n", Status);
        SmpFreeSessionControl(Control);
        return NULL;
    }

    Control->Window->State = SmpWindowStarting;
    Control->Window->FailureStatus = STATUS_SUCCESS;
    Control->Window->StartedEvent = Control->StartedEvent;
    Control->Window->RegisteredEvent = Control->RegisteredEvent;
    Control->Window->SubsystemProcessId = NULL;
    return Control;
}

VOID
NTAPI
SmpReleaseSessionControl(
    _In_ PSMP_SESSION_CONTROL Control)
{
    if (InterlockedDecrement(&Control->ReferenceCount) == 0)
        SmpFreeSessionControl(Control);
}

PSMP_SESSION_CONTROL
NTAPI
SmpLookupSessionControl(
    _In_ ULONG MuSessionId)
{
    PSMP_SESSION_CONTROL Control, Found = NULL;
    PLIST_ENTRY NextEntry;

    RtlEnterCriticalSection(&SmpSessionControlLock);
    for (NextEntry = SmpSessionControlHead.Flink;
         NextEntry != &SmpSessionControlHead;
         NextEntry = NextEntry->Flink)
    {
        Control = CONTAINING_RECORD(NextEntry, SMP_SESSION_CONTROL, Entry);
        if (Control->MuSessionId == MuSessionId)
        {
            InterlockedIncrement(&Control->ReferenceCount);
            Found = Control;
            break;
        }
    }
    RtlLeaveCriticalSection(&SmpSessionControlLock);
    return Found;
}

PSMP_SESSION_CONTROL
NTAPI
SmpLookupSessionControlByProcess(
    _In_ HANDLE ProcessId)
{
    PSMP_SESSION_CONTROL Control, Found = NULL;
    PLIST_ENTRY NextEntry;

    RtlEnterCriticalSection(&SmpSessionControlLock);
    for (NextEntry = SmpSessionControlHead.Flink;
         NextEntry != &SmpSessionControlHead;
         NextEntry = NextEntry->Flink)
    {
        Control = CONTAINING_RECORD(NextEntry, SMP_SESSION_CONTROL, Entry);
        if (Control->ProcessId == ProcessId)
        {
            InterlockedIncrement(&Control->ReferenceCount);
            Found = Control;
            break;
        }
    }
    RtlLeaveCriticalSection(&SmpSessionControlLock);
    return Found;
}

/**
 * @brief
 * Answers the SmStartCsr request that asked for the session, once.
 */
static
VOID
SmpReplySessionRequest(
    _In_ PSMP_SESSION_CONTROL Control,
    _In_ NTSTATUS Status)
{
    SM_API_MSG Reply;
    NTSTATUS ReplyStatus;

    if (InterlockedExchange(&Control->Replied, TRUE))
        return;
    if (!Control->ReplyPort)
        return;

    Reply = Control->Request;
    Reply.ReturnValue = Status;
    if (NT_SUCCESS(Status))
    {
        Reply.u.StartCsr.MuSessionId = Control->MuSessionId;
        Reply.u.StartCsr.WindowsSubSysProcessId = Control->SubsystemProcessId;
        Reply.u.StartCsr.SmpInitialCommandProcessId = Control->InitialCommandProcessId;
    }

    ReplyStatus = NtReplyPort(Control->ReplyPort, &Reply.h);
    if (!NT_SUCCESS(ReplyStatus))
    {
        DPRINT1("SMSS: Reply for session %lu was lost - Status == %lx\n",
                Control->MuSessionId, ReplyStatus);
    }
}

/**
 * @brief
 * Starts a child smss that creates a new session.
 *
 * @param[in] InitialCommand
 * Program the session runs instead of its default one.
 *
 * @param[in] Request
 * The SmStartCsr message, kept to answer it later.
 *
 * @param[in] ReplyPort
 * Port of the caller, NULL when smss asks for a boot session itself.
 *
 * @param[in] CoreIndex
 * Slot of a boot session, -1 for any other session.
 *
 * @param[out] ReturnControl
 * Receives the referenced session control.
 *
 * @return
 * STATUS_PENDING once the child runs. The answer to the request follows
 * when the initial command of the session is started or the child fails.
 */
NTSTATUS
NTAPI
SmpStartSession(
    _In_opt_ PUNICODE_STRING InitialCommand,
    _In_ PSM_API_MSG Request,
    _In_opt_ HANDLE ReplyPort,
    _In_ LONG CoreIndex,
    _Out_opt_ PSMP_SESSION_CONTROL *ReturnControl)
{
    PSMP_SESSION_CONTROL Control;
    RTL_USER_PROCESS_INFORMATION ProcessInfo;
    UNICODE_STRING CommandLine, FileName, Directory, Arguments;
    UNICODE_STRING EmptyCommand = RTL_CONSTANT_STRING(L"");
    WCHAR CommandBuffer[MAX_PATH + RTL_NUMBER_OF(Request->u.StartCsr.Buffer)];
    HANDLE WaitHandles[2];
    ULONG ParseFlags = 0;
    ULONG SessionId;
    NTSTATUS Status;

    if (ReturnControl)
        *ReturnControl = NULL;

    Control = SmpAllocateSessionControl();
    if (!Control)
        return STATUS_NO_MEMORY;

    /* The child finds its window and the configuration by inherited handle values */
    Status = RtlStringCbPrintfW(CommandBuffer,
                                sizeof(CommandBuffer),
                                SMP_HELPER_COMMAND L" %08lx %08lx %wZ",
                                HandleToUlong(Control->SectionHandle),
                                HandleToUlong(SmpSharedSection),
                                InitialCommand ? InitialCommand : &EmptyCommand);
    if (!NT_SUCCESS(Status))
    {
        SmpFreeSessionControl(Control);
        return Status;
    }
    RtlInitUnicodeString(&CommandLine, CommandBuffer);

    Status = SmpParseCommandLine(&CommandLine, &ParseFlags, &FileName, &Directory, &Arguments);
    if (NT_SUCCESS(Status) && (ParseFlags & SMP_INVALID_PATH))
        Status = STATUS_OBJECT_NAME_NOT_FOUND;
    if (NT_SUCCESS(Status))
    {
        Status = SmpExecuteImage(&FileName,
                                 &Directory,
                                 &CommandLine,
                                 0,
                                 SMP_DEFERRED_FLAG | SMP_NEW_SESSION_FLAG,
                                 &ProcessInfo);
    }
    if (FileName.Buffer) RtlFreeHeap(RtlGetProcessHeap(), 0, FileName.Buffer);
    if (Directory.Buffer) RtlFreeHeap(RtlGetProcessHeap(), 0, Directory.Buffer);
    if (Arguments.Buffer) RtlFreeHeap(RtlGetProcessHeap(), 0, Arguments.Buffer);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("SMSS: Starting the session smss failed - Status == %lx\n", Status);
        SmpFreeSessionControl(Control);
        return Status;
    }

    /* The kernel gave the child a session of its own */
    Status = NtQueryInformationProcess(ProcessInfo.ProcessHandle,
                                       ProcessSessionInformation,
                                       &SessionId,
                                       sizeof(SessionId),
                                       NULL);
    if (!NT_SUCCESS(Status))
    {
        NtTerminateProcess(ProcessInfo.ProcessHandle, Status);
        NtClose(ProcessInfo.ThreadHandle);
        NtClose(ProcessInfo.ProcessHandle);
        SmpFreeSessionControl(Control);
        return Status;
    }

    Control->MuSessionId = SessionId;
    Control->ProcessHandle = ProcessInfo.ProcessHandle;
    Control->ProcessId = ProcessInfo.ClientId.UniqueProcess;
    Control->CoreIndex = CoreIndex;
    Control->ReplyPort = ReplyPort;
    Control->Request = *Request;

    /* One reference for the list, one for us */
    Control->ReferenceCount = 2;
    RtlEnterCriticalSection(&SmpSessionControlLock);
    InsertTailList(&SmpSessionControlHead, &Control->Entry);
    RtlLeaveCriticalSection(&SmpSessionControlLock);

    DPRINT1("SMSS: Session %lu is created by smss %p\n", SessionId, Control->ProcessId);

    Status = NtResumeThread(ProcessInfo.ThreadHandle, NULL);
    NtClose(ProcessInfo.ThreadHandle);
    if (NT_SUCCESS(Status))
    {
        WaitHandles[0] = Control->ProcessHandle;
        WaitHandles[1] = Control->StartedEvent;
        Status = NtWaitForMultipleObjects(RTL_NUMBER_OF(WaitHandles),
                                          WaitHandles,
                                          WaitAny,
                                          FALSE,
                                          NULL);
        if (Status == STATUS_WAIT_1)
            Status = STATUS_PENDING;
        else
            Status = STATUS_UNSUCCESSFUL;
    }

    if (Status != STATUS_PENDING)
    {
        /* The caller answers a request that failed right away */
        DPRINT1("SMSS: smss of session %lu did not start - Status == %lx\n", SessionId, Status);
        InterlockedExchange(&Control->Replied, TRUE);
        SmpDestroySessionControl(Control, Status);
        SmpReleaseSessionControl(Control);
        return Status;
    }

    if (ReturnControl)
        *ReturnControl = Control;
    else
        SmpReleaseSessionControl(Control);
    return STATUS_PENDING;
}

/**
 * @brief
 * Ends a session that a child smss created or is creating.
 *
 * @param[in] Control
 * The session, referenced by the caller.
 *
 * @param[in] Reason
 * Status given to a request still waiting on the session.
 */
NTSTATUS
NTAPI
SmpDestroySessionControl(
    _In_ PSMP_SESSION_CONTROL Control,
    _In_ NTSTATUS Reason)
{
    NTSTATUS Status;

    RtlEnterCriticalSection(&SmpSessionControlLock);
    if (Control->Destroyed)
    {
        RtlLeaveCriticalSection(&SmpSessionControlLock);
        return STATUS_SUCCESS;
    }
    Control->Destroyed = TRUE;
    RemoveEntryList(&Control->Entry);
    RtlLeaveCriticalSection(&SmpSessionControlLock);

    DPRINT1("SMSS: Ending session %lu - Reason == %lx\n", Control->MuSessionId, Reason);

    /* A child still at work has nothing more to do */
    if (!Control->Completed && Control->ProcessHandle)
        NtTerminateProcess(Control->ProcessHandle, Reason);

    SmpReplySessionRequest(Control, NT_SUCCESS(Reason) ? STATUS_UNSUCCESSFUL : Reason);

    Status = SmpTerminateCsr(Control->MuSessionId);

    if (Control->ProcessHandle)
        NtWaitForSingleObject(Control->ProcessHandle, FALSE, NULL);

    /* Drop the reference of the list */
    SmpReleaseSessionControl(Control);
    return Status;
}

/**
 * @brief
 * Records a session whose csrss and initial command are both running.
 *
 * @param[in] Control
 * The session.
 *
 * @param[in] InitialCommandProcess
 * Handle to the initial command, the function owns it.
 *
 * @param[in] InitialCommandProcessId
 * Its process id.
 */
VOID
NTAPI
SmpCompleteSessionControl(
    _In_ PSMP_SESSION_CONTROL Control,
    _In_ HANDLE InitialCommandProcess,
    _In_ HANDLE InitialCommandProcessId)
{
    PSMP_SUBSYSTEM Subsystem;
    PSMP_CORE_SESSION Core;
    NTSTATUS Status;

    Subsystem = SmpLocateKnownSubSysByType(Control->MuSessionId, IMAGE_SUBSYSTEM_WINDOWS_GUI);
    if (!Subsystem)
    {
        DPRINT1("SMSS: Session %lu has no csrss\n", Control->MuSessionId);
        NtClose(InitialCommandProcess);
        SmpReplySessionRequest(Control, STATUS_OBJECT_NAME_NOT_FOUND);
        return;
    }

    Control->SubsystemProcessId = Subsystem->ClientId.UniqueProcess;
    Control->InitialCommandProcessId = InitialCommandProcessId;

    /* Boot sessions keep their processes watched by the master */
    if ((Control->CoreIndex >= 0) && ((ULONG)Control->CoreIndex < SmpNumberInitialSessions))
    {
        Core = &SmpCoreSessions[Control->CoreIndex];
        Status = NtDuplicateObject(NtCurrentProcess(),
                                   Subsystem->ProcessHandle,
                                   NtCurrentProcess(),
                                   &Core->SubsystemProcess,
                                   SYNCHRONIZE | PROCESS_QUERY_INFORMATION,
                                   0,
                                   0);
        if (NT_SUCCESS(Status))
        {
            Core->MuSessionId = Control->MuSessionId;
            Core->SubsystemProcessId = Control->SubsystemProcessId;
            Core->InitialCommandProcessId = InitialCommandProcessId;
            Core->InitialCommandProcess = InitialCommandProcess;
            InitialCommandProcess = NULL;
            Core->Ready = TRUE;
        }
    }
    if (InitialCommandProcess)
        NtClose(InitialCommandProcess);

    SmpDereferenceSubsystem(Subsystem);
    Control->Completed = TRUE;

    DPRINT1("SMSS: Session %lu runs csrss %p and initial command %p\n",
            Control->MuSessionId, Control->SubsystemProcessId, InitialCommandProcessId);

    SmpReplySessionRequest(Control, STATUS_SUCCESS);
}

PSMP_CORE_SESSION
NTAPI
SmpFindCoreSession(
    _In_ ULONG MuSessionId)
{
    ULONG Index;

    if (!SmpCoreSessions)
        return NULL;

    for (Index = 0; Index < SmpNumberInitialSessions; Index++)
    {
        if (SmpCoreSessions[Index].Ready && (SmpCoreSessions[Index].MuSessionId == MuSessionId))
            return &SmpCoreSessions[Index];
    }
    return NULL;
}

/**
 * @brief
 * Creates the boot sessions one after the other.
 *
 * @return
 * A failure means a boot session could not run its csrss or initial command.
 */
NTSTATUS
NTAPI
SmpCreateInitialSessions(VOID)
{
    PSMP_SESSION_CONTROL Control;
    SM_API_MSG Request;
    NTSTATUS Status;
    ULONG Index;

    SmpCoreSessions = RtlAllocateHeap(SmpHeap,
                                      HEAP_ZERO_MEMORY,
                                      SmpNumberInitialSessions * sizeof(*SmpCoreSessions));
    if (!SmpCoreSessions)
        return STATUS_NO_MEMORY;

    for (Index = 0; Index < SmpNumberInitialSessions; Index++)
    {
        RtlZeroMemory(&Request, sizeof(Request));
        Request.ApiNumber = SmpStartCsrApi;
        Request.u.StartCsr.MuSessionId = MAXULONG;

        Status = SmpStartSession(NULL, &Request, NULL, (LONG)Index, &Control);
        if (Status != STATUS_PENDING)
            return NT_SUCCESS(Status) ? STATUS_UNSUCCESSFUL : Status;

        /* The child leaves once the master took over its initial command */
        NtWaitForSingleObject(Control->ProcessHandle, FALSE, NULL);

        if (!Control->Completed || !SmpCoreSessions[Index].Ready)
        {
            Status = (Control->Window->State == SmpWindowFailed) ?
                     Control->Window->FailureStatus : STATUS_UNSUCCESSFUL;
            if (NT_SUCCESS(Status))
                Status = STATUS_UNSUCCESSFUL;
            DPRINT1("SMSS: Boot session %lu failed - Status == %lx\n", Control->MuSessionId, Status);
            SmpReleaseSessionControl(Control);
            return Status;
        }

        DPRINT1("SMSS: Boot session %lu is up\n", Control->MuSessionId);
        SmpReleaseSessionControl(Control);
    }

    return STATUS_SUCCESS;
}
