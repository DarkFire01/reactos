/*
 * PROJECT:     ReactOS Ancillary Function Driver DLL
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     TransmitFile and TransmitPackets
 */

#include <msafd.h>

/* Block size used when the caller leaves it to us */
#define MSAFD_TRANSMIT_BLOCK    0x10000

/* Largest datagram TransmitPackets assembles */
#define MSAFD_TRANSMIT_DGRAM    0x10000

typedef struct _MSAFD_TRANSMIT
{
    PSOCKET_INFORMATION Socket;
    HANDLE Event;
    BOOLEAN Datagram;
    PCHAR Packet;
    ULONG PacketLength;
    ULONGLONG Sent;
} MSAFD_TRANSMIT, *PMSAFD_TRANSMIT;

/**
 * @brief
 * Sends a whole block on the socket, waiting for every part of it.
 * The request is overlapped at the AFD level so a nonblocking socket
 * does not cut it short, and it carries no completion port context.
 */
static
INT
MsafdTransmitBlock(
    _Inout_ PMSAFD_TRANSMIT Transmit,
    _In_reads_bytes_(Length) PCHAR Buffer,
    _In_ ULONG Length)
{
    IO_STATUS_BLOCK Iosb;
    AFD_SEND_INFO SendInfo;
    AFD_WSABUF Chunk;
    NTSTATUS Status;

    do
    {
        Chunk.buf = Buffer;
        Chunk.len = Length;
        SendInfo.BufferArray = &Chunk;
        SendInfo.BufferCount = 1;
        SendInfo.AfdFlags = AFD_OVERLAPPED;
        SendInfo.TdiFlags = 0;

        Iosb.Status = STATUS_PENDING;
        Iosb.Information = 0;

        Status = NtDeviceIoControlFile((HANDLE)Transmit->Socket->Handle,
                                       Transmit->Event,
                                       NULL,
                                       NULL,
                                       &Iosb,
                                       IOCTL_AFD_SEND,
                                       &SendInfo,
                                       sizeof(SendInfo),
                                       NULL,
                                       0);
        if (Status == STATUS_PENDING)
        {
            MsafdWaitForAlert(Transmit->Event);
            Status = Iosb.Status;
        }

        if (!NT_SUCCESS(Status))
            return TranslateNtStatusError(Status);

        /* A datagram goes out whole, a stream may take it in parts */
        if (Transmit->Datagram || Iosb.Information >= Length)
        {
            Transmit->Sent += Length;
            return NO_ERROR;
        }

        if (Iosb.Information == 0)
            return WSAECONNABORTED;

        Transmit->Sent += Iosb.Information;
        Buffer += Iosb.Information;
        Length -= (ULONG)Iosb.Information;
    } while (Length != 0);

    return NO_ERROR;
}

/**
 * @brief
 * Hands data to the transmission. A stream sends it at once; a datagram
 * socket collects it into the packet being assembled.
 */
static
INT
MsafdTransmitData(
    _Inout_ PMSAFD_TRANSMIT Transmit,
    _In_reads_bytes_(Length) PCHAR Buffer,
    _In_ ULONG Length)
{
    if (!Transmit->Datagram)
        return (Length != 0) ? MsafdTransmitBlock(Transmit, Buffer, Length) : NO_ERROR;

    if (Length > MSAFD_TRANSMIT_DGRAM - Transmit->PacketLength)
        return WSAEMSGSIZE;

    RtlCopyMemory(Transmit->Packet + Transmit->PacketLength, Buffer, Length);
    Transmit->PacketLength += Length;
    return NO_ERROR;
}

/**
 * @brief
 * Sends the datagram assembled so far.
 */
static
INT
MsafdTransmitFlush(
    _Inout_ PMSAFD_TRANSMIT Transmit)
{
    INT Errno;

    if (!Transmit->Datagram || Transmit->PacketLength == 0)
        return NO_ERROR;

    Errno = MsafdTransmitBlock(Transmit, Transmit->Packet, Transmit->PacketLength);
    Transmit->PacketLength = 0;
    return Errno;
}

