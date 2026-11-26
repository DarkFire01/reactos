/*
 * COPYRIGHT:   See COPYING in the top level directory
 * PROJECT:     ReactOS NDIS library
 * FILE:        ndis/efilter.c
 * PURPOSE:     Ethernet filter functions
 * PROGRAMMERS: Casper S. Hornstrup (chorns@users.sourceforge.net)
 *              Vizzini (vizzini@plasmic.com)
 * REVISIONS:
 *   CSH 01/08-2000 Created
 */

#include "ndissys.h"

BOOLEAN
NTAPI
EthCreateFilter(
    IN  UINT                MaximumMulticastAddresses,
    IN  PUCHAR              AdapterAddress,
    OUT PETH_FILTER         * Filter)
/*
 * FUNCTION: Construct an ethernet filter
 * ARGUMENTS:
 *     MaximumMulticastAddresses: Maximum number of multicast addresses.
 *     AdapterAddress: Current ethernet address of the adapter.
 *     Filter: The created filter on successful return.
 * RETURNS:
 *     TRUE if the filter was created
 *     FALSE otherwise
 * NOTE:
 *     - This function is no longer exported and intentionally doesn't
 *       follow the W2K prototype. It was deprecated since NDIS 4 so it
 *       shouldn't be problem.
 */
{
  PETHI_FILTER NewFilter;

  NewFilter = ExAllocatePool(NonPagedPool, sizeof(ETHI_FILTER));
  if (NewFilter != NULL)
    {
      RtlZeroMemory(NewFilter, sizeof(ETHI_FILTER));
      NewFilter->MaxMulticastAddresses = MaximumMulticastAddresses;
      RtlCopyMemory(NewFilter->AdapterAddress, AdapterAddress, ETH_LENGTH_OF_ADDRESS);

      /* The multicast list the miniport has, merged from every binding */
      if (MaximumMulticastAddresses != 0)
        {
          NewFilter->MCastAddressBuf = ExAllocatePoolWithTag(NonPagedPool,
                                                             MaximumMulticastAddresses * ETH_LENGTH_OF_ADDRESS,
                                                             NDIS_TAG);
          if (NewFilter->MCastAddressBuf == NULL)
            {
              ExFreePool(NewFilter);
              *Filter = NULL;
              return FALSE;
            }
        }

      *Filter = (PETH_FILTER)NewFilter;
      return TRUE;
    }
  else
    {
      NDIS_DbgPrint(MIN_TRACE, ("Insufficient resources\n"));
      *Filter = NULL;
      return FALSE;
    }
}


VOID
EXPORT
EthDeleteFilter(
    IN  PETH_FILTER Filter)
{
    PETHI_FILTER EthFilter = (PETHI_FILTER)Filter;

    if (EthFilter->MCastAddressBuf != NULL)
        ExFreePoolWithTag(EthFilter->MCastAddressBuf, NDIS_TAG);

    ExFreePool(Filter);
}

/* Per binding filtering */

static
BOOLEAN
EthIsBroadcast(
    _In_reads_(ETH_LENGTH_OF_ADDRESS) PUCHAR Address)
{
    UINT i;

    for (i = 0; i < ETH_LENGTH_OF_ADDRESS; i++)
    {
        if (Address[i] != 0xFF)
            return FALSE;
    }

    return TRUE;
}

static
BOOLEAN
EthListHas(
    _In_reads_(Count) UCHAR (*List)[ETH_LENGTH_OF_ADDRESS],
    _In_ ULONG Count,
    _In_reads_(ETH_LENGTH_OF_ADDRESS) PUCHAR Address)
{
    ULONG i;

    for (i = 0; i < Count; i++)
    {
        if (RtlEqualMemory(List[i], Address, ETH_LENGTH_OF_ADDRESS))
            return TRUE;
    }

    return FALSE;
}

/**
 * @brief
 * Whether a binding's own filter takes a frame.
 *
 * @param[in] Filter
 * The binding's filter.
 *
 * @param[in] AdapterAddress
 * The adapter's current address.
 *
 * @param[in] Destination
 * The frame's destination address.
 *
 * @return
 * TRUE if the binding receives the frame.
 */
