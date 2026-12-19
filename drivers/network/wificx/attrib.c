/*
 * PROJECT:     ReactOS WiFiCx
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Native 802.11 miniport attributes of a WiFi port
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "wificxp.h"

#define NDEBUG
#include <debug.h>

_Use_decl_annotations_
NTSTATUS
NTAPI
WxSetNative80211Attributes(
    PWX_DEVICE WxDevice,
    NETADAPTER Adapter)
{
    NDIS_MINIPORT_ADAPTER_NATIVE_802_11_ATTRIBUTES Attributes;
    NTSTATUS Status;

    RtlZeroMemory(&Attributes, sizeof(Attributes));
    Attributes.Header.Type = NDIS_OBJECT_TYPE_MINIPORT_ADAPTER_NATIVE_802_11_ATTRIBUTES;
    Attributes.Header.Revision = NDIS_MINIPORT_ADAPTER_802_11_ATTRIBUTES_REVISION_1;
    Attributes.Header.Size = NDIS_SIZEOF_MINIPORT_ADAPTER_NATIVE_802_11_ATTRIBUTES_REVISION_1;
    Attributes.OpModeCapability = DOT11_OPERATION_MODE_EXTENSIBLE_STATION;
    Attributes.MultiDomainCapabilityImplemented = FALSE;
    Attributes.NumSupportedPhys = WxDevice->Ue.Caps.PhyCount;
    Attributes.SupportedPhyAttributes = WxDevice->Ue.Caps.Phys;
    if (WxDevice->HaveStationCapabilities)
        Attributes.ExtSTAAttributes = &WxDevice->Ue.Caps.Station;

    Status = WX_NETCX(PFN_WX_NET_ADAPTER_SET_NATIVE_80211_ATTRIBUTES, NetAdapterSetNative80211Attributes)(
        NetDriverGlobals, Adapter, &Attributes);
    if (!NT_SUCCESS(Status))
        DPRINT1("Native 802.11 attributes refused 0x%lx, %lu PHYs known\n", Status, Attributes.NumSupportedPhys);

    return Status;
}
