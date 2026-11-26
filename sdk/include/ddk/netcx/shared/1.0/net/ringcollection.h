/*
 * PROJECT:     ReactOS DDK
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Net ring collection
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#ifndef NETCX_ADAPTER_2
#error include netadaptercx.h
#endif

#ifdef __cplusplus
extern "C" {
#endif

struct _NET_RING;
typedef struct _NET_RING NET_RING;

typedef enum _NET_RING_TYPE
{
    NetRingTypePacket,
    NetRingTypeFragment,
    NetRingTypeDataBuffer
} NET_RING_TYPE;

typedef struct _NET_RING_COLLECTION
{
    NET_RING *Rings[NetRingTypeDataBuffer + 1];
} NET_RING_COLLECTION;

FORCEINLINE
NET_RING *
NetRingCollectionGetPacketRing(
    _In_ NET_RING_COLLECTION const *Rings)
{
    return Rings->Rings[NetRingTypePacket];
}

FORCEINLINE
NET_RING *
NetRingCollectionGetFragmentRing(
    _In_ NET_RING_COLLECTION const *Rings)
{
    return Rings->Rings[NetRingTypeFragment];
}

FORCEINLINE
NET_RING *
NetRingCollectionGetFragmentReturnContextRing(
    _In_ NET_RING_COLLECTION const *Rings)
{
    return Rings->Rings[NetRingTypeDataBuffer];
}

typedef union _NET_RING_INDICES
{
    LONG64 AsLONG64;
    struct
    {
        UINT32 Packet;
        UINT32 Fragment;
    } DUMMYSTRUCTNAME;
} NET_RING_INDICES;

C_ASSERT(sizeof(NET_RING_INDICES) == sizeof(LONG64));

#ifdef __cplusplus
}
#endif
