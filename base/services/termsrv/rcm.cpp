/*
 * PROJECT:     ReactOS Remote Desktop Services
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Remote Connection Manager: protocols, listeners and connections
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "termsrv.h"

#define NDEBUG
#include <debug.h>

/* One loaded protocol provider, shared by every listener with its class */
typedef struct _TS_PROTOCOL
{
    LIST_ENTRY Entry;
    CLSID Clsid;
    IWRdsProtocolManager *Manager;
} TS_PROTOCOL, *PTS_PROTOCOL;

/* GLOBALS ******************************************************************/

static CRITICAL_SECTION TsRcmLock;
static LIST_ENTRY TsProtocols;
static LIST_ENTRY TsListeners;
static LIST_ENTRY TsConnections;
static ULONG TsNextListenerId = TS_LISTENER_ID_BASE;
static BOOL TsRcmStarted;

/* Listener names that never get a listener of their own */
static const PCWSTR TsSkippedListeners[] =
{
    L"Console",
};

/* CTsListener **************************************************************/

CTsListener::CTsListener()
{
    InitializeListHead(&Entry);
    Name[0] = UNICODE_NULL;
    ZeroMemory(&ProtocolClsid, sizeof(ProtocolClsid));
    Id = 0;
    Listener = NULL;
    Listening = FALSE;
    Connections = 0;
    Security = NULL;
    SecuritySize = 0;
    m_Ref = 1;
}

CTsListener::~CTsListener()
{
    if (Listener)
        Listener->Release();
    if (Security)
        LocalFree(Security);
}

STDMETHODIMP
CTsListener::QueryInterface(
    REFIID Riid,
    void **Object)
{
    if (!Object)
        return E_POINTER;

    if (IsEqualIID(Riid, IID_IUnknown) || IsEqualIID(Riid, IID_IWRdsProtocolListenerCallback))
    {
        *Object = static_cast<IWRdsProtocolListenerCallback *>(this);
        AddRef();
        return S_OK;
    }

    *Object = NULL;
    return E_NOINTERFACE;
}

STDMETHODIMP_(ULONG)
CTsListener::AddRef()
{
    return InterlockedIncrement(&m_Ref);
}

STDMETHODIMP_(ULONG)
CTsListener::Release()
{
    ULONG Ref = InterlockedDecrement(&m_Ref);

    if (!Ref)
        delete this;
    return Ref;
}

/**
 * @brief
 * A client connected to this listener. The connection object is handed
 * back as the callback and a worker thread accepts it.
 */
STDMETHODIMP
CTsListener::OnConnected(
    IWRdsProtocolConnection *pConnection,
    PWRDS_CONNECTION_SETTINGS pWRdsConnectionSettings,
    IWRdsProtocolConnectionCallback **pCallback)
{
    CTsConnection *Connection;
    DWORD MaxInstances;
    HRESULT Result;

    if (!pConnection || !pCallback)
        return E_POINTER;

    *pCallback = NULL;

    if (!Listening)
    {
        DPRINT1("termsrv: %S is not listening, connection refused\n", Name);
        return HRESULT_FROM_WIN32(ERROR_NOT_READY);
    }

    /* No new connections once the service is on its way down */
    if (WaitForSingleObject(TsStopEvent, 0) == WAIT_OBJECT_0)
        return HRESULT_FROM_WIN32(ERROR_SHUTDOWN_IN_PROGRESS);

    MaxInstances = TsListenerDword(Name, L"MaxInstanceCount", (DWORD)-1);
    if (MaxInstances != (DWORD)-1 && (DWORD)Connections >= MaxInstances)
    {
        DPRINT1("termsrv: %S has %ld connections, the limit\n", Name, Connections);
        return HRESULT_FROM_WIN32(ERROR_CTX_LICENSE_NOT_AVAILABLE);
    }

    Connection = new CTsConnection(this, pConnection, pWRdsConnectionSettings);
    if (!Connection)
        return E_OUTOFMEMORY;

    Result = Connection->StartAccept();
    if (FAILED(Result))
    {
        Connection->Release();
        return Result;
    }

    /* The caller gets the reference the object was created with */
    *pCallback = static_cast<IWRdsProtocolConnectionCallback *>(Connection);
    return S_OK;
}

