/*
 * COPYRIGHT:   See COPYING in the top level directory
 * PROJECT:     ReactOS TCP/IP protocol driver
 * FILE:        transport/datagram/datagram.c
 * PURPOSE:     Routines for sending and receiving datagrams
 * PROGRAMMERS: Casper S. Hornstrup (chorns@users.sourceforge.net)
 * REVISIONS:
 *   CSH 01/08-2000 Created
 */

#include "precomp.h"

BOOLEAN DGRemoveIRP(
    PADDRESS_FILE AddrFile,
    PIRP Irp)
{
    PLIST_ENTRY ListEntry;
    PDATAGRAM_RECEIVE_REQUEST ReceiveRequest;
    BOOLEAN Found = FALSE;

    TI_DbgPrint(MAX_TRACE, ("Called (Cancel IRP %08x for file %08x).\n",
                            Irp, AddrFile));

    LockObject(AddrFile);

    for( ListEntry = AddrFile->ReceiveQueue.Flink;
         ListEntry != &AddrFile->ReceiveQueue;
         ListEntry = ListEntry->Flink )
    {
        ReceiveRequest = CONTAINING_RECORD
            (ListEntry, DATAGRAM_RECEIVE_REQUEST, ListEntry);

        TI_DbgPrint(MAX_TRACE, ("Request: %08x?\n", ReceiveRequest));

        if (ReceiveRequest->Irp == Irp)
        {
            RemoveEntryList(&ReceiveRequest->ListEntry);
            ExFreePoolWithTag(ReceiveRequest, DATAGRAM_RECV_TAG);
            Found = TRUE;
            break;
        }
    }

    UnlockObject(AddrFile);

    TI_DbgPrint(MAX_TRACE, ("Done.\n"));

    return Found;
}

/**
 * @brief
 * Fills the arrival details of a datagram into the receive options when
 * the receiver supplied a TCPIP_DGRAM_RECEIVE_INFO block there.
 */
static
VOID
DGFillReceiveInfo(
    _In_opt_ PTDI_CONNECTION_INFORMATION ReturnInfo,
    _In_opt_ PIP_INTERFACE Interface,
    _In_ PIP_ADDRESS DstAddress,
    _In_ PIP_PACKET IPPacket)
{
    PTCPIP_DGRAM_RECEIVE_INFO Info;
    PUCHAR Header;
    ULONG Destination;

    if (ReturnInfo == NULL ||
        ReturnInfo->Options == NULL ||
        ReturnInfo->OptionsLength < (LONG)sizeof(*Info))
    {
        return;
    }

    Info = ReturnInfo->Options;
    if (Info->Signature != TCPIP_DGRAM_INFO_SIGNATURE)
        return;

    Header = IPPacket->Header;
    Info->Flags = TCPIP_DGRAM_RECEIVE_VALID;
    Info->InterfaceIndex = (Interface != NULL) ? Interface->Index : 0;
    RtlZeroMemory(Info->LocalAddress, sizeof(Info->LocalAddress));

    if (DstAddress->Type == IP_ADDRESS_V4)
    {
        Info->AddressType = TDI_ADDRESS_TYPE_IP;
        Info->Tos = ((PIPv4_HEADER)Header)->Tos;
        Info->Ttl = ((PIPv4_HEADER)Header)->Ttl;
        RtlCopyMemory(Info->LocalAddress,
                      &DstAddress->Address.IPv4Address,
                      sizeof(DstAddress->Address.IPv4Address));

        Destination = DN2H(DstAddress->Address.IPv4Address);
        if (Destination == 0xFFFFFFFF ||
            (Interface != NULL && AddrIsEqual(&Interface->Broadcast, DstAddress)))
        {
            Info->Flags |= TCPIP_DGRAM_RECEIVE_BROADCAST;
        }
        else if ((Destination & 0xF0000000) == 0xE0000000)
        {
            Info->Flags |= TCPIP_DGRAM_RECEIVE_MULTICAST;
        }
    }
    else
    {
        /* Traffic class straddles the first two bytes, hop limit is byte 7 */
        Info->AddressType = TDI_ADDRESS_TYPE_IP6;
        Info->Tos = (UCHAR)(((Header[0] & 0x0F) << 4) | (Header[1] >> 4));
        Info->Ttl = Header[7];
        RtlCopyMemory(Info->LocalAddress,
                      DstAddress->Address.IPv6Address,
                      sizeof(Info->LocalAddress));

        if (Info->LocalAddress[0] == 0xFF)
            Info->Flags |= TCPIP_DGRAM_RECEIVE_MULTICAST;
    }
}

