/*
 * PROJECT:     ReactOS DDK
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Fragment net memory extension accessor
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <net/databuffertypes.h>
#include <net/ring.h>

#ifdef __cplusplus
extern "C" {
#endif

FORCEINLINE
NET_FRAGMENT_NET_MEMORY *
NetExtensionGetFragmentNetMemory(
    _In_ NET_EXTENSION const *Extension,
    _In_ UINT32 Index)
{
    return (NET_FRAGMENT_NET_MEMORY *)NetExtensionGetData(Extension, Index);
}

#ifdef __cplusplus
}
#endif
