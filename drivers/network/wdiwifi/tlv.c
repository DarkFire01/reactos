/*
 * PROJECT:     ReactOS WDI upper edge
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     WDI TLVs for bring-up messages
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "wdiwifi.h"
#include <wditypes.h>

#define NDEBUG
#include <debug.h>

/* A TLV is a 16-bit type and a 16-bit value length, then the value */
#define WDI_TLV_HEADER_LENGTH               4

/* Packed WDI_TLV_INTERFACE_CAPABILITIES lengths, by the WDI version that grew it */
#define WDI_INTERFACE_CAPS_V1_1_8           54
#define WDI_INTERFACE_CAPS_V1_0_20          51
#define WDI_INTERFACE_CAPS_V1_0_1           50
#define WDI_INTERFACE_CAPS_V1_0             49

#define WDI_DATAPATH_CAPS_LENGTH            18
#define WDI_PORT_ATTRIBUTES_LENGTH          8
#define WDI_CREATE_PORT_PARAMETERS_LENGTH   6
#define WDI_LINK_QUALITY_ENTRY_LENGTH       3
#define WDI_SCAN_MODE_LENGTH                10
#define WDI_SCAN_DWELL_TIME_LENGTH          12
#define WDI_RADIO_STATE_LENGTH              2

/* Dwell times of a scan nobody tuned, in milliseconds */
#define WDI_SCAN_ACTIVE_DWELL_MS            80
#define WDI_SCAN_PASSIVE_DWELL_MS           110
#define WDI_SCAN_MAX_TIME_MS                4000

/* The 802.11 element id of the SSID, first in a beacon or probe response body */
#define WDI_IE_SSID                         0

static
VOID
WdiWrite32(
    _Out_writes_bytes_(4) PUCHAR Buffer,
    _In_ UINT32 Value)
{
    Buffer[0] = (UCHAR)Value;
    Buffer[1] = (UCHAR)(Value >> 8);
    Buffer[2] = (UCHAR)(Value >> 16);
    Buffer[3] = (UCHAR)(Value >> 24);
}

static
UINT16
WdiRead16(
    _In_reads_bytes_(2) const UCHAR *Value)
{
    return (UINT16)(Value[0] | (Value[1] << 8));
}

static
UINT32
WdiRead32(
    _In_reads_bytes_(4) const UCHAR *Value)
{
    return (UINT32)Value[0] | ((UINT32)Value[1] << 8) | ((UINT32)Value[2] << 16) | ((UINT32)Value[3] << 24);
}

/**
 * @brief
 * Writes one TLV, or just measures it when there is no buffer.
 *
 * @return
 * The TLV's length, header included.
 */
_Use_decl_annotations_
ULONG
NTAPI
WdiTlvPut(
    PUCHAR Buffer,
    UINT16 Type,
    const VOID *Value,
    UINT16 Length)
{
    if (Buffer != NULL)
    {
        Buffer[0] = (UCHAR)Type;
        Buffer[1] = (UCHAR)(Type >> 8);
        Buffer[2] = (UCHAR)Length;
        Buffer[3] = (UCHAR)(Length >> 8);
        if (Length != 0)
            RtlCopyMemory(Buffer + WDI_TLV_HEADER_LENGTH, Value, Length);
    }

    return WDI_TLV_HEADER_LENGTH + Length;
}

/* Adds a TLV at the end of what a builder wrote so far */
static
VOID
WdiTlvAppend(
    _Out_writes_bytes_opt_(*Length + 4 + ValueLength) PUCHAR Buffer,
    _Inout_ PULONG Length,
    _In_ UINT16 Type,
    _In_reads_bytes_(ValueLength) const VOID *Value,
    _In_ UINT16 ValueLength)
{
    *Length += WdiTlvPut(Buffer != NULL ? Buffer + *Length : NULL, Type, Value, ValueLength);
}

/**
 * @brief
 * Steps to the next TLV in a run of TLVs.
 *
 * @return
 * TRUE with the TLV, or FALSE at the end of the run or where it overruns.
 */
