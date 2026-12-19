/*
 * PROJECT:     ReactOS Remote Desktop
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     User mode RDP winstation driver stack: connection sequence and share
 */

#include "rdpwdp.h"

WINE_DEFAULT_DEBUG_CHANNEL(rdpwd);

#define RDP_MAX_PDU             0x10000
#define RDP_SERVER_PDU_SOURCE   RDP_MCS_SERVER_USER
#define RDP_MULTIFRAGMENT_MAX   0x0009482B
#define RDP_DEFAULT_MAX_SIZE    8192

/* Set Error Info codes the stack raises itself */
#define RDP_ERRINFO_PROTOCOL    0x000010C9
#define RDP_ERRINFO_BAD_CAPS    0x000010D9

/* Save Session Info logon extended fields */
#define RDP_LOGON_EX_LOGONERRORS 0x00000002

/* Licensing replies and connect time detection wait this long */
#define RDP_LICENSE_TIMEOUT     60000
#define RDP_AUTODETECT_TIMEOUT  5000

/* Connect time network detection (MS-RDPBCGR 2.2.14) */
#define RDP_CONNECTION_TYPE_AUTODETECT  7
#define RDP_CS_EARLY_NETCHAR_AUTODETECT 0x0080
#define RDP_AUTODETECT_REQUEST          0x00
#define RDP_AUTODETECT_RESPONSE         0x01
#define RDP_RTT_REQUEST_CONNECT         0x1001
#define RDP_RTT_RESPONSE                0x0000
#define RDP_BW_START_CONNECT            0x1014
#define RDP_BW_PAYLOAD                  0x0002
#define RDP_BW_STOP_CONNECT             0x002B
#define RDP_BW_RESULTS_CONNECT          0x0003
#define RDP_NETCHAR_RESULT_ALL          0x0840
#define RDP_BW_PAYLOAD_SIZE             15992

/* Confirm Active general capability extra flag */
#define RDP_ENC_SALTED_CHECKSUM 0x0010

#ifndef STATUS_IO_TIMEOUT
#define STATUS_IO_TIMEOUT       ((NTSTATUS)0xC00000B5L)
#endif
#ifndef STATUS_BUFFER_TOO_SMALL
#define STATUS_BUFFER_TOO_SMALL ((NTSTATUS)0xC0000023L)
#endif

PVOID
RdpWdAlloc(
    _In_ SIZE_T Size)
{
    return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Size);
}

VOID
RdpWdFree(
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
    return RdpWdAlloc(Size);
}

void *
__cdecl
operator new[](
    _In_ size_t Size)
{
    return RdpWdAlloc(Size);
}

void
__cdecl
operator delete(
    _In_opt_ void *Block)
{
    RdpWdFree(Block);
}

void
__cdecl
operator delete(
    _In_opt_ void *Block,
    _In_ size_t Size)
{
    UNREFERENCED_PARAMETER(Size);
    RdpWdFree(Block);
}

void
__cdecl
operator delete[](
    _In_opt_ void *Block)
{
    RdpWdFree(Block);
}

typedef enum _RDP_WD_STATE
{
    RdpWdStateX224 = 0,
    RdpWdStateMcsConnect,
    RdpWdStateMcsDomain,
    RdpWdStateLicensing,
    RdpWdStateCapabilities,
    RdpWdStateFinalizing,
    RdpWdStateActive
} RDP_WD_STATE;

class CRdpWdStack : public IRdpWdStack,
                    public IRdpChannelSender,
                    public IRdpInputSink
{
public:
    CRdpWdStack(
        _In_ IRdpTransport *Transport,
        _In_ IRdpWdCallback *Callback);
    ~CRdpWdStack();

    ULONG STDMETHODCALLTYPE AddRef() override
    {
        return InterlockedIncrement(&m_Refs);
    }

    ULONG STDMETHODCALLTYPE Release() override
    {
        LONG Refs = InterlockedDecrement(&m_Refs);
        if (Refs == 0)
            delete this;
        return Refs;
    }

    HRESULT STDMETHODCALLTYPE Start(_In_ const RDP_WD_CONFIG *Config) override;
    HRESULT STDMETHODCALLTYPE GetClientData(_Out_ WTS_CLIENT_DATA *ClientData) override;
    HRESULT STDMETHODCALLTYPE GetClientMonitorData(_Out_ PUINT NumMonitors, _Out_ PUINT PrimaryMonitor) override;
    HRESULT STDMETHODCALLTYPE GetUserCredentials(_Out_ WTS_USER_CREDENTIAL *Credentials) override;
    HRESULT STDMETHODCALLTYPE GetLicensingCapabilities(_Out_ WTS_LICENSE_CAPABILITIES *Caps) override;
    HRESULT STDMETHODCALLTYPE SendLicensePdu(_In_reads_bytes_(Size) const BYTE *Pdu, _In_ ULONG Size) override;
    HRESULT STDMETHODCALLTYPE RequestClientLicense(_In_reads_bytes_(Size) const BYTE *Pdu, _In_ ULONG Size, _Out_writes_bytes_to_opt_(*ReplySize, *ReplySize) PBYTE Reply, _Inout_ PULONG ReplySize) override;
    HRESULT STDMETHODCALLTYPE LicensingComplete(_In_ ULONG Complete) override;
    HRESULT STDMETHODCALLTYPE ConnectShare(_In_ ULONG SessionId) override;
    HRESULT STDMETHODCALLTYPE SetKeyboardIndicators(_In_ USHORT LedFlags) override;
    HRESULT STDMETHODCALLTYPE NotifyLogon(_In_ ULONG SessionId, _In_opt_ PCWSTR UserName, _In_opt_ PCWSTR Domain) override;
    HRESULT STDMETHODCALLTYPE SendLogonError(_In_ ULONG ErrorType, _In_ ULONG ErrorData) override;
    HRESULT STDMETHODCALLTYPE CreateVirtualChannel(_In_z_ PCSTR Name, _In_ BOOL Static, _In_ ULONG Priority, _Out_ PHANDLE Pipe) override;
    ULONG64 STDMETHODCALLTYPE GetLastInputTime() override;
    VOID STDMETHODCALLTYPE Disconnect(_In_ ULONG ErrorInfo) override;
    VOID STDMETHODCALLTYPE GetDisplayLayout(_Out_ RDP_WD_LAYOUT *Layout) override;
    HRESULT STDMETHODCALLTYPE PresentDisplay(_In_ const RDP_WD_UPDATE *Update) override;

    HRESULT SendChannelPdu(_In_ USHORT ChannelId, _In_reads_bytes_(Size) const BYTE *Data, _In_ ULONG Size) override;

    VOID Keyboard(_In_reads_(Count) const KEYBOARD_INPUT_DATA *Data, _In_ ULONG Count) override
    {
        m_Callback->OnKeyboardInput(Data, Count);
    }

    VOID Mouse(_In_reads_(Count) const MOUSE_INPUT_DATA *Data, _In_ ULONG Count) override
    {
        m_Callback->OnMouseInput(Data, Count);
    }

private:
    static DWORD WINAPI ThreadProc(_In_ LPVOID Context);
    HRESULT Run();

    HRESULT ReadPdu(_Out_ PBOOL FastPath);
    HRESULT SendTpkt(_In_reads_bytes_(Size) const BYTE *Data, _In_ ULONG Size);
    HRESULT SendX224Data(_In_ const RDP_WRITER *Payload);
    HRESULT SendMcsData(_In_ USHORT ChannelId, _In_reads_bytes_(Size) const BYTE *Data, _In_ ULONG Size);
    HRESULT SendSecure(_In_ USHORT ChannelId, _In_ USHORT Flags, _In_ BOOL Encrypt, _In_reads_bytes_(Size) const BYTE *Data, _In_ ULONG Size);
    HRESULT SendShareData(_In_ BYTE PduType2, _In_ BYTE StreamId, _In_reads_bytes_(Size) const BYTE *Data, _In_ ULONG Size);

    HRESULT HandleConnectionRequest();
    HRESULT HandleConnectInitial();
    HRESULT HandleDomainPdu();
    HRESULT HandleSendDataRequest(_In_ USHORT ChannelId, _In_reads_bytes_(Size) const BYTE *Data, _In_ ULONG Size);
    HRESULT HandleClientInfo(_In_reads_bytes_(Size) const BYTE *Data, _In_ ULONG Size);
    HRESULT HandleShareControl(_In_reads_bytes_(Size) const BYTE *Data, _In_ ULONG Size);
    HRESULT HandleShareData(_In_reads_bytes_(Size) const BYTE *Data, _In_ ULONG Size);
    HRESULT HandleFastPath();
    HRESULT HandleClientLicense(_In_reads_bytes_(Size) const BYTE *Data, _In_ ULONG Size);
    HRESULT HandleAutoDetect(_In_reads_bytes_(Size) const BYTE *Data, _In_ ULONG Size);
    HRESULT AuthorizeUser();
    HRESULT SendAutoDetect(_In_ USHORT RequestType, _In_reads_bytes_opt_(Size) const BYTE *Payload, _In_ ULONG Size, _In_ BOOL PayloadLength);
    VOID RunAutoDetect();

    HRESULT SendDemandActiveIfReady();
    HRESULT SendMonitorLayout();
    HRESULT SendControl(_In_ USHORT Action, _In_ USHORT GrantId, _In_ ULONG ControlId);
    VOID AdjustDesktop();

    LONG m_Refs;
    IRdpTransport *m_Transport;
    IRdpWdCallback *m_Callback;
    RDP_WD_CONFIG m_Config;
    HANDLE m_Thread;
    CRITICAL_SECTION m_Lock;
    CRITICAL_SECTION m_SendLock;

    RDP_WD_STATE m_State;
    PBYTE m_Pdu;
    ULONG m_PduSize;

    RDP_X224_REQUEST m_Request;
    ULONG m_Protocol;
    RDP_DOMAIN_PARAMETERS m_Domain;
    RDP_CLIENT_GCC m_Gcc;
    RDP_SERVER_GCC m_Server;
    USHORT m_UserId;
    USHORT m_JoinedCount;
    BOOL m_Attached;

    RDP_CLIENT_INFO m_Info;
    BOOL m_HaveInfo;
    USHORT m_Width;
    USHORT m_Height;
    USHORT m_Bpp;

    BOOL m_LicenseSent;
    BOOL m_LicenseDone;
    BOOL m_ShareConnected;
    BOOL m_DemandSent;
    ULONG m_SessionId;
    ULONG m_ShareId;
    ULONG m_ShareCount;
    RDP_CONFIRM_ACTIVE m_Confirm;
    BOOL m_InputEnabled;

    RDP_INPUT_STATE m_Input;
    CRdpChannelManager m_Channels;

    CRdpStdSecurity m_Sec;
    BOOL m_SaltedOutput;

    HANDLE m_AbortEvent;
    HANDLE m_LicenseEvent;
    PBYTE m_LicenseReply;
    ULONG m_LicenseReplySize;

    HANDLE m_AutoDetectEvent;
    USHORT m_AutoDetectSequence;
    ULONG64 m_RttSent;
    ULONG m_BaseRtt;
    ULONG m_Bandwidth;
    BOOL m_HaveRtt;

    volatile LONG m_Closing;
    ULONG m_Reason;
};

