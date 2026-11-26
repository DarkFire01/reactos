/*
 * PROJECT:     ReactOS NetAdapterCx
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Software receive segment coalescing
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#define RSCLIB_FLAG_ALLOW_DEFERRED_CHECKSUM 0x00000001
#define RSCLIB_FLAG_SKIP_TCP 0x00000002
#define RSCLIB_FLAG_SKIP_UDP 0x00000004

typedef struct _RSCLIB_STATS
{
    USHORT CoalescedSegments;
    USHORT GeneratedSCUs;
    ULONG CoalescedTransportPayloadBytes;
} RSCLIB_STATS, *PRSCLIB_STATS;

typedef struct _RSCLIB_SERIAL_COALESCING_CONTEXT
{
    void const *Cookie;
    NET_BUFFER_LIST *Pending;
    RSCLIB_STATS Stats;
} RSCLIB_SERIAL_COALESCING_CONTEXT, *PRSCLIB_SERIAL_COALESCING_CONTEXT;

VOID
RSCLIBInitializeContext(
    _In_ void const *Cookie,
    _Out_ RSCLIB_SERIAL_COALESCING_CONTEXT *Context);

/* Takes one received NBL and appends what is ready to the output chain */
VOID
RSCLIBCoalesceNBL(
    _Inout_ RSCLIB_SERIAL_COALESCING_CONTEXT *Context,
    _In_ UCHAR IpHeaderOffset,
    _In_ ULONG Flags,
    _In_ ULONG Reserved,
    _In_ NET_BUFFER_LIST *NetBufferList,
    _Inout_ NET_BUFFER_LIST ***TailOfNblChain,
    _Inout_ ULONG *NumberOfNbls);

VOID
RSCLIBFlushContext(
    _Inout_ RSCLIB_SERIAL_COALESCING_CONTEXT *Context,
    _Inout_ NET_BUFFER_LIST ***TailOfNblChain,
    _Inout_ ULONG *NumberOfNbls);

VOID
RSCLIBReadAndResetStats(
    _Inout_ RSCLIB_SERIAL_COALESCING_CONTEXT *Context,
    _Out_ RSCLIB_STATS *Stats);

BOOLEAN
RscLibExUtilMatchCoalescedNBLCookie(
    _In_ NET_BUFFER_LIST const *NetBufferList,
    _In_ void const *Cookie);

VOID
RscLibExUncoalesceNBL(
    _In_ NET_BUFFER_LIST *NetBufferList,
    _In_ void const *Cookie,
    _Inout_ NET_BUFFER_LIST **OutputNblChainTail,
    _Out_ ULONG *NumberOfNbls);
