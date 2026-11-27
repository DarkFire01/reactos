/*
 * PROJECT:     ReactOS WiFiCx
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Client entry points
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "wificxp.h"

#define NDEBUG
#include <debug.h>

/* The WDI version this OS reports to its WiFiCx clients, 2.0.14 */
#define WX_OS_WDI_VERSION                   0x0002000E

/* WIFI_STATION_CAPABILITIES sizes of the older client versions */
#define WX_STATION_CAPABILITIES_SIZE_1_0    120
#define WX_STATION_CAPABILITIES_SIZE_1_1    136
#define WX_STATION_CAPABILITIES_SIZE_1_2    176

/* WIFI_WIFIDIRECT_CAPABILITIES and WIFI_ADAPTER_WAKE_CAPABILITIES before 1.2 */
#define WX_WFD_CAPABILITIES_SIZE_1_1        120
#define WX_WAKE_CAPABILITIES_SIZE_1_0       8
#define WX_WAKE_CAPABILITIES_SIZE_1_1       12

/* Clients read this as WDF_STRUCT_INFO; the first entry is the 8 byte adapter attributes block */
const size_t WxStructureSizes[WX_STRUCTURE_COUNT] =
{
    8,
    sizeof(WIFI_ADAPTER_POWER_OFFLOAD_RSN_REKEY_CAPABILITIES),
    sizeof(WIFI_ADAPTER_TX_DEMUX),
    sizeof(WIFI_ADAPTER_WAKE_CAPABILITIES),
    sizeof(WIFI_BAND_CAPABILITIES),
    sizeof(WIFI_BAND_INFO),
    sizeof(WIFI_DEVICE_CAPABILITIES),
    sizeof(WIFI_DEVICE_CONFIG),
    sizeof(WIFI_DRIVER_GLOBALS),
    sizeof(WIFI_PHY_CAPABILITIES),
    sizeof(WIFI_PHY_INFO),
    sizeof(WIFI_POWER_OFFLOAD_80211RSNREKEY_PARAMETERS),
    sizeof(WIFI_POWER_OFFLOAD_LIST),
    sizeof(WIFI_STATION_CAPABILITIES),
    sizeof(WIFI_WAKE_SOURCE_LIST),
    sizeof(WIFI_WIFIDIRECT_CAPABILITIES),
    sizeof(WIFI_POWER_OFFLOAD_ACTION_FRAME_WAKE_PATTERN_PARAMETERS)
};

/* Checks every call makes */

/**
 * @brief
 * Reports a client mistake. The fatal ones stop the system with the WiFi
 * adapter bugcheck; the rest only break into an attached debugger.
 */
_Use_decl_annotations_
VOID
NTAPI
WxReportViolation(
    PWX_CLIENT Client,
    BOOLEAN Fatal,
    WX_VIOLATION Violation,
    ULONG_PTR Parameter1,
    ULONG_PTR Parameter2)
{
    WDFOBJECT ClientDriver = NULL;

    if (Fatal)
    {
        if (Client && Client->ComponentGlobals)
            ClientDriver = ((PWDF_DRIVER_GLOBALS)Client->ComponentGlobals)->Driver;

        WdfCxVerifierKeBugCheck(ClientDriver, BUGCODE_WIFIADAPTER_DRIVER, Violation, Parameter1, Parameter2, 0);
        return;
    }

    if (KdRefreshDebuggerNotPresent())
        return;

    if (Violation == WxViolationStructureSize)
    {
        DbgPrintEx(DPFLTR_DEFAULT_ID, DPFLTR_ERROR_LEVEL,
                   "WiFiCx: structure Size is %lu, expected %lu\n", (ULONG)Parameter1, (ULONG)Parameter2);
    }
    else if (Violation == WxViolationDeprecatedField)
    {
        DbgPrintEx(DPFLTR_DEFAULT_ID, DPFLTR_WARNING_LEVEL,
                   "WiFiCx: %s is deprecated and has to be zero\n", (PCSTR)Parameter1);
    }

    DbgBreakPoint();
}

static
PWX_CLIENT
WxGetClient(
    _In_ PWIFI_DRIVER_GLOBALS Globals)
{
    PWX_CLIENT Client;

    if (!Globals)
    {
        WxReportViolation(NULL, TRUE, WxViolationBadGlobals, 0, 0);
        return NULL;
    }

    Client = CONTAINING_RECORD(Globals, WX_CLIENT, Public);
    if (Client->Signature != WX_CLIENT_SIGNATURE)
    {
        WxReportViolation(NULL, TRUE, WxViolationBadGlobals, (ULONG_PTR)Globals, 0);
        return NULL;
    }

    return Client;
}

static
PWX_CLIENT
WxEnterPassive(
    _In_ PWIFI_DRIVER_GLOBALS Globals)
{
    PWX_CLIENT Client = WxGetClient(Globals);
    KIRQL Irql = KeGetCurrentIrql();

    if (Client && Irql != PASSIVE_LEVEL)
        WxReportViolation(Client, TRUE, WxViolationNotPassive, Irql, 0);

    return Client;
}

static
PWX_CLIENT
WxEnterDispatch(
    _In_ PWIFI_DRIVER_GLOBALS Globals)
{
    PWX_CLIENT Client = WxGetClient(Globals);
    KIRQL Irql = KeGetCurrentIrql();

    if (Client && Irql > DISPATCH_LEVEL)
        WxReportViolation(Client, TRUE, WxViolationAboveDispatch, Irql, 0);

    return Client;
}

static
PWX_DEVICE
WxDeviceOf(
    _In_ PWX_CLIENT Client,
    _In_ WDFDEVICE Device)
{
    PWX_DEVICE WxDevice = Device ? WxGetDevice(Device) : NULL;

    if (!WxDevice)
        WxReportViolation(Client, TRUE, WxViolationNotInitialized, (ULONG_PTR)Device, 0);

    return WxDevice;
}

