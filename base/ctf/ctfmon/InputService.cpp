/*
 * PROJECT:     ReactOS CTF Monitor
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Hosting the text input service in the user session
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "precomp.h"
#include "InputService.h"

typedef HRESULT (WINAPI *FN_InitializeService)(DWORD, PCWSTR *);
typedef HRESULT (WINAPI *FN_UninitializeService)(VOID);

/* The thread exits with this when the service could not be loaded, so it is not restarted */
#define INPUT_SERVICE_LOAD_FAILED 1

static VOID
GetShutdownEventName(
    _Out_writes_(cchName) PWSTR pszName,
    _In_ SIZE_T cchName)
{
    StringCchPrintfW(pszName, cchName, L"Local\\IshShutdown%08x", GetCurrentProcessId());
}

static HMODULE
LoadInputServiceLibrary(VOID)
{
    WCHAR szPath[MAX_PATH];
    UINT cch = GetSystemDirectoryW(szPath, _countof(szPath));

    if (!cch || cch >= _countof(szPath))
        return NULL;
    if (FAILED(StringCchCatW(szPath, _countof(szPath), L"\\InputService.dll")))
        return NULL;
    return LoadLibraryW(szPath);
}

/* Runs the service until something signals the shutdown event of this process */
static DWORD WINAPI
InputServiceThreadProc(
    _In_ PVOID pParameter)
{
    WCHAR szEvent[26];
    WCHAR szFlags[24];
    PCWSTR apszArgs[2];
    FN_InitializeService fnInitialize;
    FN_UninitializeService fnUninitialize;
    HMODULE hService;
    HANDLE hShutdown;
    DWORD dwResult = INPUT_SERVICE_LOAD_FAILED;

    GetShutdownEventName(szEvent, _countof(szEvent));
    hShutdown = CreateEventW(NULL, FALSE, FALSE, szEvent);
    if (!hShutdown)
        return dwResult;

    hService = LoadInputServiceLibrary();
    if (hService)
    {
        fnInitialize = (FN_InitializeService)GetProcAddress(hService, "InitializeService");
        fnUninitialize = (FN_UninitializeService)GetProcAddress(hService, "UninitializeService");
        if (fnInitialize && fnUninitialize)
        {
            StringCchPrintfW(szFlags, _countof(szFlags), L"SystemFlags:%08x", PtrToUlong(pParameter));
            apszArgs[0] = L"InputService";
            apszArgs[1] = szFlags;
            fnInitialize(_countof(apszArgs), apszArgs);

            WaitForSingleObject(hShutdown, INFINITE);
            fnUninitialize();
            dwResult = 0;
        }
        FreeLibrary(hService);
    }

    CloseHandle(hShutdown);
    return dwResult;
}

/* HKLM\Software\Microsoft\Input picks whether the service runs and whether it serves components too */
DWORD
GetInputServiceFlags(VOID)
{
    DWORD dwFlags = 0;
    DWORD dwValue;
    DWORD cbValue;
    HKEY hKey;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"Software\\Microsoft\\Input", 0, KEY_READ, &hKey) != ERROR_SUCCESS)
        return 0;

    dwValue = 0;
    cbValue = sizeof(dwValue);
    if (RegQueryValueExW(hKey, L"InputServiceEnabled", NULL, NULL, (LPBYTE)&dwValue, &cbValue) == ERROR_SUCCESS && dwValue)
    {
        dwFlags = 0x300;

        dwValue = 0;
        cbValue = sizeof(dwValue);
        if (RegQueryValueExW(hKey, L"InputServiceEnabledForCCI", NULL, NULL, (LPBYTE)&dwValue, &cbValue) == ERROR_SUCCESS &&
            dwValue)
        {
            dwFlags |= 0x400;
        }
    }

    RegCloseKey(hKey);
    return dwFlags;
}

HANDLE
StartInputService(
    _In_ DWORD dwFlags)
{
    return CreateThread(NULL, 0, InputServiceThreadProc, ULongToPtr(dwFlags), 0, NULL);
}

BOOL
InputServiceFailed(
    _In_ HANDLE hThread)
{
    DWORD dwExitCode = 0;

    return GetExitCodeThread(hThread, &dwExitCode) && dwExitCode == INPUT_SERVICE_LOAD_FAILED;
}

/* A thread that never made the event cannot be waiting on it, so it is terminated instead */
VOID
StopInputService(
    _In_opt_ HANDLE hThread)
{
    WCHAR szEvent[26];
    HANDLE hShutdown;

    if (!hThread)
        return;

    GetShutdownEventName(szEvent, _countof(szEvent));
    hShutdown = CreateEventW(NULL, FALSE, FALSE, szEvent);
    if (GetLastError() != ERROR_ALREADY_EXISTS)
        TerminateThread(hThread, 1);
    if (hShutdown)
        SetEvent(hShutdown);
    WaitForSingleObject(hThread, INFINITE);
    if (hShutdown)
        CloseHandle(hShutdown);
    CloseHandle(hThread);
}
