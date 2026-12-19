/*
 * PROJECT:     ReactOS WiFiCx
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     NETADAPTERs as WiFi ports: OIDs, peers and power management
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "wificxp.h"

#define NDEBUG
#include <debug.h>

static EVT_NET_ADAPTER_PRE_PROCESS_OID_REQUEST WxEvtPreprocessOid;
static EVT_NETEX_ADAPTER_PREPROCESS_DIRECT_OID WxEvtPreprocessDirectOid;
static EVT_NET_ADAPTER_UPDATE_NDIS_PM_PARAMETERS WxEvtUpdatePmParameters;
static EVT_WDF_OBJECT_CONTEXT_CLEANUP WxEvtAdapterCleanup;

/* WIFI_ADAPTER_TYPE to the WDI port kind behind it */
static
ULONG
WxPortTypeFromAdapterType(
    _In_ WIFI_ADAPTER_TYPE Type)
{
    switch (Type)
    {
        case WIFI_ADAPTER_EXTENSIBLE_STATION:
            return WX_PORT_STATION;
        case WIFI_ADAPTER_WIFI_DIRECT_ROLE:
            return WX_PORT_WIFI_DIRECT_ROLE;
        case WIFI_ADAPTER_SECONDARY_STATION:
            return WX_PORT_SECONDARY_STATION;
        default:
            return 0;
    }
}

static
WDI_PORT_ID
NTAPI
WxAllocatePortId(
    _In_ PWX_DEVICE WxDevice,
    _In_ ULONG PortType)
{
    WDI_PORT_ID Id;
    WDI_PORT_ID Last;
    ULONG i;

    switch (PortType)
    {
        case WX_PORT_STATION:
            Id = Last = 0;
            break;
        case WX_PORT_SECONDARY_STATION:
            Id = Last = 2;
            break;
        case WX_PORT_WIFI_DIRECT_ROLE:
            Id = 3;
            Last = Id + WX_MAX_ADAPTERS - 1;
            break;
        default:
            return WDI_PORT_ID_ADAPTER;
    }

    for (; Id <= Last; Id++)
    {
        for (i = 0; i < WX_MAX_ADAPTERS; i++)
        {
            if (WxDevice->Adapters[i] && WxDevice->Adapters[i]->PortId == Id)
                break;
        }
        if (i == WX_MAX_ADAPTERS)
            return Id;
    }
    return WDI_PORT_ID_ADAPTER;
}

