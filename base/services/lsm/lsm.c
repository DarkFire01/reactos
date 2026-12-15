/*
 * PROJECT:     ReactOS Local Session Manager
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Service entry point of the Local Session Manager
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "lsm.h"

#define NDEBUG
#include <debug.h>

/* GLOBALS ******************************************************************/

static WCHAR LsmServiceName[] = L"LSM";

static SERVICE_STATUS_HANDLE LsmStatusHandle;
static SERVICE_STATUS LsmStatus;
static HANDLE LsmReadyEvent;
static HANDLE LsmRcmReadyEvent;
HANDLE LsmStopEvent;
volatile BOOLEAN LsmShuttingDown;

/* FUNCTIONS ****************************************************************/

static
VOID
LsmReportStatus(
    _In_ DWORD State,
    _In_ DWORD ExitCode)
{
    LsmStatus.dwServiceType = SERVICE_WIN32_SHARE_PROCESS;
    LsmStatus.dwCurrentState = State;
    LsmStatus.dwWin32ExitCode = ExitCode;
    LsmStatus.dwServiceSpecificExitCode = 0;
    LsmStatus.dwCheckPoint = 0;

    /* The session manager cannot be stopped while sessions depend on it */
    LsmStatus.dwControlsAccepted = (State == SERVICE_RUNNING) ? SERVICE_ACCEPT_SHUTDOWN : 0;
    LsmStatus.dwWaitHint = (State == SERVICE_START_PENDING || State == SERVICE_STOP_PENDING) ? 30000 : 0;

    SetServiceStatus(LsmStatusHandle, &LsmStatus);
}

static
DWORD
WINAPI
LsmControlHandler(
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
        case SERVICE_CONTROL_SHUTDOWN:
            DPRINT1("LSM: shutdown requested\n");
            LsmShuttingDown = TRUE;
            LsmReportStatus(SERVICE_STOP_PENDING, NO_ERROR);
            SetEvent(LsmStopEvent);
            return NO_ERROR;

        case SERVICE_CONTROL_INTERROGATE:
            SetServiceStatus(LsmStatusHandle, &LsmStatus);
            return NO_ERROR;

        default:
            return ERROR_CALL_NOT_IMPLEMENTED;
    }
}

/**
 * @brief
 * Signals the event the subsystem of every session waits on before it
 * connects to the session manager port. Session 0 csrss normally creates
 * it, the service creates it itself when that has not happened.
 */
static
VOID
LsmSignalReady(VOID)
{
    PSECURITY_DESCRIPTOR Descriptor = NULL;
    SECURITY_ATTRIBUTES Attributes;

    LsmReadyEvent = OpenEventW(EVENT_MODIFY_STATE, FALSE, LSM_READY_EVENT_NAME);
    if (!LsmReadyEvent)
    {
        if (ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:(A;;GA;;;SY)(A;;GA;;;BA)(A;;0x00100000;;;WD)",
                                                                 SDDL_REVISION_1,
                                                                 &Descriptor,
                                                                 NULL))
        {
            Attributes.nLength = sizeof(Attributes);
            Attributes.lpSecurityDescriptor = Descriptor;
            Attributes.bInheritHandle = FALSE;
        }

        LsmReadyEvent = CreateEventW(Descriptor ? &Attributes : NULL, TRUE, FALSE, LSM_READY_EVENT_NAME);
        if (Descriptor)
            LocalFree(Descriptor);
    }

    if (!LsmReadyEvent)
    {
        DPRINT1("LSM: the ready event could not be opened or created, %lu\n", GetLastError());
        return;
    }

    SetEvent(LsmReadyEvent);
    DPRINT1("LSM: ready\n");
}

/**
 * @brief
 * Creates the event TermService sets once its listeners are up. SYSTEM and
 * NetworkService may set it, everybody may wait on it.
 */
static
VOID
LsmCreateRcmReadyEvent(VOID)
{
    PSECURITY_DESCRIPTOR Descriptor = NULL;
    SECURITY_ATTRIBUTES Attributes;

    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:(A;;0x100002;;;SY)(A;;0x100002;;;NS)(A;;0x100000;;;WD)",
                                                              SDDL_REVISION_1,
                                                              &Descriptor,
                                                              NULL))
    {
        DPRINT1("LSM: the security of the RCM ready event could not be built, %lu\n", GetLastError());
        return;
    }

    Attributes.nLength = sizeof(Attributes);
    Attributes.lpSecurityDescriptor = Descriptor;
    Attributes.bInheritHandle = FALSE;

    LsmRcmReadyEvent = CreateEventW(&Attributes, TRUE, FALSE, L"Global\\RCMReadyEvent");
    if (!LsmRcmReadyEvent)
        DPRINT1("LSM: the RCM ready event could not be created, %lu\n", GetLastError());

    LocalFree(Descriptor);
}

VOID
WINAPI
ServiceMain(
    _In_ DWORD Argc,
    _In_ LPWSTR *Argv)
{
    NTSTATUS Status;
    DWORD Error;

    UNREFERENCED_PARAMETER(Argc);
    UNREFERENCED_PARAMETER(Argv);

    LsmStatusHandle = RegisterServiceCtrlHandlerExW(LsmServiceName, LsmControlHandler, NULL);
    if (!LsmStatusHandle)
    {
        DPRINT1("LSM: RegisterServiceCtrlHandlerExW failed, %lu\n", GetLastError());
        return;
    }

    LsmReportStatus(SERVICE_START_PENDING, NO_ERROR);

    LsmStopEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!LsmStopEvent)
    {
        LsmReportStatus(SERVICE_STOPPED, GetLastError());
        return;
    }

    LsmCreateRcmReadyEvent();

    Status = LsmCsrInitialize();
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("LSM: the session manager port could not be set up, 0x%08lx\n", Status);
        LsmReportStatus(SERVICE_STOPPED, RtlNtStatusToDosError(Status));
        CloseHandle(LsmStopEvent);
        return;
    }

    Status = LsmSessionInitialize();
    if (!NT_SUCCESS(Status))
        DPRINT1("LSM: adopting the initial sessions failed, 0x%08lx\n", Status);

    /* Starts TermService over COM once remote connections are allowed */
    Error = LsmPolicyMonitorStart();
    if (Error != NO_ERROR)
        DPRINT1("LSM: the policy monitor did not start, %lu\n", Error);

    Error = LsmRpcStart();
    if (Error != NO_ERROR)
    {
        DPRINT1("LSM: the RPC interfaces could not be registered, %lu\n", Error);
        LsmPolicyMonitorStop();
        LsmSessionShutdown();
        LsmCsrShutdown();
        LsmReportStatus(SERVICE_STOPPED, Error);
        CloseHandle(LsmStopEvent);
        return;
    }

    LsmSignalReady();
    LsmReportStatus(SERVICE_RUNNING, NO_ERROR);

    WaitForSingleObject(LsmStopEvent, INFINITE);

    LsmPolicyMonitorStop();
    LsmRpcStop();
    LsmSessionShutdown();
    LsmCsrShutdown();

    if (LsmReadyEvent)
    {
        ResetEvent(LsmReadyEvent);
        CloseHandle(LsmReadyEvent);
    }
    if (LsmRcmReadyEvent)
        CloseHandle(LsmRcmReadyEvent);

    CloseHandle(LsmStopEvent);

    LsmReportStatus(SERVICE_STOPPED, NO_ERROR);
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
