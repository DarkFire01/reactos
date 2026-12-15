/*
 * PROJECT:     ReactOS Application Information Service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Elevated process launch for User Account Control
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/* INCLUDES *****************************************************************/

#include "precomp.h"

WINE_DEFAULT_DEBUG_CHANNEL(appinfo);

/* GLOBALS ******************************************************************/

/* RAiLaunchAdminProcess StartFlags */
#define AI_START_FORCE_ELEVATION    0x00000001
#define AI_START_FOREGROUND         0x00000010

/* Launch state built up while handling one request */
#define AI_LAUNCH_ELEVATED          0x00000001
#define AI_LAUNCH_NO_PROMPT         0x00000010
#define AI_LAUNCH_ADMIN_PROMPT      0x00000020
#define AI_LAUNCH_USER_PROMPT       0x00000040
#define AI_LAUNCH_SECURE_DESKTOP    0x00000100
#define AI_LAUNCH_FORCED            0x00000200
#define AI_LAUNCH_FOREGROUND        0x00000800

/* Run levels from CheckElevation, UI access adds 16 */
#define AI_RUN_AS_INVOKER           0
#define AI_RUN_HIGHEST_AVAILABLE    1
#define AI_RUN_REQUIRE_ADMIN        2
#define AI_RUN_UI_ACCESS            16

#define AI_REASON_DEFAULT           6
#define AI_MAX_PATH_CHARS           0x7FFF

/* Rights of the client process handle AppInfo works with */
#define AI_CLIENT_PROCESS_ACCESS    (SYNCHRONIZE | PROCESS_QUERY_INFORMATION | \
                                     PROCESS_CREATE_PROCESS | PROCESS_DUP_HANDLE)

static const WCHAR AiPolicyKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Policies\\System";
static const WCHAR AiCredUiPolicyKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Policies\\CredUI";

/* Variables taken from the service instead of the user's environment block */
static const PCWSTR AiHardenedVariables[] =
{
    L"windir",
    L"SystemRoot",
    L"SystemDrive"
};

/* FUNCTIONS ****************************************************************/

static
DWORD
AipReadPolicyDword(
    _In_ PCWSTR KeyName,
    _In_ PCWSTR ValueName,
    _Out_ PDWORD Value)
{
    DWORD Size = sizeof(*Value);

    *Value = 0;
    return RegGetValueW(HKEY_LOCAL_MACHINE, KeyName, ValueName, RRF_RT_REG_DWORD, NULL, Value, &Size);
}

/**
 * @brief Opens the calling process and takes a primary copy of the caller's token.
 */
static
DWORD
AipGetClientInformation(
    _In_ handle_t Binding,
    _Out_ PHANDLE ClientProcess,
    _Out_ PHANDLE ClientToken,
    _Out_ PULONG SessionId)
{
    OBJECT_ATTRIBUTES ObjectAttributes;
    CLIENT_ID ClientId;
    HANDLE Process = NULL;
    HANDLE ThreadToken = NULL;
    HANDLE PrimaryToken = NULL;
    ULONG ClientPid = 0;
    ULONG Length;
    NTSTATUS Status = STATUS_SUCCESS;
    RPC_STATUS RpcStatus;
    DWORD Error;

    *ClientProcess = NULL;
    *ClientToken = NULL;
    *SessionId = 0;

    Error = I_RpcBindingInqLocalClientPID(Binding, &ClientPid);
    if (Error != RPC_S_OK)
        return Error;

    ClientId.UniqueProcess = UlongToHandle(ClientPid);
    ClientId.UniqueThread = NULL;
    InitializeObjectAttributes(&ObjectAttributes, NULL, 0, NULL, NULL);
    Status = NtOpenProcess(&Process, AI_CLIENT_PROCESS_ACCESS, &ObjectAttributes, &ClientId);
    if (!NT_SUCCESS(Status))
        return RtlNtStatusToDosError(Status);

    Error = RpcImpersonateClient(Binding);
    if (Error != RPC_S_OK)
        goto Cleanup;

    Status = NtOpenThreadToken(NtCurrentThread(), TOKEN_ALL_ACCESS, TRUE, &ThreadToken);
    if (NT_SUCCESS(Status))
    {
        InitializeObjectAttributes(&ObjectAttributes, NULL, 0, NULL, NULL);
        Status = NtDuplicateToken(ThreadToken, 0, &ObjectAttributes, FALSE, TokenPrimary, &PrimaryToken);
    }

    RpcStatus = RpcRevertToSelf();
    if (!NT_SUCCESS(Status))
    {
        Error = RtlNtStatusToDosError(Status);
        goto Cleanup;
    }
    if (RpcStatus != RPC_S_OK)
    {
        Error = RpcStatus;
        goto Cleanup;
    }

    Status = NtQueryInformationToken(PrimaryToken, TokenSessionId, SessionId, sizeof(*SessionId), &Length);
    if (!NT_SUCCESS(Status))
    {
        Error = RtlNtStatusToDosError(Status);
        goto Cleanup;
    }

    *ClientProcess = Process;
    *ClientToken = PrimaryToken;
    Process = NULL;
    PrimaryToken = NULL;
    Error = ERROR_SUCCESS;

Cleanup:
    if (PrimaryToken)
        NtClose(PrimaryToken);
    if (ThreadToken)
        NtClose(ThreadToken);
    if (Process)
        NtClose(Process);
    return Error;
}

