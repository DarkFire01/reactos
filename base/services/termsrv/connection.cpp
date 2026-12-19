/*
 * PROJECT:     ReactOS Remote Desktop Services
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Incoming connections and the remote terminals made from them
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "termsrv.h"

#define NDEBUG
#include <debug.h>

/* Fast reconnect type a connection reports when its user is known */
#define TS_FAST_RECONNECT_USER          1

/* What the protocol of the session was told about its display driver */
#define TS_SYNC_CONNECTED               0x04
#define TS_SYNC_DRIVER_LOADED           0x08
#define TS_SYNC_DRIVER_UNLOADED         0x10

#ifndef FILE_FLAG_SESSION_AWARE
#define FILE_FLAG_SESSION_AWARE         0x00800000
#endif

static LONG TsNextConnectionId = -1;

/* FUNCTIONS ****************************************************************/

CTsConnection::CTsConnection(
    _In_ CTsListener *Listener,
    _In_ IWRdsProtocolConnection *Connection,
    _In_opt_ PWRDS_CONNECTION_SETTINGS Settings)
{
    InitializeListHead(&Entry);
    ConnectionId = (ULONG)InterlockedIncrement(&TsNextConnectionId);
    SessionId = -1;
    ZeroMemory(&SessionGuid, sizeof(SessionGuid));
    TerminalName[0] = UNICODE_NULL;
    ZeroMemory(&ClientData, sizeof(ClientData));
    HaveClientData = FALSE;

    m_Ref = 1;
    InitializeCriticalSection(&m_Lock);
    m_Listener = Listener;
    m_Listener->AddRef();
    InterlockedIncrement(&m_Listener->Connections);
    m_Protocol = Connection;
    m_Protocol->AddRef();
    m_Session = NULL;

    /* RDP specific methods are optional */
    if (FAILED(m_Protocol->QueryInterface(IID_IWRdsConnectionRdp, (void **)&m_Rdp)))
        m_Rdp = NULL;

    /* The protocol learns up front whether the session display is an indirect display */
    if (FAILED(m_Protocol->QueryInterface(IID_IWRdsWddmIddProps, (void **)&m_IddProps)))
        m_IddProps = NULL;
    if (FAILED(m_Protocol->QueryInterface(IID_IWRdsWddmIddProps1, (void **)&m_IddProps1)))
        m_IddProps1 = NULL;
    if (m_IddProps)
        m_IddProps->EnableWddmIdd(TsIsWddmMode());

    m_Display = NULL;
    InitializeCriticalSection(&m_SyncLock);
    m_SyncSession = MAXULONG;
    m_SyncFlags = 0;
    m_DisplayInterface[0] = UNICODE_NULL;

    m_ReadyEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    m_Broken = FALSE;
    m_Closed = FALSE;
    m_Attached = FALSE;
    m_Prepared = FALSE;
    m_ErrorInfo = ERRINFO_NONE;
    m_LogonPending = FALSE;
    m_LogonUser[0] = UNICODE_NULL;
    m_LogonDomain[0] = UNICODE_NULL;
    m_Keyboard = NULL;
    m_Mouse = NULL;
    m_Beep = NULL;
    m_Video = NULL;

    m_Settings = NULL;
    if (Settings)
    {
        m_Settings = (PWRDS_CONNECTION_SETTINGS)HeapAlloc(GetProcessHeap(), 0, sizeof(*m_Settings));
        if (m_Settings)
            CopyMemory(m_Settings, Settings, sizeof(*m_Settings));
    }

    StringCchPrintfW(TerminalName, ARRAYSIZE(TerminalName), L"%s#%lu", Listener->Name, ConnectionId);
}

CTsConnection::~CTsConnection()
{
    StopDisplayDevice(FALSE);
    ReleaseChannels();

    if (m_Settings)
        HeapFree(GetProcessHeap(), 0, m_Settings);
    if (m_ReadyEvent)
        CloseHandle(m_ReadyEvent);

    SecureZeroMemory(&ClientData, sizeof(ClientData));
    if (m_Session)
        m_Session->Release();
    if (m_Rdp)
        m_Rdp->Release();
    if (m_IddProps)
        m_IddProps->Release();
    if (m_IddProps1)
        m_IddProps1->Release();
    m_Protocol->Release();
    InterlockedDecrement(&m_Listener->Connections);
    m_Listener->Release();
    DeleteCriticalSection(&m_SyncLock);
    DeleteCriticalSection(&m_Lock);
}

STDMETHODIMP
CTsConnection::QueryInterface(
    REFIID Riid,
    void **Object)
{
    if (!Object)
        return E_POINTER;

    if (IsEqualIID(Riid, IID_IUnknown) || IsEqualIID(Riid, IID_IWRdsProtocolConnectionCallback))
    {
        *Object = static_cast<IWRdsProtocolConnectionCallback *>(this);
        AddRef();
        return S_OK;
    }

    if (IsEqualIID(Riid, IID_IRcmTerminal))
    {
        *Object = static_cast<IRcmTerminal *>(this);
        AddRef();
        return S_OK;
    }

    *Object = NULL;
    return E_NOINTERFACE;
}

STDMETHODIMP_(ULONG)
CTsConnection::AddRef()
{
    return InterlockedIncrement(&m_Ref);
}

STDMETHODIMP_(ULONG)
CTsConnection::Release()
{
    ULONG Ref = InterlockedDecrement(&m_Ref);

    if (!Ref)
        delete this;
    return Ref;
}