/* An adapter counts as a WiFi port once WifiAdapterInitialize gave it a port type */
static
PWX_ADAPTER
WxAdapterOf(
    _In_ PWX_CLIENT Client,
    _In_ NETADAPTER Adapter)
{
    PWX_ADAPTER WxAdapter = Adapter ? WxGetAdapter(Adapter) : NULL;

    if (!WxAdapter || !WxAdapter->PortType)
    {
        WxReportViolation(Client, TRUE, WxViolationNotInitialized, (ULONG_PTR)Adapter, 0);
        return NULL;
    }

    return WxAdapter;
}

/* Capability structures must not be smaller than the client's version defines */
static
VOID
WxCheckMinimumSize(
    _In_ PWX_CLIENT Client,
    _In_ ULONG Size,
    _In_ ULONG Expected)
{
    if (Size < Expected)
        WxReportViolation(Client, FALSE, WxViolationStructureSize, Size, Expected);
}

/* A smaller structure is an older client's; only clients past 1.3 may hand in a larger one */
static
VOID
WxVerifyTypeSize(
    _In_ PWX_CLIENT Client,
    _In_ ULONG Size,
    _In_ ULONG Expected)
{
    BOOLEAN Bad;

    if (Size == 0)
        Bad = TRUE;
    else if (Size < Expected)
        Bad = Client->Version > WX_VERSION(1, 3);
    else
        Bad = Size > Expected && Client->Version < WX_VERSION(1, 3);

    if (Bad)
        WxReportViolation(Client, FALSE, WxViolationStructureSize, Size, Expected);
}

/* NetAdapterCx calls past what the bound framework has are reported, not made */
static
BOOLEAN
WxNetFunctionPresent(
    _In_ ULONG Index,
    _In_ BOOLEAN ReturnsStatus)
{
    if (Index < NetFunctionCount)
        return TRUE;

    WdfDriverErrorReportApiMissing(WxDriver, NetFrameworkExtensionName, Index, ReturnsStatus);
    return FALSE;
}

/* Device */

static
NTSTATUS
NTAPI
WxApiDeviceInitConfig(
    _In_ PWIFI_DRIVER_GLOBALS Globals,
    _Inout_ PWDFDEVICE_INIT DeviceInit)
{
    PWX_CLIENT Client = WxEnterPassive(Globals);

    if (!Client)
        return STATUS_INVALID_DEVICE_REQUEST;

    return WxDeviceInitConfig(Client, DeviceInit);
}

static
ULONG
NTAPI
WxApiDeviceGetOsWdiVersion(
    _In_ PWIFI_DRIVER_GLOBALS Globals,
    _In_ WDFDEVICE Device)
{
    UNREFERENCED_PARAMETER(Device);

    /* Clients ask before WifiDeviceInitialize, to fill in WIFI_DEVICE_CONFIG */
    WxEnterPassive(Globals);
    return WX_OS_WDI_VERSION;
}

static
NTSTATUS
NTAPI
WxApiDeviceSetDeviceCapabilities(
    _In_ PWIFI_DRIVER_GLOBALS Globals,
    _In_ WDFDEVICE Device,
    _In_ const WIFI_DEVICE_CAPABILITIES *Capabilities)
{
    PWX_CLIENT Client = WxEnterPassive(Globals);
    PWX_DEVICE WxDevice;

    if (!Client || !(WxDevice = WxDeviceOf(Client, Device)))
        return STATUS_INVALID_DEVICE_REQUEST;

    /* 1.0 clients may leave the size unset */
    if (Client->Version != WX_VERSION(1, 0) || Capabilities->Size != 0)
        WxCheckMinimumSize(Client, Capabilities->Size, sizeof(*Capabilities));

    return WxSetDeviceCapabilities(WxDevice, Capabilities);
}

static
NTSTATUS
NTAPI
WxApiDeviceSetStationCapabilities(
    _In_ PWIFI_DRIVER_GLOBALS Globals,
    _In_ WDFDEVICE Device,
    _In_ const WIFI_STATION_CAPABILITIES *Capabilities)
{
    PWX_CLIENT Client = WxEnterPassive(Globals);
    WIFI_STATION_CAPABILITIES Copy;
    PWX_DEVICE WxDevice;
    ULONG Expected;
    ULONG Length;

    if (!Client || !(WxDevice = WxDeviceOf(Client, Device)))
        return STATUS_INVALID_DEVICE_REQUEST;

    if (Client->Version == WX_VERSION(1, 0))
        Expected = Capabilities->Size ? WX_STATION_CAPABILITIES_SIZE_1_0 : 0;
    else if (Client->Version == WX_VERSION(1, 1))
        Expected = WX_STATION_CAPABILITIES_SIZE_1_1;
    else
        Expected = WX_STATION_CAPABILITIES_SIZE_1_2;

    WxCheckMinimumSize(Client, Capabilities->Size, Expected);
    if (Client->Version >= WX_VERSION(1, 1) && Capabilities->HostWPA3FIPSModeEnabled_Deprecated)
    {
        WxReportViolation(Client, FALSE, WxViolationDeprecatedField,
                          (ULONG_PTR)"HostWPA3FIPSModeEnabled_Deprecated", 0);
    }

    /* A 1.0 client gets no say in the fields after 1.1, whatever its Size; the rest reads as zero */
    Length = Capabilities->Size ? Capabilities->Size : WX_STATION_CAPABILITIES_SIZE_1_0;
    if (Client->Version == WX_VERSION(1, 0))
        Length = min(Length, (ULONG)WX_STATION_CAPABILITIES_SIZE_1_1);
    Length = min(Length, (ULONG)sizeof(Copy));

    RtlZeroMemory(&Copy, sizeof(Copy));
    RtlCopyMemory(&Copy, Capabilities, Length);
    Copy.Size = Length;

    return WxSetStationCapabilities(WxDevice, &Copy);
}

