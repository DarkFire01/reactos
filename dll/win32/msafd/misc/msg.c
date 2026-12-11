/*
 * PROJECT:     ReactOS Ancillary Function Driver DLL
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     WSARecvMsg, WSASendMsg and ancillary data socket options
 */

#include <msafd.h>

#include <ws2ipdef.h>

/* Flags WSASendMsg passes on, everything else is refused */
#define MSAFD_SENDMSG_FLAGS     (MSG_OOB | MSG_DONTROUTE | MSG_PARTIAL)

typedef struct _MSAFD_MSG_APC_CONTEXT
{
    LPWSAOVERLAPPED_COMPLETION_ROUTINE lpCompletionRoutine;
    PSOCKET_INFORMATION lpSocket;
    LONG AsyncEvent;
} MSAFD_MSG_APC_CONTEXT, *PMSAFD_MSG_APC_CONTEXT;

/**
 * @brief
 * Runs the caller's completion routine for a message request.
 */
static
VOID
NTAPI
MsafdMsgAPC(
    _In_ PVOID ApcContext,
    _In_ PIO_STATUS_BLOCK IoStatusBlock,
    _In_ ULONG Reserved)
{
    PMSAFD_MSG_APC_CONTEXT Context = ApcContext;

    UNREFERENCED_PARAMETER(Reserved);

    SockReenableAsyncSelectEvent(Context->lpSocket, Context->AsyncEvent);

    Context->lpCompletionRoutine(TranslateNtStatusError(IoStatusBlock->Status),
                                 (DWORD)IoStatusBlock->Information,
                                 (LPWSAOVERLAPPED)IoStatusBlock,
                                 0);

    HeapFree(GlobalHeap, 0, Context);
}

/**
 * @brief
 * Issues a message request to AFD and waits for it unless it is
 * overlapped.
 *
 * @return
 * The final status, or STATUS_PENDING for an overlapped request still
 * in progress.
 */
static
NTSTATUS
MsafdIssueMsgRequest(
    _In_ PSOCKET_INFORMATION Socket,
    _In_ ULONG IoControlCode,
    _In_reads_bytes_(InputLength) PVOID Input,
    _In_ ULONG InputLength,
    _Inout_ PULONG AfdFlags,
    _In_ LONG AsyncEvent,
    _Inout_opt_ LPWSAOVERLAPPED lpOverlapped,
    _In_opt_ LPWSAOVERLAPPED_COMPLETION_ROUTINE lpCompletionRoutine,
    _Out_ PULONG_PTR Information)
{
    IO_STATUS_BLOCK DummyIOSB;
    PIO_STATUS_BLOCK IOSB;
    PIO_APC_ROUTINE ApcRoutine = NULL;
    PVOID ApcContext = NULL;
    PMSAFD_MSG_APC_CONTEXT Context = NULL;
    HANDLE Event = NULL;
    HANDLE SockEvent = NULL;
    NTSTATUS Status;

    *Information = 0;

    if (!lpOverlapped)
    {
        Status = NtCreateEvent(&SockEvent, EVENT_ALL_ACCESS, NULL, SynchronizationEvent, FALSE);
        if (!NT_SUCCESS(Status))
            return Status;

        Event = SockEvent;
        IOSB = &DummyIOSB;
    }
    else
    {
        IOSB = (PIO_STATUS_BLOCK)lpOverlapped;
        *AfdFlags |= AFD_OVERLAPPED;

        if (lpCompletionRoutine)
        {
            Context = HeapAlloc(GlobalHeap, 0, sizeof(*Context));
            if (!Context)
                return STATUS_INSUFFICIENT_RESOURCES;

            Context->lpCompletionRoutine = lpCompletionRoutine;
            Context->lpSocket = Socket;
            Context->AsyncEvent = AsyncEvent;
            ApcRoutine = MsafdMsgAPC;
            ApcContext = Context;
            *AfdFlags |= AFD_SKIP_FIO;
        }
        else
        {
            /* The overlapped pointer is the completion port context unless
               the low bit of the event asks for no completion packet */
            Event = lpOverlapped->hEvent;
            if (!((ULONG_PTR)Event & 1))
                ApcContext = lpOverlapped;
        }
    }

    IOSB->Status = STATUS_PENDING;
    IOSB->Information = 0;

    Status = NtDeviceIoControlFile((HANDLE)Socket->Handle,
                                   Event,
                                   ApcRoutine,
                                   ApcContext,
                                   IOSB,
                                   IoControlCode,
                                   Input,
                                   InputLength,
                                   NULL,
                                   0);

    if (Status == STATUS_PENDING && !lpOverlapped)
    {
        MsafdWaitForAlert(SockEvent);
        Status = IOSB->Status;
    }

    /* A request that failed outright queues no APC */
    if (Context && NT_ERROR(Status))
        HeapFree(GlobalHeap, 0, Context);

    if (SockEvent)
        NtClose(SockEvent);

    if (Status != STATUS_PENDING)
        *Information = IOSB->Information;

    return Status;
}