static
NTSTATUS
AipTokenIsElevated(
    _In_ HANDLE Token,
    _Out_ PBOOL Elevated)
{
    TOKEN_ELEVATION Elevation;
    ULONG Length;
    NTSTATUS Status;

    *Elevated = FALSE;
    Status = NtQueryInformationToken(Token, TokenElevation, &Elevation, sizeof(Elevation), &Length);
    if (NT_SUCCESS(Status))
        *Elevated = (Elevation.TokenIsElevated != 0);

    return Status;
}

/**
 * @brief Checks Administrators membership of a token or of the full token linked to it.
 */
static
NTSTATUS
AipTokenIsAdmin(
    _In_ HANDLE Token,
    _In_ BOOL UseLinkedToken,
    _Out_ PBOOL IsAdmin)
{
    SECURITY_QUALITY_OF_SERVICE Qos;
    OBJECT_ATTRIBUTES ObjectAttributes;
    BYTE AdminsSid[SECURITY_MAX_SID_SIZE];
    DWORD SidSize = sizeof(AdminsSid);
    TOKEN_LINKED_TOKEN Linked;
    HANDLE CheckToken = Token;
    HANDLE Impersonation = NULL;
    ULONG Length;
    NTSTATUS Status = STATUS_SUCCESS;

    *IsAdmin = FALSE;

    if (UseLinkedToken)
    {
        Status = NtQueryInformationToken(Token, TokenLinkedToken, &Linked, sizeof(Linked), &Length);
        if (Status == STATUS_NO_SUCH_LOGON_SESSION)
            return STATUS_SUCCESS;
        if (!NT_SUCCESS(Status))
            return Status;
        CheckToken = Linked.LinkedToken;
    }

    Qos.Length = sizeof(Qos);
    Qos.ImpersonationLevel = SecurityImpersonation;
    Qos.ContextTrackingMode = SECURITY_STATIC_TRACKING;
    Qos.EffectiveOnly = FALSE;
    InitializeObjectAttributes(&ObjectAttributes, NULL, 0, NULL, NULL);
    ObjectAttributes.SecurityQualityOfService = &Qos;

    Status = NtDuplicateToken(CheckToken, 0, &ObjectAttributes, FALSE, TokenImpersonation, &Impersonation);
    if (NT_SUCCESS(Status))
    {
        if (!CreateWellKnownSid(WinBuiltinAdministratorsSid, NULL, AdminsSid, &SidSize) ||
            !CheckTokenMembership(Impersonation, AdminsSid, IsAdmin))
        {
            Status = RtlGetLastNtStatus();
        }
    }

    if (Impersonation)
        NtClose(Impersonation);
    if (CheckToken != Token)
        NtClose(CheckToken);
    return Status;
}

/**
 * @brief Decides whether the run level needs a prompt and which kind of user is asked.
 */
static
NTSTATUS
AipRequirePrompt(
    _In_ ULONG RunLevel,
    _Inout_ PULONG Flags,
    _In_ HANDLE Token)
{
    TOKEN_ELEVATION_TYPE ElevationType = TokenElevationTypeDefault;
    BOOL Result = FALSE;
    ULONG Length;
    NTSTATUS Status;

    if (RunLevel == AI_RUN_AS_INVOKER)
    {
        *Flags |= AI_LAUNCH_NO_PROMPT;
        return STATUS_SUCCESS;
    }

    Status = NtQueryInformationToken(Token, TokenElevationType, &ElevationType, sizeof(ElevationType), &Length);
    if (!NT_SUCCESS(Status))
        return Status;

    if (ElevationType == TokenElevationTypeFull)
    {
        *Flags |= AI_LAUNCH_NO_PROMPT;
        return STATUS_SUCCESS;
    }

    if (ElevationType == TokenElevationTypeLimited)
    {
        if (RunLevel == AI_RUN_HIGHEST_AVAILABLE)
            *Flags |= AI_LAUNCH_FORCED;

        Status = AipTokenIsAdmin(Token, TRUE, &Result);
        if (NT_SUCCESS(Status))
            *Flags |= Result ? AI_LAUNCH_ADMIN_PROMPT : AI_LAUNCH_USER_PROMPT;
        return Status;
    }

    /* A token without a link is either already elevated or a standard user */
    if (RunLevel == AI_RUN_HIGHEST_AVAILABLE)
    {
        *Flags |= AI_LAUNCH_NO_PROMPT;
        return STATUS_SUCCESS;
    }

    Status = AipTokenIsElevated(Token, &Result);
    if (NT_SUCCESS(Status) && Result)
        *Flags |= AI_LAUNCH_NO_PROMPT;
    return Status;
}