VOID
DGDeliverData(
    PADDRESS_FILE AddrFile,
    PIP_INTERFACE Interface,
    PIP_ADDRESS SrcAddress,
    PIP_ADDRESS DstAddress,
    USHORT SrcPort,
    USHORT DstPort,
    PIP_PACKET IPPacket,
    UINT DataSize)
/*
 * FUNCTION: Delivers datagram data to a user
 * ARGUMENTS:
 *     AddrFile = Address file to deliver data to
 *     Interface = Interface the packet arrived on
 *     Address  = Remote address the packet came from
 *     IPPacket = Pointer to IP packet to deliver
 *     DataSize = Number of bytes in data area
 *                (incl. IP header for raw IP file objects)
 * NOTES:
 *     If there is a receive request, then we copy the data to the
 *     buffer supplied by the user and complete the receive request.
 *     If no suitable receive request exists, then we call the event
 *     handler if it exists, otherwise we drop the packet.
 */
{
    LONG AddressLength;
    PVOID SourceAddress;
    ULONG BytesTaken;
    NTSTATUS Status;
    PVOID DataBuffer;

    TI_DbgPrint(MIN_TRACE, ("Called.\n"));

    LockObject(AddrFile);

    if (AddrFile->Protocol == IPPROTO_UDP)
    {
        DataBuffer = IPPacket->Data;
    }
    else if (AddrFile->HeaderIncl)
    {
        DataBuffer = IPPacket->Header;
    }
    else
    {
        DataBuffer = IPPacket->Data;
        DataSize -= IPPacket->HeaderSize;
    }

    if (!IsListEmpty(&AddrFile->ReceiveQueue))
    {
        PLIST_ENTRY CurrentEntry;
        PDATAGRAM_RECEIVE_REQUEST Current = NULL;
        PTA_IP_ADDRESS RTAIPAddress;

        TI_DbgPrint(MAX_TRACE, ("There is a receive request.\n"));

        /* Search receive request list to find a match */
        CurrentEntry = AddrFile->ReceiveQueue.Flink;
        while (CurrentEntry != &AddrFile->ReceiveQueue)
        {
            Current = CONTAINING_RECORD(CurrentEntry, DATAGRAM_RECEIVE_REQUEST, ListEntry);
            CurrentEntry = CurrentEntry->Flink;
            if (DstPort == AddrFile->Port &&
               (AddrIsEqual(DstAddress, &AddrFile->Address) ||
                AddrIsUnspecified(&AddrFile->Address) ||
                AddrIsUnspecified(DstAddress)))
            {

                /* Remove the request from the queue */
                RemoveEntryList(&Current->ListEntry);

                TI_DbgPrint(MAX_TRACE, ("Suitable receive request found.\n"));

                TI_DbgPrint(MAX_TRACE,
                           ("Target Buffer: %x, Source Buffer: %x, Size %d\n",
                            Current->Buffer, DataBuffer, DataSize));

                /* Copy the data into buffer provided by the user */
                RtlCopyMemory(Current->Buffer,
                     DataBuffer,
                     MIN(Current->BufferSize, DataSize));

                RTAIPAddress = (PTA_IP_ADDRESS)Current->ReturnInfo->RemoteAddress;
                RTAIPAddress->TAAddressCount = 1;
                RTAIPAddress->Address->AddressType = TDI_ADDRESS_TYPE_IP;
                RTAIPAddress->Address->AddressLength = TDI_ADDRESS_LENGTH_IP;
                RTAIPAddress->Address->Address->sin_port = SrcPort;
                RTAIPAddress->Address->Address->in_addr = SrcAddress->Address.IPv4Address;
                RtlZeroMemory(RTAIPAddress->Address->Address->sin_zero, 8);

                DGFillReceiveInfo(Current->ReturnInfo, Interface, DstAddress, IPPacket);

                TI_DbgPrint(MAX_TRACE, ("(A: %08x) Addr %08x Port %04x\n",
                            RTAIPAddress,
                            SrcAddress->Address.IPv4Address, SrcPort));

                ReferenceObject(AddrFile);
                UnlockObject(AddrFile);

                /* Complete the receive request */
                if (Current->BufferSize < DataSize)
                    Current->Complete(Current->Context, STATUS_BUFFER_OVERFLOW, Current->BufferSize);
                else
                    Current->Complete(Current->Context, STATUS_SUCCESS, DataSize);

                LockObject(AddrFile);
                DereferenceObject(AddrFile);
            }
        }

        UnlockObject(AddrFile);
    }
    else if (AddrFile->RegisteredReceiveDatagramHandler)
    {
        PTDI_IND_RECEIVE_DATAGRAM ReceiveHandler = AddrFile->ReceiveDatagramHandler;
        PVOID HandlerContext = AddrFile->ReceiveDatagramHandlerContext;
        PVOID OptionsData = NULL;
        INT32 OptionsSize = 0;

        TI_DbgPrint(MAX_TRACE, ("Calling receive event handler.\n"));

        if (SrcAddress->Type == IP_ADDRESS_V4)
        {
            AddressLength = sizeof(IPv4_RAW_ADDRESS);
            SourceAddress = &SrcAddress->Address.IPv4Address;
            OptionsSize = IPPacket->HeaderSize - sizeof(IPv4_HEADER);
            if (OptionsSize > 0)
            {
                OptionsData = (PUCHAR)IPPacket->Header + sizeof(IPv4_HEADER);
            }
        }
        else /* (Address->Type == IP_ADDRESS_V6) */
        {
            AddressLength = sizeof(IPv6_RAW_ADDRESS);
            SourceAddress = SrcAddress->Address.IPv6Address;
        }

        ReferenceObject(AddrFile);
        UnlockObject(AddrFile);

        TI_DbgPrint(MIN_TRACE, ("OptionsSize %d DataSize: %u\n", OptionsSize, DataSize));

        Status = (*ReceiveHandler)(HandlerContext,
            AddressLength,
            SourceAddress,
            OptionsSize,
            OptionsData,
            TDI_RECEIVE_ENTIRE_MESSAGE,
            DataSize,
            DataSize,
            &BytesTaken,
            DataBuffer,
            NULL);

        if (STATUS_SUCCESS != Status)
            TI_DbgPrint(MAX_TRACE, ("receive handler signaled failure with Status 0x%x\n", Status));

        DereferenceObject(AddrFile);
    }
    else
    {
        UnlockObject(AddrFile);
        TI_DbgPrint(MAX_TRACE, ("Discarding datagram.\n"));
    }

    TI_DbgPrint(MAX_TRACE, ("Leaving.\n"));
}