_Use_decl_annotations_
BOOLEAN
NTAPI
WdiTlvNext(
    const UCHAR *Tlvs,
    ULONG Length,
    PULONG Offset,
    PUSHORT Type,
    const UCHAR **Value,
    PUSHORT ValueLength)
{
    ULONG At = *Offset;
    UINT16 ThisLength;

    if (At > Length || Length - At < WDI_TLV_HEADER_LENGTH)
        return FALSE;

    ThisLength = WdiRead16(Tlvs + At + 2);
    if (ThisLength > Length - At - WDI_TLV_HEADER_LENGTH)
        return FALSE;

    *Type = WdiRead16(Tlvs + At);
    *Value = Tlvs + At + WDI_TLV_HEADER_LENGTH;
    *ValueLength = ThisLength;
    *Offset = At + WDI_TLV_HEADER_LENGTH + ThisLength;
    return TRUE;
}

/**
 * @brief
 * Finds the first TLV of a type in a run of TLVs.
 *
 * @return
 * TRUE when found. A run that overruns its length ends the search.
 */
_Use_decl_annotations_
BOOLEAN
NTAPI
WdiTlvFind(
    const UCHAR *Tlvs,
    ULONG Length,
    UINT16 Type,
    const UCHAR **Value,
    PUSHORT ValueLength)
{
    ULONG Offset = 0;
    UINT16 ThisType;
    UINT16 ThisLength;

    *Value = NULL;
    *ValueLength = 0;

    while (Length - Offset >= WDI_TLV_HEADER_LENGTH)
    {
        ThisType = WdiRead16(Tlvs + Offset);
        ThisLength = WdiRead16(Tlvs + Offset + 2);
        Offset += WDI_TLV_HEADER_LENGTH;

        if (ThisLength > Length - Offset)
        {
            DPRINT1("TLV 0x%x claims %u bytes, %lu left\n", ThisType, ThisLength, Length - Offset);
            return FALSE;
        }

        if (ThisType == Type)
        {
            *Value = Tlvs + Offset;
            *ValueLength = ThisLength;
            return TRUE;
        }

        Offset += ThisLength;
    }

    return FALSE;
}

static
ULONG
WdiInterfaceCapsLength(
    _In_ ULONG PeerVersion)
{
    if (PeerVersion >= WDI_VERSION_1_1_8)
        return WDI_INTERFACE_CAPS_V1_1_8;
    if (PeerVersion >= WDI_VERSION_1_0_20)
        return WDI_INTERFACE_CAPS_V1_0_20;
    if (PeerVersion >= WDI_VERSION_1_0_1)
        return WDI_INTERFACE_CAPS_V1_0_1;
    return WDI_INTERFACE_CAPS_V1_0;
}

