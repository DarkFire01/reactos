/*
 * PROJECT:     ReactOS DDK
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     NetAdapterCx wake source lists
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

typedef struct _NET_WAKE_SOURCE_LIST
{
    ULONG Size;
    void *Reserved[4];
} NET_WAKE_SOURCE_LIST;

FORCEINLINE
VOID
NET_WAKE_SOURCE_LIST_INIT(
    _Out_ NET_WAKE_SOURCE_LIST *List)
{
    RtlZeroMemory(List, sizeof(*List));
    List->Size = sizeof(*List);
}

typedef
_IRQL_requires_(PASSIVE_LEVEL)
WDFAPI
VOID
(NTAPI *PFN_NETDEVICEGETWAKESOURCELIST)(
    _In_ PNET_DRIVER_GLOBALS DriverGlobals,
    _In_ WDFDEVICE Device,
    _Inout_ NET_WAKE_SOURCE_LIST *List);

_IRQL_requires_(PASSIVE_LEVEL)
FORCEINLINE
VOID
NetDeviceGetWakeSourceList(
    _In_ WDFDEVICE Device,
    _Inout_ NET_WAKE_SOURCE_LIST *List)
{
    ((PFN_NETDEVICEGETWAKESOURCELIST)NetFunctions[NetDeviceGetWakeSourceListTableIndex])(
        NetDriverGlobals, Device, List);
}

typedef
_IRQL_requires_(PASSIVE_LEVEL)
WDFAPI
SIZE_T
(NTAPI *PFN_NETWAKESOURCELISTGETCOUNT)(
    _In_ PNET_DRIVER_GLOBALS DriverGlobals,
    _In_ CONST NET_WAKE_SOURCE_LIST *List);

_IRQL_requires_(PASSIVE_LEVEL)
FORCEINLINE
SIZE_T
NetWakeSourceListGetCount(
    _In_ CONST NET_WAKE_SOURCE_LIST *List)
{
    return ((PFN_NETWAKESOURCELISTGETCOUNT)NetFunctions[NetWakeSourceListGetCountTableIndex])(
        NetDriverGlobals, List);
}

typedef
_IRQL_requires_(PASSIVE_LEVEL)
WDFAPI
NETWAKESOURCE
(NTAPI *PFN_NETWAKESOURCELISTGETELEMENT)(
    _In_ PNET_DRIVER_GLOBALS DriverGlobals,
    _In_ CONST NET_WAKE_SOURCE_LIST *List,
    _In_ SIZE_T Index);

_IRQL_requires_(PASSIVE_LEVEL)
FORCEINLINE
NETWAKESOURCE
NetWakeSourceListGetElement(
    _In_ CONST NET_WAKE_SOURCE_LIST *List,
    _In_ SIZE_T Index)
{
    return ((PFN_NETWAKESOURCELISTGETELEMENT)NetFunctions[NetWakeSourceListGetElementTableIndex])(
        NetDriverGlobals, List, Index);
}

#ifdef __cplusplus
}
#endif