/* Protocols ****************************************************************/

static
HRESULT
TsGetProtocol(
    _In_ const CLSID *Clsid,
    _Out_ IWRdsProtocolManager **Manager)
{
    PTS_PROTOCOL Protocol;
    PLIST_ENTRY Entry;
    WRDS_SETTINGS Settings;
    HRESULT Result;

    *Manager = NULL;

    for (Entry = TsProtocols.Flink; Entry != &TsProtocols; Entry = Entry->Flink)
    {
        Protocol = CONTAINING_RECORD(Entry, TS_PROTOCOL, Entry);
        if (IsEqualCLSID(Protocol->Clsid, *Clsid))
        {
            *Manager = Protocol->Manager;
            return S_OK;
        }
    }

    Protocol = (PTS_PROTOCOL)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Protocol));
    if (!Protocol)
        return E_OUTOFMEMORY;

    Result = CoCreateInstance(*Clsid,
                              NULL,
                              CLSCTX_INPROC_SERVER,
                              IID_IWRdsProtocolManager,
                              (void **)&Protocol->Manager);
    if (FAILED(Result))
    {
        DPRINT1("termsrv: the protocol provider cannot be created, 0x%08lx\n", Result);
        HeapFree(GetProcessHeap(), 0, Protocol);
        return Result;
    }

    TsFillMachineSettings(&Settings);
    Result = Protocol->Manager->Initialize(TsGetSettingsObject(), &Settings);
    if (FAILED(Result))
    {
        DPRINT1("termsrv: the protocol provider failed to initialize, 0x%08lx\n", Result);
        Protocol->Manager->Release();
        HeapFree(GetProcessHeap(), 0, Protocol);
        return Result;
    }

    Protocol->Clsid = *Clsid;
    InsertTailList(&TsProtocols, &Protocol->Entry);
    *Manager = Protocol->Manager;
    return S_OK;
}

/* Listeners ****************************************************************/

static
BOOL
TsIsSkippedListener(
    _In_ PCWSTR Name)
{
    ULONG Index;

    for (Index = 0; Index < ARRAYSIZE(TsSkippedListeners); Index++)
    {
        if (!_wcsicmp(Name, TsSkippedListeners[Index]))
            return TRUE;
    }

    return FALSE;
}

static
VOID
TsCreateListener(
    _In_ PCWSTR Name)
{
    IWRdsProtocolManager *Manager;
    CTsListener *Listener;
    HRESULT Result;
    CLSID Clsid;

    /* A refresh only adds the listeners that are new in WinStations */
    Listener = TsRcmFindListener(Name);
    if (Listener)
    {
        Listener->Release();
        return;
    }

    Result = TsGetProtocolClsid(Name, &Clsid);
    if (FAILED(Result))
    {
        DPRINT1("termsrv: listener %S has no protocol, 0x%08lx\n", Name, Result);
        return;
    }

    Result = TsGetProtocol(&Clsid, &Manager);
    if (FAILED(Result))
        return;

    Listener = new CTsListener();
    if (!Listener)
        return;

    StringCchCopyW(Listener->Name, ARRAYSIZE(Listener->Name), Name);
    Listener->ProtocolClsid = Clsid;

    if (!TsLoadListenerSecurity(Name, &Listener->Security, &Listener->SecuritySize))
        DPRINT1("termsrv: listener %S has no security descriptor\n", Name);

    Result = Manager->CreateListener(Listener->Name, &Listener->Listener);
    if (FAILED(Result))
    {
        DPRINT1("termsrv: the protocol made no listener for %S, 0x%08lx\n", Name, Result);
        Listener->Release();
        return;
    }

    Listener->Id = TsNextListenerId++;
    InsertTailList(&TsListeners, &Listener->Entry);
    DPRINT1("termsrv: listener %S created\n", Name);
}

