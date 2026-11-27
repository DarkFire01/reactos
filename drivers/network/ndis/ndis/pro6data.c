/*
 * PROJECT:     ReactOS NDIS library
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     NDIS 6 protocol data path, requests and status
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "ndissys.h"

/* The Ethernet header ahead of every frame a protocol sees */
#define PRO6_ETH_HEADER_SIZE    14
#define PRO6_ETH_TYPE_OFFSET    12

/* An NDIS 6 protocol's OID request, carried on its way down by a copy of it */
typedef struct _PRO6_REQUEST
{
    CORE_OID_REQUEST Core;
    PADAPTER_OPEN Open;
    PNDIS_OID_REQUEST Original;
} PRO6_REQUEST, *PPRO6_REQUEST;

/* Send */

/**
 * @brief
 * Sends NET_BUFFER_LISTs on a binding.
 *
 * @param[in] NdisBindingHandle
 * The binding.
 *
 * @param[in] NetBufferLists
 * The chain. Each list comes back through ProtocolSendNetBufferListsComplete.
 *
 * @param[in] PortNumber
 * The NDIS port.
 *
 * @param[in] SendFlags
 * NDIS_SEND_FLAGS_*. NDIS_SEND_FLAGS_CHECK_FOR_LOOPBACK lets the sender see
 * its own frames when they loop back.
 */
_Use_decl_annotations_
VOID
NTAPI
NdisSendNetBufferLists(
    NDIS_HANDLE NdisBindingHandle,
    PNET_BUFFER_LIST NetBufferLists,
    NDIS_PORT_NUMBER PortNumber,
    ULONG SendFlags)
{
    PADAPTER_OPEN Open = NdisBindingHandle;
    PNET_BUFFER_LIST NetBufferList;
    LONG Count = 0;

    for (NetBufferList = NetBufferLists;
         NetBufferList != NULL;
         NetBufferList = NET_BUFFER_LIST_NEXT_NBL(NetBufferList))
    {
        NetBufferList->SourceHandle = Open;
        Count++;
    }

    if (Count == 0)
        return;

    Pro6ReferenceOpen(Open, Count);
    CoreSendNetBufferLists(Open->Adapter, NetBufferLists, PortNumber, SendFlags);
}

/**
 * @brief
 * Hands finished sends back to the NDIS 6 opens that made them.
 *
 * @param[in] Adapter
 * The adapter they went out on.
 *
 * @param[in] NetBufferLists
 * The lists, each carrying its status and the open as its SourceHandle.
 *
 * @param[in] SendCompleteFlags
 * NDIS_SEND_COMPLETE_FLAGS_*.
 */
VOID
NTAPI
Pro6SendComplete(
    _In_ PLOGICAL_ADAPTER Adapter,
    _In_ PNET_BUFFER_LIST NetBufferLists,
    _In_ ULONG SendCompleteFlags)
{
    PNET_BUFFER_LIST NetBufferList = NetBufferLists;
    PNET_BUFFER_LIST Head;
    PNET_BUFFER_LIST Tail;
    PADAPTER_OPEN Open;
    LONG Count;

    UNREFERENCED_PARAMETER(Adapter);

    /* Runs of lists from the same open go back to it together */
    while (NetBufferList != NULL)
    {
        Open = NetBufferList->SourceHandle;
        Head = NetBufferList;
        Tail = NetBufferList;
        Count = 1;

        while (NET_BUFFER_LIST_NEXT_NBL(Tail) != NULL &&
               NET_BUFFER_LIST_NEXT_NBL(Tail)->SourceHandle == Open)
        {
            Tail = NET_BUFFER_LIST_NEXT_NBL(Tail);
            Count++;
        }

        NetBufferList = NET_BUFFER_LIST_NEXT_NBL(Tail);
        NET_BUFFER_LIST_NEXT_NBL(Tail) = NULL;

        Open->Protocol->Chars6.SendNetBufferListsCompleteHandler(Open->ProtocolBindingContext,
                                                                 Head,
                                                                 SendCompleteFlags);
        Pro6DereferenceOpen(Open, Count);
    }
}

