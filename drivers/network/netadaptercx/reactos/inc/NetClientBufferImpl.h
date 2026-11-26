/*
 * PROJECT:     ReactOS NetAdapterCx
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Buffer pool provider of the framework
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <NetClientBuffer.h>
#include <KMacros.h>

EXTERN_C
PAGEDX
_IRQL_requires_(PASSIVE_LEVEL)
NTSTATUS
NetClientCreateBufferPool(
    _In_ NET_CLIENT_BUFFER_POOL_CONFIG *BufferPoolConfig,
    _Out_ NET_CLIENT_BUFFER_POOL *Pool,
    _Out_ NET_CLIENT_BUFFER_POOL_DISPATCH const **BufferPoolDispatch);
