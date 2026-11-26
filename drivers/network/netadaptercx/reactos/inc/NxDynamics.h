/*
 * PROJECT:     ReactOS NetAdapterCx
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Client function table of the class extension
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/* Generated from the NETEXPORT definitions of the adapter sources */

#pragma once

#include <netfuncenum.h>

_IRQL_requires_max_(PASSIVE_LEVEL)
WDFAPI
NETADAPTER_INIT *
NETEXPORT(NetAdapterInitAllocate)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ WDFDEVICE Device);

_IRQL_requires_max_(PASSIVE_LEVEL)
WDFAPI
void
NETEXPORT(NetAdapterInitFree)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETADAPTER_INIT *AdapterInit);

_IRQL_requires_max_(PASSIVE_LEVEL)
WDFAPI
void
NETEXPORT(NetAdapterInitSetDatapathCallbacks)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _Inout_ NETADAPTER_INIT *AdapterInit,
    _In_ NET_ADAPTER_DATAPATH_CALLBACKS *DatapathCallbacks);

_Must_inspect_result_
_IRQL_requires_max_(PASSIVE_LEVEL)
WDFAPI
NTSTATUS
NETEXPORT(NetAdapterCreate)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETADAPTER_INIT *AdapterInit,
    _In_opt_ WDF_OBJECT_ATTRIBUTES *AdapterAttributes,
    _Out_ NETADAPTER *Adapter);

_Must_inspect_result_
_IRQL_requires_max_(PASSIVE_LEVEL)
WDFAPI
NTSTATUS
NETEXPORT(NetAdapterStart)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETADAPTER Adapter);

_IRQL_requires_max_(PASSIVE_LEVEL)
WDFAPI
void
NETEXPORT(NetAdapterStop)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETADAPTER Adapter);

WDFAPI
_IRQL_requires_(PASSIVE_LEVEL)
void
NETEXPORT(NetAdapterSetLinkLayerCapabilities)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETADAPTER Adapter,
    _In_ NET_ADAPTER_LINK_LAYER_CAPABILITIES *LinkLayerCapabilities);

WDFAPI
_IRQL_requires_(PASSIVE_LEVEL)
void
NETEXPORT(NetAdapterSetLinkLayerMtuSize)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETADAPTER Adapter,
    _In_ ULONG MtuSize);

_IRQL_requires_(PASSIVE_LEVEL)
WDFAPI
void
NETEXPORT(NetAdapterPowerOffloadSetArpCapabilities)(
    _In_ PNET_DRIVER_GLOBALS DriverGlobals,
    _In_ NETADAPTER Adapter,
    _In_ const NET_ADAPTER_POWER_OFFLOAD_ARP_CAPABILITIES *Capabilities);

_IRQL_requires_(PASSIVE_LEVEL)
WDFAPI
void
NETEXPORT(NetAdapterPowerOffloadSetNSCapabilities)(
    _In_ PNET_DRIVER_GLOBALS DriverGlobals,
    _In_ NETADAPTER Adapter,
    _In_ const NET_ADAPTER_POWER_OFFLOAD_NS_CAPABILITIES *Capabilities);

_IRQL_requires_(PASSIVE_LEVEL)
WDFAPI
void
NTAPI
NETEXPORT(NetAdapterWakeSetBitmapCapabilities)(
    _In_ PNET_DRIVER_GLOBALS DriverGlobals,
    _In_ NETADAPTER Adapter,
    _In_ const NET_ADAPTER_WAKE_BITMAP_CAPABILITIES *Capabilities);

_IRQL_requires_(PASSIVE_LEVEL)
WDFAPI
void
NTAPI
NETEXPORT(NetAdapterWakeSetMediaChangeCapabilities)(
    _In_ PNET_DRIVER_GLOBALS DriverGlobals,
    _In_ NETADAPTER Adapter,
    _In_ const NET_ADAPTER_WAKE_MEDIA_CHANGE_CAPABILITIES *Capabilities);

_IRQL_requires_(PASSIVE_LEVEL)
WDFAPI
void
NTAPI
NETEXPORT(NetAdapterWakeSetMagicPacketCapabilities)(
    _In_ PNET_DRIVER_GLOBALS DriverGlobals,
    _In_ NETADAPTER Adapter,
    _In_ const NET_ADAPTER_WAKE_MAGIC_PACKET_CAPABILITIES *Capabilities);

_IRQL_requires_(PASSIVE_LEVEL)
WDFAPI
void
NTAPI
NETEXPORT(NetAdapterWakeSetPacketFilterCapabilities)(
    _In_ PNET_DRIVER_GLOBALS DriverGlobals,
    _In_ NETADAPTER Adapter,
    _In_ const NET_ADAPTER_WAKE_PACKET_FILTER_CAPABILITIES *Capabilities);

_IRQL_requires_(PASSIVE_LEVEL)
WDFAPI
void
NETEXPORT(NetAdapterSetDataPathCapabilities)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETADAPTER Adapter,
    _In_ NET_ADAPTER_TX_CAPABILITIES *TxCapabilities,
    _In_ NET_ADAPTER_RX_CAPABILITIES *RxCapabilities);

WDFAPI
_IRQL_requires_max_(DISPATCH_LEVEL)
void
NETEXPORT(NetAdapterSetLinkState)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETADAPTER Adapter,
    _In_ NET_ADAPTER_LINK_STATE *State);

WDFAPI
_IRQL_requires_(PASSIVE_LEVEL)
NET_LUID
NETEXPORT(NetAdapterGetNetLuid)(
    _In_ NET_DRIVER_GLOBALS *Globals,
    _In_ NETADAPTER Adapter);

WDFAPI
_Must_inspect_result_
_IRQL_requires_(PASSIVE_LEVEL)
NTSTATUS
NETEXPORT(NetAdapterOpenConfiguration)(
    _In_ NET_DRIVER_GLOBALS *Globals,
    _In_ NETADAPTER Adapter,
    _In_opt_ WDF_OBJECT_ATTRIBUTES *ConfigurationAttributes,
    _Out_ NETCONFIGURATION *Configuration);

_IRQL_requires_max_(PASSIVE_LEVEL)
WDFAPI
void
NETEXPORT(NetAdapterSetPermanentLinkLayerAddress)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETADAPTER Adapter,
    _In_ NET_ADAPTER_LINK_LAYER_ADDRESS *LinkLayerAddress);