CRdpWdStack::CRdpWdStack(
    _In_ IRdpTransport *Transport,
    _In_ IRdpWdCallback *Callback)
    : m_Refs(1),
      m_Transport(Transport),
      m_Callback(Callback),
      m_Thread(NULL),
      m_State(RdpWdStateX224),
      m_Pdu(NULL),
      m_PduSize(0),
      m_Protocol(0),
      m_UserId(0),
      m_JoinedCount(0),
      m_Attached(FALSE),
      m_HaveInfo(FALSE),
      m_Width(0),
      m_Height(0),
      m_Bpp(0),
      m_LicenseSent(FALSE),
      m_LicenseDone(FALSE),
      m_ShareConnected(FALSE),
      m_DemandSent(FALSE),
      m_SessionId(0),
      m_ShareId(0),
      m_ShareCount(0),
      m_InputEnabled(FALSE),
      m_SaltedOutput(FALSE),
      m_LicenseReply(NULL),
      m_LicenseReplySize(0),
      m_AutoDetectSequence(0),
      m_RttSent(0),
      m_BaseRtt(0),
      m_Bandwidth(0),
      m_HaveRtt(FALSE),
      m_Closing(FALSE),
      m_Reason(RDP_WD_DISCONNECT_NETWORK)
{
    m_Transport->AddRef();
    ZeroMemory(&m_Config, sizeof(m_Config));
    ZeroMemory(&m_Request, sizeof(m_Request));
    ZeroMemory(&m_Domain, sizeof(m_Domain));
    ZeroMemory(&m_Gcc, sizeof(m_Gcc));
    ZeroMemory(&m_Server, sizeof(m_Server));
    ZeroMemory(&m_Info, sizeof(m_Info));
    ZeroMemory(&m_Confirm, sizeof(m_Confirm));
    ZeroMemory(&m_Input, sizeof(m_Input));
    InitializeCriticalSection(&m_Lock);
    InitializeCriticalSection(&m_SendLock);
    m_AbortEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    m_LicenseEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    m_AutoDetectEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
}

CRdpWdStack::~CRdpWdStack()
{
    m_Channels.Shutdown();
    if (m_Thread)
        CloseHandle(m_Thread);
    m_Transport->Close();
    m_Transport->Release();
    SecureZeroMemory(&m_Info, sizeof(m_Info));
    RdpWdFree(m_Pdu);
    RdpWdFree(m_LicenseReply);
    if (m_AbortEvent)
        CloseHandle(m_AbortEvent);
    if (m_LicenseEvent)
        CloseHandle(m_LicenseEvent);
    if (m_AutoDetectEvent)
        CloseHandle(m_AutoDetectEvent);
    DeleteCriticalSection(&m_Lock);
    DeleteCriticalSection(&m_SendLock);
}

HRESULT
STDMETHODCALLTYPE
CRdpWdStack::Start(
    _In_ const RDP_WD_CONFIG *Config)
{
    if (m_Thread)
        return E_UNEXPECTED;

    m_Config = *Config;
    if (!m_Config.MaxWidth)
        m_Config.MaxWidth = RDP_DEFAULT_MAX_SIZE;
    if (!m_Config.MaxHeight)
        m_Config.MaxHeight = RDP_DEFAULT_MAX_SIZE;

    m_Pdu = (PBYTE)RdpWdAlloc(RDP_MAX_PDU);
    if (!m_Pdu || !m_AbortEvent || !m_LicenseEvent || !m_AutoDetectEvent)
        return E_OUTOFMEMORY;

    AddRef();
    m_Thread = CreateThread(NULL, 0, ThreadProc, this, 0, NULL);
    if (!m_Thread)
    {
        Release();
        return HRESULT_FROM_WIN32(GetLastError());
    }
    return S_OK;
}

DWORD
WINAPI
CRdpWdStack::ThreadProc(
    _In_ LPVOID Context)
{
    CRdpWdStack *This = static_cast<CRdpWdStack *>(Context);
    HRESULT hr;

    hr = This->Run();
    TRACE("Connection ended: 0x%lx reason %lu\n", hr, This->m_Reason);

    InterlockedExchange(&This->m_Closing, TRUE);
    SetEvent(This->m_AbortEvent);
    This->m_Channels.Shutdown();
    This->m_Transport->Close();
    This->m_Callback->OnDisconnected(This->m_Reason, hr);
    This->Release();
    return 0;
}

/* Framing */

/* Reads one TPKT or fast path PDU into m_Pdu */
HRESULT
CRdpWdStack::ReadPdu(
    _Out_ PBOOL FastPath)
{
    HRESULT hr;
    ULONG Length;
    ULONG Have;

    *FastPath = FALSE;
    hr = m_Transport->ReadExact(m_Pdu, 2);
    if (FAILED(hr))
        return hr;

    if (m_Pdu[0] == RDP_TPKT_VERSION)
    {
        hr = m_Transport->ReadExact(m_Pdu + 2, 2);
        if (FAILED(hr))
            return hr;
        Length = (m_Pdu[2] << 8) | m_Pdu[3];
        Have = 4;
        if (Length < 7)
            return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
    }
    else if ((m_Pdu[0] & 3) == 0)
    {
        *FastPath = TRUE;
        Length = m_Pdu[1];
        Have = 2;
        if (Length & 0x80)
        {
            hr = m_Transport->ReadExact(m_Pdu + 2, 1);
            if (FAILED(hr))
                return hr;
            Length = ((Length & 0x7F) << 8) | m_Pdu[2];
            Have = 3;
        }
        if (Length < Have)
            return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
    }
    else
    {
        return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
    }

    if (Length > Have)
    {
        hr = m_Transport->ReadExact(m_Pdu + Have, Length - Have);
        if (FAILED(hr))
            return hr;
    }
    m_PduSize = Length;
    return S_OK;
}

HRESULT
CRdpWdStack::SendTpkt(
    _In_reads_bytes_(Size) const BYTE *Data,
    _In_ ULONG Size)
{
    HRESULT hr;

    EnterCriticalSection(&m_SendLock);
    hr = m_Transport->Write(Data, Size);
    LeaveCriticalSection(&m_SendLock);
    return hr;
}

/* Wraps an MCS PDU in TPKT and X.224 data */
HRESULT
CRdpWdStack::SendX224Data(
    _In_ const RDP_WRITER *Payload)
{
    RDP_WRITER Writer;
    HRESULT hr = E_OUTOFMEMORY;

    if (Payload->Error || Payload->Size > RDP_MAX_PDU - 7)
        return E_OUTOFMEMORY;

    RdpWriterInit(&Writer);
    RdpWrite8(&Writer, RDP_TPKT_VERSION);
    RdpWrite8(&Writer, 0);
    RdpWrite16BE(&Writer, (USHORT)(Payload->Size + 7));
    RdpWrite8(&Writer, 2);
    RdpWrite8(&Writer, RDP_X224_DATA);
    RdpWrite8(&Writer, 0x80);
    RdpWriteBytes(&Writer, Payload->Data, Payload->Size);
    if (!Writer.Error)
        hr = SendTpkt(Writer.Data, Writer.Size);
    RdpWriterFree(&Writer);
    return hr;
}

