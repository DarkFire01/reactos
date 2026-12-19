/*
 * PROJECT:     ReactOS Remote Desktop
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     TCP listener, one socket per local address family
 */

#include "precomp.h"

WINE_DEFAULT_DEBUG_CHANNEL(rdpbase);

#define RDP_MAX_LISTEN_SOCKETS 4

class CRdpTcpListener : public IRdpListener
{
public:
    CRdpTcpListener(
        _In_ USHORT Port)
        : m_Refs(1),
          m_Port(Port),
          m_SocketCount(0),
          m_Thread(NULL),
          m_StopEvent(NULL),
          m_Callback(NULL)
    {
        for (ULONG i = 0; i < RDP_MAX_LISTEN_SOCKETS; i++)
        {
            m_Sockets[i] = INVALID_SOCKET;
            m_Events[i] = WSA_INVALID_EVENT;
        }
    }

    ~CRdpTcpListener()
    {
        Stop();
    }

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

    HRESULT STDMETHODCALLTYPE Start(_In_ IRdpListenerCallback *Callback) override;
    VOID STDMETHODCALLTYPE Stop() override;

private:
    HRESULT OpenSockets();
    static DWORD WINAPI AcceptThread(_In_ PVOID Context);
    VOID AcceptLoop();

    LONG m_Refs;
    USHORT m_Port;
    ULONG m_SocketCount;
    SOCKET m_Sockets[RDP_MAX_LISTEN_SOCKETS];
    WSAEVENT m_Events[RDP_MAX_LISTEN_SOCKETS];
    HANDLE m_Thread;
    HANDLE m_StopEvent;
    IRdpListenerCallback *m_Callback;
};

HRESULT
CRdpTcpListener::OpenSockets()
{
    ADDRINFOW Hints;
    PADDRINFOW Results = NULL;
    PADDRINFOW Entry;
    WCHAR PortText[8];
    int Error;

    ZeroMemory(&Hints, sizeof(Hints));
    Hints.ai_flags = AI_PASSIVE;
    Hints.ai_family = AF_UNSPEC;
    Hints.ai_socktype = SOCK_STREAM;
    Hints.ai_protocol = IPPROTO_TCP;
    _snwprintf(PortText, _countof(PortText), L"%u", m_Port);
    PortText[_countof(PortText) - 1] = UNICODE_NULL;

    Error = GetAddrInfoW(NULL, PortText, &Hints, &Results);
    if (Error)
        return HRESULT_FROM_WIN32(Error);

    for (Entry = Results; Entry && m_SocketCount < RDP_MAX_LISTEN_SOCKETS; Entry = Entry->ai_next)
    {
        SOCKET Socket;
        BOOL Exclusive = TRUE;

        Socket = socket(Entry->ai_family, Entry->ai_socktype, Entry->ai_protocol);
        if (Socket == INVALID_SOCKET)
            continue;

        setsockopt(Socket, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char *)&Exclusive, sizeof(Exclusive));
        if (Entry->ai_family == AF_INET6)
        {
            int Level = PROTECTION_LEVEL_UNRESTRICTED;
            setsockopt(Socket, IPPROTO_IPV6, IPV6_PROTECTION_LEVEL, (const char *)&Level, sizeof(Level));
        }

        if (bind(Socket, Entry->ai_addr, (int)Entry->ai_addrlen) == SOCKET_ERROR ||
            listen(Socket, SOMAXCONN) == SOCKET_ERROR)
        {
            WARN("bind/listen family %d port %u failed %d\n", Entry->ai_family, m_Port, WSAGetLastError());
            closesocket(Socket);
            continue;
        }

        m_Events[m_SocketCount] = WSACreateEvent();
        WSAEventSelect(Socket, m_Events[m_SocketCount], FD_ACCEPT);
        m_Sockets[m_SocketCount++] = Socket;
    }

    FreeAddrInfoW(Results);
    return m_SocketCount ? S_OK : HRESULT_FROM_WIN32(WSAEADDRNOTAVAIL);
}

HRESULT
CRdpTcpListener::Start(
    _In_ IRdpListenerCallback *Callback)
{
    WSADATA WsaData;
    HRESULT hr;

    if (m_Thread)
        return E_UNEXPECTED;

    if (WSAStartup(MAKEWORD(2, 2), &WsaData))
        return E_FAIL;

    m_Callback = Callback;
    hr = OpenSockets();
    if (FAILED(hr))
        return hr;

    m_StopEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!m_StopEvent)
        return HRESULT_FROM_WIN32(GetLastError());

    AddRef();
    m_Thread = CreateThread(NULL, 0, AcceptThread, this, 0, NULL);
    if (!m_Thread)
    {
        Release();
        return HRESULT_FROM_WIN32(GetLastError());
    }
    return S_OK;
}

VOID
CRdpTcpListener::Stop()
{
    if (m_StopEvent)
        SetEvent(m_StopEvent);

    if (m_Thread && GetThreadId(m_Thread) != GetCurrentThreadId())
        WaitForSingleObject(m_Thread, INFINITE);
    if (m_Thread)
    {
        CloseHandle(m_Thread);
        m_Thread = NULL;
    }

    for (ULONG i = 0; i < m_SocketCount; i++)
    {
        closesocket(m_Sockets[i]);
        WSACloseEvent(m_Events[i]);
        m_Sockets[i] = INVALID_SOCKET;
    }
    m_SocketCount = 0;

    if (m_StopEvent)
    {
        CloseHandle(m_StopEvent);
        m_StopEvent = NULL;
    }
}

DWORD
WINAPI
CRdpTcpListener::AcceptThread(
    _In_ PVOID Context)
{
    CRdpTcpListener *This = (CRdpTcpListener *)Context;

    This->AcceptLoop();
    This->Release();
    return 0;
}

VOID
CRdpTcpListener::AcceptLoop()
{
    HANDLE Waits[RDP_MAX_LISTEN_SOCKETS + 1];
    DWORD Index;

    Waits[0] = m_StopEvent;
    for (ULONG i = 0; i < m_SocketCount; i++)
        Waits[i + 1] = m_Events[i];

    for (;;)
    {
        Index = WaitForMultipleObjects(m_SocketCount + 1, Waits, FALSE, INFINITE);
        if (Index == WAIT_OBJECT_0 || Index >= WAIT_OBJECT_0 + m_SocketCount + 1)
            break;

        Index -= WAIT_OBJECT_0 + 1;
        WSAResetEvent(m_Events[Index]);

        for (;;)
        {
            SOCKET Client;
            IRdpTransport *Transport;
            u_long Blocking = 0;
            BOOL NoDelay = TRUE;

            Client = accept(m_Sockets[Index], NULL, NULL);
            if (Client == INVALID_SOCKET)
                break;

            /* Sockets inherit the event selection; the transport wants blocking I/O */
            WSAEventSelect(Client, NULL, 0);
            ioctlsocket(Client, FIONBIO, &Blocking);
            setsockopt(Client, IPPROTO_TCP, TCP_NODELAY, (const char *)&NoDelay, sizeof(NoDelay));

            if (FAILED(RdpBaseCreateSocketTransport(Client, &Transport)))
            {
                closesocket(Client);
                continue;
            }
            m_Callback->OnConnected(Transport);
            Transport->Release();
        }
    }
}

EXTERN_C
HRESULT
WINAPI
RdpBaseCreateTcpListener(
    _In_ USHORT Port,
    _Outptr_ IRdpListener **Listener)
{
    *Listener = new CRdpTcpListener(Port);
    return *Listener ? S_OK : E_OUTOFMEMORY;
}