/**
 * @brief
 * WSARecvMsg for datagram sockets.
 */
INT
PASCAL
WSPRecvMsg(
    _In_ SOCKET Handle,
    _Inout_ LPWSAMSG lpMsg,
    _Out_opt_ LPDWORD lpdwNumberOfBytesRecvd,
    _Inout_opt_ LPWSAOVERLAPPED lpOverlapped,
    _In_opt_ LPWSAOVERLAPPED_COMPLETION_ROUTINE lpCompletionRoutine)
{
    PSOCKET_INFORMATION Socket;
    AFD_RECV_MSG_INFO RecvInfo;
    ULONG_PTR Information;
    NTSTATUS Status;
    INT Errno;

    Socket = GetSocketStructure(Handle);
    if (!Socket)
    {
        Errno = WSAENOTSOCK;
        goto Fail;
    }

    if (!lpMsg)
    {
        Errno = WSAEFAULT;
        goto Fail;
    }

    /* A name or control buffer comes with its length, never one without the other */
    if ((lpMsg->name == NULL) != (lpMsg->namelen == 0) ||
        (lpMsg->Control.buf == NULL) != (lpMsg->Control.len == 0))
    {
        Errno = WSAEFAULT;
        goto Fail;
    }

    if (lpMsg->dwFlags & ~MSG_PEEK)
    {
        Errno = WSAEOPNOTSUPP;
        goto Fail;
    }

    /* Only a bound datagram socket has messages to read */
    if (!(Socket->SharedData->ServiceFlags1 & XP1_CONNECTIONLESS) ||
        Socket->SharedData->State == SocketOpen)
    {
        Errno = WSAEINVAL;
        goto Fail;
    }

    RtlZeroMemory(&RecvInfo, sizeof(RecvInfo));
    RecvInfo.Datagram.BufferArray = (PAFD_WSABUF)lpMsg->lpBuffers;
    RecvInfo.Datagram.BufferCount = lpMsg->dwBufferCount;
    RecvInfo.Datagram.AfdFlags = Socket->SharedData->NonBlocking ? AFD_IMMEDIATE : 0;
    RecvInfo.Datagram.TdiFlags = TDI_RECEIVE_NORMAL;
    if (lpMsg->dwFlags & MSG_PEEK)
        RecvInfo.Datagram.TdiFlags |= TDI_RECEIVE_PEEK;
    RecvInfo.Datagram.Address = lpMsg->name;
    RecvInfo.Datagram.AddressLength = lpMsg->name ? &lpMsg->namelen : NULL;
    RecvInfo.ControlBuffer = lpMsg->Control.buf;
    RecvInfo.ControlLength = &lpMsg->Control.len;
    RecvInfo.MsgFlags = (PULONG)&lpMsg->dwFlags;

    Status = MsafdIssueMsgRequest(Socket,
                                  IOCTL_AFD_RECV_MSG,
                                  &RecvInfo,
                                  sizeof(RecvInfo),
                                  &RecvInfo.Datagram.AfdFlags,
                                  FD_READ,
                                  lpOverlapped,
                                  lpCompletionRoutine,
                                  &Information);

    if (lpOverlapped)
    {
        /* A cut datagram is reported through the completion, as Windows does */
        if (Status == STATUS_PENDING || Status == STATUS_BUFFER_OVERFLOW)
        {
            Errno = WSA_IO_PENDING;
            goto Fail;
        }

        if (!NT_SUCCESS(Status))
        {
            Errno = TranslateNtStatusError(Status);
            goto Fail;
        }

        if (lpdwNumberOfBytesRecvd)
            *lpdwNumberOfBytesRecvd = (DWORD)Information;

        return NO_ERROR;
    }

    SockReenableAsyncSelectEvent(Socket, FD_READ);

    if (Status != STATUS_SUCCESS && Status != STATUS_BUFFER_OVERFLOW)
    {
        Errno = TranslateNtStatusError(Status);
        goto Fail;
    }

    /* The datagram is gone already, the caller just cannot learn its size */
    if (!lpdwNumberOfBytesRecvd)
    {
        Errno = WSAEFAULT;
        goto Fail;
    }

    *lpdwNumberOfBytesRecvd = (DWORD)Information;

    if (Status == STATUS_BUFFER_OVERFLOW)
    {
        Errno = WSAEMSGSIZE;
        goto Fail;
    }

    return NO_ERROR;

Fail:
    SetLastError(Errno);
    return SOCKET_ERROR;
}