_IRQL_requires_max_(PASSIVE_LEVEL)
WDFAPI
void
NETEXPORT(NetAdapterSetCurrentLinkLayerAddress)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETADAPTER Adapter,
    _In_ NET_ADAPTER_LINK_LAYER_ADDRESS *LinkLayerAddress);

WDFAPI
_IRQL_requires_(PASSIVE_LEVEL)
void
NETEXPORT(NetAdapterOffloadSetChecksumCapabilities)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETADAPTER Adapter,
    _In_ NET_ADAPTER_OFFLOAD_CHECKSUM_CAPABILITIES *HardwareCapabilities);

WDFAPI
_IRQL_requires_(PASSIVE_LEVEL)
BOOLEAN
NETEXPORT(NetOffloadIsChecksumIPv4Enabled)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETOFFLOAD Offload);

WDFAPI
_IRQL_requires_(PASSIVE_LEVEL)
BOOLEAN
NETEXPORT(NetOffloadIsChecksumTcpEnabled)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETOFFLOAD Offload);

WDFAPI
_IRQL_requires_(PASSIVE_LEVEL)
BOOLEAN
NETEXPORT(NetOffloadIsChecksumUdpEnabled)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETOFFLOAD Offload);

_IRQL_requires_(PASSIVE_LEVEL)
void
NETEXPORT(NetAdapterReportWakeReasonPacket)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETADAPTER Adapter,
    _In_ const NET_ADAPTER_WAKE_REASON_PACKET *Reason);

_IRQL_requires_(PASSIVE_LEVEL)
void
NETEXPORT(NetAdapterReportWakeReasonMediaChange)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETADAPTER Adapter,
    _In_ NET_IF_MEDIA_CONNECT_STATE Reason);

_IRQL_requires_max_(PASSIVE_LEVEL)
WDFAPI
NETADAPTER
NETEXPORT(NetAdapterInitGetCreatedAdapter)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETADAPTER_INIT *AdapterInit);

_IRQL_requires_max_(PASSIVE_LEVEL)
WDFAPI
NETADAPTEREXT_INIT *
NETEXPORT(NetAdapterExtensionInitAllocate)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETADAPTER_INIT *AdapterInit);

_IRQL_requires_max_(PASSIVE_LEVEL)
WDFAPI
void
NETEXPORT(NetAdapterExtensionInitSetOidRequestPreprocessCallback)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _Inout_ NETADAPTEREXT_INIT *AdapterExtensionInit,
    _In_ PFN_NET_ADAPTER_PRE_PROCESS_OID_REQUEST PreprocessOidRequest);

_IRQL_requires_max_(PASSIVE_LEVEL)
WDFAPI
void
NETEXPORT(NetAdapterDispatchPreprocessedOidRequest)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETADAPTER Adapter,
    _In_ NDIS_OID_REQUEST *Request,
    _In_ WDFCONTEXT Context);

_IRQL_requires_max_(PASSIVE_LEVEL)
WDFAPI
WDFOBJECT
NETEXPORT(NetAdapterGetParent)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETADAPTER Adapter);

WDFAPI
_IRQL_requires_(PASSIVE_LEVEL)
ULONG
NETEXPORT(NetAdapterGetLinkLayerMtuSize)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETADAPTER Adapter);

_IRQL_requires_max_(PASSIVE_LEVEL)
WDFAPI
void
NTAPI
NETEXPORT(NetAdapterExtensionInitSetNdisPmCapabilities)(
    _In_ PNET_DRIVER_GLOBALS DriverGlobals,
    _Inout_ NETADAPTEREXT_INIT *AdapterExtensionInit,
    _In_ CONST NET_ADAPTER_NDIS_PM_CAPABILITIES *Capabilities);

WDFAPI
NDIS_HANDLE
NETEXPORT(NetAdapterWdmGetNdisHandle)(
    _In_ NET_DRIVER_GLOBALS *Globals,
    _In_ NETADAPTER Adapter);

_IRQL_requires_max_(DISPATCH_LEVEL)
WDFAPI
NDIS_HANDLE
NETEXPORT(NetAdapterDriverWdmGetHandle)(
    _In_ NET_DRIVER_GLOBALS *Globals,
    _In_ WDFDRIVER Driver);

_IRQL_requires_max_(PASSIVE_LEVEL)
WDFAPI
void
NETEXPORT(NetConfigurationClose)(
    _In_ NET_DRIVER_GLOBALS *Globals,
    _In_ NETCONFIGURATION Configuration);

_Must_inspect_result_
_IRQL_requires_max_(PASSIVE_LEVEL)
WDFAPI
NTSTATUS
NETEXPORT(NetConfigurationOpenSubConfiguration)(
    _In_ NET_DRIVER_GLOBALS *Globals,
    _In_ NETCONFIGURATION Configuration,
    _In_ PCUNICODE_STRING SubConfigurationName,
    _In_opt_ WDF_OBJECT_ATTRIBUTES *SubConfigurationAttributes,
    _Out_ NETCONFIGURATION *SubConfiguration);

_Must_inspect_result_
_IRQL_requires_max_(PASSIVE_LEVEL)
WDFAPI
NTSTATUS
NETEXPORT(NetConfigurationQueryUlong)(
    _In_ NET_DRIVER_GLOBALS *Globals,
    _In_ NETCONFIGURATION Configuration,
    _In_ NET_CONFIGURATION_QUERY_ULONG_FLAGS Flags,
    _In_ PCUNICODE_STRING ValueName,
    _Out_ PULONG Value);

_Must_inspect_result_
_IRQL_requires_max_(PASSIVE_LEVEL)
WDFAPI
NTSTATUS
NETEXPORT(NetConfigurationQueryString)(
    _In_ NET_DRIVER_GLOBALS *Globals,
    _In_ NETCONFIGURATION Configuration,
    _In_ PCUNICODE_STRING ValueName,
    _In_opt_ WDF_OBJECT_ATTRIBUTES *StringAttributes,
    _Out_ WDFSTRING *WdfString);

_Must_inspect_result_
_IRQL_requires_max_(PASSIVE_LEVEL)
WDFAPI
NTSTATUS
NETEXPORT(NetConfigurationQueryMultiString)(
    _In_ NET_DRIVER_GLOBALS *Globals,
    _In_ NETCONFIGURATION Configuration,
    _In_ PCUNICODE_STRING ValueName,
    _In_opt_ WDF_OBJECT_ATTRIBUTES *StringsAttributes,
    _Inout_ WDFCOLLECTION Collection);

