/*
 * PROJECT:     ReactOS Remote Desktop
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Protocol manager, TCP listener and COM entry points
 */

#include "rdpcorets.h"

WINE_DEFAULT_DEBUG_CHANNEL(rdpcorets);

#define RDP_WINSTATIONS_KEY L"System\\CurrentControlSet\\Control\\Terminal Server\\WinStations"

LONG RdpCoreObjectCount;
static LONG RdpCoreLockCount;

PVOID
RdpCoreAlloc(
    _In_ SIZE_T Size)
{
    return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Size);
}

VOID
RdpCoreFree(
    _In_opt_ PVOID Block)
{
    if (Block)
        HeapFree(GetProcessHeap(), 0, Block);
}

void *
__cdecl
operator new(
    _In_ size_t Size)
{
    return RdpCoreAlloc(Size);
}

void
__cdecl
operator delete(
    _In_opt_ void *Block)
{
    RdpCoreFree(Block);
}

void
__cdecl
operator delete(
    _In_opt_ void *Block,
    _In_ size_t Size)
{
    UNREFERENCED_PARAMETER(Size);
    RdpCoreFree(Block);
}

/* Protocol manager */

CUMRDPProtocolManager::CUMRDPProtocolManager()
    : m_Refs(1),
      m_Bus(NULL),
      m_Settings(NULL)
{
    ZeroMemory(&m_MachinePolicy, sizeof(m_MachinePolicy));
    InitializeCriticalSection(&m_Lock);
    InterlockedIncrement(&RdpCoreObjectCount);
}

CUMRDPProtocolManager::~CUMRDPProtocolManager()
{
    Uninitialize();
    DeleteCriticalSection(&m_Lock);
    InterlockedDecrement(&RdpCoreObjectCount);
}

STDMETHODIMP
CUMRDPProtocolManager::QueryInterface(
    _In_ REFIID Riid,
    _Outptr_ void **Object)
{
    if (!Object)
        return E_POINTER;

    if (IsEqualIID(Riid, IID_IUnknown) || IsEqualIID(Riid, IID_IWRdsProtocolManager))
    {
        *Object = static_cast<IWRdsProtocolManager *>(this);
        AddRef();
        return S_OK;
    }

    *Object = NULL;
    return E_NOINTERFACE;
}

STDMETHODIMP_(ULONG)
CUMRDPProtocolManager::AddRef()
{
    return InterlockedIncrement(&m_Refs);
}

STDMETHODIMP_(ULONG)
CUMRDPProtocolManager::Release()
{
    LONG Refs = InterlockedDecrement(&m_Refs);

    if (Refs == 0)
        delete this;
    return Refs;
}

STDMETHODIMP
CUMRDPProtocolManager::Initialize(
    _In_ IWRdsProtocolSettings *Settings,
    _In_ PWRDS_SETTINGS WRdsSettings)
{
    EnterCriticalSection(&m_Lock);
    if (!Settings || !WRdsSettings)
    {
        ZeroMemory(&m_MachinePolicy, sizeof(m_MachinePolicy));
    }
    else
    {
        if (Settings != m_Settings)
        {
            if (m_Settings)
                m_Settings->Release();
            m_Settings = Settings;
            m_Settings->AddRef();
        }
        m_MachinePolicy = *WRdsSettings;
    }
    LeaveCriticalSection(&m_Lock);
    return S_OK;
}

/* The bus comes up with the first listener; connections need it for input */
CTiBus *
CUMRDPProtocolManager::Bus()
{
    CTiBus *Bus;

    EnterCriticalSection(&m_Lock);
    if (!m_Bus)
    {
        m_Bus = new CTiBus();
        if (m_Bus && FAILED(m_Bus->Initialize(RDP_TIBUS_READY_TIMEOUT)))
            WARN("Terminal input bus is not available\n");
    }
    Bus = (m_Bus && m_Bus->IsReady()) ? m_Bus : NULL;
    LeaveCriticalSection(&m_Lock);
    return Bus;
}