/* MCS Send Data Indication from the server user */
HRESULT
CRdpWdStack::SendMcsData(
    _In_ USHORT ChannelId,
    _In_reads_bytes_(Size) const BYTE *Data,
    _In_ ULONG Size)
{
    RDP_WRITER Writer;
    HRESULT hr;

    if (Size > 0x3FFF)
        return E_INVALIDARG;

    RdpWriterInit(&Writer);
    RdpWrite8(&Writer, RDP_MCS_SEND_DATA_IND << 2);
    RdpWrite16BE(&Writer, RDP_MCS_SERVER_USER - RDP_MCS_USERCHANNEL_BASE);
    RdpWrite16BE(&Writer, ChannelId);
    RdpWrite8(&Writer, 0x70);
    if (Size < 0x80)
        RdpWrite8(&Writer, (BYTE)Size);
    else
        RdpWrite16BE(&Writer, (USHORT)(0x8000 | Size));
    RdpWriteBytes(&Writer, Data, Size);
    hr = SendX224Data(&Writer);
    RdpWriterFree(&Writer);
    return hr;
}

/*
 * Adds the security header. Standard security always has one, enhanced security
 * only when Flags is not zero. The send lock keeps the RC4 and MAC order.
 */
HRESULT
CRdpWdStack::SendSecure(
    _In_ USHORT ChannelId,
    _In_ USHORT Flags,
    _In_ BOOL Encrypt,
    _In_reads_bytes_(Size) const BYTE *Data,
    _In_ ULONG Size)
{
    RDP_WRITER Writer;
    HRESULT hr;

    if (!m_Sec.IsActive() && Flags == 0)
        return SendMcsData(ChannelId, Data, Size);

    RdpWriterInit(&Writer);
    EnterCriticalSection(&m_SendLock);
    if (m_Sec.IsActive())
    {
        hr = m_Sec.Wrap(&Writer, Flags, Encrypt, m_SaltedOutput, Data, Size);
    }
    else
    {
        RdpWrite16(&Writer, Flags);
        RdpWrite16(&Writer, 0);
        RdpWriteBytes(&Writer, Data, Size);
        hr = Writer.Error ? E_OUTOFMEMORY : S_OK;
    }
    if (SUCCEEDED(hr))
        hr = SendMcsData(ChannelId, Writer.Data, Writer.Size);
    LeaveCriticalSection(&m_SendLock);
    RdpWriterFree(&Writer);
    return hr;
}

HRESULT
CRdpWdStack::SendChannelPdu(
    _In_ USHORT ChannelId,
    _In_reads_bytes_(Size) const BYTE *Data,
    _In_ ULONG Size)
{
    return SendSecure(ChannelId, 0, m_Sec.EncryptsOutput(), Data, Size);
}

HRESULT
CRdpWdStack::SendShareData(
    _In_ BYTE PduType2,
    _In_ BYTE StreamId,
    _In_reads_bytes_(Size) const BYTE *Data,
    _In_ ULONG Size)
{
    RDP_WRITER Writer;
    ULONG Start;
    HRESULT hr = E_OUTOFMEMORY;

    RdpWriterInit(&Writer);
    Start = RdpBeginShareData(&Writer, m_ShareId, StreamId, PduType2, RDP_SERVER_PDU_SOURCE);
    RdpWriteBytes(&Writer, Data, Size);
    RdpEndShareData(&Writer, Start);
    if (!Writer.Error)
        hr = SendChannelPdu(RDP_MCS_IO_CHANNEL, Writer.Data, Writer.Size);
    RdpWriterFree(&Writer);
    return hr;
}

/* Connection sequence */

HRESULT
CRdpWdStack::HandleConnectionRequest()
{
    RDP_WRITER Writer;
    ULONG Failure;
    ULONG Selected;
    BYTE Flags;
    HRESULT hr;

    if (!RdpParseX224Request(m_Pdu, m_PduSize, &m_Request))
        return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);

    TRACE("X.224 request: protocols 0x%lx flags 0x%x cookie '%s'\n",
          m_Request.RequestedProtocols, m_Request.NegotiationFlags, m_Request.Cookie);

    Selected = RdpSelectProtocol(m_Config.SecurityLevel, &m_Request, &Failure);

    /* Credentials are set up before the confirm so a missing certificate is reported */
    if (Selected != RDP_PROTOCOL_NONE && Selected != RDP_PROTOCOL_RDP)
    {
        RDP_SECFILTER_SETTINGS Settings = m_Config.Security;

        Settings.Protocol = Selected;
        hr = m_Transport->PrepareSecurity(&Settings);
        if (FAILED(hr))
        {
            ERR("Security setup failed: 0x%lx\n", hr);
            Selected = RDP_PROTOCOL_NONE;
            Failure = (hr == SEC_E_NO_CREDENTIALS || hr == SEC_E_UNKNOWN_CREDENTIALS) ?
                      RDP_NEG_FAIL_SSL_CERT_NOT_ON_SERVER : RDP_NEG_FAIL_SSL_NOT_ALLOWED;
        }
    }

    RdpWriterInit(&Writer);
    if (Selected == RDP_PROTOCOL_NONE)
    {
        RdpBuildX224Confirm(&Writer, m_Request.SourceReference, TRUE, RDP_NEG_TYPE_FAILURE, 0, Failure);
    }
    else if (!m_Request.HaveNegotiation)
    {
        /* Old clients get a bare confirm and standard security */
        RdpBuildX224Confirm(&Writer, m_Request.SourceReference, FALSE, 0, 0, 0);
    }
    else
    {
        Flags = RDP_NEG_RSP_FLAGS_DEFAULT;
        if (m_Config.DomainJoined)
            Flags |= RDP_NEG_RSP_FLAG_REDIRECTED;
        RdpBuildX224Confirm(&Writer, m_Request.SourceReference, TRUE, RDP_NEG_TYPE_RSP, Flags, Selected);
    }

    hr = Writer.Error ? E_OUTOFMEMORY : SendTpkt(Writer.Data, Writer.Size);
    RdpWriterFree(&Writer);
    if (FAILED(hr))
        return hr;

    if (Selected == RDP_PROTOCOL_NONE)
    {
        m_Reason = RDP_WD_DISCONNECT_PROTOCOL;
        return HRESULT_FROM_WIN32(ERROR_ACCESS_DENIED);
    }

    m_Protocol = Selected;
    if (Selected != RDP_PROTOCOL_RDP)
    {
        hr = m_Transport->ActivateSecurity();
        if (SUCCEEDED(hr) && (Selected == RDP_PROTOCOL_HYBRID || Selected == RDP_PROTOCOL_HYBRID_EX))
            hr = AuthorizeUser();
        if (FAILED(hr))
        {
            ERR("Security handshake failed: 0x%lx\n", hr);
            if (Selected == RDP_PROTOCOL_HYBRID_EX)
                m_Transport->SendAuthorizationResult(RDP_AUTHZ_ACCESS_DENIED);
            return hr;
        }

        if (Selected == RDP_PROTOCOL_HYBRID_EX)
        {
            hr = m_Transport->SendAuthorizationResult(RDP_AUTHZ_SUCCESS);
            if (FAILED(hr))
                return hr;
        }
    }

    m_State = RdpWdStateMcsConnect;
    return S_OK;
}

/* The NLA user must pass the listener security descriptor */
HRESULT
CRdpWdStack::AuthorizeUser()
{
    HANDLE Token = NULL;
    HRESULT hr;

    hr = m_Transport->GetIdentificationToken(&Token);
    if (FAILED(hr))
    {
        ERR("No identification token from the security filter: 0x%lx\n", hr);
        Token = NULL;
    }
    hr = m_Callback->AuthorizeClient(Token);
    if (Token)
        CloseHandle(Token);
    if (FAILED(hr))
        ERR("Client not authorized: 0x%lx\n", hr);
    return hr;
}

VOID
CRdpWdStack::AdjustDesktop()
{
    ULONG Width = m_Gcc.DesktopWidth;
    ULONG Height = m_Gcc.DesktopHeight;
    RECT Bounds;

    /* With a monitor layout the desktop is the box around every monitor */
    if (m_Gcc.MonitorCount)
    {
        ZeroMemory(&Bounds, sizeof(Bounds));
        for (ULONG i = 0; i < m_Gcc.MonitorCount; i++)
        {
            Bounds.left = min(Bounds.left, m_Gcc.Monitors[i].Left);
            Bounds.top = min(Bounds.top, m_Gcc.Monitors[i].Top);
            Bounds.right = max(Bounds.right, m_Gcc.Monitors[i].Right);
            Bounds.bottom = max(Bounds.bottom, m_Gcc.Monitors[i].Bottom);
        }
        if ((LONGLONG)Bounds.right - Bounds.left + 1 <= 0x7FFE &&
            (LONGLONG)Bounds.bottom - Bounds.top + 1 <= 0x7FFE)
        {
            Width = Bounds.right - Bounds.left + 1;
            Height = Bounds.bottom - Bounds.top + 1;
        }
    }

    if (m_Gcc.SupportedColorDepths & 0x0008)
        m_Bpp = 32;
    else if (m_Gcc.HighColorDepth)
        m_Bpp = m_Gcc.HighColorDepth;
    else
        m_Bpp = 16;

    Width = min(max(Width, 200UL), m_Config.MaxWidth);
    Height = min(max(Height, 200UL), m_Config.MaxHeight);

    /* Even widths always; 24 bpp scan lines want a multiple of four */
    Width &= (m_Bpp == 24) ? ~3UL : ~1UL;

    m_Width = (USHORT)Width;
    m_Height = (USHORT)Height;
    m_Input.Width = Width;
    m_Input.Height = Height;
}

