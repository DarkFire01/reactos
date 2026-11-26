/*
 * PROJECT:     ReactOS DDK
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     NetAdapterCx transmit queue interface
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <netpacketqueue.h>

#ifdef __cplusplus
extern "C" {
#endif

struct _NETTXQUEUE_INIT;
typedef struct _NETTXQUEUE_INIT NETTXQUEUE_INIT;

FORCEINLINE
VOID
NET_TX_QUEUE_CONFIG_INIT_EXECUTION_CONTEXT(
    _Out_ NET_PACKET_QUEUE_CONFIG *Config,
    _In_ NETEXECUTIONCONTEXT ExecutionContext,
    _In_ PFN_PACKET_QUEUE_ADVANCE EvtAdvance)
{
    NET_PACKET_QUEUE_CONFIG_INIT(Config, EvtAdvance, NULL, NULL);
    Config->ExecutionContext = ExecutionContext;
}

typedef
_Must_inspect_result_
_IRQL_requires_max_(PASSIVE_LEVEL)
WDFAPI
NTSTATUS
(NTAPI *PFN_NETTXQUEUECREATE)(
    _In_ PNET_DRIVER_GLOBALS DriverGlobals,
    _Inout_ NETTXQUEUE_INIT *NetTxQueueInit,
    _In_opt_ WDF_OBJECT_ATTRIBUTES *TxQueueAttributes,
    _In_ NET_PACKET_QUEUE_CONFIG *Configuration,
    _Out_ NETPACKETQUEUE *PacketQueue);

_Must_inspect_result_
_IRQL_requires_max_(PASSIVE_LEVEL)
FORCEINLINE
NTSTATUS
NetTxQueueCreate(
    _Inout_ NETTXQUEUE_INIT *NetTxQueueInit,
    _In_opt_ WDF_OBJECT_ATTRIBUTES *TxQueueAttributes,
    _In_ NET_PACKET_QUEUE_CONFIG *Configuration,
    _Out_ NETPACKETQUEUE *PacketQueue)
{
    return ((PFN_NETTXQUEUECREATE)NetFunctions[NetTxQueueCreateTableIndex])(
        NetDriverGlobals, NetTxQueueInit, TxQueueAttributes, Configuration, PacketQueue);
}

typedef
_IRQL_requires_max_(HIGH_LEVEL)
WDFAPI
VOID
(NTAPI *PFN_NETTXQUEUENOTIFYMORECOMPLETEDPACKETSAVAILABLE)(
    _In_ PNET_DRIVER_GLOBALS DriverGlobals,
    _In_ NETPACKETQUEUE PacketQueue);

_IRQL_requires_max_(HIGH_LEVEL)
FORCEINLINE
VOID
NetTxQueueNotifyMoreCompletedPacketsAvailable(
    _In_ NETPACKETQUEUE PacketQueue)
{
    ((PFN_NETTXQUEUENOTIFYMORECOMPLETEDPACKETSAVAILABLE)NetFunctions[NetTxQueueNotifyMoreCompletedPacketsAvailableTableIndex])(
        NetDriverGlobals, PacketQueue);
}

typedef
_IRQL_requires_max_(PASSIVE_LEVEL)
WDFAPI
ULONG
(NTAPI *PFN_NETTXQUEUEINITGETQUEUEID)(
    _In_ PNET_DRIVER_GLOBALS DriverGlobals,
    _In_ NETTXQUEUE_INIT *NetTxQueueInit);

_IRQL_requires_max_(PASSIVE_LEVEL)
FORCEINLINE
ULONG
NetTxQueueInitGetQueueId(
    _In_ NETTXQUEUE_INIT *NetTxQueueInit)
{
    return ((PFN_NETTXQUEUEINITGETQUEUEID)NetFunctions[NetTxQueueInitGetQueueIdTableIndex])(
        NetDriverGlobals, NetTxQueueInit);
}

typedef
_IRQL_requires_max_(PASSIVE_LEVEL)
WDFAPI
const NET_RING_COLLECTION *
(NTAPI *PFN_NETTXQUEUEGETRINGCOLLECTION)(
    _In_ PNET_DRIVER_GLOBALS DriverGlobals,
    _In_ NETPACKETQUEUE PacketQueue);

_IRQL_requires_max_(PASSIVE_LEVEL)
FORCEINLINE
const NET_RING_COLLECTION *
NetTxQueueGetRingCollection(
    _In_ NETPACKETQUEUE PacketQueue)
{
    return ((PFN_NETTXQUEUEGETRINGCOLLECTION)NetFunctions[NetTxQueueGetRingCollectionTableIndex])(
        NetDriverGlobals, PacketQueue);
}

typedef
_IRQL_requires_max_(PASSIVE_LEVEL)
WDFAPI
VOID
(NTAPI *PFN_NETTXQUEUEGETEXTENSION)(
    _In_ PNET_DRIVER_GLOBALS DriverGlobals,
    _In_ NETPACKETQUEUE PacketQueue,
    _In_ CONST NET_EXTENSION_QUERY *Query,
    _Out_ NET_EXTENSION *Extension);

_IRQL_requires_max_(PASSIVE_LEVEL)
FORCEINLINE
VOID
NetTxQueueGetExtension(
    _In_ NETPACKETQUEUE PacketQueue,
    _In_ CONST NET_EXTENSION_QUERY *Query,
    _Out_ NET_EXTENSION *Extension)
{
    ((PFN_NETTXQUEUEGETEXTENSION)NetFunctions[NetTxQueueGetExtensionTableIndex])(
        NetDriverGlobals, PacketQueue, Query, Extension);
}

typedef
_IRQL_requires_max_(PASSIVE_LEVEL)
WDFAPI
UINT8
(NTAPI *PFN_NETTXQUEUEGETDEMUX8021P)(
    _In_ PNET_DRIVER_GLOBALS DriverGlobals,
    _In_ NETPACKETQUEUE Queue);

_IRQL_requires_max_(PASSIVE_LEVEL)
FORCEINLINE
UINT8
NetTxQueueGetDemux8021p(
    _In_ NETPACKETQUEUE Queue)
{
    return ((PFN_NETTXQUEUEGETDEMUX8021P)NetFunctions[NetTxQueueGetDemux8021pTableIndex])(
        NetDriverGlobals, Queue);
}

#ifdef __cplusplus
}
#endif