/* The protocol finished its handshake, Accept may go on */
STDMETHODIMP
CTsConnection::OnReady()
{
    HRESULT Result = E_FAIL;

    EnterCriticalSection(&m_Lock);
    if (m_ReadyEvent)
    {
        SetEvent(m_ReadyEvent);
        Result = S_OK;
    }
    LeaveCriticalSection(&m_Lock);

    return Result;
}

/**
 * @brief
 * The client went away. A connection that has a session takes it into the
 * disconnected state, one that is still being accepted just fails.
 */
STDMETHODIMP
CTsConnection::BrokenConnection(
    ULONG Reason,
    ULONG Source)
{
    BOOL Attached;
    HANDLE Thread;

    EnterCriticalSection(&m_Lock);
    if (m_Broken || m_Closed)
    {
        LeaveCriticalSection(&m_Lock);
        return HRESULT_FROM_WIN32(ERROR_NOT_CONNECTED);
    }

    if (m_ReadyEvent)
        SetEvent(m_ReadyEvent);
    m_Broken = TRUE;
    Attached = m_Attached;
    LeaveCriticalSection(&m_Lock);

    DPRINT1("termsrv: %S broken, reason %lu source %lu, session %ld\n", TerminalName, Reason, Source, SessionId);

    if (!Attached)
        return S_OK;

    /* The protocol calls in on its own thread, the disconnect runs on another */
    AddRef();
    Thread = CreateThread(NULL, 0, BrokenWorker, this, 0, NULL);
    if (!Thread)
    {
        Release();
        return HRESULT_FROM_WIN32(GetLastError());
    }

    CloseHandle(Thread);
    return S_OK;
}

/* Screen updates are csrss business, which does not take them from here yet */
STDMETHODIMP
CTsConnection::StopScreenUpdates()
{
    return S_OK;
}

STDMETHODIMP
CTsConnection::RedrawWindow(
    WRDS_SMALL_RECT *Rect)
{
    UNREFERENCED_PARAMETER(Rect);
    return S_OK;
}

STDMETHODIMP
CTsConnection::GetConnectionId(
    ULONG *pConnectionId)
{
    if (!pConnectionId)
        return E_POINTER;

    *pConnectionId = ConnectionId;
    return S_OK;
}

HRESULT
CTsConnection::StartAccept()
{
    HANDLE Thread;

    if (!m_ReadyEvent)
        return E_OUTOFMEMORY;

    AddRef();
    Thread = CreateThread(NULL, 0, AcceptWorker, this, 0, NULL);
    if (!Thread)
    {
        Release();
        return HRESULT_FROM_WIN32(GetLastError());
    }

    CloseHandle(Thread);
    return S_OK;
}

DWORD
WINAPI
CTsConnection::AcceptWorker(
    _In_ PVOID Context)
{
    CTsConnection *This = static_cast<CTsConnection *>(Context);
    HRESULT Result;
    BOOL Uninitialize;

    Uninitialize = SUCCEEDED(CoInitializeEx(NULL, COINIT_MULTITHREADED));

    Result = This->Accept();
    if (FAILED(Result))
    {
        DPRINT1("termsrv: %S rejected, 0x%08lx\n", This->TerminalName, Result);
        This->Close();
    }

    This->Release();

    if (Uninitialize)
        CoUninitialize();
    return 0;
}

DWORD
WINAPI
CTsConnection::BrokenWorker(
    _In_ PVOID Context)
{
    CTsConnection *This = static_cast<CTsConnection *>(Context);
    BOOL Uninitialize;

    Uninitialize = SUCCEEDED(CoInitializeEx(NULL, COINIT_MULTITHREADED));

    This->DisconnectSession(0);
    This->Release();

    if (Uninitialize)
        CoUninitialize();
    return 0;
}

/* Fills the client data of the policy from what the protocol reports */
static
HRESULT
TsQueryLicenseCapabilities(
    _In_ IWRdsProtocolLicenseConnection *License,
    _Inout_ PTS_LICENSE_EXCHANGE Exchange)
{
    WRDS_LICENSE_CAPABILITIES Capabilities;
    PWRDS_LICENSE_CAPABILITIES Target;
    ULONG Size = sizeof(Capabilities);
    HRESULT Result;

    ZeroMemory(&Capabilities, sizeof(Capabilities));
    Capabilities.cbClientName = sizeof(Capabilities.rgbClientName);

    Result = License->RequestLicensingCapabilities(&Capabilities, &Size);
    if (FAILED(Result))
        return Result;

    Target = (PWRDS_LICENSE_CAPABILITIES)Exchange->ClientData;
    if (!Target)
        return E_INVALIDARG;

    Target->KeyExchangeAlg = Capabilities.KeyExchangeAlg;
    Target->ProtocolVer = Capabilities.ProtocolVer;
    Target->fAuthenticateServer = Capabilities.fAuthenticateServer;

    /* Unknown certificate types reach the policy as invalid */
    if (Capabilities.CertType == WTS_CERT_TYPE_PROPRIETORY || Capabilities.CertType == WTS_CERT_TYPE_X509)
        Target->CertType = Capabilities.CertType;
    else
        Target->CertType = WTS_CERT_TYPE_INVALID;

    Target->cbClientName = sizeof(Target->rgbClientName);
    CopyMemory(Target->rgbClientName, Capabilities.rgbClientName, sizeof(Target->rgbClientName));

    Exchange->ClientDataSize = sizeof(*Target);
    return S_OK;
}

