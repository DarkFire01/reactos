/*
 * PROJECT:     ReactOS WDI upper edge
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The native 802.11 control path: dot11 OIDs and their indications
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 *
 * The management service drives the adapter with the dot11 OIDs. Each one is
 * turned into the matching WDI command, and the WDI results come back up as
 * the dot11 status indications the service waits on.
 */

#include "wdiwifi.h"
#include <wditypes.h>

#define NDEBUG
#include <debug.h>

/* Status indications */

static
VOID
NTAPI
WdiIndicateDot11(
    _In_ PWDI_ADAPTER Adapter,
    _In_ NDIS_STATUS StatusCode,
    _In_reads_bytes_(Length) PVOID Buffer,
    _In_ ULONG Length)
{
    NDIS_STATUS_INDICATION Indication;

    if (!Adapter->MiniportAdapterHandle)
        return;

    RtlZeroMemory(&Indication, sizeof(Indication));
    Indication.Header.Type = NDIS_OBJECT_TYPE_STATUS_INDICATION;
    Indication.Header.Revision = NDIS_STATUS_INDICATION_REVISION_1;
    Indication.Header.Size = NDIS_SIZEOF_STATUS_INDICATION_REVISION_1;
    Indication.SourceHandle = Adapter->MiniportAdapterHandle;
    Indication.StatusCode = StatusCode;
    Indication.StatusBuffer = Buffer;
    Indication.StatusBufferSize = Length;

    NdisMIndicateStatusEx(Adapter->MiniportAdapterHandle, &Indication);
}

/* The scan confirm carries the scan's status and answers the scan request it ends */
_Use_decl_annotations_
VOID
NTAPI
WdiIndicateScanConfirm(
    PWDI_ADAPTER Adapter,
    PVOID RequestId,
    NDIS_STATUS ScanStatus)
{
    NDIS_STATUS_INDICATION Indication;
    ULONG Status = ScanStatus;

    if (!Adapter->MiniportAdapterHandle)
        return;

    RtlZeroMemory(&Indication, sizeof(Indication));
    Indication.Header.Type = NDIS_OBJECT_TYPE_STATUS_INDICATION;
    Indication.Header.Revision = NDIS_STATUS_INDICATION_REVISION_1;
    Indication.Header.Size = NDIS_SIZEOF_STATUS_INDICATION_REVISION_1;
    Indication.SourceHandle = Adapter->MiniportAdapterHandle;
    Indication.PortNumber = NDIS_DEFAULT_PORT_NUMBER;
    Indication.StatusCode = NDIS_STATUS_DOT11_SCAN_CONFIRM;
    Indication.RequestId = RequestId;
    Indication.StatusBuffer = &Status;
    Indication.StatusBufferSize = sizeof(Status);

    NdisMIndicateStatusEx(Adapter->MiniportAdapterHandle, &Indication);
}

_Use_decl_annotations_
VOID
NTAPI
WdiIndicateAssociation(
    PWDI_ADAPTER Adapter,
    PCWDI_MAC_ADDRESS Bssid,
    ULONG AssocStatus)
{
    DOT11_ASSOCIATION_COMPLETION_PARAMETERS Params;

    RtlZeroMemory(&Params, sizeof(Params));
    Params.Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
    Params.Header.Revision = DOT11_ASSOCIATION_COMPLETION_PARAMETERS_REVISION_1;
    Params.Header.Size = sizeof(Params);
    RtlCopyMemory(Params.MacAddr, Bssid->Address, sizeof(Params.MacAddr));
    Params.uStatus = AssocStatus;
    Params.AuthAlgo = Adapter->DesiredAuth;
    Params.UnicastCipher = Adapter->DesiredUnicastCipher;
    Params.MulticastCipher = Adapter->DesiredMulticastCipher;
    Params.bPortAuthorized = AssocStatus == DOT11_ASSOC_STATUS_SUCCESS && Adapter->PortAuthorized;

    WdiIndicateDot11(Adapter, NDIS_STATUS_DOT11_ASSOCIATION_COMPLETION, &Params, sizeof(Params));
}

_Use_decl_annotations_
VOID
NTAPI
WdiIndicateConnectionComplete(
    PWDI_ADAPTER Adapter,
    ULONG ConnectStatus)
{
    DOT11_CONNECTION_COMPLETION_PARAMETERS Params;

    RtlZeroMemory(&Params, sizeof(Params));
    Params.Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
    Params.Header.Revision = DOT11_CONNECTION_COMPLETION_PARAMETERS_REVISION_1;
    Params.Header.Size = sizeof(Params);
    Params.uStatus = ConnectStatus;

    WdiIndicateDot11(Adapter, NDIS_STATUS_DOT11_CONNECTION_COMPLETION, &Params, sizeof(Params));
}

_Use_decl_annotations_
VOID
NTAPI
WdiIndicateDisassociation(
    PWDI_ADAPTER Adapter,
    PCWDI_MAC_ADDRESS Bssid,
    ULONG Reason)
{
    DOT11_DISASSOCIATION_PARAMETERS Params;

    RtlZeroMemory(&Params, sizeof(Params));
    Params.Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
    Params.Header.Revision = DOT11_DISASSOCIATION_PARAMETERS_REVISION_1;
    Params.Header.Size = sizeof(Params);
    RtlCopyMemory(Params.MacAddr, Bssid->Address, sizeof(Params.MacAddr));
    Params.uReason = Reason;

    WdiIndicateDot11(Adapter, NDIS_STATUS_DOT11_DISASSOCIATION, &Params, sizeof(Params));
}

/* Query OIDs */

/* The IEs a BSS entry carries, the body past its fixed fields */
static
ULONG
WdiBssIeLength(
    _In_ PWDI_BSS Bss)
{
    if (Bss->BeaconLength > WDI_FRAME_BODY_FIXED_LENGTH)
        return Bss->BeaconLength - WDI_FRAME_BODY_FIXED_LENGTH;
    return 0;
}

/* One entry is its header plus the IEs, rounded so the next stays aligned */
static
ULONG
WdiBssEntrySize(
    _In_ PWDI_BSS Bss)
{
    ULONG Size = FIELD_OFFSET(DOT11_BSS_ENTRY, ucBuffer) + WdiBssIeLength(Bss);

    return (Size + 3) & ~3u;
}