_Must_inspect_result_
_IRQL_requires_max_(PASSIVE_LEVEL)
WDFAPI
NTSTATUS
NETEXPORT(NetConfigurationQueryBinary)(
    _In_ NET_DRIVER_GLOBALS *Globals,
    _In_ NETCONFIGURATION Configuration,
    _In_ PCUNICODE_STRING ValueName,
    _Strict_type_match_ _In_ POOL_TYPE PoolType,
    _In_opt_ WDF_OBJECT_ATTRIBUTES *MemoryAttributes,
    _Out_ WDFMEMORY *WdfMemory);

_Must_inspect_result_
_IRQL_requires_max_(PASSIVE_LEVEL)
WDFAPI
NTSTATUS
NETEXPORT(NetConfigurationQueryLinkLayerAddress)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETCONFIGURATION Configuration,
    _Out_ NET_ADAPTER_LINK_LAYER_ADDRESS *LinkLayerAddress);

_Must_inspect_result_
_IRQL_requires_max_(PASSIVE_LEVEL)
WDFAPI
NTSTATUS
NETEXPORT(NetConfigurationAssignUlong)(
    _In_ NET_DRIVER_GLOBALS *Globals,
    _In_ NETCONFIGURATION Configuration,
    _In_ PCUNICODE_STRING ValueName,
    _In_ ULONG Value);

_Must_inspect_result_
_IRQL_requires_max_(PASSIVE_LEVEL)
WDFAPI
NTSTATUS
NETEXPORT(NetConfigurationAssignUnicodeString)(
    _In_ NET_DRIVER_GLOBALS *Globals,
    _In_ NETCONFIGURATION Configuration,
    _In_ PCUNICODE_STRING ValueName,
    _In_ PCUNICODE_STRING Value);

_Must_inspect_result_
_IRQL_requires_max_(PASSIVE_LEVEL)
WDFAPI
NTSTATUS
NETEXPORT(NetConfigurationAssignMultiString)(
    _In_ NET_DRIVER_GLOBALS *Globals,
    _In_ NETCONFIGURATION Configuration,
    _In_ PCUNICODE_STRING ValueName,
    _In_ WDFCOLLECTION StringsCollection);

_Must_inspect_result_
_IRQL_requires_max_(PASSIVE_LEVEL)
WDFAPI
NTSTATUS
NETEXPORT(NetConfigurationAssignBinary)(
    _In_ NET_DRIVER_GLOBALS *Globals,
    _In_ NETCONFIGURATION Configuration,
    _In_ PCUNICODE_STRING ValueName,
    _In_reads_bytes_(BufferLength) void *Buffer,
    _In_ ULONG BufferLength);

_IRQL_requires_max_(PASSIVE_LEVEL)
WDFAPI
NTSTATUS
NTAPI
NETEXPORT(NetDeviceInitConfig)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _Inout_ WDFDEVICE_INIT *DeviceInit);

WDFAPI
_Must_inspect_result_
_IRQL_requires_(PASSIVE_LEVEL)
NTSTATUS
NETEXPORT(NetDeviceOpenConfiguration)(
    _In_ NET_DRIVER_GLOBALS *Globals,
    _In_ WDFDEVICE Device,
    _In_opt_ WDF_OBJECT_ATTRIBUTES *ConfigurationAttributes,
    _Out_ NETCONFIGURATION *Configuration);

_IRQL_requires_(PASSIVE_LEVEL)
WDFAPI
void
NTAPI
NETEXPORT(NetDeviceInitSetPowerPolicyEventCallbacks)(
    _In_ PNET_DRIVER_GLOBALS DriverGlobals,
    _Inout_ PWDFDEVICE_INIT DeviceInit,
    _In_ CONST NET_DEVICE_POWER_POLICY_EVENT_CALLBACKS *Callbacks);

_IRQL_requires_max_(PASSIVE_LEVEL)
WDFAPI
void
NETEXPORT(NetDeviceInitSetResetConfig)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ PWDFDEVICE_INIT DeviceInit,
    _In_ NET_DEVICE_RESET_CONFIG *ResetConfig);

WDFAPI
_Must_inspect_result_
_IRQL_requires_(PASSIVE_LEVEL)
NTSTATUS
NETEXPORT(NetDeviceAssignSupportedOidList)(
    _In_ NET_DRIVER_GLOBALS *Globals,
    _In_ WDFDEVICE Device,
    _In_reads_(SupportedOidsCount) NDIS_OID const *SupportedOids,
    _In_ SIZE_T SupportedOidsCount);

_IRQL_requires_(PASSIVE_LEVEL)
WDFAPI
NET_POWER_OFFLOAD_TYPE
NTAPI
NETEXPORT(NetPowerOffloadGetType)(
    _In_ PNET_DRIVER_GLOBALS DriverGlobals,
    _In_ NETPOWEROFFLOAD PowerOffload);

_IRQL_requires_(PASSIVE_LEVEL)
WDFAPI
void
NTAPI
NETEXPORT(NetPowerOffloadGetArpParameters)(
    _In_ PNET_DRIVER_GLOBALS DriverGlobals,
    _In_ NETPOWEROFFLOAD PowerOffload,
    _Inout_ NET_POWER_OFFLOAD_ARP_PARAMETERS *Parameters);

_IRQL_requires_(PASSIVE_LEVEL)
WDFAPI
void
NTAPI
NETEXPORT(NetPowerOffloadGetNSParameters)(
    _In_ PNET_DRIVER_GLOBALS DriverGlobals,
    _In_ NETPOWEROFFLOAD PowerOffload,
    _Inout_ NET_POWER_OFFLOAD_NS_PARAMETERS *Parameters);

_IRQL_requires_(PASSIVE_LEVEL)
WDFAPI
void
NTAPI
NETEXPORT(NetDeviceGetPowerOffloadList)(
    _In_ PNET_DRIVER_GLOBALS DriverGlobals,
    _In_ WDFDEVICE Device,
    _Inout_ NET_POWER_OFFLOAD_LIST *List);

_IRQL_requires_(PASSIVE_LEVEL)
WDFAPI
SIZE_T
NTAPI
NETEXPORT(NetPowerOffloadListGetCount)(
    _In_ PNET_DRIVER_GLOBALS DriverGlobals,
    _In_ const NET_POWER_OFFLOAD_LIST *List);

