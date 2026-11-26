/*
 * PROJECT:     ReactOS DDK
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     NetAdapterCx power offload lists
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

typedef struct _NET_POWER_OFFLOAD_LIST
{
    ULONG Size;
    void *Reserved[4];
} NET_POWER_OFFLOAD_LIST;

FORCEINLINE
VOID
NET_POWER_OFFLOAD_LIST_INIT(
    _Out_ NET_POWER_OFFLOAD_LIST *List)
{
    RtlZeroMemory(List, sizeof(*List));
    List->Size = sizeof(*List);
}

typedef
_IRQL_requires_(PASSIVE_LEVEL)
WDFAPI
VOID
(NTAPI *PFN_NETDEVICEGETPOWEROFFLOADLIST)(
    _In_ PNET_DRIVER_GLOBALS DriverGlobals,
    _In_ WDFDEVICE Device,
    _Inout_ NET_POWER_OFFLOAD_LIST *List);

_IRQL_requires_(PASSIVE_LEVEL)
FORCEINLINE
VOID
NetDeviceGetPowerOffloadList(
    _In_ WDFDEVICE Device,
    _Inout_ NET_POWER_OFFLOAD_LIST *List)
{
    ((PFN_NETDEVICEGETPOWEROFFLOADLIST)NetFunctions[NetDeviceGetPowerOffloadListTableIndex])(
        NetDriverGlobals, Device, List);
}

typedef
_IRQL_requires_(PASSIVE_LEVEL)
WDFAPI
SIZE_T
(NTAPI *PFN_NETPOWEROFFLOADLISTGETCOUNT)(
    _In_ PNET_DRIVER_GLOBALS DriverGlobals,
    _In_ CONST NET_POWER_OFFLOAD_LIST *List);

_IRQL_requires_(PASSIVE_LEVEL)
FORCEINLINE
SIZE_T
NetPowerOffloadListGetCount(
    _In_ CONST NET_POWER_OFFLOAD_LIST *List)
{
    return ((PFN_NETPOWEROFFLOADLISTGETCOUNT)NetFunctions[NetPowerOffloadListGetCountTableIndex])(
        NetDriverGlobals, List);
}

typedef
_IRQL_requires_(PASSIVE_LEVEL)
WDFAPI
NETPOWEROFFLOAD
(NTAPI *PFN_NETPOWEROFFLOADLISTGETELEMENT)(
    _In_ PNET_DRIVER_GLOBALS DriverGlobals,
    _In_ CONST NET_POWER_OFFLOAD_LIST *List,
    _In_ SIZE_T Index);

_IRQL_requires_(PASSIVE_LEVEL)
FORCEINLINE
NETPOWEROFFLOAD
NetPowerOffloadListGetElement(
    _In_ CONST NET_POWER_OFFLOAD_LIST *List,
    _In_ SIZE_T Index)
{
    return ((PFN_NETPOWEROFFLOADLISTGETELEMENT)NetFunctions[NetPowerOffloadListGetElementTableIndex])(
        NetDriverGlobals, List, Index);
}

#ifdef __cplusplus
}
#endif
