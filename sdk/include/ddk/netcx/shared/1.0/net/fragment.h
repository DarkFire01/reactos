/*
 * PROJECT:     ReactOS DDK
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Net fragment descriptor
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#ifndef NETCX_ADAPTER_2
#error include netadaptercx.h
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef struct _NET_FRAGMENT
{
    UINT64 ValidLength : 26;
    UINT64 Capacity : 26;
    UINT64 Offset : 10;
    UINT64 Scratch : 1;
    UINT64 OsReserved_Bounced : 1;
} NET_FRAGMENT;

C_ASSERT(sizeof(NET_FRAGMENT) == 8);

#ifdef __cplusplus
}
#endif
