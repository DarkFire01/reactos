/*
 * PROJECT:     ReactOS NetAdapterCx
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Packet queues the framework creates for its datapath apps
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <NetClientTypes.h>

/* An extension a datapath app wants on a queue or adapter */
typedef struct _NET_CLIENT_EXTENSION
{
    ULONG Size;
    PCWSTR Name;
    ULONG Version;
    ULONG Alignment;
    SIZE_T ExtensionSize;
    NET_EXTENSION_TYPE Type;
} NET_CLIENT_EXTENSION;

typedef struct _NET_CLIENT_QUEUE_CONFIG
{
    ULONG Size;
    ULONG NumberOfPackets;
    ULONG NumberOfFragments;
    NET_CLIENT_EXTENSION const *Extensions;
    SIZE_T NumberOfExtensions;
    NET_CLIENT_QUEUE_TX_DEMUX_PROPERTY DemuxPeerAddressProperty;
    NET_CLIENT_QUEUE_TX_DEMUX_PROPERTY DemuxWmmProperty;
    NET_CLIENT_QUEUE_TX_DEMUX_PROPERTY Demux8021pProperty;
} NET_CLIENT_QUEUE_CONFIG;

FORCEINLINE
VOID
NET_CLIENT_QUEUE_CONFIG_INIT(
    _Out_ NET_CLIENT_QUEUE_CONFIG *QueueConfig,
    _In_ ULONG NumberOfPackets,
    _In_ ULONG NumberOfFragments)
{
    RtlZeroMemory(QueueConfig, sizeof(*QueueConfig));
    QueueConfig->Size = sizeof(*QueueConfig);
    QueueConfig->NumberOfPackets = NumberOfPackets;
    QueueConfig->NumberOfFragments = NumberOfFragments;
}

typedef
VOID
NET_CLIENT_QUEUE_NOTIFY(
    _In_ PVOID Queue);
typedef NET_CLIENT_QUEUE_NOTIFY *PFN_NET_CLIENT_QUEUE_NOTIFY;

typedef
NET_CLIENT_QUEUE_TX_DEMUX_PROPERTY const *
NET_CLIENT_QUEUE_GET_TX_DEMUX_PROPERTY(
    _In_ NET_CLIENT_QUEUE Queue,
    _In_ NET_CLIENT_QUEUE_TX_DEMUX_TYPE Type);
typedef NET_CLIENT_QUEUE_GET_TX_DEMUX_PROPERTY *PFN_NET_CLIENT_QUEUE_GET_TX_DEMUX_PROPERTY;

/* Implemented by the datapath app that owns the queue */
typedef struct _NET_CLIENT_QUEUE_NOTIFY_DISPATCH
{
    ULONG Size;
    PFN_NET_CLIENT_QUEUE_NOTIFY Notify;
    PFN_NET_CLIENT_QUEUE_GET_TX_DEMUX_PROPERTY GetTxDemuxProperty;
} NET_CLIENT_QUEUE_NOTIFY_DISPATCH;

typedef
VOID
NET_CLIENT_QUEUE_OPERATION(
    _In_ NET_CLIENT_QUEUE Queue);
typedef NET_CLIENT_QUEUE_OPERATION *PFN_NET_CLIENT_QUEUE_OPERATION;

typedef
VOID
NET_CLIENT_QUEUE_SET_ARMED(
    _In_ NET_CLIENT_QUEUE Queue,
    _In_ BOOLEAN IsArmed);
typedef NET_CLIENT_QUEUE_SET_ARMED *PFN_NET_CLIENT_QUEUE_SET_ARMED;

typedef
VOID
NET_CLIENT_QUEUE_GET_EXTENSION(
    _In_ NET_CLIENT_QUEUE Queue,
    _In_ NET_CLIENT_EXTENSION const *ExtensionToQuery,
    _Out_ NET_EXTENSION *Extension);
typedef NET_CLIENT_QUEUE_GET_EXTENSION *PFN_NET_CLIENT_QUEUE_GET_EXTENSION;

typedef
NET_RING_COLLECTION const *
NET_CLIENT_QUEUE_GET_RING_COLLECTION(
    _In_ NET_CLIENT_QUEUE Queue);
typedef NET_CLIENT_QUEUE_GET_RING_COLLECTION *PFN_NET_CLIENT_QUEUE_GET_RING_COLLECTION;

/* Implemented by the framework for the client driver queue */
typedef struct _NET_CLIENT_QUEUE_DISPATCH
{
    ULONG Size;
    PFN_NET_CLIENT_QUEUE_OPERATION Start;
    PFN_NET_CLIENT_QUEUE_OPERATION Stop;
    PFN_NET_CLIENT_QUEUE_OPERATION Advance;
    PFN_NET_CLIENT_QUEUE_OPERATION Cancel;
    PFN_NET_CLIENT_QUEUE_SET_ARMED SetArmed;
    PFN_NET_CLIENT_QUEUE_GET_EXTENSION GetExtension;
    PFN_NET_CLIENT_QUEUE_GET_RING_COLLECTION GetNetDatapathDescriptor;
} NET_CLIENT_QUEUE_DISPATCH;
