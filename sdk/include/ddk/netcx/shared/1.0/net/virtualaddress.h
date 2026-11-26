/*
 * PROJECT:     ReactOS DDK
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Fragment virtual address extension accessor
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <net/virtualaddresstypes.h>

#ifdef __cplusplus
extern "C" {
#endif

FORCEINLINE
NET_FRAGMENT_VIRTUAL_ADDRESS *
NetExtensionGetFragmentVirtualAddress(
    _In_ NET_EXTENSION const *Extension,
    _In_ UINT32 Index)
{
    return (NET_FRAGMENT_VIRTUAL_ADDRESS *)NetExtensionGetData(Extension, Index);
}

FORCEINLINE
void *
NetExtensionGetFragmentVirtualAddressOffset(
    _In_ NET_FRAGMENT const *Fragment,
    _In_ NET_EXTENSION const *Extension,
    _In_ UINT32 Index)
{
    NET_FRAGMENT_VIRTUAL_ADDRESS const *Address =
        NetExtensionGetFragmentVirtualAddress(Extension, Index);

    return (UINT8 *)Address->VirtualAddress + Fragment->Offset;
}

FORCEINLINE
NET_FRAGMENT_WDFMEMORY *
NetExtensionGetFragmentWdfMemory(
    _In_ NET_EXTENSION const *Extension,
    _In_ UINT32 Index)
{
    return (NET_FRAGMENT_WDFMEMORY *)NetExtensionGetData(Extension, Index);
}

#ifdef __cplusplus
}
#endif
