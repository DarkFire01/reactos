/*
 * PROJECT:     ReactOS Remote Desktop
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Static virtual channels, drdynvc manager and channel pipes
 */

#include "rdpwdp.h"
#include <stdio.h>

#undef UNIMPLEMENTED
#undef ERR_
#undef WARN_
#undef TRACE_
#define NDEBUG
#include <debug.h>

WINE_DEFAULT_DEBUG_CHANNEL(rdpwd);

#define RDP_PIPE_BUFFER     0x10000
#define RDP_CHANNEL_MAX_MSG 0x01000000

static LONG RdpPipeCounter;

/* Pipe */

CRdpPipe::CRdpPipe(
    _In_ IRdpPipeOwner *Owner,
    _In_ ULONG Cookie)
    : m_Owner(Owner),
      m_Cookie(Cookie),
      m_Server(INVALID_HANDLE_VALUE),
      m_Thread(NULL),
      m_Stop(NULL),
      m_WriteEvent(NULL),
      m_Broken(FALSE)
{
    InitializeCriticalSection(&m_WriteLock);
}

CRdpPipe::~CRdpPipe()
{
    Close();
    if (m_Stop)
        CloseHandle(m_Stop);
    if (m_WriteEvent)
        CloseHandle(m_WriteEvent);
    DeleteCriticalSection(&m_WriteLock);
}

HRESULT
CRdpPipe::Create(
    _Out_ PHANDLE ClientEnd)
{
    WCHAR Name[64];
    HANDLE Client;

    *ClientEnd = NULL;

    _snwprintf(Name, _countof(Name), L"\\\\.\\pipe\\RdpVc.%lu.%lu",
               GetCurrentProcessId(), (ULONG)InterlockedIncrement(&RdpPipeCounter));
    Name[_countof(Name) - 1] = UNICODE_NULL;

    m_Stop = CreateEventW(NULL, TRUE, FALSE, NULL);
    m_WriteEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!m_Stop || !m_WriteEvent)
        return HRESULT_FROM_WIN32(GetLastError());

    m_Server = CreateNamedPipeW(Name,
                                PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
                                PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
                                1,
                                RDP_PIPE_BUFFER,
                                RDP_PIPE_BUFFER,
                                0,
                                NULL);
    if (m_Server == INVALID_HANDLE_VALUE)
        return HRESULT_FROM_WIN32(GetLastError());

    Client = CreateFileW(Name,
                         GENERIC_READ | GENERIC_WRITE,
                         0,
                         NULL,
                         OPEN_EXISTING,
                         FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION,
                         NULL);
    if (Client == INVALID_HANDLE_VALUE)
        return HRESULT_FROM_WIN32(GetLastError());

    m_Thread = CreateThread(NULL, 0, ThreadProc, this, 0, NULL);
    if (!m_Thread)
    {
        CloseHandle(Client);
        return HRESULT_FROM_WIN32(GetLastError());
    }

    *ClientEnd = Client;
    return S_OK;
}

DWORD
WINAPI
CRdpPipe::ThreadProc(
    _In_ LPVOID Context)
{
    static_cast<CRdpPipe *>(Context)->ReadLoop();
    return 0;
}

VOID
CRdpPipe::ReadLoop()
{
    OVERLAPPED Overlapped;
    HANDLE Waits[2];
    PBYTE Buffer;
    ULONG Capacity = RDP_PIPE_BUFFER;
    ULONG Filled = 0;

    Buffer = (PBYTE)RdpWdAlloc(Capacity);
    ZeroMemory(&Overlapped, sizeof(Overlapped));
    Overlapped.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!Buffer || !Overlapped.hEvent)
        goto Done;

    Waits[0] = m_Stop;
    Waits[1] = Overlapped.hEvent;

    for (;;)
    {
        DWORD Read = 0;
        BOOL Ok;

        ResetEvent(Overlapped.hEvent);
        Ok = ReadFile(m_Server, Buffer + Filled, Capacity - Filled, NULL, &Overlapped);
        if (!Ok && GetLastError() != ERROR_IO_PENDING && GetLastError() != ERROR_MORE_DATA)
            break;

        if (WaitForMultipleObjects(2, Waits, FALSE, INFINITE) != WAIT_OBJECT_0 + 1)
        {
            CancelIo(m_Server);
            GetOverlappedResult(m_Server, &Overlapped, &Read, TRUE);
            goto Done;
        }

        Ok = GetOverlappedResult(m_Server, &Overlapped, &Read, FALSE);
        Filled += Read;

        /* A message larger than the buffer arrives in pieces */
        if (!Ok && GetLastError() == ERROR_MORE_DATA)
        {
            PBYTE Larger;

            if (Capacity >= RDP_CHANNEL_MAX_MSG)
                break;
            Larger = (PBYTE)RdpWdAlloc(Capacity * 2);
            if (!Larger)
                break;
            CopyMemory(Larger, Buffer, Filled);
            RdpWdFree(Buffer);
            Buffer = Larger;
            Capacity *= 2;
            continue;
        }
        if (!Ok)
            break;

        if (Filled)
            m_Owner->OnPipeMessage(this, Buffer, Filled);
        Filled = 0;
    }

    /* The session closed its end */
    m_Broken = TRUE;
    if (WaitForSingleObject(m_Stop, 0) != WAIT_OBJECT_0)
        m_Owner->OnPipeClosed(this);

Done:
    if (Overlapped.hEvent)
        CloseHandle(Overlapped.hEvent);
    RdpWdFree(Buffer);
}

HRESULT
CRdpPipe::Write(
    _In_reads_bytes_(Size) const VOID *Data,
    _In_ ULONG Size)
{
    return Write2(Data, Size, NULL, 0);
}