/**
 * @brief
 * Returns the send options block of a datagram send, or NULL when the
 * sender did not supply one.
 */
PTCPIP_DGRAM_SEND_INFO
DGGetSendInfo(
    _In_ PTDI_CONNECTION_INFORMATION ConnInfo)
{
    PTCPIP_DGRAM_SEND_INFO Info;

    if (ConnInfo == NULL ||
        ConnInfo->Options == NULL ||
        ConnInfo->OptionsLength < (LONG)sizeof(*Info))
    {
        return NULL;
    }

    Info = ConnInfo->Options;
    if (Info->Signature != TCPIP_DGRAM_INFO_SIGNATURE)
        return NULL;

    return Info;
}

/**
 * @brief
 * Looks up an interface by its index.
 */
static
PIP_INTERFACE
DGFindInterfaceByIndex(
    _In_ ULONG Index)
{
    PIP_INTERFACE Found = NULL;
    KIRQL OldIrql;
    IF_LIST_ITER(CurrentIF);

    TcpipAcquireSpinLock(&InterfaceListLock, &OldIrql);

    ForEachInterface(CurrentIF) {
        if (CurrentIF->Index == Index)
        {
            Found = CurrentIF;
            break;
        }
    } EndFor(CurrentIF);

    TcpipReleaseSpinLock(&InterfaceListLock, OldIrql);

    return Found;
}