static
NDIS_STATUS
NTAPI
WdiReadNativeCapabilities(
    _In_reads_bytes_(Length) const UCHAR *Tlvs,
    _In_ ULONG Length,
    _Inout_ PWDI_CAPABILITIES Caps)
{
    const UCHAR *Attributes;
    const UCHAR *Entry;
    const UCHAR *Value;
    const UCHAR *Unicast;
    const UCHAR *Multicast;
    USHORT AttributesLength;
    USHORT EntryLength;
    USHORT Size;
    USHORT UnicastSize;
    USHORT MulticastSize;
    USHORT Type;
    ULONG Offset = 0;
    ULONG Count = 0;
    ULONG Index = 0;
    SIZE_T Bytes;
    PUCHAR Lists;
    PDOT11_PHY_ATTRIBUTES Phy;
    PDOT11_EXTSTA_ATTRIBUTES Station = &Caps->Station;

    if (!WdiTlvFind(Tlvs, Length, WDI_TLV_STATION_ATTRIBUTES, &Attributes, &AttributesLength))
        return NDIS_STATUS_INVALID_DATA;

    WdiTlvFind(Attributes, AttributesLength, WDI_TLV_UNICAST_ALGORITHM_LIST, &Unicast, &UnicastSize);
    WdiTlvFind(Attributes, AttributesLength, WDI_TLV_MULTICAST_DATA_ALGORITHM_LIST, &Multicast, &MulticastSize);
    if (UnicastSize % sizeof(DOT11_AUTH_CIPHER_PAIR) || MulticastSize % sizeof(DOT11_AUTH_CIPHER_PAIR))
        return NDIS_STATUS_INVALID_DATA;

    while (WdiTlvNext(Tlvs, Length, &Offset, &Type, &Entry, &EntryLength))
    {
        if (Type == WDI_TLV_PHY_INFO &&
            WdiTlvFind(Entry, EntryLength, WDI_TLV_PHY_CAPABILITIES, &Value, &Size) && Size >= sizeof(ULONG))
        {
            Count++;
        }
    }

    if (Offset != Length || Count > (MAXLONG - UnicastSize - MulticastSize) / sizeof(*Phy))
        return NDIS_STATUS_INVALID_DATA;

    Bytes = Count * sizeof(*Phy) + UnicastSize + MulticastSize;
    if (!Bytes)
        return NDIS_STATUS_SUCCESS;

    Caps->NativeStorage = ExAllocatePoolWithTag(NonPagedPool, Bytes, WDI_TAG);
    if (!Caps->NativeStorage)
        return NDIS_STATUS_RESOURCES;

    RtlZeroMemory(Caps->NativeStorage, Bytes);
    Caps->PhyCount = Count;
    Caps->Phys = Count ? Caps->NativeStorage : NULL;
    Lists = (PUCHAR)Caps->NativeStorage + Count * sizeof(*Phy);
    Station->Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
    Station->Header.Revision = DOT11_EXTSTA_ATTRIBUTES_REVISION_4;
    Station->Header.Size = sizeof(*Station);
    if (UnicastSize)
    {
        Station->pInfraSupportedUcastAlgoPairs = (PDOT11_AUTH_CIPHER_PAIR)Lists;
        Station->uInfraNumSupportedUcastAlgoPairs = UnicastSize / sizeof(DOT11_AUTH_CIPHER_PAIR);
        RtlCopyMemory(Lists, Unicast, UnicastSize);
        Lists += UnicastSize;
    }
    if (MulticastSize)
    {
        Station->pInfraSupportedMcastAlgoPairs = (PDOT11_AUTH_CIPHER_PAIR)Lists;
        Station->uInfraNumSupportedMcastAlgoPairs = MulticastSize / sizeof(DOT11_AUTH_CIPHER_PAIR);
        RtlCopyMemory(Lists, Multicast, MulticastSize);
    }

    Offset = 0;
    while (WdiTlvNext(Tlvs, Length, &Offset, &Type, &Entry, &EntryLength))
    {
        if (Type != WDI_TLV_PHY_INFO ||
            !WdiTlvFind(Entry, EntryLength, WDI_TLV_PHY_CAPABILITIES, &Value, &Size) || Size < sizeof(ULONG))
        {
            continue;
        }

        Phy = &Caps->Phys[Index++];
        Phy->Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
        Phy->Header.Revision = DOT11_PHY_ATTRIBUTES_REVISION_1;
        Phy->Header.Size = sizeof(*Phy);
        Phy->PhyType = (DOT11_PHY_TYPE)WdiRead32(Value);
        Phy->bHardwarePhyState = Caps->HardwareRadioOn;
        Phy->bSoftwarePhyState = Caps->SoftwareRadioOn;
        if (Size >= 17)
        {
            Phy->bCFPollable = Value[4];
            Phy->uMPDUMaxLength = WdiRead32(Value + 5);
            Phy->TempType = WdiRead32(Value + 9);
            Phy->DiversitySupport = WdiRead32(Value + 13);
        }
        if (WdiTlvFind(Entry, EntryLength, WDI_TLV_PHY_DATA_RATE_LIST, &Value, &Size))
        {
            while (Size >= 3 && Phy->uNumDataRateMappingEntries < RTL_NUMBER_OF(Phy->DataRateMappingEntries))
            {
                ULONG Rate = Phy->uNumDataRateMappingEntries++;
                PDOT11_DATA_RATE_MAPPING_ENTRY Map = &Phy->DataRateMappingEntries[Rate];

                Map->ucDataRateIndex = (UCHAR)(Rate + 1);
                Map->ucDataRateFlag = Value[0];
                Map->usDataRateValue = WdiRead16(Value + 1);
                Value += 3;
                Size -= 3;
            }
        }
    }
    return NDIS_STATUS_SUCCESS;
}

/**
 * @brief
 * Pulls what bring-up needs out of a WDI_GET_ADAPTER_CAPABILITIES response.
 *
 * @param[in] PeerVersion
 * The miniport's WDI version, which picks the layout of versioned TLVs.
 *
 * @param[in] Tlvs
 * The TLVs after the response header.
 *
 * @param[in] Length
 * Their length.
 *
 * @param[out] Caps
 * The capabilities.
 *
 * @return
 * NDIS_STATUS_SUCCESS, or NDIS_STATUS_INVALID_DATA when a required TLV is
 * missing or the wrong size.
 */