BOOLEAN
NTAPI
EthFilterAccepts(
    _In_ PCORE_OPEN_FILTER Filter,
    _In_reads_(ETH_LENGTH_OF_ADDRESS) PUCHAR AdapterAddress,
    _In_reads_(ETH_LENGTH_OF_ADDRESS) PUCHAR Destination)
{
    ULONG PacketFilter = Filter->PacketFilter;

    if (PacketFilter == 0)
        return FALSE;

    if (PacketFilter & (NDIS_PACKET_TYPE_PROMISCUOUS | NDIS_PACKET_TYPE_ALL_LOCAL))
        return TRUE;

    if (!(Destination[0] & 1))
    {
        return (PacketFilter & NDIS_PACKET_TYPE_DIRECTED) &&
               RtlEqualMemory(Destination, AdapterAddress, ETH_LENGTH_OF_ADDRESS);
    }

    if (EthIsBroadcast(Destination))
        return (PacketFilter & NDIS_PACKET_TYPE_BROADCAST) != 0;

    if (PacketFilter & NDIS_PACKET_TYPE_ALL_MULTICAST)
        return TRUE;

    return (PacketFilter & NDIS_PACKET_TYPE_MULTICAST) &&
           EthListHas(Filter->Multicast, Filter->MulticastCount, Destination);
}

/**
 * @brief
 * Whether a sent frame comes back up, judged by what the miniport was asked
 * to receive for all bindings together.
 *
 * @param[in] Adapter
 * The adapter the frame is sent on.
 *
 * @param[in] Destination
 * The frame's destination address.
 *
 * @param[out] LoopbackOnly
 * Set when the frame is for the adapter itself and never goes on the wire.
 *
 * @return
 * TRUE if the frame is looped back.
 */
BOOLEAN
NTAPI
EthFilterLoopback(
    _In_ PLOGICAL_ADAPTER Adapter,
    _In_reads_(ETH_LENGTH_OF_ADDRESS) PUCHAR Destination,
    _Out_ PBOOLEAN LoopbackOnly)
{
    PETHI_FILTER EthFilter = (PETHI_FILTER)Adapter->NdisMiniportBlock.EthDB;
    ULONG Combined = (EthFilter != NULL) ? EthFilter->CombinedPacketFilter : 0;

    *LoopbackOnly = FALSE;

    if (!(Destination[0] & 1))
    {
        if (RtlEqualMemory(Destination, Adapter->Address.Type.Medium802_3, ETH_LENGTH_OF_ADDRESS))
        {
            *LoopbackOnly = TRUE;
            return TRUE;
        }

        return (Combined & (NDIS_PACKET_TYPE_PROMISCUOUS | NDIS_PACKET_TYPE_ALL_LOCAL)) != 0;
    }

    if (Combined & (NDIS_PACKET_TYPE_PROMISCUOUS | NDIS_PACKET_TYPE_ALL_LOCAL))
        return TRUE;

    if (EthIsBroadcast(Destination))
        return (Combined & NDIS_PACKET_TYPE_BROADCAST) != 0;

    if (Combined & NDIS_PACKET_TYPE_ALL_MULTICAST)
        return TRUE;

    return (Combined & NDIS_PACKET_TYPE_MULTICAST) && EthFilter != NULL &&
           EthListHas((UCHAR (*)[ETH_LENGTH_OF_ADDRESS])EthFilter->MCastAddressBuf,
                      EthFilter->NumAddresses,
                      Destination);
}

/* Merging the bindings into one miniport filter */

static
VOID
EthMergeFilter(
    _In_ PCORE_OPEN_FILTER Filter,
    _Inout_ PULONG Combined,
    _Inout_updates_(Max) UCHAR (*List)[ETH_LENGTH_OF_ADDRESS],
    _In_ ULONG Max,
    _Inout_ PULONG Count,
    _Inout_ PBOOLEAN Overflow)
{
    ULONG i;

    *Combined |= Filter->PacketFilter;

    for (i = 0; i < Filter->MulticastCount; i++)
    {
        if (EthListHas(List, *Count, Filter->Multicast[i]))
            continue;

        if (*Count >= Max)
        {
            *Overflow = TRUE;
            return;
        }

        RtlCopyMemory(List[(*Count)++], Filter->Multicast[i], ETH_LENGTH_OF_ADDRESS);
    }
}