_IRQL_requires_(PASSIVE_LEVEL)
WDFAPI
NETPOWEROFFLOAD
NTAPI
NETEXPORT(NetPowerOffloadListGetElement)(
    _In_ PNET_DRIVER_GLOBALS DriverGlobals,
    _In_ const NET_POWER_OFFLOAD_LIST *List,
    _In_ SIZE_T Index);

WDFAPI
_IRQL_requires_(PASSIVE_LEVEL)
void
NETEXPORT(NetAdapterSetReceiveScalingCapabilities)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETADAPTER Adapter,
    _In_ NET_ADAPTER_RECEIVE_SCALING_CAPABILITIES const *Capabilities);

_Must_inspect_result_
_IRQL_requires_max_(PASSIVE_LEVEL)
WDFAPI
NTSTATUS
NETEXPORT(NetRxQueueCreate)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _Inout_ NETRXQUEUE_INIT *NetRxQueueInit,
    _In_opt_ WDF_OBJECT_ATTRIBUTES *RxQueueAttributes,
    _In_ NET_PACKET_QUEUE_CONFIG *Configuration,
    _Out_ NETPACKETQUEUE *RxQueue);

_IRQL_requires_max_(HIGH_LEVEL)
WDFAPI
void
NETEXPORT(NetRxQueueNotifyMoreReceivedPacketsAvailable)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETPACKETQUEUE RxQueue);

_IRQL_requires_max_(PASSIVE_LEVEL)
WDFAPI
ULONG
NETEXPORT(NetRxQueueInitGetQueueId)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETRXQUEUE_INIT *NetRxQueueInit);

_IRQL_requires_max_(PASSIVE_LEVEL)
WDFAPI
NET_RING_COLLECTION const *
NETEXPORT(NetRxQueueGetRingCollection)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETPACKETQUEUE NetRxQueue);

_IRQL_requires_max_(PASSIVE_LEVEL)
WDFAPI
void
NETEXPORT(NetRxQueueGetExtension)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETPACKETQUEUE NetRxQueue,
    _In_ NET_EXTENSION_QUERY const *Query,
    _Out_ NET_EXTENSION *Extension);

_Must_inspect_result_
_IRQL_requires_max_(PASSIVE_LEVEL)
WDFAPI
NTSTATUS
NETEXPORT(NetTxQueueCreate)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _Inout_ NETTXQUEUE_INIT *NetTxQueueInit,
    _In_opt_ WDF_OBJECT_ATTRIBUTES *TxQueueAttributes,
    _In_ NET_PACKET_QUEUE_CONFIG *Configuration,
    _Out_ NETPACKETQUEUE *TxQueue);

_IRQL_requires_max_(HIGH_LEVEL)
WDFAPI
void
NETEXPORT(NetTxQueueNotifyMoreCompletedPacketsAvailable)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETPACKETQUEUE TxQueue);

_IRQL_requires_max_(PASSIVE_LEVEL)
WDFAPI
ULONG
NETEXPORT(NetTxQueueInitGetQueueId)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETTXQUEUE_INIT *NetTxQueueInit);

_IRQL_requires_max_(PASSIVE_LEVEL)
WDFAPI
NET_RING_COLLECTION const *
NETEXPORT(NetTxQueueGetRingCollection)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETPACKETQUEUE NetTxQueue);

_IRQL_requires_max_(PASSIVE_LEVEL)
WDFAPI
void
NETEXPORT(NetTxQueueGetExtension)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETPACKETQUEUE NetTxQueue,
    _In_ NET_EXTENSION_QUERY const *Query,
    _Out_ NET_EXTENSION *Extension);

_IRQL_requires_(PASSIVE_LEVEL)
WDFAPI
NET_WAKE_SOURCE_TYPE
NTAPI
NETEXPORT(NetWakeSourceGetType)(
    _In_ PNET_DRIVER_GLOBALS DriverGlobals,
    _In_ NETWAKESOURCE WakeSource);

_IRQL_requires_(PASSIVE_LEVEL)
WDFAPI
NETADAPTER
NTAPI
NETEXPORT(NetWakeSourceGetAdapter)(
    _In_ PNET_DRIVER_GLOBALS DriverGlobals,
    _In_ NETWAKESOURCE WakeSource);

_IRQL_requires_(PASSIVE_LEVEL)
WDFAPI
void
NTAPI
NETEXPORT(NetWakeSourceGetBitmapParameters)(
    _In_ PNET_DRIVER_GLOBALS DriverGlobals,
    _In_ NETWAKESOURCE WakeSource,
    _Inout_ NET_WAKE_SOURCE_BITMAP_PARAMETERS *Parameters);

_IRQL_requires_(PASSIVE_LEVEL)
WDFAPI
void
NTAPI
NETEXPORT(NetWakeSourceGetMediaChangeParameters)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETWAKESOURCE WakeSource,
    _Inout_ NET_WAKE_SOURCE_MEDIA_CHANGE_PARAMETERS *Parameters);

_IRQL_requires_(PASSIVE_LEVEL)
WDFAPI
void
NTAPI
NETEXPORT(NetDeviceGetWakeSourceList)(
    _In_ PNET_DRIVER_GLOBALS DriverGlobals,
    _In_ WDFDEVICE Device,
    _Inout_ NET_WAKE_SOURCE_LIST *List);

_IRQL_requires_(PASSIVE_LEVEL)
WDFAPI
SIZE_T
NTAPI
NETEXPORT(NetWakeSourceListGetCount)(
    _In_ PNET_DRIVER_GLOBALS DriverGlobals,
    _In_ const NET_WAKE_SOURCE_LIST *List);

_IRQL_requires_(PASSIVE_LEVEL)
WDFAPI
NETWAKESOURCE
NTAPI
NETEXPORT(NetWakeSourceListGetElement)(
    _In_ PNET_DRIVER_GLOBALS DriverGlobals,
    _In_ const NET_WAKE_SOURCE_LIST *List,
    _In_ SIZE_T Index);

_IRQL_requires_(PASSIVE_LEVEL)
WDFAPI
void
NTAPI
NETEXPORT(NetAdapterWakeSetEapolPacketCapabilities)(
    _In_ PNET_DRIVER_GLOBALS DriverGlobals,
    _In_ NETADAPTER Adapter,
    _In_ const NET_ADAPTER_WAKE_EAPOL_PACKET_CAPABILITIES *Capabilities);

