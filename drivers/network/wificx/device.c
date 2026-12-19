/*
 * PROJECT:     ReactOS WiFiCx
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The WiFi device, its capabilities and its adapters
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "wificxp.h"

#define NDEBUG
#include <debug.h>

static EVT_WDFCX_DEVICE_PRE_D0_ENTRY WxEvtPreD0Entry;
static EVT_WDFCX_DEVICE_POST_D0_ENTRY_POST_HARDWARE_ENABLED WxEvtPostD0EntryPostHardwareEnabled;
static EVT_WDFCX_DEVICE_POST_SELF_MANAGED_IO_INIT WxEvtPostSelfManagedIoInit;
static EVT_WDFCX_DEVICE_POST_SELF_MANAGED_IO_RESTART_EX WxEvtPostSelfManagedIoRestartEx;
static EVT_WDFCX_DEVICE_POST_SELF_MANAGED_IO_SUSPEND_EX WxEvtPostSelfManagedIoSuspendEx;
static EVT_WDFCX_DEVICE_POST_D0_EXIT_PRE_HARDWARE_DISABLED WxEvtPostD0ExitPreHardwareDisabled;
static EVT_WDFCX_DEVICE_POST_D0_EXIT WxEvtPostD0Exit;
static EVT_WDFCX_DEVICE_POST_SELF_MANAGED_IO_CLEANUP WxEvtPostSelfManagedIoCleanup;
static EVT_WDFCX_DEVICE_PRE_SURPRISE_REMOVAL WxEvtPreSurpriseRemoval;
static EVT_WDFCX_DEVICE_POST_ARM_WAKE_FROM_S0 WxEvtPostArmWakeFromS0;
static EVT_WDFCX_DEVICE_POST_ARM_WAKE_FROM_SX WxEvtPostArmWakeFromSx;
static EVT_WDFCX_DEVICE_PRE_DISARM_WAKE_FROM_S0 WxEvtPreDisarmWakeFromS0;
static EVT_WDFCX_DEVICE_PRE_DISARM_WAKE_FROM_SX WxEvtPreDisarmWakeFromSx;
static EVT_WDFCX_DEVICE_POST_DISARM_WAKE_FROM_S0 WxEvtPostDisarmWakeFromS0;
static EVT_WDFCX_DEVICE_POST_DISARM_WAKE_FROM_SX WxEvtPostDisarmWakeFromSx;
static EVT_WDF_OBJECT_CONTEXT_CLEANUP WxEvtDeviceCleanup;

/* Bring-up and teardown */

/**
 * @brief
 * Sets the class extension's PnP and power callbacks on a device the client
 * is about to create.
 */
_Use_decl_annotations_
NTSTATUS
NTAPI
WxDeviceInitConfig(
    PWX_CLIENT Client,
    PWDFDEVICE_INIT DeviceInit)
{
    WDFCX_POWER_POLICY_EVENT_CALLBACKS PolicyCallbacks;
    WDFCX_PNPPOWER_EVENT_CALLBACKS PnpCallbacks;
    PWDFCXDEVICE_INIT CxInit;

    UNREFERENCED_PARAMETER(Client);

    CxInit = WdfCxDeviceInitAllocate(DeviceInit);
    if (!CxInit)
        return STATUS_INSUFFICIENT_RESOURCES;

    WDFCX_PNPPOWER_EVENT_CALLBACKS_INIT(&PnpCallbacks);
    PnpCallbacks.EvtCxDevicePreD0Entry = WxEvtPreD0Entry;
    PnpCallbacks.EvtCxDevicePostD0EntryPostHardwareEnabled = WxEvtPostD0EntryPostHardwareEnabled;
    PnpCallbacks.EvtCxDevicePostSelfManagedIoInit = WxEvtPostSelfManagedIoInit;
    PnpCallbacks.EvtCxDevicePostSelfManagedIoRestartEx = WxEvtPostSelfManagedIoRestartEx;
    PnpCallbacks.EvtCxDevicePostSelfManagedIoSuspendEx = WxEvtPostSelfManagedIoSuspendEx;
    PnpCallbacks.EvtCxDevicePostD0ExitPreHardwareDisabled = WxEvtPostD0ExitPreHardwareDisabled;
    PnpCallbacks.EvtCxDevicePostD0Exit = WxEvtPostD0Exit;
    PnpCallbacks.EvtCxDevicePostSelfManagedIoCleanup = WxEvtPostSelfManagedIoCleanup;
    PnpCallbacks.EvtCxDevicePreSurpriseRemoval = WxEvtPreSurpriseRemoval;
    WdfCxDeviceInitSetPnpPowerEventCallbacks(CxInit, &PnpCallbacks);

    WDFCX_POWER_POLICY_EVENT_CALLBACKS_INIT(&PolicyCallbacks);
    PolicyCallbacks.EvtCxDevicePostArmWakeFromS0 = WxEvtPostArmWakeFromS0;
    PolicyCallbacks.EvtCxDevicePostArmWakeFromSx = WxEvtPostArmWakeFromSx;
    PolicyCallbacks.EvtCxDevicePreDisarmWakeFromS0 = WxEvtPreDisarmWakeFromS0;
    PolicyCallbacks.EvtCxDevicePreDisarmWakeFromSx = WxEvtPreDisarmWakeFromSx;
    PolicyCallbacks.EvtCxDevicePostDisarmWakeFromS0 = WxEvtPostDisarmWakeFromS0;
    PolicyCallbacks.EvtCxDevicePostDisarmWakeFromSx = WxEvtPostDisarmWakeFromSx;
    WdfCxDeviceInitSetPowerPolicyEventCallbacks(CxInit, &PolicyCallbacks);

    return STATUS_SUCCESS;
}

