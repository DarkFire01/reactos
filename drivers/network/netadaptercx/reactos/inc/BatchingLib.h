/*
 * PROJECT:     ReactOS NetAdapterCx
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Batched buffer operations used by the software offload helpers
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

/*
 * Windows shares this library with the TCP/IP stack. Here it only carries
 * the state the software checksum and segmentation helpers need.
 */

typedef struct _BATCHING_LIB_CONTEXT
{
    ULONG Signature;
    ULONG Reserved;
    PVOID Reserved2[7];
    NPAGED_LOOKASIDE_LIST BufferLookaside;
} BATCHING_LIB_CONTEXT, *PBATCHING_LIB_CONTEXT;

typedef BATCHING_LIB_CONTEXT BATCHING_LIB_CONTEXT_INTERNAL;

typedef struct _BATCHING_BUFFER_CONTEXT
{
    BATCHING_LIB_CONTEXT *Library;
    BOOLEAN DispatchLevel;
    BOOLEAN Reserved;
    PVOID Context;
} BATCHING_BUFFER_CONTEXT, *PBATCHING_BUFFER_CONTEXT;

EXTERN_C_START

VOID
BLInitialize(
    _Out_ BATCHING_LIB_CONTEXT *Context);

VOID
BLUninitialize(
    _Inout_ BATCHING_LIB_CONTEXT *Context);

VOID
BLInitializeBatchOpContext(
    _In_ BATCHING_LIB_CONTEXT *Context,
    _Out_ BATCHING_BUFFER_CONTEXT *BatchContext,
    _In_ BOOLEAN DispatchLevel,
    _In_ BOOLEAN Reserved,
    _In_opt_ PVOID ClientContext);

VOID
BLFlushBatchOpContext(
    _Inout_ BATCHING_BUFFER_CONTEXT *BatchContext);

EXTERN_C_END