/* Asks the protocol for the client license, growing the buffer once if it has to */
static
HRESULT
TsRequestClientLicense(
    _In_ IWRdsProtocolLicenseConnection *License,
    _Inout_ PTS_LICENSE_EXCHANGE Exchange)
{
    ULONG Size = Exchange->ClientDataSize;
    PBYTE Buffer;
    HRESULT Result;

    Result = License->RequestClientLicense(Exchange->Response,
                                           Exchange->ResponseSize,
                                           Exchange->ClientData,
                                           &Size);
    if (Result != HRESULT_FROM_NT(STATUS_BUFFER_TOO_SMALL) &&
        Result != HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER))
    {
        if (SUCCEEDED(Result))
            Exchange->ClientDataSize = Size;
        return Result;
    }

    Buffer = (PBYTE)CoTaskMemAlloc(Size);
    if (!Buffer)
        return E_OUTOFMEMORY;

    if (Exchange->ClientData)
        CoTaskMemFree(Exchange->ClientData);
    Exchange->ClientData = Buffer;

    Result = License->RequestClientLicense(Exchange->Response, Exchange->ResponseSize, Buffer, &Size);
    if (SUCCEEDED(Result))
        Exchange->ClientDataSize = Size;
    return Result;
}

/**
 * @brief
 * Licensing of a new connection, like CConnectionEx::ProcessData: the
 * policy says what comes next and the protocol carries it out, until the
 * exchange completes or the policy has an error for the client.
 */
HRESULT
CTsConnection::RunLicensing()
{
    IWRdsProtocolLicenseConnection *License = NULL;
    TS_LICENSE_EXCHANGE Exchange;
    HRESULT Result;

    ZeroMemory(&Exchange, sizeof(Exchange));
    Exchange.State = TsLicenseBegin;
    Exchange.ClientError = ERRINFO_LICENSE_CANT_FINISH_PROTOCOL;

    Result = m_Protocol->GetLicenseConnection(&License);
    if (SUCCEEDED(Result) && !License)
        Result = E_UNEXPECTED;
    if (FAILED(Result))
    {
        DPRINT1("termsrv: %S has no licensing, 0x%08lx\n", TerminalName, Result);
        goto Exit;
    }

    while (Exchange.State != TsLicenseComplete)
    {
        Result = TsLicenseStep(&Exchange);
        if (FAILED(Result))
            break;

        switch (Exchange.State)
        {
            case TsLicenseQueryCapabilities:
                Result = TsQueryLicenseCapabilities(License, &Exchange);
                break;

            case TsLicenseSendLicense:
                Result = License->SendClientLicense(Exchange.Response, Exchange.ResponseSize);
                break;

            case TsLicenseRequestLicense:
                Result = TsRequestClientLicense(License, &Exchange);
                break;

            case TsLicenseComplete:
                if (!Exchange.Response || Exchange.ResponseSize < sizeof(ULONG))
                    Result = E_UNEXPECTED;
                else
                    Result = License->ProtocolComplete(*(PULONG)Exchange.Response);
                break;

            default:
                Result = E_NOTIMPL;
                break;
        }

        if (FAILED(Result))
        {
            DPRINT1("termsrv: licensing of %S failed in state %ld, 0x%08lx\n",
                    TerminalName,
                    (LONG)Exchange.State,
                    Result);
            break;
        }

        if (Exchange.Response)
        {
            CoTaskMemFree(Exchange.Response);
            Exchange.Response = NULL;
            Exchange.ResponseSize = 0;
        }

        /* The policy refused the client */
        if (Exchange.ClientError != ERRINFO_NONE)
        {
            Result = E_ABORT;
            break;
        }

        Exchange.State = TsLicenseNextState(Exchange.State);
    }

Exit:
    TsLicenseFreeExchange(&Exchange);
    if (License)
        License->Release();

    if (FAILED(Result))
        SetErrorInfo(Exchange.ClientError);

    return Result;
}

/**
 * @brief
 * Before the connection sequence: TLS settings, monitor limits and the
 * listener security go to the protocol, then the policy, which starts it.
 */
HRESULT
CTsConnection::PrepareProtocol()
{
    RDP_SSL_INFO SslInfo;
    WTS_POLICY_DATA Policy;
    BYTE Monitors[RDP_CONNECTION_KEY_SIZE];
    PBYTE Security = NULL;
    ULONG SecuritySize = 0;
    BYTE MinEncryptionLevel;
    HRESULT Result;

    if (!m_Rdp)
        return S_OK;

    MinEncryptionLevel = TsMinEncryptionLevel(m_Listener->Name);
    TsReadSslInfo(m_Listener->Name, &SslInfo, &MinEncryptionLevel);
    TsReadMonitorConfig(m_Listener->Name, Monitors);

    if (!TsIsSessionDirectoryRedirector())
    {
        if (!m_Listener->Security || !m_Listener->SecuritySize)
            return HRESULT_FROM_WIN32(ERROR_INVALID_SECURITY_DESCR);

        Security = (PBYTE)m_Listener->Security;
        SecuritySize = m_Listener->SecuritySize;
    }

    Result = m_Rdp->PrepareForAccept((PBYTE)&SslInfo,
                                     sizeof(SslInfo),
                                     Monitors,
                                     sizeof(Monitors),
                                     Security,
                                     SecuritySize);
    SecureZeroMemory(&SslInfo, sizeof(SslInfo));
    if (FAILED(Result))
    {
        DPRINT1("termsrv: PrepareForAccept of %S failed, 0x%08lx\n", TerminalName, Result);
        return Result;
    }

    TsBuildPolicyData(m_Listener->Name, MinEncryptionLevel, &Policy);
    Result = m_Rdp->SendPolicyData(&Policy);
    if (FAILED(Result))
        DPRINT1("termsrv: SendPolicyData of %S failed, 0x%08lx\n", TerminalName, Result);

    return Result;
}