HRESULT
CRdpPipe::Write2(
    _In_reads_bytes_(Size1) const VOID *Data1,
    _In_ ULONG Size1,
    _In_reads_bytes_(Size2) const VOID *Data2,
    _In_ ULONG Size2)
{
    OVERLAPPED Overlapped;
    HANDLE Waits[2];
    PBYTE Message;
    DWORD Written = 0;
    HRESULT hr = S_OK;

    if (m_Server == INVALID_HANDLE_VALUE)
        return E_HANDLE;

    /* One message per write keeps message boundaries for the reader */
    Message = (PBYTE)RdpWdAlloc(Size1 + Size2);
    if (!Message)
        return E_OUTOFMEMORY;
    CopyMemory(Message, Data1, Size1);
    if (Size2)
        CopyMemory(Message + Size1, Data2, Size2);

    EnterCriticalSection(&m_WriteLock);
    ZeroMemory(&Overlapped, sizeof(Overlapped));
    Overlapped.hEvent = m_WriteEvent;
    ResetEvent(m_WriteEvent);

    if (!WriteFile(m_Server, Message, Size1 + Size2, NULL, &Overlapped) && GetLastError() != ERROR_IO_PENDING)
    {
        hr = HRESULT_FROM_WIN32(GetLastError());
    }
    else
    {
        Waits[0] = m_Stop;
        Waits[1] = m_WriteEvent;
        if (WaitForMultipleObjects(2, Waits, FALSE, INFINITE) != WAIT_OBJECT_0 + 1)
        {
            CancelIo(m_Server);
            GetOverlappedResult(m_Server, &Overlapped, &Written, TRUE);
            hr = HRESULT_FROM_WIN32(ERROR_OPERATION_ABORTED);
        }
        else if (!GetOverlappedResult(m_Server, &Overlapped, &Written, FALSE))
        {
            hr = HRESULT_FROM_WIN32(GetLastError());
        }
    }

    LeaveCriticalSection(&m_WriteLock);
    RdpWdFree(Message);
    return hr;
}

VOID
CRdpPipe::Close()
{
    if (m_Stop)
        SetEvent(m_Stop);

    if (m_Thread)
    {
        if (GetCurrentThreadId() != GetThreadId(m_Thread))
            WaitForSingleObject(m_Thread, INFINITE);
        CloseHandle(m_Thread);
        m_Thread = NULL;
    }

    EnterCriticalSection(&m_WriteLock);
    if (m_Server != INVALID_HANDLE_VALUE)
    {
        CloseHandle(m_Server);
        m_Server = INVALID_HANDLE_VALUE;
    }
    LeaveCriticalSection(&m_WriteLock);
}

/* Channel buffers */

static
BOOL
RdpChannelAppend(
    _Inout_ RDP_CHANNEL_BUFFER *Buffer,
    _In_ ULONG Total,
    _In_ BOOL First,
    _In_reads_bytes_(Size) const BYTE *Data,
    _In_ ULONG Size)
{
    if (First)
    {
        RdpWdFree(Buffer->Data);
        Buffer->Data = NULL;
        Buffer->Size = 0;
        Buffer->Total = Total;
        if (Total > RDP_CHANNEL_MAX_MSG)
            return FALSE;
        Buffer->Data = (PBYTE)RdpWdAlloc(max(Total, 1UL));
        if (!Buffer->Data)
            return FALSE;
    }

    if (!Buffer->Data || Size > Buffer->Total - Buffer->Size)
        return FALSE;
    CopyMemory(Buffer->Data + Buffer->Size, Data, Size);
    Buffer->Size += Size;
    return TRUE;
}

static
VOID
RdpChannelReset(
    _Inout_ RDP_CHANNEL_BUFFER *Buffer)
{
    RdpWdFree(Buffer->Data);
    ZeroMemory(Buffer, sizeof(*Buffer));
}

/* Manager */

CRdpChannelManager::CRdpChannelManager()
    : m_Sender(NULL),
      m_StaticCount(0),
      m_DrDynVc(NULL),
      m_DvcReady(FALSE),
      m_CapsSent(FALSE),
      m_DvcVersion(0),
      m_NextDvcId(1),
      m_NextCookie(1),
      m_Mppc(NULL)
{
    ZeroMemory(&m_Graphics, sizeof(m_Graphics));
    ZeroMemory(m_Static, sizeof(m_Static));
    ZeroMemory(m_Dynamic, sizeof(m_Dynamic));
    InitializeCriticalSection(&m_Lock);
}

CRdpChannelManager::~CRdpChannelManager()
{
    Shutdown();
    RdpWdFree(m_Mppc);
    DeleteCriticalSection(&m_Lock);
}

VOID
CRdpChannelManager::Initialize(
    _In_ IRdpChannelSender *Sender,
    _In_ const RDP_CLIENT_GCC *Gcc,
    _In_ const RDP_SERVER_GCC *Server)
{
    m_Sender = Sender;
    if (Gcc->EarlyCapabilityFlags & RDP_CS_EARLY_GRAPHICS)
    {
        m_Graphics.Channel.Id = m_NextDvcId++;
        strcpy(m_Graphics.Channel.Name, "Microsoft::Windows::RDS::Graphics");
    }
    m_StaticCount = min(Gcc->ChannelCount, Server->ChannelCount);

    for (ULONG i = 0; i < m_StaticCount; i++)
    {
        CopyMemory(m_Static[i].Name, Gcc->Channels[i].Name, sizeof(m_Static[i].Name));
        m_Static[i].Name[8] = '\0';
        m_Static[i].Options = Gcc->Channels[i].Options;
        m_Static[i].Id = Server->ChannelIds[i];
        if (!_stricmp(m_Static[i].Name, "drdynvc"))
            m_DrDynVc = &m_Static[i];
    }
}

