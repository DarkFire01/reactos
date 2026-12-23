/*
 * PROJECT:     ReactOS AppModel
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Starts the application of an app execution alias on volumes without reparse points
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include <stdlib.h>
#include <stdio.h>

#include <windef.h>
#include <winbase.h>
#include <wincon.h>

#include <reactos/appexecalias.h>

/* Process attribute naming the package a new process runs as */
#define LAUNCH_ATTRIBUTE_PACKAGE_FULL_NAME (8 | PROC_THREAD_ATTRIBUTE_INPUT)

LONG
WINAPI
LoadAppExecutionAliasInfoEx(
    _In_ PCWSTR Path,
    _In_opt_ HANDLE UserToken,
    _Outptr_ PAPPEXEC_ALIAS_INFO *Info);

VOID
WINAPI
FreeAppExecutionAliasInfoEx(
    _In_opt_ PAPPEXEC_ALIAS_INFO Info);

/* Starts the alias target with this process's command line and its package identity */
static
DWORD
LaunchTarget(
    _In_ PAPPEXEC_ALIAS_INFO Info,
    _Out_ PPROCESS_INFORMATION Process)
{
    STARTUPINFOEXW Startup;
    SIZE_T ListSize = 0;
    DWORD Error = ERROR_SUCCESS;

    ZeroMemory(&Startup, sizeof(Startup));
    GetStartupInfoW(&Startup.StartupInfo);
    Startup.StartupInfo.cb = sizeof(Startup);

    InitializeProcThreadAttributeList(NULL, 1, 0, &ListSize);
    Startup.lpAttributeList = malloc(ListSize);
    if (!Startup.lpAttributeList || !InitializeProcThreadAttributeList(Startup.lpAttributeList, 1, 0, &ListSize))
    {
        free(Startup.lpAttributeList);
        return ERROR_OUTOFMEMORY;
    }
    if (!UpdateProcThreadAttribute(Startup.lpAttributeList, 0, LAUNCH_ATTRIBUTE_PACKAGE_FULL_NAME,
                                   (PVOID)Info->PackageFullName, (wcslen(Info->PackageFullName) + 1) * sizeof(WCHAR),
                                   NULL, NULL))
    {
        Error = GetLastError();
    }
    else if (!CreateProcessAsUserW(Info->ActivationToken, Info->Executable, GetCommandLineW(), NULL, NULL, TRUE,
                                   EXTENDED_STARTUPINFO_PRESENT, NULL, NULL, &Startup.StartupInfo, Process))
    {
        Error = GetLastError();
    }
    DeleteProcThreadAttributeList(Startup.lpAttributeList);
    free(Startup.lpAttributeList);
    return Error;
}

int
wmain(
    _In_ int argc,
    _In_ WCHAR **argv)
{
    PAPPEXEC_ALIAS_INFO Info = NULL;
    PROCESS_INFORMATION Process;
    WCHAR Self[MAX_PATH];
    DWORD ExitCode = 1;
    DWORD Length;
    LONG Status;
    DWORD Error;

    UNREFERENCED_PARAMETER(argc);
    UNREFERENCED_PARAMETER(argv);

    Length = GetModuleFileNameW(NULL, Self, ARRAYSIZE(Self));
    if (!Length || Length >= ARRAYSIZE(Self))
        return ERROR_FILENAME_EXCED_RANGE;

    Status = LoadAppExecutionAliasInfoEx(Self, NULL, &Info);
    if (Status < 0 || !Info)
    {
        fwprintf(stderr, L"%ls is not a usable app execution alias (0x%08lx).\n", Self, Status);
        return ERROR_CANT_ACCESS_FILE;
    }
    if (!Info->ActivationToken)
    {
        fwprintf(stderr, L"%ls names an application that cannot start from the command line.\n", Self);
        FreeAppExecutionAliasInfoEx(Info);
        return ERROR_NOT_SUPPORTED;
    }

    Error = LaunchTarget(Info, &Process);
    if (Error != ERROR_SUCCESS)
    {
        fwprintf(stderr, L"Cannot start %ls (%lu).\n", Info->Executable, Error);
        FreeAppExecutionAliasInfoEx(Info);
        return Error;
    }
    FreeAppExecutionAliasInfoEx(Info);

    /* The application handles Ctrl+C on the shared console; this process just waits for it */
    SetConsoleCtrlHandler(NULL, TRUE);
    CloseHandle(Process.hThread);
    WaitForSingleObject(Process.hProcess, INFINITE);
    if (!GetExitCodeProcess(Process.hProcess, &ExitCode))
        ExitCode = GetLastError();
    CloseHandle(Process.hProcess);
    return (int)ExitCode;
}