WDFAPI
_IRQL_requires_(PASSIVE_LEVEL)
VOID
NETEXPORT(NetAdapterSetReceiveFilterCapabilities)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETADAPTER Adapter,
    _In_ const NET_ADAPTER_RECEIVE_FILTER_CAPABILITIES *ReceiveFilter);

WDFAPI
_IRQL_requires_max_(DISPATCH_LEVEL)
NET_PACKET_FILTER_FLAGS
NETEXPORT(NetReceiveFilterGetPacketFilter)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETRECEIVEFILTER ReceiveFilter);

WDFAPI
_IRQL_requires_max_(DISPATCH_LEVEL)
SIZE_T
NETEXPORT(NetReceiveFilterGetMulticastAddressCount)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETRECEIVEFILTER ReceiveFilter);

WDFAPI
_IRQL_requires_max_(DISPATCH_LEVEL)
NET_ADAPTER_LINK_LAYER_ADDRESS const *
NETEXPORT(NetReceiveFilterGetMulticastAddressList)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETRECEIVEFILTER ReceiveFilter);

_IRQL_requires_max_(PASSIVE_LEVEL)
WDFAPI
NTSTATUS
NTAPI
NETEXPORT(NetDriverExtensionInitialize)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ WDFDRIVER Driver,
    _In_ const NET_DRIVER_EXTENSION_CONFIG *Config);

_IRQL_requires_max_(PASSIVE_LEVEL)
WDFAPI
void
NETEXPORT(NetAdapterExtensionInitSetDirectOidRequestPreprocessCallback)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _Inout_ NETADAPTEREXT_INIT *AdapterExtensionInit,
    _In_ PFN_NET_ADAPTER_PRE_PROCESS_DIRECT_OID_REQUEST PreprocessDirectOidRequest);

_IRQL_requires_max_(PASSIVE_LEVEL)
WDFAPI
void
NTAPI
NETEXPORT(NetExAdapterInitSetDirectOidPreprocessCallback)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _Inout_ NETADAPTEREXT_INIT *AdapterExtensionInit,
    _In_ PFN_NETEX_ADAPTER_PREPROCESS_DIRECT_OID PreprocessDirectOid);

_IRQL_requires_max_(PASSIVE_LEVEL)
WDFAPI
void
NETEXPORT(NetAdapterExtensionInitSetTxPeerDemuxCallback)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _Inout_ NETADAPTEREXT_INIT *AdapterExtensionInit,
    _In_ PFN_NET_ADAPTER_TX_PEER_DEMUX TxPeerDemux);

_IRQL_requires_max_(DISPATCH_LEVEL)
WDFAPI
void
NETEXPORT(NetAdapterDispatchPreprocessedDirectOidRequest)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETADAPTER Adapter,
    _In_ NDIS_OID_REQUEST *Request,
    _In_ WDFCONTEXT Context);

_IRQL_requires_max_(DISPATCH_LEVEL)
WDFAPI
NTSTATUS
NTAPI
NETEXPORT(NetExAdapterDispatchPreprocessedDirectOid)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETADAPTER Adapter,
    _In_ NDIS_OID_REQUEST *Request,
    _In_ WDFCONTEXT Context);

_IRQL_requires_max_(PASSIVE_LEVEL)
WDFAPI
void
NTAPI
NETEXPORT(NetAdapterExtensionSetNdisPmCapabilities)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETADAPTER Adapter,
    _In_ CONST NET_ADAPTER_NDIS_PM_CAPABILITIES *Capabilities);

_IRQL_requires_max_(PASSIVE_LEVEL)
WDFAPI
NTSTATUS
NTAPI
NETEXPORT(NetAdapterInitAllocateContext)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _Inout_ NETADAPTER_INIT *AdapterInit,
    _In_ WDF_OBJECT_ATTRIBUTES *Attributes,
    _Outptr_opt_ void **Context);

_IRQL_requires_max_(PASSIVE_LEVEL)
WDFAPI
void *
NTAPI
NETEXPORT(NetAdapterInitGetTypedContextWorker)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETADAPTER_INIT *AdapterInit,
    _In_ CONST WDF_OBJECT_CONTEXT_TYPE_INFO *TypeInfo);

WDFAPI
_IRQL_requires_(PASSIVE_LEVEL)
void
NETEXPORT(NetAdapterOffloadSetTxChecksumCapabilities)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETADAPTER Adapter,
    _In_ const NET_ADAPTER_OFFLOAD_TX_CHECKSUM_CAPABILITIES *HardwareCapabilities);

WDFAPI
_IRQL_requires_(PASSIVE_LEVEL)
BOOLEAN
NETEXPORT(NetOffloadIsTxChecksumIPv4Enabled)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETOFFLOAD Offload);

WDFAPI
_IRQL_requires_(PASSIVE_LEVEL)
BOOLEAN
NETEXPORT(NetOffloadIsTxChecksumTcpEnabled)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETOFFLOAD Offload);

WDFAPI
_IRQL_requires_(PASSIVE_LEVEL)
BOOLEAN
NETEXPORT(NetOffloadIsTxChecksumUdpEnabled)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETOFFLOAD Offload);

WDFAPI
_IRQL_requires_(PASSIVE_LEVEL)
void
NETEXPORT(NetAdapterOffloadSetRxChecksumCapabilities)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETADAPTER Adapter,
    _In_ const NET_ADAPTER_OFFLOAD_RX_CHECKSUM_CAPABILITIES *Capabilities);

WDFAPI
_IRQL_requires_(PASSIVE_LEVEL)
BOOLEAN
NETEXPORT(NetOffloadIsRxChecksumIPv4Enabled)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETOFFLOAD Offload);

WDFAPI
_IRQL_requires_(PASSIVE_LEVEL)
BOOLEAN
NETEXPORT(NetOffloadIsRxChecksumTcpEnabled)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETOFFLOAD Offload);

WDFAPI
_IRQL_requires_(PASSIVE_LEVEL)
BOOLEAN
NETEXPORT(NetOffloadIsRxChecksumUdpEnabled)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETOFFLOAD Offload);

WDFAPI
_IRQL_requires_(PASSIVE_LEVEL)
void
NETEXPORT(NetAdapterOffloadSetGsoCapabilities)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETADAPTER Adapter,
    _In_ NET_ADAPTER_OFFLOAD_GSO_CAPABILITIES *HardwareCapabilities);

WDFAPI
_IRQL_requires_(PASSIVE_LEVEL)
BOOLEAN
NETEXPORT(NetOffloadIsLsoIPv4Enabled)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETOFFLOAD Offload);

