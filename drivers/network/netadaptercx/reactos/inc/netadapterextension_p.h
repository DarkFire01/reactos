/*
 * PROJECT:     ReactOS NetAdapterCx
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     NetAdapter interface for media extensions such as WiFiCx and MBBCx
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/*
 * These structures are passed by media class extensions, which are built
 * against the same framework version, so only the 2.6 layouts exist.
 */

#pragma once

typedef struct _NETADAPTEREXT_INIT NETADAPTEREXT_INIT;

typedef
_Function_class_(EVT_NET_ADAPTER_PRE_PROCESS_OID_REQUEST)
_IRQL_requires_same_
_IRQL_requires_max_(DISPATCH_LEVEL)
VOID
NTAPI
EVT_NET_ADAPTER_PRE_PROCESS_OID_REQUEST(
    _In_ NETADAPTER Adapter,
    _In_ NDIS_OID_REQUEST *Request,
    _In_ WDFCONTEXT Context);
typedef EVT_NET_ADAPTER_PRE_PROCESS_OID_REQUEST *PFN_NET_ADAPTER_PRE_PROCESS_OID_REQUEST;

typedef
_Function_class_(EVT_NET_ADAPTER_PRE_PROCESS_DIRECT_OID_REQUEST)
_IRQL_requires_same_
_IRQL_requires_max_(DISPATCH_LEVEL)
VOID
NTAPI
EVT_NET_ADAPTER_PRE_PROCESS_DIRECT_OID_REQUEST(
    _In_ NETADAPTER Adapter,
    _In_ NDIS_OID_REQUEST *Request,
    _In_ WDFCONTEXT Context);
typedef EVT_NET_ADAPTER_PRE_PROCESS_DIRECT_OID_REQUEST *PFN_NET_ADAPTER_PRE_PROCESS_DIRECT_OID_REQUEST;

typedef
_Function_class_(EVT_NETEX_ADAPTER_PREPROCESS_DIRECT_OID)
_IRQL_requires_same_
_IRQL_requires_max_(DISPATCH_LEVEL)
NTSTATUS
NTAPI
EVT_NETEX_ADAPTER_PREPROCESS_DIRECT_OID(
    _In_ NETADAPTER Adapter,
    _In_ NDIS_OID_REQUEST *Request,
    _In_ WDFCONTEXT Context);
typedef EVT_NETEX_ADAPTER_PREPROCESS_DIRECT_OID *PFN_NETEX_ADAPTER_PREPROCESS_DIRECT_OID;

/* Maps a peer address to the transmit queue demux value */
typedef
_Function_class_(EVT_NET_ADAPTER_TX_PEER_DEMUX)
_IRQL_requires_same_
_IRQL_requires_max_(DISPATCH_LEVEL)
SIZE_T
NTAPI
EVT_NET_ADAPTER_TX_PEER_DEMUX(
    _In_ NETADAPTER Adapter,
    _In_ NET_EUI48_ADDRESS const *Address);
typedef EVT_NET_ADAPTER_TX_PEER_DEMUX *PFN_NET_ADAPTER_TX_PEER_DEMUX;

typedef struct _NET_ADAPTER_NDIS_PM_CAPABILITIES
{
    ULONG Size;
    ULONG MediaSpecificWakeUpEvents;
    ULONG SupportedProtocolOffloads;
} NET_ADAPTER_NDIS_PM_CAPABILITIES;

FORCEINLINE
VOID
NET_ADAPTER_NDIS_PM_CAPABILITIES_INIT(
    _Out_ NET_ADAPTER_NDIS_PM_CAPABILITIES *Capabilities)
{
    RtlZeroMemory(Capabilities, sizeof(*Capabilities));
    Capabilities->Size = sizeof(*Capabilities);
}

typedef
_Function_class_(EVT_NET_ADAPTER_UPDATE_NDIS_PM_PARAMETERS)
_IRQL_requires_same_
_IRQL_requires_max_(PASSIVE_LEVEL)
VOID
NTAPI
EVT_NET_ADAPTER_UPDATE_NDIS_PM_PARAMETERS(
    _In_ NETADAPTER Adapter,
    _Inout_ NDIS_PM_PARAMETERS *PmParameters);
typedef EVT_NET_ADAPTER_UPDATE_NDIS_PM_PARAMETERS *PFN_NET_ADAPTER_UPDATE_NDIS_PM_PARAMETERS;

typedef struct _NET_ADAPTER_EXTENSION_POWER_POLICY_CALLBACKS
{
    ULONG Size;
    PFN_NET_ADAPTER_UPDATE_NDIS_PM_PARAMETERS EvtUpdateNdisPmParameters;
} NET_ADAPTER_EXTENSION_POWER_POLICY_CALLBACKS;

FORCEINLINE
VOID
NET_ADAPTER_EXTENSION_POWER_POLICY_CALLBACKS_INIT(
    _Out_ NET_ADAPTER_EXTENSION_POWER_POLICY_CALLBACKS *Callbacks)
{
    RtlZeroMemory(Callbacks, sizeof(*Callbacks));
    Callbacks->Size = sizeof(*Callbacks);
}

typedef struct _NET_DRIVER_EXTENSION_CONFIG
{
    ULONG Size;
    BOOLEAN AllowNetAdapterCreation;
} NET_DRIVER_EXTENSION_CONFIG;

FORCEINLINE
VOID
NET_DRIVER_EXTENSION_CONFIG_INIT(
    _Out_ NET_DRIVER_EXTENSION_CONFIG *Config)
{
    RtlZeroMemory(Config, sizeof(*Config));
    Config->Size = sizeof(*Config);
}