/**
 * @brief
 * Picks the source address and next hop of an outgoing datagram, honoring
 * a source address or interface the sender asked for.
 *
 * @return
 * STATUS_INVALID_PARAMETER when the requested source is not a local
 * unicast address or the requested interface does not exist.
 */
NTSTATUS
DGSelectSendRoute(
    _In_ PADDRESS_FILE AddrFile,
    _In_opt_ PTCPIP_DGRAM_SEND_INFO SendInfo,
    _In_ PIP_ADDRESS RemoteAddress,
    _Out_ PIP_ADDRESS LocalAddress,
    _Out_ PNEIGHBOR_CACHE_ENTRY *Neighbor)
{
    PIP_INTERFACE Interface = NULL;
    PNEIGHBOR_CACHE_ENTRY NCE;
    IP_ADDRESS Source;

    *Neighbor = NULL;
    *LocalAddress = AddrFile->Address;

    if (SendInfo != NULL && (SendInfo->Fields & TCPIP_DGRAM_SEND_SOURCE))
    {
        if (SendInfo->AddressType != TDI_ADDRESS_TYPE_IP)
            return STATUS_INVALID_PARAMETER;

        if (SendInfo->InterfaceIndex != 0)
        {
            Interface = DGFindInterfaceByIndex(SendInfo->InterfaceIndex);
            if (Interface == NULL)
                return STATUS_INVALID_PARAMETER;
        }

        RtlZeroMemory(&Source, sizeof(Source));
        Source.Type = IP_ADDRESS_V4;
        RtlCopyMemory(&Source.Address.IPv4Address,
                      SendInfo->SourceAddress,
                      sizeof(Source.Address.IPv4Address));

        if (!AddrIsUnspecified(&Source))
        {
            PIP_INTERFACE Owner = AddrLocateInterface(&Source);

            if (Owner == NULL || !AddrIsEqual(&Owner->Unicast, &Source))
                return STATUS_INVALID_PARAMETER;

            if (Interface != NULL && Interface != Owner)
                return STATUS_INVALID_PARAMETER;

            *LocalAddress = Source;
        }
        else if (Interface != NULL && AddrIsUnspecified(LocalAddress))
        {
            *LocalAddress = Interface->Unicast;
        }
    }

    if (AddrIsUnspecified(LocalAddress))
    {
        /* Unbound sender, use the address of the outgoing interface */
        NCE = RouteGetRouteToDestination(RemoteAddress);
        if (NCE == NULL)
            return STATUS_NETWORK_UNREACHABLE;

        *LocalAddress = NCE->Interface->Unicast;
    }
    else
    {
        NCE = NBLocateNeighbor(LocalAddress, NULL);
        if (NCE == NULL)
            return STATUS_INVALID_PARAMETER;
    }

    *Neighbor = NCE;
    return STATUS_SUCCESS;
}

/**
 * @brief
 * Applies the per-send TTL and TOS overrides to a built IPv4 packet.
 * The header checksum is computed later when the packet is transmitted.
 */
VOID
DGApplySendInfo(
    _In_opt_ PTCPIP_DGRAM_SEND_INFO SendInfo,
    _Inout_ PIP_PACKET Packet)
{
    PIPv4_HEADER Header;

    if (SendInfo == NULL || Packet->Type != IP_ADDRESS_V4)
        return;

    Header = Packet->Header;

    if (SendInfo->Fields & TCPIP_DGRAM_SEND_TTL)
        Header->Ttl = SendInfo->Ttl;

    if (SendInfo->Fields & TCPIP_DGRAM_SEND_TOS)
        Header->Tos = SendInfo->Tos;

    if (SendInfo->Fields & TCPIP_DGRAM_SEND_ECN)
        Header->Tos = (UCHAR)((Header->Tos & ~3) | (SendInfo->Ecn & 3));
}

