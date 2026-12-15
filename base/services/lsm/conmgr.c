/*
 * PROJECT:     ReactOS Local Session Manager
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Session manager COM objects and the connection manager of TermService
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "lsm.h"

#include <olectl.h>

#define NDEBUG
#include <debug.h>

/* Connection managers that may follow session events at the same time */
#define LSM_MAX_SINKS               4

/* A connection waits this long at most for its session to come up */
#define LSM_TERMINAL_CREATE_TIMEOUT 120000

#ifndef COM_RIGHTS_EXECUTE
#define COM_RIGHTS_EXECUTE          1
#endif

/* DelayConMgrTimeout is in minutes and capped here */
#define LSM_MAX_START_DELAY         10

/* How long the policy monitor waits when it cannot follow TermService */
#define LSM_SERVICE_POLL_TIMEOUT    600000

/* Group policy publishes a refresh of the machine policy to this state name */
#define LSM_WNF_GROUP_POLICY_LOW    0xA3BC0875
#define LSM_WNF_GROUP_POLICY_HIGH   0x0D891E2A

/* What the policy monitor waits on, the index is what Start learns changed */
typedef enum _LSM_POLICY_EVENT
{
    LsmPolicyServerKey = 0,
    LsmPolicyGroupPolicy,
    LsmPolicyFips,
    LsmPolicyWinStations,
    LsmPolicyCluster,
    LsmPolicySetup,
    LsmPolicyStop,
    LsmPolicyEventCount
} LSM_POLICY_EVENT;

/* One session handed to the connection manager */
typedef struct _LSM_COM_SESSION
{
    ILsmSession Iface;
    LONG Ref;
    ULONG SessionId;
} LSM_COM_SESSION, *PLSM_COM_SESSION;

typedef struct _LSM_SINK
{
    ILsmNotifySink *Sink;
    ULONG Cookie;
} LSM_SINK, *PLSM_SINK;

/* GLOBALS ******************************************************************/

static const ILsmSessionVtbl LsmComSessionVtbl;
static const ILsmSessionManagerVtbl LsmSessionManagerVtbl;

static ILsmSessionManager LsmSessionManager = {&LsmSessionManagerVtbl};

static CRITICAL_SECTION LsmSinkLock;
static LSM_SINK LsmSinks[LSM_MAX_SINKS];
static ULONG LsmLastCookie;

static HANDLE LsmPolicyThread;
static HANDLE LsmPolicyEvents[LsmPolicyEventCount];
static HKEY LsmPolicyKeys[LsmPolicyStop];
static PVOID LsmGroupPolicySubscription;

/* The process of TermService while it runs, signaled when it ends */
static HANDLE LsmTermServiceProcess;

/* The connection manager of TermService, NULL until it is started */
static IRcmConnectionManager *LsmConnectionManager;

/* Caller checks ************************************************************/

static
BOOLEAN
LsmTokenMayManage(VOID)
{
    BYTE Buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    PTOKEN_USER User = (PTOKEN_USER)Buffer;
    BOOLEAN Allowed = FALSE;
    HANDLE Token;
    DWORD Length;

    if (!OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &Token))
        return FALSE;

    if (GetTokenInformation(Token, TokenUser, User, sizeof(Buffer), &Length))
    {
        Allowed = IsWellKnownSid(User->User.Sid, WinLocalSystemSid) ||
                  IsWellKnownSid(User->User.Sid, WinNetworkServiceSid);
    }

    CloseHandle(Token);
    return Allowed;
}

/**
 * @brief
 * TermService runs as NetworkService, a SYSTEM caller is let in as well.
 * A call from this process itself has no client to look at.
 */
BOOLEAN
LsmComCallerAllowed(VOID)
{
    BOOLEAN Allowed;

    if (SUCCEEDED(CoImpersonateClient()))
    {
        Allowed = LsmTokenMayManage();
        CoRevertToSelf();
        return Allowed;
    }

    if (!I_RpcGetCurrentCallHandle())
        return TRUE;

    if (RpcImpersonateClient(NULL) != RPC_S_OK)
        return FALSE;

    Allowed = LsmTokenMayManage();
    RpcRevertToSelf();
    return Allowed;
}

/* ILsmSession **************************************************************/

static
HRESULT
LsmWrapSession(
    _In_ ULONG SessionId,
    _Out_ ILsmSession **Session)
{
    PLSM_COM_SESSION Object;

    *Session = NULL;

    Object = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Object));
    if (!Object)
        return E_OUTOFMEMORY;

    Object->Iface.lpVtbl = &LsmComSessionVtbl;
    Object->Ref = 1;
    Object->SessionId = SessionId;

    *Session = &Object->Iface;
    return S_OK;
}

static
PLSM_COM_SESSION
LsmComSessionFromIface(
    _In_ ILsmSession *Iface)
{
    return CONTAINING_RECORD(Iface, LSM_COM_SESSION, Iface);
}

