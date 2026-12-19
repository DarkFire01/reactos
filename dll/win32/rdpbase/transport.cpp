/*
 * PROJECT:     ReactOS Remote Desktop
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     TCP transport with the security filter stacked on top
 */

#include "precomp.h"

WINE_DEFAULT_DEBUG_CHANNEL(rdpbase);

#define RDP_MAX_HANDSHAKE_ROUNDS 40

/* RDSTLS PDUs (MS-RDPBCGR 2.2.17) */
#define RDP_RDSTLS_VERSION_1        0x0001
#define RDP_RDSTLS_VERSION_2        0x0002
#define RDP_RDSTLS_CAPABILITIES     0x0001
#define RDP_RDSTLS_AUTH_REQUEST     0x0002
#define RDP_RDSTLS_AUTH_RESPONSE    0x0004
#define RDP_RDSTLS_DATA_CAPABILITIES 0x0001
#define RDP_RDSTLS_DATA_PASSWORD    0x0001
#define RDP_RDSTLS_DATA_RESULT_CODE 0x0001
#define RDP_RDSTLS_SUPPORTED        0x0003

_Ret_maybenull_
PVOID
RdpBaseAlloc(
    _In_ SIZE_T Size)
{
    return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Size);
}

VOID
RdpBaseFree(
    _In_opt_ PVOID Buffer)
{
    if (Buffer)
        HeapFree(GetProcessHeap(), 0, Buffer);
}

void *
__cdecl
operator new(
    _In_ size_t Size)
{
    return RdpBaseAlloc(Size);
}

void
__cdecl
operator delete(
    _In_opt_ void *Buffer)
{
    RdpBaseFree(Buffer);
}