/**
 * @brief Picks consent or credentials from ConsentPromptBehaviorAdmin or ConsentPromptBehaviorUser.
 */
static
DWORD
AipChoosePromptKind(
    _Inout_ PULONG Flags,
    _Out_ PULONG PromptKind)
{
    BOOL AdminPrompt = (*Flags & AI_LAUNCH_ADMIN_PROMPT) != 0;
    DWORD Behavior = AdminPrompt ? 5 : 3;
    DWORD Value;

    if (AipReadPolicyDword(AiPolicyKey,
                           AdminPrompt ? L"ConsentPromptBehaviorAdmin" : L"ConsentPromptBehaviorUser",
                           &Value) == ERROR_SUCCESS && Value <= 5)
    {
        Behavior = Value;
    }

    switch (Behavior)
    {
        case 0:
            /* Admins are elevated without a prompt, standard users are refused */
            if (!AdminPrompt)
                return ERROR_ACCESS_DISABLED_BY_POLICY;
            *PromptKind = UAC_PROMPT_SILENT;
            break;

        case 1:
            *PromptKind = UAC_PROMPT_CREDENTIALS;
            *Flags |= AI_LAUNCH_SECURE_DESKTOP;
            break;

        case 3:
            *PromptKind = UAC_PROMPT_CREDENTIALS;
            break;

        default:
            *PromptKind = AdminPrompt ? UAC_PROMPT_CONSENT : UAC_PROMPT_CREDENTIALS;
            if (Behavior == 2)
                *Flags |= AI_LAUNCH_SECURE_DESKTOP;
            break;
    }

    return ERROR_SUCCESS;
}

static
DWORD
AipApplySecureDesktopPolicy(
    _Inout_ PULONG Flags)
{
    DWORD Value;
    DWORD Error;

    Error = AipReadPolicyDword(AiCredUiPolicyKey, L"EnableSecureCredentialPrompting", &Value);
    if (Error == ERROR_SUCCESS && Value)
    {
        *Flags &= ~AI_LAUNCH_SECURE_DESKTOP;
        return ERROR_SUCCESS;
    }
    if (Error != ERROR_SUCCESS && Error != ERROR_FILE_NOT_FOUND)
        return Error;

    Error = AipReadPolicyDword(AiPolicyKey, L"PromptOnSecureDesktop", &Value);
    if (Error == ERROR_FILE_NOT_FOUND)
        return ERROR_SUCCESS;
    if (Error == ERROR_SUCCESS && Value)
        *Flags |= AI_LAUNCH_SECURE_DESKTOP;
    return Error;
}

/**
 * @brief Builds the token consent.exe runs with: ours, in the user's session, with few privileges.
 */
static
DWORD
AipCreateConsentToken(
    _In_ ULONG SessionId,
    _Out_ PHANDLE ConsentToken)
{
    static const ULONG KeptPrivileges[] =
    {
        SE_TCB_PRIVILEGE,
        SE_BACKUP_PRIVILEGE,
        SE_RESTORE_PRIVILEGE,
        SE_CHANGE_NOTIFY_PRIVILEGE,
        SE_IMPERSONATE_PRIVILEGE
    };
    OBJECT_ATTRIBUTES ObjectAttributes;
    HANDLE ProcessToken = NULL;
    HANDLE Token = NULL;
    NTSTATUS Status;

    *ConsentToken = NULL;

    Status = NtOpenProcessToken(NtCurrentProcess(),
                                TOKEN_ASSIGN_PRIMARY | TOKEN_DUPLICATE | TOKEN_QUERY |
                                TOKEN_ADJUST_PRIVILEGES | TOKEN_ADJUST_DEFAULT | TOKEN_ADJUST_SESSIONID,
                                &ProcessToken);
    if (!NT_SUCCESS(Status))
        return RtlNtStatusToDosError(Status);

    InitializeObjectAttributes(&ObjectAttributes, NULL, 0, NULL, NULL);
    Status = NtDuplicateToken(ProcessToken, 0, &ObjectAttributes, FALSE, TokenPrimary, &Token);
    NtClose(ProcessToken);
    if (!NT_SUCCESS(Status))
        return RtlNtStatusToDosError(Status);

    Status = NtSetInformationToken(Token, TokenSessionId, &SessionId, sizeof(SessionId));
    if (NT_SUCCESS(Status))
        Status = RtlRemovePrivileges(Token, (PULONG)KeptPrivileges, ARRAYSIZE(KeptPrivileges));
    if (!NT_SUCCESS(Status))
    {
        NtClose(Token);
        return RtlNtStatusToDosError(Status);
    }

    *ConsentToken = Token;
    return ERROR_SUCCESS;
}

