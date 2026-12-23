/*
 * PROJECT:     ReactOS Ancillary Function Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     WSARecvMsg and WSASendMsg support for datagram sockets
 */

#include "afd.h"

#include <ws2ipdef.h>

/* Largest control buffer accepted on a send */
#define AFD_MAX_SEND_CONTROL    0x10000

/**
 * @brief
 * Writes one control message at the cursor, or only measures it when
 * the cursor is NULL.
 *
 * @return
 * The space the message takes in the control buffer.
 */
static
ULONG
AfdPutControl(
    _Inout_opt_ PCHAR *Cursor,
    _In_ INT Level,
    _In_ INT Type,
    _In_reads_bytes_(Size) const VOID *Data,
    _In_ ULONG Size)
{
    PWSACMSGHDR Header;

    if (Cursor)
    {
        Header = (PWSACMSGHDR)*Cursor;
        Header->cmsg_len = WSA_CMSG_LEN(Size);
        Header->cmsg_level = Level;
        Header->cmsg_type = Type;
        RtlCopyMemory(WSA_CMSG_DATA(Header), Data, Size);
        *Cursor += WSA_CMSG_SPACE(Size);
    }

    return (ULONG)WSA_CMSG_SPACE(Size);
}

/**
 * @brief
 * Produces the control messages of the last datagram in the order
 * Windows reports them: packet info, destination address, arrival
 * interface, receive interface, ECN, hop limit and traffic class.
 *
 * @return
 * The total length of the control data.
 */
static
ULONG
AfdWalkDatagramControl(
    _In_ PAFD_FCB FCB,
    _Out_opt_ PCHAR Control)
{
    PTCPIP_DGRAM_RECEIVE_INFO Info = &FCB->RecvDgramInfo;
    ULONG Bits = FCB->RecvControl;
    PCHAR Cursor = Control;
    PCHAR *Out = Control ? &Cursor : NULL;
    UCHAR PacketInfo[sizeof(IN6_PKTINFO)];
    ULONG AddressSize, Total = 0, Index;
    BOOLEAN Ipv6;
    INT Level, Value;

    if (!(Info->Flags & TCPIP_DGRAM_RECEIVE_VALID) || Bits == 0)
        return 0;

    Ipv6 = (Info->AddressType == TDI_ADDRESS_TYPE_IP6);
    Level = Ipv6 ? IPPROTO_IPV6 : IPPROTO_IP;
    AddressSize = Ipv6 ? sizeof(IN6_ADDR) : sizeof(IN_ADDR);
    Index = Info->InterfaceIndex;

    /* Both packet info layouts are the address followed by the interface */
    RtlZeroMemory(PacketInfo, sizeof(PacketInfo));
    RtlCopyMemory(PacketInfo, Info->LocalAddress, AddressSize);
    RtlCopyMemory(PacketInfo + AddressSize, &Index, sizeof(Index));

    if (Bits & AFD_RECV_CONTROL_PKTINFO)
    {
        Total += AfdPutControl(Out, Level, IP_PKTINFO, PacketInfo, AddressSize + sizeof(Index));
    }
    else if ((Bits & AFD_RECV_CONTROL_PKTINFO_EX) && !Ipv6)
    {
        /* The scope id that follows stays zero */
        Total += AfdPutControl(Out, Level, IP_PKTINFO_EX, PacketInfo, sizeof(IN_PKTINFO_EX));
    }

    if (Bits & AFD_RECV_CONTROL_DSTADDR)
        Total += AfdPutControl(Out, Level, IP_RECVDSTADDR, Info->LocalAddress, AddressSize);

    if (Bits & AFD_RECV_CONTROL_ARRIVAL_IF)
        Total += AfdPutControl(Out, Level, IP_ORIGINAL_ARRIVAL_IF, &Index, sizeof(Index));

    if (Bits & AFD_RECV_CONTROL_RECVIF)
        Total += AfdPutControl(Out, Level, IP_RECVIF, &Index, sizeof(Index));

    if (Bits & AFD_RECV_CONTROL_ECN)
    {
        Value = Info->Tos & 3;
        Total += AfdPutControl(Out, Level, IP_ECN, &Value, sizeof(Value));
    }

    if (Bits & AFD_RECV_CONTROL_HOPLIMIT)
    {
        Value = Info->Ttl;
        Total += AfdPutControl(Out, Level, Ipv6 ? IPV6_HOPLIMIT : IP_TTL, &Value, sizeof(Value));
    }

    if (Bits & AFD_RECV_CONTROL_TCLASS)
    {
        Value = Info->Tos;
        Total += AfdPutControl(Out, Level, Ipv6 ? IPV6_TCLASS : IP_TOS, &Value, sizeof(Value));
    }

    return Total;
}

