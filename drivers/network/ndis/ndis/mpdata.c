/*
 * PROJECT:     ReactOS NDIS library
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     NET_BUFFER_LIST send and receive through the miniport core
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "ndissys.h"
#include "xlate.h"

/* Packets over NET_BUFFERs, shared by both NDIS 5 edges */

/**
 * @brief
 * Lays an NDIS_PACKET over the MDLs of a NET_BUFFER without copying.
 *
 * The first MDL is advanced past the bytes before the data and the last one
 * is cut short at the end of it. CoreFreeNetBufferPacket puts both back.
 *
 * @param[in] PacketPool
 * A pool with room for the packet state past the protocol reserved area.
 *
 * @param[in] NetBufferList
 * The list the NET_BUFFER belongs to, remembered in the packet.
 *
 * @param[in] NetBuffer
 * The data to describe.
 *
 * @return
 * The packet, or NULL when the pool is empty or the NET_BUFFER has no data.
 */
PNDIS_PACKET
NTAPI
CorePacketFromNetBuffer(
    _In_ NDIS_HANDLE PacketPool,
    _In_ PNET_BUFFER_LIST NetBufferList,
    _In_ PNET_BUFFER NetBuffer)
{
    PCORE_PACKET_STATE State;
    PNDIS_PACKET Packet;
    NDIS_STATUS Status;
    PMDL First;
    PMDL Last;
    ULONG Offset;
    ULONG Remaining;

    First = NET_BUFFER_CURRENT_MDL(NetBuffer);
    Offset = NET_BUFFER_CURRENT_MDL_OFFSET(NetBuffer);
    Remaining = NET_BUFFER_DATA_LENGTH(NetBuffer);

    if (First == NULL || Remaining == 0)
        return NULL;

    NdisAllocatePacket(&Status, &Packet, PacketPool);
    if (Status != NDIS_STATUS_SUCCESS)
        return NULL;

    State = CORE_PACKET_STATE(Packet);
    State->NetBufferList = NetBufferList;
    State->NetBuffer = NetBuffer;
    State->FirstMdlOffset = Offset;

    First->ByteOffset += Offset;
    First->ByteCount -= Offset;
    if (First->MdlFlags & (MDL_MAPPED_TO_SYSTEM_VA | MDL_SOURCE_IS_NONPAGED_POOL))
        First->MappedSystemVa = (PUCHAR)First->MappedSystemVa + Offset;

    /* Find the MDL the data ends in */
    for (Last = First; Last->ByteCount < Remaining && Last->Next != NULL; Last = Last->Next)
        Remaining -= Last->ByteCount;

    State->LastMdl = Last;
    State->LastMdlNext = Last->Next;
    State->LastMdlByteCount = Last->ByteCount;

    Last->ByteCount = min(Last->ByteCount, Remaining);
    Last->Next = NULL;

    Packet->Private.Head = First;
    Packet->Private.Tail = Last;
    Packet->Private.ValidCounts = FALSE;

    return Packet;
}

/**
 * @brief
 * Puts the MDLs under a packet from CorePacketFromNetBuffer back the way they
 * were and frees the packet.
 *
 * @param[in] Packet
 * The packet to release.
 */
VOID
NTAPI
CoreFreeNetBufferPacket(
    _In_ PNDIS_PACKET Packet)
{
    PCORE_PACKET_STATE State = CORE_PACKET_STATE(Packet);
    PMDL First = Packet->Private.Head;

    State->LastMdl->ByteCount = State->LastMdlByteCount;
    State->LastMdl->Next = State->LastMdlNext;

    First->ByteOffset -= State->FirstMdlOffset;
    First->ByteCount += State->FirstMdlOffset;
    if (First->MdlFlags & (MDL_MAPPED_TO_SYSTEM_VA | MDL_SOURCE_IS_NONPAGED_POOL))
        First->MappedSystemVa = (PUCHAR)First->MappedSystemVa - State->FirstMdlOffset;

    Packet->Private.Head = NULL;
    Packet->Private.Tail = NULL;
    NdisFreePacket(Packet);
}

/* Send */

