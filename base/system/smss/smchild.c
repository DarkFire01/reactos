/*
 * PROJECT:     ReactOS Windows-Compatible Session Manager
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     smss of one session, started by the master smss
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/* INCLUDES *******************************************************************/

#include "smss.h"

#define NDEBUG
#include <debug.h>

/* GLOBALS ********************************************************************/

PSMP_SESSION_WINDOW SmscpSharedWindow;
static PSMP_SHARED_CONFIG SmscpConfig;
static ULONG SmscpConfigSize;
static HANDLE SmscpRegisteredEvent;
static WCHAR SmscpInitialCommandBuffer[256];

#define SMSC_DEFAULT_INITIAL_COMMAND    L"winlogon.exe"
#define SMSC_KMODE_SUBSYSTEM            L"\\SystemRoot\\System32\\win32k.sys"

/* FUNCTIONS ******************************************************************/

/**
 * @brief
 * Turns a string of the shared configuration into a UNICODE_STRING.
 *
 * @return
 * FALSE if the string lies outside the configuration.
 */
static
BOOLEAN
SmscpGetString(
    _In_ PSMP_SHARED_STRING Shared,
    _Out_ PUNICODE_STRING String)
{
    RtlInitEmptyUnicodeString(String, NULL, 0);

    if ((Shared->Offset > SmscpConfigSize) ||
        (Shared->Length > MAXUSHORT - sizeof(UNICODE_NULL)) ||
        (Shared->Length + sizeof(UNICODE_NULL) > SmscpConfigSize - Shared->Offset))
    {
        return FALSE;
    }

    String->Buffer = (PWCHAR)((PUCHAR)SmscpConfig + Shared->Offset);
    String->Length = (USHORT)Shared->Length;
    String->MaximumLength = String->Length;
    return TRUE;
}

/**
 * @brief
 * Finds an array of strings in the shared configuration.
 */
static
PSMP_SHARED_STRING
SmscpGetStringArray(
    _In_ ULONG Offset,
    _In_ ULONG Count)
{
    if ((Offset > SmscpConfigSize) ||
        (Count > (SmscpConfigSize - Offset) / sizeof(SMP_SHARED_STRING)))
    {
        return NULL;
    }

    return (PSMP_SHARED_STRING)((PUCHAR)SmscpConfig + Offset);
}

/**
 * @brief
 * Maps the window and the configuration the master passed by handle.
 */
