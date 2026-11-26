/*
 * PROJECT:     ReactOS NetAdapterCx
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Structure layouts of NetAdapterCx 2.0 clients
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

/* Sizes older clients pass. Layouts that never changed alias the current ones. */

#include <netadapterextension_p.h>

typedef NET_ADAPTER_LINK_LAYER_CAPABILITIES NET_ADAPTER_LINK_LAYER_CAPABILITIES_V2_0;
typedef NET_ADAPTER_NDIS_PM_CAPABILITIES NET_ADAPTER_NDIS_PM_CAPABILITIES_V2_0;

/* 2.1 added the execution context */
typedef struct _NET_PACKET_QUEUE_CONFIG_V2_0
{
    ULONG Size;
    PFN_PACKET_QUEUE_START EvtStart;
    PFN_PACKET_QUEUE_STOP EvtStop;
    PFN_PACKET_QUEUE_ADVANCE EvtAdvance;
    PFN_PACKET_QUEUE_SET_NOTIFICATION_ENABLED EvtSetNotificationEnabled;
    PFN_PACKET_QUEUE_CANCEL EvtCancel;
} NET_PACKET_QUEUE_CONFIG_V2_0;

C_ASSERT(sizeof(NET_PACKET_QUEUE_CONFIG_V2_0) == RTL_SIZEOF_THROUGH_FIELD(NET_PACKET_QUEUE_CONFIG, EvtCancel));