static
HRESULT
STDMETHODCALLTYPE
LsmComSession_QueryInterface(
    _In_ ILsmSession *This,
    _In_ REFIID Riid,
    _Out_ void **Object)
{
    if (!Object)
        return E_POINTER;

    if (IsEqualIID(Riid, &IID_IUnknown) || IsEqualIID(Riid, &IID_ILsmSession))
    {
        *Object = This;
        ILsmSession_AddRef(This);
        return S_OK;
    }

    *Object = NULL;
    return E_NOINTERFACE;
}

static
ULONG
STDMETHODCALLTYPE
LsmComSession_AddRef(
    _In_ ILsmSession *This)
{
    return InterlockedIncrement(&LsmComSessionFromIface(This)->Ref);
}

static
ULONG
STDMETHODCALLTYPE
LsmComSession_Release(
    _In_ ILsmSession *This)
{
    PLSM_COM_SESSION Object = LsmComSessionFromIface(This);
    ULONG Ref;

    Ref = InterlockedDecrement(&Object->Ref);
    if (!Ref)
        HeapFree(GetProcessHeap(), 0, Object);

    return Ref;
}

static
HRESULT
STDMETHODCALLTYPE
LsmComSession_GetId(
    _In_ ILsmSession *This,
    _Out_ LONG *SessionId)
{
    if (!SessionId)
        return E_POINTER;

    if (!LsmComCallerAllowed())
        return E_ACCESSDENIED;

    *SessionId = (LONG)LsmComSessionFromIface(This)->SessionId;
    return S_OK;
}

static
HRESULT
STDMETHODCALLTYPE
LsmComSession_GetActivityId(
    _In_ ILsmSession *This,
    _Out_ GUID *ActivityId)
{
    PLSM_SESSION Session;

    if (!ActivityId)
        return E_POINTER;

    RtlZeroMemory(ActivityId, sizeof(*ActivityId));

    if (!LsmComCallerAllowed())
        return E_ACCESSDENIED;

    Session = LsmFindSession(LsmComSessionFromIface(This)->SessionId);
    if (!Session)
        return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);

    *ActivityId = Session->ActivityId;
    LsmDereferenceSession(Session);
    return S_OK;
}

static
HRESULT
STDMETHODCALLTYPE
LsmComSession_ConnectToTerminal(
    _In_ ILsmSession *This,
    _In_ IRcmTerminal *Terminal)
{
    if (!LsmComCallerAllowed())
        return E_ACCESSDENIED;

    if (!Terminal)
        return E_INVALIDARG;

    return LsmConnectTerminal(LsmComSessionFromIface(This)->SessionId, Terminal);
}

static
HRESULT
STDMETHODCALLTYPE
LsmComSession_Disconnect(
    _In_ ILsmSession *This,
    _In_ ULONG Reason)
{
    if (!LsmComCallerAllowed())
        return E_ACCESSDENIED;

    return LsmDisconnectTerminal(LsmComSessionFromIface(This)->SessionId, Reason);
}

static
HRESULT
STDMETHODCALLTYPE
LsmComSession_Abandon(
    _In_ ILsmSession *This)
{
    if (!LsmComCallerAllowed())
        return E_ACCESSDENIED;

    return LsmAbandonTerminalSession(LsmComSessionFromIface(This)->SessionId);
}

static const ILsmSessionVtbl LsmComSessionVtbl =
{
    LsmComSession_QueryInterface,
    LsmComSession_AddRef,
    LsmComSession_Release,
    LsmComSession_GetId,
    LsmComSession_GetActivityId,
    LsmComSession_ConnectToTerminal,
    LsmComSession_Disconnect,
    LsmComSession_Abandon
};

/* ILsmSessionManager *******************************************************/

static
HRESULT
STDMETHODCALLTYPE
LsmManager_QueryInterface(
    _In_ ILsmSessionManager *This,
    _In_ REFIID Riid,
    _Out_ void **Object)
{
    if (!Object)
        return E_POINTER;

    if (IsEqualIID(Riid, &IID_IUnknown) || IsEqualIID(Riid, &IID_ILsmSessionManager))
    {
        *Object = This;
        return S_OK;
    }

    *Object = NULL;
    return E_NOINTERFACE;
}

static
ULONG
STDMETHODCALLTYPE
LsmManager_AddRef(
    _In_ ILsmSessionManager *This)
{
    UNREFERENCED_PARAMETER(This);
    return 2;
}

static
ULONG
STDMETHODCALLTYPE
LsmManager_Release(
    _In_ ILsmSessionManager *This)
{
    UNREFERENCED_PARAMETER(This);
    return 1;
}

