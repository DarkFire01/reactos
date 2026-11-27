/*
 * PROJECT:     ReactOS WiFiCx
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Power offloads and wake sources the client arms its hardware with
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "wificxp.h"

#define NDEBUG
#include <debug.h>

/* An offload OID shorter than the first revision, whose parameter union was 80 bytes, is malformed */
#define WX_PM_OFFLOAD_MINIMUM_LENGTH        (FIELD_OFFSET(NDIS_PM_PROTOCOL_OFFLOAD, ProtocolOffloadParameters) + 80)

static
VOID
WxListStart(
    _Out_ PWX_LIST List,
    _In_ ULONG Signature)
{
    List->Signature = Signature;
    List->First = NULL;
    List->Count = 0;
}

static
VOID
WxListPush(
    _Inout_ PWX_LIST List,
    _Inout_ PWX_LIST_ENTRY Entry)
{
    Entry->Next = List->First;
    List->First = Entry;
    List->Count++;
}

_Use_decl_annotations_
SIZE_T
NTAPI
WxListGetCount(
    const VOID *Reserved,
    ULONG Signature)
{
    const WX_LIST *List = Reserved;

    if (List->Signature != Signature)
        return 0;

    return List->Count;
}

_Use_decl_annotations_
PWX_LIST_ENTRY
NTAPI
WxListGetElement(
    const VOID *Reserved,
    ULONG Signature,
    SIZE_T Index)
{
    const WX_LIST *List = Reserved;
    PWX_LIST_ENTRY Entry;

    if (List->Signature != Signature)
        return NULL;

    for (Entry = List->First; Entry; Entry = Entry->Next)
    {
        if (Index == 0)
            return Entry;

        Index -= 1;
    }

    return NULL;
}

/* Station ports in port id order; Wi-Fi Direct roles arm nothing here. Called with the adapter lock held */
static
PWX_ADAPTER
WxNextStationPort(
    _In_ PWX_DEVICE WxDevice,
    _Inout_ PULONG PortId)
{
    PWX_ADAPTER WxAdapter;
    ULONG i;

    for (; *PortId < WX_MAX_ADAPTERS + 3; (*PortId)++)
    {
        for (i = 0; i < WX_MAX_ADAPTERS; i++)
        {
            WxAdapter = WxDevice->Adapters[i];
            if (WxAdapter &&
                WxAdapter->Initialized &&
                WxAdapter->PortId == *PortId &&
                WxAdapter->PortType != WX_PORT_WIFI_DIRECT_ROLE)
            {
                (*PortId)++;
                return WxAdapter;
            }
        }
    }

    return NULL;
}

/**
 * @brief
 * Fills a list with the RSN rekey offloads the OS added to the station ports.
 * While the device changes power state only the ones the OS enabled count.
 */
_Use_decl_annotations_
VOID
NTAPI
WxGetPowerOffloadList(
    PWX_DEVICE WxDevice,
    WIFI_POWER_OFFLOAD_LIST *List)
{
    PWX_LIST Out = (PWX_LIST)List->Reserved;
    BOOLEAN Transition = InterlockedCompareExchange(&WxDevice->PowerTransition, 0, 0) != WxPowerSteady;
    PWX_REKEY_OFFLOAD Offload;
    PWX_ADAPTER WxAdapter;
    ULONG PortId = 0;
    KIRQL OldIrql;

    WxListStart(Out, WX_OFFLOAD_LIST_SIGNATURE);

    ExAcquireFastMutex(&WxDevice->AdapterLock);
    while ((WxAdapter = WxNextStationPort(WxDevice, &PortId)) != NULL)
    {
        if (Transition && !(WxAdapter->EnabledProtocolOffloads & NDIS_PM_PROTOCOL_OFFLOAD_80211_RSN_REKEY_ENABLED))
            continue;

        KeAcquireSpinLock(&WxAdapter->OffloadLock, &OldIrql);
        for (Offload = WxAdapter->RekeyOffloads; Offload; Offload = Offload->NextOwned)
            WxListPush(Out, &Offload->Entry);
        KeReleaseSpinLock(&WxAdapter->OffloadLock, OldIrql);
    }
    ExReleaseFastMutex(&WxDevice->AdapterLock);
}

/**
 * @brief
 * Fills a list with what the station ports should wake on: what the OS
 * enabled while the device changes power state, otherwise that and all the
 * port can do.
 */
