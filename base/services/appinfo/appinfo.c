/*
 * PROJECT:     ReactOS Application Information Service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Service entry and RPC server setup
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/* INCLUDES *****************************************************************/

#include "precomp.h"

WINE_DEFAULT_DEBUG_CHANNEL(appinfo);

/* GLOBALS ******************************************************************/

PSVCHOST_GLOBAL_DATA AiServiceGlobals;

static SERVICE_STATUS_HANDLE AiStatusHandle;
static SERVICE_STATUS AiStatus;
static BOOL AiRpcRegistered;

/* FUNCTIONS ****************************************************************/

void __RPC_FAR * __RPC_USER
midl_user_allocate(SIZE_T Length)
{
    return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Length);
}

void __RPC_USER
midl_user_free(void __RPC_FAR *Buffer)
{
    HeapFree(GetProcessHeap(), 0, Buffer);
}

/**
 * @brief Listens for RAiLaunchAdminProcess on a dynamic ncalrpc endpoint known to the endpoint mapper.
 */
DWORD
AiStartRpcServer(VOID)
{
    RPC_BINDING_VECTOR *Bindings = NULL;
    RPC_STATUS Status;

    Status = RpcServerUseProtseqW((RPC_WSTR)L"ncalrpc", RPC_C_PROTSEQ_MAX_REQS_DEFAULT, NULL);
    if (Status != RPC_S_OK && Status != RPC_S_DUPLICATE_ENDPOINT)
        return Status;

    Status = RpcServerInqBindings(&Bindings);
    if (Status != RPC_S_OK)
        return Status;

    Status = RpcServerRegisterIfEx(IAppInfoLaunch_v1_0_s_ifspec,
                                   NULL,
                                   NULL,
                                   RPC_IF_AUTOLISTEN | RPC_IF_ALLOW_SECURE_ONLY | RPC_IF_ALLOW_LOCAL_ONLY,
                                   RPC_C_LISTEN_MAX_CALLS_DEFAULT,
                                   NULL);
    if (Status == RPC_S_OK)
    {
        Status = RpcEpRegisterW(IAppInfoLaunch_v1_0_s_ifspec, Bindings, NULL, (RPC_WSTR)L"AppInfo");
        if (Status != RPC_S_OK)
            RpcServerUnregisterIf(IAppInfoLaunch_v1_0_s_ifspec, NULL, TRUE);
        else
            AiRpcRegistered = TRUE;
    }

    RpcBindingVectorFree(&Bindings);
    return Status;
}

VOID
AiStopRpcServer(VOID)
{
    RPC_BINDING_VECTOR *Bindings = NULL;

    if (!AiRpcRegistered)
        return;

    if (RpcServerInqBindings(&Bindings) == RPC_S_OK)
    {
        RpcEpUnregister(IAppInfoLaunch_v1_0_s_ifspec, Bindings, NULL);
        RpcBindingVectorFree(&Bindings);
    }

    RpcServerUnregisterIf(IAppInfoLaunch_v1_0_s_ifspec, NULL, TRUE);
    AiRpcRegistered = FALSE;
}

static
VOID
AiSetState(
    _In_ DWORD State)
{
    AiStatus.dwServiceType = SERVICE_WIN32_SHARE_PROCESS;
    AiStatus.dwCurrentState = State;
    AiStatus.dwControlsAccepted = (State == SERVICE_RUNNING) ?
                                  (SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN) : 0;
    AiStatus.dwWin32ExitCode = 0;
    AiStatus.dwServiceSpecificExitCode = 0;
    AiStatus.dwCheckPoint = 0;
    AiStatus.dwWaitHint = (State == SERVICE_START_PENDING || State == SERVICE_STOP_PENDING) ? 10000 : 0;

    SetServiceStatus(AiStatusHandle, &AiStatus);
}

static
DWORD
WINAPI
AiControlHandler(
    _In_ DWORD Control,
    _In_ DWORD EventType,
    _In_ LPVOID EventData,
    _In_ LPVOID Context)
{
    UNREFERENCED_PARAMETER(EventType);
    UNREFERENCED_PARAMETER(EventData);
    UNREFERENCED_PARAMETER(Context);

    switch (Control)
    {
        case SERVICE_CONTROL_STOP:
        case SERVICE_CONTROL_SHUTDOWN:
            AiSetState(SERVICE_STOP_PENDING);
            AiStopRpcServer();
            AiSetState(SERVICE_STOPPED);
            return ERROR_SUCCESS;

        case SERVICE_CONTROL_INTERROGATE:
            SetServiceStatus(AiStatusHandle, &AiStatus);
            return ERROR_SUCCESS;

        default:
            return ERROR_CALL_NOT_IMPLEMENTED;
    }
}

VOID
WINAPI
SvchostPushServiceGlobals(
    _In_ PSVCHOST_GLOBAL_DATA Globals)
{
    AiServiceGlobals = Globals;
}

VOID
WINAPI
ServiceMain(
    _In_ DWORD ArgCount,
    _In_ LPWSTR *ArgVector)
{
    DWORD Error;

    UNREFERENCED_PARAMETER(ArgCount);
    UNREFERENCED_PARAMETER(ArgVector);

    AiStatusHandle = RegisterServiceCtrlHandlerExW(L"Appinfo", AiControlHandler, NULL);
    if (!AiStatusHandle)
    {
        ERR("RegisterServiceCtrlHandlerExW failed %lu\n", GetLastError());
        return;
    }

    AiSetState(SERVICE_START_PENDING);

    Error = AiStartRpcServer();
    if (Error != ERROR_SUCCESS)
    {
        ERR("RPC server failed to start %lu\n", Error);
        AiStatus.dwWin32ExitCode = Error;
        AiStatus.dwCurrentState = SERVICE_STOPPED;
        AiStatus.dwControlsAccepted = 0;
        SetServiceStatus(AiStatusHandle, &AiStatus);
        return;
    }

    AiSetState(SERVICE_RUNNING);
}

BOOL
WINAPI
DllMain(
    _In_ HINSTANCE Instance,
    _In_ DWORD Reason,
    _In_ PVOID Reserved)
{
    UNREFERENCED_PARAMETER(Reserved);

    if (Reason == DLL_PROCESS_ATTACH)
        DisableThreadLibraryCalls(Instance);

    return TRUE;
}

/* EOF */