/**
 * @brief
 * Reads a range of a file and transmits it in blocks.
 *
 * @param[in] Length
 * Bytes to send, or 0 to send up to the end of the file.
 */
static
INT
MsafdTransmitFileRange(
    _Inout_ PMSAFD_TRANSMIT Transmit,
    _In_ HANDLE File,
    _In_ LARGE_INTEGER Offset,
    _In_ ULONG Length,
    _In_ ULONG BlockSize,
    _In_ BOOLEAN FlushEachBlock)
{
    OVERLAPPED Read;
    PCHAR Block;
    DWORD Count, Wanted, Error;
    BOOLEAN ToEnd = (Length == 0);
    INT Errno = NO_ERROR;

    Block = HeapAlloc(GlobalHeap, 0, BlockSize);
    if (!Block)
        return WSAENOBUFS;

    while (ToEnd || Length != 0)
    {
        Wanted = ToEnd ? BlockSize : min(BlockSize, Length);

        /* Read at an explicit offset; the low bit keeps this off any completion port */
        RtlZeroMemory(&Read, sizeof(Read));
        Read.Offset = Offset.LowPart;
        Read.OffsetHigh = Offset.HighPart;
        Read.hEvent = (HANDLE)((ULONG_PTR)Transmit->Event | 1);

        Count = 0;
        if (!ReadFile(File, Block, Wanted, &Count, &Read))
        {
            Error = GetLastError();
            if (Error == ERROR_IO_PENDING)
            {
                if (!GetOverlappedResult(File, &Read, &Count, TRUE))
                    Error = GetLastError();
                else
                    Error = NO_ERROR;
            }

            if (Error == ERROR_HANDLE_EOF)
            {
                Count = 0;
            }
            else if (Error != NO_ERROR)
            {
                Errno = Error;
                break;
            }
        }

        if (Count == 0)
            break;

        Errno = MsafdTransmitData(Transmit, Block, Count);
        if (Errno == NO_ERROR && FlushEachBlock)
            Errno = MsafdTransmitFlush(Transmit);
        if (Errno != NO_ERROR)
            break;

        Offset.QuadPart += Count;
        if (!ToEnd)
            Length -= Count;
    }

    HeapFree(GlobalHeap, 0, Block);
    return Errno;
}

/**
 * @brief
 * Delivers the result of an emulated overlapped transmission through the
 * caller's event or completion port, the way a real request completes.
 */
static
INT
MsafdTransmitComplete(
    _In_ PMSAFD_TRANSMIT Transmit,
    _Inout_ LPOVERLAPPED lpOverlapped)
{
    AFD_FINISH_INFO Finish;
    HANDLE Event = lpOverlapped->hEvent;
    PVOID ApcContext;
    NTSTATUS Status;

    /* The low bit of the event asks for no completion packet */
    ApcContext = ((ULONG_PTR)Event & 1) ? NULL : lpOverlapped;

    Finish.Status = STATUS_SUCCESS;
    Finish.Information = (ULONG_PTR)Transmit->Sent;

    Status = NtDeviceIoControlFile((HANDLE)Transmit->Socket->Handle,
                                   Event,
                                   NULL,
                                   ApcContext,
                                   (PIO_STATUS_BLOCK)lpOverlapped,
                                   IOCTL_AFD_FINISH_REQUEST,
                                   &Finish,
                                   sizeof(Finish),
                                   NULL,
                                   0);

    return NT_SUCCESS(Status) ? NO_ERROR : TranslateNtStatusError(Status);
}

/**
 * @brief
 * Starts a transmission on a connected socket.
 */