/**
 * @brief
 * Common body of WSASendMsg and SIO_EXT_SENDMSG.
 *
 * @return
 * NO_ERROR, WSA_IO_PENDING or the error of the request.
 */
INT
MsafdSendMsg(
    _In_ SOCKET Handle,
    _In_ LPWSAMSG lpMsg,
    _In_ DWORD dwFlags,
    _Out_opt_ LPDWORD lpNumberOfBytesSent,
    _Inout_opt_ LPWSAOVERLAPPED lpOverlapped,
    _In_opt_ LPWSAOVERLAPPED_COMPLETION_ROUTINE lpCompletionRoutine)
{
    PSOCKET_INFORMATION Socket;
    AFD_SEND_MSG_INFO SendInfo;
    SOCKADDR_INFO SockaddrInfo;
    UCHAR AddressBuffer[128];
    PTRANSPORT_ADDRESS RemoteAddress = (PTRANSPORT_ADDRESS)AddressBuffer;
    PSOCKADDR BindAddress;
    INT BindAddressLength;
    ULONG_PTR Information;
    NTSTATUS Status;
    INT Errno;

    Socket = GetSocketStructure(Handle);
    if (!Socket)
        return WSAENOTSOCK;

    if (!lpMsg)
        return WSAEFAULT;

    if (dwFlags & ~MSAFD_SENDMSG_FLAGS)
        return WSAEOPNOTSUPP;

    if ((lpMsg->name == NULL) != (lpMsg->namelen == 0) ||
        (lpMsg->Control.buf == NULL) != (lpMsg->Control.len == 0))
    {
        return WSAEFAULT;
    }

    if (!(Socket->SharedData->ServiceFlags1 & XP1_CONNECTIONLESS))
        return WSAEINVAL;

    if (!lpMsg->lpBuffers || lpMsg->dwBufferCount == 0)
        return WSAEINVAL;

    if (!lpOverlapped && !lpNumberOfBytesSent)
        return WSAEFAULT;

    if (lpMsg->name)
    {
        if (lpMsg->namelen < Socket->HelperData->MinWSAddressLength)
            return WSAEFAULT;

        if (lpMsg->name->sa_family != Socket->SharedData->AddressFamily)
            return WSAEAFNOSUPPORT;

        if (Socket->HelperData->WSHGetSockaddrType(lpMsg->name,
                                                   lpMsg->namelen,
                                                   &SockaddrInfo) != NO_ERROR)
        {
            return WSAEFAULT;
        }

        if (SockaddrInfo.AddressInfo == SockaddrAddressInfoBroadcast &&
            !Socket->SharedData->Broadcast)
        {
            return WSAEACCES;
        }
    }
    else if (Socket->SharedData->State != SocketConnected)
    {
        /* Without a name only a connected socket knows where to send */
        return WSAEINVAL;
    }

    /* An unbound socket is bound to the wildcard address first */
    if (Socket->SharedData->State == SocketOpen)
    {
        BindAddressLength = Socket->HelperData->MaxWSAddressLength;
        BindAddress = HeapAlloc(GlobalHeap, 0, BindAddressLength);
        if (!BindAddress)
            return WSAENOBUFS;

        Socket->HelperData->WSHGetWildcardSockaddr(Socket->HelperContext,
                                                   BindAddress,
                                                   &BindAddressLength);

        if (WSPBind(Handle, BindAddress, BindAddressLength, &Errno) == SOCKET_ERROR)
        {
            HeapFree(GlobalHeap, 0, BindAddress);
            return WSAEINVAL;
        }

        HeapFree(GlobalHeap, 0, BindAddress);
    }

    RtlZeroMemory(&SendInfo, sizeof(SendInfo));

    if (lpMsg->name)
    {
        if (lpMsg->namelen > Socket->HelperData->MaxWSAddressLength ||
            (SIZE_T)lpMsg->namelen > sizeof(AddressBuffer) - FIELD_OFFSET(TRANSPORT_ADDRESS, Address[0].AddressType))
        {
            return WSAEFAULT;
        }

        /* The sockaddr is the address type and address of the TDI address */
        RemoteAddress->TAAddressCount = 1;
        RemoteAddress->Address[0].AddressLength = (USHORT)(lpMsg->namelen - sizeof(lpMsg->name->sa_family));
        RtlCopyMemory(&RemoteAddress->Address[0].AddressType, lpMsg->name, lpMsg->namelen);

        SendInfo.RemoteAddress = RemoteAddress;
        SendInfo.RemoteAddressLength = FIELD_OFFSET(TRANSPORT_ADDRESS, Address[0].AddressType) + lpMsg->namelen;
    }

    SendInfo.BufferArray = (PAFD_WSABUF)lpMsg->lpBuffers;
    SendInfo.BufferCount = lpMsg->dwBufferCount;
    SendInfo.AfdFlags = Socket->SharedData->NonBlocking ? AFD_IMMEDIATE : 0;
    SendInfo.ControlBuffer = lpMsg->Control.buf;
    SendInfo.ControlLength = lpMsg->Control.len;
    SendInfo.MsgFlags = dwFlags;

    Status = MsafdIssueMsgRequest(Socket,
                                  IOCTL_AFD_SEND_MSG,
                                  &SendInfo,
                                  sizeof(SendInfo),
                                  &SendInfo.AfdFlags,
                                  FD_WRITE,
                                  lpOverlapped,
                                  lpCompletionRoutine,
                                  &Information);

    if (Status == STATUS_PENDING)
        return WSA_IO_PENDING;

    if (!lpOverlapped)
        SockReenableAsyncSelectEvent(Socket, FD_WRITE);

    if (!NT_SUCCESS(Status))
        return TranslateNtStatusError(Status);

    if (lpNumberOfBytesSent)
        *lpNumberOfBytesSent = (DWORD)Information;

    return NO_ERROR;
}