/* The client may compress static channel data from now on */
VOID
CRdpChannelManager::EnableCompression()
{
    EnterCriticalSection(&m_Lock);
    if (!m_Mppc)
        m_Mppc = (PRDP_MPPC_CONTEXT)RdpWdAlloc(sizeof(*m_Mppc));
    LeaveCriticalSection(&m_Lock);
}

BOOL
CRdpChannelManager::IsStaticChannel(
    _In_ USHORT ChannelId)
{
    for (ULONG i = 0; i < m_StaticCount; i++)
    {
        if (m_Static[i].Id == ChannelId)
            return TRUE;
    }
    return FALSE;
}

HRESULT
CRdpChannelManager::SendStatic(
    _In_ STATIC_CHANNEL *Channel,
    _In_reads_bytes_(Size) const BYTE *Data,
    _In_ ULONG Size)
{
    BYTE Chunk[8 + RDP_CHANNEL_CHUNK_LENGTH];
    ULONG Offset = 0;
    HRESULT hr = S_OK;

    if (!m_Sender || !Channel)
        return E_UNEXPECTED;

    do
    {
        ULONG Piece = min(Size - Offset, (ULONG)RDP_CHANNEL_CHUNK_LENGTH);
        RDP_CHANNEL_PDU_HEADER Header;

        Header.Length = Size;
        Header.Flags = 0;
        if (Offset == 0)
            Header.Flags |= RDP_CHANNEL_FLAG_FIRST;
        if (Offset + Piece == Size)
            Header.Flags |= RDP_CHANNEL_FLAG_LAST;
        if (Channel->Options & RDP_CHANNEL_OPTION_SHOW_PROTOCOL)
            Header.Flags |= RDP_CHANNEL_FLAG_SHOW_PROTOCOL;

        CopyMemory(Chunk, &Header, sizeof(Header));
        CopyMemory(Chunk + sizeof(Header), Data + Offset, Piece);
        hr = m_Sender->SendChannelPdu(Channel->Id, Chunk, sizeof(Header) + Piece);
        Offset += Piece;
    } while (SUCCEEDED(hr) && Offset < Size);

    return hr;
}

BOOL
CRdpChannelManager::OnChannelPdu(
    _In_ USHORT ChannelId,
    _In_reads_bytes_(Size) const BYTE *Data,
    _In_ ULONG Size)
{
    RDP_CHANNEL_PDU_HEADER Header;
    STATIC_CHANNEL *Channel = NULL;
    const BYTE *Chunk;
    ULONG ChunkSize;
    BOOL Result = TRUE;

    if (Size < sizeof(Header))
        return TRUE;
    CopyMemory(&Header, Data, sizeof(Header));
    Chunk = Data + sizeof(Header);
    ChunkSize = Size - sizeof(Header);

    EnterCriticalSection(&m_Lock);

    for (ULONG i = 0; i < m_StaticCount; i++)
    {
        if (m_Static[i].Id == ChannelId)
            Channel = &m_Static[i];
    }
    if (!Channel)
        goto Done;

    /* Only MPPC 8K, only on channels set up for it, only after the client asked */
    if (Header.Flags & (RDP_CHANNEL_FLAG_COMPRESSED | RDP_CHANNEL_FLAG_FLUSHED | RDP_CHANNEL_FLAG_AT_FRONT))
    {
        if ((Header.Flags & RDP_CHANNEL_COMPRESSION_TYPE) ||
            !m_Mppc ||
            !(Channel->Options & RDP_CHANNEL_OPTION_COMPRESS_RDP) ||
            !RdpMppcDecompress(m_Mppc, Chunk, ChunkSize, (Header.Flags >> 16) & 0xF0, &Chunk, &ChunkSize))
        {
            ERR("Bad compressed chunk on channel %s, flags 0x%lx\n", Channel->Name, Header.Flags);
            Result = FALSE;
            goto Done;
        }
    }

    if (!RdpChannelAppend(&Channel->In,
                          Header.Length,
                          (Header.Flags & RDP_CHANNEL_FLAG_FIRST) != 0,
                          Chunk,
                          ChunkSize))
    {
        WARN("Dropping bad chunk on channel %s\n", Channel->Name);
        RdpChannelReset(&Channel->In);
    }
    else if ((Header.Flags & RDP_CHANNEL_FLAG_LAST) && Channel->In.Size == Channel->In.Total)
    {
        RDP_CHANNEL_BUFFER Message = Channel->In;

        ZeroMemory(&Channel->In, sizeof(Channel->In));
        OnStaticMessage(Channel, Message.Data, Message.Size);
        RdpChannelReset(&Message);
    }

Done:
    LeaveCriticalSection(&m_Lock);
    return Result;
}

VOID
CRdpChannelManager::OnStaticMessage(
    _In_ STATIC_CHANNEL *Channel,
    _In_reads_bytes_(Size) const BYTE *Data,
    _In_ ULONG Size)
{
    if (Channel == m_DrDynVc)
    {
        OnDvcPdu(Data, Size);
        return;
    }

    if (Channel->Pipe)
        Channel->Pipe->Write(Data, Size);
}

static
ULONG
RdpDvcReadValue(
    _Inout_ PRDP_READER Reader,
    _In_ BYTE SizeCode)
{
    switch (SizeCode)
    {
        case 0:
            return RdpRead8(Reader);
        case 1:
            return RdpRead16(Reader);
        default:
            return RdpRead32(Reader);
    }
}