static
HRESULT
STDMETHODCALLTYPE
LsmManager_CreateSession(
    _In_ ILsmSessionManager *This,
    _In_ const GUID *TerminalType,
    _In_ ULONG Timeout,
    _Out_ ILsmSession **Session)
{
    GUID ActivityId;
    ULONG NewId;
    HRESULT Result;

    UNREFERENCED_PARAMETER(This);
    UNREFERENCED_PARAMETER(TerminalType);

    if (!Session)
        return E_POINTER;

    *Session = NULL;

    if (!LsmComCallerAllowed())
        return E_ACCESSDENIED;

    if (!Timeout || Timeout > LSM_TERMINAL_CREATE_TIMEOUT)
        Timeout = LSM_TERMINAL_CREATE_TIMEOUT;

    Result = LsmCreateTerminalSession(Timeout, &NewId, &ActivityId);
    if (FAILED(Result))
    {
        DPRINT1("LSM: no session for the incoming connection, 0x%08lx\n", Result);
        return Result;
    }

    Result = LsmWrapSession(NewId, Session);
    if (FAILED(Result))
        LsmAbandonTerminalSession(NewId);

    return Result;
}

static
HRESULT
STDMETHODCALLTYPE
LsmManager_FindSessionById(
    _In_ ILsmSessionManager *This,
    _In_ LONG SessionId,
    _Out_ ILsmSession **Session)
{
    PLSM_SESSION Found;

    UNREFERENCED_PARAMETER(This);

    if (!Session)
        return E_POINTER;

    *Session = NULL;

    if (!LsmComCallerAllowed())
        return E_ACCESSDENIED;

    Found = LsmFindSession((ULONG)SessionId);
    if (!Found)
        return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
    LsmDereferenceSession(Found);

    return LsmWrapSession((ULONG)SessionId, Session);
}

static
HRESULT
STDMETHODCALLTYPE
LsmManager_FindUserSession(
    _In_ ILsmSessionManager *This,
    _In_ const WCHAR *UserName,
    _In_opt_ const WCHAR *Domain,
    _Out_ ILsmSession **Session)
{
    ULONG Found;
    HRESULT Result;

    UNREFERENCED_PARAMETER(This);

    if (!Session)
        return E_POINTER;

    *Session = NULL;

    if (!LsmComCallerAllowed())
        return E_ACCESSDENIED;

    Result = LsmFindUserSession(UserName, Domain, &Found);
    if (FAILED(Result))
        return Result;

    return LsmWrapSession(Found, Session);
}

static
HRESULT
STDMETHODCALLTYPE
LsmManager_Advise(
    _In_ ILsmSessionManager *This,
    _In_ ILsmNotifySink *Sink,
    _Out_ ULONG *Cookie)
{
    ULONG Index;

    UNREFERENCED_PARAMETER(This);

    if (!Cookie)
        return E_POINTER;

    *Cookie = 0;

    if (!LsmComCallerAllowed())
        return E_ACCESSDENIED;

    if (!Sink)
        return E_INVALIDARG;

    EnterCriticalSection(&LsmSinkLock);
    for (Index = 0; Index < LSM_MAX_SINKS; Index++)
    {
        if (!LsmSinks[Index].Sink)
        {
            ILsmNotifySink_AddRef(Sink);
            LsmSinks[Index].Sink = Sink;

            /* Zero is never a cookie */
            if (!++LsmLastCookie)
                ++LsmLastCookie;
            LsmSinks[Index].Cookie = LsmLastCookie;
            *Cookie = LsmLastCookie;
            break;
        }
    }
    LeaveCriticalSection(&LsmSinkLock);

    return *Cookie ? S_OK : CONNECT_E_ADVISELIMIT;
}

static
HRESULT
STDMETHODCALLTYPE
LsmManager_Unadvise(
    _In_ ILsmSessionManager *This,
    _In_ ULONG Cookie)
{
    ILsmNotifySink *Sink = NULL;
    ULONG Index;

    UNREFERENCED_PARAMETER(This);

    if (!LsmComCallerAllowed())
        return E_ACCESSDENIED;

    EnterCriticalSection(&LsmSinkLock);
    for (Index = 0; Index < LSM_MAX_SINKS; Index++)
    {
        if (LsmSinks[Index].Sink && LsmSinks[Index].Cookie == Cookie)
        {
            Sink = LsmSinks[Index].Sink;
            LsmSinks[Index].Sink = NULL;
            LsmSinks[Index].Cookie = 0;
            break;
        }
    }
    LeaveCriticalSection(&LsmSinkLock);

    if (!Sink)
        return CONNECT_E_NOCONNECTION;

    ILsmNotifySink_Release(Sink);
    return S_OK;
}

static const ILsmSessionManagerVtbl LsmSessionManagerVtbl =
{
    LsmManager_QueryInterface,
    LsmManager_AddRef,
    LsmManager_Release,
    LsmManager_CreateSession,
    LsmManager_FindSessionById,
    LsmManager_FindUserSession,
    LsmManager_Advise,
    LsmManager_Unadvise
};

/* Session events ***********************************************************/

/* A call failed because the process behind the proxy is gone */
static
BOOLEAN
LsmIsServerGone(
    _In_ HRESULT Result)
{
    return Result == RPC_E_DISCONNECTED ||
           Result == CO_E_OBJNOTCONNECTED ||
           Result == HRESULT_FROM_WIN32(RPC_S_SERVER_UNAVAILABLE) ||
           Result == HRESULT_FROM_WIN32(RPC_S_CALL_FAILED);
}