static
DWORD
AipBuildPromptRequest(
    _In_ HANDLE CallerToken,
    _In_ PCWSTR ExecutablePath,
    _In_opt_ PCWSTR CommandLine,
    _In_ ULONG PromptKind,
    _In_ ULONG LaunchFlags,
    _In_ ULONG Reason,
    _In_ ULONG64 Window,
    _In_ PHANDLE ResultToken,
    _Out_ PUAC_PROMPT_REQUEST *Request)
{
    PUAC_PROMPT_REQUEST Block;
    SIZE_T PathChars = wcslen(ExecutablePath) + 1;
    SIZE_T CommandChars = CommandLine ? wcslen(CommandLine) + 1 : 1;
    SIZE_T Size = sizeof(*Block) + (PathChars + CommandChars) * sizeof(WCHAR);
    PWCHAR Strings;

    *Request = NULL;

    Block = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Size);
    if (!Block)
        return ERROR_NOT_ENOUGH_MEMORY;

    Block->Size = (ULONG)Size;
    Block->PromptKind = PromptKind;
    Block->Flags = (LaunchFlags & AI_LAUNCH_SECURE_DESKTOP) ? UAC_PROMPT_FLAG_SECURE_DESKTOP : 0;
    Block->Reason = Reason;
    Block->ParentWindow = Window;
    Block->CallerToken = (ULONG64)(ULONG_PTR)CallerToken;
    Block->ResultToken = (ULONG64)(ULONG_PTR)ResultToken;

    Strings = (PWCHAR)(Block + 1);
    Block->ExecutablePathOffset = sizeof(*Block);
    RtlCopyMemory(Strings, ExecutablePath, PathChars * sizeof(WCHAR));

    Block->CommandLineOffset = (ULONG)(sizeof(*Block) + PathChars * sizeof(WCHAR));
    if (CommandLine)
        RtlCopyMemory(Strings + PathChars, CommandLine, CommandChars * sizeof(WCHAR));

    *Request = Block;
    return ERROR_SUCCESS;
}

/**
 * @brief Runs consent.exe in the caller's session and takes the token it hands back.
 */
static
DWORD
AipRunConsent(
    _In_ HANDLE CallerToken,
    _In_ PCWSTR ExecutablePath,
    _In_opt_ PCWSTR CommandLine,
    _In_ ULONG LaunchFlags,
    _In_ ULONG Reason,
    _In_ ULONG SessionId,
    _In_opt_ PCWSTR Desktop,
    _In_ ULONG64 Window,
    _In_ DWORD Timeout,
    _Out_ PHANDLE ElevatedToken)
{
    PUAC_PROMPT_REQUEST Request = NULL;
    PROCESS_INFORMATION ProcessInfo = { 0 };
    STARTUPINFOW StartupInfo = { 0 };
    WCHAR ConsentPath[MAX_PATH];
    WCHAR ConsentCommand[64];
    HANDLE ConsentToken = NULL;
    HANDLE ResultToken = NULL;
    ULONG PromptKind = UAC_PROMPT_CONSENT;
    DWORD ExitCode;
    DWORD Error;
    UINT Length;

    *ElevatedToken = NULL;

    Error = AipChoosePromptKind(&LaunchFlags, &PromptKind);
    if (Error != ERROR_SUCCESS)
        goto Cleanup;

    Error = AipApplySecureDesktopPolicy(&LaunchFlags);
    if (Error != ERROR_SUCCESS)
        goto Cleanup;

    Error = AipBuildPromptRequest(CallerToken,
                                  ExecutablePath,
                                  CommandLine,
                                  PromptKind,
                                  LaunchFlags,
                                  Reason,
                                  Window,
                                  &ResultToken,
                                  &Request);
    if (Error != ERROR_SUCCESS)
        goto Cleanup;

    Length = GetSystemDirectoryW(ConsentPath, ARRAYSIZE(ConsentPath));
    if (Length == 0 || Length >= ARRAYSIZE(ConsentPath) ||
        FAILED(StringCchCatW(ConsentPath, ARRAYSIZE(ConsentPath), L"\\consent.exe")))
    {
        Error = ERROR_FILE_NOT_FOUND;
        goto Cleanup;
    }

    StringCchPrintfW(ConsentCommand,
                     ARRAYSIZE(ConsentCommand),
                     L"consent.exe %lu %lu %p",
                     GetCurrentProcessId(),
                     Request->Size,
                     Request);

    Error = AipCreateConsentToken(SessionId, &ConsentToken);
    if (Error != ERROR_SUCCESS)
        goto Cleanup;

    StartupInfo.cb = sizeof(StartupInfo);
    StartupInfo.lpDesktop = (LPWSTR)Desktop;
    if (!CreateProcessAsUserW(ConsentToken,
                              ConsentPath,
                              ConsentCommand,
                              NULL,
                              NULL,
                              FALSE,
                              CREATE_SUSPENDED,
                              NULL,
                              NULL,
                              &StartupInfo,
                              &ProcessInfo))
    {
        Error = GetLastError();
        goto Cleanup;
    }

    ResumeThread(ProcessInfo.hThread);

    Error = WaitForSingleObject(ProcessInfo.hProcess, Timeout);
    if (Error == WAIT_FAILED)
    {
        Error = GetLastError();
        goto Cleanup;
    }
    if (Error != WAIT_OBJECT_0)
        goto Cleanup;

    if (!GetExitCodeProcess(ProcessInfo.hProcess, &ExitCode))
    {
        Error = GetLastError();
        goto Cleanup;
    }

    Error = ExitCode;
    if (Error == ERROR_SUCCESS)
    {
        *ElevatedToken = ResultToken;
        ResultToken = NULL;
    }

Cleanup:
    if (ResultToken)
        NtClose(ResultToken);
    if (ProcessInfo.hThread)
        CloseHandle(ProcessInfo.hThread);
    if (ProcessInfo.hProcess)
    {
        if (Error != ERROR_SUCCESS && Error != ERROR_PROCESS_ABORTED)
            TerminateProcess(ProcessInfo.hProcess, Error);
        CloseHandle(ProcessInfo.hProcess);
    }
    if (ConsentToken)
        NtClose(ConsentToken);
    if (Request)
        HeapFree(GetProcessHeap(), 0, Request);

    if (Error == WAIT_TIMEOUT || Error == ERROR_PROCESS_ABORTED)
        Error = ERROR_CANCELLED;
    return Error;
}

