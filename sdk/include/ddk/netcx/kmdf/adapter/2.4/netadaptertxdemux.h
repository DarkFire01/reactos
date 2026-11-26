/*
 * PROJECT:     ReactOS DDK
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     NetAdapterCx transmit demultiplexing
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

typedef enum _NET_ADAPTER_TX_DEMUX_TYPE
{
    NetAdapterTxDemuxType8021p = 1
} NET_ADAPTER_TX_DEMUX_TYPE;

typedef struct _NET_ADAPTER_TX_DEMUX
{
    ULONG Size;
    NET_ADAPTER_TX_DEMUX_TYPE Type;
    UINT8 Range;
} NET_ADAPTER_TX_DEMUX;

FORCEINLINE
VOID
NET_ADAPTER_TX_8021P_DEMUX_INIT(
    _Out_ NET_ADAPTER_TX_DEMUX *Demux)
{
    RtlZeroMemory(Demux, sizeof(*Demux));
    Demux->Size = sizeof(*Demux);
    Demux->Type = NetAdapterTxDemuxType8021p;
    Demux->Range = 8;
}

typedef
_IRQL_requires_(PASSIVE_LEVEL)
WDFAPI
VOID
(NTAPI *PFN_NETADAPTERINITADDTXDEMUX)(
    _In_ PNET_DRIVER_GLOBALS DriverGlobals,
    _In_ NETADAPTER_INIT *AdapterInit,
    _In_ CONST NET_ADAPTER_TX_DEMUX *Demux);

_IRQL_requires_(PASSIVE_LEVEL)
FORCEINLINE
VOID
NetAdapterInitAddTxDemux(
    _In_ NETADAPTER_INIT *AdapterInit,
    _In_ CONST NET_ADAPTER_TX_DEMUX *Demux)
{
    ((PFN_NETADAPTERINITADDTXDEMUX)NetFunctions[NetAdapterInitAddTxDemuxTableIndex])(
        NetDriverGlobals, AdapterInit, Demux);
}

#ifdef __cplusplus
}
#endif