/* A sink whose connection manager went away is let go */
static
VOID
LsmDropSink(
    _In_ ILsmNotifySink *Sink)
{
    BOOLEAN Found = FALSE;
    ULONG Index;

    EnterCriticalSection(&LsmSinkLock);
    for (Index = 0; Index < LSM_MAX_SINKS; Index++)
    {
        if (LsmSinks[Index].Sink == Sink)
        {
            LsmSinks[Index].Sink = NULL;
            LsmSinks[Index].Cookie = 0;
            Found = TRUE;
            break;
        }
    }
    LeaveCriticalSection(&LsmSinkLock);

    if (Found)
        ILsmNotifySink_Release(Sink);
}

/* Sinks are called outside the lock, the connection manager may call back */
static
VOID
LsmNotifySinks(
    _In_ ULONG SessionId,
    _In_ BOOLEAN Terminated)
{
    ILsmNotifySink *Sinks[LSM_MAX_SINKS];
    ULONG Count = 0, Index;
    BOOLEAN Uninitialize;
    HRESULT Result;

    EnterCriticalSection(&LsmSinkLock);
    for (Index = 0; Index < LSM_MAX_SINKS; Index++)
    {
        if (LsmSinks[Index].Sink)
        {
            ILsmNotifySink_AddRef(LsmSinks[Index].Sink);
            Sinks[Count++] = LsmSinks[Index].Sink;
        }
    }
    LeaveCriticalSection(&LsmSinkLock);

    if (!Count)
        return;

    Uninitialize = SUCCEEDED(CoInitializeEx(NULL, COINIT_MULTITHREADED));

    for (Index = 0; Index < Count; Index++)
    {
        if (Terminated)
            Result = ILsmNotifySink_OnTerminated(Sinks[Index], (LONG)SessionId);
        else
            Result = ILsmNotifySink_OnDisconnected(Sinks[Index], (LONG)SessionId);

        if (FAILED(Result))
            DPRINT1("LSM: the connection manager missed an event of session %lu, 0x%08lx\n", SessionId, Result);

        if (LsmIsServerGone(Result))
            LsmDropSink(Sinks[Index]);

        ILsmNotifySink_Release(Sinks[Index]);
    }

    if (Uninitialize)
        CoUninitialize();
}

VOID
LsmNotifyTerminalDisconnected(
    _In_ ULONG SessionId)
{
    LsmNotifySinks(SessionId, FALSE);
}

VOID
LsmNotifySessionTerminated(
    _In_ ULONG SessionId)
{
    LsmNotifySinks(SessionId, TRUE);
}

/* Connection manager instance **********************************************/

/* Like CConnectionManagerItem::StopInstance, a server that is gone counts as stopped */
static
HRESULT
LsmStopConnectionManager(VOID)
{
    IRcmConnectionManager *Manager = LsmConnectionManager;
    HRESULT Result;

    if (!Manager)
        return HRESULT_FROM_WIN32(ERROR_SERVICE_NOT_ACTIVE);

    LsmConnectionManager = NULL;

    Result = IRcmConnectionManager_Stop(Manager);
    if (Result == HRESULT_FROM_WIN32(RPC_S_SERVER_UNAVAILABLE))
        Result = S_OK;
    else if (FAILED(Result))
        DPRINT1("LSM: the connection manager did not stop, 0x%08lx\n", Result);

    IRcmConnectionManager_Release(Manager);
    return Result;
}

/**
 * @brief
 * Like CConnectionManagerItem::StartInstance: the first start activates
 * TermService over COM and initializes it, every start passes on what
 * changed. A failed start lets go of the instance, the next one makes a new one.
 */
static
HRESULT
LsmStartConnectionManager(
    _In_ ULONG Flags)
{
    HRESULT Result;

    if (!LsmConnectionManager)
    {
        Result = CoCreateInstance(&CLSID_RcmConnectionManager,
                                  NULL,
                                  CLSCTX_LOCAL_SERVER,
                                  &IID_IRcmConnectionManager,
                                  (void **)&LsmConnectionManager);
        if (FAILED(Result))
        {
            DPRINT1("LSM: TermService could not be activated, 0x%08lx\n", Result);
            LsmConnectionManager = NULL;
            return Result;
        }

        Result = IRcmConnectionManager_Initialize(LsmConnectionManager, &LsmSessionManager);
        if (FAILED(Result))
        {
            DPRINT1("LSM: the connection manager did not initialize, 0x%08lx\n", Result);
            LsmStopConnectionManager();
            return Result;
        }
    }

    Result = IRcmConnectionManager_Start(LsmConnectionManager, Flags);
    if (FAILED(Result))
    {
        DPRINT1("LSM: the connection manager did not start, 0x%08lx\n", Result);
        LsmStopConnectionManager();
        return Result;
    }

    return S_OK;
}