static
VOID
TsFreePropertyValue(
    _Inout_ PWRDS_PROPERTY_VALUE Value)
{
    if (Value->Type == WTS_VALUE_TYPE_STRING && Value->u.strVal.pstrVal)
        CoTaskMemFree(Value->u.strVal.pstrVal);
    else if (Value->Type == WTS_VALUE_TYPE_BINARY && Value->u.bVal.pbVal)
        CoTaskMemFree(Value->u.bVal.pbVal);

    ZeroMemory(Value, sizeof(*Value));
}

/**
 * @brief
 * Fast reconnect: when the protocol already knows the user, a session the
 * user left behind gets the connection instead of a new one.
 */
HRESULT
CTsConnection::FindReconnectTarget(
    _Out_ ILsmSession **Target)
{
    WCHAR User[USERNAME_LENGTH + 1], Domain[DOMAIN_LENGTH + 1];
    DWORD UserLength = ARRAYSIZE(User), DomainLength = ARRAYSIZE(Domain);
    WRDS_PROPERTY_VALUE Value;
    SID_NAME_USE Use;
    PSID Sid = NULL;
    HRESULT Result;
    BOOL Found;

    *Target = NULL;

    if (!TsSingleSessionPerUser())
        return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);

    ZeroMemory(&Value, sizeof(Value));
    Result = m_Protocol->QueryProperty(PROPERTY_TYPE_GET_FAST_RECONNECT, 0, 1, NULL, &Value);
    if (FAILED(Result) || Value.Type != WTS_VALUE_TYPE_ULONG || Value.u.ulVal != TS_FAST_RECONNECT_USER)
    {
        TsFreePropertyValue(&Value);
        return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
    }

    ZeroMemory(&Value, sizeof(Value));
    Result = m_Protocol->QueryProperty(PROPERTY_TYPE_GET_FAST_RECONNECT_USER_SID, 0, 1, NULL, &Value);
    if (FAILED(Result) || Value.Type != WTS_VALUE_TYPE_STRING || !Value.u.strVal.pstrVal)
    {
        TsFreePropertyValue(&Value);
        return FAILED(Result) ? Result : E_UNEXPECTED;
    }

    Found = ConvertStringSidToSidW(Value.u.strVal.pstrVal, &Sid);
    TsFreePropertyValue(&Value);
    if (!Found)
        return HRESULT_FROM_WIN32(GetLastError());

    Found = LookupAccountSidW(NULL, Sid, User, &UserLength, Domain, &DomainLength, &Use);
    LocalFree(Sid);
    if (!Found)
        return HRESULT_FROM_WIN32(GetLastError());

    return TsLsmFindUserSession(User, Domain, Target);
}

static
USHORT
TsColorDepthBits(
    _In_ USHORT ColorDepth)
{
    switch (ColorDepth)
    {
        case 1:
            return 4;
        case 2:
            return 8;
        case 4:
            return 16;
        case 8:
            return 24;
        case 16:
            return 15;
        case 32:
            return 32;
        default:
            return 8;
    }
}

/**
 * @brief Names the indirect display device csrss creates for the session: the hardware id the
 *        protocol reports, an instance id made unique by the session, and a new terminal LUID.
 *        The display is watched from here on, like CRemoteTerminal::StartRemoteDisplayDevice.
 *
 * @param[in] Target The session taking the terminal.
 * @param[in,out] Connect Gets DisplayHardwareId, DisplayInstanceId, TerminalLuid and
 *                CreateDisplayDevice.
 *
 * @return E_POINTER when the protocol has no indirect display interface.
 */
HRESULT
CTsConnection::PrepareDisplayDevice(
    _In_ ULONG Target,
    _Inout_ LSM_TERMINAL_CONNECT *Connect)
{
    CTsDisplayDevice *Display;
    LUID TerminalLuid;
    HRESULT Result = E_POINTER;

    if (m_IddProps1)
        Result = m_IddProps1->GetHardwareId(Connect->DisplayHardwareId, ARRAYSIZE(Connect->DisplayHardwareId));
    else if (m_IddProps)
        Result = m_IddProps->GetHardwareId(Connect->DisplayHardwareId, ARRAYSIZE(Connect->DisplayHardwareId));
    if (FAILED(Result))
        return Result;

    Result = StringCchPrintfW(Connect->DisplayInstanceId,
                              ARRAYSIZE(Connect->DisplayInstanceId),
                              L"%s&SessionId_%04d",
                              Connect->DisplayHardwareId,
                              Target);
    if (FAILED(Result))
        return Result;

    if (!AllocateLocallyUniqueId(&TerminalLuid))
        return HRESULT_FROM_WIN32(GetLastError());

    /* A display of an earlier connect has nothing more to wait for */
    StopDisplayDevice(FALSE);

    Result = TsDisplayDeviceStart(this, Connect->DisplayInstanceId, Target, &TerminalLuid, &Display);
    if (FAILED(Result))
        return Result;

    EnterCriticalSection(&m_Lock);
    m_Display = Display;
    LeaveCriticalSection(&m_Lock);

    Connect->TerminalLuid = ((ULONGLONG)(ULONG)TerminalLuid.HighPart << 32) | TerminalLuid.LowPart;
    Connect->CreateDisplayDevice = 1;
    return S_OK;
}

/**
 * @brief
 * The session takes this terminal. Like CRemoteTerminal::DoConnect: the
 * protocol learns the session, then its channels go back for csrss, which
 * duplicates them out of this process.
 */
