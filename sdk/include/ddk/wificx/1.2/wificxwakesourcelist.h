/*
 * PROJECT:     ReactOS DDK
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     WiFiCx wake source lists
 */

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/* Reserved is owned by the class extension */
typedef struct _WIFI_WAKE_SOURCE_LIST
{
    ULONG Size;
    VOID *Reserved[4];
} WIFI_WAKE_SOURCE_LIST;

FORCEINLINE
VOID
WIFI_WAKE_SOURCE_LIST_INIT(
    _Out_ WIFI_WAKE_SOURCE_LIST *List)
{
    RtlZeroMemory(List, sizeof(*List));
    List->Size = WIFI_STRUCTURE_SIZE(WIFI_WAKE_SOURCE_LIST);
}

typedef
_IRQL_requires_(PASSIVE_LEVEL)
WDFAPI
VOID
(NTAPI *PFN_WIFIDEVICEGETWAKESOURCELIST)(
    _In_ PWIFI_DRIVER_GLOBALS DriverGlobals,
    _In_ WDFDEVICE Device,
    _Inout_ WIFI_WAKE_SOURCE_LIST *List);

_IRQL_requires_(PASSIVE_LEVEL)
FORCEINLINE
VOID
WifiDeviceGetWakeSourceList(
    _In_ WDFDEVICE Device,
    _Inout_ WIFI_WAKE_SOURCE_LIST *List)
{
    ((PFN_WIFIDEVICEGETWAKESOURCELIST)WifiFunctions[WifiDeviceGetWakeSourceListTableIndex])(
        WifiDriverGlobals, Device, List);
}

typedef
_IRQL_requires_(PASSIVE_LEVEL)
WDFAPI
SIZE_T
(NTAPI *PFN_WIFIWAKESOURCELISTGETCOUNT)(
    _In_ PWIFI_DRIVER_GLOBALS DriverGlobals,
    _In_ CONST WIFI_WAKE_SOURCE_LIST *List);

_IRQL_requires_(PASSIVE_LEVEL)
FORCEINLINE
SIZE_T
WifiWakeSourceListGetCount(
    _In_ CONST WIFI_WAKE_SOURCE_LIST *List)
{
    return ((PFN_WIFIWAKESOURCELISTGETCOUNT)WifiFunctions[WifiWakeSourceListGetCountTableIndex])(
        WifiDriverGlobals, List);
}

typedef
_IRQL_requires_(PASSIVE_LEVEL)
WDFAPI
WIFIWAKESOURCE
(NTAPI *PFN_WIFIWAKESOURCELISTGETELEMENT)(
    _In_ PWIFI_DRIVER_GLOBALS DriverGlobals,
    _In_ CONST WIFI_WAKE_SOURCE_LIST *List,
    _In_ SIZE_T Index);

_IRQL_requires_(PASSIVE_LEVEL)
FORCEINLINE
WIFIWAKESOURCE
WifiWakeSourceListGetElement(
    _In_ CONST WIFI_WAKE_SOURCE_LIST *List,
    _In_ SIZE_T Index)
{
    return ((PFN_WIFIWAKESOURCELISTGETELEMENT)WifiFunctions[WifiWakeSourceListGetElementTableIndex])(
        WifiDriverGlobals, List, Index);
}

#ifdef __cplusplus
}
#endif