/* Remote connections were denied, a manager that runs stops listening */
static
VOID
LsmDisableConnectionManager(VOID)
{
    HRESULT Result;

    if (!LsmConnectionManager)
        return;

    Result = IRcmConnectionManager_Disable(LsmConnectionManager);
    if (FAILED(Result))
    {
        DPRINT1("LSM: the connection manager was not disabled, 0x%08lx\n", Result);
        LsmStopConnectionManager();
    }
}

/* Policy monitor ***********************************************************/

static
BOOLEAN
LsmReadDword(
    _In_ PCWSTR SubKey,
    _In_ PCWSTR Name,
    _Out_ PDWORD Value,
    _Out_opt_ PLONG Error)
{
    DWORD Size = sizeof(*Value), Type;
    HKEY Key;
    LONG Status;

    *Value = 0;

    Status = RegOpenKeyExW(HKEY_LOCAL_MACHINE, SubKey, 0, KEY_QUERY_VALUE, &Key);
    if (Status == ERROR_SUCCESS)
    {
        Status = RegQueryValueExW(Key, Name, NULL, &Type, (PBYTE)Value, &Size);
        if (Status == ERROR_SUCCESS && Type != REG_DWORD)
            Status = ERROR_INVALID_DATA;
        RegCloseKey(Key);
    }

    if (Error)
        *Error = Status;

    return Status == ERROR_SUCCESS;
}

/**
 * @brief
 * Same order as CPolicyMonitor::IsDenyTSConnectionsPolicy: the policy
 * value, then fDenyTSConnections of Terminal Server, then StartRCM.
 * Remote connections are denied when nothing says otherwise.
 */
static
BOOLEAN
LsmIsDenyTSConnections(VOID)
{
    DWORD Deny = 1, Value;
    LONG Error;

    if (LsmReadDword(L"Software\\Policies\\Microsoft\\Windows NT\\Terminal Services",
                     L"fDenyTSConnections", &Value, &Error))
    {
        return Value != 0;
    }

    if (Error != ERROR_FILE_NOT_FOUND && Error != ERROR_KEY_DELETED)
        return TRUE;

    if (LsmReadDword(L"System\\CurrentControlSet\\Control\\Terminal Server", L"fDenyTSConnections", &Value, NULL))
    {
        Deny = Value;
        if (!Deny)
            return FALSE;
    }

    if (LsmReadDword(L"System\\CurrentControlSet\\Control\\Terminal Server", L"StartRCM", &Value, NULL))
        Deny = (Value == 0);

    return Deny != 0;
}

/* Setup and OOBE keep the connection manager stopped */
static
BOOLEAN
LsmIsSetupInProgress(VOID)
{
    DWORD Value;

    if (LsmReadDword(L"SYSTEM\\Setup", L"SystemSetupInProgress", &Value, NULL) && Value)
        return TRUE;

    return LsmReadDword(L"SYSTEM\\Setup", L"OOBEInProgress", &Value, NULL) && Value;
}

static
VOID
LsmArmPolicyEvent(
    _In_ ULONG Index)
{
    HKEY Key = LsmPolicyKeys[Index];
    BOOL Subtree;
    DWORD Filter;
    LONG Error;

    if (!Key)
        return;

    switch (Index)
    {
        case LsmPolicyServerKey:
            Subtree = FALSE;
            Filter = REG_NOTIFY_CHANGE_LAST_SET;
            break;

        case LsmPolicyGroupPolicy:
        case LsmPolicyFips:
        case LsmPolicyWinStations:
            Subtree = TRUE;
            Filter = REG_NOTIFY_CHANGE_NAME | REG_NOTIFY_CHANGE_LAST_SET;
            break;

        default:
            Subtree = FALSE;
            Filter = REG_NOTIFY_CHANGE_NAME | REG_NOTIFY_CHANGE_LAST_SET;
            break;
    }

    Error = RegNotifyChangeKeyValue(Key, Subtree, Filter, LsmPolicyEvents[Index], TRUE);
    if (Error != ERROR_SUCCESS)
        DPRINT1("LSM: change notification %lu failed, %ld\n", Index, Error);
}

/* Group policy changed, the policy monitor passes it on as a policy start */
static
NTSTATUS
NTAPI
LsmGroupPolicyChanged(
    _In_ WNF_STATE_NAME StateName,
    _In_ WNF_CHANGE_STAMP ChangeStamp,
    _In_opt_ PWNF_TYPE_ID TypeId,
    _In_opt_ PVOID CallbackContext,
    _In_reads_bytes_opt_(Length) const VOID *Buffer,
    _In_ ULONG Length)
{
    UNREFERENCED_PARAMETER(StateName);
    UNREFERENCED_PARAMETER(ChangeStamp);
    UNREFERENCED_PARAMETER(TypeId);
    UNREFERENCED_PARAMETER(CallbackContext);
    UNREFERENCED_PARAMETER(Buffer);
    UNREFERENCED_PARAMETER(Length);

    SetEvent(LsmPolicyEvents[LsmPolicyGroupPolicy]);
    return STATUS_SUCCESS;
}

