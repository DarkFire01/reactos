/*
 * PROJECT:     ReactOS CNG Key Isolation Service
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Service entry, RPC endpoint setup and DLL entry
 * COPYRIGHT:   Copyright 2026 ReactOS Team
 */

#include "keyiso.h"

WINE_DEFAULT_DEBUG_CHANNEL(keyiso);

/* Everyone and restricted code may call, admins and owner rights get full access, app containers read only */
static const WCHAR KipEndpointSddl[] =
    L"D:(A;;GRGWGX;;;WD)(A;;GRGWGX;;;RC)(A;;GA;;;BA)(A;;GA;;;OW)(A;;GR;;;AC)"
    L"(A;;GR;;;S-1-15-3-1024-3203351429-2120443784-2872670797-1918958302-2829055647-4275794519-765664414-2751773334)";

RTL_CRITICAL_SECTION KipResourceLock;

static BOOLEAN KipResourceLockReady;
static SERVICE_STATUS_HANDLE KipStatusHandle;
static SERVICE_STATUS KipStatus;
static RPC_BINDING_VECTOR *KipBindings;

/** Service instance state handed back to the host through the stop block. */
typedef struct _KIP_SERVICE_STATE
{
    HANDLE StopEvent;
} KIP_SERVICE_STATE, *PKIP_SERVICE_STATE;

static
HRESULT
KipLastErrorResult(VOID)
{
    DWORD Error = GetLastError();

    return ((LONG)Error > 0) ? HRESULT_FROM_WIN32(Error) : (HRESULT)Error;
}

static
HRESULT
KipRpcResult(
    _In_ RPC_STATUS Status)
{
    return (HRESULT)(Status | 0x80010000);
}

/* RPC SETUP ****************************************************************/

/**
 * @brief Opens the ncalrpc endpoint, registers the interface and publishes it
 * in the endpoint mapper under the "KeyIso" annotation.
 */
static
HRESULT
KipEnableRpcInterface(VOID)
{
    PSECURITY_DESCRIPTOR Descriptor = NULL;
    RPC_BINDING_VECTOR *Bindings = NULL;
    BOOLEAN Registered = FALSE;
    RPC_STATUS RpcStatus;
    HRESULT Result = S_OK;

    RtlEnterCriticalSection(&KipResourceLock);

    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(KipEndpointSddl,
                                                              SDDL_REVISION_1,
                                                              &Descriptor,
                                                              NULL))
    {
        Result = KipLastErrorResult();
        goto Done;
    }

    RpcStatus = RpcServerUseProtseqW((RPC_WSTR)L"ncalrpc", RPC_C_PROTSEQ_MAX_REQS_DEFAULT, Descriptor);
    if (RpcStatus != RPC_S_OK)
    {
        Result = KipRpcResult(RpcStatus);
        goto Done;
    }

    /* Clients fall back to this name when the endpoint mapper cannot resolve the interface */
    RpcStatus = RpcServerUseProtseqEpW((RPC_WSTR)L"ncalrpc",
                                       RPC_C_PROTSEQ_MAX_REQS_DEFAULT,
                                       (RPC_WSTR)KIP_FIXED_ENDPOINT,
                                       Descriptor);
    if (RpcStatus != RPC_S_OK && RpcStatus != RPC_S_DUPLICATE_ENDPOINT)
        WARN("Fixed KeyIso endpoint unavailable, status %lu\n", RpcStatus);

    RpcStatus = RpcServerInqBindings(&Bindings);
    if (RpcStatus != RPC_S_OK)
    {
        Result = KipRpcResult(RpcStatus);
        goto Done;
    }

    RpcStatus = RpcServerRegisterIf3(KeyIso_v2_0_s_ifspec,
                                     NULL,
                                     NULL,
                                     RPC_IF_AUTOLISTEN | RPC_IF_ALLOW_SECURE_ONLY | RPC_IF_ALLOW_LOCAL_ONLY,
                                     RPC_C_LISTEN_MAX_CALLS_DEFAULT,
                                     0,
                                     NULL,
                                     Descriptor);
    if (RpcStatus != RPC_S_OK)
    {
        Result = KipRpcResult(RpcStatus);
        goto Done;
    }
    Registered = TRUE;

    RpcStatus = RpcEpRegisterW(KeyIso_v2_0_s_ifspec, Bindings, NULL, (RPC_WSTR)L"KeyIso");
    if (RpcStatus != RPC_S_OK)
    {
        Result = KipRpcResult(RpcStatus);
        goto Done;
    }

    KipBindings = Bindings;
    Bindings = NULL;

