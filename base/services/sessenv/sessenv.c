/*
 * PROJECT:     ReactOS Remote Desktop Services
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     SessionEnv entry point
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "sessenv.h"

#define NDEBUG
#include <debug.h>

/* GLOBALS ******************************************************************/

static WCHAR SeServiceName[] = L"SessionEnv";
static SERVICE_STATUS_HANDLE SeStatusHandle;
static SERVICE_STATUS SeStatus;
static PSVCHOST_GLOBAL_DATA SeSvchostGlobals;
static HANDLE SeStopEvent;

/* FUNCTIONS ****************************************************************/

static
VOID
SeReportStatus(
    _In_ DWORD State,
    _In_ DWORD ExitCode)
{
    SeStatus.dwServiceType = SERVICE_WIN32_SHARE_PROCESS;
    SeStatus.dwCurrentState = State;
    SeStatus.dwWin32ExitCode = ExitCode;
    SeStatus.dwServiceSpecificExitCode = 0;
    SeStatus.dwCheckPoint = 0;
    SeStatus.dwControlsAccepted = (State == SERVICE_RUNNING) ? (SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN) : 0;
    SeStatus.dwWaitHint = (State == SERVICE_START_PENDING || State == SERVICE_STOP_PENDING) ? 30000 : 0;
    SetServiceStatus(SeStatusHandle, &SeStatus);
}

static
DWORD
WINAPI
SeControlHandler(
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
            SeReportStatus(SERVICE_STOP_PENDING, NO_ERROR);
            SetEvent(SeStopEvent);
            return NO_ERROR;

        case SERVICE_CONTROL_INTERROGATE:
            SetServiceStatus(SeStatusHandle, &SeStatus);
            return NO_ERROR;

        default:
            return ERROR_CALL_NOT_IMPLEMENTED;
    }
}

VOID
WINAPI
ServiceMain(
    _In_ DWORD Argc,
    _In_ LPWSTR *Argv)
{
    DWORD Error;

    UNREFERENCED_PARAMETER(Argc);
    UNREFERENCED_PARAMETER(Argv);

    SeStatusHandle = RegisterServiceCtrlHandlerExW(SeServiceName, SeControlHandler, NULL);
    if (!SeStatusHandle)
        return;

    SeReportStatus(SERVICE_START_PENDING, NO_ERROR);

    SeStopEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!SeStopEvent)
    {
        SeReportStatus(SERVICE_STOPPED, GetLastError());
        return;
    }

    Error = SeCertManagerStart(SeStopEvent);
    if (Error != ERROR_SUCCESS)
    {
        DPRINT1("SessEnv: the certificate manager did not start, %lu\n", Error);
        CloseHandle(SeStopEvent);
        SeReportStatus(SERVICE_STOPPED, Error);
        return;
    }

    SeReportStatus(SERVICE_RUNNING, NO_ERROR);

    WaitForSingleObject(SeStopEvent, INFINITE);

    SeCertManagerStop();
    CloseHandle(SeStopEvent);
    SeReportStatus(SERVICE_STOPPED, NO_ERROR);
}

VOID
WINAPI
SvchostPushServiceGlobals(
    _In_ PSVCHOST_GLOBAL_DATA Globals)
{
    SeSvchostGlobals = Globals;
}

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
