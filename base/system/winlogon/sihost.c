/*
 * PROJECT:     ReactOS Winlogon
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Shell infrastructure host (sihost.exe) launch and restart at logon
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/* INCLUDES *****************************************************************/

#include "winlogon.h"

#include <userenv.h>
#include <ndk/setypes.h>

/* GLOBALS ******************************************************************/

/* Used when SiHostRestartCountLimit or SiHostRestartTimeGap is missing or 0 */
#define SIHOST_RESTART_LIMIT_DEFAULT    5
#define SIHOST_RESTART_GAP_DEFAULT      60000

/* How long a host that survived the logoff gets after SIHostShutdownEvent */
#define SIHOST_LOGOFF_GRACE             5000

typedef struct _SIHOST_STATE
{
    BOOL Active;
    BOOL RestartAllowed;
    HANDLE Token;
    PWSTR CommandLine;
    HANDLE Process;
    HANDLE Wait;
    ULONG RestartLimit;
    ULONG RestartGap;
    ULONG QuickRestarts;
    BOOL HaveLastRestart;
    DWORD LastRestart;
} SIHOST_STATE, *PSIHOST_STATE;

static RTL_CRITICAL_SECTION SiHostLock;
static BOOL SiHostLockReady = FALSE;
static SIHOST_STATE SiHost;
static WCHAR SiHostDesktop[] = L"WinSta0\\Default";

static const WCHAR WinlogonKeyName[] = L"Software\\Microsoft\\Windows NT\\CurrentVersion\\Winlogon";

/* FUNCTIONS ****************************************************************/

static
VOID
CALLBACK
SiHostProcessExited(
    _In_opt_ PVOID Context,
    _In_ BOOLEAN TimerOrWaitFired);

static
ULONG
SiHostReadLimit(
    _In_ HKEY hKey,
    _In_ PCWSTR ValueName,
    _In_ ULONG Default)
{
    DWORD Value = 0;
    DWORD cbValue = sizeof(Value);

    if (RegGetValueW(hKey, NULL, ValueName, RRF_RT_DWORD, NULL, &Value, &cbValue) != ERROR_SUCCESS)
        return Default;

    return Value ? Value : Default;
}

/* Returns the ShellInfrastructure command line, or NULL when it is missing or empty */
static
PWSTR
SiHostReadCommandLine(
    _In_ HKEY hKey)
{
    DWORD cbData = 0;
    PWSTR Buffer;

    if (RegGetValueW(hKey, NULL, L"ShellInfrastructure", RRF_RT_REG_SZ, NULL, NULL, &cbData) != ERROR_SUCCESS)
        return NULL;
    if (cbData < 2 * sizeof(WCHAR))
        return NULL;

    Buffer = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, cbData);
    if (!Buffer)
        return NULL;

    if (RegGetValueW(hKey, NULL, L"ShellInfrastructure", RRF_RT_REG_SZ, NULL, Buffer, &cbData) != ERROR_SUCCESS)
        Buffer[0] = UNICODE_NULL;
    if (Buffer[0] != UNICODE_NULL)
        return Buffer;

    RtlFreeHeap(RtlGetProcessHeap(), 0, Buffer);
    return NULL;
}