/**
 * @brief
 * Asks the miniport to cancel sends that carry a cancel ID.
 *
 * @param[in] NdisBindingHandle
 * The binding.
 *
 * @param[in] CancelId
 * The ID the lists were tagged with.
 */
_Use_decl_annotations_
VOID
NTAPI
NdisCancelSendNetBufferLists(
    NDIS_HANDLE NdisBindingHandle,
    PVOID CancelId)
{
    PLOGICAL_ADAPTER Adapter = ((PADAPTER_OPEN)NdisBindingHandle)->Adapter;
    PMINIPORT_CORE Core = &Adapter->Core;

    if (Core->State == CoreMiniportHalted || Core->Dispatch->CancelSendHandler == NULL)
        return;

    Core->Dispatch->CancelSendHandler(CORE_DISPATCH_CONTEXT(Adapter), CancelId);
}

/* Receive */

/**
 * @brief
 * Takes a reference on every running open of an adapter for one receive.
 * Called at DISPATCH_LEVEL.
 *
 * @param[in] Adapter
 * The adapter.
 *
 * @param[out] Opens
 * The opens.
 *
 * @param[in] MaxOpens
 * Room in Opens.
 *
 * @return
 * How many opens were referenced.
 */
ULONG
NTAPI
Pro6ReferenceReceivers(
    _In_ PLOGICAL_ADAPTER Adapter,
    _Out_writes_to_(MaxOpens, return) PADAPTER_OPEN *Opens,
    _In_ ULONG MaxOpens)
{
    PADAPTER_OPEN Open;
    PLIST_ENTRY Entry;
    ULONG Count = 0;

    KeAcquireSpinLockAtDpcLevel(&Adapter->Core.OpenLock);
    for (Entry = Adapter->Core.OpenList.Flink;
         Entry != &Adapter->Core.OpenList && Count < MaxOpens;
         Entry = Entry->Flink)
    {
        Open = CONTAINING_RECORD(Entry, ADAPTER_OPEN, AdapterLink);
        if (Open->State != OpenStateRunning)
            continue;

        Pro6ReferenceOpen(Open, 1);
        Opens[Count++] = Open;
    }
    KeReleaseSpinLockFromDpcLevel(&Adapter->Core.OpenLock);

    return Count;
}

/**
 * @brief
 * Drops what Pro6ReferenceReceivers took.
 *
 * @param[in] Opens
 * The opens.
 *
 * @param[in] OpenCount
 * How many there are.
 */
VOID
NTAPI
Pro6DereferenceReceivers(
    _In_reads_(OpenCount) PADAPTER_OPEN *Opens,
    _In_ ULONG OpenCount)
{
    ULONG i;

    for (i = 0; i < OpenCount; i++)
        Pro6DereferenceOpen(Opens[i], 1);
}

/**
 * @brief
 * Whether an open's packet filter and frame types take a received frame.
 *
 * @param[in] Open
 * The open.
 *
 * @param[in] NetBufferList
 * The frame.
 *
 * @return
 * TRUE if the open receives it.
 */
BOOLEAN
NTAPI
Pro6WantsFrame(
    _In_ PADAPTER_OPEN Open,
    _In_ PNET_BUFFER_LIST NetBufferList)
{
    PNET_BUFFER NetBuffer = NET_BUFFER_LIST_FIRST_NB(NetBufferList);
    UCHAR Storage[PRO6_ETH_HEADER_SIZE];
    PUCHAR Frame;
    USHORT FrameType;
    ULONG i;

    if (NetBuffer == NULL || NET_BUFFER_DATA_LENGTH(NetBuffer) < sizeof(Storage))
        return FALSE;

    Frame = NdisGetDataBuffer(NetBuffer, sizeof(Storage), Storage, 1, 0);
    if (Frame == NULL)
        return FALSE;

    if (!EthFilterAccepts(&Open->Filter, Open->Adapter->Address.Type.Medium802_3, Frame))
        return FALSE;

    if (Open->FrameTypeCount == 0)
        return TRUE;

    RtlCopyMemory(&FrameType, Frame + PRO6_ETH_TYPE_OFFSET, sizeof(FrameType));
    for (i = 0; i < Open->FrameTypeCount; i++)
    {
        if (Open->FrameTypes[i] == FrameType)
            return TRUE;
    }

    return FALSE;
}