/**
 * @brief
 * WSASendMsg for datagram sockets.
 */
INT
PASCAL
WSPSendMsg(
    _In_ SOCKET Handle,
    _In_ LPWSAMSG lpMsg,
    _In_ DWORD dwFlags,
    _Out_opt_ LPDWORD lpNumberOfBytesSent,
    _Inout_opt_ LPWSAOVERLAPPED lpOverlapped,
    _In_opt_ LPWSAOVERLAPPED_COMPLETION_ROUTINE lpCompletionRoutine)
{
    INT Errno;

    Errno = MsafdSendMsg(Handle,
                         lpMsg,
                         dwFlags,
                         lpNumberOfBytesSent,
                         lpOverlapped,
                         lpCompletionRoutine);
    if (Errno == NO_ERROR)
        return NO_ERROR;

    SetLastError(Errno);
    return SOCKET_ERROR;
}

/**
 * @brief
 * Maps an IPPROTO_IP or IPPROTO_IPV6 option to the ancillary data bit it
 * turns on. The option numbers are shared by both levels.
 *
 * @return
 * The AFD_RECV_CONTROL_* bit, or 0 when the option is not one of them.
 */
ULONG
MsafdRecvControlBit(
    _In_ INT Level,
    _In_ INT OptionName)
{
    if (Level != IPPROTO_IP && Level != IPPROTO_IPV6)
        return 0;

    switch (OptionName)
    {
        case IP_PKTINFO:
            return AFD_RECV_CONTROL_PKTINFO;
        case IP_RECVTTL:
            return AFD_RECV_CONTROL_HOPLIMIT;
        case IP_RECVIF:
            return AFD_RECV_CONTROL_RECVIF;
        case IP_RECVDSTADDR:
            return AFD_RECV_CONTROL_DSTADDR;
        case IP_RECVTOS:
            return AFD_RECV_CONTROL_TCLASS;
        case IP_ECN:
            return AFD_RECV_CONTROL_ECN;
        case IP_ORIGINAL_ARRIVAL_IF:
            return AFD_RECV_CONTROL_ARRIVAL_IF;
        case IP_PKTINFO_EX:
            /* There is no extended packet info for IPv6 */
            return (Level == IPPROTO_IP) ? AFD_RECV_CONTROL_PKTINFO_EX : 0;
        default:
            return 0;
    }
}