/* Hands finished sends back to whoever made them */
static
VOID
CoreSendsDone(
    _In_ PLOGICAL_ADAPTER Adapter,
    _In_ PNET_BUFFER_LIST NetBufferLists,
    _In_ ULONG SendCompleteFlags)
{
    PNET_BUFFER_LIST NetBufferList;
    PNET_BUFFER_LIST Next;
    PNET_BUFFER_LIST Pro5Head = NULL;
    PNET_BUFFER_LIST Pro6Head = NULL;
    PNET_BUFFER_LIST *Pro5Tail = &Pro5Head;
    PNET_BUFFER_LIST *Pro6Tail = &Pro6Head;

    /* Lists the NDIS 5 shim built come from the send pool, the rest belong to NDIS 6 opens */
    for (NetBufferList = NetBufferLists; NetBufferList != NULL; NetBufferList = Next)
    {
        Next = NET_BUFFER_LIST_NEXT_NBL(NetBufferList);
        NET_BUFFER_LIST_NEXT_NBL(NetBufferList) = NULL;

        if (NetBufferList->NdisPoolHandle == Adapter->Core.SendNblPool)
        {
            *Pro5Tail = NetBufferList;
            Pro5Tail = &NET_BUFFER_LIST_NEXT_NBL(NetBufferList);
        }
        else
        {
            *Pro6Tail = NetBufferList;
            Pro6Tail = &NET_BUFFER_LIST_NEXT_NBL(NetBufferList);
        }
    }

    if (Pro5Head != NULL)
        Pro5SendComplete(Adapter, Pro5Head);

    if (Pro6Head != NULL)
        Pro6SendComplete(Adapter, Pro6Head, SendCompleteFlags);
}

static
VOID
CoreCompleteSendsNow(
    _In_ PLOGICAL_ADAPTER Adapter,
    _In_ PNET_BUFFER_LIST NetBufferLists,
    _In_ NDIS_STATUS Status)
{
    PNET_BUFFER_LIST NetBufferList;

    for (NetBufferList = NetBufferLists;
         NetBufferList != NULL;
         NetBufferList = NET_BUFFER_LIST_NEXT_NBL(NetBufferList))
    {
        NET_BUFFER_LIST_STATUS(NetBufferList) = Status;
    }

    CoreSendsDone(Adapter,
                  NetBufferLists,
                  (KeGetCurrentIrql() == DISPATCH_LEVEL) ? NDIS_SEND_COMPLETE_FLAGS_DISPATCH_LEVEL : 0);
}

/* Loopback */

static
VOID
CoreFreeLoopbackCopy(
    _In_ PNET_BUFFER_LIST Copy)
{
    PMDL Mdl = NET_BUFFER_FIRST_MDL(NET_BUFFER_LIST_FIRST_NB(Copy));
    PVOID Data = MmGetMdlVirtualAddress(Mdl);

    IoFreeMdl(Mdl);
    ExFreePoolWithTag(Data, NDIS_TAG);
    NdisFreeNetBufferList(Copy);
}

/* The protocols get their own copy, so the sender keeps its buffers */
static
PNET_BUFFER_LIST
CoreCopyForLoopback(
    _In_ PLOGICAL_ADAPTER Adapter,
    _In_ PNET_BUFFER NetBuffer,
    _In_opt_ PVOID Sender)
{
    ULONG Length = NET_BUFFER_DATA_LENGTH(NetBuffer);
    PNET_BUFFER_LIST Copy;
    ULONG Copied;
    PVOID Data;
    PMDL Mdl;

    if (Length == 0)
        return NULL;

    Data = ExAllocatePoolWithTag(NonPagedPool, Length, NDIS_TAG);
    if (Data == NULL)
        return NULL;

    Mdl = IoAllocateMdl(Data, Length, FALSE, FALSE, NULL);
    if (Mdl == NULL)
    {
        ExFreePoolWithTag(Data, NDIS_TAG);
        return NULL;
    }
    MmBuildMdlForNonPagedPool(Mdl);

    Copy = NdisAllocateNetBufferAndNetBufferList(Adapter->Core.LoopbackNblPool, 0, 0, Mdl, 0, Length);
    if (Copy == NULL)
    {
        IoFreeMdl(Mdl);
        ExFreePoolWithTag(Data, NDIS_TAG);
        return NULL;
    }

    if (NdisCopyFromNetBufferToNetBuffer(NET_BUFFER_LIST_FIRST_NB(Copy),
                                         0,
                                         Length,
                                         NetBuffer,
                                         0,
                                         &Copied) != NDIS_STATUS_SUCCESS)
    {
        CoreFreeLoopbackCopy(Copy);
        return NULL;
    }

    NET_BUFFER_LIST_NBL_FLAGS(Copy) |= NDIS_NBL_FLAGS_IS_LOOPBACK_PACKET;
    Copy->SourceHandle = Sender;

    return Copy;
}