static
NDIS_STATUS
NTAPI
WdiQueryBssList(
    _In_ PWDI_ADAPTER Adapter,
    _Out_writes_bytes_to_(BufferLength, *Written) PUCHAR Buffer,
    _In_ ULONG BufferLength,
    _Out_ PULONG Written,
    _Out_ PULONG Needed)
{
    PDOT11_BYTE_ARRAY Array = (PDOT11_BYTE_ARRAY)Buffer;
    PUCHAR At;
    ULONG Total;
    KIRQL OldIrql;
    ULONG i;

    *Written = 0;
    *Needed = 0;

    KeAcquireSpinLock(&Adapter->BssLock, &OldIrql);

    /* The entries vary in size with the IEs they carry */
    Total = FIELD_OFFSET(DOT11_BYTE_ARRAY, ucBuffer);
    for (i = 0; i < Adapter->BssCount; i++)
        Total += WdiBssEntrySize(&Adapter->Bss[i]);

    /* Without room for the header the caller only learns the size */
    if (BufferLength < (ULONG)FIELD_OFFSET(DOT11_BYTE_ARRAY, ucBuffer))
    {
        KeReleaseSpinLock(&Adapter->BssLock, OldIrql);
        *Needed = Total;
        return NDIS_STATUS_BUFFER_OVERFLOW;
    }

    Array->Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
    Array->Header.Revision = DOT11_BSS_ENTRY_BYTE_ARRAY_REVISION_1;
    Array->Header.Size = sizeof(DOT11_BYTE_ARRAY);
    Array->uNumOfBytes = 0;
    Array->uTotalNumOfBytes = Total - FIELD_OFFSET(DOT11_BYTE_ARRAY, ucBuffer);

    /* A short buffer still gets every whole entry that fits, plus the total */
    At = Array->ucBuffer;
    for (i = 0; i < Adapter->BssCount; i++)
    {
        PDOT11_BSS_ENTRY Entry = (PDOT11_BSS_ENTRY)At;
        PWDI_BSS Bss = &Adapter->Bss[i];
        ULONG IeLength = WdiBssIeLength(Bss);

        if ((ULONG)(At - Buffer) + WdiBssEntrySize(Bss) > BufferLength)
            break;

        RtlZeroMemory(Entry, WdiBssEntrySize(Bss));
        Entry->uPhyId = Bss->BandId;
        Entry->PhySpecificInfo.uChCenterFrequency = Bss->Channel;
        RtlCopyMemory(Entry->dot11BSSID, Bss->Bssid.Address, sizeof(Entry->dot11BSSID));
        Entry->dot11BSSType = dot11_BSS_type_infrastructure;
        Entry->lRSSI = Bss->Rssi;
        Entry->uLinkQuality = Bss->LinkQuality;
        Entry->bInRegDomain = TRUE;
        Entry->usCapabilityInformation = Bss->Capability;
        Entry->uBufferLength = IeLength;
        if (IeLength != 0)
            RtlCopyMemory(Entry->ucBuffer, Bss->Beacon + WDI_FRAME_BODY_FIXED_LENGTH, IeLength);

        At += WdiBssEntrySize(Bss);
        Array->uNumOfBytes += WdiBssEntrySize(Bss);
    }

    KeReleaseSpinLock(&Adapter->BssLock, OldIrql);

    *Written = (ULONG)(At - Buffer);
    if (*Written < Total)
    {
        *Needed = Total;
        return NDIS_STATUS_BUFFER_OVERFLOW;
    }

    return NDIS_STATUS_SUCCESS;
}

static
NDIS_STATUS
NTAPI
WdiQueryNativeCapabilities(
    _In_ PWDI_CAPABILITIES Caps,
    _In_ NDIS_OID Oid,
    _Out_writes_bytes_opt_(Length) PVOID Buffer,
    _In_ ULONG Length,
    _Out_ PULONG Written,
    _Out_ PULONG Needed)
{
    PDOT11_SUPPORTED_PHY_TYPES Phys = Buffer;
    PDOT11_AUTH_CIPHER_PAIR_LIST Pairs = Buffer;
    PDOT11_AUTH_CIPHER_PAIR Source;
    ULONG Count;
    ULONG Header;
    ULONG i;

    *Written = 0;
    *Needed = 0;
    if (Oid == OID_DOT11_SUPPORTED_PHY_TYPES)
    {
        Header = FIELD_OFFSET(DOT11_SUPPORTED_PHY_TYPES, dot11PHYType);
        *Needed = Header + Caps->PhyCount * sizeof(DOT11_PHY_TYPE);
        if (Length < Header)
            return NDIS_STATUS_BUFFER_OVERFLOW;

        Count = min(Caps->PhyCount, (Length - Header) / sizeof(DOT11_PHY_TYPE));
        Phys->uNumOfEntries = Count;
        Phys->uTotalNumOfEntries = Caps->PhyCount;
        for (i = 0; i < Count; i++)
            Phys->dot11PHYType[i] = Caps->Phys[i].PhyType;
        *Written = Header + Count * sizeof(DOT11_PHY_TYPE);
    }
    else
    {
        if (Oid == OID_DOT11_SUPPORTED_UNICAST_ALGORITHM_PAIR)
        {
            Source = Caps->Station.pInfraSupportedUcastAlgoPairs;
            Count = Caps->Station.uInfraNumSupportedUcastAlgoPairs;
        }
        else
        {
            Source = Caps->Station.pInfraSupportedMcastAlgoPairs;
            Count = Caps->Station.uInfraNumSupportedMcastAlgoPairs;
        }

        Header = FIELD_OFFSET(DOT11_AUTH_CIPHER_PAIR_LIST, AuthCipherPairs);
        *Needed = Header + Count * sizeof(*Source);
        if (Length < Header)
            return NDIS_STATUS_BUFFER_OVERFLOW;

        Pairs->Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
        Pairs->Header.Revision = DOT11_AUTH_CIPHER_PAIR_LIST_REVISION_1;
        Pairs->Header.Size = sizeof(*Pairs);
        Pairs->uTotalNumOfEntries = Count;
        Count = min(Count, (Length - Header) / sizeof(*Source));
        Pairs->uNumOfEntries = Count;
        if (Count)
            RtlCopyMemory(Pairs->AuthCipherPairs, Source, Count * sizeof(*Source));
        *Written = Header + Count * sizeof(*Source);
    }

    if (*Written < *Needed)
        return NDIS_STATUS_BUFFER_OVERFLOW;

    *Needed = 0;
    return NDIS_STATUS_SUCCESS;
}