STDMETHODIMP
CUMRDPProtocolManager::CreateListener(
    _In_ WCHAR *ListenerName,
    _Out_ IWRdsProtocolListener **Listener)
{
    CUMRDPListener *New;
    HRESULT hr;

    if (!Listener)
        return E_POINTER;
    *Listener = NULL;
    if (!ListenerName || !ListenerName[0])
        return E_INVALIDARG;

    Bus();

    New = new CUMRDPListener(this);
    if (!New)
        return E_OUTOFMEMORY;

    hr = New->Initialize(ListenerName);
    if (FAILED(hr))
    {
        New->Release();
        return hr;
    }

    *Listener = New;
    return S_OK;
}

STDMETHODIMP
CUMRDPProtocolManager::NotifyServiceStateChange(
    _In_ WRDS_SERVICE_STATE *State)
{
    UNREFERENCED_PARAMETER(State);
    return S_OK;
}

STDMETHODIMP
CUMRDPProtocolManager::NotifySessionOfServiceStart(
    _In_ WRDS_SESSION_ID *SessionId)
{
    UNREFERENCED_PARAMETER(SessionId);
    return S_OK;
}

STDMETHODIMP
CUMRDPProtocolManager::NotifySessionOfServiceStop(
    _In_ WRDS_SESSION_ID *SessionId)
{
    UNREFERENCED_PARAMETER(SessionId);
    return S_OK;
}

STDMETHODIMP
CUMRDPProtocolManager::NotifySessionStateChange(
    _In_ WRDS_SESSION_ID *SessionId,
    _In_ ULONG EventId)
{
    UNREFERENCED_PARAMETER(SessionId);
    UNREFERENCED_PARAMETER(EventId);
    return S_OK;
}

STDMETHODIMP
CUMRDPProtocolManager::NotifySettingsChange(
    _In_ PWRDS_SETTINGS WRdsSettings)
{
    if (!WRdsSettings)
        return E_INVALIDARG;

    /* Machine policy; connections take their own copy through SendPolicyData */
    EnterCriticalSection(&m_Lock);
    m_MachinePolicy = *WRdsSettings;
    LeaveCriticalSection(&m_Lock);
    return S_OK;
}

STDMETHODIMP
CUMRDPProtocolManager::Uninitialize()
{
    CTiBus *Bus;
    IWRdsProtocolSettings *Settings;

    EnterCriticalSection(&m_Lock);
    Bus = m_Bus;
    Settings = m_Settings;
    m_Bus = NULL;
    m_Settings = NULL;
    LeaveCriticalSection(&m_Lock);

    delete Bus;
    if (Settings)
        Settings->Release();
    return S_OK;
}

/* Listener */

CUMRDPListener::CUMRDPListener(
    _In_ CUMRDPProtocolManager *Manager)
    : m_Refs(1),
      m_Manager(Manager),
      m_Callback(NULL),
      m_Listener(NULL),
      m_Port(RDP_DEFAULT_PORT)
{
    m_Name[0] = UNICODE_NULL;
    m_Manager->AddRef();
    InitializeCriticalSection(&m_Lock);
    InterlockedIncrement(&RdpCoreObjectCount);
}

CUMRDPListener::~CUMRDPListener()
{
    StopListen();
    m_Manager->Release();
    DeleteCriticalSection(&m_Lock);
    InterlockedDecrement(&RdpCoreObjectCount);
}

HRESULT
CUMRDPListener::Initialize(
    _In_z_ PCWSTR Name)
{
    WCHAR KeyName[MAX_PATH];
    DWORD Port = 0;
    DWORD Size = sizeof(Port);

    lstrcpynW(m_Name, Name, _countof(m_Name));

    _snwprintf(KeyName, _countof(KeyName), L"%s\\%s", RDP_WINSTATIONS_KEY, Name);
    KeyName[_countof(KeyName) - 1] = UNICODE_NULL;

    if (RegGetValueW(HKEY_LOCAL_MACHINE, KeyName, L"PortNumber", RRF_RT_REG_DWORD, NULL, &Port, &Size) == ERROR_SUCCESS &&
        Port != 0 && Port <= 0xFFFF)
    {
        m_Port = (USHORT)Port;
    }

    TRACE("Listener %S on port %u\n", m_Name, m_Port);
    return S_OK;
}