STDMETHODIMP
CTsConnection::DoConnect(
    LONG Target,
    LSM_TERMINAL_CONNECT *Connect)
{
    HANDLE_PTR Keyboard = 0, Mouse = 0, Beep = 0, Video = 0;
    WRDS_SESSION_ID Id;
    HRESULT Result;

    if (!Connect)
        return E_POINTER;

    ZeroMemory(Connect, sizeof(*Connect));

    if (!TsCallerIsSystem())
        return E_ACCESSDENIED;

    if (m_Broken || m_Closed)
        return HRESULT_FROM_WIN32(ERROR_NOT_CONNECTED);

    Id.SessionUniqueGuid = SessionGuid;
    Id.SessionId = (ULONG)Target;

    Result = m_Protocol->NotifySessionId(&Id, 0);
    if (FAILED(Result))
        return Result;

    ReleaseChannels();

    Result = m_Protocol->GetInputHandles(&Keyboard, &Mouse, &Beep);
    if (FAILED(Result))
        return Result;

    m_Keyboard = (HANDLE)Keyboard;
    m_Mouse = (HANDLE)Mouse;
    m_Beep = (HANDLE)Beep;

    /* Remote sessions on the indirect display driver have no video channel but a display device */
    if (!TsIsWddmMode())
    {
        Result = m_Protocol->GetVideoHandle(&Video);
        if (FAILED(Result))
        {
            ReleaseChannels();
            return Result;
        }
        m_Video = (HANDLE)Video;
    }
    else
    {
        Result = PrepareDisplayDevice((ULONG)Target, Connect);
        if (FAILED(Result))
        {
            DPRINT1("termsrv: no display device for session %ld, 0x%08lx\n", Target, Result);
            ReleaseChannels();
            return Result;
        }
    }

    Connect->OwnerProcessId = GetCurrentProcessId();
    Connect->VideoChannel = (ULONG_PTR)m_Video;
    Connect->MouseChannel = (ULONG_PTR)m_Mouse;
    Connect->KeyboardChannel = (ULONG_PTR)m_Keyboard;
    Connect->BeepChannel = (ULONG_PTR)m_Beep;
    Connect->ThinwireChannel = (ULONG_PTR)m_Video;
    StringCchCopyW(Connect->TerminalName, ARRAYSIZE(Connect->TerminalName), TerminalName);
    Connect->ProtocolType = PROTOCOL_RDP;

    if (HaveClientData)
    {
        if (ClientData.fEnableWindowsKey)
            Connect->Flags |= LSM_TERMINAL_WINDOWS_KEY;
        if (ClientData.fMouse)
            Connect->Flags |= LSM_TERMINAL_MOUSE;
        if (ClientData.fDoubleClickDetect)
            Connect->Flags |= LSM_TERMINAL_DOUBLE_CLICK;

        StringCchCopyW(Connect->ProtocolName, ARRAYSIZE(Connect->ProtocolName), ClientData.ProtocolName);
        StringCchCopyW(Connect->DisplayDriverName, ARRAYSIZE(Connect->DisplayDriverName), ClientData.DisplayDriverName);
        StringCchCopyW(Connect->AudioDriverName, ARRAYSIZE(Connect->AudioDriverName), ClientData.AudioDriverName);
        StringCchCopyW(Connect->DisplayDeviceName, ARRAYSIZE(Connect->DisplayDeviceName), ClientData.DisplayDeviceName);
        Connect->HRes = ClientData.HRes;
        Connect->VRes = ClientData.VRes;
        Connect->ColorDepth = TsColorDepthBits(ClientData.ColorDepth);
        Connect->KeyboardType = ClientData.KeyboardType;
        Connect->KeyboardSubType = ClientData.KeyboardSubType;
        Connect->KeyboardFunctionKey = ClientData.KeyboardFunctionKey;
        Connect->ClientProductId = ClientData.ClientProductId;
        Connect->ClientBuild = ClientData.ClientBuildNumber;
    }
    else
    {
        Connect->ColorDepth = TsColorDepthBits(0);
    }

    if (!Connect->ProtocolName[0])
        StringCchCopyW(Connect->ProtocolName, ARRAYSIZE(Connect->ProtocolName), L"RDP");

    return S_OK;
}

/* The session lets go of this terminal, csrss is told right after */
STDMETHODIMP
CTsConnection::DoDisconnect(
    LONG Target,
    ULONG Reason)
{
    UNREFERENCED_PARAMETER(Target);

    if (!TsCallerIsSystem())
        return E_ACCESSDENIED;

    PrepareDisconnect(Reason);
    SetErrorInfo(Reason);
    return S_OK;
}

/* The protocol tells the client who logged on, like CConnectionEx::OnLogonCompleted */
HRESULT
CTsConnection::NotifyLogon(
    _In_ LONG Target,
    _In_ PCWSTR UserName,
    _In_ PCWSTR Domain)
{
    WRDS_SESSION_ID Id;
    HRESULT Result;

    Id.SessionUniqueGuid = SessionGuid;
    Id.SessionId = (ULONG)Target;

    Result = m_Protocol->LogonNotify(0, (WCHAR *)UserName, (WCHAR *)Domain, &Id, m_Settings);
    if (FAILED(Result))
        DPRINT1("termsrv: LogonNotify of %S failed, 0x%08lx\n", TerminalName, Result);

    return Result;
}

/**
 * @brief
 * winlogon finished the logon or reconnect of the session. A report that
 * comes while the terminal is still being attached waits for the attach.
 */