static
NDIS_STATUS
NTAPI
WdiQuery(
    _In_ PWDI_ADAPTER Adapter,
    _In_ PNDIS_OID_REQUEST OidRequest)
{
    NDIS_OID Oid = OidRequest->DATA.QUERY_INFORMATION.Oid;
    PVOID Buffer = OidRequest->DATA.QUERY_INFORMATION.InformationBuffer;
    ULONG BufferLength = OidRequest->DATA.QUERY_INFORMATION.InformationBufferLength;
    BOOLEAN Value;

    OidRequest->DATA.QUERY_INFORMATION.BytesWritten = 0;
    OidRequest->DATA.QUERY_INFORMATION.BytesNeeded = 0;
    if (BufferLength && !Buffer)
        return NDIS_STATUS_INVALID_DATA;

    switch (Oid)
    {
        case OID_DOT11_SUPPORTED_PHY_TYPES:
        case OID_DOT11_SUPPORTED_UNICAST_ALGORITHM_PAIR:
        case OID_DOT11_SUPPORTED_MULTICAST_ALGORITHM_PAIR:
            return WdiQueryNativeCapabilities(&Adapter->Caps, Oid, Buffer, BufferLength,
                                              &OidRequest->DATA.QUERY_INFORMATION.BytesWritten,
                                              &OidRequest->DATA.QUERY_INFORMATION.BytesNeeded);

        case OID_802_11_ASSOCIATION_INFORMATION:
        {
            NDIS_802_11_ASSOCIATION_INFORMATION Info = {0};
            KIRQL OldIrql;
            ULONG Fixed;
            ULONG Length;

            KeAcquireSpinLock(&Adapter->StationLock, &OldIrql);
            Fixed = Adapter->Reassociation ? sizeof(Info.RequestFixedIEs) :
                    FIELD_OFFSET(NDIS_802_11_AI_REQFI, CurrentAPAddress);
            if (!Adapter->Connected || Adapter->RequestLength < Fixed)
            {
                KeReleaseSpinLock(&Adapter->StationLock, OldIrql);
                return NDIS_STATUS_INVALID_STATE;
            }
            Info.Length = sizeof(Info);
            Info.AvailableRequestFixedIEs = NDIS_802_11_AI_REQFI_CAPABILITIES |
                                            NDIS_802_11_AI_REQFI_LISTENINTERVAL;
            if (Adapter->Reassociation)
                Info.AvailableRequestFixedIEs |= NDIS_802_11_AI_REQFI_CURRENTAPADDRESS;
            Info.RequestIELength = Adapter->RequestLength - Fixed;
            Info.OffsetRequestIEs = sizeof(Info);
            Length = sizeof(Info) + Info.RequestIELength;
            if (BufferLength < Length)
            {
                KeReleaseSpinLock(&Adapter->StationLock, OldIrql);
                OidRequest->DATA.QUERY_INFORMATION.BytesNeeded = Length;
                return NDIS_STATUS_BUFFER_TOO_SHORT;
            }

            RtlCopyMemory(&Info.RequestFixedIEs, Adapter->AssociationRequest, Fixed);
            RtlCopyMemory(Buffer, &Info, sizeof(Info));
            RtlCopyMemory((PUCHAR)Buffer + sizeof(Info), Adapter->AssociationRequest + Fixed, Info.RequestIELength);
            KeReleaseSpinLock(&Adapter->StationLock, OldIrql);
            OidRequest->DATA.QUERY_INFORMATION.BytesWritten = Length;
            return NDIS_STATUS_SUCCESS;
        }

        case OID_DOT11_ENUM_ASSOCIATION_INFO:
        {
            DOT11_ASSOCIATION_INFO_LIST List = {0};
            KIRQL OldIrql;
            ULONG Length = FIELD_OFFSET(DOT11_ASSOCIATION_INFO_LIST, dot11AssocInfo);

            List.Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
            List.Header.Revision = DOT11_ASSOCIATION_INFO_LIST_REVISION_1;
            List.Header.Size = sizeof(List);

            KeAcquireSpinLock(&Adapter->StationLock, &OldIrql);
            if (Adapter->Connected && !Adapter->Connecting)
            {
                PDOT11_ASSOCIATION_INFO_EX Info = List.dot11AssocInfo;

                RtlCopyMemory(Info->PeerMacAddress, &Adapter->ConnectedBssid, sizeof(Info->PeerMacAddress));
                RtlCopyMemory(Info->BSSID, &Adapter->ConnectedBssid, sizeof(Info->BSSID));
                Info->dot11AssociationState = dot11_assoc_state_auth_assoc;
                List.uTotalNumOfEntries = 1;
                Length = sizeof(List);
            }
            KeReleaseSpinLock(&Adapter->StationLock, OldIrql);

            if (BufferLength < Length)
            {
                OidRequest->DATA.QUERY_INFORMATION.BytesNeeded = Length;
                return NDIS_STATUS_BUFFER_OVERFLOW;
            }

            List.uNumOfEntries = List.uTotalNumOfEntries;
            RtlCopyMemory(Buffer, &List, Length);
            OidRequest->DATA.QUERY_INFORMATION.BytesWritten = Length;
            return NDIS_STATUS_SUCCESS;
        }

        case OID_DOT11_ENUM_BSS_LIST:
            return WdiQueryBssList(Adapter,
                                   Buffer,
                                   BufferLength,
                                   &OidRequest->DATA.QUERY_INFORMATION.BytesWritten,
                                   &OidRequest->DATA.QUERY_INFORMATION.BytesNeeded);

        case OID_DOT11_CURRENT_OPERATION_MODE:
        {
            DOT11_CURRENT_OPERATION_MODE Mode;

            if (BufferLength < sizeof(Mode))
            {
                OidRequest->DATA.QUERY_INFORMATION.BytesNeeded = sizeof(Mode);
                return NDIS_STATUS_BUFFER_OVERFLOW;
            }
            RtlZeroMemory(&Mode, sizeof(Mode));
            Mode.uCurrentOpMode = Adapter->OperationMode;
            RtlCopyMemory(Buffer, &Mode, sizeof(Mode));
            OidRequest->DATA.QUERY_INFORMATION.BytesWritten = sizeof(Mode);
            return NDIS_STATUS_SUCCESS;
        }

        case OID_DOT11_HARDWARE_PHY_STATE:
        case OID_DOT11_NIC_POWER_STATE:
            Value = Oid == OID_DOT11_HARDWARE_PHY_STATE ? Adapter->Caps.HardwareRadioOn :
                                                         Adapter->Caps.SoftwareRadioOn;
            if (BufferLength < sizeof(Value))
            {
                OidRequest->DATA.QUERY_INFORMATION.BytesNeeded = sizeof(Value);
                return NDIS_STATUS_BUFFER_OVERFLOW;
            }
            RtlCopyMemory(Buffer, &Value, sizeof(Value));
            OidRequest->DATA.QUERY_INFORMATION.BytesWritten = sizeof(Value);
            return NDIS_STATUS_SUCCESS;

        default:
            return NDIS_STATUS_NOT_SUPPORTED;
    }
}

_Use_decl_annotations_
VOID
NTAPI
WdiSetAssociation(
    PWDI_ADAPTER Adapter,
    PCWDI_MAC_ADDRESS Bssid,
    BOOLEAN Authorized)
{
    KIRQL OldIrql;
    BOOLEAN Changed;

    static const WDI_MAC_ADDRESS Empty = {0};

    if ((Bssid->Address[0] & 1) || RtlEqualMemory(Bssid, &Empty, sizeof(Empty)))
        return;

    KeAcquireSpinLock(&Adapter->StationLock, &OldIrql);
    Changed = !Adapter->Connected ||
              !RtlEqualMemory(&Adapter->ConnectedBssid, Bssid, sizeof(*Bssid));
    if (Changed)
    {
        Adapter->ConnectedBssid = *Bssid;
        Adapter->Connected = TRUE;
        Adapter->AssociationId++;
        Adapter->RequestLength = 0;
        Adapter->PairwiseKeyInstalled = FALSE;
        Adapter->GroupKeyInstalled = FALSE;
        Adapter->PortAuthorized = Authorized;
        Adapter->TxRate = 0;
        Adapter->RxRate = 0;
        Adapter->LinkQuality = 0;
    }
    else if (Authorized)
        Adapter->PortAuthorized = TRUE;
    KeReleaseSpinLock(&Adapter->StationLock, OldIrql);

    if (Changed)
        WdiIndicateAssociation(Adapter, Bssid, DOT11_ASSOC_STATUS_SUCCESS);
}

_Use_decl_annotations_
VOID
NTAPI
WdiClearAssociation(
    PWDI_ADAPTER Adapter,
    PCWDI_MAC_ADDRESS Bssid,
    ULONG Reason)
{
    WDI_MAC_ADDRESS OldBssid;
    KIRQL OldIrql;

    KeAcquireSpinLock(&Adapter->StationLock, &OldIrql);
    if (!Adapter->Connected ||
        (Bssid && !RtlEqualMemory(Bssid, &Adapter->ConnectedBssid, sizeof(*Bssid))))
    {
        KeReleaseSpinLock(&Adapter->StationLock, OldIrql);
        return;
    }

    OldBssid = Adapter->ConnectedBssid;
    Adapter->Connected = FALSE;
    Adapter->RequestLength = 0;
    Adapter->PortAuthorized = FALSE;
    Adapter->PairwiseKeyInstalled = FALSE;
    Adapter->GroupKeyInstalled = FALSE;
    RtlZeroMemory(&Adapter->ConnectedBssid, sizeof(Adapter->ConnectedBssid));
    KeReleaseSpinLock(&Adapter->StationLock, OldIrql);

    WdiIndicateDisassociation(Adapter, &OldBssid, Reason);
    WdiIndicateLinkState(Adapter, FALSE);
}

/* Set OIDs */