/**
 * @brief
 * Indicates one list the open must copy and not keep.
 *
 * @param[in] Open
 * The open.
 *
 * @param[in] NetBufferList
 * The list. NDIS keeps it.
 *
 * @param[in] PortNumber
 * The NDIS port.
 *
 * @param[in] ReceiveFlags
 * NDIS_RECEIVE_FLAGS_*.
 */
VOID
NTAPI
Pro6IndicateCopyOnly(
    _In_ PADAPTER_OPEN Open,
    _In_ PNET_BUFFER_LIST NetBufferList,
    _In_ NDIS_PORT_NUMBER PortNumber,
    _In_ ULONG ReceiveFlags)
{
    NET_BUFFER_LIST_NEXT_NBL(NetBufferList) = NULL;

    Open->Protocol->Chars6.ReceiveNetBufferListsHandler(Open->ProtocolBindingContext,
                                                        NetBufferList,
                                                        PortNumber,
                                                        1,
                                                        ReceiveFlags | NDIS_RECEIVE_FLAGS_RESOURCES);
}

/**
 * @brief
 * Indicates lists the open owns until it returns them.
 *
 * @param[in] Open
 * The open.
 *
 * @param[in] NetBufferLists
 * The chain.
 *
 * @param[in] PortNumber
 * The NDIS port.
 *
 * @param[in] Count
 * How many lists the chain holds.
 *
 * @param[in] ReceiveFlags
 * NDIS_RECEIVE_FLAGS_*, without NDIS_RECEIVE_FLAGS_RESOURCES.
 */
VOID
NTAPI
Pro6IndicateToKeep(
    _In_ PADAPTER_OPEN Open,
    _In_ PNET_BUFFER_LIST NetBufferLists,
    _In_ NDIS_PORT_NUMBER PortNumber,
    _In_ ULONG Count,
    _In_ ULONG ReceiveFlags)
{
    /* Every list held is a reference, dropped by NdisReturnNetBufferLists */
    Pro6ReferenceOpen(Open, Count);

    Open->Protocol->Chars6.ReceiveNetBufferListsHandler(Open->ProtocolBindingContext,
                                                        NetBufferLists,
                                                        PortNumber,
                                                        Count,
                                                        ReceiveFlags);
}

/**
 * @brief
 * A protocol is done with received lists it owned.
 *
 * @param[in] NdisBindingHandle
 * The binding they were indicated on.
 *
 * @param[in] NetBufferLists
 * The chain.
 *
 * @param[in] ReturnFlags
 * NDIS_RETURN_FLAGS_*.
 */
_Use_decl_annotations_
VOID
NTAPI
NdisReturnNetBufferLists(
    NDIS_HANDLE NdisBindingHandle,
    PNET_BUFFER_LIST NetBufferLists,
    ULONG ReturnFlags)
{
    PADAPTER_OPEN Open = NdisBindingHandle;
    PNET_BUFFER_LIST NetBufferList;
    LONG Count = 0;

    UNREFERENCED_PARAMETER(ReturnFlags);

    for (NetBufferList = NetBufferLists;
         NetBufferList != NULL;
         NetBufferList = NET_BUFFER_LIST_NEXT_NBL(NetBufferList))
    {
        Count++;
    }

    if (Count == 0)
        return;

    CoreReturnNetBufferLists(Open->Adapter, NetBufferLists);
    Pro6DereferenceOpen(Open, Count);
}

/* Status */

/**
 * @brief
 * Indicates a status to the NDIS 6 opens of an adapter, or only to the one
 * it is addressed to.
 *
 * @param[in] Adapter
 * The adapter the status is about.
 *
 * @param[in] StatusIndication
 * The status. A DestinationHandle names the one open to tell.
 */