static
NTSTATUS
NTAPI
WxApiDeviceSetWiFiDirectCapabilities(
    _In_ PWIFI_DRIVER_GLOBALS Globals,
    _In_ WDFDEVICE Device,
    _In_ const WIFI_WIFIDIRECT_CAPABILITIES *Capabilities)
{
    PWX_CLIENT Client = WxEnterPassive(Globals);
    PWX_DEVICE WxDevice;

    if (!Client || !(WxDevice = WxDeviceOf(Client, Device)))
        return STATUS_INVALID_DEVICE_REQUEST;

    if (Client->Version == WX_VERSION(1, 0))
    {
        if (Capabilities->Size != 0)
            WxCheckMinimumSize(Client, Capabilities->Size, WX_WFD_CAPABILITIES_SIZE_1_1);
    }
    else if (Client->Version == WX_VERSION(1, 1))
    {
        WxCheckMinimumSize(Client, Capabilities->Size, WX_WFD_CAPABILITIES_SIZE_1_1);
    }
    else
    {
        WxCheckMinimumSize(Client, Capabilities->Size, sizeof(*Capabilities));
    }

    return WxSetWfdCapabilities(WxDevice, Capabilities);
}

static
NTSTATUS
NTAPI
WxApiDeviceSetBandCapabilities(
    _In_ PWIFI_DRIVER_GLOBALS Globals,
    _In_ WDFDEVICE Device,
    _In_ const WIFI_BAND_CAPABILITIES *Capabilities)
{
    PWX_CLIENT Client = WxEnterPassive(Globals);
    PWX_DEVICE WxDevice;

    if (!Client || !(WxDevice = WxDeviceOf(Client, Device)))
        return STATUS_INVALID_DEVICE_REQUEST;

    return WxSetBandCapabilities(WxDevice, Capabilities);
}

static
NTSTATUS
NTAPI
WxApiDeviceSetPhyCapabilities(
    _In_ PWIFI_DRIVER_GLOBALS Globals,
    _In_ WDFDEVICE Device,
    _In_ const WIFI_PHY_CAPABILITIES *Capabilities)
{
    PWX_CLIENT Client = WxEnterPassive(Globals);
    PWX_DEVICE WxDevice;

    if (!Client || !(WxDevice = WxDeviceOf(Client, Device)))
        return STATUS_INVALID_DEVICE_REQUEST;

    return WxSetPhyCapabilities(WxDevice, Capabilities);
}

static
NTSTATUS
NTAPI
WxApiDeviceInitialize(
    _In_ PWIFI_DRIVER_GLOBALS Globals,
    _In_ WDFDEVICE Device,
    _In_ WIFI_DEVICE_CONFIG *Config)
{
    PWX_CLIENT Client = WxEnterPassive(Globals);

    if (!Client)
        return STATUS_INVALID_DEVICE_REQUEST;

    if (Config->Size != sizeof(*Config))
    {
        DPRINT1("WIFI_DEVICE_CONFIG of %lu bytes refused\n", Config->Size);
        return STATUS_INVALID_PARAMETER;
    }

    return WxDeviceInitialize(Client, Device, Config);
}

static
VOID
NTAPI
WxApiDeviceReceiveIndication(
    _In_ PWIFI_DRIVER_GLOBALS Globals,
    _In_ WDFDEVICE Device,
    _In_ UINT16 MessageId,
    _In_ WDFMEMORY Data)
{
    PWX_CLIENT Client = WxEnterDispatch(Globals);
    PWX_DEVICE WxDevice;

    if (!Client || !(WxDevice = WxDeviceOf(Client, Device)))
        return;

    WxReceiveIndication(WxDevice, MessageId, Data);
}

/* Adapter */

static
NTSTATUS
NTAPI
WxApiAdapterInitialize(
    _In_ PWIFI_DRIVER_GLOBALS Globals,
    _In_ NETADAPTER Adapter)
{
    if (!WxEnterPassive(Globals))
        return STATUS_INVALID_DEVICE_REQUEST;

    return WxAdapterInitialize(Adapter);
}

static
ULONG
NTAPI
WxApiAdapterGetPortId(
    _In_ PWIFI_DRIVER_GLOBALS Globals,
    _In_ NETADAPTER Adapter)
{
    PWX_CLIENT Client = WxEnterPassive(Globals);
    PWX_ADAPTER WxAdapter;

    if (!Client || !(WxAdapter = WxAdapterOf(Client, Adapter)))
        return WDI_PORT_ID_ADAPTER;

    return WxAdapter->PortId;
}

static
WIFI_ADAPTER_TYPE
NTAPI
WxApiAdapterInitGetType(
    _In_ PWIFI_DRIVER_GLOBALS Globals,
    _In_ NETADAPTER_INIT *AdapterInit)
{
    PWX_ADAPTER_INIT TypeContext;

    if (!WxEnterPassive(Globals))
        return WIFI_ADAPTER_EXTENSIBLE_STATION;

    TypeContext = WX_NETCX(PFN_WX_NET_ADAPTER_INIT_GET_TYPED_CONTEXT, NetAdapterInitGetTypedContextWorker)(
        NetDriverGlobals, AdapterInit, WDF_GET_CONTEXT_TYPE_INFO(WX_ADAPTER_INIT));
    if (!TypeContext)
    {
        WxReportViolation(NULL, FALSE, WxViolationNotInitialized, (ULONG_PTR)AdapterInit, 0);
        return WIFI_ADAPTER_EXTENSIBLE_STATION;
    }

    return TypeContext->Type;
}