_Use_decl_annotations_
NDIS_STATUS
NTAPI
WdiParseCapabilities(
    ULONG PeerVersion,
    const UCHAR *Tlvs,
    ULONG Length,
    PWDI_CAPABILITIES Caps)
{
    const UCHAR *Attributes;
    const UCHAR *Value;
    USHORT AttributesLength;
    USHORT ValueLength;
    CHAR Firmware[64];

    RtlZeroMemory(Caps, sizeof(*Caps));

    if (!WdiTlvFind(Tlvs, Length, WDI_TLV_INTERFACE_ATTRIBUTES, &Attributes, &AttributesLength))
    {
        DPRINT1("No interface attributes\n");
        return NDIS_STATUS_INVALID_DATA;
    }

    if (!WdiTlvFind(Attributes, AttributesLength, WDI_TLV_INTERFACE_CAPABILITIES, &Value, &ValueLength) ||
        ValueLength != WdiInterfaceCapsLength(PeerVersion))
    {
        DPRINT1("Interface capabilities missing or %u bytes for WDI 0x%lx\n", ValueLength, PeerVersion);
        return NDIS_STATUS_INVALID_DATA;
    }

    Caps->MtuSize = WdiRead32(Value + 0);
    Caps->MaxMulticastListSize = WdiRead32(Value + 4);
    Caps->BackFillSize = WdiRead16(Value + 8);
    RtlCopyMemory(Caps->PermanentAddress.Address, Value + 10, sizeof(Caps->PermanentAddress.Address));
    Caps->MaxTxRate = WdiRead32(Value + 16);
    Caps->MaxRxRate = WdiRead32(Value + 20);
    Caps->HardwareRadioOn = Value[24] != 0;
    Caps->SoftwareRadioOn = Value[25] != 0;
    Caps->ActionFramesSupported = Value[28] != 0;
    Caps->NonWdiOidsSupported = Value[45] != 0;

    if (!WdiTlvFind(Attributes, AttributesLength, WDI_TLV_FIRMWARE_VERSION, &Value, &ValueLength))
    {
        DPRINT1("No firmware version\n");
        return NDIS_STATUS_INVALID_DATA;
    }

    RtlZeroMemory(Firmware, sizeof(Firmware));
    RtlCopyMemory(Firmware, Value, min(ValueLength, sizeof(Firmware) - 1));
    DPRINT1("WLAN firmware %s, MAC %02x:%02x:%02x:%02x:%02x:%02x, radio hardware %s software %s\n",
            Firmware,
            Caps->PermanentAddress.Address[0], Caps->PermanentAddress.Address[1],
            Caps->PermanentAddress.Address[2], Caps->PermanentAddress.Address[3],
            Caps->PermanentAddress.Address[4], Caps->PermanentAddress.Address[5],
            Caps->HardwareRadioOn ? "on" : "off",
            Caps->SoftwareRadioOn ? "on" : "off");

    /* The data path description is optional */
    if (WdiTlvFind(Tlvs, Length, WDI_TLV_DATAPATH_ATTRIBUTES, &Attributes, &AttributesLength) &&
        WdiTlvFind(Attributes, AttributesLength, WDI_TLV_DATAPATH_CAPABILITIES, &Value, &ValueLength))
    {
        if (ValueLength != WDI_DATAPATH_CAPS_LENGTH)
        {
            DPRINT1("Data path capabilities are %u bytes\n", ValueLength);
            return NDIS_STATUS_INVALID_DATA;
        }

        Caps->HasDataPath = TRUE;
        Caps->InterconnectType = WdiRead32(Value + 0);
        Caps->MaxNumPeers = Value[4];
        Caps->TxTargetPriorityQueueing = Value[5];
        Caps->TxMaxScatterGatherElements = WdiRead16(Value + 6);
        Caps->TxExplicitSendComplete = Value[8];
        Caps->TxMinEffectiveFrameSize = WdiRead16(Value + 9);
        Caps->TxFrameSizeGranularity = WdiRead16(Value + 11);
        Caps->RxTxForwarding = Value[13];
        Caps->RxMaxThroughput = WdiRead32(Value + 14);
    }

    return WdiReadNativeCapabilities(Tlvs, Length, Caps);
}