/**
 * @brief Prompts when the run level asks for more than the caller has and returns the token to launch with.
 *
 * @return ERROR_SUCCESS with a NULL token when the caller's own token is enough.
 */
static
DWORD
AipCheckLua(
    _In_ ULONG RunLevel,
    _Inout_ PULONG LaunchFlags,
    _In_ ULONG Reason,
    _In_ HANDLE CallerToken,
    _In_ PCWSTR ExecutablePath,
    _In_opt_ PCWSTR CommandLine,
    _In_ ULONG64 Window,
    _In_opt_ PCWSTR Desktop,
    _In_ ULONG SessionId,
    _In_ DWORD Timeout,
    _Out_ PHANDLE ElevatedToken)
{
    HANDLE Token = NULL;
    BOOL Result = FALSE;
    NTSTATUS Status;
    DWORD Error;

    *ElevatedToken = NULL;

    Status = AipRequirePrompt(RunLevel, LaunchFlags, CallerToken);
    if (!NT_SUCCESS(Status))
        return RtlNtStatusToDosError(Status);

    if (*LaunchFlags & AI_LAUNCH_NO_PROMPT)
        return ERROR_SUCCESS;

    Error = AipRunConsent(CallerToken,
                          ExecutablePath,
                          CommandLine,
                          *LaunchFlags,
                          Reason,
                          SessionId,
                          Desktop,
                          Window,
                          Timeout,
                          &Token);
    if (Error != ERROR_SUCCESS)
        return Error;
    if (!Token)
        return ERROR_CANCELLED;

    Status = AipTokenIsElevated(Token, &Result);
    if (!NT_SUCCESS(Status))
        goto Failed;
    if (!Result)
    {
        NtClose(Token);
        return ERROR_ELEVATION_REQUIRED;
    }

    /* A forced elevation of a standard user only needs the token to be elevated */
    if ((*LaunchFlags & (AI_LAUNCH_FORCED | AI_LAUNCH_USER_PROMPT)) != (AI_LAUNCH_FORCED | AI_LAUNCH_USER_PROMPT))
    {
        Status = AipTokenIsAdmin(Token, FALSE, &Result);
        if (!NT_SUCCESS(Status))
            goto Failed;
        if (!Result)
        {
            NtClose(Token);
            return ERROR_ELEVATION_REQUIRED;
        }
    }

    Status = NtSetInformationToken(Token, TokenSessionId, &SessionId, sizeof(SessionId));
    if (!NT_SUCCESS(Status))
        goto Failed;

    *ElevatedToken = Token;
    return ERROR_SUCCESS;

Failed:
    NtClose(Token);
    return RtlNtStatusToDosError(Status);
}

