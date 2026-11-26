/*
 * PROJECT:     ReactOS DDK
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Packet and fragment extension descriptor
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#ifndef NETCX_ADAPTER_2
#error include netadaptercx.h
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef enum _NET_EXTENSION_TYPE
{
    NetExtensionTypePacket = 1,
    NetExtensionTypeFragment,
    NetExtensionTypeBuffer
} NET_EXTENSION_TYPE;

typedef struct _NET_EXTENSION
{
    void *Reserved[4];
    union
    {
        BOOLEAN Enabled;
        void *Reserved1;
    } DUMMYUNIONNAME;
} NET_EXTENSION;

#ifdef _WIN64
C_ASSERT(sizeof(NET_EXTENSION) == 40);
#else
C_ASSERT(sizeof(NET_EXTENSION) == 20);
#endif

FORCEINLINE
void *
NetExtensionGetData(
    _In_ NET_EXTENSION const *Extension,
    _In_ UINT32 Index)
{
    return (void *)((unsigned char *)(Extension->Reserved[0]) + (SIZE_T)Extension->Reserved[1] * Index);
}

#ifdef __cplusplus
}
#endif