STDMETHODIMP
CTsConnection::LoggedOnCompleted(
    LONG Target,
    const WCHAR *UserName,
    const WCHAR *Domain)
{
    BOOL Attached;

    if (!TsCallerIsSystem())
        return E_ACCESSDENIED;

    if (!UserName || !Domain)
        return E_POINTER;

    EnterCriticalSection(&m_Lock);
    if (m_Broken || m_Closed || (!m_Attached && !m_Session))
    {
        LeaveCriticalSection(&m_Lock);
        return HRESULT_FROM_WIN32(ERROR_NOT_CONNECTED);
    }

    Attached = m_Attached;
    if (!Attached)
    {
        StringCchCopyW(m_LogonUser, ARRAYSIZE(m_LogonUser), UserName);
        StringCchCopyW(m_LogonDomain, ARRAYSIZE(m_LogonDomain), Domain);
        m_LogonPending = TRUE;
    }
    LeaveCriticalSection(&m_Lock);

    if (!Attached)
        return S_OK;

    return NotifyLogon(Target, UserName, Domain);
}

/**
 * @brief
 * Hands this terminal to a session. The session manager calls DoConnect
 * back for the channels, then the protocol is told the session is connected.
 */
HRESULT
CTsConnection::AttachTerminal(
    _In_ ILsmSession *Session)
{
    LONG Target = -1;
    HRESULT Result;
    BOOL Broken, Pending;

    Result = Session->GetId(&Target);
    if (FAILED(Result))
        return Result;

    Result = Session->GetActivityId(&SessionGuid);
    if (FAILED(Result))
        return Result;

    Session->AddRef();
    EnterCriticalSection(&m_Lock);
    if (m_Session)
        m_Session->Release();
    m_Session = Session;
    LeaveCriticalSection(&m_Lock);

    Result = Session->ConnectToTerminal(static_cast<IRcmTerminal *>(this));
    if (FAILED(Result))
    {
        DPRINT1("termsrv: session %ld did not take %S, 0x%08lx\n", Target, TerminalName, Result);

        EnterCriticalSection(&m_Lock);
        m_Session = NULL;
        LeaveCriticalSection(&m_Lock);
        Session->Release();

        ReleaseChannels();
        return Result;
    }

    EnterCriticalSection(&m_Lock);
    SessionId = Target;
    m_Attached = TRUE;
    Broken = m_Broken;
    LeaveCriticalSection(&m_Lock);

    TsRcmAddConnection(this);

    /* The client dropped while the terminal was being attached */
    if (Broken)
    {
        DisconnectSession(0);
        return S_OK;
    }

    /* Like CConnectionEx::CDispatchConnectNotify, a protocol that cannot take it ends the session */
    EnterCriticalSection(&m_SyncLock);
    Result = SyncDriverLoad((ULONG)Target, TS_SYNC_CONNECTED);
    LeaveCriticalSection(&m_SyncLock);
    if (FAILED(Result))
    {
        DPRINT1("termsrv: ConnectNotify of %S failed, 0x%08lx\n", TerminalName, Result);
        DisconnectSession(TS_DISCONNECT_CONNECT_NOTIFY_FAILED);
        return S_OK;
    }

    EnterCriticalSection(&m_Lock);
    Pending = m_LogonPending;
    m_LogonPending = FALSE;
    LeaveCriticalSection(&m_Lock);

    if (Pending)
        NotifyLogon(Target, m_LogonUser, m_LogonDomain);

    DPRINT1("termsrv: %S is the terminal of session %ld\n", TerminalName, Target);
    return S_OK;
}

/**
 * @brief
 * Runs on a worker thread for each connection. Waits for the protocol to
 * be ready, accepts, licenses, then picks the session it goes to.
 */
HRESULT
CTsConnection::Accept()
{
    WRDS_SETTINGS Machine;
    ILsmSession *Target = NULL;
    DWORD Wait;
    HRESULT Result;

    if (m_Settings && m_Settings->WRdsConnectionSettingLevel == WRDS_CONNECTION_SETTING_LEVEL_1)
    {
        TsFillMachineSettings(&Machine);
        TsMergeConnectionSettings(&Machine, &m_Settings->WRdsConnectionSetting.WRdsConnectionSettings1);
    }

    Result = PrepareProtocol();
    if (FAILED(Result))
        return Result;

    Wait = WaitForSingleObject(m_ReadyEvent, TS_READY_TIMEOUT);
    if (Wait == WAIT_TIMEOUT)
        return HRESULT_FROM_WIN32(WAIT_TIMEOUT);

    if (m_Broken)
        return HRESULT_FROM_WIN32(ERROR_NOT_CONNECTED);

    Result = m_Protocol->AcceptConnection();
    if (FAILED(Result))
        return Result;

    ZeroMemory(&ClientData, sizeof(ClientData));
    HaveClientData = SUCCEEDED(m_Protocol->GetClientData(&ClientData));

    Result = RunLicensing();
    if (FAILED(Result))
        return Result;

    if (m_Broken)
        return HRESULT_FROM_WIN32(ERROR_NOT_CONNECTED);

    if (SUCCEEDED(FindReconnectTarget(&Target)))
    {
        DPRINT1("termsrv: %S reconnects to an earlier session\n", TerminalName);
        Result = AttachTerminal(Target);
        Target->Release();
        Target = NULL;
        if (SUCCEEDED(Result))
            return S_OK;
    }

    Result = TsLsmCreateSession(&Target);
    if (FAILED(Result))
    {
        if (Result == HRESULT_FROM_NT(STATUS_SHUTDOWN_IN_PROGRESS))
            SetErrorInfo(ERRINFO_SERVER_SHUTDOWN);
        return Result;
    }

    Result = AttachTerminal(Target);
    if (FAILED(Result))
        Target->Abandon();

    Target->Release();
    return Result;
}