/* The upper edge starts out the way an adapter registry without overrides leaves it */
static
VOID
WxInitializeUe(
    _In_ PWX_DEVICE WxDevice)
{
    PWDI_ADAPTER Ue = &WxDevice->Ue;

    Ue->PeerVersion = WxDevice->Config.WdiVersion;
    Ue->SendRequest = WxSendRequest;
    Ue->ClientPowersDevice = TRUE;
    WdiInitializeCommands(Ue);
    KeInitializeEvent(&Ue->ScanIdle, NotificationEvent, TRUE);
    KeInitializeEvent(&Ue->ConnectIdle, NotificationEvent, TRUE);
    KeInitializeSpinLock(&Ue->BssLock);

    Ue->TaskTimeout = 30000;
    Ue->CommandTimeout = 10000;
    Ue->UnreachableThreshold = 3000;
    Ue->DesiredAuth = DOT11_AUTH_ALGO_80211_OPEN;
    Ue->DesiredUnicastCipher = DOT11_CIPHER_ALGO_NONE;
    Ue->DesiredMulticastCipher = DOT11_CIPHER_ALGO_NONE;
}

/**
 * @brief
 * Makes a client device a WiFi device once it exists.
 */
_Use_decl_annotations_
NTSTATUS
NTAPI
WxDeviceInitialize(
    PWX_CLIENT Client,
    WDFDEVICE Device,
    const WIFI_DEVICE_CONFIG *Config)
{
    WDF_OBJECT_ATTRIBUTES Attributes;
    PWX_DEVICE WxDevice;
    NTSTATUS Status;

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&Attributes, WX_DEVICE);
    Attributes.EvtCleanupCallback = WxEvtDeviceCleanup;

    Status = WdfObjectAllocateContext(Device, &Attributes, (PVOID *)&WxDevice);
    if (!NT_SUCCESS(Status))
        return Status;

    WxDevice->Device = Device;
    WxDevice->Client = Client;
    RtlCopyMemory(&WxDevice->Config, Config, min(Config->Size, (ULONG)sizeof(WxDevice->Config)));
    ExInitializeFastMutex(&WxDevice->AdapterLock);
    WxInitializeUe(WxDevice);
    WxDevice->UeReady = TRUE;

    DPRINT1("WiFi device %p initialized, client WDI 0x%lx\n", Device, Config->WdiVersion);
    return STATUS_SUCCESS;
}

static
VOID
NTAPI
WxEvtDeviceCleanup(
    _In_ WDFOBJECT Object)
{
    PWX_DEVICE WxDevice = WxGetDevice(Object);

    if (WxDevice->StationLists)
        ExFreePoolWithTag(WxDevice->StationLists, WX_TAG);
    if (WxDevice->WfdLists)
        ExFreePoolWithTag(WxDevice->WfdLists, WX_TAG);
    if (WxDevice->BandIds)
        ExFreePoolWithTag(WxDevice->BandIds, WX_TAG);
    if (WxDevice->Ue.Caps.Phys)
        ExFreePoolWithTag(WxDevice->Ue.Caps.Phys, WX_TAG);
}

