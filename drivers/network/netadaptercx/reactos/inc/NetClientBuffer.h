/*
 * PROJECT:     ReactOS NetAdapterCx
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Buffer pools the framework hands to its datapath apps
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <NetClientTypes.h>

/* Where one pool buffer lives in each address space */
typedef struct _NET_DATA_HEADER
{
    ULONG64 LogicalAddress;
    PVOID KmVirtualAddress;
    PVOID UmVirtualAddress;
    PMDL Mdl;
    ULONG Index;
} NET_DATA_HEADER;

typedef enum _NET_CLIENT_BUFFER_POOL_FLAGS
{
    NET_CLIENT_BUFFER_POOL_FLAGS_NONE = 0x0,
    NET_CLIENT_BUFFER_POOL_FLAGS_SERIALIZATION = 0x1,
} NET_CLIENT_BUFFER_POOL_FLAGS;

typedef struct _NET_CLIENT_BUFFER_POOL_CONFIG
{
    NET_CLIENT_MEMORY_CONSTRAINTS *MemoryConstraints;
    SIZE_T BufferCount;
    SIZE_T BufferSize;
    SIZE_T BufferAlignmentOffset;
    SIZE_T BufferAlignment;
    ULONG PreferredNode;
    NET_CLIENT_BUFFER_POOL_FLAGS Flag;
    PEPROCESS Process;
} NET_CLIENT_BUFFER_POOL_CONFIG;

typedef
VOID
(*ENUMERATE_CALLBACK)(
    _In_ PVOID Context,
    _In_ NET_DATA_HEADER * const DataHeader);

typedef
VOID
NET_CLIENT_DESTROY_BUFFER_POOL(
    _In_ NET_CLIENT_BUFFER_POOL Pool);
typedef NET_CLIENT_DESTROY_BUFFER_POOL *PFN_NET_CLIENT_DESTROY_BUFFER_POOL;

typedef
VOID
NET_CLIENT_ENUMERATE_BUFFERS(
    _In_ NET_CLIENT_BUFFER_POOL Pool,
    _In_ ENUMERATE_CALLBACK Callback,
    _In_ PVOID Context);
typedef NET_CLIENT_ENUMERATE_BUFFERS *PFN_NET_CLIENT_ENUMERATE_BUFFERS;

typedef
NTSTATUS
NET_CLIENT_ALLOCATE_BUFFER(
    _In_ NET_CLIENT_BUFFER_POOL Pool,
    _Out_ SIZE_T *Index,
    _Out_ NET_DATA_HEADER *DataHeader,
    _Out_ SIZE_T *DataOffset);
typedef NET_CLIENT_ALLOCATE_BUFFER *PFN_NET_CLIENT_ALLOCATE_BUFFER;

typedef
VOID
NET_CLIENT_FREE_BUFFERS(
    _In_ NET_CLIENT_BUFFER_POOL Pool,
    _Inout_updates_(NumberOfBuffers) SIZE_T *Buffers,
    _In_ ULONG NumberOfBuffers);
typedef NET_CLIENT_FREE_BUFFERS *PFN_NET_CLIENT_FREE_BUFFERS;

typedef struct _NET_CLIENT_BUFFER_POOL_DISPATCH
{
    ULONG Size;
    PFN_NET_CLIENT_DESTROY_BUFFER_POOL NetClientDestroyBufferPool;
    PFN_NET_CLIENT_ENUMERATE_BUFFERS NetClientEnumerateBuffers;
    PFN_NET_CLIENT_ALLOCATE_BUFFER NetClientAllocateBuffer;
    PFN_NET_CLIENT_FREE_BUFFERS NetClientFreeBuffers;
} NET_CLIENT_BUFFER_POOL_DISPATCH;

typedef
NTSTATUS
NET_CLIENT_CREATE_BUFFER_POOL(
    _In_ NET_CLIENT_BUFFER_POOL_CONFIG *Config,
    _Out_ NET_CLIENT_BUFFER_POOL *Pool,
    _Out_ NET_CLIENT_BUFFER_POOL_DISPATCH const **Dispatch);
typedef NET_CLIENT_CREATE_BUFFER_POOL *PFN_NET_CLIENT_CREATE_BUFFER_POOL;