static
DWORD
AipClearNewProcessMinPolicy(
    _In_ HANDLE Token)
{
    TOKEN_MANDATORY_POLICY Policy = { 0 };
    ULONG Length;
    NTSTATUS Status;

    Status = NtQueryInformationToken(Token, TokenMandatoryPolicy, &Policy, sizeof(Policy), &Length);
    if (NT_SUCCESS(Status))
    {
        Policy.Policy &= ~TOKEN_MANDATORY_POLICY_NEW_PROCESS_MIN;
        Status = NtSetInformationToken(Token, TokenMandatoryPolicy, &Policy, sizeof(Policy));
    }

    return RtlNtStatusToDosError(Status);
}

/**
 * @brief Builds the environment of the new process from its token and our system paths.
 */
static
DWORD
AipBuildEnvironment(
    _In_ HANDLE Token,
    _Out_ PVOID *Environment)
{
    UNICODE_STRING Name;
    UNICODE_STRING Value;
    WCHAR Buffer[MAX_PATH];
    PVOID Block = NULL;
    NTSTATUS Status;
    ULONG Index;

    *Environment = NULL;

    if (!CreateEnvironmentBlock(&Block, Token, FALSE))
        return GetLastError();

    for (Index = 0; Index < ARRAYSIZE(AiHardenedVariables); Index++)
    {
        RtlInitUnicodeString(&Name, AiHardenedVariables[Index]);
        RtlInitEmptyUnicodeString(&Value, Buffer, sizeof(Buffer));

        Status = RtlQueryEnvironmentVariable_U(NULL, &Name, &Value);
        if (NT_SUCCESS(Status))
            Status = RtlSetEnvironmentVariable((PWSTR *)&Block, &Name, &Value);
        if (!NT_SUCCESS(Status))
        {
            DestroyEnvironmentBlock(Block);
            return RtlNtStatusToDosError(Status);
        }
    }

    *Environment = Block;
    return ERROR_SUCCESS;
}

/**
 * @brief Starts the process for the caller, with the caller as its parent, and hands the handles to it.
 */