HRESULT
CRdpWdStack::HandleConnectInitial()
{
    RDP_DOMAIN_PARAMETERS Target;
    RDP_DOMAIN_PARAMETERS Minimum;
    RDP_DOMAIN_PARAMETERS Maximum;
    const BYTE *UserData;
    ULONG UserDataSize;
    RDP_WRITER Gcc;
    RDP_WRITER Response;
    RDP_WRITER Security;
    USHORT NextId;
    HRESULT hr;

    if (m_PduSize < 8 || m_Pdu[5] != RDP_X224_DATA)
        return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);

    if (!RdpParseConnectInitial(m_Pdu + 7, m_PduSize - 7, &Target, &Minimum, &Maximum, &UserData, &UserDataSize) ||
        !RdpNegotiateDomainParameters(&Target, &Minimum, &Maximum, &m_Domain) ||
        !RdpParseClientGcc(UserData, UserDataSize, &m_Gcc))
    {
        ERR("Bad MCS Connect Initial\n");
        return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
    }

    if (m_Gcc.HaveSelectedProtocol && m_Gcc.ServerSelectedProtocol != m_Protocol)
    {
        ERR("Client selected protocol 0x%lx, negotiated 0x%lx\n", m_Gcc.ServerSelectedProtocol, m_Protocol);
        return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
    }

    AdjustDesktop();

    m_Server.RequestedProtocols = m_Request.RequestedProtocols;
    m_Server.EarlyCapabilityFlags = RDP_SC_EARLY_EDGE_ACTIONS_V2;
    if (m_Gcc.EarlyCapabilityFlags & RDP_CS_EARLY_DYNAMIC_DST)
        m_Server.EarlyCapabilityFlags |= RDP_SC_EARLY_DYNAMIC_DST;
    if (m_Gcc.EarlyCapabilityFlags & RDP_CS_EARLY_SKIP_CHANNELJOIN)
        m_Server.EarlyCapabilityFlags |= RDP_SC_EARLY_SKIP_CHANNELJOIN;

    NextId = RDP_MCS_IO_CHANNEL;
    m_Server.IoChannelId = NextId++;
    m_Server.ChannelCount = m_Gcc.ChannelCount;
    for (ULONG i = 0; i < m_Gcc.ChannelCount; i++)
    {
        m_Gcc.Channels[i].ChannelId = NextId;
        m_Server.ChannelIds[i] = NextId++;
    }
    if (m_Gcc.HaveMessageChannel)
    {
        m_Server.HaveMessageChannel = TRUE;
        m_Server.MessageChannelId = NextId++;
    }
    m_UserId = NextId;

    m_Channels.Initialize(this, &m_Gcc, &m_Server);
    m_Input.Normalize = TRUE;
    m_Input.RelativeMouse = m_Config.RelativeMouse;

    m_Sec.Configure(m_Config.EncryptionLevel, m_Protocol != RDP_PROTOCOL_RDP);
    if (!m_Sec.SelectMethod(m_Gcc.EncryptionMethods, m_Gcc.ExtEncryptionMethods, m_Gcc.HaveExtEncryptionMethods))
    {
        ERR("No common encryption method, client offers 0x%lx\n", m_Gcc.EncryptionMethods);
        return HRESULT_FROM_WIN32(ERROR_ENCRYPTION_FAILED);
    }

    RdpWriterInit(&Gcc);
    RdpWriterInit(&Response);
    RdpWriterInit(&Security);
    hr = m_Sec.WriteServerData(&Security);
    if (SUCCEEDED(hr))
    {
        m_Server.SecurityData = Security.Data;
        m_Server.SecuritySize = Security.Size;
        RdpBuildServerGcc(&Gcc, &m_Server);
        if (!Gcc.Error)
            RdpBuildConnectResponse(&Response, 0, &m_Domain, Gcc.Data, Gcc.Size);
        hr = (Gcc.Error || Response.Error) ? E_OUTOFMEMORY : SendX224Data(&Response);
    }
    m_Server.SecurityData = NULL;
    m_Server.SecuritySize = 0;
    RdpWriterFree(&Gcc);
    RdpWriterFree(&Response);
    RdpWriterFree(&Security);

    if (SUCCEEDED(hr))
        m_State = RdpWdStateMcsDomain;
    return hr;
}

/* Domain PDUs from the client: erect, attach, joins, send data, ultimatum */
HRESULT
CRdpWdStack::HandleDomainPdu()
{
    RDP_READER Reader;
    RDP_WRITER Writer;
    BYTE Choice;
    HRESULT hr = S_OK;

    if (m_PduSize < 8)
        return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);

    if ((m_Pdu[5] & 0xF0) == RDP_X224_DISCONNECT_REQUEST)
    {
        m_Reason = RDP_WD_DISCONNECT_CLIENT;
        return S_FALSE;
    }
    if (m_Pdu[5] != RDP_X224_DATA)
        return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);

    RdpReaderInit(&Reader, m_Pdu + 7, m_PduSize - 7);
    Choice = RdpRead8(&Reader) >> 2;

    switch (Choice)
    {
        case RDP_MCS_ERECT_DOMAIN:
            break;

        case RDP_MCS_ATTACH_USER_REQ:
        {
            ULONG Index;

            m_Attached = TRUE;
            RdpWriterInit(&Writer);
            RdpWrite8(&Writer, (RDP_MCS_ATTACH_USER_CNF << 2) | 2);
            RdpWrite8(&Writer, 0);
            RdpWrite16BE(&Writer, (USHORT)(m_UserId - RDP_MCS_USERCHANNEL_BASE));
            hr = SendX224Data(&Writer);
            RdpWriterFree(&Writer);

            /* With skip channel join every channel counts as joined now */
            if (m_Server.EarlyCapabilityFlags & RDP_SC_EARLY_SKIP_CHANNELJOIN)
            {
                Index = 2 + m_Server.ChannelCount + (m_Server.HaveMessageChannel ? 1 : 0);
                m_JoinedCount = (USHORT)Index;
            }
            break;
        }

        case RDP_MCS_CHANNEL_JOIN_REQ:
        {
            USHORT Initiator = RdpRead16BE(&Reader);
            USHORT ChannelId = RdpRead16BE(&Reader);
            BYTE Result = 0;

            UNREFERENCED_PARAMETER(Initiator);
            if (Reader.Error || !m_Attached)
                return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);

            if (ChannelId != m_UserId &&
                ChannelId != RDP_MCS_IO_CHANNEL &&
                !(m_Server.HaveMessageChannel && ChannelId == m_Server.MessageChannelId) &&
                !m_Channels.IsStaticChannel(ChannelId))
            {
                /* rt-no-such-channel */
                Result = 14;
            }
            else
            {
                m_JoinedCount++;
            }

            RdpWriterInit(&Writer);
            RdpWrite8(&Writer, (RDP_MCS_CHANNEL_JOIN_CNF << 2) | 2);
            RdpWrite8(&Writer, (BYTE)(Result << 4));
            RdpWrite16BE(&Writer, (USHORT)(m_UserId - RDP_MCS_USERCHANNEL_BASE));
            RdpWrite16BE(&Writer, ChannelId);
            RdpWrite16BE(&Writer, ChannelId);
            hr = SendX224Data(&Writer);
            RdpWriterFree(&Writer);
            break;
        }

        case RDP_MCS_SEND_DATA_REQ:
        {
            USHORT ChannelId;
            ULONG Length;

            RdpSkip(&Reader, 2);
            ChannelId = RdpRead16BE(&Reader);
            RdpSkip(&Reader, 1);
            Length = RdpRead8(&Reader);
            if (Length & 0x80)
                Length = ((Length & 0x3F) << 8) | RdpRead8(&Reader);
            if (Reader.Error || Length > RdpReaderRemaining(&Reader))
                return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);

            hr = HandleSendDataRequest(ChannelId, RdpReadPointer(&Reader, Length), Length);
            break;
        }

        case RDP_MCS_DISCONNECT_PROVIDER:
            m_Reason = RDP_WD_DISCONNECT_CLIENT;
            return S_FALSE;

        default:
            WARN("Unexpected MCS PDU %u\n", Choice);
            return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
    }

    return hr;
}

HRESULT
CRdpWdStack::HandleSendDataRequest(
    _In_ USHORT ChannelId,
    _In_reads_bytes_(Size) const BYTE *Data,
    _In_ ULONG Size)
{
    BOOL MessageChannel = m_Server.HaveMessageChannel && ChannelId == m_Server.MessageChannelId;
    USHORT SecurityFlags = 0;
    ULONG Offset = 0;
    ULONG Length = Size;

    if (m_Sec.IsActive())
    {
        /* Decrypted in place inside m_Pdu */
        if (!m_Sec.Unwrap(const_cast<PBYTE>(Data), Size, &SecurityFlags, &Offset, &Length))
        {
            ERR("Bad security header or signature\n");
            return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
        }

        if (SecurityFlags & RDP_SEC_EXCHANGE_PKT)
        {
            if (ChannelId != RDP_MCS_IO_CHANNEL || m_State != RdpWdStateMcsDomain || m_Sec.HaveKeys())
                return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
            return m_Sec.ProcessExchange(SecurityFlags, Data + Offset, Length);
        }

        /* The client encrypts everything but licensing */
        if (!(SecurityFlags & (RDP_SEC_ENCRYPT | RDP_SEC_LICENSE_PKT)))
        {
            ERR("Unencrypted PDU 0x%x\n", SecurityFlags);
            return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
        }
    }
    else if (MessageChannel || (ChannelId == RDP_MCS_IO_CHANNEL && m_State < RdpWdStateCapabilities))
    {
        /* Enhanced security keeps a basic header until Demand Active */
        if (Size < 4)
            return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
        SecurityFlags = Data[0] | (Data[1] << 8);
        Offset = 4;
        Length = Size - 4;
    }

    Data += Offset;
    Size = Length;

    if (SecurityFlags & RDP_SEC_AUTODETECT_RSP)
        return (ChannelId == RDP_MCS_IO_CHANNEL || MessageChannel) ? HandleAutoDetect(Data, Size) : S_OK;

    if (ChannelId == RDP_MCS_IO_CHANNEL)
    {
        if (m_State < RdpWdStateLicensing)
        {
            if (!(SecurityFlags & RDP_SEC_INFO_PKT))
                return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
            return HandleClientInfo(Data, Size);
        }

        if (SecurityFlags & RDP_SEC_LICENSE_PKT)
            return HandleClientLicense(Data, Size);

        /* Only licensing traffic is valid before Demand Active */
        if (m_State == RdpWdStateLicensing)
            return S_OK;

        if (Size < 6)
            return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);

        /* Share control header: a length of 0x8000 is a flow PDU */
        if ((Data[0] | (Data[1] << 8)) == 0x8000)
            return S_OK;
        return HandleShareControl(Data, Size);
    }

    if (MessageChannel)
        return S_OK;

    if (m_Channels.IsStaticChannel(ChannelId))
    {
        if (m_State >= RdpWdStateCapabilities && !m_Channels.OnChannelPdu(ChannelId, Data, Size))
            return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
        return S_OK;
    }

    WARN("Data for unknown channel %u\n", ChannelId);
    return S_OK;
}

