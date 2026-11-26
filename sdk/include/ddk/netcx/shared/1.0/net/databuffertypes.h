/*
 * PROJECT:     ReactOS DDK
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Fragment net memory extension types
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

typedef void *NET_MEMORY_ID;

typedef struct _NET_FRAGMENT_NET_MEMORY
{
    NET_MEMORY_ID NetMemoryId;
} NET_FRAGMENT_NET_MEMORY;

C_ASSERT(sizeof(NET_FRAGMENT_NET_MEMORY) == sizeof(NET_MEMORY_ID));

#define NET_FRAGMENT_EXTENSION_NET_MEMORY_NAME L"ms_fragment_netmemory"
#define NET_FRAGMENT_EXTENSION_NET_MEMORY_VERSION_1 1U

#ifdef __cplusplus
}
#endif
