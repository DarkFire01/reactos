/*
 * PROJECT:     ReactOS NetAdapterCx
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     NDIS declarations the framework uses beyond the tree's NDIS headers
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <ndis.h>
#include <ndiswdf.h>
#include <ndis/nblqueue.h>
#include <ndis/lwminiportapi.h>

typedef NDIS_WDF_PNP_POWER_ACTION NdisWdfPnpPowerAction;

#ifndef NDIS_IF_PHYSICAL_ADDRESS_DEFINED
#define NDIS_IF_PHYSICAL_ADDRESS_DEFINED
typedef IF_PHYSICAL_ADDRESS NDIS_IF_PHYSICAL_ADDRESS, *PNDIS_IF_PHYSICAL_ADDRESS;
#endif

/* Miniport driver flags */
#ifndef NDIS_DRIVER_POWERMGMT_PROXY
#define NDIS_DRIVER_POWERMGMT_PROXY 0x00000008
#endif

/* The driver dispatch table belongs to WDF, same bit as NDIS_WDF_PNP_POWER_HANDLING */
#ifndef NDIS_NETCX_DRIVER
#define NDIS_NETCX_DRIVER 0x00000010
#endif

#ifndef NDIS_WLAN_WAKE_ON_INCOMING_ACTION_FRAME_SUPPORTED
#define NDIS_WLAN_WAKE_ON_INCOMING_ACTION_FRAME_SUPPORTED 0x00000010
#endif

#ifndef NDIS_WLAN_WAKE_ON_CLIENT_DRIVER_DIAGNOSTIC_SUPPORTED
#define NDIS_WLAN_WAKE_ON_CLIENT_DRIVER_DIAGNOSTIC_SUPPORTED 0x00000020
#endif

/* Wake patterns NDIS itself reports for magic packet, EAPOL and filter wakes */
#define NDIS_PM_MAGIC_PATTERN_ID 0x0000fffe
#define NDIS_PM_EAPOL_PATTERN_ID 0x0000fffd
#define NDIS_PM_FILTER_PATTERN_ID 0x0000fffc

/* NDIS_OFFLOAD revisions of NDIS 6.85 and 6.89 */
#ifndef NDIS_OFFLOAD_REVISION_7
#define NDIS_OFFLOAD_REVISION_7 7
#define NDIS_SIZEOF_NDIS_OFFLOAD_REVISION_7 RTL_SIZEOF_THROUGH_FIELD(NDIS_OFFLOAD, UdpSegmentation)
#endif

#ifndef NDIS_OFFLOAD_REVISION_8
#define NDIS_OFFLOAD_REVISION_8 8
#define NDIS_SIZEOF_NDIS_OFFLOAD_REVISION_8 RTL_SIZEOF_THROUGH_FIELD(NDIS_OFFLOAD, UdpRsc)
#endif

/* Counted queue helpers missing from ndis/nblqueue.h */

FORCEINLINE
PNET_BUFFER_LIST
NdisGetNblChainFromNblCountedQueue(
    _In_ NBL_COUNTED_QUEUE const *Queue)
{
    return Queue->Queue.First;
}

/* TailNextPointer is the Next field of the last NBL in the chain */
FORCEINLINE
VOID
NdisAppendNblChainWithTailPointerToNblCountedQueueFast(
    _Inout_ NBL_COUNTED_QUEUE *Queue,
    _In_ PNET_BUFFER_LIST NetBufferListChain,
    _In_ PNET_BUFFER_LIST *TailNextPointer,
    _In_ SIZE_T NumberOfNbls)
{
    *Queue->Queue.Last = NetBufferListChain;
    Queue->Queue.Last = TailNextPointer;
    Queue->NblCount += NumberOfNbls;
}

#ifdef __cplusplus
namespace ndis
{

/* Owning view of an NBL_QUEUE */
struct nbl_queue : NBL_QUEUE
{
    nbl_queue()
    {
        NdisInitializeNblQueue(this);
    }

    nbl_queue(nbl_queue const &) = delete;
    nbl_queue &operator=(nbl_queue const &) = delete;

    bool
    empty(VOID) const
    {
        return First == nullptr;
    }