static
WIFI_ADAPTER_TYPE
NTAPI
WxApiAdapterGetType(
    _In_ PWIFI_DRIVER_GLOBALS Globals,
    _In_ NETADAPTER Adapter)
{
    PWX_CLIENT Client = WxEnterPassive(Globals);
    PWX_ADAPTER WxAdapter;

    if (!Client || !(WxAdapter = WxAdapterOf(Client, Adapter)))
        return WIFI_ADAPTER_EXTENSIBLE_STATION;

    return WxAdapter->Type;
}

static
VOID
NTAPI
WxApiAdapterInitAddTxDemux(
    _In_ PWIFI_DRIVER_GLOBALS Globals,
    _In_ NETADAPTER_INIT *AdapterInit,
    _In_ const WIFI_ADAPTER_TX_DEMUX *Demux)
{
    PWX_CLIENT Client = WxEnterPassive(Globals);

    if (!Client)
        return;

    WxVerifyTypeSize(Client, Demux->Size, sizeof(*Demux));

    switch (Demux->Type)
    {
        case WifiAdapterTxDemuxTypePeerAddress:
            if (Demux->Range == 0 || Demux->Range > 128)
                WxReportViolation(Client, TRUE, WxViolationBadDemuxRange, Demux->Type, Demux->Range);
            break;

        case WifiAdapterTxDemuxTypeWmmInfo:
            if (Demux->Range < 2 || Demux->Range > 8)
                WxReportViolation(Client, TRUE, WxViolationBadDemuxRange, Demux->Type, Demux->Range);
            break;

        default:
            WxReportViolation(Client, TRUE, WxViolationBadDemuxType, Demux->Type, 0);
            WxReportViolation(Client, TRUE, WxViolationBadDemuxRange, Demux->Type, Demux->Range);
            break;
    }

    /* The two layouts agree, so the demux goes to NetAdapterCx as it is */
    WX_NETCX(PFN_WX_NET_ADAPTER_INIT_ADD_TX_DEMUX, NetAdapterInitAddTxDemux)(
        NetDriverGlobals, AdapterInit, (const NET_ADAPTER_TX_DEMUX *)Demux);
}

static
NET_EUI48_ADDRESS
NTAPI
WxApiTxQueueGetDemuxPeerAddress(
    _In_ PWIFI_DRIVER_GLOBALS Globals,
    _In_ NETPACKETQUEUE Queue)
{
    NET_EUI48_ADDRESS Address;

    RtlZeroMemory(&Address, sizeof(Address));
    if (WxEnterPassive(Globals) && WxNetFunctionPresent(NetTxQueueGetDemuxPeerAddressV2TableIndex, FALSE))
    {
        WX_NETCX(PFN_WX_NET_TX_QUEUE_GET_DEMUX_PEER_ADDRESS, NetTxQueueGetDemuxPeerAddressV2)(
            NetDriverGlobals, Queue, &Address);
    }

    return Address;
}

static
UINT8
NTAPI
WxApiTxQueueGetDemuxWmmInfo(
    _In_ PWIFI_DRIVER_GLOBALS Globals,
    _In_ NETPACKETQUEUE Queue)
{
    if (!WxEnterPassive(Globals))
        return 0;

    return WX_NETCX(PFN_WX_NET_TX_QUEUE_GET_DEMUX_WMM_INFO, NetTxQueueGetDemuxWmmInfo)(NetDriverGlobals, Queue);
}

static
VOID
NTAPI
WxApiAdapterAddPeer(
    _In_ PWIFI_DRIVER_GLOBALS Globals,
    _In_ NETADAPTER Adapter,
    _In_ const NET_EUI48_ADDRESS *Address)
{
    if (!WxEnterPassive(Globals) || !WxNetFunctionPresent(NetAdapterWifiAddPeerTableIndex, FALSE))
        return;

    WX_NETCX(PFN_WX_NET_ADAPTER_WIFI_PEER, NetAdapterWifiAddPeer)(NetDriverGlobals, Adapter, Address);
}

static
VOID
NTAPI
WxApiAdapterRemovePeer(
    _In_ PWIFI_DRIVER_GLOBALS Globals,
    _In_ NETADAPTER Adapter,
    _In_ const NET_EUI48_ADDRESS *Address)
{
    if (!WxEnterPassive(Globals) || !WxNetFunctionPresent(NetAdapterWifiRemovePeerTableIndex, FALSE))
        return;

    WX_NETCX(PFN_WX_NET_ADAPTER_WIFI_PEER, NetAdapterWifiRemovePeer)(NetDriverGlobals, Adapter, Address);
}

/* Adapter power */

static
VOID
NTAPI
WxApiAdapterPowerOffloadSetRsnRekeyCapabilities(
    _In_ PWIFI_DRIVER_GLOBALS Globals,
    _In_ NETADAPTER Adapter,
    _In_ const WIFI_ADAPTER_POWER_OFFLOAD_RSN_REKEY_CAPABILITIES *Capabilities)
{
    PWX_CLIENT Client = WxEnterPassive(Globals);
    PWX_ADAPTER WxAdapter;

    if (!Client)
        return;

    WxVerifyTypeSize(Client, Capabilities->Size, sizeof(*Capabilities));
    if (!(WxAdapter = WxAdapterOf(Client, Adapter)))
        return;

    RtlCopyMemory(&WxAdapter->RekeyCapabilities,
                  Capabilities,
                  min(Capabilities->Size, (ULONG)sizeof(WxAdapter->RekeyCapabilities)));
    WxUpdatePmCapabilities(WxAdapter);
}