VOID
CRdpChannelManager::OnDvcData(
    _In_ DYNAMIC_CHANNEL *Channel,
    _In_ BOOL First,
    _In_ ULONG Total,
    _In_reads_bytes_(Size) const BYTE *Data,
    _In_ ULONG Size)
{
    RDP_CHANNEL_PDU_HEADER PduHeader;
    RDP_CHANNEL_BUFFER Message;

    /* A plain data PDU outside a fragment run is a whole message */
    if (!First && !Channel->In.Data)
    {
        Total = Size;
        First = TRUE;
    }

    if (!RdpChannelAppend(&Channel->In, Total, First, Data, Size))
    {
        RdpChannelReset(&Channel->In);
        return;
    }

    if (Channel->In.Size == Channel->In.Total)
    {
        Message = Channel->In;
        ZeroMemory(&Channel->In, sizeof(Channel->In));
        PduHeader.Length = Message.Size;
        PduHeader.Flags = RDP_CHANNEL_FLAG_FIRST | RDP_CHANNEL_FLAG_LAST;
        if (Channel == &m_Graphics.Channel)
            OnGraphicsData(Message.Data, Message.Size);
        else
            Channel->Pipe->Write2(&PduHeader, sizeof(PduHeader), Message.Data, Message.Size);
        RdpChannelReset(&Message);
    }
}

CRdpChannelManager::DYNAMIC_CHANNEL *
CRdpChannelManager::FindDynamic(
    _In_ ULONG ChannelId)
{
    if (ChannelId && m_Graphics.Channel.Id == ChannelId && m_Graphics.Channel.Requested)
        return &m_Graphics.Channel;

    for (ULONG i = 0; i < RDP_DVC_MAX_CHANNELS; i++)
    {
        if (m_Dynamic[i].Id == ChannelId && m_Dynamic[i].Pipe)
            return &m_Dynamic[i];
    }
    return NULL;
}

VOID
CRdpChannelManager::OnDvcPdu(
    _In_reads_bytes_(Size) const BYTE *Data,
    _In_ ULONG Size)
{
    RDP_READER Reader;
    BYTE Header;
    BYTE Command;
    BYTE IdSize;
    BYTE Sp;
    ULONG ChannelId;
    DYNAMIC_CHANNEL *Channel;

    RdpReaderInit(&Reader, Data, Size);
    Header = RdpRead8(&Reader);
    Command = Header >> 4;
    Sp = (Header >> 2) & 3;
    IdSize = Header & 3;

    if (Command == RDP_DVC_CMD_CAPS)
    {
        RdpSkip(&Reader, 1);
        m_DvcVersion = RdpRead16(&Reader);
        if (Reader.Error)
            return;

        TRACE("drdynvc client version %u\n", m_DvcVersion);
        m_DvcReady = TRUE;
        if (m_CapsSent && m_Graphics.Channel.Id && !m_Graphics.Channel.Requested)
        {
            DPRINT1("rdpserverbase: requesting graphics channel %lu\n", m_Graphics.Channel.Id);
            SendDvcCreate(&m_Graphics.Channel);
        }
        for (ULONG i = 0; i < RDP_DVC_MAX_CHANNELS; i++)
        {
            if (m_Dynamic[i].Pipe && !m_Dynamic[i].Requested)
                SendDvcCreate(&m_Dynamic[i]);
        }
        return;
    }

    ChannelId = RdpDvcReadValue(&Reader, IdSize);
    if (Reader.Error)
        return;
    Channel = FindDynamic(ChannelId);

    switch (Command)
    {
        case RDP_DVC_CMD_CREATE:
        {
            LONG Status = (LONG)RdpRead32(&Reader);

            if (!Channel || Reader.Error)
                break;
            if (Status < 0)
            {
                TRACE("Client refused channel %s: 0x%lx\n", Channel->Name, Status);
                DropDynamic(Channel);
                break;
            }
            Channel->Open = TRUE;
            break;
        }

        case RDP_DVC_CMD_DATA_FIRST:
        case RDP_DVC_CMD_DATA:
        case RDP_DVC_CMD_DATA_FIRST_COMPRESSED:
        case RDP_DVC_CMD_DATA_COMPRESSED:
        {
            BOOL First = (Command == RDP_DVC_CMD_DATA_FIRST || Command == RDP_DVC_CMD_DATA_FIRST_COMPRESSED);
            ULONG Total;
            const BYTE *Payload;
            ULONG PayloadSize;
            RDP_WRITER Plain;

            if (!Channel)
                break;

            Total = First ? RdpDvcReadValue(&Reader, Sp) : 0;
            PayloadSize = RdpReaderRemaining(&Reader);
            Payload = RdpReadPointer(&Reader, PayloadSize);
            if (Reader.Error)
                break;

            if (Command == RDP_DVC_CMD_DATA || Command == RDP_DVC_CMD_DATA_FIRST)
            {
                OnDvcData(Channel, First, Total, Payload, PayloadSize);
                break;
            }

            /* RDP 8.0 bulk compression keeps one history per channel */
            RdpWriterInit(&Plain);
            if (RdpRdp8Decompress(&Channel->Rdp8, Payload, PayloadSize, &Plain))
            {
                OnDvcData(Channel, First, Total, Plain.Data, Plain.Size);
            }
            else
            {
                WARN("Bad compressed data on channel %s\n", Channel->Name);
                RdpChannelReset(&Channel->In);
            }
            RdpWriterFree(&Plain);
            break;
        }

        case RDP_DVC_CMD_CLOSE:
            if (Channel)
                DropDynamic(Channel);
            break;

        default:
            WARN("Unhandled drdynvc command %u\n", Command);
            break;
    }
}

