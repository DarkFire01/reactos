/*
 * PROJECT:     ReactOS Remote Desktop Services
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     COM server of the Remote Connection Manager for the session manager
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "termsrv.h"

#define NDEBUG
#include <debug.h>

/* States of the connection manager, a new one starts out stopped */
typedef enum _TS_CONMGR_STATE
{
    TsConMgrInitialized = 0,
    TsConMgrStopped = 1,
    TsConMgrRunning = 2
} TS_CONMGR_STATE;

/* Session events of the session manager */
class CTsNotifySink : public ILsmNotifySink
{
public:
    /* IUnknown */
    STDMETHODIMP QueryInterface(REFIID Riid, void **Object);
    STDMETHODIMP_(ULONG) AddRef();
    STDMETHODIMP_(ULONG) Release();

    /* ILsmNotifySink */
    STDMETHODIMP OnDisconnected(LONG SessionId);
    STDMETHODIMP OnTerminated(LONG SessionId);

private:
    VOID DropConnection(_In_ LONG SessionId);
};

/* The one connection manager of the service */
class CTsConnectionManager : public IRcmConnectionManager
{
public:
    CRITICAL_SECTION Lock;
    TS_CONMGR_STATE State;
    BOOL Stopping;
    ULONG SinkCookie;
    BOOL Advised;

    /* IUnknown */
    STDMETHODIMP QueryInterface(REFIID Riid, void **Object);
    STDMETHODIMP_(ULONG) AddRef();
    STDMETHODIMP_(ULONG) Release();

    /* IRcmConnectionManager */
    STDMETHODIMP Initialize(ILsmSessionManager *SessionManager);
    STDMETHODIMP Start(ULONG Flags);
    STDMETHODIMP Stop();
    STDMETHODIMP Disable();

    VOID StopLocked();
};

/* Hands out the connection manager to every activation */
class CTsConnectionManagerFactory : public IClassFactory
{
public:
    /* IUnknown */
    STDMETHODIMP QueryInterface(REFIID Riid, void **Object);
    STDMETHODIMP_(ULONG) AddRef();
    STDMETHODIMP_(ULONG) Release();

    /* IClassFactory */
    STDMETHODIMP CreateInstance(IUnknown *Outer, REFIID Riid, void **Object);
    STDMETHODIMP LockServer(BOOL Lock);
};

/* GLOBALS ******************************************************************/

static CTsNotifySink TsNotifySink;
static CTsConnectionManager TsConnectionManager;
static CTsConnectionManagerFactory TsConnectionManagerFactory;
static DWORD TsClassCookie;

/* FUNCTIONS ****************************************************************/

static
BOOL
TsTokenIsSystem(VOID)
{
    BYTE Buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    PTOKEN_USER User = (PTOKEN_USER)Buffer;
    BOOL System = FALSE;
    HANDLE Token;
    DWORD Length;

    if (!OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &Token))
        return FALSE;

    if (GetTokenInformation(Token, TokenUser, User, sizeof(Buffer), &Length))
        System = IsWellKnownSid(User->User.Sid, WinLocalSystemSid);

    CloseHandle(Token);
    return System;
}

/**
 * @brief
 * Only the session manager, which runs as SYSTEM, may drive the connection
 * manager. A call from this process itself has no client to look at.
 */
BOOL
TsCallerIsSystem(VOID)
{
    BOOL System;

    if (SUCCEEDED(CoImpersonateClient()))
    {
        System = TsTokenIsSystem();
        CoRevertToSelf();
        return System;
    }

    if (!I_RpcGetCurrentCallHandle())
        return TRUE;

    if (RpcImpersonateClient(NULL) != RPC_S_OK)
        return FALSE;

    System = TsTokenIsSystem();
    RpcRevertToSelf();
    return System;
}

/* CTsNotifySink ************************************************************/

STDMETHODIMP
CTsNotifySink::QueryInterface(
    REFIID Riid,
    void **Object)
{
    if (!Object)
        return E_POINTER;

    if (IsEqualIID(Riid, IID_IUnknown) || IsEqualIID(Riid, IID_ILsmNotifySink))
    {
        *Object = static_cast<ILsmNotifySink *>(this);
        return S_OK;
    }

    *Object = NULL;
    return E_NOINTERFACE;
}

STDMETHODIMP_(ULONG)
CTsNotifySink::AddRef()
{
    return 2;
}