/* The sizes each client version may use for WIFI_ADAPTER_WAKE_CAPABILITIES */
static
VOID
WxCheckWakeCapabilitiesSize(
    _In_ PWX_CLIENT Client,
    _In_ ULONG Size)
{
    ULONG Smallest;
    ULONG Largest;

    WxVerifyTypeSize(Client, Size, sizeof(WIFI_ADAPTER_WAKE_CAPABILITIES));

    if (Client->Version == WX_VERSION(1, 0))
    {
        Smallest = WX_WAKE_CAPABILITIES_SIZE_1_0;
        Largest = WX_WAKE_CAPABILITIES_SIZE_1_0;
    }
    else if (Client->Version == WX_VERSION(1, 1))
    {
        Smallest = WX_WAKE_CAPABILITIES_SIZE_1_0;
        Largest = WX_WAKE_CAPABILITIES_SIZE_1_1;
    }
    else
    {
        Smallest = sizeof(WIFI_ADAPTER_WAKE_CAPABILITIES);
        Largest = (Client->Version == WX_VERSION(1, 2)) ? Smallest : MAXULONG;
    }

    if (Size < Smallest || Size > Largest)
        WxReportViolation(Client, FALSE, WxViolationStructureSize, Size, Smallest);
}

static
VOID
NTAPI
WxApiAdapterSetWakeCapabilities(
    _In_ PWIFI_DRIVER_GLOBALS Globals,
    _In_ NETADAPTER Adapter,
    _In_ const WIFI_ADAPTER_WAKE_CAPABILITIES *Capabilities)
{
    PWX_CLIENT Client = WxEnterPassive(Globals);
    PWX_ADAPTER WxAdapter;
    PWX_DEVICE WxDevice;
    BOOLEAN WakesOnActionFrames;
    WDFDEVICE Device;

    if (!Client)
        return;

    WxCheckWakeCapabilitiesSize(Client, Capabilities->Size);

    /* Waking on action frames and having patterns to wake with go together */
    if (Client->Version >= WX_VERSION(1, 2))
    {
        Device = (WDFDEVICE)WX_NETCX(PFN_WX_NET_ADAPTER_GET_PARENT, NetAdapterGetParent)(NetDriverGlobals, Adapter);
        WxDevice = WxGetDevice(Device);
        WakesOnActionFrames = Capabilities->Size > FIELD_OFFSET(WIFI_ADAPTER_WAKE_CAPABILITIES, IncomingActionFrame) &&
                              Capabilities->IncomingActionFrame;

        if (WxDevice &&
            (WxDevice->StationCapabilities.MaxNumConfigurableActionFrameWakePatterns != 0) != WakesOnActionFrames)
        {
            WxReportViolation(Client, FALSE, WxViolationActionFrameWakeCapability,
                              WxDevice->StationCapabilities.MaxNumConfigurableActionFrameWakePatterns,
                              WakesOnActionFrames);
        }
    }

    if (!(WxAdapter = WxAdapterOf(Client, Adapter)))
        return;

    RtlZeroMemory(&WxAdapter->WakeCapabilities, sizeof(WxAdapter->WakeCapabilities));
    RtlCopyMemory(&WxAdapter->WakeCapabilities,
                  Capabilities,
                  min(Capabilities->Size, (ULONG)sizeof(WxAdapter->WakeCapabilities)));
    WxUpdatePmCapabilities(WxAdapter);
}

static
VOID
NTAPI
WxApiAdapterReportWakeReason(
    _In_ PWIFI_DRIVER_GLOBALS Globals,
    _In_ NETADAPTER Adapter,
    _In_ WIFI_WAKE_REASON_TYPE Reason)
{
    PWX_CLIENT Client = WxEnterPassive(Globals);
    PWX_ADAPTER WxAdapter;

    if (!Client || !(WxAdapter = WxGetAdapter(Adapter)))
        return;

    /* The reason belongs to the wake being disarmed, so only then can it be told */
    if (!WxAdapter->Device->Disarming)
        WxReportViolation(Client, TRUE, WxViolationWakeReasonNotDisarming, (ULONG_PTR)Adapter, Reason);

    if (Reason < WifiWakeReasonTypeNloDiscovery || Reason > WifiWakeReasonTypeClientDriverDiagnostic)
    {
        WxReportViolation(Client, TRUE, WxViolationBadWakeReason, Reason, 0);
        return;
    }

    WxReportWakeReason(WxAdapter, Reason);
}

/* Requests */

static
PVOID
NTAPI
WxApiRequestGetInOutBuffer(
    _In_ PWIFI_DRIVER_GLOBALS Globals,
    _In_ WIFIREQUEST Request,
    _Out_opt_ UINT *InputBufferLength,
    _Out_opt_ UINT *OutputBufferLength)
{
    PWX_REQUEST Context;

    if (!WxEnterDispatch(Globals))
        return NULL;

    Context = WxGetRequest(Request);
    if (InputBufferLength)
        *InputBufferLength = Context->InputLength;
    if (OutputBufferLength)
        *OutputBufferLength = Context->OutputLength;

    return Context->Buffer;
}

static
UINT16
NTAPI
WxApiRequestGetMessageId(
    _In_ PWIFI_DRIVER_GLOBALS Globals,
    _In_ WIFIREQUEST Request)
{
    if (!WxEnterDispatch(Globals))
        return 0;

    return WxGetRequest(Request)->MessageId;
}

static
VOID
NTAPI
WxApiRequestSetBytesNeeded(
    _In_ PWIFI_DRIVER_GLOBALS Globals,
    _In_ WIFIREQUEST Request,
    _In_ UINT BytesNeeded)
{
    if (!WxEnterDispatch(Globals))
        return;

    WxGetRequest(Request)->BytesNeeded = BytesNeeded;
}