enum RDP_GRAPHICS_COMMAND
{
    GfxWireToSurface = 1,
    GfxSolidFill = 4,
    GfxSurfaceToSurface = 5,
    GfxCreateSurface = 9,
    GfxStartFrame = 11,
    GfxEndFrame = 12,
    GfxFrameAck = 13,
    GfxReset = 14,
    GfxMapToOutput = 15,
    GfxCacheOffer = 16,
    GfxCacheReply = 17,
    GfxCapsAdvertise = 18,
    GfxCapsConfirm = 19
};

static
VOID
RdpBeginGraphics(
    _Out_ RDP_WRITER *Writer,
    _In_ USHORT Command)
{
    RdpWriterInit(Writer);
    /* One uncompressed RDP 8 segment. */
    RdpWrite8(Writer, 0xE0);
    RdpWrite8(Writer, 4);
    RdpWrite16(Writer, Command);
    RdpWrite16(Writer, 0);
    RdpWrite32(Writer, 0);
}

HRESULT
CRdpChannelManager::SendGraphics(
    _Inout_ RDP_WRITER *Writer)
{
    ULONG Offset = 0;
    HRESULT hr = S_OK;

    RdpPatch32(Writer, 6, Writer->Size - 2);
    if (Writer->Error || Writer->Size > 65537)
        hr = E_FAIL;

    while (SUCCEEDED(hr) && Offset < Writer->Size)
    {
        RDP_WRITER Fragment;
        RdpWriterInit(&Fragment);
        Offset += RdpBuildDvcData(&Fragment, m_Graphics.Channel.Id, Writer->Data,
                                  Writer->Size, Offset, RDP_DVC_MAX_PDU);
        hr = Fragment.Error ? E_OUTOFMEMORY : SendStatic(m_DrDynVc, Fragment.Data, Fragment.Size);
        RdpWriterFree(&Fragment);
    }
    RdpWriterFree(Writer);
    return hr;
}

static
ULONG
RdpSelectGraphicsVersion(
    _Inout_ RDP_READER *Reader)
{
    static const ULONG Versions[] =
    {
        0x80004, 0x80105, 0xA0002, 0xA0100, 0xA0200,
        0xA0301, 0xA0400, 0xA0502, 0xA0600, 0xA0701
    };
    ULONG Count = RdpRead16(Reader);
    ULONG Best = 0;

    for (ULONG i = 0; i < Count; i++)
    {
        ULONG Version = RdpRead32(Reader);
        ULONG Length = RdpRead32(Reader);
        if (Reader->Error || Length > RdpReaderRemaining(Reader))
            return 0;

        RdpSkip(Reader, Length);
        if (Length != (Version == 0xA0100 ? 16 : 4))
            continue;

        for (ULONG Supported : Versions)
        {
            if (Version == Supported && Version > Best)
                Best = Version;
        }
    }
    return Reader->Error || RdpReaderRemaining(Reader) ? 0 : Best;
}

HRESULT
CRdpChannelManager::StartGraphics(
    _In_ ULONG Version)
{
    RDP_WRITER Writer;
    HRESULT hr;
    const RDP_WD_LAYOUT &Layout = m_Graphics.Layout;

    RdpBeginGraphics(&Writer, GfxCapsConfirm);
    RdpWrite32(&Writer, Version);
    if (Version == 0xA0100)
    {
        RdpWrite32(&Writer, 16);
        RdpWriteZero(&Writer, 16);
    }
    else
    {
        RdpWrite32(&Writer, 4);
        RdpWrite32(&Writer, Version >= 0xA0002 ? 0x20 : 0);
    }
    hr = SendGraphics(&Writer);
    if (FAILED(hr))
        return hr;

    RdpBeginGraphics(&Writer, GfxReset);
    RdpWrite32(&Writer, m_Graphics.Width);
    RdpWrite32(&Writer, m_Graphics.Height);
    RdpWrite32(&Writer, Layout.Count);
    for (ULONG i = 0; i < Layout.Count; i++)
    {
        const RDP_MONITOR_DEF &Monitor = Layout.Monitors[i];
        RdpWrite32(&Writer, Monitor.Left);
        RdpWrite32(&Writer, Monitor.Top);
        RdpWrite32(&Writer, Monitor.Right);
        RdpWrite32(&Writer, Monitor.Bottom);
        RdpWrite32(&Writer, Monitor.Flags);
    }
    RdpWriteZero(&Writer, 20 * (16 - Layout.Count));
    hr = SendGraphics(&Writer);
    if (FAILED(hr))
        return hr;

    RdpBeginGraphics(&Writer, GfxCreateSurface);
    RdpWrite16(&Writer, 1);
    RdpWrite16(&Writer, m_Graphics.Width);
    RdpWrite16(&Writer, m_Graphics.Height);
    RdpWrite8(&Writer, 0x20);
    hr = SendGraphics(&Writer);
    if (FAILED(hr))
        return hr;

    RdpBeginGraphics(&Writer, GfxMapToOutput);
    RdpWrite16(&Writer, 1);
    RdpWriteZero(&Writer, 10);
    return SendGraphics(&Writer);
}