/**
 * @brief
 * Builds the TLVs of WDI_SET_ADAPTER_CONFIGURATION, or measures them.
 *
 * @param[in] Adapter
 * The adapter, for its registry knobs and WDI version.
 *
 * @param[in] ConfiguredAddress
 * A locally administered address from the registry, if one is set.
 *
 * @param[out] Buffer
 * Where the TLVs go, or NULL to measure.
 *
 * @return
 * The length of the TLVs.
 */
_Use_decl_annotations_
ULONG
NTAPI
WdiBuildAdapterConfiguration(
    PWDI_ADAPTER Adapter,
    PCWDI_MAC_ADDRESS ConfiguredAddress,
    PUCHAR Buffer)
{
    /* Signal bar 0 below link quality 50, bar 1 from there up */
    static const UCHAR LinkQualityBars[2][WDI_LINK_QUALITY_ENTRY_LENGTH] =
    {
        { 0, 49, 0 },
        { 50, 100, 1 }
    };
    UINT32 Threshold = Adapter->UnreachableThreshold;
    UINT32 NloScanMode = WDI_SCAN_TYPE_AUTO;
    UCHAR PldrSupport = FALSE;
    ULONG Length = 0;

    if (ConfiguredAddress != NULL)
    {
        WdiTlvAppend(Buffer, &Length, WDI_TLV_CONFIGURED_MAC_ADDRESS,
                     ConfiguredAddress->Address, sizeof(ConfiguredAddress->Address));
    }

    WdiTlvAppend(Buffer, &Length, WDI_TLV_UNREACHABLE_DETECTION_THRESHOLD, &Threshold, sizeof(Threshold));
    WdiTlvAppend(Buffer, &Length, WDI_TLV_LINK_QUALITY_BAR_MAP, LinkQualityBars, sizeof(LinkQualityBars));
    WdiTlvAppend(Buffer, &Length, WDI_TLV_ADAPTER_NLO_SCAN_MODE, &NloScanMode, sizeof(NloScanMode));

    if (Adapter->PeerVersion >= WDI_VERSION_1_0_10)
        WdiTlvAppend(Buffer, &Length, WDI_TLV_PLDR_SUPPORT, &PldrSupport, sizeof(PldrSupport));

    return Length;
}

/**
 * @brief
 * Builds the TLVs of WDI_TASK_CREATE_PORT, or measures them.
 *
 * @return
 * The length of the TLVs.
 */
_Use_decl_annotations_
ULONG
NTAPI
WdiBuildCreatePort(
    UINT16 OpModeMask,
    NDIS_PORT_NUMBER NdisPortNumber,
    PUCHAR Buffer)
{
    UCHAR Parameters[WDI_CREATE_PORT_PARAMETERS_LENGTH];

    Parameters[0] = (UCHAR)OpModeMask;
    Parameters[1] = (UCHAR)(OpModeMask >> 8);
    Parameters[2] = (UCHAR)NdisPortNumber;
    Parameters[3] = (UCHAR)(NdisPortNumber >> 8);
    Parameters[4] = (UCHAR)(NdisPortNumber >> 16);
    Parameters[5] = (UCHAR)(NdisPortNumber >> 24);

    return WdiTlvPut(Buffer, WDI_TLV_CREATE_PORT_PARAMETERS, Parameters, sizeof(Parameters));
}

/**
 * @brief
 * Reads the port a WDI_INDICATION_CREATE_PORT_COMPLETE describes.
 *
 * @return
 * NDIS_STATUS_SUCCESS, or NDIS_STATUS_INVALID_DATA without port attributes.
 */
_Use_decl_annotations_
NDIS_STATUS
NTAPI
WdiParsePortAttributes(
    const UCHAR *Tlvs,
    ULONG Length,
    PWDI_MAC_ADDRESS Address,
    WDI_PORT_ID *PortId)
{
    const UCHAR *Value;
    USHORT ValueLength;

    if (!WdiTlvFind(Tlvs, Length, WDI_TLV_PORT_ATTRIBUTES, &Value, &ValueLength) ||
        ValueLength != WDI_PORT_ATTRIBUTES_LENGTH)
    {
        return NDIS_STATUS_INVALID_DATA;
    }

    RtlCopyMemory(Address->Address, Value, sizeof(Address->Address));
    *PortId = WdiRead16(Value + 6);
    return NDIS_STATUS_SUCCESS;
}