static
VOID
NTAPI
WxApiRequestComplete(
    _In_ PWIFI_DRIVER_GLOBALS Globals,
    _In_ WIFIREQUEST Request,
    _In_ NTSTATUS Status,
    _In_ UINT BytesWritten)
{
    if (!WxEnterDispatch(Globals))
        return;

    WxCompleteRequest(Request, Status, BytesWritten);
}

/* WiFi Direct devices; nothing here asks the client for one, so only the init block can create one */

static
NTSTATUS
NTAPI
WxApiDirectDeviceCreate(
    _In_ PWIFI_DRIVER_GLOBALS Globals,
    _In_ WIFIDIRECT_DEVICE_INIT *Init,
    _In_opt_ WDF_OBJECT_ATTRIBUTES *Attributes,
    _Out_ WIFIDIRECTDEVICE *WifiDirectDevice)
{
    PWX_CLIENT Client = WxEnterPassive(Globals);
    WDF_OBJECT_ATTRIBUTES ContextAttributes;
    PWX_WFD_DEVICE Context;
    WDFOBJECT Object;
    NTSTATUS Status;

    *WifiDirectDevice = NULL;
    if (!Client)
        return STATUS_INVALID_DEVICE_REQUEST;

    if (!Init || Init->Signature != WX_WFD_INIT_SIGNATURE || Init->Created)
    {
        WxReportViolation(Client, FALSE, WxViolationNotInitialized, (ULONG_PTR)Init, 0);
        return STATUS_INVALID_PARAMETER;
    }

    Status = WdfObjectCreate(Attributes, &Object);
    if (!NT_SUCCESS(Status))
        return Status;

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&ContextAttributes, WX_WFD_DEVICE);
    Status = WdfObjectAllocateContext(Object, &ContextAttributes, (PVOID *)&Context);
    if (!NT_SUCCESS(Status))
    {
        WdfObjectDelete(Object);
        return Status;
    }

    Context->Device = Init->Device;
    Context->PortId = Init->PortId;
    Init->Created = (WIFIDIRECTDEVICE)Object;
    *WifiDirectDevice = (WIFIDIRECTDEVICE)Object;
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
WxApiDirectDeviceInitialize(
    _In_ PWIFI_DRIVER_GLOBALS Globals,
    _In_ WIFIDIRECTDEVICE WifiDirectDevice)
{
    PWX_CLIENT Client = WxEnterPassive(Globals);
    PWX_WFD_DEVICE Context;

    if (!Client)
        return STATUS_INVALID_DEVICE_REQUEST;

    Context = WxGetWfdDevice(WifiDirectDevice);
    if (!Context || !Context->Device)
        return STATUS_INSUFFICIENT_RESOURCES;

    Context->Initialized = TRUE;
    return STATUS_SUCCESS;
}

static
ULONG
NTAPI
WxApiDirectDeviceGetPortId(
    _In_ PWIFI_DRIVER_GLOBALS Globals,
    _In_ WIFIDIRECTDEVICE WifiDirectDevice)
{
    PWX_CLIENT Client = WxEnterPassive(Globals);
    PWX_WFD_DEVICE Context;

    if (!Client)
        return WDI_PORT_ID_ADAPTER;

    Context = WxGetWfdDevice(WifiDirectDevice);
    if (!Context || !Context->Initialized)
    {
        WxReportViolation(Client, TRUE, WxViolationNotInitialized, (ULONG_PTR)WifiDirectDevice, 0);
        return WDI_PORT_ID_ADAPTER;
    }

    return Context->PortId;
}

/* Power offloads and wake sources */

static
WIFI_POWER_OFFLOAD_TYPE
NTAPI
WxApiPowerOffloadGetType(
    _In_ PWIFI_DRIVER_GLOBALS Globals,
    _In_ WIFIPOWEROFFLOAD Offload)
{
    WxEnterPassive(Globals);
    return (WIFI_POWER_OFFLOAD_TYPE)((PWX_LIST_ENTRY)Offload)->Type;
}

static
NETADAPTER
NTAPI
WxApiPowerOffloadGetAdapter(
    _In_ PWIFI_DRIVER_GLOBALS Globals,
    _In_ WIFIPOWEROFFLOAD Offload)
{
    WxEnterPassive(Globals);
    return ((PWX_LIST_ENTRY)Offload)->Adapter;
}

/* The whole current structure is written back, Size included, whatever the client's Size was */
static
VOID
NTAPI
WxApiPowerOffloadGet80211RsnRekeyParameters(
    _In_ PWIFI_DRIVER_GLOBALS Globals,
    _In_ WIFIPOWEROFFLOAD Offload,
    _Inout_ WIFI_POWER_OFFLOAD_80211RSNREKEY_PARAMETERS *Parameters)
{
    PWX_CLIENT Client = WxEnterPassive(Globals);
    PWX_REKEY_OFFLOAD Rekey = CONTAINING_RECORD(Offload, WX_REKEY_OFFLOAD, Entry);
    WIFI_POWER_OFFLOAD_80211RSNREKEY_PARAMETERS Result;

    if (!Client)
        return;

    WxVerifyTypeSize(Client, Parameters->Size, sizeof(*Parameters));

    RtlZeroMemory(&Result, sizeof(Result));
    Result.Size = sizeof(Result);
    Result.ProtocolOffloadId = Rekey->ProtocolOffloadId;
    Result.ReplayCounter = Rekey->ReplayCounter;
    Result.KCKLength = Rekey->KCKLength;
    Result.KEKLength = Rekey->KEKLength;
    RtlCopyMemory(Result.KCK, Rekey->KCK, Rekey->KCKLength);
    RtlCopyMemory(Result.KEK, Rekey->KEK, Rekey->KEKLength);

    *Parameters = Result;
    RtlSecureZeroMemory(&Result, sizeof(Result));
}

