/*
 * PROJECT:     ReactOS NetAdapterCx
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Types shared by the adapter object and its datapath apps
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/*
 * The "net client" interface only connects pieces linked into this driver,
 * so its layouts are private. They follow the 2.6 framework anyway.
 */

#pragma once

#include <net/ring.h>
#include <net/ringcollection.h>
#include <net/extension.h>
#include <net/fragment.h>
#include <net/returncontexttypes.h>

DECLARE_HANDLE(NET_CLIENT_ADAPTER);
DECLARE_HANDLE(NET_CLIENT_QUEUE);
DECLARE_HANDLE(NET_CLIENT_BUFFER_POOL);
DECLARE_HANDLE(NET_CLIENT_MAPPING_CAPABILITIES);

typedef enum NET_CLIENT_TRI_STATE
{
    NET_CLIENT_TRI_STATE_FALSE = 0,
    NET_CLIENT_TRI_STATE_TRUE = 1,
    NET_CLIENT_TRI_STATE_DEFAULT = 2,
} NET_CLIENT_TRI_STATE;

typedef union _NET_CLIENT_EUI48_ADDRESS
{
    UINT8 Value[6];
} NET_CLIENT_EUI48_ADDRESS;

typedef enum NET_CLIENT_QUEUE_TX_DEMUX_TYPE
{
    TxDemuxType8021p = 1,
    TxDemuxTypeWmmInfo = 2,
    TxDemuxTypePeerAddress = 3,
} NET_CLIENT_QUEUE_TX_DEMUX_TYPE;

typedef enum NET_CLIENT_ADAPTER_TX_DEMUX_TYPE
{
    NetClientAdapterTxDemuxType8021p = 0,
} NET_CLIENT_ADAPTER_TX_DEMUX_TYPE;

typedef struct _NET_CLIENT_QUEUE_TX_DEMUX_PROPERTY
{
    NET_CLIENT_QUEUE_TX_DEMUX_TYPE Type;
    SIZE_T Value;
    union
    {
        UINT8 UserPriority;
        UINT8 WmmInfo;
        NET_CLIENT_EUI48_ADDRESS PeerAddress;
    } Property;
} NET_CLIENT_QUEUE_TX_DEMUX_PROPERTY;

typedef struct _NET_CLIENT_ADAPTER_TX_DEMUX
{
    ULONG Size;
    NET_CLIENT_ADAPTER_TX_DEMUX_TYPE Type;
    UINT8 Range;
} NET_CLIENT_ADAPTER_TX_DEMUX;

typedef struct _NET_CLIENT_ADAPTER_TX_DEMUX_CONFIGURATION
{
    ULONG Size;
    NET_CLIENT_ADAPTER_TX_DEMUX const *Demux;
    SIZE_T Count;
} NET_CLIENT_ADAPTER_TX_DEMUX_CONFIGURATION;

typedef enum _NET_CLIENT_MEMORY_MAPPING_REQUIREMENT
{
    NET_CLIENT_MEMORY_MAPPING_REQUIREMENT_NONE = 0,
    NET_CLIENT_MEMORY_MAPPING_REQUIREMENT_DMA_MAPPED = 1,
} NET_CLIENT_MEMORY_MAPPING_REQUIREMENT;

typedef enum _NET_CLIENT_MEMORY_MANAGEMENT_MODE
{
    NET_CLIENT_MEMORY_MANAGEMENT_MODE_DRIVER = 0,
    NET_CLIENT_MEMORY_MANAGEMENT_MODE_OS_ALLOCATE_AND_ATTACH = 1,
    NET_CLIENT_MEMORY_MANAGEMENT_MODE_DRIVER_V2 = 2,
} NET_CLIENT_MEMORY_MANAGEMENT_MODE;