VOID
CRdpChannelManager::OnGraphicsData(
    _In_reads_bytes_(Size) const BYTE *Data,
    _In_ ULONG Size)
{
    RDP_READER Reader;
    RdpReaderInit(&Reader, Data, Size);
    if (!m_Graphics.Channel.Open)
        return;

    while (RdpReaderRemaining(&Reader) >= 8)
    {
        USHORT Command = RdpRead16(&Reader);
        USHORT Flags = RdpRead16(&Reader);
        ULONG Length = RdpRead32(&Reader);
        RDP_READER Body;

        if (Flags || Length < 8 || Length - 8 > RdpReaderRemaining(&Reader))
            return;

        RdpReaderInit(&Body, RdpReadPointer(&Reader, Length - 8), Length - 8);
        if (Command == GfxCapsAdvertise && !m_Graphics.Version)
        {
            ULONG Version = RdpSelectGraphicsVersion(&Body);
            if (Version && SUCCEEDED(StartGraphics(Version)))
            {
                m_Graphics.Version = Version;
                DPRINT1("rdpserverbase: RDPGFX version 0x%lx, %ux%u\n", Version, m_Graphics.Width, m_Graphics.Height);
            }
        }
        else if (Command == GfxFrameAck && Length == 20)
        {
            ULONG Depth = RdpRead32(&Body);
            ULONG Frame = RdpRead32(&Body);
            if (Frame - m_Graphics.Ack <= m_Graphics.Frame - m_Graphics.Ack)
            {
                if (!m_Graphics.Ack)
                    DPRINT1("rdpserverbase: RDPGFX frame %lu acknowledged\n", Frame);
                m_Graphics.Ack = Frame;
                m_Graphics.SuspendAck = Depth == MAXDWORD;
            }
        }
        else if (Command == GfxCacheOffer && Length >= 10)
        {
            RDP_WRITER Writer;
            RdpBeginGraphics(&Writer, GfxCacheReply);
            RdpWrite16(&Writer, 0);
            SendGraphics(&Writer);
        }
    }
}

static
VOID
RdpWriteGraphicsRect(
    _Inout_ RDP_WRITER *Writer,
    _In_ ULONG Left,
    _In_ ULONG Top,
    _In_ ULONG Width,
    _In_ ULONG Height)
{
    RdpWrite16(Writer, (USHORT)Left);
    RdpWrite16(Writer, (USHORT)Top);
    RdpWrite16(Writer, (USHORT)(Left + Width));
    RdpWrite16(Writer, (USHORT)(Top + Height));
}

HRESULT
CRdpChannelManager::SendFrame(
    _In_ const RDP_WD_UPDATE *Update,
    _In_ LONG X,
    _In_ LONG Y)
{
    const RECT &Dirty = Update->Dirty;
    RDP_WRITER Writer;
    HRESULT hr;

    RdpBeginGraphics(&Writer, GfxStartFrame);
    RdpWrite32(&Writer, 0);
    RdpWrite32(&Writer, ++m_Graphics.Frame);
    hr = SendGraphics(&Writer);
    if (FAILED(hr))
        return hr;

    if (Update->Move)
    {
        RdpBeginGraphics(&Writer, GfxSurfaceToSurface);
        RdpWrite16(&Writer, 1);
        RdpWrite16(&Writer, 1);
        RdpWriteGraphicsRect(&Writer, X + Update->Source.x, Y + Update->Source.y,
                             Dirty.right - Dirty.left, Dirty.bottom - Dirty.top);
        RdpWrite16(&Writer, 1);
        RdpWrite16(&Writer, (USHORT)(X + Dirty.left));
        RdpWrite16(&Writer, (USHORT)(Y + Dirty.top));
        hr = SendGraphics(&Writer);
        if (FAILED(hr))
            return hr;
    }

    for (LONG Left = Dirty.left; !Update->Move && Left < Dirty.right; )
    {
        ULONG Width = min(Dirty.right - Left, 4096L);
        ULONG RowSize = Width * 4;
        ULONG Rows = 64000 / RowSize;

        for (LONG Top = Dirty.top; Top < Dirty.bottom; )
        {
            ULONG Height = min((ULONG)(Dirty.bottom - Top), Rows);
            const BYTE *Source = Update->Pixels + (SIZE_T)Top * Update->Stride + Left * 4;
            ULONG Color;
            BOOL Solid = TRUE;

            CopyMemory(&Color, Source, sizeof(Color));
            for (ULONG Row = 0; Row < Height && Solid; Row++)
            {
                const BYTE *Line = Source + Row * Update->Stride;
                for (ULONG Column = 0; Column < Width; Column++)
                {
                    if (memcmp(Line + Column * 4, &Color, sizeof(Color)))
                    {
                        Solid = FALSE;
                        break;
                    }
                }
            }

            if (Solid)
            {
                RdpBeginGraphics(&Writer, GfxSolidFill);
                RdpWrite16(&Writer, 1);
                RdpWrite32(&Writer, Color | 0xFF000000);
                RdpWrite16(&Writer, 1);
                RdpWriteGraphicsRect(&Writer, X + Left, Y + Top, Width, Height);
            }
            else
            {
                RdpBeginGraphics(&Writer, GfxWireToSurface);
                RdpWrite16(&Writer, 1);
                RdpWrite16(&Writer, 0);
                RdpWrite8(&Writer, 0x20);
                RdpWriteGraphicsRect(&Writer, X + Left, Y + Top, Width, Height);
                RdpWrite32(&Writer, Height * RowSize);
                for (ULONG Row = 0; Row < Height; Row++)
                    RdpWriteBytes(&Writer, Source + Row * Update->Stride, RowSize);
            }

            hr = SendGraphics(&Writer);
            if (FAILED(hr))
                return hr;
            Top += Height;
        }
        Left += Width;
    }

    RdpBeginGraphics(&Writer, GfxEndFrame);
    RdpWrite32(&Writer, m_Graphics.Frame);
    return SendGraphics(&Writer);
}