/* Keeps the latest licensing reply for RequestClientLicense */
HRESULT
CRdpWdStack::HandleClientLicense(
    _In_reads_bytes_(Size) const BYTE *Data,
    _In_ ULONG Size)
{
    PBYTE Copy;

    if (Size < 4)
        return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);

    Copy = (PBYTE)RdpWdAlloc(Size);
    if (!Copy)
        return E_OUTOFMEMORY;
    CopyMemory(Copy, Data, Size);

    EnterCriticalSection(&m_Lock);
    RdpWdFree(m_LicenseReply);
    m_LicenseReply = Copy;
    m_LicenseReplySize = Size;
    SetEvent(m_LicenseEvent);
    LeaveCriticalSection(&m_Lock);
    return S_OK;
}

/* Responses to the connect time RTT and bandwidth requests */
HRESULT
CRdpWdStack::HandleAutoDetect(
    _In_reads_bytes_(Size) const BYTE *Data,
    _In_ ULONG Size)
{
    RDP_READER Reader;
    BYTE HeaderLength;
    BYTE TypeId;
    USHORT ResponseType;
    ULONG TimeDelta;
    ULONG ByteCount;

    RdpReaderInit(&Reader, Data, Size);
    HeaderLength = RdpRead8(&Reader);
    TypeId = RdpRead8(&Reader);
    RdpSkip(&Reader, 2);
    ResponseType = RdpRead16(&Reader);
    if (Reader.Error || HeaderLength < 6 || TypeId != RDP_AUTODETECT_RESPONSE)
        return S_OK;

    EnterCriticalSection(&m_Lock);
    switch (ResponseType)
    {
        case RDP_RTT_RESPONSE:
            if (m_RttSent && !m_HaveRtt)
            {
                m_BaseRtt = (ULONG)(GetTickCount64() - m_RttSent);
                m_HaveRtt = TRUE;
            }
            break;

        case RDP_BW_RESULTS_CONNECT:
            TimeDelta = RdpRead32(&Reader);
            ByteCount = RdpRead32(&Reader);
            if (!Reader.Error)
            {
                /* Kilobits per second; a zero delta means faster than the timer */
                m_Bandwidth = TimeDelta ? (ULONG)(((ULONG64)ByteCount * 8) / TimeDelta) : 0xFFFFFFFF;
                SetEvent(m_AutoDetectEvent);
            }
            break;

        default:
            break;
    }
    LeaveCriticalSection(&m_Lock);
    return S_OK;
}

HRESULT
CRdpWdStack::HandleClientInfo(
    _In_reads_bytes_(Size) const BYTE *Data,
    _In_ ULONG Size)
{
    RDP_CLIENT_INFO Info;

    if (!RdpParseClientInfo(Data, Size, &Info))
    {
        ERR("Bad Client Info PDU\n");
        return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
    }
    if (!(Info.Flags & RDP_INFO_UNICODE))
    {
        SecureZeroMemory(&Info, sizeof(Info));
        return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
    }

    /* Only MPPC 8K is taken from the client */
    if (Info.Flags & RDP_INFO_COMPRESSION)
        m_Channels.EnableCompression();

    EnterCriticalSection(&m_Lock);
    m_Info = Info;
    m_HaveInfo = TRUE;
    m_State = RdpWdStateLicensing;
    LeaveCriticalSection(&m_Lock);
    SecureZeroMemory(&Info, sizeof(Info));

    TRACE("Client info: user '%S' domain '%S'\n", m_Info.UserName, m_Info.Domain);
    m_Callback->OnStartLicensing();
    return S_OK;
}

HRESULT
CRdpWdStack::SendControl(
    _In_ USHORT Action,
    _In_ USHORT GrantId,
    _In_ ULONG ControlId)
{
    BYTE Payload[8];

    Payload[0] = (BYTE)Action;
    Payload[1] = (BYTE)(Action >> 8);
    Payload[2] = (BYTE)GrantId;
    Payload[3] = (BYTE)(GrantId >> 8);
    CopyMemory(Payload + 4, &ControlId, sizeof(ControlId));
    return SendShareData(RDP_PDUTYPE2_CONTROL, RDP_STREAM_LOW, Payload, sizeof(Payload));
}

HRESULT
CRdpWdStack::HandleShareControl(
    _In_reads_bytes_(Size) const BYTE *Data,
    _In_ ULONG Size)
{
    USHORT TotalLength = Data[0] | (Data[1] << 8);
    USHORT PduType = (Data[2] | (Data[3] << 8)) & 0x0F;
    BYTE Payload[4];
    HRESULT hr;

    if (TotalLength > Size || TotalLength < 6)
        return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
    Size = TotalLength;

    switch (PduType)
    {
        case RDP_PDUTYPE_CONFIRMACTIVE:
            if (!RdpParseConfirmActive(Data, Size, &m_Confirm) ||
                m_Confirm.ShareId != m_ShareId ||
                m_Confirm.OriginatorId != RDP_MCS_SERVER_USER)
            {
                ERR("Bad Confirm Active\n");
                return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
            }

            if (m_State != RdpWdStateCapabilities)
                return S_OK;

            m_State = RdpWdStateFinalizing;
            m_InputEnabled = TRUE;
            m_SaltedOutput = (m_Confirm.GeneralExtraFlags & RDP_ENC_SALTED_CHECKSUM) != 0;

            /* Synchronize, then Cooperate */
            Payload[0] = 1;
            Payload[1] = 0;
            Payload[2] = 0;
            Payload[3] = 0;
            hr = SendShareData(RDP_PDUTYPE2_SYNCHRONIZE, RDP_STREAM_LOW, Payload, sizeof(Payload));
            if (SUCCEEDED(hr))
                hr = SendControl(RDP_CTRLACTION_COOPERATE, 0, 0);
            return hr;

        case RDP_PDUTYPE_DATA:
            return HandleShareData(Data, Size);

        default:
            TRACE("Ignoring share PDU type %u\n", PduType);
            return S_OK;
    }
}

HRESULT
CRdpWdStack::HandleShareData(
    _In_reads_bytes_(Size) const BYTE *Data,
    _In_ ULONG Size)
{
    const BYTE *Payload = Data + 18;
    ULONG PayloadSize;
    BYTE PduType2;
    BYTE Empty[8];

    if (Size < 18 || m_State < RdpWdStateFinalizing)
        return S_OK;

    PduType2 = Data[14];
    PayloadSize = Size - 18;

    switch (PduType2)
    {
        case RDP_PDUTYPE2_INPUT:
            if (m_InputEnabled && !RdpDecodeSlowPathInput(&m_Input, Payload, PayloadSize, this))
                return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
            return S_OK;

        case RDP_PDUTYPE2_SYNCHRONIZE:
            return S_OK;

        case RDP_PDUTYPE2_CONTROL:
        {
            USHORT Action;

            if (PayloadSize < 8)
                return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
            Action = Payload[0] | (Payload[1] << 8);
            if (Action == RDP_CTRLACTION_REQUEST_CONTROL)
                return SendControl(RDP_CTRLACTION_GRANTED_CONTROL, m_UserId, RDP_MCS_SERVER_USER);
            return S_OK;
        }

        case RDP_PDUTYPE2_FONTLIST:
        {
            HRESULT hr;

            /* numberEntries, totalNumEntries, mapFlags FIRST|LAST, entrySize */
            ZeroMemory(Empty, sizeof(Empty));
            Empty[4] = 0x03;
            Empty[6] = 0x04;
            hr = SendShareData(RDP_PDUTYPE2_FONTMAP, RDP_STREAM_LOW, Empty, sizeof(Empty));
            if (FAILED(hr))
                return hr;

            if (m_State == RdpWdStateFinalizing)
            {
                m_State = RdpWdStateActive;
                TRACE("Share active %lux%lu\n", m_Input.Width, m_Input.Height);
                RDP_WD_LAYOUT Layout;
                GetDisplayLayout(&Layout);
                m_Channels.OnShareActive(&Layout, m_Width, m_Height);
                m_Callback->OnShareActive();
            }
            return S_OK;
        }

        case RDP_PDUTYPE2_SHUTDOWN_REQUEST:
            return SendShareData(RDP_PDUTYPE2_SHUTDOWN_DENIED, RDP_STREAM_LOW, NULL, 0);

        case RDP_PDUTYPE2_REFRESH_RECT:
        case RDP_PDUTYPE2_SUPPRESS_OUTPUT:
        case RDP_PDUTYPE2_FRAME_ACKNOWLEDGE:
        default:
            return S_OK;
    }
}