/* Settings the IHV needs before anything else: configuration, then the radio */
static
NTSTATUS
WxSendInitialRequests(
    _In_ PWX_DEVICE WxDevice)
{
    PWDI_ADAPTER Ue = &WxDevice->Ue;
    WDI_MAC_ADDRESS Address;
    PCWDI_MAC_ADDRESS Configured = NULL;
    NDIS_STATUS Status;
    UCHAR RadioTlvs[8];
    UCHAR RadioOn;
    PUCHAR Tlvs;
    ULONG Length;

    if (WdiReadConfiguredAddress(Ue, &Address))
        Configured = &Address;

    Length = WdiBuildAdapterConfiguration(Ue, Configured, NULL);
    Tlvs = ExAllocatePoolWithTag(PagedPool, Length, WX_TAG);
    if (!Tlvs)
        return STATUS_INSUFFICIENT_RESOURCES;

    WdiBuildAdapterConfiguration(Ue, Configured, Tlvs);
    Status = WdiSendCommand(Ue, WDI_SET_ADAPTER_CONFIGURATION, WDI_PORT_ID_ADAPTER, Tlvs, Length, FALSE, NULL);
    ExFreePoolWithTag(Tlvs, WX_TAG);

    /* The device keeps its defaults, and bring-up goes on to the radio */
    if (Status != NDIS_STATUS_SUCCESS)
        DPRINT1("Adapter configuration failed (0x%x), going on\n", Status);

    /* Only a radio that is not the way the registry wants it gets a task */
    if (Ue->Caps.SoftwareRadioOn != Ue->SoftwareRadioOff)
        return STATUS_SUCCESS;

    RadioOn = !Ue->SoftwareRadioOff;
    Length = WdiTlvPut(RadioTlvs, WDI_TLV_RADIO_STATE_PARAMETERS, &RadioOn, sizeof(RadioOn));
    Status = WdiSendCommand(Ue, WDI_TASK_SET_RADIO_STATE, WDI_PORT_ID_ADAPTER, RadioTlvs, Length, TRUE, NULL);
    if (Status != NDIS_STATUS_SUCCESS)
        DPRINT1("Turning the radio %s failed (0x%x), going on\n", RadioOn ? "on" : "off", Status);

    return STATUS_SUCCESS;
}

/* Power transitions decide what the power lists hold and when removed offloads may go */
static
VOID
WxSetPowerTransition(
    _In_ PWX_DEVICE WxDevice,
    _In_ WX_POWER_TRANSITION Transition)
{
    InterlockedExchange(&WxDevice->PowerTransition, Transition);
}

static
NTSTATUS
NTAPI
WxEvtPreD0Entry(
    _In_ WDFDEVICE Device,
    _In_ WDF_POWER_DEVICE_STATE PreviousState)
{
    PWX_DEVICE WxDevice = WxGetDevice(Device);

    if (PreviousState != WdfPowerDeviceD3Final)
    {
        WxDevice->Working = FALSE;
        WxSetPowerTransition(WxDevice, WxPowerEnteringD0);
    }

    return STATUS_SUCCESS;
}

/* The first time the hardware comes up, the station adapter is created and configured */
static
NTSTATUS
NTAPI
WxEvtPostD0EntryPostHardwareEnabled(
    _In_ WDFDEVICE Device,
    _In_ WDF_POWER_DEVICE_STATE PreviousState)
{
    PWX_DEVICE WxDevice = WxGetDevice(Device);
    NTSTATUS Status;

    if (PreviousState != WdfPowerDeviceD3Final)
        return STATUS_SUCCESS;

    Status = WxCreateAdapter(WxDevice, WIFI_ADAPTER_EXTENSIBLE_STATION, &WxDevice->StationAdapter);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Creating the station adapter failed 0x%lx\n", Status);
        return Status;
    }

    Status = WxSendInitialRequests(WxDevice);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Initial requests failed 0x%lx\n", Status);
        return STATUS_UNSUCCESSFUL;
    }

    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
WxEvtPostSelfManagedIoInit(
    _In_ WDFDEVICE Device)
{
    WxGetDevice(Device)->Working = TRUE;
    return STATUS_SUCCESS;
}