static
NTSTATUS
SmscpMapArguments(
    _In_ INT argc,
    _In_ PCHAR argv[])
{
    HANDLE WindowSection, ConfigSection;
    SIZE_T ViewSize;
    PVOID BaseAddress;
    NTSTATUS Status;

    if (argc < 3)
        return STATUS_INVALID_PARAMETER;

    WindowSection = UlongToHandle(strtoul(argv[1], NULL, 16));
    ConfigSection = UlongToHandle(strtoul(argv[2], NULL, 16));

    BaseAddress = NULL;
    ViewSize = 0;
    Status = NtMapViewOfSection(WindowSection,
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
        return Status;
    if (ViewSize < sizeof(SMP_SESSION_WINDOW))
        return STATUS_INVALID_PARAMETER;
    SmscpSharedWindow = BaseAddress;

    BaseAddress = NULL;
    ViewSize = 0;
    Status = NtMapViewOfSection(ConfigSection,
                                NtCurrentProcess(),
                                &BaseAddress,
                                0,
                                0,
                                NULL,
                                &ViewSize,
                                ViewUnmap,
                                0,
                                PAGE_READONLY);
    if (!NT_SUCCESS(Status))
        return Status;

    SmscpConfig = BaseAddress;
    if ((ViewSize < sizeof(*SmscpConfig)) || (SmscpConfig->Size > ViewSize))
        return STATUS_INVALID_PARAMETER;
    SmscpConfigSize = SmscpConfig->Size;

    NtClose(WindowSection);
    NtClose(ConfigSection);
    return STATUS_SUCCESS;
}

/**
 * @brief
 * Picks the program that ends the work of this smss in its session.
 *
 * @remarks
 * The command passed by the requester wins, then the service session
 * command for session 0, then the last Execute entry and finally Winlogon.
 */
static
VOID
SmscpGetInitialCommand(
    _In_ ULONG MuSessionId,
    _Out_ PUNICODE_STRING InitialCommand)
{
    PRTL_USER_PROCESS_PARAMETERS Parameters = NtCurrentPeb()->ProcessParameters;
    PSMP_SHARED_STRING Execute;
    UNICODE_STRING CommandLine;
    USHORT Index, Tokens;
    NTSTATUS Status;

    /* Whatever follows the two handles came from the requester */
    CommandLine = Parameters->CommandLine;
    for (Index = 0, Tokens = 0; Index < CommandLine.Length / sizeof(WCHAR); Index++)
    {
        if ((CommandLine.Buffer[Index] == L' ') &&
            ((Index == 0) || (CommandLine.Buffer[Index - 1] != L' ')))
        {
            if (++Tokens == 3)
                break;
        }
    }
    while ((Index < CommandLine.Length / sizeof(WCHAR)) && (CommandLine.Buffer[Index] == L' '))
        Index++;
    if ((Tokens == 3) && (Index < CommandLine.Length / sizeof(WCHAR)))
    {
        InitialCommand->Buffer = &CommandLine.Buffer[Index];
        InitialCommand->Length = CommandLine.Length - Index * sizeof(WCHAR);
        InitialCommand->MaximumLength = InitialCommand->Length;
        return;
    }

    if ((MuSessionId == 0) &&
        SmscpGetString(&SmscpConfig->ServiceSessionCommand, InitialCommand) &&
        InitialCommand->Length)
    {
        return;
    }

    Execute = SmscpGetStringArray(SmscpConfig->ExecuteOffset, SmscpConfig->ExecuteCount);
    if (Execute && SmscpConfig->ExecuteCount &&
        SmscpGetString(&Execute[SmscpConfig->ExecuteCount - 1], InitialCommand) &&
        InitialCommand->Length)
    {
        return;
    }

    /* Winlogon, behind its debugger if one is set */
    RtlInitUnicodeString(InitialCommand, SMSC_DEFAULT_INITIAL_COMMAND);
    SmscpInitialCommandBuffer[0] = UNICODE_NULL;
    Status = LdrQueryImageFileExecutionOptions(InitialCommand,
                                               L"Debugger",
                                               REG_SZ,
                                               SmscpInitialCommandBuffer,
                                               sizeof(SmscpInitialCommandBuffer) - InitialCommand->Length,
                                               NULL);
    if (NT_SUCCESS(Status) && SmscpInitialCommandBuffer[0])
    {
        RtlStringCbCatW(SmscpInitialCommandBuffer, sizeof(SmscpInitialCommandBuffer), L" ");
        RtlStringCbCatW(SmscpInitialCommandBuffer, sizeof(SmscpInitialCommandBuffer), SMSC_DEFAULT_INITIAL_COMMAND);
        RtlInitUnicodeString(InitialCommand, SmscpInitialCommandBuffer);
    }
}

/**
 * @brief
 * Starts a subsystem of this session and waits until the master knows it.
 *
 * @remarks
 * The master recognizes the new process by the id written into the window
 * when it connects to the API port.
 */
NTSTATUS
NTAPI
SmscpLoadSubSystem(
    _In_ PUNICODE_STRING FileName,
    _In_ PUNICODE_STRING Directory,
    _In_ PUNICODE_STRING CommandLine,
    _In_ ULONG MuSessionId,
    _In_ ULONG Flags)
{
    RTL_USER_PROCESS_INFORMATION ProcessInfo;
    HANDLE WaitHandles[2];
    NTSTATUS Status;

    if (Flags & SMP_INVALID_PATH)
    {
        DPRINT1("SMSS: Unable to find subsystem - %wZ\n", FileName);
        return STATUS_OBJECT_NAME_NOT_FOUND;
    }

    Status = SmpExecuteImage(FileName,
                             Directory,
                             CommandLine,
                             MuSessionId,
                             Flags | SMP_DEFERRED_FLAG,
                             &ProcessInfo);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("SMSS: Subsystem %wZ of session %lu failed - Status == %lx\n",
                FileName, MuSessionId, Status);
        return Status;
    }

    SmscpSharedWindow->SubsystemProcessId = ProcessInfo.ClientId.UniqueProcess;

    if (ProcessInfo.ImageInformation.SubSystemType == IMAGE_SUBSYSTEM_NATIVE)
        Status = NtResumeThread(ProcessInfo.ThreadHandle, NULL);
    else
        Status = SmExecPgm(SmApiPort, &ProcessInfo, FALSE);

    if (NT_SUCCESS(Status))
    {
        WaitHandles[0] = SmscpRegisteredEvent;
        WaitHandles[1] = ProcessInfo.ProcessHandle;
        Status = NtWaitForMultipleObjects(RTL_NUMBER_OF(WaitHandles),
                                          WaitHandles,
                                          WaitAny,
                                          FALSE,
                                          NULL);
        if (Status == STATUS_WAIT_0)
        {
            Status = STATUS_SUCCESS;
        }
        else
        {
            DPRINT1("SMSS: Subsystem %wZ of session %lu went away - Status == %lx\n",
                    FileName, MuSessionId, Status);
            Status = STATUS_UNSUCCESSFUL;
        }
    }

    SmscpSharedWindow->SubsystemProcessId = NULL;

    if (!NT_SUCCESS(Status))
        NtTerminateProcess(ProcessInfo.ProcessHandle, Status);

    NtClose(ProcessInfo.ThreadHandle);
    NtClose(ProcessInfo.ProcessHandle);
    return Status;
}