/* Starts the host as the user on the interactive desktop. Called with SiHostLock held. */
static
BOOL
SiHostCreateProcess(
    _Inout_ PSIHOST_STATE State)
{
    STARTUPINFOW StartupInfo;
    PROCESS_INFORMATION ProcessInfo;
    PVOID Environment = NULL;
    PWSTR CommandLine;
    BOOLEAN Old;
    BOOL Success;

    /* CreateProcessAsUserW may write into the command line */
    CommandLine = WlStrDup(State->CommandLine);
    if (!CommandLine)
        return FALSE;

    if (!CreateEnvironmentBlock(&Environment, State->Token, FALSE))
    {
        WARN("WL: CreateEnvironmentBlock() failed with error %lu\n", GetLastError());
        RtlFreeHeap(RtlGetProcessHeap(), 0, CommandLine);
        return FALSE;
    }

    RtlAdjustPrivilege(SE_ASSIGNPRIMARYTOKEN_PRIVILEGE, TRUE, FALSE, &Old);

    ZeroMemory(&StartupInfo, sizeof(StartupInfo));
    StartupInfo.cb = sizeof(StartupInfo);
    StartupInfo.lpDesktop = SiHostDesktop;

    ZeroMemory(&ProcessInfo, sizeof(ProcessInfo));
    Success = CreateProcessAsUserW(State->Token,
                                   NULL,
                                   CommandLine,
                                   NULL,
                                   NULL,
                                   FALSE,
                                   CREATE_UNICODE_ENVIRONMENT,
                                   Environment,
                                   NULL,
                                   &StartupInfo,
                                   &ProcessInfo);
    if (!Success)
        WARN("WL: Starting '%S' failed with error %lu\n", State->CommandLine, GetLastError());

    DestroyEnvironmentBlock(Environment);
    RtlFreeHeap(RtlGetProcessHeap(), 0, CommandLine);

    if (!Success)
        return FALSE;

    CloseHandle(ProcessInfo.hThread);

    if (!RegisterWaitForSingleObject(&State->Wait,
                                     ProcessInfo.hProcess,
                                     SiHostProcessExited,
                                     NULL,
                                     INFINITE,
                                     WT_EXECUTEONLYONCE))
    {
        /* The host keeps running, it is just no longer watched */
        WARN("WL: RegisterWaitForSingleObject() failed with error %lu\n", GetLastError());
        State->Wait = NULL;
        CloseHandle(ProcessInfo.hProcess);
        return FALSE;
    }

    State->Process = ProcessInfo.hProcess;
    TRACE("WL: Started '%S', pid %lu\n", State->CommandLine, ProcessInfo.dwProcessId);
    return TRUE;
}

static
VOID
CALLBACK
SiHostProcessExited(
    _In_opt_ PVOID Context,
    _In_ BOOLEAN TimerOrWaitFired)
{
    DWORD Now;
    ULONG QuickRestarts;

    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(TimerOrWaitFired);

    RtlEnterCriticalSection(&SiHostLock);

    if (!SiHost.Active || !SiHost.Process)
        goto Exit;

    /* Restarts closer together than the gap count against the limit */
    Now = GetTickCount();
    QuickRestarts = 0;
    if (SiHost.HaveLastRestart && (Now - SiHost.LastRestart) < SiHost.RestartGap)
        QuickRestarts = SiHost.QuickRestarts + 1;

    if (!SiHost.RestartAllowed || QuickRestarts > SiHost.RestartLimit)
    {
        WARN("WL: '%S' exited and is not restarted\n", SiHost.CommandLine);
        goto Exit;
    }

    /* The wait already fired once, so this does not block */
    UnregisterWaitEx(SiHost.Wait, NULL);
    SiHost.Wait = NULL;
    CloseHandle(SiHost.Process);
    SiHost.Process = NULL;

    SiHost.QuickRestarts = QuickRestarts;
    SiHost.LastRestart = Now;
    SiHost.HaveLastRestart = TRUE;

    if (!SiHostCreateProcess(&SiHost))
        WARN("WL: Restarting '%S' failed\n", SiHost.CommandLine);

Exit:
    RtlLeaveCriticalSection(&SiHostLock);
}

/* Stops watching the host and frees the state. The process itself is not touched. */
static
VOID
SiHostRelease(
    _Out_opt_ PHANDLE Process)
{
    HANDLE Wait;
    HANDLE HostProcess;
    HANDLE Token;
    PWSTR CommandLine;

    if (Process)
        *Process = NULL;

    if (!SiHostLockReady)
        return;

    RtlEnterCriticalSection(&SiHostLock);
    Wait = SiHost.Wait;
    HostProcess = SiHost.Process;
    Token = SiHost.Token;
    CommandLine = SiHost.CommandLine;
    ZeroMemory(&SiHost, sizeof(SiHost));
    RtlLeaveCriticalSection(&SiHostLock);

    /* Wait for a restart that is already running to finish */
    if (Wait)
        UnregisterWaitEx(Wait, INVALID_HANDLE_VALUE);

    if (Token)
        CloseHandle(Token);
    if (CommandLine)
        RtlFreeHeap(RtlGetProcessHeap(), 0, CommandLine);

    if (Process)
        *Process = HostProcess;
    else if (HostProcess)
        CloseHandle(HostProcess);
}