static
VOID
NTAPI
WxApiPowerOffloadGetActionFrameWakePatternParameters(
    _In_ PWIFI_DRIVER_GLOBALS Globals,
    _In_ WIFIPOWEROFFLOAD Offload,
    _Inout_ WIFI_POWER_OFFLOAD_ACTION_FRAME_WAKE_PATTERN_PARAMETERS *Parameters)
{
    PWX_CLIENT Client = WxEnterPassive(Globals);
    WIFI_POWER_OFFLOAD_ACTION_FRAME_WAKE_PATTERN_PARAMETERS Result;
    ULONG Length;

    UNREFERENCED_PARAMETER(Offload);

    if (!Client)
        return;

    WxVerifyTypeSize(Client, Parameters->Size, sizeof(*Parameters));
    if (Parameters->Size < RTL_SIZEOF_THROUGH_FIELD(WIFI_POWER_OFFLOAD_ACTION_FRAME_WAKE_PATTERN_PARAMETERS,
                                                    ActionFrameAction))
    {
        WxReportViolation(Client, FALSE, WxViolationActionFrameWakeParameters, Parameters->Size, 0);
    }

    /* No action frame patterns are offered yet, so every one reads as matching nothing */
    Length = min(Parameters->Size, (ULONG)sizeof(Result));
    RtlZeroMemory(&Result, sizeof(Result));
    Result.Size = Length;
    RtlCopyMemory(Parameters, &Result, Length);
}

static
VOID
NTAPI
WxApiDeviceGetPowerOffloadList(
    _In_ PWIFI_DRIVER_GLOBALS Globals,
    _In_ WDFDEVICE Device,
    _Inout_ WIFI_POWER_OFFLOAD_LIST *List)
{
    PWX_CLIENT Client = WxEnterPassive(Globals);
    PWX_DEVICE WxDevice;

    if (!Client || !(WxDevice = WxDeviceOf(Client, Device)))
        return;

    WxGetPowerOffloadList(WxDevice, List);
}

static
SIZE_T
NTAPI
WxApiPowerOffloadListGetCount(
    _In_ PWIFI_DRIVER_GLOBALS Globals,
    _In_ const WIFI_POWER_OFFLOAD_LIST *List)
{
    PWX_CLIENT Client = WxEnterPassive(Globals);

    if (!Client)
        return 0;

    WxVerifyTypeSize(Client, List->Size, sizeof(*List));
    if (((const WX_LIST *)List->Reserved)->Signature != WX_OFFLOAD_LIST_SIGNATURE)
        WxReportViolation(Client, TRUE, WxViolationBadOffloadList, (ULONG_PTR)List, 0);

    return WxListGetCount(List->Reserved, WX_OFFLOAD_LIST_SIGNATURE);
}

static
WIFIPOWEROFFLOAD
NTAPI
WxApiPowerOffloadListGetElement(
    _In_ PWIFI_DRIVER_GLOBALS Globals,
    _In_ const WIFI_POWER_OFFLOAD_LIST *List,
    _In_ SIZE_T Index)
{
    PWX_CLIENT Client = WxEnterPassive(Globals);

    if (!Client)
        return NULL;

    WxVerifyTypeSize(Client, List->Size, sizeof(*List));
    if (((const WX_LIST *)List->Reserved)->Signature != WX_OFFLOAD_LIST_SIGNATURE)
        WxReportViolation(Client, TRUE, WxViolationBadOffloadList, (ULONG_PTR)List, 0);

    return (WIFIPOWEROFFLOAD)WxListGetElement(List->Reserved, WX_OFFLOAD_LIST_SIGNATURE, Index);
}

static
WIFI_WAKE_SOURCE_TYPE
NTAPI
WxApiWakeSourceGetType(
    _In_ PWIFI_DRIVER_GLOBALS Globals,
    _In_ WIFIWAKESOURCE WakeSource)
{
    WxEnterPassive(Globals);
    return (WIFI_WAKE_SOURCE_TYPE)((PWX_LIST_ENTRY)WakeSource)->Type;
}

static
NETADAPTER
NTAPI
WxApiWakeSourceGetAdapter(
    _In_ PWIFI_DRIVER_GLOBALS Globals,
    _In_ WIFIWAKESOURCE WakeSource)
{
    WxEnterPassive(Globals);
    return ((PWX_LIST_ENTRY)WakeSource)->Adapter;
}

static
VOID
NTAPI
WxApiDeviceGetWakeSourceList(
    _In_ PWIFI_DRIVER_GLOBALS Globals,
    _In_ WDFDEVICE Device,
    _Inout_ WIFI_WAKE_SOURCE_LIST *List)
{
    PWX_CLIENT Client = WxEnterPassive(Globals);
    PWX_DEVICE WxDevice;

    if (!Client)
        return;

    WxVerifyTypeSize(Client, List->Size, sizeof(*List));
    if (!(WxDevice = WxDeviceOf(Client, Device)))
        return;

    WxGetWakeSourceList(WxDevice, List);
}

static
SIZE_T
NTAPI
WxApiWakeSourceListGetCount(
    _In_ PWIFI_DRIVER_GLOBALS Globals,
    _In_ const WIFI_WAKE_SOURCE_LIST *List)
{
    PWX_CLIENT Client = WxEnterPassive(Globals);

    if (!Client)
        return 0;

    WxVerifyTypeSize(Client, List->Size, sizeof(*List));
    if (((const WX_LIST *)List->Reserved)->Signature != WX_WAKE_LIST_SIGNATURE)
        WxReportViolation(Client, TRUE, WxViolationBadWakeSourceList, (ULONG_PTR)List, 0);

    return WxListGetCount(List->Reserved, WX_WAKE_LIST_SIGNATURE);
}