/**
 * @brief
 * Loads win32k into the session, then starts the required subsystems and
 * the Execute programs.
 */
static
NTSTATUS
SmscpLoadSubSystemsForMuSession(
    _In_ ULONG MuSessionId,
    _In_ PCUNICODE_STRING InitialCommand)
{
    PSMP_SHARED_STRING Strings;
    UNICODE_STRING Name, Value, Win32kName;
    ULONG Index;
    PVOID State;
    NTSTATUS Status;

    /* Every Kmode entry stands for win32k, which only loads under its own name */
    Strings = SmscpGetStringArray(SmscpConfig->KmodeOffset, SmscpConfig->KmodeCount);
    if (SmscpConfig->KmodeCount && Strings)
    {
        Status = SmpAcquirePrivilege(SE_LOAD_DRIVER_PRIVILEGE, &State);
        if (!NT_SUCCESS(Status))
            return Status;

        RtlInitUnicodeString(&Win32kName, SMSC_KMODE_SUBSYSTEM);
        Status = NtSetSystemInformation(SystemExtendServiceTableInformation,
                                        &Win32kName,
                                        sizeof(Win32kName));
        SmpReleasePrivilege(State);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("SMSS: Load of WIN32K into session %lu failed - Status == %lx\n",
                    MuSessionId, Status);
            return Status;
        }
    }

    Strings = SmscpGetStringArray(SmscpConfig->SubSystemOffset, SmscpConfig->SubSystemCount * 2);
    for (Index = 0; Strings && (Index < SmscpConfig->SubSystemCount); Index++)
    {
        if (!SmscpGetString(&Strings[Index * 2], &Name) ||
            !SmscpGetString(&Strings[Index * 2 + 1], &Value))
        {
            return STATUS_INVALID_PARAMETER;
        }

        Status = SmpExecuteCommand(&Value,
                                   MuSessionId,
                                   NULL,
                                   RtlEqualUnicodeString(&Name, &SmpDebugKeyword, TRUE) ?
                                   (SMP_DEBUG_FLAG | SMP_SUBSYSTEM_FLAG) : SMP_SUBSYSTEM_FLAG);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("SMSS: Subsystem execute failed (%wZ)\n", &Value);
            return Status;
        }
    }

    /* The Execute entry picked as initial command only runs once */
    Strings = SmscpGetStringArray(SmscpConfig->ExecuteOffset, SmscpConfig->ExecuteCount);
    for (Index = 0; Strings && (Index < SmscpConfig->ExecuteCount); Index++)
    {
        if (!SmscpGetString(&Strings[Index], &Value))
            return STATUS_INVALID_PARAMETER;
        if (Value.Buffer == InitialCommand->Buffer)
            continue;
        SmpExecuteCommand(&Value, MuSessionId, NULL, 0);
    }

    return STATUS_SUCCESS;
}

/**
 * @brief
 * Tells the master this session cannot be completed, it then ends it.
 */
