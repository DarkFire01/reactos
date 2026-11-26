/*
 * PROJECT:     ReactOS DDK
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     NetAdapterCx power offload objects
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

typedef struct _NET_POWER_OFFLOAD_ARP_PARAMETERS
{
    ULONG Size;
    ULONG Id;
    NET_IPV4_ADDRESS RemoteIPv4Address;
    NET_IPV4_ADDRESS HostIPv4Address;
    NET_ADAPTER_LINK_LAYER_ADDRESS LinkLayerAddress;
} NET_POWER_OFFLOAD_ARP_PARAMETERS;

FORCEINLINE
VOID
NET_POWER_OFFLOAD_ARP_PARAMETERS_INIT(
    _Out_ NET_POWER_OFFLOAD_ARP_PARAMETERS *Parameters)
{
    RtlZeroMemory(Parameters, sizeof(*Parameters));
    Parameters->Size = sizeof(*Parameters);
}

typedef struct _NET_POWER_OFFLOAD_NS_PARAMETERS
{
    ULONG Size;
    ULONG Id;
    NET_IPV6_ADDRESS RemoteIPv6Address;
    NET_IPV6_ADDRESS SolicitedNodeIPv6Address;
    NET_IPV6_ADDRESS TargetIPv6Addresses[2];
    NET_ADAPTER_LINK_LAYER_ADDRESS LinkLayerAddress;
} NET_POWER_OFFLOAD_NS_PARAMETERS;

FORCEINLINE
VOID
NET_POWER_OFFLOAD_NS_PARAMETERS_INIT(
    _Out_ NET_POWER_OFFLOAD_NS_PARAMETERS *Parameters)
{
    RtlZeroMemory(Parameters, sizeof(*Parameters));
    Parameters->Size = sizeof(*Parameters);
}

typedef enum _NET_POWER_OFFLOAD_TYPE
{
    NetPowerOffloadTypeArp = 1,
    NetPowerOffloadTypeNS
} NET_POWER_OFFLOAD_TYPE;

typedef
_IRQL_requires_(PASSIVE_LEVEL)
WDFAPI
NET_POWER_OFFLOAD_TYPE
(NTAPI *PFN_NETPOWEROFFLOADGETTYPE)(
    _In_ PNET_DRIVER_GLOBALS DriverGlobals,
    _In_ NETPOWEROFFLOAD PowerOffload);

_IRQL_requires_(PASSIVE_LEVEL)
FORCEINLINE
NET_POWER_OFFLOAD_TYPE
NetPowerOffloadGetType(
    _In_ NETPOWEROFFLOAD PowerOffload)
{
    return ((PFN_NETPOWEROFFLOADGETTYPE)NetFunctions[NetPowerOffloadGetTypeTableIndex])(
        NetDriverGlobals, PowerOffload);
}

typedef
_IRQL_requires_(PASSIVE_LEVEL)
WDFAPI
NETADAPTER
(NTAPI *PFN_NETPOWEROFFLOADGETADAPTER)(
    _In_ PNET_DRIVER_GLOBALS DriverGlobals,
    _In_ NETPOWEROFFLOAD PowerOffload);

_IRQL_requires_(PASSIVE_LEVEL)
FORCEINLINE
NETADAPTER
NetPowerOffloadGetAdapter(
    _In_ NETPOWEROFFLOAD PowerOffload)
{
    return ((PFN_NETPOWEROFFLOADGETADAPTER)NetFunctions[NetPowerOffloadGetAdapterTableIndex])(
        NetDriverGlobals, PowerOffload);
}

typedef
_IRQL_requires_(PASSIVE_LEVEL)
WDFAPI
VOID
(NTAPI *PFN_NETPOWEROFFLOADGETARPPARAMETERS)(
    _In_ PNET_DRIVER_GLOBALS DriverGlobals,
    _In_ NETPOWEROFFLOAD PowerOffload,
    _Inout_ NET_POWER_OFFLOAD_ARP_PARAMETERS *Parameters);

_IRQL_requires_(PASSIVE_LEVEL)
FORCEINLINE
VOID
NetPowerOffloadGetArpParameters(
    _In_ NETPOWEROFFLOAD PowerOffload,
    _Inout_ NET_POWER_OFFLOAD_ARP_PARAMETERS *Parameters)
{
    ((PFN_NETPOWEROFFLOADGETARPPARAMETERS)NetFunctions[NetPowerOffloadGetArpParametersTableIndex])(
        NetDriverGlobals, PowerOffload, Parameters);
}

typedef
_IRQL_requires_(PASSIVE_LEVEL)
WDFAPI
VOID
(NTAPI *PFN_NETPOWEROFFLOADGETNSPARAMETERS)(
    _In_ PNET_DRIVER_GLOBALS DriverGlobals,
    _In_ NETPOWEROFFLOAD PowerOffload,
    _Inout_ NET_POWER_OFFLOAD_NS_PARAMETERS *Parameters);

_IRQL_requires_(PASSIVE_LEVEL)
FORCEINLINE
VOID
NetPowerOffloadGetNSParameters(
    _In_ NETPOWEROFFLOAD PowerOffload,
    _Inout_ NET_POWER_OFFLOAD_NS_PARAMETERS *Parameters)
{
    ((PFN_NETPOWEROFFLOADGETNSPARAMETERS)NetFunctions[NetPowerOffloadGetNSParametersTableIndex])(
        NetDriverGlobals, PowerOffload, Parameters);
}

#ifdef __cplusplus
}
#endif