STDMETHODIMP_(ULONG)
CTsNotifySink::Release()
{
    return 1;
}

/* The session went on without its terminal, the connection closes */
VOID
CTsNotifySink::DropConnection(
    _In_ LONG SessionId)
{
    CTsConnection *Connection;

    Connection = TsRcmFindConnection((ULONG)SessionId);
    if (!Connection)
        return;

    Connection->FinishDisconnect();
    TsRcmRemoveConnection(Connection);
    Connection->Release();
}

STDMETHODIMP
CTsNotifySink::OnDisconnected(
    LONG SessionId)
{
    if (!TsCallerIsSystem())
        return E_ACCESSDENIED;

    DropConnection(SessionId);
    return S_OK;
}

STDMETHODIMP
CTsNotifySink::OnTerminated(
    LONG SessionId)
{
    if (!TsCallerIsSystem())
        return E_ACCESSDENIED;

    DropConnection(SessionId);
    return S_OK;
}

/* CTsConnectionManager *****************************************************/

STDMETHODIMP
CTsConnectionManager::QueryInterface(
    REFIID Riid,
    void **Object)
{
    if (!Object)
        return E_POINTER;

    if (IsEqualIID(Riid, IID_IUnknown) || IsEqualIID(Riid, IID_IRcmConnectionManager))
    {
        *Object = static_cast<IRcmConnectionManager *>(this);
        return S_OK;
    }

    *Object = NULL;
    return E_NOINTERFACE;
}

STDMETHODIMP_(ULONG)
CTsConnectionManager::AddRef()
{
    return 2;
}

STDMETHODIMP_(ULONG)
CTsConnectionManager::Release()
{
    return 1;
}

/**
 * @brief
 * Takes the session manager and follows its session events. Only a
 * stopped manager may be initialized, and not once the service stops.
 */
STDMETHODIMP
CTsConnectionManager::Initialize(
    ILsmSessionManager *SessionManager)
{
    HRESULT Result;

    if (!TsCallerIsSystem())
        return E_ACCESSDENIED;

    if (!SessionManager)
        return E_INVALIDARG;

    EnterCriticalSection(&Lock);

    if (Stopping)
    {
        LeaveCriticalSection(&Lock);
        return HRESULT_FROM_WIN32(ERROR_SERVICE_NOT_ACTIVE);
    }

    if (State != TsConMgrStopped)
    {
        LeaveCriticalSection(&Lock);
        return E_UNEXPECTED;
    }

    TsLsmSetManager(SessionManager);

    Result = SessionManager->Advise(static_cast<ILsmNotifySink *>(&TsNotifySink), &SinkCookie);
    if (FAILED(Result))
    {
        DPRINT1("termsrv: the session manager takes no events, 0x%08lx\n", Result);
        TsLsmSetManager(NULL);
        LeaveCriticalSection(&Lock);
        return Result;
    }

    Advised = TRUE;
    State = TsConMgrInitialized;
    LeaveCriticalSection(&Lock);

    DPRINT1("termsrv: initialized by the session manager\n");
    return S_OK;
}

/**
 * @brief
 * Starts listening, or brings the listeners in line with the configuration
 * when already started. Either way, and for a change of only the machine
 * policy, the protocols get the machine policy again.
 */
STDMETHODIMP
CTsConnectionManager::Start(
    ULONG Flags)
{
    HRESULT Result;

    if (!TsCallerIsSystem())
        return E_ACCESSDENIED;

    EnterCriticalSection(&Lock);

    if (Stopping)
    {
        Result = HRESULT_FROM_WIN32(ERROR_SERVICE_NOT_ACTIVE);
        goto Failed;
    }

    if (State == TsConMgrStopped)
    {
        Result = E_UNEXPECTED;
        goto Failed;
    }

    if (Flags == RCM_START_POLICY)
    {
        TsRcmNotifySettingsChange();
        LeaveCriticalSection(&Lock);
        return S_OK;
    }

    Result = TsRcmStart();
    if (FAILED(Result))
        goto Failed;

    TsStartDependentServices();

    State = TsConMgrRunning;
    TsRcmNotifySettingsChange();
    LeaveCriticalSection(&Lock);

    DPRINT1("termsrv: started, flags 0x%08lx\n", Flags);
    return S_OK;

Failed:
    DPRINT1("termsrv: start failed, 0x%08lx\n", Result);
    StopLocked();
    LeaveCriticalSection(&Lock);
    return Result;
}