static
VOID
TsCreateListeners(VOID)
{
    WCHAR Name[WINSTATIONNAME_LENGTH + 1];
    DWORD Index, Length;
    HKEY Key;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, TS_KEY_WINSTATIONS, 0, KEY_ENUMERATE_SUB_KEYS, &Key) != ERROR_SUCCESS)
    {
        DPRINT1("termsrv: there is no WinStations key\n");
        return;
    }

    for (Index = 0; ; Index++)
    {
        Length = ARRAYSIZE(Name);
        if (RegEnumKeyExW(Key, Index, Name, &Length, NULL, NULL, NULL, NULL) != ERROR_SUCCESS)
            break;

        if (TsIsSkippedListener(Name))
            continue;

        TsCreateListener(Name);
    }

    RegCloseKey(Key);
}

HRESULT
TsRcmStartListener(
    _In_ CTsListener *Listener)
{
    HRESULT Result = S_OK;

    EnterCriticalSection(&TsRcmLock);
    if (!Listener->Listening)
    {
        Listener->Listening = TRUE;
        Result = Listener->Listener->StartListen(static_cast<IWRdsProtocolListenerCallback *>(Listener));
        if (FAILED(Result))
        {
            Listener->Listening = FALSE;
            DPRINT1("termsrv: %S failed to listen, 0x%08lx\n", Listener->Name, Result);
        }
        else
        {
            DPRINT1("termsrv: %S is listening\n", Listener->Name);
        }
    }
    LeaveCriticalSection(&TsRcmLock);

    return Result;
}

HRESULT
TsRcmStopListener(
    _In_ CTsListener *Listener)
{
    HRESULT Result = S_OK;

    EnterCriticalSection(&TsRcmLock);
    if (Listener->Listening)
    {
        Listener->Listening = FALSE;
        Result = Listener->Listener->StopListen();
        DPRINT1("termsrv: %S stopped listening, 0x%08lx\n", Listener->Name, Result);
    }
    LeaveCriticalSection(&TsRcmLock);

    return Result;
}

/* Starts or stops every listener the way configuration and policy say */
VOID
TsRcmRefreshListeners(VOID)
{
    CTsListener *Listener;
    PLIST_ENTRY Entry;

    EnterCriticalSection(&TsRcmLock);
    for (Entry = TsListeners.Flink; Entry != &TsListeners; Entry = Entry->Flink)
    {
        Listener = CONTAINING_RECORD(Entry, CTsListener, Entry);
        if (TsShouldListen(Listener->Name))
            TsRcmStartListener(Listener);
        else
            TsRcmStopListener(Listener);
    }
    LeaveCriticalSection(&TsRcmLock);
}

CTsListener *
TsRcmFindListener(
    _In_ PCWSTR Name)
{
    CTsListener *Listener;
    PLIST_ENTRY Entry;

    EnterCriticalSection(&TsRcmLock);
    for (Entry = TsListeners.Flink; Entry != &TsListeners; Entry = Entry->Flink)
    {
        Listener = CONTAINING_RECORD(Entry, CTsListener, Entry);
        if (!_wcsicmp(Listener->Name, Name))
        {
            Listener->AddRef();
            LeaveCriticalSection(&TsRcmLock);
            return Listener;
        }
    }
    LeaveCriticalSection(&TsRcmLock);

    return NULL;
}