/*
 * Loops a sent list back up to the protocols whose filters take it, unless the
 * miniport does that itself. Returns TRUE when the frame was only for the
 * adapter itself and the send is already complete.
 */
static
BOOLEAN
CoreLoopback(
    _In_ PLOGICAL_ADAPTER Adapter,
    _In_ PNET_BUFFER_LIST NetBufferList,
    _In_ NDIS_PORT_NUMBER PortNumber,
    _In_ ULONG SendFlags)
{
    PNET_BUFFER_LIST Copies = NULL;
    PNET_BUFFER_LIST *Tail = &Copies;
    PNET_BUFFER_LIST Unheld;
    PNET_BUFFER_LIST Copy;
    PNET_BUFFER NetBuffer;
    UCHAR Storage[ETH_LENGTH_OF_ADDRESS];
    PUCHAR Destination;
    PVOID Sender = NetBufferList->SourceHandle;
    BOOLEAN SenderWantsIt;
    BOOLEAN LoopbackOnly = TRUE;
    BOOLEAN Only;
    KIRQL OldIrql;

    if (!(Adapter->Core.MacOptions & NDIS_MAC_OPTION_NO_LOOPBACK) ||
        Adapter->Core.MediaType != NdisMedium802_3 ||
        NET_BUFFER_LIST_FIRST_NB(NetBufferList) == NULL)
    {
        return FALSE;
    }

    /* An NDIS 5 sender sees its own frames unless it opted out, an NDIS 6 one only when it asks */
    if (NetBufferList->NdisPoolHandle == Adapter->Core.SendNblPool)
        SenderWantsIt = !(NDIS_XLATE_PACKET(NetBufferList)->Private.Flags & NDIS_FLAGS_DONT_LOOPBACK);
    else
        SenderWantsIt = (SendFlags & NDIS_SEND_FLAGS_CHECK_FOR_LOOPBACK) != 0;

    KeRaiseIrql(DISPATCH_LEVEL, &OldIrql);

    /* With nobody else bound and the sender not asking, nothing loops back */
    if (!SenderWantsIt && Pro5CountBindings(Adapter) + (UINT)Adapter->Core.OpenCount <= 1)
    {
        KeLowerIrql(OldIrql);
        return FALSE;
    }

    for (NetBuffer = NET_BUFFER_LIST_FIRST_NB(NetBufferList);
         NetBuffer != NULL;
         NetBuffer = NET_BUFFER_NEXT_NB(NetBuffer))
    {
        Destination = NdisGetDataBuffer(NetBuffer, sizeof(Storage), Storage, 1, 0);
        if (Destination == NULL || !EthFilterLoopback(Adapter, Destination, &Only))
        {
            LoopbackOnly = FALSE;
            continue;
        }

        if (!Only)
            LoopbackOnly = FALSE;

        Copy = CoreCopyForLoopback(Adapter, NetBuffer, Sender);
        if (Copy != NULL)
        {
            *Tail = Copy;
            Tail = &NET_BUFFER_LIST_NEXT_NBL(Copy);
        }
    }

    if (Copies != NULL)
    {
        CoreIndicateReceive(Adapter,
                            Copies,
                            PortNumber,
                            NDIS_RECEIVE_FLAGS_DISPATCH_LEVEL,
                            Sender,
                            SenderWantsIt,
                            &Unheld);
        CoreReturnNetBufferLists(Adapter, Unheld);
    }

    if (LoopbackOnly)
    {
        NET_BUFFER_LIST_STATUS(NetBufferList) = NDIS_STATUS_SUCCESS;
        CoreSendsDone(Adapter, NetBufferList, NDIS_SEND_COMPLETE_FLAGS_DISPATCH_LEVEL);
    }

    KeLowerIrql(OldIrql);
    return LoopbackOnly;
}

