/*
 * PROJECT:     ReactOS NetAdapterCx
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Lightweight miniport registration
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/*
 * ReactOS NDIS has no lightweight miniports yet. The framework carries
 * fallbacks that refuse registration, see ndisfallback.cpp, so only
 * deviceless adapters are affected.
 */

#pragma once

#include <ndis/lwminiporttypes.h>

EXTERN_C_START

_IRQL_requires_(PASSIVE_LEVEL)
NDIS_STATUS
NdisLWMRegisterMiniportDriver(
    _In_ NDIS_HANDLE MiniportDriverContext,
    _In_ NDIS_LWM_DRIVER_CHARACTERISTICS const *Characteristics,
    _Out_ NDIS_HANDLE *NdisMiniportDriverHandle);

_IRQL_requires_(PASSIVE_LEVEL)
VOID
NdisLWMDeregisterMiniportDriver(
    _In_ NDIS_HANDLE NdisMiniportDriverHandle);

_IRQL_requires_(PASSIVE_LEVEL)
NDIS_STATUS
NdisLWMInitializeNetworkInterface(
    _In_ NDIS_HANDLE NdisMiniportDriverHandle,
    _In_ NDIS_HANDLE MiniportAdapterContext,
    _In_ GUID const *NetworkInterfaceGuid,
    _Out_ NDIS_HANDLE *NdisMiniportAdapterHandle);

_IRQL_requires_(PASSIVE_LEVEL)
NDIS_STATUS
NdisLWMStartNetworkInterface(
    _In_ NDIS_HANDLE NdisMiniportAdapterHandle);

_IRQL_requires_(PASSIVE_LEVEL)
VOID
NdisLWMUninitializeNetworkInterface(
    _In_ NDIS_HANDLE NdisMiniportAdapterHandle);

EXTERN_C_END