static
VOID
SmscpNotifySmOfFailure(
    _In_ ULONG MuSessionId,
    _In_ NTSTATUS FailureStatus)
{
    LARGE_INTEGER Delay;
    NTSTATUS Status;
    ULONG Attempt;

    SmscpSharedWindow->FailureStatus = FailureStatus;
    SmscpSharedWindow->State = SmpWindowFailed;

    if (!SmApiPort)
        return;

    Delay.QuadPart = -10000000LL;
    for (Attempt = 0; Attempt < 5; Attempt++)
    {
        Status = SmStopCsr(SmApiPort, MuSessionId);
        if (NT_SUCCESS(Status))
            break;
        NtDelayExecution(FALSE, &Delay);
    }
}

/**
 * @brief
 * Entry of an smss started with a session of its own.
 *
 * @param[in] argc
 * Count of arguments, at least the image and two handles.
 *
 * @param[in] argv
 * The image, the window section handle and the configuration section
 * handle, both in hex. Anything that follows is the initial command.
 *
 * @return
 * The outcome, which becomes the exit status of this process.
 */
NTSTATUS
NTAPI
SmscMain(
    _In_ INT argc,
    _In_ PCHAR argv[])
{
    PRTL_USER_PROCESS_PARAMETERS Parameters = NtCurrentPeb()->ProcessParameters;
    UNICODE_STRING InitialCommand, LibPath;
    LARGE_INTEGER Delay;
    ULONG MuSessionId;
    NTSTATUS Status;

    SmpPrimarySmss = FALSE;
    SmpHeap = RtlGetProcessHeap();
    SmBaseTag = RtlCreateTagHeap(SmpHeap, 0, L"SMSS!", L"SESSION");

    Status = SmscpMapArguments(argc, argv);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("SMSS: Session smss started without a usable window - Status == %lx\n", Status);
        return Status;
    }

    SmscpRegisteredEvent = SmscpSharedWindow->RegisteredEvent;
    NtSetEvent(SmscpSharedWindow->StartedEvent, NULL);

    /* The master set up our environment, the library path comes with the configuration */
    RtlInitUnicodeString(&SmpDebugKeyword, L"debug");
    RtlInitUnicodeString(&SmpASyncKeyword, L"async");
    RtlInitUnicodeString(&SmpAutoChkKeyword, L"autocheck");
    SmpDefaultEnvironment = Parameters->Environment;
    SmpDebug = SmscpConfig->Debug;
    if (SmscpGetString(&SmscpConfig->LibPath, &LibPath) && LibPath.Length)
    {
        SmpDefaultLibPath.Buffer = RtlAllocateHeap(SmpHeap, SmBaseTag, LibPath.Length + sizeof(UNICODE_NULL));
        if (SmpDefaultLibPath.Buffer)
        {
            SmpDefaultLibPath.MaximumLength = LibPath.Length + sizeof(UNICODE_NULL);
            RtlCopyUnicodeString(&SmpDefaultLibPath, &LibPath);
        }
    }

    MuSessionId = NtCurrentPeb()->SessionId;
    DPRINT1("SMSS: smss of session %lu started\n", MuSessionId);

    /* The master is up when it starts us, retry anyway like a client of any server */
    Delay.QuadPart = -50000000LL;
    while (TRUE)
    {
        Status = SmConnectToSm(NULL, NULL, 0, &SmApiPort);
        if (NT_SUCCESS(Status))
            break;
        DPRINT1("SMSS: Session %lu cannot reach the master - Status == %lx\n", MuSessionId, Status);
        NtDelayExecution(FALSE, &Delay);
    }

    SmscpGetInitialCommand(MuSessionId, &InitialCommand);

    Status = SmscpLoadSubSystemsForMuSession(MuSessionId, &InitialCommand);
    if (NT_SUCCESS(Status))
    {
        DPRINT1("SMSS: Session %lu starts %wZ\n", MuSessionId, &InitialCommand);
        Status = SmpExecuteInitialCommand(MuSessionId, &InitialCommand, NULL);
    }

    if (!NT_SUCCESS(Status))
    {
        DPRINT1("SMSS: Session %lu failed - Status == %lx\n", MuSessionId, Status);
        SmscpNotifySmOfFailure(MuSessionId, Status);
    }

    return Status;
}

/* EOF */