HRESULT
CRdpChannelManager::PresentDisplay(
    _In_ const RDP_WD_UPDATE *Update)
{
    HRESULT hr = S_FALSE;
    const RDP_WD_LAYOUT &Layout = m_Graphics.Layout;

    EnterCriticalSection(&m_Lock);
    if (m_Graphics.Version && m_Graphics.Channel.Open && Update->Monitor < Layout.Count &&
        (m_Graphics.SuspendAck || m_Graphics.Frame - m_Graphics.Ack < 2))
    {
        LONG Left = 0, Top = 0;
        for (ULONG i = 0; i < Layout.Count; i++)
        {
            Left = min(Left, Layout.Monitors[i].Left);
            Top = min(Top, Layout.Monitors[i].Top);
        }

        LONG X = Layout.Monitors[Update->Monitor].Left - Left;
        LONG Y = Layout.Monitors[Update->Monitor].Top - Top;
        if (Update->Width == m_Graphics.Width && Update->Height == m_Graphics.Height)
            X = Y = 0;

        if (Update->Pixels && Update->Width <= 32766 && Update->Height <= 32766 &&
            Update->Stride >= Update->Width * 4 &&
            Update->Dirty.left >= 0 && Update->Dirty.top >= 0 &&
            Update->Dirty.right > Update->Dirty.left && Update->Dirty.bottom > Update->Dirty.top &&
            (ULONG)Update->Dirty.right <= Update->Width && (ULONG)Update->Dirty.bottom <= Update->Height &&
            X + Update->Dirty.right <= m_Graphics.Width && Y + Update->Dirty.bottom <= m_Graphics.Height &&
            (!Update->Move || (Update->Source.x >= 0 && Update->Source.y >= 0 &&
             Update->Source.x <= m_Graphics.Width - X - (Update->Dirty.right - Update->Dirty.left) &&
             Update->Source.y <= m_Graphics.Height - Y - (Update->Dirty.bottom - Update->Dirty.top))))
        {
            hr = SendFrame(Update, X, Y);
        }
    }
    LeaveCriticalSection(&m_Lock);
    return hr;
}

VOID
CRdpChannelManager::SendDvcCreate(
    _In_ DYNAMIC_CHANNEL *Channel)
{
    RDP_WRITER Writer;

    RdpWriterInit(&Writer);
    RdpBuildDvcCreateRequest(&Writer, Channel->Id, Channel->Priority, Channel->Name);
    if (!Writer.Error)
        SendStatic(m_DrDynVc, Writer.Data, Writer.Size);
    RdpWriterFree(&Writer);
    Channel->Requested = TRUE;
}

VOID
CRdpChannelManager::SendDvcClose(
    _In_ ULONG ChannelId)
{
    RDP_WRITER Writer;

    RdpWriterInit(&Writer);
    RdpBuildDvcClose(&Writer, ChannelId);
    if (!Writer.Error)
        SendStatic(m_DrDynVc, Writer.Data, Writer.Size);
    RdpWriterFree(&Writer);
}

/* Called with the lock held; the pipe goes away outside of its own thread */
VOID
CRdpChannelManager::DropDynamic(
    _In_ DYNAMIC_CHANNEL *Channel)
{
    CRdpPipe *Pipe = Channel->Pipe;

    RdpChannelReset(&Channel->In);
    RdpRdp8Free(&Channel->Rdp8);
    ZeroMemory(Channel, sizeof(*Channel));
    if (Pipe)
    {
        LeaveCriticalSection(&m_Lock);
        delete Pipe;
        EnterCriticalSection(&m_Lock);
    }
}

VOID
CRdpChannelManager::OnShareActive(
    _In_ const RDP_WD_LAYOUT *Layout,
    _In_ USHORT Width,
    _In_ USHORT Height)
{
    RDP_WRITER Writer;

    EnterCriticalSection(&m_Lock);
    if (m_DrDynVc && !m_CapsSent)
    {
        m_Graphics.Layout = *Layout;
        m_Graphics.Width = Width;
        m_Graphics.Height = Height;
        RdpWriterInit(&Writer);
        RdpBuildDvcCapsRequest(&Writer);
        if (!Writer.Error)
            SendStatic(m_DrDynVc, Writer.Data, Writer.Size);
        RdpWriterFree(&Writer);
        m_CapsSent = TRUE;
    }
    LeaveCriticalSection(&m_Lock);
}

HRESULT
CRdpChannelManager::Open(
    _In_z_ PCSTR Name,
    _In_ BOOL Static,
    _In_ ULONG Priority,
    _Out_ PHANDLE ClientEnd)
{
    HRESULT hr = HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    CRdpPipe *Pipe;

    *ClientEnd = NULL;
    if (!Name || !Name[0])
        return E_INVALIDARG;

    ReclaimClosed();
    EnterCriticalSection(&m_Lock);

    if (Static)
    {
        for (ULONG i = 0; i < m_StaticCount; i++)
        {
            STATIC_CHANNEL *Channel = &m_Static[i];

            if (_stricmp(Channel->Name, Name) || Channel == m_DrDynVc)
                continue;
            if (Channel->Pipe)
            {
                hr = HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);
                break;
            }

            Pipe = new CRdpPipe(this, i);
            if (!Pipe)
            {
                hr = E_OUTOFMEMORY;
                break;
            }
            hr = Pipe->Create(ClientEnd);
            if (FAILED(hr))
            {
                delete Pipe;
                break;
            }
            Channel->Pipe = Pipe;
            break;
        }
    }
    else if (!m_DrDynVc)
    {
        hr = HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
    }
    else
    {
        DYNAMIC_CHANNEL *Channel = NULL;

        for (ULONG i = 0; i < RDP_DVC_MAX_CHANNELS; i++)
        {
            if (!m_Dynamic[i].Pipe)
            {
                Channel = &m_Dynamic[i];
                break;
            }
        }

        if (!Channel || strlen(Name) >= sizeof(Channel->Name))
        {
            hr = Channel ? E_INVALIDARG : HRESULT_FROM_WIN32(ERROR_NO_MORE_ITEMS);
        }
        else if (!(Pipe = new CRdpPipe(this, m_NextCookie++)))
        {
            hr = E_OUTOFMEMORY;
        }
        else if (FAILED(hr = Pipe->Create(ClientEnd)))
        {
            delete Pipe;
        }
        else
        {
            ZeroMemory(Channel, sizeof(*Channel));
            Channel->Id = m_NextDvcId++;
            Channel->Priority = Priority;
            strcpy(Channel->Name, Name);
            Channel->Pipe = Pipe;
            if (m_DvcReady)
                SendDvcCreate(Channel);
        }
    }

    LeaveCriticalSection(&m_Lock);
    return hr;
}