/**
 * @brief
 * Returns the length of the control data the last datagram carries.
 */
ULONG
AfdDatagramControlLength(
    _In_ PAFD_FCB FCB)
{
    return AfdWalkDatagramControl(FCB, NULL);
}

/**
 * @brief
 * Stores the control data of the last datagram. Padding bytes are zero.
 */
VOID
AfdBuildDatagramControl(
    _In_ PAFD_FCB FCB,
    _Out_writes_bytes_(Length) PCHAR Control,
    _In_ ULONG Length)
{
    if (Length == 0)
        return;

    RtlZeroMemory(Control, Length);
    AfdWalkDatagramControl(FCB, Control);
}

/**
 * @brief
 * Queues the next transport receive of a datagram socket and asks the
 * transport to report the arrival details along with it.
 */
NTSTATUS
AfdLaunchDatagramReceive(
    _In_ PAFD_FCB FCB)
{
    NTSTATUS Status;

    if (!FCB->AddressFrom)
    {
        if (!FCB->LocalAddress)
            return STATUS_INVALID_PARAMETER;

        Status = TdiBuildConnectionInfo(&FCB->AddressFrom, FCB->LocalAddress);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    RtlZeroMemory(&FCB->RecvDgramInfo, sizeof(FCB->RecvDgramInfo));
    FCB->RecvDgramInfo.Signature = TCPIP_DGRAM_INFO_SIGNATURE;
    FCB->AddressFrom->Options = &FCB->RecvDgramInfo;
    FCB->AddressFrom->OptionsLength = sizeof(FCB->RecvDgramInfo);

    return TdiReceiveDatagram(&FCB->ReceiveIrp.InFlightRequest,
                              FCB->AddressFile.Object,
                              0,
                              FCB->Recv.Window,
                              FCB->DatagramCapacity,
                              FCB->AddressFrom,
                              PacketSocketRecvComplete,
                              FCB);
}

/**
 * @brief
 * Handles IOCTL_AFD_RECV_MSG on a bound datagram socket.
 */
NTSTATUS NTAPI
AfdPacketSocketReadMsg(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_ PIO_STACK_LOCATION IrpSp)
{
    PAFD_FCB FCB = IrpSp->FileObject->FsContext;
    PAFD_RECV_MSG_INFO MsgReq;
    PAFD_STORED_DATAGRAM DatagramRecv;
    PLIST_ENTRY ListEntry;
    KPROCESSOR_MODE LockMode;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(DeviceObject);

    if (!SocketAcquireStateLock(FCB))
        return LostSocket(Irp);

    FCB->EventSelectDisabled &= ~AFD_EVENT_RECEIVE;

    if (!(FCB->Flags & AFD_ENDPOINT_CONNECTIONLESS) ||
        FCB->SharedData.State != SOCKET_STATE_BOUND ||
        IrpSp->Parameters.DeviceIoControl.InputBufferLength < sizeof(*MsgReq))
    {
        return UnlockAndMaybeComplete(FCB, STATUS_INVALID_PARAMETER, Irp, 0);
    }

    if (FCB->TdiReceiveClosed)
        return UnlockAndMaybeComplete(FCB, STATUS_FILE_CLOSED, Irp, 0);

    MsgReq = LockRequest(Irp, IrpSp, FALSE, &LockMode);
    if (!MsgReq)
        return UnlockAndMaybeComplete(FCB, STATUS_NO_MEMORY, Irp, 0);

    if (!MsgReq->ControlLength || !MsgReq->MsgFlags)
        return UnlockAndMaybeComplete(FCB, STATUS_INVALID_PARAMETER, Irp, 0);

    MsgReq->Datagram.BufferArray = LockMsgBuffers(MsgReq, LockMode);
    if (!MsgReq->Datagram.BufferArray)
        return UnlockAndMaybeComplete(FCB, STATUS_ACCESS_VIOLATION, Irp, 0);

    if (!IsListEmpty(&FCB->DatagramList))
    {
        ListEntry = RemoveHeadList(&FCB->DatagramList);
        DatagramRecv = CONTAINING_RECORD(ListEntry, AFD_STORED_DATAGRAM, ListEntry);
        Status = SatisfyPacketRecvRequest(FCB, Irp, DatagramRecv,
                                          (PUINT)&Irp->IoStatus.Information);

        if (!IsListEmpty(&FCB->DatagramList))
        {
            FCB->PollState |= AFD_EVENT_RECEIVE;
            FCB->PollStatus[FD_READ_BIT] = STATUS_SUCCESS;
            PollReeval(FCB->DeviceExt, FCB->FileObject);
        }
        else
        {
            FCB->PollState &= ~AFD_EVENT_RECEIVE;
        }

        UnlockBuffers(MsgReq->Datagram.BufferArray,
                      MsgReq->Datagram.BufferCount,
                      AFD_MSG_LOCK_BUFFERS);

        return UnlockAndMaybeComplete(FCB, Status, Irp, Irp->IoStatus.Information);
    }

    FCB->PollState &= ~AFD_EVENT_RECEIVE;

    if (!(MsgReq->Datagram.AfdFlags & AFD_OVERLAPPED) &&
        ((MsgReq->Datagram.AfdFlags & AFD_IMMEDIATE) || FCB->NonBlocking))
    {
        UnlockBuffers(MsgReq->Datagram.BufferArray,
                      MsgReq->Datagram.BufferCount,
                      AFD_MSG_LOCK_BUFFERS);

        return UnlockAndMaybeComplete(FCB, STATUS_CANT_WAIT, Irp, 0);
    }

    return LeaveIrpUntilLater(FCB, Irp, FUNCTION_RECV);
}

/**
 * @brief
 * Reads an integer control value that must lie within a range.
 */
static
BOOLEAN
AfdControlInt(
    _In_reads_bytes_(Length) PUCHAR Data,
    _In_ SIZE_T Length,
    _In_ INT Low,
    _In_ INT High,
    _Out_ PINT Value)
{
    if (Length < sizeof(*Value))
        return FALSE;

    RtlCopyMemory(Value, Data, sizeof(*Value));
    return (*Value >= Low && *Value <= High);
}

/**
 * @brief
 * Turns the control messages of a send into transport send options.
 * Anything the stack does not honor on a send fails the request.
 */
static
NTSTATUS
AfdParseSendControl(
    _In_reads_bytes_(Length) PCHAR Control,
    _In_ ULONG Length,
    _In_ USHORT AddressType,
    _Out_ PTCPIP_DGRAM_SEND_INFO SendInfo)
{
    BOOLEAN Ipv6 = (AddressType == TDI_ADDRESS_TYPE_IP6);
    INT IpLevel = Ipv6 ? IPPROTO_IPV6 : IPPROTO_IP;
    ULONG AddressSize = Ipv6 ? sizeof(IN6_ADDR) : sizeof(IN_ADDR);
    ULONG Offset = 0;
    PWSACMSGHDR Header;
    SIZE_T DataLength, Step;
    PUCHAR Data;
    INT Value;

    RtlZeroMemory(SendInfo, sizeof(*SendInfo));
    SendInfo->Signature = TCPIP_DGRAM_INFO_SIGNATURE;
    SendInfo->AddressType = AddressType;

    /* Trailing bytes too short for a header are ignored */
    while (Length - Offset >= sizeof(WSACMSGHDR))
    {
        Header = (PWSACMSGHDR)(Control + Offset);

        if (Header->cmsg_len < WSA_CMSG_LEN(0) || Header->cmsg_len > Length - Offset)
            return STATUS_INVALID_PARAMETER;

        Data = WSA_CMSG_DATA(Header);
        DataLength = Header->cmsg_len - WSA_CMSG_LEN(0);

        if (Header->cmsg_level == IpLevel)
        {
            switch (Header->cmsg_type)
            {
                case IP_PKTINFO:
                    if (DataLength < AddressSize + sizeof(ULONG))
                        return STATUS_INVALID_PARAMETER;

                    RtlCopyMemory(SendInfo->SourceAddress, Data, AddressSize);
                    RtlCopyMemory(&SendInfo->InterfaceIndex, Data + AddressSize, sizeof(ULONG));
                    SendInfo->Fields |= TCPIP_DGRAM_SEND_SOURCE;
                    break;

                case IP_HOPLIMIT:
                    if (!AfdControlInt(Data, DataLength, 0, 255, &Value))
                        return STATUS_INVALID_PARAMETER;

                    SendInfo->Ttl = (UCHAR)Value;
                    SendInfo->Fields |= TCPIP_DGRAM_SEND_TTL;
                    break;

                case IP_TOS:
                case IPV6_TCLASS:
                    /* IP_TOS belongs to IPv4 and IPV6_TCLASS to IPv6 */
                    if ((Header->cmsg_type == IPV6_TCLASS) != Ipv6)
                        return STATUS_INVALID_PARAMETER;

                    /* Both ECN bits set is refused */
                    if (!AfdControlInt(Data, DataLength, 0, 255, &Value) || (Value & 3) == 3)
                        return STATUS_INVALID_PARAMETER;

                    SendInfo->Tos = (UCHAR)Value;
                    SendInfo->Fields |= TCPIP_DGRAM_SEND_TOS;
                    break;

                case IP_ECN:
                    if (!AfdControlInt(Data, DataLength, 0, 2, &Value))
                        return STATUS_INVALID_PARAMETER;

                    SendInfo->Ecn = (UCHAR)Value;
                    SendInfo->Fields |= TCPIP_DGRAM_SEND_ECN;
                    break;

                default:
                    return STATUS_INVALID_PARAMETER;
            }
        }
        else if (Header->cmsg_level == IPPROTO_UDP && Header->cmsg_type == UDP_SEND_MSG_SIZE)
        {
            if (DataLength < sizeof(ULONG))
                return STATUS_INVALID_PARAMETER;

            RtlCopyMemory(&SendInfo->SegmentSize, Data, sizeof(ULONG));
            SendInfo->Fields |= TCPIP_DGRAM_SEND_SEGMENT;
        }
        else
        {
            return STATUS_INVALID_PARAMETER;
        }

        Step = WSA_CMSGHDR_ALIGN(Header->cmsg_len);
        if (Step >= Length - Offset)
            break;

        Offset += (ULONG)Step;
    }

    return STATUS_SUCCESS;
}

/**
 * @brief
 * Captures the destination of a message send: the address given with
 * the request, or the peer of a connected socket.
 */
static
NTSTATUS
AfdCaptureSendTarget(
    _In_ PAFD_FCB FCB,
    _In_ PAFD_SEND_MSG_INFO MsgReq,
    _In_ KPROCESSOR_MODE Mode,
    _Out_ PTRANSPORT_ADDRESS *Target)
{
    PTRANSPORT_ADDRESS Copy;
    ULONG Length = MsgReq->RemoteAddressLength;
    NTSTATUS Status = STATUS_SUCCESS;
    UINT Needed;

    *Target = NULL;

    if (!MsgReq->RemoteAddress || Length == 0)
    {
        if (!FCB->RemoteAddress)
            return STATUS_INVALID_PARAMETER;

        Copy = TaCopyTransportAddress(FCB->RemoteAddress);
        if (!Copy)
            return STATUS_NO_MEMORY;

        *Target = Copy;
        return STATUS_SUCCESS;
    }

    if (Length < (ULONG)FIELD_OFFSET(TRANSPORT_ADDRESS, Address[0].Address) || Length > PAGE_SIZE)
        return STATUS_INVALID_PARAMETER;

    Copy = ExAllocatePoolWithTag(NonPagedPool, Length, TAG_AFD_TRANSPORT_ADDRESS);
    if (!Copy)
        return STATUS_NO_MEMORY;

    _SEH2_TRY
    {
        if (Mode != KernelMode)
            ProbeForRead(MsgReq->RemoteAddress, Length, 1);

        RtlCopyMemory(Copy, MsgReq->RemoteAddress, Length);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = STATUS_ACCESS_VIOLATION;
    }
    _SEH2_END;

    if (NT_SUCCESS(Status))
    {
        Needed = TaLengthOfTransportAddressByType(Copy->Address[0].AddressType);
        if (Copy->TAAddressCount < 1 || Needed == 0 || Length < Needed)
            Status = STATUS_INVALID_PARAMETER;
    }

    if (!NT_SUCCESS(Status))
    {
        ExFreePoolWithTag(Copy, TAG_AFD_TRANSPORT_ADDRESS);
        return Status;
    }

    *Target = Copy;
    return STATUS_SUCCESS;
}

/**
 * @brief
 * Copies the control buffer of a send into pool memory.
 */
static
NTSTATUS
AfdCaptureSendControl(
    _In_ PAFD_SEND_MSG_INFO MsgReq,
    _In_ KPROCESSOR_MODE Mode,
    _Outptr_result_maybenull_ PCHAR *Control)
{
    NTSTATUS Status = STATUS_SUCCESS;
    PCHAR Copy;

    *Control = NULL;

    if (!MsgReq->ControlBuffer || MsgReq->ControlLength == 0)
        return STATUS_SUCCESS;

    if (MsgReq->ControlLength > AFD_MAX_SEND_CONTROL)
        return STATUS_INVALID_PARAMETER;

    Copy = ExAllocatePoolWithTag(PagedPool, MsgReq->ControlLength, TAG_AFD_MSG_DATA);
    if (!Copy)
        return STATUS_NO_MEMORY;

    _SEH2_TRY
    {
        if (Mode != KernelMode)
            ProbeForRead(MsgReq->ControlBuffer, MsgReq->ControlLength, 1);

        RtlCopyMemory(Copy, MsgReq->ControlBuffer, MsgReq->ControlLength);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = STATUS_ACCESS_VIOLATION;
    }
    _SEH2_END;

    if (!NT_SUCCESS(Status))
    {
        ExFreePoolWithTag(Copy, TAG_AFD_MSG_DATA);
        return Status;
    }

    *Control = Copy;
    return STATUS_SUCCESS;
}

/**
 * @brief
 * Gathers the locked send buffers into one contiguous datagram payload.
 */
static
NTSTATUS
AfdGatherSendData(
    _In_ PAFD_SEND_MSG_INFO MsgReq,
    _Outptr_ PCHAR *Data,
    _Out_ PULONG DataLength)
{
    PAFD_MAPBUF Map = (PAFD_MAPBUF)(MsgReq->BufferArray + MsgReq->BufferCount);
    ULONG Total = 0, Offset = 0, i;
    PVOID Source;
    PCHAR Buffer;

    *Data = NULL;
    *DataLength = 0;

    for (i = 0; i < MsgReq->BufferCount; i++)
    {
        if (Total + MsgReq->BufferArray[i].len < Total)
            return STATUS_INVALID_PARAMETER;

        Total += MsgReq->BufferArray[i].len;
    }

    Buffer = ExAllocatePoolWithTag(NonPagedPool, Total ? Total : 1, TAG_AFD_MSG_DATA);
    if (!Buffer)
        return STATUS_NO_MEMORY;

    for (i = 0; i < MsgReq->BufferCount; i++)
    {
        if (!Map[i].Mdl)
            continue;

        Source = MmGetSystemAddressForMdlSafe(Map[i].Mdl, NormalPagePriority);
        if (!Source)
        {
            ExFreePoolWithTag(Buffer, TAG_AFD_MSG_DATA);
            return STATUS_INSUFFICIENT_RESOURCES;
        }

        RtlCopyMemory(Buffer + Offset, Source, MsgReq->BufferArray[i].len);
        Offset += MsgReq->BufferArray[i].len;
    }

    *Data = Buffer;
    *DataLength = Offset;
    return STATUS_SUCCESS;
}

/**
 * @brief
 * Handles IOCTL_AFD_SEND_MSG on a datagram socket.
 */
NTSTATUS NTAPI
AfdPacketSocketWriteMsg(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_ PIO_STACK_LOCATION IrpSp)
{
    PAFD_FCB FCB = IrpSp->FileObject->FsContext;
    PAFD_SEND_MSG_INFO MsgReq;
    PTRANSPORT_ADDRESS Target = NULL;
    PTDI_CONNECTION_INFORMATION TargetInfo = NULL;
    TCPIP_DGRAM_SEND_INFO SendInfo;
    PCHAR Control = NULL, Data = NULL;
    ULONG DataLength = 0;
    KPROCESSOR_MODE LockMode;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(DeviceObject);

    if (!SocketAcquireStateLock(FCB))
        return LostSocket(Irp);

    FCB->EventSelectDisabled &= ~AFD_EVENT_SEND;

    if (!(FCB->Flags & AFD_ENDPOINT_CONNECTIONLESS) ||
        (FCB->SharedData.State != SOCKET_STATE_BOUND &&
         FCB->SharedData.State != SOCKET_STATE_CREATED) ||
        IrpSp->Parameters.DeviceIoControl.InputBufferLength < sizeof(*MsgReq))
    {
        return UnlockAndMaybeComplete(FCB, STATUS_INVALID_PARAMETER, Irp, 0);
    }

    if (FCB->SendClosed)
        return UnlockAndMaybeComplete(FCB, STATUS_FILE_CLOSED, Irp, 0);

    MsgReq = LockRequest(Irp, IrpSp, FALSE, &LockMode);
    if (!MsgReq)
        return UnlockAndMaybeComplete(FCB, STATUS_NO_MEMORY, Irp, 0);

    Status = AfdCaptureSendTarget(FCB, MsgReq, Irp->RequestorMode, &Target);
    if (!NT_SUCCESS(Status))
        return UnlockAndMaybeComplete(FCB, Status, Irp, 0);

    Status = AfdCaptureSendControl(MsgReq, Irp->RequestorMode, &Control);
    if (NT_SUCCESS(Status))
    {
        Status = AfdParseSendControl(Control,
                                     Control ? MsgReq->ControlLength : 0,
                                     Target->Address[0].AddressType,
                                     &SendInfo);
    }

    if (Control)
        ExFreePoolWithTag(Control, TAG_AFD_MSG_DATA);

    /* An unbound socket gets a wildcard address first */
    if (NT_SUCCESS(Status) && FCB->SharedData.State == SOCKET_STATE_CREATED)
    {
        if (FCB->LocalAddress)
            ExFreePoolWithTag(FCB->LocalAddress, TAG_AFD_TRANSPORT_ADDRESS);

        FCB->LocalAddress = TaBuildNullTransportAddress(Target->Address[0].AddressType);
        if (FCB->LocalAddress)
            Status = WarmSocketForBind(FCB, AFD_SHARE_WILDCARD);
        else
            Status = STATUS_NO_MEMORY;

        if (NT_SUCCESS(Status))
            FCB->SharedData.State = SOCKET_STATE_BOUND;
    }

    if (!NT_SUCCESS(Status))
    {
        ExFreePoolWithTag(Target, TAG_AFD_TRANSPORT_ADDRESS);
        return UnlockAndMaybeComplete(FCB, Status, Irp, 0);
    }

    MsgReq->BufferArray = LockBuffers(MsgReq->BufferArray,
                                      MsgReq->BufferCount,
                                      NULL, NULL,
                                      FALSE, FALSE, LockMode);
    if (!MsgReq->BufferArray)
    {
        ExFreePoolWithTag(Target, TAG_AFD_TRANSPORT_ADDRESS);
        return UnlockAndMaybeComplete(FCB, STATUS_ACCESS_VIOLATION, Irp, 0);
    }

    Status = AfdGatherSendData(MsgReq, &Data, &DataLength);
    if (NT_SUCCESS(Status))
        Status = TdiBuildConnectionInfo(&TargetInfo, Target);

    ExFreePoolWithTag(Target, TAG_AFD_TRANSPORT_ADDRESS);

    if (!NT_SUCCESS(Status))
    {
        if (Data)
            ExFreePoolWithTag(Data, TAG_AFD_MSG_DATA);

        UnlockBuffers(MsgReq->BufferArray, MsgReq->BufferCount, 0);
        return UnlockAndMaybeComplete(FCB, Status, Irp, 0);
    }

    TargetInfo->Options = &SendInfo;
    TargetInfo->OptionsLength = sizeof(SendInfo);

    FCB->PollState &= ~AFD_EVENT_SEND;

    Status = QueueUserModeIrp(FCB, Irp, FUNCTION_SEND);
    if (Status == STATUS_PENDING)
    {
        Status = TdiSendDatagram(&FCB->SendIrp.InFlightRequest,
                                 FCB->AddressFile.Object,
                                 Data,
                                 DataLength,
                                 TargetInfo,
                                 PacketSocketSendComplete,
                                 FCB);
        if (Status != STATUS_PENDING)
        {
            NT_VERIFY(RemoveHeadList(&FCB->PendingIrpList[FUNCTION_SEND]) == &Irp->Tail.Overlay.ListEntry);
            Irp->IoStatus.Status = Status;
            Irp->IoStatus.Information = NT_SUCCESS(Status) ? DataLength : 0;
            (void)IoSetCancelRoutine(Irp, NULL);
            UnlockBuffers(MsgReq->BufferArray, MsgReq->BufferCount, 0);
            UnlockRequest(Irp, IoGetCurrentIrpStackLocation(Irp));
            IoCompleteRequest(Irp, IO_NETWORK_INCREMENT);
        }
    }

    /* The transport copies the payload and options before the send returns */
    ExFreePoolWithTag(TargetInfo, TAG_AFD_TDI_CONNECTION_INFORMATION);
    ExFreePoolWithTag(Data, TAG_AFD_MSG_DATA);

    SocketStateUnlock(FCB);

    return STATUS_PENDING;
}

/**
 * @brief
 * Handles IOCTL_AFD_FINISH_REQUEST: completes the request with the status
 * and byte count user mode passed in. A pending status is refused.
 */
NTSTATUS NTAPI
AfdFinishRequest(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_ PIO_STACK_LOCATION IrpSp)
{
    PAFD_FINISH_INFO Input = IrpSp->Parameters.DeviceIoControl.Type3InputBuffer;
    AFD_FINISH_INFO Finish;
    NTSTATUS Status = STATUS_SUCCESS;

    UNREFERENCED_PARAMETER(DeviceObject);

    RtlZeroMemory(&Finish, sizeof(Finish));

    if (IrpSp->Parameters.DeviceIoControl.InputBufferLength < sizeof(Finish) || !Input)
    {
        Status = STATUS_INVALID_PARAMETER;
    }
    else
    {
        _SEH2_TRY
        {
            if (Irp->RequestorMode != KernelMode)
                ProbeForRead(Input, sizeof(Finish), sizeof(ULONG));

            RtlCopyMemory(&Finish, Input, sizeof(Finish));
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = STATUS_ACCESS_VIOLATION;
        }
        _SEH2_END;
    }

    if (NT_SUCCESS(Status))
    {
        Status = Finish.Status;
        if (Status == STATUS_PENDING)
            Status = STATUS_INVALID_PARAMETER;
    }

    Irp->IoStatus.Status = Status;
    Irp->IoStatus.Information = NT_ERROR(Status) ? 0 : Finish.Information;
    IoCompleteRequest(Irp, IO_NETWORK_INCREMENT);

    return Status;
}
