/*
 * PROJECT:     ReactOS Remote Desktop Services
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     TermService entry point
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "termsrv.h"

#define NDEBUG
#include <debug.h>

/* GLOBALS ******************************************************************/

static WCHAR TsServiceName[] = L"TermService";
static SERVICE_STATUS_HANDLE TsStatusHandle;
static SERVICE_STATUS TsStatus;
static PSVCHOST_GLOBAL_DATA TsSvchostGlobals;
HANDLE TsStopEvent;

/* FUNCTIONS ****************************************************************/

static
VOID
TsReportStatus(
    _In_ DWORD State,
    _In_ DWORD ExitCode)
{
    TsStatus.dwServiceType = SERVICE_WIN32_SHARE_PROCESS;
    TsStatus.dwCurrentState = State;
    TsStatus.dwWin32ExitCode = ExitCode;
    TsStatus.dwServiceSpecificExitCode = 0;
    TsStatus.dwCheckPoint = 0;
    TsStatus.dwControlsAccepted = (State == SERVICE_RUNNING) ? (SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN) : 0;
    TsStatus.dwWaitHint = (State == SERVICE_START_PENDING || State == SERVICE_STOP_PENDING) ? 30000 : 0;
    SetServiceStatus(TsStatusHandle, &TsStatus);
}

static
DWORD
WINAPI
TsControlHandler(
    _In_ DWORD Control,
    _In_ DWORD EventType,
    _In_opt_ PVOID EventData,
    _In_opt_ PVOID Context)
{
    UNREFERENCED_PARAMETER(EventType);
    UNREFERENCED_PARAMETER(EventData);
    UNREFERENCED_PARAMETER(Context);

    switch (Control)
    {
        case SERVICE_CONTROL_STOP:
        case SERVICE_CONTROL_SHUTDOWN:
            TsReportStatus(SERVICE_STOP_PENDING, NO_ERROR);
            SetEvent(TsStopEvent);
            return NO_ERROR;

        case SERVICE_CONTROL_INTERROGATE:
            SetServiceStatus(TsStatusHandle, &TsStatus);
            return NO_ERROR;

        default:
            return ERROR_CALL_NOT_IMPLEMENTED;
    }
}

/**
 * @brief
 * Starts the services remote connections need, RCDependentServices of
 * Terminal Server. A service that does not start only gets logged.
 */
VOID
TsStartDependentServices(VOID)
{
    WCHAR Names[512];
    DWORD Size = sizeof(Names) - sizeof(WCHAR), Type;
    SC_HANDLE Manager, Service;
    PWSTR Name;
    HKEY Key;
    LONG Error;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, TS_KEY_TERMINAL_SERVER, 0, KEY_QUERY_VALUE, &Key) != ERROR_SUCCESS)
        return;

    ZeroMemory(Names, sizeof(Names));
    Error = RegQueryValueExW(Key, L"RCDependentServices", NULL, &Type, (PBYTE)Names, &Size);
    RegCloseKey(Key);

    if (Error != ERROR_SUCCESS || Type != REG_MULTI_SZ)
        return;

    Manager = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    if (!Manager)
        return;

    for (Name = Names; *Name; Name += wcslen(Name) + 1)
    {
        Service = OpenServiceW(Manager, Name, SERVICE_START);
        if (!Service)
        {
            DPRINT1("termsrv: %S cannot be opened, %lu\n", Name, GetLastError());
            continue;
        }

        if (!StartServiceW(Service, 0, NULL) && GetLastError() != ERROR_SERVICE_ALREADY_RUNNING)
            DPRINT1("termsrv: %S did not start, %lu\n", Name, GetLastError());

        CloseServiceHandle(Service);
    }

    CloseServiceHandle(Manager);
}

extern "C"
VOID
WINAPI
ServiceMain(
    _In_ DWORD Argc,
    _In_ LPWSTR *Argv)
{
    WSADATA WsaData;
    BOOL WinsockStarted, ComStarted;
    HRESULT Result;

    UNREFERENCED_PARAMETER(Argc);
    UNREFERENCED_PARAMETER(Argv);

    TsStatusHandle = RegisterServiceCtrlHandlerExW(TsServiceName, TsControlHandler, NULL);
    if (!TsStatusHandle)
    {
        DPRINT1("termsrv: RegisterServiceCtrlHandlerExW failed, %lu\n", GetLastError());
        return;
    }

    TsReportStatus(SERVICE_START_PENDING, NO_ERROR);

    TsStopEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!TsStopEvent)
    {
        TsReportStatus(SERVICE_STOPPED, GetLastError());
        return;
    }

    WinsockStarted = WSAStartup(MAKEWORD(2, 2), &WsaData) == 0;
    TsRcmInitialize();
    TsDisplayMonitorInitialize();

    /* The session manager drives the connection manager over COM from here on */
    ComStarted = SUCCEEDED(CoInitializeEx(NULL, COINIT_MULTITHREADED | COINIT_DISABLE_OLE1DDE));

    Result = TsConMgrRegister();
    if (FAILED(Result))
    {
        DPRINT1("termsrv: the connection manager class did not register, 0x%08lx\n", Result);
        if (ComStarted)
            CoUninitialize();
        TsDisplayMonitorShutdown();
        TsRcmUninitialize();
        if (WinsockStarted)
            WSACleanup();
        CloseHandle(TsStopEvent);
        TsReportStatus(SERVICE_STOPPED, ERROR_SERVICE_SPECIFIC_ERROR);
        return;
    }

    TsReportStatus(SERVICE_RUNNING, NO_ERROR);
    DPRINT1("termsrv: running\n");

    WaitForSingleObject(TsStopEvent, INFINITE);

    TsConMgrRevoke();
    TsDisplayMonitorShutdown();

    if (ComStarted)
        CoUninitialize();
    TsRcmUninitialize();
    if (WinsockStarted)
        WSACleanup();

    CloseHandle(TsStopEvent);
    TsStopEvent = NULL;
    TsReportStatus(SERVICE_STOPPED, NO_ERROR);
}

extern "C"
VOID
WINAPI
SvchostPushServiceGlobals(
    _In_ PSVCHOST_GLOBAL_DATA Globals)
{
    TsSvchostGlobals = Globals;
}

extern "C"
BOOL
WINAPI
DllMain(
    _In_ HINSTANCE Instance,
    _In_ DWORD Reason,
    _In_opt_ PVOID Reserved)
{
    UNREFERENCED_PARAMETER(Reserved);

    if (Reason == DLL_PROCESS_ATTACH)
        DisableThreadLibraryCalls(Instance);

    return TRUE;
}