/**
 * @brief
 * setsockopt for the ancillary data options. Only datagram sockets take
 * them and any nonzero value turns the option on.
 */
INT
MsafdSetRecvControl(
    _In_ PSOCKET_INFORMATION Socket,
    _In_ ULONG Bit,
    _In_reads_bytes_opt_(OptionLength) CONST CHAR FAR *OptionValue,
    _In_ INT OptionLength,
    _Out_opt_ LPINT lpErrno)
{
    LARGE_INTEGER Change;
    DWORD Value;

    if (!(Socket->SharedData->ServiceFlags1 & XP1_CONNECTIONLESS))
    {
        if (lpErrno) *lpErrno = WSAEINVAL;
        return SOCKET_ERROR;
    }

    if (!OptionValue || OptionLength < (INT)sizeof(Value))
    {
        if (lpErrno) *lpErrno = WSAEFAULT;
        return SOCKET_ERROR;
    }

    RtlCopyMemory(&Value, OptionValue, sizeof(Value));

    Change.u.LowPart = Bit;
    Change.u.HighPart = Value ? Bit : 0;

    if (SetSocketInformation(Socket, AFD_INFO_RECV_CONTROL, NULL, NULL, &Change, NULL, NULL) == SOCKET_ERROR)
    {
        if (lpErrno) *lpErrno = WSAEINVAL;
        return SOCKET_ERROR;
    }

    if (lpErrno) *lpErrno = NO_ERROR;
    return NO_ERROR;
}

/**
 * @brief
 * getsockopt for the ancillary data options, answered as a DWORD 0 or 1.
 */
INT
MsafdGetRecvControl(
    _In_ PSOCKET_INFORMATION Socket,
    _In_ ULONG Bit,
    _Out_writes_bytes_(*OptionLength) CHAR FAR *OptionValue,
    _Inout_ LPINT OptionLength,
    _Out_opt_ LPINT lpErrno)
{
    ULONG Mask = 0;
    DWORD Value;

    if (!(Socket->SharedData->ServiceFlags1 & XP1_CONNECTIONLESS))
    {
        if (lpErrno) *lpErrno = WSAEINVAL;
        return SOCKET_ERROR;
    }

    if (*OptionLength < (INT)sizeof(Value))
    {
        if (lpErrno) *lpErrno = WSAEFAULT;
        return SOCKET_ERROR;
    }

    if (GetSocketInformation(Socket, AFD_INFO_RECV_CONTROL, NULL, &Mask, NULL, NULL, NULL) == SOCKET_ERROR)
    {
        if (lpErrno) *lpErrno = WSAEINVAL;
        return SOCKET_ERROR;
    }

    Value = (Mask & Bit) ? 1 : 0;
    RtlCopyMemory(OptionValue, &Value, sizeof(Value));
    *OptionLength = sizeof(Value);

    if (lpErrno) *lpErrno = NO_ERROR;
    return NO_ERROR;
}