_Use_decl_annotations_
VOID
NTAPI
WxGetWakeSourceList(
    PWX_DEVICE WxDevice,
    WIFI_WAKE_SOURCE_LIST *List)
{
    PWX_LIST Out = (PWX_LIST)List->Reserved;
    BOOLEAN Transition = InterlockedCompareExchange(&WxDevice->PowerTransition, 0, 0) != WxPowerSteady;
    PWX_ADAPTER WxAdapter;
    ULONG PortId = 0;
    ULONG Events;
    ULONG i;

    WxListStart(Out, WX_WAKE_LIST_SIGNATURE);

    ExAcquireFastMutex(&WxDevice->AdapterLock);
    while ((WxAdapter = WxNextStationPort(WxDevice, &PortId)) != NULL)
    {
        Events = WxAdapter->EnabledWakeEvents;
        if (!Transition)
            Events |= WxWakeEventsFromCapabilities(&WxAdapter->WakeCapabilities);

        for (i = 0; i < WX_WAKE_SOURCE_COUNT; i++)
        {
            if (Events & (1 << i))
                WxListPush(Out, &WxAdapter->WakeSources[i]);
        }
    }
    ExReleaseFastMutex(&WxDevice->AdapterLock);
}

static
VOID
WxFreeOffload(
    _In_ PWX_REKEY_OFFLOAD Offload)
{
    RtlSecureZeroMemory(Offload, sizeof(*Offload));
    ExFreePoolWithTag(Offload, WX_TAG);
}

/* Keeps an RSN rekey offload for the client to program when the system sleeps */
static
NDIS_STATUS
WxAddRekeyOffload(
    _In_ PWX_ADAPTER WxAdapter,
    _In_ const NDIS_PM_PROTOCOL_OFFLOAD *Request)
{
    const struct _DOT11_RSN_REKEY_PARAMETERS_V2 *KeysV2;
    const struct _DOT11_RSN_REKEY_PARAMETERS *Keys;
    PWX_REKEY_OFFLOAD Offload;
    KIRQL OldIrql;

    if (!WxAdapter->RekeyCapabilities.Enabled)
        return NDIS_STATUS_NOT_SUPPORTED;

    Offload = ExAllocatePoolZero(NonPagedPool, sizeof(*Offload), WX_TAG);
    if (!Offload)
        return NDIS_STATUS_RESOURCES;

    Offload->Entry.Type = WifiPowerOffloadType80211RsnRekey;
    Offload->Entry.Adapter = WxAdapter->Adapter;
    Offload->ProtocolOffloadId = Request->ProtocolOffloadId;

    /* The offload type, not the header revision, says which key layout follows */
    if (Request->ProtocolOffloadType == NdisPMProtocolOffload80211RSNRekeyV2)
    {
        KeysV2 = &Request->ProtocolOffloadParameters.Dot11RSNRekeyParametersV2;
        Offload->ReplayCounter = KeysV2->KeyReplayCounter;
        Offload->KCKLength = min(KeysV2->KCKLength, (ULONG)sizeof(Offload->KCK));
        Offload->KEKLength = min(KeysV2->KEKLength, (ULONG)sizeof(Offload->KEK));
        RtlCopyMemory(Offload->KCK, KeysV2->KCK, Offload->KCKLength);
        RtlCopyMemory(Offload->KEK, KeysV2->KEK, Offload->KEKLength);
    }
    else
    {
        Keys = &Request->ProtocolOffloadParameters.Dot11RSNRekeyParameters;
        Offload->ReplayCounter = Keys->KeyReplayCounter;
        Offload->KCKLength = sizeof(Keys->KCK);
        Offload->KEKLength = sizeof(Keys->KEK);
        RtlCopyMemory(Offload->KCK, Keys->KCK, sizeof(Keys->KCK));
        RtlCopyMemory(Offload->KEK, Keys->KEK, sizeof(Keys->KEK));
    }

    KeAcquireSpinLock(&WxAdapter->OffloadLock, &OldIrql);
    Offload->NextOwned = WxAdapter->RekeyOffloads;
    WxAdapter->RekeyOffloads = Offload;
    KeReleaseSpinLock(&WxAdapter->OffloadLock, OldIrql);

    return NDIS_STATUS_SUCCESS;
}

/* Out of D0 the client may still be reading a removed offload, so it only goes stale until resume */
static
BOOLEAN
WxRemoveRekeyOffload(
    _In_ PWX_ADAPTER WxAdapter,
    _In_ ULONG ProtocolOffloadId)
{
    PWX_REKEY_OFFLOAD *Link;
    PWX_REKEY_OFFLOAD Found = NULL;
    KIRQL OldIrql;

    KeAcquireSpinLock(&WxAdapter->OffloadLock, &OldIrql);
    for (Link = &WxAdapter->RekeyOffloads; *Link; Link = &(*Link)->NextOwned)
    {
        if ((*Link)->ProtocolOffloadId != ProtocolOffloadId || (*Link)->Stale)
            continue;

        Found = *Link;
        if (WxAdapter->Device->Working)
            *Link = Found->NextOwned;
        else
            Found->Stale = TRUE;
        break;
    }
    KeReleaseSpinLock(&WxAdapter->OffloadLock, OldIrql);

    if (Found && !Found->Stale)
        WxFreeOffload(Found);

    return Found != NULL;
}