/* Little-endian 32-bit store for the packed WDI wire fields */
static
VOID
WdiPutLe32(
    _Out_writes_bytes_(4) PUCHAR Buffer,
    _In_ UINT32 Value)
{
    Buffer[0] = (UCHAR)Value;
    Buffer[1] = (UCHAR)(Value >> 8);
    Buffer[2] = (UCHAR)(Value >> 16);
    Buffer[3] = (UCHAR)(Value >> 24);
}

/* Picks the cached scan entry to connect to: the desired BSSID when one is
   set, otherwise the strongest network whose SSID matches the desired one */
static
BOOLEAN
WdiFindConnectBss(
    _In_ PWDI_ADAPTER Adapter,
    _Out_ PWDI_BSS Target)
{
    KIRQL OldIrql;
    BOOLEAN Found = FALSE;
    ULONG i;

    KeAcquireSpinLock(&Adapter->BssLock, &OldIrql);
    for (i = 0; i < Adapter->BssCount; i++)
    {
        PWDI_BSS Bss = &Adapter->Bss[i];

        if (Adapter->HasDesiredBssid)
        {
            if (!RtlEqualMemory(Bss->Bssid.Address, Adapter->DesiredBssid.Address,
                                sizeof(Bss->Bssid.Address)))
                continue;
        }
        else if (Bss->SsidLength != Adapter->DesiredSsidLength ||
                 !RtlEqualMemory(Bss->Ssid, Adapter->DesiredSsid, Adapter->DesiredSsidLength))
        {
            continue;
        }

        if (!Found || Bss->Rssi > Target->Rssi)
        {
            *Target = *Bss;
            Found = TRUE;
        }
    }
    KeReleaseSpinLock(&Adapter->BssLock, OldIrql);

    return Found;
}

/* Room for the connect message and, after it, the BSS entry it wraps */
#define WDI_CONNECT_BUFFER_LENGTH           (WDI_MAX_BEACON_LENGTH + WDI_MAX_BSS_CONTEXT_LENGTH + 256)

static
NDIS_STATUS
NTAPI
WdiConfigureEapol(
    _In_ PWDI_ADAPTER Adapter,
    _In_ WDI_PORT_ID PortId)
{
    UCHAR Entry[10];
    UCHAR Tlv[4 + sizeof(Entry)];

    /* Only 802.1X may arrive before the station has a pairwise key. */
    Entry[0] = WDI_EAPOL_ETHERTYPE >> 8;
    Entry[1] = WDI_EAPOL_ETHERTYPE & 0xff;
    WdiPutLe32(Entry + 2, WDI_EXEMPT_ON_KEY_MAPPING_KEY_UNAVAILABLE);
    WdiPutLe32(Entry + 6, WDI_EXEMPT_PACKET_TYPE_BOTH);
    WdiTlvPut(Tlv, WDI_TLV_PRIVACY_EXEMPTION_ENTRY, Entry, sizeof(Entry));
    return WdiSendCommand(Adapter, WDI_SET_PRIVACY_EXEMPTION_LIST, PortId,
                          Tlv, sizeof(Tlv), FALSE, NULL);
}

static
VOID
NTAPI
WdiConnectWorker(
    _In_ PVOID WorkItemContext,
    _In_ NDIS_HANDLE NdisIoWorkItemHandle)
{
    PWDI_ADAPTER Adapter = WorkItemContext;
    PWDI_PORT Port = NULL;
    NDIS_STATUS Status;
    PUCHAR Message = NULL;
    UCHAR Parameters[128];
    PUCHAR Entry;
    UCHAR Settings[WDI_CONNECTION_SETTINGS_MAX_LENGTH];
    UCHAR SignalInfo[WDI_SIGNAL_INFO_LENGTH];
    UCHAR ChannelInfo[WDI_CHANNEL_INFO_LENGTH];
    ULONG MessageLength = 0;
    ULONG ParametersLength = 0;
    ULONG EntryLength = 0;
    ULONG SettingsLength;
    UINT32 Auth;
    UINT32 Cipher;
    WDI_BSS Target;
    BOOLEAN HaveTarget;
    ULONG i;

    UNREFERENCED_PARAMETER(NdisIoWorkItemHandle);

    for (i = 0; i < RTL_NUMBER_OF(Adapter->Ports); i++)
    {
        if (Adapter->Ports[i].InUse && Adapter->Ports[i].NdisPortNumber == NDIS_DEFAULT_PORT_NUMBER)
        {
            Port = &Adapter->Ports[i];
            break;
        }
    }

    /* The BSS entry carries the whole scan frame, so the message and the
       entry share one pool buffer */
    if (Port != NULL)
        Message = ExAllocatePoolWithTag(NonPagedPool, WDI_CONNECT_BUFFER_LENGTH * 2, WDI_TAG);

    if (Port == NULL || Message == NULL)
    {
        WdiIndicateConnectionComplete(Adapter, DOT11_CONNECTION_STATUS_FAILURE);
        goto Done;
    }
    Entry = Message + WDI_CONNECT_BUFFER_LENGTH;

    /* The connection settings grew with the WDI version. */
    if (Adapter->PeerVersion >= WDI_VERSION_1_1_13)
        SettingsLength = 15;
    else if (Adapter->PeerVersion >= WDI_VERSION_1_0_1)
        SettingsLength = 14;
    else
        SettingsLength = 13;

    RtlZeroMemory(Settings, sizeof(Settings));
    if (Adapter->DesiredAuth != DOT11_AUTH_ALGO_80211_OPEN)
    {
        Status = WdiConfigureEapol(Adapter, Port->PortId);
        if (Status != NDIS_STATUS_SUCCESS)
        {
            WdiIndicateConnectionComplete(Adapter, DOT11_CONNECTION_STATUS_FAILURE);
            goto Done;
        }

        /* Exclude unencrypted data. */
        Settings[2] = TRUE;
    }
    ParametersLength += WdiTlvPut(Parameters + ParametersLength, WDI_TLV_CONNECTION_SETTINGS,
                                  Settings, (UINT16)SettingsLength);

    ParametersLength += WdiTlvPut(Parameters + ParametersLength, WDI_TLV_SSID,
                                  Adapter->DesiredSsid, Adapter->DesiredSsidLength);

    Auth = Adapter->DesiredAuth;
    ParametersLength += WdiTlvPut(Parameters + ParametersLength, WDI_TLV_AUTH_ALGO_LIST,
                                  &Auth, sizeof(Auth));

    Cipher = Adapter->DesiredMulticastCipher;
    ParametersLength += WdiTlvPut(Parameters + ParametersLength, WDI_TLV_MULTICAST_CIPHER_ALGO_LIST,
                                  &Cipher, sizeof(Cipher));
    Cipher = Adapter->DesiredUnicastCipher;
    ParametersLength += WdiTlvPut(Parameters + ParametersLength, WDI_TLV_UNICAST_CIPHER_ALGO_LIST,
                                  &Cipher, sizeof(Cipher));

    MessageLength += WdiTlvPut(Message + MessageLength, WDI_TLV_CONNECT_PARAMETERS,
                               Parameters, (UINT16)ParametersLength);

    /* The candidate from our own scan gives the miniport the BSSID, signal
       and channel it needs to associate */
    HaveTarget = WdiFindConnectBss(Adapter, &Target);
    if (HaveTarget)
    {
        EntryLength += WdiTlvPut(Entry + EntryLength, WDI_TLV_BSSID,
                                 Target.Bssid.Address, sizeof(Target.Bssid.Address));

        WdiPutLe32(SignalInfo + 0, (UINT32)Target.Rssi);
        WdiPutLe32(SignalInfo + 4, Target.LinkQuality);
        EntryLength += WdiTlvPut(Entry + EntryLength, WDI_TLV_BSS_ENTRY_SIGNAL_INFO,
                                 SignalInfo, sizeof(SignalInfo));

        WdiPutLe32(ChannelInfo + 0, Target.Channel);
        WdiPutLe32(ChannelInfo + 4, Target.BandId);
        EntryLength += WdiTlvPut(Entry + EntryLength, WDI_TLV_BSS_ENTRY_CHANNEL_INFO,
                                 ChannelInfo, sizeof(ChannelInfo));

        /* The frame the scan reported, as the miniport reads the security
           and rate elements for the association from it */
        if (Target.BeaconLength != 0)
        {
            EntryLength += WdiTlvPut(Entry + EntryLength,
                                     Target.FrameIsProbe ? WDI_TLV_PROBE_RESPONSE_FRAME : WDI_TLV_BEACON_FRAME,
                                     Target.Beacon, Target.BeaconLength);
        }

        if (Target.ContextLength != 0)
        {
            EntryLength += WdiTlvPut(Entry + EntryLength, WDI_TLV_BSS_ENTRY_DEVICE_CONTEXT,
                                     Target.Context, Target.ContextLength);
        }

        MessageLength += WdiTlvPut(Message + MessageLength, WDI_TLV_CONNECT_BSS_ENTRY,
                                   Entry, (UINT16)EntryLength);
    }

    DPRINT1("WLAN connecting to a %u byte SSID on port %u, candidate %s\n",
            Adapter->DesiredSsidLength, Port->PortId, HaveTarget ? "found" : "none");
    if (HaveTarget)
    {
        DPRINT1("WLAN target %02x:%02x:%02x:%02x:%02x:%02x ch %u band %u, %s %u bytes%s, context %u bytes, auth %u cipher %u/%u\n",
                Target.Bssid.Address[0], Target.Bssid.Address[1], Target.Bssid.Address[2],
                Target.Bssid.Address[3], Target.Bssid.Address[4], Target.Bssid.Address[5],
                Target.Channel, Target.BandId, Target.FrameIsProbe ? "probe response" : "beacon",
                Target.BeaconLength, Target.FrameTruncated ? " (truncated)" : "",
                Target.ContextLength, Adapter->DesiredAuth,
                Adapter->DesiredUnicastCipher, Adapter->DesiredMulticastCipher);
    }

    Status = WdiSendCommand(Adapter, WDI_TASK_CONNECT, Port->PortId, Message, MessageLength, TRUE, NULL);

    if (Status == NDIS_STATUS_SUCCESS && Adapter->Connected)
    {
        WdiIndicateLinkState(Adapter, TRUE);
    }
    else
    {
        WdiClearAssociation(Adapter, NULL, DOT11_ASSOC_STATUS_FAILURE);
        if (Status == NDIS_STATUS_SUCCESS)
            Status = NDIS_STATUS_FAILURE;
    }

    WdiIndicateConnectionComplete(Adapter,
                                  Status == NDIS_STATUS_SUCCESS ?
                                  DOT11_CONNECTION_STATUS_SUCCESS : DOT11_CONNECTION_STATUS_FAILURE);

Done:
    if (Message != NULL)
        ExFreePoolWithTag(Message, WDI_TAG);
    Adapter->Connecting = FALSE;
    KeSetEvent(&Adapter->ConnectIdle, IO_NO_INCREMENT, FALSE);
}