/* The caller holds the filter lock, at PASSIVE_LEVEL */
static
NDIS_STATUS
EthPushCombined(
    _In_ PLOGICAL_ADAPTER Adapter)
{
    PETHI_FILTER EthFilter = (PETHI_FILTER)Adapter->NdisMiniportBlock.EthDB;
    UCHAR (*List)[ETH_LENGTH_OF_ADDRESS] = NULL;
    PADAPTER_BINDING Binding;
    PADAPTER_OPEN Open;
    PLIST_ENTRY Entry;
    BOOLEAN Overflow = FALSE;
    NDIS_STATUS Status = NDIS_STATUS_SUCCESS;
    ULONG Combined = 0;
    ULONG Count = 0;
    ULONG Max;
    ULONG Done;
    KIRQL OldIrql;

    if (EthFilter == NULL || Adapter->Core.State == CoreMiniportHalted)
        return NDIS_STATUS_SUCCESS;

    Max = EthFilter->MaxMulticastAddresses;
    if (Max != 0)
    {
        List = ExAllocatePoolWithTag(NonPagedPool, Max * ETH_LENGTH_OF_ADDRESS, NDIS_TAG);
        if (List == NULL)
            return NDIS_STATUS_RESOURCES;
    }

    KeAcquireSpinLock(&Adapter->NdisMiniportBlock.Lock, &OldIrql);
    for (Entry = Adapter->ProtocolListHead.Flink; Entry != &Adapter->ProtocolListHead; Entry = Entry->Flink)
    {
        Binding = CONTAINING_RECORD(Entry, ADAPTER_BINDING, AdapterListEntry);
        EthMergeFilter(&Binding->Filter, &Combined, List, Max, &Count, &Overflow);
    }
    KeReleaseSpinLock(&Adapter->NdisMiniportBlock.Lock, OldIrql);

    KeAcquireSpinLock(&Adapter->Core.OpenLock, &OldIrql);
    for (Entry = Adapter->Core.OpenList.Flink; Entry != &Adapter->Core.OpenList; Entry = Entry->Flink)
    {
        Open = CONTAINING_RECORD(Entry, ADAPTER_OPEN, AdapterLink);
        EthMergeFilter(&Open->Filter, &Combined, List, Max, &Count, &Overflow);
    }
    KeReleaseSpinLock(&Adapter->Core.OpenLock, OldIrql);

    if (Overflow)
    {
        Status = NDIS_STATUS_MULTICAST_FULL;
        goto Exit;
    }

    if (Count != EthFilter->NumAddresses ||
        (Count != 0 && !RtlEqualMemory(List, EthFilter->MCastAddressBuf, Count * ETH_LENGTH_OF_ADDRESS)))
    {
        Status = CoreSetInformation(Adapter,
                                    OID_802_3_MULTICAST_LIST,
                                    List,
                                    Count * ETH_LENGTH_OF_ADDRESS,
                                    &Done);
        if (Status != NDIS_STATUS_SUCCESS)
            goto Exit;

        if (Count != 0)
            RtlCopyMemory(EthFilter->MCastAddressBuf, List, Count * ETH_LENGTH_OF_ADDRESS);
        EthFilter->NumAddresses = Count;
    }

    if (Combined != EthFilter->CombinedPacketFilter)
    {
        Status = CoreSetInformation(Adapter,
                                    OID_GEN_CURRENT_PACKET_FILTER,
                                    &Combined,
                                    sizeof(Combined),
                                    &Done);
        if (Status != NDIS_STATUS_SUCCESS)
            goto Exit;

        EthFilter->CombinedPacketFilter = Combined;
    }

Exit:
    if (List != NULL)
        ExFreePoolWithTag(List, NDIS_TAG);

    return Status;
}

static
NDIS_STATUS
EthAnswerQuery(
    _In_ PCORE_OPEN_FILTER Filter,
    _Inout_ PNDIS_OID_REQUEST Request)
{
    PVOID Data;
    ULONG Length;

    if (Request->DATA.QUERY_INFORMATION.Oid == OID_GEN_CURRENT_PACKET_FILTER)
    {
        Data = &Filter->PacketFilter;
        Length = sizeof(Filter->PacketFilter);
    }
    else
    {
        Data = Filter->Multicast;
        Length = Filter->MulticastCount * ETH_LENGTH_OF_ADDRESS;
    }

    if (Request->DATA.QUERY_INFORMATION.InformationBufferLength < Length)
    {
        Request->DATA.QUERY_INFORMATION.BytesNeeded = Length;
        return NDIS_STATUS_INVALID_LENGTH;
    }

    RtlCopyMemory(Request->DATA.QUERY_INFORMATION.InformationBuffer, Data, Length);
    Request->DATA.QUERY_INFORMATION.BytesWritten = Length;
    return NDIS_STATUS_SUCCESS;
}