VOID
CTsConnection::ReleaseChannels()
{
    if (m_Keyboard)
        CloseHandle(m_Keyboard);
    if (m_Mouse)
        CloseHandle(m_Mouse);
    if (m_Beep)
        CloseHandle(m_Beep);
    if (m_Video)
        CloseHandle(m_Video);

    m_Keyboard = NULL;
    m_Mouse = NULL;
    m_Beep = NULL;
    m_Video = NULL;
}

/* The first half of a disconnect, before csrss lets go of the terminal */
VOID
CTsConnection::PrepareDisconnect(
    _In_ ULONG Reason)
{
    BOOL Attached;

    EnterCriticalSection(&m_Lock);
    Attached = m_Attached && !m_Closed && !m_Prepared;
    if (Attached)
        m_Prepared = TRUE;
    LeaveCriticalSection(&m_Lock);

    if (Attached)
        m_Protocol->PreDisconnect(Reason);
}

/* The second half: the protocol connection closes for good */
VOID
CTsConnection::FinishDisconnect()
{
    ILsmSession *Session;
    BOOL Attached;

    EnterCriticalSection(&m_Lock);
    if (m_Closed)
    {
        LeaveCriticalSection(&m_Lock);
        return;
    }
    m_Closed = TRUE;
    Attached = m_Attached;
    m_Attached = FALSE;
    Session = m_Session;
    m_Session = NULL;
    LeaveCriticalSection(&m_Lock);

    if (Attached)
        m_Protocol->DisconnectNotify();

    /* The protocol stays until the display driver of the session is gone, like CRemoteTerminal::DoTerminate */
    StopDisplayDevice(TRUE);

    m_Protocol->Close();
    ReleaseChannels();

    if (Session)
        Session->Release();

    DPRINT1("termsrv: %S closed, session %ld\n", TerminalName, SessionId);
}

/**
 * @brief
 * Takes the session into the disconnected state through the session
 * manager, which calls DoDisconnect back, then closes the connection.
 */
VOID
CTsConnection::DisconnectSession(
    _In_ ULONG Reason)
{
    ILsmSession *Session;
    HRESULT Result = E_FAIL;

    EnterCriticalSection(&m_Lock);
    Session = m_Attached ? m_Session : NULL;
    if (Session)
        Session->AddRef();
    LeaveCriticalSection(&m_Lock);

    if (Session)
    {
        Result = Session->Disconnect(Reason);
        if (FAILED(Result))
            DPRINT1("termsrv: session %ld did not disconnect, 0x%08lx\n", SessionId, Result);
        Session->Release();
    }

    /* The session manager did not call DoDisconnect, do its part here */
    if (FAILED(Result))
    {
        PrepareDisconnect(Reason);
        SetErrorInfo(Reason);
    }

    FinishDisconnect();
    TsRcmRemoveConnection(this);
}

/* The client learns why it is let go when the connection closes */
VOID
CTsConnection::SetErrorInfo(
    _In_ ULONG ErrorInfo)
{
    HRESULT Result;

    m_ErrorInfo = ErrorInfo;

    Result = m_Protocol->SetErrorInfo(ErrorInfo);
    if (FAILED(Result))
        DPRINT1("termsrv: error info %lu for %S failed, 0x%08lx\n", ErrorInfo, TerminalName, Result);
}

/* A connection that never got a session */
VOID
CTsConnection::Close()
{
    EnterCriticalSection(&m_Lock);
    if (m_Closed)
    {
        LeaveCriticalSection(&m_Lock);
        return;
    }
    m_Closed = TRUE;
    LeaveCriticalSection(&m_Lock);

    StopDisplayDevice(FALSE);
    m_Protocol->Close();
    ReleaseChannels();
}

HRESULT
CTsConnection::GetLastInputTime(
    _Out_ PULONG64 LastInputTime)
{
    *LastInputTime = 0;

    if (m_Closed)
        return HRESULT_FROM_WIN32(ERROR_NOT_CONNECTED);

    return m_Protocol->GetLastInputTime(LastInputTime);
}

HRESULT
CTsConnection::GetProtocolStatus(
    _Out_ PWRDS_PROTOCOL_STATUS Status)
{
    ZeroMemory(Status, sizeof(*Status));

    if (m_Closed)
        return HRESULT_FROM_WIN32(ERROR_NOT_CONNECTED);

    return m_Protocol->GetProtocolStatus(Status);
}

/* Lets go of the display of the last connect, the caller may first give its driver time to unload */
VOID
CTsConnection::StopDisplayDevice(
    _In_ BOOL WaitForUnload)
{
    CTsDisplayDevice *Display;

    EnterCriticalSection(&m_Lock);
    Display = m_Display;
    m_Display = NULL;
    LeaveCriticalSection(&m_Lock);

    if (!Display)
        return;

    if (WaitForUnload)
        TsDisplayDeviceWaitForUnload(Display);

    TsDisplayDeviceTerminate(Display);
    TsDisplayDeviceRelease(Display);
}

/* The sync state is per session, a new session starts with a clean one */
static
VOID
TsSelectSyncSession(
    _Inout_ PULONG SyncSession,
    _Inout_ PULONG SyncFlags,
    _Out_ PWSTR Interface,
    _In_ ULONG Target)
{
    if (*SyncSession == Target)
        return;

    *SyncSession = Target;
    *SyncFlags = 0;
    Interface[0] = UNICODE_NULL;
}

