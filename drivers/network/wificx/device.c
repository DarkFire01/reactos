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

    if (WxDevice->UnicastPairs)
        ExFreePoolWithTag(WxDevice->UnicastPairs, WX_TAG);
    if (WxDevice->MulticastPairs)
        ExFreePoolWithTag(WxDevice->MulticastPairs, WX_TAG);
    if (WxDevice->MulticastMgmtPairs)
        ExFreePoolWithTag(WxDevice->MulticastMgmtPairs, WX_TAG);
    if (WxDevice->SecondaryStaBands)
        ExFreePoolWithTag(WxDevice->SecondaryStaBands, WX_TAG);
    if (WxDevice->MloAddresses)
        ExFreePoolWithTag(WxDevice->MloAddresses, WX_TAG);
    if (WxDevice->Akms)
        ExFreePoolWithTag(WxDevice->Akms, WX_TAG);
    if (WxDevice->FipsCiphers)
        ExFreePoolWithTag(WxDevice->FipsCiphers, WX_TAG);
    if (WxDevice->BandIds)
        ExFreePoolWithTag(WxDevice->BandIds, WX_TAG);
    if (WxDevice->PhyTypes)
        ExFreePoolWithTag(WxDevice->PhyTypes, WX_TAG);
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

static
NTSTATUS
WxCopyList(
    _In_reads_bytes_opt_(Count * ElementSize) const VOID *Source,
    _In_ ULONG Count,
    _In_ SIZE_T ElementSize,
    _Inout_ PVOID *Copy)
{
    PVOID Buffer = NULL;

    if (Count != 0 && Source != NULL)
    {
        Buffer = ExAllocatePoolWithTag(NonPagedPool, Count * ElementSize, WX_TAG);
        if (!Buffer)
            return STATUS_INSUFFICIENT_RESOURCES;

        RtlCopyMemory(Buffer, Source, Count * ElementSize);
    }

    if (*Copy)
        ExFreePoolWithTag(*Copy, WX_TAG);

    *Copy = Buffer;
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
    WIFI_STATION_CAPABILITIES *Copy = &WxDevice->StationCapabilities;
    NTSTATUS Status;

    RtlZeroMemory(Copy, sizeof(*Copy));
    RtlCopyMemory(Copy, Capabilities, min(Capabilities->Size, (ULONG)sizeof(*Copy)));

    Status = WxCopyList(Capabilities->UnicastAlgorithmsList,
                        Capabilities->NumSupportedUnicastAlgorithms,
                        sizeof(DOT11_AUTH_CIPHER_PAIR),
                        (PVOID *)&WxDevice->UnicastPairs);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = WxCopyList(Capabilities->MulticastDataAlgorithmsList,
                        Capabilities->NumSupportedMulticastDataAlgorithms,
                        sizeof(DOT11_AUTH_CIPHER_PAIR),
                        (PVOID *)&WxDevice->MulticastPairs);
    if (!NT_SUCCESS(Status))
        return Status;

    /* The fields after 1.1 only count when the client's structure has them */
    if (Copy->Size >= RTL_SIZEOF_THROUGH_FIELD(WIFI_STATION_CAPABILITIES, MulticastMgmtAlgorithmsList))
    {
        Status = WxCopyList(Capabilities->MulticastMgmtAlgorithmsList,
                            Capabilities->NumSupportedMulticastMgmtAlgorithms,
                            sizeof(DOT11_AUTH_CIPHER_PAIR),
                            (PVOID *)&WxDevice->MulticastMgmtPairs);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    if (Copy->Size >= RTL_SIZEOF_THROUGH_FIELD(WIFI_STATION_CAPABILITIES, SecondaryStaBandsCombinations))
    {
        Status = WxCopyList(Capabilities->SecondaryStaBandsCombinations,
                            Capabilities->NumSecondaryStaBandCombinations,
                            sizeof(WIFI_STA_BANDS_COMBINATION),
                            (PVOID *)&WxDevice->SecondaryStaBands);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    if (Copy->Size >= RTL_SIZEOF_THROUGH_FIELD(WIFI_STATION_CAPABILITIES, MLOAddressesList))
    {
        Status = WxCopyList(Capabilities->MLOAddressesList,
                            Capabilities->MaxMLOLinksSupported,
                            sizeof(WDI_MAC_ADDRESS),
                            (PVOID *)&WxDevice->MloAddresses);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    if (Copy->Size >= RTL_SIZEOF_THROUGH_FIELD(WIFI_STATION_CAPABILITIES, AkmsList))
    {
        Status = WxCopyList(Capabilities->AkmsList,
                            Capabilities->NumAkmsSupported,
                            sizeof(RSNA_AKM_SUITE),
                            (PVOID *)&WxDevice->Akms);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    if (Copy->Size >= RTL_SIZEOF_THROUGH_FIELD(WIFI_STATION_CAPABILITIES, FIPSCertifiedCipherAlgorithmsList))
    {
        Status = WxCopyList(Capabilities->FIPSCertifiedCipherAlgorithmsList,
                            Capabilities->NumFIPSCertifiedCipherAlgorithms,
                            sizeof(WDI_CIPHER_ALGORITHM),
                            (PVOID *)&WxDevice->FipsCiphers);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    /* What the copy points at has to outlive the client's structure */
    Copy->UnicastAlgorithmsList = WxDevice->UnicastPairs;
    Copy->MulticastDataAlgorithmsList = WxDevice->MulticastPairs;
    Copy->MulticastMgmtAlgorithmsList = WxDevice->MulticastMgmtPairs;
    Copy->SecondaryStaBandsCombinations = WxDevice->SecondaryStaBands;
    Copy->MLOAddressesList = WxDevice->MloAddresses;
    Copy->AkmsList = WxDevice->Akms;
    Copy->FIPSCertifiedCipherAlgorithmsList = WxDevice->FipsCiphers;
    WxDevice->HaveStationCapabilities = TRUE;

    DPRINT1("Station capabilities: %lu unicast and %lu multicast pairs\n",
            Copy->NumSupportedUnicastAlgorithms, Copy->NumSupportedMulticastDataAlgorithms);
    return STATUS_SUCCESS;
}

_Use_decl_annotations_
NTSTATUS
NTAPI
WxSetWfdCapabilities(
    PWX_DEVICE WxDevice,
    const WIFI_WIFIDIRECT_CAPABILITIES *Capabilities)
{
    WIFI_WIFIDIRECT_CAPABILITIES *Copy = &WxDevice->WfdCapabilities;

    RtlZeroMemory(Copy, sizeof(*Copy));
    RtlCopyMemory(Copy,
                  Capabilities,
                  min(Capabilities->Size ? Capabilities->Size : (ULONG)sizeof(*Copy), (ULONG)sizeof(*Copy)));

    /* Nothing here creates WiFi Direct ports, so the lists are not kept */
    Copy->NumSupportedUnicastAlgorithms = 0;
    Copy->UnicastAlgorithms = NULL;
    Copy->NumSupportedMulticastDataAlgorithms = 0;
    Copy->MulticastDataAlgorithms = NULL;
    Copy->NumInterfaceAddresses = 0;
    Copy->InterfaceAddressList = NULL;
    WxDevice->HaveWfdCapabilities = TRUE;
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

    if (Count != 0 && Capabilities->BandInfoList == NULL)
        return STATUS_UNSUCCESSFUL;

    /* Bands that cannot be kept leave the device with none, which is not the client's failure */
    if (Count != 0)
    {
        Bands = ExAllocatePoolWithTag(NonPagedPool, Count * sizeof(*Bands), WX_TAG);
        if (!Bands)
            Count = 0;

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
    WDI_PHY_TYPE *Phys = NULL;
    ULONG Count = Capabilities->NumPhyTypes;
    ULONG MaxRate = 0;
    SIZE_T Rate;
    ULONG i;

    if (Count != 0 && Capabilities->PhyInfoList == NULL)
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
        Phys[i] = Info->PhyType;

        for (Rate = 0; Rate < min(Info->NumberDataRateEntries, (SIZE_T)WDI_MAX_DATA_RATE_ENTRIES); Rate++)
            MaxRate = max(MaxRate, (ULONG)Info->DataRateList[Rate].DataRateValue);
    }

    if (WxDevice->PhyTypes)
        ExFreePoolWithTag(WxDevice->PhyTypes, WX_TAG);

    WxDevice->PhyTypes = Phys;
    WxDevice->PhyCount = Count;

    /* Data rates are in 500 kbps steps; the link state wants kbps */
    WxDevice->MaxDataRate = MaxRate;
    WxDevice->Ue.Caps.MaxTxRate = MaxRate * 500;
    WxDevice->Ue.Caps.MaxRxRate = MaxRate * 500;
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