/**
 * @brief
 * Queues a connect to the desired SSID on the connect work item.
 *
 * @return
 * NDIS_STATUS_SUCCESS once queued, NDIS_STATUS_INVALID_STATE without a
 * desired SSID, or NDIS_STATUS_NOT_ACCEPTED while a connect is running.
 */
_Use_decl_annotations_
NDIS_STATUS
NTAPI
WdiStartConnect(
    PWDI_ADAPTER Adapter)
{
    if (!Adapter->HasDesiredSsid)
        return NDIS_STATUS_INVALID_STATE;
    if (Adapter->ConnectWorkItem == NULL || Adapter->Connecting)
        return NDIS_STATUS_NOT_ACCEPTED;

    Adapter->Connecting = TRUE;
    KeClearEvent(&Adapter->ConnectIdle);
    NdisQueueIoWorkItem(Adapter->ConnectWorkItem, WdiConnectWorker, Adapter);
    return NDIS_STATUS_SUCCESS;
}

/* The station port a connect and its keys act on */
static
PWDI_PORT
WdiDefaultPort(
    _In_ PWDI_ADAPTER Adapter)
{
    ULONG i;

    for (i = 0; i < RTL_NUMBER_OF(Adapter->Ports); i++)
    {
        if (Adapter->Ports[i].InUse &&
            Adapter->Ports[i].NdisPortNumber == NDIS_DEFAULT_PORT_NUMBER)
        {
            return &Adapter->Ports[i];
        }
    }
    return NULL;
}

/* Installs one temporal key the host handshake derived, as WDI_SET_ADD_CIPHER_KEYS */
static
NDIS_STATUS
WdiInstallCipherKey(
    _In_ PWDI_ADAPTER Adapter,
    _In_ WDI_PORT_ID PortId,
    _In_ WDI_CIPHER_KEY_TYPE KeyType,
    _In_ ULONG Cipher,
    _In_reads_bytes_opt_(6) const UCHAR *PeerMac,
    _In_ ULONG KeyId,
    _In_reads_bytes_(KeyLength) const UCHAR *Key,
    _In_ ULONG KeyLength)
{
    UCHAR Container[128];
    UCHAR Message[160];
    UCHAR TypeInfo[13];
    UCHAR Rsc[6];
    UINT32 KeyIdValue = KeyId;
    ULONG ContainerLength = 0;
    ULONG MessageLength = 0;
    ULONG AssociationId;
    KIRQL OldIrql;
    NDIS_STATUS Status;

    if (KeyLength == 0 || KeyLength > 32)
        return NDIS_STATUS_INVALID_LENGTH;

    KeAcquireSpinLock(&Adapter->StationLock, &OldIrql);
    if (!Adapter->Connected ||
        (PeerMac && !RtlEqualMemory(PeerMac, &Adapter->ConnectedBssid, sizeof(Adapter->ConnectedBssid))))
    {
        KeReleaseSpinLock(&Adapter->StationLock, OldIrql);
        return NDIS_STATUS_INVALID_STATE;
    }
    AssociationId = Adapter->AssociationId;
    KeReleaseSpinLock(&Adapter->StationLock, OldIrql);

    if (PeerMac != NULL)
        ContainerLength += WdiTlvPut(Container + ContainerLength, WDI_TLV_PEER_MAC_ADDRESS, PeerMac, 6);
    else
        ContainerLength += WdiTlvPut(Container + ContainerLength, WDI_TLV_CIPHER_KEY_ID,
                                     &KeyIdValue, sizeof(KeyIdValue));

    /* The packed key type follows a one byte static flag. */
    WdiPutLe32(TypeInfo + 0, Cipher);
    WdiPutLe32(TypeInfo + 4, WDI_CIPHER_KEY_DIRECTION_BOTH);
    TypeInfo[8] = FALSE;
    WdiPutLe32(TypeInfo + 9, KeyType);
    ContainerLength += WdiTlvPut(Container + ContainerLength, WDI_TLV_CIPHER_KEY_TYPE_INFO,
                                 TypeInfo, sizeof(TypeInfo));

    RtlZeroMemory(Rsc, sizeof(Rsc));
    ContainerLength += WdiTlvPut(Container + ContainerLength, WDI_TLV_CIPHER_KEY_RECEIVE_SEQUENCE_COUNT,
                                 Rsc, sizeof(Rsc));

    if (Cipher == WDI_CIPHER_ALGO_TKIP && KeyLength >= 32)
    {
        UCHAR TkipInfo[64];
        ULONG TkipLength = 0;

        /* A TKIP key is the 16 byte key then the two 8 byte MICs */
        TkipLength += WdiTlvPut(TkipInfo + TkipLength, WDI_TLV_CIPHER_KEY_TKIP_KEY, Key, 16);
        TkipLength += WdiTlvPut(TkipInfo + TkipLength, WDI_TLV_CIPHER_KEY_TKIP_MIC, Key + 16, 16);
        ContainerLength += WdiTlvPut(Container + ContainerLength, WDI_TLV_CIPHER_KEY_TKIP_INFO,
                                     TkipInfo, (UINT16)TkipLength);
    }
    else
    {
        ContainerLength += WdiTlvPut(Container + ContainerLength, WDI_TLV_CIPHER_KEY_CCMP_KEY,
                                     Key, (UINT16)KeyLength);
    }

    MessageLength += WdiTlvPut(Message, WDI_TLV_SET_CIPHER_KEY_INFO, Container, (UINT16)ContainerLength);

    Status = WdiSendCommand(Adapter, WDI_SET_ADD_CIPHER_KEYS, PortId, Message, MessageLength, FALSE, NULL);
    if (Status != NDIS_STATUS_SUCCESS)
        return Status;

    KeAcquireSpinLock(&Adapter->StationLock, &OldIrql);
    if (!Adapter->Connected || AssociationId != Adapter->AssociationId)
        Status = NDIS_STATUS_INVALID_STATE;
    else if (KeyType == WDI_CIPHER_KEY_TYPE_PAIRWISE_KEY)
        Adapter->PairwiseKeyInstalled = TRUE;
    else if (KeyType == WDI_CIPHER_KEY_TYPE_GROUP_KEY)
        Adapter->GroupKeyInstalled = TRUE;
    KeReleaseSpinLock(&Adapter->StationLock, OldIrql);
    return Status;
}