static
DWORD
AipLaunchProcess(
    _In_ HANDLE ClientProcess,
    _In_ HANDLE Token,
    _In_ ULONG LaunchFlags,
    _In_opt_ PCWSTR ExecutablePath,
    _In_opt_ PCWSTR CommandLine,
    _In_ DWORD CreateFlags,
    _In_opt_ PCWSTR CurrentDirectory,
    _In_opt_ PCWSTR Desktop,
    _In_opt_ APPINFO_STARTUP_DATA *StartupData,
    _Out_ APPINFO_PROCESS_DATA *ProcessData)
{
    LPPROC_THREAD_ATTRIBUTE_LIST AttributeList = NULL;
    PROCESS_INFORMATION ProcessInfo = { 0 };
    STARTUPINFOEXW StartupInfo = { 0 };
    HANDLE ParentProcess = ClientProcess;
    HANDLE RemoteProcess = NULL;
    HANDLE RemoteThread = NULL;
    PWSTR CommandCopy = NULL;
    PVOID Environment = NULL;
    SIZE_T ListSize = 0;
    ACCESS_MASK ProcessAccess = 0;
    ACCESS_MASK ThreadAccess = 0;
    ULONG Options = DUPLICATE_SAME_ACCESS;
    NTSTATUS Status;
    DWORD Error = ERROR_SUCCESS;

    if (CommandLine)
    {
        SIZE_T Bytes = (wcslen(CommandLine) + 1) * sizeof(WCHAR);

        CommandCopy = HeapAlloc(GetProcessHeap(), 0, Bytes);
        if (!CommandCopy)
            return ERROR_NOT_ENOUGH_MEMORY;
        RtlCopyMemory(CommandCopy, CommandLine, Bytes);
    }

    if (LaunchFlags & AI_LAUNCH_ELEVATED)
    {
        Error = AipClearNewProcessMinPolicy(Token);
        if (Error != ERROR_SUCCESS)
            goto Cleanup;
    }

    Error = AipBuildEnvironment(Token, &Environment);
    if (Error != ERROR_SUCCESS)
        goto Cleanup;

    InitializeProcThreadAttributeList(NULL, 1, 0, &ListSize);
    AttributeList = HeapAlloc(GetProcessHeap(), 0, ListSize);
    if (!AttributeList)
    {
        Error = ERROR_NOT_ENOUGH_MEMORY;
        goto Cleanup;
    }
    if (!InitializeProcThreadAttributeList(AttributeList, 1, 0, &ListSize))
    {
        Error = GetLastError();
        HeapFree(GetProcessHeap(), 0, AttributeList);
        AttributeList = NULL;
        goto Cleanup;
    }
    if (!UpdateProcThreadAttribute(AttributeList,
                                   0,
                                   PROC_THREAD_ATTRIBUTE_PARENT_PROCESS,
                                   &ParentProcess,
                                   sizeof(ParentProcess),
                                   NULL,
                                   NULL))
    {
        Error = GetLastError();
        goto Cleanup;
    }

    StartupInfo.StartupInfo.cb = sizeof(StartupInfo);
    StartupInfo.StartupInfo.lpDesktop = (LPWSTR)Desktop;
    StartupInfo.lpAttributeList = AttributeList;
    if (StartupData)
    {
        StartupInfo.StartupInfo.lpTitle = StartupData->Title;
        StartupInfo.StartupInfo.dwX = StartupData->X;
        StartupInfo.StartupInfo.dwY = StartupData->Y;
        StartupInfo.StartupInfo.dwXSize = StartupData->XSize;
        StartupInfo.StartupInfo.dwYSize = StartupData->YSize;
        StartupInfo.StartupInfo.dwXCountChars = StartupData->XCountChars;
        StartupInfo.StartupInfo.dwYCountChars = StartupData->YCountChars;
        StartupInfo.StartupInfo.dwFillAttribute = StartupData->FillAttribute;
        StartupInfo.StartupInfo.wShowWindow = StartupData->ShowWindow;

        /* Handles of the caller mean nothing here */
        StartupInfo.StartupInfo.dwFlags = StartupData->Flags & ~(STARTF_USESTDHANDLES | STARTF_USEHOTKEY);
        if (StartupInfo.StartupInfo.dwFlags & STARTF_SHELLPRIVATE)
        {
            POINT Point;

            Point.x = StartupData->MonitorPoint.x;
            Point.y = StartupData->MonitorPoint.y;
            StartupInfo.StartupInfo.hStdOutput = MonitorFromPoint(Point, MONITOR_DEFAULTTONEAREST);
        }
    }
    else
    {
        StartupInfo.StartupInfo.dwFlags = STARTF_USESHOWWINDOW;
        StartupInfo.StartupInfo.wShowWindow = SW_SHOWNORMAL;
    }

    if (!CreateProcessAsUserW(Token,
                              ExecutablePath,
                              CommandCopy,
                              NULL,
                              NULL,
                              FALSE,
                              CreateFlags | CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT |
                              CREATE_UNICODE_ENVIRONMENT,
                              Environment,
                              CurrentDirectory,
                              &StartupInfo.StartupInfo,
                              &ProcessInfo))
    {
        Error = GetLastError();
        goto Cleanup;
    }

    /*
     * The caller gets limited handles to an elevated process. ReactOS maps
     * GENERIC_EXECUTE on a process to SYNCHRONIZE only, so add the query and
     * terminate rights Windows maps it to.
     */
    if (LaunchFlags & AI_LAUNCH_ELEVATED)
    {
        ProcessAccess = GENERIC_EXECUTE | PROCESS_SET_QUOTA |
                        PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE;
        ThreadAccess = GENERIC_EXECUTE | THREAD_SUSPEND_RESUME;
        Options = 0;
    }

    Status = NtDuplicateObject(NtCurrentProcess(),
                               ProcessInfo.hProcess,
                               ClientProcess,
                               &RemoteProcess,
                               ProcessAccess,
                               0,
                               Options);
    if (NT_SUCCESS(Status))
    {
        Status = NtDuplicateObject(NtCurrentProcess(),
                                   ProcessInfo.hThread,
                                   ClientProcess,
                                   &RemoteThread,
                                   ThreadAccess,
                                   0,
                                   Options);
    }
    if (!NT_SUCCESS(Status))
    {
        Error = RtlNtStatusToDosError(Status);
        TerminateProcess(ProcessInfo.hProcess, Error);
        goto Cleanup;
    }

    if (!(CreateFlags & CREATE_SUSPENDED))
        ResumeThread(ProcessInfo.hThread);

    ProcessData->ProcessHandle = (ULONG_PTR)RemoteProcess;
    ProcessData->ThreadHandle = (ULONG_PTR)RemoteThread;
    ProcessData->ProcessId = ProcessInfo.dwProcessId;
    ProcessData->ThreadId = ProcessInfo.dwThreadId;

Cleanup:
    if (ProcessInfo.hThread)
        CloseHandle(ProcessInfo.hThread);
    if (ProcessInfo.hProcess)
        CloseHandle(ProcessInfo.hProcess);
    if (AttributeList)
    {
        DeleteProcThreadAttributeList(AttributeList);
        HeapFree(GetProcessHeap(), 0, AttributeList);
    }
    if (Environment)
        DestroyEnvironmentBlock(Environment);
    if (CommandCopy)
        HeapFree(GetProcessHeap(), 0, CommandCopy);
    return Error;
}