VOID
CRdpChannelManager::OnPipeMessage(
    _In_ CRdpPipe *Pipe,
    _In_reads_bytes_(Size) const BYTE *Data,
    _In_ ULONG Size)
{
    EnterCriticalSection(&m_Lock);

    for (ULONG i = 0; i < m_StaticCount; i++)
    {
        if (m_Static[i].Pipe == Pipe)
        {
            SendStatic(&m_Static[i], Data, Size);
            goto Done;
        }
    }

    for (ULONG i = 0; i < RDP_DVC_MAX_CHANNELS; i++)
    {
        DYNAMIC_CHANNEL *Channel = &m_Dynamic[i];
        ULONG Offset = 0;

        if (Channel->Pipe != Pipe)
            continue;
        if (!Channel->Open)
            break;

        do
        {
            RDP_WRITER Writer;

            RdpWriterInit(&Writer);
            Offset += RdpBuildDvcData(&Writer, Channel->Id, Data, Size, Offset, RDP_DVC_MAX_PDU);
            if (!Writer.Error)
                SendStatic(m_DrDynVc, Writer.Data, Writer.Size);
            RdpWriterFree(&Writer);
        } while (Offset < Size);
        break;
    }

Done:
    LeaveCriticalSection(&m_Lock);
}

VOID
CRdpChannelManager::OnPipeClosed(
    _In_ CRdpPipe *Pipe)
{
    EnterCriticalSection(&m_Lock);

    /* The pipe object stays until shutdown; it is not freed on its own thread */
    for (ULONG i = 0; i < RDP_DVC_MAX_CHANNELS; i++)
    {
        DYNAMIC_CHANNEL *Channel = &m_Dynamic[i];

        if (Channel->Pipe == Pipe && Channel->Requested)
        {
            if (Channel->Open)
                SendDvcClose(Channel->Id);
            Channel->Open = FALSE;
            Channel->Requested = TRUE;
            Channel->Id = MAXDWORD;
        }
    }

    LeaveCriticalSection(&m_Lock);
}

/* Frees pipes whose session end went away so their slots can be used again */
VOID
CRdpChannelManager::ReclaimClosed()
{
    CRdpPipe *Pipes[RDP_MAX_STATIC_CHANNELS + RDP_DVC_MAX_CHANNELS];
    ULONG Count = 0;

    EnterCriticalSection(&m_Lock);
    for (ULONG i = 0; i < m_StaticCount; i++)
    {
        if (m_Static[i].Pipe && m_Static[i].Pipe->IsBroken())
        {
            Pipes[Count++] = m_Static[i].Pipe;
            m_Static[i].Pipe = NULL;
        }
    }
    for (ULONG i = 0; i < RDP_DVC_MAX_CHANNELS; i++)
    {
        if (m_Dynamic[i].Pipe && m_Dynamic[i].Pipe->IsBroken())
        {
            Pipes[Count++] = m_Dynamic[i].Pipe;
            RdpChannelReset(&m_Dynamic[i].In);
            RdpRdp8Free(&m_Dynamic[i].Rdp8);
            ZeroMemory(&m_Dynamic[i], sizeof(m_Dynamic[i]));
        }
    }
    LeaveCriticalSection(&m_Lock);

    for (ULONG i = 0; i < Count; i++)
        delete Pipes[i];
}

VOID
CRdpChannelManager::Shutdown()
{
    CRdpPipe *Pipes[RDP_MAX_STATIC_CHANNELS + RDP_DVC_MAX_CHANNELS];
    ULONG Count = 0;

    EnterCriticalSection(&m_Lock);
    for (ULONG i = 0; i < m_StaticCount; i++)
    {
        if (m_Static[i].Pipe)
            Pipes[Count++] = m_Static[i].Pipe;
        RdpChannelReset(&m_Static[i].In);
        m_Static[i].Pipe = NULL;
    }
    for (ULONG i = 0; i < RDP_DVC_MAX_CHANNELS; i++)
    {
        if (m_Dynamic[i].Pipe)
            Pipes[Count++] = m_Dynamic[i].Pipe;
        RdpChannelReset(&m_Dynamic[i].In);
        RdpRdp8Free(&m_Dynamic[i].Rdp8);
        ZeroMemory(&m_Dynamic[i], sizeof(m_Dynamic[i]));
    }
    DropDynamic(&m_Graphics.Channel);
    m_Sender = NULL;
    LeaveCriticalSection(&m_Lock);

    for (ULONG i = 0; i < Count; i++)
        delete Pipes[i];
}