/* Terminals go, listeners and protocols go, the session manager is let go */
VOID
CTsConnectionManager::StopLocked()
{
    ILsmSessionManager *Manager;

    if (State == TsConMgrStopped)
        return;

    TsRcmStop();

    if (Advised && SUCCEEDED(TsLsmGetManager(&Manager)))
    {
        Manager->Unadvise(SinkCookie);
        Manager->Release();
    }
    Advised = FALSE;

    TsLsmSetManager(NULL);
    State = TsConMgrStopped;

    DPRINT1("termsrv: stopped\n");
}

STDMETHODIMP
CTsConnectionManager::Stop()
{
    if (!TsCallerIsSystem())
        return E_ACCESSDENIED;

    EnterCriticalSection(&Lock);
    StopLocked();
    LeaveCriticalSection(&Lock);

    return S_OK;
}

/* Remote connections are denied: no new ones, the ones there are stay */
STDMETHODIMP
CTsConnectionManager::Disable()
{
    if (!TsCallerIsSystem())
        return E_ACCESSDENIED;

    EnterCriticalSection(&Lock);
    TsRcmDisableListeners();
    LeaveCriticalSection(&Lock);

    DPRINT1("termsrv: listeners disabled\n");
    return S_OK;
}

/* CTsConnectionManagerFactory **********************************************/

STDMETHODIMP
CTsConnectionManagerFactory::QueryInterface(
    REFIID Riid,
    void **Object)
{
    if (!Object)
        return E_POINTER;

    if (IsEqualIID(Riid, IID_IUnknown) || IsEqualIID(Riid, IID_IClassFactory))
    {
        *Object = static_cast<IClassFactory *>(this);
        return S_OK;
    }

    *Object = NULL;
    return E_NOINTERFACE;
}

STDMETHODIMP_(ULONG)
CTsConnectionManagerFactory::AddRef()
{
    return 2;
}

STDMETHODIMP_(ULONG)
CTsConnectionManagerFactory::Release()
{
    return 1;
}

STDMETHODIMP
CTsConnectionManagerFactory::CreateInstance(
    IUnknown *Outer,
    REFIID Riid,
    void **Object)
{
    if (!Object)
        return E_POINTER;

    *Object = NULL;

    if (Outer)
        return CLASS_E_NOAGGREGATION;

    return TsConnectionManager.QueryInterface(Riid, Object);
}

STDMETHODIMP
CTsConnectionManagerFactory::LockServer(
    BOOL Lock)
{
    UNREFERENCED_PARAMETER(Lock);
    return S_OK;
}

/* Registration *************************************************************/

/* Like CRCMModule::InitServer, a local server class many clients may share */
HRESULT
TsConMgrRegister(VOID)
{
    HRESULT Result;

    InitializeCriticalSection(&TsConnectionManager.Lock);
    TsConnectionManager.State = TsConMgrStopped;
    TsConnectionManager.Stopping = FALSE;
    TsConnectionManager.SinkCookie = 0;
    TsConnectionManager.Advised = FALSE;

    Result = CoRegisterClassObject(CLSID_RcmConnectionManager,
                                   static_cast<IClassFactory *>(&TsConnectionManagerFactory),
                                   CLSCTX_LOCAL_SERVER,
                                   REGCLS_MULTIPLEUSE,
                                   &TsClassCookie);
    if (FAILED(Result))
    {
        TsClassCookie = 0;
        DeleteCriticalSection(&TsConnectionManager.Lock);
    }

    return Result;
}

/* The class goes first, then the manager stops and its clients are cut off */
VOID
TsConMgrRevoke(VOID)
{
    if (TsClassCookie)
    {
        CoRevokeClassObject(TsClassCookie);
        TsClassCookie = 0;
    }

    EnterCriticalSection(&TsConnectionManager.Lock);
    TsConnectionManager.Stopping = TRUE;
    TsConnectionManager.StopLocked();
    LeaveCriticalSection(&TsConnectionManager.Lock);

    CoDisconnectObject(static_cast<IRcmConnectionManager *>(&TsConnectionManager), 0);
    CoDisconnectObject(static_cast<ILsmNotifySink *>(&TsNotifySink), 0);

    DeleteCriticalSection(&TsConnectionManager.Lock);
}
