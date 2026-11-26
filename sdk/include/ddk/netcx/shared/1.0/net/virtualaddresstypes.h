/*
 * PROJECT:     ReactOS DDK
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Fragment virtual address extension types
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

typedef struct _NET_FRAGMENT_VIRTUAL_ADDRESS
{
    void *VirtualAddress;
} NET_FRAGMENT_VIRTUAL_ADDRESS;

#ifndef WDFAPI
DECLARE_HANDLE(WDFMEMORY);
#endif

typedef struct _NET_FRAGMENT_WDFMEMORY
{
    WDFMEMORY WdfMemory;
} NET_FRAGMENT_WDFMEMORY;

C_ASSERT(sizeof(NET_FRAGMENT_VIRTUAL_ADDRESS) == sizeof(void *));

#define NET_FRAGMENT_EXTENSION_VIRTUAL_ADDRESS_NAME L"ms_fragment_virtualaddress"
#define NET_FRAGMENT_EXTENSION_VIRTUAL_ADDRESS_VERSION_1 1U

#define NET_FRAGMENT_EXTENSION_WDFMEMORY_NAME L"ms_fragment_wdfmemory"
#define NET_FRAGMENT_EXTENSION_WDFMEMORY_VERSION_1 1U

#ifdef __cplusplus
}
#endif