/* For RpcGetAllListeners, the array comes from MIDL_user_allocate */
HRESULT
TsRcmCopyListeners(
    _Out_ PLISTENERENUM *Listeners,
    _Out_ PULONG Count)
{
    CTsListener *Listener;
    PLISTENERENUM Array;
    PLIST_ENTRY Entry;
    ULONG Total = 0, Index = 0;

    *Listeners = NULL;
    *Count = 0;

    EnterCriticalSection(&TsRcmLock);
    for (Entry = TsListeners.Flink; Entry != &TsListeners; Entry = Entry->Flink)
        Total++;

    if (Total == 0)
    {
        LeaveCriticalSection(&TsRcmLock);
        return S_OK;
    }

    Array = (PLISTENERENUM)MIDL_user_allocate(Total * sizeof(*Array));
    if (!Array)
    {
        LeaveCriticalSection(&TsRcmLock);
        return E_OUTOFMEMORY;
    }

    for (Entry = TsListeners.Flink; Entry != &TsListeners; Entry = Entry->Flink)
    {
        LISTENERENUM_LEVEL1 *Item = &Array[Index].Data.ListenerEnum_Level1;

        Listener = CONTAINING_RECORD(Entry, CTsListener, Entry);
        Array[Index].Level = 1;
        Item->Id = (LONG)Listener->Id;
        Item->State = Listener->Listening ? 1 : 0;
        StringCchCopyW(Item->Name, ARRAYSIZE(Item->Name), Listener->Name);
        Index++;
    }
    LeaveCriticalSection(&TsRcmLock);

    *Listeners = Array;
    *Count = Index;
    return S_OK;
}

/* Connections **************************************************************/

VOID
TsRcmAddConnection(
    _In_ CTsConnection *Connection)
{
    EnterCriticalSection(&TsRcmLock);
    Connection->AddRef();
    InsertTailList(&TsConnections, &Connection->Entry);
    LeaveCriticalSection(&TsRcmLock);
}

VOID
TsRcmRemoveConnection(
    _In_ CTsConnection *Connection)
{
    BOOL Removed = FALSE;

    EnterCriticalSection(&TsRcmLock);
    if (!IsListEmpty(&Connection->Entry))
    {
        RemoveEntryList(&Connection->Entry);
        InitializeListHead(&Connection->Entry);
        Removed = TRUE;
    }
    LeaveCriticalSection(&TsRcmLock);

    if (Removed)
        Connection->Release();
}

/* Every loaded protocol gets the machine policy as it is now */
VOID
TsRcmNotifySettingsChange(VOID)
{
    WRDS_SETTINGS Settings;
    PTS_PROTOCOL Protocol;
    PLIST_ENTRY Entry;
    HRESULT Result;

    TsFillMachineSettings(&Settings);

    EnterCriticalSection(&TsRcmLock);
    for (Entry = TsProtocols.Flink; Entry != &TsProtocols; Entry = Entry->Flink)
    {
        Protocol = CONTAINING_RECORD(Entry, TS_PROTOCOL, Entry);
        Result = Protocol->Manager->NotifySettingsChange(&Settings);
        if (FAILED(Result))
            DPRINT1("termsrv: a protocol refused the policy change, 0x%08lx\n", Result);
    }
    LeaveCriticalSection(&TsRcmLock);
}

/* The connection that is the terminal of a session, referenced */
CTsConnection *
TsRcmFindConnection(
    _In_ ULONG SessionId)
{
    CTsConnection *Connection;
    PLIST_ENTRY Entry;

    EnterCriticalSection(&TsRcmLock);
    for (Entry = TsConnections.Flink; Entry != &TsConnections; Entry = Entry->Flink)
    {
        Connection = CONTAINING_RECORD(Entry, CTsConnection, Entry);
        if (Connection->SessionId == (LONG)SessionId)
        {
            Connection->AddRef();
            LeaveCriticalSection(&TsRcmLock);
            return Connection;
        }
    }
    LeaveCriticalSection(&TsRcmLock);

    return NULL;
}

/* Start and stop ***********************************************************/

/* Audits of logons through remote connections need this */
static
VOID
TsEnableAuditPrivilege(VOID)
{
    TOKEN_PRIVILEGES Privileges;
    HANDLE Token;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES, &Token))
        return;

    Privileges.PrivilegeCount = 1;
    Privileges.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    if (LookupPrivilegeValueW(NULL, SE_AUDIT_NAME, &Privileges.Privileges[0].Luid))
        AdjustTokenPrivileges(Token, FALSE, &Privileges, sizeof(Privileges), NULL, NULL);

    CloseHandle(Token);
}

