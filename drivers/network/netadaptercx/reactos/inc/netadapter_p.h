/*
 * PROJECT:     ReactOS NetAdapterCx
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Private NetAdapter interface
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

typedef enum _NET_WAKE_REASON_TYPE
{
    NetWakeReasonTypeNone = 0,
    NetWakeReasonTypeBitmapPattern = 1,
    NetWakeReasonTypeMagicPacket = 2,
    NetWakeReasonTypeMediaChange = 3,
    NetWakeReasonTypePacketFilterMatch = 4,
    NetWakeReasonTypeEapolPacket = 5,
    NetWakeReasonTypeNdis = 6,
    NetWakeReasonTypeDevice = 7,
} NET_WAKE_REASON_TYPE;

/* Driver owned receive memory the framework maps for its clients, NETMEMORYCOLLECTION is public from 2.6 */
typedef PVOID NET_MEMORY_ID;

typedef struct _NET_MEMORY_CONFIG
{
    ULONG Size;
    PVOID BufferAddress;
    SIZE_T BufferLength;
} NET_MEMORY_CONFIG;

FORCEINLINE
VOID
NET_MEMORY_CONFIG_INIT(
    _Out_ NET_MEMORY_CONFIG *Config,
    _In_ PVOID BufferAddress,
    _In_ SIZE_T BufferLength)
{
    RtlZeroMemory(Config, sizeof(*Config));
    Config->Size = sizeof(*Config);
    Config->BufferAddress = BufferAddress;
    Config->BufferLength = BufferLength;
}

typedef struct _NET_MEMORY_COLLECTION_CONFIG
{
    ULONG Size;
    SIZE_T BuffersCountHint;
} NET_MEMORY_COLLECTION_CONFIG;

FORCEINLINE
VOID
NET_MEMORY_COLLECTION_CONFIG_INIT(
    _Out_ NET_MEMORY_COLLECTION_CONFIG *Config,
    _In_ SIZE_T BuffersCountHint)
{
    RtlZeroMemory(Config, sizeof(*Config));
    Config->Size = sizeof(*Config);
    Config->BuffersCountHint = BuffersCountHint;
}

/* Software segmentation limits when the NIC reports none */
#define NETCX_GSO_SOFTWARE_FALLBACK_MAX_SIZE 0x10000
#define NETCX_GSO_SOFTWARE_FALLBACK_MIN_SEGMENT_COUNT 2

#define NET_MEMORY_ID_INVALID (static_cast<NET_MEMORY_ID>(nullptr))
