/*
 * PROJECT:     ReactOS DDK
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Generic segmentation offload extension accessor
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <net/gsotypes.h>

#ifdef __cplusplus
extern "C" {
#endif

FORCEINLINE
NET_PACKET_GSO *
NetExtensionGetPacketGso(
    _In_ NET_EXTENSION const *Extension,
    _In_ UINT32 Index)
{
    return (NET_PACKET_GSO *)NetExtensionGetData(Extension, Index);
}

#ifdef __cplusplus
}
#endif