void
__cdecl
operator delete(
    _In_opt_ void *Buffer,
    _In_ size_t Size)
{
    UNREFERENCED_PARAMETER(Size);
    RdpBaseFree(Buffer);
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

/** @brief Growable byte queue. */
struct RDP_BYTE_QUEUE
{
    PBYTE Data;
    ULONG Size;
    ULONG Capacity;
};

static
BOOL
RdpQueueReserve(
    _Inout_ RDP_BYTE_QUEUE *Queue,
    _In_ ULONG Extra)
{
    ULONG Needed = Queue->Size + Extra;
    PBYTE NewData;

    if (Needed <= Queue->Capacity)
        return TRUE;

    ULONG NewCapacity = max(Needed, max(Queue->Capacity * 2, 0x4000UL));
    NewData = (PBYTE)RdpBaseAlloc(NewCapacity);
    if (!NewData)
        return FALSE;
    if (Queue->Size)
        CopyMemory(NewData, Queue->Data, Queue->Size);
    RdpBaseFree(Queue->Data);
    Queue->Data = NewData;
    Queue->Capacity = NewCapacity;
    return TRUE;
}

static
VOID
RdpQueueConsume(
    _Inout_ RDP_BYTE_QUEUE *Queue,
    _In_ ULONG Count)
{
    if (Count >= Queue->Size)
    {
        Queue->Size = 0;
        return;
    }
    MoveMemory(Queue->Data, Queue->Data + Count, Queue->Size - Count);
    Queue->Size -= Count;
}

class CRdpSocketTransport : public IRdpTransport
{
public:
    CRdpSocketTransport(
        _In_ SOCKET Socket)
        : m_Refs(1),
          m_Socket(Socket),
          m_Closed(FALSE),
          m_Filter(NULL),
          m_Secure(FALSE),
          m_SendBuffer(NULL)
    {
        ZeroMemory(&m_Raw, sizeof(m_Raw));
        ZeroMemory(&m_Plain, sizeof(m_Plain));
        InitializeCriticalSection(&m_WriteLock);
    }

    ~CRdpSocketTransport()
    {
        Close();
        if (m_Socket != INVALID_SOCKET)
            closesocket(m_Socket);
        delete m_Filter;
        if (m_Raw.Data)
            SecureZeroMemory(m_Raw.Data, m_Raw.Capacity);
        if (m_Plain.Data)
            SecureZeroMemory(m_Plain.Data, m_Plain.Capacity);
        RdpBaseFree(m_Raw.Data);
        RdpBaseFree(m_Plain.Data);
        RdpBaseFree(m_SendBuffer);
        DeleteCriticalSection(&m_WriteLock);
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

    HRESULT STDMETHODCALLTYPE ReadExact(_Out_writes_bytes_(Size) PVOID Buffer, _In_ ULONG Size) override;
    HRESULT STDMETHODCALLTYPE Write(_In_reads_bytes_(Size) const VOID *Buffer, _In_ ULONG Size) override;
    HRESULT STDMETHODCALLTYPE PrepareSecurity(_In_ const RDP_SECFILTER_SETTINGS *Settings) override;
    HRESULT STDMETHODCALLTYPE ActivateSecurity() override;
    HRESULT STDMETHODCALLTYPE SendAuthorizationResult(_In_ ULONG Result) override;

    ULONG STDMETHODCALLTYPE GetSecurityProtocol() override
    {
        return m_Secure ? m_Filter->Protocol() : RDP_PROTOCOL_RDP;
    }

    HRESULT STDMETHODCALLTYPE GetUserToken(_Out_ PHANDLE Token) override
    {
        *Token = NULL;
        return m_Secure ? m_Filter->GetToken(SECPKG_ATTR_C_FULL_ACCESS_TOKEN, Token) : E_UNEXPECTED;
    }

    HRESULT STDMETHODCALLTYPE GetIdentificationToken(_Out_ PHANDLE Token) override
    {
        *Token = NULL;
        return m_Secure ? m_Filter->GetToken(SECPKG_ATTR_C_FULL_IDENT_TOKEN, Token) : E_UNEXPECTED;
    }

    HRESULT STDMETHODCALLTYPE GetUserCredentials(_Outptr_result_bytebuffer_(*Size) PBYTE *Creds, _Out_ PULONG Size) override
    {
        *Creds = NULL;
        *Size = 0;
        return m_Secure ? m_Filter->GetCredentials(Creds, Size) : E_UNEXPECTED;
    }

    HRESULT STDMETHODCALLTYPE GetPeerAddress(_Out_ SOCKADDR_STORAGE *Address) override
    {
        int Length = sizeof(*Address);

        ZeroMemory(Address, sizeof(*Address));
        if (getpeername(m_Socket, (struct sockaddr *)Address, &Length) == SOCKET_ERROR)
            return HRESULT_FROM_WIN32(WSAGetLastError());
        return S_OK;
    }

    /* Only shuts the socket down so a blocked reader on another thread wakes up */
    VOID STDMETHODCALLTYPE Close() override
    {
        if (m_Socket != INVALID_SOCKET && !InterlockedExchange(&m_Closed, TRUE))
            shutdown(m_Socket, SD_BOTH);
    }

private:
    HRESULT RecvSome(_Inout_ RDP_BYTE_QUEUE *Queue);
    HRESULT SendRaw(_In_reads_bytes_(Size) const VOID *Buffer, _In_ ULONG Size);
    HRESULT FillPlain();
    HRESULT RunRdstls();
    HRESULT SkipRdstlsField();

    LONG m_Refs;
    SOCKET m_Socket;
    LONG m_Closed;
    CRdpSecFilter *m_Filter;
    BOOL m_Secure;
    RDP_BYTE_QUEUE m_Raw;
    RDP_BYTE_QUEUE m_Plain;
    PBYTE m_SendBuffer;
    CRITICAL_SECTION m_WriteLock;
};

HRESULT
CRdpSocketTransport::RecvSome(
    _Inout_ RDP_BYTE_QUEUE *Queue)
{
    int Received;

    if (!RdpQueueReserve(Queue, 0x4000))
        return E_OUTOFMEMORY;

    Received = recv(m_Socket, (char *)Queue->Data + Queue->Size, Queue->Capacity - Queue->Size, 0);
    if (Received == 0)
        return HRESULT_FROM_WIN32(ERROR_GRACEFUL_DISCONNECT);
    if (Received == SOCKET_ERROR)
        return HRESULT_FROM_WIN32(WSAGetLastError());

    Queue->Size += Received;
    return S_OK;
}

HRESULT
CRdpSocketTransport::SendRaw(
    _In_reads_bytes_(Size) const VOID *Buffer,
    _In_ ULONG Size)
{
    const char *Cursor = (const char *)Buffer;
    int Sent;

    while (Size)
    {
        Sent = send(m_Socket, Cursor, (int)Size, 0);
        if (Sent == SOCKET_ERROR)
            return HRESULT_FROM_WIN32(WSAGetLastError());
        Cursor += Sent;
        Size -= Sent;
    }
    return S_OK;
}

HRESULT
CRdpSocketTransport::FillPlain()
{
    PBYTE Plain;
    ULONG PlainSize;
    ULONG Consumed;
    HRESULT hr;

    for (;;)
    {
        if (m_Raw.Size)
        {
            hr = m_Filter->Decrypt(m_Raw.Data, m_Raw.Size, &Plain, &PlainSize, &Consumed);
            if (FAILED(hr))
                return hr;
            if (hr == S_OK)
            {
                if (PlainSize)
                {
                    if (!RdpQueueReserve(&m_Plain, PlainSize))
                        return E_OUTOFMEMORY;
                    CopyMemory(m_Plain.Data + m_Plain.Size, Plain, PlainSize);
                    m_Plain.Size += PlainSize;
                }
                RdpQueueConsume(&m_Raw, Consumed);
                if (m_Plain.Size)
                    return S_OK;
                continue;
            }
        }

        hr = RecvSome(&m_Raw);
        if (FAILED(hr))
            return hr;
    }
}

HRESULT
CRdpSocketTransport::ReadExact(
    _Out_writes_bytes_(Size) PVOID Buffer,
    _In_ ULONG Size)
{
    PBYTE Out = (PBYTE)Buffer;
    HRESULT hr;
    int Received;

    while (Size)
    {
        if (!m_Secure)
        {
            /* Raw reads take only what is asked so the TLS hello stays in the socket */
            Received = recv(m_Socket, (char *)Out, (int)Size, 0);
            if (Received == 0)
                return HRESULT_FROM_WIN32(ERROR_GRACEFUL_DISCONNECT);
            if (Received == SOCKET_ERROR)
                return HRESULT_FROM_WIN32(WSAGetLastError());
            Out += Received;
            Size -= Received;
            continue;
        }

        if (m_Plain.Size == 0)
        {
            hr = FillPlain();
            if (FAILED(hr))
                return hr;
        }

        ULONG Chunk = min(Size, m_Plain.Size);
        CopyMemory(Out, m_Plain.Data, Chunk);
        RdpQueueConsume(&m_Plain, Chunk);
        Out += Chunk;
        Size -= Chunk;
    }

    return S_OK;
}

HRESULT
CRdpSocketTransport::Write(
    _In_reads_bytes_(Size) const VOID *Buffer,
    _In_ ULONG Size)
{
    const BYTE *Cursor = (const BYTE *)Buffer;
    ULONG RecordSize;
    HRESULT hr = S_OK;

    EnterCriticalSection(&m_WriteLock);

    if (!m_Secure)
    {
        hr = SendRaw(Buffer, Size);
        LeaveCriticalSection(&m_WriteLock);
        return hr;
    }

    while (Size && SUCCEEDED(hr))
    {
        ULONG Chunk = min(Size, m_Filter->MaxMessage());

        CopyMemory(m_SendBuffer + m_Filter->HeaderSize(), Cursor, Chunk);
        hr = m_Filter->Encrypt(m_SendBuffer, Chunk, &RecordSize);
        if (SUCCEEDED(hr))
            hr = SendRaw(m_SendBuffer, RecordSize);
        Cursor += Chunk;
        Size -= Chunk;
    }

    LeaveCriticalSection(&m_WriteLock);
    return hr;
}

HRESULT
CRdpSocketTransport::PrepareSecurity(
    _In_ const RDP_SECFILTER_SETTINGS *Settings)
{
    HRESULT hr;

    if (m_Filter)
        return E_UNEXPECTED;

    m_Filter = new CRdpSecFilter();
    if (!m_Filter)
        return E_OUTOFMEMORY;

    hr = m_Filter->Initialize(Settings);
    if (FAILED(hr))
    {
        delete m_Filter;
        m_Filter = NULL;
    }
    return hr;
}

HRESULT
CRdpSocketTransport::ActivateSecurity()
{
    RDP_BYTE_QUEUE Input;
    PBYTE Output;
    ULONG OutputSize;
    ULONG Consumed;
    BOOL Complete = FALSE;
    BOOL NeedData = TRUE;
    ULONG Rounds = 0;
    HRESULT hr;

    if (!m_Filter || m_Secure)
        return E_UNEXPECTED;

    ZeroMemory(&Input, sizeof(Input));
    while (!Complete)
    {
        /* A handshake that never settles is cut off after 40 rounds */
        if (++Rounds > RDP_MAX_HANDSHAKE_ROUNDS)
        {
            hr = E_FAIL;
            break;
        }

        if (NeedData)
        {
            hr = RecvSome(&Input);
            if (FAILED(hr))
                break;
        }

        hr = m_Filter->Accept(Input.Data, Input.Size, &Consumed, &Output, &OutputSize, &Complete);
        if (Output)
        {
            HRESULT SendHr = SendRaw(Output, OutputSize);
            m_Filter->FreeOutput(Output);
            if (FAILED(SendHr) && SUCCEEDED(hr))
                hr = SendHr;
        }
        else if (FAILED(hr))
        {
            /* Delay logon failures like 26100 does before the alert goes out */
            if (hr == SEC_E_INTERNAL_ERROR || hr == SEC_E_LOGON_DENIED)
                Sleep(1000);
            if (SUCCEEDED(m_Filter->BuildAlert(hr, &Output, &OutputSize)))
            {
                SendRaw(Output, OutputSize);
                m_Filter->FreeOutput(Output);
            }
        }

        if (FAILED(hr))
        {
            WARN("Security handshake failed 0x%lx\n", hr);
            break;
        }

        RdpQueueConsume(&Input, Consumed);
        NeedData = (Consumed == 0 || Input.Size == 0);
    }

    if (SUCCEEDED(hr))
    {
        /* Early application data stays queued for the first read */
        if (Input.Size)
        {
            if (!RdpQueueReserve(&m_Raw, Input.Size))
                hr = E_OUTOFMEMORY;
            else
            {
                CopyMemory(m_Raw.Data + m_Raw.Size, Input.Data, Input.Size);
                m_Raw.Size += Input.Size;
            }
        }

        m_SendBuffer = (PBYTE)RdpBaseAlloc(m_Filter->HeaderSize() + m_Filter->MaxMessage() + m_Filter->TrailerSize());
        if (!m_SendBuffer)
            hr = E_OUTOFMEMORY;
        if (SUCCEEDED(hr))
            m_Secure = TRUE;
        if (SUCCEEDED(hr) && m_Filter->Protocol() == RDP_PROTOCOL_RDSTLS)
            hr = RunRdstls();
    }

    if (Input.Data)
        SecureZeroMemory(Input.Data, Input.Capacity);
    RdpBaseFree(Input.Data);
    return hr;
}

/* Reads one length prefixed RDSTLS field and wipes it */
HRESULT
CRdpSocketTransport::SkipRdstlsField()
{
    BYTE Length[2];
    PBYTE Field;
    ULONG Size;
    HRESULT hr;

    hr = ReadExact(Length, sizeof(Length));
    if (FAILED(hr))
        return hr;
    Size = Length[0] | (Length[1] << 8);
    if (!Size)
        return S_OK;

    Field = (PBYTE)RdpBaseAlloc(Size);
    if (!Field)
        return E_OUTOFMEMORY;
    hr = ReadExact(Field, Size);
    SecureZeroMemory(Field, Size);
    RdpBaseFree(Field);
    return hr;
}

/*
 * RDSTLS after the TLS handshake. Redirected credentials are sealed with a key
 * from the connection broker; without a broker every request is refused.
 */
HRESULT
CRdpSocketTransport::RunRdstls()
{
    static const BYTE Capabilities[] =
    {
        RDP_RDSTLS_VERSION_1, 0, RDP_RDSTLS_CAPABILITIES, 0,
        RDP_RDSTLS_DATA_CAPABILITIES, 0, RDP_RDSTLS_SUPPORTED, 0
    };
    BYTE Header[6];
    BYTE Response[10];
    USHORT Version;
    USHORT PduType;
    USHORT DataType;
    HRESULT Result;
    HRESULT hr;

    hr = Write(Capabilities, sizeof(Capabilities));
    if (FAILED(hr))
        return hr;

    hr = ReadExact(Header, sizeof(Header));
    if (FAILED(hr))
        return hr;
    Version = Header[0] | (Header[1] << 8);
    PduType = Header[2] | (Header[3] << 8);
    DataType = Header[4] | (Header[5] << 8);

    if ((Version != RDP_RDSTLS_VERSION_1 && Version != RDP_RDSTLS_VERSION_2) ||
        PduType != RDP_RDSTLS_AUTH_REQUEST)
    {
        Result = HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
    }
    else
    {
        /* Redirection GUID, user, domain and password */
        if (DataType == RDP_RDSTLS_DATA_PASSWORD)
        {
            for (ULONG i = 0; i < 4 && SUCCEEDED(hr); i++)
                hr = SkipRdstlsField();
            if (FAILED(hr))
                return hr;
        }
        Result = SEC_E_INVALID_TOKEN;
    }

    WARN("RDSTLS request type %u refused: 0x%lx\n", DataType, Result);
    Response[0] = RDP_RDSTLS_VERSION_1;
    Response[1] = 0;
    Response[2] = RDP_RDSTLS_AUTH_RESPONSE;
    Response[3] = 0;
    Response[4] = RDP_RDSTLS_DATA_RESULT_CODE;
    Response[5] = 0;
    Response[6] = (BYTE)Result;
    Response[7] = (BYTE)(Result >> 8);
    Response[8] = (BYTE)(Result >> 16);
    Response[9] = (BYTE)(Result >> 24);
    Write(Response, sizeof(Response));
    return Result;
}

HRESULT
CRdpSocketTransport::SendAuthorizationResult(
    _In_ ULONG Result)
{
    BYTE Pdu[4];

    if (!m_Secure)
        return E_UNEXPECTED;

    Pdu[0] = (BYTE)Result;
    Pdu[1] = (BYTE)(Result >> 8);
    Pdu[2] = (BYTE)(Result >> 16);
    Pdu[3] = (BYTE)(Result >> 24);
    return Write(Pdu, sizeof(Pdu));
}

EXTERN_C
HRESULT
WINAPI
RdpBaseCreateSocketTransport(
    _In_ SOCKET Socket,
    _Outptr_ IRdpTransport **Transport)
{
    CRdpSocketTransport *Object;

    *Transport = NULL;
    Object = new CRdpSocketTransport(Socket);
    if (!Object)
        return E_OUTOFMEMORY;

    *Transport = Object;
    return S_OK;
}