VOID
NTAPI
Pro6IndicateStatus(
    _In_ PLOGICAL_ADAPTER Adapter,
    _In_ PNDIS_STATUS_INDICATION StatusIndication)
{
    PADAPTER_OPEN Opens[8];
    PADAPTER_OPEN Open;
    PLIST_ENTRY Entry;
    ULONG Count = 0;
    ULONG i;
    KIRQL OldIrql;

    KeAcquireSpinLock(&Adapter->Core.OpenLock, &OldIrql);
    for (Entry = Adapter->Core.OpenList.Flink;
         Entry != &Adapter->Core.OpenList && Count < RTL_NUMBER_OF(Opens);
         Entry = Entry->Flink)
    {
        Open = CONTAINING_RECORD(Entry, ADAPTER_OPEN, AdapterLink);

        if (Open->State == OpenStateOpening || Open->State == OpenStateClosing)
            continue;

        if (StatusIndication->DestinationHandle != NULL && StatusIndication->DestinationHandle != Open)
            continue;

        if (Open->Protocol->Chars6.StatusHandlerEx == NULL)
            continue;

        Pro6ReferenceOpen(Open, 1);
        Opens[Count++] = Open;
    }
    KeReleaseSpinLock(&Adapter->Core.OpenLock, OldIrql);

    for (i = 0; i < Count; i++)
    {
        Opens[i]->Protocol->Chars6.StatusHandlerEx(Opens[i]->ProtocolBindingContext, StatusIndication);
        Pro6DereferenceOpen(Opens[i], 1);
    }
}

/**
 * @brief
 * Tells a binding that just came up the adapter's link and operational
 * state.
 *
 * @param[in] Open
 * The new binding.
 */
VOID
NTAPI
Pro6IndicateInitialState(
    _In_ PADAPTER_OPEN Open)
{
    PLOGICAL_ADAPTER Adapter = Open->Adapter;
    NDIS_STATUS_INDICATION Indication;
    NDIS_LINK_STATE LinkState;
    NDIS_OPER_STATE OperState;
    BOOLEAN Connected;

    RtlCopyMemory(&LinkState, &Adapter->Core.LinkState, sizeof(LinkState));
    LinkState.Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
    LinkState.Header.Revision = NDIS_LINK_STATE_REVISION_1;
    LinkState.Header.Size = NDIS_SIZEOF_LINK_STATE_REVISION_1;
    Connected = (LinkState.MediaConnectState == MediaConnectStateConnected);

    RtlZeroMemory(&Indication, sizeof(Indication));
    Indication.Header.Type = NDIS_OBJECT_TYPE_STATUS_INDICATION;
    Indication.Header.Revision = NDIS_STATUS_INDICATION_REVISION_1;
    Indication.Header.Size = NDIS_SIZEOF_STATUS_INDICATION_REVISION_1;
    Indication.SourceHandle = Adapter;
    Indication.PortNumber = NDIS_DEFAULT_PORT_NUMBER;
    Indication.DestinationHandle = Open;

    Indication.StatusCode = NDIS_STATUS_LINK_STATE;
    Indication.StatusBuffer = &LinkState;
    Indication.StatusBufferSize = sizeof(LinkState);
    Pro6IndicateStatus(Adapter, &Indication);

    RtlZeroMemory(&OperState, sizeof(OperState));
    OperState.Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
    OperState.Header.Revision = NDIS_OPER_STATE_REVISION_1;
    OperState.Header.Size = NDIS_SIZEOF_OPER_STATE_REVISION_1;
    OperState.OperationalStatus = Connected ? NET_IF_OPER_STATUS_UP : NET_IF_OPER_STATUS_DOWN;
    OperState.OperationalStatusFlags = Connected ? 0 : NET_IF_OPER_STATUS_DOWN_NOT_MEDIA_CONNECTED;

    Indication.StatusCode = NDIS_STATUS_OPER_STATUS;
    Indication.StatusBuffer = &OperState;
    Indication.StatusBufferSize = sizeof(OperState);
    Pro6IndicateStatus(Adapter, &Indication);
}

/* Requests */

static
VOID
Pro6FinishRequest(
    _In_ PPRO6_REQUEST Request)
{
    /* The data area holds the buffer pointers and the byte counts the miniport filled in */
    RtlCopyMemory(&Request->Original->DATA, &Request->Core.Request.DATA, sizeof(Request->Original->DATA));
    ExFreePoolWithTag(Request, NDIS_TAG);
}