/**
 * @brief
 * Opens what the policy monitor watches, like the CPolicyMonitor
 * constructor. Group policy is followed through its WNF state name.
 */
static
DWORD
LsmOpenPolicyKeys(VOID)
{
    static const PCWSTR Paths[LsmPolicyStop] =
    {
        L"System\\CurrentControlSet\\Control\\Terminal Server",
        NULL,
        L"System\\CurrentControlSet\\Control\\LSA\\FipsAlgorithmPolicy",
        L"System\\CurrentControlSet\\Control\\Terminal Server\\WinStations",
        L"System\\CurrentControlSet\\Control\\Terminal Server\\ClusterSettings",
        L"SYSTEM\\Setup"
    };
    WNF_STATE_NAME GroupPolicy;
    NTSTATUS Status;
    ULONG Index;
    LONG Error;

    for (Index = 0; Index < LsmPolicyStop; Index++)
    {
        LsmPolicyKeys[Index] = NULL;
        if (!Paths[Index])
            continue;

        Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, Paths[Index], 0, KEY_READ, &LsmPolicyKeys[Index]);
        if (Error != ERROR_SUCCESS)
            LsmPolicyKeys[Index] = NULL;
    }

    if (!LsmPolicyKeys[LsmPolicyFips])
        RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"System\\CurrentControlSet\\Control\\LSA", 0, KEY_READ, &LsmPolicyKeys[LsmPolicyFips]);

    if (!LsmPolicyKeys[LsmPolicyServerKey] || !LsmPolicyKeys[LsmPolicyWinStations])
        return ERROR_FILE_NOT_FOUND;

    for (Index = 0; Index < LsmPolicyEventCount; Index++)
    {
        LsmPolicyEvents[Index] = CreateEventW(NULL, Index == LsmPolicyStop, FALSE, NULL);
        if (!LsmPolicyEvents[Index])
            return GetLastError();
    }

    for (Index = 0; Index < LsmPolicyStop; Index++)
        LsmArmPolicyEvent(Index);

    GroupPolicy.Data[0] = LSM_WNF_GROUP_POLICY_LOW;
    GroupPolicy.Data[1] = LSM_WNF_GROUP_POLICY_HIGH;
    Status = RtlSubscribeWnfStateChangeNotification(&LsmGroupPolicySubscription,
                                                    GroupPolicy,
                                                    0,
                                                    LsmGroupPolicyChanged,
                                                    NULL,
                                                    NULL,
                                                    0);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("LSM: group policy changes cannot be followed, 0x%08lx\n", Status);
        LsmGroupPolicySubscription = NULL;
    }

    return ERROR_SUCCESS;
}

static
VOID
LsmClosePolicyKeys(VOID)
{
    ULONG Index;

    if (LsmGroupPolicySubscription)
    {
        RtlUnsubscribeWnfStateChangeNotification(LsmGroupPolicySubscription);
        LsmGroupPolicySubscription = NULL;
    }

    for (Index = 0; Index < LsmPolicyStop; Index++)
    {
        if (LsmPolicyKeys[Index])
            RegCloseKey(LsmPolicyKeys[Index]);
        LsmPolicyKeys[Index] = NULL;
    }

    for (Index = 0; Index < LsmPolicyEventCount; Index++)
    {
        if (LsmPolicyEvents[Index])
            CloseHandle(LsmPolicyEvents[Index]);
        LsmPolicyEvents[Index] = NULL;
    }

    if (LsmTermServiceProcess)
    {
        CloseHandle(LsmTermServiceProcess);
        LsmTermServiceProcess = NULL;
    }
}

/**
 * @brief
 * The process security of CPolicyMonitor::DelayInitializeCOM: the owner and
 * primary group of the thread token and app containers may call in. A host
 * that already set it keeps its own.
 */