static
INT
MsafdTransmitBegin(
    _In_ SOCKET Handle,
    _Out_ PMSAFD_TRANSMIT Transmit)
{
    NTSTATUS Status;

    RtlZeroMemory(Transmit, sizeof(*Transmit));

    Transmit->Socket = GetSocketStructure(Handle);
    if (!Transmit->Socket)
        return WSAENOTSOCK;

    if (Transmit->Socket->SharedData->State != SocketConnected)
        return WSAENOTCONN;

    Transmit->Datagram = (Transmit->Socket->SharedData->ServiceFlags1 & XP1_CONNECTIONLESS) != 0;
    if (Transmit->Datagram)
    {
        Transmit->Packet = HeapAlloc(GlobalHeap, 0, MSAFD_TRANSMIT_DGRAM);
        if (!Transmit->Packet)
            return WSAENOBUFS;
    }

    Status = NtCreateEvent(&Transmit->Event, EVENT_ALL_ACCESS, NULL, SynchronizationEvent, FALSE);
    if (!NT_SUCCESS(Status))
    {
        if (Transmit->Packet)
            HeapFree(GlobalHeap, 0, Transmit->Packet);
        return WSAENOBUFS;
    }

    return NO_ERROR;
}

/**
 * @brief
 * Finishes a transmission: disconnects when asked to and reports the
 * result to an overlapped caller.
 */
static
BOOL
MsafdTransmitEnd(
    _Inout_ PMSAFD_TRANSMIT Transmit,
    _In_ INT Errno,
    _In_ DWORD Flags,
    _Inout_opt_ LPOVERLAPPED lpOverlapped)
{
    INT ShutdownErrno;

    /* DisconnectEx is not available, a send shutdown gives the same graceful close */
    if (Errno == NO_ERROR && (Flags & TF_DISCONNECT))
    {
        if (WSPShutdown(Transmit->Socket->Handle, SD_SEND, &ShutdownErrno) == SOCKET_ERROR)
            Errno = ShutdownErrno;
    }

    if (Errno == NO_ERROR)
        SockReenableAsyncSelectEvent(Transmit->Socket, FD_WRITE);

    if (Errno == NO_ERROR && lpOverlapped)
        Errno = MsafdTransmitComplete(Transmit, lpOverlapped);

    NtClose(Transmit->Event);
    if (Transmit->Packet)
        HeapFree(GlobalHeap, 0, Transmit->Packet);

    if (Errno != NO_ERROR)
    {
        SetLastError(Errno);
        return FALSE;
    }

    return TRUE;
}

/**
 * @brief
 * TransmitFile: sends the head buffer, a file range and the tail buffer
 * on a connected socket.
 */
BOOL
PASCAL
WSPTransmitFile(
    _In_ SOCKET hSocket,
    _In_opt_ HANDLE hFile,
    _In_ DWORD nNumberOfBytesToWrite,
    _In_ DWORD nNumberOfBytesPerSend,
    _Inout_opt_ LPOVERLAPPED lpOverlapped,
    _In_opt_ LPTRANSMIT_FILE_BUFFERS lpTransmitBuffers,
    _In_ DWORD dwReserved)
{
    MSAFD_TRANSMIT Transmit;
    LARGE_INTEGER Offset;
    INT Errno;

    Errno = MsafdTransmitBegin(hSocket, &Transmit);
    if (Errno != NO_ERROR)
    {
        SetLastError(Errno);
        return FALSE;
    }

    if (lpTransmitBuffers && lpTransmitBuffers->Head && lpTransmitBuffers->HeadLength)
        Errno = MsafdTransmitData(&Transmit, lpTransmitBuffers->Head, lpTransmitBuffers->HeadLength);

    if (Errno == NO_ERROR && hFile)
    {
        /* An overlapped call names the offset, otherwise the file pointer does */
        if (lpOverlapped)
        {
            Offset.LowPart = lpOverlapped->Offset;
            Offset.HighPart = lpOverlapped->OffsetHigh;
        }
        else
        {
            Offset.QuadPart = 0;
            if (!SetFilePointerEx(hFile, Offset, &Offset, FILE_CURRENT))
                Errno = GetLastError();
        }

        if (Errno == NO_ERROR)
        {
            Errno = MsafdTransmitFileRange(&Transmit,
                                           hFile,
                                           Offset,
                                           nNumberOfBytesToWrite,
                                           nNumberOfBytesPerSend ? nNumberOfBytesPerSend : MSAFD_TRANSMIT_BLOCK,
                                           FALSE);
        }
    }

    if (Errno == NO_ERROR && lpTransmitBuffers && lpTransmitBuffers->Tail && lpTransmitBuffers->TailLength)
        Errno = MsafdTransmitData(&Transmit, lpTransmitBuffers->Tail, lpTransmitBuffers->TailLength);

    if (Errno == NO_ERROR)
        Errno = MsafdTransmitFlush(&Transmit);

    return MsafdTransmitEnd(&Transmit, Errno, dwReserved, lpOverlapped);
}