static
WIFIWAKESOURCE
NTAPI
WxApiWakeSourceListGetElement(
    _In_ PWIFI_DRIVER_GLOBALS Globals,
    _In_ const WIFI_WAKE_SOURCE_LIST *List,
    _In_ SIZE_T Index)
{
    PWX_CLIENT Client = WxEnterPassive(Globals);

    if (!Client)
        return NULL;

    WxVerifyTypeSize(Client, List->Size, sizeof(*List));
    if (((const WX_LIST *)List->Reserved)->Signature != WX_WAKE_LIST_SIGNATURE)
        WxReportViolation(Client, TRUE, WxViolationBadWakeSourceList, (ULONG_PTR)List, 0);

    return (WIFIWAKESOURCE)WxListGetElement(List->Reserved, WX_WAKE_LIST_SIGNATURE, Index);
}

#define WX_EXPORT(Name, Function) Table[Name##TableIndex] = (WIFIFUNC)(Function)

_Use_decl_annotations_
VOID
NTAPI
WxBuildExportTable(
    WIFIFUNC *Table)
{
    WX_EXPORT(WifiDeviceInitConfig, WxApiDeviceInitConfig);
    WX_EXPORT(WifiDeviceGetOsWdiVersion, WxApiDeviceGetOsWdiVersion);
    WX_EXPORT(WifiDeviceSetDeviceCapabilities, WxApiDeviceSetDeviceCapabilities);
    WX_EXPORT(WifiDeviceSetStationCapabilities, WxApiDeviceSetStationCapabilities);
    WX_EXPORT(WifiDeviceSetWiFiDirectCapabilities, WxApiDeviceSetWiFiDirectCapabilities);
    WX_EXPORT(WifiDeviceSetBandCapabilities, WxApiDeviceSetBandCapabilities);
    WX_EXPORT(WifiDeviceSetPhyCapabilities, WxApiDeviceSetPhyCapabilities);
    WX_EXPORT(WifiDeviceInitialize, WxApiDeviceInitialize);
    WX_EXPORT(WifiDeviceReceiveIndication, WxApiDeviceReceiveIndication);
    WX_EXPORT(WifiAdapterInitialize, WxApiAdapterInitialize);
    WX_EXPORT(WifiRequestGetInOutBuffer, WxApiRequestGetInOutBuffer);
    WX_EXPORT(WifiRequestGetMessageId, WxApiRequestGetMessageId);
    WX_EXPORT(WifiRequestSetBytesNeeded, WxApiRequestSetBytesNeeded);
    WX_EXPORT(WifiRequestComplete, WxApiRequestComplete);
    WX_EXPORT(WifiAdapterPowerOffloadSetRsnRekeyCapabilities, WxApiAdapterPowerOffloadSetRsnRekeyCapabilities);
    WX_EXPORT(WifiAdapterSetWakeCapabilities, WxApiAdapterSetWakeCapabilities);
    WX_EXPORT(WifiAdapterReportWakeReason, WxApiAdapterReportWakeReason);
    WX_EXPORT(WifiDirectDeviceCreate, WxApiDirectDeviceCreate);
    WX_EXPORT(WifiDirectDeviceInitialize, WxApiDirectDeviceInitialize);
    WX_EXPORT(WifiAdapterGetPortId, WxApiAdapterGetPortId);
    WX_EXPORT(WifiAdapterInitGetType, WxApiAdapterInitGetType);
    WX_EXPORT(WifiAdapterGetType, WxApiAdapterGetType);
    WX_EXPORT(WifiDirectDeviceGetPortId, WxApiDirectDeviceGetPortId);
    WX_EXPORT(WifiAdapterInitAddTxDemux, WxApiAdapterInitAddTxDemux);
    WX_EXPORT(WifiTxQueueGetDemuxPeerAddress, WxApiTxQueueGetDemuxPeerAddress);
    WX_EXPORT(WifiTxQueueGetDemuxWmmInfo, WxApiTxQueueGetDemuxWmmInfo);
    WX_EXPORT(WifiAdapterAddPeer, WxApiAdapterAddPeer);
    WX_EXPORT(WifiAdapterRemovePeer, WxApiAdapterRemovePeer);
    WX_EXPORT(WifiPowerOffloadGetType, WxApiPowerOffloadGetType);
    WX_EXPORT(WifiPowerOffloadGetAdapter, WxApiPowerOffloadGetAdapter);
    WX_EXPORT(WifiPowerOffloadGet80211RSNRekeyParameters, WxApiPowerOffloadGet80211RsnRekeyParameters);
    WX_EXPORT(WifiDeviceGetPowerOffloadList, WxApiDeviceGetPowerOffloadList);
    WX_EXPORT(WifiPowerOffloadListGetCount, WxApiPowerOffloadListGetCount);
    WX_EXPORT(WifiPowerOffloadListGetElement, WxApiPowerOffloadListGetElement);
    WX_EXPORT(WifiWakeSourceGetType, WxApiWakeSourceGetType);
    WX_EXPORT(WifiWakeSourceGetAdapter, WxApiWakeSourceGetAdapter);
    WX_EXPORT(WifiDeviceGetWakeSourceList, WxApiDeviceGetWakeSourceList);
    WX_EXPORT(WifiWakeSourceListGetCount, WxApiWakeSourceListGetCount);
    WX_EXPORT(WifiWakeSourceListGetElement, WxApiWakeSourceListGetElement);
    WX_EXPORT(WifiPowerOffloadGetActionFrameWakePatternParameters, WxApiPowerOffloadGetActionFrameWakePatternParameters);
}