typedef struct _NET_CLIENT_MEMORY_CONSTRAINTS
{
    NET_CLIENT_MEMORY_MAPPING_REQUIREMENT MappingRequirement;
    SIZE_T AlignmentRequirement;

    struct DMA
    {
        PVOID DmaAdapter;
        PVOID PhysicalDeviceObject;
        PHYSICAL_ADDRESS MaximumPhysicalAddress;
        NET_CLIENT_TRI_STATE CacheEnabled;
        ULONG PreferredNode;
    } Dma;
} NET_CLIENT_MEMORY_CONSTRAINTS;

/* Offload capability exchange */

typedef enum _NET_CLIENT_ADAPTER_OFFLOAD_LAYER3_FLAGS
{
    NetClientAdapterOffloadLayer3FlagIPv4NoOptions = 0x1,
    NetClientAdapterOffloadLayer3FlagIPv4WithOptions = 0x2,
    NetClientAdapterOffloadLayer3FlagIPv6NoExtensions = 0x4,
    NetClientAdapterOffloadLayer3FlagIPv6WithExtensions = 0x8,
} NET_CLIENT_ADAPTER_OFFLOAD_LAYER3_FLAGS;

DEFINE_ENUM_FLAG_OPERATORS(NET_CLIENT_ADAPTER_OFFLOAD_LAYER3_FLAGS);

typedef enum _NET_CLIENT_ADAPTER_OFFLOAD_LAYER4_FLAGS
{
    NetClientAdapterOffloadLayer4FlagTcpNoOptions = 0x1,
    NetClientAdapterOffloadLayer4FlagTcpWithOptions = 0x2,
    NetClientAdapterOffloadLayer4FlagUdp = 0x4,
} NET_CLIENT_ADAPTER_OFFLOAD_LAYER4_FLAGS;

DEFINE_ENUM_FLAG_OPERATORS(NET_CLIENT_ADAPTER_OFFLOAD_LAYER4_FLAGS);

typedef enum _NET_CLIENT_ADAPTER_OFFLOAD_IEEE8021Q_TAG_FLAGS
{
    NetClientAdapterOffloadIeee8021PriorityTaggingFlag = 0x1,
    NetClientAdapterOffloadIeee8021VlanTaggingFlag = 0x2,
} NET_CLIENT_ADAPTER_OFFLOAD_IEEE8021Q_TAG_FLAGS;

DEFINE_ENUM_FLAG_OPERATORS(NET_CLIENT_ADAPTER_OFFLOAD_IEEE8021Q_TAG_FLAGS);

typedef struct _NET_CLIENT_OFFLOAD_CHECKSUM_CAPABILITIES
{
    ULONG Size;
    BOOLEAN IPv4;
    BOOLEAN Tcp;
    BOOLEAN Udp;
} NET_CLIENT_OFFLOAD_CHECKSUM_CAPABILITIES;

typedef struct _NET_CLIENT_OFFLOAD_TX_CHECKSUM_CAPABILITIES
{
    ULONG Size;
    NET_CLIENT_ADAPTER_OFFLOAD_LAYER3_FLAGS Layer3Flags;
    NET_CLIENT_ADAPTER_OFFLOAD_LAYER4_FLAGS Layer4Flags;
    USHORT Layer3HeaderOffsetLimit;
    USHORT Layer4HeaderOffsetLimit;
} NET_CLIENT_OFFLOAD_TX_CHECKSUM_CAPABILITIES;

typedef struct _NET_CLIENT_OFFLOAD_GSO_CAPABILITIES
{
    ULONG Size;
    NET_CLIENT_ADAPTER_OFFLOAD_LAYER3_FLAGS Layer3Flags;
    NET_CLIENT_ADAPTER_OFFLOAD_LAYER4_FLAGS Layer4Flags;
    USHORT Layer4HeaderOffsetLimit;
    SIZE_T MaximumOffloadSize;
    SIZE_T MinimumSegmentCount;
} NET_CLIENT_OFFLOAD_GSO_CAPABILITIES;