/**
 * @brief
 * The one path every send takes on its way to a miniport.
 *
 * @param[in] Adapter
 * The adapter to send on.
 *
 * @param[in] NetBufferLists
 * The chain to send. Each list's SourceHandle says who to complete it to.
 *
 * @param[in] PortNumber
 * The NDIS port.
 *
 * @param[in] SendFlags
 * NDIS_SEND_FLAGS_*.
 */
VOID
NTAPI
CoreSendNetBufferLists(
    _In_ PLOGICAL_ADAPTER Adapter,
    _In_ PNET_BUFFER_LIST NetBufferLists,
    _In_ NDIS_PORT_NUMBER PortNumber,
    _In_ ULONG SendFlags)
{
    PMINIPORT_CORE Core = &Adapter->Core;
    PNET_BUFFER_LIST NetBufferList;
    PNET_BUFFER_LIST Next;
    PNET_BUFFER_LIST Head = NULL;
    PNET_BUFFER_LIST Tail = NULL;
    LONG Count = 0;
    KIRQL OldIrql;

    /* Frames for this adapter itself come out of the chain first */
    for (NetBufferList = NetBufferLists; NetBufferList != NULL; NetBufferList = Next)
    {
        Next = NET_BUFFER_LIST_NEXT_NBL(NetBufferList);
        NET_BUFFER_LIST_NEXT_NBL(NetBufferList) = NULL;

        if (CoreLoopback(Adapter, NetBufferList, PortNumber, SendFlags))
            continue;

        if (Tail == NULL)
            Head = NetBufferList;
        else
            NET_BUFFER_LIST_NEXT_NBL(Tail) = NetBufferList;
        Tail = NetBufferList;
        Count++;
    }

    if (Head == NULL)
        return;

    KeAcquireSpinLock(&Core->Lock, &OldIrql);

    if (Core->State != CoreMiniportRunning)
    {
        KeReleaseSpinLock(&Core->Lock, OldIrql);
        CoreCompleteSendsNow(Adapter, Head, NDIS_STATUS_PAUSED);
        return;
    }

    if (Core->OutstandingSends == 0)
        KeClearEvent(&Core->SendsDrained);
    Core->OutstandingSends += Count;

    KeReleaseSpinLock(&Core->Lock, OldIrql);

    if (KeGetCurrentIrql() == DISPATCH_LEVEL)
        SendFlags |= NDIS_SEND_FLAGS_DISPATCH_LEVEL;
    else
        SendFlags &= ~NDIS_SEND_FLAGS_DISPATCH_LEVEL;

    /* Ethernet sends become 802.11 before a native 802.11 miniport sees them */
    if (NdisDot11Active(Adapter))
    {
        NDIS_DbgPrint(MIN_TRACE, ("DOT11TRACE: TX convert start\n"));
        NdisDot11SendToNative(Adapter, Head);
        NDIS_DbgPrint(MIN_TRACE, ("DOT11TRACE: TX convert done, into miniport\n"));
    }

    Core->Dispatch->SendNetBufferListsHandler(CORE_DISPATCH_CONTEXT(Adapter),
                                              Head,
                                              PortNumber,
                                              SendFlags);

    if (NdisDot11Active(Adapter))
        NDIS_DbgPrint(MIN_TRACE, ("DOT11TRACE: TX miniport returned\n"));
}

/**
 * @brief
 * A miniport hands back NET_BUFFER_LISTs it finished sending.
 *
 * @param[in] MiniportAdapterHandle
 * The adapter that sent them.
 *
 * @param[in] NetBufferList
 * The completed chain, each list carrying its status.
 *
 * @param[in] SendCompleteFlags
 * NDIS_SEND_COMPLETE_FLAGS_*.
 */