WDFAPI
_IRQL_requires_(PASSIVE_LEVEL)
BOOLEAN
NETEXPORT(NetOffloadIsLsoIPv6Enabled)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETOFFLOAD Offload);

WDFAPI
_IRQL_requires_(PASSIVE_LEVEL)
BOOLEAN
NETEXPORT(NetOffloadIsUsoIPv4Enabled)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETOFFLOAD Offload);

WDFAPI
_IRQL_requires_(PASSIVE_LEVEL)
BOOLEAN
NETEXPORT(NetOffloadIsUsoIPv6Enabled)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETOFFLOAD Offload);

WDFAPI
_IRQL_requires_(PASSIVE_LEVEL)
void
NETEXPORT(NetAdapterOffloadSetRscCapabilities)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETADAPTER Adapter,
    _In_ NET_ADAPTER_OFFLOAD_RSC_CAPABILITIES *HardwareCapabilities);

WDFAPI
_IRQL_requires_(PASSIVE_LEVEL)
BOOLEAN
NETEXPORT(NetOffloadIsTcpRscIPv4Enabled)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETOFFLOAD Offload);

WDFAPI
_IRQL_requires_(PASSIVE_LEVEL)
BOOLEAN
NETEXPORT(NetOffloadIsTcpRscIPv6Enabled)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETOFFLOAD Offload);

WDFAPI
_IRQL_requires_(PASSIVE_LEVEL)
BOOLEAN
NETEXPORT(NetOffloadIsRscTcpTimestampOptionEnabled)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETOFFLOAD Offload);

WDFAPI
_IRQL_requires_(PASSIVE_LEVEL)
void
NETEXPORT(NetAdapterOffloadSetIeee8021qTagCapabilities)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETADAPTER Adapter,
    _In_ NET_ADAPTER_OFFLOAD_IEEE8021Q_TAG_CAPABILITIES *HardwareCapabilities);

WDFAPI
_IRQL_requires_(PASSIVE_LEVEL)
void
NETEXPORT(NetAdapterInitAddTxDemux)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETADAPTER_INIT *AdapterInit,
    _In_ NET_ADAPTER_TX_DEMUX const *Demux);

WDFAPI
_IRQL_requires_(PASSIVE_LEVEL)
NET_ADAPTER_TX_DEMUX const *
NETEXPORT(NetAdapterGetTxPeerAddressDemux)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETADAPTER Adapter);

_IRQL_requires_(PASSIVE_LEVEL)
WDFAPI
NTSTATUS
NTAPI
NETEXPORT(NetBufferQueueCreate)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETEXECUTIONCONTEXT ExecutionContext,
    _In_ NET_BUFFER_QUEUE_CONFIG const *Config,
    _In_opt_ WDF_OBJECT_ATTRIBUTES *Attributes,
    _Outptr_ NETBUFFERQUEUE *BufferQueue);

_IRQL_requires_(PASSIVE_LEVEL)
WDFAPI
void
NTAPI
NETEXPORT(NetBufferQueueGetExtension)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETBUFFERQUEUE BufferQueue,
    _In_ NET_EXTENSION_QUERY const *Query,
    _Out_ NET_EXTENSION *Extension);

_IRQL_requires_max_(DISPATCH_LEVEL)
WDFAPI
NET_RING *
NTAPI
NETEXPORT(NetBufferQueueGetRing)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETBUFFERQUEUE BufferQueue);

_IRQL_requires_(PASSIVE_LEVEL)
WDFAPI
void
NETEXPORT(NetDeviceInitSetResetCapabilities)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _Inout_ PWDFDEVICE_INIT DeviceInit,
    _In_ const NET_DEVICE_RESET_CAPABILITIES *Capabilities);

_IRQL_requires_(PASSIVE_LEVEL)
WDFAPI
void
NETEXPORT(NetDeviceStoreResetDiagnostics)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ WDFDEVICE Device,
    _In_ SIZE_T ResetDiagnosticsSize,
    _In_reads_bytes_(ResetDiagnosticsSize) const UINT8 *ResetDiagnosticsBuffer);

_IRQL_requires_(PASSIVE_LEVEL)
WDFAPI
void
NETEXPORT(NetDeviceRequestReset)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ WDFDEVICE Device);

_Must_inspect_result_
_IRQL_requires_max_(PASSIVE_LEVEL)
WDFAPI
NTSTATUS
NETEXPORT(NetExecutionContextCreate)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ WDFDEVICE Device,
    _In_ NET_EXECUTION_CONTEXT_CONFIG const *Config,
    _In_opt_ WDF_OBJECT_ATTRIBUTES *ClientAttributes,
    _Out_ NETEXECUTIONCONTEXT *ExecutionContext);

_Must_inspect_result_
_IRQL_requires_(PASSIVE_LEVEL)
WDFAPI
NTSTATUS
NETEXPORT(NetExecutionContextTaskCreate)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETEXECUTIONCONTEXT NetExecutionContextHandle,
    _In_opt_ WDF_OBJECT_ATTRIBUTES *ClientAttributes,
    _In_ NET_EXECUTION_CONTEXT_TASK_CONFIG *NetExecutionContextTaskConfig,
    _Out_ NETEXECUTIONCONTEXTTASK *NetExecutionContextTaskHandle);

_IRQL_requires_max_(HIGH_LEVEL)
WDFAPI
void
NTAPI
NETEXPORT(NetExecutionContextNotify)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETEXECUTIONCONTEXT ExecutionContext);

_IRQL_requires_max_(DISPATCH_LEVEL)
WDFAPI
void
NETEXPORT(NetExecutionContextTaskEnqueue)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETEXECUTIONCONTEXTTASK NetExecutionContextTaskHandle);

_IRQL_requires_(PASSIVE_LEVEL)
WDFAPI
void
NETEXPORT(NetExecutionContextTaskWaitCompletion)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _Inout_ NETEXECUTIONCONTEXTTASK NetExecutionContextTaskHandle);

_IRQL_requires_(PASSIVE_LEVEL)
WDFAPI
NETADAPTER
NTAPI
NETEXPORT(NetPowerOffloadGetAdapter)(
    _In_ PNET_DRIVER_GLOBALS DriverGlobals,
    _In_ NETPOWEROFFLOAD PowerOffload);