/**
 * @brief
 * TransmitPackets: sends memory and file elements on a connected socket.
 * On a datagram socket a packet ends at an element marked TP_ELEMENT_EOP
 * when nSendSize is MAXDWORD, otherwise every element is a datagram.
 */
BOOL
PASCAL
WSPTransmitPackets(
    _In_ SOCKET hSocket,
    _In_opt_ LPTRANSMIT_PACKETS_ELEMENT lpPacketArray,
    _In_ DWORD nElementCount,
    _In_ DWORD nSendSize,
    _Inout_opt_ LPOVERLAPPED lpOverlapped,
    _In_ DWORD dwFlags)
{
    MSAFD_TRANSMIT Transmit;
    LPTRANSMIT_PACKETS_ELEMENT Element;
    LARGE_INTEGER Offset;
    BOOLEAN ByMarker = (nSendSize == MAXDWORD);
    ULONG BlockSize;
    DWORD Kind, i;
    INT Errno;

    if (nElementCount != 0 && !lpPacketArray)
    {
        SetLastError(WSAEINVAL);
        return FALSE;
    }

    Errno = MsafdTransmitBegin(hSocket, &Transmit);
    if (Errno != NO_ERROR)
    {
        SetLastError(Errno);
        return FALSE;
    }

    BlockSize = (nSendSize != 0 && !ByMarker) ? nSendSize : MSAFD_TRANSMIT_BLOCK;
    if (Transmit.Datagram)
        BlockSize = min(BlockSize, MSAFD_TRANSMIT_DGRAM);

    for (i = 0; i < nElementCount && Errno == NO_ERROR; i++)
    {
        Element = &lpPacketArray[i];
        Kind = Element->dwElFlags & (TP_ELEMENT_MEMORY | TP_ELEMENT_FILE);

        if (Kind == TP_ELEMENT_MEMORY)
        {
            if (Element->cLength && !Element->pBuffer)
                Errno = WSAEINVAL;
            else
                Errno = MsafdTransmitData(&Transmit, Element->pBuffer, Element->cLength);
        }
        else if (Kind == TP_ELEMENT_FILE)
        {
            Offset = Element->nFileOffset;

            /* An offset of -1 means the current file position */
            if (Offset.QuadPart == -1)
            {
                Offset.QuadPart = 0;
                if (!SetFilePointerEx(Element->hFile, Offset, &Offset, FILE_CURRENT))
                    Errno = GetLastError();
            }

            if (Errno == NO_ERROR)
            {
                Errno = MsafdTransmitFileRange(&Transmit,
                                               Element->hFile,
                                               Offset,
                                               Element->cLength,
                                               BlockSize,
                                               Transmit.Datagram && !ByMarker);
            }
        }
        else
        {
            Errno = WSAEINVAL;
        }

        if (Errno == NO_ERROR && Transmit.Datagram &&
            (!ByMarker || (Element->dwElFlags & TP_ELEMENT_EOP)))
        {
            Errno = MsafdTransmitFlush(&Transmit);
        }
    }

    if (Errno == NO_ERROR)
        Errno = MsafdTransmitFlush(&Transmit);

    return MsafdTransmitEnd(&Transmit, Errno, dwFlags, lpOverlapped);
}