_Use_decl_annotations_
VOID
NTAPI
NdisMSendNetBufferListsComplete(
    NDIS_HANDLE MiniportAdapterHandle,
    PNET_BUFFER_LIST NetBufferList,
    ULONG SendCompleteFlags)
{
    PLOGICAL_ADAPTER Adapter = (PLOGICAL_ADAPTER)MiniportAdapterHandle;
    PMINIPORT_CORE Core = &Adapter->Core;
    PNET_BUFFER_LIST Current;
    LONG Count = 0;
    KIRQL OldIrql;

    for (Current = NetBufferList; Current != NULL; Current = NET_BUFFER_LIST_NEXT_NBL(Current))
        Count++;

    if (!(SendCompleteFlags & NDIS_SEND_COMPLETE_FLAGS_DISPATCH_LEVEL))
        KeRaiseIrql(DISPATCH_LEVEL, &OldIrql);

    if (NdisDot11Active(Adapter))
        NDIS_DbgPrint(MIN_TRACE, ("DOT11TRACE: send complete start\n"));
    CoreSendsDone(Adapter, NetBufferList, NDIS_SEND_COMPLETE_FLAGS_DISPATCH_LEVEL);
    if (NdisDot11Active(Adapter))
        NDIS_DbgPrint(MIN_TRACE, ("DOT11TRACE: send complete done\n"));

    KeAcquireSpinLockAtDpcLevel(&Core->Lock);
    Core->OutstandingSends -= Count;
    if (Core->OutstandingSends <= 0)
    {
        Core->OutstandingSends = 0;
        KeSetEvent(&Core->SendsDrained, IO_NO_INCREMENT, FALSE);
    }
    KeReleaseSpinLockFromDpcLevel(&Core->Lock);

    if (!(SendCompleteFlags & NDIS_SEND_COMPLETE_FLAGS_DISPATCH_LEVEL))
        KeLowerIrql(OldIrql);
}

/**
 * @brief
 * Waits until the miniport completed every send it was given.
 *
 * @param[in] Adapter
 * The adapter to drain.
 */
VOID
NTAPI
CoreWaitForSends(
    _In_ PLOGICAL_ADAPTER Adapter)
{
    KeWaitForSingleObject(&Adapter->Core.SendsDrained, Executive, KernelMode, FALSE, NULL);
}

/* Receive */

/* Up to this many NDIS 6 opens of one adapter are told about a receive */
#define CORE_MAX_RECEIVERS 8

static
VOID
CoreReturnToMiniport(
    _In_ PLOGICAL_ADAPTER Adapter,
    _In_opt_ PNET_BUFFER_LIST NetBufferLists)
{
    ULONG ReturnFlags = 0;

    if (NetBufferLists == NULL)
        return;

    if (KeGetCurrentIrql() == DISPATCH_LEVEL)
        ReturnFlags |= NDIS_RETURN_FLAGS_DISPATCH_LEVEL;

    Adapter->Core.Dispatch->ReturnNetBufferListsHandler(CORE_DISPATCH_CONTEXT(Adapter),
                                                        NetBufferLists,
                                                        ReturnFlags);
}

static
VOID
CoreAppend(
    _Inout_ PNET_BUFFER_LIST **Tail,
    _In_ PNET_BUFFER_LIST NetBufferList)
{
    **Tail = NetBufferList;
    *Tail = &NET_BUFFER_LIST_NEXT_NBL(NetBufferList);
}

/**
 * @brief
 * Indicates received lists to every protocol bound to an adapter. Called at
 * DISPATCH_LEVEL.
 *
 * A list exactly one NDIS 6 open takes, with no NDIS 5 protocol bound, goes up
 * for that open to keep. A list more than one protocol takes goes to each NDIS
 * 6 open to copy, then on to the NDIS 5 protocols.
 *
 * @param[in] Adapter
 * The receiving adapter.
 *
 * @param[in] NetBufferLists
 * The chain.
 *
 * @param[in] PortNumber
 * The NDIS port.
 *
 * @param[in] ReceiveFlags
 * NDIS_RECEIVE_FLAGS_*.
 *
 * @param[in] Sender
 * For a loopback, the open or binding that sent the frames.
 *
 * @param[in] SenderWantsLoopback
 * Whether the sender is told about them too.
 *
 * @param[out] Unheld
 * The lists no protocol kept.
 */
