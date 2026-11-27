/*
 * PROJECT:     ReactOS DDK
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     WiFiCx power offload lists
 */

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/* Reserved is owned by the class extension */
typedef struct _WIFI_POWER_OFFLOAD_LIST
{
    ULONG Size;
    VOID *Reserved[4];
} WIFI_POWER_OFFLOAD_LIST;

FORCEINLINE
VOID
WIFI_POWER_OFFLOAD_LIST_INIT(
    _Out_ WIFI_POWER_OFFLOAD_LIST *List)
{
    RtlZeroMemory(List, sizeof(*List));
    List->Size = WIFI_STRUCTURE_SIZE(WIFI_POWER_OFFLOAD_LIST);
}

typedef
_IRQL_requires_(PASSIVE_LEVEL)
WDFAPI
VOID
(NTAPI *PFN_WIFIDEVICEGETPOWEROFFLOADLIST)(
    _In_ PWIFI_DRIVER_GLOBALS DriverGlobals,
    _In_ WDFDEVICE Device,
    _Inout_ WIFI_POWER_OFFLOAD_LIST *List);

_IRQL_requires_(PASSIVE_LEVEL)
FORCEINLINE
VOID
WifiDeviceGetPowerOffloadList(
    _In_ WDFDEVICE Device,
    _Inout_ WIFI_POWER_OFFLOAD_LIST *List)
{
    ((PFN_WIFIDEVICEGETPOWEROFFLOADLIST)WifiFunctions[WifiDeviceGetPowerOffloadListTableIndex])(
        WifiDriverGlobals, Device, List);
}

typedef
_IRQL_requires_(PASSIVE_LEVEL)
WDFAPI
SIZE_T
(NTAPI *PFN_WIFIPOWEROFFLOADLISTGETCOUNT)(
    _In_ PWIFI_DRIVER_GLOBALS DriverGlobals,
    _In_ CONST WIFI_POWER_OFFLOAD_LIST *List);

_IRQL_requires_(PASSIVE_LEVEL)
FORCEINLINE
SIZE_T
WifiPowerOffloadListGetCount(
    _In_ CONST WIFI_POWER_OFFLOAD_LIST *List)
{
    return ((PFN_WIFIPOWEROFFLOADLISTGETCOUNT)WifiFunctions[WifiPowerOffloadListGetCountTableIndex])(
        WifiDriverGlobals, List);
}

typedef
_IRQL_requires_(PASSIVE_LEVEL)
WDFAPI
WIFIPOWEROFFLOAD
(NTAPI *PFN_WIFIPOWEROFFLOADLISTGETELEMENT)(
    _In_ PWIFI_DRIVER_GLOBALS DriverGlobals,
    _In_ CONST WIFI_POWER_OFFLOAD_LIST *List,
    _In_ SIZE_T Index);

_IRQL_requires_(PASSIVE_LEVEL)
FORCEINLINE
WIFIPOWEROFFLOAD
WifiPowerOffloadListGetElement(
    _In_ CONST WIFI_POWER_OFFLOAD_LIST *List,
    _In_ SIZE_T Index)
{
    return ((PFN_WIFIPOWEROFFLOADLISTGETELEMENT)WifiFunctions[WifiPowerOffloadListGetElementTableIndex])(
        WifiDriverGlobals, List, Index);
}

#ifdef __cplusplus
}
#endif