/* At PASSIVE_LEVEL */
static
NDIS_STATUS
EthApplySet(
    _In_ PLOGICAL_ADAPTER Adapter,
    _Inout_ PCORE_OPEN_FILTER Filter,
    _Inout_ PNDIS_OID_REQUEST Request)
{
    PVOID Buffer = Request->DATA.SET_INFORMATION.InformationBuffer;
    ULONG Length = Request->DATA.SET_INFORMATION.InformationBufferLength;
    CORE_OPEN_FILTER Saved;
    NDIS_STATUS Status;
    ULONG Max;

    KeWaitForSingleObject(&Adapter->Core.FilterLock, Executive, KernelMode, FALSE, NULL);

    RtlCopyMemory(&Saved, Filter, sizeof(Saved));

    if (Request->DATA.SET_INFORMATION.Oid == OID_GEN_CURRENT_PACKET_FILTER)
    {
        if (Length < sizeof(ULONG))
        {
            Request->DATA.SET_INFORMATION.BytesNeeded = sizeof(ULONG);
            Status = NDIS_STATUS_INVALID_LENGTH;
            goto Exit;
        }

        Filter->PacketFilter = *(PULONG)Buffer;
        Request->DATA.SET_INFORMATION.BytesRead = sizeof(ULONG);
    }
    else
    {
        if (Length % ETH_LENGTH_OF_ADDRESS)
        {
            Status = NDIS_STATUS_INVALID_LENGTH;
            goto Exit;
        }

        Max = min(Adapter->Core.MaxMulticastListSize, CORE_MAX_MULTICAST);
        if (Length / ETH_LENGTH_OF_ADDRESS > Max)
        {
            Status = NDIS_STATUS_MULTICAST_FULL;
            goto Exit;
        }

        Filter->MulticastCount = Length / ETH_LENGTH_OF_ADDRESS;
        if (Length != 0)
            RtlCopyMemory(Filter->Multicast, Buffer, Length);
        Request->DATA.SET_INFORMATION.BytesRead = Length;
    }

    Status = EthPushCombined(Adapter);
    if (Status != NDIS_STATUS_SUCCESS)
    {
        /* The binding keeps what it had */
        RtlCopyMemory(Filter, &Saved, sizeof(Saved));
        Request->DATA.SET_INFORMATION.BytesRead = 0;
    }

Exit:
    KeSetEvent(&Adapter->Core.FilterLock, IO_NO_INCREMENT, FALSE);
    return Status;
}

typedef struct _ETH_FILTER_WORK
{
    PIO_WORKITEM WorkItem;
    PLOGICAL_ADAPTER Adapter;
    PCORE_OPEN_FILTER Filter;
    PNDIS_OID_REQUEST Request;
    CORE_FILTER_COMPLETION Completion;
    PVOID Context;
} ETH_FILTER_WORK, *PETH_FILTER_WORK;

static IO_WORKITEM_ROUTINE EthFilterWorker;

static
VOID
NTAPI
EthFilterWorker(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_opt_ PVOID Context)
{
    PETH_FILTER_WORK Work = Context;
    NDIS_STATUS Status;

    UNREFERENCED_PARAMETER(DeviceObject);

    Status = EthApplySet(Work->Adapter, Work->Filter, Work->Request);
    Work->Completion(Work->Context, Status);

    IoFreeWorkItem(Work->WorkItem);
    ExFreePoolWithTag(Work, NDIS_TAG);
}

/**
 * @brief
 * Answers the packet filter and multicast list requests of one binding.
 * Each binding keeps its own, and the miniport gets them all merged.
 *
 * @param[in] Adapter
 * The adapter.
 *
 * @param[in,out] Filter
 * The binding's filter.
 *
 * @param[in,out] Request
 * The request.
 *
 * @param[in] Completion
 * Called when this returns NDIS_STATUS_PENDING and the set is done.
 *
 * @param[in] Context
 * For Completion.
 *
 * @param[out] Handled
 * FALSE when the request is not a filter request and goes on as is.
 *
 * @return
 * The request's status, or NDIS_STATUS_PENDING.
 */