VOID
NTAPI
CoreIndicateReceive(
    _In_ PLOGICAL_ADAPTER Adapter,
    _In_ PNET_BUFFER_LIST NetBufferLists,
    _In_ NDIS_PORT_NUMBER PortNumber,
    _In_ ULONG ReceiveFlags,
    _In_opt_ PVOID Sender,
    _In_ BOOLEAN SenderWantsLoopback,
    _Out_ PNET_BUFFER_LIST *Unheld)
{
    PADAPTER_OPEN Opens[CORE_MAX_RECEIVERS];
    PNET_BUFFER_LIST Heads[CORE_MAX_RECEIVERS];
    PNET_BUFFER_LIST *Tails[CORE_MAX_RECEIVERS];
    ULONG Counts[CORE_MAX_RECEIVERS];
    PNET_BUFFER_LIST NetBufferList;
    PNET_BUFFER_LIST Next;
    PNET_BUFFER_LIST Pro5Head = NULL;
    PNET_BUFFER_LIST UnheldHead = NULL;
    PNET_BUFFER_LIST *Pro5Tail = &Pro5Head;
    PNET_BUFFER_LIST *UnheldTail = &UnheldHead;
    PNET_BUFFER_LIST Pro5Unheld;
    BOOLEAN Pro5Bound;
    ULONG OpenCount;
    ULONG Wanted;
    ULONG Taker = 0;
    ULONG Mask;
    ULONG i;

    OpenCount = Pro6ReferenceReceivers(Adapter, Opens, CORE_MAX_RECEIVERS);
    Pro5Bound = (Pro5CountBindings(Adapter) != 0);

    for (i = 0; i < OpenCount; i++)
    {
        Heads[i] = NULL;
        Tails[i] = &Heads[i];
        Counts[i] = 0;
    }

    for (NetBufferList = NetBufferLists; NetBufferList != NULL; NetBufferList = Next)
    {
        Next = NET_BUFFER_LIST_NEXT_NBL(NetBufferList);
        NET_BUFFER_LIST_NEXT_NBL(NetBufferList) = NULL;

        Mask = 0;
        Wanted = 0;
        for (i = 0; i < OpenCount; i++)
        {
            if (Opens[i] == Sender && !SenderWantsLoopback)
                continue;

            if (!Pro6WantsFrame(Opens[i], NetBufferList))
                continue;

            Mask |= (1 << i);
            Taker = i;
            Wanted++;
        }

        if (Wanted == 1 && !Pro5Bound && !(ReceiveFlags & NDIS_RECEIVE_FLAGS_RESOURCES))
        {
            CoreAppend(&Tails[Taker], NetBufferList);
            Counts[Taker]++;
            continue;
        }

        for (i = 0; i < OpenCount; i++)
        {
            if (Mask & (1 << i))
                Pro6IndicateCopyOnly(Opens[i], NetBufferList, PortNumber, ReceiveFlags);
        }

        CoreAppend(Pro5Bound ? &Pro5Tail : &UnheldTail, NetBufferList);
    }

    for (i = 0; i < OpenCount; i++)
    {
        if (Counts[i] != 0)
            Pro6IndicateToKeep(Opens[i], Heads[i], PortNumber, Counts[i], ReceiveFlags);
    }

    if (Pro5Head != NULL)
    {
        Pro5IndicateReceive(Adapter,
                            Pro5Head,
                            ReceiveFlags,
                            SenderWantsLoopback ? NULL : (PADAPTER_BINDING)Sender,
                            &Pro5Unheld);
        if (Pro5Unheld != NULL)
            *UnheldTail = Pro5Unheld;
    }

    Pro6DereferenceReceivers(Opens, OpenCount);

    *Unheld = UnheldHead;
}

/**
 * @brief
 * The one path every received frame takes up from a miniport.
 *
 * @param[in] MiniportAdapterHandle
 * The receiving adapter.
 *
 * @param[in] NetBufferList
 * The received chain.
 *
 * @param[in] PortNumber
 * The NDIS port.
 *
 * @param[in] NumberOfNetBufferLists
 * How many lists the chain holds.
 *
 * @param[in] ReceiveFlags
 * NDIS_RECEIVE_FLAGS_*. With NDIS_RECEIVE_FLAGS_RESOURCES the miniport keeps
 * the chain once this returns and nothing is handed back to it.
 */