Done:
    if (Descriptor)
        LocalFree(Descriptor);

    if (FAILED(Result))
    {
        ERR("KeyIso RPC setup failed, 0x%08lx\n", Result);
        if (Registered)
            RpcServerUnregisterIfEx(KeyIso_v2_0_s_ifspec, NULL, TRUE);
        if (Bindings)
            RpcBindingVectorFree(&Bindings);
    }

    RtlLeaveCriticalSection(&KipResourceLock);
    return Result;
}

/**
 * @brief Withdraws the interface and destroys every client context.
 */
static
VOID
KipDisableRpcInterface(VOID)
{
    RtlEnterCriticalSection(&KipResourceLock);
    if (KipBindings)
    {
        RpcEpUnregister(KeyIso_v2_0_s_ifspec, KipBindings, NULL);
        RpcBindingVectorFree(&KipBindings);
        KipBindings = NULL;
        RpcServerUnregisterIfEx(KeyIso_v2_0_s_ifspec, NULL, TRUE);
    }
    RtlLeaveCriticalSection(&KipResourceLock);

    KipRundownAllContexts();
}

/* SERVICE ******************************************************************/

static
DWORD
WINAPI
KipServiceCtrlHandler(
    _In_ DWORD Control,
    _In_ DWORD EventType,
    _In_opt_ LPVOID EventData,
    _In_opt_ LPVOID Context)
{
    UNREFERENCED_PARAMETER(EventType);
    UNREFERENCED_PARAMETER(EventData);

    if (Control != SERVICE_CONTROL_STOP)
        return ERROR_CALL_NOT_IMPLEMENTED;

    KipStatus.dwCurrentState = SERVICE_STOP_PENDING;
    KipStatus.dwCheckPoint = 0;
    KipStatus.dwWaitHint = 0;
    SetServiceStatus(KipStatusHandle, &KipStatus);

    /* The host waits on this event and then calls the stop callback */
    if (Context)
        SetEvent(Context);

    return NO_ERROR;
}

/**
 * @brief Runs once the host saw the stop event: closes the endpoint and reports stopped.
 */
static
VOID
NTAPI
KipStopCallback(
    _In_ PVOID Context)
{
    PKIP_SERVICE_STATE State = Context;

    CloseHandle(State->StopEvent);
    KipDisableRpcInterface();

    KipStatus.dwCurrentState = SERVICE_STOPPED;
    KipStatus.dwCheckPoint = 0;
    KipStatus.dwWaitHint = 0;
    SetServiceStatus(KipStatusHandle, &KipStatus);

    LocalFree(State);
}

/**
 * @brief Starts the key isolation service inside the LSA process.
 *
 * @param[in] ArgCount  Service argument count.
 * @param[in] Args      Service arguments.
 * @param[out] StopContext  Receives the stop event and the callback the host
 *                          must run once that event is signaled.
 */