NDIS_STATUS
NTAPI
EthFilterRequest(
    _In_ PLOGICAL_ADAPTER Adapter,
    _Inout_ PCORE_OPEN_FILTER Filter,
    _Inout_ PNDIS_OID_REQUEST Request,
    _In_ CORE_FILTER_COMPLETION Completion,
    _In_opt_ PVOID Context,
    _Out_ PBOOLEAN Handled)
{
    NDIS_OID Oid = Request->DATA.QUERY_INFORMATION.Oid;
    PETH_FILTER_WORK Work;

    *Handled = FALSE;

    if ((Oid != OID_GEN_CURRENT_PACKET_FILTER && Oid != OID_802_3_MULTICAST_LIST) ||
        Adapter->NdisMiniportBlock.EthDB == NULL)
    {
        return NDIS_STATUS_SUCCESS;
    }

    if (Request->RequestType == NdisRequestQueryInformation ||
        Request->RequestType == NdisRequestQueryStatistics)
    {
        *Handled = TRUE;
        return EthAnswerQuery(Filter, Request);
    }

    if (Request->RequestType != NdisRequestSetInformation)
        return NDIS_STATUS_SUCCESS;

    *Handled = TRUE;

    if (KeGetCurrentIrql() == PASSIVE_LEVEL)
        return EthApplySet(Adapter, Filter, Request);

    /* The miniport is told at PASSIVE_LEVEL */
    Work = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Work), NDIS_TAG);
    if (Work == NULL)
        return NDIS_STATUS_RESOURCES;

    Work->WorkItem = IoAllocateWorkItem(Adapter->NdisMiniportBlock.DeviceObject);
    if (Work->WorkItem == NULL)
    {
        ExFreePoolWithTag(Work, NDIS_TAG);
        return NDIS_STATUS_RESOURCES;
    }

    Work->Adapter = Adapter;
    Work->Filter = Filter;
    Work->Request = Request;
    Work->Completion = Completion;
    Work->Context = Context;
    IoQueueWorkItem(Work->WorkItem, EthFilterWorker, DelayedWorkQueue, Work);

    return NDIS_STATUS_PENDING;
}

/**
 * @brief
 * Brings the miniport's filter in line with the bindings after one of them
 * went away.
 *
 * @param[in] Adapter
 * The adapter. The caller is at PASSIVE_LEVEL.
 */
VOID
NTAPI
EthFilterRefresh(
    _In_ PLOGICAL_ADAPTER Adapter)
{
    NDIS_STATUS Status;

    if (KeGetCurrentIrql() != PASSIVE_LEVEL || Adapter->NdisMiniportBlock.EthDB == NULL)
        return;

    KeWaitForSingleObject(&Adapter->Core.FilterLock, Executive, KernelMode, FALSE, NULL);
    Status = EthPushCombined(Adapter);
    KeSetEvent(&Adapter->Core.FilterLock, IO_NO_INCREMENT, FALSE);

    if (Status != NDIS_STATUS_SUCCESS)
        NDIS_DbgPrint(MIN_TRACE, ("Could not update the miniport filter (0x%x).\n", Status));
}


/*
 * @implemented
 */
VOID
EXPORT
EthFilterDprIndicateReceive(
    IN	PETH_FILTER Filter,
    IN	NDIS_HANDLE MacReceiveContext,
    IN	PCHAR       Address,
    IN	PVOID       HeaderBuffer,
    IN	UINT        HeaderBufferSize,
    IN	PVOID       LookaheadBuffer,
    IN	UINT        LookaheadBufferSize,
    IN	UINT        PacketSize)
/*
 * FUNCTION: Receive indication function for Ethernet devices
 * ARGUMENTS:
 *     MiniportAdapter     = Miniport Adapter Handle (PLOGICAL_ADAPTER)
 *     MacReceiveContext   = MAC receive context handle
 *     Address             = Pointer to destination Ethernet address
 *     HeaderBuffer        = Pointer to Ethernet header buffer
 *     HeaderBufferSize    = Size of Ethernet header buffer
 *     LookaheadBuffer     = Pointer to lookahead buffer
 *     LookaheadBufferSize = Size of lookahead buffer
 *     PacketSize          = Total size of received packet
 */
{
    /* Not sure if this is a valid thing to do, but we do arrive here early
     * in the boot process with Filter NULL.  We need to investigate whether
     * this should be handled or not allowed. */
    if( !Filter ) {
        NDIS_DbgPrint(MIN_TRACE, ("Filter is NULL\n"));
        return;
    }
    Mp5IndicateLookahead((PLOGICAL_ADAPTER)((PETHI_FILTER)Filter)->Miniport,
                         MacReceiveContext,
                         HeaderBuffer,
                         HeaderBufferSize,
                         LookaheadBuffer,
                         LookaheadBufferSize,
                         PacketSize);
}


/*
 * @implemented
 */
VOID
EXPORT
EthFilterDprIndicateReceiveComplete(
    IN  PETH_FILTER Filter)
/*
 * FUNCTION: Receive indication complete function for Ethernet devices
 * ARGUMENTS:
 *     Filter = Pointer to Ethernet filter
 */
{
    /* Each lookahead indication already went up complete */
    UNREFERENCED_PARAMETER(Filter);
}

/* EOF */