static
VOID
NTAPI
Pro6RequestComplete(
    _In_ PLOGICAL_ADAPTER Adapter,
    _In_ PCORE_OID_REQUEST CoreRequest,
    _In_ NDIS_STATUS Status)
{
    PPRO6_REQUEST Request = CONTAINING_RECORD(CoreRequest, PRO6_REQUEST, Core);
    PADAPTER_OPEN Open = Request->Open;
    PNDIS_OID_REQUEST Original = Request->Original;

    UNREFERENCED_PARAMETER(Adapter);

    Pro6FinishRequest(Request);

    Open->Protocol->Chars6.OidRequestCompleteHandler(Open->ProtocolBindingContext, Original, Status);
    Pro6DereferenceOpen(Open, 1);
}

static
VOID
NTAPI
Pro6FilterRequestComplete(
    _In_ PVOID Context,
    _In_ NDIS_STATUS Status)
{
    PPRO6_REQUEST Request = Context;

    Pro6RequestComplete(Request->Open->Adapter, &Request->Core, Status);
}

/**
 * @brief
 * Queries or sets something on the adapter of a binding. Packet filter and
 * multicast list requests are the binding's own, everything else reaches the
 * miniport.
 *
 * @param[in] NdisBindingHandle
 * The binding.
 *
 * @param[in] OidRequest
 * The request.
 *
 * @return
 * The request's status, or NDIS_STATUS_PENDING and ProtocolOidRequestComplete
 * follows.
 */
_Use_decl_annotations_
NDIS_STATUS
NTAPI
NdisOidRequest(
    NDIS_HANDLE NdisBindingHandle,
    PNDIS_OID_REQUEST OidRequest)
{
    PADAPTER_OPEN Open = NdisBindingHandle;
    PLOGICAL_ADAPTER Adapter;
    PPRO6_REQUEST Request;
    NDIS_STATUS Status;
    BOOLEAN Handled;
    ULONG Length;

    if (OidRequest->RequestType != NdisRequestQueryInformation &&
        OidRequest->RequestType != NdisRequestSetInformation &&
        OidRequest->RequestType != NdisRequestQueryStatistics &&
        OidRequest->RequestType != NdisRequestMethod)
    {
        return NDIS_STATUS_NOT_SUPPORTED;
    }

    /* A binding that is closing or closed takes no requests */
    if (!Pro6ReferenceHandle(Open))
        return NDIS_STATUS_CLOSING;

    Adapter = Open->Adapter;

    Request = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Request), NDIS_TAG);
    if (Request == NULL)
    {
        Pro6DereferenceOpen(Open, 1);
        return NDIS_STATUS_RESOURCES;
    }

    RtlZeroMemory(Request, sizeof(*Request));
    Request->Open = Open;
    Request->Original = OidRequest;

    Length = max(NDIS_SIZEOF_OID_REQUEST_REVISION_1, min(OidRequest->Header.Size, sizeof(Request->Core.Request)));
    RtlCopyMemory(&Request->Core.Request, OidRequest, Length);
    Request->Core.Completion = Pro6RequestComplete;
    Request->Core.Context = Open;

    Status = EthFilterRequest(Adapter,
                              &Open->Filter,
                              &Request->Core.Request,
                              Pro6FilterRequestComplete,
                              Request,
                              &Handled);
    if (!Handled)
        Status = CoreOidRequest(Adapter, &Request->Core);

    if (Status != NDIS_STATUS_PENDING)
    {
        Pro6FinishRequest(Request);
        Pro6DereferenceOpen(Open, 1);
    }

    return Status;
}

/**
 * @brief
 * Cancels an OID request a binding made and is still waiting on.
 *
 * @param[in] NdisBindingHandle
 * The binding.
 *
 * @param[in] RequestId
 * The RequestId of the request.
 */
_Use_decl_annotations_
VOID
NTAPI
NdisCancelOidRequest(
    NDIS_HANDLE NdisBindingHandle,
    PVOID RequestId)
{
    PADAPTER_OPEN Open = NdisBindingHandle;

    CoreCancelOidRequests(Open->Adapter, Open, RequestId);
}