long
__stdcall
RAiLaunchAdminProcess(
    handle_t Binding,
    wchar_t *ExecutablePath,
    wchar_t *CommandLine,
    long StartFlags,
    long CreateFlags,
    wchar_t *CurrentDirectory,
    wchar_t *Desktop,
    APPINFO_STARTUP_DATA *StartupData,
    unsigned __int3264 Window,
    long Timeout,
    APPINFO_PROCESS_DATA *ProcessData,
    long *ElevationReason)
{
    HANDLE ClientProcess = NULL;
    HANDLE ClientToken = NULL;
    HANDLE ElevatedToken = NULL;
    HANDLE ImageFile;
    PCWSTR ImagePath;
    ULONG SessionId = 0;
    ULONG LaunchFlags = 0;
    DWORD CheckFlags = 0;
    DWORD RunLevel = AI_RUN_AS_INVOKER;
    DWORD Reason = AI_REASON_DEFAULT;
    BOOL UacEnabled = TRUE;
    DWORD Error;

    RtlZeroMemory(ProcessData, sizeof(*ProcessData));

    TRACE("RAiLaunchAdminProcess(%S, %S, 0x%lx, 0x%lx)\n", ExecutablePath, CommandLine, StartFlags, CreateFlags);

    ImagePath = ExecutablePath ? ExecutablePath : CommandLine;
    if (!ImagePath ||
        (ExecutablePath && wcslen(ExecutablePath) > AI_MAX_PATH_CHARS) ||
        (CommandLine && wcslen(CommandLine) > AI_MAX_PATH_CHARS))
    {
        Error = ERROR_INVALID_PARAMETER;
        goto Done;
    }

    Error = CheckElevationEnabled(&UacEnabled);
    if (Error != ERROR_SUCCESS)
        goto Done;

    Error = AipGetClientInformation(Binding, &ClientProcess, &ClientToken, &SessionId);
    if (Error != ERROR_SUCCESS)
        goto Done;

    if (UacEnabled)
    {
        Error = RpcImpersonateClient(Binding);
        if (Error != RPC_S_OK)
            goto Done;

        /* The image must be reachable by the caller */
        ImageFile = CreateFileW(ImagePath,
                                GENERIC_READ | GENERIC_EXECUTE,
                                FILE_SHARE_READ | FILE_SHARE_DELETE,
                                NULL,
                                OPEN_EXISTING,
                                FILE_ATTRIBUTE_NORMAL,
                                NULL);
        if (ImageFile == INVALID_HANDLE_VALUE)
        {
            Error = GetLastError();
            RpcRevertToSelf();
            goto Done;
        }
        CloseHandle(ImageFile);

        Error = CheckElevation(ImagePath, &CheckFlags, NULL, &RunLevel, &Reason);
        RpcRevertToSelf();
        if (Error != ERROR_SUCCESS)
            goto Done;

        /* No UI access support, run those images at their base level */
        if (RunLevel >= AI_RUN_UI_ACCESS)
            RunLevel -= AI_RUN_UI_ACCESS;

        if (StartFlags & AI_START_FORCE_ELEVATION)
        {
            if (RunLevel <= AI_RUN_HIGHEST_AVAILABLE)
                LaunchFlags |= AI_LAUNCH_FORCED;
            RunLevel = AI_RUN_REQUIRE_ADMIN;
            Reason = AI_REASON_DEFAULT;
        }
        if (StartFlags & AI_START_FOREGROUND)
            LaunchFlags |= AI_LAUNCH_FOREGROUND;

        Error = AipCheckLua(RunLevel,
                            &LaunchFlags,
                            Reason,
                            ClientToken,
                            ImagePath,
                            CommandLine,
                            (ULONG64)Window,
                            Desktop,
                            SessionId,
                            (DWORD)Timeout,
                            &ElevatedToken);
        if (Error != ERROR_SUCCESS)
            goto Done;

        if (ElevatedToken)
        {
            LaunchFlags |= AI_LAUNCH_ELEVATED;
            CreateFlags &= ~(DEBUG_PROCESS | DEBUG_ONLY_THIS_PROCESS);
        }
    }

    Error = AipLaunchProcess(ClientProcess,
                             ElevatedToken ? ElevatedToken : ClientToken,
                             LaunchFlags,
                             ExecutablePath,
                             CommandLine,
                             (DWORD)CreateFlags,
                             CurrentDirectory,
                             Desktop,
                             StartupData,
                             ProcessData);

Done:
    *ElevationReason = Reason;

    if (ElevatedToken)
        NtClose(ElevatedToken);
    if (ClientToken)
        NtClose(ClientToken);
    if (ClientProcess)
        NtClose(ClientProcess);

    TRACE("RAiLaunchAdminProcess returns %lu\n", Error);
    return Error;
}

/* EOF */