static
NDIS_STATUS
NTAPI
WdiResetStation(
    _In_ PWDI_ADAPTER Adapter,
    _In_ const DOT11_RESET_REQUEST *Reset)
{
    PWDI_PORT Port = WdiDefaultPort(Adapter);
    static const DOT11_MAC_ADDRESS Empty = {0};
    UCHAR Tlvs[16];
    UCHAR Defaults = !!Reset->bSetDefaultMIB;
    ULONG Length;
    NDIS_STATUS Status;

    if (!Port || Adapter->Connecting)
        return NDIS_STATUS_INVALID_STATE;

    if (Reset->dot11ResetType < dot11_reset_type_phy || Reset->dot11ResetType > dot11_reset_type_phy_and_mac)
        return NDIS_STATUS_INVALID_DATA;

    Length = WdiTlvPut(Tlvs, WDI_TLV_DOT11_RESET_PARAMETERS, &Defaults, sizeof(Defaults));
    if (Reset->dot11ResetType != dot11_reset_type_phy &&
        !RtlEqualMemory(Reset->dot11MacAddress, Empty, sizeof(Empty)))
    {
        if (Reset->dot11MacAddress[0] & 1)
            return NDIS_STATUS_INVALID_DATA;
        Length += WdiTlvPut(Tlvs + Length, WDI_TLV_CONFIGURED_MAC_ADDRESS,
                            Reset->dot11MacAddress, sizeof(Reset->dot11MacAddress));
    }

    Status = WdiSendCommand(Adapter, WDI_TASK_DOT11_RESET, Port->PortId, Tlvs, Length, TRUE, NULL);
    if (Status != NDIS_STATUS_SUCCESS)
        return Status;

    WdiClearAssociation(Adapter, NULL, DOT11_ASSOC_STATUS_DISASSOCIATED_BY_OS);
    Adapter->ReconnectAtResume = FALSE;
    if (Defaults && Reset->dot11ResetType != dot11_reset_type_phy)
    {
        Adapter->HasDesiredSsid = FALSE;
        Adapter->HasDesiredBssid = FALSE;
        Adapter->DesiredAuth = DOT11_AUTH_ALGO_80211_OPEN;
        Adapter->DesiredUnicastCipher = DOT11_CIPHER_ALGO_NONE;
        Adapter->DesiredMulticastCipher = DOT11_CIPHER_ALGO_NONE;
    }
    if (Adapter->DataHandlers.TalTxRxResetPortHandler)
        Adapter->DataHandlers.TalTxRxResetPortHandler(Adapter->TalTxRx, Port->PortId);

    return NDIS_STATUS_SUCCESS;
}