_IRQL_requires_max_(PASSIVE_LEVEL)
WDFAPI
UINT8
NTAPI
NETEXPORT(NetTxQueueGetDemux8021p)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETPACKETQUEUE Queue);

_IRQL_requires_(PASSIVE_LEVEL)
WDFAPI
void
NTAPI
NETEXPORT(NetAdapterExtensionInitSetPowerPolicyCallbacks)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _Inout_ NETADAPTEREXT_INIT *AdapterExtensionInit,
    _In_ NET_ADAPTER_EXTENSION_POWER_POLICY_CALLBACKS *Callbacks);

WDFAPI
_IRQL_requires_(PASSIVE_LEVEL)
void
NETEXPORT(NetAdapterInitSetSelfManagedPowerReferences)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETADAPTER_INIT *AdapterInit,
    BOOLEAN SelfManagedPowerReference);

_IRQL_requires_max_(PASSIVE_LEVEL)
NETADAPTER_INIT *
NETEXPORT(NetAdapterLightweightInitAllocate)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ GUID const *NetworkInterfaceGuid);

_IRQL_requires_max_(PASSIVE_LEVEL)
WDFAPI
void
NTAPI
NETEXPORT(NetAdapterWifiDestroyPeerAddressDatapath)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETADAPTER Adapter,
    _In_ SIZE_T Demux);

WDFAPI
_IRQL_requires_(PASSIVE_LEVEL)
void
NETEXPORT(NetAdapterPauseOffloadCapabilities)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETADAPTER Adapter);

WDFAPI
_IRQL_requires_(PASSIVE_LEVEL)
void
NETEXPORT(NetAdapterResumeOffloadCapabilities)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETADAPTER Adapter);

WDFAPI
_IRQL_requires_(PASSIVE_LEVEL)
NET_WAKE_REASON_TYPE
NETEXPORT(NetAdapterQueryWakeReason)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETADAPTER Adapter);

_IRQL_requires_max_(PASSIVE_LEVEL)
WDFAPI
UINT8
NTAPI
NETEXPORT(NetTxQueueGetDemuxWmmInfo)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETPACKETQUEUE Queue);

_IRQL_requires_max_(PASSIVE_LEVEL)
WDFAPI
NET_EUI48_ADDRESS
NTAPI
NETEXPORT(NetTxQueueGetDemuxPeerAddress)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETPACKETQUEUE Queue);

WDFAPI
_IRQL_requires_(PASSIVE_LEVEL)
BOOLEAN
NETEXPORT(NetOffloadIsUdpRscEnabled)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETOFFLOAD Offload);

_IRQL_requires_(PASSIVE_LEVEL)
WDFAPI
void
NTAPI
NETEXPORT(NetAdapterCompleteOidRequest)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETADAPTER Adapter,
    _In_ NDIS_OID_REQUEST *Request,
    _In_ NDIS_STATUS Status);

_IRQL_requires_(PASSIVE_LEVEL)
WDFAPI
NTSTATUS
NTAPI
NETEXPORT(NetAdapterSetNative80211Attributes)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETADAPTER Adapter,
    _In_ NDIS_MINIPORT_ADAPTER_NATIVE_802_11_ATTRIBUTES *Attributes);

_IRQL_requires_max_(DISPATCH_LEVEL)
WDFAPI
void
NTAPI
NETEXPORT(NetAdapterIndicateMiniportStatus)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETADAPTER Adapter,
    _In_ NDIS_STATUS_INDICATION *NdisStatusIndication);

WDFAPI
_IRQL_requires_(PASSIVE_LEVEL)
void
NETEXPORT(NetAdapterWifiAddPeer)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETADAPTER Adapter,
    _In_ const NET_EUI48_ADDRESS *Address);

WDFAPI
_IRQL_requires_(PASSIVE_LEVEL)
void
NETEXPORT(NetAdapterWifiRemovePeer)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETADAPTER Adapter,
    _In_ const NET_EUI48_ADDRESS *Address);

_IRQL_requires_max_(PASSIVE_LEVEL)
WDFAPI
void
NTAPI
NETEXPORT(NetTxQueueGetDemuxPeerAddressV2)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ NETPACKETQUEUE Queue,
    _Out_ NET_EUI48_ADDRESS *Address);

_IRQL_requires_max_(PASSIVE_LEVEL)
WDFAPI
ULONG
NTAPI
NETEXPORT(NetDeviceGetSupportedDeviceResetTypes)(
    _In_ NET_DRIVER_GLOBALS *DriverGlobals,
    _In_ WDFDEVICE Device);

_IRQL_requires_max_(PASSIVE_LEVEL)
WDFAPI
NTSTATUS
NTAPI
NETEXPORT(NetMemoryCollectionCreate)(
    _In_ NET_DRIVER_GLOBALS *Globals,
    _In_ WDFDEVICE Device,
    _In_opt_ WDF_OBJECT_ATTRIBUTES *ClientAttributes,
    _In_ const NET_MEMORY_COLLECTION_CONFIG *MemoryCollectionConfiguration,
    _Out_ NETMEMORYCOLLECTION *MemoryCollection);

_IRQL_requires_max_(PASSIVE_LEVEL)
WDFAPI
NTSTATUS
NTAPI
NETEXPORT(NetMemoryCreate)(
    _In_ NET_DRIVER_GLOBALS *Globals,
    _In_ NETMEMORYCOLLECTION MemoryCollection,
    _In_ const NET_MEMORY_CONFIG *Configuration,
    _Out_ NET_MEMORY_ID *MemoryId);

_IRQL_requires_max_(PASSIVE_LEVEL)
WDFAPI
void
NTAPI
NETEXPORT(NetMemoryDestroy)(
    _In_ NET_DRIVER_GLOBALS *Globals,
    _In_ NETMEMORYCOLLECTION MemoryCollection,
    _In_ NET_MEMORY_ID MemoryId);

#ifdef NX_DYNAMICS_GENERATE_TABLE

typedef VOID (NTAPI *PFN_NETCX_FUNCTION)(VOID);