/**
 * @brief
 * Hands the loaded display driver to the protocol. Like
 * CConnectionEx::DeliverOnDriverLoad: IWRdsWddmIddProps1 gets the interface
 * path, IWRdsWddmIddProps a handle to the opened interface.
 */
HRESULT
CTsConnection::DeliverDriverLoad(
    _In_ ULONG Target)
{
    HANDLE Driver;
    HRESULT Result;
    BOOL Gone;

    EnterCriticalSection(&m_Lock);
    Gone = m_Broken || m_Closed;
    LeaveCriticalSection(&m_Lock);

    if (m_IddProps1)
    {
        if (Gone)
            return HRESULT_FROM_WIN32(ERROR_NOT_CONNECTED);

        Result = m_IddProps1->OnDriverLoad(Target, m_DisplayInterface);
    }
    else if (m_IddProps)
    {
        Driver = CreateFileW(m_DisplayInterface,
                             GENERIC_ALL,
                             FILE_SHARE_READ | FILE_SHARE_WRITE,
                             NULL,
                             OPEN_ALWAYS,
                             FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SESSION_AWARE,
                             NULL);
        if (Driver == INVALID_HANDLE_VALUE)
        {
            Result = HRESULT_FROM_WIN32(GetLastError());
            DPRINT1("termsrv: display %S of session %lu cannot be opened, 0x%08lx\n", m_DisplayInterface, Target, Result);
            return Result;
        }

        if (Gone)
        {
            CloseHandle(Driver);
            return HRESULT_FROM_WIN32(ERROR_NOT_CONNECTED);
        }

        /* The protocol owns the handle once it takes it */
        Result = m_IddProps->OnDriverLoad(Target, (HANDLE_PTR)Driver);
        if (FAILED(Result))
            CloseHandle(Driver);
    }
    else
    {
        Result = E_NOTIMPL;
    }

    DPRINT1("termsrv: OnDriverLoad for session %lu, %S, 0x%08lx\n", Target, m_DisplayInterface, Result);
    return Result;
}

/**
 * @brief
 * ConnectNotify and the display driver load come in either order, the
 * protocol always gets ConnectNotify first and OnDriverLoad after it.
 * Runs with the sync lock held.
 *
 * @param[in] Target The session of the terminal.
 * @param[in] Event TS_SYNC_CONNECTED or TS_SYNC_DRIVER_LOADED.
 */
HRESULT
CTsConnection::SyncDriverLoad(
    _In_ ULONG Target,
    _In_ ULONG Event)
{
    HRESULT Result = S_OK;

    TsSelectSyncSession(&m_SyncSession, &m_SyncFlags, m_DisplayInterface, Target);

    if (Event == TS_SYNC_CONNECTED)
    {
        if (m_SyncFlags & TS_SYNC_CONNECTED)
        {
            DPRINT1("termsrv: session %lu got ConnectNotify twice\n", Target);
            Result = E_UNEXPECTED;
        }
        else
        {
            DPRINT1("termsrv: ConnectNotify for session %lu\n", Target);
            Result = m_Protocol->ConnectNotify(Target);

            /* A driver that came first was held back until now */
            if (SUCCEEDED(Result) && (m_SyncFlags & TS_SYNC_DRIVER_LOADED))
                Result = DeliverDriverLoad(Target);
        }
    }
    else if (m_SyncFlags & TS_SYNC_CONNECTED)
    {
        Result = DeliverDriverLoad(Target);
    }

    m_SyncFlags |= Event;
    return Result;
}

/**
 * @brief The display driver of the session is up, from the display monitor.
 *
 * @param[in] Interface Path of the enabled indirect display interface.
 * @param[in] Target The session the display belongs to.
 */
HRESULT
CTsConnection::OnDisplayDeviceArrival(
    _In_ PCWSTR Interface,
    _In_ ULONG Target)
{
    HRESULT Result;

    EnterCriticalSection(&m_SyncLock);
    TsSelectSyncSession(&m_SyncSession, &m_SyncFlags, m_DisplayInterface, Target);

    Result = StringCchCopyW(m_DisplayInterface, ARRAYSIZE(m_DisplayInterface), Interface);
    if (SUCCEEDED(Result))
    {
        m_SyncFlags &= ~TS_SYNC_DRIVER_UNLOADED;
        Result = SyncDriverLoad(Target, TS_SYNC_DRIVER_LOADED);
    }
    LeaveCriticalSection(&m_SyncLock);

    return Result;
}

/* The display driver of the session went away, the protocol hears of it once */
HRESULT
CTsConnection::OnDisplayDeviceRemoval(
    _In_ ULONG Target)
{
    HRESULT Result = S_OK;

    EnterCriticalSection(&m_SyncLock);
    if (m_SyncSession != Target)
    {
        LeaveCriticalSection(&m_SyncLock);
        DPRINT1("termsrv: no driver load of session %lu to undo\n", Target);
        return S_OK;
    }

    m_SyncFlags &= ~TS_SYNC_DRIVER_LOADED;
    if (!(m_SyncFlags & TS_SYNC_DRIVER_UNLOADED))
    {
        if (m_IddProps1)
            Result = m_IddProps1->OnDriverUnload(Target);
        else if (m_IddProps)
            Result = m_IddProps->OnDriverUnload(Target);

        DPRINT1("termsrv: OnDriverUnload for session %lu, 0x%08lx\n", Target, Result);
        if (SUCCEEDED(Result))
            m_SyncFlags |= TS_SYNC_DRIVER_UNLOADED;
    }
    LeaveCriticalSection(&m_SyncLock);

    return Result;
}
