/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Creating and ending a session through the Local Session Manager
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#define WIN32_NO_STATUS
#define _INC_WINDOWS
#define COM_NO_WINDOWS_H

#include <apitest.h>
#include <winsvc.h>
#include <wtsapi32.h>
#include <ndk/exfuncs.h>
#include <ndk/rtlfuncs.h>
#include <winsta_undoc.h>

/* How long the test waits for a session's processes to come or go */
#define START_TIMEOUT       15000
#define TEARDOWN_TIMEOUT    90000

static
BOOLEAN
IsLsmRunning(VOID)
{
    SERVICE_STATUS Status;
    SC_HANDLE Manager, Service;
    BOOLEAN Running = FALSE;

    Manager = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    if (!Manager)
        return FALSE;

    Service = OpenServiceW(Manager, L"LSM", SERVICE_QUERY_STATUS);
    if (Service)
    {
        Running = QueryServiceStatus(Service, &Status) && Status.dwCurrentState == SERVICE_RUNNING;
        CloseServiceHandle(Service);
    }

    CloseServiceHandle(Manager);
    return Running;
}

static
PSYSTEM_PROCESS_INFORMATION
QueryProcesses(VOID)
{
    ULONG Size = 0x20000;
    PVOID Buffer;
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
        if (Status != STATUS_INFO_LENGTH_MISMATCH)
            return NULL;
        Size *= 2;
    }
}

/* Counts the processes of a session, all of them when Image is NULL */
static
ULONG
CountProcesses(
    _In_ ULONG SessionId,
    _In_opt_ PCWSTR Image)
{
    PSYSTEM_PROCESS_INFORMATION Processes, Process;
    UNICODE_STRING Name;
    ULONG Count = 0;

    Processes = QueryProcesses();
    if (!Processes)
        return 0;

    if (Image)
        RtlInitUnicodeString(&Name, Image);

    for (Process = Processes; ; Process = (PSYSTEM_PROCESS_INFORMATION)((PUCHAR)Process + Process->NextEntryOffset))
    {
        if (Process->SessionId == SessionId && Process->UniqueProcessId &&
            (!Image || RtlEqualUnicodeString(&Process->ImageName, &Name, TRUE)))
        {
            Count++;
        }

        if (!Process->NextEntryOffset)
            break;
    }

    HeapFree(GetProcessHeap(), 0, Processes);
    return Count;
}

static
BOOL
FindSession(
    _In_ ULONG SessionId,
    _Out_ WTS_CONNECTSTATE_CLASS *State)
{
    PWTS_SESSION_INFOW Sessions = NULL;
    DWORD Count = 0, Index;
    BOOL Found = FALSE;

    *State = WTSDown;
    if (!WTSEnumerateSessionsW(WTS_CURRENT_SERVER_HANDLE, 0, 1, &Sessions, &Count))
        return FALSE;

    for (Index = 0; Index < Count; Index++)
    {
        if (Sessions[Index].SessionId == SessionId)
        {
            *State = Sessions[Index].State;
            Found = TRUE;
            break;
        }
    }

    WTSFreeMemory(Sessions);
    return Found;
}

static
VOID
TestQueryInformation(
    _In_ ULONG SessionId)
{
    WINSTATIONINFORMATION Information;
    ULONG Length = 0;
    BOOLEAN Result;

    RtlZeroMemory(&Information, sizeof(Information));
    Result = WinStationQueryInformationW(SERVERNAME_CURRENT,
                                         SessionId,
                                         WinStationInformation,
                                         &Information,
                                         sizeof(Information),
                                         &Length);
    ok(Result, "WinStationQueryInformationW failed, %lu\n", GetLastError());
    if (!Result)
        return;

    ok(Length == sizeof(Information), "Length is %lu\n", Length);
    ok(Information.LogonId == SessionId, "LogonId is %lu\n", Information.LogonId);
    ok(Information.ConnectState == State_Disconnected, "ConnectState is %d\n", Information.ConnectState);
    ok(Information.UserName[0] == UNICODE_NULL, "UserName is %S\n", Information.UserName);
}

START_TEST(LocalSession)
{
    WTS_CONNECTSTATE_CLASS State;
    ULONG SessionId = (ULONG)-1;
    ULONG Waited, Left;
    BOOLEAN Result;
    BOOL Listed;

    if (!IsLsmRunning())
    {
        skip("The Local Session Manager service is not running\n");
        return;
    }

    /* The console session must be listed */
    Listed = FindSession(NtCurrentTeb()->ProcessEnvironmentBlock->SessionId, &State);
    ok(Listed, "the session of the test is not enumerated\n");

    Result = WinStationPreCreateGlassReplacementSession(NULL, 0, &SessionId);
    if (!Result && GetLastError() == ERROR_ACCESS_DENIED)
    {
        skip("Creating a session needs an administrator\n");
        return;
    }
    ok(Result, "WinStationPreCreateGlassReplacementSession failed, %lu\n", GetLastError());
    if (!Result)
        return;

    ok(SessionId != 0 && SessionId != (ULONG)-1, "SessionId is %lu\n", SessionId);
    trace("created session %lu\n", SessionId);

    for (Waited = 0; Waited < START_TIMEOUT; Waited += 250)
    {
        if (CountProcesses(SessionId, L"csrss.exe") && CountProcesses(SessionId, L"winlogon.exe"))
            break;
        Sleep(250);
    }

    ok(CountProcesses(SessionId, L"csrss.exe") == 1, "csrss.exe is not running in session %lu\n", SessionId);
    ok(CountProcesses(SessionId, L"winlogon.exe") == 1, "winlogon.exe is not running in session %lu\n", SessionId);

    Listed = FindSession(SessionId, &State);
    ok(Listed, "session %lu is not enumerated\n", SessionId);
    ok(State == WTSDisconnected, "session %lu is in state %d\n", SessionId, State);

    TestQueryInformation(SessionId);

    Result = WinStationTerminateGlassReplacementSession(SessionId);
    ok(Result, "WinStationTerminateGlassReplacementSession failed, %lu\n", GetLastError());

    for (Waited = 0; Waited < TEARDOWN_TIMEOUT; Waited += 500)
    {
        if (!CountProcesses(SessionId, NULL) && !FindSession(SessionId, &State))
            break;
        Sleep(500);
    }

    Left = CountProcesses(SessionId, NULL);
    ok(Left == 0, "%lu processes are left in session %lu\n", Left, SessionId);
    ok(!FindSession(SessionId, &State), "session %lu is still enumerated\n", SessionId);

    /* Ending it twice finds nothing */
    Result = WinStationTerminateGlassReplacementSession(SessionId);
    ok(!Result, "terminating session %lu twice succeeded\n", SessionId);
    ok(GetLastError() == ERROR_FILE_NOT_FOUND, "error is %lu\n", GetLastError());
}