/* Function table in NETFUNCENUM order */
static const PFN_NETCX_FUNCTION NxFunctionTable[NetFunctionTableNumEntriesAll] =
{
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetAdapterInitAllocate)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetAdapterInitFree)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetAdapterInitSetDatapathCallbacks)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetAdapterCreate)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetAdapterStart)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetAdapterStop)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetAdapterSetLinkLayerCapabilities)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetAdapterSetLinkLayerMtuSize)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetAdapterPowerOffloadSetArpCapabilities)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetAdapterPowerOffloadSetNSCapabilities)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetAdapterWakeSetBitmapCapabilities)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetAdapterWakeSetMediaChangeCapabilities)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetAdapterWakeSetMagicPacketCapabilities)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetAdapterWakeSetPacketFilterCapabilities)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetAdapterSetDataPathCapabilities)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetAdapterSetLinkState)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetAdapterGetNetLuid)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetAdapterOpenConfiguration)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetAdapterSetPermanentLinkLayerAddress)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetAdapterSetCurrentLinkLayerAddress)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetAdapterOffloadSetChecksumCapabilities)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetOffloadIsChecksumIPv4Enabled)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetOffloadIsChecksumTcpEnabled)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetOffloadIsChecksumUdpEnabled)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetAdapterReportWakeReasonPacket)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetAdapterReportWakeReasonMediaChange)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetAdapterInitGetCreatedAdapter)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetAdapterExtensionInitAllocate)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetAdapterExtensionInitSetOidRequestPreprocessCallback)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetAdapterDispatchPreprocessedOidRequest)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetAdapterGetParent)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetAdapterGetLinkLayerMtuSize)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetAdapterExtensionInitSetNdisPmCapabilities)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetAdapterWdmGetNdisHandle)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetAdapterDriverWdmGetHandle)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetConfigurationClose)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetConfigurationOpenSubConfiguration)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetConfigurationQueryUlong)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetConfigurationQueryString)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetConfigurationQueryMultiString)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetConfigurationQueryBinary)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetConfigurationQueryLinkLayerAddress)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetConfigurationAssignUlong)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetConfigurationAssignUnicodeString)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetConfigurationAssignMultiString)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetConfigurationAssignBinary)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetDeviceInitConfig)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetDeviceOpenConfiguration)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetDeviceInitSetPowerPolicyEventCallbacks)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetDeviceInitSetResetConfig)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetDeviceAssignSupportedOidList)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetPowerOffloadGetType)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetPowerOffloadGetArpParameters)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetPowerOffloadGetNSParameters)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetDeviceGetPowerOffloadList)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetPowerOffloadListGetCount)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetPowerOffloadListGetElement)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetAdapterSetReceiveScalingCapabilities)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetRxQueueCreate)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetRxQueueNotifyMoreReceivedPacketsAvailable)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetRxQueueInitGetQueueId)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetRxQueueGetRingCollection)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetRxQueueGetExtension)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetTxQueueCreate)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetTxQueueNotifyMoreCompletedPacketsAvailable)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetTxQueueInitGetQueueId)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetTxQueueGetRingCollection)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetTxQueueGetExtension)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetWakeSourceGetType)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetWakeSourceGetAdapter)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetWakeSourceGetBitmapParameters)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetWakeSourceGetMediaChangeParameters)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetDeviceGetWakeSourceList)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetWakeSourceListGetCount)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetWakeSourceListGetElement)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetAdapterWakeSetEapolPacketCapabilities)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetAdapterSetReceiveFilterCapabilities)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetReceiveFilterGetPacketFilter)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetReceiveFilterGetMulticastAddressCount)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetReceiveFilterGetMulticastAddressList)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetDriverExtensionInitialize)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetAdapterExtensionInitSetDirectOidRequestPreprocessCallback)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetExAdapterInitSetDirectOidPreprocessCallback)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetAdapterExtensionInitSetTxPeerDemuxCallback)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetAdapterDispatchPreprocessedDirectOidRequest)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetExAdapterDispatchPreprocessedDirectOid)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetAdapterExtensionSetNdisPmCapabilities)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetAdapterInitAllocateContext)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetAdapterInitGetTypedContextWorker)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetAdapterOffloadSetTxChecksumCapabilities)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetOffloadIsTxChecksumIPv4Enabled)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetOffloadIsTxChecksumTcpEnabled)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetOffloadIsTxChecksumUdpEnabled)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetAdapterOffloadSetRxChecksumCapabilities)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetOffloadIsRxChecksumIPv4Enabled)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetOffloadIsRxChecksumTcpEnabled)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetOffloadIsRxChecksumUdpEnabled)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetAdapterOffloadSetGsoCapabilities)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetOffloadIsLsoIPv4Enabled)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetOffloadIsLsoIPv6Enabled)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetOffloadIsUsoIPv4Enabled)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetOffloadIsUsoIPv6Enabled)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetAdapterOffloadSetRscCapabilities)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetOffloadIsTcpRscIPv4Enabled)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetOffloadIsTcpRscIPv6Enabled)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetOffloadIsRscTcpTimestampOptionEnabled)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetAdapterOffloadSetIeee8021qTagCapabilities)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetAdapterInitAddTxDemux)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetAdapterGetTxPeerAddressDemux)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetBufferQueueCreate)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetBufferQueueGetExtension)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetBufferQueueGetRing)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetDeviceInitSetResetCapabilities)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetDeviceStoreResetDiagnostics)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetDeviceRequestReset)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetExecutionContextCreate)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetExecutionContextTaskCreate)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetExecutionContextNotify)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetExecutionContextTaskEnqueue)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetExecutionContextTaskWaitCompletion)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetPowerOffloadGetAdapter)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetTxQueueGetDemux8021p)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetAdapterExtensionInitSetPowerPolicyCallbacks)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetAdapterInitSetSelfManagedPowerReferences)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetAdapterLightweightInitAllocate)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetAdapterWifiDestroyPeerAddressDatapath)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetAdapterPauseOffloadCapabilities)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetAdapterResumeOffloadCapabilities)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetAdapterQueryWakeReason)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetTxQueueGetDemuxWmmInfo)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetTxQueueGetDemuxPeerAddress)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetOffloadIsUdpRscEnabled)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetAdapterCompleteOidRequest)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetAdapterSetNative80211Attributes)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetAdapterIndicateMiniportStatus)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetAdapterWifiAddPeer)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetAdapterWifiRemovePeer)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetTxQueueGetDemuxPeerAddressV2)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetDeviceGetSupportedDeviceResetTypes)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetMemoryCollectionCreate)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetMemoryCreate)),
    reinterpret_cast<PFN_NETCX_FUNCTION>(NETEXPORT(NetMemoryDestroy)),
};

static_assert(RTL_NUMBER_OF(NxFunctionTable) == NetFunctionTableNumEntriesAll, "Function table out of sync");

#include <netcxbind.h>

#endif