static
NDIS_STATUS
NTAPI
WdiSet(
    _In_ PWDI_ADAPTER Adapter,
    _In_ PNDIS_OID_REQUEST OidRequest)
{
    NDIS_OID Oid = OidRequest->DATA.SET_INFORMATION.Oid;
    PVOID Buffer = OidRequest->DATA.SET_INFORMATION.InformationBuffer;
    ULONG BufferLength = OidRequest->DATA.SET_INFORMATION.InformationBufferLength;

    OidRequest->DATA.SET_INFORMATION.BytesRead = 0;
    OidRequest->DATA.SET_INFORMATION.BytesNeeded = 0;
    if (BufferLength && !Buffer)
        return NDIS_STATUS_INVALID_DATA;

    switch (Oid)
    {
        case OID_DOT11_RESET_REQUEST:
        {
            NDIS_STATUS Status;

            if (BufferLength < sizeof(DOT11_RESET_REQUEST))
            {
                OidRequest->DATA.SET_INFORMATION.BytesNeeded = sizeof(DOT11_RESET_REQUEST);
                return NDIS_STATUS_INVALID_LENGTH;
            }

            Status = WdiResetStation(Adapter, Buffer);
            if (Status == NDIS_STATUS_SUCCESS)
                OidRequest->DATA.SET_INFORMATION.BytesRead = sizeof(DOT11_RESET_REQUEST);
            return Status;
        }

        case OID_DOT11_NIC_POWER_STATE:
        {
            BOOLEAN On;
            UCHAR Tlvs[8];
            ULONG Length;
            NDIS_STATUS Status;

            if (BufferLength < sizeof(On))
            {
                OidRequest->DATA.SET_INFORMATION.BytesNeeded = sizeof(On);
                return NDIS_STATUS_INVALID_LENGTH;
            }

            On = *(PBOOLEAN)Buffer != FALSE;
            if (On != Adapter->Caps.SoftwareRadioOn)
            {
                Length = WdiTlvPut(Tlvs, WDI_TLV_RADIO_STATE_PARAMETERS, &On, sizeof(On));
                Status = WdiSendCommand(Adapter, WDI_TASK_SET_RADIO_STATE, WDI_PORT_ID_ADAPTER,
                                        Tlvs, Length, TRUE, NULL);
                if (Status != NDIS_STATUS_SUCCESS)
                    return Status;

                Adapter->Caps.SoftwareRadioOn = On;
                if (!On)
                    WdiClearAssociation(Adapter, NULL, DOT11_ASSOC_STATUS_DISASSOCIATED_BY_OS);
            }

            Adapter->SoftwareRadioOff = !On;
            OidRequest->DATA.SET_INFORMATION.BytesRead = sizeof(On);
            return NDIS_STATUS_SUCCESS;
        }

        case OID_GEN_CURRENT_PACKET_FILTER:
        {
            PWDI_PORT Port = WdiDefaultPort(Adapter);
            UINT32 Filter;
            UCHAR Tlv[4 + sizeof(Filter)];
            NDIS_STATUS Status;

            if (BufferLength < sizeof(Filter))
            {
                OidRequest->DATA.SET_INFORMATION.BytesNeeded = sizeof(Filter);
                return NDIS_STATUS_INVALID_LENGTH;
            }
            if (Port == NULL || Port->NdisPortNumber != OidRequest->PortNumber)
                return NDIS_STATUS_INVALID_PORT;

            /* The four Ethernet receive flags have the same values in WDI. */
            RtlCopyMemory(&Filter, Buffer, sizeof(Filter));
            if (Filter & ~(WDI_PACKET_FILTER_DIRECTED | WDI_PACKET_FILTER_MULTICAST |
                           WDI_PACKET_FILTER_ALL_MULTICAST | WDI_PACKET_FILTER_BROADCAST))
            {
                return NDIS_STATUS_NOT_SUPPORTED;
            }

            WdiTlvPut(Tlv, WDI_TLV_PACKET_FILTER_PARAMETERS, &Filter, sizeof(Filter));
            Status = WdiSendCommand(Adapter, WDI_SET_RECEIVE_PACKET_FILTER, Port->PortId,
                                    Tlv, sizeof(Tlv), FALSE, NULL);
            if (Status == NDIS_STATUS_SUCCESS)
                OidRequest->DATA.SET_INFORMATION.BytesRead = sizeof(Filter);
            return Status;
        }

        case OID_DOT11_CURRENT_OPERATION_MODE:
        {
            PDOT11_CURRENT_OPERATION_MODE Mode = Buffer;

            if (BufferLength < sizeof(*Mode))
                return NDIS_STATUS_INVALID_LENGTH;
            Adapter->OperationMode = Mode->uCurrentOpMode;
            OidRequest->DATA.SET_INFORMATION.BytesRead = sizeof(*Mode);
            return NDIS_STATUS_SUCCESS;
        }

        case OID_DOT11_DESIRED_SSID_LIST:
        {
            PDOT11_SSID_LIST List = Buffer;

            if (BufferLength < (ULONG)FIELD_OFFSET(DOT11_SSID_LIST, SSIDs) + sizeof(DOT11_SSID))
                return NDIS_STATUS_INVALID_LENGTH;
            if (List->uNumOfEntries == 0 || List->SSIDs[0].uSSIDLength > sizeof(Adapter->DesiredSsid))
                return NDIS_STATUS_INVALID_DATA;

            Adapter->DesiredSsidLength = (UCHAR)List->SSIDs[0].uSSIDLength;
            RtlCopyMemory(Adapter->DesiredSsid, List->SSIDs[0].ucSSID, Adapter->DesiredSsidLength);
            Adapter->HasDesiredSsid = TRUE;
            OidRequest->DATA.SET_INFORMATION.BytesRead = BufferLength;
            return NDIS_STATUS_SUCCESS;
        }

        case OID_DOT11_DESIRED_BSSID_LIST:
        {
            PDOT11_BSSID_LIST List = Buffer;

            if (BufferLength < (ULONG)FIELD_OFFSET(DOT11_BSSID_LIST, BSSIDs) + sizeof(DOT11_MAC_ADDRESS))
            {
                Adapter->HasDesiredBssid = FALSE;
                OidRequest->DATA.SET_INFORMATION.BytesRead = BufferLength;
                return NDIS_STATUS_SUCCESS;
            }
            RtlCopyMemory(Adapter->DesiredBssid.Address, &List->BSSIDs[0], sizeof(Adapter->DesiredBssid.Address));
            Adapter->HasDesiredBssid = TRUE;
            OidRequest->DATA.SET_INFORMATION.BytesRead = BufferLength;
            return NDIS_STATUS_SUCCESS;
        }

        case OID_DOT11_ENABLED_AUTHENTICATION_ALGORITHM:
        {
            PDOT11_AUTH_ALGORITHM_LIST List = Buffer;

            if (BufferLength < (ULONG)FIELD_OFFSET(DOT11_AUTH_ALGORITHM_LIST, AlgorithmIds) + sizeof(DOT11_AUTH_ALGORITHM))
                return NDIS_STATUS_INVALID_LENGTH;
            if (List->uNumOfEntries != 0)
                Adapter->DesiredAuth = List->AlgorithmIds[0];
            OidRequest->DATA.SET_INFORMATION.BytesRead = BufferLength;
            return NDIS_STATUS_SUCCESS;
        }

        case OID_DOT11_ENABLED_UNICAST_CIPHER_ALGORITHM:
        {
            PDOT11_CIPHER_ALGORITHM_LIST List = Buffer;

            if (BufferLength < (ULONG)FIELD_OFFSET(DOT11_CIPHER_ALGORITHM_LIST, AlgorithmIds) + sizeof(DOT11_CIPHER_ALGORITHM))
                return NDIS_STATUS_INVALID_LENGTH;
            if (List->uNumOfEntries != 0)
                Adapter->DesiredUnicastCipher = List->AlgorithmIds[0];
            OidRequest->DATA.SET_INFORMATION.BytesRead = BufferLength;
            return NDIS_STATUS_SUCCESS;
        }

        case OID_DOT11_ENABLED_MULTICAST_CIPHER_ALGORITHM:
        {
            PDOT11_CIPHER_ALGORITHM_LIST List = Buffer;

            if (BufferLength < (ULONG)FIELD_OFFSET(DOT11_CIPHER_ALGORITHM_LIST, AlgorithmIds) + sizeof(DOT11_CIPHER_ALGORITHM))
                return NDIS_STATUS_INVALID_LENGTH;
            if (List->uNumOfEntries != 0)
                Adapter->DesiredMulticastCipher = List->AlgorithmIds[0];
            OidRequest->DATA.SET_INFORMATION.BytesRead = BufferLength;
            return NDIS_STATUS_SUCCESS;
        }

        case OID_DOT11_PORT_STATE_NOTIFICATION:
        {
            const DOT11_PORT_STATE_NOTIFICATION *State = Buffer;
            KIRQL OldIrql;

            if (BufferLength < sizeof(*State))
                return NDIS_STATUS_INVALID_LENGTH;
            if (State->Header.Type != NDIS_OBJECT_TYPE_DEFAULT ||
                State->Header.Revision != DOT11_PORT_STATE_NOTIFICATION_REVISION_1 ||
                State->Header.Size != sizeof(*State))
            {
                return NDIS_STATUS_INVALID_DATA;
            }

            KeAcquireSpinLock(&Adapter->StationLock, &OldIrql);
            if (!Adapter->Connected ||
                !RtlEqualMemory(State->PeerMac, &Adapter->ConnectedBssid, sizeof(State->PeerMac)) ||
                (State->bOpen && (!Adapter->PairwiseKeyInstalled || !Adapter->GroupKeyInstalled)))
            {
                KeReleaseSpinLock(&Adapter->StationLock, OldIrql);
                return NDIS_STATUS_INVALID_STATE;
            }
            Adapter->PortAuthorized = !!State->bOpen;
            KeReleaseSpinLock(&Adapter->StationLock, OldIrql);

            OidRequest->DATA.SET_INFORMATION.BytesRead = sizeof(*State);
            WdiIndicateLinkState(Adapter, State->bOpen);
            return NDIS_STATUS_SUCCESS;
        }

        case OID_DOT11_CIPHER_KEY_MAPPING_KEY:
        {
            PDOT11_CIPHER_KEY_MAPPING_KEY_VALUE Key = Buffer;
            PWDI_PORT Port = WdiDefaultPort(Adapter);

            if (BufferLength < (ULONG)FIELD_OFFSET(DOT11_CIPHER_KEY_MAPPING_KEY_VALUE, ucKey))
                return NDIS_STATUS_INVALID_LENGTH;
            if (Port == NULL)
                return NDIS_STATUS_INVALID_STATE;
            if ((ULONG)FIELD_OFFSET(DOT11_CIPHER_KEY_MAPPING_KEY_VALUE, ucKey) + Key->usKeyLength > BufferLength)
                return NDIS_STATUS_INVALID_LENGTH;
            if (Key->bDelete)
                return NDIS_STATUS_NOT_SUPPORTED;

            OidRequest->DATA.SET_INFORMATION.BytesRead = BufferLength;
            return WdiInstallCipherKey(Adapter, Port->PortId, WDI_CIPHER_KEY_TYPE_PAIRWISE_KEY,
                                       Key->AlgorithmId, Key->PeerMacAddr, 0,
                                       Key->ucKey, Key->usKeyLength);
        }

        case OID_DOT11_CIPHER_DEFAULT_KEY:
        {
            PDOT11_CIPHER_DEFAULT_KEY_VALUE Key = Buffer;
            PWDI_PORT Port = WdiDefaultPort(Adapter);

            if (BufferLength < (ULONG)FIELD_OFFSET(DOT11_CIPHER_DEFAULT_KEY_VALUE, ucKey))
                return NDIS_STATUS_INVALID_LENGTH;
            if (Port == NULL)
                return NDIS_STATUS_INVALID_STATE;
            if ((ULONG)FIELD_OFFSET(DOT11_CIPHER_DEFAULT_KEY_VALUE, ucKey) + Key->usKeyLength > BufferLength)
                return NDIS_STATUS_INVALID_LENGTH;
            if (Key->bDelete)
                return NDIS_STATUS_NOT_SUPPORTED;

            OidRequest->DATA.SET_INFORMATION.BytesRead = BufferLength;
            return WdiInstallCipherKey(Adapter, Port->PortId, WDI_CIPHER_KEY_TYPE_GROUP_KEY,
                                       Key->AlgorithmId, NULL, Key->uKeyIndex,
                                       Key->ucKey, Key->usKeyLength);
        }

        case OID_DOT11_CIPHER_DEFAULT_KEY_ID:
        {
            PWDI_PORT Port = WdiDefaultPort(Adapter);
            UCHAR Tlv[8];
            UINT32 KeyId;
            ULONG Length = 0;

            if (BufferLength < sizeof(UINT32))
                return NDIS_STATUS_INVALID_LENGTH;
            if (Port == NULL)
                return NDIS_STATUS_INVALID_STATE;

            KeyId = *(PULONG)Buffer;
            Length += WdiTlvPut(Tlv, WDI_TLV_DEFAULT_TX_KEY_ID_PARAMETERS, &KeyId, sizeof(KeyId));
            OidRequest->DATA.SET_INFORMATION.BytesRead = BufferLength;
            return WdiSendCommand(Adapter, WDI_SET_DEFAULT_KEY_ID, Port->PortId, Tlv, Length, FALSE, NULL);
        }

        case OID_DOT11_SCAN_REQUEST:
        {
            PWDI_PENDING_SCAN Scan;
            NDIS_STATUS Status;

            Status = WdiParseScanRequest(Buffer, BufferLength, &Scan);
            if (Status != NDIS_STATUS_SUCCESS)
            {
                DPRINT1("Scan request of %lu bytes refused (0x%x)\n", BufferLength, Status);
                return Status;
            }

            Scan->RequestId = OidRequest->RequestId;
            OidRequest->DATA.SET_INFORMATION.BytesRead = BufferLength;
            WdiStartScan(Adapter, Scan);
            return NDIS_STATUS_SUCCESS;
        }

        case OID_DOT11_CONNECT_REQUEST:
            OidRequest->DATA.SET_INFORMATION.BytesRead = BufferLength;
            return WdiStartConnect(Adapter);

        case OID_DOT11_DISCONNECT_REQUEST:
        {
            PWDI_PORT Port = WdiDefaultPort(Adapter);
            NDIS_STATUS Status;

            if (!Port || Adapter->Connecting)
                return NDIS_STATUS_INVALID_STATE;

            Status = WdiDisconnectStation(Adapter, Port);
            if (Status == NDIS_STATUS_SUCCESS)
            {
                Adapter->HasDesiredSsid = FALSE;
                Adapter->ReconnectAtResume = FALSE;
                OidRequest->DATA.SET_INFORMATION.BytesRead = BufferLength;
            }
            return Status;
        }

        case OID_DOT11_FLUSH_BSS_LIST:
        {
            KIRQL OldIrql;

            KeAcquireSpinLock(&Adapter->BssLock, &OldIrql);
            Adapter->BssCount = 0;
            KeReleaseSpinLock(&Adapter->BssLock, OldIrql);
            OidRequest->DATA.SET_INFORMATION.BytesRead = BufferLength;
            return NDIS_STATUS_SUCCESS;
        }

        default:
            return NDIS_STATUS_NOT_SUPPORTED;
    }
}