VOID DGReceiveComplete(PVOID Context, NTSTATUS Status, ULONG Count) {
    PDATAGRAM_RECEIVE_REQUEST ReceiveRequest =
	(PDATAGRAM_RECEIVE_REQUEST)Context;
    TI_DbgPrint(MAX_TRACE,("Called (%08x:%08x)\n", Status, Count));
    ReceiveRequest->UserComplete( ReceiveRequest->UserContext, Status, Count );
    ExFreePoolWithTag( ReceiveRequest, DATAGRAM_RECV_TAG );
    TI_DbgPrint(MAX_TRACE,("Done\n"));
}

NTSTATUS DGReceiveDatagram(
    PADDRESS_FILE AddrFile,
    PTDI_CONNECTION_INFORMATION ConnInfo,
    PCHAR BufferData,
    ULONG ReceiveLength,
    ULONG ReceiveFlags,
    PTDI_CONNECTION_INFORMATION ReturnInfo,
    PULONG BytesReceived,
    PDATAGRAM_COMPLETION_ROUTINE Complete,
    PVOID Context,
    PIRP Irp)
/*
 * FUNCTION: Attempts to receive an DG datagram from a remote address
 * ARGUMENTS:
 *     Request       = Pointer to TDI request
 *     ConnInfo      = Pointer to connection information
 *     Buffer        = Pointer to NDIS buffer chain to store received data
 *     ReceiveLength = Maximum size to use of buffer, 0 if all can be used
 *     ReceiveFlags  = Receive flags (None, Normal, Peek)
 *     ReturnInfo    = Pointer to structure for return information
 *     BytesReceive  = Pointer to structure for number of bytes received
 * RETURNS:
 *     Status of operation
 * NOTES:
 *     This is the high level interface for receiving DG datagrams
 */
{
    NTSTATUS Status;
    PDATAGRAM_RECEIVE_REQUEST ReceiveRequest;

    TI_DbgPrint(MAX_TRACE, ("Called.\n"));

    LockObject(AddrFile);

    ReceiveRequest = ExAllocatePoolWithTag(NonPagedPool, sizeof(DATAGRAM_RECEIVE_REQUEST),
                                           DATAGRAM_RECV_TAG);
    if (ReceiveRequest)
    {
	/* Initialize a receive request */

	/* Extract the remote address filter from the request (if any) */
	if ((ConnInfo->RemoteAddressLength != 0) &&
	    (ConnInfo->RemoteAddress))
        {
	    Status = AddrGetAddress(ConnInfo->RemoteAddress,
				    &ReceiveRequest->RemoteAddress,
				    &ReceiveRequest->RemotePort);
	    if (!NT_SUCCESS(Status))
            {
		ExFreePoolWithTag(ReceiveRequest, DATAGRAM_RECV_TAG);
	        UnlockObject(AddrFile);
		return Status;
            }
	}
	else
        {
	    ReceiveRequest->RemotePort = 0;
	    AddrInitIPv4(&ReceiveRequest->RemoteAddress, 0);
        }

	IoMarkIrpPending(Irp);

	ReceiveRequest->ReturnInfo = ReturnInfo;
	ReceiveRequest->Buffer = BufferData;
	ReceiveRequest->BufferSize = ReceiveLength;
	ReceiveRequest->UserComplete = Complete;
	ReceiveRequest->UserContext = Context;
	ReceiveRequest->Complete =
		(PDATAGRAM_COMPLETION_ROUTINE)DGReceiveComplete;
	ReceiveRequest->Context = ReceiveRequest;
        ReceiveRequest->AddressFile = AddrFile;
        ReceiveRequest->Irp = Irp;

	/* Queue receive request */
	InsertTailList(&AddrFile->ReceiveQueue, &ReceiveRequest->ListEntry);

	TI_DbgPrint(MAX_TRACE, ("Leaving (pending %08x).\n", ReceiveRequest));

	UnlockObject(AddrFile);

	return STATUS_PENDING;
    }
    else
    {
	UnlockObject(AddrFile);
        Status = STATUS_INSUFFICIENT_RESOURCES;
    }

    TI_DbgPrint(MAX_TRACE, ("Leaving with errors (0x%X).\n", Status));

    return Status;
}