/**
 * @brief
 * Builds the TLVs of a WDI_TASK_SCAN, or measures them. One pass with the
 * default dwell times, results indicated as they come.
 *
 * @param[in] Scan
 * The BSSID, SSIDs, IEs, scan type and trigger the request asked for.
 *
 * @param[out] Buffer
 * Where the TLVs go, or NULL to measure.
 *
 * @return
 * The length of the TLVs.
 */
_Use_decl_annotations_
ULONG
NTAPI
WdiBuildScan(
    PCWDI_PENDING_SCAN Scan,
    PUCHAR Buffer)
{
    UCHAR Mode[WDI_SCAN_MODE_LENGTH];
    UCHAR Dwell[WDI_SCAN_DWELL_TIME_LENGTH];
    ULONG Length = 0;
    ULONG i;

    Mode[0] = 1;
    WdiWrite32(Mode + 1, Scan->ScanType);
    Mode[5] = TRUE;
    WdiWrite32(Mode + 6, Scan->Trigger);

    WdiWrite32(Dwell + 0, WDI_SCAN_ACTIVE_DWELL_MS);
    WdiWrite32(Dwell + 4, WDI_SCAN_PASSIVE_DWELL_MS);
    WdiWrite32(Dwell + 8, WDI_SCAN_MAX_TIME_MS);

    WdiTlvAppend(Buffer, &Length, WDI_TLV_BSSID, Scan->Bssid.Address, sizeof(Scan->Bssid.Address));

    /* Without SSIDs in the request an empty one asks for every network */
    if (Scan->SsidCount == 0)
        WdiTlvAppend(Buffer, &Length, WDI_TLV_SSID, NULL, 0);
    for (i = 0; i < Scan->SsidCount; i++)
    {
        WdiTlvAppend(Buffer, &Length, WDI_TLV_SSID,
                     Scan->Ssids[i].ucSSID, (UINT16)Scan->Ssids[i].uSSIDLength);
    }

    if (Scan->IeLength != 0)
        WdiTlvAppend(Buffer, &Length, WDI_TLV_VENDOR_SPECIFIC_IE, Scan->Ies, (UINT16)Scan->IeLength);

    WdiTlvAppend(Buffer, &Length, WDI_TLV_SCAN_MODE, Mode, sizeof(Mode));
    WdiTlvAppend(Buffer, &Length, WDI_TLV_SCAN_DWELL_TIME, Dwell, sizeof(Dwell));

    return Length;
}

/**
 * @brief
 * Reads the radio state from a WDI_INDICATION_RADIO_STATUS.
 *
 * @return
 * TRUE when the indication carries a radio state.
 */
_Use_decl_annotations_
BOOLEAN
NTAPI
WdiParseRadioStatus(
    const UCHAR *Tlvs,
    ULONG Length,
    PBOOLEAN HardwareOn,
    PBOOLEAN SoftwareOn)
{
    const UCHAR *Value;
    USHORT ValueLength;

    *HardwareOn = FALSE;
    *SoftwareOn = FALSE;

    if (!WdiTlvFind(Tlvs, Length, WDI_TLV_RADIO_STATE, &Value, &ValueLength) ||
        ValueLength != WDI_RADIO_STATE_LENGTH)
    {
        return FALSE;
    }

    *HardwareOn = Value[0] != 0;
    *SoftwareOn = Value[1] != 0;
    return TRUE;
}

/**
 * @brief
 * Logs TLV type and size. Values can contain key material.
 *
 * @param[in] What
 * What the TLVs belong to, for the first line.
 *
 * @param[in] MessageId
 * The WDI message they came with.
 *
 * @param[in] Tlvs
 * The TLVs after the WDI header.
 *
 * @param[in] Length
 * Their length.
 */
_Use_decl_annotations_
VOID
NTAPI
WdiLogTlvs(
    PCSTR What,
    UINT16 MessageId,
    const UCHAR *Tlvs,
    ULONG Length)
{
    const UCHAR *Value;
    USHORT ValueLength;
    USHORT Type;
    ULONG Offset = 0;

    DPRINT1("%s %u, %lu TLV bytes\n", What, MessageId, Length);
    while (WdiTlvNext(Tlvs, Length, &Offset, &Type, &Value, &ValueLength))
        DPRINT1("  TLV 0x%x, %u bytes\n", Type, ValueLength);

    if (Offset != Length)
        DPRINT1("  %lu bytes at %lu do not parse as a TLV\n", Length - Offset, Offset);
}