static
VOID
TsSetReadyEvent(
    _In_ BOOL Ready)
{
    HANDLE Event;

    Event = OpenEventW(EVENT_MODIFY_STATE, FALSE, RCM_READY_EVENT_NAME);
    if (!Event)
    {
        DPRINT1("termsrv: the RCM ready event cannot be opened, %lu\n", GetLastError());
        return;
    }

    if (Ready)
        SetEvent(Event);
    else
        ResetEvent(Event);

    CloseHandle(Event);
}

VOID
TsRcmInitialize(VOID)
{
    InitializeCriticalSection(&TsRcmLock);
    InitializeListHead(&TsProtocols);
    InitializeListHead(&TsListeners);
    InitializeListHead(&TsConnections);
}

VOID
TsRcmUninitialize(VOID)
{
    DeleteCriticalSection(&TsRcmLock);
}

/**
 * @brief
 * The first start brings up the RPC interfaces, every start picks up new
 * WinStations and brings the listeners in line with the configuration.
 */
HRESULT
TsRcmStart(VOID)
{
    DWORD Error;

    if (!TsRcmStarted)
    {
        TsEnableAuditPrivilege();

        Error = TsRpcStart();
        if (Error != ERROR_SUCCESS)
            DPRINT1("termsrv: the RPC interfaces could not be registered, %lu\n", Error);
    }

    TsCreateListeners();
    TsRcmRefreshListeners();

    TsRcmStarted = TRUE;
    TsSetReadyEvent(TRUE);
    return S_OK;
}

/* No listener takes new connections, the connections there are stay */
VOID
TsRcmDisableListeners(VOID)
{
    CTsListener *Listener;
    PLIST_ENTRY Entry;

    EnterCriticalSection(&TsRcmLock);
    for (Entry = TsListeners.Flink; Entry != &TsListeners; Entry = Entry->Flink)
    {
        Listener = CONTAINING_RECORD(Entry, CTsListener, Entry);
        TsRcmStopListener(Listener);
    }
    LeaveCriticalSection(&TsRcmLock);
}

VOID
TsRcmStop(VOID)
{
    CTsConnection *Connection;
    CTsListener *Listener;
    PTS_PROTOCOL Protocol;
    PLIST_ENTRY Entry;

    if (!TsRcmStarted)
        return;

    TsSetReadyEvent(FALSE);

    /* Remote sessions stay, only their terminals go */
    for (;;)
    {
        EnterCriticalSection(&TsRcmLock);
        if (IsListEmpty(&TsConnections))
        {
            LeaveCriticalSection(&TsRcmLock);
            break;
        }
        Connection = CONTAINING_RECORD(TsConnections.Flink, CTsConnection, Entry);
        Connection->AddRef();
        LeaveCriticalSection(&TsRcmLock);

        Connection->DisconnectSession(1);
        Connection->Release();
    }

    TsRpcStop();

    EnterCriticalSection(&TsRcmLock);
    while (!IsListEmpty(&TsListeners))
    {
        Entry = RemoveHeadList(&TsListeners);
        Listener = CONTAINING_RECORD(Entry, CTsListener, Entry);
        TsRcmStopListener(Listener);
        Listener->Release();
    }
    LeaveCriticalSection(&TsRcmLock);

    while (!IsListEmpty(&TsProtocols))
    {
        Entry = RemoveHeadList(&TsProtocols);
        Protocol = CONTAINING_RECORD(Entry, TS_PROTOCOL, Entry);
        Protocol->Manager->Uninitialize();
        Protocol->Manager->Release();
        HeapFree(GetProcessHeap(), 0, Protocol);
    }

    TsRcmStarted = FALSE;
}