STDMETHODIMP
CUMRDPListener::QueryInterface(
    _In_ REFIID Riid,
    _Outptr_ void **Object)
{
    if (!Object)
        return E_POINTER;

    if (IsEqualIID(Riid, IID_IUnknown) || IsEqualIID(Riid, IID_IWRdsProtocolListener))
    {
        *Object = static_cast<IWRdsProtocolListener *>(this);
        AddRef();
        return S_OK;
    }

    *Object = NULL;
    return E_NOINTERFACE;
}

STDMETHODIMP_(ULONG)
CUMRDPListener::AddRef()
{
    return InterlockedIncrement(&m_Refs);
}

STDMETHODIMP_(ULONG)
CUMRDPListener::Release()
{
    LONG Refs = InterlockedDecrement(&m_Refs);

    if (Refs == 0)
        delete this;
    return Refs;
}

STDMETHODIMP
CUMRDPListener::GetSettings(
    _In_ WRDS_LISTENER_SETTING_LEVEL Level,
    _Out_ PWRDS_LISTENER_SETTINGS Settings)
{
    if (!Settings)
        return E_POINTER;
    if (Level != WRDS_LISTENER_SETTING_LEVEL_1)
        return E_INVALIDARG;

    /* No connection limit and no listener security descriptor of our own */
    ZeroMemory(Settings, sizeof(*Settings));
    Settings->WRdsListenerSettingLevel = WRDS_LISTENER_SETTING_LEVEL_1;
    return S_OK;
}

STDMETHODIMP
CUMRDPListener::StartListen(
    _In_ IWRdsProtocolListenerCallback *Callback)
{
    IRdpListener *Listener = NULL;
    HRESULT hr;

    if (!Callback)
        return E_INVALIDARG;

    EnterCriticalSection(&m_Lock);
    if (m_Listener)
    {
        LeaveCriticalSection(&m_Lock);
        return HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);
    }
    m_Callback = Callback;
    m_Callback->AddRef();
    LeaveCriticalSection(&m_Lock);

    hr = RdpBaseCreateTcpListener(m_Port, &Listener);
    if (SUCCEEDED(hr))
        hr = Listener->Start(this);

    EnterCriticalSection(&m_Lock);
    if (SUCCEEDED(hr))
    {
        m_Listener = Listener;
        Listener = NULL;
    }
    else
    {
        ERR("Listening on port %u failed: 0x%lx\n", m_Port, hr);
        m_Callback->Release();
        m_Callback = NULL;
    }
    LeaveCriticalSection(&m_Lock);

    if (Listener)
        Listener->Release();
    return hr;
}

STDMETHODIMP
CUMRDPListener::StopListen()
{
    IRdpListener *Listener;
    IWRdsProtocolListenerCallback *Callback;

    EnterCriticalSection(&m_Lock);
    Listener = m_Listener;
    Callback = m_Callback;
    m_Listener = NULL;
    m_Callback = NULL;
    LeaveCriticalSection(&m_Lock);

    if (Listener)
    {
        Listener->Stop();
        Listener->Release();
    }
    if (Callback)
        Callback->Release();
    return S_OK;
}