static
VOID
LsmInitializeComSecurity(VOID)
{
    static SID_IDENTIFIER_AUTHORITY AppPackageAuthority = {SECURITY_APP_PACKAGE_AUTHORITY};
    BYTE UserBuffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    BYTE GroupBuffer[sizeof(TOKEN_PRIMARY_GROUP) + SECURITY_MAX_SID_SIZE];
    PTOKEN_USER User = (PTOKEN_USER)UserBuffer;
    PTOKEN_PRIMARY_GROUP Group = (PTOKEN_PRIMARY_GROUP)GroupBuffer;
    SECURITY_DESCRIPTOR Descriptor;
    PSID Packages = NULL;
    PACL Acl = NULL;
    HANDLE Token;
    DWORD Length;
    HRESULT Result;

    if (!OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, FALSE, &Token) &&
        !OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token))
    {
        return;
    }

    if (!GetTokenInformation(Token, TokenUser, User, sizeof(UserBuffer), &Length) ||
        !GetTokenInformation(Token, TokenPrimaryGroup, Group, sizeof(GroupBuffer), &Length))
    {
        CloseHandle(Token);
        return;
    }
    CloseHandle(Token);

    if (!AllocateAndInitializeSid(&AppPackageAuthority, SECURITY_BUILTIN_APP_PACKAGE_RID_COUNT,
                                  SECURITY_APP_PACKAGE_BASE_RID, SECURITY_BUILTIN_PACKAGE_ANY_PACKAGE,
                                  0, 0, 0, 0, 0, 0, &Packages))
    {
        return;
    }

    Length = sizeof(ACL) + 3 * sizeof(ACCESS_ALLOWED_ACE) +
             GetLengthSid(User->User.Sid) + GetLengthSid(Group->PrimaryGroup) + GetLengthSid(Packages);
    Acl = HeapAlloc(GetProcessHeap(), 0, Length);
    if (!Acl)
        goto Exit;

    if (!InitializeAcl(Acl, Length, ACL_REVISION) ||
        !AddAccessAllowedAce(Acl, ACL_REVISION, COM_RIGHTS_EXECUTE, User->User.Sid) ||
        !AddAccessAllowedAce(Acl, ACL_REVISION, COM_RIGHTS_EXECUTE, Group->PrimaryGroup) ||
        !AddAccessAllowedAce(Acl, ACL_REVISION, COM_RIGHTS_EXECUTE, Packages) ||
        !InitializeSecurityDescriptor(&Descriptor, SECURITY_DESCRIPTOR_REVISION) ||
        !SetSecurityDescriptorOwner(&Descriptor, User->User.Sid, FALSE) ||
        !SetSecurityDescriptorGroup(&Descriptor, Group->PrimaryGroup, FALSE) ||
        !SetSecurityDescriptorDacl(&Descriptor, TRUE, Acl, FALSE))
    {
        goto Exit;
    }

    Result = CoInitializeSecurity(&Descriptor,
                                  -1,
                                  NULL,
                                  NULL,
                                  RPC_C_AUTHN_LEVEL_PKT,
                                  RPC_C_IMP_LEVEL_IDENTIFY,
                                  NULL,
                                  EOAC_DISABLE_AAA | EOAC_NO_CUSTOM_MARSHAL,
                                  NULL);
    if (FAILED(Result) && Result != RPC_E_TOO_LATE)
        DPRINT1("LSM: CoInitializeSecurity failed, 0x%08lx\n", Result);

Exit:
    if (Acl)
        HeapFree(GetProcessHeap(), 0, Acl);
    FreeSid(Packages);
}

/* Current status of TermService, FALSE when it cannot be read */
static
BOOLEAN
LsmQueryTermService(
    _Out_ LPSERVICE_STATUS_PROCESS Status)
{
    SC_HANDLE Manager, Service;
    BOOLEAN Found = FALSE;
    DWORD Needed;

    RtlZeroMemory(Status, sizeof(*Status));

    Manager = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    if (!Manager)
        return FALSE;

    Service = OpenServiceW(Manager, L"TermService", SERVICE_QUERY_STATUS);
    if (Service)
    {
        Found = QueryServiceStatusEx(Service, SC_STATUS_PROCESS_INFO, (PBYTE)Status, sizeof(*Status), &Needed);
        CloseServiceHandle(Service);
    }

    CloseServiceHandle(Manager);
    return Found;
}

/**
 * @brief
 * Follows TermService the way CConnectionManagerItem::RegisterWaitForServiceStateChange
 * does. Service status notifications are not delivered here, so the policy
 * monitor waits on the process of the service while it runs.
 *
 * @return
 * TRUE when the end of TermService will be seen.
 */
static
BOOLEAN
LsmWatchTermService(VOID)
{
    SERVICE_STATUS_PROCESS Status;

    if (LsmTermServiceProcess)
        return TRUE;

    if (!LsmQueryTermService(&Status) || Status.dwCurrentState != SERVICE_RUNNING || !Status.dwProcessId)
        return FALSE;

    LsmTermServiceProcess = OpenProcess(SYNCHRONIZE, FALSE, Status.dwProcessId);
    return LsmTermServiceProcess != NULL;
}

/**
 * @brief
 * TermService stopped. Like CConnectionManagerItem::DisconnectMySession,
 * when it ended with an error the sessions it served are disconnected,
 * unless the system goes down anyway.
 */
static
VOID
LsmTermServiceStopped(VOID)
{
    SERVICE_STATUS_PROCESS Status;
    DWORD ExitCode;

    CloseHandle(LsmTermServiceProcess);
    LsmTermServiceProcess = NULL;

    /* The process ended before the service manager marked it stopped */
    if (!LsmQueryTermService(&Status) || Status.dwCurrentState != SERVICE_STOPPED)
        ExitCode = ERROR_PROCESS_ABORTED;
    else
        ExitCode = Status.dwWin32ExitCode;

    if (!ExitCode)
        return;

    DPRINT1("LSM: TermService ended with %lu\n", ExitCode);

    if (LsmShuttingDown)
        return;

    LsmDisconnectLostTerminals(ERROR_PROCESS_ABORTED);
}