typedef struct _NET_CLIENT_OFFLOAD_RSC_CAPABILITIES
{
    ULONG Size;
    BOOLEAN IPv4;
    BOOLEAN IPv6;
    BOOLEAN Udp;
    BOOLEAN TcpTimestampOption;
} NET_CLIENT_OFFLOAD_RSC_CAPABILITIES;

typedef struct _NET_CLIENT_OFFLOAD_IEEE8021Q_TAG_CAPABILITIES
{
    ULONG Size;
    NET_CLIENT_ADAPTER_OFFLOAD_IEEE8021Q_TAG_FLAGS Flags;
} NET_CLIENT_OFFLOAD_IEEE8021Q_TAG_CAPABILITIES;

/* Receive side scaling */

typedef enum _NET_CLIENT_ADAPTER_RECEIVE_SCALING_HASH_TYPE
{
    NetClientAdapterReceiveScalingHashTypeNone = 0x0,
    NetClientAdapterReceiveScalingHashTypeToeplitz = 0x1,
} NET_CLIENT_ADAPTER_RECEIVE_SCALING_HASH_TYPE;

DEFINE_ENUM_FLAG_OPERATORS(NET_CLIENT_ADAPTER_RECEIVE_SCALING_HASH_TYPE);

typedef enum _NET_CLIENT_ADAPTER_RECEIVE_SCALING_PROTOCOL_TYPE
{
    NetClientAdapterReceiveScalingProtocolTypeNone = 0x0,
    NetClientAdapterReceiveScalingProtocolTypeIPv4 = 0x1,
    NetClientAdapterReceiveScalingProtocolTypeIPv4Options = 0x2,
    NetClientAdapterReceiveScalingProtocolTypeIPv6 = 0x4,
    NetClientAdapterReceiveScalingProtocolTypeIPv6Extensions = 0x8,
    NetClientAdapterReceiveScalingProtocolTypeTcp = 0x10,
    NetClientAdapterReceiveScalingProtocolTypeUdp = 0x20,
} NET_CLIENT_ADAPTER_RECEIVE_SCALING_PROTOCOL_TYPE;

DEFINE_ENUM_FLAG_OPERATORS(NET_CLIENT_ADAPTER_RECEIVE_SCALING_PROTOCOL_TYPE);

typedef struct _NET_CLIENT_ADAPTER_RECEIVE_SCALING_CAPABILITIES
{
    SIZE_T NumberOfIndirectionQueues;
    SIZE_T NumberOfIndirectionTableEntries;
} NET_CLIENT_ADAPTER_RECEIVE_SCALING_CAPABILITIES;

typedef struct _NET_CLIENT_RECEIVE_SCALING_INDIRECTION_ENTRY
{
    NET_CLIENT_QUEUE Queue;
    NTSTATUS Status;
    ULONG Index;
} NET_CLIENT_RECEIVE_SCALING_INDIRECTION_ENTRY;

typedef struct _NET_CLIENT_RECEIVE_SCALING_INDIRECTION_ENTRIES
{
    NET_CLIENT_RECEIVE_SCALING_INDIRECTION_ENTRY *Entries;
    SIZE_T Length;
} NET_CLIENT_RECEIVE_SCALING_INDIRECTION_ENTRIES;

typedef struct _NET_CLIENT_RECEIVE_SCALING_HASH_SECRET_KEY
{
    UINT8 const *Key;
    SIZE_T Length;
} NET_CLIENT_RECEIVE_SCALING_HASH_SECRET_KEY;

typedef struct _NET_CLIENT_RECEIVE_SCALING_HASH_INFO
{
    ULONG Size;
    NET_CLIENT_ADAPTER_RECEIVE_SCALING_HASH_TYPE HashType;
    NET_CLIENT_ADAPTER_RECEIVE_SCALING_PROTOCOL_TYPE ProtocolType;
} NET_CLIENT_RECEIVE_SCALING_HASH_INFO;