HRESULT
CRdpWdStack::HandleFastPath()
{
    ULONG HeaderSize;
    ULONG Offset;
    ULONG Length;

    if (m_Sec.IsActive())
    {
        HeaderSize = (m_Pdu[1] & 0x80) ? 3 : 2;
        if (!(m_Pdu[0] & RDP_FASTPATH_INPUT_ENCRYPTED) ||
            !m_Sec.UnwrapFastPath(m_Pdu[0], m_Pdu + HeaderSize, m_PduSize - HeaderSize, &Offset, &Length))
        {
            ERR("Bad fast path input signature\n");
            return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
        }

        /* Hand the decoder a plain PDU */
        MoveMemory(m_Pdu + HeaderSize, m_Pdu + HeaderSize + Offset, Length);
        m_Pdu[0] &= ~(RDP_FASTPATH_INPUT_ENCRYPTED | RDP_FASTPATH_INPUT_SECURE_CHECKSUM);
        m_PduSize = HeaderSize + Length;
    }

    if (!m_InputEnabled)
        return S_OK;
    if (!RdpDecodeFastPathInput(&m_Input, m_Pdu, m_PduSize, this))
        return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
    return S_OK;
}

HRESULT
CRdpWdStack::Run()
{
    HRESULT hr;
    BOOL FastPath;

    for (;;)
    {
        hr = ReadPdu(&FastPath);
        if (FAILED(hr))
        {
            if (m_Closing)
                return S_OK;
            return hr;
        }

        if (FastPath)
        {
            if (m_State < RdpWdStateCapabilities)
                return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
            hr = HandleFastPath();
        }
        else
        {
            switch (m_State)
            {
                case RdpWdStateX224:
                    hr = HandleConnectionRequest();
                    break;
                case RdpWdStateMcsConnect:
                    hr = HandleConnectInitial();
                    break;
                default:
                    hr = HandleDomainPdu();
                    break;
            }
        }

        if (hr == S_FALSE)
            return S_OK;
        if (FAILED(hr))
        {
            if (m_Reason == RDP_WD_DISCONNECT_NETWORK)
                m_Reason = RDP_WD_DISCONNECT_PROTOCOL;
            return hr;
        }
    }
}

/* Demand Active goes out once licensing is done and the session is connected */
HRESULT
CRdpWdStack::SendDemandActiveIfReady()
{
    RDP_DEMAND_ACTIVE Demand;
    RDP_WRITER Writer;
    HRESULT hr = S_OK;

    EnterCriticalSection(&m_Lock);

    if (m_DemandSent || !m_LicenseDone || !m_ShareConnected || m_Closing)
        goto Done;

    m_ShareId = (++m_ShareCount << 16) | RDP_MCS_SERVER_USER;
    m_DemandSent = TRUE;
    m_State = RdpWdStateCapabilities;

    if (m_Gcc.EarlyCapabilityFlags & RDP_CS_EARLY_MONITOR_LAYOUT)
    {
        hr = SendMonitorLayout();
        if (FAILED(hr))
            goto Done;
    }

    ZeroMemory(&Demand, sizeof(Demand));
    Demand.ShareId = m_ShareId;
    Demand.SessionId = m_SessionId;
    Demand.Width = m_Width;
    Demand.Height = m_Height;
    Demand.Bpp = m_Bpp;
    Demand.MultiFragmentMaxSize = RDP_MULTIFRAGMENT_MAX;
    Demand.HorizontalWheel = m_Config.HorizontalWheel;
    Demand.RelativeMouse = m_Config.RelativeMouse;

    RdpWriterInit(&Writer);
    RdpBuildDemandActive(&Writer, &Demand);
    hr = Writer.Error ? E_OUTOFMEMORY : SendChannelPdu(RDP_MCS_IO_CHANNEL, Writer.Data, Writer.Size);
    RdpWriterFree(&Writer);

Done:
    LeaveCriticalSection(&m_Lock);
    return hr;
}

HRESULT
CRdpWdStack::SendMonitorLayout()
{
    RDP_WRITER Writer;
    HRESULT hr = E_OUTOFMEMORY;
    ULONG Start;

    RdpWriterInit(&Writer);
    Start = RdpBeginShareData(&Writer, m_ShareId, RDP_STREAM_LOW, RDP_PDUTYPE2_MONITOR_LAYOUT, 0);

    RDP_WD_LAYOUT Layout;
    GetDisplayLayout(&Layout);
    RdpWrite32(&Writer, Layout.Count);
    for (ULONG i = 0; i < Layout.Count; i++)
    {
        const RDP_MONITOR_DEF &Monitor = Layout.Monitors[i];
        RdpWrite32(&Writer, (ULONG)Monitor.Left);
        RdpWrite32(&Writer, (ULONG)Monitor.Top);
        RdpWrite32(&Writer, (ULONG)Monitor.Right);
        RdpWrite32(&Writer, (ULONG)Monitor.Bottom);
        RdpWrite32(&Writer, Monitor.Flags);
    }

    RdpEndShareData(&Writer, Start);
    if (!Writer.Error)
        hr = SendChannelPdu(RDP_MCS_IO_CHANNEL, Writer.Data, Writer.Size);
    RdpWriterFree(&Writer);
    return hr;
}

/* IRdpWdStack */