/* The SSID element of a beacon or probe response body */
static
VOID
WdiFrameSsid(
    _In_reads_bytes_(Length) const UCHAR *Body,
    _In_ ULONG Length,
    _Inout_ PWDI_BSS Bss)
{
    ULONG Offset = WDI_FRAME_BODY_FIXED_LENGTH;
    UCHAR ElementLength;

    while (Offset + 2 <= Length)
    {
        ElementLength = Body[Offset + 1];
        if (Offset + 2 + ElementLength > Length)
            return;

        if (Body[Offset] == WDI_IE_SSID)
        {
            if (ElementLength <= sizeof(Bss->Ssid))
            {
                RtlCopyMemory(Bss->Ssid, Body + Offset + 2, ElementLength);
                Bss->SsidLength = ElementLength;
            }
            return;
        }

        Offset += 2 + ElementLength;
    }
}

/* Keeps a beacon or probe response body: the SSID, the capability field and
   as much of the raw body as fits, for the security elements */
static
VOID
WdiFrameCapture(
    _In_reads_bytes_(Length) const UCHAR *Body,
    _In_ ULONG Length,
    _Inout_ PWDI_BSS Bss)
{
    ULONG Copy = min(Length, sizeof(Bss->Beacon));

    RtlCopyMemory(Bss->Beacon, Body, Copy);
    Bss->BeaconLength = (UINT16)Copy;
    Bss->FrameTruncated = (Copy < Length);

    /* The capability field follows the 8 byte timestamp and 2 byte interval */
    if (Length >= WDI_FRAME_BODY_FIXED_LENGTH)
        Bss->Capability = WdiRead16(Body + 10);

    WdiFrameSsid(Body, Length, Bss);
}

/**
 * @brief
 * Reads one WDI_TLV_BSS_ENTRY from a BSS list indication.
 *
 * @return
 * TRUE when the entry has a BSSID.
 */
_Use_decl_annotations_
BOOLEAN
NTAPI
WdiParseBssEntry(
    const UCHAR *Entry,
    ULONG Length,
    PWDI_BSS Bss)
{
    const UCHAR *Value;
    USHORT ValueLength;

    RtlZeroMemory(Bss, sizeof(*Bss));

    if (!WdiTlvFind(Entry, Length, WDI_TLV_BSSID, &Value, &ValueLength) ||
        ValueLength != sizeof(Bss->Bssid.Address))
    {
        return FALSE;
    }
    RtlCopyMemory(Bss->Bssid.Address, Value, sizeof(Bss->Bssid.Address));

    if (WdiTlvFind(Entry, Length, WDI_TLV_BSS_ENTRY_SIGNAL_INFO, &Value, &ValueLength) &&
        ValueLength == WDI_SIGNAL_INFO_LENGTH)
    {
        Bss->Rssi = (INT32)WdiRead32(Value);
        Bss->LinkQuality = WdiRead32(Value + 4);
    }

    if (WdiTlvFind(Entry, Length, WDI_TLV_BSS_ENTRY_CHANNEL_INFO, &Value, &ValueLength) &&
        ValueLength == WDI_CHANNEL_INFO_LENGTH)
    {
        Bss->Channel = WdiRead32(Value);
        Bss->BandId = WdiRead32(Value + 4);
    }

    /* A probe response first, since a directed probe reveals hidden names,
       then the beacon. Both carry the capability and the security elements */
    if (WdiTlvFind(Entry, Length, WDI_TLV_PROBE_RESPONSE_FRAME, &Value, &ValueLength))
    {
        WdiFrameCapture(Value, ValueLength, Bss);
        Bss->FrameIsProbe = TRUE;
    }
    if ((Bss->SsidLength == 0 || Bss->BeaconLength == 0) &&
        WdiTlvFind(Entry, Length, WDI_TLV_BEACON_FRAME, &Value, &ValueLength))
    {
        WdiFrameCapture(Value, ValueLength, Bss);
        Bss->FrameIsProbe = FALSE;
    }

    if (WdiTlvFind(Entry, Length, WDI_TLV_BSS_ENTRY_DEVICE_CONTEXT, &Value, &ValueLength) &&
        ValueLength <= sizeof(Bss->Context))
    {
        RtlCopyMemory(Bss->Context, Value, ValueLength);
        Bss->ContextLength = ValueLength;
    }

    return TRUE;
}
