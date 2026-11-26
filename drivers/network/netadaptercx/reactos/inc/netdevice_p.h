/*
 * PROJECT:     ReactOS NetAdapterCx
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Private NetDevice interface
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <netadapter_p.h>

typedef
_Function_class_(EVT_NET_DEVICE_RESET)
_IRQL_requires_same_
_IRQL_requires_max_(PASSIVE_LEVEL)
VOID
NTAPI
EVT_NET_DEVICE_RESET(
    _In_ WDFDEVICE Device);
typedef EVT_NET_DEVICE_RESET *PFN_NET_DEVICE_RESET;

typedef struct _NET_DEVICE_RESET_CONFIG
{
    ULONG Size;
    PFN_NET_DEVICE_RESET EvtDeviceReset;
} NET_DEVICE_RESET_CONFIG;

FORCEINLINE
VOID
NET_DEVICE_RESET_CONFIG_INIT(
    _Out_ NET_DEVICE_RESET_CONFIG *ResetConfig,
    _In_ PFN_NET_DEVICE_RESET EvtDeviceReset)
{
    RtlZeroMemory(ResetConfig, sizeof(*ResetConfig));
    ResetConfig->Size = sizeof(*ResetConfig);
    ResetConfig->EvtDeviceReset = EvtDeviceReset;
}