HRESULT
STDMETHODCALLTYPE
CRdpWdStack::GetClientData(
    _Out_ WTS_CLIENT_DATA *ClientData)
{
    static const USHORT DepthCodes[][2] =
    {
        { 4, 1 }, { 8, 2 }, { 15, 16 }, { 16, 4 }, { 24, 8 }, { 32, 24 }
    };

    ZeroMemory(ClientData, sizeof(*ClientData));

    EnterCriticalSection(&m_Lock);
    if (!m_HaveInfo)
    {
        LeaveCriticalSection(&m_Lock);
        return HRESULT_FROM_WIN32(ERROR_NOT_READY);
    }

    ClientData->fDisableCtrlAltDel = (m_Info.Flags & RDP_INFO_DISABLECTRLALTDEL) != 0;
    ClientData->fDoubleClickDetect = (m_Info.Flags & RDP_INFO_MOUSE) != 0;
    ClientData->fEnableWindowsKey = (m_Info.Flags & RDP_INFO_ENABLEWINDOWSKEY) != 0;
    ClientData->fInheritAutoLogon = (m_Info.Flags & RDP_INFO_AUTOLOGON) != 0;
    ClientData->fPromptForPassword = !(m_Info.Flags & RDP_INFO_AUTOLOGON);
    ClientData->fUsingSavedCreds = (m_Info.Flags & RDP_INFO_USING_SAVED_CREDS) != 0;
    ClientData->fPasswordIsScPin = (m_Info.Flags & RDP_INFO_PASSWORD_IS_SC_PIN) != 0;
    ClientData->fMaximizeShell = (m_Info.Flags & RDP_INFO_MAXIMIZESHELL) != 0;
    ClientData->fNoAudioPlayback = (m_Info.Flags & RDP_INFO_NOAUDIOPLAYBACK) != 0;
    ClientData->fRemoteConsoleAudio = (m_Info.Flags & RDP_INFO_REMOTECONSOLEAUDIO) != 0;
    ClientData->fMouse = TRUE;
    ClientData->fInheritInitialProgram = m_Info.AlternateShell[0] != UNICODE_NULL;

    lstrcpynW(ClientData->Domain, m_Info.Domain, _countof(ClientData->Domain));
    lstrcpynW(ClientData->UserName, m_Info.UserName, _countof(ClientData->UserName));
    lstrcpynW(ClientData->Password, m_Info.Password, _countof(ClientData->Password));
    lstrcpynW(ClientData->WorkDirectory, m_Info.WorkingDir, _countof(ClientData->WorkDirectory));
    lstrcpynW(ClientData->InitialProgram, m_Info.AlternateShell, _countof(ClientData->InitialProgram));
    lstrcpynW(ClientData->ClientAddress, m_Info.ClientAddress, _countof(ClientData->ClientAddress));
    lstrcpynW(ClientData->ClientDirectory, m_Info.ClientDir, _countof(ClientData->ClientDirectory));
    ClientData->ClientAddressFamily = m_Info.ClientAddressFamily;
    ClientData->PerformanceFlags = m_Info.PerformanceFlags;
    ClientData->EncryptionLevel = (BYTE)(m_Sec.IsActive() ? m_Sec.Level() : m_Sec.ConfiguredLevel());
    ClientData->ClientSessionId = m_Info.ClientSessionId;
    if (m_Info.HaveTimeZone)
        ClientData->ClientTimeZone = m_Info.TimeZone;

    lstrcpynW(ClientData->ProtocolName, L"RDP", _countof(ClientData->ProtocolName));
    ClientData->ProtocolType = 2;
    ClientData->HRes = m_Width;
    ClientData->VRes = m_Height;
    for (ULONG i = 0; i < _countof(DepthCodes); i++)
    {
        if (DepthCodes[i][0] == m_Bpp)
            ClientData->ColorDepth = DepthCodes[i][1];
    }

    ClientData->KeyboardLayout = m_Gcc.KeyboardLayout;
    ClientData->ActiveInputLocale = m_Gcc.KeyboardLayout;
    ClientData->KeyboardType = m_Gcc.KeyboardType;
    ClientData->KeyboardSubType = m_Gcc.KeyboardSubType;
    ClientData->KeyboardFunctionKey = m_Gcc.KeyboardFunctionKey;
    lstrcpynW(ClientData->imeFileName, m_Gcc.ImeFileName, _countof(m_Gcc.ImeFileName));
    lstrcpynW(ClientData->ClientName, m_Gcc.ClientName, _countof(m_Gcc.ClientName));
    lstrcpynW(ClientData->ClientDigProductId, m_Gcc.ClientDigProductId, _countof(m_Gcc.ClientDigProductId));
    ClientData->SerialNumber = m_Gcc.SerialNumber;
    ClientData->ClientBuildNumber = m_Gcc.ClientBuild;
    ClientData->ClientProductId = m_Gcc.ClientProductId;

    LeaveCriticalSection(&m_Lock);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CRdpWdStack::PresentDisplay(
    _In_ const RDP_WD_UPDATE *Update)
{
    return m_Channels.PresentDisplay(Update);
}

VOID
STDMETHODCALLTYPE
CRdpWdStack::GetDisplayLayout(
    _Out_ RDP_WD_LAYOUT *Layout)
{
    LONG Left = 0, Top = 0, Right = 0, Bottom = 0;

    ZeroMemory(Layout, sizeof(*Layout));
    for (ULONG i = 0; i < m_Gcc.MonitorCount; i++)
    {
        const RDP_MONITOR_DEF &Monitor = m_Gcc.Monitors[i];
        if (Monitor.Right < Monitor.Left || Monitor.Bottom < Monitor.Top)
            break;

        Left = min(Left, Monitor.Left);
        Top = min(Top, Monitor.Top);
        Right = max(Right, Monitor.Right);
        Bottom = max(Bottom, Monitor.Bottom);
        Layout->Monitors[i] = Monitor;
        Layout->Count++;
    }

    if (Layout->Count && Layout->Count == m_Gcc.MonitorCount &&
        (LONGLONG)Right - Left + 1 == m_Width &&
        (LONGLONG)Bottom - Top + 1 == m_Height)
    {
        return;
    }

    Layout->Count = 1;
    Layout->Monitors[0] = {0, 0, m_Width - 1, m_Height - 1, 1};
}

HRESULT
STDMETHODCALLTYPE
CRdpWdStack::GetClientMonitorData(
    _Out_ PUINT NumMonitors,
    _Out_ PUINT PrimaryMonitor)
{
    *NumMonitors = max(m_Gcc.MonitorCount, 1UL);
    *PrimaryMonitor = 0;
    for (ULONG i = 0; i < m_Gcc.MonitorCount; i++)
    {
        if (m_Gcc.Monitors[i].Flags & 1)
            *PrimaryMonitor = i;
    }
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CRdpWdStack::GetUserCredentials(
    _Out_ WTS_USER_CREDENTIAL *Credentials)
{
    ZeroMemory(Credentials, sizeof(*Credentials));

    EnterCriticalSection(&m_Lock);
    if (!m_HaveInfo)
    {
        LeaveCriticalSection(&m_Lock);
        return HRESULT_FROM_WIN32(ERROR_NOT_READY);
    }
    lstrcpynW(Credentials->UserName, m_Info.UserName, _countof(Credentials->UserName));
    lstrcpynW(Credentials->Password, m_Info.Password, _countof(Credentials->Password));
    lstrcpynW(Credentials->Domain, m_Info.Domain, _countof(Credentials->Domain));
    LeaveCriticalSection(&m_Lock);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CRdpWdStack::GetLicensingCapabilities(
    _Out_ WTS_LICENSE_CAPABILITIES *Caps)
{
    ULONG Bytes;

    ZeroMemory(Caps, sizeof(*Caps));

    /* RSA exchange; RDP 4 clients speak licensing version 2 */
    Caps->KeyExchangeAlg = 1;
    if (m_Gcc.Version > 0x00080001)
    {
        Caps->ProtocolVer = 0x00010003;
        Caps->fAuthenticateServer = !m_Sec.IsActive();
        Caps->CertType = m_Sec.IsActive() ? WTS_CERT_TYPE_PROPRIETORY : WTS_CERT_TYPE_INVALID;
    }
    else
    {
        Caps->ProtocolVer = 0x00010002;
        Caps->fAuthenticateServer = TRUE;
    }

    Bytes = (ULONG)(lstrlenW(m_Gcc.ClientName) * sizeof(WCHAR));
    Caps->cbClientName = sizeof(Caps->rgbClientName);
    CopyMemory(Caps->rgbClientName, m_Gcc.ClientName, min(Bytes, (ULONG)sizeof(Caps->rgbClientName)));
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CRdpWdStack::SendLicensePdu(
    _In_reads_bytes_(Size) const BYTE *Pdu,
    _In_ ULONG Size)
{

    USHORT Flags = RDP_SEC_LICENSE_PKT;
    BOOL Encrypt = FALSE;
    HRESULT hr;

    if (!Pdu || Size < 4)
        return E_INVALIDARG;

    /* Standard security encrypts licensing only when the client asked for it */
    if (m_Sec.IsActive())
    {
        Flags |= RDP_SEC_LICENSE_ENCRYPT;
        Encrypt = m_Sec.EncryptedLicensing() && m_Sec.EncryptsOutput();
    }

    hr = SendSecure(RDP_MCS_IO_CHANNEL, Flags, Encrypt, Pdu, Size);
    if (SUCCEEDED(hr))
        m_LicenseSent = TRUE;
    return hr;
}

HRESULT
STDMETHODCALLTYPE
CRdpWdStack::RequestClientLicense(
    _In_reads_bytes_(Size) const BYTE *Pdu,
    _In_ ULONG Size,
    _Out_writes_bytes_to_opt_(*ReplySize, *ReplySize) PBYTE Reply,
    _Inout_ PULONG ReplySize)
{
    HANDLE Events[2];
    DWORD Wait;
    HRESULT hr;

    EnterCriticalSection(&m_Lock);
    RdpWdFree(m_LicenseReply);
    m_LicenseReply = NULL;
    m_LicenseReplySize = 0;
    ResetEvent(m_LicenseEvent);
    LeaveCriticalSection(&m_Lock);

    hr = SendLicensePdu(Pdu, Size);
    if (FAILED(hr))
        return hr;

    Events[0] = m_LicenseEvent;
    Events[1] = m_AbortEvent;
    Wait = WaitForMultipleObjects(_countof(Events), Events, FALSE, RDP_LICENSE_TIMEOUT);
    if (Wait == WAIT_OBJECT_0 + 1)
        return E_ABORT;
    if (Wait != WAIT_OBJECT_0)
        return HRESULT_FROM_NT(STATUS_IO_TIMEOUT);

    EnterCriticalSection(&m_Lock);
    if (!m_LicenseReply)
    {
        hr = E_ABORT;
    }
    else if (!Reply || *ReplySize < m_LicenseReplySize)
    {
        *ReplySize = m_LicenseReplySize;
        hr = HRESULT_FROM_NT(STATUS_BUFFER_TOO_SMALL);
    }
    else
    {
        CopyMemory(Reply, m_LicenseReply, m_LicenseReplySize);
        *ReplySize = m_LicenseReplySize;
        hr = S_OK;
    }
    LeaveCriticalSection(&m_Lock);
    return hr;
}

HRESULT
STDMETHODCALLTYPE
CRdpWdStack::LicensingComplete(
    _In_ ULONG Complete)
{
    static const BYTE ValidClient[] = RDP_LICENSE_VALID_CLIENT_PDU;
    HRESULT hr;

    if (!Complete)
        return S_OK;

    if (!m_LicenseSent)
    {
        hr = SendLicensePdu(ValidClient, sizeof(ValidClient));
        if (FAILED(hr))
            return hr;
    }

    /* Network detection runs between licensing and Demand Active */
    if (m_Gcc.ConnectionType == RDP_CONNECTION_TYPE_AUTODETECT &&
        (m_Gcc.EarlyCapabilityFlags & RDP_CS_EARLY_NETCHAR_AUTODETECT))
    {
        RunAutoDetect();
    }

    EnterCriticalSection(&m_Lock);
    m_LicenseDone = TRUE;
    LeaveCriticalSection(&m_Lock);
    return SendDemandActiveIfReady();
}

HRESULT
CRdpWdStack::SendAutoDetect(
    _In_ USHORT RequestType,
    _In_reads_bytes_opt_(Size) const BYTE *Payload,
    _In_ ULONG Size,
    _In_ BOOL PayloadLength)
{
    RDP_WRITER Writer;
    USHORT ChannelId;
    HRESULT hr = E_OUTOFMEMORY;

    ChannelId = m_Server.HaveMessageChannel ? m_Server.MessageChannelId : (USHORT)RDP_MCS_IO_CHANNEL;

    RdpWriterInit(&Writer);
    RdpWrite8(&Writer, (BYTE)(PayloadLength ? 8 : 6 + Size));
    RdpWrite8(&Writer, RDP_AUTODETECT_REQUEST);
    RdpWrite16(&Writer, m_AutoDetectSequence++);
    RdpWrite16(&Writer, RequestType);
    if (PayloadLength)
        RdpWrite16(&Writer, (USHORT)Size);
    if (Size)
        RdpWriteBytes(&Writer, Payload, Size);
    if (!Writer.Error)
        hr = SendSecure(ChannelId, RDP_SEC_AUTODETECT_REQ, m_Sec.EncryptsOutput(), Writer.Data, Writer.Size);
    RdpWriterFree(&Writer);
    return hr;
}

/* RTT and bandwidth probe, then the Network Characteristics Result */
VOID
CRdpWdStack::RunAutoDetect()
{
    HANDLE Events[2];
    PBYTE Filler;
    BYTE Result[12];
    ULONG Bandwidth;
    ULONG Rtt;

    Filler = (PBYTE)RdpWdAlloc(RDP_BW_PAYLOAD_SIZE);
    if (!Filler)
        return;

    ResetEvent(m_AutoDetectEvent);
    EnterCriticalSection(&m_Lock);
    m_RttSent = GetTickCount64();
    m_HaveRtt = FALSE;
    m_Bandwidth = 0;
    LeaveCriticalSection(&m_Lock);

    if (FAILED(SendAutoDetect(RDP_RTT_REQUEST_CONNECT, NULL, 0, FALSE)) ||
        FAILED(SendAutoDetect(RDP_BW_START_CONNECT, NULL, 0, FALSE)) ||
        FAILED(SendAutoDetect(RDP_BW_PAYLOAD, Filler, RDP_BW_PAYLOAD_SIZE, TRUE)) ||
        FAILED(SendAutoDetect(RDP_BW_STOP_CONNECT, NULL, 0, TRUE)))
    {
        RdpWdFree(Filler);
        return;
    }
    RdpWdFree(Filler);

    Events[0] = m_AutoDetectEvent;
    Events[1] = m_AbortEvent;
    if (WaitForMultipleObjects(_countof(Events), Events, FALSE, RDP_AUTODETECT_TIMEOUT) != WAIT_OBJECT_0)
    {
        WARN("No bandwidth result from the client\n");
        return;
    }

    EnterCriticalSection(&m_Lock);
    Rtt = m_HaveRtt ? m_BaseRtt : 0;
    Bandwidth = m_Bandwidth;
    LeaveCriticalSection(&m_Lock);

    /* baseRTT, bandwidth, averageRTT */
    CopyMemory(Result, &Rtt, sizeof(Rtt));
    CopyMemory(Result + 4, &Bandwidth, sizeof(Bandwidth));
    CopyMemory(Result + 8, &Rtt, sizeof(Rtt));
    TRACE("Network detection: RTT %lu ms, %lu kbit/s\n", Rtt, Bandwidth);
    SendAutoDetect(RDP_NETCHAR_RESULT_ALL, Result, sizeof(Result), FALSE);
}

HRESULT
STDMETHODCALLTYPE
CRdpWdStack::ConnectShare(
    _In_ ULONG SessionId)
{
    EnterCriticalSection(&m_Lock);
    m_SessionId = SessionId;
    m_ShareConnected = TRUE;
    LeaveCriticalSection(&m_Lock);
    return SendDemandActiveIfReady();
}

HRESULT
STDMETHODCALLTYPE
CRdpWdStack::SetKeyboardIndicators(
    _In_ USHORT LedFlags)
{
    BYTE Payload[4];

    if (m_State != RdpWdStateActive)
        return S_FALSE;

    Payload[0] = 0;
    Payload[1] = 0;
    Payload[2] = (BYTE)LedFlags;
    Payload[3] = (BYTE)(LedFlags >> 8);
    return SendShareData(RDP_PDUTYPE2_SET_KEYBOARD_INDICATORS, RDP_STREAM_LOW, Payload, sizeof(Payload));
}

HRESULT
STDMETHODCALLTYPE
CRdpWdStack::NotifyLogon(
    _In_ ULONG SessionId,
    _In_opt_ PCWSTR UserName,
    _In_opt_ PCWSTR Domain)
{
    RDP_WRITER Writer;
    ULONG UserBytes;
    ULONG DomainBytes;
    HRESULT hr = E_OUTOFMEMORY;

    if (m_State < RdpWdStateCapabilities)
        return HRESULT_FROM_WIN32(ERROR_NOT_READY);

    if (!UserName)
        UserName = L"";
    if (!Domain)
        Domain = L"";
    UserBytes = min((ULONG)(lstrlenW(UserName) + 1) * sizeof(WCHAR), 513UL);
    DomainBytes = min((ULONG)(lstrlenW(Domain) + 1) * sizeof(WCHAR), 52UL);

    /* TS_LOGON_INFO_VERSION_2 */
    RdpWriterInit(&Writer);
    RdpWrite32(&Writer, RDP_INFOTYPE_LOGON_LONG);
    RdpWrite16(&Writer, 1);
    RdpWrite32(&Writer, 576);
    RdpWrite32(&Writer, SessionId);
    RdpWrite32(&Writer, DomainBytes);
    RdpWrite32(&Writer, UserBytes);
    RdpWriteZero(&Writer, 558);
    RdpWriteBytes(&Writer, Domain, DomainBytes - sizeof(WCHAR));
    RdpWrite16(&Writer, 0);
    RdpWriteBytes(&Writer, UserName, UserBytes - sizeof(WCHAR));
    RdpWrite16(&Writer, 0);

    if (!Writer.Error)
        hr = SendShareData(RDP_PDUTYPE2_SAVE_SESSION_INFO, RDP_STREAM_LOW, Writer.Data, Writer.Size);
    RdpWriterFree(&Writer);
    return hr;
}

HRESULT
STDMETHODCALLTYPE
CRdpWdStack::SendLogonError(
    _In_ ULONG ErrorType,
    _In_ ULONG ErrorData)
{
    RDP_WRITER Writer;
    HRESULT hr = E_OUTOFMEMORY;

    if (m_State < RdpWdStateCapabilities)
        return HRESULT_FROM_WIN32(ERROR_NOT_READY);

    /* TS_LOGON_INFO_EXTENDED carrying TS_LOGON_ERRORS_INFO */
    RdpWriterInit(&Writer);
    RdpWrite32(&Writer, RDP_INFOTYPE_LOGON_EXTENDED);
    RdpWrite16(&Writer, 2 + 4 + 4 + 8);
    RdpWrite32(&Writer, RDP_LOGON_EX_LOGONERRORS);
    RdpWrite32(&Writer, 8);
    RdpWrite32(&Writer, ErrorType);
    RdpWrite32(&Writer, ErrorData);
    RdpWriteZero(&Writer, 570);

    if (!Writer.Error)
        hr = SendShareData(RDP_PDUTYPE2_SAVE_SESSION_INFO, RDP_STREAM_LOW, Writer.Data, Writer.Size);
    RdpWriterFree(&Writer);
    return hr;
}

HRESULT
STDMETHODCALLTYPE
CRdpWdStack::CreateVirtualChannel(
    _In_z_ PCSTR Name,
    _In_ BOOL Static,
    _In_ ULONG Priority,
    _Out_ PHANDLE Pipe)
{
    *Pipe = NULL;
    if (m_Closing)
        return HRESULT_FROM_WIN32(ERROR_CONNECTION_ABORTED);
    return m_Channels.Open(Name, Static, Priority, Pipe);
}

ULONG64
STDMETHODCALLTYPE
CRdpWdStack::GetLastInputTime()
{
    return m_Input.LastInputTime;
}

VOID
STDMETHODCALLTYPE
CRdpWdStack::Disconnect(
    _In_ ULONG ErrorInfo)
{
    static const BYTE Ultimatum[] = { 0x03, 0x00, 0x00, 0x09, 0x02, 0xF0, 0x80, 0x21, 0x80 };

    if (InterlockedExchange(&m_Closing, TRUE))
        return;
    SetEvent(m_AbortEvent);

    m_Reason = RDP_WD_DISCONNECT_SERVER;
    if (ErrorInfo && m_State >= RdpWdStateLicensing)
    {
        BYTE Payload[4];

        CopyMemory(Payload, &ErrorInfo, sizeof(Payload));
        SendShareData(RDP_PDUTYPE2_SET_ERROR_INFO, RDP_STREAM_LOW, Payload, sizeof(Payload));
    }
    if (m_State >= RdpWdStateMcsDomain)
        SendTpkt(Ultimatum, sizeof(Ultimatum));
    m_Transport->Close();
}

EXTERN_C
HRESULT
WINAPI
RdpWdCreateStack(
    _In_ IRdpTransport *Transport,
    _In_ IRdpWdCallback *Callback,
    _Outptr_ IRdpWdStack **Stack)
{
    CRdpWdStack *New;

    *Stack = NULL;
    if (!Transport || !Callback)
        return E_INVALIDARG;

    New = new CRdpWdStack(Transport, Callback);
    if (!New)
        return E_OUTOFMEMORY;
    *Stack = New;
    return S_OK;
}

EXTERN_C
BOOL
WINAPI
DllMain(
    _In_ HINSTANCE Instance,
    _In_ DWORD Reason,
    _In_ LPVOID Reserved)
{
    if (Reason == DLL_PROCESS_ATTACH)
    {
        DisableThreadLibraryCalls(Instance);
        RdpSecProcessAttach();
    }
    else if (Reason == DLL_PROCESS_DETACH && !Reserved)
    {
        RdpSecProcessDetach();
    }
    return TRUE;
}