/* The station adapter is where the upper edge sends its NDIS indications and takes its settings */
static
NTSTATUS
WxBindStation(
    _In_ PWX_DEVICE WxDevice,
    _In_ PWX_ADAPTER WxAdapter)
{
    PWDI_ADAPTER Ue = &WxDevice->Ue;
    PWDI_PORT Port = &Ue->Ports[0];
    NDIS_HANDLE Scan;
    NDIS_HANDLE Connect;

    if (!WxAdapter->NdisHandle)
        return STATUS_INVALID_DEVICE_STATE;

    Scan = NdisAllocateIoWorkItem(WxAdapter->NdisHandle);
    if (!Scan)
        return STATUS_INSUFFICIENT_RESOURCES;

    Connect = NdisAllocateIoWorkItem(WxAdapter->NdisHandle);
    if (!Connect)
    {
        NdisFreeIoWorkItem(Scan);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Ue->ScanWorkItem = Scan;
    Ue->ConnectWorkItem = Connect;
    Ue->MiniportAdapterHandle = WxAdapter->NdisHandle;
    WdiReadKnobs(Ue);
    InterlockedExchange(&Ue->ShutDown, 0);
    Port->InUse = TRUE;
    Port->PortId = WxAdapter->PortId;
    Port->NdisPortNumber = NDIS_DEFAULT_PORT_NUMBER;
    Port->OpModeMask = WDI_OPERATION_MODE_STA;
    Ue->OperationMode = DOT11_OPERATION_MODE_EXTENSIBLE_STATION;

    DPRINT1("Station adapter %p bound, task timeout %lu ms, command timeout %lu ms\n",
            WxAdapter->Adapter, Ue->TaskTimeout, Ue->CommandTimeout);
    return STATUS_SUCCESS;
}

/**
 * @brief
 * Makes a NETADAPTER the client created for the extension a WiFi port.
 */
_Use_decl_annotations_
NTSTATUS
NTAPI
WxAdapterInitialize(
    NETADAPTER Adapter)
{
    WDF_OBJECT_ATTRIBUTES Attributes;
    const NET_ADAPTER_TX_DEMUX *Demux;
    PWX_ADAPTER_INIT TypeContext;
    PWX_ADAPTER WxAdapter;
    PWX_DEVICE WxDevice;
    WDFDEVICE Device;
    NTSTATUS Status;
    ULONG Slot;
    ULONG i;

    Device = (WDFDEVICE)WX_NETCX(PFN_WX_NET_ADAPTER_GET_PARENT, NetAdapterGetParent)(NetDriverGlobals, Adapter);
    WxDevice = WxGetDevice(Device);
    TypeContext = WxGetAdapterInit(Adapter);
    if (!WxDevice || !TypeContext)
    {
        WxReportViolation(NULL, FALSE, WxViolationNotInitialized, (ULONG_PTR)Adapter, 0);
        return STATUS_INVALID_DEVICE_REQUEST;
    }

    /* Station kinds take one peer, the AP; role ports may take many */
    Demux = ((const NET_ADAPTER_TX_DEMUX *(NTAPI *)(PNET_DRIVER_GLOBALS, NETADAPTER))
             NetFunctions[NetAdapterGetTxPeerAddressDemuxTableIndex])(NetDriverGlobals, Adapter);
    if (Demux && Demux->Range != 1 &&
        (TypeContext->Type == WIFI_ADAPTER_EXTENSIBLE_STATION ||
         TypeContext->Type == WIFI_ADAPTER_SECONDARY_STATION))
    {
        WxReportViolation(WxDevice->Client, FALSE, WxViolationBadDemuxRange, Demux->Type, Demux->Range);
        return STATUS_INVALID_PARAMETER;
    }

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&Attributes, WX_ADAPTER);
    Attributes.EvtCleanupCallback = WxEvtAdapterCleanup;
    Status = WdfObjectAllocateContext(Adapter, &Attributes, (PVOID *)&WxAdapter);
    if (!NT_SUCCESS(Status))
        return Status;

    WxAdapter->Adapter = Adapter;
    WxAdapter->Device = WxDevice;
    WxAdapter->Type = TypeContext->Type;
    WxAdapter->PortType = WxPortTypeFromAdapterType(TypeContext->Type);
    WxAdapter->NdisHandle = WX_NETCX(PFN_WX_NET_ADAPTER_WDM_GET_NDIS_HANDLE, NetAdapterWdmGetNdisHandle)(
        NetDriverGlobals, Adapter);
    KeInitializeSpinLock(&WxAdapter->OffloadLock);
    for (i = 0; i < WX_WAKE_SOURCE_COUNT; i++)
    {
        WxAdapter->WakeSources[i].Type = WifiWakeSourceTypeNloDiscovery + i;
        WxAdapter->WakeSources[i].Adapter = Adapter;
    }

    if (!WxAdapter->PortType)
    {
        WxReportViolation(WxDevice->Client, FALSE, WxViolationNotInitialized, (ULONG_PTR)Adapter, TypeContext->Type);
        return STATUS_INVALID_PARAMETER;
    }

    ExAcquireFastMutex(&WxDevice->AdapterLock);
    WxAdapter->PortId = WxAllocatePortId(WxDevice, WxAdapter->PortType);
    if (WxAdapter->PortId == WDI_PORT_ID_ADAPTER)
    {
        ExReleaseFastMutex(&WxDevice->AdapterLock);
        return STATUS_OBJECT_NAME_COLLISION;
    }
    for (Slot = 0; Slot < WX_MAX_ADAPTERS; Slot++)
    {
        if (!WxDevice->Adapters[Slot])
        {
            WxDevice->Adapters[Slot] = WxAdapter;
            break;
        }
    }
    ExReleaseFastMutex(&WxDevice->AdapterLock);

    if (Slot == WX_MAX_ADAPTERS)
        return STATUS_UNSUCCESSFUL;

    if (WxAdapter->PortType == WX_PORT_STATION)
    {
        Status = WxBindStation(WxDevice, WxAdapter);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    Status = WxSetNative80211Attributes(WxDevice, Adapter);
    if (!NT_SUCCESS(Status))
        return Status;

    WxAdapter->Initialized = TRUE;
    DPRINT1("Adapter %p is WiFi port %u, type %d\n", Adapter, WxAdapter->PortId, WxAdapter->Type);
    return STATUS_SUCCESS;
}

/* A deleted adapter leaves the port table, and the upper edge if it was the station */
static
VOID
NTAPI
WxEvtAdapterCleanup(
    _In_ WDFOBJECT Object)
{
    PWX_ADAPTER WxAdapter = WxGetAdapter(Object);
    PWX_DEVICE WxDevice = WxAdapter->Device;
    ULONG i;

    if (!WxDevice)
        return;

    ExAcquireFastMutex(&WxDevice->AdapterLock);
    for (i = 0; i < WX_MAX_ADAPTERS; i++)
    {
        if (WxDevice->Adapters[i] == WxAdapter)
            WxDevice->Adapters[i] = NULL;
    }

    if (WxDevice->StationAdapter == WxAdapter->Adapter)
        WxDevice->StationAdapter = NULL;

    if (WxAdapter->PortType == WX_PORT_STATION && WxAdapter->PortId == 0 &&
        WxDevice->Ue.MiniportAdapterHandle == WxAdapter->NdisHandle)
    {
        WxDevice->Ue.Ports[0].InUse = FALSE;
        WxDevice->Ue.MiniportAdapterHandle = NULL;
        if (!WxAdapter->Initialized)
        {
            if (WxDevice->Ue.ScanWorkItem)
                NdisFreeIoWorkItem(WxDevice->Ue.ScanWorkItem);
            if (WxDevice->Ue.ConnectWorkItem)
                NdisFreeIoWorkItem(WxDevice->Ue.ConnectWorkItem);
            WxDevice->Ue.ScanWorkItem = NULL;
            WxDevice->Ue.ConnectWorkItem = NULL;
        }
    }
    ExReleaseFastMutex(&WxDevice->AdapterLock);

    WxAdapter->Initialized = FALSE;
    WxFreeOffloads(WxAdapter);
}

/* The adapter's OIDs pass through here first */

_Use_decl_annotations_
VOID
NTAPI
WxConfigureAdapterExtension(
    NETADAPTEREXT_INIT *ExtensionInit)
{
    NET_ADAPTER_EXTENSION_POWER_POLICY_CALLBACKS PowerCallbacks;

    WX_NETCX(PFN_WX_NET_ADAPTER_EXTENSION_INIT_SET_OID_PREPROCESS,
             NetAdapterExtensionInitSetOidRequestPreprocessCallback)(NetDriverGlobals, ExtensionInit, WxEvtPreprocessOid);
    WX_NETCX(PFN_WX_NETEX_ADAPTER_INIT_SET_DIRECT_OID_PREPROCESS,
             NetExAdapterInitSetDirectOidPreprocessCallback)(NetDriverGlobals, ExtensionInit, WxEvtPreprocessDirectOid);

    NET_ADAPTER_EXTENSION_POWER_POLICY_CALLBACKS_INIT(&PowerCallbacks);
    PowerCallbacks.EvtUpdateNdisPmParameters = WxEvtUpdatePmParameters;
    WX_NETCX(PFN_WX_NET_ADAPTER_EXTENSION_INIT_SET_POWER_POLICY,
             NetAdapterExtensionInitSetPowerPolicyCallbacks)(NetDriverGlobals, ExtensionInit, &PowerCallbacks);
}

static
VOID
NTAPI
WxEvtPreprocessOid(
    _In_ NETADAPTER Adapter,
    _In_ NDIS_OID_REQUEST *Request,
    _In_ WDFCONTEXT Context)
{
    PWX_ADAPTER WxAdapter = WxGetAdapter(Adapter);
    NDIS_STATUS Status;

    if (WxAdapter && WxAdapter->Initialized)
    {
        if (WxHandlePmOid(WxAdapter, Request))
            return;

        /* The upper edge speaks for the station port */
        if (WxAdapter->PortType == WX_PORT_STATION && WxAdapter->Device->UeReady)
        {
            Request->PortNumber = NDIS_DEFAULT_PORT_NUMBER;
            if (Request->RequestType == NdisRequestQueryInformation ||
                Request->RequestType == NdisRequestQueryStatistics)
            {
                ExAcquireFastMutex(&WxAdapter->Device->AdapterLock);
                Status = WdiHandleOidRequest(&WxAdapter->Device->Ue, Request);
                ExReleaseFastMutex(&WxAdapter->Device->AdapterLock);
            }
            else
            {
                Status = WdiHandleOidRequest(&WxAdapter->Device->Ue, Request);
            }
            if (Status != NDIS_STATUS_NOT_SUPPORTED)
            {
                if (Status != NDIS_STATUS_PENDING)
                {
                    WX_NETCX(PFN_WX_NET_ADAPTER_COMPLETE_OID, NetAdapterCompleteOidRequest)(
                        NetDriverGlobals, Adapter, Request, Status);
                }
                return;
            }
        }
    }

    WX_NETCX(PFN_WX_NET_ADAPTER_DISPATCH_PREPROCESSED_OID, NetAdapterDispatchPreprocessedOidRequest)(
        NetDriverGlobals, Adapter, Request, Context);
}

/* Direct OIDs can come at dispatch level, where the upper edge cannot wait on the device */
static
NTSTATUS
NTAPI
WxEvtPreprocessDirectOid(
    _In_ NETADAPTER Adapter,
    _In_ NDIS_OID_REQUEST *Request,
    _In_ WDFCONTEXT Context)
{
    return WX_NETCX(PFN_WX_NETEX_ADAPTER_DISPATCH_PREPROCESSED_DIRECT_OID, NetExAdapterDispatchPreprocessedDirectOid)(
        NetDriverGlobals, Adapter, Request, Context);
}

/* Power management */

_Use_decl_annotations_
ULONG
NTAPI
WxWakeEventsFromCapabilities(
    const WIFI_ADAPTER_WAKE_CAPABILITIES *Capabilities)
{
    ULONG Events = 0;

    if (Capabilities->NloDiscovery)
        Events |= NDIS_WLAN_WAKE_ON_NLO_DISCOVERY_SUPPORTED;
    if (Capabilities->ApAssociationLost)
        Events |= NDIS_WLAN_WAKE_ON_AP_ASSOCIATION_LOST_SUPPORTED;
    if (Capabilities->GtkHandshakeError)
        Events |= NDIS_WLAN_WAKE_ON_GTK_HANDSHAKE_ERROR_SUPPORTED;
    if (Capabilities->FourWayHandshakeRequest)
        Events |= NDIS_WLAN_WAKE_ON_4WAY_HANDSHAKE_REQUEST_SUPPORTED;

    /* Wake sources past the four NDIS names take the next bits, in wake source order */
    if (Capabilities->IncomingActionFrame)
        Events |= 1 << (WifiWakeSourceTypeIncomingActionFrame - 1);
    if (Capabilities->ClientDriverDiagnostic)
        Events |= 1 << (WifiWakeSourceTypeClientDriverDiagnostic - 1);

    return Events;
}

/* Tells NetAdapterCx what this port can wake on and offload, for the NDIS PM capabilities */
_Use_decl_annotations_
VOID
NTAPI
WxUpdatePmCapabilities(
    PWX_ADAPTER WxAdapter)
{
    NET_ADAPTER_NDIS_PM_CAPABILITIES Capabilities;

    NET_ADAPTER_NDIS_PM_CAPABILITIES_INIT(&Capabilities);
    Capabilities.MediaSpecificWakeUpEvents = WxWakeEventsFromCapabilities(&WxAdapter->WakeCapabilities);
    if (WxAdapter->RekeyCapabilities.Enabled)
        Capabilities.SupportedProtocolOffloads |= NDIS_PM_PROTOCOL_OFFLOAD_80211_RSN_REKEY_SUPPORTED;

    WX_NETCX(PFN_WX_NET_ADAPTER_EXTENSION_SET_PM_CAPABILITIES, NetAdapterExtensionSetNdisPmCapabilities)(
        NetDriverGlobals, WxAdapter->Adapter, &Capabilities);
}

static
VOID
NTAPI
WxEvtUpdatePmParameters(
    _In_ NETADAPTER Adapter,
    _Inout_ NDIS_PM_PARAMETERS *PmParameters)
{
    PWX_ADAPTER WxAdapter = WxGetAdapter(Adapter);

    if (!WxAdapter || PmParameters->Header.Size < NDIS_SIZEOF_NDIS_PM_PARAMETERS_REVISION_2)
        return;

    /* Hibernation leaves nothing running to wake on or offload to */
    if ((PmParameters->EnabledWoLPacketPatterns || PmParameters->EnabledProtocolOffloads) &&
        WdfDeviceGetSystemPowerAction(WxAdapter->Device->Device) == PowerActionHibernate)
    {
        PmParameters->EnabledWoLPacketPatterns = 0;
        PmParameters->EnabledProtocolOffloads = 0;
        return;
    }

    WxAdapter->EnabledWakeEvents = PmParameters->MediaSpecificWakeUpEvents &
                                   WxWakeEventsFromCapabilities(&WxAdapter->WakeCapabilities);
    WxAdapter->EnabledProtocolOffloads = PmParameters->EnabledProtocolOffloads;
}

/**
 * @brief
 * Tells NDIS why the port woke the system.
 */
_Use_decl_annotations_
VOID
NTAPI
WxReportWakeReason(
    PWX_ADAPTER WxAdapter,
    WIFI_WAKE_REASON_TYPE Reason)
{
    NDIS_STATUS_INDICATION Indication;
    NDIS_PM_WAKE_REASON WakeReason;

    RtlZeroMemory(&WakeReason, sizeof(WakeReason));
    WakeReason.Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
    WakeReason.Header.Revision = NDIS_PM_WAKE_REASON_REVISION_1;
    WakeReason.Header.Size = NDIS_SIZEOF_PM_WAKE_REASON_REVISION_1;
    WakeReason.WakeReason = NdisWakeReasonWlanNLODiscovery + (Reason - WifiWakeReasonTypeNloDiscovery);

    RtlZeroMemory(&Indication, sizeof(Indication));
    Indication.Header.Type = NDIS_OBJECT_TYPE_STATUS_INDICATION;
    Indication.Header.Revision = NDIS_STATUS_INDICATION_REVISION_1;
    Indication.Header.Size = NDIS_SIZEOF_STATUS_INDICATION_REVISION_1;
    Indication.SourceHandle = WxAdapter->NdisHandle;
    Indication.StatusCode = NDIS_STATUS_PM_WAKE_REASON;
    Indication.StatusBuffer = &WakeReason;
    Indication.StatusBufferSize = sizeof(WakeReason);

    WX_NETCX(PFN_WX_NET_ADAPTER_INDICATE_MINIPORT_STATUS, NetAdapterIndicateMiniportStatus)(
        NetDriverGlobals, WxAdapter->Adapter, &Indication);

    DPRINT1("Port %u woke the system, reason %d\n", WxAdapter->PortId, Reason);
}
