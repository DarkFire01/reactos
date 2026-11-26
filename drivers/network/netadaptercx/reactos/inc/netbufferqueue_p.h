/*
 * PROJECT:     ReactOS NetAdapterCx
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Net buffer queue interface
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

typedef
_Function_class_(EVT_NET_BUFFER_QUEUE_POST_AND_DRAIN)
_IRQL_requires_same_
_IRQL_requires_max_(DISPATCH_LEVEL)
VOID
NTAPI
EVT_NET_BUFFER_QUEUE_POST_AND_DRAIN(
    _In_ NETBUFFERQUEUE BufferQueue);
typedef EVT_NET_BUFFER_QUEUE_POST_AND_DRAIN *PFN_NET_BUFFER_QUEUE_POST_AND_DRAIN;

typedef
_Function_class_(EVT_NET_BUFFER_QUEUE_RETURN_BUFFERS)
_IRQL_requires_same_
_IRQL_requires_max_(DISPATCH_LEVEL)
VOID
NTAPI
EVT_NET_BUFFER_QUEUE_RETURN_BUFFERS(
    _In_ NETBUFFERQUEUE BufferQueue);
typedef EVT_NET_BUFFER_QUEUE_RETURN_BUFFERS *PFN_NET_BUFFER_QUEUE_RETURN_BUFFERS;

typedef
_Function_class_(EVT_NET_BUFFER_QUEUE_CANCEL)
_IRQL_requires_same_
_IRQL_requires_(PASSIVE_LEVEL)
VOID
NTAPI
EVT_NET_BUFFER_QUEUE_CANCEL(
    _In_ NETBUFFERQUEUE BufferQueue);
typedef EVT_NET_BUFFER_QUEUE_CANCEL *PFN_NET_BUFFER_QUEUE_CANCEL;

typedef struct _NET_BUFFER_QUEUE_CONFIG
{
    ULONG Size;
    SIZE_T BufferSize;
    SIZE_T BufferAlignment;
    PFN_NET_BUFFER_QUEUE_POST_AND_DRAIN EvtPostAndDrain;
    PFN_NET_BUFFER_QUEUE_RETURN_BUFFERS EvtReturnBuffers;
    PFN_NET_BUFFER_QUEUE_CANCEL EvtCancel;
    NET_ADAPTER_DMA_CAPABILITIES *DmaCapabilities;
} NET_BUFFER_QUEUE_CONFIG;

FORCEINLINE
VOID
NET_BUFFER_QUEUE_CONFIG_INIT(
    _Out_ NET_BUFFER_QUEUE_CONFIG *Config,
    _In_ SIZE_T BufferSize,
    _In_ SIZE_T BufferAlignment)
{
    RtlZeroMemory(Config, sizeof(*Config));
    Config->Size = sizeof(*Config);
    Config->BufferSize = BufferSize;
    Config->BufferAlignment = BufferAlignment;
}