/**
 * @brief
 * Starts Winlogon\ShellInfrastructure as the logged on user when
 * EnableSIHostIntegration is set. Called before the user shell starts.
 */
VOID
StartShellInfrastructure(
    _In_ PWLSESSION Session)
{
    HKEY hKey;
    DWORD Enabled = 0;
    DWORD cbEnabled = sizeof(Enabled);
    PWSTR CommandLine;
    HANDLE Token;
    ULONG RestartLimit;
    ULONG RestartGap;
    BOOL Started;

    if (!SiHostLockReady)
    {
        RtlInitializeCriticalSection(&SiHostLock);
        SiHostLockReady = TRUE;
    }

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, WinlogonKeyName, 0, KEY_QUERY_VALUE, &hKey) != ERROR_SUCCESS)
        return;

    if (RegGetValueW(hKey, NULL, L"EnableSIHostIntegration", RRF_RT_DWORD, NULL, &Enabled, &cbEnabled) != ERROR_SUCCESS)
        Enabled = 0;
    if (!Enabled)
    {
        RegCloseKey(hKey);
        return;
    }

    CommandLine = SiHostReadCommandLine(hKey);
    RestartLimit = SiHostReadLimit(hKey, L"SiHostRestartCountLimit", SIHOST_RESTART_LIMIT_DEFAULT);
    RestartGap = SiHostReadLimit(hKey, L"SiHostRestartTimeGap", SIHOST_RESTART_GAP_DEFAULT);
    RegCloseKey(hKey);

    if (!CommandLine)
    {
        WARN("WL: EnableSIHostIntegration is set but ShellInfrastructure is missing\n");
        return;
    }

    if (!DuplicateTokenEx(Session->UserToken,
                          MAXIMUM_ALLOWED,
                          NULL,
                          SecurityImpersonation,
                          TokenPrimary,
                          &Token))
    {
        WARN("WL: DuplicateTokenEx() failed with error %lu\n", GetLastError());
        RtlFreeHeap(RtlGetProcessHeap(), 0, CommandLine);
        return;
    }

    /* A host left over from an earlier launch is no longer watched */
    SiHostRelease(NULL);

    RtlEnterCriticalSection(&SiHostLock);
    SiHost.Token = Token;
    SiHost.CommandLine = CommandLine;
    SiHost.RestartLimit = RestartLimit;
    SiHost.RestartGap = RestartGap;
    SiHost.RestartAllowed = TRUE;
    Started = SiHostCreateProcess(&SiHost);
    SiHost.Active = Started;
    RtlLeaveCriticalSection(&SiHostLock);

    if (!Started)
        SiHostRelease(NULL);
}

/**
 * @brief
 * Turns restarting the host on exit on or off, around a logoff or shutdown.
 */
VOID
AllowShellInfrastructureRestart(
    _In_ BOOL Allow)
{
    if (!SiHostLockReady)
        return;

    RtlEnterCriticalSection(&SiHostLock);
    if (SiHost.Active)
        SiHost.RestartAllowed = Allow;
    RtlLeaveCriticalSection(&SiHostLock);
}

/**
 * @brief
 * Called at logoff after the user processes were closed. A host that is still
 * running gets SIHostShutdownEvent and is terminated if it does not exit.
 */
VOID
EndShellInfrastructure(VOID)
{
    HANDLE Process;
    HANDLE Event;

    SiHostRelease(&Process);
    if (!Process)
        return;

    if (WaitForSingleObject(Process, 0) == WAIT_TIMEOUT)
    {
        Event = OpenEventW(EVENT_MODIFY_STATE, FALSE, L"SIHostShutdownEvent");
        if (Event)
        {
            SetEvent(Event);
            CloseHandle(Event);
        }

        if (WaitForSingleObject(Process, SIHOST_LOGOFF_GRACE) == WAIT_TIMEOUT)
        {
            WARN("WL: Terminating the shell infrastructure host\n");
            TerminateProcess(Process, 0);
        }
    }

    CloseHandle(Process);
}