/**
 * @brief
 * Frees the offloads removed while the device was out of D0.
 */
_Use_decl_annotations_
VOID
NTAPI
WxRemoveStaleOffloads(
    PWX_DEVICE WxDevice)
{
    PWX_REKEY_OFFLOAD *Link;
    PWX_REKEY_OFFLOAD Stale;
    PWX_REKEY_OFFLOAD Reaped;
    PWX_ADAPTER WxAdapter;
    KIRQL OldIrql;
    ULONG i;

    ExAcquireFastMutex(&WxDevice->AdapterLock);
    for (i = 0; i < WX_MAX_ADAPTERS; i++)
    {
        WxAdapter = WxDevice->Adapters[i];
        if (!WxAdapter)
            continue;

        Reaped = NULL;
        KeAcquireSpinLock(&WxAdapter->OffloadLock, &OldIrql);
        Link = &WxAdapter->RekeyOffloads;
        while (*Link)
        {
            Stale = *Link;
            if (!Stale->Stale)
            {
                Link = &Stale->NextOwned;
                continue;
            }

            *Link = Stale->NextOwned;
            Stale->NextOwned = Reaped;
            Reaped = Stale;
        }
        KeReleaseSpinLock(&WxAdapter->OffloadLock, OldIrql);

        while (Reaped)
        {
            Stale = Reaped;
            Reaped = Stale->NextOwned;
            WxFreeOffload(Stale);
        }
    }
    ExReleaseFastMutex(&WxDevice->AdapterLock);
}

/**
 * @brief
 * Frees every offload of an adapter that is going away.
 */
_Use_decl_annotations_
VOID
NTAPI
WxFreeOffloads(
    PWX_ADAPTER WxAdapter)
{
    PWX_REKEY_OFFLOAD Offload;
    KIRQL OldIrql;

    KeAcquireSpinLock(&WxAdapter->OffloadLock, &OldIrql);
    Offload = WxAdapter->RekeyOffloads;
    WxAdapter->RekeyOffloads = NULL;
    KeReleaseSpinLock(&WxAdapter->OffloadLock, OldIrql);

    while (Offload)
    {
        PWX_REKEY_OFFLOAD Next = Offload->NextOwned;

        WxFreeOffload(Offload);
        Offload = Next;
    }
}

/**
 * @brief
 * Takes the protocol offload OIDs that belong to WiFiCx, the RSN rekey ones.
 *
 * @return
 * TRUE when the OID was completed here.
 */
_Use_decl_annotations_
BOOLEAN
NTAPI
WxHandlePmOid(
    PWX_ADAPTER WxAdapter,
    PNDIS_OID_REQUEST OidRequest)
{
    PVOID Buffer = OidRequest->DATA.SET_INFORMATION.InformationBuffer;
    ULONG Length = OidRequest->DATA.SET_INFORMATION.InformationBufferLength;
    const NDIS_PM_PROTOCOL_OFFLOAD *Offload;
    NDIS_STATUS Status;

    if (OidRequest->RequestType != NdisRequestSetInformation)
        return FALSE;

    switch (OidRequest->DATA.SET_INFORMATION.Oid)
    {
        case OID_PM_ADD_PROTOCOL_OFFLOAD:
            Offload = Buffer;
            if (Length < WX_PM_OFFLOAD_MINIMUM_LENGTH)
            {
                Status = NDIS_STATUS_INVALID_PARAMETER;
                break;
            }

            /* ARP, NS and the rest are NetAdapterCx's */
            if (Offload->ProtocolOffloadType != NdisPMProtocolOffload80211RSNRekey &&
                Offload->ProtocolOffloadType != NdisPMProtocolOffload80211RSNRekeyV2)
            {
                return FALSE;
            }

            Status = WxAddRekeyOffload(WxAdapter, Offload);
            OidRequest->DATA.SET_INFORMATION.BytesRead = (Status == NDIS_STATUS_SUCCESS) ? Length : 0;
            break;

        case OID_PM_REMOVE_PROTOCOL_OFFLOAD:
            if (Length < sizeof(ULONG))
            {
                Status = NDIS_STATUS_INVALID_PARAMETER;
                break;
            }

            /* An id this side never saw was added through NetAdapterCx */
            if (!WxRemoveRekeyOffload(WxAdapter, *(PULONG)Buffer))
                return FALSE;

            Status = NDIS_STATUS_SUCCESS;
            OidRequest->DATA.SET_INFORMATION.BytesRead = sizeof(ULONG);
            break;

        default:
            return FALSE;
    }

    WX_NETCX(PFN_WX_NET_ADAPTER_COMPLETE_OID, NetAdapterCompleteOidRequest)(
        NetDriverGlobals, WxAdapter->Adapter, OidRequest, Status);
    return TRUE;
}
