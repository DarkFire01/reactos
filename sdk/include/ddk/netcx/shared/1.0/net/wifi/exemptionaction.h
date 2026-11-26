/*
 * PROJECT:     ReactOS DDK
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     WiFi exemption action extension accessor
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <net/wifi/exemptionactiontypes.h>

#ifdef __cplusplus
extern "C" {
#endif

FORCEINLINE
NET_PACKET_WIFI_EXEMPTION_ACTION *
WifiExtensionGetExemptionAction(
    _In_ NET_EXTENSION const *Extension,
    _In_ UINT32 Index)
{
    return (NET_PACKET_WIFI_EXEMPTION_ACTION *)NetExtensionGetData(Extension, Index);
}

#ifdef __cplusplus
}
#endif
