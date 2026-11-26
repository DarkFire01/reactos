/*
 * PROJECT:     ReactOS DDK
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     WiFi exemption action extension types
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

typedef struct _NET_PACKET_WIFI_EXEMPTION_ACTION
{
    UINT8 ExemptionAction;
} NET_PACKET_WIFI_EXEMPTION_ACTION;

C_ASSERT(sizeof(NET_PACKET_WIFI_EXEMPTION_ACTION) == sizeof(UINT8));

#define NET_PACKET_EXTENSION_WIFI_EXEMPTION_ACTION_NAME L"ms_packet_wifiexemptionaction"
#define NET_PACKET_EXTENSION_WIFI_EXEMPTION_ACTION_VERSION_1 1U

#ifdef __cplusplus
}
#endif