/* Back in D0: offloads removed while away can go, and the station resumes */
static
NTSTATUS
NTAPI
WxEvtPostSelfManagedIoRestartEx(
    _In_ WDFDEVICE Device,
    _In_ WDF_POWER_DEVICE_STATE PreviousState)
{
    PWX_DEVICE WxDevice = WxGetDevice(Device);
    NDIS_STATUS Status;

    if (PreviousState != WdfPowerDeviceD3Final)
        WxSetPowerTransition(WxDevice, WxPowerSteady);

    WxDevice->Working = TRUE;
    WxRemoveStaleOffloads(WxDevice);

    Status = WdiSetPower(&WxDevice->Ue, NdisDeviceStateD0, FALSE, FALSE);
    if (Status != NDIS_STATUS_SUCCESS)
    {
        DPRINT1("Resuming the station failed (0x%x)\n", Status);
        return STATUS_UNSUCCESSFUL;
    }

    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
WxEvtPostSelfManagedIoSuspendEx(
    _In_ WDFDEVICE Device,
    _In_ WDF_POWER_DEVICE_STATE TargetState)
{
    PWX_DEVICE WxDevice = WxGetDevice(Device);

    if (TargetState != WdfPowerDeviceD3Final)
    {
        WxDevice->Working = FALSE;
        WxSetPowerTransition(WxDevice, TargetState == WdfPowerDeviceD0 ? WxPowerEnteringD0 : WxPowerLeavingD0);
    }

    return STATUS_SUCCESS;
}

/* WDF and NDIS number D0 to D3 alike, so the state passes straight through */
static
NTSTATUS
NTAPI
WxEvtPostD0ExitPreHardwareDisabled(
    _In_ WDFDEVICE Device,
    _In_ WDF_POWER_DEVICE_STATE TargetState)
{
    PWX_DEVICE WxDevice = WxGetDevice(Device);
    NDIS_STATUS Status;

    if (TargetState == WdfPowerDeviceD3Final)
        return STATUS_SUCCESS;

    Status = WdiSetPower(&WxDevice->Ue, (NDIS_DEVICE_POWER_STATE)TargetState, WxDevice->ArmedForWake, FALSE);
    if (Status != NDIS_STATUS_SUCCESS)
    {
        DPRINT1("Taking the station to D%d failed (0x%x)\n", TargetState - WdfPowerDeviceD0, Status);
        return STATUS_UNSUCCESSFUL;
    }

    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
WxEvtPostD0Exit(
    _In_ WDFDEVICE Device,
    _In_ WDF_POWER_DEVICE_STATE TargetState)
{
    if (TargetState != WdfPowerDeviceD3Final)
        WxSetPowerTransition(WxGetDevice(Device), WxPowerSteady);

    return STATUS_SUCCESS;
}

static
VOID
NTAPI
WxEvtPostSelfManagedIoCleanup(
    _In_ WDFDEVICE Device)
{
    PWX_DEVICE WxDevice = WxGetDevice(Device);
    PWDI_ADAPTER Ue = &WxDevice->Ue;

    InterlockedExchange(&Ue->ShutDown, 1);
    WdiWaitForScan(Ue);
    KeWaitForSingleObject(&Ue->ConnectIdle, Executive, KernelMode, FALSE, NULL);

    if (Ue->ScanWorkItem)
    {
        NdisFreeIoWorkItem(Ue->ScanWorkItem);
        Ue->ScanWorkItem = NULL;
    }

    if (Ue->ConnectWorkItem)
    {
        NdisFreeIoWorkItem(Ue->ConnectWorkItem);
        Ue->ConnectWorkItem = NULL;
    }
}

static
VOID
NTAPI
WxEvtPreSurpriseRemoval(
    _In_ WDFDEVICE Device)
{
    PWX_DEVICE WxDevice = WxGetDevice(Device);

    InterlockedExchange(&WxDevice->SurpriseRemoved, 1);
    WxDevice->Ue.SurpriseRemoved = TRUE;
}

static
NTSTATUS
NTAPI
WxEvtPostArmWakeFromS0(
    _In_ WDFDEVICE Device)
{
    WxGetDevice(Device)->ArmedForWake = TRUE;
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
WxEvtPostArmWakeFromSx(
    _In_ WDFDEVICE Device)
{
    WxGetDevice(Device)->ArmedForWake = TRUE;
    return STATUS_SUCCESS;
}

/* The client reports why it woke while the wake is disarmed, and only then */
static
VOID
NTAPI
WxEvtPreDisarmWakeFromS0(
    _In_ WDFDEVICE Device)
{
    WxGetDevice(Device)->Disarming = TRUE;
}

static
VOID
NTAPI
WxEvtPreDisarmWakeFromSx(
    _In_ WDFDEVICE Device)
{
    WxGetDevice(Device)->Disarming = TRUE;
}

static
VOID
NTAPI
WxEvtPostDisarmWakeFromS0(
    _In_ WDFDEVICE Device)
{
    PWX_DEVICE WxDevice = WxGetDevice(Device);

    WxDevice->Disarming = FALSE;
    WxDevice->ArmedForWake = FALSE;
}

static
VOID
NTAPI
WxEvtPostDisarmWakeFromSx(
    _In_ WDFDEVICE Device)
{
    PWX_DEVICE WxDevice = WxGetDevice(Device);

    WxDevice->Disarming = FALSE;
    WxDevice->ArmedForWake = FALSE;
}

/* Capabilities */

typedef struct _WX_CAPABILITY_LIST
{
    PVOID *List;
    PULONG Count;
    SIZE_T ElementSize;
} WX_CAPABILITY_LIST, *PWX_CAPABILITY_LIST;

static
NTSTATUS
NTAPI
WxCopyCapabilityLists(
    _In_reads_bytes_(Length) const VOID *Capabilities,
    _In_ SIZE_T Length,
    _Inout_updates_(Count) PWX_CAPABILITY_LIST Fields,
    _In_ ULONG Count,
    _Outptr_result_maybenull_ PVOID *Storage)
{
    PUCHAR Lists = NULL;
    SIZE_T Size = 0;
    SIZE_T Bytes;
    ULONG i;

    for (i = 0; i < Count; i++)
    {
        if ((PUCHAR)(Fields[i].List + 1) > (PUCHAR)Capabilities + Length)
            *Fields[i].Count = 0;

        if (Size > MAXLONG - sizeof(ULONG) || (*Fields[i].Count && !*Fields[i].List) ||
            *Fields[i].Count > (MAXLONG - Size - sizeof(ULONG)) / Fields[i].ElementSize)
        {
            return STATUS_INVALID_PARAMETER;
        }

        Size += ALIGN_UP_BY(*Fields[i].Count * Fields[i].ElementSize, sizeof(ULONG));
    }

    /* Commit all lists together so a failed replacement leaves the prior capabilities intact. */
    if (Size)
    {
        Lists = ExAllocatePoolWithTag(NonPagedPool, Size, WX_TAG);
        if (!Lists)
            return STATUS_INSUFFICIENT_RESOURCES;
    }

    Size = 0;
    for (i = 0; i < Count; i++)
    {
        Bytes = *Fields[i].Count * Fields[i].ElementSize;
        if (Bytes)
            RtlCopyMemory(Lists + Size, *Fields[i].List, Bytes);

        *Fields[i].List = Bytes ? Lists + Size : NULL;
        Size += ALIGN_UP_BY(Bytes, sizeof(ULONG));
    }

    *Storage = Lists;
    return STATUS_SUCCESS;
}

_Use_decl_annotations_
NTSTATUS
NTAPI
WxSetDeviceCapabilities(
    PWX_DEVICE WxDevice,
    const WIFI_DEVICE_CAPABILITIES *Capabilities)
{
    PWDI_CAPABILITIES Caps = &WxDevice->Ue.Caps;

    RtlZeroMemory(&WxDevice->DeviceCapabilities, sizeof(WxDevice->DeviceCapabilities));
    RtlCopyMemory(&WxDevice->DeviceCapabilities,
                  Capabilities,
                  min(Capabilities->Size ? Capabilities->Size : (ULONG)sizeof(*Capabilities),
                      (ULONG)sizeof(*Capabilities)));
    WxDevice->HaveDeviceCapabilities = TRUE;
    Capabilities = &WxDevice->DeviceCapabilities;
    Caps->Station.bActionFramesSupported = Capabilities->ActionFramesSupported;

    Caps->HardwareRadioOn = Capabilities->HardwareRadioState;
    Caps->SoftwareRadioOn = Capabilities->SoftwareRadioState;
    Caps->ActionFramesSupported = Capabilities->ActionFramesSupported;
    Caps->NonWdiOidsSupported = Capabilities->SupportsNonWdiOidRequests;

    DPRINT1("Device capabilities: radio hw %u sw %u, firmware %.32s\n",
            Capabilities->HardwareRadioState,
            Capabilities->SoftwareRadioState,
            Capabilities->FirmwareVersion);
    return STATUS_SUCCESS;
}

_Use_decl_annotations_
NTSTATUS
NTAPI
WxSetStationCapabilities(
    PWX_DEVICE WxDevice,
    const WIFI_STATION_CAPABILITIES *Capabilities)
{
    WIFI_STATION_CAPABILITIES Copy = {0};
    DOT11_EXTSTA_ATTRIBUTES Station = {0};
    PWDI_CAPABILITIES Caps = &WxDevice->Ue.Caps;
    PVOID Lists;
    NTSTATUS Status;
    WX_CAPABILITY_LIST Fields[] =
    {
        {(PVOID *)&Copy.UnicastAlgorithmsList, &Copy.NumSupportedUnicastAlgorithms, sizeof(DOT11_AUTH_CIPHER_PAIR)},
        {(PVOID *)&Copy.MulticastDataAlgorithmsList, &Copy.NumSupportedMulticastDataAlgorithms, sizeof(DOT11_AUTH_CIPHER_PAIR)},
        {(PVOID *)&Copy.MulticastMgmtAlgorithmsList, &Copy.NumSupportedMulticastMgmtAlgorithms, sizeof(DOT11_AUTH_CIPHER_PAIR)},
        {(PVOID *)&Copy.SecondaryStaBandsCombinations, &Copy.NumSecondaryStaBandCombinations, sizeof(WIFI_STA_BANDS_COMBINATION)},
        {(PVOID *)&Copy.MLOAddressesList, &Copy.MaxMLOLinksSupported, sizeof(WDI_MAC_ADDRESS)},
        {(PVOID *)&Copy.AkmsList, &Copy.NumAkmsSupported, sizeof(RSNA_AKM_SUITE)},
        {(PVOID *)&Copy.FIPSCertifiedCipherAlgorithmsList, &Copy.NumFIPSCertifiedCipherAlgorithms, sizeof(WDI_CIPHER_ALGORITHM)}
    };

    if (Capabilities->Size < RTL_SIZEOF_THROUGH_FIELD(WIFI_STATION_CAPABILITIES, MulticastDataAlgorithmsList))
        return STATUS_INVALID_PARAMETER;

    RtlCopyMemory(&Copy, Capabilities, min(Capabilities->Size, (ULONG)sizeof(Copy)));
    Status = WxCopyCapabilityLists(&Copy, min(sizeof(Copy), Copy.Size), Fields, RTL_NUMBER_OF(Fields), &Lists);
    if (!NT_SUCCESS(Status))
        return Status;

    Station.Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
    Station.Header.Revision = DOT11_EXTSTA_ATTRIBUTES_REVISION_4;
    Station.Header.Size = sizeof(Station);
    Station.uScanSSIDListSize = Copy.ScanSSIDListSize;
    Station.uDesiredSSIDListSize = Copy.DesiredSSIDListSize;
    Station.uDesiredBSSIDListSize = 1;
    Station.uPrivacyExemptionListSize = Copy.PrivacyExemptionListSize;
    Station.uKeyMappingTableSize = Copy.KeyMappingTableSize;
    Station.uDefaultKeyTableSize = Copy.DefaultKeyTableSize;
    Station.uWEPKeyValueMaxLength = Copy.WEPKeyValueMaxLength;
    Station.uMaxNumPerSTADefaultKeyTables = Copy.MaxNumPerSTA;
    Station.ucSupportedQoSProtocolFlags = Copy.SupportedQOSFlags;
    Station.bAutoPowerSaveMode = Copy.AutoPowerSaveMode;
    Station.uMaxNetworkOffloadListSize = Copy.MaxNetworkOffloadListSize;
    Station.bMFPCapable = Copy.MFPCapable;
    Station.bHESSIDConnectionSupported = Copy.HESSIDConnectionSupported;
    Station.bActionFramesSupported = Caps->ActionFramesSupported;
    Station.uInfraNumSupportedUcastAlgoPairs = Copy.NumSupportedUnicastAlgorithms;
    Station.pInfraSupportedUcastAlgoPairs = Copy.UnicastAlgorithmsList;
    Station.uInfraNumSupportedMcastAlgoPairs = Copy.NumSupportedMulticastDataAlgorithms;
    Station.pInfraSupportedMcastAlgoPairs = Copy.MulticastDataAlgorithmsList;
    Station.uInfraNumSupportedMcastMgmtAlgoPairs = Copy.NumSupportedMulticastMgmtAlgorithms;
    Station.pInfraSupportedMcastMgmtAlgoPairs = Copy.MulticastMgmtAlgorithmsList;

    ExAcquireFastMutex(&WxDevice->AdapterLock);
    if (WxDevice->StationLists)
        ExFreePoolWithTag(WxDevice->StationLists, WX_TAG);
    WxDevice->StationLists = Lists;
    WxDevice->StationCapabilities = Copy;
    WxDevice->HaveStationCapabilities = TRUE;
    Caps->Station = Station;
    ExReleaseFastMutex(&WxDevice->AdapterLock);
    return STATUS_SUCCESS;
}

_Use_decl_annotations_
NTSTATUS
NTAPI
WxSetWfdCapabilities(
    PWX_DEVICE WxDevice,
    const WIFI_WIFIDIRECT_CAPABILITIES *Capabilities)
{
    WIFI_WIFIDIRECT_CAPABILITIES Copy = {0};
    SIZE_T Length = min(Capabilities->Size ? Capabilities->Size : sizeof(Copy), sizeof(Copy));
    PVOID Lists;
    NTSTATUS Status;
    WX_CAPABILITY_LIST Fields[] =
    {
        {(PVOID *)&Copy.UnicastAlgorithms, (PULONG)&Copy.NumSupportedUnicastAlgorithms, sizeof(DOT11_AUTH_CIPHER_PAIR)},
        {(PVOID *)&Copy.MulticastDataAlgorithms, (PULONG)&Copy.NumSupportedMulticastDataAlgorithms, sizeof(DOT11_AUTH_CIPHER_PAIR)},
        {(PVOID *)&Copy.InterfaceAddressList, (PULONG)&Copy.NumInterfaceAddresses, sizeof(WDI_MAC_ADDRESS)}
    };

    RtlCopyMemory(&Copy, Capabilities, Length);
    Status = WxCopyCapabilityLists(&Copy, Length, Fields, RTL_NUMBER_OF(Fields), &Lists);
    if (!NT_SUCCESS(Status))
        return Status;

    ExAcquireFastMutex(&WxDevice->AdapterLock);
    if (WxDevice->WfdLists)
        ExFreePoolWithTag(WxDevice->WfdLists, WX_TAG);
    WxDevice->WfdLists = Lists;
    WxDevice->WfdCapabilities = Copy;
    WxDevice->HaveWfdCapabilities = TRUE;
    ExReleaseFastMutex(&WxDevice->AdapterLock);
    return STATUS_SUCCESS;
}

_Use_decl_annotations_
NTSTATUS
NTAPI
WxSetBandCapabilities(
    PWX_DEVICE WxDevice,
    const WIFI_BAND_CAPABILITIES *Capabilities)
{
    WDI_BAND_ID *Bands = NULL;
    ULONG Count = Capabilities->NumBands;
    ULONG i;

    if (Count > MAXLONG / sizeof(*Bands) || (Count && !Capabilities->BandInfoList))
        return STATUS_INVALID_PARAMETER;

    if (Count)
    {
        Bands = ExAllocatePoolWithTag(NonPagedPool, Count * sizeof(*Bands), WX_TAG);
        if (!Bands)
            return STATUS_INSUFFICIENT_RESOURCES;

        for (i = 0; i < Count; i++)
            Bands[i] = Capabilities->BandInfoList[i].BandID;
    }

    if (WxDevice->BandIds)
        ExFreePoolWithTag(WxDevice->BandIds, WX_TAG);

    WxDevice->BandIds = Bands;
    WxDevice->BandCount = Count;
    return STATUS_SUCCESS;
}

_Use_decl_annotations_
NTSTATUS
NTAPI
WxSetPhyCapabilities(
    PWX_DEVICE WxDevice,
    const WIFI_PHY_CAPABILITIES *Capabilities)
{
    const WIFI_PHY_INFO *Info;
    PWDI_CAPABILITIES Caps = &WxDevice->Ue.Caps;
    PDOT11_PHY_ATTRIBUTES Phys = NULL;
    ULONG Count = Capabilities->NumPhyTypes;
    ULONG MaxRate = 0;
    SIZE_T Rate;
    ULONG i;

    if (Count > MAXLONG / sizeof(*Phys) || (Count && !Capabilities->PhyInfoList))
        return STATUS_INVALID_PARAMETER;

    if (Count != 0)
    {
        Phys = ExAllocatePoolWithTag(NonPagedPool, Count * sizeof(*Phys), WX_TAG);
        if (!Phys)
            return STATUS_INSUFFICIENT_RESOURCES;
    }

    for (i = 0; i < Count; i++)
    {
        Info = &Capabilities->PhyInfoList[i];
        if (Info->NumberDataRateEntries > RTL_NUMBER_OF(Info->DataRateList))
        {
            ExFreePoolWithTag(Phys, WX_TAG);
            return STATUS_INVALID_PARAMETER;
        }

        RtlZeroMemory(&Phys[i], sizeof(*Phys));
        Phys[i].Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
        Phys[i].Header.Revision = DOT11_PHY_ATTRIBUTES_REVISION_1;
        Phys[i].Header.Size = sizeof(*Phys);
        Phys[i].PhyType = (DOT11_PHY_TYPE)Info->PhyType;
        Phys[i].bHardwarePhyState = Caps->HardwareRadioOn;
        Phys[i].bSoftwarePhyState = Caps->SoftwareRadioOn;
        Phys[i].uNumDataRateMappingEntries = (ULONG)Info->NumberDataRateEntries;
        for (Rate = 0; Rate < Info->NumberDataRateEntries; Rate++)
        {
            PDOT11_DATA_RATE_MAPPING_ENTRY Map = &Phys[i].DataRateMappingEntries[Rate];

            Map->ucDataRateIndex = (UCHAR)(Rate + 1);
            Map->ucDataRateFlag = Info->DataRateList[Rate].DataRateFlag;
            Map->usDataRateValue = Info->DataRateList[Rate].DataRateValue;
            Phys[i].SupportedDataRatesValue.ucSupportedTxDataRatesValue[Rate] = Map->ucDataRateIndex;
            Phys[i].SupportedDataRatesValue.ucSupportedRxDataRatesValue[Rate] = Map->ucDataRateIndex;
            MaxRate = max(MaxRate, (ULONG)Map->usDataRateValue);
        }
    }

    ExAcquireFastMutex(&WxDevice->AdapterLock);
    if (Caps->Phys)
        ExFreePoolWithTag(Caps->Phys, WX_TAG);
    Caps->Phys = Phys;
    Caps->PhyCount = Count;
    Caps->MaxTxRate = MaxRate * 500;
    Caps->MaxRxRate = MaxRate * 500;
    ExReleaseFastMutex(&WxDevice->AdapterLock);
    return STATUS_SUCCESS;
}

/* Adapters */

/**
 * @brief
 * Has the client create one NETADAPTER of a type, through the extension's
 * own init block, and starts it.
 *
 * @param[in] WxDevice
 * The device.
 *
 * @param[in] Type
 * The kind of adapter.
 *
 * @param[out] Adapter
 * The started adapter.
 */
_Use_decl_annotations_
NTSTATUS
NTAPI
WxCreateAdapter(
    PWX_DEVICE WxDevice,
    WIFI_ADAPTER_TYPE Type,
    NETADAPTER *Adapter)
{
    WDF_OBJECT_ATTRIBUTES Attributes;
    NETADAPTEREXT_INIT *ExtensionInit;
    PWX_ADAPTER_INIT TypeContext = NULL;
    NETADAPTER_INIT *AdapterInit;
    NETADAPTER Created;
    NTSTATUS Status;

    *Adapter = NULL;

    if (!WxDevice->Config.CreateAdapter)
    {
        WxReportViolation(WxDevice->Client, FALSE, WxViolationNotInitialized, (ULONG_PTR)WxDevice->Device, 0);
        return STATUS_NOT_SUPPORTED;
    }

    AdapterInit = NetAdapterInitAllocate(WxDevice->Device);
    if (!AdapterInit)
        return STATUS_INSUFFICIENT_RESOURCES;

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&Attributes, WX_ADAPTER_INIT);
    Status = WX_NETCX(PFN_WX_NET_ADAPTER_INIT_ALLOCATE_CONTEXT, NetAdapterInitAllocateContext)(
        NetDriverGlobals, AdapterInit, &Attributes, (PVOID *)&TypeContext);
    if (!NT_SUCCESS(Status) || !TypeContext)
    {
        NetAdapterInitFree(AdapterInit);
        return NT_SUCCESS(Status) ? STATUS_INSUFFICIENT_RESOURCES : Status;
    }

    TypeContext->Type = Type;

    ExtensionInit = WX_NETCX(PFN_WX_NET_ADAPTER_EXTENSION_INIT_ALLOCATE, NetAdapterExtensionInitAllocate)(
        NetDriverGlobals, AdapterInit);
    if (!ExtensionInit)
    {
        NetAdapterInitFree(AdapterInit);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    WxConfigureAdapterExtension(ExtensionInit);

    Status = WxDevice->Config.CreateAdapter(WxDevice->Device, AdapterInit);
    Created = WX_NETCX(PFN_WX_NET_ADAPTER_INIT_GET_CREATED_ADAPTER, NetAdapterInitGetCreatedAdapter)(
        NetDriverGlobals, AdapterInit);

    if (NT_SUCCESS(Status) && !Created)
    {
        WxReportViolation(WxDevice->Client, FALSE, WxViolationNotInitialized, (ULONG_PTR)WxDevice->Device, Type);
        Status = STATUS_INVALID_DEVICE_STATE;
    }

    if (NT_SUCCESS(Status))
        Status = NetAdapterStart(Created);

    /* Deleting it takes it back out of the port table */
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Adapter type %d did not come up 0x%lx\n", Type, Status);
        if (Created)
            WdfObjectDelete(Created);
        NetAdapterInitFree(AdapterInit);
        return Status;
    }

    NetAdapterInitFree(AdapterInit);
    *Adapter = Created;
    return STATUS_SUCCESS;
}