/**
 * @brief
 * The dot11 OIDs the management service sends the adapter.
 */
_Use_decl_annotations_
NDIS_STATUS
NTAPI
WdiHandleOidRequest(
    PWDI_ADAPTER Adapter,
    PNDIS_OID_REQUEST OidRequest)
{
    switch (OidRequest->RequestType)
    {
        case NdisRequestQueryInformation:
        case NdisRequestQueryStatistics:
            return WdiQuery(Adapter, OidRequest);

        case NdisRequestSetInformation:
            return WdiSet(Adapter, OidRequest);

        case NdisRequestMethod:
        {
            PDOT11_STATUS_INDICATION Result = OidRequest->DATA.METHOD_INFORMATION.InformationBuffer;
            NDIS_STATUS Status;

            if (OidRequest->DATA.METHOD_INFORMATION.Oid != OID_DOT11_RESET_REQUEST)
                return NDIS_STATUS_NOT_SUPPORTED;

            OidRequest->DATA.METHOD_INFORMATION.BytesRead = 0;
            OidRequest->DATA.METHOD_INFORMATION.BytesWritten = 0;
            OidRequest->DATA.METHOD_INFORMATION.BytesNeeded = 0;
            if (OidRequest->DATA.METHOD_INFORMATION.InputBufferLength < sizeof(DOT11_RESET_REQUEST) || !Result)
            {
                OidRequest->DATA.METHOD_INFORMATION.BytesNeeded = sizeof(DOT11_RESET_REQUEST);
                return NDIS_STATUS_INVALID_LENGTH;
            }
            if (OidRequest->DATA.METHOD_INFORMATION.OutputBufferLength < sizeof(*Result))
            {
                OidRequest->DATA.METHOD_INFORMATION.BytesNeeded = sizeof(*Result);
                return NDIS_STATUS_BUFFER_OVERFLOW;
            }

            Status = WdiResetStation(Adapter, (PDOT11_RESET_REQUEST)Result);
            Result->uStatusType = DOT11_STATUS_RESET_CONFIRM;
            Result->ndisStatus = Status;
            OidRequest->DATA.METHOD_INFORMATION.BytesRead = sizeof(DOT11_RESET_REQUEST);
            OidRequest->DATA.METHOD_INFORMATION.BytesWritten = sizeof(*Result);
            return Status;
        }

        default:
            return NDIS_STATUS_NOT_SUPPORTED;
    }
}