HRESULT
WINAPI
KeyIsoServiceMain(
    _In_ DWORD ArgCount,
    _In_reads_opt_(ArgCount) LPWSTR *Args,
    _Out_ PKEYISO_STOP_CONTEXT StopContext)
{
    PKIP_SERVICE_STATE State;
    HRESULT Result;

    UNREFERENCED_PARAMETER(ArgCount);
    UNREFERENCED_PARAMETER(Args);

    KipStatus.dwServiceType = SERVICE_WIN32_SHARE_PROCESS;
    KipStatus.dwCurrentState = SERVICE_START_PENDING;
    KipStatus.dwControlsAccepted = SERVICE_ACCEPT_STOP;
    KipStatus.dwWin32ExitCode = NO_ERROR;
    KipStatus.dwServiceSpecificExitCode = 0;
    KipStatus.dwCheckPoint = 0;
    KipStatus.dwWaitHint = 0;

    State = LocalAlloc(LPTR, sizeof(*State));
    if (!State)
        return NTE_NO_MEMORY;

    State->StopEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!State->StopEvent)
    {
        Result = KipLastErrorResult();
        goto Fail;
    }

    KipStatusHandle = RegisterServiceCtrlHandlerExW(L"KeyIso", KipServiceCtrlHandler, State->StopEvent);
    if (!KipStatusHandle)
    {
        Result = KipLastErrorResult();
        goto Fail;
    }

    Result = KipEnableRpcInterface();
    if (FAILED(Result))
    {
        /* The host reports the stopped state */
        KipStatus.dwWin32ExitCode = Result;
        KipStatus.dwCurrentState = SERVICE_STOPPED;
        goto Fail;
    }

    StopContext->Callback = KipStopCallback;
    StopContext->StopEvent = State->StopEvent;
    StopContext->Context = State;

    KipStatus.dwCurrentState = SERVICE_RUNNING;
    KipStatus.dwControlsAccepted = SERVICE_ACCEPT_STOP;
    KipStatus.dwCheckPoint = 0;
    KipStatus.dwWaitHint = 0;
    if (!SetServiceStatus(KipStatusHandle, &KipStatus))
        KipDisableRpcInterface();

    return Result;

Fail:
    if (State->StopEvent)
        CloseHandle(State->StopEvent);
    LocalFree(State);
    return Result;
}

/**
 * @brief Passes the audit function table on to the software key storage provider.
 */
NTSTATUS
WINAPI
KeyIsoSetAuditingInterface(
    _In_ PVOID AuditFunctions)
{
    typedef NTSTATUS (WINAPI *PKIP_SET_AUDITING)(PVOID);
    PKIP_SET_AUDITING SetAuditing;
    HMODULE Provider;

    /* The reference is kept, the provider stays loaded like a forwarded import */
    Provider = LoadLibraryW(L"ncryptprov.dll");
    if (!Provider)
        return STATUS_DLL_NOT_FOUND;

    SetAuditing = (PKIP_SET_AUDITING)GetProcAddress(Provider, "SetAuditingInterface");
    if (!SetAuditing)
        return STATUS_ENTRYPOINT_NOT_FOUND;

    return SetAuditing(AuditFunctions);
}

/* DLL ENTRY ****************************************************************/

static
VOID
KipUninitialize(VOID)
{
    KipUninitializeLoader();

    if (KipResourceLockReady)
    {
        RtlDeleteCriticalSection(&KipResourceLock);
        KipResourceLockReady = FALSE;
    }
}

BOOL
WINAPI
DllMain(
    _In_ HINSTANCE Instance,
    _In_ DWORD Reason,
    _In_opt_ LPVOID Reserved)
{
    UNREFERENCED_PARAMETER(Reserved);

    if (Reason == DLL_PROCESS_ATTACH)
    {
        DisableThreadLibraryCalls(Instance);

        if (!NT_SUCCESS(RtlInitializeCriticalSection(&KipResourceLock)))
        {
            SetLastError(ERROR_INTERNAL_ERROR);
            return FALSE;
        }
        KipResourceLockReady = TRUE;

        if (!NT_SUCCESS(KipInitializeLoader()))
        {
            KipUninitialize();
            SetLastError(ERROR_INTERNAL_ERROR);
            return FALSE;
        }
    }
    else if (Reason == DLL_PROCESS_DETACH)
    {
        KipUninitialize();
    }

    return TRUE;
}