/**
 * @brief
 * CPolicyMonitor::PolicyMonitorWorker: after the configured delay the
 * connection manager starts unless remote connections are denied, then
 * every change of what is watched starts, refreshes, disables or stops it.
 */
static
DWORD
WINAPI
LsmPolicyMonitorWorker(
    _In_ PVOID Context)
{
    HANDLE Handles[LsmPolicyEventCount + 1];
    DWORD Delay, Wait, Count, Timeout;
    SERVICE_STATUS_PROCESS Status;
    BOOLEAN Watching;
    ULONG Flags;
    HRESULT Result;

    UNREFERENCED_PARAMETER(Context);

    Result = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    if (FAILED(Result))
    {
        DPRINT1("LSM: the policy monitor has no COM, 0x%08lx\n", Result);
        return 0;
    }

    LsmInitializeComSecurity();

    if (!LsmReadDword(L"System\\CurrentControlSet\\Control\\Terminal Server", L"DelayConMgrTimeout", &Delay, NULL))
        Delay = 0;
    Delay = min(Delay, LSM_MAX_START_DELAY);

    if (Delay && WaitForSingleObject(LsmPolicyEvents[LsmPolicyStop], Delay * 60000) == WAIT_OBJECT_0)
        goto Exit;

    if (LsmIsSetupInProgress())
        DPRINT1("LSM: setup is in progress, the connection manager waits\n");
    else if (!LsmIsDenyTSConnections())
        LsmStartConnectionManager(RCM_START_DEFAULT);

    for (;;)
    {
        RtlCopyMemory(Handles, LsmPolicyEvents, sizeof(LsmPolicyEvents));
        Count = LsmPolicyEventCount;
        Timeout = INFINITE;

        Watching = LsmWatchTermService();
        if (Watching)
            Handles[Count++] = LsmTermServiceProcess;
        else
            Timeout = LSM_SERVICE_POLL_TIMEOUT;

        Wait = WaitForMultipleObjectsEx(Count, Handles, FALSE, Timeout, TRUE);
        if (Wait == WAIT_OBJECT_0 + LsmPolicyStop)
            break;

        if (Wait == WAIT_OBJECT_0 + LsmPolicyEventCount)
        {
            /* TermService ended, everything is looked at again */
            LsmTermServiceStopped();
            Flags = RCM_START_DEFAULT;
        }
        else if (Wait == WAIT_TIMEOUT)
        {
            /* Only a TermService that came up since counts, like its running notification */
            if (!LsmQueryTermService(&Status) || Status.dwCurrentState != SERVICE_RUNNING)
                continue;
            Flags = RCM_START_DEFAULT;
        }
        else if (Wait == WAIT_IO_COMPLETION)
        {
            Flags = RCM_START_DEFAULT;
        }
        else if (Wait < WAIT_OBJECT_0 + LsmPolicyStop)
        {
            Flags = Wait - WAIT_OBJECT_0;
            LsmArmPolicyEvent(Flags);
        }
        else
        {
            DPRINT1("LSM: waiting for policy changes failed, %lu\n", GetLastError());
            SwitchToThread();
            continue;
        }

        if (LsmIsSetupInProgress())
        {
            DPRINT1("LSM: setup is in progress, stopping the connection manager\n");
            LsmStopConnectionManager();
        }
        else if (LsmIsDenyTSConnections())
        {
            DPRINT1("LSM: remote connections are denied\n");
            LsmDisableConnectionManager();
        }
        else
        {
            LsmStartConnectionManager(Flags);
        }
    }

Exit:
    LsmStopConnectionManager();
    CoUninitialize();
    return 0;
}

DWORD
LsmPolicyMonitorStart(VOID)
{
    DWORD Error;

    InitializeCriticalSection(&LsmSinkLock);

    Error = LsmOpenPolicyKeys();
    if (Error != ERROR_SUCCESS)
    {
        DPRINT1("LSM: the policy monitor cannot watch the configuration, %lu\n", Error);
        LsmClosePolicyKeys();
        return Error;
    }

    LsmPolicyThread = CreateThread(NULL, 0, LsmPolicyMonitorWorker, NULL, 0, NULL);
    if (!LsmPolicyThread)
    {
        Error = GetLastError();
        LsmClosePolicyKeys();
        return Error;
    }

    return ERROR_SUCCESS;
}

VOID
LsmPolicyMonitorStop(VOID)
{
    if (!LsmPolicyThread)
        return;

    SetEvent(LsmPolicyEvents[LsmPolicyStop]);
    WaitForSingleObject(LsmPolicyThread, INFINITE);
    CloseHandle(LsmPolicyThread);
    LsmPolicyThread = NULL;

    LsmClosePolicyKeys();
}