    VOID
    append_one_nbl(
        _In_ NET_BUFFER_LIST *NetBufferList)
    {
        NdisAppendSingleNblToNblQueue(this, NetBufferList);
    }

    /* Moves every NBL of Source to the end of this queue */
    VOID
    append(
        _Inout_ NBL_QUEUE *Source)
    {
        NdisAppendNblQueueToNblQueueFast(this, Source);
    }

    /* Hands out the whole chain and leaves the queue empty */
    NET_BUFFER_LIST *
    clear(VOID)
    {
        return NdisPopAllFromNblQueue(this);
    }
};

} /* namespace ndis */
#endif

/* RSS processor set of an adapter */

#ifndef NDIS_RSS_PROCESSOR_INFO_REVISION_1

#define NDIS_OBJECT_TYPE_RSS_PROCESSOR_INFO 0xB1
#define NDIS_RSS_PROCESSOR_INFO_REVISION_1 1
#define NDIS_RSS_PROCESSOR_INFO_REVISION_2 2

typedef struct _NDIS_RSS_PROCESSOR
{
    PROCESSOR_NUMBER ProcNum;
    USHORT PreferenceIndex;
    USHORT Reserved;
} NDIS_RSS_PROCESSOR, *PNDIS_RSS_PROCESSOR;

typedef enum _NDIS_RSS_PROFILE
{
    NdisRssProfileClosest = 1,
    NdisRssProfileClosestStatic,
    NdisRssProfileNuma,
    NdisRssProfileNumaStatic,
    NdisRssProfileConservative,
    NdisRssProfileBalanced,
    NdisRssProfileMaximum,
} NDIS_RSS_PROFILE, *PNDIS_RSS_PROFILE;

typedef struct _NDIS_RSS_PROCESSOR_INFO
{
    NDIS_OBJECT_HEADER Header;
    ULONG Flags;
    PROCESSOR_NUMBER RssBaseProcessor;
    ULONG MaxNumRssProcessors;
    USHORT PreferredNumaNode;
    ULONG RssProcessorArrayOffset;
    ULONG RssProcessorCount;
    ULONG RssProcessorEntrySize;
    PROCESSOR_NUMBER RssMaxProcessor;
    NDIS_RSS_PROFILE RssProfile;
} NDIS_RSS_PROCESSOR_INFO, *PNDIS_RSS_PROCESSOR_INFO;

#define NDIS_SIZEOF_RSS_PROCESSOR_INFO_REVISION_1 \
    RTL_SIZEOF_THROUGH_FIELD(NDIS_RSS_PROCESSOR_INFO, RssProcessorEntrySize)

#define NDIS_SIZEOF_RSS_PROCESSOR_INFO_REVISION_2 \
    RTL_SIZEOF_THROUGH_FIELD(NDIS_RSS_PROCESSOR_INFO, RssProfile)

#endif /* NDIS_RSS_PROCESSOR_INFO_REVISION_1 */

/* Implemented in the framework until ndis.sys exports it, see ndisfallback.cpp */
EXTERN_C
_IRQL_requires_max_(DISPATCH_LEVEL)
NDIS_STATUS
NdisGetRssProcessorInformation(
    _In_ NDIS_HANDLE NdisHandle,
    _Out_writes_bytes_to_opt_(*Size, *Size) PNDIS_RSS_PROCESSOR_INFO RssProcessorInfo,
    _Inout_ PSIZE_T Size);

#ifndef NDIS_OFFLOAD_PARAMETERS_UDP_RSC_ENABLED
#define NDIS_OFFLOAD_PARAMETERS_UDP_RSC_NO_CHANGE 0
#define NDIS_OFFLOAD_PARAMETERS_UDP_RSC_DISABLED 1
#define NDIS_OFFLOAD_PARAMETERS_UDP_RSC_ENABLED 2
#endif

#ifdef WDF_DECLARE_CONTEXT_TYPE
/* Stand-in context type NDIS sizes to hold its miniport block in a NETADAPTER */
typedef struct _NDIS_MINIPORT_BLOCK_TYPE
{
    UCHAR Unused;
} NDIS_MINIPORT_BLOCK_TYPE;

WDF_DECLARE_CONTEXT_TYPE(NDIS_MINIPORT_BLOCK_TYPE);
#endif