_Use_decl_annotations_
VOID
NTAPI
NdisMIndicateReceiveNetBufferLists(
    NDIS_HANDLE MiniportAdapterHandle,
    PNET_BUFFER_LIST NetBufferList,
    NDIS_PORT_NUMBER PortNumber,
    ULONG NumberOfNetBufferLists,
    ULONG ReceiveFlags)
{
    PLOGICAL_ADAPTER Adapter = (PLOGICAL_ADAPTER)MiniportAdapterHandle;
    PNET_BUFFER_LIST Unheld = NULL;
    KIRQL OldIrql = DISPATCH_LEVEL;

    UNREFERENCED_PARAMETER(NumberOfNetBufferLists);

    if (!(ReceiveFlags & NDIS_RECEIVE_FLAGS_DISPATCH_LEVEL))
    {
        KeRaiseIrql(DISPATCH_LEVEL, &OldIrql);
        ReceiveFlags |= NDIS_RECEIVE_FLAGS_DISPATCH_LEVEL;
    }

    if (Adapter->Core.State == CoreMiniportRunning)
    {
        /* Native 802.11 frames become Ethernet before a protocol sees them */
        if (NdisDot11Active(Adapter))
        {
            NDIS_DbgPrint(MIN_TRACE, ("DOT11TRACE: RX convert start\n"));
            NdisDot11ReceiveToEthernet(Adapter, NetBufferList);
            NDIS_DbgPrint(MIN_TRACE, ("DOT11TRACE: RX convert done, into protocols\n"));
        }

        CoreIndicateReceive(Adapter, NetBufferList, PortNumber, ReceiveFlags, NULL, FALSE, &Unheld);
    }
    else
        Unheld = NetBufferList;

    /* Under NDIS_RECEIVE_FLAGS_RESOURCES the lists never left the miniport */
    if (!(ReceiveFlags & NDIS_RECEIVE_FLAGS_RESOURCES))
        CoreReturnToMiniport(Adapter, Unheld);

    if (OldIrql != DISPATCH_LEVEL)
        KeLowerIrql(OldIrql);
}

/**
 * @brief
 * Gives received lists the protocols are done with back to where they came
 * from. Loopback copies are freed, the rest go back to the miniport.
 *
 * @param[in] Adapter
 * The adapter they were received on.
 *
 * @param[in] NetBufferLists
 * The chain, no longer in use above.
 */
VOID
NTAPI
CoreReturnNetBufferLists(
    _In_ PLOGICAL_ADAPTER Adapter,
    _In_opt_ PNET_BUFFER_LIST NetBufferLists)
{
    PNET_BUFFER_LIST NetBufferList;
    PNET_BUFFER_LIST Next;
    PNET_BUFFER_LIST Head = NULL;
    PNET_BUFFER_LIST *Tail = &Head;
    KIRQL OldIrql;

    for (NetBufferList = NetBufferLists; NetBufferList != NULL; NetBufferList = Next)
    {
        Next = NET_BUFFER_LIST_NEXT_NBL(NetBufferList);
        NET_BUFFER_LIST_NEXT_NBL(NetBufferList) = NULL;

        if (NetBufferList->NdisPoolHandle == Adapter->Core.LoopbackNblPool)
            CoreFreeLoopbackCopy(NetBufferList);
        else
            CoreAppend(&Tail, NetBufferList);
    }

    if (Head == NULL)
        return;

    KeRaiseIrql(DISPATCH_LEVEL, &OldIrql);
    CoreReturnToMiniport(Adapter, Head);
    KeLowerIrql(OldIrql);
}

/**
 * @brief
 * Gives a received NET_BUFFER_LIST a protocol held on to back to the miniport.
 *
 * @param[in] Adapter
 * The adapter it was received on.
 *
 * @param[in] NetBufferList
 * The list, no longer in use above.
 */
VOID
NTAPI
CoreReturnNetBufferList(
    _In_ PLOGICAL_ADAPTER Adapter,
    _In_ PNET_BUFFER_LIST NetBufferList)
{
    NET_BUFFER_LIST_NEXT_NBL(NetBufferList) = NULL;
    CoreReturnNetBufferLists(Adapter, NetBufferList);
}