/* A client connected: hand a connection object to termsrv */
VOID
STDMETHODCALLTYPE
CUMRDPListener::OnConnected(
    _In_ IRdpTransport *Transport)
{
    IWRdsProtocolListenerCallback *Callback;
    IWRdsProtocolConnectionCallback *ConnectionCallback = NULL;
    PWRDS_CONNECTION_SETTINGS Settings;
    CUMRDPConnection *Connection;
    HRESULT hr;

    EnterCriticalSection(&m_Lock);
    Callback = m_Callback;
    if (Callback)
        Callback->AddRef();
    LeaveCriticalSection(&m_Lock);

    if (!Callback)
    {
        Transport->Close();
        return;
    }

    Settings = (PWRDS_CONNECTION_SETTINGS)RdpCoreAlloc(sizeof(*Settings));
    Connection = new CUMRDPConnection(m_Manager, Transport);
    if (!Settings || !Connection || FAILED(Connection->Initialize()))
    {
        Transport->Close();
        goto Done;
    }

    Settings->WRdsConnectionSettingLevel = WRDS_CONNECTION_SETTING_LEVEL_1;
    Settings->WRdsConnectionSetting.WRdsConnectionSettings1.WRdsListenerSettings.WRdsListenerSettingLevel =
        WRDS_LISTENER_SETTING_LEVEL_1;
    CoCreateGuid(&Settings->WRdsConnectionSetting.WRdsConnectionSettings1.EventLogActivityId);

    hr = Callback->OnConnected(Connection, Settings, &ConnectionCallback);
    if (FAILED(hr) || !ConnectionCallback)
    {
        WARN("termsrv refused the connection: 0x%lx\n", hr);
        Connection->Close();
        goto Done;
    }

    Connection->SetCallback(ConnectionCallback);
    ConnectionCallback->Release();

Done:
    if (Connection)
        Connection->Release();
    RdpCoreFree(Settings);
    Callback->Release();
}

/* Class factory */

class CRdpCoreClassFactory : public IClassFactory
{
public:
    STDMETHODIMP QueryInterface(_In_ REFIID Riid, _Outptr_ void **Object) override
    {
        if (IsEqualIID(Riid, IID_IUnknown) || IsEqualIID(Riid, IID_IClassFactory))
        {
            *Object = static_cast<IClassFactory *>(this);
            return S_OK;
        }
        *Object = NULL;
        return E_NOINTERFACE;
    }

    STDMETHODIMP_(ULONG) AddRef() override
    {
        return 2;
    }

    STDMETHODIMP_(ULONG) Release() override
    {
        return 1;
    }

    STDMETHODIMP CreateInstance(_In_opt_ IUnknown *Outer, _In_ REFIID Riid, _Outptr_ void **Object) override;

    STDMETHODIMP LockServer(_In_ BOOL Lock) override
    {
        if (Lock)
            InterlockedIncrement(&RdpCoreLockCount);
        else
            InterlockedDecrement(&RdpCoreLockCount);
        return S_OK;
    }
};

STDMETHODIMP
CRdpCoreClassFactory::CreateInstance(
    _In_opt_ IUnknown *Outer,
    _In_ REFIID Riid,
    _Outptr_ void **Object)
{
    CUMRDPProtocolManager *Manager;
    HRESULT hr;

    if (!Object)
        return E_POINTER;
    *Object = NULL;
    if (Outer)
        return CLASS_E_NOAGGREGATION;

    Manager = new CUMRDPProtocolManager();
    if (!Manager)
        return E_OUTOFMEMORY;
    hr = Manager->QueryInterface(Riid, Object);
    Manager->Release();
    return hr;
}

static CRdpCoreClassFactory RdpCoreFactory;

STDAPI
DllGetClassObject(
    _In_ REFCLSID Clsid,
    _In_ REFIID Riid,
    _Outptr_ LPVOID *Object)
{
    if (!Object)
        return E_POINTER;
    *Object = NULL;

    if (!IsEqualCLSID(Clsid, CLSID_UMRDPProtocolManager))
        return CLASS_E_CLASSNOTAVAILABLE;
    return RdpCoreFactory.QueryInterface(Riid, Object);
}

STDAPI
DllCanUnloadNow(VOID)
{
    return (RdpCoreObjectCount == 0 && RdpCoreLockCount == 0) ? S_OK : S_FALSE;
}

EXTERN_C
BOOL
WINAPI
DllMain(
    _In_ HINSTANCE Instance,
    _In_ DWORD Reason,
    _In_ LPVOID Reserved)
{
    UNREFERENCED_PARAMETER(Reserved);

    if (Reason == DLL_PROCESS_ATTACH)
        DisableThreadLibraryCalls(Instance);
    return TRUE;
}
