/*
 * PROJECT:     ReactOS DDK
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Receive segment coalescing extension accessor
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <net/rsctypes.h>

#ifdef __cplusplus
extern "C" {
#endif

FORCEINLINE
NET_PACKET_RSC *
NetExtensionGetPacketRsc(
    _In_ NET_EXTENSION const *Extension,
    _In_ UINT32 Index)
{
    return (NET_PACKET_RSC *)NetExtensionGetData(Extension, Index);
}

FORCEINLINE
NET_PACKET_RSC_TIMESTAMP *
NetExtensionGetPacketRscTimestamp(
    _In_ NET_EXTENSION const *Extension,
    _In_ UINT32 Index)
{
    return (NET_PACKET_RSC_TIMESTAMP *)NetExtensionGetData(Extension, Index);
}

#ifdef __cplusplus
}
#endif
